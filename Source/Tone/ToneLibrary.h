#pragma once

#include "Tone.h"

#include <vector>

//==============================================================================
/**
    ToneLibrary -- one file per tone in a folder (default ~/Library/Application Support/Stackr/Tones).
    File = XML: <STACKRTONE version id name bypassed created><TONECHAIN .../></STACKRTONE>.
    Files are written atomically (temp + rename). A corrupt/unreadable file is skipped and reported,
    never fatal. Message thread only.
*/
class ToneLibrary
{
public:
    explicit ToneLibrary (juce::File folder) : dir (std::move (folder)) {}

    static juce::File defaultFolder();
    static constexpr const char* extension = ".stackrtone";

    const juce::File& getFolder() const noexcept { return dir; }

    /** Loads every tone file, oldest first. Unreadable files are skipped; their names go to `problems`. */
    std::vector<Tone> loadAll (juce::StringArray* problems = nullptr) const;

    /** Writes (or overwrites, keyed by tone.id) the tone's file. Assigns id/createdMs when empty. */
    bool save (Tone& tone);

    bool remove (const juce::String& id);

    /** Pure (de)serialisation -- exposed for tests. fromXml returns false for anything malformed. */
    static std::unique_ptr<juce::XmlElement> toXml (const Tone& tone);
    static bool fromXml (const juce::XmlElement& xml, Tone& out);

private:
    juce::File fileForId (const juce::String& id) const;

    juce::File dir;
};
