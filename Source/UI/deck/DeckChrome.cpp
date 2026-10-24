#include "DeckChrome.h"
#include "../../Audio/TempoGrid.h"

namespace miggy::deck
{

namespace th = miggy::theme;

//==============================================================================
DeckHeader::DeckHeader()
    : wordFont (Fonts::make (Face::BarlowCondensed, 30.0f, 700, 3.0f)),
      subFont (Fonts::make (Face::Barlow, 13.0f, 400)),
      labelFont (Fonts::make (Face::Barlow, 12.0f, 400, 1.5f)),
      bigMono (Fonts::make (Face::JetBrainsMono, 30.0f, 700)),
      midMono (Fonts::make (Face::JetBrainsMono, 20.0f, 700)),
      smallMono (Fonts::make (Face::JetBrainsMono, 13.0f, 500))
{
    setOpaque (true);
}

void DeckHeader::setView (const View& v)
{
    if (v == view)
        return;
    const bool dots = v.beatsPerBar != view.beatsPerBar || v.compound != view.compound;
    view = v;
    bpmText = v.bpm > 0.0 ? (std::abs (v.bpm - std::round (v.bpm)) < 0.05 ? juce::String ((int) std::round (v.bpm))
                                                                         : juce::String (v.bpm, 1))
                          : juce::String ("Free");
    if (dots)
        resized();
    repaint();
}

void DeckHeader::setPosition (bool valid, bool ci, long long b, int bt)
{
    if (valid == posValid && ci == countIn && b == bar && bt == beat)
        return;
    const bool beatChanged = bt != beat || valid != posValid;
    const int old = beat;
    posValid = valid; countIn = ci; bar = b; beat = bt;

    barBeatText = valid ? (ci ? juce::String ("C") : juce::String (b)) + "." + juce::String (bt + 1) : juce::String ("-.-");
    repaint (barBeatBlock);

    if (beatChanged)
    {
        const double now = FrameClock::now();
        if (old >= 0 && old < (int) dotMix.size())
            dotMix[(size_t) old].setTarget (0.0f, now, 0.18);
        if (valid && bt >= 0 && bt < (int) dotMix.size())
            dotMix[(size_t) bt].setTarget (1.0f, now, 0.06);
        repaint (dotsBlock);
    }
}

void DeckHeader::frame (double now)
{
    bool moved = false;
    for (auto& d : dotMix)
        moved |= d.update (now);
    if (moved)
        repaint (dotsBlock);
}

void DeckHeader::resized()
{
    const int w = getWidth();
    wordmark = { 32, 15, 260, 54 };

    const int n = juce::jlimit (1, (int) dotMix.size(), view.beatsPerBar);
    const int dotsW = n * 12 + (n - 1) * 4;
    dotsBlock = { w - 32 - dotsW, (height - 12) / 2 - 1, dotsW, 14 };
    dotsBlock = dotsBlock.expanded (2, 2);
    const int dotsX = w - 32 - dotsW;

    barBeatBlock = { dotsX - 28 - 110, 18, 110, 48 };
    dividerRect = { (float) (barBeatBlock.getX() - 28 - 1), (float) (height - 40) / 2.0f - 1.0f, 1.0f, 40.0f };
    tempoBlock = { (int) dividerRect.getX() - 28 - 130, 18, 130, 48 };
    extras = { wordmark.getRight() + 16, 0, juce::jmax (0, tempoBlock.getX() - 28 - (wordmark.getRight() + 16)), height };
}

void DeckHeader::paint (juce::Graphics& g)
{
    g.fillAll (th::bgApp);
    g.setColour (th::lineHairline);
    g.fillRect (0, height - 1, getWidth(), 1);

    // wordmark column
    g.setColour (th::fgPrimary);
    g.setFont (wordFont);
    g.drawText ("STACKR", wordmark.withHeight (36), juce::Justification::centredLeft, false);
    g.setColour (th::fgSecondary);
    g.setFont (subFont);
    g.drawText (view.subtitle, wordmark.withTrimmedTop (38).withHeight (16), juce::Justification::centredLeft, true);

    // TEMPO block (right aligned)
    if (hotTempo)
    {
        g.setColour (th::bgBlock);
        g.fillRoundedRectangle (tempoBlock.expanded (10, 4).toFloat(), 8.0f);
    }
    g.setColour (th::fgSecondary);
    g.setFont (labelFont);
    g.drawText ("TEMPO", tempoBlock.withHeight (16), juce::Justification::centredRight, false);

    {
        const juce::String tail = juce::String (juce::CharPointer_UTF8 ("BPM \xC2\xB7 ")) + juce::String (tempo::signatureText (juce::jlimit (1, 16, view.beatsPerBar), view.compound));
        const float wTail = view.bpm > 0.0 ? smallMono.getStringWidthFloat (tail) : 0.0f;
        const float wBpm = midMono.getStringWidthFloat (bpmText + (view.bpm > 0.0 ? " " : ""));
        auto row = tempoBlock.withTrimmedTop (18).withHeight (28).toFloat();
        g.setColour (th::fgSecondary);
        g.setFont (smallMono);
        if (view.bpm > 0.0)
            g.drawText (tail, row.withLeft (row.getRight() - wTail), juce::Justification::centredRight, false);
        g.setColour (th::fgPrimary);
        g.setFont (midMono);
        g.drawText (bpmText, row.withRight (row.getRight() - wTail).withLeft (row.getRight() - wTail - wBpm), juce::Justification::centredLeft, false);
    }

    g.setColour (th::lineHairline);
    g.fillRect (dividerRect);

    // BAR . BEAT
    g.setColour (th::fgSecondary);
    g.setFont (labelFont);
    g.drawText (juce::String (juce::CharPointer_UTF8 ("BAR \xC2\xB7 BEAT")), barBeatBlock.withHeight (16), juce::Justification::centredRight, false);
    g.setColour (posValid ? th::statePlay : th::fgDisabled);
    g.setFont (bigMono);
    g.drawText (barBeatText, barBeatBlock.withTrimmedTop (16), juce::Justification::centredRight, false);

    // beat dots
    {
        const int n = juce::jlimit (1, (int) dotMix.size(), view.beatsPerBar);
        auto r = dotsBlock.reduced (2).toFloat();
        for (int i = 0; i < n; ++i)
        {
            const auto on = i == 0 ? th::stateRec : th::statePlay;
            g.setColour (th::lineHairline.interpolatedWith (on, dotMix[(size_t) i].value()));
            g.fillEllipse (r.getX() + (float) i * 16.0f, r.getY(), 12.0f, 12.0f);
        }
    }
}

void DeckHeader::mouseMove (const juce::MouseEvent& e)
{
    const bool h = tempoBlock.expanded (10, 6).contains (e.getPosition());
    if (h == hotTempo)
        return;
    hotTempo = h;
    setMouseCursor (h ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    repaint (tempoBlock.expanded (12, 6));
}

void DeckHeader::mouseExit (const juce::MouseEvent&)
{
    if (hotTempo)
    {
        hotTempo = false;
        repaint (tempoBlock.expanded (12, 6));
    }
}

void DeckHeader::mouseUp (const juce::MouseEvent& e)
{
    if (! e.mouseWasDraggedSinceMouseDown() && tempoBlock.expanded (10, 6).contains (e.getPosition()) && onTempoClicked)
        onTempoClicked();
}

//==============================================================================
DeckFooter::DeckFooter()
    : labelFont (Fonts::make (Face::Barlow, 12.0f, 400, 1.5f)),
      nameFont (Fonts::make (Face::BarlowCondensed, 26.0f, 600)),
      hintFont (Fonts::make (Face::Barlow, 13.0f, 400))
{
    setOpaque (true);
    prevButton.setTooltip ("Previous tone");
    nextButton.setTooltip ("Next tone");
    clickButton.setTooltip ("Metronome click on / off");
    prevButton.onClick = [this] { if (onPrevTone) onPrevTone(); };
    nextButton.onClick = [this] { if (onNextTone) onNextTone(); };
    clickButton.onClick = [this] { if (onToggleClick) onToggleClick(); };
    addAndMakeVisible (prevButton);
    addAndMakeVisible (nextButton);
    addAndMakeVisible (clickButton);
}

void DeckFooter::setView (const View& v)
{
    if (v == view)
        return;
    view = v;
    clickButton.setToggleState (v.clickOn, juce::dontSendNotification);
    repaint();
}

void DeckFooter::resized()
{
    const int cy = height / 2;
    int x = 32;
    prevButton.setBounds (x, cy - 22, 44, 44);
    x += 44 + 20;
    toneBlock = { x, cy - 28, 220, 56 };
    x += 220 + 20;
    nextButton.setBounds (x, cy - 22, 44, 44);
    x += 44 + 20;

    const int clickW = clickButton.getBestWidth();
    clickButton.setBounds (getWidth() - 32 - clickW, cy - 22, clickW, 44);
    const int right = clickButton.getX() - 20;

    const int hintW = juce::jmin (520, juce::jmax (0, right - x - 170));
    hintArea = hintW > 260 ? juce::Rectangle<int> (right - hintW, cy - 21, hintW, 42) : juce::Rectangle<int>();
    const int ctrlRight = hintArea.isEmpty() ? right : hintArea.getX() - 20;
    controls = { x, 0, juce::jmax (0, ctrlRight - x), height };
}

void DeckFooter::paint (juce::Graphics& g)
{
    g.fillAll (th::bgSidebar);
    g.setColour (th::lineHairline);
    g.fillRect (0, 0, getWidth(), 1);

    if (hotTone)
    {
        g.setColour (th::bgBlock);
        g.fillRoundedRectangle (toneBlock.expanded (8, 0).toFloat(), 8.0f);
    }
    g.setColour (th::fgSecondary);
    g.setFont (labelFont);
    g.drawText (view.toneLabel, toneBlock.withHeight (16), juce::Justification::centredLeft, true);
    g.setColour (th::fgPrimary);
    g.setFont (nameFont);
    g.drawText (view.toneName, toneBlock.withTrimmedTop (18), juce::Justification::centredLeft, true);

    if (! hintArea.isEmpty())
    {
        g.setColour (th::fgSecondary);
        g.setFont (hintFont);
        g.drawText (view.hintLine1, hintArea.withHeight (21), juce::Justification::centredRight, true);
        g.drawText (view.hintLine2, hintArea.withTrimmedTop (21), juce::Justification::centredRight, true);
    }
}

void DeckFooter::mouseMove (const juce::MouseEvent& e)
{
    const bool h = toneBlock.expanded (8, 0).contains (e.getPosition());
    if (h == hotTone)
        return;
    hotTone = h;
    setMouseCursor (h ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    repaint (toneBlock.expanded (10, 2));
}

void DeckFooter::mouseExit (const juce::MouseEvent&)
{
    if (hotTone)
    {
        hotTone = false;
        repaint (toneBlock.expanded (10, 2));
    }
}

void DeckFooter::mouseUp (const juce::MouseEvent& e)
{
    if (! e.mouseWasDraggedSinceMouseDown() && toneBlock.expanded (8, 0).contains (e.getPosition()) && onToneNameClicked)
        onToneNameClicked();
}

} // namespace miggy::deck
