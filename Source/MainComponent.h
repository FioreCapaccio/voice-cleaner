#pragma once

#include <JuceHeader.h>
#include "AudioEngine.h"
#include "RecordingPlayer.h"
#include "VirtualCable.h"
#include "Presets.h"

//==============================================================================
namespace Palette
{
    const juce::Colour background { 0xff121418 };
    const juce::Colour panel      { 0xff1b1e24 };
    const juce::Colour panelHi    { 0xff262a32 };
    const juce::Colour line       { 0xff30343d };
    const juce::Colour text       { 0xffe9ebef };
    const juce::Colour muted      { 0xff8b929e };
    const juce::Colour accent     { 0xff3ddc97 };
    const juce::Colour warn       { 0xffffb84d };
    const juce::Colour danger     { 0xffff5d5d };
}

/** Manopola con scala graduata: tacche minori ogni minorStep, tacche numerate ogni majorStep. */
class KnobSlider : public juce::Slider
{
public:
    double majorStep = 12.0, minorStep = 3.0;
    bool signedLabels = true; // false: valori assoluti (es. 0..100 dB), senza il "+"
};

class VoiceLookAndFeel : public juce::LookAndFeel_V4
{
public:
    VoiceLookAndFeel();
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool, bool) override;
    void drawComboBox (juce::Graphics&, int, int, bool, int, int, int, int, juce::ComboBox&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int w, int h, float pos, float min, float max,
                           juce::Slider::SliderStyle, juce::Slider&) override;
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos,
                           float startAngle, float endAngle, juce::Slider&) override;
};

//==============================================================================
class LevelMeter : public juce::Component
{
public:
    void setLevel (float linear);
    void paint (juce::Graphics&) override;

private:
    float shown = 0.0f, hold = 0.0f;
    int holdCounter = 0;
    bool clipped = false;
};

//==============================================================================
/** Forma d'onda a picchi min/max: cresce da sinistra mentre si registra, poi si comprime fino a
    riempire la larghezza. Rosso dove il picco tocca il fondo scala. */
class WaveformView : public juce::Component
{
public:
    void setSource (const PeakSource* s);
    void setFit (bool shouldFit) { fit = shouldFit; repaint(); }
    double getDurationSeconds() const;
    float getPeakDb();
    void setPlayhead (double seconds);   // < 0 nasconde la linea di ascolto
    std::function<void (double)> onSeek; // click o trascinamento sulla forma d'onda: secondi
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent& e) override { seekFrom (e); }
    void mouseDrag (const juce::MouseEvent& e) override { seekFrom (e); }

private:
    struct Geometry { juce::Rectangle<float> area; int columns; float perPixel; };
    Geometry geometry() const;
    void seekFrom (const juce::MouseEvent&);
    void scan();

    const PeakSource* source = nullptr;
    bool fit = false;
    int scanned = 0;
    float peakAbs = 0.0f;
    double playhead = -1.0;
};

//==============================================================================
/** Grafico dell'equalizzatore: zone colorate delle tre bande (quanto alzano o abbassano), curva totale, voce che entra
    a barre grigie e voce che esce come linea verde. 20 Hz - 20 kHz. */
class EqGraph : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit EqGraph (AudioEngine& e) : engine (e) {}
    void update(); // dal timer dell'interfaccia: nuovo spettro
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override { hover = -1; repaint(); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

    std::function<void()> onEdit, onEditEnd; // mentre si trascina un punto / a punto lasciato
    static juce::Colour bandColour (int band);

private:
    int bandAt (juce::Point<float>) const;
    juce::Point<float> nodePosition (int band) const;
    float xOf (double hz) const;
    double hzAt (float x) const;
    float yOf (double db) const;
    double dbAt (float y) const;
    int hover = -1, drag = -1;
    static constexpr int order = 11, size = 1 << order;
    AudioEngine& engine;
    juce::dsp::FFT fft { order };
    std::vector<float> fftData = std::vector<float> (2 * size, 0.0f), power = std::vector<float> (size / 2 + 1, 0.0f);
    bool signal = false;
};

//==============================================================================
class PluginWindow : public juce::DocumentWindow
{
public:
    PluginWindow (juce::AudioPluginInstance& p, std::function<void (PluginWindow*)> onClose);
    void closeButtonPressed() override { closeCallback (this); }
    juce::AudioPluginInstance* getPlugin() const { return plugin; }

private:
    juce::AudioPluginInstance* plugin;
    std::function<void (PluginWindow*)> closeCallback;
};

//==============================================================================
/** Finestra di ricerca tra i VST3 installati. */
class PluginPicker : public juce::Component, private juce::ListBoxModel
{
public:
    PluginPicker (juce::Array<juce::File> files, std::function<void (juce::File)> onPick);
    void resized() override;
    void paint (juce::Graphics&) override;

    static juce::Array<juce::File> findInstalledVST3();

private:
    int getNumRows() override { return (int) shown.size(); }
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override { choose (row); }
    void returnKeyPressed (int row) override { choose (row); }

    void applyFilter();
    void choose (int row);
    void closeDialog();

    juce::Array<juce::File> all, shown;
    std::function<void (juce::File)> pick;
    juce::TextEditor search;
    juce::ListBox list { {}, this };
    juce::TextButton addButton { "Aggiungi" }, cancelButton { "Annulla" };
};


//==============================================================================
/** Etichetta su cui si può cliccare (usata dalla riga di stato: "In ascolto su ..." apre la scelta del dispositivo). */
class ClickableLabel : public juce::Label
{
public:
    std::function<void()> onClick;
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasClicked() && onClick)
            onClick();
    }
};

//==============================================================================
class MainComponent : public juce::Component, private juce::Timer
{
public:
    static constexpr int fullHeight = 1928; // rack con tutte le sezioni aperte; la finestra scorre se lo schermo è più basso

    /** Sezioni del rack che si possono ridurre a una barra (pulsante in alto a destra). */
    enum Section { secDevices, secLevels, secEq, secRevive, secDynamics, secOptimized, secChain, numSections };

    /** Altezza del rack con le sezioni nello stato attuale (aperte o ridotte). */
    int naturalHeight() const;

    MainComponent();
    ~MainComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // usato dalle righe della catena
    AudioEngine& getEngine() { return engine; }
    void openEditor (int slotIndex);
    void removeSlot (int slotIndex);

    /** Da Match Mic: i file ottimizzati (nella cartella temporanea `work`), da ascoltare e salvare da questa finestra.
        `refFolder` è la cartella della sorgente: se non li salvi, finiscono lì in "Match Mic" invece di andare persi. */
    void setOptimizedResults (const std::vector<juce::File>& files, const juce::File& work, const juce::File& refFolder);
    void saveOptimized();

private:
    class SlotRow;

    struct Readout
    {
        juce::Label caption, value;
    };

    void timerCallback() override;
    void refreshDevices();
    void refreshChain();
    void applyDevices();
    void updateStandardUi();
    void updateDiagnostics();
    void updateLoudnessReadouts();
    void updateFolderLabel();
    void setStatus (const juce::String& text, juce::Colour colour = Palette::muted);

    void showPicker();
    void loadPluginFile (const juce::File& file);
    void toggleRecording();
    void toggleSection (int section);
    bool sectionOn (int section) const;
    bool sectionCanToggle (int section) const;
    void setSectionOn (int section, bool on);
    void updatePowerButtons();
    void chooseRecordingFolder();
    void showPresetMenu();
    void saveSession();
    void restoreFrom (const juce::File& file);
    void loadSettings();
    void saveSettings() const;
    static juce::File sessionFile();
    static juce::File settingsFile();
    static juce::File presetFolder();
    static juce::File defaultRecordingFolder();
    void closeAllEditors();
    void openWaveFile();
    void updateWaveInfo();
    void setWaveFile (const juce::File& file);
    void playPressed();
    void updateTransport();
    juce::String chooseListenDevice (juce::String& problem) const;
    void layoutChain();
    void loadWave (const juce::File& file);
    void showOptimized (int index);
    void updateOptimizedUi();
    void keepOptimizedUnsaved();
    void applyFactoryPreset (int index);
    void syncDynamicsUi();
    void showListenMenu();
    void updateListenButton();
    static juce::File uniqueIn (const juce::File& folder, const juce::String& fileName);

    VoiceLookAndFeel lookAndFeel;
    AudioEngine engine;

    juce::Label titleLabel { {}, "Voice Cleaner" }, versionLabel, latencyLabel, diagLabel;
    ClickableLabel statusLabel;
    juce::Label inHeader { {}, "INGRESSO  -  il tuo microfono" },
                outHeader { {}, "USCITA  -  verso " VC_CABLE },
                monHeader { {}, "MONITOR  -  cuffie" },
                chainHeader { {}, "CATENA PLUG-IN  -  in ordine, dall'alto in basso" },
                meterHeader { {}, "LIVELLI DI PICCO" },
                loudHeader { {}, "LOUDNESS  -  standard di riferimento" };
    juce::Label inMeterLabel { {}, "IN" }, outMeterLabel { {}, "OUT" }, meterHint, timeLabel;
    juce::ComboBox inCombo, inChanCombo, outCombo, srCombo, bufCombo, monCombo, stdCombo;

    KnobSlider inGain, outGain, monGain;
    juce::Label inTitle, inBody, outTitle, outBody, monTitle, monBody;

    LevelMeter inMeter, outMeter;
    Readout momRead, shortRead, intRead, peakRead, gainRead;
    juce::Label stdInfo;
    juce::TextButton autoButton { "Auto-level" }, resetLoudButton { "Azzera misura" };

    juce::TextButton addButton { "+ Aggiungi plug-in" }, bypassButton { "BYPASS" }, recButton { "REC" },
                     presetButton { "Preset" }, matchMicButton { "Match Mic" }, quitButton { "Esci" }, changeFolderButton { "Cambia cartella..." },
                     revealFolderButton { "Mostra" };
    juce::Label recFolderLabel;

    // Equalizzatore a tre bande (dopo la catena plug-in): una manopola graduata per banda
    juce::TextButton eqButton { "EQUALIZZATORE" };
    juce::Label eqHint, eqBandLabels[Equalizer::numBands];
    juce::ComboBox eqVoiceCombo; // preset voce maschile / femminile
    void updateEqLabels();

    // Forma d'onda della registrazione (in corso, appena fatta, o di un file aperto)
    WaveformView waveView;
    EqGraph eqGraph { engine };
    juce::Label waveTitle { {}, "FORMA D'ONDA  -  registrazione" }, waveInfo;
    juce::TextButton waveFitButton { "Ingrandisci" }, waveOpenButton { "Apri file..." };
    FilePeaks filePeaks;
    juce::String waveName;

    // Ascolto della registrazione mostrata
    RecordingPlayer player;
    juce::File waveFile;
    juce::TextButton playButton { "Play" }, stopButton { "Stop" }, backButton { "-5 s" }, fwdButton { "+5 s" }, loopButton { "Ripeti" };
    juce::Slider playVolume;
    juce::Label playTime;
    class WaveLoader;
    std::unique_ptr<WaveLoader> waveLoader;

    // File ottimizzati con Match Mic: scelta, ascolto (nella forma d'onda qui sopra) e salvataggio
    juce::Label optHeader { {}, juce::String::fromUTF8 ("FILE OTTIMIZZATI  -  risultato di Match Mic") }, optInfo;
    juce::ComboBox optCombo;
    juce::TextButton optSaveButton { "Salva file ottimizzati..." };
    std::vector<juce::File> optFiles;
    juce::File optWork, optRefFolder, optSavedFolder;
    bool optSaved = false;

    // Audio Cleaner: il motore di pulizia installato sul computer (plug-in VST3), acceso/spento e impostazioni nostre
    juce::Label reviveHeader { {}, juce::String::fromUTF8 ("AUDIO CLEANER  -  rumore e riverbero, per primo sul microfono") }, reviveInfo;
    juce::TextButton reviveButton, reviveSettingsButton { "Impostazioni" };
    void openCleanerSettings();
    juce::File reviveFile; // il plug-in trovato sul disco (vuoto se non installato)
    bool reviveLoading = false;
    bool cleanerDefaultsSet = false; // taglio massimo già impostato una volta (settings.xml)
    int reviveSlot() const;
    void setReviveOn (bool on);
    void updateReviveUi();

    // Preset di base e compressore
    juce::Label dynHeader { {}, juce::String::fromUTF8 ("PRESET DI BASE  -  equalizzatore, compressore e loudness") }, presetInfo,
                compThrCap, compRatioCap, compMakeupCap;
    juce::ComboBox presetCombo;
    juce::TextButton compButton { "COMPRESSORE" };
    KnobSlider compThr, compRatioKnob, compMakeup;

    // Dispositivo su cui si ascoltano le registrazioni e i file ottimizzati (vuoto = automatico)
    juce::TextButton listenButton;
    juce::String listenDevice;

    juce::Rectangle<int> restoreArea, devicesArea, metersArea, loudArea, reviveArea, dynArea, optArea, chainArea;

    juce::Viewport viewport;
    juce::Component chainContent;
    juce::OwnedArray<SlotRow> rows;
    juce::OwnedArray<PluginWindow> windows;

    juce::TooltipWindow tooltipWindow { this, 500 };

    // Sezioni riducibili: stato, riquadro sullo schermo e pulsante in alto a destra
    bool collapsed[numSections] {};
    int shownOn = -1; // sezioni accese all'ultimo disegno (bit per sezione)
    juce::Rectangle<int> sectionBox[numSections];
    juce::OwnedArray<juce::TextButton> collapseButtons;
    juce::OwnedArray<juce::TextButton> powerButtons; // ON/OFF sulla barra di una sezione ridotta

    std::unique_ptr<juce::FileChooser> chooser;
    juce::File recFolder, currentRecording;
    juce::uint32 recordStart = 0;
    int ticks = 0;
    int lastXruns = -1;
    juce::uint32 lastXrunTime = 0;
    bool restoring = false;

    JUCE_DECLARE_WEAK_REFERENCEABLE (MainComponent)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
