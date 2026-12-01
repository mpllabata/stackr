#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "PedalActions.h"

/** Wire-level message kinds a pedal button can be bound to. */
enum class PedalMsgType { ControlChange, Note, ProgramChange };

/** How a button talks on the wire (learned). */
enum class PedalBehaviour
{
    Momentary,        ///< press sends "on", release sends "off" (CC >0/0, note on/off). Offers Hold.
    SinglePerPress,   ///< one message per press, nothing on release (or same value each time)
    LatchingToggle    ///< one message per press, values alternate (e.g. CC 127, then 0)
};

/** A raw, normalised pedal message (used by the matcher and the learner). */
struct PedalRawMessage
{
    PedalMsgType type = PedalMsgType::ControlChange;
    int number = 0;     ///< CC number / note number / program number
    int channel = 1;    ///< 1-16
    int value = 0;      ///< CC value; note velocity (0 for note-off); 127 for program change
    int64_t timeMs = 0; ///< arrival time (any monotonic origin)
};

/** The learned wire identity of a button. Value (127/0) is not part of it. */
struct PedalBinding
{
    PedalMsgType type = PedalMsgType::ControlChange;
    int number = 0;
    int channel = 1;

    bool operator== (const PedalBinding& o) const noexcept
    {
        return type == o.type && number == o.number && channel == o.channel;
    }
    bool operator!= (const PedalBinding& o) const noexcept { return ! (*this == o); }
};

struct PedalButtonConfig
{
    bool bound = false;   ///< false = not learned yet; matches nothing
    PedalBinding binding;
    PedalBehaviour behaviour = PedalBehaviour::Momentary;
    PedalActionRef tap, hold, doubleTap;

    /** Hold needs a release event, so only Momentary buttons offer it. DoubleTap and
        Tap work from press timing alone and are available for every behaviour. */
    bool supportsHold() const noexcept { return behaviour == PedalBehaviour::Momentary; }

    PedalActionRef actionFor (PedalGesture g) const noexcept
    {
        switch (g)
        {
            case PedalGesture::Tap:       return tap;
            case PedalGesture::Hold:      return supportsHold() ? hold : PedalActionRef {};
            case PedalGesture::DoubleTap: return doubleTap;
        }
        return {};
    }

    void setAction (PedalGesture g, PedalActionRef a) noexcept
    {
        switch (g)
        {
            case PedalGesture::Tap:       tap = a; break;
            case PedalGesture::Hold:      hold = a; break;
            case PedalGesture::DoubleTap: doubleTap = a; break;
        }
    }
};

/** What a matched wire message means for a button. */
struct PedalButtonEvent
{
    int buttonIndex = 0;
    bool isDown = false;
    /** True for non-momentary buttons: one message is a complete press, so the
        consumer must synthesise the release right after the press. */
    bool oneShot = false;
};

/**
    PedalLayout - the user's pedal mapping: 1..MAX_BUTTONS buttons, each with a
    learned binding/behaviour and an action per gesture. A plain value type;
    the live copy is shared as an immutable std::shared_ptr<const PedalLayout>
    (see MidiPedalController::setLayout), so the MIDI thread never sees a
    half-edited layout.
*/
class PedalLayout
{
public:
    static constexpr int MIN_BUTTONS = 1;
    static constexpr int MAX_BUTTONS = 8;
    static constexpr int DEFAULT_TRACKS = 4;   ///< tracks the default layout targets

    /** Reproduces the original hardcoded behaviour: 4 buttons, CC 32+N on channel 1,
        momentary; Tap = record/play/overdub track N, Hold = clear, DoubleTap = stop. */
    static PedalLayout makeDefault();

    /** APP-L12: what a first-time user starts with: DEFAULT_TRACKS buttons, none bound (they match no MIDI until the
        user learns a pedal), with the default-style actions pre-assigned so learning is the only step. */
    static PedalLayout makeUnbound();

    /** APP-L12: the layout to start with given the saved "pedalLayout" setting ("" = never saved). A saved, valid layout
        is returned unchanged; nothing saved/unreadable = makeUnbound() for a fresh install, but makeDefault() (CC 32-35, what the app always did) for a
        `legacyInstall` (settings file existed before, so the user may rely on it), so existing pedals keep working. */
    static PedalLayout initialFromSaved (const std::string& savedJson, bool legacyInstall);

    /** True when at least one button has a learned binding. */
    bool anyBound() const noexcept;

    int numButtons() const noexcept { return (int) buttons.size(); }
    const PedalButtonConfig& button (int i) const { return buttons[(size_t) i]; }
    PedalButtonConfig& button (int i) { return buttons[(size_t) i]; }

    /** Grow (new buttons unbound, default-style actions for track i%4) or shrink. */
    void setNumButtons (int n);

    /** Replace a button's binding (after learning); clears a Hold action if the new
        behaviour can't produce one. */
    void setLearned (int i, const PedalBinding& binding, PedalBehaviour behaviour);

    /** Index of another button already using this binding, or -1. */
    int findConflict (const PedalBinding& binding, int exceptButton) const;

    /** Interpret a raw message. nullopt when no button is bound to it, or the message
        isn't meaningful for that button's behaviour (e.g. note-off on a single-press note). */
    std::optional<PedalButtonEvent> match (const PedalRawMessage& m) const;

    /** Clamp counts/tracks, drop Hold on non-momentary buttons, force Program Change
        buttons to SinglePerPress. Called after load and edits. */
    void sanitise();

    bool operator== (const PedalLayout& o) const;

    static std::string describeBinding (const PedalButtonConfig& b);   ///< "CC 32 - ch 1"
    static std::string describeBehaviour (PedalBehaviour b);

    //==========================================================================
    /** Versioned JSON; stable string names for enums. */
    std::string toJson() const;
    /** nullopt on malformed input (caller falls back to makeDefault). */
    static std::optional<PedalLayout> fromJson (const std::string& json);

private:
    std::vector<PedalButtonConfig> buttons;
};
