#include "GroupsPage.h"
#include "deck/Widgets.h"

namespace th = miggy::theme;
namespace dk = miggy::deck;
using namespace groups;

namespace
{
    juce::Colour modeColour (Mode m)
    {
        return m == Mode::Exclusive ? th::statePlay : (m == Mode::Step ? th::stateRec : th::fgSecondary);
    }

    const char* modeName (Mode m) { return m == Mode::Free ? "Free" : (m == Mode::Exclusive ? "Exclusive" : "Step"); }
    const char* modeDesc (Mode m)
    {
        switch (m)
        {
            case Mode::Free:      return "Plays alongside everything. Never stopped by other groups.";
            case Mode::Exclusive: return "One exclusive group at a time. Starting this one stops the other.";
            case Mode::Step:      return "One step of a sequence. Plays its turn, then hands over.";
        }
        return "";
    }
}

//==============================================================================
/** A group card on the left: letter chip, name, member summary, mode label. */
class GroupsPage::GroupCard final : public juce::Button
{
public:
    GroupCard() : juce::Button ("") { setWantsKeyboardFocus (false); setMouseCursor (juce::MouseCursor::PointingHandCursor); }

    void set (const juce::String& l, const juce::String& n, const juce::String& sum, Mode m, bool sel, bool hasTracks)
    {
        letter = l; name = n; summary = sum; mode = m; selected = sel; used = hasTracks;
        repaint();
    }

    void paintButton (juce::Graphics& g, bool over, bool) override
    {
        auto r = getLocalBounds().toFloat();
        const float a = used ? 1.0f : 0.6f;
        g.setColour ((selected ? th::bgLaneElevated : (over ? th::bgBlock.brighter (0.05f) : th::bgBlock)).withMultipliedAlpha (1.0f));
        g.fillRoundedRectangle (r, 12.0f);
        g.setColour ((selected ? th::statePlay : th::lineHairline).withMultipliedAlpha (selected ? 1.0f : a));
        g.drawRoundedRectangle (r.reduced (1.0f), 12.0f, 2.0f);

        const auto col = modeColour (mode);
        const auto chip = juce::Rectangle<float> (14.0f, (r.getHeight() - 36.0f) * 0.5f, 36.0f, 36.0f);
        g.setColour (col.withMultipliedAlpha (a));
        g.fillRoundedRectangle (chip, 8.0f);
        g.setColour (th::bgApp);
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 18.0f, 700));
        g.drawText (letter, chip, juce::Justification::centred, false);

        auto text = r.withTrimmedLeft (62.0f).withTrimmedRight (92.0f);
        g.setColour (th::fgPrimary.withMultipliedAlpha (a));
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 17.0f, 700));
        g.drawText (name, text.withY (r.getCentreY() - 23.0f).withHeight (22.0f), juce::Justification::centredLeft, true);
        g.setColour (th::fgSecondary.withMultipliedAlpha (a));
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 13.0f, 400));
        g.drawText (summary, text.withY (r.getCentreY() + 0.0f).withHeight (18.0f), juce::Justification::centredLeft, true);

        g.setColour (col.withMultipliedAlpha (a));
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 11.0f, 700, 1.3f));
        g.drawText (juce::String (modeName (mode)).toUpperCase(), r.withTrimmedRight (14.0f), juce::Justification::centredRight, false);
    }

private:
    juce::String letter, name, summary;
    Mode mode = Mode::Free;
    bool selected = false, used = false;
};

/** One of the three big "how this group behaves" boxes. */
class GroupsPage::ModeBox final : public juce::Button
{
public:
    explicit ModeBox (Mode m) : juce::Button (""), mode (m) { setWantsKeyboardFocus (false); setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    void setOn (bool o) { if (on != o) { on = o; repaint(); } }

    void paintButton (juce::Graphics& g, bool over, bool) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (on ? juce::Colour (0xFF2E2418) : (over ? th::bgLane.brighter (0.06f) : th::bgLane));
        g.fillRoundedRectangle (r, 12.0f);
        g.setColour (on ? th::statePlay : (over ? th::lineBorder.brighter (0.3f) : th::lineBorder));
        g.drawRoundedRectangle (r.reduced (1.0f), 12.0f, 2.0f);
        const auto text = on ? th::playhead : th::fgSoft;
        g.setColour (text);
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 17.0f, 700));
        g.drawText (modeName (mode), getLocalBounds().reduced (14, 12).removeFromTop (22), juce::Justification::centredLeft, false);
        g.setColour (text.withAlpha (0.85f));
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 13.0f, 400));
        g.drawFittedText (modeDesc (mode), getLocalBounds().reduced (14, 12).withTrimmedTop (28), juce::Justification::topLeft, 4, 1.0f);
    }

private:
    Mode mode;
    bool on = false;
};

//==============================================================================
GroupsPage::GroupsPage()
    : presets (dk::PillRow::Style::Pill),
      timing (dk::PillRow::Style::Pill), outgoing (dk::PillRow::Style::Pill), recordSwitch (dk::PillRow::Style::Pill), incoming (dk::PillRow::Style::Compact),
      repeats (dk::PillRow::Style::Repeat), after (dk::PillRow::Style::Pill),
      advance (dk::PillRow::Style::Compact), endOfList (dk::PillRow::Style::Compact), fade (dk::PillRow::Style::Compact)
{
    for (int t = 0; t < MAX_TRACKS; ++t)
        trackNames[(size_t) t] = "Track " + juce::String (t + 1);

    presets.setOptions ({ "Verse / chorus", "Song in steps", "All free" });
    presets.onPick = [this] (int i)
    {
        edit ([i] (GroupsConfig& c) { c = i == 0 ? GroupsConfig::presetVerseChorus() : (i == 1 ? GroupsConfig::presetSongInSteps() : GroupsConfig::presetAllFree()); });
    };
    addAndMakeVisible (presets);

    for (int t = 0; t < MAX_TRACKS; ++t)
    {
        auto row = std::make_unique<dk::PillRow> (dk::PillRow::Style::Letter);
        row->setOptions ({ "A", "B", "C", "D" });
        row->onPick = [this, t] (int g) { edit ([t, g] (GroupsConfig& c) { c.moveTrackSmart (t, g); }); };
        addAndMakeVisible (*row);
        trackLetters[(size_t) t] = std::move (row);
    }
    for (int g = 0; g < MAX_GROUPS; ++g)
    {
        auto card = std::make_unique<GroupCard>();
        card->onClick = [this, g] { selectGroup (g); };
        addAndMakeVisible (*card);
        cards[(size_t) g] = std::move (card);
    }
    for (int m = 0; m < 3; ++m)
    {
        auto box = std::make_unique<ModeBox> ((Mode) m);
        box->onClick = [this, m] { edit ([this, m] (GroupsConfig& c) { c.g[(size_t) selected].mode = (Mode) m; }); };
        addAndMakeVisible (*box);
        modeBoxes[(size_t) m] = std::move (box);
    }

    nameEditor.setMultiLine (false);
    nameEditor.setFont (dk::Fonts::make (dk::Face::Barlow, 20.0f, 700));
    nameEditor.setIndents (12, 0);
    nameEditor.setJustification (juce::Justification::centredLeft);
    nameEditor.setTextToShowWhenEmpty ("Group name (optional)", th::fgTertiary);
    nameEditor.setInputRestrictions (24);
    nameEditor.setColour (juce::TextEditor::backgroundColourId, th::bgApp);
    nameEditor.setColour (juce::TextEditor::textColourId, th::fgPrimary);
    nameEditor.setColour (juce::TextEditor::outlineColourId, th::lineBorder);
    nameEditor.setColour (juce::TextEditor::focusedOutlineColourId, th::statePlay);
    nameEditor.onTextChange = [this]
    {
        if (updating) return;
        const auto name = nameEditor.getText().trim().toStdString();
        edit ([this, name] (GroupsConfig& c) { c.names[(size_t) selected] = name; });
    };
    addAndMakeVisible (nameEditor);

    timing.setOptions ({ "Right away", "At loop end", "Next bar" });
    outgoing.setOptions ({ "Cut", "Fade out", "Let it finish" });
    recordSwitch.setOptions ({ "Right away", "Like a normal press" });
    incoming.setOptions ({ "Start now", "Fade in" });
    {
        std::vector<juce::String> r;
        for (int i = 0; i < NUM_REPEATS; ++i)
            r.push_back (REPEAT_VALUES[i] > 0 ? juce::String (REPEAT_VALUES[i]) + juce::String (juce::CharPointer_UTF8 ("\xC3\x97"))
                                              : juce::String (juce::CharPointer_UTF8 ("\xE2\x88\x9E")));
        repeats.setOptions (r);
    }
    after.setOptions ({ "Keep looping", "Next step", "Back to first" });
    advance.setOptions ({ "Pedal press", "Automatically" });
    endOfList.setOptions ({ "Start over", "Stop", "Keep last" });
    {
        std::vector<juce::String> f;
        for (int i = 0; i < NUM_FADES; ++i)
            f.push_back (i == 0 ? juce::String ("Auto") : (FADE_MS[i] >= 1000 ? juce::String (FADE_MS[i] / 1000) + " s" : juce::String (FADE_MS[i])));
        fade.setOptions (f);
    }

    auto hook = [this] (dk::PillRow& row, std::function<void (GroupsConfig&, int)> fn)
    {
        row.onPick = [this, fn] (int i) { edit ([this, fn, i] (GroupsConfig& c) { fn (c, i); }); };
        addAndMakeVisible (row);
    };
    hook (timing,     [this] (GroupsConfig& c, int i) { c.g[(size_t) selected].timing = (Timing) i; });
    hook (outgoing,   [this] (GroupsConfig& c, int i) { c.g[(size_t) selected].outgoing = (Outgoing) i; });
    hook (recordSwitch, [this] (GroupsConfig& c, int i) { c.g[(size_t) selected].instantRecord = i == 0; });
    hook (incoming,   [this] (GroupsConfig& c, int i) { c.g[(size_t) selected].incoming = (Incoming) i; });
    hook (repeats,    [this] (GroupsConfig& c, int i) { c.g[(size_t) selected].repeats = i; });
    hook (after,      [this] (GroupsConfig& c, int i) { c.g[(size_t) selected].after = (AfterRepeats) i; });
    hook (advance,    [] (GroupsConfig& c, int i) { c.advance = (Advance) i; });
    hook (endOfList,  [] (GroupsConfig& c, int i) { c.endOfList = (EndOfList) i; });
    hook (fade,       [] (GroupsConfig& c, int i) { c.fadeIdx = i; });

    refresh();
}

GroupsPage::~GroupsPage() = default;

void GroupsPage::setConfig (const GroupsConfig& c) { config = c; refresh(); }
void GroupsPage::selectGroup (int group) { selected = std::clamp (group, 0, MAX_GROUPS - 1); refresh(); }
void GroupsPage::setSongName (const juce::String& n) { if (n != songName) { songName = n; repaint (headerArea); } }

void GroupsPage::setTrackNames (const std::array<juce::String, MAX_TRACKS>& names)
{
    if (names == trackNames)
        return;
    trackNames = names;
    repaint (tracksArea);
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

    for (int g = 0; g < MAX_GROUPS; ++g)
    {
        juce::String members;
        for (int t = 0; t < MAX_TRACKS; ++t)
            if (config.groupOf[(size_t) t] == g)
                members += (members.isEmpty() ? "" : ", ") + juce::String (t + 1);
        cards[(size_t) g]->set (juce::String::charToString ((juce::juce_wchar) GroupsConfig::letter (g)), juce::String (config.displayName (g)),
                                members.isEmpty() ? juce::String ("No tracks yet") : "Tracks " + members,
                                config.g[(size_t) g].mode, g == selected, config.trackCount (g) > 0);
    }
    for (int t = 0; t < MAX_TRACKS; ++t)
        trackLetters[(size_t) t]->setSelected (config.groupOf[(size_t) t]);

    const auto& s = config.g[(size_t) selected];
    const bool used = config.trackCount (selected) > 0;
    nameEditor.setText (juce::String (config.names[(size_t) selected]), false);
    nameEditor.setEnabled (used);
    for (int m = 0; m < 3; ++m)
    {
        modeBoxes[(size_t) m]->setOn ((int) s.mode == m);
        modeBoxes[(size_t) m]->setEnabled (used);
    }
    timing.setSelected ((int) s.timing);
    outgoing.setSelected ((int) s.outgoing);
    recordSwitch.setSelected (s.instantRecord ? 0 : 1);
    incoming.setSelected ((int) s.incoming);
    repeats.setSelected (s.repeats);
    after.setSelected ((int) s.after);
    advance.setSelected ((int) config.advance);
    endOfList.setSelected ((int) config.endOfList);
    fade.setSelected (config.fadeIdx);

    const bool inSet = s.mode != Mode::Free, step = s.mode == Mode::Step;
    const bool counting = step && config.advance == Advance::Auto;
    timing.setActive (used && inSet);
    outgoing.setActive (used && inSet);
    recordSwitch.setActive (used && inSet);
    incoming.setActive (used && inSet);
    repeats.setActive (counting);
    after.setActive (counting);
    advance.setActive (config.numSteps() > 0);
    endOfList.setActive (config.numSteps() > 0);
    fade.setActive (config.anyInSet());

    const GroupsConfig* presetsCfg[3] = { nullptr, nullptr, nullptr };
    static const GroupsConfig vc = GroupsConfig::presetVerseChorus(), song = GroupsConfig::presetSongInSteps(), free_ = GroupsConfig::presetAllFree();
    presetsCfg[0] = &vc; presetsCfg[1] = &song; presetsCfg[2] = &free_;
    int active = -1;
    for (int i = 0; i < 3; ++i)
        if (config == *presetsCfg[i])
            active = i;
    presets.setSelected (active);

    resized();
    repaint();
}

//==============================================================================
void GroupsPage::resized()
{
    const auto b = getLocalBounds();
    headerArea = b.withHeight (92);
    presets.setBounds (headerArea.getRight() - 28 - 380, 24, 380, 44);

    const int padX = 28, padY = 20, gap = 20, leftW = 350, rightW = 300;
    const int bodyTop = headerArea.getBottom() + padY, bodyH = b.getHeight() - bodyTop - padY;

    // ---- left: tracks card + group cards
    leftCard = { padX, bodyTop, leftW, bodyH };
    tracksArea = { padX, bodyTop, leftW, 16 + 23 + MAX_TRACKS * 50 + 16 };
    for (int t = 0; t < MAX_TRACKS; ++t)
        trackLetters[(size_t) t]->setBounds (tracksArea.getRight() - 16 - 174, tracksArea.getY() + 16 + 23 + t * 50, 174, 50);
    {
        int y = tracksArea.getBottom() + 18;
        const int cardH = juce::jlimit (54, 64, (bodyTop + bodyH - y - 3 * 10) / MAX_GROUPS);
        for (int g = 0; g < MAX_GROUPS; ++g)
        {
            cards[(size_t) g]->setBounds (padX, y, leftW, cardH);
            y += cardH + 10;
        }
    }

    // ---- middle: selected group
    const int midX = padX + leftW + gap, midW = b.getWidth() - padX - rightW - gap - midX;
    middleCard = { midX, bodyTop, midW, bodyH };
    const auto& s = config.g[(size_t) selected];
    const bool inSet = s.mode != Mode::Free, step = s.mode == Mode::Step;
    const int ix = midX + 24, iw = midW - 48;

    const int rowH = 62, modeLabelH = 21, modeH = 108, pillBlock = 13 + 8 + 40, sentenceH = 92;
    int blocks = rowH + (modeLabelH + modeH) + (inSet ? 3 * pillBlock : 0) + (step ? 2 * pillBlock : 0);
    const int n = 2 + (inSet ? 3 : 0) + (step ? 2 : 0);
    const int free_ = bodyH - 44 - blocks - sentenceH;
    const int vgap = juce::jlimit (4, 18, free_ / juce::jmax (1, n));

    int y = bodyTop + 22;
    letterBox = { ix, y + (rowH - 56) / 2, 56, 56 };
    nameEditor.setBounds (ix + 56 + 14, y + 16 + 2, iw - 56 - 14, 44);
    labelAt[0] = { ix + 56 + 14, y, iw - 70, 16 };
    y += rowH + vgap;
    labelAt[1] = { ix, y, iw, 16 };
    y += modeLabelH;
    {
        const int w3 = (iw - 16) / 3;
        for (int m = 0; m < 3; ++m)
            modeBoxes[(size_t) m]->setBounds (ix + m * (w3 + 8), y, w3, modeH);
    }
    y += modeH + vgap;

    auto placeRow = [&] (int labelIdx, dk::PillRow& row, bool show)
    {
        row.setVisible (show);
        labelAt[(size_t) labelIdx] = show ? juce::Rectangle<int> (ix, y, iw, 16) : juce::Rectangle<int>();
        if (! show)
            return;
        row.setBounds (ix, y + 21, iw, 40);
        y += pillBlock + vgap;
    };
    placeRow (2, timing, inSet);
    placeRow (3, outgoing, inSet);
    placeRow (8, recordSwitch, inSet);
    placeRow (4, repeats, step);
    placeRow (5, after, step);

    sentenceBox = { ix, middleCard.getBottom() - 22 - sentenceH, iw, sentenceH };

    // ---- right: sequence
    rightCard = { b.getWidth() - padX - rightW, bodyTop, rightW, bodyH };
    {
        const int rx = rightCard.getX() + 18, rw = rightW - 36;
        int ry = rightCard.getY() + 18 + 30 + 14;
        const int steps = config.numSteps();
        if (steps > 0)
            ry += steps * 52 + (steps - 1) * 8 + 18;
        else
            ry += 96;
        labelAt[6] = { rx, ry, rw, 16 };
        advance.setBounds (rx, ry + 21, rw, 36);
        ry += 21 + 36 + 14;
        labelAt[7] = { rx, ry, rw, 16 };
        endOfList.setBounds (rx, ry + 21, rw, 36);
        ry += 21 + 36 + 14;
        fadeLabel = { rx, ry, rw, 16 };
        fade.setBounds (rx, ry + 21, rw, 36);
        ry += 21 + 36 + 14;
        incomingLabel = { rx, ry, rw, 16 };
        incoming.setBounds (rx, ry + 21, rw, 36);
    }
}

//==============================================================================
void GroupsPage::paint (juce::Graphics& g)
{
    g.fillAll (th::bgApp);

    // ---- header
    g.setColour (th::fgPrimary);
    g.setFont (dk::Fonts::make (dk::Face::BarlowCondensed, 32.0f, 700, 1.0f));
    g.drawText ("GROUPS", 28, 14, 400, 40, juce::Justification::bottomLeft, false);
    {
        const auto lead = juce::String ("Saved with the song ");
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 14.0f, 400));
        g.setColour (th::fgSecondary);
        g.drawText (lead, 28, 56, 200, 20, juce::Justification::centredLeft, false);
        const int w = (int) dk::Fonts::make (dk::Face::Barlow, 14.0f, 400).getStringWidthFloat (lead);
        g.setColour (th::fgSoft);
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 14.0f, 600));
        g.drawText (songName.isEmpty() ? juce::String ("(no song selected)") : songName, 28 + w + 4, 56, 500, 20, juce::Justification::centredLeft, true);
    }
    dk::drawSectionLabel (g, { presets.getX() - 110, 24, 100, 44 }, "START FROM", juce::Justification::centredRight);
    g.setColour (th::lineHairline);
    g.fillRect (0, headerArea.getBottom() - 1, getWidth(), 1);

    // ---- left card: tracks
    dk::drawCard (g, tracksArea.toFloat());
    dk::drawSectionLabel (g, { tracksArea.getX() + 16, tracksArea.getY() + 16, tracksArea.getWidth() - 32, 16 }, "PUT EACH TRACK IN A GROUP");
    for (int t = 0; t < MAX_TRACKS; ++t)
    {
        const int ry = tracksArea.getY() + 16 + 23 + t * 50;
        g.setColour (th::fgPrimary);
        g.setFont (dk::Fonts::make (dk::Face::JetBrainsMono, 22.0f, 700));
        g.drawText (juce::String (t + 1), tracksArea.getX() + 16, ry, 26, 50, juce::Justification::centredLeft, false);
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 16.0f, 600));
        g.drawText (trackNames[(size_t) t], tracksArea.getX() + 16 + 36, ry, tracksArea.getWidth() - 32 - 36 - 180, 50, juce::Justification::centredLeft, true);
    }

    // ---- middle card
    dk::drawCard (g, middleCard.toFloat());
    {
        const auto& s = config.g[(size_t) selected];
        g.setColour (modeColour (s.mode));
        g.fillRoundedRectangle (letterBox.toFloat(), 12.0f);
        g.setColour (th::bgApp);
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 28.0f, 700));
        g.drawText (juce::String::charToString ((juce::juce_wchar) GroupsConfig::letter (selected)), letterBox, juce::Justification::centred, false);
        g.setColour (th::fgSecondary);
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 12.0f, 700, 1.4f));
        g.drawText ("GROUP NAME", labelAt[0], juce::Justification::centredLeft, false);

        dk::drawSectionLabel (g, labelAt[1], "HOW THIS GROUP BEHAVES");
        if (! labelAt[2].isEmpty()) dk::drawSectionLabel (g, labelAt[2], "WHEN YOU PRESS ITS PEDAL, SWITCH");
        if (! labelAt[3].isEmpty()) dk::drawSectionLabel (g, labelAt[3], "THE GROUP THAT WAS PLAYING");
        if (! labelAt[8].isEmpty()) dk::drawSectionLabel (g, labelAt[8], "RECORD ON AN EMPTY TRACK SWITCHES");
        if (! labelAt[4].isEmpty()) dk::drawSectionLabel (g, labelAt[4], "PLAY IT");
        if (! labelAt[5].isEmpty()) dk::drawSectionLabel (g, labelAt[5], "THEN");

        g.setColour (th::bgApp);
        g.fillRoundedRectangle (sentenceBox.toFloat(), 12.0f);
        g.setColour (th::lineHairline);
        g.drawRoundedRectangle (sentenceBox.toFloat().reduced (0.5f), 12.0f, 1.0f);
        g.setColour (th::fgSoft);
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 15.0f, 400));
        g.drawFittedText (juce::String (describeGroup (config, selected)), sentenceBox.reduced (16, 12), juce::Justification::topLeft, 4, 1.0f);
    }

    // ---- right card: sequence
    dk::drawCard (g, rightCard.toFloat());
    {
        const int rx = rightCard.getX() + 18, rw = rightCard.getWidth() - 36;
        g.setColour (th::fgPrimary);
        g.setFont (dk::Fonts::make (dk::Face::BarlowCondensed, 24.0f, 700, 1.0f));
        g.drawText ("SEQUENCE", rx, rightCard.getY() + 18, rw, 30, juce::Justification::centredLeft, false);

        int ry = rightCard.getY() + 18 + 30 + 14;
        int idx = 0;
        for (int gi = 0; gi < MAX_GROUPS; ++gi)
        {
            if (! config.isStep (gi) || config.trackCount (gi) == 0)
                continue;
            ++idx;
            const juce::Rectangle<float> row ((float) rx, (float) ry, (float) rw, 52.0f);
            g.setColour (th::bgLaneElevated);
            g.fillRoundedRectangle (row, 10.0f);
            g.setColour (th::fgSecondary);
            g.setFont (dk::Fonts::make (dk::Face::JetBrainsMono, 14.0f, 500));
            g.drawText (juce::String (idx), row.withX (row.getX() + 12).withWidth (20), juce::Justification::centredLeft, false);
            const auto chip = juce::Rectangle<float> (row.getX() + 42, row.getY() + 11, 30, 30);
            g.setColour (th::stateRec);
            g.fillRoundedRectangle (chip, 7.0f);
            g.setColour (th::bgApp);
            g.setFont (dk::Fonts::make (dk::Face::Barlow, 16.0f, 700));
            g.drawText (juce::String::charToString ((juce::juce_wchar) GroupsConfig::letter (gi)), chip, juce::Justification::centred, false);
            g.setColour (th::fgPrimary);
            g.setFont (dk::Fonts::make (dk::Face::Barlow, 16.0f, 700));
            g.drawText (juce::String (config.displayName (gi)), row.withTrimmedLeft (84).withTrimmedRight (50), juce::Justification::centredLeft, true);
            const int rep = config.repeatCount (gi);
            g.setColour (th::fgSoft);
            g.setFont (dk::Fonts::make (dk::Face::JetBrainsMono, 15.0f, 500));
            g.drawText (rep > 0 ? juce::String (rep) + juce::String (juce::CharPointer_UTF8 ("\xC3\x97")) : juce::String (juce::CharPointer_UTF8 ("\xE2\x88\x9E")),
                        row.withTrimmedRight (12), juce::Justification::centredRight, false);
            ry += 52 + 8;
        }
        if (idx == 0)
        {
            g.setColour (th::fgSecondary);
            g.setFont (dk::Fonts::make (dk::Face::Barlow, 15.0f, 400));
            g.drawFittedText ("No groups are set to Step. Set two or more groups to Step to play them one after another, like intro, verse, chorus.",
                              { rx, ry, rw, 90 }, juce::Justification::topLeft, 5, 1.0f);
        }

        dk::drawSectionLabel (g, labelAt[6], "MOVE ON");
        dk::drawSectionLabel (g, labelAt[7], "AFTER THE LAST STEP");
        dk::drawSectionLabel (g, fadeLabel, "FADE TIME (MS)");
        dk::drawSectionLabel (g, incomingLabel, "WHEN THIS GROUP STARTS");

        g.setColour (th::fgSecondary);
        g.setFont (dk::Fonts::make (dk::Face::Barlow, 13.0f, 400));
        g.drawFittedText ("Pedal: tap a group's button to queue it, tap again to cancel, double-tap to switch right now.",
                          { rx, rightCard.getBottom() - 18 - 56, rw, 56 }, juce::Justification::bottomLeft, 3, 1.0f);
    }
}
