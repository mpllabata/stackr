// PluginScan tests -- plain asserts. Pure helpers (args, result XML, blacklist) plus
// real child processes: this very executable doubles as the scan child
// (--scan-plugin ...), and /bin tools stand in for crashing / hanging scanners.

#include "PluginScan.h"

#include <cassert>
#include <cstdio>
#include <vector>

using namespace pluginscan;

namespace
{
juce::File selfExe() { return juce::File::getSpecialLocation (juce::File::currentExecutableFile); }

void testArgs()
{
    ScanArgs a;
    assert (! parseScanArgs (juce::StringArray { "app" }, a));
    assert (! parseScanArgs (juce::StringArray { "app", "--scan-plugin", "VST3" }, a));          // incomplete
    assert (! parseScanArgs (juce::StringArray { "app", "--scan-plugin", "--scan-out", "x" }, a));

    assert (parseScanArgs (juce::StringArray { "app", "--scan-plugin", "VST3", "/x/Foo.vst3" }, a));
    assert (a.format == "VST3" && a.path == "/x/Foo.vst3" && a.outFile.isEmpty());

    ScanArgs in { "AudioUnit", "/Library/Audio/Plug-Ins/Components/My Amp.component", "/tmp/out.xml" };
    ScanArgs rt;
    assert (parseScanArgs (makeScanArgs (in), rt));
    assert (rt.format == in.format && rt.path == in.path && rt.outFile == in.outFile);

    // Raw command line with a quoted path containing spaces (JUCEApplication::initialise form).
    ScanArgs q;
    assert (parseScanArgs (juce::String ("--scan-plugin VST3 \"/a b/Foo.vst3\" --scan-out \"/t m/o.xml\""), q));
    assert (q.format == "VST3" && q.path == "/a b/Foo.vst3" && q.outFile == "/t m/o.xml");
    assert (! parseScanArgs (juce::String (""), q));
}

void testResultRoundTrip()
{
    juce::OwnedArray<juce::PluginDescription> types;
    auto* d = new juce::PluginDescription();
    d->name = "Guitar Rig 7";
    d->pluginFormatName = "VST3";
    d->fileOrIdentifier = "/Library/Audio/Plug-Ins/VST3/Guitar Rig 7.vst3";
    d->isInstrument = false;
    d->numInputChannels = 2;
    d->numOutputChannels = 2;
    d->uniqueId = 1234;
    types.add (d);

    const auto text = serialiseResult (types);
    juce::OwnedArray<juce::PluginDescription> back;
    assert (parseResult (text, back));
    assert (back.size() == 1 && back[0]->name == "Guitar Rig 7" && back[0]->fileOrIdentifier == d->fileOrIdentifier);

    juce::OwnedArray<juce::PluginDescription> empty;
    assert (parseResult (serialiseResult (empty), back) && back.isEmpty());

    juce::OwnedArray<juce::PluginDescription> bad;
    assert (! parseResult ("", bad));
    assert (! parseResult ("garbage", bad));
    assert (! parseResult (text.substring (0, text.length() / 2), bad));   // truncated by a crash
    assert (! parseResult ("<OTHER/>", bad));
}

void testBlacklist()
{
    auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                    .getNonexistentChildFile ("stackr-blacklist", ".xml", false);
    {
        Blacklist b;
        b.setFile (file);
        assert (! b.contains ("/p/A.vst3"));
        b.add ("/p/A.vst3", "crashed");
        b.add ("/p/B.vst3", "timed out");
        b.add ("/p/A.vst3", "crashed again");   // dedup
        assert (b.getEntries().size() == 2);
    }
    {
        Blacklist b;   // fresh instance reloads from disk
        b.setFile (file);
        assert (b.contains ("/p/A.vst3") && b.contains ("/p/B.vst3"));
        assert (b.remove ("/p/A.vst3"));         // "retry"
        assert (! b.remove ("/p/A.vst3"));
    }
    {
        Blacklist b;
        b.setFile (file);
        assert (! b.contains ("/p/A.vst3") && b.contains ("/p/B.vst3"));
        b.clear();
    }
    {
        Blacklist b;
        b.setFile (file);
        assert (b.getEntries().empty());
    }
    file.deleteFile();

    // Aliases: an AU identifier matches an entry blacklisted by its .component path (and persists).
    {
        Blacklist b;
        b.setFile (file);
        b.add ("/C/Guitar Rig 7.component", "crashed", { "AudioUnit:Effects/aufx,GR7_,-NI-" });
        assert (b.contains ("AudioUnit:Effects/aufx,GR7_,-NI-") && b.contains ("/C/Guitar Rig 7.component"));
        Blacklist again;
        again.setFile (file);
        assert (again.contains ("AudioUnit:Effects/aufx,GR7_,-NI-"));
        assert (again.remove ("AudioUnit:Effects/aufx,GR7_,-NI-") && ! again.contains ("/C/Guitar Rig 7.component"));
        file.deleteFile();
    }

    Blacklist mem;   // no file => in-memory, no crash
    mem.add ("x", "y");
    assert (mem.contains ("x"));
}

void testChildScanner()
{
    // Real child = this executable with an invalid path: must fail cleanly, not crash the parent.
    ChildScanner self ([] (const ScanArgs& a)
    {
        juce::StringArray c { selfExe().getFullPathName() };
        c.addArray (makeScanArgs (a));
        return c;
    });
    auto bad = self.scan ({ "VST3", "/definitely/not/here.vst3", {} }, 20000);
    assert (! bad.ok && ! bad.timedOut && bad.error.isNotEmpty());

    auto unknownFormat = self.scan ({ "NoSuchFormat", "/x", {} }, 20000);
    assert (! unknownFormat.ok);

    // Child that exits 0 and writes a valid empty result.
    ChildScanner good ([] (const ScanArgs& a)
    {
        return juce::StringArray { "/bin/sh", "-c", "printf '<STACKR_SCAN/>' > \"$0\"", a.outFile };
    });
    auto ok = good.scan ({ "VST3", "/x", {} }, 20000);
    assert (ok.ok && ok.types.isEmpty());

    // Exit 0 but no result file (e.g. it never got to write): failure.
    ChildScanner silent ([] (const ScanArgs&) { return juce::StringArray { "/usr/bin/true" }; });
    assert (! silent.scan ({ "VST3", "/x", {} }, 20000).ok);

    // Crash (killed by signal => non-zero).
    ChildScanner crash ([] (const ScanArgs&) { return juce::StringArray { "/bin/sh", "-c", "kill -SEGV $$" }; });
    auto crashed = crash.scan ({ "VST3", "/x", {} }, 20000);
    assert (! crashed.ok && crashed.crashed);

    // Ordinary errors (exit 4 = not a plugin) are transient: not flagged as crashes.
    ChildScanner notPlugin ([] (const ScanArgs&) { return juce::StringArray { "/bin/sh", "-c", "exit 4" }; });
    auto np = notPlugin.scan ({ "VST3", "/x", {} }, 20000);
    assert (! np.ok && ! np.crashed && ! np.timedOut);
    assert (! bad.crashed);   // real child, invalid path => exit 4

    // Hang -> timeout, child killed.
    ChildScanner hang ([] (const ScanArgs&) { return juce::StringArray { "/bin/sleep", "30" }; });
    const auto t0 = juce::Time::getMillisecondCounter();
    auto to = hang.scan ({ "VST3", "/x", {} }, 300);
    // PLG-M7: a timeout is its own class (usually a licence dialog), NOT a crash.
    assert (to.timedOut && ! to.crashed && ! to.intelOnly && ! to.ok);
    assert (to.error.containsIgnoreCase ("timed out") && ! to.error.containsIgnoreCase ("crash"));
    assert (juce::Time::getMillisecondCounter() - t0 < 5000);

    // Missing executable.
    ChildScanner none ([] (const ScanArgs&) { return juce::StringArray { "stackr-no-such-exe" }; });
    assert (! none.scan ({ "VST3", "/x", {} }, 2000).ok);
}

// Writes a minimal Mach-O header: thin (cputype) or universal (list of cputypes).
juce::File makeBundle (const juce::String& ext, const std::vector<unsigned>& cpuTypes, bool universal)
{
    auto bundle = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("StackrArch", ext, false);
    auto exe = bundle.getChildFile ("Contents/MacOS/" + bundle.getFileNameWithoutExtension());
    exe.getParentDirectory().createDirectory();

    juce::MemoryBlock mb;
    const auto be = [&mb] (unsigned v) { for (int sh = 24; sh >= 0; sh -= 8) { char c = (char) ((v >> sh) & 0xff); mb.append (&c, 1); } };
    const auto le = [&mb] (unsigned v) { for (int sh = 0; sh <= 24; sh += 8) { char c = (char) ((v >> sh) & 0xff); mb.append (&c, 1); } };

    if (universal)
    {
        be (0xCAFEBABEu);
        be ((unsigned) cpuTypes.size());
        for (auto t : cpuTypes) { be (t); be (0); be (0x1000); be (0x1000); be (14); }
    }
    else
    {
        le (0xFEEDFACFu);
        le (cpuTypes.front());
        for (int i = 0; i < 6; ++i) le (0);
    }
    exe.replaceWithData (mb.getData(), mb.getSize());
    return bundle;
}

// PLG-M7: Intel-only plug-ins in an arm64 host are reported as such (never spawned, never "crashed").
void testIntelOnlyClassification()
{
    const unsigned arm = 0x0100000Cu, x86 = 0x01000007u;
    auto intel = makeBundle (".vst3", { x86 }, false);
    auto arm1  = makeBundle (".vst3", { arm }, false);
    auto uni   = makeBundle (".component", { x86, arm }, true);

    assert (machOArchitectures (intel.getChildFile ("Contents/MacOS/" + intel.getFileNameWithoutExtension())) == archX86_64);
    assert (bundleArchitectures (intel) == archX86_64);
    assert (bundleArchitectures (arm1) == archArm64);
    assert (bundleArchitectures (uni) == (archArm64 | archX86_64));
    assert (bundleArchitectures (juce::File ("/definitely/not/here.vst3")) == archUnknown);

    assert (isIntelOnlyForHost (intel, true));
    assert (! isIntelOnlyForHost (intel, false));   // an Intel host runs it natively
    assert (! isIntelOnlyForHost (arm1, true));
    assert (! isIntelOnlyForHost (uni, true));      // universal has an arm64 slice

    int launches = 0;
    ChildScanner scanner ([&launches] (const ScanArgs&) { ++launches; return juce::StringArray { "/usr/bin/true" }; });
    auto o = scanner.scan ({ "VST3", intel.getFullPathName(), {} }, 5000, nullptr, true);
    assert (! o.ok && o.intelOnly && ! o.crashed && ! o.timedOut && launches == 0);
    assert (o.error.containsIgnoreCase ("intel"));

    // Arm64 / unknown bundles still go to the child.
    scanner.scan ({ "VST3", arm1.getFullPathName(), {} }, 5000, nullptr, true);
    assert (launches == 1);

    // Crash vs timeout vs intel are three distinct classes.
    ChildScanner crash ([] (const ScanArgs&) { return juce::StringArray { "/bin/sh", "-c", "kill -SEGV $$" }; });
    auto c = crash.scan ({ "VST3", "/x", {} }, 20000);
    assert (c.crashed && ! c.timedOut && ! c.intelOnly);

    // The licence-dialog wait is a sane, named constant.
    assert (licenceDialogWaitMs >= 10000 && licenceDialogWaitMs <= 60000);

    for (auto& f : { intel, arm1, uni }) f.deleteRecursively();
}

void pump (const bool& flag, int maxMs);

// PLG-M7 review: a timeout (licence dialog) is never persisted; the next scan retries it and names it as skipped.
void testTimeoutNotBlacklistedAndRetried()
{
    auto fake = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("StackrSlow", ".vst3", false);
    fake.createDirectory();
    auto listFile = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("stackr-bl", ".xml", false);

    juce::AudioPluginFormatManager formats;
    juce::addDefaultFormatsToManager (formats);
    juce::KnownPluginList list;
    Blacklist blacklist;
    blacklist.setFile (listFile);
    int launches = 0;
    {
        Scanner scanner (list, blacklist);
        scanner.setTimeoutMs (300);
        scanner.setCommandBuilder ([&launches] (const ScanArgs&) { ++launches; return juce::StringArray { "/bin/sleep", "30" }; });

        bool done = false;
        juce::String err;
        scanner.scanFileAsync (formats, fake, [&] (auto, const juce::String& e) { err = e; done = true; });
        pump (done, 20000);
        assert (done && launches == 1 && err.containsIgnoreCase ("timed out"));
        assert (! blacklist.contains (fake.getFullPathName()));
        assert (scanner.getLastSkipped().size() == 1 && scanner.getLastSkipped()[0].contains ("StackrSlow"));

        Blacklist reloaded;                      // "after save/load"
        reloaded.setFile (listFile);
        assert (! reloaded.contains (fake.getFullPathName()));

        // A rescan tries it again (and a licensed, working child then adds it).
        scanner.setCommandBuilder ([&launches] (const ScanArgs& a)
        {
            ++launches;
            return juce::StringArray { "/bin/sh", "-c", "printf '<STACKR_SCAN/>' > \"$0\"", a.outFile };
        });
        done = false;
        scanner.scanFileAsync (formats, fake, [&] (auto, const juce::String& e) { err = e; done = true; });
        pump (done, 20000);
        assert (done && launches == 2 && err.isEmpty());
    }
    fake.deleteRecursively();
    listFile.deleteFile();
}

void pump (const bool& flag, int maxMs)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) maxMs;
    while (! flag && juce::Time::getMillisecondCounter() < end)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
}

void testScannerBlacklistsFailure()
{
    auto fake = juce::File::getSpecialLocation (juce::File::tempDirectory)
                    .getNonexistentChildFile ("StackrFake", ".vst3", false);
    fake.createDirectory();

    juce::AudioPluginFormatManager formats;
    juce::addDefaultFormatsToManager (formats);
    juce::KnownPluginList list;
    Blacklist blacklist;
    int launches = 0;

    {
        Scanner scanner (list, blacklist);
        scanner.setTimeoutMs (20000);
        scanner.setCommandBuilder ([&launches] (const ScanArgs&)
        {
            ++launches;
            return juce::StringArray { "/bin/sh", "-c", "kill -SEGV $$" };   // a plugin that crashes the probe
        });

        bool done = false;
        juce::String err;
        size_t numTypes = 99;
        scanner.scanFileAsync (formats, fake, [&] (auto types, const juce::String& e)
        {
            numTypes = (size_t) types->size();
            err = e;
            done = true;
        });
        pump (done, 20000);
        assert (done && numTypes == 0 && err.isNotEmpty());
        assert (blacklist.contains (fake.getFullPathName()));
        assert (list.getNumTypes() == 0);
        assert (launches == 1);

        // Second attempt: refused without launching anything.
        done = false;
        scanner.scanFileAsync (formats, fake, [&] (auto, const juce::String& e) { err = e; done = true; });
        pump (done, 20000);
        assert (done && err == "blacklisted" && launches == 1);

        // Retry: removing it from the blacklist lets it be probed again (and a good child adds it).
        assert (blacklist.remove (fake.getFullPathName()));
        scanner.setCommandBuilder ([&launches] (const ScanArgs& a)
        {
            ++launches;
            return juce::StringArray { "/bin/sh", "-c", "printf '<STACKR_SCAN/>' > \"$0\"", a.outFile };
        });
        done = false;
        scanner.scanFileAsync (formats, fake, [&] (auto, const juce::String& e) { err = e; done = true; });
        pump (done, 20000);
        assert (done && launches == 2 && ! blacklist.contains (fake.getFullPathName()));

        // Transient failure (exit 4): reported, NOT blacklisted.
        scanner.setCommandBuilder ([&launches] (const ScanArgs&)
        {
            ++launches;
            return juce::StringArray { "/bin/sh", "-c", "exit 4" };
        });
        done = false;
        scanner.scanFileAsync (formats, fake, [&] (auto, const juce::String& e) { err = e; done = true; });
        pump (done, 20000);
        assert (done && err.isNotEmpty() && ! blacklist.contains (fake.getFullPathName()));

        // Chained scans: starting the next probe from the completion callback must really run.
        scanner.setCommandBuilder ([&launches] (const ScanArgs& a)
        {
            ++launches;
            return juce::StringArray { "/bin/sh", "-c", "printf '<STACKR_SCAN/>' > \"$0\"", a.outFile };
        });
        const int before = launches;
        bool second = false, third = false;
        scanner.scanFileAsync (formats, fake, [&] (auto, const juce::String&)
        {
            scanner.scanFileAsync (formats, fake, [&] (auto, const juce::String&)
            {
                second = true;
                scanner.scanFileAsync (formats, fake, [&] (auto, const juce::String&) { third = true; });
            });
        });
        pump (third, 30000);
        assert (second && third && launches == before + 3);
    }

    // Crash-blacklisted by file path => the AU-style identifier of the same plugin is blocked too.
    {
        Blacklist bl2;
        juce::KnownPluginList list2;
        juce::PluginDescription known;
        known.name = fake.getFileNameWithoutExtension();
        known.pluginFormatName = "AudioUnit";
        known.fileOrIdentifier = "AudioUnit:Effects/aufx,fake,Stkr";
        known.uniqueId = 7;
        list2.addType (known);
        Scanner s2 (list2, bl2);
        s2.setCommandBuilder ([] (const ScanArgs&) { return juce::StringArray { "/bin/sh", "-c", "kill -SEGV $$" }; });
        bool d2 = false;
        s2.scanFileAsync (formats, fake, [&] (auto, const juce::String&) { d2 = true; });
        pump (d2, 20000);
        assert (d2 && bl2.contains (fake.getFullPathName()) && bl2.contains (known.fileOrIdentifier));
    }

    fake.deleteRecursively();
}
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    // Child mode: this executable is its own scan child for testChildScanner().
    juce::StringArray args;
    for (int i = 0; i < argc; ++i)
        args.add (argv[i]);

    ScanArgs childArgs;
    if (parseScanArgs (args, childArgs))
        return runScanChild (childArgs);

    testArgs();
    testResultRoundTrip();
    testBlacklist();
    testChildScanner();
    testIntelOnlyClassification();
    testTimeoutNotBlacklistedAndRetried();
    testScannerBlacklistsFailure();

    std::printf ("PluginScanTests: all checks passed\n");
    return 0;
}
