#include "ToneList.h"

#include <algorithm>

int ToneList::indexOf (const juce::String& id) const
{
    for (size_t i = 0; i < ids.size(); ++i)
        if (ids[i] == id)
            return (int) i;
    return -1;
}

bool ToneList::goTo (int newIndex)
{
    if (newIndex < 0 || newIndex >= size() || newIndex == index)
        return false;
    index = newIndex;
    return true;
}

bool ToneList::goToId (const juce::String& id) { return goTo (indexOf (id)); }

bool ToneList::next()
{
    if (size() == 0) return false;
    if (index + 1 < size()) return goTo (index + 1);
    return wrap && size() > 1 ? goTo (0) : false;
}

bool ToneList::prev()
{
    if (size() == 0) return false;
    if (index > 0) return goTo (index - 1);
    return wrap && size() > 1 ? goTo (size() - 1) : false;
}

bool ToneList::first() { return goTo (0); }

void ToneList::add (const juce::String& id)
{
    if (id.isEmpty() || contains (id))
        return;
    ids.push_back (id);
    if (index < 0)
        index = 0;
}

void ToneList::remove (const juce::String& id)
{
    const int i = indexOf (id);
    if (i < 0)
        return;

    ids.erase (ids.begin() + i);
    if (ids.empty())            index = -1;
    else if (i < index)         --index;
    else if (index >= size())   index = size() - 1;
}

void ToneList::prune (const std::vector<juce::String>& known)
{
    const auto current = getCurrentId();
    std::vector<juce::String> kept;
    for (const auto& id : ids)
        if (std::find (known.begin(), known.end(), id) != known.end())
            kept.push_back (id);

    ids = std::move (kept);
    const int i = indexOf (current);
    index = ids.empty() ? -1 : (i >= 0 ? i : (current.isEmpty() ? -1 : juce::jlimit (0, size() - 1, index)));
}

juce::String ToneList::serialise() const
{
    juce::StringArray lines;
    lines.add (juce::String (index));
    for (const auto& id : ids)
        lines.add (id);
    return lines.joinIntoString ("\n");
}

ToneList ToneList::deserialise (const juce::String& text)
{
    ToneList list;
    auto lines = juce::StringArray::fromLines (text);
    if (lines.size() == 0)
        return list;

    for (int i = 1; i < lines.size(); ++i)
        list.add (lines[i].trim());

    list.index = list.ids.empty() || lines[0].getIntValue() < 0 ? -1 : juce::jlimit (0, list.size() - 1, lines[0].getIntValue());
    return list;
}
