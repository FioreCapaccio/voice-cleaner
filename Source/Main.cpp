#include <JuceHeader.h>
#include "MainComponent.h"

/** Il rack è più alto di molti schermi: la finestra lo mostra dentro un'area che scorre in verticale. */
class ScrollingMain : public juce::Viewport
{
public:
    ScrollingMain()
    {
        setViewedComponent (main = new MainComponent(), true);
        setScrollBarsShown (true, false);
        setScrollBarThickness (10);
        setSize (main->getWidth(), main->getHeight());
    }

    void resized() override
    {
        juce::Viewport::resized();
        main->setSize (getMaximumVisibleWidth(), juce::jmax (main->naturalHeight(), getMaximumVisibleHeight()));
    }

private:
    MainComponent* main = nullptr;
};

class VoiceCleanerApplication : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return "Voice Cleaner"; }
    const juce::String getApplicationVersion() override { return ProjectInfo::versionString; } // da CMakeLists.txt
    bool moreThanOneInstanceAllowed() override          { return false; }

    void initialise (const juce::String&) override      { mainWindow = std::make_unique<MainWindow> (getApplicationName()); }
    void shutdown() override                            { mainWindow.reset(); }
    void systemRequestedQuit() override                 { quit(); }

    class MainWindow : public juce::DocumentWindow
    {
    public:
        explicit MainWindow (const juce::String& name)
            : DocumentWindow (name, Palette::background, DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new ScrollingMain(), true);
            if (auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
                setSize (getWidth(), juce::jmin (getHeight(), display->userArea.getHeight() - 40));
            setResizable (true, false);
            setResizeLimits (760, 300, 1400, MainComponent::fullHeight + 40);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
        }

        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    };

private:
    std::unique_ptr<MainWindow> mainWindow;
};

START_JUCE_APPLICATION (VoiceCleanerApplication)
