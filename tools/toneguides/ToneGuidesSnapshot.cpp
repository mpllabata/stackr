// Dev tool (not a test): renders the Tone guides page off-screen to PNG. Usage: ToneGuidesSnapshot <out-dir> [width height]
#include "../../Source/UI/ToneGuidesPage.h"
#include "../../Source/UI/MiggyLookAndFeel.h"

#include <cstdio>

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
        {
            ToneGuidesPage page;
            page.setSize (w, h);
            page.setVisible (true);
            auto save = [&] (const char* name)
            {
                auto img = page.createComponentSnapshot (page.getLocalBounds(), true, 1.5f);
                juce::PNGImageFormat png;
                juce::FileOutputStream out (outDir.getChildFile (name));
                out.setPosition (0);
                out.truncate();
                png.writeImageToStream (img, out);
                std::printf ("wrote %s\n", name);
            };
            save ("guides-all.png");
            auto g = toneguides::loadBundled();
            std::printf ("%d guides\n", (int) g.size());
            std::vector<toneguides::Guide> some;
            for (auto& x : g)
                if (x.artist.startsWith ("Pink"))
                    some.push_back (x);
            page.setGuides (some);
            save ("guides-floyd.png");
        }
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    }
    return 0;
}
