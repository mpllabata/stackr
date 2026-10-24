#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <memory>
#include <vector>

#include "Motion.h"
#include "TrackLane.h"

namespace miggy::deck
{

/** Everything a block header needs. Generic on purpose: today it is filled from a track *section*, tomorrow
    from a *group* (A-D, Free / Exclusive / Step) without touching the component. */
struct GroupInfo
{
    enum class Status { Idle, Live, Next };

    juce::String letter { "A" };       ///< the square letter button ("A", "B", "F"...)
    juce::String name { "Group" };
    juce::String mode { "EXCLUSIVE" }; ///< chip text
    juce::String badge;                ///< right-aligned text; "" = derived from status ("LIVE" / "NEXT - AT BAR 1" / "")
    std::vector<juce::String> chips;   ///< extra read-only chips after the mode chip ("STEP 2/3", "REPEAT 1/2")
    Status status = Status::Idle;
    bool plainLetter = false;          ///< Free-style letter: outlined, never filled (a block that just plays through)
    bool alwaysLive = false;           ///< Free blocks: not dimmed when not "selected"
    bool switchable = true;            ///< letter button does something

    bool operator== (const GroupInfo& o) const noexcept
    {
        return letter == o.letter && name == o.name && mode == o.mode && badge == o.badge && chips == o.chips && status == o.status
            && plainLetter == o.plainLetter && alwaysLive == o.alwaysLive && switchable == o.switchable;
    }
};

//==============================================================================
/** Rounded 12 px block: header strip (letter button, name, mode chip, status badge) over a stack of TrackLanes.
    Dims when idle, brightens when live, pulses its border / badge while NEXT. Message thread only. */
class GroupBlock final : public juce::Component,
                         public juce::TooltipClient
{
public:
    static constexpr int headerHeight = 57;   // 10 + 36 + 10 + 1px rule
    static constexpr int frameWidth = 1;      // border

    GroupBlock();
    ~GroupBlock() override;

    void setInfo (const GroupInfo& info);
    /** Reparents the lanes into this block (order = top to bottom). */
    void setLanes (const std::vector<TrackLane*>& newLanes);
    const std::vector<TrackLane*>& getLanes() const noexcept { return lanes; }
    int heightFor (int laneHeight) const noexcept { return headerHeight + 2 * frameWidth + (int) lanes.size() * laneHeight; }
    void setLaneHeight (int h);
    void setDropHighlight (bool on);

    void frame (double nowSec);

    std::function<void()> onLetterClicked, onModeClicked;
    std::function<void (juce::Point<int> screenPos)> onContextMenu;

    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    juce::String getTooltip() override;

private:
    enum class Hot { None, Letter, Chip };
    Hot hitTest (juce::Point<int> p) const;
    void layoutHeader();
    juce::String badgeText() const;
    void applyEmphasis (bool force);

    GroupInfo info;
    std::vector<TrackLane*> lanes;
    int laneHeight = 64;

    AnimatedValue liveMix { 0.0f }, nextMix { 0.0f }, dropMix { 0.0f };
    float pulse = 1.0f;
    float lastAlpha = -1.0f;
    bool lastIdle = false;

    juce::Rectangle<float> letterRect, chipRect, badgeRect, nameRect;
    std::vector<juce::Rectangle<float>> extraChipRects;
    juce::Font letterFont, nameFont, chipFont, badgeFont;
    Hot hot = Hot::None, pressed = Hot::None;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GroupBlock)
};

//==============================================================================
/** Stack of GroupBlocks filling the area between header and footer; owns the lane drag-and-drop. */
class GroupsView final : public juce::Component
{
public:
    /** `tag` is the owner's id for the block (e.g. the group index); callbacks report tags, not positions. */
    struct BlockSpec { int tag = 0; GroupInfo info; std::vector<TrackLane*> lanes; };
    static constexpr int newGroupTag = -2;

    static constexpr int maxBlocks = 6;

    GroupsView();
    ~GroupsView() override;

    void setBlocks (const std::vector<BlockSpec>& specs);
    int numBlocks() const noexcept { return used; }
    GroupBlock& block (int i) { return *blocks[(size_t) i]; }
    /** Block index currently containing `lane`, -1 if none. */
    int blockOf (const TrackLane& lane) const;

    void frame (double nowSec);

    std::function<void (int tag)> onLetterClicked, onModeClicked;
    std::function<void (int tag, juce::Point<int> screenPos)> onBlockMenu;
    /** A lane was dropped on another block (not its own); toTag == newGroupTag for the "+ new group" zone. */
    std::function<void (TrackLane& lane, int fromTag, int toTag)> onLaneDropped;
    /** Asked when a drag starts: may the "+ new group" drop zone be offered for this lane? */
    std::function<bool (TrackLane& lane)> canCreateGroup;

    void resized() override;
    void paint (juce::Graphics&) override {}

private:
    class Ghost;
    class NewZone;
    void relayout();
    void adopt (TrackLane& lane);
    int blockAt (juce::Point<int> p) const;
    void dragBegin (TrackLane& lane, const juce::MouseEvent& e);
    void dragMove (TrackLane& lane, const juce::MouseEvent& e);
    void dragEnd (TrackLane& lane, const juce::MouseEvent& e);

    std::array<std::unique_ptr<GroupBlock>, maxBlocks> blocks;
    int used = 0;
    std::unique_ptr<Ghost> ghost;
    std::unique_ptr<NewZone> newZone;
    std::array<int, maxBlocks> tags {};
    juce::Point<int> grabOffset;
    int dragFrom = -1, dragTarget = -1;
    std::vector<TrackLane*> adopted;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GroupsView)
};

} // namespace miggy::deck
