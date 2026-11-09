#pragma once

#include "Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace miggy
{
/** About / credits window: the third-party attributions the licences require, plus the drum credits shipped as
    Resources/Drums/CREDITS.md (kit and groove details, changes made). Message thread. */
inline juce::String creditsText (const juce::File& drumsRoot)
{
    juce::String t;
    t << "Stackr - a guitar looper. Licensed under the GNU AGPL v3.\n\n"
      << "BUILT WITH\n"
      << "JUCE (https://juce.com), used under the AGPLv3 licence option.\n"
      << "Fonts: Barlow, Barlow Condensed (The Barlow Project Authors) and JetBrains Mono (The JetBrains Mono Project Authors), "
         "SIL Open Font License 1.1.\n\n"
      << "DRUMS\n"
      << "Drum samples provided by DrumGizmo.org.\n"
      << "Studio kit: MuldjordKit by Lars Muldjord (DrumGizmo), FreePats build - CC BY 4.0.\n"
      << "Rock kit: CrocellKit by Crocell / JBOSound / Lars Muldjord (DrumGizmo) - CC BY 4.0.\n"
      << "Vintage and Jazz kits: DRSKit by DRSDrums (Jes Eiler), Deva and Lars Muldjord (DrumGizmo) - CC BY 4.0.\n"
      << "Electro kit: synthesised for Stackr - CC0.\n"
      << "Groove patterns: Groove MIDI Dataset, (c) Google LLC, CC BY 4.0 (https://magenta.tensorflow.org/datasets/groove), "
         "plus patterns written for Stackr. Jon Gillick, Adam Roberts, Jesse Engel, Douglas Eck, David Bamman: "
         "\"Learning to Groove with Inverse Sequence Transformations\", ICML 2019.\n"
      << "CC BY 4.0: https://creativecommons.org/licenses/by/4.0/ - the samples and patterns were changed (mixed, trimmed, "
         "levelled, selected); details below.\n\n"
      << "----------------------------------------\n\n";
    const auto f = drumsRoot.getChildFile ("CREDITS.md");
    t << (f.existsAsFile() ? f.loadFileAsString() : juce::String ("(CREDITS.md not found)"));
    return t;
}

inline void showCredits (const juce::File& drumsRoot)
{
    namespace th = miggy::theme;
    auto* ed = new juce::TextEditor();
    ed->setMultiLine (true, true);
    ed->setReadOnly (true);
    ed->setCaretVisible (false);
    ed->setFont (th::labelFont (13.0f));
    ed->setColour (juce::TextEditor::backgroundColourId, th::bgLane);
    ed->setColour (juce::TextEditor::textColourId, th::fgPrimary);
    ed->setColour (juce::TextEditor::outlineColourId, th::lineStrong);
    ed->setText (creditsText (drumsRoot), false);
    ed->setSize (720, 560);

    juce::DialogWindow::LaunchOptions o;
    o.dialogTitle = "About Stackr - credits and licences";
    o.dialogBackgroundColour = th::bgLane;
    o.content.setOwned (ed);
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.launchAsync();
}
} // namespace miggy
