#include "PluginScan.h"

namespace pluginscan
{
namespace
{
    constexpr const char* kScanFlag = "--scan-plugin";
    constexpr const char* kOutFlag  = "--scan-out";
    constexpr const char* kRoot     = "STACKR_SCAN";
}

//==============================================================================
bool parseScanArgs (const juce::StringArray& args, ScanArgs& out)
{
    const int i = args.indexOf (kScanFlag);
    if (i < 0 || i + 2 >= args.size())
        return false;

    ScanArgs parsed;
    parsed.format = args[i + 1].unquoted();
    parsed.path   = args[i + 2].unquoted();
    if (parsed.format.isEmpty() || parsed.path.isEmpty() || parsed.format.startsWith ("--"))
        return false;

    const int o = args.indexOf (kOutFlag);
    if (o >= 0 && o + 1 < args.size())
        parsed.outFile = args[o + 1].unquoted();

    out = parsed;
    return true;
}

bool parseScanArgs (const juce::String& commandLine, ScanArgs& out)
{
    return parseScanArgs (juce::StringArray::fromTokens (commandLine, true), out);
}

juce::StringArray makeScanArgs (const ScanArgs& a)
{
    juce::StringArray r { kScanFlag, a.format, a.path };
    if (a.outFile.isNotEmpty())
    {
        r.add (kOutFlag);
        r.add (a.outFile);
    }
    return r;
}

juce::String serialiseResult (const juce::OwnedArray<juce::PluginDescription>& types)
{
    juce::XmlElement root (kRoot);
    for (auto* d : types)
        if (auto xml = d->createXml())
            root.addChildElement (xml.release());
    return root.toString (juce::XmlElement::TextFormat().singleLine());
}

bool parseResult (const juce::String& text, juce::OwnedArray<juce::PluginDescription>& out)
{
    auto xml = juce::XmlDocument::parse (text);
    if (xml == nullptr || ! xml->hasTagName (kRoot))
        return false;

    juce::OwnedArray<juce::PluginDescription> parsed;
    for (auto* child : xml->getChildIterator())
    {
        auto d = std::make_unique<juce::PluginDescription>();
        if (! d->loadFromXml (*child))
            return false;
        parsed.add (d.release());
    }

    out.swapWith (parsed);
    return true;
}

//==============================================================================
int runScanChild (const ScanArgs& args)
{
    juce::AudioPluginFormatManager formats;
    juce::addDefaultFormatsToManager (formats);

    juce::AudioPluginFormat* format = nullptr;
    for (auto* f : formats.getFormats())
        if (f->getName() == args.format)
            format = f;

    if (format == nullptr)
        return 3;   // unknown format

    juce::OwnedArray<juce::PluginDescription> types;
    if (! format->fileMightContainThisPluginType (args.path))
        return 4;   // not a plugin of this format / does not exist

    format->findAllTypesForFile (types, args.path);   // <- the call that may crash

    const auto text = serialiseResult (types);
    if (args.outFile.isNotEmpty())
        return juce::File (args.outFile).replaceWithText (text) ? 0 : 5;

    std::fputs (text.toRawUTF8(), stdout);
    std::fflush (stdout);
    return 0;
}

//==============================================================================
void Blacklist::setFile (const juce::File& f)
{
    std::lock_guard<std::mutex> lock (mutex);
    file = f;
    entries.clear();
    load();
}

void Blacklist::load()
{
    if (file == juce::File() || ! file.existsAsFile())
        return;

    if (auto xml = juce::XmlDocument::parse (file))
        if (xml->hasTagName ("BLACKLIST"))
            for (auto* e : xml->getChildWithTagNameIterator ("PLUGIN"))
                entries.push_back ({ e->getStringAttribute ("path"), e->getStringAttribute ("reason") });
}

void Blacklist::save() const
{
    if (file == juce::File())
        return;

    juce::XmlElement root ("BLACKLIST");
    for (auto& e : entries)
    {
        auto* p = root.createNewChildElement ("PLUGIN");
        p->setAttribute ("path", e.path);
        p->setAttribute ("reason", e.reason);
    }
    file.getParentDirectory().createDirectory();
    root.writeTo (file);
}

bool Blacklist::contains (const juce::String& path) const
{
    std::lock_guard<std::mutex> lock (mutex);
    for (auto& e : entries)
        if (e.path == path)
            return true;
    return false;
}

void Blacklist::add (const juce::String& path, const juce::String& reason)
{
    std::lock_guard<std::mutex> lock (mutex);
    for (auto& e : entries)
        if (e.path == path)
        {
            e.reason = reason;
            save();
            return;
        }
    entries.push_back ({ path, reason });
    save();
}

bool Blacklist::remove (const juce::String& path)
{
    std::lock_guard<std::mutex> lock (mutex);
    const auto before = entries.size();
    entries.erase (std::remove_if (entries.begin(), entries.end(),
                                   [&] (const Entry& e) { return e.path == path; }),
                   entries.end());
    if (entries.size() == before)
        return false;
    save();
    return true;
}

void Blacklist::clear()
{
    std::lock_guard<std::mutex> lock (mutex);
    entries.clear();
    save();
}

std::vector<Blacklist::Entry> Blacklist::getEntries() const
{
    std::lock_guard<std::mutex> lock (mutex);
    return entries;
}

//==============================================================================
ChildScanner::ChildScanner (CommandBuilder b)
    : buildCommand (b ? std::move (b) : CommandBuilder (&ChildScanner::defaultCommand))
{
}

juce::StringArray ChildScanner::defaultCommand (const ScanArgs& args)
{
    juce::StringArray cmd;
    cmd.add (juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName());
    cmd.addArray (makeScanArgs (args));
    return cmd;
}

ScanOutcome ChildScanner::scan (const ScanArgs& argsIn, int timeoutMs, const std::atomic<bool>* cancel) const
{
    ScanOutcome outcome;

    auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory)
                   .getNonexistentChildFile ("stackr-scan", ".xml", false);
    auto args = argsIn;
    args.outFile = tmp.getFullPathName();

    juce::ChildProcess child;
    if (! child.start (buildCommand (args), 0))
    {
        outcome.error = "could not launch scanner process";
        return outcome;
    }

    const auto deadline = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
    bool cancelled = false;
    while (child.isRunning())
    {
        if (juce::Time::getMillisecondCounter() > deadline)
        {
            outcome.timedOut = true;
            break;
        }
        if (cancel != nullptr && cancel->load())
        {
            cancelled = true;
            break;
        }
        juce::Thread::sleep (15);
    }

    if (outcome.timedOut || cancelled)
    {
        child.kill();
        tmp.deleteFile();
        outcome.error = outcome.timedOut ? "timed out" : "cancelled";
        return outcome;
    }

    const auto exitCode = child.getExitCode();
    const auto text = tmp.loadFileAsString();
    tmp.deleteFile();

    if (exitCode != 0)
    {
        outcome.error = "scanner exited with code " + juce::String ((int) exitCode);
        return outcome;
    }

    if (! parseResult (text, outcome.types))
    {
        outcome.error = "scanner produced no valid result";
        return outcome;
    }

    outcome.ok = true;
    return outcome;
}

//==============================================================================
Scanner::Scanner (juce::KnownPluginList& list, Blacklist& bl)
    : juce::Thread ("Plugin scanner"), knownList (list), blacklist (bl)
{
}

Scanner::~Scanner()
{
    cancelAndWait();
}

void Scanner::cancelAndWait()
{
    cancelFlag = true;
    stopThread (5000);
    busy = false;
}

void Scanner::scanAllAsync (juce::AudioPluginFormatManager& formats, bool retryBlacklisted,
                            Progress progress, Done done)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    if (busy.exchange (true))
        return;

    if (retryBlacklisted)
        blacklist.clear();

    job = std::make_unique<Job>();
    job->progress = std::move (progress);
    job->done = std::move (done);
    scanAll = true;
    formatManager = &formats;
    knownSnapshot.clear();
    for (auto& t : knownList.getTypes())
        knownSnapshot.add (t.fileOrIdentifier);

    cancelFlag = false;
    startThread();
}

void Scanner::scanFileAsync (juce::AudioPluginFormatManager& formats, const juce::File& file, FileDone done)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    if (busy.exchange (true))
    {
        if (done)
            done (std::make_shared<juce::OwnedArray<juce::PluginDescription>>(), "a scan is already running");
        return;
    }

    job = std::make_unique<Job>();
    job->fileDone = std::move (done);
    scanAll = false;
    formatManager = &formats;
    for (auto* f : formats.getFormats())
        if (f->fileMightContainThisPluginType (file.getFullPathName()))
            job->items.emplace_back (f->getName(), file.getFullPathName());

    cancelFlag = false;
    startThread();
}

void Scanner::run()
{
    auto j = std::move (job);
    juce::WeakReference<Scanner> weak (this);

    if (scanAll)
        for (auto* format : formatManager->getFormats())
            for (auto& path : format->searchPathsForPlugins (format->getDefaultLocationsToSearch(), true, true))
                if (! knownSnapshot.contains (path))
                    j->items.emplace_back (format->getName(), path);

    int added = 0, blacklisted = 0;
    auto fileTypes = std::make_shared<juce::OwnedArray<juce::PluginDescription>>();
    juce::String fileError;

    for (auto& item : j->items)
    {
        if (threadShouldExit() || cancelFlag.load())
            break;

        if (blacklist.contains (item.second))
        {
            ++blacklisted;
            fileError = "blacklisted";
            continue;
        }

        if (j->progress)
            juce::MessageManager::callAsync ([weak, p = j->progress, name = item.second]
                                             { if (weak != nullptr) p (name); });

        auto outcome = scanner.scan ({ item.first, item.second, {} }, timeoutMs, &cancelFlag);

        if (! outcome.ok)
        {
            if (cancelFlag.load())
                break;
            blacklist.add (item.second, outcome.error);
            ++blacklisted;
            fileError = outcome.error;
            continue;
        }

        auto types = std::make_shared<juce::OwnedArray<juce::PluginDescription>>();
        types->swapWith (outcome.types);
        added += types->size();
        for (auto* t : *types)
            fileTypes->add (new juce::PluginDescription (*t));

        juce::MessageManager::callAsync ([weak, types]
        {
            if (auto* self = weak.get())
                for (auto* t : *types)
                    self->knownList.addType (*t);
        });
    }

    juce::MessageManager::callAsync ([weak, j = std::shared_ptr<Job> (std::move (j)), added, blacklisted, fileTypes, fileError]
    {
        auto* self = weak.get();
        if (self == nullptr)
            return;
        self->busy = false;
        if (j->done)     j->done (added, blacklisted);
        if (j->fileDone) j->fileDone (fileTypes, fileTypes->isEmpty() ? fileError : juce::String());
    });
}

} // namespace pluginscan
