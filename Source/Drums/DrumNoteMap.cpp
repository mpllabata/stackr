#include "DrumNoteMap.h"

namespace drums
{
namespace
{
    constexpr int kStackrNotes[kNumRoles] = { 36, 38, 37, 42, 44, 46, 43, 47, 50, 49, 51 };
    const char* const kRoleNames[kNumRoles] = { "Kick", "Snare", "Cross-stick", "Hat closed", "Hat pedal", "Hat open",
                                                "Tom low", "Tom mid", "Tom high", "Crash", "Ride" };
}

int stackrNote (Role r) noexcept { return kStackrNotes[(int) r]; }
const char* roleName (Role r) noexcept { return kRoleNames[(int) r]; }

int roleForStackrNote (int note) noexcept
{
    for (int i = 0; i < kNumRoles; ++i)
        if (kStackrNotes[i] == note)
            return i;
    return -1;
}

const std::vector<NoteMapPreset>& noteMapPresets()
{
    static const std::vector<NoteMapPreset> presets = {
        { "gm", "General MIDI", "Kick 36, snare 38, cross-stick 37, hats 42/44/46, toms 43/47/50, crash 49, ride 51",
          { 36, 38, 37, 42, 44, 46, 43, 47, 50, 49, 51 } },
        { "gm-snare-stick", "GM, cross-stick on snare", "As GM, but the cross-stick plays the snare (for kits with no note 37)",
          { 36, 38, 38, 42, 44, 46, 43, 47, 50, 49, 51 } },
        { "gm-wide-toms", "GM, wide tom spread", "As GM, toms on 41 / 45 / 48 (low floor, low, hi-mid)",
          { 36, 38, 37, 42, 44, 46, 41, 45, 48, 49, 51 } },
    };
    return presets;
}

const NoteMapPreset* findNoteMapPreset (const juce::String& id)
{
    for (const auto& p : noteMapPresets())
        if (id == p.id)
            return &p;
    return nullptr;
}

RoleNotes presetNotes (const juce::String& id)
{
    const auto* p = findNoteMapPreset (id);
    return p != nullptr ? p->notes : noteMapPresets().front().notes;
}

juce::String mappingHintFor (const juce::String& n)
{
    if (n.containsIgnoreCase ("EZdrummer") || n.containsIgnoreCase ("Superior"))
        return "Toontrack's default mapping is an extended General MIDI: use General MIDI.";
    if (n.containsIgnoreCase ("Abbey Road") || n.containsIgnoreCase ("Studio Drummer"))
        return "Kontakt kits ship a General MIDI mapping template: select it in the kit's MIDI mapping, then use General MIDI.";
    if (n.containsIgnoreCase ("Addictive"))
        return "XLN's default map is GM-like (kick 36, snare 38): try General MIDI, edit the table if a piece is off.";
    if (n.containsIgnoreCase ("Battery"))
        return "Battery cells are mapped per kit: load a GM-mapped kit or edit the table to match your cells.";
    if (n.containsIgnoreCase ("MODO"))
        return "Try General MIDI; edit the table if a piece plays the wrong sound.";
    return "Try General MIDI; if a piece plays the wrong sound, edit the table below (click a piece to hear it).";
}
} // namespace drums
