#include "GroupsPage.h"

namespace th = miggy::theme;
using namespace groups;

namespace
{
void styleLabel (juce::Label& l, const juce::String& text, float size = 12.0f, bool bold = false,
                 juce::Colour c = th::fgSecondary)
{
    l.setText (text, juce::dontSendNotification);
    l.setFont (th::labelFont (size, bold));
    l.setColour (juce::Label::textColourId, c);
}
}

GroupsPage::GroupsPage()
{
    styleLabel (title, "Groups", 20.0f, true, th::fgPrimary);
    title.setFont (th::displayFont (20.0f, true));
    styleLabel (presetHeading, "PRESETS");
    styleLabel (trackHeading, "TRACKS  -  which group each track belongs to");
    styleLabel (groupHeading, "GROUP SETTINGS");
    styleLabel (sequenceHeading, "SEQUENCE  (Step groups, in A-D order)");
    for (auto* l : { &presetHeading, &trackHeading, &groupHeading, &sequenceHeading })
        l->setFont (th::labelFont (11.0f, true));
    summary.setFont (th::labelFont (13.0f));
    summary.setColour (juce::Label::textColourId, th::fgPrimary);
    summary.setJustificationType (juce::Justification::topLeft);
    summary.setMinimumHorizontalScale (1.0f);

    for (int i = 0; i < MAX_GROUPS; ++i)
    {
        auto& b = groupTabs[(size_t) i];
        b.setClickingTogglesState (false);
        b.setColour (juce::TextButton::textColourOffId, th::fgSecondary);
        b.onClick = [this, i] { selectGroup (i); };
        addAndMakeVisible (b);
    }

    for (int t = 0; t < MAX_TRACKS; ++t)
    {
        styleLabel (trackLabels[(size_t) t], "Track " + juce::String (t + 1), 13.0f, true, th::fgPrimary);
        addAndMakeVisible (trackLabels[(size_t) t]);
        auto& box = trackBoxes[(size_t) t];
        for (int g = 0; g < MAX_GROUPS; ++g)
            box.addItem (juce::String ("Group ") + juce::String::charToString ((juce::juce_wchar) GroupsConfig::letter (g)), g + 1);
        box.onChange = [this, t, &box]
        {
            if (updating) return;
            const int g = box.getSelectedId() - 1;
            edit ([t, g] (GroupsConfig& c) { c.moveTrackSmart (t, g); });
        };
        addAndMakeVisible (box);
    }

    nameEditor.setMultiLine (false);
    nameEditor.setTextToShowWhenEmpty ("Group name (optional)", th::fgTertiary);
    nameEditor.setInputRestrictions (24);
    nameEditor.setColour (juce::TextEditor::backgroundColourId, th::bgLane);
    nameEditor.setColour (juce::TextEditor::textColourId, th::fgPrimary);
    nameEditor.setColour (juce::TextEditor::outlineColourId, th::lineHairline);
    nameEditor.onTextChange = [this]
    {
        if (updating) return;
        const auto name = nameEditor.getText().trim().toStdString();
        edit ([this, name] (GroupsConfig& c) { c.names[(size_t) selected] = name; });
    };
    addAndMakeVisible (nameEditor);

    auto init = [this] (juce::Label& l, juce::ComboBox& b, const char* text, std::initializer_list<const char*> items)
    {
        styleLabel (l, text);
        int id = 1;
        for (auto* it : items) b.addItem (it, id++);
        addAndMakeVisible (l);
        addAndMakeVisible (b);
    };
    styleLabel (nameLabel, "Name");
    init (modeLabel, modeBox, "Mode", { "Free", "Exclusive", "Step" });
    init (timingLabel, timingBox, "Change happens", { "Immediately", "At loop end", "On the next bar" });
    init (outgoingLabel, outgoingBox, "When this group is left", { "Cut (quick 30 ms fade)", "Fade out", "Let it finish (each track plays to its loop end)" });
    init (incomingLabel, incomingBox, "When this group starts", { "Start now", "Fade in" });
    init (repeatsLabel, repeatsBox, "Repeats (loops of its longest track)", { "1", "2", "4", "8", "Endless" });
    init (afterLabel, afterBox, "After the repeats", { "Keep looping", "Go to next step", "Back to first step" });
    init (advanceLabel, advanceBox, "Sequence advances", { "Manual (pedal / next step)", "Automatically after the repeats" });
    init (endLabel, endBox, "After the last step", { "Start over", "Stop", "Keep looping the last step" });
    init (fadeLabel, fadeBox, "Fade time", { "Auto (one beat, 250 ms without tempo)", "100 ms", "250 ms", "500 ms", "1 s" });
    addAndMakeVisible (nameLabel);

    auto hook = [this] (juce::ComboBox& b, std::function<void (GroupsConfig&, int)> fn)
    {
        b.onChange = [this, &b, fn]
        {
            if (updating) return;
            const int idx = b.getSelectedId() - 1;
            edit ([this, fn, idx] (GroupsConfig& c) { fn (c, idx); });
        };
    };
    hook (modeBox,     [this] (GroupsConfig& c, int i) { c.g[(size_t) selected].mode = (Mode) i; });
    hook (timingBox,   [this] (GroupsConfig& c, int i) { c.g[(size_t) selected].timing = (Timing) i; });
    hook (outgoingBox, [this] (GroupsConfig& c, int i) { c.g[(size_t) selected].outgoing = (Outgoing) i; });
    hook (incomingBox, [this] (GroupsConfig& c, int i) { c.g[(size_t) selected].incoming = (Incoming) i; });
    hook (repeatsBox,  [this] (GroupsConfig& c, int i) { c.g[(size_t) selected].repeats = i; });
    hook (afterBox,    [this] (GroupsConfig& c, int i) { c.g[(size_t) selected].after = (AfterRepeats) i; });
    hook (advanceBox,  [] (GroupsConfig& c, int i) { c.advance = (Advance) i; });
    hook (endBox,      [] (GroupsConfig& c, int i) { c.endOfList = (EndOfList) i; });
    hook (fadeBox,     [] (GroupsConfig& c, int i) { c.fadeIdx = i; });

    for (auto* b : { &presetFree, &presetVerse, &presetSong })
    {
        b->setColour (juce::TextButton::textColourOffId, th::fgPrimary);
        addAndMakeVisible (*b);
    }
    presetFree.onClick  = [this] { edit ([] (GroupsConfig& c) { c = GroupsConfig::presetAllFree(); }); };
    presetVerse.onClick = [this] { edit ([] (GroupsConfig& c) { c = GroupsConfig::presetVerseChorus(); }); };
    presetSong.onClick  = [this] { edit ([] (GroupsConfig& c) { c = GroupsConfig::presetSongInSteps(); }); };

    for (auto* l : { &title, &presetHeading, &trackHeading, &groupHeading, &sequenceHeading, &summary })
        addAndMakeVisible (*l);

    refresh();
}

void GroupsPage::setConfig (const GroupsConfig& c)
{
    config = c;
    refresh();
}

void GroupsPage::selectGroup (int group)
{
    selected = std::clamp (group, 0, MAX_GROUPS - 1);
    refresh();
}

void GroupsPage::edit (const std::function<void (GroupsConfig&)>& fn)
{
    auto c = config;
    fn (c);
    c.normalise();
    if (c == config)
        return;
    config = c;
    refresh();
    if (onChanged)
        onChanged (config);
}

void GroupsPage::refresh()
{
    const juce::ScopedValueSetter<bool> guard (updating, true);

    for (int i = 0; i < MAX_GROUPS; ++i)
    {
        auto& b = groupTabs[(size_t) i];
        const auto letter = juce::String::charToString ((juce::juce_wchar) GroupsConfig::letter (i));
        const int n = config.trackCount (i);
        b.setButtonText (letter + (n > 0 ? "  (" + juce::String (n) + ")" : juce::String("  (empty)")));
        b.setColour (juce::TextButton::textColourOffId, i == selected ? th::statePlay : th::fgSecondary);
        b.setColour (juce::TextButton::buttonColourId, i == selected ? th::bgLaneElevated : th::bgLane);
        b.repaint();
    }
    for (int t = 0; t < MAX_TRACKS; ++t)
        trackBoxes[(size_t) t].setSelectedId (config.groupOf[(size_t) t] + 1, juce::dontSendNotification);

    const auto& s = config.g[(size_t) selected];
    const bool used = config.trackCount (selected) > 0;
    nameEditor.setText (juce::String (config.names[(size_t) selected]), false);
    modeBox.setSelectedId ((int) s.mode + 1, juce::dontSendNotification);
    timingBox.setSelectedId ((int) s.timing + 1, juce::dontSendNotification);
    outgoingBox.setSelectedId ((int) s.outgoing + 1, juce::dontSendNotification);
    incomingBox.setSelectedId ((int) s.incoming + 1, juce::dontSendNotification);
    repeatsBox.setSelectedId (s.repeats + 1, juce::dontSendNotification);
    afterBox.setSelectedId ((int) s.after + 1, juce::dontSendNotification);
    advanceBox.setSelectedId ((int) config.advance + 1, juce::dontSendNotification);
    endBox.setSelectedId ((int) config.endOfList + 1, juce::dontSendNotification);
    fadeBox.setSelectedId (config.fadeIdx + 1, juce::dontSendNotification);

    const bool inSet = s.mode != Mode::Free;
    const bool step = s.mode == Mode::Step;
    nameEditor.setEnabled (used);
    modeBox.setEnabled (used);
    for (auto* b : { &timingBox, &outgoingBox, &incomingBox })
        b->setEnabled (used && inSet);
    const bool counting = step && config.advance == Advance::Auto;
    repeatsBox.setEnabled (counting);
    afterBox.setEnabled (counting);
    advanceBox.setEnabled (config.numSteps() > 0);
    endBox.setEnabled (config.numSteps() > 0);
    fadeBox.setEnabled (config.anyInSet());

    summary.setText (juce::String (describeGroup (config, selected)), juce::dontSendNotification);
}

void GroupsPage::paint (juce::Graphics& g)
{
    g.setColour (th::lineHairline);
    const auto r = getLocalBounds().reduced (20, 0);
    g.drawHorizontalLine (trackHeading.getY() - 6, (float) r.getX(), (float) r.getRight());
    g.drawHorizontalLine (groupHeading.getY() - 6, (float) r.getX(), (float) r.getRight());
    g.drawHorizontalLine (sequenceHeading.getY() - 6, (float) r.getX(), (float) r.getRight());
}

void GroupsPage::resized()
{
    auto r = getLocalBounds().reduced (20, 16);
    const int w = juce::jmin (r.getWidth(), 760);
    r = r.withWidth (w);

    title.setBounds (r.removeFromTop (30));
    r.removeFromTop (6);

    // presets
    presetHeading.setBounds (r.removeFromTop (16));
    {
        auto row = r.removeFromTop (30);
        for (auto* b : { &presetFree, &presetVerse, &presetSong })
        {
            b->setBounds (row.removeFromLeft (130));
            row.removeFromLeft (8);
        }
    }
    r.removeFromTop (14);

    // tracks
    trackHeading.setBounds (r.removeFromTop (16));
    r.removeFromTop (6);
    {
        auto row = r.removeFromTop (46);
        const int cell = w / MAX_TRACKS;
        for (int t = 0; t < MAX_TRACKS; ++t)
        {
            auto c = row.removeFromLeft (cell).reduced (0, 0).withTrimmedRight (10);
            trackLabels[(size_t) t].setBounds (c.removeFromTop (18));
            trackBoxes[(size_t) t].setBounds (c.removeFromTop (26));
        }
    }
    r.removeFromTop (16);

    // group tabs + settings
    groupHeading.setBounds (r.removeFromTop (16));
    r.removeFromTop (6);
    {
        auto row = r.removeFromTop (30);
        for (auto& b : groupTabs)
        {
            b.setBounds (row.removeFromLeft (118));
            row.removeFromLeft (6);
        }
    }
    r.removeFromTop (8);

    const int labelW = 250;
    auto place = [&r, labelW] (juce::Label& l, juce::Component& c)
    {
        auto row = r.removeFromTop (28);
        l.setBounds (row.removeFromLeft (labelW));
        c.setBounds (row.removeFromLeft (juce::jmin (row.getWidth(), 340)));
        r.removeFromTop (4);
    };
    place (nameLabel, nameEditor);
    place (modeLabel, modeBox);
    place (timingLabel, timingBox);
    place (outgoingLabel, outgoingBox);
    place (incomingLabel, incomingBox);
    place (repeatsLabel, repeatsBox);
    place (afterLabel, afterBox);
    r.removeFromTop (10);

    sequenceHeading.setBounds (r.removeFromTop (16));
    r.removeFromTop (6);
    place (advanceLabel, advanceBox);
    place (endLabel, endBox);
    place (fadeLabel, fadeBox);
    r.removeFromTop (8);

    summary.setBounds (r.removeFromTop (juce::jmax (60, r.getHeight())));
}
