#include "DrumsPage.h"
#include "../Audio/PluginIdentity.h"
#include "CreditsView.h"
#include "Theme.h"

#include <cmath>

namespace th = miggy::theme;

namespace
{
constexpr int kCardHeight = 138;
constexpr int kCardGap = 12;
constexpr int kMaxSteps = 28;   // 7 beats x 4

const juce::String kFavKey = "*fav";

struct StepRow
{
    float v[kMaxSteps] {};     // 0 = no hit, else velocity 0.2..1
};

juce::String sigText (int beats, bool compound = false) { return juce::String (tempo::signatureText (beats, compound)); }
}

//==============================================================================
struct DrumsPage::Card
{
    drums::GrooveInfo info;
    std::shared_ptr<const drums::Groove> groove;
    int stepsPerBar = 16;
    int stepsPerBeat = 4;        ///< 4 = 16th grid, 3 = triplet / compound grid (shuffle, swing, 6/8, 12/8)
    std::vector<std::array<StepRow, 3>> bars;   // per bar: KICK, SNR, HAT
    juce::Rectangle<int> bounds;
};

//==============================================================================
class DrumsPage::GenreList final : public juce::Component
{
public:
    struct Row { juce::String key, label; int count = 0; };

    void setRows (std::vector<Row> r, const juce::String& sel)
    {
        rows = std::move (r);
        selected = sel;
        repaint();
    }
    void setSelected (const juce::String& s) { selected = s; repaint(); }
    std::function<void (const juce::String&)> onSelect;

    void paint (juce::Graphics& g) override
    {
        int y = 0;
        for (const auto& r : rows)
        {
            const auto b = juce::Rectangle<float> (0.0f, (float) y, (float) getWidth(), 38.0f).reduced (0.5f);
            const bool on = r.key == selected;
            if (on)
            {
                g.setColour (th::bgLaneElevated);
                g.fillRoundedRectangle (b, 8.0f);
                g.setColour (th::lineStrong);
                g.drawRoundedRectangle (b, 8.0f, 1.0f);
            }
            g.setColour (on ? th::statePlay : th::drumHat);
            g.setFont (th::labelFont (14.0f, true));
            g.drawText (r.label, b.reduced (10, 0).toNearestInt(), juce::Justification::centredLeft, true);
            g.setColour (on ? th::statePlay.withAlpha (0.7f) : th::fgTertiary);
            g.setFont (th::numericFont (11.0f));
            g.drawText (juce::String (r.count), b.reduced (10, 0).toNearestInt(), juce::Justification::centredRight, false);
            y += 40;
        }
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        const int i = e.y / 40;
        if (i >= 0 && i < (int) rows.size() && onSelect)
            onSelect (rows[(size_t) i].key);
    }
    int preferredHeight() const { return (int) rows.size() * 40; }

private:
    std::vector<Row> rows;
    juce::String selected;
};

//==============================================================================
class DrumsPage::GrooveGrid final : public juce::Component
{
public:
    explicit GrooveGrid (DrumsPage& o) : owner (o) {}

    std::vector<Card> cards;
    juce::String playingId, inSongId;
    int playheadCard = -1;
    int playheadBar = 0;
    double playheadStep = 0.0;
    double stepMs = 125.0;

    void layoutCards (int width)
    {
        const int cols = width >= 560 ? 2 : 1;
        const int cw = (width - (cols - 1) * kCardGap) / cols;
        for (size_t i = 0; i < cards.size(); ++i)
            cards[i].bounds = { (int) (i % (size_t) cols) * (cw + kCardGap), (int) (i / (size_t) cols) * (kCardHeight + kCardGap),
                                cw, kCardHeight };
        const int rows = ((int) cards.size() + cols - 1) / cols;
        setSize (width, std::max (40, rows * (kCardHeight + kCardGap)));
    }

    int cardAt (juce::Point<int> p) const
    {
        for (size_t i = 0; i < cards.size(); ++i)
            if (cards[i].bounds.contains (p))
                return (int) i;
        return -1;
    }

    void repaintCard (int i)
    {
        if (i >= 0 && i < (int) cards.size())
            repaint (cards[(size_t) i].bounds.expanded (2));
    }

    void paint (juce::Graphics& g) override
    {
        for (size_t i = 0; i < cards.size(); ++i)
            if (g.getClipBounds().intersects (cards[i].bounds))
                paintCard (g, cards[i], cards[i].bounds, (int) i == playheadCard);
    }

    void paintCard (juce::Graphics& g, const Card& c, juce::Rectangle<int> b, bool hasPlayhead) const
    {
        const bool playing = c.info.id == playingId;
        const bool inSong = c.info.id == inSongId;
        const auto f = b.toFloat().reduced (0.5f);
        g.setColour (playing || (int) (&c - cards.data()) == hoverIndex ? th::bgCardActive : th::bgCard);
        g.fillRoundedRectangle (f, 12.0f);
        g.setColour (playing ? th::statePlay : (inSong ? th::lineInSong : th::lineBorder));
        g.drawRoundedRectangle (f, 12.0f, 1.0f);

        // play / pause disc
        const auto disc = juce::Rectangle<float> ((float) b.getX() + 14.0f, (float) b.getY() + 12.0f, 38.0f, 38.0f);
        if (playing)
        {
            g.setColour (th::statePlay);
            g.fillEllipse (disc);
            g.setColour (th::bgApp);
            g.fillRect (disc.getCentreX() - 6.0f, disc.getCentreY() - 7.0f, 4.0f, 14.0f);
            g.fillRect (disc.getCentreX() + 2.0f, disc.getCentreY() - 7.0f, 4.0f, 14.0f);
        }
        else
        {
            g.setColour (th::lineStrong);
            g.drawEllipse (disc.reduced (0.5f), 1.0f);
            juce::Path tri;
            tri.addTriangle (disc.getCentreX() - 4.0f, disc.getCentreY() - 8.0f, disc.getCentreX() - 4.0f,
                             disc.getCentreY() + 8.0f, disc.getCentreX() + 8.0f, disc.getCentreY());
            g.setColour (th::statePlay);
            g.fillPath (tri);
        }

        // tags (right to left)
        int tagRight = b.getRight() - 14;
        auto drawTag = [&] (const juce::String& text, bool filled)
        {
            g.setFont (th::labelFont (10.5f, true));
            const int w = (int) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), text) + 14;
            const auto r = juce::Rectangle<float> ((float) (tagRight - w), (float) b.getY() + 14.0f, (float) w, 18.0f);
            if (filled)
            {
                g.setColour (th::statePlay);
                g.fillRoundedRectangle (r, 4.0f);
                g.setColour (th::bgApp);
            }
            else
            {
                g.setColour (th::lineStrong);
                g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);
                g.setColour (th::fgSecondary);
            }
            g.drawText (text, r.toNearestInt(), juce::Justification::centred, false);
            tagRight -= w + 6;
        };
        if (inSong)
            drawTag ("IN SONG", true);
        if (c.info.hasFill)
            drawTag ("+ FILL", false);
        if (owner.ctl.isFavourite (c.info.id))
            drawTag (juce::String (juce::CharPointer_UTF8 ("\xe2\x98\x85")), false);

        const int textX = b.getX() + 62;
        g.setColour (th::fgPrimary);
        g.setFont (th::labelFont (16.0f, true));
        g.drawText (c.info.name, textX, b.getY() + 10, std::max (40, tagRight - textX), 22, juce::Justification::centredLeft, true);
        g.setColour (th::fgSecondary);
        g.setFont (th::numericFont (12.0f));
        const auto dotSep = juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 "));
        g.drawText (juce::String (c.info.bpm) + " BPM" + dotSep + sigText (c.info.beatsPerBar, c.info.compound) + dotSep
                        + drums::feelText (c.info.feel) + (c.info.authored ? juce::String() : juce::String ("  (GMD)")),
                    textX, b.getY() + 32, b.getRight() - textX - 10, 16, juce::Justification::centredLeft, true);

        // step rows
        const int steps = c.stepsPerBar;
        const int bar = hasPlayhead ? juce::jlimit (0, (int) c.bars.size() - 1, playheadBar) : 0;
        static const char* labels[3] = { "KICK", "SNR", "HAT" };
        const juce::Colour colours[3] = { th::statePlay, th::stateRec, th::drumHat };
        const int labelW = 34;
        const int x0 = b.getX() + 16 + labelW;
        const int availW = b.getWidth() - 32 - labelW;
        const int perBeat = std::max (1, c.stepsPerBeat);
        const int groups = (steps + perBeat - 1) / perBeat;
        const float gap = 2.0f, groupGap = 6.0f;
        const float cellW = ((float) availW - gap * (float) (steps - groups) - groupGap * (float) (groups - 1)) / (float) steps;
        for (int row = 0; row < 3; ++row)
        {
            const float cy = (float) b.getY() + 66.0f + (float) row * 22.0f;
            g.setColour (th::fgTertiary);
            g.setFont (th::labelFont (10.0f, true));
            g.drawText (labels[row], b.getX() + 16, (int) cy - 4, labelW, 18, juce::Justification::centredLeft, false);
            float x = (float) x0;
            for (int s = 0; s < steps; ++s)
            {
                const float v = c.bars[(size_t) bar][(size_t) row].v[s];
                float pulse = 0.0f;
                bool current = false;
                if (hasPlayhead)
                {
                    double age = playheadStep - (double) s;
                    if (age < 0.0) age += steps;
                    current = (int) std::floor (playheadStep) == s;
                    pulse = (float) std::exp (-age * stepMs / 85.0);
                }
                juce::Colour col = th::stepEmpty;
                float h = 10.0f;
                if (v > 0.0f)
                {
                    col = colours[row].withAlpha (0.55f + 0.4f * v);
                    if (hasPlayhead)
                    {
                        col = th::interpolate (col.withAlpha (1.0f), th::stepHit, pulse);
                        h += 5.0f * pulse;
                    }
                }
                else if (current)
                    col = th::lineStrong;
                g.setColour (col);
                g.fillRoundedRectangle (x, cy + 5.0f - h * 0.5f, cellW, h, 2.0f);
                x += cellW + (((s + 1) % perBeat == 0) ? groupGap : gap);
            }
        }
    }

    //==========================================================================
    void mouseMove (const juce::MouseEvent& e) override
    {
        const int i = cardAt (e.getPosition());
        if (i != hoverIndex)
        {
            const int old = hoverIndex;
            hoverIndex = i;
            repaintCard (old);
            repaintCard (i);
        }
    }
    void mouseExit (const juce::MouseEvent&) override
    {
        const int old = hoverIndex;
        hoverIndex = -1;
        repaintCard (old);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        downCard = cardAt (e.getPosition());
        dragging = false;
        if (e.mods.isPopupMenu() && downCard >= 0)
            showMenu (downCard);
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (downCard < 0 || dragging || e.mods.isPopupMenu() || e.getDistanceFromDragStart() < 8)
            return;
        dragging = true;
        const auto& c = cards[(size_t) downCard];
        juce::Image img (juce::Image::ARGB, c.bounds.getWidth(), c.bounds.getHeight(), true);
        {
            juce::Graphics ig (img);
            ig.setOpacity (0.85f);
            paintCard (ig, c, c.bounds.withZeroOrigin(), false);
        }
        if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor (this))
            container->startDragging ("groove:" + c.info.id, this, juce::ScaledImage (img), true, nullptr, &e.source);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (dragging || e.mods.isPopupMenu() || downCard < 0 || downCard != cardAt (e.getPosition()))
            return;
        const auto& id = cards[(size_t) downCard].info.id;
        if (owner.ctl.previewId() == id)
            owner.ctl.stopPreview();
        else
            owner.ctl.startPreview (id);
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        const int i = cardAt (e.getPosition());
        if (i >= 0)
            owner.useGroove (cards[(size_t) i].info.id, false);
    }

    void showMenu (int index)
    {
        const auto id = cards[(size_t) index].info.id;
        juce::PopupMenu m;
        const bool previewing = owner.ctl.previewId() == id;
        m.addItem (1, previewing ? "Stop preview" : "Preview");
        m.addItem (2, "Use in this song");
        m.addItem (3, "Use only as count-in");
        m.addItem (4, owner.ctl.isFavourite (id) ? "Remove from favourites" : "Add to favourites");
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMinimumWidth (200),
                         [id, previewing, safe = juce::Component::SafePointer<GrooveGrid> (this)] (int result)
                         {
                             if (safe == nullptr)
                                 return;
                             auto& owner = safe->owner;
                             switch (result)
                             {
                                 case 1: if (previewing) owner.ctl.stopPreview(); else owner.ctl.startPreview (id); break;
                                 case 2: owner.useGroove (id, false); break;
                                 case 3: owner.useGroove (id, true); break;
                                 case 4: owner.ctl.toggleFavourite (id); break;
                                 default: break;
                             }
                         });
    }

private:
    DrumsPage& owner;
    int downCard = -1;
    int hoverIndex = -1;
    bool dragging = false;
};

//==============================================================================
class DrumsPage::DropZone final : public juce::Component,
                                  public juce::DragAndDropTarget
{
public:
    explicit DropZone (DrumsPage& o) : owner (o) {}

    void setContent (const juce::String& nameIn, const juce::String& metaIn)
    {
        if (nameIn == name && metaIn == meta)
            return;
        name = nameIn;
        meta = metaIn;
        repaint();
    }

    /** Eases the hover highlight; returns true while still animating. */
    bool tickAnim()
    {
        const float target = hover ? 1.0f : 0.0f;
        if (std::abs (amount - target) < 0.01f)
        {
            if (! juce::approximatelyEqual (amount, target)) { amount = target; repaint(); }
            return false;
        }
        amount += (target - amount) * 0.35f;
        repaint();
        return true;
    }

    bool isInterestedInDragSource (const SourceDetails& d) override { return d.description.toString().startsWith ("groove:"); }
    void itemDragEnter (const SourceDetails&) override { hover = true; }
    void itemDragExit (const SourceDetails&) override { hover = false; }
    void itemDropped (const SourceDetails& d) override
    {
        hover = false;
        owner.useGroove (d.description.toString().fromFirstOccurrenceOf ("groove:", false, false), false);
    }

    void paint (juce::Graphics& g) override
    {
        const float inset = 6.0f - 5.0f * amount;
        const auto b = getLocalBounds().toFloat().reduced (inset);
        g.setColour (th::interpolate (th::bgCard, th::bgLaneElevated, amount));
        g.fillRoundedRectangle (b, 12.0f);

        juce::Path p;
        p.addRoundedRectangle (b.reduced (1.0f), 12.0f);
        juce::Path dashed;
        const float dashes[] = { 6.0f, 5.0f };
        juce::PathStrokeType (2.0f).createDashedStroke (dashed, p, dashes, 2);
        g.setColour (th::interpolate (th::lineStrong, th::statePlay, amount));
        g.fillPath (dashed);

        auto inner = b.reduced (14.0f, 12.0f).toNearestInt();
        if (name.isNotEmpty())
        {
            g.setColour (th::fgSecondary);
            g.setFont (th::labelFont (10.5f, true));
            g.drawText ("GROOVE", inner.removeFromTop (14), juce::Justification::centredLeft, false);
            g.setColour (th::fgPrimary);
            g.setFont (th::displayFont (21.0f, true));
            g.drawText (name, inner.removeFromTop (30), juce::Justification::centredLeft, true);
            g.setColour (th::fgSecondary);
            g.setFont (th::numericFont (12.0f));
            g.drawText (meta, inner.removeFromTop (18), juce::Justification::centredLeft, true);
        }
        g.setColour (hover ? th::statePlay : th::fgSecondary);
        g.setFont (th::labelFont (12.0f));
        g.drawText (hover ? "Drop to use this groove" : (name.isEmpty() ? "Drag a groove here" : "Drop to replace"),
                    inner.removeFromBottom (18), juce::Justification::centred, true);
    }

private:
    DrumsPage& owner;
    juce::String name, meta;
    bool hover = false;
    float amount = 0.0f;
};

//==============================================================================
/** The plugin's own editor in a native window (choose its kit / preset there). */
class DrumsPage::EditorWindow final : public juce::DocumentWindow
{
public:
    EditorWindow (juce::AudioProcessorEditor* editor, const juce::String& titleText, std::function<void()> onClose)
        : DocumentWindow (titleText, th::bgApp, DocumentWindow::closeButton), closeCallback (std::move (onClose))
    {
        setUsingNativeTitleBar (true);
        setContentOwned (editor, true);
        setResizable (editor->isResizable(), false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }
    void closeButtonPressed() override
    {
        if (closeCallback)
            closeCallback();   // deferred by the owner: it deletes this window
    }

private:
    std::function<void()> closeCallback;
};

//==============================================================================
/** Note-map editor: preset, one number per piece (click the name to hear it), test run. */
class DrumsPage::MapPanel final : public juce::Component
{
public:
    explicit MapPanel (drums::DrumController& c) : ctl (c)
    {
        const auto& presets = drums::noteMapPresets();
        for (size_t i = 0; i < presets.size(); ++i)
            preset.addItem (presets[i].name, (int) i + 1);
        preset.addItem ("Custom (edit below)", 100);
        preset.onChange = [this]
        {
            if (building) return;
            const int id = preset.getSelectedId();
            ctl.setNoteMapPreset (id == 100 ? juce::String ("custom") : juce::String (drums::noteMapPresets()[(size_t) (id - 1)].id));
            reload();
        };
        preset.setColour (juce::ComboBox::backgroundColourId, th::bgLane);
        preset.setColour (juce::ComboBox::textColourId, th::fgPrimary);
        preset.setColour (juce::ComboBox::outlineColourId, th::lineStrong);
        preset.setColour (juce::ComboBox::arrowColourId, th::fgSecondary);
        addAndMakeVisible (preset);

        hint.setFont (th::labelFont (11.5f));
        hint.setColour (juce::Label::textColourId, th::fgSecondary);
        hint.setJustificationType (juce::Justification::topLeft);
        hint.setMinimumHorizontalScale (1.0f);
        hint.setText (drums::mappingHintFor (ctl.instrumentName()), juce::dontSendNotification);
        addAndMakeVisible (hint);

        for (int i = 0; i < drums::kNumRoles; ++i)
        {
            names[i] = std::make_unique<miggy::PillButton> (drums::roleName ((drums::Role) i));
            names[i]->onClick = [this, i] { ctl.testHit ((drums::Role) i); };
            addAndMakeVisible (*names[i]);
            edits[i].setInputRestrictions (3, "0123456789-");
            edits[i].setJustification (juce::Justification::centred);
            edits[i].setFont (th::numericFont (14.0f));
            edits[i].setColour (juce::TextEditor::backgroundColourId, th::bgLane);
            edits[i].setColour (juce::TextEditor::textColourId, th::fgPrimary);
            edits[i].setColour (juce::TextEditor::outlineColourId, th::lineStrong);
            edits[i].setColour (juce::TextEditor::focusedOutlineColourId, th::statePlay);
            auto commit = [this, i]
            {
                if (building) return;
                const auto t = edits[i].getText().trim();
                const int v = t.isEmpty() || t == "-" ? -1 : t.getIntValue();
                ctl.setCustomNote ((drums::Role) i, v);
                reload();
            };
            edits[i].onReturnKey = commit;
            edits[i].onFocusLost = commit;
            addAndMakeVisible (edits[i]);
            labels[i].setFont (th::labelFont (11.5f));
            labels[i].setColour (juce::Label::textColourId, th::fgTertiary);
            addAndMakeVisible (labels[i]);
        }
        testAll.onClick = [this] { ctl.testHits(); };
        addAndMakeVisible (testAll);
        reload();
        setSize (340, 76 + 40 + drums::kNumRoles * 32 + 56);
    }

    void reload()
    {
        building = true;
        const auto& m = ctl.noteMapSetting();
        int sel = 100;
        for (size_t i = 0; i < drums::noteMapPresets().size(); ++i)
            if (m.id == drums::noteMapPresets()[i].id)
                sel = (int) i + 1;
        preset.setSelectedId (sel, juce::dontSendNotification);
        const auto notes = m.effective();
        for (int i = 0; i < drums::kNumRoles; ++i)
        {
            edits[i].setText (notes[(size_t) i] < 0 ? juce::String ("-") : juce::String (notes[(size_t) i]), juce::dontSendNotification);
            labels[i].setText ("Stackr " + juce::String (drums::stackrNote ((drums::Role) i)) + " >", juce::dontSendNotification);
        }
        building = false;
    }

    void paint (juce::Graphics& g) override { g.fillAll (th::bgPanel); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12);
        preset.setBounds (r.removeFromTop (30));
        r.removeFromTop (6);
        hint.setBounds (r.removeFromTop (44));
        r.removeFromTop (6);
        for (int i = 0; i < drums::kNumRoles; ++i)
        {
            auto row = r.removeFromTop (32);
            names[i]->setBounds (row.removeFromLeft (120).reduced (0, 2));
            row.removeFromLeft (8);
            labels[i].setBounds (row.removeFromLeft (100));
            edits[i].setBounds (row.removeFromLeft (60).reduced (0, 2));
        }
        r.removeFromTop (8);
        testAll.setBounds (r.removeFromTop (34));
    }

private:
    drums::DrumController& ctl;
    juce::ComboBox preset;
    juce::Label hint, labels[drums::kNumRoles];
    std::unique_ptr<miggy::PillButton> names[drums::kNumRoles];
    juce::TextEditor edits[drums::kNumRoles];
    miggy::PillButton testAll { "Test hits" };
    bool building = false;
};

//==============================================================================
DrumsPage::DrumsPage (drums::DrumController& controller)
    : ctl (controller), vblank (this, [this] { frame(); })
{
    auto styleLabel = [] (juce::Label& l, juce::Font f, juce::Colour c)
    {
        l.setFont (f);
        l.setColour (juce::Label::textColourId, c);
    };

    title.setText ("DRUMS", juce::dontSendNotification);
    styleLabel (title, th::displayFont (26.0f, true), th::fgPrimary);
    subtitle.setText ("Real drummer grooves (Groove MIDI Dataset) - click to hear, drag onto the song", juce::dontSendNotification);
    styleLabel (subtitle, th::labelFont (12.0f), th::fgSecondary);
    kitLabel.setText ("KIT", juce::dontSendNotification);
    styleLabel (kitLabel, th::labelFont (11.0f, true), th::fgSecondary);
    kitLabel.setJustificationType (juce::Justification::centredRight);
    startLabel.setText ("START DRUMS", juce::dontSendNotification);
    fillLabel.setText ("PLAY A FILL", juce::dontSendNotification);
    levelLabel.setText ("LEVEL", juce::dontSendNotification);
    for (auto* l : { &startLabel, &fillLabel, &levelLabel })
        styleLabel (*l, th::labelFont (11.0f, true), th::fgSecondary);
    styleLabel (hint, th::labelFont (12.0f), th::fgSecondary);
    hint.setJustificationType (juce::Justification::topLeft);
    hint.setText ("Pedal: drums start/stop, fill now and tap tempo - assign them on the Pedal Setup page. "
                  "Right-click a groove for more.", juce::dontSendNotification);
    styleLabel (startNote, th::labelFont (11.5f), th::stateOverdub);
    styleLabel (kitStatus, th::labelFont (11.5f), th::stateRec);
    styleLabel (creditLabel, th::labelFont (10.5f), th::fgTertiary);
    creditLabel.setJustificationType (juce::Justification::centredRight);
    creditLabel.setMinimumHorizontalScale (0.8f);
    creditsButton.setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    creditsButton.setColour (juce::TextButton::textColourOffId, th::fgSecondary);
    creditsButton.onClick = [this] { miggy::showCredits (ctl.library().root()); };

    search.setTextToShowWhenEmpty ("Search grooves", th::fgTertiary);
    search.setFont (th::labelFont (14.0f));
    search.setColour (juce::TextEditor::backgroundColourId, th::bgLane);
    search.setColour (juce::TextEditor::textColourId, th::fgPrimary);
    search.setColour (juce::TextEditor::outlineColourId, th::lineStrong);
    search.setColour (juce::TextEditor::focusedOutlineColourId, th::statePlay);
    search.onTextChange = [this] { rebuildCards(); };

    {
        static const char* names[5] = { "All feels", "Straight", "Shuffle", "Swing", "Half-time" };
        static const unsigned masks[5] = { 0u, drums::FeelStraight, drums::FeelShuffle, drums::FeelSwing, drums::FeelHalfTime };
        for (int i = 0; i < 5; ++i)
        {
            feelButtons[i] = std::make_unique<miggy::PillButton> (names[i]);
            const unsigned m = masks[i];
            feelButtons[i]->onClick = [this, m]
            {
                feelFilter = m;
                for (int k = 0; k < 5; ++k)
                    feelButtons[k]->setToggleState (masks[k] == feelFilter, juce::dontSendNotification);
                rebuildCards();
            };
            feelButtons[i]->setToggleState (i == 0, juce::dontSendNotification);
            addAndMakeVisible (*feelButtons[i]);
        }
    }

    genres = std::make_unique<GenreList>();
    genres->onSelect = [this] (const juce::String& key)
    {
        selectedGenre = key;
        genres->setSelected (key);
        rebuildCards();
    };
    grid = std::make_unique<GrooveGrid> (*this);
    viewport.setViewedComponent (grid.get(), false);
    viewport.setScrollBarsShown (true, false);
    dropZone = std::make_unique<DropZone> (*this);

    for (int i = 0; i < 3; ++i)
    {
        startButtons[i].onClick = [this, i]
        {
            if (! buildingUi)
                ctl.setStartMode ((drums::StartMode) i, false);
        };
        const int bars[3] = { 0, 4, 8 };
        fillButtons[i].onClick = [this, i, bars]
        {
            if (! buildingUi)
                ctl.setFillEvery (bars[i]);
        };
    }
    transportButton.onClick = [this] { ctl.toggleStartStop(); };
    fillNowButton.onClick = [this] { ctl.playFill(); };
    fillNowButton.setAccent (th::stateRec);
    clearButton.onClick = [this] { ctl.clearGroove(); };
    levelSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    levelSlider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    levelSlider.setRange (0.0, 1.0, 0.01);
    levelSlider.setColour (juce::Slider::thumbColourId, th::fgKnobIndicator);
    levelSlider.setColour (juce::Slider::trackColourId, th::stateOverdub);
    levelSlider.setColour (juce::Slider::backgroundColourId, th::lineHairline);
    levelSlider.onValueChange = [this]
    {
        if (! buildingUi)
            ctl.setLevel ((float) levelSlider.getValue());
    };

    mixLabel.setText ("DRUM MIX", juce::dontSendNotification);
    roomLabel.setText ("ROOM", juce::dontSendNotification);
    punchLabel.setText ("PUNCH", juce::dontSendNotification);
    toneLabel.setText ("TONE", juce::dontSendNotification);
    humaniseLabel.setText ("HUMANISE", juce::dontSendNotification);
    for (auto* l : { &mixLabel, &humaniseLabel })
        styleLabel (*l, th::labelFont (11.0f, true), th::fgSecondary);
    for (auto* l : { &roomLabel, &punchLabel, &toneLabel })
    {
        styleLabel (*l, th::labelFont (10.0f, true), th::fgTertiary);
        l->setJustificationType (juce::Justification::centred);
    }
    auto setupKnob = [this] (juce::Slider& k, const char* tip)
    {
        k.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        k.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        k.setRange (0.0, 1.0, 0.01);
        k.setTooltip (tip);
        k.setColour (juce::Slider::rotarySliderFillColourId, th::stateOverdub);
        k.onValueChange = [this]
        {
            if (! buildingUi)
                ctl.setMix ((float) roomKnob.getValue(), (float) punchKnob.getValue(), (float) toneKnob.getValue());
        };
        addAndMakeVisible (k);
    };
    setupKnob (roomKnob, "Room: how much ambience the drums get");
    setupKnob (punchKnob, "Punch: glue compression and parallel punch");
    setupKnob (toneKnob, "Tone: dark to bright");
    busButton.setTooltip ("The drum bus (EQ, glue, punch, room) processes the built-in kit and a drum plugin alike. Turn it off for plugins with their own mixer.");
    busButton.onClick = [this]
    {
        if (! buildingUi)
            ctl.setBusBypass (! ctl.settings().busBypass);
    };
    humaniseSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    humaniseSlider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    humaniseSlider.setRange (0.0, 1.0, 0.01);
    humaniseSlider.setTooltip ("Random per-hit velocity and timing variation");
    humaniseSlider.setColour (juce::Slider::thumbColourId, th::fgKnobIndicator);
    humaniseSlider.setColour (juce::Slider::trackColourId, th::stateOverdub);
    humaniseSlider.setColour (juce::Slider::backgroundColourId, th::lineHairline);
    humaniseSlider.onValueChange = [this]
    {
        if (! buildingUi)
            ctl.setHumanise ((float) humaniseSlider.getValue());
    };

    for (juce::Component* c : { (juce::Component*) &title, (juce::Component*) &subtitle, (juce::Component*) &kitLabel,
                                (juce::Component*) &startLabel, (juce::Component*) &fillLabel, (juce::Component*) &levelLabel,
                                (juce::Component*) &hint, (juce::Component*) &startNote, (juce::Component*) &kitStatus,
                                (juce::Component*) &search, (juce::Component*) genres.get(), (juce::Component*) &viewport,
                                (juce::Component*) dropZone.get(), (juce::Component*) &transportButton,
                                (juce::Component*) &fillNowButton, (juce::Component*) &clearButton,
                                (juce::Component*) &levelSlider, (juce::Component*) &mixLabel, (juce::Component*) &roomLabel,
                                (juce::Component*) &punchLabel, (juce::Component*) &toneLabel, (juce::Component*) &humaniseLabel,
                                (juce::Component*) &humaniseSlider, (juce::Component*) &busButton,
                                (juce::Component*) &creditLabel, (juce::Component*) &creditsButton })
        addAndMakeVisible (c);
    for (auto& b : startButtons) addAndMakeVisible (b);
    for (auto& b : fillButtons) addAndMakeVisible (b);

    // drum source row
    sourceStatus.setFont (th::labelFont (11.5f));
    sourceStatus.setColour (juce::Label::textColourId, th::fgSecondary);
    pluginBox.setTextWhenNothingSelected ("Choose a drum plugin");
    pluginBox.setTextWhenNoChoicesAvailable ("No drum plugins found - press Scan");
    pluginBox.setColour (juce::ComboBox::backgroundColourId, th::bgLane);
    pluginBox.setColour (juce::ComboBox::textColourId, th::fgPrimary);
    pluginBox.setColour (juce::ComboBox::outlineColourId, th::lineStrong);
    pluginBox.setColour (juce::ComboBox::arrowColourId, th::fgSecondary);
    pluginBox.onChange = [this]
    {
        const int i = pluginBox.getSelectedId() - 1;
        if (! buildingUi && i >= 0 && i < (int) instruments.size())
            ctl.chooseInstrument (instruments[(size_t) i]);
    };
    builtInButton.onClick = [this] { if (! buildingUi) ctl.useBuiltInKit(); };
    pluginButton.onClick = [this]
    {
        if (buildingUi) return;
        if (ctl.instrumentName().isNotEmpty())
            ctl.usePluginAgain();
        else
            pluginBox.showPopup();
    };
    openEditorButton.onClick = [this] { openPluginEditor(); };
    mapButton.onClick = [this] { showMapPanel(); };
    testButton.onClick = [this] { ctl.testHits(); };
    scanButton.onClick = [this] { ctl.scanInstruments(); };
    ctl.onBeforeInstrumentUnload = [this] { closePluginEditor(); };
    for (juce::Component* c : { (juce::Component*) &builtInButton, (juce::Component*) &pluginButton,
                                (juce::Component*) &openEditorButton, (juce::Component*) &mapButton,
                                (juce::Component*) &testButton, (juce::Component*) &scanButton,
                                (juce::Component*) &pluginBox, (juce::Component*) &sourceStatus })
        addAndMakeVisible (c);

    rebuildCards();
    refresh();
}

DrumsPage::~DrumsPage()
{
    ctl.onBeforeInstrumentUnload = {};
    closePluginEditor();
    ctl.stopPreview();
}

//==============================================================================
void DrumsPage::openPluginEditor()
{
    if (editorWindow != nullptr)
    {
        editorWindow->toFront (true);
        return;
    }
    auto* p = ctl.instrumentProcessor();
    if (p == nullptr)
    {
        sourceStatus.setText (ctl.instrumentLoading() ? "Plugin is still loading" : "Choose a drum plugin first", juce::dontSendNotification);
        return;
    }
    if (! p->hasEditor())
    {
        sourceStatus.setText ("This plugin has no editor window", juce::dontSendNotification);
        return;
    }
    auto* editor = p->createEditorIfNeeded();
    if (editor == nullptr)
    {
        sourceStatus.setText ("Could not open the plugin editor", juce::dontSendNotification);
        return;
    }
    juce::Component::SafePointer<DrumsPage> self (this);
    ctl.setEditorOpen (true);
    editorWindow = std::make_unique<EditorWindow> (editor, p->getName(), [self]
    {
        juce::MessageManager::callAsync ([self]
        {
            if (self != nullptr)
            {
                self->closePluginEditor();
                self->ctl.flushInstrumentState();    // the kit / preset chosen in the plugin is part of the song
            }
        });
    });
}

void DrumsPage::closePluginEditor()
{
    editorWindow.reset();
    ctl.setEditorOpen (false);
}

void DrumsPage::showMapPanel()
{
    auto panel = std::make_unique<MapPanel> (ctl);
    juce::CallOutBox::launchAsynchronously (std::move (panel), mapButton.getScreenBounds(), nullptr);
}

void DrumsPage::refreshSource()
{
    const bool sel = ctl.instrumentSelected();
    const auto name = ctl.instrumentName();
    const auto savedId = ctl.instrumentId();
    instruments = ctl.availableInstruments();
    pluginBox.clear (juce::dontSendNotification);
    int selected = 0;
    for (size_t i = 0; i < instruments.size(); ++i)
    {
        pluginBox.addItem (instruments[i].name + " (" + instruments[i].pluginFormatName + ")", (int) i + 1);
    }
    // APP-L15: by identifier -- the AU and the VST3 of one plug-in share a display name.
    if (const int idx = plugin_identity::indexOfId (instruments, savedId); idx >= 0)
        selected = idx + 1;
    if (selected > 0)
        pluginBox.setSelectedId (selected, juce::dontSendNotification);
    else if (name.isNotEmpty())
        pluginBox.setText (name, juce::dontSendNotification);
    else
        pluginBox.setSelectedId (0, juce::dontSendNotification);

    builtInButton.setToggleState (! sel, juce::dontSendNotification);
    pluginButton.setToggleState (sel, juce::dontSendNotification);
    openEditorButton.setEnabled (ctl.instrumentProcessor() != nullptr);
    mapButton.setEnabled (name.isNotEmpty());
    testButton.setEnabled (sel ? ctl.instrumentActive() : true);
    scanButton.setEnabled (! ctl.isScanningPlugins());
    for (auto& b : kitButtons)
        b->setEnabled (! sel);

    juce::String status = ctl.instrumentStatus();
    if (status.isEmpty() && ctl.isScanningPlugins())
        status = ctl.scanProgress();
    if (status.isEmpty() && ctl.instrumentActive())
        status = "Latency " + juce::String (ctl.instrumentLatencyMs(), 1) + " ms (compensated)";
    if (status.isEmpty())
        status = ctl.scanProgress();
    sourceStatus.setText (status, juce::dontSendNotification);
}

void DrumsPage::visibilityChanged()
{
    if (! isVisible())
    {
        ctl.stopPreview();
        ctl.flushInstrumentState();
    }
    else
        refresh();
}

//==============================================================================
void DrumsPage::rebuildCards()
{
    // genre rows
    std::vector<GenreList::Row> rows;
    rows.push_back ({ kFavKey, "Favourites", ctl.getFavourites().size() });
    std::vector<std::pair<juce::String, juce::String>> order;
    for (const auto& g : ctl.library().grooves())
    {
        bool seen = false;
        for (const auto& o : order) seen = seen || o.first == g.genre;
        if (! seen)
            order.emplace_back (g.genre, g.genreName);
    }
    for (const auto& o : order)
    {
        int n = 0;
        for (const auto& g : ctl.library().grooves()) n += g.genre == o.first ? 1 : 0;
        rows.push_back ({ o.first, o.second, n });
    }
    if (selectedGenre.isEmpty() || std::none_of (rows.begin(), rows.end(), [&] (const auto& r) { return r.key == selectedGenre; }))
        selectedGenre = rows.size() > 1 ? rows[1].key : kFavKey;
    genres->setRows (rows, selectedGenre);

    // cards
    const auto q = search.getText().trim();
    grid->cards.clear();
    for (const auto& info : ctl.library().grooves())
    {
        if (q.isNotEmpty())
        {
            if (! (info.name.containsIgnoreCase (q) || info.genreName.containsIgnoreCase (q) || info.genre.containsIgnoreCase (q)))
                continue;
        }
        else if (selectedGenre == kFavKey ? ! ctl.isFavourite (info.id) : info.genre != selectedGenre)
            continue;
        if (feelFilter != 0 && (info.feel & feelFilter) == 0)
            continue;

        Card c;
        c.info = info;
        c.groove = ctl.library().loadGroove (info.id);
        if (c.groove == nullptr)
            continue;
        // 16th grid for straight feels; triplet grid for shuffle / swing / compound meters (12/8: 12 eighths)
        c.stepsPerBeat = (c.groove->compound || (c.groove->feel & (drums::FeelShuffle | drums::FeelSwing)) != 0) ? 3 : 4;
        c.stepsPerBar = std::min (kMaxSteps, c.groove->beatsPerBar * c.stepsPerBeat);
        const int stepTicks = c.groove->beatTicks() / c.stepsPerBeat;
        for (const auto& bar : c.groove->beat.bars)
        {
            std::array<StepRow, 3> rowsForBar;
            for (const auto& e : bar)
            {
                const int row = e.note == 36 ? 0 : ((e.note == 37 || e.note == 38) ? 1
                                : ((e.note == 42 || e.note == 44 || e.note == 46 || e.note == 51) ? 2 : -1));
                if (row < 0)
                    continue;
                const int s = ((e.tick + stepTicks / 2) / stepTicks) % c.stepsPerBar;
                rowsForBar[(size_t) row].v[s] = std::max (rowsForBar[(size_t) row].v[s], 0.2f + 0.8f * (float) e.velocity / 127.0f);
            }
            c.bars.push_back (rowsForBar);
        }
        if (c.bars.empty())
            continue;
        grid->cards.push_back (std::move (c));
    }
    grid->layoutCards (std::max (200, viewport.getMaximumVisibleWidth()));
    grid->repaint();
}

void DrumsPage::useGroove (const juce::String& id, bool countInOnly)
{
    if (ctl.useGroove (id))
    {
        if (countInOnly)
            ctl.setStartMode (drums::StartMode::AfterCountIn, true);
    }
}

//==============================================================================
void DrumsPage::refresh()
{
    buildingUi = true;
    const auto& s = ctl.settings();

    // kit pills (rebuilt when the set of kits changed)
    const auto& kits = ctl.library().kits();
    if (kitButtons.size() != kits.size())
    {
        kitButtons.clear();
        for (const auto& k : kits)
        {
            auto b = std::make_unique<miggy::PillButton> (k.name);
            const auto id = k.id;
            b->onClick = [this, id] { if (! buildingUi) ctl.setKit (id); };
            addAndMakeVisible (*b);
            kitButtons.push_back (std::move (b));
        }
        resized();
    }
    const auto activeKit = ctl.effectiveKitId();
    for (size_t i = 0; i < kitButtons.size(); ++i)
        kitButtons[i]->setToggleState (kits[i].id == activeKit, juce::dontSendNotification);

    for (int i = 0; i < 3; ++i)
    {
        startButtons[i].setToggleState ((int) s.start == i, juce::dontSendNotification);
        const int bars[3] = { 0, 4, 8 };
        fillButtons[i].setToggleState (s.fillEvery == bars[i], juce::dontSendNotification);
    }
    startNote.setText (s.countInOnly && s.start == drums::StartMode::AfterCountIn ? "Count-in only: drums stop when the loop starts" : "",
                       juce::dontSendNotification);
    levelSlider.setValue (s.level, juce::dontSendNotification);
    {
        const auto mix = ctl.effectiveMix();
        roomKnob.setValue (mix.room, juce::dontSendNotification);
        punchKnob.setValue (mix.punch, juce::dontSendNotification);
        toneKnob.setValue (mix.tone, juce::dontSendNotification);
        humaniseSlider.setValue (s.humanise, juce::dontSendNotification);
        busButton.setToggleState (! s.busBypass, juce::dontSendNotification);
        busButton.setButtonText (s.busBypass ? "Bus off" : "Bus on");
        for (auto* k : { &roomKnob, &punchKnob, &toneKnob })
            k->setEnabled (! s.busBypass);
    }
    kitStatus.setText (ctl.kitStatus(), juce::dontSendNotification);
    if (const auto* ki = ctl.library().findKit (activeKit))
    {
        creditLabel.setText (ki->credit, juce::dontSendNotification);
        creditLabel.setTooltip (ki->credit + " (" + ki->licence + ")");
    }
    refreshSource();

    const bool active = ctl.isRunning() || ctl.isArmed();
    transportButton.setButtonText (active ? "STOP DRUMS" : "START DRUMS");
    transportButton.setToggleState (active, juce::dontSendNotification);
    transportButton.setEnabled (ctl.hasGroove());
    fillNowButton.setEnabled (ctl.hasGroove() && ctl.isRunning());
    clearButton.setEnabled (ctl.hasGroove());

    if (const auto* info = ctl.library().findInfo (s.grooveId); info != nullptr && s.hasGroove())
        dropZone->setContent (info->name, juce::String (info->bpm) + " BPM " + juce::String (juce::CharPointer_UTF8 ("\xc2\xb7 "))
                                              + sigText (info->beatsPerBar, info->compound) + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) + drums::feelText (info->feel)
                                              + (info->hasFill ? juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 has fill")) : juce::String()));
    else
        dropZone->setContent ({}, {});

    // genre counts (favourites change)
    {
        std::vector<GenreList::Row> rows;
        rows.push_back ({ kFavKey, "Favourites", ctl.getFavourites().size() });
        for (const auto& g : ctl.library().grooves())
        {
            auto it = std::find_if (rows.begin(), rows.end(), [&] (const auto& r) { return r.key == g.genre; });
            if (it == rows.end()) rows.push_back ({ g.genre, g.genreName, 1 }); else ++it->count;
        }
        genres->setRows (rows, selectedGenre);
    }

    grid->inSongId = s.grooveId;
    grid->playingId = ctl.previewId();
    grid->repaint();
    if (selectedGenre == kFavKey && search.getText().isEmpty())
        rebuildCards();
    buildingUi = false;
}

void DrumsPage::frame()
{
    if (! isShowing())
        return;
    dropZone->tickAnim();

    // keep transport/fill buttons live (armed / running changes come from the audio thread)
    const bool active = ctl.isRunning() || ctl.isArmed();
    if (active != transportButton.getToggleState())
        refresh();
    fillNowButton.setToggleState (ctl.isFillPlaying(), juce::dontSendNotification);

    // preview playhead
    const int old = grid->playheadCard;
    int cardIdx = -1;
    if (ctl.isPreviewing())
    {
        for (size_t i = 0; i < grid->cards.size(); ++i)
            if (grid->cards[i].info.id == ctl.previewId()) { cardIdx = (int) i; break; }
        const int64_t pos = ctl.previewPosition();
        const int64_t bar = ctl.previewBarSamples();
        if (cardIdx >= 0 && pos >= 0 && bar > 0)
        {
            const double now = juce::Time::getMillisecondCounterHiRes();
            const double sr = std::max (8000.0, ctl.sampleRate());
            if (pos != lastPos) { lastPos = pos; lastPosMs = now; }
            const double extra = std::min (0.06 * sr, (now - lastPosMs) * 0.001 * sr);   // between audio blocks
            const double p = (double) pos + extra;
            const auto& card = grid->cards[(size_t) cardIdx];
            const double barsF = p / (double) bar;
            const int64_t barIdx = (int64_t) std::floor (barsF);
            grid->playheadBar = (int) (barIdx % (int64_t) std::max<size_t> (1, card.bars.size()));
            grid->playheadStep = (barsF - (double) barIdx) * card.stepsPerBar;
            grid->stepMs = (double) bar / sr * 1000.0 / card.stepsPerBar;
        }
        else
            cardIdx = -1;
    }
    grid->playheadCard = cardIdx;
    grid->playingId = cardIdx >= 0 ? ctl.previewId() : juce::String();
    if (old != cardIdx)
        grid->repaintCard (old);
    grid->repaintCard (cardIdx);
}

//==============================================================================
void DrumsPage::paint (juce::Graphics& g)
{
    g.fillAll (th::bgApp);
    g.setColour (th::lineBorder);
    g.drawHorizontalLine (headerBottom, 0.0f, (float) getWidth());
    g.setColour (th::bgPanel);
    g.fillRect (rightPanel);
    g.setColour (th::lineBorder);
    g.drawVerticalLine (rightPanel.getX(), (float) rightPanel.getY(), (float) rightPanel.getBottom());
    g.drawVerticalLine (genreColumn.getRight(), (float) genreColumn.getY(), (float) genreColumn.getBottom());
    g.setColour (th::fgPrimary);
    g.setFont (th::displayFont (28.0f, true));
    g.drawText ("DRUMS", 20, 10, 140, 34, juce::Justification::centredLeft, false);
    g.setColour (th::fgSecondary);
    g.setFont (th::labelFont (12.0f));
    g.drawText ("Real drummer grooves (Groove MIDI Dataset) - click to hear, drag onto the song", 20, 46, std::max (100, headerRight - 40), 18,
                juce::Justification::centredLeft, true);
    g.setColour (th::fgPrimary);
    g.setFont (th::displayFont (15.0f, true));
    g.drawText ("IN THIS SONG", rightPanel.getX() + 16, rightPanel.getY() + 12, rightPanel.getWidth() - 32, 22,
                juce::Justification::centredLeft, false);
}

void DrumsPage::resized()
{
    auto r = getLocalBounds();
    auto header = r.removeFromTop (76);
    headerBottom = header.getBottom() - 1;
    auto hb = header.reduced (20, 10);
    auto titleArea = hb.removeFromLeft (140);
    juce::ignoreUnused (titleArea);
    title.setVisible (false);
    subtitle.setVisible (false);

    {
        auto cr = header.removeFromBottom (18).reduced (20, 0);
        creditsButton.setBounds (cr.removeFromRight (64));
        creditLabel.setBounds (cr);
    }
    auto kitArea = hb.removeFromRight (std::max (0, (int) kitButtons.size()) * 98 + 40);
    kitLabel.setBounds (kitArea.removeFromLeft (34));
    for (auto& b : kitButtons)
        b->setBounds (kitArea.removeFromLeft (96).withSizeKeepingCentre (92, 34));
    headerRight = hb.getRight() - std::min (200, hb.getWidth());
    search.setBounds (hb.removeFromRight (std::min (200, hb.getWidth())).withSizeKeepingCentre (std::min (200, hb.getWidth()), 34));
    kitStatus.setBounds (hb.removeFromRight (std::max (0, hb.getWidth() - 40)).withHeight (20));

    rightPanel = r.removeFromRight (236);
    genreColumn = r.removeFromLeft (128);
    genres->setBounds (genreColumn.reduced (8, 14).withHeight (genres->preferredHeight()));

    {
        auto src = r.removeFromTop (44).reduced (14, 6);
        builtInButton.setBounds (src.removeFromLeft (104).reduced (2, 0));
        pluginButton.setBounds (src.removeFromLeft (104).reduced (2, 0));
        pluginBox.setBounds (src.removeFromLeft (std::min (220, std::max (120, src.getWidth() / 3))).reduced (2, 0));
        openEditorButton.setBounds (src.removeFromLeft (100).reduced (2, 0));
        mapButton.setBounds (src.removeFromLeft (92).reduced (2, 0));
        testButton.setBounds (src.removeFromLeft (92).reduced (2, 0));
        scanButton.setBounds (src.removeFromLeft (70).reduced (2, 0));
        sourceStatus.setBounds (src.reduced (6, 0));
    }
    {
        auto feelRow = r.removeFromTop (44).reduced (14, 8);
        for (auto& b : feelButtons)
            if (b != nullptr)
                b->setBounds (feelRow.removeFromLeft (92).reduced (2, 0));
    }
    viewport.setBounds (r.reduced (14, 8));
    grid->layoutCards (std::max (200, viewport.getMaximumVisibleWidth()));

    // right panel
    auto p = rightPanel.reduced (16, 12);
    p.removeFromTop (28);
    dropZone->setBounds (p.removeFromTop (124).expanded (6, 0));
    p.removeFromTop (10);
    startLabel.setBounds (p.removeFromTop (16));
    p.removeFromTop (4);
    for (auto& b : startButtons)
    {
        b.setBounds (p.removeFromTop (28));
        p.removeFromTop (3);
    }
    startNote.setBounds (p.removeFromTop (16));
    p.removeFromTop (8);
    fillLabel.setBounds (p.removeFromTop (16));
    p.removeFromTop (4);
    for (auto& b : fillButtons)
    {
        b.setBounds (p.removeFromTop (28));
        p.removeFromTop (3);
    }
    p.removeFromTop (6);
    levelLabel.setBounds (p.removeFromTop (16));
    levelSlider.setBounds (p.removeFromTop (22));
    p.removeFromTop (6);
    {
        auto mixRow = p.removeFromTop (22);
        busButton.setBounds (mixRow.removeFromRight (74));
        mixLabel.setBounds (mixRow);
    }
    {
        auto row = p.removeFromTop (62);
        const int w = row.getWidth() / 3;
        for (auto pair : { std::make_pair (&roomKnob, &roomLabel), std::make_pair (&punchKnob, &punchLabel),
                            std::make_pair (&toneKnob, &toneLabel) })
        {
            auto cell = row.removeFromLeft (w);
            pair.second->setBounds (cell.removeFromBottom (14));
            pair.first->setBounds (cell.withSizeKeepingCentre (46, 46));
        }
    }
    p.removeFromTop (4);
    humaniseLabel.setBounds (p.removeFromTop (16));
    humaniseSlider.setBounds (p.removeFromTop (22));
    p.removeFromTop (8);
    transportButton.setBounds (p.removeFromTop (38));
    p.removeFromTop (6);
    fillNowButton.setBounds (p.removeFromTop (34));
    p.removeFromTop (6);
    clearButton.setBounds (p.removeFromTop (28));
    p.removeFromTop (10);
    hint.setBounds (p);
}
