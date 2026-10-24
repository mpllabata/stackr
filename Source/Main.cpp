#include "MainComponent.h"
#include "Audio/PluginScan.h"

//==============================================================================
class MiggyLoopsApplication final : public juce::JUCEApplication
{
public:
    //==========================================================================
    MiggyLoopsApplication() {}

    // Compile definitions from CMakeLists.txt supply these values
    const juce::String getApplicationName() override       { return JUCE_APPLICATION_NAME_STRING; }
    const juce::String getApplicationVersion() override    { return JUCE_APPLICATION_VERSION_STRING; }
    // A scan child is a second instance of this very executable; it must not be forwarded to
    // (and swallowed by) the running app.
    bool moreThanOneInstanceAllowed() override
    {
        pluginscan::ScanArgs ignored;
        return pluginscan::parseScanArgs (getCommandLineParameters(), ignored);
    }

    //==========================================================================
    void initialise (const juce::String& commandLine) override
    {
        // Plugin-scan child: probe one plugin and exit. Never touches audio devices or windows.
        // Runs here, on the message thread, because AudioUnit scanning may need it.
        pluginscan::ScanArgs scanArgs;
        if (pluginscan::parseScanArgs (commandLine, scanArgs))
        {
            juce::Process::setDockIconVisible (false);
            setApplicationReturnValue (pluginscan::runScanChild (scanArgs));
            quit();
            return;
        }

        mainWindow.reset (new MainWindow (getApplicationName()));
    }

    void shutdown() override
    {
        mainWindow = nullptr;
    }

    //==========================================================================
    void systemRequestedQuit() override
    {
        // Ask about unsaved session changes first (async dialog); fall back to a plain quit.
        if (mainWindow != nullptr)
            if (auto* mc = dynamic_cast<MainComponent*> (mainWindow->getContentComponent()))
            {
                mc->requestQuit();
                return;
            }
        quit();
    }

    void anotherInstanceStarted (const juce::String& commandLine) override
    {
        juce::ignoreUnused (commandLine);
    }

    //==========================================================================
    /*
        Desktop window containing the MainComponent.
        Supports native macOS title bar, resizing, and full-screen mode.
    */
    class MainWindow final : public juce::DocumentWindow
    {
    public:
        explicit MainWindow (juce::String name)
            : DocumentWindow (name,
                              juce::Colour (0xff1a1a2e),
                              DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new MainComponent(), true);

           #if JUCE_IOS || JUCE_ANDROID
            setFullScreen (true);
           #else
            setResizable (true, true);
            setResizeLimits (640, 480, 10000, 10000);
            centreWithSize (getWidth(), getHeight());
           #endif

            setVisible (true);
        }

        void closeButtonPressed() override
        {
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        }

    private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainWindow)
    };

private:
    std::unique_ptr<MainWindow> mainWindow;
};

//==============================================================================
START_JUCE_APPLICATION (MiggyLoopsApplication)
