#pragma once

#include <JuceHeader.h>
#include "../MainComponent.h"
#include "AudioCleanFx.h"

//==============================================================================
/** Grafico come quello di AudioClean Pro: zone colorate delle bande (altezza = peso della banda a quella frequenza,
    più tenue se la banda è muta o in bypass), voce in ingresso a barre grigie e voce pulita come linea, 20 Hz - 20 kHz. */
class AudioCleanSpectrum : public juce::Component
{
public:
    static constexpr int displayBands = 96; // come SPEC_BANDS del plug-in
    std::vector<float> power, mask;
    double sampleRate = 48000.0;
    AcParams params = AudioCleanFx::defaults();
    bool active = false;

    static juce::Colour bandColour (int b)
    {
        static const juce::Colour colours[4] { juce::Colour (70, 130, 220), juce::Colour (47, 190, 160),
                                               juce::Colour (225, 170, 60), juce::Colour (220, 90, 110) };
        return colours[juce::jlimit (0, 3, b)];
    }

    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour (juce::Colour (16, 18, 22));
        g.fillRoundedRectangle (r, 4.0f);

        const auto fx = [&r] (float hz) { return r.getX() + r.getWidth() * juce::jlimit (0.0f, 1.0f, std::log (hz / 20.0f) / std::log (1000.0f)); };

        // zone delle bande
        constexpr int steps = 200;
        for (int s = 0; s < steps; ++s)
        {
            const float f = 20.0f * std::pow (1000.0f, (float) s / steps);
            const float f1 = 20.0f * std::pow (1000.0f, (float) (s + 1) / steps);
            float w[4] {};
            ac_band_weights (&params, f, w);
            for (int b = 0; b < 4; ++b)
                if (w[b] > 0.01f)
                {
                    const bool on = params.bandState[b] != 2 && params.bandBypass[b] == 0;
                    const float h = r.getHeight() * 0.85f * w[b];
                    g.setColour (bandColour (b).withAlpha (on ? 0.35f : 0.12f));
                    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (fx (f), r.getBottom() - h, fx (f1) + 0.5f, r.getBottom()));
                }
        }

        // voce: ingresso a barre, uscita a linea (dB medi per banda di visualizzazione, seno a fondo scala = 0 dB)
        if (active && power.size() > 1)
        {
            const float n = 2048.0f;
            const float norm = 20.0f * std::log10 (n / 4.0f);
            const auto ypos = [&r] (float db) { return r.getBottom() - r.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 90.0f) / 90.0f); };
            const float bw = r.getWidth() / displayBands;
            juce::Path line;
            for (int i = 0; i < displayBands; ++i)
            {
                const auto edge = [] (int j) { return 20.0f * std::pow (1000.0f, (float) j / displayBands); };
                const size_t k0 = std::min ((size_t) (edge (i) * n / (float) sampleRate), power.size() - 1);
                const size_t k1 = juce::jlimit (k0 + 1, power.size(), (size_t) std::ceil (edge (i + 1) * n / (float) sampleRate));
                float pin = 0.0f, pout = 0.0f;
                for (size_t k = k0; k < k1; ++k)
                {
                    const float m = k < mask.size() ? mask[k] : 1.0f;
                    pin += power[k];
                    pout += power[k] * m * m;
                }
                pin /= (float) (k1 - k0);
                pout /= (float) (k1 - k0);
                const float x = r.getX() + bw * ((float) i + 0.5f);
                const float dIn = 10.0f * std::log10 (std::max (pin, 1.0e-12f)) - norm;
                const float dOut = 10.0f * std::log10 (std::max (pout, 1.0e-12f)) - norm;
                g.setColour (juce::Colour::fromRGBA (150, 160, 180, 70));
                g.fillRect (juce::Rectangle<float>::leftTopRightBottom (x - bw * 0.5f, ypos (dIn), x + bw * 0.5f, r.getBottom()));
                if (i == 0)
                    line.startNewSubPath (x, ypos (dOut));
                else
                    line.lineTo (x, ypos (dOut));
            }
            g.setColour (Palette::accent);
            g.strokePath (line, juce::PathStrokeType (2.0f));
        }
        else
        {
            g.setColour (Palette::muted);
            g.setFont (juce::Font (juce::FontOptions (12.0f)));
            g.drawText (juce::String::fromUTF8 (active ? "In attesa di segnale..." : "Accendi AudioClean Pro per vedere la voce sopra le zone delle bande"),
                        r.toNearestInt(), juce::Justification::centred);
        }

        g.setColour (Palette::muted);
        g.setFont (juce::Font (juce::FontOptions (10.0f)));
        for (float hz : { 100.0f, 1000.0f, 10000.0f })
            g.drawText (hz >= 1000.0f ? juce::String ((int) (hz / 1000.0f)) + "k" : juce::String ((int) hz),
                        juce::Rectangle<float> (40.0f, 12.0f).withCentre ({ fx (hz), r.getY() + 8.0f }).toNearestInt(), juce::Justification::centred);
    }
};

//==============================================================================
/** Pannello di AudioClean Pro nel rack, sempre visibile. Quattro riquadri separati: PULIZIA (quanto togliere),
    LIVELLI (ingresso, mix, uscita), SPETTRO (cosa sta togliendo) e BANDE (pulizia diversa per zona di frequenza). */
class AudioCleanPanel : public juce::Component, private juce::Timer
{
public:
    std::function<void()> onChange; // salvataggio della sessione

    explicit AudioCleanPanel (AudioCleanFx& effect) : fx (effect)
    {
        small (power, true);
        power.setTooltip (juce::String::fromUTF8 ("Riduzione di rumore e riverbero, per prima sul microfono (prima di plug-in, equalizzatore e "
                                                  "compressore). Accesa aggiunge circa 83 ms di latenza. Il pulsante BYPASS la esclude."));
        power.onClick = [this] { fx.enabled = power.getToggleState(); refreshEnablement(); changed(); };

        caption (algorithmCap, "ALGORITMO");
        for (int i = 0; i < AudioCleanFx::numAlgorithms(); ++i)
            algorithm.addItem (AudioCleanFx::algorithmName (i), i + 1);
        algorithm.setTooltip (juce::String::fromUTF8 ("Massima pulisce di più, Naturale lascia la voce più naturale, Neurale usa la rete neurale "
                                                      "DeepFilterNet3 per il rumore. Passa il mouse sulle voci del menu per i dettagli."));
        algorithm.onChange = [this] { push(); changed(); };
        addAndMakeVisible (algorithm);

        latencyInfo.setFont (juce::Font (juce::FontOptions (11.0f)));
        latencyInfo.setColour (juce::Label::textColourId, Palette::muted);
        latencyInfo.setJustificationType (juce::Justification::centredRight);
        addAndMakeVisible (latencyInfo);

        sectionTitle (cleanTitle, juce::String::fromUTF8 ("PULIZIA  -  quanto togliere"));
        sectionTitle (levelTitle, juce::String::fromUTF8 ("LIVELLI"));
        sectionTitle (spectrumTitle, juce::String::fromUTF8 ("SPETTRO  -  grigio: voce in ingresso, verde: dopo la pulizia"));
        sectionTitle (bandsTitle, juce::String::fromUTF8 ("BANDE  -  pulizia diversa per zona di frequenza"));

        addAndMakeVisible (spectrum);

        auto percent = [this] (KnobSlider& k, juce::Label& cap, const juce::String& name, const juce::String& tip)
        {
            setupKnob (k, cap, name, tip, 0.0, 100.0, 1.0, 50.0, 10.0, false, [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; });
        };
        auto decibel = [this] (KnobSlider& k, juce::Label& cap, const juce::String& name, const juce::String& tip)
        {
            setupKnob (k, cap, name, tip, -24.0, 12.0, 0.5, 12.0, 3.0, true,
                       [] (double v) { return juce::String (v > 0.05 ? "+" : "") + juce::String (v, 1) + " dB"; });
        };
        percent (noise, noiseCap, "RUMORE", juce::String::fromUTF8 ("Quanto rumore togliere."));
        percent (reverb, reverbCap, "RIVERBERO", juce::String::fromUTF8 ("Quanto togliere le riflessioni e la coda della stanza."));
        percent (eqRestore, eqCap, "EQ RESTORE", juce::String::fromUTF8 ("Quanto ricostruire l'equilibrio di frequenze perso (resintesi)."));
        percent (hf, hfCap, "ALTI INTATTI", juce::String::fromUTF8 ("Quanto lasciare intatti gli alti, sopra circa 6 kHz."));
        decibel (inGain, inCap, "INGRESSO", juce::String::fromUTF8 ("Guadagno prima della pulizia. Doppio clic per 0 dB."));
        percent (mix, mixCap, "MIX", juce::String::fromUTF8 ("Miscela tra voce originale (0 %) e voce pulita (100 %)."));
        decibel (outGain, outCap, "USCITA", juce::String::fromUTF8 ("Guadagno dopo la pulizia. Doppio clic per 0 dB."));

        caption (bandsCap, "QUANTE");
        caption (splitCap, "DIVISIONE");
        for (int i = 0; i < 4; ++i)
        {
            auto* b = bandCount.add (new juce::TextButton (juce::String (i + 1)));
            small (*b, true);
            b->setRadioGroupId (4102);
            b->setTooltip (juce::String::fromUTF8 ("In quante bande dividere la voce, ciascuna con il suo mix."));
            b->onClick = [this, b] { if (b->getToggleState()) { push(); changed(); } };
        }
        split.addItem ("efficiente", 1);
        split.addItem ("fase lineare", 2);
        split.setTooltip (juce::String::fromUTF8 ("Come dividere in bande: filtri efficienti o a fase lineare."));
        split.onChange = [this] { push(); changed(); };
        addAndMakeVisible (split);

        const juce::Colour bandColours[4] { juce::Colour (0xff4f8cff), juce::Colour (0xff3ddc97), juce::Colour (0xffffb84d), juce::Colour (0xffff5d5d) };
        for (int b = 0; b < 4; ++b)
        {
            auto& band = bands[b];
            caption (band.title, "BANDA " + juce::String (b + 1));
            band.title.setColour (juce::Label::textColourId, bandColours[b]);
            caption (band.mixCap, "MIX");
            caption (band.cutCap, "FINO A");
            band.mixCap.setJustificationType (juce::Justification::centred);
            band.cutCap.setJustificationType (juce::Justification::centred);

            miniKnob (band.mix, 0.0, 100.0, 1.0, 100.0, juce::String::fromUTF8 ("Quanto pulire questa banda (0 % = originale). Doppio clic per 100 %."));
            band.mix.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v)) + " %"; };
            band.mix.updateText();
            if (b < 3)
            {
                const double defaults[3] { 300.0, 2000.0, 7000.0 };
                miniKnob (band.cutoff, 40.0, 16000.0, 1.0, defaults[b],
                          juce::String::fromUTF8 ("Frequenza in cui finisce questa banda e comincia la successiva. Doppio clic per il valore iniziale."));
                band.cutoff.setSkewFactorFromMidPoint (1000.0);
                band.cutoff.textFromValueFunction = [] (double v) { return v >= 1000.0 ? juce::String (v / 1000.0, 1) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz"; };
                band.cutoff.updateText();
            }

            small (band.solo, true);
            small (band.mute, true);
            small (band.bypass, true);
            band.mute.setColour (juce::TextButton::buttonOnColourId, Palette::warn);
            band.bypass.setColour (juce::TextButton::buttonOnColourId, Palette::warn);
            band.solo.setTooltip (juce::String::fromUTF8 ("Ascolta solo questa banda."));
            band.mute.setTooltip (juce::String::fromUTF8 ("Silenzia questa banda."));
            band.bypass.setTooltip (juce::String::fromUTF8 ("Lascia questa banda com'è, senza pulizia."));
            band.solo.onClick = [this, b] { if (bands[b].solo.getToggleState()) bands[b].mute.setToggleState (false, juce::dontSendNotification); push(); changed(); };
            band.mute.onClick = [this, b] { if (bands[b].mute.getToggleState()) bands[b].solo.setToggleState (false, juce::dontSendNotification); push(); changed(); };
            band.bypass.onClick = [this] { push(); changed(); };
        }

        refresh();
        startTimerHz (15);
    }

    ~AudioCleanPanel() override { stopTimer(); }

    /** Riporta sui controlli lo stato del motore (dopo una sessione o un preset). */
    void refresh()
    {
        const auto& p = fx.getParams();
        power.setToggleState (fx.enabled.load(), juce::dontSendNotification);
        algorithm.setSelectedId ((int) p.algorithm + 1, juce::dontSendNotification);
        noise.setValue (p.expertNoise * 100.0, juce::dontSendNotification);
        reverb.setValue (p.expertReverb * 100.0, juce::dontSendNotification);
        eqRestore.setValue (p.expertEq * 100.0, juce::dontSendNotification);
        hf.setValue (p.hfTransparency * 100.0, juce::dontSendNotification);
        mix.setValue (p.broadbandMix * 100.0, juce::dontSendNotification);
        inGain.setValue (p.inputGainDb, juce::dontSendNotification);
        outGain.setValue (p.outputGainDb, juce::dontSendNotification);
        for (auto* k : { &noise, &reverb, &eqRestore, &hf, &mix, &inGain, &outGain })
            k->updateText();
        if (auto* b = bandCount[juce::jlimit (1, 4, (int) p.activeBands) - 1])
            b->setToggleState (true, juce::dontSendNotification);
        split.setSelectedId (p.splitLinear != 0 ? 2 : 1, juce::dontSendNotification);
        for (int b = 0; b < 4; ++b)
        {
            bands[b].mix.setValue (p.bandMix[b] * 100.0, juce::dontSendNotification);
            if (b < 3)
                bands[b].cutoff.setValue (p.cutoff[b], juce::dontSendNotification);
            bands[b].solo.setToggleState (p.bandState[b] == 1, juce::dontSendNotification);
            bands[b].mute.setToggleState (p.bandState[b] == 2, juce::dontSendNotification);
            bands[b].bypass.setToggleState (p.bandBypass[b] != 0, juce::dontSendNotification);
        }
        refreshEnablement();
    }

    void paint (juce::Graphics& g) override
    {
        for (auto box : { cleanBox, levelBox, spectrumBox, bandsBox })
        {
            g.setColour (Palette::background.withAlpha (0.55f));
            g.fillRoundedRectangle (box.toFloat(), 8.0f);
            g.setColour (Palette::line);
            g.drawRoundedRectangle (box.toFloat().reduced (0.5f), 8.0f, 1.0f);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds();

        // intestazione: acceso/spento, algoritmo, latenza
        auto top = r.removeFromTop (24);
        power.setBounds (top.removeFromLeft (150).withSizeKeepingCentre (150, 22));
        top.removeFromLeft (20);
        algorithmCap.setBounds (top.removeFromLeft (74));
        algorithm.setBounds (top.removeFromLeft (170).withSizeKeepingCentre (170, 22));
        latencyInfo.setBounds (top.withTrimmedRight (26)); // in alto a destra c'è il pulsante della sezione
        r.removeFromTop (10);

        // PULIZIA (4 manopole) e LIVELLI (3 manopole), affiancate
        auto knobRow = r.removeFromTop (150);
        cleanBox = knobRow.removeFromLeft (knobRow.getWidth() * 4 / 7 - 5);
        knobRow.removeFromLeft (10);
        levelBox = knobRow;
        layoutKnobs (cleanBox, cleanTitle, { { &noiseCap, &noise }, { &reverbCap, &reverb }, { &eqCap, &eqRestore }, { &hfCap, &hf } });
        layoutKnobs (levelBox, levelTitle, { { &inCap, &inGain }, { &mixCap, &mix }, { &outCap, &outGain } });
        r.removeFromTop (10);

        // SPETTRO
        spectrumBox = r.removeFromTop (172);
        {
            auto s = spectrumBox.reduced (10, 6);
            spectrumTitle.setBounds (s.removeFromTop (14));
            s.removeFromTop (2);
            spectrum.setBounds (s);
        }
        r.removeFromTop (10);

        // BANDE: in alto quante e come dividerle, sotto una colonna per banda
        bandsBox = r;
        auto b = bandsBox.reduced (10, 6);
        auto head = b.removeFromTop (20);
        split.setBounds (head.removeFromRight (130));
        head.removeFromRight (6);
        splitCap.setBounds (head.removeFromRight (64));
        head.removeFromRight (20);
        for (int i = bandCount.size(); --i >= 0;)
        {
            bandCount[i]->setBounds (head.removeFromRight (26).withSizeKeepingCentre (26, 18));
            head.removeFromRight (3);
        }
        head.removeFromRight (3);
        bandsCap.setBounds (head.removeFromRight (52));
        bandsTitle.setBounds (head);
        b.removeFromTop (6);

        const int bw = b.getWidth() / 4;
        for (int i = 0; i < 4; ++i)
        {
            auto col = b.removeFromLeft (bw).withTrimmedRight (i < 3 ? 14 : 0);
            auto& band = bands[i];
            band.title.setBounds (col.removeFromTop (14));
            auto buttons = col.removeFromBottom (18);
            col.removeFromBottom (4);
            auto mixCell = col.removeFromLeft (col.getWidth() / 2);
            band.mixCap.setBounds (mixCell.removeFromTop (13));
            band.mix.setBounds (mixCell.withSizeKeepingCentre (80, std::min (68, mixCell.getHeight()))); // piccole come quelle di PULIZIA
            band.cutCap.setBounds (col.removeFromTop (13));
            band.cutCap.setVisible (i < 3);
            if (i < 3)
                band.cutoff.setBounds (col.withSizeKeepingCentre (80, std::min (68, col.getHeight())));
            const int w = buttons.getWidth() / 3;
            band.solo.setBounds (buttons.removeFromLeft (w).withTrimmedRight (3));
            band.mute.setBounds (buttons.removeFromLeft (w).withTrimmedRight (3));
            band.bypass.setBounds (buttons);
        }
    }

private:
    struct Band
    {
        juce::Label title, mixCap, cutCap;
        juce::Slider mix, cutoff;
        juce::TextButton solo { "Solo" }, mute { "Muto" }, bypass { "Bypass" };
    };

    void small (juce::TextButton& b, bool toggle)
    {
        b.setClickingTogglesState (toggle);
        b.setColour (juce::TextButton::buttonOnColourId, Palette::accent);
        b.setColour (juce::TextButton::textColourOnId, Palette::background);
        addAndMakeVisible (b);
    }

    /** Manopola compatta (senza scala graduata) per le bande. */
    void miniKnob (juce::Slider& k, double lo, double hi, double step, double reset, const juce::String& tip)
    {
        k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        k.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
        k.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 16);
        k.setRange (lo, hi, step);
        k.setDoubleClickReturnValue (true, reset);
        k.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        k.setColour (juce::Slider::textBoxTextColourId, Palette::text);
        k.setTooltip (tip);
        k.onValueChange = [this] { push(); };
        k.onDragEnd = [this] { changed(); };
        addAndMakeVisible (k);
    }

    void caption (juce::Label& l, const juce::String& text)
    {
        l.setText (text, juce::dontSendNotification);
        l.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
        l.setColour (juce::Label::textColourId, Palette::muted);
        l.setJustificationType (juce::Justification::centredLeft);
        addAndMakeVisible (l);
    }

    void sectionTitle (juce::Label& l, const juce::String& text)
    {
        caption (l, text);
        l.setColour (juce::Label::textColourId, Palette::text.withAlpha (0.75f));
    }

    void layoutKnobs (juce::Rectangle<int> box, juce::Label& title, std::initializer_list<std::pair<juce::Label*, KnobSlider*>> knobs)
    {
        auto k = box.reduced (10, 6);
        title.setBounds (k.removeFromTop (14));
        const int w = k.getWidth() / (int) knobs.size();
        for (auto [cap, knob] : knobs)
        {
            auto cell = k.removeFromLeft (w);
            cap->setBounds (cell.removeFromTop (14));
            knob->setBounds (cell);
        }
    }

    void setupKnob (KnobSlider& k, juce::Label& cap, const juce::String& name, const juce::String& tip, double lo, double hi,
                    double step, double major, double minor, bool signedLabels, std::function<juce::String (double)> format)
    {
        k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        k.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
        k.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 18);
        k.setRange (lo, hi, step);
        k.setDoubleClickReturnValue (true, signedLabels ? 0.0 : 50.0);
        k.majorStep = major;
        k.minorStep = minor;
        k.signedLabels = signedLabels;
        k.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        k.setColour (juce::Slider::textBoxTextColourId, Palette::text);
        k.textFromValueFunction = std::move (format);
        k.valueFromTextFunction = [] (const juce::String& t) { return t.getDoubleValue(); };
        k.setTooltip (tip + (signedLabels ? juce::String() : juce::String::fromUTF8 (" Doppio clic per 50 %.")));
        k.onValueChange = [this] { push(); };
        k.onDragEnd = [this] { changed(); };
        addAndMakeVisible (k);

        cap.setText (name, juce::dontSendNotification);
        cap.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
        cap.setColour (juce::Label::textColourId, Palette::text);
        cap.setJustificationType (juce::Justification::centred);
        addAndMakeVisible (cap);
    }

    /** Dai controlli al motore. */
    void push()
    {
        auto p = fx.getParams();
        if (algorithm.getSelectedId() > 0)
            p.algorithm = algorithm.getSelectedId() - 1;
        p.expertNoise = (float) noise.getValue() / 100.0f;
        p.expertReverb = (float) reverb.getValue() / 100.0f;
        p.expertEq = (float) eqRestore.getValue() / 100.0f;
        p.hfTransparency = (float) hf.getValue() / 100.0f;
        p.broadbandMix = (float) mix.getValue() / 100.0f;
        p.inputGainDb = (float) inGain.getValue();
        p.outputGainDb = (float) outGain.getValue();
        for (int i = 0; i < bandCount.size(); ++i)
            if (bandCount[i]->getToggleState())
                p.activeBands = i + 1;
        p.splitLinear = split.getSelectedId() == 2 ? 1 : 0;
        for (int b = 0; b < 4; ++b)
        {
            p.bandMix[b] = (float) bands[b].mix.getValue() / 100.0f;
            if (b < 3)
                p.cutoff[b] = (float) bands[b].cutoff.getValue();
            p.bandState[b] = bands[b].solo.getToggleState() ? 1 : bands[b].mute.getToggleState() ? 2 : 0;
            p.bandBypass[b] = bands[b].bypass.getToggleState() ? 1 : 0;
        }
        fx.setParams (p);
        refreshEnablement();
    }

    void changed()
    {
        if (onChange)
            onChange();
    }

    /** Bande oltre il numero scelto in grigio; spettro e latenza secondo acceso/spento. */
    void refreshEnablement()
    {
        const auto& p = fx.getParams();
        for (int b = 0; b < 4; ++b)
        {
            const bool used = b < p.activeBands;
            for (juce::Component* c : { (juce::Component*) &bands[b].mix, (juce::Component*) &bands[b].solo, (juce::Component*) &bands[b].mute,
                                        (juce::Component*) &bands[b].bypass, (juce::Component*) &bands[b].mixCap })
                c->setEnabled (used);
            bands[b].title.setAlpha (used ? 1.0f : 0.35f);
            bands[b].mixCap.setAlpha (used ? 1.0f : 0.35f);
            const bool cutUsed = b < p.activeBands - 1;
            if (b < 3)
                bands[b].cutoff.setEnabled (cutUsed);
            bands[b].cutCap.setAlpha (cutUsed ? 1.0f : 0.35f);
        }
        spectrum.params = p;
        spectrum.active = fx.enabled.load();
        spectrum.repaint();

        const double ms = (double) ac_latency ((float) fx.getSampleRate()) / fx.getSampleRate() * 1000.0;
        latencyInfo.setText (fx.enabled.load() ? juce::String::fromUTF8 ("accesa: +") + juce::String (juce::roundToInt (ms)) + " ms di latenza"
                                               : juce::String::fromUTF8 ("spenta: nessuna latenza aggiunta"),
                             juce::dontSendNotification);
    }

    void timerCallback() override
    {
        fx.collect();
        if (! fx.enabled.load())
            return;
        fx.readSpectrum (spectrum.power, spectrum.mask);
        spectrum.sampleRate = fx.getSampleRate();
        spectrum.repaint();
    }

    AudioCleanFx& fx;
    juce::TextButton power { "AUDIOCLEAN PRO" };
    juce::Label algorithmCap, latencyInfo, cleanTitle, levelTitle, spectrumTitle, bandsTitle;
    juce::ComboBox algorithm, split;
    juce::OwnedArray<juce::TextButton> bandCount;
    AudioCleanSpectrum spectrum;
    KnobSlider noise, reverb, eqRestore, hf, mix, inGain, outGain;
    juce::Label noiseCap, reverbCap, eqCap, hfCap, mixCap, inCap, outCap, bandsCap, splitCap;
    Band bands[4];
    juce::Rectangle<int> cleanBox, levelBox, spectrumBox, bandsBox;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioCleanPanel)
};
