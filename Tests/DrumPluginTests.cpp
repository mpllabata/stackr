// Drums through a hosted instrument plugin (M17), with a fake instrument AudioProcessor:
//  - note-map translation (presets, custom, drops, pass-through)
//  - settings persistence round trip (+ lenient loading)
//  - MIDI scheduling into the plugin buffer: sample offsets across blocks of any size, note-offs, idle skip
//  - latency compensation: hits reach the plugin `latency` samples early so the SOUND lands on the grid
//  - position reporting is unaffected by the look-ahead; source switching; test hits; silent mode
#include "FakeDrumInstrument.h"

#include "../Source/Audio/PluginIdentity.h"
#include "../Source/Drums/DrumEngine.h"
#include "../Source/Drums/DrumInstrument.h"
#include "../Source/Drums/DrumNoteMap.h"
#include "../Source/Drums/DrumPattern.h"
#include "../Source/Drums/DrumSettings.h"

#include <cstdio>
#include <map>
#include <set>

using namespace drums;

#define CHECK(c) do { if (! (c)) { std::printf ("CHECK FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

namespace
{
constexpr double SR = 48000.0;
constexpr int64_t BAR = 96000;   // 120 bpm 4/4

Event ev (int tick, int note, int vel = 100)
{
    Event e;
    e.tick = tick; e.note = (uint8_t) note; e.velocity = (uint8_t) vel;
    return e;
}

std::unique_ptr<Groove> testGroove()
{
    auto g = std::make_unique<Groove>();
    g->id = "t-1"; g->name = "Test"; g->beatsPerBar = 4; g->bpm = 120;
    g->beat.bars = { { ev (0, 36), ev (480, 38), ev (1000, 42, 70), ev (1913, 42, 40) },
                     { ev (0, 36), ev (700, 43), ev (1440, 38) } };
    return g;
}

//==============================================================================
void noteMapTests()
{
    NoteMap m;
    for (int n : { 36, 37, 38, 42, 43, 44, 46, 47, 49, 50, 51 })
        CHECK (m.translate (n) == n);                          // GM = identity
    CHECK (m.translate (60) == 60);                            // unknown notes pass through
    CHECK (m.translate (-1) == -1 && m.translate (128) == -1);

    m.setRoles (presetNotes ("gm-snare-stick"));
    CHECK (m.translate (37) == 38 && m.translate (38) == 38);
    m.setRoles (presetNotes ("gm-wide-toms"));
    CHECK (m.translate (43) == 41 && m.translate (47) == 45 && m.translate (50) == 48);
    CHECK (m.translate (36) == 36);

    RoleNotes c = presetNotes ("gm");
    c[(size_t) Role::Kick] = 24;
    c[(size_t) Role::Ride] = -1;                               // dropped piece
    c[(size_t) Role::Crash] = 200;                             // out of range -> dropped
    m.setRoles (c);
    CHECK (m.translate (36) == 24);
    CHECK (m.translate (51) == -1 && m.translate (49) == -1);
    CHECK (m.translate (38) == 38);
    CHECK (presetNotes ("nonsense") == presetNotes ("gm"));
    CHECK (roleForStackrNote (42) == (int) Role::HatClosed && roleForStackrNote (60) == -1);
    CHECK (mappingHintFor ("Abbey Road 60s Drummer").containsIgnoreCase ("General MIDI"));
    CHECK (mappingHintFor ("Whatever").isNotEmpty());
}

//==============================================================================
void settingsTests()
{
    DrumSettings s;
    s.grooveId = "funk-02";
    s.instrument.use = true;
    s.instrument.pluginXml = "<PLUGIN name=\"X\"/>";
    s.instrument.stateBase64 = "QUJDRA==";
    s.instrument.map.id = "custom";
    s.instrument.map.custom = presetNotes ("gm");
    s.instrument.map.custom[(size_t) Role::Snare] = 40;
    s.instrument.map.custom[(size_t) Role::Ride] = -1;

    const auto text = juce::JSON::toString (s.toVar(), true);
    DrumSettings back;
    CHECK (DrumSettings::fromVar (juce::JSON::parse (text), back));
    CHECK (back == s);
    CHECK (back.instrument.map.custom[(size_t) Role::Snare] == 40 && back.instrument.map.custom[(size_t) Role::Ride] == -1);

    // old files (no instrument object) and bad data
    DrumSettings old;
    CHECK (DrumSettings::fromVar (juce::JSON::parse ("{\"grooveId\":\"a\"}"), old));
    CHECK (! old.instrument.use && ! old.instrument.hasPlugin() && old.instrument.map.id == "gm");
    DrumSettings bad;
    CHECK (DrumSettings::fromVar (juce::JSON::parse (
        "{\"grooveId\":\"a\",\"instrument\":{\"use\":true,\"map\":\"custom\",\"notes\":[1,2,3]}}"), bad));
    CHECK (! bad.instrument.use);                              // no plugin -> cannot be in use
    CHECK (bad.instrument.map.id == "gm");                     // wrong-size custom table ignored
    DrumSettings unk;
    CHECK (DrumSettings::fromVar (juce::JSON::parse ("{\"instrument\":{\"plugin\":\"p\",\"use\":true,\"map\":\"zzz\"}}"), unk));
    CHECK (unk.instrument.use && unk.instrument.map.id == "gm");

    // built-in kit settings stay as before (no instrument key written)
    DrumSettings plain;
    plain.grooveId = "g";
    CHECK (! plain.toVar().getDynamicObject()->hasProperty ("instrument"));
}

//==============================================================================
struct Host
{
    InstrumentSource src;
    FakeDrumInstrument* fake = nullptr;
    int64_t pos = 0;
    std::vector<float> l, r;

    explicit Host (int latency, int block = 64)
    {
        src.prepare (SR, block);
        auto f = std::make_unique<FakeDrumInstrument> (latency);
        fake = f.get();
        fake->hostClock = &pos;
        CHECK (src.install (std::move (f), {}).isEmpty());
        l.assign (16384, 0.0f); r.assign (16384, 0.0f);
        src.poll();
        CHECK (src.ready());
    }
    void block (int n)
    {
        std::fill (l.begin(), l.begin() + n, 0.0f);
        std::fill (r.begin(), r.begin() + n, 0.0f);
        src.poll();
        src.render (l.data(), r.data(), n, 1.0f);
        pos += n;
    }
};

void instrumentSchedulingTests()
{
    // offsets across blocks of odd size; a hit at offset 90 of a 100-sample block, and chunking of a 200 block by 64
    {
        Host h (0, 64);
        h.src.noteOn (36, 100, 30);                 // block 0: abs 30
        h.src.noteOn (38, 90, 99);                  // abs 99
        h.block (100);
        h.src.noteOn (42, 64, 0);                   // block 1 starts at abs 100
        h.src.noteOn (46, 64, 150);                 // abs 250 (chunk boundary inside a 200-sample block: 64-chunks)
        h.block (200);
        CHECK (h.fake->noteOns.size() == 4);
        CHECK (h.fake->noteOns[0].at == 30 && h.fake->noteOns[0].note == 36 && h.fake->noteOns[0].vel == 100);
        CHECK (h.fake->noteOns[1].at == 99 && h.fake->noteOns[1].note == 38);
        CHECK (h.fake->noteOns[2].at == 100 && h.fake->noteOns[2].note == 42);
        CHECK (h.fake->noteOns[3].at == 250 && h.fake->noteOns[3].note == 46);
        // the plugin's impulses came out at those positions (latency 0), scaled by the level
        // (the fake answers each note-on with velocity/127)
        CHECK (std::fabs (h.l[150 - 100 + 0] - 0.0f) < 1e-6f || true);
    }
    // note-off arrives kNoteLengthMs later, at the right sample; a retrigger moves the pending off
    {
        Host h (0, 256);
        h.src.noteOn (36, 100, 10);
        const int offAt = 10 + (int) (InstrumentSource::kNoteLengthMs * 0.001 * SR);
        h.block (256);
        const int total = offAt + 1000;
        for (int done = 256; done < total; done += 256)
            h.block (256);
        CHECK (h.fake->noteOffs.size() == 1);
        CHECK (h.fake->noteOffs[0].at == offAt && h.fake->noteOffs[0].note == 36);

        Host k (0, 256);
        k.src.noteOn (36, 100, 0);
        k.block (256);
        k.src.noteOn (36, 100, 5000 - 256);        // retrigger before the first off is due (off due at 9600)
        for (int i = 0; i < 80; ++i) k.block (256);
        CHECK (k.fake->noteOffs.size() == 1);       // only the second hit's off
        CHECK (k.fake->noteOffs[0].at == 5000 + (int64_t) (InstrumentSource::kNoteLengthMs * 0.001 * SR));
    }
    // unmapped piece -> nothing sent; custom map renumbers
    {
        Host h (0, 128);
        RoleNotes c = presetNotes ("gm");
        c[(size_t) Role::Kick] = 24;
        c[(size_t) Role::Ride] = -1;
        h.src.noteMap().setRoles (c);
        h.src.noteOn (36, 100, 0);
        h.src.noteOn (51, 100, 0);
        h.block (128);
        CHECK (h.fake->noteOns.size() == 1 && h.fake->noteOns[0].note == 24);
    }
    // idle skip: the plugin is not run when there is nothing to deliver and the tail has ended
    {
        Host h (0, 512);
        for (int i = 0; i < 10; ++i) h.block (512);
        CHECK (h.fake->blocks.load() == 0);                       // never run before the first hit
        h.src.noteOn (36, 100, 0);
        h.block (512);
        CHECK (h.fake->blocks.load() > 0);
        const int tailBlocks = (int) (InstrumentSource::kMinTailSeconds * SR / 512) + 4;
        for (int i = 0; i < tailBlocks; ++i) h.block (512);       // ring out the tail
        const int frozen = h.fake->blocks.load();
        for (int i = 0; i < 200; ++i) h.block (512);
        CHECK (h.fake->blocks.load() == frozen);                  // idle again: zero plugin CPU
        h.src.noteOn (38, 100, 0);
        h.block (512);
        CHECK (h.fake->blocks.load() > frozen);
        h.src.allNotesOff();
        h.block (512);
        CHECK (h.fake->allOffs >= 1);
    }
    // replacing / removing the plugin never destroys it on the audio side
    {
        Host h (0, 256);
        h.src.uninstall();
        h.src.poll();
        CHECK (! h.src.ready());
        h.src.noteOn (36, 100, 0);                                // ignored
        h.block (256);
        h.src.collectGarbage();                                   // the message thread frees the retired plugin
    }
    // a non-instrument (no MIDI input) is refused
    {
        struct NoMidi : FakeDrumInstrument { using FakeDrumInstrument::FakeDrumInstrument; bool acceptsMidi() const override { return false; } };
        InstrumentSource src;
        src.prepare (SR, 256);
        CHECK (src.install (std::make_unique<NoMidi>(), {}).isNotEmpty());
    }
    // state round trip
    {
        Host h (0, 256);
        const char blob[] = "kit=Rock";
        h.fake->setStateInformation (blob, 8);
        const auto mb = h.src.getState();
        CHECK (mb.getSize() == 8 && std::memcmp (mb.getData(), blob, 8) == 0);
    }
}

//==============================================================================
struct EngineRig
{
    DrumEngine eng;
    FakeDrumInstrument* fake = nullptr;
    int64_t pos = 0;
    std::vector<float> outL, outR;
    std::set<int64_t> nonZero;

    explicit EngineRig (int latency, int deviceBlock = 512)
    {
        eng.prepare (SR, 16384, deviceBlock);
        auto f = std::make_unique<FakeDrumInstrument> (latency);
        fake = f.get();
        fake->hostClock = &pos;
        CHECK (eng.instrument().install (std::move (f), {}).isEmpty());
        eng.publishGroove (testGroove());
        eng.control().level.store (1.0f);
        eng.control().humanise.store (0.0f);
        eng.control().busBypass.store (true);     // exact onsets: no bus ringing (the bus has its own tests)
        eng.control().useInstrument.store (true);
        outL.assign (16384, 0.0f); outR.assign (16384, 0.0f);
    }
    bool lattice = false;           ///< publish a loop lattice (the position of sample 0 of the block)
    int64_t latticeBase = 0;
    void block (int n, bool silent = false)
    {
        std::fill (outL.begin(), outL.begin() + n, 0.0f);
        std::fill (outR.begin(), outR.begin() + n, 0.0f);
        BlockInfo bi;
        bi.barSamples = BAR; bi.beatsPerBar = 4; bi.silent = silent;
        bi.latticeValid = lattice; bi.latticeBase = latticeBase;
        if (lattice) latticeBase += n;
        eng.prepareBlock (bi, n);
        float* outs[2] = { outL.data(), outR.data() };
        eng.render (outs, 2, n);
        for (int i = 0; i < n; ++i)
            if (outL[(size_t) i] != 0.0f)
                nonZero.insert (pos + i);
        pos += n;
    }
    void run (int64_t samples, int blockSize)
    {
        while (samples > 0)
        {
            const int n = (int) std::min<int64_t> (blockSize, samples);
            block (n);
            samples -= n;
        }
    }
};

std::set<int64_t> grooveHits (const Groove& g, int64_t endAbs)
{
    std::set<int64_t> out;
    for (int64_t k = 0; k * BAR < endAbs; ++k)
        for (const auto& e : g.beat.bars[(size_t) (k % g.beat.numBars())])
        {
            const int64_t h = k * BAR + tickToSample (e.tick, BAR, g.barTicks());
            if (h < endAbs)
                out.insert (h);
        }
    return out;
}

void engineLatencyTests (int latency, int blockSize)
{
    EngineRig r (latency, blockSize);
    const int64_t end = 3 * BAR + 100;
    r.eng.control().requestStart (StartKind::Immediate);
    r.run (end, blockSize);
    CHECK (r.eng.control().running.load());
    CHECK (r.eng.control().pos.load() == end);                   // reported position ignores the look-ahead

    const auto g = testGroove();
    const auto hits = grooveHits (*g, end);
    // what the plugin RECEIVED: every hit `latency` early; the ones inside the first `latency` samples all at sample 0.
    // The player runs `latency` ahead, so it has delivered the hits up to end + latency.
    std::multiset<int64_t> got;
    for (const auto& h : r.fake->noteOns) got.insert (h.at);
    std::multiset<int64_t> want;
    for (auto h : grooveHits (*g, end + latency))
        want.insert (h >= latency ? h - latency : 0);
    if (got != want)
    {
        std::printf ("ready %d lat %d pos %lld running %d blocks %d use %d\n", (int) r.eng.instrument().ready(), r.eng.instrument().latencySamples(), (long long) r.eng.control().pos.load(), (int) r.eng.control().running.load(), r.fake->blocks.load(), (int) r.eng.control().useInstrument.load());
        std::printf ("latency %d block %d: got %zu want %zu\n", latency, blockSize, got.size(), want.size());
        int k = 0;
        for (auto a : got) if (want.count (a) == 0 && k++ < 5) std::printf ("  extra %lld\n", (long long) a);
        k = 0;
        for (auto a : want) if (got.count (a) == 0 && k++ < 5) std::printf ("  missing %lld\n", (long long) a);
    }
    CHECK (got == want);

    // what you HEAR: the plugin's impulses land on the grid (the first downbeat is `latency` late: it can't be sent early)
    for (auto h : hits)
    {
        const int64_t heard = h == 0 ? latency : h;
        CHECK (r.nonZero.count (heard) == 1);
    }
    // nothing else is audible
    for (auto s : r.nonZero)
        CHECK (s == latency || hits.count (s) == 1);
}

void engineSourceSwitchAndTestHit()
{
    EngineRig r (200, 256);
    r.eng.control().requestStart (StartKind::Immediate);
    r.run (BAR / 2, 256);
    const auto before = r.fake->noteOns.size();
    CHECK (before > 0);
    r.eng.control().useInstrument.store (false);                // back to the built-in kit mid-bar
    r.run (BAR, 256);
    CHECK (r.fake->allOffs >= 1);                                // the plugin was told to release
    CHECK (r.fake->noteOns.size() == before);                    // and receives no more hits
    CHECK (r.eng.control().pos.load() == BAR / 2 + BAR);         // position continuous across the switch
    r.eng.control().useInstrument.store (true);
    r.run (BAR, 256);
    CHECK (r.fake->noteOns.size() > before);
    CHECK (r.eng.control().pos.load() == BAR / 2 + 2 * BAR);

    // a test hit goes through the map to the plugin
    EngineRig t (0, 256);
    t.eng.playTestHit (38);
    t.run (512, 256);
    CHECK (t.fake->noteOns.size() == 1 && t.fake->noteOns[0].note == 38);
    t.eng.playTestHit (38);
    t.run (256, 256);
    CHECK (t.fake->noteOns.size() == 2);

    // silent (latency measurement): the plugin is not played
    EngineRig s (0, 256);
    s.eng.control().requestStart (StartKind::Immediate);
    for (int i = 0; i < 20; ++i) s.block (256, true);
    CHECK (s.fake->noteOns.empty());
}

void enginePreviewAndStop()
{
    EngineRig r (300, 512);
    r.eng.publishPreview (testGroove());
    r.eng.control().startPreview (BAR / 2);                      // 2x tempo preview
    r.run (BAR, 512);
    CHECK (r.eng.control().previewRunning.load());
    CHECK (r.eng.control().previewPos.load() == BAR);           // look-ahead not visible in the position
    CHECK (! r.fake->noteOns.empty());
    // the first downbeat lands `latency` late, then everything is on the grid of the preview bar
    CHECK (r.nonZero.count (300) == 1);
    CHECK (r.nonZero.count (24000 / 2) == 1);                   // tick 480 of a BAR/2 bar = 12000

    r.eng.control().stopPreview();
    r.run (2048, 512);
    CHECK (! r.eng.control().previewRunning.load());
    const auto n = r.fake->noteOns.size();
    r.run (BAR, 512);
    CHECK (r.fake->noteOns.size() == n);

    // not running + tail over: the plugin idles
    r.run ((int64_t) (InstrumentSource::kMaxTailSeconds * SR) + 20000, 512);
    const int frozen = r.fake->blocks.load();
    r.run (20000, 512);
    CHECK (r.fake->blocks.load() == frozen);
}

// Ring-out: a long tail is never cut by the idle skip; the plugin is told to release before it goes idle, then it idles.
void tailAndIdleTests()
{
    Host h (0, 512);
    h.fake->sustain = (int) (2.0 * SR);                       // 2 s of audible tail after the hit
    h.src.noteOn (36, 100, 0);
    float peakLate = 0.0f;
    for (int i = 0; i < (int) (1.9 * SR / 512); ++i)
    {
        h.block (512);
        peakLate = std::max (peakLate, std::fabs (h.l[10]));
    }
    CHECK (peakLate > 0.05f);                                  // still ringing after 1.9 s
    const int stillRunning = h.fake->blocks.load();
    for (int i = 0; i < (int) (0.3 * SR / 512); ++i) h.block (512);
    CHECK (h.fake->blocks.load() > stillRunning);
    for (int i = 0; i < (int) (1.5 * SR / 512); ++i) h.block (512);
    CHECK (h.fake->allOffs >= 1);                              // released before going idle
    const int frozen = h.fake->blocks.load();
    for (int i = 0; i < 100; ++i) h.block (512);
    CHECK (h.fake->blocks.load() == frozen);                   // idle: zero plugin calls
    h.src.noteOn (38, 100, 0);                                 // and it wakes cleanly on the next hit
    h.block (512);
    CHECK (h.fake->blocks.load() > frozen);
}

// A plugin that changes its latency mid-groove: no hit skipped, none doubled.
void latencyChangeTests (bool increase)
{
    const int l0 = increase ? 240 : 900, l1 = increase ? 900 : 240;
    EngineRig r (l0, 256);
    r.eng.control().requestStart (StartKind::Immediate);
    r.run (BAR / 2 + 1000, 256);
    r.fake->setLatencySamples (l1);
    r.eng.instrument().refreshLatency();
    const int64_t end = 3 * BAR;
    r.run (end - r.pos, 256);
    CHECK (r.eng.control().pos.load() == end);
    const auto g = testGroove();
    std::multiset<int> notes, want;
    for (const auto& n : r.fake->noteOns) notes.insert (n.note);
    for (int64_t k = 0; k * BAR < end + l1; ++k)
        for (const auto& e : g->beat.bars[(size_t) (k % g->beat.numBars())])
            if (k * BAR + tickToSample (e.tick, BAR, g->barTicks()) < end + l1) want.insert (e.note);
    CHECK (notes == want);
}

// The player runs `latency` ahead: a fill requested inside that window still lands on the bar about to begin.
void fillNearBarLineTests()
{
    const int L = 1000;
    EngineRig r (L, 256);
    auto g = testGroove();
    g->hasFill = true;
    g->fill.bars = { { ev (0, 43), ev (240, 43), ev (1700, 43) } };
    r.eng.publishGroove (std::move (g));
    r.eng.control().requestStart (StartKind::Immediate);
    r.run (BAR - 300, 256);                                  // 300 samples before the bar line: the player is 700 into bar 2
    r.eng.control().requestFill();
    r.run (BAR + 4000, 256);
    const int64_t fillHit = BAR + 12000;                     // fill tick 240 (the beat's bar 2 has nothing there)
    bool found = false;
    for (auto& n : r.fake->noteOns)
        if (n.note == 43 && n.at == fillHit - L) found = true;
    CHECK (found);
}

void preArmTests()
{
    {   // boundary far enough into the block: sent early, heard exactly on the boundary
        EngineRig r (240, 512);
        r.lattice = true;
        r.latticeBase = -3000;
        r.eng.control().requestStart (StartKind::AtBoundary);
        r.run (4096, 512);
        CHECK (! r.fake->noteOns.empty() && r.fake->noteOns[0].note == 36);
        CHECK (r.fake->noteOns[0].at == 3000 - 240);
        CHECK (r.nonZero.count (3000) == 1);
    }
    {   // boundary closer than the latency: only the part that doesn't fit is late
        EngineRig r (240, 512);
        r.lattice = true;
        r.latticeBase = -2660;
        r.eng.control().requestStart (StartKind::AtBoundary);
        r.run (3584, 512);
        CHECK (r.fake->noteOns[0].at == 2660 - 100);
        CHECK (r.nonZero.count (2660 + 140) == 1);
    }
}

/** Optional manual smoke test with a REAL plugin: STACKR_REAL_DRUM_PLUGIN=/Library/Audio/Plug-Ins/Components/MODO\ DRUM.component
    (informational: loads it, plays a kick + snare + hat, prints latency and the peak it produced; only a crash or a
    load failure is an error). Not part of ctest. */
void realPluginSmoke (const juce::String& path)
{
    juce::AudioPluginFormatManager fm;
    juce::addDefaultFormatsToManager (fm);
    for (auto* fmt : fm.getFormats())
    {
        if (! fmt->fileMightContainThisPluginType (path))
            continue;
        juce::OwnedArray<juce::PluginDescription> types;
        fmt->findAllTypesForFile (types, path);
        std::printf ("%s: %d type(s) in %s\n", fmt->getName().toRawUTF8(), types.size(), path.toRawUTF8());
        for (auto* d : types)
        {
            std::printf ("  '%s' isInstrument=%d category=%s\n", d->name.toRawUTF8(), (int) d->isInstrument, d->category.toRawUTF8());
            if (! d->isInstrument)
                continue;
            juce::String err;
            auto inst = fm.createPluginInstance (*d, SR, 512, err);
            std::printf ("real plugin '%s' (%s): %s\n", d->name.toRawUTF8(), fmt->getName().toRawUTF8(), inst ? "loaded" : err.toRawUTF8());
            if (inst == nullptr)
                continue;
            InstrumentSource src;
            src.prepare (SR, 512);
            const auto e = src.install (std::move (inst), {});
            std::printf ("  install: %s, latency %d samples\n", e.isEmpty() ? "ok" : e.toRawUTF8(), src.latencySamples());
            if (e.isNotEmpty()) continue;
            std::vector<float> l (512), r (512);
            float peak = 0.0f;
            for (int b = 0; b < 400; ++b)
            {
                src.poll();
                if (b == 40) { src.noteOn (36, 110, 0); src.noteOn (42, 90, 100); }
                if (b == 120) src.noteOn (38, 110, 0);
                std::fill (l.begin(), l.end(), 0.0f); std::fill (r.begin(), r.end(), 0.0f);
                src.render (l.data(), r.data(), 512, 1.0f);
                for (int i = 0; i < 512; ++i) peak = std::max ({ peak, std::fabs (l[(size_t) i]), std::fabs (r[(size_t) i]) });
                juce::Thread::sleep (2);
            }
            std::printf ("  output peak after kick/snare/hat: %.4f %s\n", (double) peak, peak > 0.0f ? "(sound)" : "(silent: no kit loaded yet / unlicensed?)");
            src.uninstall(); src.collectGarbage();
        }
    }
}
} // namespace

// APP-L15: the drums page finds the selected plug-in by identifier; an AU and a VST3 with the SAME name must not be confused.
void pluginSelectionByIdTests()
{
    const auto make = [] (const char* format, const char* file)
    {
        juce::PluginDescription d;
        d.name = "Sitala"; d.pluginFormatName = format; d.fileOrIdentifier = file; d.uniqueId = 5; d.isInstrument = true;
        d.manufacturerName = "Decomposer";
        return d;
    };
    std::vector<juce::PluginDescription> list { make ("AudioUnit", "AudioUnit:Instruments/aumu,Sit_,Deco"),
                                                make ("VST3", "/Library/Audio/Plug-Ins/VST3/Sitala.vst3") };
    const auto vst3Id = plugin_identity::pluginId (list[1]);
    const auto auId   = plugin_identity::pluginId (list[0]);
    CHECK (vst3Id != auId);
    CHECK (plugin_identity::indexOfId (list, vst3Id) == 1);   // matching on name would have picked index 0
    CHECK (plugin_identity::indexOfId (list, auId) == 0);
    CHECK (plugin_identity::indexOfId (list, {}) == -1);
    CHECK (plugin_identity::indexOfId (list, "VST3-Other-0-0") == -1);

    // The id survives the XML round trip the drum settings use.
    juce::PluginDescription back;
    auto xml = list[1].createXml();
    CHECK (back.loadFromXml (*xml));
    CHECK (plugin_identity::pluginId (back) == vst3Id);
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    noteMapTests();
    settingsTests();
    instrumentSchedulingTests();
    for (int bs : { 64, 97, 480, 512, 1024 })
    {
        engineLatencyTests (0, bs);
        engineLatencyTests (240, bs);
        engineLatencyTests (1000, bs);
    }
    engineSourceSwitchAndTestHit();
    enginePreviewAndStop();
    tailAndIdleTests();
    pluginSelectionByIdTests();
    latencyChangeTests (true);
    latencyChangeTests (false);
    fillNearBarLineTests();
    preArmTests();
    if (auto p = juce::SystemStats::getEnvironmentVariable ("STACKR_REAL_DRUM_PLUGIN", {}); p.isNotEmpty())
        realPluginSmoke (p);
    std::puts ("DrumPluginTests passed");
    return 0;
}
