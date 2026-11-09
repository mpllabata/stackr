// Tone guides: JSON parse robustness + sanity of the shipped Assets/ToneGuides/guides.json. Plain asserts.

#include "ToneGuides/ToneGuides.h"

#include <cassert>
#include <cstdio>

using namespace toneguides;

static void testGarbage()
{
    for (const char* s : { "", "   ", "not json", "{", "[1,2,3]", "{\"guides\":5}", "null", "{\"guides\":[null,7,\"x\",{}]}",
                           "{\"guides\":[{\"artist\":\"A\"}]}" })
    {
        juce::StringArray problems;
        assert (parse (s, &problems).empty());
        assert (! problems.isEmpty());
        assert (parse (s).empty());     // also fine without a problems sink
    }
}

static void testTolerant()
{
    // Minimal guide: only artist + sound; wrong-typed optional fields are ignored, unknown fields too.
    auto v = parse (R"({"guides":[{"artist":"Mac","sound":"Chorus","tags":["Clean",3,"INDIE"],"grChain":[{"component":"Ensemble"},{"settings":"x"},5,
                      {"component":"Jazz Amp","settings":"Vol 5","note":7}],"sources":"oops","suggested":"yes","extra":{"a":1},"playingTips":12}]})");
    assert (v.size() == 1);
    assert (v[0].tags.size() == 2 && v[0].hasTag ("clean") && v[0].hasTag ("indie"));
    assert (v[0].chain.size() == 2);                       // block without a component and non-objects dropped
    assert (v[0].chain[0].component == "Ensemble" && v[0].chain[0].settings.isEmpty());
    assert (v[0].chain[1].note.isEmpty());
    assert (v[0].sources.isEmpty() && v[0].playingTips.isEmpty());
    assert (v[0].id.isNotEmpty());
    assert (v[0].toneName().startsWith ("Mac"));

    // Bare array, sound falls back to songs, a bad entry between good ones does not stop the rest.
    juce::StringArray problems;
    auto w = parse (R"([{"artist":"A","songs":"Song"},42,{"artist":"B","sound":"S"}])", &problems);
    assert (w.size() == 2 && w[0].sound == "Song" && w[1].artist == "B");
    assert (problems.size() == 1);
    assert (artistsOf (w).size() == 2);
}

static void testSearch()
{
    auto v = parse (R"([{"artist":"Pink Floyd","sound":"Numb","songs":"Comfortably Numb","era":"1979","tags":["lead"],
                        "grChain":[{"component":"Big Fuzz"}]}])");
    assert (v.size() == 1);
    assert (v[0].matches (""));
    assert (v[0].matches ("floyd") && v[0].matches ("COMFORT") && v[0].matches ("1979") && v[0].matches ("big fuzz") && v[0].matches ("lead"));
    assert (! v[0].matches ("hendrix"));
}

static void testShippedFile()
{
    juce::File f (STACKR_TONEGUIDES_FILE);
    assert (f.existsAsFile());
    juce::StringArray problems;
    auto guides = parse (f.loadFileAsString(), &problems);
    assert (problems.isEmpty());
    assert (guides.size() >= 15);

    // The artists the user asked for must all be present.
    auto artists = artistsOf (guides).joinIntoString ("|");
    for (const char* a : { "Mac DeMarco", "Dire Straits", "Pink Floyd", "The Strokes", "Eric Clapton", "Bee Gees", "Jimi Hendrix" })
        assert (artists.containsIgnoreCase (a));

    juce::StringArray ids;
    for (const auto& g : guides)
    {
        assert (! ids.contains (g.id));
        ids.add (g.id);
        assert (g.originalGear.isNotEmpty() && g.playingTips.isNotEmpty() && g.guitarYouOwn.isNotEmpty());
        assert (! g.chain.empty() && g.chain.size() <= 8);
        assert (! g.sources.isEmpty());
        assert (! g.tags.isEmpty());
        for (const auto& b : g.chain)
            assert (b.settings.isNotEmpty());
        // signal order: wah / fuzz / drive / booster / compressor never come after the amp
        int ampAt = -1;
        for (size_t i = 0; i < g.chain.size(); ++i)
            if (ampAt < 0 && isAmpComponent (g.chain[i].component))
                ampAt = (int) i;
        assert (ampAt >= 0);
        for (size_t i = 0; i < g.chain.size(); ++i)
            if (isPreAmpComponent (g.chain[i].component))
                assert ((int) i < ampAt);
        // every guide ends in a cabinet block
        assert (g.chain.back().component.containsIgnoreCase ("Cabinet"));
    }
    std::printf ("ToneGuidesTests: %d guides OK\n", (int) guides.size());
}

int main()
{
    testGarbage();
    testTolerant();
    testSearch();
    testShippedFile();
    std::printf ("ToneGuidesTests passed\n");
    return 0;
}
