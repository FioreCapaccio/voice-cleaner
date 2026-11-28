#pragma once

#include <JuceHeader.h>
#include "MainComponent.h"
#include "matchmic/MatchMicEngine.h"
#include "matchmic/ChainRender.h"

//==============================================================================
/** Riquadro che accetta file trascinati (anche cartelle: ne prende i file audio) e li passa a onFiles. */
class DropBox : public juce::Component, public juce::FileDragAndDropTarget
{
public:
    std::function<void (const juce::StringArray&)> onFiles;
    std::function<juce::String()> label; // testo centrato (suggerimento o nome del file); vuoto = niente
    juce::Component* inner = nullptr;    // contenuto (es. una lista) che riempie il riquadro

    static juce::StringArray audioFilesIn (const juce::StringArray& paths)
    {
        juce::StringArray out;
        auto add = [&out] (const juce::File& f)
        {
            if (f.hasFileExtension ("wav;aif;aiff;flac;mp3;m4a;ogg;caf"))
                out.addIfNotAlreadyThere (f.getFullPathName());
        };
        for (auto& p : paths)
        {
            juce::File f (p);
            if (f.isDirectory())
                for (auto& c : f.findChildFiles (juce::File::findFiles, false))
                    add (c);
            else
                add (f);
        }
        out.sort (true);
        return out;
    }

    bool isInterestedInFileDrag (const juce::StringArray& files) override { return audioFilesIn (files).size() > 0; }
    void fileDragEnter (const juce::StringArray&, int, int) override { hover = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { hover = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override
    {
        hover = false;
        repaint();
        if (onFiles)
            onFiles (audioFilesIn (files));
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (hover ? Palette::accent.withAlpha (0.12f) : Palette::panel);
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (hover ? Palette::accent : Palette::line);
        g.drawRoundedRectangle (r, 6.0f, hover ? 2.0f : 1.0f);
        if (label)
        {
            g.setColour (Palette::muted);
            g.setFont (juce::Font (juce::FontOptions (13.0f)));
            g.drawFittedText (label(), getLocalBounds().reduced (12), juce::Justification::centred, 2);
        }
    }

    void resized() override
    {
        if (inner != nullptr)
            inner->setBounds (getLocalBounds().reduced (2));
    }

private:
    bool hover = false;
};

//==============================================================================
/** Elenco dei file da portare al suono della sorgente. */
class TargetsModel : public juce::ListBoxModel
{
public:
    juce::StringArray files;
    std::function<void()> onDelete;

    int getNumRows() override { return files.size(); }

    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, files.size()))
            return;
        if (selected)
            g.fillAll (Palette::panelHi);
        juce::File f (files[row]);
        const int split = juce::roundToInt (w * 0.45f);
        g.setFont (juce::Font (juce::FontOptions (13.0f)));
        g.setColour (Palette::text);
        g.drawText (f.getFileName(), 10, 0, split - 14, h, juce::Justification::centredLeft, true);
        g.setColour (Palette::muted);
        g.drawText (f.getParentDirectory().getFullPathName(), split, 0, w - split - 10, h, juce::Justification::centredRight, true);
    }

    void deleteKeyPressed (int) override { if (onDelete) onDelete(); }
};

//==============================================================================
/** Match Mic offline: una registrazione pulita (sorgente) e N registrazioni di altri microfoni, che vengono
    pulite dal rumore e portate allo stesso timbro e allo stesso livello della sorgente. I file si scelgono
    con i pulsanti o si trascinano nei due riquadri.
    Il lavoro lo fa il motore nativo in matchmic/ (RNNoise + filtro a fase lineare + loudness BS.1770), su un thread
    a parte: qui c'è l'interfaccia, il progresso e l'esito. Stesso codice su macOS e Windows. */
class MatchMicPanel : public juce::Component, private juce::Thread
{
public:
    /** `results`: consegna alla finestra principale i file prodotti; `save`: apre il salvataggio della finestra principale. */
    MatchMicPanel (AudioEngine& e,
                   std::function<void (const std::vector<juce::File>&, const juce::File& work, const juce::File& refFolder)> results,
                   std::function<void()> save)
        : juce::Thread ("Match Mic"), engine (e), onResults (std::move (results)), onSave (std::move (save))
    {
        setLookAndFeel (&lnf);
        for (auto* l : { &refTitle, &targetsTitle, &maxDbCaption })
        {
            l->setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
            l->setColour (juce::Label::textColourId, Palette::muted);
            addAndMakeVisible (l);
        }
        status.setFont (juce::Font (juce::FontOptions (13.0f)));
        status.setJustificationType (juce::Justification::topLeft);
        status.setMinimumHorizontalScale (1.0f);
        addAndMakeVisible (status);

        refBox.label = [this]
        {
            return ref.existsAsFile() ? ref.getFileName() + "\n" + ref.getParentDirectory().getFullPathName()
                                      : juce::String::fromUTF8 ("Trascina qui la registrazione pulita");
        };
        refBox.onFiles = [this] (const juce::StringArray& f) { if (! busy() && f.size() > 0) setReference (juce::File (f[0])); };
        addAndMakeVisible (refBox);

        model.onDelete = [this] { removeSelected(); };
        list.setModel (&model);
        list.setMultipleSelectionEnabled (true);
        list.setRowHeight (24);
        list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        list.setColour (juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
        targetsBox.inner = &list;
        targetsBox.addAndMakeVisible (list);
        targetsBox.label = [this] { return model.files.isEmpty() ? juce::String::fromUTF8 ("Trascina qui una o più registrazioni da portare al suono della sorgente") : juce::String(); };
        targetsBox.onFiles = [this] (const juce::StringArray& f) { if (! busy()) addTargets (f); };
        addAndMakeVisible (targetsBox);

        chooseRef.onClick = [this]
        {
            pick (false, [this] (const juce::Array<juce::File>& r) { if (! r.isEmpty()) setReference (r[0]); });
        };
        addFilesButton.onClick = [this]
        {
            pick (true, [this] (const juce::Array<juce::File>& r)
                  {
                      juce::StringArray s;
                      for (auto& f : r)
                          s.add (f.getFullPathName());
                      addTargets (s);
                  });
        };
        removeButton.onClick = [this] { removeSelected(); };
        clearButton.onClick = [this] { model.files.clear(); refreshList(); };
        for (auto* b : { &chooseRef, &addFilesButton, &removeButton, &clearButton, &runButton })
            addAndMakeVisible (b);

        maxDb.setRange (0.0, 15.0, 1.0);
        maxDb.setValue (6.0, juce::dontSendNotification);
        maxDb.setTextValueSuffix (" dB");
        maxDb.setTooltip ("Quanto può cambiare il timbro di ciascuna traccia. Con la stessa voce su microfoni molto "
                          "diversi alza il valore; con persone diverse tienilo basso per non snaturare le voci.");
        addAndMakeVisible (maxDb);

        useChain.setToggleState (true, juce::dontSendNotification);
        useChain.setTooltip ("Dopo il matching i file passano dalla catena di Voice Cleaner: plug-in attivi, equalizzatore, "
                             "volume d'uscita e standard di loudness. Spegni per avere i file così come escono dal matching "
                             "(mono, livello della sorgente). Il BYPASS e le spunte dei singoli plug-in valgono anche qui.");
        useChain.onClick = [this] { refreshChainInfo(); };
        chainInfo.setFont (juce::Font (juce::FontOptions (12.0f)));
        chainInfo.setColour (juce::Label::textColourId, Palette::muted);
        addAndMakeVisible (useChain);
        addAndMakeVisible (chainInfo);
        refreshChainInfo();

        runButton.setColour (juce::TextButton::buttonColourId, Palette::accent);
        runButton.setColour (juce::TextButton::textColourOffId, Palette::background);
        runButton.onClick = [this] { isThreadRunning() ? cancel() : start(); };
        saveButton.setColour (juce::TextButton::buttonColourId, Palette::accent);
        saveButton.setColour (juce::TextButton::textColourOffId, Palette::background);
        saveButton.setTooltip ("Apre il salvataggio dei file ottimizzati, che si fa dalla finestra principale.");
        saveButton.onClick = [this] { if (onSave) onSave(); };
        saveButton.setVisible (false);
        addChildComponent (saveButton); // nascosto finché non ci sono risultati

        refreshList();
        setStatus ("Scegli la sorgente pulita e i file da portare al suo suono, poi premi Ottimizza.", Palette::muted);
        setSize (620, 700);
    }

    ~MatchMicPanel() override
    {
        cancel();
        list.setModel (nullptr);
        setLookAndFeel (nullptr);
    }

    void paint (juce::Graphics& g) override { g.fillAll (Palette::background); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (20);
        refTitle.setBounds (r.removeFromTop (18));
        auto refRow = r.removeFromTop (60);
        chooseRef.setBounds (refRow.removeFromRight (110).withSizeKeepingCentre (110, 30));
        refRow.removeFromRight (8);
        refBox.setBounds (refRow);
        r.removeFromTop (14);

        targetsTitle.setBounds (r.removeFromTop (18));
        auto listArea = r.removeFromTop (230);
        targetsBox.setBounds (listArea);
        r.removeFromTop (8);
        auto row = r.removeFromTop (30);
        addFilesButton.setBounds (row.removeFromLeft (120));
        row.removeFromLeft (8);
        removeButton.setBounds (row.removeFromLeft (90));
        row.removeFromLeft (8);
        clearButton.setBounds (row.removeFromLeft (90));
        saveButton.setBounds (row.removeFromRight (210));
        r.removeFromTop (10);
        useChain.setBounds (r.removeFromTop (24));
        chainInfo.setBounds (r.removeFromTop (20).withTrimmedLeft (24));
        r.removeFromTop (10);

        maxDbCaption.setBounds (r.removeFromTop (18));
        maxDb.setBounds (r.removeFromTop (28));
        r.removeFromTop (12);
        runButton.setBounds (r.removeFromTop (36));
        r.removeFromTop (10);
        status.setBounds (r);
    }

private:
    bool busy() const { return isThreadRunning(); }

    void pick (bool multiple, std::function<void (const juce::Array<juce::File>&)> done)
    {
        chooser = std::make_unique<juce::FileChooser> (juce::String::fromUTF8 (multiple ? "Scegli le registrazioni da portare al suono della sorgente"
                                                                                         : "Scegli la registrazione pulita"),
                                                       ref.existsAsFile() ? ref.getParentDirectory()
                                                                          : juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                       "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.m4a;*.ogg;*.caf");
        const int flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                          | (multiple ? juce::FileBrowserComponent::canSelectMultipleItems : 0);
        chooser->launchAsync (flags, [done, safe = juce::Component::SafePointer<MatchMicPanel> (this)] (const juce::FileChooser& fc)
                              {
                                  if (safe != nullptr)
                                      done (fc.getResults());
                              });
    }

    void setReference (const juce::File& f)
    {
        if (! f.existsAsFile())
            return;
        ref = f;
        model.files.removeString (f.getFullPathName()); // la sorgente non è anche un file da elaborare
        refreshList();
        refBox.repaint();
    }

    void addTargets (const juce::StringArray& paths)
    {
        for (auto& p : paths)
            if (juce::File (p) != ref)
                model.files.addIfNotAlreadyThere (p);
        refreshList();
    }

    void removeSelected()
    {
        if (busy())
            return;
        auto rows = list.getSelectedRows();
        for (int i = rows.size(); --i >= 0;)
            model.files.remove (rows[i]);
        list.deselectAllRows();
        refreshList();
    }

    void refreshList()
    {
        list.updateContent();
        list.repaint();
        targetsBox.repaint();
        targetsTitle.setText (juce::String::fromUTF8 ("DA PORTARE AL SUONO DELLA SORGENTE  -  ") + juce::String (model.files.size())
                                  + " file", juce::dontSendNotification);
    }

    void setControlsEnabled (bool on)
    {
        for (auto* b : { &chooseRef, &addFilesButton, &removeButton, &clearButton, &saveButton })
            b->setEnabled (on);
        maxDb.setEnabled (on);
    }

    void start()
    {
        if (! ref.existsAsFile())
            return setStatus ("Scegli prima la registrazione pulita (sorgente).", Palette::warn);
        if (model.files.isEmpty())
            return setStatus ("Aggiungi almeno un file da portare al suono della sorgente.", Palette::warn);

        // i dati si copiano qui, sul thread dell'interfaccia: run() non tocca né la lista né lo slider
        runRef = ref;
        runTargets.clear();
        for (auto& p : model.files)
            runTargets.emplace_back (p);
        runOut = juce::File::getSpecialLocation (juce::File::tempDirectory)
                     .getChildFile ("Voice Cleaner Match Mic " + juce::String::toHexString (juce::Time::currentTimeMillis()));
        runMaxDb = (float) maxDb.getValue();
        chain.reset();

        saveButton.setVisible (false);
        setControlsEnabled (false);

        if (! useChain.getToggleState())
            return beginRun();

        // le copie dei plug-in si caricano sul thread dell'interfaccia; l'elaborazione parte quando sono pronte
        runButton.setEnabled (false);
        setStatus ("Carico la catena di Voice Cleaner...", Palette::muted);
        ChainRender::create (engine, [safe = juce::Component::SafePointer<MatchMicPanel> (this)] (std::unique_ptr<ChainRender> loaded, const juce::String& error)
        {
            if (safe == nullptr)
                return; // pannello chiuso nel frattempo: `loaded` si distrugge qui, sul thread dell'interfaccia
            safe->runButton.setEnabled (true);
            if (error.isNotEmpty())
            {
                safe->setControlsEnabled (true);
                return safe->setStatus ("Catena non caricata: " + error + ".\nSpegni \"Passa dalla catena\" per elaborare senza.", Palette::danger);
            }
            safe->chain = std::move (loaded);
            safe->beginRun();
        });
    }

    void beginRun()
    {
        chainNote = chain != nullptr ? (chain->changesSound() ? "Passati dalla catena: " + chain->describe() + "."
                                                              : juce::String::fromUTF8 ("La catena non ha effetti attivi: file lasciati come escono dal matching."))
                                     : juce::String();
        runButton.setButtonText ("Annulla");
        setStatus ("Avvio...", Palette::muted);
        startThread();
    }

    // run() controlla threadShouldExit() fra una fase e l'altra: l'annullamento arriva alla fine della fase in corso
    void cancel() { stopThread (60000); }

    void run() override
    {
        MatchMic::PostProcess throughChain;
        if (chain != nullptr && chain->changesSound())
            throughChain = [this] (const std::vector<float>& mono) { return chain->render (mono, [this] { return threadShouldExit(); }); };

        auto report = MatchMic::run (runRef, runTargets, runOut, runMaxDb,
                                     [this] (const juce::String& s) { post (s); },
                                     [this] { return threadShouldExit(); }, throughChain);
        finish (std::move (report));
    }

    void post (const juce::String& text)
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MatchMicPanel> (this), text]
        {
            if (safe != nullptr)
                safe->setStatus (text, Palette::muted);
        });
    }

    void finish (MatchMic::Report report)
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MatchMicPanel> (this), report = std::move (report)]
        {
            if (safe == nullptr)
                return;
            safe->runButton.setButtonText ("Ottimizza");
            safe->setControlsEnabled (true);
            safe->chain.reset();

            int done = 0;
            juce::StringArray skipped;
            for (auto& item : report.items)
            {
                if (item.error.isEmpty())
                    ++done;
                else
                    skipped.add (item.input.getFileName() + ": " + item.error);
            }
            std::vector<juce::File> outputs;
            for (auto& item : report.items)
                if (item.error.isEmpty())
                    outputs.push_back (item.output);
            safe->saveButton.setVisible (done > 0);
            if (done > 0 && safe->onResults)
                safe->onResults (outputs, safe->runOut, safe->runRef.getParentDirectory());

            juce::String message;
            if (report.fatal.isNotEmpty())
                message = report.fatal;
            else if (report.cancelled)
                message = juce::String::fromUTF8 ("Annullato.") + (done > 0 ? " " + juce::String (done) + " file già pronti." : juce::String());
            else
                message = juce::String (done) + (done == 1 ? " file pronto" : " file pronti") + ". Sono nella finestra principale: scegli il file per ascoltarlo e salva con \"Salva file ottimizzati...\".";
            if (done > 0 && safe->chainNote.isNotEmpty())
                message += "\n" + safe->chainNote;
            if (skipped.size() > 0)
                message += "\nSaltati:\n" + skipped.joinIntoString ("\n");

            safe->setStatus (message, report.fatal.isNotEmpty() || done == 0 ? Palette::danger
                                      : (skipped.size() > 0 ? Palette::warn : Palette::accent));
        });
    }

    void refreshChainInfo()
    {
        juce::StringArray active;
        for (int i = 0; i < engine.getNumSlots(); ++i)
            if (auto* slot = engine.getSlot (i))
                if (slot->enabled.load())
                    active.add (slot->description.name);

        juce::String text;
        if (! useChain.getToggleState())
            text = "Spenta: i file escono come dal matching (mono).";
        else if (engine.bypass.load())
            text = "BYPASS acceso: plug-in ed equalizzatore saltati, restano volume d'uscita e loudness.";
        else
            text = active.isEmpty() ? juce::String::fromUTF8 ("Nessun plug-in attivo nella catena.")
                                    : "Plug-in attivi: " + active.joinIntoString (", ");
        chainInfo.setText (text, juce::dontSendNotification);
    }

    void setStatus (const juce::String& text, juce::Colour colour)
    {
        status.setText (text, juce::dontSendNotification);
        status.setColour (juce::Label::textColourId, colour);
    }

    VoiceLookAndFeel lnf;
    juce::Label refTitle { {}, juce::String::fromUTF8 ("SORGENTE PULITA  -  il suono da imitare (non viene modificata)") },
                targetsTitle, maxDbCaption { {}, "CORREZIONE TIMBRICA MASSIMA" }, status;
    AudioEngine& engine;
    std::function<void (const std::vector<juce::File>&, const juce::File&, const juce::File&)> onResults;
    std::function<void()> onSave;
    juce::ToggleButton useChain { juce::String::fromUTF8 ("Passa dalla catena di Voice Cleaner (plug-in, equalizzatore, loudness)") };
    juce::Label chainInfo;
    std::unique_ptr<ChainRender> chain;
    juce::String chainNote;
    DropBox refBox, targetsBox;
    TargetsModel model;
    juce::ListBox list;
    juce::TextButton chooseRef { "Scegli..." }, addFilesButton { "Aggiungi..." }, removeButton { "Rimuovi" }, clearButton { "Svuota" },
                     runButton { "Ottimizza" }, saveButton { "Salva file ottimizzati..." };
    juce::Slider maxDb { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };

    juce::File ref;
    juce::File runRef, runOut;
    std::vector<juce::File> runTargets;
    float runMaxDb = 6.0f;
    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MatchMicPanel)
};
