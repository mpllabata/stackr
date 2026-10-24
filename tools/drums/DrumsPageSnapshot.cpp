// Dev tool (not a test): renders the Drums page off-screen to PNG files so the layout can be checked without a
// window server session or audio hardware.  Usage: DrumsPageSnapshot <out-dir> [width height]
#include "../../Source/UI/DrumsPage.h"
#include "../../Source/Audio/AudioEngine.h"
#include "../../Source/UI/MiggyLookAndFeel.h"

#include <cstdio>

namespace
{
struct FakeHost final : drums::DrumHost
{
    bool locked = false;
    bool tempoLocked() override { return locked; }
    int gridBeatsPerBar() override { return 4; }
    bool gridCompound() override { return false; }
    int64_t gridBarSamples() override { return 96000; }
    double sampleRate() override { return 48000.0; }
    void setDrumTempo (double, int, bool) override {}
    void notice (const juce::String& t) override { std::printf ("notice: %s\n", t.toRawUTF8()); }
};

void save (juce::Component& c, const juce::File& f)
{
    auto img = c.createComponentSnapshot (c.getLocalBounds(), true, 2.0f);
    juce::PNGImageFormat png;
    juce::FileOutputStream out (f);
    out.setPosition (0);
    out.truncate();
    png.writeImageToStream (img, out);
    std::printf ("wrote %s\n", f.getFullPathName().toRawUTF8());
}
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    const juce::File outDir (argc > 1 ? argv[1] : ".");
    outDir.createDirectory();
    const int w = argc > 3 ? juce::String (argv[2]).getIntValue() : 1100;
    const int h = argc > 3 ? juce::String (argv[3]).getIntValue() : 760;

    {
        MiggyLookAndFeel laf;
        juce::LookAndFeel::setDefaultLookAndFeel (&laf);
        auto engine = std::make_unique<AudioEngine>();
        engine->prepareForTesting (48000.0, 512);
        FakeHost host;
        {
            drums::DrumController ctl (*engine, host, nullptr);
            DrumsPage page (ctl);
            page.setSize (w, h);
            page.setVisible (true);
            page.refresh();
            save (page, outDir.getChildFile ("drums-idle.png"));

            ctl.useGroove ("blues-slow-12-8");
            ctl.setFillEvery (8);
            ctl.toggleFavourite ("rock-halftime");
            page.refresh();
            ctl.startPreview ("rock-drive16");
            // emulate a playing preview on the card: run the engine for a while and read its position
            std::vector<float> in (512), l (512), r (512);
            const float* ins[1] = { in.data() };
            float* outs[2] = { l.data(), r.data() };
            for (int i = 0; i < 160; ++i)
                engine->audioDeviceIOCallbackWithContext (ins, 1, outs, 2, 512, {});
            page.refresh();
            save (page, outDir.getChildFile ("drums-preview.png"));
            ctl.stopPreview();
        }
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    }
    return 0;
}
