#include "MainComponent.h"
#include "VirtualCable.h"
#include "Presets.h"
#include "MatchMicPanel.h"

static File findReviveFile();

// Valori iniziali di Audio Cleaner: taglio massimo di rumore e riverbero (algoritmo più forte, quantità al 100%).
static void applyCleanerDefaults (AudioPluginInstance& p)
{
    for (auto* q : p.getParameters())
    {
        const auto n = q->getName (64);
        if (n == "Algorithm")
            q->setValueNotifyingHost (0.0f);
        else if (n == "Mix")
            q->setValueNotifyingHost (1.0f);
    }
}

using namespace juce;

namespace
{
    File dataFolder()
    {
        return File::getSpecialLocation (File::userApplicationDataDirectory)
                   .getChildFile ("Application Support/VoiceCleaner");
    }

    Font ui (float size, int style = Font::plain) { return Font (FontOptions (size, style)); }

    void styleHeader (Label& l)
    {
        l.setFont (ui (11.0f, Font::bold));
        l.setColour (Label::textColourId, Palette::muted);
    }
}

//==============================================================================
VoiceLookAndFeel::VoiceLookAndFeel()
{
    setColour (ResizableWindow::backgroundColourId, Palette::background);
    setColour (DocumentWindow::backgroundColourId, Palette::background);
    setColour (Label::textColourId, Palette::text);

    setColour (ComboBox::backgroundColourId, Palette::panelHi);
    setColour (ComboBox::textColourId, Palette::text);
    setColour (ComboBox::outlineColourId, Palette::line);
    setColour (ComboBox::arrowColourId, Palette::muted);

    setColour (PopupMenu::backgroundColourId, Palette::panel);
    setColour (PopupMenu::textColourId, Palette::text);
    setColour (PopupMenu::highlightedBackgroundColourId, Palette::accent.withAlpha (0.25f));
    setColour (PopupMenu::highlightedTextColourId, Palette::text);

    setColour (TextButton::buttonColourId, Palette::panelHi);
    setColour (TextButton::buttonOnColourId, Palette::accent);
    setColour (TextButton::textColourOffId, Palette::text);
    setColour (TextButton::textColourOnId, Palette::background);

    setColour (ToggleButton::textColourId, Palette::text);
    setColour (ToggleButton::tickColourId, Palette::accent);
    setColour (ToggleButton::tickDisabledColourId, Palette::muted);

    setColour (Slider::textBoxTextColourId, Palette::text);
    setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
    setColour (Slider::textBoxBackgroundColourId, Colours::transparentBlack);

    setColour (TextEditor::backgroundColourId, Palette::panelHi);
    setColour (TextEditor::textColourId, Palette::text);
    setColour (TextEditor::outlineColourId, Palette::line);
    setColour (TextEditor::focusedOutlineColourId, Palette::accent);

    setColour (ListBox::backgroundColourId, Palette::panel);
    setColour (ScrollBar::thumbColourId, Palette::line);
}

void VoiceLookAndFeel::drawButtonBackground (Graphics& g, Button& b, const Colour& bg, bool over, bool down)
{
    auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    auto c = b.isEnabled() ? bg : Palette::panelHi;
    if (down)      c = c.brighter (0.15f);
    else if (over) c = c.brighter (0.08f);
    g.setColour (c);
    g.fillRoundedRectangle (r, 7.0f);
    g.setColour (Palette::line);
    g.drawRoundedRectangle (r, 7.0f, 1.0f);
}

void VoiceLookAndFeel::drawComboBox (Graphics& g, int w, int h, bool, int, int, int, int, ComboBox& box)
{
    auto r = Rectangle<float> (0, 0, (float) w, (float) h).reduced (0.5f);
    g.setColour (box.findColour (ComboBox::backgroundColourId));
    g.fillRoundedRectangle (r, 7.0f);
    g.setColour (box.hasKeyboardFocus (true) ? Palette::accent : box.findColour (ComboBox::outlineColourId));
    g.drawRoundedRectangle (r, 7.0f, 1.0f);

    Path arrow;
    const float cx = (float) w - 16.0f, cy = (float) h * 0.5f;
    arrow.startNewSubPath (cx - 4.0f, cy - 2.0f);
    arrow.lineTo (cx, cy + 2.0f);
    arrow.lineTo (cx + 4.0f, cy - 2.0f);
    g.setColour (box.findColour (ComboBox::arrowColourId));
    g.strokePath (arrow, PathStrokeType (1.6f));
}

void VoiceLookAndFeel::drawLinearSlider (Graphics& g, int x, int y, int w, int h, float pos, float, float,
                                         Slider::SliderStyle, Slider&)
{
    const float cy = (float) y + (float) h * 0.5f;
    Rectangle<float> track ((float) x, cy - 2.0f, (float) w, 4.0f);
    g.setColour (Palette::line);
    g.fillRoundedRectangle (track, 2.0f);
    g.setColour (Palette::accent);
    g.fillRoundedRectangle (track.withRight (pos), 2.0f);
    g.setColour (Palette::text);
    g.fillEllipse (Rectangle<float> (13.0f, 13.0f).withCentre ({ pos, cy }));
}

void VoiceLookAndFeel::drawRotarySlider (Graphics& g, int x, int y, int w, int h, float pos,
                                         float startA, float endA, Slider& s)
{
    const Point<float> centre ((float) x + (float) w * 0.5f, (float) y + (float) h * 0.5f);
    // le manopole graduate (KnobSlider) lasciano spazio ai numeri della scala; le altre sono compatte
    const float R = (float) jmin (w, h) * 0.5f - (dynamic_cast<KnobSlider*> (&s) != nullptr ? 28.0f : 6.0f);
    const float angle = startA + pos * (endA - startA);

    if (auto* k = dynamic_cast<KnobSlider*> (&s))
    {
        const double mn = s.getMinimum(), mx = s.getMaximum();
        const int steps = jmax (1, (int) std::round ((mx - mn) / k->minorStep));
        const int perMajor = jmax (1, (int) std::round (k->majorStep / k->minorStep));

        for (int i = 0; i <= steps; ++i)
        {
            const double v = mn + (double) i * k->minorStep;
            const bool major = (i % perMajor) == 0;
            const float a = startA + (float) i / (float) steps * (endA - startA);
            const Point<float> dir (std::sin (a), -std::cos (a));

            g.setColour (major ? Palette::text : Palette::muted);
            g.drawLine (Line<float> (centre + dir * (R + 5.0f), centre + dir * (R + (major ? 12.0f : 8.0f))), major ? 1.6f : 1.0f);

            if (major)
            {
                const int iv = (int) std::round (v);
                const String label = (iv > 0 && k->signedLabels) ? "+" + String (iv) : String (iv);
                g.setColour (Palette::muted);
                g.setFont (ui (10.0f));
                g.drawText (label, Rectangle<float> (30.0f, 12.0f).withCentre (centre + dir * (R + 21.0f)).toNearestInt(),
                            Justification::centred);
            }
        }
    }

    g.setColour (Palette::panelHi);
    g.fillEllipse (centre.x - R, centre.y - R, R * 2.0f, R * 2.0f);
    g.setColour (Palette::line);
    g.drawEllipse (centre.x - R, centre.y - R, R * 2.0f, R * 2.0f, 1.2f);

    const float arcR = R - 5.0f;
    Path track;
    track.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, startA, endA, true);
    g.setColour (Palette::line);
    g.strokePath (track, PathStrokeType (3.0f, PathStrokeType::curved, PathStrokeType::rounded));

    Path value;
    value.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, startA, angle, true);
    g.setColour (Palette::accent);
    g.strokePath (value, PathStrokeType (3.0f, PathStrokeType::curved, PathStrokeType::rounded));

    Path pointer;
    pointer.addRoundedRectangle (-1.5f, -(R - 10.0f), 3.0f, 11.0f, 1.5f);
    pointer.applyTransform (AffineTransform::rotation (angle).translated (centre.x, centre.y));
    g.setColour (Palette::text);
    g.fillPath (pointer);
}

//==============================================================================
void WaveformView::setSource (const PeakSource* s)
{
    source = s;
    scanned = 0;
    peakAbs = 0.0f;
    repaint();
}

void WaveformView::scan()
{
    if (source == nullptr)
        return;
    const int n = source->size();
    if (n < scanned) // la registrazione e' ripartita da zero
    {
        scanned = 0;
        peakAbs = 0.0f;
    }
    for (int i = scanned; i < n; ++i)
    {
        float mn, mx;
        source->get (i, mn, mx);
        peakAbs = jmax (peakAbs, std::abs (mn), std::abs (mx));
    }
    scanned = n;
}

double WaveformView::getDurationSeconds() const
{
    return source != nullptr ? source->size() * source->bucketSeconds() : 0.0;
}

float WaveformView::getPeakDb()
{
    scan();
    return Decibels::gainToDecibels (peakAbs, -120.0f);
}

WaveformView::Geometry WaveformView::geometry() const
{
    auto area = getLocalBounds().toFloat().reduced (6.0f, 4.0f);
    area.removeFromBottom (14.0f);
    const int n = source != nullptr ? source->size() : 0;
    const int w = jmax (1, (int) area.getWidth());
    return { area, jmin (w, n), jmax (1.0f, (float) n / (float) w) }; // 1 pixel = 10 ms finche' c'e' spazio, poi si comprime
}

void WaveformView::setPlayhead (double seconds)
{
    if (std::abs (seconds - playhead) > 1.0e-4)
    {
        playhead = seconds;
        repaint();
    }
}

void WaveformView::seekFrom (const MouseEvent& e)
{
    if (! onSeek || source == nullptr || source->size() <= 0)
        return;
    const auto g = geometry();
    const float x = jlimit (0.0f, (float) g.columns, e.position.x - g.area.getX());
    onSeek ((double) x * (double) g.perPixel * source->bucketSeconds());
}

void WaveformView::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (Palette::background);
    g.fillRoundedRectangle (r, 6.0f);
    g.setColour (Palette::line);
    g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);

    const int n = source != nullptr ? source->size() : 0;
    if (n <= 0)
    {
        g.setColour (Palette::muted);
        g.setFont (ui (13.0f));
        g.drawFittedText (String::fromUTF8 ("Premi REC per vedere la forma d'onda mentre registri,\noppure apri una registrazione già fatta."),
                          getLocalBounds().reduced (12), Justification::centred, 3);
        return;
    }

    scan();

    const auto geo = geometry();
    const auto area = geo.area;
    const float midY = area.getCentreY(), half = area.getHeight() * 0.5f;
    const float scale = (fit && peakAbs > 0.001f) ? 1.0f / peakAbs : 1.0f;

    g.setColour (Palette::line);
    g.drawHorizontalLine ((int) midY, area.getX(), area.getRight());

    for (int x = 0; x < geo.columns; ++x)
    {
        const int i0 = jmin (n - 1, (int) ((float) x * geo.perPixel));
        const int i1 = jmin (n, jmax (i0 + 1, (int) ((float) (x + 1) * geo.perPixel)));
        const int step = jmax (1, (i1 - i0) / 48);

        float mn = 1.0e9f, mx = -1.0e9f;
        for (int i = i0; i < i1; i += step)
        {
            float a, b;
            source->get (i, a, b);
            mn = jmin (mn, a);
            mx = jmax (mx, b);
        }

        const float top = midY - jlimit (-1.0f, 1.0f, mx * scale) * half;
        float bottom = midY - jlimit (-1.0f, 1.0f, mn * scale) * half;
        if (bottom - top < 1.0f)
            bottom = top + 1.0f;

        g.setColour (jmax (std::abs (mx), std::abs (mn)) >= 0.98f ? Palette::danger : Palette::accent);
        g.fillRect (area.getX() + (float) x, top, 1.0f, bottom - top);
    }

    if (playhead >= 0.0 && source->bucketSeconds() > 0.0)
    {
        const float px = jlimit (0.0f, (float) geo.columns, (float) (playhead / source->bucketSeconds()) / geo.perPixel);
        g.setColour (Palette::text);
        g.fillRect (area.getX() + px - 0.75f, area.getY(), 1.5f, area.getHeight());
    }

    auto fmt = [] (double s) { const int t = (int) s; return String::formatted ("%d:%02d", t / 60, t % 60); };
    auto labels = Rectangle<float> (area.getX(), area.getBottom(), area.getWidth(), 14.0f);
    g.setColour (Palette::muted);
    g.setFont (ui (11.0f));
    g.drawText ("0:00", labels.removeFromLeft (60.0f).toNearestInt(), Justification::centredLeft);
    g.drawText (fmt (getDurationSeconds()),
                Rectangle<float> (60.0f, 14.0f).withRightX (area.getX() + (float) geo.columns).withY (area.getBottom()).toNearestInt(),
                Justification::centredRight);
}

//==============================================================================
/** Legge un file audio in un thread a parte e ne ricava i picchi a passi di 10 ms. */
class MainComponent::WaveLoader : public Thread
{
public:
    WaveLoader (File f, std::function<void (std::shared_ptr<FilePeaks>, String)> callback)
        : Thread ("Voice Cleaner forma d'onda"), file (std::move (f)), done (std::move (callback))
    {
        startThread();
    }

    ~WaveLoader() override { stopThread (10000); }

    void run() override
    {
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader (formats.createReaderFor (file));

        auto result = std::make_shared<FilePeaks>();
        String error;

        if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
        {
            error = "Formato non supportato o file vuoto.";
        }
        else
        {
            const int bucket = jmax (1, roundToInt (reader->sampleRate * 0.01));
            result->seconds = (double) bucket / reader->sampleRate;
            const int channels = jmin (2, (int) reader->numChannels);
            AudioBuffer<float> buffer (jmax (1, channels), bucket * 100);
            result->data.reserve ((size_t) (reader->lengthInSamples / bucket + 1) * 2);

            for (int64 pos = 0; pos < reader->lengthInSamples && ! threadShouldExit();)
            {
                const int toRead = (int) jmin<int64> (buffer.getNumSamples(), reader->lengthInSamples - pos);
                buffer.clear();
                reader->read (&buffer, 0, toRead, pos, true, channels > 1);

                for (int s = 0; s < toRead; s += bucket)
                {
                    const int len = jmin (bucket, toRead - s);
                    float mn = 1.0e9f, mx = -1.0e9f;
                    for (int c = 0; c < channels; ++c)
                    {
                        const auto range = FloatVectorOperations::findMinAndMax (buffer.getReadPointer (c, s), len);
                        mn = jmin (mn, range.getStart());
                        mx = jmax (mx, range.getEnd());
                    }
                    result->data.push_back (mn);
                    result->data.push_back (mx);
                }
                pos += toRead;
            }
        }

        if (threadShouldExit())
            return;

        MessageManager::callAsync ([cb = done, result, error] { cb (result, error); });
    }

private:
    File file;
    std::function<void (std::shared_ptr<FilePeaks>, String)> done;
};

void MainComponent::openWaveFile()
{
    if (engine.isRecording())
    {
        setStatus ("Ferma la registrazione prima di aprire un file.", Palette::warn);
        return;
    }

    chooser = std::make_unique<FileChooser> (String::fromUTF8 ("Apri una registrazione"), recFolder, "*.wav;*.aif;*.aiff;*.flac;*.mp3");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
        [safe = WeakReference<MainComponent> (this)] (const FileChooser& fc)
        {
            auto* self = safe.get();
            const auto file = fc.getResult();
            if (self == nullptr || file == File())
                return;

            self->loadWave (file);
        });
}

void MainComponent::loadWave (const File& file)
{
    if (engine.isRecording())
    {
        setStatus ("Ferma la registrazione prima di aprire un file.", Palette::warn);
        return;
    }

    setStatus ("Lettura di " + file.getFileName() + "...");
    waveLoader.reset();
    waveLoader = std::make_unique<WaveLoader> (file,
        [safe = WeakReference<MainComponent> (this), file] (std::shared_ptr<FilePeaks> peaks, String error)
        {
            auto* s = safe.get();
            if (s == nullptr)
                return;
            if (error.isNotEmpty())
            {
                s->setStatus (error, Palette::danger);
                return;
            }
            s->filePeaks.data = std::move (peaks->data);
            s->filePeaks.seconds = peaks->seconds;
            s->waveName = file.getFileName();
            s->waveView.setSource (&s->filePeaks);
            s->updateWaveInfo();
            s->setWaveFile (file);
            s->setStatus ("Forma d'onda di " + file.getFileName(), Palette::accent);
        });
}

void MainComponent::setWaveFile (const File& file)
{
    waveFile = file;
    const auto error = player.load (file);
    if (error.isNotEmpty())
        setStatus ("Ascolto non disponibile: " + error, Palette::warn);
    player.setGain ((float) playVolume.getValue());
    player.setLooping (loopButton.getToggleState());
    updateTransport();
}

File MainComponent::uniqueIn (const File& folder, const String& fileName)
{
    const auto base = File (fileName).getFileNameWithoutExtension(), ext = File (fileName).getFileExtension();
    auto f = folder.getChildFile (fileName);
    for (int n = 2; f.exists(); ++n)
        f = folder.getChildFile (base + "_" + String (n) + ext);
    return f;
}

void MainComponent::updateOptimizedUi()
{
    const int n = (int) optFiles.size();
    optSaveButton.setEnabled (n > 0);
    if (n == 0)
    {
        optInfo.setText (String::fromUTF8 ("nessun file: usa Match Mic per ottimizzarne"), dontSendNotification);
        optInfo.setColour (Label::textColourId, Palette::muted);
    }
    else if (optSaved)
    {
        optInfo.setText (String (n) + (n == 1 ? " file, salvato in " : " file, salvati in ") + optSavedFolder.getFullPathName(), dontSendNotification);
        optInfo.setColour (Label::textColourId, Palette::accent);
    }
    else
    {
        optInfo.setText (String (n) + (n == 1 ? " file, non ancora salvato" : " file, non ancora salvati"), dontSendNotification);
        optInfo.setColour (Label::textColourId, Palette::warn);
    }
}

void MainComponent::setOptimizedResults (const std::vector<File>& files, const File& work, const File& refFolder)
{
    keepOptimizedUnsaved(); // i risultati di prima, se non li hai salvati, non si perdono
    optFiles = files;
    optWork = work;
    optRefFolder = refFolder;
    optSaved = false;
    optSavedFolder = File();

    optCombo.clear (dontSendNotification);
    for (size_t i = 0; i < optFiles.size(); ++i)
        optCombo.addItem (optFiles[i].getFileName(), (int) i + 1);
    updateOptimizedUi();
    if (! optFiles.empty())
        optCombo.setSelectedItemIndex (0, sendNotification); // il primo si vede e si ascolta subito
}

void MainComponent::showOptimized (int index)
{
    if (isPositiveAndBelow (index, (int) optFiles.size()))
        loadWave (optFiles[(size_t) index]);
}

// Rete di sicurezza: file ottimizzati non salvati vanno in "Match Mic" accanto alla sorgente invece di andare persi.
void MainComponent::keepOptimizedUnsaved()
{
    if (optFiles.empty() || optSaved)
        return;
    const auto folder = optRefFolder.getChildFile ("Match Mic");
    folder.createDirectory();
    bool allCopied = true;
    for (auto& f : optFiles)
        allCopied = f.copyFileTo (uniqueIn (folder, f.getFileName())) && allCopied;
    if (allCopied && optWork.getParentDirectory() == File::getSpecialLocation (File::tempDirectory))
        optWork.deleteRecursively();
    optFiles.clear();
}

void MainComponent::saveOptimized()
{
    if (optFiles.empty())
    {
        setStatus (String::fromUTF8 ("Nessun file ottimizzato da salvare: usa Match Mic."), Palette::warn);
        return;
    }

    chooser = std::make_unique<FileChooser> (String::fromUTF8 ("Dove salvare i file ottimizzati?"),
                                             optSavedFolder != File() ? optSavedFolder : optRefFolder);
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
        [safe = WeakReference<MainComponent> (this)] (const FileChooser& fc)
        {
            auto* self = safe.get();
            const auto folder = fc.getResult();
            if (self == nullptr || ! folder.isDirectory())
                return;

            std::vector<File> saved;
            StringArray failed;
            for (auto& f : self->optFiles)
            {
                const auto dest = uniqueIn (folder, f.getFileName());
                if (f.copyFileTo (dest))
                    saved.push_back (dest);
                else
                    failed.add (f.getFileName());
            }
            if (! failed.isEmpty())
            {
                self->setStatus (String::fromUTF8 ("Non sono riuscito a salvare: ") + failed.joinIntoString (", ") + ". Riprova con un'altra cartella.", Palette::danger);
                return;
            }

            // da ora i file stanno nella cartella scelta: si lavora su quelli e la cartella temporanea si elimina
            const int shown = self->optCombo.getSelectedItemIndex();
            const auto shownFile = isPositiveAndBelow (shown, (int) self->optFiles.size()) ? self->optFiles[(size_t) shown] : File();
            const auto oldWork = self->optWork;
            self->optFiles = saved;
            self->optSaved = true;
            self->optSavedFolder = folder;
            self->optCombo.clear (dontSendNotification);
            for (size_t i = 0; i < saved.size(); ++i)
                self->optCombo.addItem (saved[i].getFileName(), (int) i + 1);
            if (isPositiveAndBelow (shown, (int) saved.size()))
            {
                self->optCombo.setSelectedItemIndex (shown, dontSendNotification);
                if (self->waveFile == shownFile)
                    self->setWaveFile (saved[(size_t) shown]); // stesso suono, ora dal file salvato
            }
            if (oldWork.getParentDirectory() == File::getSpecialLocation (File::tempDirectory))
                oldWork.deleteRecursively();
            self->updateOptimizedUi();
            self->setStatus (String (saved.size()) + String::fromUTF8 (" file ottimizzati salvati in ") + folder.getFullPathName(), Palette::accent);
        });
}

String MainComponent::chooseListenDevice (String& problem) const
{
    auto isBlackHole = [] (const String& name) { return isVirtualCable (name); };

    // scelta esplicita dell'utente; se il dispositivo è sparito (cuffie scollegate) si torna all'automatico
    if (listenDevice.isNotEmpty() && ! isBlackHole (listenDevice) && engine.getOutputDevices().contains (listenDevice))
        return listenDevice;

    const auto monitor = engine.getMonitorName();
    if (monitor.isNotEmpty() && ! isBlackHole (monitor))
        return monitor;

    const auto system = AudioEngine::getSystemDefaultOutputName();
    if (system.isNotEmpty() && system != engine.getOutputName() && ! isBlackHole (system))
        return system;

    problem = String::fromUTF8 ("Per ascoltare scegli le cuffie in MONITOR: l'uscita di sistema è " VC_CABLE " e la registrazione finirebbe nella chiamata.");
    return {};
}

void MainComponent::updateListenButton()
{
    String problem;
    const auto device = chooseListenDevice (problem);
    listenButton.setButtonText (String::fromUTF8 ("Ascolto su: ") + (device.isEmpty() ? String::fromUTF8 ("scegli...") : device)
                                + (listenDevice.isEmpty() ? " (auto)" : "") + String::fromUTF8 ("  \xe2\x96\xbe"));
}

void MainComponent::showListenMenu()
{
    PopupMenu m;
    m.addItem (1, String::fromUTF8 ("Automatico  (cuffie del Monitor, altrimenti uscita di sistema)"), true, listenDevice.isEmpty());
    m.addSeparator();
    const auto outputs = engine.getOutputDevices();
    for (int i = 0; i < outputs.size(); ++i)
    {
        const bool cable = isVirtualCable (outputs[i]);
        m.addItem (100 + i, outputs[i] + (cable ? String::fromUTF8 ("  (cavo virtuale: non per l'ascolto)") : String()), ! cable,
                   outputs[i] == listenDevice);
    }

    Component* target = listenButton.isShowing() ? static_cast<Component*> (&listenButton) : static_cast<Component*> (&statusLabel);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (target),
                     [safe = WeakReference<MainComponent> (this), outputs] (int result)
    {
        auto* self = safe.get();
        if (self == nullptr || result == 0)
            return;
        self->listenDevice = result == 1 ? String() : outputs[result - 100];
        if (self->player.isPlaying())
            self->player.pause(); // il prossimo Play parte dal nuovo dispositivo
        self->saveSettings();
        self->updateListenButton();
        self->updateTransport();
        self->setStatus (self->listenDevice.isEmpty() ? String::fromUTF8 ("Ascolto: automatico")
                                                       : "Ascolto su " + self->listenDevice + String::fromUTF8 (": premi Play"), Palette::accent);
    });
}

void MainComponent::applyFactoryPreset (int index)
{
    const auto& all = factoryPresets();
    if (! isPositiveAndBelow (index, (int) all.size()))
        return;
    const auto& p = all[(size_t) index];

    engine.setEqEnabled (true);
    engine.resetEqFreqs();
    eqVoiceCombo.setSelectedId (0, dontSendNotification);
    for (int b = 0; b < Equalizer::numBands; ++b)
        engine.setEqGainDb (b, b % 2 == 0 ? p.eq[b / 2] : 0.0f); // il preset regola bassi, presenza e aria
    engine.setCompEnabled (p.compressor);
    engine.setCompThresholdDb (p.threshold);
    engine.setCompRatio (p.ratio);
    engine.setCompMakeupDb (p.makeup);
    engine.standardIndex = standardIndexByName (p.standard);
    engine.autoLevel = p.autoLevel;
    engine.resetLoudness();
    syncDynamicsUi();

    String summary = String::fromUTF8 (p.use);
    summary += String::fromUTF8 ("\n\nEqualizzatore: bassi ") + String (p.eq[0], 1) + ", medi " + String (p.eq[1], 1) + ", alti " + String (p.eq[2], 1) + " dB.";
    summary += p.compressor ? String::fromUTF8 ("\nCompressore: soglia ") + String (p.threshold, 0) + " dB, rapporto " + String (p.ratio, 1)
                                    + ":1, guadagno +" + String (p.makeup, 1) + " dB."
                            : String::fromUTF8 ("\nCompressore: spento.");
    summary += String::fromUTF8 ("\nLoudness: ") + (String (p.standard).isEmpty() ? String ("nessuno standard") : String (p.standard)) + ".";
    presetInfo.setText (summary, dontSendNotification);

    saveSession();
    setStatus ("Preset applicato: " + String::fromUTF8 (p.name) + String::fromUTF8 (". Plug-in e dispositivi non sono cambiati."), Palette::accent);
}

void MainComponent::playPressed()
{
    if (engine.isRecording() || ! player.hasFile())
        return;

    if (player.isPlaying())
    {
        player.pause();
        updateTransport();
        return;
    }

    String problem;
    const auto device = chooseListenDevice (problem);
    if (device.isEmpty())
    {
        setStatus (problem, Palette::warn);
        return;
    }

    const auto error = player.play (device);
    if (error.isNotEmpty())
        setStatus ("Ascolto non riuscito: " + error, Palette::danger);
    else
        setStatus ("In ascolto su " + device, Palette::accent);
    updateTransport();
}

void MainComponent::updateTransport()
{
    if (player.hasFinished())
        player.stop(); // arrivato in fondo: chiude il dispositivo e torna all'inizio

    const bool recording = engine.isRecording();
    const bool ready = player.hasFile() && ! recording;
    const bool playing = player.isPlaying();

    for (auto* b : { &playButton, &stopButton, &backButton, &fwdButton })
        b->setEnabled (ready);
    loopButton.setEnabled (ready);
    playButton.setButtonText (playing ? "Pausa" : "Play");
    playButton.setToggleState (playing, dontSendNotification);

    if (player.hasFile() && ! recording)
    {
        const double pos = player.getPosition(), len = player.getLength();
        waveView.setPlayhead (playing || pos > 0.01 ? pos : -1.0);
        playTime.setText (String::formatted ("%d:%02d / %d:%02d", (int) pos / 60, (int) pos % 60, (int) len / 60, (int) len % 60),
                          dontSendNotification);
    }
    else
    {
        waveView.setPlayhead (-1.0);
        playTime.setText ({}, dontSendNotification);
    }
}

void MainComponent::updateWaveInfo()
{
    if (waveView.getDurationSeconds() <= 0.0)
    {
        waveInfo.setText (String::fromUTF8 ("Nessuna registrazione da mostrare"), dontSendNotification);
        return;
    }

    const double secs = waveView.getDurationSeconds();
    const float peak = waveView.getPeakDb();
    const int t = (int) secs;
    String text = waveName + "   -   " + String::formatted ("%d:%02d", t / 60, t % 60)
                + "   -   picco " + (peak <= -119.0f ? String ("-inf") : String (peak, 1)) + " dBFS";
    if (peak >= -0.1f)
        text += "   -   CLIP";
    waveInfo.setText (text, dontSendNotification);
    waveInfo.setColour (Label::textColourId, peak >= -0.1f ? Palette::danger : Palette::muted);
}

//==============================================================================
void LevelMeter::setLevel (float linear)
{
    shown = jmax (linear, shown * 0.9f);

    if (linear >= hold) { hold = linear; holdCounter = 45; }
    else if (--holdCounter <= 0) hold *= 0.96f;

    if (linear >= 0.999f) clipped = true;
    else if (shown < 0.5f) clipped = false;

    repaint();
}

void LevelMeter::paint (Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    g.setColour (Palette::panelHi);
    g.fillRoundedRectangle (b, 4.0f);

    auto fraction = [] (float lin) { return jlimit (0.0f, 1.0f, (Decibels::gainToDecibels (lin, -60.0f) + 60.0f) / 60.0f); };

    {
        Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (b.withWidth (b.getWidth() * fraction (shown)).toNearestInt());
        ColourGradient grad (Palette::accent, b.getX(), 0.0f, Palette::danger, b.getRight(), 0.0f, false);
        grad.addColour (0.70, Palette::accent);
        grad.addColour (0.85, Palette::warn);
        g.setGradientFill (grad);
        g.fillRoundedRectangle (b, 4.0f);
    }

    g.setColour (Palette::text.withAlpha (0.8f));
    const float hx = b.getX() + b.getWidth() * fraction (hold);
    g.fillRect (Rectangle<float> (2.0f, b.getHeight()).withCentre ({ hx, b.getCentreY() }));

    if (clipped)
    {
        g.setColour (Palette::danger);
        g.fillEllipse (Rectangle<float> (8.0f, 8.0f).withCentre ({ b.getRight() - 8.0f, b.getCentreY() }));
    }
}

//==============================================================================
PluginWindow::PluginWindow (AudioPluginInstance& p, std::function<void (PluginWindow*)> onClose)
    : DocumentWindow (p.getName(), Palette::background, DocumentWindow::closeButton | DocumentWindow::minimiseButton),
      plugin (&p), closeCallback (std::move (onClose))
{
    setUsingNativeTitleBar (true);

    AudioProcessorEditor* editor = p.hasEditor() ? p.createEditorIfNeeded() : nullptr;
    if (editor == nullptr)
        editor = new GenericAudioProcessorEditor (p);

    setContentOwned (editor, true);
    setResizable (editor->isResizable(), false);
    centreWithSize (getWidth(), getHeight());
    setVisible (true);
}

//==============================================================================
PluginPicker::PluginPicker (Array<File> files, std::function<void (File)> onPick)
    : all (std::move (files)), pick (std::move (onPick))
{
    search.setTextToShowWhenEmpty (String::fromUTF8 ("Cerca (es. RX, noise, reverb…)"), Palette::muted);
    search.onTextChange = [this] { applyFilter(); };
    search.onReturnKey = [this] { choose (list.getSelectedRow() >= 0 ? list.getSelectedRow() : 0); };
    search.onEscapeKey = [this] { closeDialog(); };
    addAndMakeVisible (search);

    list.setRowHeight (30);
    list.setColour (ListBox::outlineColourId, Palette::line);
    list.setOutlineThickness (1);
    addAndMakeVisible (list);

    addButton.onClick = [this] { choose (list.getSelectedRow()); };
    cancelButton.onClick = [this] { closeDialog(); };
    addAndMakeVisible (addButton);
    addAndMakeVisible (cancelButton);

    applyFilter();
    if (shown.size() > 0)
        list.selectRow (0);
}

Array<File> PluginPicker::findInstalledVST3()
{
    Array<File> result;

    std::function<void (const File&, int)> scan = [&] (const File& dir, int depth)
    {
        for (const auto& entry : RangedDirectoryIterator (dir, false, "*", File::findFilesAndDirectories))
        {
            const File f = entry.getFile();
            if (f.getFileName().startsWithChar ('.'))
                continue;
            if (f.hasFileExtension ("vst3"))
                result.add (f);
            else if (f.isDirectory() && depth < 2)
                scan (f, depth + 1);
        }
    };

#if JUCE_WINDOWS
    scan (File (SystemStats::getEnvironmentVariable ("CommonProgramFiles", "C:\\Program Files\\Common Files")).getChildFile ("VST3"), 0);
    scan (File (SystemStats::getEnvironmentVariable ("LOCALAPPDATA", "")).getChildFile ("Programs/Common/VST3"), 0);
#else
    scan (File ("/Library/Audio/Plug-Ins/VST3"), 0);
    scan (File::getSpecialLocation (File::userHomeDirectory).getChildFile ("Library/Audio/Plug-Ins/VST3"), 0);
#endif

    struct ByName
    {
        static int compareElements (const File& a, const File& b)
        {
            return a.getFileNameWithoutExtension().compareIgnoreCase (b.getFileNameWithoutExtension());
        }
    } sorter;
    result.sort (sorter);
    return result;
}

void PluginPicker::applyFilter()
{
    shown.clear();
    const auto terms = StringArray::fromTokens (search.getText().trim(), " ", "");
    for (const auto& f : all)
    {
        const auto name = f.getFileNameWithoutExtension();
        bool ok = true;
        for (const auto& t : terms)
            ok = ok && name.containsIgnoreCase (t);
        if (ok)
            shown.add (f);
    }
    list.updateContent();
    list.repaint();
    if (shown.size() > 0)
        list.selectRow (0);
}

void PluginPicker::choose (int row)
{
    if (! isPositiveAndBelow (row, shown.size()))
        return;
    auto file = shown[row];
    auto callback = pick;
    closeDialog();
    if (callback)
        callback (file);
}

void PluginPicker::closeDialog()
{
    if (auto* dw = findParentComponentOfClass<DialogWindow>())
        dw->exitModalState (0);
}

void PluginPicker::paintListBoxItem (int row, Graphics& g, int w, int h, bool selected)
{
    if (! isPositiveAndBelow (row, shown.size()))
        return;
    if (selected)
        g.fillAll (Palette::accent.withAlpha (0.22f));
    g.setColour (Palette::text);
    g.setFont (ui (14.0f));
    g.drawText (shown[row].getFileNameWithoutExtension(), 12, 0, w - 24, h, Justification::centredLeft);
}

void PluginPicker::paint (Graphics& g) { g.fillAll (Palette::background); }

void PluginPicker::resized()
{
    auto r = getLocalBounds().reduced (14);
    search.setBounds (r.removeFromTop (32));
    r.removeFromTop (10);
    auto bottom = r.removeFromBottom (36);
    r.removeFromBottom (10);
    list.setBounds (r);
    cancelButton.setBounds (bottom.removeFromRight (100));
    bottom.removeFromRight (8);
    addButton.setBounds (bottom.removeFromRight (110));
}

//==============================================================================
class MainComponent::SlotRow : public Component
{
public:
    SlotRow (MainComponent& o, int idx) : owner (o), index (idx)
    {
        auto* slot = owner.engine.getSlot (idx);
        jassert (slot != nullptr);

        power.setToggleState (slot->enabled.load(), dontSendNotification);
        power.onClick = [this]
        {
            if (auto* s = owner.engine.getSlot (index))
                s->enabled = power.getToggleState();
            owner.saveSession();
        };
        addAndMakeVisible (power);

        const int first = owner.reviveSlot() == 0 ? 1 : 0; // Audio Cleaner, primo e nascosto
        name.setText (String (idx + 1 - first) + "   " + slot->description.name, dontSendNotification);
        name.setFont (ui (15.0f, Font::bold));
        name.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (name);

        const double sr = jmax (1.0, owner.engine.getSampleRate());
        String detail = slot->description.manufacturerName;
        const int lat = slot->plugin->getLatencySamples();
        if (lat > 0)
            detail += String::fromUTF8 ("  ·  latenza ") + String (lat * 1000.0 / sr, 1) + " ms";
        sub.setText (detail, dontSendNotification);
        sub.setFont (ui (12.0f));
        sub.setColour (Label::textColourId, Palette::muted);
        sub.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (sub);

        edit.onClick   = [this] { owner.openEditor (index); };
        up.onClick     = [this] { owner.engine.moveSlot (index, -1); };
        down.onClick   = [this] { owner.engine.moveSlot (index, +1); };
        remove.onClick = [this] { owner.removeSlot (index); };
        up.setEnabled (idx > first);
        down.setEnabled (idx < owner.engine.getNumSlots() - 1);

        for (auto* b : { &edit, &up, &down, &remove })
            addAndMakeVisible (b);
    }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (Palette::panelHi);
        g.fillRoundedRectangle (r, 9.0f);
        g.setColour (Palette::line);
        g.drawRoundedRectangle (r, 9.0f, 1.0f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 8);
        power.setBounds (r.removeFromLeft (34));
        remove.setBounds (r.removeFromRight (34));
        r.removeFromRight (6);
        down.setBounds (r.removeFromRight (34));
        r.removeFromRight (4);
        up.setBounds (r.removeFromRight (34));
        r.removeFromRight (10);
        edit.setBounds (r.removeFromRight (70));
        r.removeFromRight (10);
        name.setBounds (r.removeFromTop (r.getHeight() / 2 + 2));
        sub.setBounds (r);
    }

private:
    MainComponent& owner;
    int index;
    ToggleButton power;
    Label name, sub;
    TextButton edit { "Apri" }, up { juce::CharPointer_UTF8 ("\xe2\x86\x91") },
               down { juce::CharPointer_UTF8 ("\xe2\x86\x93") }, remove { juce::CharPointer_UTF8 ("\xc3\x97") };
};

//==============================================================================
File MainComponent::sessionFile()            { return dataFolder().getChildFile ("session.xml"); }
File MainComponent::settingsFile()           { return dataFolder().getChildFile ("settings.xml"); }
File MainComponent::presetFolder()           { return dataFolder().getChildFile ("Presets"); }
File MainComponent::defaultRecordingFolder() { return File::getSpecialLocation (File::userMusicDirectory).getChildFile ("Voice Cleaner"); }

namespace
{
    String formatDb (double v, bool plusSign = false)
    {
        if (v <= -69.9)
            return "--.-";
        return String (plusSign && v > 0.05 ? "+" : "") + String (v, 1);
    }

    String shortPath (const File& f)
    {
        return f.getFullPathName().replaceFirstOccurrenceOf (File::getSpecialLocation (File::userHomeDirectory).getFullPathName(), "~");
    }
}

MainComponent::MainComponent()
{
    setLookAndFeel (&lookAndFeel);
    optHeader.setFont (ui (12.0f, Font::bold));
    optHeader.setColour (Label::textColourId, Palette::muted);
    addAndMakeVisible (optHeader);
    optInfo.setFont (ui (12.0f));
    optInfo.setJustificationType (Justification::centredRight);
    addAndMakeVisible (optInfo);
    optCombo.setTextWhenNothingSelected (String::fromUTF8 ("Nessun file ottimizzato"));
    optCombo.setTooltip (String::fromUTF8 ("Scegli un file ottimizzato con Match Mic: appare nella forma d'onda e lo ascolti con Play."));
    optCombo.onChange = [this] { showOptimized (optCombo.getSelectedItemIndex()); };
    addAndMakeVisible (optCombo);
    optSaveButton.setColour (TextButton::buttonColourId, Palette::accent);
    optSaveButton.setColour (TextButton::textColourOffId, Palette::background);
    optSaveButton.setTooltip (String::fromUTF8 ("Salva in una cartella a tua scelta i file ottimizzati con Match Mic (non la registrazione dal vivo, che si salva con REC)."));
    optSaveButton.onClick = [this] { saveOptimized(); };
    addAndMakeVisible (optSaveButton);
    listenButton.setTooltip (String::fromUTF8 ("Dove ascolti le registrazioni e i file ottimizzati (tasto Play). Clic per scegliere il dispositivo. "
                                               "Un cavo virtuale non si può usare: finirebbe nella chiamata."));
    listenButton.onClick = [this] { showListenMenu(); };
    addAndMakeVisible (listenButton);
    updateOptimizedUi();
    updateListenButton();

    for (int i = 0; i < numSections; ++i)
    {
        auto* b = collapseButtons.add (new TextButton());
        b->setColour (TextButton::buttonColourId, Palette::panelHi);
        b->onClick = [this, i] { toggleSection (i); };
        addAndMakeVisible (b);

        auto* p = powerButtons.add (new TextButton());
        p->setColour (TextButton::buttonColourId, Palette::panelHi);
        p->setColour (TextButton::buttonOnColourId, Palette::accent);
        p->setColour (TextButton::textColourOnId, Palette::background);
        p->setTooltip (String::fromUTF8 ("Accende o spegne la sezione senza aprirla"));
        p->onClick = [this, i] { setSectionOn (i, ! sectionOn (i)); };
        addChildComponent (p);
    }

    setSize (960, naturalHeight());

    loadSettings();
    setSize (960, naturalHeight()); // ora si sa quali sezioni erano ridotte

    titleLabel.setFont (ui (26.0f, Font::bold));
    addAndMakeVisible (titleLabel);

    versionLabel.setText ("v" + JUCEApplication::getInstance()->getApplicationVersion(), dontSendNotification);
    versionLabel.setFont (ui (13.0f));
    versionLabel.setColour (Label::textColourId, Palette::muted);
    addAndMakeVisible (versionLabel);

    quitButton.setTooltip ("Chiude Voice Cleaner. Se stai registrando, il file viene salvato prima di uscire.");
    quitButton.onClick = [] { JUCEApplication::getInstance()->systemRequestedQuit(); };
    addAndMakeVisible (quitButton);

    latencyLabel.setJustificationType (Justification::centredRight);
    latencyLabel.setColour (Label::textColourId, Palette::muted);
    latencyLabel.setTooltip ("Ritardo totale tra la tua voce e l'uscita: dispositivi audio + plug-in + limiter.");
    addAndMakeVisible (latencyLabel);

    for (auto* l : { &inHeader, &outHeader, &monHeader, &chainHeader, &meterHeader, &loudHeader, &inMeterLabel, &outMeterLabel })
    {
        styleHeader (*l);
        addAndMakeVisible (*l);
    }

    for (auto* c : { &inCombo, &inChanCombo, &outCombo, &srCombo, &bufCombo, &monCombo, &stdCombo })
        addAndMakeVisible (*c);

    diagLabel.setFont (ui (11.5f));
    diagLabel.setMinimumHorizontalScale (1.0f);
    diagLabel.setJustificationType (Justification::topLeft);
    diagLabel.setColour (Label::textColourId, Palette::muted);
    diagLabel.setTooltip (String::fromUTF8 ("Stato del percorso audio: interruzioni del dispositivo e conflitti con l'uscita predefinita del Mac."));
    addAndMakeVisible (diagLabel);

    inCombo.setTooltip ("Il microfono (o la scheda audio) da cui entra la tua voce.");
    inChanCombo.setTooltip (String::fromUTF8 ("Quale canale dell'ingresso usare. Con un microfono singolo di solito è il canale 1."));
    outCombo.setTooltip (String::fromUTF8 ("Dispositivo di uscita. Scegli " VC_CABLE_DEVICE ": sarà il 'microfono' per le altre app."));
    srCombo.setTooltip (String::fromUTF8 ("Frequenza di campionamento. 48 kHz è lo standard per video e voiceover."));
    bufCombo.setTooltip (String::fromUTF8 ("Dimensione del buffer: più basso = meno ritardo ma più carico per il computer."));
    monCombo.setTooltip ("Dispositivo su cui ascoltarti in cuffia mentre registri. Deve avere la stessa frequenza dell'uscita.");

    srCombo.addItem ("44.1 kHz", 1);
    srCombo.addItem ("48 kHz", 2);
    srCombo.addItem ("96 kHz", 3);
    for (int b : { 64, 128, 256, 512, 1024 })
        bufCombo.addItem (String (b) + " campioni", b);

    //== Manopole ==============================================================
    auto setupKnob = [this] (KnobSlider& k, double lo, double hi, double major, double minor, bool muteAtMin)
    {
        k.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
        k.setRotaryParameters (MathConstants<float>::pi * 1.25f, MathConstants<float>::pi * 2.75f, true);
        k.setTextBoxStyle (Slider::TextBoxBelow, false, 90, 22);
        k.setRange (lo, hi, 0.1);
        k.setDoubleClickReturnValue (true, 0.0);
        k.majorStep = major;
        k.minorStep = minor;
        k.setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
        k.setColour (Slider::textBoxTextColourId, Palette::text);
        k.textFromValueFunction = [lo, muteAtMin] (double v) -> String
        {
            if (muteAtMin && v <= lo + 0.05)
                return "-inf dB";
            const String sign = v > 0.05 ? "+" : "";
            return sign + String (v, 1) + " dB";
        };
        k.valueFromTextFunction = [] (const String& t) { return t.getDoubleValue(); };
        k.setValue (0.0, dontSendNotification);
        k.updateText();
        addAndMakeVisible (k);
    };
    setupKnob (inGain, -24.0, 24.0, 12.0, 3.0, false);
    setupKnob (outGain, -24.0, 12.0, 12.0, 3.0, false);
    setupKnob (monGain, -48.0, 6.0, 12.0, 3.0, true);

    inGain.setTooltip ("Guadagno del microfono. Doppio clic per tornare a 0 dB.");
    outGain.setTooltip ("Livello inviato a " VC_CABLE " e alla registrazione. Doppio clic per tornare a 0 dB.");
    monGain.setTooltip (String::fromUTF8 ("Volume in cuffia. Non cambia ciò che viene registrato. Doppio clic per 0 dB."));

    auto setupText = [this] (Label& title, Label& body, const String& t, const String& b)
    {
        title.setText (t, dontSendNotification);
        title.setFont (ui (13.0f, Font::bold));
        title.setColour (Label::textColourId, Palette::text);
        body.setText (b, dontSendNotification);
        body.setFont (ui (12.0f));
        body.setColour (Label::textColourId, Palette::muted);
        body.setMinimumHorizontalScale (1.0f);
        body.setJustificationType (Justification::topLeft);
        addAndMakeVisible (title);
        addAndMakeVisible (body);
    };
    setupText (inTitle, inBody, "GUADAGNO MICROFONO",
               String::fromUTF8 ("Amplifica la voce prima dei plug-in. Regolalo finché il meter IN arriva circa a -12 dB, senza toccare lo 0."));
    setupText (outTitle, outBody, "LIVELLO USCITA",
               "Volume finale inviato a " VC_CABLE " e alla registrazione, dopo plug-in e limiter. Con uno standard attivo di solito si lascia a 0.");
    setupText (monTitle, monBody, "VOLUME CUFFIE",
               String::fromUTF8 ("Quanto ti senti in cuffia. Non influisce sull'uscita né sulla registrazione. Al minimo il monitor è muto."));

    inGain.onValueChange  = [this] { engine.inputGain = Decibels::decibelsToGain ((float) inGain.getValue(), -60.0f); };
    outGain.onValueChange = [this] { engine.outputGain = Decibels::decibelsToGain ((float) outGain.getValue(), -60.0f); };
    monGain.onValueChange = [this] { engine.setMonitorGain (Decibels::decibelsToGain ((float) monGain.getValue(), -47.9f)); };
    for (auto* k : { &inGain, &outGain, &monGain })
        k->onDragEnd = [this] { saveSession(); };

    inCombo.onChange = outCombo.onChange = srCombo.onChange = bufCombo.onChange = [this] { applyDevices(); };

    inChanCombo.onChange = [this]
    {
        const int id = inChanCombo.getSelectedId();
        engine.inputChannel = (id == 100) ? -1 : jmax (0, id - 1);
        saveSession();
    };

    monCombo.onChange = [this]
    {
        const int id = monCombo.getSelectedId();
        auto outs = engine.getOutputDevices();
        const String name = (id >= 2 && id - 2 < outs.size()) ? outs[id - 2] : String();
        auto err = engine.setMonitorDevice (name);
        if (err.isNotEmpty())
            setStatus ("Monitor: " + err, Palette::danger);
        else if (name.isNotEmpty() && std::abs (engine.getMonitorSampleRate() - engine.getSampleRate()) > 1.0)
            setStatus (String::fromUTF8 ("Il monitor lavora a una frequenza diversa dall'uscita: l'audio sarà alterato. Usa la stessa frequenza."), Palette::warn);
        else
            setStatus (name.isEmpty() ? "Monitor spento" : "Monitor su " + name);
        saveSession();
    };

    //== Livelli e loudness ====================================================
    addAndMakeVisible (inMeter);
    addAndMakeVisible (outMeter);

    meterHint.setText ("Voce ben registrata: picchi tra -12 e -6 dB. Il pallino rosso indica un clipping: abbassa il guadagno.", dontSendNotification);
    meterHint.setFont (ui (12.0f));
    meterHint.setColour (Label::textColourId, Palette::muted);
    meterHint.setMinimumHorizontalScale (1.0f);
    meterHint.setJustificationType (Justification::topLeft);
    addAndMakeVisible (meterHint);

    const auto& standards = Loudness::standards();
    for (size_t i = 0; i < standards.size(); ++i)
        stdCombo.addItem (String::fromUTF8 (standards[i].name), (int) i + 1);
    stdCombo.setTooltip ("Scegli lo standard di consegna: imposta il target di loudness e il picco massimo.");
    stdCombo.onChange = [this]
    {
        engine.standardIndex = jmax (0, stdCombo.getSelectedId() - 1);
        engine.resetLoudness();
        updateStandardUi();
        saveSession();
    };

    autoButton.setClickingTogglesState (true);
    autoButton.setTooltip ("Porta lentamente la voce al livello dello standard scelto, ignorando le pause. Un limiter protegge i picchi.");
    autoButton.onClick = [this] { engine.autoLevel = autoButton.getToggleState(); saveSession(); };
    addAndMakeVisible (autoButton);

    resetLoudButton.setTooltip ("Riparte da zero con la misura integrata. Si azzera da sola anche quando premi REC.");
    resetLoudButton.onClick = [this] { engine.resetLoudness(); };
    addAndMakeVisible (resetLoudButton);

    stdInfo.setFont (ui (12.0f));
    stdInfo.setColour (Label::textColourId, Palette::muted);
    stdInfo.setMinimumHorizontalScale (1.0f);
    stdInfo.setJustificationType (Justification::topLeft);
    addAndMakeVisible (stdInfo);

    auto setupReadout = [this] (Readout& r, const String& caption, const String& tip)
    {
        r.caption.setText (caption, dontSendNotification);
        styleHeader (r.caption);
        r.value.setFont (ui (24.0f, Font::bold));
        r.value.setText ("--.-", dontSendNotification);
        r.caption.setTooltip (tip);
        r.value.setTooltip (tip);
        addAndMakeVisible (r.caption);
        addAndMakeVisible (r.value);
    };
    setupReadout (momRead, "MOMENTANEO  LUFS", "Loudness degli ultimi 400 ms: segue la voce sillaba per sillaba.");
    setupReadout (shortRead, "SHORT-TERM  LUFS", "Loudness degli ultimi 3 secondi.");
    setupReadout (intRead, "INTEGRATO  LUFS", String::fromUTF8 ("Loudness media da quando è partita la misura: è il valore che gli standard richiedono."));
    setupReadout (peakRead, "PICCO MAX  dBFS", String::fromUTF8 ("Picco più alto da quando è partita la misura."));
    setupReadout (gainRead, "AUTO-LEVEL  dB", "Correzione di volume che sta applicando l'auto-level.");

    //== Pulsanti ==============================================================
    addButton.onClick = [this] { showPicker(); };
    addAndMakeVisible (addButton);

    bypassButton.setClickingTogglesState (true);
    bypassButton.setColour (TextButton::buttonOnColourId, Palette::warn);
    bypassButton.setTooltip ("Esclude tutti i plug-in per confrontare con la voce originale (il loudness resta attivo).");
    bypassButton.onClick = [this] { engine.bypass = bypassButton.getToggleState(); saveSession(); };
    addAndMakeVisible (bypassButton);

    //== Forma d'onda ===========================================================
    waveView.setSource (&engine.getRecordingPeaks());
    addAndMakeVisible (waveView);
    eqGraph.setTooltip (String::fromUTF8 ("Zone colorate: quanto alza o abbassa ogni banda. Linea bianca: equalizzatore totale. Barre grigie: voce che entra; linea verde: voce che esce."));
    addAndMakeVisible (eqGraph);

    waveTitle.setFont (ui (12.0f, Font::bold));
    waveTitle.setColour (Label::textColourId, Palette::muted);
    addAndMakeVisible (waveTitle);

    waveInfo.setFont (ui (13.0f));
    waveInfo.setColour (Label::textColourId, Palette::muted);
    addAndMakeVisible (waveInfo);

    waveFitButton.setClickingTogglesState (true);
    waveFitButton.setColour (TextButton::buttonOnColourId, Palette::accent);
    waveFitButton.setColour (TextButton::textColourOnId, Palette::background);
    waveFitButton.setTooltip (String::fromUTF8 ("Ingrandisce la forma d'onda fino al suo picco: utile per le voci registrate a basso livello. Non cambia l'audio."));
    waveFitButton.onClick = [this] { waveView.setFit (waveFitButton.getToggleState()); };
    addAndMakeVisible (waveFitButton);

    waveOpenButton.setTooltip (String::fromUTF8 ("Mostra la forma d'onda di una registrazione già fatta (WAV, AIFF, FLAC o MP3)."));
    waveOpenButton.onClick = [this] { openWaveFile(); };
    addAndMakeVisible (waveOpenButton);

    //== Ascolto della registrazione =============================================
    playButton.setColour (TextButton::buttonOnColourId, Palette::accent);
    playButton.setColour (TextButton::textColourOnId, Palette::background);
    playButton.setTooltip (String::fromUTF8 ("Ascolta la registrazione mostrata (o riprendila dalla pausa). Suona sulle cuffie del Monitor: mai su " VC_CABLE "."));
    playButton.onClick = [this] { playPressed(); };
    addAndMakeVisible (playButton);

    stopButton.setTooltip ("Ferma l'ascolto e torna all'inizio.");
    stopButton.onClick = [this] { player.stop(); updateTransport(); };
    addAndMakeVisible (stopButton);

    backButton.setTooltip (String::fromUTF8 ("Indietro di 5 secondi."));
    backButton.onClick = [this] { player.seek (player.getPosition() - 5.0); updateTransport(); };
    addAndMakeVisible (backButton);

    fwdButton.setTooltip ("Avanti di 5 secondi.");
    fwdButton.onClick = [this] { player.seek (player.getPosition() + 5.0); updateTransport(); };
    addAndMakeVisible (fwdButton);

    loopButton.setClickingTogglesState (true);
    loopButton.setColour (TextButton::buttonOnColourId, Palette::accent);
    loopButton.setColour (TextButton::textColourOnId, Palette::background);
    loopButton.setTooltip ("Ripete la registrazione all'infinito.");
    loopButton.onClick = [this] { player.setLooping (loopButton.getToggleState()); };
    addAndMakeVisible (loopButton);

    playVolume.setSliderStyle (Slider::LinearHorizontal);
    playVolume.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
    playVolume.setRange (0.0, 1.0, 0.01);
    playVolume.setValue (0.8, dontSendNotification);
    playVolume.setTooltip (String::fromUTF8 ("Volume dell'ascolto. Non cambia la registrazione né l'uscita verso " VC_CABLE "."));
    playVolume.onValueChange = [this] { player.setGain ((float) playVolume.getValue()); };
    player.setGain (0.8f);
    addAndMakeVisible (playVolume);

    playTime.setFont (ui (12.0f));
    playTime.setColour (Label::textColourId, Palette::muted);
    playTime.setJustificationType (Justification::centredRight);
    addAndMakeVisible (playTime);

    waveView.onSeek = [this] (double seconds)
    {
        if (player.hasFile() && ! engine.isRecording())
        {
            player.seek (seconds);
            updateTransport();
        }
    };
    updateWaveInfo();
    updateTransport();

    //== Equalizzatore a cinque bande, regolato dal grafico ======================
    eqButton.setClickingTogglesState (true);
    eqButton.setColour (TextButton::buttonOnColourId, Palette::accent);
    eqButton.setColour (TextButton::textColourOnId, Palette::background);
    eqButton.setToggleState (engine.isEqEnabled(), dontSendNotification);
    eqButton.setTooltip (String::fromUTF8 ("Equalizzatore a cinque bande per il timbro della voce, dopo Audio Cleaner e prima del compressore. "
                                           "Spento lascia la voce com'è. Il pulsante BYPASS lo esclude."));
    eqButton.onClick = [this] { engine.setEqEnabled (eqButton.getToggleState()); saveSession(); };
    addAndMakeVisible (eqButton);

    eqHint.setText (String::fromUTF8 ("Trascina i punti nel grafico: su e giù il volume, a destra e sinistra la frequenza. "
                                      "Doppio clic: torna a 0 dB."), dontSendNotification);
    eqHint.setFont (ui (12.0f));
    eqHint.setColour (Label::textColourId, Palette::muted);
    eqHint.setJustificationType (Justification::topLeft);
    addAndMakeVisible (eqHint);
    for (int b = 0; b < Equalizer::numBands; ++b)
    {
        eqBandLabels[b].setFont (ui (12.0f, Font::bold));
        eqBandLabels[b].setColour (Label::textColourId, EqGraph::bandColour (b));
        addAndMakeVisible (eqBandLabels[b]);
    }
    eqVoiceCombo.setTextWhenNothingSelected (String::fromUTF8 ("Preset voce…"));
    eqVoiceCombo.setTooltip (String::fromUTF8 ("Punto di partenza per l'equalizzatore: voce maschile o femminile. Poi si ritocca trascinando i punti."));
    for (int i = 0; i < (int) eqPresets().size(); ++i)
        eqVoiceCombo.addItem (String::fromUTF8 (eqPresets()[(size_t) i].name), i + 1);
    eqVoiceCombo.onChange = [this]
    {
        const int i = eqVoiceCombo.getSelectedId() - 1;
        if (! isPositiveAndBelow (i, (int) eqPresets().size()))
            return;
        const auto& p = eqPresets()[(size_t) i];
        for (int b = 0; b < Equalizer::numBands; ++b)
        {
            engine.setEqFreqHz (b, p.hz[b]);
            engine.setEqGainDb (b, p.db[b]);
        }
        engine.setEqEnabled (true);
        eqButton.setToggleState (true, dontSendNotification);
        updateEqLabels();
        eqGraph.repaint();
        saveSession();
        setStatus (String::fromUTF8 ("Equalizzatore: ") + String::fromUTF8 (p.name) + ".", Palette::accent);
    };
    addAndMakeVisible (eqVoiceCombo);
    eqGraph.onEdit = [this] { eqVoiceCombo.setSelectedId (0, dontSendNotification); updateEqLabels(); };
    eqGraph.onEditEnd = [this] { updateEqLabels(); saveSession(); };
    updateEqLabels();

    //== Audio Cleaner: acceso/spento e impostazioni =======================================
    reviveHeader.setFont (ui (12.0f, Font::bold));
    reviveHeader.setColour (Label::textColourId, Palette::muted);
    addAndMakeVisible (reviveHeader);
    reviveInfo.setFont (ui (12.0f));
    reviveInfo.setColour (Label::textColourId, Palette::muted);
    addAndMakeVisible (reviveInfo);
    reviveButton.setColour (TextButton::buttonOnColourId, Palette::accent);
    reviveButton.setColour (TextButton::textColourOnId, Palette::background);
    reviveButton.setTooltip (String::fromUTF8 ("Accende o spegne Audio Cleaner (rumore e riverbero). Lavora per primo sul microfono."));
    reviveSettingsButton.setTooltip (String::fromUTF8 ("Algoritmo, quantità e volumi di Audio Cleaner."));
    reviveSettingsButton.onClick = [this] { openCleanerSettings(); };
    addAndMakeVisible (reviveSettingsButton);
    reviveButton.onClick = [this] { setReviveOn (! reviveButton.getToggleState()); };
    addAndMakeVisible (reviveButton);
    reviveFile = findReviveFile();

    //== Compressore e preset di base ===========================================
    compButton.setClickingTogglesState (true);
    compButton.setColour (TextButton::buttonOnColourId, Palette::accent);
    compButton.setColour (TextButton::textColourOnId, Palette::background);
    compButton.setTooltip (String::fromUTF8 ("Compressore per la voce, dopo l'equalizzatore: avvicina i passaggi forti e quelli deboli. "
                                             "Il pulsante BYPASS lo esclude."));
    compButton.onClick = [this] { engine.setCompEnabled (compButton.getToggleState()); saveSession(); };
    addAndMakeVisible (compButton);

    auto setupComp = [this] (KnobSlider& k, Label& cap, const String& name, const String& tip,
                             double lo, double hi, double step, double major, double minor, double reset,
                             std::function<String (double)> format, std::function<void (float)> apply, double initial)
    {
        k.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
        k.setRotaryParameters (MathConstants<float>::pi * 1.25f, MathConstants<float>::pi * 2.75f, true);
        k.setTextBoxStyle (Slider::TextBoxBelow, false, 90, 22);
        k.setRange (lo, hi, step);
        k.setDoubleClickReturnValue (true, reset);
        k.majorStep = major;
        k.minorStep = minor;
        k.setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
        k.setColour (Slider::textBoxTextColourId, Palette::text);
        k.textFromValueFunction = format;
        k.valueFromTextFunction = [] (const String& t) { return t.getDoubleValue(); };
        k.setValue (initial, dontSendNotification);
        k.updateText();
        k.setTooltip (tip);
        k.onValueChange = [&k, apply] { apply ((float) k.getValue()); };
        k.onDragEnd = [this] { saveSession(); };
        addAndMakeVisible (k);

        cap.setText (name, dontSendNotification);
        cap.setFont (ui (12.0f, Font::bold));
        cap.setColour (Label::textColourId, Palette::text);
        cap.setJustificationType (Justification::centred);
        addAndMakeVisible (cap);
    };
    setupComp (compThr, compThrCap, "SOGLIA",
               String::fromUTF8 ("Livello oltre il quale il compressore interviene: più in basso comprime di più. Doppio clic per -20 dB."),
               -40.0, 0.0, 0.5, 10.0, 5.0, -20.0,
               [] (double v) { return String (v, 1) + " dB"; },
               [this] (float v) { engine.setCompThresholdDb (v); }, (double) engine.getCompThresholdDb());
    compThr.signedLabels = false;
    setupComp (compRatioKnob, compRatioCap, "RAPPORTO",
               String::fromUTF8 ("Quanto si riduce ciò che supera la soglia: 2:1 è leggero, 4:1 deciso. Doppio clic per 2:1."),
               1.0, 10.0, 0.1, 3.0, 1.0, 2.0,
               [] (double v) { return String (v, 1) + " : 1"; },
               [this] (float v) { engine.setCompRatio (v); }, (double) engine.getCompRatio());
    compRatioKnob.signedLabels = false;
    setupComp (compMakeup, compMakeupCap, "GUADAGNO",
               String::fromUTF8 ("Recupera il livello perso con la compressione. Doppio clic per 0 dB."),
               0.0, 12.0, 0.5, 6.0, 3.0, 0.0,
               [] (double v) { return String (v > 0.05 ? "+" : "") + String (v, 1) + " dB"; },
               [this] (float v) { engine.setCompMakeupDb (v); }, (double) engine.getCompMakeupDb());

    dynHeader.setFont (ui (12.0f, Font::bold));
    dynHeader.setColour (Label::textColourId, Palette::muted);
    addAndMakeVisible (dynHeader);
    presetInfo.setFont (ui (12.0f));
    presetInfo.setColour (Label::textColourId, Palette::muted);
    presetInfo.setJustificationType (Justification::topLeft);
    presetInfo.setMinimumHorizontalScale (1.0f);
    presetInfo.setText (String::fromUTF8 ("Scegli il tipo di registrazione: imposta equalizzatore, compressore e standard di loudness. "
                                          "Non cambia i plug-in né i dispositivi: poi ritocchi a orecchio."), dontSendNotification);
    addAndMakeVisible (presetInfo);
    presetCombo.setTextWhenNothingSelected (String::fromUTF8 ("Scegli un preset di base..."));
    presetCombo.setTooltip (String::fromUTF8 ("Punti di partenza per audiolibri, voiceover, doppiaggio, podcast, registrazioni all'aperto..."));
    for (size_t i = 0; i < factoryPresets().size(); ++i)
        presetCombo.addItem (String::fromUTF8 (factoryPresets()[i].name), (int) i + 1);
    presetCombo.onChange = [this] { applyFactoryPreset (presetCombo.getSelectedId() - 1); };
    addAndMakeVisible (presetCombo);
    syncDynamicsUi();

    recButton.setColour (TextButton::buttonOnColourId, Palette::danger);
    recButton.setTooltip ("Registra su file WAV il segnale pulito, lo stesso che esce su " VC_CABLE ".");
    recButton.onClick = [this] { toggleRecording(); };
    addAndMakeVisible (recButton);

    presetButton.onClick = [this] { showPresetMenu(); };
    addAndMakeVisible (presetButton);

    matchMicButton.setTooltip (String::fromUTF8 ("Due registrazioni da microfoni diversi: le pulisce dal rumore e le porta allo stesso timbro e livello (elaborazione offline)."));
    matchMicButton.onClick = [this]
    {
        auto* self = this; // MSVC: dentro una lambda annidata `this` va passato così
        DialogWindow::LaunchOptions o;
        o.content.setOwned (new MatchMicPanel (engine,
            [safe = WeakReference<MainComponent> (self)] (const std::vector<File>& files, const File& work, const File& refFolder)
            {
                if (safe != nullptr)
                    safe->setOptimizedResults (files, work, refFolder);
            },
            [safe = WeakReference<MainComponent> (self)] { if (safe != nullptr) safe->saveOptimized(); }));
        o.dialogTitle = "Match Mic";
        o.dialogBackgroundColour = Palette::background;
        o.componentToCentreAround = this;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = false;
        o.launchAsync();
    };
    addAndMakeVisible (matchMicButton);

    recFolderLabel.setFont (ui (13.0f));
    recFolderLabel.setColour (Label::textColourId, Palette::muted);
    addAndMakeVisible (recFolderLabel);
    changeFolderButton.setTooltip ("Scegli la cartella in cui salvare le registrazioni.");
    changeFolderButton.onClick = [this] { chooseRecordingFolder(); };
    addAndMakeVisible (changeFolderButton);
    revealFolderButton.setTooltip ("Apri la cartella delle registrazioni nel Finder.");
    revealFolderButton.onClick = [this] { recFolder.createDirectory(); recFolder.revealToUser(); };
    addAndMakeVisible (revealFolderButton);
    updateFolderLabel();

    timeLabel.setJustificationType (Justification::centredRight);
    timeLabel.setFont (ui (16.0f, Font::bold));
    addAndMakeVisible (timeLabel);

    statusLabel.setColour (Label::textColourId, Palette::muted);
    statusLabel.setFont (ui (13.0f));
    statusLabel.onClick = [this]
    {
        if (statusLabel.getText().startsWith ("In ascolto su"))
            showListenMenu();
    };
    addAndMakeVisible (statusLabel);

    viewport.setViewedComponent (&chainContent, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    engine.onChainChanged = [safe = WeakReference<MainComponent> (this)]
    {
        MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
            {
                safe->refreshChain();
                safe->saveSession();
            }
        });
    };

    refreshDevices();
    refreshChain();

    if (sessionFile().existsAsFile())
        restoreFrom (sessionFile());
    else
        applyDevices();

    resized(); // tutti i controlli ora esistono
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    stopTimer();
    waveLoader.reset();
    engine.onChainChanged = nullptr;
    closeAllEditors();
    keepOptimizedUnsaved();
    saveSession();
    setLookAndFeel (nullptr);
}

//==============================================================================
int MainComponent::naturalHeight() const
{
    static constexpr int bar = 30; // static: si usa nella lambda senza catturarlo (MSVC e clang d'accordo)
    auto h = [this] (Section s, int full) { return collapsed[s] ? bar : full; };
    return 20 + 40 + 10
         + h (secDevices, 262) + 10
         + h (secLevels, 164) + 10
         + h (secEq, 442) + 10
         + h (secRevive, 62) + 10
         + h (secDynamics, 200) + 10
         + h (secOptimized, 62) + 10
         + h (secChain, 212) + 10 + 80 + 20; // catena, barra inferiore, margine
}

void MainComponent::toggleSection (int section)
{
    collapsed[section] = ! collapsed[section];
    saveSettings();

    // la finestra si accorcia o si allunga con le sezioni aperte (senza superare lo schermo: oltre, scorre)
    if (auto* scroller = findParentComponentOfClass<Viewport>())
    {
        int height = naturalHeight();
        if (auto* display = Desktop::getInstance().getDisplays().getDisplayForRect (getScreenBounds()))
            height = jmin (height, display->userArea.getHeight() - 40);
        scroller->setSize (scroller->getWidth(), height);
        scroller->resized();
    }
    resized();
}

// Sezioni con un acceso/spento; il loudness automatico serve uno standard, la catena almeno un plug-in.
bool MainComponent::sectionCanToggle (int section) const
{
    switch (section)
    {
        case secLevels:     return engine.standardIndex.load() > 0;
        case secRevive:     return reviveSlot() >= 0 || reviveFile.exists();
        case secEq:
        case secDynamics:   return true;
        case secChain:      return engine.getNumSlots() > (reviveSlot() >= 0 ? 1 : 0);
        default:            return false;
    }
}

// Dalla barra di una sezione ridotta: stesso effetto del pulsante dentro la sezione.
void MainComponent::setSectionOn (int section, bool on)
{
    switch (section)
    {
        case secLevels:     engine.autoLevel = on; autoButton.setToggleState (on, dontSendNotification); break;
        case secEq:         engine.setEqEnabled (on); eqButton.setToggleState (on, dontSendNotification); break;
        case secRevive:     setReviveOn (on); return;
        case secDynamics:   engine.setCompEnabled (on); compButton.setToggleState (on, dontSendNotification); break;
        case secChain:
            if (on) // la catena era spenta per il bypass o perché tutti i plug-in erano spenti
            {
                bool any = false;
                for (int i = 0; i < engine.getNumSlots(); ++i)
                    any = any || (i != reviveSlot() && engine.getSlot (i)->enabled.load());
                if (! any)
                    for (int i = 0; i < engine.getNumSlots(); ++i)
                        if (i != reviveSlot()) // Audio Cleaner ha il suo acceso/spento
                            engine.getSlot (i)->enabled = true;
                refreshChain();
            }
            engine.bypass = ! on;
            bypassButton.setToggleState (! on, dontSendNotification);
            break;
        default:            return;
    }
    saveSession();
    updatePowerButtons();
    repaint();
}

void MainComponent::updatePowerButtons()
{
    for (int i = 0; i < numSections; ++i)
    {
        auto* p = powerButtons[i];
        const bool on = sectionOn (i);
        p->setVisible (collapsed[i] && sectionCanToggle (i));
        p->setToggleState (on, dontSendNotification);
        p->setButtonText (on ? "ON" : "OFF");
    }
}

// Una sezione "accesa" agisce sulla voce: equalizzatore, Audio Cleaner, compressore, loudness automatico, plug-in attivi.
bool MainComponent::sectionOn (int section) const
{
    switch (section)
    {
        case secLevels:     return engine.autoLevel.load() && engine.standardIndex.load() > 0;
        case secEq:         return engine.isEqEnabled();
        case secRevive:     return reviveSlot() >= 0 && engine.getSlot (reviveSlot())->enabled.load() && ! engine.bypass.load();
        case secDynamics:   return engine.isCompEnabled();
        case secChain:
            if (engine.bypass.load())
                return false;
            for (int i = 0; i < engine.getNumSlots(); ++i)
                if (i != reviveSlot() && engine.getSlot (i)->enabled.load())
                    return true;
            return false;
        default:            return false;
    }
}

void MainComponent::paint (Graphics& g)
{
    g.fillAll (Palette::background);

    g.setColour (Palette::muted.withAlpha (0.7f));
    g.setFont (ui (11.0f));
    g.drawText (String::fromUTF8 ("© 2026 Fioravante Capaccio"), getLocalBounds().removeFromBottom (20), Justification::centred);

    static const char* const titles[numSections] { "INGRESSO, USCITA E MONITOR", "LIVELLI DI PICCO E LOUDNESS",
                                                   "EQUALIZZATORE E FORMA D'ONDA", "AUDIO CLEANER", "PRESET DI BASE E COMPRESSORE",
                                                   "FILE OTTIMIZZATI", "CATENA PLUG-IN" };
    for (int i = 0; i < numSections; ++i)
    {
        const auto area = sectionBox[i];
        g.setColour (Palette::panel);
        g.fillRoundedRectangle (area.toFloat(), collapsed[i] ? 8.0f : 12.0f);
        g.setColour (Palette::line);
        g.drawRoundedRectangle (area.toFloat().reduced (0.5f), collapsed[i] ? 8.0f : 12.0f, 1.0f);
        if (i == secLevels && ! collapsed[i])
        {
            g.setColour (Palette::line); // separa i livelli di picco dal loudness
            g.drawVerticalLine (metersArea.getRight(), (float) area.getY() + 12.0f, (float) area.getBottom() - 12.0f);
        }
        if (collapsed[i])
        {
            const bool on = sectionOn (i);
            if (on) // barra ridotta ma sezione accesa: verde, per non dimenticarla attiva
            {
                g.setColour (Palette::accent.withAlpha (0.14f));
                g.fillRoundedRectangle (area.toFloat(), 8.0f);
                g.setColour (Palette::accent.withAlpha (0.7f));
                g.drawRoundedRectangle (area.toFloat().reduced (0.5f), 8.0f, 1.0f);
            }
            g.setColour (on ? Palette::accent : Palette::muted);
            g.setFont (ui (12.0f, Font::bold));
            auto text = area.reduced (16, 0).withTrimmedRight (90); // a destra: ON/OFF e apri
            g.drawText (String::fromUTF8 (titles[i]), text, Justification::centredLeft);
        }
    }

    if (engine.getNumSlots() == (reviveSlot() >= 0 ? 1 : 0))
    {
        g.setColour (Palette::muted);
        g.setFont (ui (14.0f));
        g.drawFittedText ("Nessun plug-in in catena.\nPremi \"+ Aggiungi plug-in\" e scegli, ad esempio, RX 11 Voice De-noise e RX 11 De-reverb.",
                          viewport.getBounds().reduced (30), Justification::centred, 3);
    }
}

void MainComponent::resized()
{
    auto r = getLocalBounds().reduced (20);

    auto top = r.removeFromTop (40);
    titleLabel.setBounds (top.removeFromLeft (190));
    versionLabel.setBounds (top.removeFromLeft (80).withTrimmedTop (12));
    quitButton.setBounds (top.removeFromRight (80).reduced (0, 5));
    top.removeFromRight (8);
    presetButton.setBounds (top.removeFromRight (100).reduced (0, 5));
    top.removeFromRight (8);
    matchMicButton.setBounds (top.removeFromRight (100).reduced (0, 5));
    top.removeFromRight (12);
    latencyLabel.setBounds (top);
    r.removeFromTop (10);

    // Una sezione ridotta occupa solo una barra; i suoi controlli si dispongono lo stesso, ma fuori dallo schermo
    // (parkedY), e più sotto vengono nascosti.
    constexpr int bar = 30, parkedY = -100000;
    auto section = [&] (Section id, int height)
    {
        sectionBox[id] = r.removeFromTop (collapsed[id] ? bar : height);
        return collapsed[id] ? Rectangle<int> (sectionBox[id].getX(), parkedY, sectionBox[id].getWidth(), height) : sectionBox[id];
    };

    // Dispositivi + manopole
    devicesArea = section (secDevices, 262);
    {
        auto d = devicesArea.reduced (16, 12);
        const int gap = 16;
        const int colW = (d.getWidth() - 2 * gap) / 3;

        auto layoutColumn = [&] (Label& header, Component& row1, Component* row2, bool split,
                                 KnobSlider& knob, Label& title, Label& body)
        {
            auto col = d.removeFromLeft (colW);
            d.removeFromLeft (gap);
            header.setBounds (col.removeFromTop (16));
            col.removeFromTop (4);
            row1.setBounds (col.removeFromTop (28));
            col.removeFromTop (6);
            auto second = col.removeFromTop (28);
            if (split)
            {
                srCombo.setBounds (second.removeFromLeft (second.getWidth() / 2 - 3));
                second.removeFromLeft (6);
                bufCombo.setBounds (second);
            }
            else if (row2 != nullptr)
            {
                row2->setBounds (second);
            }
            col.removeFromTop (10);
            auto k = col.removeFromTop (150);
            knob.setBounds (k.removeFromLeft (126));
            k.removeFromLeft (8);
            title.setBounds (k.removeFromTop (20));
            body.setBounds (k);
        };

        layoutColumn (inHeader, inCombo, &inChanCombo, false, inGain, inTitle, inBody);
        layoutColumn (outHeader, outCombo, nullptr, true, outGain, outTitle, outBody);
        layoutColumn (monHeader, monCombo, &diagLabel, false, monGain, monTitle, monBody);
    }
    r.removeFromTop (10);

    // Sezioni: ingresso, livelli e loudness (da tenere d'occhio), poi la catena nell'ordine del segnale: Audio Cleaner, equalizzatore, compressore
    // Livelli + loudness
    {
        // un solo riquadro: livelli di picco a sinistra, loudness a destra
        auto row = section (secLevels, 164);
        metersArea = row.removeFromLeft (320);
        loudArea = row;

        auto m = metersArea.reduced (16, 12);
        meterHeader.setBounds (m.removeFromTop (16));
        m.removeFromTop (10);
        auto a = m.removeFromTop (22);
        inMeterLabel.setBounds (a.removeFromLeft (40));
        inMeter.setBounds (a.reduced (0, 3));
        m.removeFromTop (6);
        auto b = m.removeFromTop (22);
        outMeterLabel.setBounds (b.removeFromLeft (40));
        outMeter.setBounds (b.reduced (0, 3));
        m.removeFromTop (12);
        meterHint.setBounds (m);

        auto l = loudArea.reduced (16, 12);
        loudHeader.setBounds (l.removeFromTop (16).withTrimmedRight (26)); // in alto a destra c'è il pulsante della sezione
        l.removeFromTop (6);
        auto row1 = l.removeFromTop (28);
        resetLoudButton.setBounds (row1.removeFromRight (120));
        row1.removeFromRight (8);
        autoButton.setBounds (row1.removeFromRight (110));
        row1.removeFromRight (8);
        stdCombo.setBounds (row1);
        l.removeFromTop (6);
        stdInfo.setBounds (l.removeFromTop (34));
        l.removeFromTop (6);

        const int cw = l.getWidth() / 5;
        for (auto* ro : { &momRead, &shortRead, &intRead, &peakRead, &gainRead })
        {
            auto c = l.removeFromLeft (cw);
            ro->caption.setBounds (c.removeFromTop (14));
            ro->value.setBounds (c);
        }
    }
    r.removeFromTop (10);

    // Audio Cleaner: acceso/spento e impostazioni
    reviveArea = section (secRevive, 62);
    {
        auto o = reviveArea.reduced (16, 8);
        reviveHeader.setBounds (o.removeFromTop (18).withWidth (460));
        reviveButton.setBounds (reviveArea.getRight() - 84, reviveArea.getY() + 6, 46, 18); // come ON/OFF delle barre
        o.removeFromTop (6);
        reviveSettingsButton.setBounds (o.removeFromLeft (120));
        o.removeFromLeft (12);
        reviveInfo.setBounds (o);
    }
    r.removeFromTop (10);

    // Equalizzatore a tre bande (a sinistra) e forma d'onda con comandi di ascolto (a destra)
    restoreArea = section (secEq, 442);
    {
        auto d = restoreArea.reduced (16, 12);
        const int gap = 16;
        eqGraph.setBounds (d.removeFromBottom (200));
        d.removeFromBottom (10);

        auto eqCol = d.removeFromLeft (390);
        d.removeFromLeft (gap);
        {
            auto row = eqCol.removeFromTop (28);
            eqButton.setBounds (row.removeFromLeft (150));
            row.removeFromLeft (10);
            eqVoiceCombo.setBounds (row.removeFromLeft (200));
        }
        eqCol.removeFromTop (6);
        eqHint.setBounds (eqCol.removeFromTop (34));
        eqCol.removeFromTop (4);
        for (auto& l : eqBandLabels)
            l.setBounds (eqCol.removeFromTop (20));

        auto head = d.removeFromTop (28);
        head.removeFromRight (22); // posto del pulsante della sezione
        waveOpenButton.setBounds (head.removeFromRight (110));
        head.removeFromRight (8);
        waveFitButton.setBounds (head.removeFromRight (100));
        waveTitle.setBounds (head);
        d.removeFromTop (4);
        waveInfo.setBounds (d.removeFromTop (18));
        d.removeFromTop (6);

        auto transport = d.removeFromBottom (28);
        d.removeFromBottom (6);
        waveView.setBounds (d);

        playButton.setBounds (transport.removeFromLeft (66));
        transport.removeFromLeft (6);
        stopButton.setBounds (transport.removeFromLeft (52));
        transport.removeFromLeft (6);
        backButton.setBounds (transport.removeFromLeft (48));
        transport.removeFromLeft (6);
        fwdButton.setBounds (transport.removeFromLeft (48));
        transport.removeFromLeft (6);
        loopButton.setBounds (transport.removeFromLeft (62));
        transport.removeFromLeft (10);
        playTime.setBounds (transport.removeFromLeft (84));
        transport.removeFromLeft (6);
        playVolume.setBounds (transport);
    }
    r.removeFromTop (10);

    // Preset di base (a sinistra) e compressore (a destra)
    dynArea = section (secDynamics, 200);
    {
        auto d = dynArea.reduced (16, 12);
        auto left = d.removeFromLeft (400);
        d.removeFromLeft (16);
        dynHeader.setBounds (left.removeFromTop (18));
        left.removeFromTop (6);
        presetCombo.setBounds (left.removeFromTop (28));
        left.removeFromTop (8);
        presetInfo.setBounds (left);

        compButton.setBounds (d.removeFromTop (28).removeFromLeft (170));
        d.removeFromTop (6);
        const int kw = d.getWidth() / 3;
        for (auto [cap, knob] : { std::pair<Label*, KnobSlider*> { &compThrCap, &compThr },
                                  std::pair<Label*, KnobSlider*> { &compRatioCap, &compRatioKnob },
                                  std::pair<Label*, KnobSlider*> { &compMakeupCap, &compMakeup } })
        {
            auto cell = d.removeFromLeft (kw);
            cap->setBounds (cell.removeFromTop (18));
            knob->setBounds (cell);
        }
    }
    r.removeFromTop (10);

    // File ottimizzati con Match Mic: scelta, ascolto (forma d'onda qui sopra) e salvataggio
    optArea = section (secOptimized, 62);
    {
        auto o = optArea.reduced (16, 8);
        auto top = o.removeFromTop (18);
        optHeader.setBounds (top.removeFromLeft (360));
        optInfo.setBounds (top.withTrimmedRight (26));
        o.removeFromTop (6);
        optSaveButton.setBounds (o.removeFromRight (230));
        o.removeFromRight (10);
        listenButton.setBounds (o.removeFromRight (230));
        o.removeFromRight (10);
        optCombo.setBounds (o);
    }
    r.removeFromTop (10);

    // Barra inferiore: cartella di registrazione + comandi
    auto bottom = r.removeFromBottom (80);
    r.removeFromBottom (10);
    {
        auto rowA = bottom.removeFromTop (30);
        changeFolderButton.setBounds (rowA.removeFromRight (160).reduced (0, 1));
        rowA.removeFromRight (8);
        revealFolderButton.setBounds (rowA.removeFromRight (80).reduced (0, 1));
        rowA.removeFromRight (10);
        recFolderLabel.setBounds (rowA);
        bottom.removeFromTop (6);

        bypassButton.setBounds (bottom.removeFromLeft (130));
        bottom.removeFromLeft (14);
        recButton.setBounds (bottom.removeFromRight (130));
        timeLabel.setBounds (bottom.removeFromRight (90));
        statusLabel.setBounds (bottom);
    }

    // Catena
    sectionBox[secChain] = collapsed[secChain] ? r.withHeight (bar) : r;
    chainArea = collapsed[secChain] ? r.withY (parkedY).withHeight (212) : r;
    {
        auto c = chainArea.reduced (16, 12);
        auto head = c.removeFromTop (30);
        chainHeader.setBounds (head.removeFromLeft (440));
        head.removeFromRight (26); // posto del pulsante della sezione
        addButton.setBounds (head.removeFromRight (180));
        c.removeFromTop (8);
        viewport.setBounds (c);
    }
    layoutChain();

    // pulsanti delle sezioni e controlli nascosti per le sezioni ridotte
    for (int i = 0; i < numSections; ++i)
    {
        auto* b = collapseButtons[i];
        b->setBounds (sectionBox[i].getRight() - 30, sectionBox[i].getY() + 6, 22, 18);
        b->toFront (false); // sopra ai pannelli della sezione 
        b->setButtonText (collapsed[i] ? "+" : String::fromUTF8 ("\xe2\x80\x93"));
        b->setTooltip (collapsed[i] ? String::fromUTF8 ("Apri la sezione") : String::fromUTF8 ("Riduci la sezione a una barra"));
        powerButtons[i]->setBounds (sectionBox[i].getRight() - 84, sectionBox[i].getY() + 6, 46, 18);
        powerButtons[i]->toFront (false);
    }
    for (auto* child : getChildren())
        if (child != &tooltipWindow && ! collapseButtons.contains (dynamic_cast<TextButton*> (child))
            && ! powerButtons.contains (dynamic_cast<TextButton*> (child)))
            child->setVisible (child->getBottom() > parkedY / 2);
    updatePowerButtons();

    repaint();
}

void MainComponent::layoutChain()
{
    const int width = jmax (100, viewport.getMaximumVisibleWidth());
    const int rowH = 58, gap = 8;
    chainContent.setSize (width, jmax (viewport.getHeight(), rows.size() * (rowH + gap)));
    for (int i = 0; i < rows.size(); ++i)
        rows[i]->setBounds (0, i * (rowH + gap), width, rowH);
}

//==============================================================================
void MainComponent::setStatus (const String& text, Colour colour)
{
    statusLabel.setColour (Label::textColourId, colour);
    statusLabel.setText (text, dontSendNotification);
}

void MainComponent::refreshDevices()
{
    const auto ins = engine.getInputDevices();
    const auto outs = engine.getOutputDevices();

    inCombo.clear (dontSendNotification);
    for (int i = 0; i < ins.size(); ++i)
        inCombo.addItem (ins[i], i + 1);
    inCombo.setText (engine.getInputName(), dontSendNotification);

    outCombo.clear (dontSendNotification);
    for (int i = 0; i < outs.size(); ++i)
        outCombo.addItem (outs[i], i + 1);
    outCombo.setText (engine.getOutputName(), dontSendNotification);

    monCombo.clear (dontSendNotification);
    monCombo.addItem ("Nessuno (spento)", 1);
    for (int i = 0; i < outs.size(); ++i)
        monCombo.addItem (outs[i], i + 2);
    for (int i = 0; i < outs.size(); ++i)
        if (outs[i] == engine.getOutputName())
            monCombo.setItemEnabled (i + 2, false);
    monCombo.setText (engine.getMonitorName().isEmpty() ? String ("Nessuno (spento)") : engine.getMonitorName(),
                      dontSendNotification);

    const double sr = engine.getSampleRate();
    srCombo.setSelectedId (std::abs (sr - 44100.0) < 1.0 ? 1 : std::abs (sr - 96000.0) < 1.0 ? 3 : 2, dontSendNotification);
    bufCombo.setSelectedId (engine.getBlockSize(), dontSendNotification);

    inChanCombo.clear (dontSendNotification);
    const int n = engine.getNumInputChannels();
    for (int i = 0; i < n; ++i)
        inChanCombo.addItem ("Canale " + String (i + 1), i + 1);
    if (n > 1)
        inChanCombo.addItem ("Somma di tutti i canali", 100);
    const int ch = engine.inputChannel.load();
    inChanCombo.setSelectedId (ch < 0 ? 100 : jlimit (1, jmax (1, n), ch + 1), dontSendNotification);

    inGain.setValue (Decibels::gainToDecibels (engine.inputGain.load(), -60.0f), dontSendNotification);
    outGain.setValue (Decibels::gainToDecibels (engine.outputGain.load(), -60.0f), dontSendNotification);
    monGain.setValue (Decibels::gainToDecibels (engine.getMonitorGain(), -48.0f), dontSendNotification);
    for (auto* k : { &inGain, &outGain, &monGain })
        k->updateText();
    bypassButton.setToggleState (engine.bypass.load(), dontSendNotification);
    syncDynamicsUi();
    updateListenButton();
}

// Riporta sull'interfaccia equalizzatore, compressore e standard di loudness (dopo un preset o una sessione caricata).
void MainComponent::syncDynamicsUi()
{
    eqButton.setToggleState (engine.isEqEnabled(), dontSendNotification);
    updateEqLabels();
    eqGraph.repaint();

    compButton.setToggleState (engine.isCompEnabled(), dontSendNotification);
    compThr.setValue ((double) engine.getCompThresholdDb(), dontSendNotification);
    compRatioKnob.setValue ((double) engine.getCompRatio(), dontSendNotification);
    compMakeup.setValue ((double) engine.getCompMakeupDb(), dontSendNotification);
    for (auto* k : { &compThr, &compRatioKnob, &compMakeup })
        k->updateText();

    stdCombo.setSelectedId (engine.standardIndex.load() + 1, dontSendNotification);
    autoButton.setToggleState (engine.autoLevel.load(), dontSendNotification);
    updateStandardUi();

}

void MainComponent::updateStandardUi()
{
    const int idx = engine.standardIndex.load();
    const auto& standards = Loudness::standards();
    const bool active = idx > 0 && idx < (int) standards.size();

    autoButton.setEnabled (active);
    if (active)
        stdInfo.setText (String::fromUTF8 (standards[(size_t) idx].detail), dontSendNotification);
    else
        stdInfo.setText (String::fromUTF8 (standards[0].detail), dontSendNotification);
}

void MainComponent::updateFolderLabel()
{
    recFolderLabel.setText ("Le registrazioni vengono salvate in:  " + shortPath (recFolder), dontSendNotification);
    recFolderLabel.setTooltip (recFolder.getFullPathName());
}

void MainComponent::refreshChain()
{
    rows.clear();
    for (int i = 0; i < engine.getNumSlots(); ++i)
        if (i != reviveSlot()) // Audio Cleaner ha la sua sezione
            chainContent.addAndMakeVisible (rows.add (new SlotRow (*this, i)));
    layoutChain();

    if (! cleanerDefaultsSet && reviveSlot() >= 0) // la prima volta: taglio massimo
    {
        applyCleanerDefaults (*engine.getSlot (reviveSlot())->plugin);
        cleanerDefaultsSet = true;
        saveSettings();
        saveSession();
    }
    updateReviveUi();
    repaint();
}

void MainComponent::applyDevices()
{
    const double sr = srCombo.getSelectedId() == 1 ? 44100.0 : srCombo.getSelectedId() == 3 ? 96000.0 : 48000.0;
    const int bs = bufCombo.getSelectedId() > 0 ? bufCombo.getSelectedId() : 256;

    const auto error = engine.applyMainSetup (inCombo.getText(), outCombo.getText(), sr, bs);
    refreshDevices();

    if (error.isNotEmpty())
        setStatus (error, Palette::danger);
    else if (isVirtualCable (inCombo.getText()))
        setStatus (String::fromUTF8 ("Attenzione: l'ingresso è " VC_CABLE ", questo crea un loop. Scegli il microfono reale."), Palette::warn);
    else
        setStatus ("Audio attivo: " + inCombo.getText() + String::fromUTF8 ("  →  ") + outCombo.getText() + String::fromUTF8 ("  ·  ")
                   + String (engine.getSampleRate() / 1000.0, 1) + " kHz", Palette::accent);

    saveSession();
}

//==============================================================================
void MainComponent::updateLoudnessReadouts()
{
    const auto& m = engine.getLoudnessMeter();
    const int idx = engine.standardIndex.load();
    const auto& standards = Loudness::standards();
    const bool active = idx > 0 && idx < (int) standards.size();

    momRead.value.setText (formatDb (m.momentary.load()), dontSendNotification);
    shortRead.value.setText (formatDb (m.shortTerm.load()), dontSendNotification);

    const double integrated = m.integrated.load();
    intRead.value.setText (formatDb (integrated), dontSendNotification);

    Colour intColour = Palette::text;
    if (active && integrated > -69.9)
    {
        const double diff = std::abs (integrated - standards[(size_t) idx].target);
        intColour = diff <= 1.0 ? Palette::accent : diff <= 2.0 ? Palette::warn : Palette::danger;
    }
    intRead.value.setColour (Label::textColourId, intColour);

    const float pk = m.peak.load();
    const double pkDb = pk > 0.0f ? (double) Decibels::gainToDecibels (pk, -100.0f) : -100.0;
    peakRead.value.setText (formatDb (pkDb), dontSendNotification);
    peakRead.value.setColour (Label::textColourId,
                              (active && pkDb > standards[(size_t) idx].ceiling) || pkDb > -0.1 ? Palette::danger : Palette::text);

    if (active && engine.autoLevel.load())
        gainRead.value.setText (formatDb (engine.getAutoGainDb(), true).replace ("--.-", "0.0"), dontSendNotification);
    else
        gainRead.value.setText ("off", dontSendNotification);
    gainRead.value.setColour (Label::textColourId, active && engine.autoLevel.load() ? Palette::text : Palette::muted);
}

void MainComponent::timerCallback()
{
    updateTransport();

    if (eqGraph.isShowing())
        eqGraph.update();

    int on = 0; // ridisegna le barre ridotte quando una sezione si accende o si spegne (preset, sessione, Match Mic)
    for (int i = 0; i < numSections; ++i)
        on |= ((sectionOn (i) ? 1 : 0) << i) | ((sectionCanToggle (i) ? 1 : 0) << (i + 8));
    if (on != shownOn)
    {
        shownOn = on;
        updatePowerButtons();
        updateReviveUi();
        repaint();
    }

    inMeter.setLevel (engine.inPeak.exchange (0.0f));
    outMeter.setLevel (engine.outPeak.exchange (0.0f));

    if (engine.isRecording())
    {
        const int secs = (int) ((Time::getMillisecondCounter() - recordStart) / 1000);
        timeLabel.setText (String::formatted ("%02d:%02d", secs / 60, secs % 60), dontSendNotification);
    }

    if (++ticks % 3 == 0)
    {
        updateLoudnessReadouts();
        if (engine.isRecording())
        {
            waveView.repaint();
            updateWaveInfo();
        }
    }

    if (ticks % 15 == 0)
    {
        updateDiagnostics();
        const double latMs = engine.getLatencyMs();
        latencyLabel.setText ("Latenza stimata  " + (latMs >= 1000.0 ? String (latMs / 1000.0, 1) + " s" : String (latMs, 1) + " ms"), dontSendNotification);
    }
}

void MainComponent::updateDiagnostics()
{
    const auto systemOutput = AudioEngine::getSystemDefaultOutputName();
    const int xruns = engine.getXRunCount();

    String text = String::fromUTF8 ("Percorso audio regolare");
    Colour colour = Palette::muted;

    if (systemOutput.isNotEmpty() && systemOutput == engine.getOutputName())
    {
        text = String::fromUTF8 ("Attenzione: ") + systemOutput
               + String::fromUTF8 (" è anche l'uscita predefinita del Mac: l'audio delle altre app entra nella voce.");
        colour = Palette::warn;
    }
    // Il contatore e' cumulativo: segnala solo le interruzioni nuove, avvenute mentre l'app lavora.
    const auto now = Time::getMillisecondCounter();
    if (lastXruns >= 0 && xruns > lastXruns)
        lastXrunTime = now;
    lastXruns = xruns;

    if (lastXrunTime != 0 && now - lastXrunTime < 15000)
    {
        text = String::fromUTF8 ("Interruzioni audio in corso (totale ") + String (xruns) + String::fromUTF8 ("). Aumenta il buffer.");
        colour = Palette::danger;
    }

    diagLabel.setText (text, dontSendNotification);
    diagLabel.setColour (Label::textColourId, colour);
}

//==============================================================================
void MainComponent::showPicker()
{
    auto* picker = new PluginPicker (PluginPicker::findInstalledVST3(),
        [safe = WeakReference<MainComponent> (this)] (File f)
        {
            MessageManager::callAsync ([safe, f]
            {
                if (safe != nullptr)
                    safe->loadPluginFile (f);
            });
        });
    picker->setSize (520, 580);

    DialogWindow::LaunchOptions o;
    o.content.setOwned (picker);
    o.dialogTitle = "Aggiungi plug-in VST3";
    o.dialogBackgroundColour = Palette::background;
    o.componentToCentreAround = this;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.launchAsync();
}

void MainComponent::loadPluginFile (const File& file)
{
    setStatus ("Carico " + file.getFileNameWithoutExtension() + String::fromUTF8 ("…"), Palette::muted);

    OwnedArray<PluginDescription> found;
    for (int i = 0; i < engine.formatManager.getNumFormats(); ++i)
    {
        auto* format = engine.formatManager.getFormat (i);
        if (format->fileMightContainThisPluginType (file.getFullPathName()))
            format->findAllTypesForFile (found, file.getFullPathName());
    }

    if (found.isEmpty())
    {
        setStatus ("Impossibile leggere " + file.getFileNameWithoutExtension() + ": plug-in non valido o non compatibile.",
                   Palette::danger);
        return;
    }

    auto add = [safe = WeakReference<MainComponent> (this)] (PluginDescription desc)
    {
        if (safe == nullptr)
            return;
        safe->engine.addPlugin (desc, [safe, desc] (const String& error)
        {
            if (safe == nullptr)
                return;
            if (error.isNotEmpty())
                safe->setStatus ("Errore su " + desc.name + ": " + error, Palette::danger);
            else
                safe->setStatus (desc.name + " aggiunto alla catena", Palette::accent);
        });
    };

    if (found.size() == 1)
    {
        add (*found[0]);
        return;
    }

    PopupMenu menu;
    Array<PluginDescription> descs;
    for (auto* d : found)
    {
        descs.add (*d);
        menu.addItem (descs.size(), d->name);
    }
    menu.showMenuAsync (PopupMenu::Options().withTargetComponent (&addButton), [descs, add] (int result)
    {
        if (result > 0)
            add (descs[result - 1]);
    });
}

void MainComponent::openEditor (int slotIndex)
{
    auto* slot = engine.getSlot (slotIndex);
    if (slot == nullptr)
        return;

    auto* plugin = slot->plugin.get();
    for (auto* w : windows)
        if (w->getPlugin() == plugin)
        {
            w->toFront (true);
            return;
        }

    windows.add (new PluginWindow (*plugin, [safe = WeakReference<MainComponent> (this)] (PluginWindow* w)
    {
        MessageManager::callAsync ([safe, w]
        {
            if (safe != nullptr)
                safe->windows.removeObject (w);
        });
    }));
}

void MainComponent::removeSlot (int slotIndex)
{
    if (auto* slot = engine.getSlot (slotIndex))
        for (int i = windows.size(); --i >= 0;)
            if (windows[i]->getPlugin() == slot->plugin.get())
                windows.remove (i);

    engine.removeSlot (slotIndex);
}

void MainComponent::closeAllEditors() { windows.clear(); }

//==============================================================================
void MainComponent::toggleRecording()
{
    if (engine.isRecording())
    {
        engine.stopRecording();
        updateWaveInfo();
        waveView.repaint();
        setWaveFile (currentRecording);
        recButton.setToggleState (false, dontSendNotification);
        recButton.setButtonText ("REC");
        setStatus ("Registrazione salvata: " + shortPath (currentRecording), Palette::accent);
        return;
    }

    if (! recFolder.createDirectory().wasOk())
    {
        setStatus ("Impossibile usare la cartella " + shortPath (recFolder) + ": sceglierne un'altra.", Palette::danger);
        return;
    }

    currentRecording = recFolder.getChildFile ("Registrazione " + Time::getCurrentTime().formatted ("%Y-%m-%d %H-%M-%S") + ".wav");

    if (engine.startRecording (currentRecording))
    {
        player.unload();
        waveFile = File();
        waveView.setSource (&engine.getRecordingPeaks());
        waveName = currentRecording.getFileName();
        updateWaveInfo();
        engine.resetLoudness();
        recordStart = Time::getMillisecondCounter();
        recButton.setToggleState (true, dontSendNotification);
        recButton.setButtonText ("STOP");
        setStatus (String::fromUTF8 ("Registrazione in corso…"), Palette::danger);
    }
    else
    {
        setStatus ("Impossibile creare il file in " + shortPath (recFolder), Palette::danger);
    }
}

void MainComponent::chooseRecordingFolder()
{
    chooser = std::make_unique<FileChooser> ("Scegli la cartella dove salvare le registrazioni",
                                             recFolder.isDirectory() ? recFolder : File::getSpecialLocation (File::userMusicDirectory));
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                          [safe = WeakReference<MainComponent> (this)] (const FileChooser& fc)
    {
        const auto dir = fc.getResult();
        if (safe == nullptr || ! dir.isDirectory())
            return;
        safe->recFolder = dir;
        safe->saveSettings();
        safe->updateFolderLabel();
        safe->setStatus ("Le prossime registrazioni andranno in " + shortPath (dir), Palette::accent);
    });
}

void MainComponent::showPresetMenu()
{
    PopupMenu m;
    m.addItem (1, String::fromUTF8 ("Salva preset…"));
    m.addItem (2, String::fromUTF8 ("Carica preset…"));
    m.addSeparator();
    m.addItem (3, "Mostra cartella preset");
    m.addItem (4, "Mostra cartella registrazioni");
    m.addSeparator();
    m.addItem (5, "Svuota la catena");

    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&presetButton), [this, safe = WeakReference<MainComponent> (this)] (int result)
    {
        if (safe == nullptr)
            return;

        switch (result)
        {
            case 1:
            {
                presetFolder().createDirectory();
                chooser = std::make_unique<FileChooser> ("Salva preset", presetFolder().getChildFile ("Il mio preset.vcpreset"), "*.vcpreset");
                chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles
                                          | FileBrowserComponent::warnAboutOverwriting,
                                      [safe] (const FileChooser& fc)
                {
                    auto f = fc.getResult();
                    if (safe == nullptr || f == File())
                        return;
                    f = f.withFileExtension ("vcpreset");
                    if (auto xml = safe->engine.createStateXml())
                        xml->writeTo (f);
                    safe->setStatus ("Preset salvato: " + f.getFileName(), Palette::accent);
                });
                break;
            }
            case 2:
            {
                presetFolder().createDirectory();
                chooser = std::make_unique<FileChooser> ("Carica preset", presetFolder(), "*.vcpreset");
                chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                                      [safe] (const FileChooser& fc)
                {
                    auto f = fc.getResult();
                    if (safe != nullptr && f.existsAsFile())
                        safe->restoreFrom (f);
                });
                break;
            }
            case 3: presetFolder().createDirectory(); presetFolder().revealToUser(); break;
            case 4: recFolder.createDirectory(); recFolder.revealToUser(); break;
            case 5: closeAllEditors(); engine.clearChain(); refreshChain(); saveSession(); break;
            default: break;
        }
    });
}

void MainComponent::loadSettings()
{
    recFolder = defaultRecordingFolder();
    if (auto xml = parseXML (settingsFile()))
    {
        const File f (xml->getStringAttribute ("recordFolder"));
        if (f != File() && f.isDirectory())
            recFolder = f;
        listenDevice = xml->getStringAttribute ("listenDevice");
        cleanerDefaultsSet = xml->getBoolAttribute ("cleanerDefaults", false);
        const auto shut = StringArray::fromTokens (xml->getStringAttribute ("collapsed"), ",", {});
        for (int i = 0; i < numSections; ++i)
            collapsed[i] = shut.contains (String (i));
    }
}

void MainComponent::saveSettings() const
{
    dataFolder().createDirectory();
    XmlElement xml ("Settings");
    xml.setAttribute ("recordFolder", recFolder.getFullPathName());
    xml.setAttribute ("listenDevice", listenDevice);
    xml.setAttribute ("cleanerDefaults", cleanerDefaultsSet);
    StringArray shut;
    for (int i = 0; i < numSections; ++i)
        if (collapsed[i])
            shut.add (String (i));
    xml.setAttribute ("collapsed", shut.joinIntoString (","));
    xml.writeTo (settingsFile());
}

void MainComponent::saveSession()
{
    if (restoring)
        return;
    dataFolder().createDirectory();
    if (auto xml = engine.createStateXml())
        xml->writeTo (sessionFile());
}

void MainComponent::restoreFrom (const File& file)
{
    auto xml = parseXML (file);
    if (xml == nullptr || xml->getTagName() != "VoiceCleaner")
    {
        setStatus ("File preset non valido", Palette::danger);
        if (file == sessionFile())
            applyDevices();
        return;
    }

    const bool monitorClash = xml->getStringAttribute ("monitor").isNotEmpty()
                              && xml->getStringAttribute ("monitor") == xml->getStringAttribute ("output");

    closeAllEditors();
    restoring = true;
    setStatus (String::fromUTF8 ("Carico la sessione…"), Palette::muted);

    engine.restoreState (*xml, [safe = WeakReference<MainComponent> (this), monitorClash]
    {
        if (safe == nullptr)
            return;
        safe->restoring = false;
        safe->refreshDevices();
        safe->refreshChain();
        safe->saveSession();
        if (monitorClash)
        {
            safe->setStatus (String::fromUTF8 ("Monitor disattivato: usava lo stesso dispositivo dell'uscita e causava il suono metallico. "
                                               "Per ascoltarti scegli le cuffie."), Palette::warn);
            return;
        }
        safe->setStatus ("Audio attivo: " + safe->engine.getInputName() + String::fromUTF8 ("  →  ") + safe->engine.getOutputName(), Palette::accent);
    });
}

//== Audio Cleaner (dxRevive Pro di Accentize, installato a parte) ================================================================

// Il motore di Audio Cleaner: il plug-in VST3 dove lo installa Accentize (cartelle VST3 standard di Mac e Windows).
static File findReviveFile()
{
    VST3PluginFormat vst3;
    const auto folders = vst3.getDefaultLocationsToSearch();
    for (int i = 0; i < folders.getNumPaths(); ++i)
        for (auto& f : folders[i].findChildFiles (File::findFilesAndDirectories, false, "*dxRevivePro*.vst3"))
            return f;
    return {};
}

int MainComponent::reviveSlot() const
{
    for (int i = 0; i < engine.getNumSlots(); ++i)
        if (engine.getSlot (i)->cleaner)
            return i;
    return -1;
}

// Acceso: se non è già nella catena lo carica e lo mette per primo. Spento: resta caricato ma escluso.
void MainComponent::setReviveOn (bool on)
{
    if (const int idx = reviveSlot(); idx >= 0)
    {
        engine.getSlot (idx)->enabled = on;
        if (on && engine.bypass.load()) // col BYPASS acceso non si sentirebbe
        {
            engine.bypass = false;
            bypassButton.setToggleState (false, dontSendNotification);
        }
        refreshChain();
        saveSession();
        return;
    }
    if (! on || reviveLoading)
        return;

    OwnedArray<PluginDescription> found;
    VST3PluginFormat vst3;
    if (reviveFile.exists())
        vst3.findAllTypesForFile (found, reviveFile.getFullPathName());
    if (found.isEmpty())
    {
        setStatus (String::fromUTF8 ("Audio Cleaner non è disponibile su questo computer."), Palette::danger);
        updateReviveUi();
        return;
    }

    reviveLoading = true;
    updateReviveUi();
    engine.addPlugin (*found[0], [safe = WeakReference<MainComponent> (this)] (const String& error)
    {
        if (safe == nullptr)
            return;
        safe->reviveLoading = false;
        if (error.isNotEmpty())
            safe->setStatus ("Audio Cleaner: " + error, Palette::danger);
        else
        {
            for (int i = safe->engine.getNumSlots() - 1; i > 0; --i) // dall'ultimo posto al primo
                safe->engine.moveSlot (i, -1);
            applyCleanerDefaults (*safe->engine.getSlot (0)->plugin);
        }
        safe->updateReviveUi();
    });
}

void MainComponent::updateReviveUi()
{
    const int idx = reviveSlot();
    const bool on = sectionOn (secRevive);
    reviveButton.setToggleState (on, dontSendNotification);
    reviveButton.setButtonText (reviveLoading ? String::fromUTF8 ("…") : on ? "ON" : "OFF");
    reviveButton.setEnabled (idx >= 0 || reviveFile.exists());
    reviveSettingsButton.setEnabled (idx >= 0 && ! reviveLoading);

    String info;
    if (reviveLoading)
        info = String::fromUTF8 ("Avvio di Audio Cleaner…");
    else if (idx >= 0 && on)
        info = "Acceso, per primo sul microfono. Latenza " + String (engine.getSlot (idx)->plugin->getLatencySamples() * 1000.0 / jmax (1.0, engine.getSampleRate()), 1)
               + " ms.";
    else if (idx >= 0)
        info = engine.bypass.load() && engine.getSlot (idx)->enabled.load() ? "Escluso dal BYPASS." : "Spento.";
    else if (reviveFile.exists())
        info = "Spento.";
    else
        info = String::fromUTF8 ("Non disponibile su questo computer: manca il motore di pulizia.");
    reviveInfo.setText (info, dontSendNotification);
    reviveInfo.setColour (Label::textColourId, on ? Palette::accent : Palette::muted);
}

// Impostazioni di Audio Cleaner con controlli nostri: i parametri che il plug-in mette a disposizione di chi lo ospita.
class CleanerSettings : public Component
{
public:
    CleanerSettings (AudioPluginInstance& p, std::function<void()> changed) : onChanged (std::move (changed))
    {
        for (auto* q : p.getParameters())
        {
            const auto n = q->getName (64);
            if (n == "Algorithm")        algo = q;
            else if (n == "Mix")         mix = q;
            else if (n == "Input Gain")  inGain = q;
            else if (n == "Output Gain") outGain = q;
        }

        title.setText (String::fromUTF8 ("AUDIO CLEANER  -  impostazioni"), dontSendNotification);
        title.setFont (ui (12.0f, Font::bold));
        title.setColour (Label::textColourId, Palette::muted);
        addAndMakeVisible (title);

        caption (algoCap, "ALGORITMO");
        if (algo != nullptr)
        {
            // nomi nostri, nell'ordine degli algoritmi del motore (il primo è il più forte)
            static const char* const names[] { "Neurale", "Neurale 2", "Neurale 3", "Carattere", "Naturale 2", "Naturale", "Solo EQ" };
            static const char* const hints[] { "pulizia più forte", "forte", "forte, più morbida", "conserva il carattere della voce",
                                               "naturale", "il più naturale", "solo timbro" };
            const int steps = jmax (2, algo->getNumSteps());
            for (int i = 0; i < 7; ++i)
                algorithm.addItem (String (names[i]) + String::fromUTF8 ("  –  ") + String::fromUTF8 (hints[i]), i + 1);
            algorithm.setSelectedId (roundToInt (algo->getValue() * (float) (steps - 1)) + 1, dontSendNotification);
            algorithm.onChange = [this, steps]
            {
                algo->setValueNotifyingHost ((float) (algorithm.getSelectedId() - 1) / (float) (steps - 1));
                onChanged();
            };
        }
        algorithm.setEnabled (algo != nullptr);
        addAndMakeVisible (algorithm);

        auto db = [] (const String& t) { const float v = t.getFloatValue(); return (v > 0.05f ? "+" : "") + String (v, 1) + " dB"; };
        knob (mixKnob, mixCap, String::fromUTF8 ("QUANTITÀ"), mix, [] (const String& t) { return String (roundToInt (t.getFloatValue())) + " %"; });
        knob (inKnob, inCap, "INGRESSO", inGain, db);
        knob (outKnob, outCap, "USCITA", outGain, db);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (14, 10);
        title.setBounds (r.removeFromTop (18));
        r.removeFromTop (6);
        auto row = r.removeFromTop (26);
        algoCap.setBounds (row.removeFromLeft (90));
        algorithm.setBounds (row);
        r.removeFromTop (10);
        const int w = r.getWidth() / 3;
        for (auto [k, cap] : { std::pair<Slider*, Label*> { &mixKnob, &mixCap }, { &inKnob, &inCap }, { &outKnob, &outCap } })
        {
            auto cell = r.removeFromLeft (w);
            cap->setBounds (cell.removeFromTop (16));
            k->setBounds (cell);
        }
    }

private:
    void caption (Label& l, const String& text)
    {
        l.setText (text, dontSendNotification);
        l.setFont (ui (11.0f, Font::bold));
        l.setColour (Label::textColourId, Palette::muted);
        l.setJustificationType (Justification::centredLeft);
        addAndMakeVisible (l);
    }

    void knob (Slider& s, Label& cap, const String& name, AudioProcessorParameter* q, std::function<String (const String&)> format)
    {
        caption (cap, name);
        cap.setJustificationType (Justification::centred);
        s.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
        s.setRotaryParameters (MathConstants<float>::pi * 1.25f, MathConstants<float>::pi * 2.75f, true);
        s.setTextBoxStyle (Slider::TextBoxBelow, true, 80, 20);
        s.setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
        s.setColour (Slider::textBoxTextColourId, Palette::text);
        s.setRange (0.0, 1.0, 0.0);
        s.setEnabled (q != nullptr);
        if (q != nullptr)
        {
            s.textFromValueFunction = [q, format] (double v) { return format (q->getText ((float) v, 32)); };
            s.setDoubleClickReturnValue (true, q->getDefaultValue());
            s.setValue (q->getValue(), dontSendNotification);
            s.onDragStart = [q] { q->beginChangeGesture(); };
            s.onValueChange = [q, &s] { q->setValueNotifyingHost ((float) s.getValue()); };
            s.onDragEnd = [this, q] { q->endChangeGesture(); onChanged(); };
        }
        s.updateText();
        addAndMakeVisible (s);
    }

    std::function<void()> onChanged;
    AudioProcessorParameter *algo = nullptr, *mix = nullptr, *inGain = nullptr, *outGain = nullptr;
    Label title, algoCap, mixCap, inCap, outCap;
    ComboBox algorithm;
    Slider mixKnob, inKnob, outKnob;
};

void MainComponent::openCleanerSettings()
{
    const int idx = reviveSlot();
    if (idx < 0)
        return;
    auto panel = std::make_unique<CleanerSettings> (*engine.getSlot (idx)->plugin,
                                                    [safe = WeakReference<MainComponent> (this)] { if (safe != nullptr) safe->saveSession(); });
    panel->setSize (480, 200);
    CallOutBox::launchAsynchronously (std::move (panel), reviveSettingsButton.getScreenBounds(), nullptr);
}

//==============================================================================
void EqGraph::update()
{
    engine.readEqInput (fftData.data(), size);
    float peak = 0.0f;
    for (int i = 0; i < size; ++i)
    {
        peak = jmax (peak, std::abs (fftData[(size_t) i]));
        fftData[(size_t) i] *= 0.5f - 0.5f * std::cos (MathConstants<float>::twoPi * (float) i / (float) size); // Hann
    }
    std::fill (fftData.begin() + size, fftData.end(), 0.0f);
    fft.performFrequencyOnlyForwardTransform (fftData.data());
    for (size_t k = 0; k < power.size(); ++k)
        power[k] = 0.75f * power[k] + 0.25f * fftData[k] * fftData[k]; // un po' di memoria, per non sfarfallare
    signal = peak > 1.0e-5f;
    repaint();
}

Colour EqGraph::bandColour (int band)
{
    static const Colour colours[Equalizer::numBands] { Colour (70, 130, 220), Colour (47, 190, 160), Colour (225, 170, 60),
                                                      Colour (220, 90, 110), Colour (165, 115, 225) };
    return colours[jlimit (0, Equalizer::numBands - 1, band)];
}

float EqGraph::xOf (double hz) const
{
    return (float) getWidth() * (float) jlimit (0.0, 1.0, std::log (hz / 20.0) / std::log (1000.0));
}
double EqGraph::hzAt (float x) const { return 20.0 * std::pow (1000.0, (double) (x / (float) jmax (1, getWidth()))); }
float EqGraph::yOf (double db) const { return (float) getHeight() * 0.5f - (float) (db / 15.0) * (float) getHeight() * 0.45f; } // ±15 dB
double EqGraph::dbAt (float y) const { return ((float) getHeight() * 0.5f - y) / ((float) getHeight() * 0.45f) * 15.0; }

Point<float> EqGraph::nodePosition (int band) const
{
    return { xOf (engine.getEqFreqHz (band)), yOf (engine.getEqGainDb (band)) };
}

int EqGraph::bandAt (Point<float> p) const
{
    int best = -1;
    float bestDistance = 16.0f; // raggio in cui si "prende" un punto
    for (int b = 0; b < Equalizer::numBands; ++b)
        if (const float d = nodePosition (b).getDistanceFrom (p); d < bestDistance)
        {
            best = b;
            bestDistance = d;
        }
    return best;
}

void EqGraph::mouseMove (const MouseEvent& e)
{
    const int b = bandAt (e.position);
    if (b != hover)
    {
        hover = b;
        setMouseCursor (b >= 0 ? MouseCursor::DraggingHandCursor : MouseCursor::NormalCursor);
        repaint();
    }
}

void EqGraph::mouseDown (const MouseEvent& e) { drag = bandAt (e.position); }

void EqGraph::mouseDrag (const MouseEvent& e)
{
    if (drag < 0)
        return;
    const float db = (float) std::round (jlimit (-12.0, 12.0, dbAt (e.position.y)) * 2.0) * 0.5f; // a mezzi dB
    engine.setEqGainDb (drag, db);
    engine.setEqFreqHz (drag, (float) hzAt (jlimit (0.0f, (float) getWidth(), e.position.x)));
    hover = drag;
    if (onEdit)
        onEdit();
    repaint();
}

void EqGraph::mouseUp (const MouseEvent&)
{
    if (drag >= 0 && onEditEnd)
        onEditEnd();
    drag = -1;
}

void EqGraph::mouseDoubleClick (const MouseEvent& e)
{
    if (const int b = bandAt (e.position); b >= 0)
    {
        engine.setEqGainDb (b, 0.0f);
        if (onEditEnd)
            onEditEnd();
        repaint();
    }
}

void EqGraph::paint (Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour (Colour (16, 18, 22));
    g.fillRoundedRectangle (r, 4.0f);

    const float mid = yOf (0.0);
    const auto ySpec = [&r] (float db) { return r.getBottom() - r.getHeight() * jlimit (0.0f, 1.0f, (db + 90.0f) / 90.0f); }; // -90..0 dB
    const auto& eq = engine.getEq();
    const bool on = engine.isEqEnabled();
    const int columns = jmax (2, (int) r.getWidth() / 2);

    // griglia
    g.setColour (Palette::line);
    for (double hz : { 100.0, 1000.0, 10000.0 })
        g.drawVerticalLine (roundToInt (xOf (hz)), r.getY(), r.getBottom());
    g.drawHorizontalLine (roundToInt (mid), r.getX(), r.getRight());
    g.setColour (Palette::line.withAlpha (0.45f));
    for (double db : { -12.0, -6.0, 6.0, 12.0 })
        g.drawHorizontalLine (roundToInt (yOf (db)), r.getX(), r.getRight());

    // campo d'azione di ogni banda, dal fondo come in AudioClean Pro: alto dove la banda agisce di più
    for (int b = 0; b < Equalizer::numBands; ++b)
    {
        const double f0 = engine.getEqFreqHz (b);
        Path area;
        area.startNewSubPath (r.getX(), r.getBottom());
        for (int i = 0; i <= columns; ++i)
        {
            const float x = r.getWidth() * (float) i / (float) columns;
            const float w = (float) jlimit (0.0, 1.0, eq.bandResponseDb (b, f0, 12.0, hzAt (x)) / 12.0);
            area.lineTo (x, r.getBottom() - r.getHeight() * 0.85f * w);
        }
        area.lineTo (r.getRight(), r.getBottom());
        area.closeSubPath();
        g.setColour (bandColour (b).withAlpha (on ? (b == hover ? 0.28f : 0.16f) : 0.06f));
        g.fillPath (area);
    }

    // quanto ogni banda alza o abbassa, dalla linea dello 0
    for (int b = 0; b < Equalizer::numBands; ++b)
    {
        if (std::abs (engine.getEqGainDb (b)) < 0.05f)
            continue;
        Path zone;
        zone.startNewSubPath (r.getX(), mid);
        for (int i = 0; i <= columns; ++i)
        {
            const float x = r.getWidth() * (float) i / (float) columns;
            zone.lineTo (x, yOf (eq.responseDb (hzAt (x), b)));
        }
        zone.lineTo (r.getRight(), mid);
        zone.closeSubPath();
        g.setColour (bandColour (b).withAlpha (on ? 0.4f : 0.12f));
        g.fillPath (zone);
    }

    // voce: entra a barre grigie, esce come linea verde (entrata + equalizzatore)
    if (signal)
    {
        static constexpr int bands = 96; // static: MSVC non la vede dentro le lambda
        const double sr = jmax (1.0, engine.getSampleRate());
        const float norm = 20.0f * std::log10 ((float) size / 4.0f); // seno a fondo scala = 0 dB
        const float bw = r.getWidth() / bands;
        Path out;
        for (int i = 0; i < bands; ++i)
        {
            const auto edge = [] (int j) { return 20.0 * std::pow (1000.0, (double) j / bands); };
            const size_t k0 = jmin ((size_t) (edge (i) * size / sr), power.size() - 1);
            const size_t k1 = jlimit (k0 + 1, power.size(), (size_t) std::ceil (edge (i + 1) * size / sr));
            float p = 0.0f;
            for (size_t k = k0; k < k1; ++k)
                p += power[k];
            const float dIn = 10.0f * std::log10 (jmax (p / (float) (k1 - k0), 1.0e-12f)) - norm;
            const float x = bw * ((float) i + 0.5f);
            const float dOut = dIn + (on ? (float) eq.responseDb (std::sqrt (edge (i) * edge (i + 1))) : 0.0f);
            g.setColour (Colour::fromRGBA (150, 160, 180, 55));
            g.fillRect (Rectangle<float>::leftTopRightBottom (x - bw * 0.5f, ySpec (dIn), x + bw * 0.5f, r.getBottom()));
            if (i == 0)
                out.startNewSubPath (x, ySpec (dOut));
            else
                out.lineTo (x, ySpec (dOut));
        }
        g.setColour (Palette::accent.withAlpha (0.9f));
        g.strokePath (out, PathStrokeType (1.6f));
    }

    // curva totale dell'equalizzatore
    Path curve;
    for (int i = 0; i <= columns; ++i)
    {
        const float x = r.getWidth() * (float) i / (float) columns;
        const float y = yOf (on ? eq.responseDb (hzAt (x)) : 0.0);
        if (i == 0)
            curve.startNewSubPath (x, y);
        else
            curve.lineTo (x, y);
    }
    g.setColour (Palette::text.withAlpha (on ? 0.85f : 0.3f));
    g.strokePath (curve, PathStrokeType (1.6f));

    // scritte delle frequenze e dei dB
    g.setFont (ui (10.0f));
    g.setColour (Palette::muted);
    for (double hz : { 100.0, 1000.0, 10000.0 })
        g.drawText (hz >= 1000.0 ? String ((int) (hz / 1000.0)) + "k" : String ((int) hz),
                    Rectangle<float> (40.0f, 12.0f).withCentre ({ xOf (hz), r.getY() + 8.0f }).toNearestInt(), Justification::centred);
    g.drawText ("+12 dB", Rectangle<float> (4.0f, yOf (12.0) - 6.0f, 50.0f, 12.0f).toNearestInt(), Justification::centredLeft);
    g.drawText ("-12 dB", Rectangle<float> (4.0f, yOf (-12.0) - 6.0f, 50.0f, 12.0f).toNearestInt(), Justification::centredLeft);

    // punti da trascinare, numerati; vicino a quello sotto il mouse nome, frequenza e volume
    for (int b = 0; b < Equalizer::numBands; ++b)
    {
        const auto p = nodePosition (b);
        const float radius = b == hover || b == drag ? 9.0f : 7.5f;
        g.setColour (bandColour (b).withAlpha (on ? 1.0f : 0.45f));
        g.fillEllipse (Rectangle<float> (radius * 2.0f, radius * 2.0f).withCentre (p));
        g.setColour (Colour (16, 18, 22));
        g.setFont (ui (10.0f, Font::bold));
        g.drawText (String (b + 1), Rectangle<float> (radius * 2.0f, radius * 2.0f).withCentre (p).toNearestInt(), Justification::centred);
    }
    if (const int b = drag >= 0 ? drag : hover; b >= 0)
    {
        const auto p = nodePosition (b);
        const float hz = engine.getEqFreqHz (b), db = engine.getEqGainDb (b);
        const String text = String (Equalizer::info (b).name) + "  " + (hz >= 1000.0f ? String (hz / 1000.0f, 1) + " kHz" : String (roundToInt (hz)) + " Hz")
                            + "  " + (db > 0.0f ? "+" : "") + String (db, 1) + " dB";
        auto box = Rectangle<float> (170.0f, 18.0f).withCentre ({ p.x, p.y + (p.y > r.getCentreY() ? -22.0f : 22.0f) });
        box = box.constrainedWithin (r.reduced (2.0f));
        g.setColour (Colour (16, 18, 22).withAlpha (0.85f));
        g.fillRoundedRectangle (box, 4.0f);
        g.setColour (bandColour (b));
        g.setFont (ui (11.0f, Font::bold));
        g.drawText (text, box.toNearestInt(), Justification::centred);
    }
}

void MainComponent::updateEqLabels()
{
    for (int b = 0; b < Equalizer::numBands; ++b)
    {
        const float hz = engine.getEqFreqHz (b), db = engine.getEqGainDb (b);
        eqBandLabels[b].setText (String (b + 1) + "  " + Equalizer::info (b).name + "   "
                                 + (hz >= 1000.0f ? String (hz / 1000.0f, 1) + " kHz" : String (roundToInt (hz)) + " Hz") + "   "
                                 + (db > 0.0f ? "+" : "") + String (db, 1) + " dB", dontSendNotification);
    }
}
