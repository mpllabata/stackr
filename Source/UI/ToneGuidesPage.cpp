#include "ToneGuidesPage.h"
#include "deck/Fonts.h"
#include "deck/Widgets.h"

#include <map>

namespace th = miggy::theme;
using miggy::deck::Face;
using miggy::deck::Fonts;

namespace
{
const char* const kTags[] = { "clean", "crunch", "fuzz", "lead" };
constexpr int kBlockW = 176, kBlockGap = 22, kPad = 18;

/** Cabinet / amp / pedal, for the block's accent. Names are the Guitar Rig 7 amplifier components. */
enum class Kind { Pedal, Amp, Cab };
Kind kindOf (const juce::String& name)
{
    if (name.containsIgnoreCase ("cabinet") || name.containsIgnoreCase ("control room"))
        return Kind::Cab;
    static const char* amps[] = { "AC Box", "AC BOX XV", "Bass Invader", "Bass Pro", "Bass Rage", "Chicago", "Citrus", "Cool Plex",
                                  "Fire Breather", "Fire Seeker", "Gratifier", "High White", "Hot Plex", "Hot Solo+", "Jazz Amp",
                                  "Jump", "Lead 800", "Plex", "Rammfire", "Reverb Delight", "Super Fast 100", "Twang Reverb",
                                  "Tweed Delight", "Tweedman", "Ultrasonic", "Van 51" };
    for (auto* a : amps)
        if (name.equalsIgnoreCase (a))
            return Kind::Amp;
    return Kind::Pedal;
}

juce::TextLayout layoutText (const juce::String& text, const juce::Font& font, juce::Colour c, float width,
                             juce::Justification j = juce::Justification::topLeft)
{
    juce::AttributedString a;
    a.setJustification (j);
    a.setWordWrap (juce::AttributedString::byWord);
    a.append (text, font, c);
    juce::TextLayout l;
    l.createLayout (a, width);
    return l;
}
} // namespace

//==============================================================================
/** Left column: "All" + the asked-for artists, then a "YOU MIGHT ALSO LIKE" section. */
class ToneGuidesPage::ArtistList final : public juce::Component
{
public:
    struct Row { juce::String key, label; int count = 0; bool header = false; };

    void setRows (std::vector<Row> r, const juce::String& sel)
    {
        rows = std::move (r);
        selected = sel;
        setSize (std::max (1, getWidth()), preferredHeight());
        repaint();
    }
    int preferredHeight() const
    {
        int h = 0;
        for (auto& r : rows)
            h += r.header ? 34 : 36;
        return h + 8;
    }
    std::function<void (const juce::String&)> onSelect;

    void paint (juce::Graphics& g) override
    {
        int y = 4;
        for (const auto& r : rows)
        {
            if (r.header)
            {
                g.setColour (th::fgTertiary);
                g.setFont (Fonts::make (Face::Barlow, 11.0f, 700, 1.4f));
                g.drawText (r.label, 10, y + 10, getWidth() - 20, 18, juce::Justification::centredLeft, false);
                y += 34;
                continue;
            }
            const auto b = juce::Rectangle<float> (0.0f, (float) y, (float) getWidth(), 34.0f).reduced (0.5f);
            const bool on = r.key == selected;
            if (on)
            {
                g.setColour (th::bgLaneElevated);
                g.fillRoundedRectangle (b, 8.0f);
                g.setColour (th::lineStrong);
                g.drawRoundedRectangle (b, 8.0f, 1.0f);
            }
            g.setColour (on ? th::statePlay : th::fgSoft);
            g.setFont (th::labelFont (14.0f, true));
            g.drawText (r.label, b.reduced (10, 0).toNearestInt().withTrimmedRight (26), juce::Justification::centredLeft, true);
            g.setColour (on ? th::statePlay.withAlpha (0.7f) : th::fgTertiary);
            g.setFont (th::numericFont (11.0f));
            g.drawText (juce::String (r.count), b.reduced (10, 0).toNearestInt(), juce::Justification::centredRight, false);
            y += 36;
        }
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        int y = 4;
        for (const auto& r : rows)
        {
            const int h = r.header ? 34 : 36;
            if (! r.header && e.y >= y && e.y < y + h && onSelect)
            {
                onSelect (r.key);
                return;
            }
            y += h;
        }
    }

private:
    std::vector<Row> rows;
    juce::String selected;
};

//==============================================================================
/** One sound: header, chain row, text sections, sources. Height depends on width (see layoutFor). */
class ToneGuidesPage::GuideCard final : public juce::Component
{
public:
    GuideCard (const toneguides::Guide& gd, std::function<void (const juce::String&)> save)
        : guide (gd), saveButton ("Save as tone...")
    {
        saveButton.setTooltip ("Dial this in in Guitar Rig, then save it as a tone named \"" + guide.toneName() + "\"");
        saveButton.onClick = [this, save] { if (save) save (guide.toneName()); };
        addAndMakeVisible (saveButton);
    }

    /** Computes the layout for `width` and returns the card's height. */
    int layoutFor (int width)
    {
        const float textW = (float) (width - 2 * kPad);
        const auto small = Fonts::make (Face::Barlow, 13.0f, 400);
        const auto smallBold = Fonts::make (Face::Barlow, 11.0f, 700, 1.2f);
        int y = kPad;

        titleY = y;
        y += 30;
        metaY = y;
        y += 22 + 12;

        // original gear
        gearLabelY = y;
        y += 20;
        gear = layoutText (guide.originalGear, small, th::fgSoft, textW);
        gearY = y;
        y += (int) std::ceil (gear.getHeight()) + 14;

        // chain blocks, wrapped into rows
        chainLabelY = y;
        y += 22;
        blocks.clear();
        const int perRow = std::max (1, (int) ((textW + (float) kBlockGap) / (float) (kBlockW + kBlockGap)));
        int idx = 0;
        int rowTop = y;
        int rowH = 0;
        std::vector<size_t> rowStart { 0 };
        for (size_t i = 0; i < guide.chain.size(); ++i)
        {
            Block b;
            const auto& cb = guide.chain[i];
            b.kind = kindOf (cb.component);
            b.settings = layoutText (cb.settings, Fonts::make (Face::JetBrainsMono, 11.5f, 500), th::fgPrimary, (float) kBlockW - 20.0f);
            b.note = layoutText (cb.note, Fonts::make (Face::Barlow, 11.5f, 400), th::fgTertiary, (float) kBlockW - 20.0f);
            b.h = 14 + 22 + 6 + (int) std::ceil (b.settings.getHeight()) + (cb.note.isNotEmpty() ? 6 + (int) std::ceil (b.note.getHeight()) : 0) + 12;
            b.h = std::max (b.h, 96);
            b.index = (int) i + 1;
            const int col = idx % perRow;
            b.r = { kPad + col * (kBlockW + kBlockGap), rowTop, kBlockW, 0 };
            blocks.push_back (std::move (b));
            rowH = std::max (rowH, blocks.back().h);
            ++idx;
            if (idx % perRow == 0 || i + 1 == guide.chain.size())
            {
                for (size_t j = rowStart.back(); j < blocks.size(); ++j)
                    blocks[j].r.setHeight (rowH);
                rowTop += rowH + 14;
                rowH = 0;
                rowStart.push_back (blocks.size());
            }
        }
        perRowCount = perRow;
        y = rowTop;
        y += 4;

        playLabelY = y;
        y += 20;
        playing = layoutText (guide.playingTips, small, th::fgSoft, textW);
        playY = y;
        y += (int) std::ceil (playing.getHeight()) + 14;

        ownLabelY = y;
        y += 20;
        own = layoutText (guide.guitarYouOwn, small, th::fgSoft, textW);
        ownY = y;
        y += (int) std::ceil (own.getHeight()) + 14;

        srcs = layoutText (guide.sources.isEmpty() ? juce::String() : "Sources: " + guide.sources.joinIntoString ("  |  "),
                           Fonts::make (Face::Barlow, 11.0f, 400), th::fgTertiary, textW);
        srcY = y;
        y += (int) std::ceil (srcs.getHeight()) + kPad;
        juce::ignoreUnused (smallBold);

        saveButton.setBounds (width - kPad - 140, kPad, 140, 32);
        setSize (width, y);
        return y;
    }

    void paint (juce::Graphics& g) override
    {
        miggy::deck::drawCard (g, getLocalBounds().toFloat());
        const float textW = (float) (getWidth() - 2 * kPad);

        g.setColour (th::fgPrimary);
        g.setFont (th::displayFont (24.0f, true));
        g.drawText (guide.sound, kPad, titleY, getWidth() - 2 * kPad - 160, 28, juce::Justification::centredLeft, true);

        g.setColour (th::fgSecondary);
        g.setFont (th::labelFont (13.0f));
        juce::String meta = guide.artist;
        if (guide.era.isNotEmpty())
            meta << "  |  " << guide.era;
        if (guide.songs.isNotEmpty())
            meta << "  |  " << guide.songs;
        g.drawText (meta, kPad, metaY, getWidth() - 2 * kPad - 160, 20, juce::Justification::centredLeft, true);

        // tag chips (right of the meta line, under the save button)
        {
            int x = getWidth() - kPad;
            g.setFont (Fonts::make (Face::Barlow, 11.0f, 700, 1.0f));
            for (int i = guide.tags.size() - 1; i >= 0; --i)
            {
                const auto t = guide.tags[i].toUpperCase();
                const int w = (int) Fonts::make (Face::Barlow, 11.0f, 700, 1.0f).getStringWidthFloat (t) + 16;
                if (x - w < getWidth() / 2)
                    break;
                const auto chip = juce::Rectangle<int> (x - w, metaY + 2, w, 18);
                g.setColour (th::lineStrong);
                g.drawRoundedRectangle (chip.toFloat().reduced (0.5f), 9.0f, 1.0f);
                g.setColour (th::fgSecondary);
                g.drawText (t, chip, juce::Justification::centred, false);
                x -= w + 6;
            }
        }

        auto label = [&] (const juce::String& t, int y)
        {
            miggy::deck::drawSectionLabel (g, { kPad, y, getWidth() - 2 * kPad, 18 }, t);
        };
        label ("ORIGINAL GEAR", gearLabelY);
        gear.draw (g, { (float) kPad, (float) gearY, textW, (float) gear.getHeight() });

        label ("GUITAR RIG 7 CHAIN (SIGNAL FLOWS LEFT TO RIGHT)", chainLabelY);
        for (size_t i = 0; i < blocks.size(); ++i)
        {
            auto& b = blocks[i];
            const auto accent = b.kind == Kind::Amp ? th::statePlay : (b.kind == Kind::Cab ? th::fgSecondary : th::stateRec);
            const auto rf = b.r.toFloat();
            g.setColour (th::bgLane);
            g.fillRoundedRectangle (rf, 10.0f);
            g.setColour (accent.withAlpha (0.55f));
            g.drawRoundedRectangle (rf.reduced (0.5f), 10.0f, 1.2f);
            // accent strip (pedal = rust, amp = amber, cab = grey)
            g.setColour (accent);
            g.fillRoundedRectangle (rf.withHeight (5.0f).reduced (10.0f, 0.0f).withY (rf.getY() + 5.0f), 2.0f);

            g.setColour (th::fgPrimary);
            g.setFont (th::displayFont (19.0f, true));
            g.drawText (guide.chain[i].component, b.r.getX() + 10, b.r.getY() + 14, kBlockW - 40, 24, juce::Justification::centredLeft, true);
            g.setColour (th::fgTertiary);
            g.setFont (th::numericFont (11.0f));
            g.drawText (juce::String (b.index), b.r.getRight() - 28, b.r.getY() + 14, 18, 24, juce::Justification::centredRight, false);

            float ty = (float) b.r.getY() + 14.0f + 22.0f + 6.0f;
            b.settings.draw (g, { (float) b.r.getX() + 10.0f, ty, (float) kBlockW - 20.0f, (float) b.settings.getHeight() });
            if (guide.chain[i].note.isNotEmpty())
            {
                ty += (float) b.settings.getHeight() + 6.0f;
                b.note.draw (g, { (float) b.r.getX() + 10.0f, ty, (float) kBlockW - 20.0f, (float) b.note.getHeight() });
            }

            // arrow to the next block on the same row
            const bool sameRow = i + 1 < blocks.size() && blocks[i + 1].r.getY() == b.r.getY();
            if (sameRow)
            {
                const float ax = (float) b.r.getRight() + 3.0f, ay = (float) b.r.getY() + 26.0f;
                g.setColour (th::fgTertiary);
                g.drawLine (ax, ay, ax + (float) kBlockGap - 8.0f, ay, 1.6f);
                juce::Path head;
                head.addTriangle (ax + (float) kBlockGap - 6.0f, ay, ax + (float) kBlockGap - 12.0f, ay - 4.0f, ax + (float) kBlockGap - 12.0f, ay + 4.0f);
                g.fillPath (head);
            }
        }

        label ("PLAYING", playLabelY);
        playing.draw (g, { (float) kPad, (float) playY, textW, (float) playing.getHeight() });
        label ("GUITAR YOU OWN", ownLabelY);
        own.draw (g, { (float) kPad, (float) ownY, textW, (float) own.getHeight() });
        srcs.draw (g, { (float) kPad, (float) srcY, textW, (float) srcs.getHeight() });
    }

private:
    struct Block
    {
        juce::Rectangle<int> r;
        Kind kind = Kind::Pedal;
        juce::TextLayout settings, note;
        int h = 0, index = 0;
    };

    toneguides::Guide guide;
    juce::TextButton saveButton;
    int titleY = 0, metaY = 0, gearLabelY = 0, gearY = 0, chainLabelY = 0, playLabelY = 0, playY = 0, ownLabelY = 0, ownY = 0,
        srcY = 0, perRowCount = 1;
    juce::TextLayout gear, playing, own, srcs;
    std::vector<Block> blocks;
};

//==============================================================================
class ToneGuidesPage::CardHost final : public juce::Component
{
public:
    void setCards (std::vector<std::unique_ptr<GuideCard>> c)
    {
        cards = std::move (c);
        for (auto& k : cards)
            addAndMakeVisible (*k);
        relayout (getWidth());
    }
    void relayout (int width)
    {
        int y = 12;
        for (auto& c : cards)
        {
            const int h = c->layoutFor (std::max (360, width - 24));
            c->setBounds (12, y, std::max (360, width - 24), h);
            y += h + 12;
        }
        setSize (width, std::max (y, 40));
    }
    bool isEmpty() const noexcept { return cards.empty(); }
    void paint (juce::Graphics& g) override
    {
        if (cards.empty())
        {
            g.setColour (th::fgSecondary);
            g.setFont (th::labelFont (15.0f));
            g.drawText ("No tone guides match. Try a different search or tag.", getLocalBounds().withHeight (120), juce::Justification::centred, false);
        }
    }

private:
    std::vector<std::unique_ptr<GuideCard>> cards;
};

//==============================================================================
ToneGuidesPage::ToneGuidesPage()
{
    search.setTextToShowWhenEmpty ("Search artist, song, pedal", th::fgTertiary);
    search.setFont (th::labelFont (14.0f));
    search.setColour (juce::TextEditor::backgroundColourId, th::bgLane);
    search.setColour (juce::TextEditor::textColourId, th::fgPrimary);
    search.setColour (juce::TextEditor::outlineColourId, th::lineStrong);
    search.setColour (juce::TextEditor::focusedOutlineColourId, th::statePlay);
    search.onTextChange = [this] { applyFilters(); };
    addAndMakeVisible (search);

    {
        const char* labels[] = { "All", "Clean", "Crunch", "Fuzz", "Lead" };
        for (int i = 0; i < 5; ++i)
        {
            auto b = std::make_unique<miggy::PillButton> (labels[i]);
            b->setToggleState (i == 0, juce::dontSendNotification);
            b->onClick = [this, i]
            {
                tagIndex = i;
                for (size_t k = 0; k < tagButtons.size(); ++k)
                    tagButtons[k]->setToggleState ((int) k == tagIndex, juce::dontSendNotification);
                applyFilters();
            };
            addAndMakeVisible (*b);
            tagButtons.push_back (std::move (b));
        }
    }

    openRigButton.setTooltip ("Show the Guitar Rig 7 window (load it first on the Play screen)");
    openRigButton.onClick = [this] { if (onOpenGuitarRig) onOpenGuitarRig(); };
    addAndMakeVisible (openRigButton);

    artists = std::make_unique<ArtistList>();
    artists->onSelect = [this] (const juce::String& key)
    {
        selectedArtist = key;
        applyFilters();
    };
    artistViewport.setViewedComponent (artists.get(), false);
    artistViewport.setScrollBarsShown (true, false);
    addAndMakeVisible (artistViewport);

    host = std::make_unique<CardHost>();
    viewport.setViewedComponent (host.get(), false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    setGuides (toneguides::loadBundled());
}

ToneGuidesPage::~ToneGuidesPage() = default;

void ToneGuidesPage::setGuides (std::vector<toneguides::Guide> g)
{
    guides = std::move (g);
    selectedArtist.clear();
    applyFilters();
}

bool ToneGuidesPage::passesTag (const toneguides::Guide& g) const
{
    return tagIndex <= 0 || g.hasTag (kTags[tagIndex - 1]);
}

void ToneGuidesPage::applyFilters()
{
    const auto needle = search.getText();

    // Artist column counts honour the search + tag filters, so the list shows what is left.
    std::vector<ArtistList::Row> rows;
    int total = 0;
    juce::StringArray asked, extra;
    std::map<juce::String, int> counts;
    for (const auto& g : guides)
        if (passesTag (g) && g.matches (needle))
        {
            ++total;
            ++counts[g.artist];
        }
    for (const auto& g : guides)
        (g.suggested ? extra : asked).addIfNotAlreadyThere (g.artist);

    rows.push_back ({ {}, "All artists", total, false });
    for (auto& a : asked)
        rows.push_back ({ a, a, counts[a], false });
    if (! extra.isEmpty())
    {
        rows.push_back ({ {}, "YOU MIGHT ALSO LIKE", 0, true });
        for (auto& a : extra)
            rows.push_back ({ a, a, counts[a], false });
    }
    artists->setRows (std::move (rows), selectedArtist);

    std::vector<std::unique_ptr<GuideCard>> cards;
    for (const auto& g : guides)
        if ((selectedArtist.isEmpty() || g.artist == selectedArtist) && passesTag (g) && g.matches (needle))
            cards.push_back (std::make_unique<GuideCard> (g, [this] (const juce::String& n) { if (onSaveAsTone) onSaveAsTone (n); }));
    host->setCards (std::move (cards));
    viewport.setViewPosition (0, 0);
    resized();
}

void ToneGuidesPage::paint (juce::Graphics& g)
{
    g.fillAll (th::bgApp);
    g.setColour (th::lineBorder);
    g.drawHorizontalLine (headerBottomLine.getY(), 0.0f, (float) getWidth());
    g.setColour (th::bgPanel);
    g.fillRect (listColumn);
    g.setColour (th::lineBorder);
    g.drawVerticalLine (listColumn.getRight(), (float) listColumn.getY(), (float) listColumn.getBottom());

    g.setColour (th::fgPrimary);
    g.setFont (th::displayFont (28.0f, true));
    g.drawText ("TONE GUIDES", 20, 10, 240, 34, juce::Justification::centredLeft, false);
    g.setColour (th::fgSecondary);
    g.setFont (th::labelFont (12.0f));
    g.drawText ("How to dial in the sound of your favourite players with Guitar Rig 7 - starting points, tweak by ear", 20, 46,
                std::max (100, search.getX() - 40), 18, juce::Justification::centredLeft, true);
}

void ToneGuidesPage::resized()
{
    auto r = getLocalBounds();
    auto header = r.removeFromTop (76);
    headerBottomLine = header.removeFromBottom (1).withY (header.getBottom());
    auto hb = header.reduced (20, 10);
    search.setBounds (hb.removeFromRight (std::min (240, hb.getWidth())).withSizeKeepingCentre (std::min (240, hb.getWidth()), 34));

    // filter strip: tag pills left, Open Guitar Rig right
    auto strip = r.removeFromTop (50).reduced (14, 8);
    openRigButton.setBounds (strip.removeFromRight (150));
    listColumn = r.removeFromLeft (236);
    strip.removeFromLeft (listColumn.getWidth() - 14 + 12);     // pills start above the cards column
    for (auto& b : tagButtons)
        b->setBounds (strip.removeFromLeft (84).reduced (2, 0));

    artistViewport.setBounds (listColumn.reduced (6, 6));
    artists->setSize (artistViewport.getMaximumVisibleWidth(), artists->preferredHeight());
    viewport.setBounds (r);
    host->relayout (viewport.getMaximumVisibleWidth());
}
