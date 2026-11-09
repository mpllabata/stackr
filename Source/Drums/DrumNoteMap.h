#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace drums
{
/** The drum pieces Stackr's grooves use (a fixed GM map: 36 kick, 37 cross-stick, 38 snare, 42/44/46 hats,
    43/47/50 toms, 49 crash, 51 ride). A NoteMap sends each of these to whatever note a drum plugin expects. */
enum class Role : int
{
    Kick, Snare, CrossStick, HatClosed, HatPedal, HatOpen, TomLow, TomMid, TomHigh, Crash, Ride
};
constexpr int kNumRoles = 11;

using RoleNotes = std::array<int, kNumRoles>;

int stackrNote (Role r) noexcept;                 ///< the GM note the groove files use for this piece
int roleForStackrNote (int note) noexcept;        ///< -1 = not one of the 11 pieces (passed through unchanged)
const char* roleName (Role r) noexcept;

struct NoteMapPreset
{
    const char* id;
    const char* name;
    const char* about;
    RoleNotes notes;
};

/** Built-in presets (index 0 = "gm", the default). The user's own table is the preset id "custom". */
const std::vector<NoteMapPreset>& noteMapPresets();
const NoteMapPreset* findNoteMapPreset (const juce::String& id);
RoleNotes presetNotes (const juce::String& id);   ///< unknown id -> GM

/** Short advice for a plugin (by name) about which mapping to pick / set inside the plugin. Never empty. */
juce::String mappingHintFor (const juce::String& pluginName);

/**
    NoteMap -- Stackr note (0..127) -> plugin note, or "drop". Written by the message thread, read by the audio
    thread: plain relaxed atomics (a torn update only mis-sends one hit, never UB).
*/
class NoteMap
{
public:
    static constexpr uint8_t kDrop = 255;

    NoteMap() { setRoles (presetNotes ("gm")); }

    /** Message thread. A role note < 0 or > 127 drops that piece. */
    void setRoles (const RoleNotes& n) noexcept
    {
        for (int i = 0; i < 128; ++i)
            table[(size_t) i].store ((uint8_t) i, std::memory_order_relaxed);   // unknown notes pass through
        for (int r = 0; r < kNumRoles; ++r)
        {
            const int src = stackrNote ((Role) r);
            const int dst = n[(size_t) r];
            table[(size_t) src].store (dst >= 0 && dst <= 127 ? (uint8_t) dst : kDrop, std::memory_order_relaxed);
        }
    }

    /** Audio-safe. -1 = drop. */
    int translate (int note) const noexcept
    {
        if (note < 0 || note > 127)
            return -1;
        const uint8_t v = table[(size_t) note].load (std::memory_order_relaxed);
        return v == kDrop ? -1 : (int) v;
    }

private:
    std::array<std::atomic<uint8_t>, 128> table;
};

/** JSON <-> (preset id, custom notes). `custom` is only meaningful when id == "custom". */
struct NoteMapSetting
{
    juce::String id = "gm";
    RoleNotes custom = presetNotes ("gm");

    RoleNotes effective() const { return id == "custom" ? custom : presetNotes (id); }
    bool operator== (const NoteMapSetting& o) const noexcept { return id == o.id && (id != "custom" || custom == o.custom); }
};
} // namespace drums
