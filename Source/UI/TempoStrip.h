#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>
#include <functional>
#include <vector>
#include "Theme.h"
#include "../Audio/TempoGrid.h"

//==============================================================================
/**
    TempoStrip - compact transport strip on the Play screen (M8).

    [FREE|SET TEMPO] [-] 120 [+] BPM [TAP] [4/4] [4 BARS /2 x2] [COUNT-IN 1] [CLICK] [level]   ... bar:beat + beat dots

    Hand-drawn, hit-tested chips (stage-sized targets, no child widgets except the BPM text field).
    Pure view: MainComponent owns the state and decides what each callback does (including the
    "locked while loops exist" notice -- callbacks fire even for dimmed chips).
*/
class TempoStrip : public juce::Component,
                   private juce::Label::Listener
{
public:
    static constexpr int preferredHeight = 44;

    struct View
    {
        tempo::Mode mode = tempo::Mode::Free;
        double bpm = 0.0;            ///< 0 = unknown (Free mode, no loop yet)
        int    bars = 0;             ///< bars-per-loop of the master loop, 0 = none
        int    beatsPerBar = 4;
        bool   compound = false;     ///< 6/8, 9/8, 12/8: beats are dotted quarters
        int    countInBars = 1;
        bool   metronomeOn = false;
        float  clickLevel = 0.6f;
        bool   locked = false;       ///< loops exist: mode / BPM / tap / time signature can't change
        bool   posValid = false;
        bool   inCountIn = false;
        int64_t bar = 1;             ///< 1-based
        int    beat = 0;             ///< 0-based
        bool operator== (const View& o) const noexcept
        {
            return mode == o.mode && tempo::same (bpm, o.bpm) && bars == o.bars && beatsPerBar == o.beatsPerBar && compound == o.compound
                && countInBars == o.countInBars && metronomeOn == o.metronomeOn && tempo::same (clickLevel, o.clickLevel)
                && locked == o.locked && posValid == o.posValid && inCountIn == o.inCountIn
                && bar == o.bar && beat == o.beat;
        }
    };

    TempoStrip()
    {
        bpmField.setEditable (false, true, false);   // double-click to type
        bpmField.setJustificationType (juce::Justification::centred);
        bpmField.setFont (miggy::theme::numericFont (18.0f));
        bpmField.setColour (juce::Label::textColourId, miggy::theme::fgPrimary);
        bpmField.setColour (juce::Label::textWhenEditingColourId, miggy::theme::fgPrimary);
        bpmField.setColour (juce::Label::backgroundWhenEditingColourId, miggy::theme::bgLaneElevated);
        bpmField.addListener (this);
        addAndMakeVisible (bpmField);
    }

    void setView (const View& v)
    {
        if (v == view)
            return;
        const bool relayout = v.mode != view.mode || v.bars != view.bars || v.locked != view.locked
                              || v.beatsPerBar != view.beatsPerBar || v.compound != view.compound;
        view = v;
        bpmField.setEditable (false, v.mode == tempo::Mode::SetTempo && ! v.locked, false);
        if (! bpmField.isBeingEdited())
            bpmField.setText (v.bpm > 0.0 ? formatBpm (v.bpm) : juce::String ("--"), juce::dontSendNotification);
        if (relayout)
            resized();
        repaint();
    }

    std::function<void()> onToggleMode, onBpmDown, onBpmUp, onTap, onCycleSignature, onCycleCountIn,
                          onToggleClick, onBarsHalve, onBarsDouble;
    std::function<void (double)> onBpmEntered;
    std::function<void (float)> onLevel;

    static juce::String formatBpm (double bpm)
    {
        return std::abs (bpm - std::round (bpm)) < 0.05 ? juce::String ((int) std::lround (bpm))
                                                         : juce::String (bpm, 1);
    }

    void resized() override
    {
        chips.clear();
        auto area = getLocalBounds().reduced (0, 4);
        const bool setMode = view.mode == tempo::Mode::SetTempo;
        const bool narrow = getWidth() < 700;
        const int gap = 6;

        const auto take = [&] (int w) { auto r = area.removeFromLeft (w); area.removeFromLeft (gap); return r; };
        const auto fits = [&] (int w) { return area.getWidth() >= w + 150; };   // keep room for the position readout

        chips.push_back ({ Chip::Mode, take (setMode ? 96 : 60) });
        const auto minus = take (30);
        bpmRect = take (62);
        const auto plus = take (30);
        if (setMode)
        {
            chips.push_back ({ Chip::BpmDown, minus });
            chips.push_back ({ Chip::BpmUp, plus });
        }
        bpmField.setBounds (bpmRect);
        chips.push_back ({ Chip::Tap, take (48) });
        if (fits (44))
            chips.push_back ({ Chip::Signature, take (44) });
        if (! setMode && view.bars > 0 && fits (110))
        {
            barsRect = take (62);
            chips.push_back ({ Chip::BarsHalve, take (30) });
            chips.push_back ({ Chip::BarsDouble, take (30) });
        }
        else
            barsRect = {};
        if (setMode && fits (narrow ? 70 : 104))
            chips.push_back ({ Chip::CountIn, take (narrow ? 70 : 104) });
        if (fits (64))
            chips.push_back ({ Chip::Click, take (64) });
        if (fits (70))
            chips.push_back ({ Chip::Level, take (70) });
        posRect = area.removeFromRight (std::min (area.getWidth(), 200));
    }

    void paint (juce::Graphics& g) override
    {
        namespace th = miggy::theme;
        const bool setMode = view.mode == tempo::Mode::SetTempo;

        for (const auto& c : chips)
        {
            const bool dim = view.locked && (c.id == Chip::Mode || c.id == Chip::BpmDown || c.id == Chip::BpmUp
                                              || c.id == Chip::Tap || c.id == Chip::Signature || c.id == Chip::CountIn);
            const bool on = (c.id == Chip::Click && view.metronomeOn) || (c.id == Chip::Mode && setMode);
            auto r = c.r.toFloat();

            if (c.id == Chip::Level)
            {
                g.setColour (th::lineHairline);
                g.drawRoundedRectangle (r, th::radius4, 1.0f);
                g.setColour (view.metronomeOn ? th::statePlay : th::fgTertiary);
                g.fillRoundedRectangle (r.reduced (3.0f).withWidth ((r.getWidth() - 6.0f) * view.clickLevel), 2.0f);
                continue;
            }

            g.setColour (on ? th::statePlay.withAlpha (0.18f) : th::bgLane);
            g.fillRoundedRectangle (r, th::radius4);
            g.setColour (on ? th::statePlay : th::lineHairline);
            g.drawRoundedRectangle (r, th::radius4, 1.0f);

            g.setColour (dim ? th::fgDisabled : (on ? th::statePlay : th::fgPrimary));
            g.setFont (th::labelFont (c.id == Chip::BpmDown || c.id == Chip::BpmUp ? 18.0f : 12.0f, true));
            g.drawText (label (c.id), c.r, juce::Justification::centred);
        }

        g.setColour (th::fgTertiary);
        g.setFont (th::labelFont (10.0f));
        g.drawText ("BPM", bpmRect.withTrimmedTop (bpmRect.getHeight() - 11), juce::Justification::centredBottom);
        if (! barsRect.isEmpty())
        {
            g.setColour (th::fgSecondary);
            g.setFont (th::numericFont (13.0f));
            g.drawText (juce::String (view.bars) + (view.bars == 1 ? " BAR" : " BARS"), barsRect, juce::Justification::centred);
        }

        // Position readout: bar number + one dot per beat (accent dot first), COUNT-IN while counting in.
        if (! posRect.isEmpty())
        {
            auto p = posRect;
            if (! view.posValid)
            {
                g.setColour (th::fgDisabled);
                g.setFont (th::numericFont (18.0f));
                g.drawText ("-- : --", p, juce::Justification::centredRight);
                return;
            }
            auto dots = p.removeFromRight (view.beatsPerBar * 16 + 4);
            g.setColour (view.inCountIn ? th::stateArmed : th::fgPrimary);
            g.setFont (th::numericFont (view.inCountIn ? 14.0f : 22.0f));
            g.drawText (view.inCountIn ? juce::String ("COUNT-IN") : juce::String (view.bar) + " : " + juce::String (view.beat + 1),
                        p, juce::Justification::centredRight);
            for (int i = 0; i < view.beatsPerBar; ++i)
            {
                const auto c = juce::Rectangle<float> (12.0f, 12.0f)
                                   .withCentre ({ (float) dots.getX() + 10.0f + 16.0f * (float) i, (float) dots.getCentreY() });
                const bool cur = i == view.beat;
                g.setColour (cur ? (i == 0 ? th::stateRec : th::statePlay) : th::lineHairline);
                if (cur)  g.fillEllipse (c);
                else      g.drawEllipse (c, 1.0f);
            }
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        for (const auto& c : chips)
            if (c.r.contains (e.getPosition()))
            {
                if (c.id == Chip::Level) { setLevelFromX (e.x, c.r); return; }
                fire (c.id);
                return;
            }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        for (const auto& c : chips)
            if (c.id == Chip::Level && (c.r.expanded (0, 20).contains (e.getMouseDownPosition())))
                setLevelFromX (e.x, c.r);
    }

private:
    enum class Chip { Mode, BpmDown, BpmUp, Tap, Signature, BarsHalve, BarsDouble, CountIn, Click, Level };
    struct Entry { Chip id; juce::Rectangle<int> r; };

    juce::String label (Chip id) const
    {
        switch (id)
        {
            case Chip::Mode:       return view.mode == tempo::Mode::SetTempo ? "SET TEMPO" : "FREE";
            case Chip::BpmDown:    return juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92"));
            case Chip::BpmUp:      return "+";
            case Chip::Tap:        return "TAP";
            case Chip::Signature:  return tempo::signatureText (view.beatsPerBar, view.compound);
            case Chip::BarsHalve:  return juce::String (juce::CharPointer_UTF8 ("\xc3\xb7")) + "2";
            case Chip::BarsDouble: return juce::String (juce::CharPointer_UTF8 ("\xc3\x97")) + "2";
            case Chip::CountIn:    return "COUNT-IN " + (view.countInBars == 0 ? juce::String ("OFF") : juce::String (view.countInBars));
            case Chip::Click:      return "CLICK";
            case Chip::Level:      return {};
        }
        return {};
    }

    void fire (Chip id)
    {
        const auto call = [] (const std::function<void()>& f) { if (f) f(); };
        switch (id)
        {
            case Chip::Mode:       call (onToggleMode); break;
            case Chip::BpmDown:    call (onBpmDown); break;
            case Chip::BpmUp:      call (onBpmUp); break;
            case Chip::Tap:        call (onTap); break;
            case Chip::Signature:  call (onCycleSignature); break;
            case Chip::BarsHalve:  call (onBarsHalve); break;
            case Chip::BarsDouble: call (onBarsDouble); break;
            case Chip::CountIn:    call (onCycleCountIn); break;
            case Chip::Click:      call (onToggleClick); break;
            case Chip::Level:      break;
        }
    }

    void setLevelFromX (int x, juce::Rectangle<int> r)
    {
        const float v = juce::jlimit (0.0f, 1.0f, (float) (x - r.getX() - 3) / (float) juce::jmax (1, r.getWidth() - 6));
        if (onLevel)
            onLevel (v);
    }

    void labelTextChanged (juce::Label*) override {}
    void editorHidden (juce::Label*, juce::TextEditor& ed) override
    {
        const auto text = ed.getText().trim();
        if (text.isNotEmpty() && onBpmEntered)
            onBpmEntered (text.getDoubleValue());
        bpmField.setText (view.bpm > 0.0 ? formatBpm (view.bpm) : juce::String ("--"), juce::dontSendNotification);
    }

    View view;
    std::vector<Entry> chips;
    juce::Label bpmField;
    juce::Rectangle<int> bpmRect, barsRect, posRect;
};
