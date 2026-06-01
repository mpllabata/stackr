#include "InputMeterComponent.h"
#include <cmath>

//==============================================================================
InputMeterComponent::InputMeterComponent()
{
    setOpaque (false);
}

//==============================================================================
void InputMeterComponent::setPeak (float peak, double nowMs)
{
    const double elapsedMs = lastUpdateMs > 0.0
        ? juce::jlimit (0.0, 250.0, nowMs - lastUpdateMs)
        : kReferenceFrameMs;
    lastUpdateMs = nowMs;

    const float decay = static_cast<float> (std::pow (
        kDecayAt30Fps, elapsedMs / kReferenceFrameMs));

    // Smoothed decay: keep higher of new peak or elapsed-time-decayed previous value
    displayLevel = std::max (peak, displayLevel * decay);

    // Peak hold logic
    if (displayLevel >= peakHold)
    {
        peakHold       = displayLevel;
        peakHoldUntilMs = nowMs + kPeakHoldMs;
    }
    else if (nowMs >= peakHoldUntilMs)
    {
        peakHold = 0.0f;
    }

    repaint();
}

//==============================================================================
void InputMeterComponent::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    const int  w      = bounds.getWidth();
    const int  h      = bounds.getHeight();

    // Background
    g.setColour (juce::Colour (0xff1a1f2e));
    g.fillRoundedRectangle (bounds.toFloat(), 3.0f);

    // Subtle border
    g.setColour (juce::Colour (0xff37374a));
    g.drawRoundedRectangle (bounds.toFloat().reduced (0.5f), 3.0f, 1.0f);

    if (displayLevel < 0.001f)
        return;

    float clampedLevel = std::min (displayLevel, 1.0f);

    // Meter bar fills from bottom
    const int barH     = static_cast<int> (h * clampedLevel);
    const int barY     = h - barH;
    const int padding  = 2;

    const int barLeft  = padding;
    const int barWidth = w - padding * 2;

    // Color zones -- paint in sections
    const int greenTop  = static_cast<int> (h * (1.0f - 0.70f));   // above 70%
    const int yellowTop = static_cast<int> (h * (1.0f - 0.90f));   // above 90%

    // Green zone (0 - 70%)
    if (barY < h)
    {
        int gTop = std::max (barY, greenTop);
        int gH   = h - gTop - padding;
        if (gH > 0)
        {
            g.setColour (juce::Colour (0xff00c853));  // material green A700
            g.fillRect (barLeft, gTop, barWidth, gH);
        }
    }

    // Yellow zone (70 - 90%)
    if (barY < greenTop)
    {
        int yTop = std::max (barY, yellowTop);
        int yH   = greenTop - yTop;
        if (yH > 0)
        {
            g.setColour (juce::Colour (0xffffab40));  // material amber A200
            g.fillRect (barLeft, yTop, barWidth, yH);
        }
    }

    // Red zone (90 - 100%)
    if (barY < yellowTop)
    {
        int rTop = std::max (barY, padding);
        int rH   = yellowTop - rTop;
        if (rH > 0)
        {
            g.setColour (juce::Colour (0xffff5252));  // material red A200
            g.fillRect (barLeft, rTop, barWidth, rH);
        }
    }

    // Peak hold tick line
    if (peakHold > 0.001f && peakHold > displayLevel * 0.5f)
    {
        float holdClamp = std::min (peakHold, 1.0f);
        int holdY = h - static_cast<int> (h * holdClamp) - 1;
        holdY = juce::jlimit (padding, h - padding - 1, holdY);

        juce::Colour holdColour = (peakHold > 0.9f) ? juce::Colour (0xffff5252) :
                                  (peakHold > 0.7f) ? juce::Colour (0xffffab40) :
                                                      juce::Colour (0xff00e676);
        g.setColour (holdColour.withAlpha (0.8f));
        g.fillRect (barLeft, holdY, barWidth, 2);
    }
}
