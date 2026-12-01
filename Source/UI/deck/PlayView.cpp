#include "PlayView.h"
#include "Perf.h"
#include <cstdio>
#include <cstdlib>

namespace miggy::deck
{

PlayView::PlayView()
    : vblank (this, [this] (double ts) { tick (ts); })
{
    setOpaque (true);
    addAndMakeVisible (groups);
    addAndMakeVisible (header);
    addAndMakeVisible (footer);
    #if JUCE_DEBUG   // APP-L10: the frame-cost probe env var is Debug-only
    Perf::enabled = std::getenv ("STACKR_PERF") != nullptr;
#endif
}

PlayView::~PlayView() = default;

void PlayView::setSlots (const Slots& s)
{
    slots = s;
    resized();
}

void PlayView::setTempoDrawerOpen (bool open)
{
    tempoOpen = open;
    resized();
}

void PlayView::setToneDrawerOpen (bool open)
{
    toneOpen = open;
    resized();
}

void PlayView::resized()
{
    auto r = getLocalBounds();
    header.setBounds (r.removeFromTop (DeckHeader::height));
    footer.setBounds (r.removeFromBottom (DeckFooter::height));

    if (slots.tempoStrip != nullptr)
    {
        slots.tempoStrip->setVisible (tempoOpen);
        if (tempoOpen)
            slots.tempoStrip->setBounds (r.removeFromTop (44 + 8).reduced (32, 4));
    }
    if (slots.toneStrip != nullptr)
    {
        slots.toneStrip->setVisible (toneOpen);
        if (toneOpen)
            slots.toneStrip->setBounds (r.removeFromBottom (34 + 8).reduced (32, 4));
    }
    groups.setBounds (r);

    // ---- header extras: FILE, glitch LED, latency (right to left); only while the Play page is up
    if (isVisible())
    {
        auto ex = header.getExtrasArea().translated (header.getX(), header.getY());
        int x = ex.getRight();
        auto place = [&] (juce::Component* c, int w, int h)
        {
            if (c == nullptr)
                return;
            if (c->getParentComponent() != this)
                addAndMakeVisible (c);
            c->setBounds (x - w, header.getY() + (DeckHeader::height - h) / 2, w, h);
            x -= w + 12;
            c->toFront (false);
        };
        place (slots.fileButton, 52, 28);
        place (slots.glitch, 14, 14);
        place (slots.drum, 196, 36);
        if (slots.latency != nullptr)
        {
            const bool fits = x - 140 > ex.getX();
            slots.latency->setVisible (fits);
            if (fits)
                place (slots.latency, 140, 28);
        }
    }

    // ---- footer controls: input meter + two gain knobs
    {
        auto area = footer.getControlsArea().translated (footer.getX(), footer.getY());
        const int meterW = 18, knobW = 64, knobH = 72, gap = 10;
        const int need = meterW + gap + knobW + 6 + knobW;
        const bool fits = area.getWidth() >= need;
        for (auto* c : { slots.inputMeter, slots.inputGain, slots.monitorGain })
            if (c != nullptr)
                c->setVisible (fits);
        if (fits)
        {
            int x = area.getX();
            const int cy = area.getCentreY();
            if (slots.inputMeter != nullptr) slots.inputMeter->setBounds (x, cy - 22, meterW, 44);
            x += meterW + gap;
            if (slots.inputGain != nullptr) slots.inputGain->setBounds (x, cy - knobH / 2, knobW, knobH);
            x += knobW + 6;
            if (slots.monitorGain != nullptr) slots.monitorGain->setBounds (x, cy - knobH / 2, knobW, knobH);
        }
    }
}

//==============================================================================
void PlayView::tick (double ts)
{
    if (! isShowing())
        return;

    FrameClock::set (ts);
    Perf::Scope perf (Perf::frameUs, Perf::frameMaxUs, Perf::frames);

    if (Perf::enabled && lastTs > 0.0 && ts - lastTs > 0.0255)     // > 1.5 frames at 60 Hz
        ++Perf::lateFrames;
    lastTs = ts;

    header.frame (ts);
    groups.frame (ts);
    if (onFrame)
        onFrame (ts);

    if (Perf::enabled)
        reportPerf (ts);
}

void PlayView::reportPerf (double ts)
{
    if (lastReport == 0.0)
        lastReport = ts;
    if (ts - lastReport < 5.0)
        return;
    lastReport = ts;
    if (Perf::frames > 0)
        std::fprintf (stderr, "[deck-perf] %ld frames  tick avg %.1f us max %.1f us | %ld lane/block paints avg %.1f us max %.1f us | late frames %ld\n",
                      Perf::frames, Perf::frameUs / (double) Perf::frames, Perf::frameMaxUs,
                      Perf::paints, Perf::paints > 0 ? Perf::paintUs / (double) Perf::paints : 0.0, Perf::paintMaxUs,
                      Perf::lateFrames);
    Perf::reset();
}

} // namespace miggy::deck
