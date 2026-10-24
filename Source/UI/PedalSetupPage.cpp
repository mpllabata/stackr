#include "PedalSetupPage.h"
#include "Theme.h"

namespace th = miggy::theme;

PedalSetupPage::PedalSetupPage (MidiPedalController& c,
                                std::function<void (const PedalLayout&)> changed,
                                std::function<void()> useDefault)
    : controller (c), onLayoutChanged (std::move (changed))
{
    editingLabel.setFont (th::labelFont (13.0f, true));
    editingLabel.setColour (juce::Label::textColourId, th::statePlay);
    addAndMakeVisible (editingLabel);

    useDefaultButton.onClick = std::move (useDefault);
    useDefaultButton.setVisible (false);
    addAndMakeVisible (useDefaultButton);

    viewport.setScrollBarsShown (true, true);
    addAndMakeVisible (viewport);
}

PedalSetupPage::~PedalSetupPage()
{
    viewport.setViewedComponent (nullptr, false);   // panel dtor ends any learn session
}

void PedalSetupPage::rebuildPanel (const PedalLayout& layout)
{
    viewport.setViewedComponent (nullptr, false);
    panel.reset();
    panel = std::make_unique<PedalSetupPanel> (controller, layout, onLayoutChanged);
    viewport.setViewedComponent (panel.get(), false);
}

void PedalSetupPage::setLayout (const PedalLayout& layout, const juce::String& label, bool songOverride)
{
    if (label.isNotEmpty())
        setEditingInfo (label, songOverride);
    rebuildPanel (layout);
}

void PedalSetupPage::setEditingInfo (const juce::String& label, bool songOverride)
{
    editingLabel.setText (label, juce::dontSendNotification);
    if (useDefaultButton.isVisible() != songOverride)
    {
        useDefaultButton.setVisible (songOverride);
        resized();
    }
}

void PedalSetupPage::visibilityChanged()
{
    if (! isShowing() && panel != nullptr)
        panel->cancelLearning();   // leaving the page must never leave the pedal in learn mode
}

void PedalSetupPage::resized()
{
    auto r = getLocalBounds().reduced (12, 8);
    auto top = r.removeFromTop (28);
    if (useDefaultButton.isVisible())
        useDefaultButton.setBounds (top.removeFromRight (300));
    editingLabel.setBounds (top);
    viewport.setBounds (r);
}
