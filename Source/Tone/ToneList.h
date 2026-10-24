#pragma once

#include <juce_core/juce_core.h>

#include <vector>

//==============================================================================
/**
    ToneList -- an ordered list of tone ids with a current position. This is the object a Song will
    own later (one list per song); for now there is one global list persisted in the app settings.
    Pure data, message thread only. Navigation does NOT wrap by default (stage-safe: stomping "next"
    on the last tone must not jump to the first); `wrap` makes it circular.
*/
class ToneList
{
public:
    int size() const noexcept { return (int) ids.size(); }
    int getIndex() const noexcept { return index; }               ///< -1 when empty
    const std::vector<juce::String>& getIds() const noexcept { return ids; }
    juce::String getCurrentId() const { return index >= 0 ? ids[(size_t) index] : juce::String(); }
    bool contains (const juce::String& id) const { return indexOf (id) >= 0; }
    int indexOf (const juce::String& id) const;

    bool wrap = false;

    /** Each returns true if the position changed. */
    bool next();
    bool prev();
    bool first();
    bool goTo (int newIndex);
    bool goToId (const juce::String& id);

    /** Appends (no duplicates). The first tone added becomes current. */
    void add (const juce::String& id);
    /** Keeps the current tone current when possible; otherwise clamps. */
    void remove (const juce::String& id);
    /** Drops ids that are not in `known` (e.g. their file was deleted/corrupt). */
    void prune (const std::vector<juce::String>& known);
    void clear() { ids.clear(); index = -1; }
    /** Keeps the ids but marks no tone as current (index -1): the live sound is not one of them, so the
        next() press lands on the first tone. */
    void clearCurrent() noexcept { index = -1; }

    /** "index\nid\nid..." -- tolerant of garbage. */
    juce::String serialise() const;
    static ToneList deserialise (const juce::String& text);

private:
    std::vector<juce::String> ids;
    int index = -1;
};
