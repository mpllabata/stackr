#pragma once
// A row of pill / letter options (single select) in the design-A style, used by the Groups page (and the Drums
// page later). Hand drawn + hit tested: one component instead of N buttons. Never takes keyboard focus.
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <vector>
#include "Widgets.h"

namespace miggy::deck
{

class PillRow final : public juce::Component
{
public:
    enum class Style { Pill, Letter, Repeat, Compact };

    explicit PillRow (Style s = Style::Pill) : style (s)
    {
        setWantsKeyboardFocus (false);
    }

    void setOptions (std::vector<juce::String> labels)
    {
        options = std::move (labels);
        repaint();
    }
    void setSelected (int i) { if (selected != i) { selected = i; repaint(); } }
    int getSelected() const noexcept { return selected; }
    void setActive (bool on) { if (active != on) { active = on; setAlpha (on ? 1.0f : 0.45f); } }
    int rowHeight() const noexcept { return style == Style::Letter ? 36 : (style == Style::Compact ? 36 : 40); }

    std::function<void (int)> onPick;

    void paint (juce::Graphics& g) override
    {
        const auto font = Fonts::make (Face::Barlow, style == Style::Compact ? 14.0f : 15.0f, 700);
        g.setFont (font);
        for (int i = 0; i < (int) options.size(); ++i)
        {
            const auto r = rect (i);
            const bool on = i == selected;
            const bool over = i == hot && active;
            const float radius = style == Style::Letter ? 8.0f : 10.0f;
            auto fill = on ? theme::statePlay : (style == Style::Letter ? juce::Colours::transparentBlack : theme::bgLaneElevated);
            auto edge = on ? theme::statePlay : theme::lineBorder;
            if (! on && over)
            {
                fill = style == Style::Letter ? theme::statePlay.withAlpha (0.1f) : theme::bgLaneElevated.brighter (0.12f);
                edge = edge.brighter (0.3f);
            }
            g.setColour (fill);
            g.fillRoundedRectangle (r, radius);
            g.setColour (edge);
            g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.0f);
            g.setColour (on ? theme::bgApp : (style == Style::Letter ? theme::fgSecondary : theme::fgSoft));
            g.drawText (options[(size_t) i], r, juce::Justification::centred, false);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override { setHot (indexAt (e.getPosition())); }
    void mouseExit (const juce::MouseEvent&) override { setHot (-1); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        const int i = indexAt (e.getPosition());
        if (active && i >= 0 && ! e.mouseWasDraggedSinceMouseDown() && onPick)
            onPick (i);
    }

private:
    float widthFor (int i) const
    {
        if (style == Style::Letter)
            return 36.0f;
        const float w = Fonts::make (Face::Barlow, style == Style::Compact ? 14.0f : 15.0f, 700).getStringWidthFloat (options[(size_t) i])
                        + (style == Style::Compact ? 20.0f : 28.0f);
        return style == Style::Repeat ? juce::jmax (50.0f, w) : w;
    }

    juce::Rectangle<float> rect (int i) const
    {
        const float gap = style == Style::Letter ? 10.0f : 6.0f;
        float total = gap * (float) juce::jmax (0, (int) options.size() - 1);
        for (int k = 0; k < (int) options.size(); ++k)
            total += widthFor (k);
        const float scale = total > (float) getWidth() && total > 0.0f ? ((float) getWidth() - gap * (float) juce::jmax (0, (int) options.size() - 1)) / (total - gap * (float) juce::jmax (0, (int) options.size() - 1)) : 1.0f;
        float x = style == Style::Letter ? (float) getWidth() - (total) : 0.0f;       // letters hug the right edge
        if (style == Style::Letter && x < 0.0f) x = 0.0f;
        for (int k = 0; k < i; ++k)
            x += widthFor (k) * scale + gap;
        return { x, ((float) getHeight() - (float) rowHeight()) * 0.5f, widthFor (i) * scale, (float) rowHeight() };
    }

    int indexAt (juce::Point<int> p) const
    {
        for (int i = 0; i < (int) options.size(); ++i)
            if (rect (i).contains (p.toFloat()))
                return i;
        return -1;
    }

    void setHot (int h)
    {
        if (h == hot) return;
        hot = h;
        setMouseCursor (h >= 0 && active ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }

    Style style;
    std::vector<juce::String> options;
    int selected = -1, hot = -1;
    bool active = true;
};

} // namespace miggy::deck
