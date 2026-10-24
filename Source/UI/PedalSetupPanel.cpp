#include "PedalSetupPanel.h"
#include "Theme.h"

#include "../Audio/AudioEngine.h"

namespace
{
    namespace th = miggy::theme;

    void styleLabel (juce::Label& l, const juce::String& text, juce::Font font,
                     juce::Colour colour, juce::Justification j = juce::Justification::centredLeft)
    {
        l.setText (text, juce::dontSendNotification);
        l.setFont (font);
        l.setColour (juce::Label::textColourId, colour);
        l.setJustificationType (j);
        l.setInterceptsMouseClicks (false, false);
    }
}

int64_t PedalSetupPanel::nowMs()
{
    return static_cast<int64_t> (juce::Time::getMillisecondCounterHiRes());
}

PedalSetupPanel::PedalSetupPanel (MidiPedalController& controllerIn,
                                  PedalLayout initialLayout,
                                  std::function<void (const PedalLayout&)> onChanged)
    : controller (controllerIn),
      layout (std::move (initialLayout)),
      onLayoutChanged (std::move (onChanged)),
      catalog (actionCatalog (AudioEngine::NUM_TRACKS))
{
    styleLabel (titleLabel, "Pedal Setup", th::displayFont (20.0f, true), th::fgPrimary);
    styleLabel (countLabel, "Buttons", th::labelFont (12.0f), th::fgSecondary);
    styleLabel (colBinding, "Learned message", th::labelFont (11.0f), th::fgTertiary);
    styleLabel (colTap, "Tap", th::labelFont (11.0f), th::fgTertiary);
    styleLabel (colHold, "Hold (momentary buttons only)", th::labelFont (11.0f), th::fgTertiary);
    styleLabel (colDouble, "Double tap", th::labelFont (11.0f), th::fgTertiary);
    styleLabel (statusLabel, "", th::labelFont (13.0f), th::fgSecondary);

    for (auto* l : { &titleLabel, &countLabel, &colBinding, &colTap, &colHold, &colDouble, &statusLabel })
        addAndMakeVisible (*l);

    for (int n = PedalLayout::MIN_BUTTONS; n <= PedalLayout::MAX_BUTTONS; ++n)
        countBox.addItem (juce::String (n), n);
    addAndMakeVisible (countBox);
    addAndMakeVisible (resetButton);

    countBox.onChange = [this]
    {
        cancelLearning();
        layout.setNumButtons (countBox.getSelectedId());
        commit();
        refreshRows();
    };

    resetButton.onClick = [this]
    {
        cancelLearning();
        layout = PedalLayout::makeDefault();
        commit();
        refreshRows();
        setStatus ("Reset to the default layout (CC 32-35, channel 1).");
    };

    for (int i = 0; i < PedalLayout::MAX_BUTTONS; ++i)
    {
        auto& r = rows[(size_t) i];
        styleLabel (r.number, juce::String (i + 1), th::displayFont (16.0f, true), th::fgPrimary,
                    juce::Justification::centred);
        styleLabel (r.binding, "", th::labelFont (12.0f), th::fgSecondary);
        for (auto* c : { &r.tap, &r.hold, &r.doubleTap })
            populateActionBox (*c);

        r.learn.onClick = [this, i]
        {
            if (learningRow == i)
            {
                cancelLearning();
                setStatus ("Learn cancelled.");
            }
            else
                startLearn (i);
        };

        const auto bind = [this, i] (juce::ComboBox& box, PedalGesture g)
        {
            box.onChange = [this, i, &box, g]
            {
                const int idx = box.getSelectedId() - 1;
                if (juce::isPositiveAndBelow (idx, (int) catalog.size()))
                {
                    layout.button (i).setAction (g, catalog[(size_t) idx]);
                    commit();
                }
            };
        };
        bind (r.tap, PedalGesture::Tap);
        bind (r.hold, PedalGesture::Hold);
        bind (r.doubleTap, PedalGesture::DoubleTap);

        for (auto* c : std::initializer_list<juce::Component*> { &r.number, &r.binding, &r.learn,
                                                                 &r.tap, &r.hold, &r.doubleTap })
            addAndMakeVisible (*c);
    }

    refreshRows();
    setSize (preferredWidth, preferredHeight());
}

PedalSetupPanel::~PedalSetupPanel()
{
    stopTimer();
    controller.stopLearning();
}

void PedalSetupPanel::populateActionBox (juce::ComboBox& box)
{
    PedalActionId previous = PedalActionId::None;
    for (size_t i = 0; i < catalog.size(); ++i)
    {
        const auto id = catalog[i].id;
        if (i > 0 && id != previous
            && (catalog[i].takesIndex() || previous == PedalActionId::TrackClear
                || previous == PedalActionId::SwitchSection || id == PedalActionId::NextTone
                || id == PedalActionId::Undo))
            box.addSeparator();
        previous = id;
        box.addItem (juce::String (actionLabel (catalog[i])), (int) i + 1);
    }
}

void PedalSetupPanel::setStatus (const juce::String& text, bool isError)
{
    statusLabel.setColour (juce::Label::textColourId, isError ? th::stateRec : th::fgSecondary);
    statusLabel.setText (text, juce::dontSendNotification);
}

void PedalSetupPanel::commit()
{
    layout.sanitise();
    if (onLayoutChanged)
        onLayoutChanged (layout);
}

void PedalSetupPanel::refreshRows()
{
    countBox.setSelectedId (layout.numButtons(), juce::dontSendNotification);

    const auto selectedFor = [this] (const PedalActionRef& a)
    {
        for (size_t i = 0; i < catalog.size(); ++i)
            if (catalog[i] == a)
                return (int) i + 1;
        return 1;
    };

    for (int i = 0; i < PedalLayout::MAX_BUTTONS; ++i)
    {
        auto& r = rows[(size_t) i];
        const bool used = i < layout.numButtons();
        for (auto* c : std::initializer_list<juce::Component*> { &r.number, &r.binding, &r.learn,
                                                                 &r.tap, &r.hold, &r.doubleTap })
            c->setVisible (used);
        if (! used)
            continue;

        const auto& b = layout.button (i);
        r.binding.setText (juce::String (PedalLayout::describeBinding (b)), juce::dontSendNotification);
        r.binding.setColour (juce::Label::textColourId, b.bound ? th::fgPrimary : th::stateArmed);
        r.tap.setSelectedId (selectedFor (b.tap), juce::dontSendNotification);
        r.hold.setSelectedId (selectedFor (b.hold), juce::dontSendNotification);
        r.doubleTap.setSelectedId (selectedFor (b.doubleTap), juce::dontSendNotification);
        r.hold.setEnabled (b.supportsHold());
        r.learn.setButtonText (learningRow == i ? "Cancel" : "Learn");
        r.learn.setEnabled (learningRow < 0 || learningRow == i);
    }
}

//==============================================================================
void PedalSetupPanel::startLearn (int row)
{
    learningRow = row;
    learner.start (nowMs());
    controller.startLearning (
        [this] (const PedalRawMessage& m)
        {
            learner.feed (m);
            learnTick();
        },
        [this]
        {
            learner.abort ("MIDI device disconnected. Reconnect the pedal and try again.");
            learnTick();
        });
    startTimerHz (30);
    refreshRows();
    setStatus (juce::String ("Button ") + juce::String (row + 1) + ": " + juce::String (learner.prompt()));
}

void PedalSetupPanel::cancelLearning()
{
    if (learningRow < 0)
        return;
    stopTimer();
    controller.stopLearning();
    learner.cancel();
    learningRow = -1;
    refreshRows();
    setStatus ("");
}

void PedalSetupPanel::timerCallback()
{
    learner.tick (nowMs());
    learnTick();
}

void PedalSetupPanel::learnTick()
{
    if (learningRow < 0)
        return;

    switch (learner.phase())
    {
        case PedalLearner::Phase::Done:
            applyLearnResult();
            break;

        case PedalLearner::Phase::Failed:
        {
            const auto reason = juce::String (learner.failureReason());
            stopTimer();
            controller.stopLearning();
            learningRow = -1;
            learner.cancel();
            refreshRows();
            setStatus (reason, true);
            break;
        }

        case PedalLearner::Phase::Idle:
        case PedalLearner::Phase::WaitingForPress:
        case PedalLearner::Phase::Capturing:
        case PedalLearner::Phase::ConfirmPress:
            setStatus (juce::String ("Button ") + juce::String (learningRow + 1) + ": "
                       + juce::String (learner.prompt()));
            break;
    }
}

void PedalSetupPanel::applyLearnResult()
{
    const int row = learningRow;
    const auto result = *learner.result();

    stopTimer();
    controller.stopLearning();
    learningRow = -1;
    learner.cancel();

    const int conflict = layout.findConflict (result.binding, row);
    if (conflict >= 0)
    {
        refreshRows();
        setStatus (juce::String ("That message is already used by button ") + juce::String (conflict + 1)
                       + ". Nothing changed.", true);
        return;
    }

    layout.setLearned (row, result.binding, result.behaviour);
    commit();
    refreshRows();
    setStatus (juce::String ("Button ") + juce::String (row + 1) + " learned: "
               + juce::String (PedalLayout::describeBinding (layout.button (row))));
}

//==============================================================================
void PedalSetupPanel::paint (juce::Graphics& g)
{
    g.fillAll (th::bgApp);
    g.setColour (th::lineHairline);
    for (int i = 0; i <= layout.numButtons(); ++i)
        g.drawHorizontalLine (headerHeight + i * rowHeight - 1, 12.0f, (float) getWidth() - 12.0f);
}

void PedalSetupPanel::resized()
{
    auto area = getLocalBounds().reduced (16, 0);

    auto top = area.removeFromTop (44).reduced (0, 8);
    titleLabel.setBounds (top.removeFromLeft (160));
    resetButton.setBounds (top.removeFromRight (170));
    top.removeFromRight (16);
    countBox.setBounds (top.removeFromRight (64));
    countLabel.setBounds (top.removeFromRight (60));

    auto cols = area.removeFromTop (headerHeight - 44);
    cols = cols.withTrimmedTop (cols.getHeight() - 22);
    const int numW = 30, bindW = 190, learnW = 76, gap = 8;
    const int comboW = (cols.getWidth() - numW - bindW - learnW - gap * 5) / 3;

    auto place = [&] (juce::Rectangle<int> row, juce::Component* num, juce::Component* bind,
                      juce::Component* learn, juce::Component* t, juce::Component* h, juce::Component* d)
    {
        if (num != nullptr)  num->setBounds (row.removeFromLeft (numW));
        row.removeFromLeft (gap);
        bind->setBounds (row.removeFromLeft (bindW));
        row.removeFromLeft (gap);
        if (learn != nullptr) learn->setBounds (row.removeFromLeft (learnW)); else row.removeFromLeft (learnW);
        row.removeFromLeft (gap);
        t->setBounds (row.removeFromLeft (comboW));
        row.removeFromLeft (gap);
        h->setBounds (row.removeFromLeft (comboW));
        row.removeFromLeft (gap);
        d->setBounds (row.removeFromLeft (comboW));
    };

    place (cols, nullptr, &colBinding, nullptr, &colTap, &colHold, &colDouble);

    for (int i = 0; i < PedalLayout::MAX_BUTTONS; ++i)
    {
        auto& r = rows[(size_t) i];
        auto row = area.removeFromTop (rowHeight).reduced (0, 5);
        place (row, &r.number, &r.binding, &r.learn, &r.tap, &r.hold, &r.doubleTap);
    }

    statusLabel.setBounds (area.removeFromTop (statusHeight));
}

//==============================================================================
PedalSetupWindow::PedalSetupWindow (MidiPedalController& controller,
                                    PedalLayout initialLayout,
                                    std::function<void (const PedalLayout&)> onLayoutChanged)
    : juce::DocumentWindow ("Pedal Setup", th::bgApp, juce::DocumentWindow::closeButton),
      panel (controller, std::move (initialLayout), std::move (onLayoutChanged))
{
    setUsingNativeTitleBar (true);
    setContentNonOwned (&panel, true);
    setResizable (false, false);
    centreWithSize (getWidth(), getHeight());
}

void PedalSetupWindow::closeButtonPressed()
{
    panel.cancelLearning();
    setVisible (false);
}
