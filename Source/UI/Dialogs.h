#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace miggy::dialogs
{
    /** Async single-line text prompt (no modal loop). `done` gets the trimmed text; not called on Cancel/empty. */
    inline void promptText (const juce::String& title, const juce::String& message, const juce::String& initial,
                            std::function<void (const juce::String&)> onDone)
    {
        auto* window = new juce::AlertWindow (title, message, juce::MessageBoxIconType::NoIcon);
        window->addTextEditor ("text", initial);
        window->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        window->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        window->enterModalState (true, juce::ModalCallbackFunction::create ([window, done = std::move (onDone)] (int result)
        {
            const auto text = window->getTextEditorContents ("text").trim();
            if (result == 1 && text.isNotEmpty() && done)
                done (text);
        }), true);
    }

    /** Async OK/Cancel confirmation. `done` is only called on OK. */
    inline void confirm (const juce::String& title, const juce::String& message, const juce::String& okText,
                         std::function<void()> onOk)
    {
        juce::AlertWindow::showAsync (juce::MessageBoxOptions::makeOptionsOkCancel (
                                          juce::MessageBoxIconType::WarningIcon, title, message, okText, "Cancel"),
                                      [done = std::move (onOk)] (int result)
                                      {
                                          if (result == 1 && done)
                                              done();
                                      });
    }
}
