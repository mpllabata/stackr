#include "Fonts.h"
#include "StackrFontData.h"

namespace miggy::deck
{

namespace
{
    struct Cache
    {
        juce::Typeface::Ptr barlow[4], condensed[3], mono[2];
        Cache()
        {
            auto load = [] (const char* d, int n) { return juce::Typeface::createSystemTypefaceFor (d, (size_t) n); };
            namespace B = StackrFontData;
            barlow[0] = load (B::BarlowRegular_ttf,  B::BarlowRegular_ttfSize);
            barlow[1] = load (B::BarlowMedium_ttf,   B::BarlowMedium_ttfSize);
            barlow[2] = load (B::BarlowSemiBold_ttf, B::BarlowSemiBold_ttfSize);
            barlow[3] = load (B::BarlowBold_ttf,     B::BarlowBold_ttfSize);
            condensed[0] = load (B::BarlowCondensedMedium_ttf,   B::BarlowCondensedMedium_ttfSize);
            condensed[1] = load (B::BarlowCondensedSemiBold_ttf, B::BarlowCondensedSemiBold_ttfSize);
            condensed[2] = load (B::BarlowCondensedBold_ttf,     B::BarlowCondensedBold_ttfSize);
            mono[0] = load (B::JetBrainsMonoMedium_ttf, B::JetBrainsMonoMedium_ttfSize);
            mono[1] = load (B::JetBrainsMonoBold_ttf,   B::JetBrainsMonoBold_ttfSize);
        }
    };

    Cache& cache() { static Cache c; return c; }
}

void Fonts::registerAll() { (void) cache(); }

juce::Font Fonts::make (Face face, float px, int weight, float trackingPx)
{
    auto& c = cache();
    juce::Typeface::Ptr tf;
    switch (face)
    {
        case Face::Barlow:
            tf = c.barlow[weight >= 700 ? 3 : weight >= 600 ? 2 : weight >= 500 ? 1 : 0];
            break;
        case Face::BarlowCondensed:
            tf = c.condensed[weight >= 700 ? 2 : weight >= 600 ? 1 : 0];
            break;
        case Face::JetBrainsMono:
            tf = c.mono[weight >= 700 ? 1 : 0];
            break;
    }

    auto opts = juce::FontOptions (tf).withPointHeight (px);
    if (trackingPx != 0.0f && px > 0.0f)
        opts = opts.withKerningFactor (trackingPx / px);
    return juce::Font (opts);
}

} // namespace miggy::deck
