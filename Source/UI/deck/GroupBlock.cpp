#include "GroupBlock.h"
#include "Fonts.h"
#include <algorithm>

namespace miggy::deck
{

namespace th = miggy::theme;

//==============================================================================
GroupBlock::GroupBlock()
    : letterFont (Fonts::make (Face::BarlowCondensed, 20.0f, 700)),
      nameFont (Fonts::make (Face::BarlowCondensed, 20.0f, 600, 0.5f)),
      chipFont (Fonts::make (Face::Barlow, 12.0f, 500, 1.0f)),
      badgeFont (Fonts::make (Face::BarlowCondensed, 16.0f, 700, 1.5f))
{
    setOpaque (false);
}

GroupBlock::~GroupBlock() = default;

juce::String GroupBlock::badgeText() const
{
    if (info.badge.isNotEmpty())
        return info.badge;
    switch (info.status)
    {
        case GroupInfo::Status::Next: return juce::String (juce::CharPointer_UTF8 ("NEXT \xC2\xB7 AT BAR 1"));
        case GroupInfo::Status::Live: return "LIVE";
        default: return {};
    }
}

void GroupBlock::setInfo (const GroupInfo& i)
{
    const double now = FrameClock::now();
    const bool live = i.status == GroupInfo::Status::Live || i.alwaysLive;
    const bool next = i.status == GroupInfo::Status::Next;
    liveMix.setTarget (live ? 1.0f : 0.0f, now, 0.2);
    nextMix.setTarget (next ? 1.0f : 0.0f, now, 0.2);
    if (i == info)
    {
        applyEmphasis (false);
        return;
    }
    info = i;
    layoutHeader();
    applyEmphasis (true);
    repaint (0, 0, getWidth(), headerHeight);
}

void GroupBlock::setLanes (const std::vector<TrackLane*>& newLanes)
{
    lanes = newLanes;
    for (auto* l : lanes)
        addAndMakeVisible (*l);
    applyEmphasis (true);
    resized();
}

void GroupBlock::setLaneHeight (int h)
{
    if (h == laneHeight)
        return;
    laneHeight = h;
    resized();
}

void GroupBlock::setDropHighlight (bool on)
{
    dropMix.setTarget (on ? 1.0f : 0.0f, FrameClock::now(), 0.12);
}

void GroupBlock::applyEmphasis (bool force)
{
    const bool bright = liveMix.value() > 0.5f || nextMix.value() > 0.5f
                        || info.status != GroupInfo::Status::Idle || info.alwaysLive;
    const float alpha = 0.72f + 0.28f * juce::jmax (liveMix.value(), nextMix.value());
    const bool idle = ! bright;
    if (force || std::abs (alpha - lastAlpha) > 0.002f)
    {
        lastAlpha = alpha;
        for (auto* l : lanes)
            l->setContentAlpha (alpha);
    }
    if (force || idle != lastIdle)
    {
        lastIdle = idle;
        for (auto* l : lanes)
            l->setGroupIdle (idle);
    }
}

void GroupBlock::frame (double now)
{
    const bool a = liveMix.update (now);
    const bool b = nextMix.update (now);
    const bool c = dropMix.update (now);
    const bool nextActive = nextMix.value() > 0.01f;
    const float p = nextActive ? 0.5f + 0.5f * pulse01 (now, 1.2) : 1.0f;
    const bool pulseMoved = nextActive || p != pulse;
    pulse = p;

    if (a || b)
        applyEmphasis (false);
    if (a || b || c)
        repaint();                       // block chrome + header (lanes repaint themselves via alpha)
    else if (pulseMoved)
        repaint (0, 0, getWidth(), headerHeight);
}

//==============================================================================
void GroupBlock::layoutHeader()
{
    const float w = (float) getWidth();
    letterRect = { 16.0f, 10.0f, 36.0f, 36.0f };
    const float nameW = nameFont.getStringWidthFloat (info.name);
    nameRect = { letterRect.getRight() + 12.0f, 10.0f, nameW + 2.0f, 36.0f };
    const float chipW = chipFont.getStringWidthFloat (info.mode) + 16.0f;
    chipRect = { nameRect.getRight() + 12.0f, 10.0f + (36.0f - 22.0f) * 0.5f, chipW, 22.0f };
    extraChipRects.clear();
    float cx = chipRect.getRight() + 8.0f;
    for (auto& c : info.chips)
    {
        const float w = chipFont.getStringWidthFloat (c) + 16.0f;
        extraChipRects.push_back ({ cx, chipRect.getY(), w, 22.0f });
        cx += w + 8.0f;
    }
    badgeRect = { w - 16.0f - 220.0f, 10.0f, 220.0f, 36.0f };
}

void GroupBlock::resized()
{
    layoutHeader();
    int y = headerHeight + frameWidth;
    for (auto* l : lanes)
    {
        l->setBounds (frameWidth, y, getWidth() - 2 * frameWidth, laneHeight);
        y += laneHeight;
    }
}

//==============================================================================
void GroupBlock::paint (juce::Graphics& g)
{
    const float live = liveMix.value(), next = nextMix.value();
    const float bright = juce::jmax (live, next);
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);

    // chrome
    g.setColour (th::bgBlockIdle.interpolatedWith (th::bgBlock, bright));
    g.fillRoundedRectangle (bounds, 12.0f);
    auto border = th::lineBlockIdle.interpolatedWith (th::lineBorder, live);
    border = border.interpolatedWith (th::lineNext.interpolatedWith (th::stateArmed.withAlpha (0.8f), pulse * 0.6f), next);
    g.setColour (border);
    g.drawRoundedRectangle (bounds, 12.0f, 1.0f);
    if (dropMix.value() > 0.01f)
    {
        g.setColour (th::statePlay.withAlpha (0.07f * dropMix.value()));
        g.fillRoundedRectangle (bounds, 12.0f);
        g.setColour (th::statePlay.withAlpha (dropMix.value()));
        g.drawRoundedRectangle (bounds.reduced (1.0f), 11.0f, 2.0f);
    }

    // header rule
    g.setColour (th::lineHairline);
    g.fillRect (frameWidth, headerHeight - 1, getWidth() - 2 * frameWidth, 1);

    const float ha = 0.72f + 0.28f * bright;   // header content opacity (the mockup dims the whole block)

    // letter button
    {
        const bool filled = live > 0.5f && ! info.plainLetter;
        const bool isNext = next > 0.5f;
        const bool lit = live > 0.5f;
        auto edge = lit ? th::statePlay : (isNext ? th::stateArmed : th::lineBorder);
        auto fill = filled ? th::statePlay : juce::Colours::transparentBlack;
        auto text = filled ? th::bgApp : (isNext ? th::stateArmed : th::fgSecondary);
        if (hot == Hot::Letter && info.switchable)
        {
            if (filled) fill = fill.brighter (0.12f);
            else { fill = th::statePlay.withAlpha (0.12f); edge = edge.brighter (0.2f); }
        }
        if (pressed == Hot::Letter && filled)
            fill = fill.darker (0.12f);
        g.setColour (fill.withMultipliedAlpha (ha));
        g.fillRoundedRectangle (letterRect, 8.0f);
        g.setColour (edge.withMultipliedAlpha (ha));
        g.drawRoundedRectangle (letterRect.reduced (0.5f), 8.0f, 1.0f);
        g.setColour (text.withMultipliedAlpha (ha));
        g.setFont (letterFont);
        g.drawText (info.letter, letterRect.toNearestInt(), juce::Justification::centred, false);
    }

    // name
    g.setColour (th::fgPrimary.withMultipliedAlpha (ha));
    g.setFont (nameFont);
    g.drawText (info.name, nameRect, juce::Justification::centredLeft, false);

    // mode chip
    {
        const bool h = hot == Hot::Chip;
        if (h)
        {
            g.setColour (th::bgLaneElevated.withMultipliedAlpha (ha));
            g.fillRoundedRectangle (chipRect, 4.0f);
        }
        g.setColour ((h ? th::lineBorder.brighter (0.3f) : th::lineBorder).withMultipliedAlpha (ha));
        g.drawRoundedRectangle (chipRect.reduced (0.5f), 4.0f, 1.0f);
        g.setColour ((h ? th::fgPrimary : th::fgSecondary).withMultipliedAlpha (ha));
        g.setFont (chipFont);
        g.drawText (info.mode, chipRect, juce::Justification::centred, false);
    }

    for (size_t i = 0; i < extraChipRects.size(); ++i)
    {
        g.setColour (th::lineBorder.withMultipliedAlpha (ha));
        g.drawRoundedRectangle (extraChipRects[i].reduced (0.5f), 4.0f, 1.0f);
        g.setColour (th::fgSecondary.withMultipliedAlpha (ha));
        g.setFont (chipFont);
        g.drawText (info.chips[i], extraChipRects[i], juce::Justification::centred, false);
    }

    // badge
    const auto text = badgeText();
    if (text.isNotEmpty())
    {
        auto c = next > 0.5f ? th::stateArmed.withAlpha (0.6f + 0.4f * pulse)
                             : (live > 0.5f ? th::statePlay : th::fgTertiary);
        g.setColour (c);
        g.setFont (badgeFont);
        g.drawText (text, badgeRect, juce::Justification::centredRight, false);
    }
}

//==============================================================================
GroupBlock::Hot GroupBlock::hitTest (juce::Point<int> p) const
{
    const auto f = p.toFloat();
    if (letterRect.contains (f)) return Hot::Letter;
    if (chipRect.contains (f))   return Hot::Chip;
    return Hot::None;
}

void GroupBlock::mouseMove (const juce::MouseEvent& e)
{
    auto h = hitTest (e.getPosition());
    if (e.y >= headerHeight)
        h = Hot::None;
    if (h == hot)
        return;
    hot = h;
    setMouseCursor (h == Hot::None ? juce::MouseCursor::NormalCursor : juce::MouseCursor::PointingHandCursor);
    repaint (0, 0, getWidth(), headerHeight);
}

void GroupBlock::mouseExit (const juce::MouseEvent&)
{
    if (hot != Hot::None)
    {
        hot = Hot::None;
        repaint (0, 0, getWidth(), headerHeight);
    }
}

void GroupBlock::mouseDown (const juce::MouseEvent& e)
{
    if (e.y >= headerHeight)
        return;
    if (e.mods.isPopupMenu())
    {
        if (onContextMenu)
            onContextMenu (e.getScreenPosition());
        return;
    }
    pressed = hitTest (e.getPosition());
    repaint (0, 0, getWidth(), headerHeight);
}

void GroupBlock::mouseUp (const juce::MouseEvent& e)
{
    const auto was = pressed;
    pressed = Hot::None;
    repaint (0, 0, getWidth(), headerHeight);
    if (was == Hot::None || e.mods.isPopupMenu() || hitTest (e.getPosition()) != was)
        return;
    if (was == Hot::Letter && onLetterClicked) onLetterClicked();
    if (was == Hot::Chip && onModeClicked) onModeClicked();
}

juce::String GroupBlock::getTooltip()
{
    if (hot == Hot::Letter)
        return info.switchable ? "Switch to this block at the end of the loop (click again to cancel)" : juce::String();
    if (hot == Hot::Chip)
        return "Click to change how this block behaves";
    return {};
}

//==============================================================================
class GroupsView::NewZone final : public juce::Component
{
public:
    NewZone() { setInterceptsMouseClicks (false, false); setOpaque (false); }
    void setHot (bool h) { if (hot != h) { hot = h; repaint(); } }
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (1.5f);
        g.setColour (th::bgApp.withAlpha (0.9f));
        g.fillRoundedRectangle (r, 12.0f);
        g.setColour (hot ? th::statePlay : th::fgTertiary);
        const float dashes[] = { 6.0f, 4.0f };
        juce::Path p, dashed;
        p.addRoundedRectangle (r, 12.0f);
        juce::PathStrokeType (hot ? 2.0f : 1.0f).createDashedStroke (dashed, p, dashes, 2);
        g.fillPath (dashed);
        g.setFont (Fonts::make (Face::BarlowCondensed, 18.0f, 600, 1.0f));
        g.drawText ("+ NEW GROUP  -  DROP THE TRACK HERE", getLocalBounds(), juce::Justification::centred, false);
    }
private:
    bool hot = false;
};

//==============================================================================
class GroupsView::Ghost final : public juce::Component
{
public:
    Ghost() { setInterceptsMouseClicks (false, false); setOpaque (false); }

    void setSnapshot (juce::Image img, juce::Rectangle<int> size)
    {
        snapshot = std::move (img);
        setSize (size.getWidth() + 2 * pad, size.getHeight() + 2 * pad);
    }

    void paint (juce::Graphics& g) override
    {
        const auto card = getLocalBounds().reduced (pad).toFloat();
        juce::DropShadow (juce::Colours::black.withAlpha (0.55f), 18, { 0, 8 }).drawForRectangle (g, card.toNearestInt());
        g.setColour (th::bgBlock);
        g.fillRoundedRectangle (card, 10.0f);
        g.setColour (th::statePlay.withAlpha (0.55f));
        g.drawRoundedRectangle (card.reduced (0.5f), 10.0f, 1.0f);
        g.setOpacity (0.97f);
        g.drawImageAt (snapshot, pad, pad);
    }

    static constexpr int pad = 24;

private:
    juce::Image snapshot;
};

//==============================================================================
GroupsView::GroupsView()
{
    for (int i = 0; i < maxBlocks; ++i)
    {
        blocks[(size_t) i] = std::make_unique<GroupBlock>();
        auto* b = blocks[(size_t) i].get();
        b->setVisible (false);
        b->onLetterClicked = [this, i] { if (onLetterClicked) onLetterClicked (tags[(size_t) i]); };
        b->onModeClicked   = [this, i] { if (onModeClicked) onModeClicked (tags[(size_t) i]); };
        b->onContextMenu   = [this, i] (juce::Point<int> p) { if (onBlockMenu) onBlockMenu (tags[(size_t) i], p); };
        addChildComponent (*b);
    }
    ghost = std::make_unique<Ghost>();
    newZone = std::make_unique<NewZone>();
    addChildComponent (*newZone);
    addChildComponent (*ghost);
}

GroupsView::~GroupsView() = default;

void GroupsView::adopt (TrackLane& lane)
{
    if (std::find (adopted.begin(), adopted.end(), &lane) != adopted.end())
        return;
    adopted.push_back (&lane);
    lane.onDragBegin = [this] (TrackLane& l, const juce::MouseEvent& e) { dragBegin (l, e); };
    lane.onDragMove  = [this] (TrackLane& l, const juce::MouseEvent& e) { dragMove (l, e); };
    lane.onDragEnd   = [this] (TrackLane& l, const juce::MouseEvent& e) { dragEnd (l, e); };
}

void GroupsView::setBlocks (const std::vector<BlockSpec>& specs)
{
    used = juce::jmin ((int) specs.size(), maxBlocks);
    for (int i = 0; i < maxBlocks; ++i)
    {
        auto& b = *blocks[(size_t) i];
        if (i < used)
        {
            for (auto* l : specs[(size_t) i].lanes)
                adopt (*l);
            tags[(size_t) i] = specs[(size_t) i].tag;
            b.setInfo (specs[(size_t) i].info);
            if (b.getLanes() != specs[(size_t) i].lanes)
                b.setLanes (specs[(size_t) i].lanes);
            b.setVisible (true);
        }
        else
            b.setVisible (false);
    }
    relayout();
}

int GroupsView::blockOf (const TrackLane& lane) const
{
    for (int i = 0; i < used; ++i)
        for (auto* l : blocks[(size_t) i]->getLanes())
            if (l == &lane)
                return i;
    return -1;
}

void GroupsView::frame (double now)
{
    for (int i = 0; i < used; ++i)
    {
        blocks[(size_t) i]->frame (now);
        for (auto* l : blocks[(size_t) i]->getLanes())
            l->frame (now);
    }
}

void GroupsView::resized() { relayout(); }

void GroupsView::relayout()
{
    if (used == 0)
        return;
    const int padX = 32, padY = 22, gap = 16;
    int totalLanes = 0;
    for (int i = 0; i < used; ++i)
        totalLanes += (int) blocks[(size_t) i]->getLanes().size();

    const int chrome = used * (GroupBlock::headerHeight + 2 * GroupBlock::frameWidth) + (used - 1) * gap;
    const int avail = getHeight() - 2 * padY - chrome;
    const int laneH = totalLanes > 0 ? juce::jlimit (52, 92, avail / totalLanes) : 64;

    int y = padY;
    for (int i = 0; i < used; ++i)
    {
        auto& b = *blocks[(size_t) i];
        b.setLaneHeight (laneH);
        const int h = b.heightFor (laneH);
        b.setBounds (padX, y, getWidth() - 2 * padX, h);
        y += h + gap;
    }
}

int GroupsView::blockAt (juce::Point<int> p) const
{
    if (newZone->isVisible() && newZone->getBounds().contains (p))
        return used;                                    // the "+ new group" zone
    for (int i = 0; i < used; ++i)
        if (blocks[(size_t) i]->getBounds().contains (p))
            return i;
    // between blocks / margins: nearest by vertical distance
    int best = -1, bestD = 1 << 30;
    for (int i = 0; i < used; ++i)
    {
        const auto r = blocks[(size_t) i]->getBounds();
        const int d = p.y < r.getY() ? r.getY() - p.y : (p.y > r.getBottom() ? p.y - r.getBottom() : 0);
        if (d < bestD) { bestD = d; best = i; }
    }
    return bestD < 28 ? best : -1;
}

void GroupsView::dragBegin (TrackLane& lane, const juce::MouseEvent& e)
{
    dragFrom = blockOf (lane);
    dragTarget = dragFrom;
    if (canCreateGroup && canCreateGroup (lane))
    {
        newZone->setBounds (32, getHeight() - 22 - 44, getWidth() - 64, 44);
        newZone->setHot (false);
        newZone->setVisible (true);
    }
    const auto mouse = e.getEventRelativeTo (this).getPosition();
    const auto laneTopLeft = getLocalPoint (&lane, juce::Point<int>());
    grabOffset = mouse - laneTopLeft;

    const float scale = juce::Component::getApproximateScaleFactorForComponent (this);
    auto snap = lane.createComponentSnapshot (lane.getLocalBounds(), true, juce::jmax (1.0f, scale * 2.0f));
    ghost->setSnapshot (snap, lane.getLocalBounds());
    lane.setDragPlaceholder (true);
    ghost->setVisible (true);
    ghost->toFront (false);
    dragMove (lane, e);
}

void GroupsView::dragMove (TrackLane& lane, const juce::MouseEvent& e)
{
    const auto mouse = e.getEventRelativeTo (this).getPosition();
    auto topLeft = mouse - grabOffset;
    topLeft.y -= 4;   // lifted
    const int g = Ghost::pad;
    ghost->setTopLeftPosition (topLeft.x - g, topLeft.y - g);

    const int t = blockAt (mouse);
    if (t != dragTarget)
    {
        if (dragTarget >= 0 && dragTarget < used && dragTarget != dragFrom)
            blocks[(size_t) dragTarget]->setDropHighlight (false);
        dragTarget = t;
        if (dragTarget >= 0 && dragTarget < used && dragTarget != dragFrom)
            blocks[(size_t) dragTarget]->setDropHighlight (true);
        newZone->setHot (dragTarget == used);
    }
    juce::ignoreUnused (lane);
}

void GroupsView::dragEnd (TrackLane& lane, const juce::MouseEvent&)
{
    ghost->setVisible (false);
    newZone->setVisible (false);
    lane.setDragPlaceholder (false);
    for (int i = 0; i < used; ++i)
        blocks[(size_t) i]->setDropHighlight (false);
    const int from = dragFrom, to = dragTarget;
    dragFrom = dragTarget = -1;
    if (to >= 0 && from >= 0 && to != from && onLaneDropped)
        onLaneDropped (lane, tags[(size_t) from], to == used ? newGroupTag : tags[(size_t) to]);
}

} // namespace miggy::deck
