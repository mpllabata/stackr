// Songs / set lists tests -- plain asserts. Model JSON round-trip + corruption, library files, set list
// navigation, and SongController behaviour against a fake SongHost (apply hooks, confirm logic).

#include "Songs/SongController.h"

#include <cassert>
#include <cstdio>

namespace
{
using namespace songs;

struct TempDir
{
    juce::File dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("stackr-songs-" + juce::Uuid().toString());
    ~TempDir() { dir.deleteRecursively(); }
};

juce::var obj (const juce::String& json) { return juce::JSON::parse (json); }

struct FakeHost final : SongHost
{
    bool loops = false;
    bool autoAnswer = true;
    std::function<void (bool)> pendingAnswer;
    int clearCalls = 0, askCalls = 0;
    std::vector<juce::String> log;
    std::vector<juce::String> lastToneIds;
    bool lastApplyFirst = false;
    juce::var lastGroups, lastPedal, lastTempo;
    std::vector<juce::String> notices;

    bool hasLoops() const override { return loops; }
    unsigned epoch = 0;
    // Records the request only: whether loops really go away (and the epoch moves) is the test's business.
    void clearLoops() override { ++clearCalls; log.push_back ("clear"); }
    unsigned loopEpoch() const override { return epoch; }
    void userClearsLoops() { loops = false; ++epoch; }
    void applyToneList (const std::vector<juce::String>& ids, bool first) override
    {
        lastToneIds = ids; lastApplyFirst = first; log.push_back (first ? "tones+first" : "tones");
    }
    void applyGroups (const juce::var& s) override { lastGroups = s; log.push_back ("groups"); }
    void applyPedal (const juce::var& p) override { lastPedal = p; log.push_back ("pedal"); }
    void applyTempo (const juce::var& t) override { lastTempo = t; log.push_back ("tempo"); }
    void confirmClearLoops (const juce::String&, std::function<void (bool)> a) override
    {
        ++askCalls;
        if (autoAnswer) a (true); else pendingAnswer = std::move (a);
    }
    void notice (const juce::String& t) override { notices.push_back (t); }
};

void testModelRoundTrip()
{
    Song s;
    s.id = "abc"; s.name = "Wonderwall"; s.order = 3; s.createdMs = 1234567890123LL;
    s.toneIds = { "t1", "t2" };
    s.groups = obj (R"({"count":2})");
    s.pedal = obj (R"({"buttons":[]})");
    s.tempo = obj (R"({"bpm":120})");
    s.sessionPath = "/tmp/x.stackr";

    Song r;
    assert (fromJson (toJson (s), r));
    assert (r.id == "abc" && r.name == "Wonderwall" && r.order == 3 && r.createdMs == 1234567890123LL);
    assert (r.toneIds.size() == 2 && r.toneIds[1] == "t2");
    assert (r.hasGroups() && r.hasPedalOverride());
    assert ((int) r.groups.getProperty ("count", 0) == 2);
    assert ((int) r.tempo.getProperty ("bpm", 0) == 120);
    assert (r.sessionPath == "/tmp/x.stackr");

    Song empty;
    empty.id = "e"; empty.name = "Empty";
    Song re;
    assert (fromJson (toJson (empty), re));
    assert (! re.hasGroups() && ! re.hasPedalOverride() && ! re.tempo.isObject() && re.sessionPath.isEmpty());

    SetList l;
    l.id = "l1"; l.name = "Friday"; l.songIds = { "a", "b", "c" };
    SetList rl;
    assert (fromJson (toJson (l), rl));
    assert (rl.name == "Friday" && rl.songIds.size() == 3 && rl.songIds[2] == "c");
}

void testModelCorruption()
{
    Song s;
    assert (! fromJson ("", s));
    assert (! fromJson ("not json {", s));
    assert (! fromJson ("[1,2]", s));
    assert (! fromJson (R"({"kind":"stackr-song","version":1,"id":"","name":"x"})", s));      // no id
    assert (! fromJson (R"({"kind":"stackr-song","version":1,"id":"a","name":"  "})", s));    // blank name
    assert (! fromJson (R"({"kind":"stackr-setlist","version":1,"id":"a","name":"x"})", s));  // wrong kind
    assert (! fromJson (R"({"kind":"stackr-song","version":99,"id":"a","name":"x"})", s));    // newer format
    assert (! fromJson (R"({"kind":"stackr-song","id":"a","name":"x"})", s));                 // no version

    // Wrong-typed optionals are tolerated, junk entries are dropped.
    assert (fromJson (R"({"kind":"stackr-song","version":1,"id":"a","name":"x","toneIds":["t",5,"","t",null],
                          "groups":"oops","sections":"oops","pedalLayout":7,"tempo":[],"sessionPath":3,"unknown":true})", s));
    assert (s.toneIds.size() == 1 && s.toneIds[0] == "t");
    assert (! s.hasGroups() && ! s.hasPedalOverride() && s.sessionPath.isEmpty());

    // Songs saved by the section version keep their layout: the legacy "sections" object is read as groups (migrated later).
    assert (fromJson (R"({"kind":"stackr-song","version":1,"id":"a","name":"x","sections":{"version":1,"sections":[]}})", s));
    assert (s.hasGroups() && s.groups["sections"].isArray());
    assert (fromJson (R"({"kind":"stackr-song","version":1,"id":"a","name":"x","groups":{"version":2},"sections":{"old":1}})", s));
    assert (s.groups.hasProperty ("version") && ! s.groups.hasProperty ("old"));      // "groups" wins

    SetList l;
    assert (! fromJson ("{}", l));
    assert (fromJson (R"({"kind":"stackr-setlist","version":1,"id":"a","name":"x","songIds":"nope"})", l));
    assert (l.songIds.empty());
}

void testSetListNavigation()
{
    SetList l;
    l.songIds = { "a", "b", "c" };
    assert (l.neighbour ("a", 1) == "b");
    assert (l.neighbour ("b", 1) == "c");
    assert (l.neighbour ("c", 1).isEmpty());     // no wrap at the end
    assert (l.neighbour ("a", -1).isEmpty());    // no wrap at the start
    assert (l.neighbour ("c", -1) == "b");
    assert (l.neighbour ("zzz", 1) == "a");      // not in list: next -> first
    assert (l.neighbour ("", 1) == "a");
    assert (l.neighbour ("zzz", -1).isEmpty());
    assert (SetList().neighbour ("a", 1).isEmpty());

    assert (! l.add ("a") && l.add ("d") && l.songIds.size() == 4);
    assert (l.move (3, 0) && l.songIds[0] == "d" && l.songIds[3] == "c");
    assert (! l.move (1, 1) && ! l.move (9, 0));
    assert (l.move (0, 99) && l.songIds[3] == "d");
    l.remove ("a");
    assert (l.songIds.size() == 3);
    l.prune ({ "b", "d" });
    assert (l.songIds.size() == 2);
}

void testLibrary()
{
    TempDir td;
    SongLibrary lib (td.dir.getChildFile ("Songs"), td.dir.getChildFile ("SetLists"));
    juce::StringArray problems;
    assert (lib.loadSongs (&problems).empty() && problems.isEmpty());

    Song a; a.name = "A"; a.order = 1;
    Song b; b.name = "B"; b.order = 0;
    assert (lib.save (a) && lib.save (b));
    assert (a.id.isNotEmpty() && a.createdMs != 0);

    td.dir.getChildFile ("Songs").getChildFile ("junk.stackrsong").replaceWithText ("{ broken");

    auto loaded = lib.loadSongs (&problems);
    assert (loaded.size() == 2);
    assert (loaded[0].name == "B" && loaded[1].name == "A");   // sorted by order
    assert (problems.size() == 1);                             // junk.stackrsong

    assert (lib.removeSong (a.id));
    problems.clear();
    assert (lib.loadSongs (&problems).size() == 1 && problems.size() == 1);

    SetList l; l.name = "Set"; l.songIds = { b.id };
    assert (lib.save (l));
    auto ls = lib.loadSetLists();
    assert (ls.size() == 1 && ls[0].songIds[0] == b.id);
    assert (lib.removeSetList (l.id) && lib.loadSetLists().empty());
}

struct Fixture
{
    TempDir td;
    SongLibrary lib { td.dir.getChildFile ("Songs"), td.dir.getChildFile ("SetLists") };
    FakeHost host;
    SongController ctl { lib, host };
    double now = 1000.0;
    Fixture() { ctl.clockMs = [this] { return now; }; }
};

void testControllerApply()
{
    Fixture f;
    const auto id = f.ctl.createSong ("Song One");
    assert (id.isNotEmpty());
    assert (f.ctl.setSongToneIds (id, { "t1", "t2" }));
    assert (f.ctl.captureLayout (id, obj (R"({"count":2})"), obj (R"({"buttons":[1]})")));
    assert (f.ctl.setSongTempo (id, obj (R"({"bpm":90})")));

    f.host.log.clear();
    assert (f.ctl.selectSong (id) == SongController::SelectResult::Applied);
    assert (f.ctl.getActiveSongId() == id);
    assert ((int) f.host.lastGroups.getProperty ("count", 0) == 2);
    assert (f.host.lastPedal.isObject());
    assert ((int) f.host.lastTempo.getProperty ("bpm", 0) == 90);
    assert (f.host.lastToneIds.size() == 2 && f.host.lastApplyFirst);
    assert (f.host.clearCalls == 0 && f.host.askCalls == 0);

    // A song without layout data applies "void" (= defaults) so the previous song's layout never leaks.
    const auto id2 = f.ctl.createSong ("Plain");
    assert (f.ctl.selectSong (id2) == SongController::SelectResult::Applied);
    assert (f.host.lastGroups.isVoid() && f.host.lastPedal.isVoid() && f.host.lastToneIds.empty());

    assert (f.ctl.selectSong ("nope") == SongController::SelectResult::NotFound);

    // Editing the ACTIVE song's tones re-applies passively (no tone load).
    assert (f.ctl.setSongToneIds (id2, { "x" }));
    assert (! f.host.lastApplyFirst && f.host.lastToneIds.size() == 1);

    // Persistence round trip through a fresh controller + restore (passive).
    f.ctl.createSetList ("Set");
    const auto setId = f.ctl.getSetLists()[0].id;
    assert (f.ctl.setActiveSetList (setId));
    FakeHost host2;
    SongController ctl2 (f.lib, host2);
    ctl2.reload();
    host2.lastApplyFirst = true;
    ctl2.restore (setId, id);
    assert (ctl2.getActiveSongId() == id && ctl2.getActiveSetListId() == setId);
    assert (! host2.lastApplyFirst);   // restore loads no audio
    assert (host2.clearCalls == 0);
    ctl2.restore ("gone", "gone");     // unknown ids are ignored
    assert (ctl2.getActiveSongId() == id);
}

void testSelectWithLoops()
{
    Fixture f;
    const auto a = f.ctl.createSong ("A");
    const auto b = f.ctl.createSong ("B");
    f.ctl.selectSong (a);

    f.host.loops = true;
    f.host.autoAnswer = false;
    assert (f.ctl.selectSong (b) == SongController::SelectResult::AwaitingConfirm);
    assert (f.host.askCalls == 1 && f.ctl.getActiveSongId() == a && f.host.clearCalls == 0);
    f.host.pendingAnswer (false);                       // user says no
    assert (f.ctl.getActiveSongId() == a && f.host.loops);

    assert (f.ctl.selectSong (b) == SongController::SelectResult::AwaitingConfirm);
    f.host.pendingAnswer (true);
    assert (f.ctl.getActiveSongId() == b && f.host.clearCalls == 1);
    // clear happens before the apply hooks
    const auto& lg = f.host.log;
    size_t clearAt = 0, lastTones = 0;
    for (size_t i = 0; i < lg.size(); ++i) { if (lg[i] == "clear") clearAt = i; if (lg[i] == "tones+first") lastTones = i; }
    assert (clearAt < lastTones);

    // Re-selecting the active song while loops exist is a silent no-op.
    f.host.loops = true;
    const int asks = f.host.askCalls;
    assert (f.ctl.selectSong (b) == SongController::SelectResult::NoChange && f.host.askCalls == asks);

    // A dialog answered after the controller is gone must not crash or touch the host.
    TempDir td2;
    SongLibrary lib2 (td2.dir.getChildFile ("S"), td2.dir.getChildFile ("L"));
    FakeHost h2; h2.autoAnswer = false;
    std::function<void (bool)> late;
    {
        auto c2 = std::make_unique<SongController> (lib2, h2);
        const auto x = c2->createSong ("X");
        const auto y = c2->createSong ("Y");
        c2->selectSong (x);
        h2.loops = true;
        assert (c2->selectSong (y) == SongController::SelectResult::AwaitingConfirm);
        late = h2.pendingAnswer;
        c2.reset();
    }
    const auto logSize = h2.log.size();
    late (true);
    assert (h2.clearCalls == 0 && h2.log.size() == logSize);
}

void testPedalStepping()
{
    Fixture f;
    const auto a = f.ctl.createSong ("A");
    const auto b = f.ctl.createSong ("B");
    const auto c = f.ctl.createSong ("C");

    // No active set list.
    assert (f.ctl.stepSong (1) == SongController::StepResult::NoSetList);

    const auto sl = f.ctl.createSetList ("Gig");
    f.ctl.addToSetList (sl, a); f.ctl.addToSetList (sl, b); f.ctl.addToSetList (sl, c);
    assert (! f.ctl.addToSetList (sl, a));   // no duplicates
    f.ctl.setActiveSetList (sl);

    // Not on a set list song yet: next -> first.
    assert (f.ctl.stepSong (1) == SongController::StepResult::Applied && f.ctl.getActiveSongId() == a);
    assert (f.ctl.positionText() == "1/3");
    assert (f.ctl.stepSong (-1) == SongController::StepResult::NoTarget);   // start: no wrap
    assert (f.ctl.stepSong (1) == SongController::StepResult::Applied && f.ctl.getActiveSongId() == b);
    assert (f.ctl.stepSong (1) == SongController::StepResult::Applied && f.ctl.getActiveSongId() == c);
    assert (f.ctl.positionText() == "3/3");
    assert (f.ctl.stepSong (1) == SongController::StepResult::NoTarget && f.ctl.getActiveSongId() == c);
    assert (f.host.clearCalls == 0);

    // With loops: first press arms, second confirms (clears loops), expiry re-arms.
    f.host.loops = true;
    f.host.notices.clear();
    assert (f.ctl.stepSong (-1) == SongController::StepResult::Armed);
    assert (f.ctl.getActiveSongId() == c && f.host.clearCalls == 0);
    assert (f.host.notices.size() == 1 && f.host.notices[0].contains ("B") && f.host.notices[0].contains ("confirm"));
    assert (f.ctl.getArmedSongName() == "B");
    f.now += 1000.0;
    assert (f.ctl.stepSong (-1) == SongController::StepResult::Applied);
    assert (f.ctl.getActiveSongId() == b && f.host.clearCalls == 1);

    f.host.loops = true;
    assert (f.ctl.stepSong (1) == SongController::StepResult::Armed);       // arm for C
    assert (f.ctl.stepSong (-1) == SongController::StepResult::Armed);      // other direction re-arms for A
    assert (f.ctl.getArmedSongName() == "A" && f.ctl.getActiveSongId() == b);
    f.now += 6000.0;                                                       // window expired
    assert (f.ctl.getArmedSongName().isEmpty());
    assert (f.ctl.stepSong (-1) == SongController::StepResult::Armed && f.ctl.getActiveSongId() == b);
    f.now += 100.0;
    assert (f.ctl.stepSong (-1) == SongController::StepResult::Applied && f.ctl.getActiveSongId() == a);

    // Editing the set list disarms.
    f.host.loops = true;
    assert (f.ctl.stepSong (1) == SongController::StepResult::Armed);
    f.ctl.moveInSetList (sl, 0, 2);
    assert (f.ctl.getArmedSongName().isEmpty());
}

void testDeletionAndOrdering()
{
    Fixture f;
    const auto a = f.ctl.createSong ("A");
    const auto b = f.ctl.createSong ("B");
    const auto sl = f.ctl.createSetList ("S");
    f.ctl.addToSetList (sl, a); f.ctl.addToSetList (sl, b);
    f.ctl.setActiveSetList (sl);
    f.ctl.selectSong (a);

    assert (f.ctl.moveSong (b, -1));
    assert (f.ctl.getSongs()[0].id == b);
    assert (! f.ctl.moveSong (b, -1));
    SongController again (f.lib, f.host);
    again.reload();
    assert (again.getSongs()[0].id == b);       // order persisted

    assert (f.ctl.deleteSong (a));
    assert (f.ctl.getActiveSongId().isEmpty());
    assert (f.ctl.findSetList (sl)->songIds.size() == 1);
    SongController again2 (f.lib, f.host);
    again2.reload();
    assert (again2.findSetList (sl)->songIds.size() == 1);   // persisted

    assert (f.ctl.deleteSetList (sl) && f.ctl.getActiveSetListId().isEmpty());
    assert (f.ctl.renameSong (b, "  Bee ") && f.ctl.findSong (b)->name == "Bee");
    assert (! f.ctl.renameSong (b, "  "));
    assert (f.ctl.createSong ("   ").isEmpty());

    // reload() drops dangling references and a stale active selection.
    f.lib.removeSong (b);
    f.ctl.reload();
    assert (f.ctl.getSongs().empty());
}
}

void testStaleArm()
{
    Fixture f;
    const auto a = f.ctl.createSong ("A");
    const auto b = f.ctl.createSong ("B");
    const auto sl = f.ctl.createSetList ("S");
    f.ctl.addToSetList (sl, a); f.ctl.addToSetList (sl, b);
    f.ctl.setActiveSetList (sl);
    f.ctl.selectSong (a);

    f.host.loops = true;
    assert (f.ctl.stepSong (1) == SongController::StepResult::Armed);
    // The player clears everything and records NEW loops within the window: the old arm must not apply.
    f.host.userClearsLoops();
    f.host.loops = true;
    f.now += 500.0;
    assert (f.ctl.stepSong (1) == SongController::StepResult::Armed);
    assert (f.ctl.getActiveSongId() == a && f.host.clearCalls == 0);
    // ...but a fresh arm for the new loops confirms normally.
    assert (f.ctl.stepSong (1) == SongController::StepResult::Applied && f.ctl.getActiveSongId() == b);
    assert (f.host.clearCalls == 1);
}

void testDialogInterleaving()
{
    Fixture f;
    const auto a = f.ctl.createSong ("A");
    const auto b = f.ctl.createSong ("B");
    const auto c = f.ctl.createSong ("C");
    const auto sl = f.ctl.createSetList ("S");
    f.ctl.addToSetList (sl, a); f.ctl.addToSetList (sl, b); f.ctl.addToSetList (sl, c);
    f.ctl.setActiveSetList (sl);
    f.ctl.selectSong (a);

    // Dialog for C is open; the pedal switches to B meanwhile; the late OK must be dropped.
    f.host.loops = true;
    f.host.autoAnswer = false;
    assert (f.ctl.selectSong (c) == SongController::SelectResult::AwaitingConfirm);
    auto lateDialog = f.host.pendingAnswer;
    assert (f.ctl.stepSong (1) == SongController::StepResult::Armed);
    assert (f.ctl.stepSong (1) == SongController::StepResult::Applied && f.ctl.getActiveSongId() == b);
    assert (f.host.clearCalls == 1);
    f.host.userClearsLoops(); f.host.loops = true;   // new loops recorded on B
    lateDialog (true);
    assert (f.ctl.getActiveSongId() == b && f.host.clearCalls == 1);

    // Loops cleared + re-recorded while a dialog is open: also dropped.
    assert (f.ctl.selectSong (c) == SongController::SelectResult::AwaitingConfirm);
    auto dialog2 = f.host.pendingAnswer;
    f.host.userClearsLoops(); f.host.loops = true;
    dialog2 (true);
    assert (f.ctl.getActiveSongId() == b && f.host.clearCalls == 1);

    // An up-to-date dialog still works.
    assert (f.ctl.selectSong (c) == SongController::SelectResult::AwaitingConfirm);
    f.host.pendingAnswer (true);
    assert (f.ctl.getActiveSongId() == c && f.host.clearCalls == 2);
}

void testFileTracking()
{
    TempDir td;
    const auto songs = td.dir.getChildFile ("Songs");
    songs.createDirectory();
    SongLibrary lib (songs, td.dir.getChildFile ("SetLists"));

    // A renamed / copied file: id lives in the content, the file name is arbitrary.
    Song orig; orig.id = "sid1"; orig.name = "Orig";
    const auto odd = songs.getChildFile ("my copy (2).stackrsong");
    odd.replaceWithText (toJson (orig));
    auto loaded = lib.loadSongs();
    assert (loaded.size() == 1 && loaded[0].id == "sid1");
    loaded[0].name = "Renamed";
    assert (lib.save (loaded[0]));
    assert (songs.findChildFiles (juce::File::findFiles, false, "*.stackrsong").size() == 1);   // no orphan duplicate
    assert (odd.loadFileAsString().contains ("Renamed"));
    assert (lib.removeSong ("sid1"));
    assert (! odd.exists());                                                                     // deletable

    // Two files with the same id: the id-named one keeps it, the other gets a fresh id and file.
    Song d1; d1.id = "dupid"; d1.name = "First";
    Song d2; d2.id = "dupid"; d2.name = "Copy";
    songs.getChildFile ("aaa.stackrsong").replaceWithText (toJson (d2));      // sorts first but is not id-named
    songs.getChildFile ("dupid.stackrsong").replaceWithText (toJson (d1));
    juce::StringArray problems;
    auto both = lib.loadSongs (&problems);
    assert (both.size() == 2 && problems.isEmpty());
    assert (both[0].id != both[1].id);
    for (const auto& s : both)
        if (s.name == "First") assert (s.id == "dupid");
    assert (songs.findChildFiles (juce::File::findFiles, false, "*.stackrsong").size() == 2);
    for (auto s : both)   // each can be edited and deleted independently
    {
        s.name += "!";
        assert (lib.save (s));
    }
    assert (songs.findChildFiles (juce::File::findFiles, false, "*.stackrsong").size() == 2);
    for (const auto& s : both)
        assert (lib.removeSong (s.id));
    assert (songs.findChildFiles (juce::File::findFiles, false, "*.stackrsong").isEmpty());
}

void testUnknownSongsKept()
{
    Fixture f;
    const auto a = f.ctl.createSong ("A");
    const auto b = f.ctl.createSong ("B");
    SetList l; l.name = "Gig"; l.songIds = { a, "ghost", b };
    assert (f.lib.save (l));
    f.ctl.reload();
    f.ctl.setActiveSetList (l.id);

    f.ctl.selectSong (a);
    assert (f.ctl.positionText() == "1/2");                                  // ghost not counted
    assert (f.ctl.stepSong (1) == SongController::StepResult::Applied && f.ctl.getActiveSongId() == b);
    assert (f.ctl.positionText() == "2/2");

    // Editing the set list keeps the unreadable song's id on disk.
    const auto c = f.ctl.createSong ("C");
    assert (f.ctl.addToSetList (l.id, c));
    SongController fresh (f.lib, f.host);
    fresh.reload();
    const auto* saved = fresh.findSetList (l.id);
    assert (saved != nullptr && saved->contains ("ghost") && saved->songIds.size() == 4);
}

int main()
{
    testModelRoundTrip();
    testModelCorruption();
    testSetListNavigation();
    testLibrary();
    testControllerApply();
    testSelectWithLoops();
    testPedalStepping();
    testStaleArm();
    testDialogInterleaving();
    testFileTracking();
    testUnknownSongsKept();
    testDeletionAndOrdering();
    std::puts ("SongsTests passed");
    return 0;
}
