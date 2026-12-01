#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <functional>
#include <mutex>

//==============================================================================
/**
    Crash-safe plugin discovery (see docs/superpowers/specs/2026-10-24-plugin-safety-design.md).

    A plugin is only ever *probed* (its descriptions read) inside a child process: the app
    relaunches its own executable with
        --scan-plugin <format> <path> [--scan-out <file>]
    The child (runScanChild) loads nothing but the descriptions, writes them as XML and
    exits. If it crashes, hangs or fails, the plugin lands in a persisted blacklist and is
    never offered. Actually LOADING a chosen plugin still happens in-process.
*/
namespace pluginscan
{
    //==========================================================================
    // Pure helpers (unit-tested).

    struct ScanArgs
    {
        juce::String format;   // "VST3", "AudioUnit", ...
        juce::String path;     // file/bundle path or AU identifier
        juce::String outFile;  // optional; empty => stdout
    };

    /** Finds "--scan-plugin <format> <path> [--scan-out <file>]" in an argument list.
        Returns false (and leaves `out` untouched) if absent or incomplete. */
    bool parseScanArgs (const juce::StringArray& args, ScanArgs& out);
    /** Same, for a raw command-line string (JUCEApplication::initialise). */
    bool parseScanArgs (const juce::String& commandLine, ScanArgs& out);
    juce::StringArray makeScanArgs (const ScanArgs& args);

    /** <STACKR_SCAN><PLUGIN .../>...</STACKR_SCAN> */
    juce::String serialiseResult (const juce::OwnedArray<juce::PluginDescription>& types);
    /** False if `text` is not a well-formed result (truncated by a crash, garbage, ...). */
    bool parseResult (const juce::String& text, juce::OwnedArray<juce::PluginDescription>& out);

    /** Child side: probes `args.path` with the matching format and writes the result.
        Returns the process exit code (0 = result written, even if it holds zero types). */
    int runScanChild (const ScanArgs& args);

    //==========================================================================
    /** How long one out-of-process probe may run before it is abandoned. Plugins that raise a licence/login
        dialog (iLok, Native Access, ...) sit there until someone clicks, so keep it short enough that a scan
        isn't stuck for minutes but long enough for a cold first load of a big plugin. (PLG-M7) */
    inline constexpr int licenceDialogWaitMs = 40000;

    /** CPU architectures found in a bundle's main executable. */
    enum Arch : int { archUnknown = 0, archArm64 = 1, archX86_64 = 2 };
    /** Bitmask of Arch for a Mach-O file (thin or universal); 0 if it is not one. */
    int machOArchitectures (const juce::File& binary);
    /** Architectures of a .component/.vst3 bundle (its first file in Contents/MacOS); 0 if unknown. */
    int bundleArchitectures (const juce::File& bundle);
    /** True when the bundle is known to contain Intel code only and the host is arm64: it can never load in-process. */
    bool isIntelOnlyForHost (const juce::File& bundle, bool hostIsArm64);

    //==========================================================================
    /** Persisted list of plugins that crashed / hung / failed the out-of-process probe. Thread-safe. */
    class Blacklist
    {
    public:
        /** `aliases`: other names for the same plugin (e.g. the AU identifier of a .component path),
            so a description's fileOrIdentifier matches however it was blacklisted. */
        struct Entry { juce::String path; juce::String reason; juce::StringArray aliases; };

        /** Empty file => in-memory only. Loads existing contents. */
        void setFile (const juce::File& file);

        bool contains (const juce::String& path) const;
        void add (const juce::String& path, const juce::String& reason, const juce::StringArray& aliases = {});
        bool remove (const juce::String& path);   // "retry"
        void clear();
        std::vector<Entry> getEntries() const;

    private:
        void load();
        void save() const;   // call with mutex held

        mutable std::mutex mutex;
        juce::File file;
        std::vector<Entry> entries;
    };

    //==========================================================================
    struct ScanOutcome
    {
        bool ok = false;               // child exited cleanly with a valid result
        bool timedOut = false;
        bool crashed = false;          // died/produced nothing (signal, garbage): blacklist-worthy.
        bool intelOnly = false;        // Intel-only plugin in an arm64 host: not a crash, never probed, never blacklisted.
                                       // A timeout (timedOut) is its own class: usually a licence dialog, not a crash.
                                       // !ok && !timedOut && !crashed && !intelOnly => transient (not persisted).
        juce::String error;
        juce::OwnedArray<juce::PluginDescription> types;
    };

    /** Runs one probe in a child process. Blocking: call from a background thread. */
    class ChildScanner
    {
    public:
        using CommandBuilder = std::function<juce::StringArray (const ScanArgs&)>;

        /** Default builder relaunches this executable. Tests inject their own. */
        explicit ChildScanner (CommandBuilder builder = {});

        /** `hostIsArm64` is injectable for tests; the default is this build's architecture. */
        ScanOutcome scan (const ScanArgs& args, int timeoutMs,
                          const std::atomic<bool>* cancel = nullptr,
                          bool hostIsArm64 = kHostIsArm64) const;
#if defined (__arm64__) || defined (__aarch64__)
        static constexpr bool kHostIsArm64 = true;
#else
        static constexpr bool kHostIsArm64 = false;
#endif

        static juce::StringArray defaultCommand (const ScanArgs& args);

    private:
        CommandBuilder buildCommand;
    };

    //==========================================================================
    /** Background directory/file scanning into a KnownPluginList. Owned by InputPluginChain. */
    class Scanner : private juce::Thread
    {
    public:
        using Progress = std::function<void (const juce::String& currentPlugin)>;
        using Done     = std::function<void (int added, int blacklisted)>;

        Scanner (juce::KnownPluginList& list, Blacklist& blacklist);
        ~Scanner() override;

        void setCommandBuilder (ChildScanner::CommandBuilder b) { scanner = ChildScanner (std::move (b)); }
        void setTimeoutMs (int ms) noexcept { timeoutMs = ms; }

        /** Scans the default locations of every format. Progress/done run on the message thread.
            Ignored if a scan is already running. If retryBlacklisted, the blacklist is cleared first. */
        void scanAllAsync (juce::AudioPluginFormatManager& formats, bool retryBlacklisted,
                           Progress progress, Done done);

        /** Probes a single file (e.g. a known plugin path). `done(types, error)` runs on the message
            thread; types is empty on failure and the file is blacklisted if the child crashed/hung. */
        using FileDone = std::function<void (std::shared_ptr<juce::OwnedArray<juce::PluginDescription>>,
                                             const juce::String& error)>;
        void scanFileAsync (juce::AudioPluginFormatManager& formats, const juce::File& file,
                            FileDone done);

        /** Plugins the last scan skipped without blacklisting (timed out / Intel-only), by file name. Message thread. */
        const juce::StringArray& getLastSkipped() const noexcept { return lastSkipped; }
        bool isScanning() const noexcept { return busy.load(); }
        void cancelAndWait();

    private:
        void run() override;

        struct Job
        {
            std::vector<std::pair<juce::String, juce::String>> items;   // format name, path
            Progress progress;
            Done done;
            FileDone fileDone;
        };

        juce::KnownPluginList& knownList;
        Blacklist& blacklist;
        ChildScanner scanner;
        int timeoutMs = licenceDialogWaitMs;
        std::atomic<bool> busy { false };
        std::unique_ptr<Job> job;
        std::atomic<bool> cancelFlag { false };
        juce::StringArray lastSkipped;
        juce::StringArray knownSnapshot;   // fileOrIdentifier of already-known types (set on message thread)
        std::vector<std::pair<juce::String, juce::String>> knownNames;   // name, fileOrIdentifier
        bool scanAll = false;
        juce::AudioPluginFormatManager* formatManager = nullptr;

        JUCE_DECLARE_WEAK_REFERENCEABLE (Scanner)
    };
}
