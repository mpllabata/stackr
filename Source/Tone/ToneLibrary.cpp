#include "ToneLibrary.h"

#include <algorithm>

namespace
{
    const juce::Identifier idTone ("STACKRTONE");
}

juce::File ToneLibrary::defaultFolder()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Stackr").getChildFile ("Tones");
}

std::unique_ptr<juce::XmlElement> ToneLibrary::toXml (const Tone& tone)
{
    juce::ValueTree tree (idTone);
    tree.setProperty ("version", 1, nullptr);
    tree.setProperty ("id", tone.id, nullptr);
    tree.setProperty ("name", tone.name, nullptr);
    tree.setProperty ("bypassed", tone.bypassed, nullptr);
    tree.setProperty ("created", juce::String (tone.createdMs), nullptr);
    tree.appendChild (InputPluginChain::presetToValueTree (tone.preset), nullptr);
    return tree.createXml();
}

bool ToneLibrary::fromXml (const juce::XmlElement& xml, Tone& out)
{
    if (! xml.hasTagName (idTone.toString()))
        return false;

    const auto tree = juce::ValueTree::fromXml (xml);
    if (! tree.isValid())
        return false;

    const juce::String id = tree.getProperty ("id").toString();
    const juce::String name = tree.getProperty ("name").toString();
    if (id.isEmpty() || name.isEmpty())
        return false;

    const auto chain = tree.getChild (0);
    if (! chain.isValid())
        return false;

    out.id = id;
    out.name = name;
    out.bypassed = (bool) tree.getProperty ("bypassed", false);
    out.createdMs = tree.getProperty ("created").toString().getLargeIntValue();
    out.preset = InputPluginChain::presetFromValueTree (chain);
    out.preset.name = name;
    return true;
}

juce::File ToneLibrary::fileForId (const juce::String& id) const
{
    return dir.getChildFile (juce::File::createLegalFileName (id) + extension);
}

bool ToneLibrary::save (Tone& tone)
{
    if (tone.id.isEmpty())
        tone.id = juce::Uuid().toDashedString();
    if (tone.createdMs == 0)
        tone.createdMs = juce::Time::currentTimeMillis();

    if (! dir.createDirectory().wasOk())
        return false;

    auto xml = toXml (tone);
    return xml != nullptr && fileForId (tone.id).replaceWithText (xml->toString());
}

bool ToneLibrary::remove (const juce::String& id)
{
    return fileForId (id).deleteFile();
}

std::vector<Tone> ToneLibrary::loadAll (juce::StringArray* problems)
{
    std::vector<Tone> tones;

    auto files = dir.findChildFiles (juce::File::findFiles, false, juce::String ("*") + extension);
    // Id-named files (the ones we wrote) win a duplicate-id tie over copies with arbitrary names.
    std::stable_sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
    {
        return (a.getFileNameWithoutExtension().length() == 36) > (b.getFileNameWithoutExtension().length() == 36);
    });

    for (const auto& f : files)
    {
        Tone t;
        std::unique_ptr<juce::XmlElement> xml (juce::XmlDocument::parse (f));

        if (xml != nullptr && fromXml (*xml, t))
        {
            // A copied file carries the same id: give it a fresh one (and its own file) so the list can
            // refer to each tone unambiguously. The copy's old file is removed after the new one is written.
            const bool duplicate = std::any_of (tones.begin(), tones.end(), [&t] (const Tone& o) { return o.id == t.id; });
            if (duplicate)
            {
                t.id = juce::Uuid().toDashedString();
                if (save (t))
                    f.deleteFile();
            }
            tones.push_back (std::move (t));
        }
        else if (problems != nullptr)
            problems->add (f.getFileName());
    }

    std::stable_sort (tones.begin(), tones.end(), [] (const Tone& a, const Tone& b)
    {
        return a.createdMs != b.createdMs ? a.createdMs < b.createdMs : a.name < b.name;
    });
    return tones;
}
