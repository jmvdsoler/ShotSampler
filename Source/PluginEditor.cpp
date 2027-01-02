#include "PluginEditor.h"
#include "PluginProcessor.h"

namespace
{
    juce::String formatDb (double v)
    {
        return (v > 0.0005 ? "+" : "") + juce::String (v, 1) + " dB";
    }

    juce::String formatPan (double v)
    {
        const int amount = (int) std::lround (std::abs (v) * 100.0);
        if (amount == 0)
            return "C";
        return (v < 0.0 ? "L " : "R ") + juce::String (amount);
    }

    juce::String formatSignedInt (double v, const juce::String& suffix)
    {
        const int i = (int) std::lround (v);
        return (i > 0 ? "+" : "") + juce::String (i) + " " + suffix;
    }
}

// ================================================================================================
// Construction
// ================================================================================================

ShotSamplerEditor::ShotSamplerEditor (ShotSamplerAudioProcessor& processor)
    : AudioProcessorEditor (&processor),
      proc (processor),
      eng (processor.engine),
      listPanel (processor.engine),
      waveform (processor.engine)
{
    configureGlobalControls();
    configureSampleControls();

    addAndMakeVisible (randomSwitch);
    addAndMakeVisible (repeatSwitch);
    addAndMakeVisible (fadeSwitch);
    addAndMakeVisible (startClickSwitch);
    addAndMakeVisible (fadeKnob);
    addAndMakeVisible (doubleHitKnob);
    addAndMakeVisible (releaseKnob);
    addAndMakeVisible (velocityKnob);
    addAndMakeVisible (masterKnob);
    addAndMakeVisible (startRandomKnob);
    addAndMakeVisible (fadeRandomKnob);
    addAndMakeVisible (fadeRandomCurveKnob);

    addAndMakeVisible (gainKnob);
    addAndMakeVisible (panKnob);
    addAndMakeVisible (pitchKnob);
    addAndMakeVisible (centsKnob);
    addAndMakeVisible (timeKnob);
    addAndMakeVisible (trimKnob);
    addAndMakeVisible (modeSwitch);
    addAndMakeVisible (trimAllSwitch);
    addAndMakeVisible (applyAllSwitch);
    addAndMakeVisible (reverseSwitch);
    addAndMakeVisible (gateSwitch);

    addAndMakeVisible (listPanel);
    addAndMakeVisible (waveform);

    wireCallbacks();

    // Resizable window: 980x640 minimum, host-resizable and with a corner resizer.
    setResizable (true, true);
    setResizeLimits (980, 640, 1900, 1200);
    setSize (980, 640);

    lastSeenRevision = eng.getStateRevision();
    lastSeenTriggerCounter = eng.getTriggerCounter();

    refreshAll();
    startTimerHz (30);
}

ShotSamplerEditor::~ShotSamplerEditor()
{
    stopTimer();
    chooser.reset();
}

void ShotSamplerEditor::configureGlobalControls()
{
    fadeKnob.configure ("Fade", 0.0, 500.0, 30.0, 1.0, 0, "ms", theme::accent);
    doubleHitKnob.configure ("Doble golpe", 0.0, 300.0, 80.0, 1.0, 0, "ms", theme::accent);
    releaseKnob.configure ("Release", 0.0, 500.0, 10.0, 1.0, 0, "ms", theme::accent);
    velocityKnob.configure ("Velocity", 0.0, 100.0, 70.0, 1.0, 0, "%", theme::accent);
    masterKnob.configure ("Master", -24.0, 12.0, 0.0, 0.1, 1, "dB", theme::accent);
    startRandomKnob.configure ("Inicio RND", 0.0, 200.0, 0.0, 1.0, 0, "ms", theme::accent);
    // Fade RND maximum is dynamic: proportional to the selected sample duration (100 %, min 500 ms).
    fadeRandomKnob.configure ("Fade RND", 0.0, shotsampler::kFadeRandomBaseMaxMs, 0.0, 1.0, 0, "ms", theme::accent);
    fadeRandomCurveKnob.configure ("Curva RND", 0.0, shotsampler::kFadeRandomCurveMaxPct, 0.0, 1.0, 0, "%", theme::accent);

    masterKnob.valueFormatter = [] (double v) { return formatDb (v); };
}

void ShotSamplerEditor::configureSampleControls()
{
    gainKnob.configure ("Ganancia", -24.0, 12.0, 0.0, 0.1, 1, "dB", theme::accent);
    gainKnob.valueFormatter = [] (double v) { return formatDb (v); };

    panKnob.configure ("Pan", -1.0, 1.0, 0.0, 0.01, 2, "", theme::accent);
    panKnob.valueFormatter = [] (double v) { return formatPan (v); };

    pitchKnob.configure ("Pitch", -24.0, 24.0, 0.0, 1.0, 0, "st", theme::accent);
    pitchKnob.valueFormatter = [] (double v) { return formatSignedInt (v, "st"); };

    centsKnob.configure ("Cents", -100.0, 100.0, 0.0, 1.0, 0, "ct", theme::accent);
    centsKnob.valueFormatter = [] (double v) { return formatSignedInt (v, "ct"); };

    // Bipolar Time (Stretch only): 0 = original duration, +200 = 300 % (3x longer), -200 = 0.1 %
    // (extreme shortening). Positive/negative halves are mapped by timePctFromOffset().
    timeKnob.configure ("Time", shotsampler::kTimeOffsetMin, shotsampler::kTimeOffsetMax, 0.0, 1.0, 0, "%", theme::accent);
    timeKnob.valueFormatter = [] (double v) { return formatSignedInt (v, "%"); };
    // Single Trim knob, like FL Studio's Sampler TRIM: 0 % = no trim (full sample), 50 % = classic
    // automatic trim (-60 dB), 100 % = most aggressive (-24 dB). It cuts the sample itself.
    trimKnob.configure ("Trim", 0.0, shotsampler::kTrimMaxPct, shotsampler::kTrimDefaultPct, 1.0, 0, "%", theme::accent);
}

void ShotSamplerEditor::wireCallbacks()
{
    // ---- global ----
    randomSwitch.onChange = [this] (bool on)
    {
        eng.globals.randomMode.store (on, std::memory_order_relaxed);
        updateRepeatSwitchState();     // "Permitir repetir" is only usable while Random is ON
    };

    repeatSwitch.onChange = [this] (bool on)
    {
        eng.globals.allowRepeat.store (on, std::memory_order_relaxed);
    };

    fadeSwitch.onChange = [this] (bool on)
    {
        eng.globals.fadeEnabled.store (on, std::memory_order_relaxed);
        updateFadeKnobStates();
    };

    fadeKnob.onValueChange       = [this] (double v) { eng.globals.fadeMs.store ((float) v, std::memory_order_relaxed); };
    doubleHitKnob.onValueChange  = [this] (double v) { eng.globals.doubleHitMs.store ((float) v, std::memory_order_relaxed); };
    releaseKnob.onValueChange    = [this] (double v) { eng.globals.releaseMs.store ((float) v, std::memory_order_relaxed); };
    velocityKnob.onValueChange   = [this] (double v) { eng.globals.velocity.store ((float) v, std::memory_order_relaxed); };
    masterKnob.onValueChange     = [this] (double v) { eng.globals.masterDb.store ((float) v, std::memory_order_relaxed); };

    startRandomKnob.onValueChange = [this] (double v)
    {
        eng.globals.startRandomMs.store ((float) v, std::memory_order_relaxed);
        updateStartClickSwitchState();   // "Permitir clic" only applies while Inicio RND > 0
        waveform.repaint();   // refresh the "RND" zone drawn over the waveform
    };

    // "Permitir clic" (under Inicio RND): OFF (default) = the engine adds a ~3 ms anti-click
    // micro-fade-in at the random start; ON = the user allows the deliberate click.
    startClickSwitch.onChange = [this] (bool on)
    {
        eng.globals.allowStartClick.store (on, std::memory_order_relaxed);
        showStatus (on ? theme::u8 ("Inicio RND: clic permitido (arranque sin anti-click)")
                       : theme::u8 ("Inicio RND: anti-click autom\u00E1tico (~3 ms)"), false);
        proc.updateHostDisplay();
    };

    fadeRandomKnob.onValueChange = [this] (double v)
    {
        eng.globals.fadeRandomMs.store ((float) v, std::memory_order_relaxed);
        updateFadeRndKnobState();   // "Curva RND" is only usable while Fade RND > 0
        waveform.repaint();   // refresh the "FADE RND" zone drawn over the waveform
    };

    fadeRandomCurveKnob.onValueChange = [this] (double v)
    {
        eng.globals.fadeRandomCurve.store ((float) v, std::memory_order_relaxed);
    };

    // ---- per sample ----
    gainKnob.onValueChange = [this] (double v)
    {
        withSelectedSlot ([v] (shotsampler::SampleSlot& s) { s.params.gainDb.store ((float) v, std::memory_order_relaxed); });
    };

    panKnob.onValueChange = [this] (double v)
    {
        withSelectedSlot ([v] (shotsampler::SampleSlot& s) { s.params.pan.store ((float) v, std::memory_order_relaxed); });
    };

    pitchKnob.onValueChange = [this] (double v)
    {
        withSelectedSlot ([v] (shotsampler::SampleSlot& s) { s.params.semis.store ((float) v, std::memory_order_relaxed); });
    };

    centsKnob.onValueChange = [this] (double v)
    {
        withSelectedSlot ([v] (shotsampler::SampleSlot& s) { s.params.cents.store ((float) v, std::memory_order_relaxed); });
    };

    timeKnob.onValueChange = [this] (double v)
    {
        const float pct = shotsampler::timePctFromOffset ((float) v);
        withSelectedSlot ([pct] (shotsampler::SampleSlot& s) { s.params.timePct.store (pct, std::memory_order_relaxed); });
    };

    trimKnob.onValueChange = [this] (double v)
    {
        const int ui = selectedUiIndex();
        if (ui >= 0)
        {
            eng.setSlotTrim (ui, (float) v);
            waveform.refresh();     // waveform recomputed over the trimmed sample; Start/End do not move
            updateFadeRndKnobRange();   // Fade RND maximum follows the trimmed sample duration
            listPanel.refresh();
            const bool toAll = eng.globals.trimLinkAll.load (std::memory_order_relaxed);
            if ((int) std::lround (v) == 0)
                showStatus (theme::u8 ("Trim 0 %: sample completo (sin recorte)")
                                + (toAll ? theme::u8 (" en todos los samples") : juce::String()), false);
            else
                showStatus (theme::u8 ("Trim ") + juce::String ((int) std::lround (v))
                                + theme::u8 (" %: umbral ") + formatDb ((double) shotsampler::trimThresholdDb ((float) v))
                                + (toAll ? theme::u8 (" (recorte f\u00EDsico en todos los samples)")
                                         : theme::u8 (" (recorte f\u00EDsico del sample)")), false);
            proc.updateHostDisplay();
        }
    };

    // "Aplicar a todos" (under the Trim knob): while ON, the Trim knob writes the same % to every
    // sample (and samples added later inherit it). Turning it ON immediately applies the selected
    // sample's value to all.
    trimAllSwitch.onChange = [this] (bool on)
    {
        eng.globals.trimLinkAll.store (on, std::memory_order_relaxed);
        if (on)
        {
            const int ui = selectedUiIndex();
            if (ui >= 0)
            {
                const float pct = eng.slotAt (ui).params.trimPct.load (std::memory_order_relaxed);
                eng.setSlotTrim (ui, pct);
                showStatus (theme::u8 ("Aplicar a todos activado: Trim ") + juce::String ((int) std::lround (pct))
                                + theme::u8 (" % aplicado a los ") + juce::String (eng.getNumSlots())
                                + theme::u8 (" samples"), false);
            }
            else
            {
                showStatus (theme::u8 ("Aplicar a todos activado: el pr\u00F3ximo Trim se aplicar\u00E1 a todos los samples"), false);
            }
            waveform.refresh();
            listPanel.refresh();
        }
        else
        {
            showStatus (theme::u8 ("Aplicar a todos desactivado: Trim solo afecta al sample seleccionado"), false);
        }
        proc.updateHostDisplay();
    };

    // "Aplicar a todos" (right column, by Modo): while ON, Modo (Resample/Stretch), Reverse and Gate
    // set on the selected sample apply to every sample (and new samples inherit them). Turning it ON
    // immediately applies the selected sample's Modo, Reverse and Gate to all.
    applyAllSwitch.onChange = [this] (bool on)
    {
        eng.globals.applyAllLink.store (on, std::memory_order_relaxed);
        if (on)
        {
            const int ui = selectedUiIndex();
            if (ui >= 0)
            {
                eng.applySlotParamsToAll (ui);
                showStatus (theme::u8 ("Aplicar a todos activado: Modo, Reverse y Gate aplicados a los ")
                                + juce::String (eng.getNumSlots()) + theme::u8 (" samples"), false);
            }
            else
            {
                showStatus (theme::u8 ("Aplicar a todos activado: Modo, Reverse y Gate se aplicar\u00E1n a todos los samples"), false);
            }
        }
        else
        {
            showStatus (theme::u8 ("Aplicar a todos desactivado: Modo, Reverse y Gate solo afectan al sample seleccionado"), false);
        }
        waveform.repaint();   // the Fade RND zone depends on Reverse
        listPanel.refresh();
        syncSampleControls();
        proc.updateHostDisplay();
    };

    modeSwitch.onChange = [this] (int idx)
    {
        const int ui = selectedUiIndex();
        if (ui >= 0)
            eng.setSlotMode (ui, idx);
        updateTimeKnobState();
        listPanel.refresh();
    };

    reverseSwitch.onChange = [this] (bool on)
    {
        const int ui = selectedUiIndex();
        if (ui >= 0)
            eng.setSlotReverse (ui, on);
        waveform.repaint();   // the Fade RND zone moves to the other end in reverse
        listPanel.refresh();
    };

    gateSwitch.onChange = [this] (bool on)
    {
        const int ui = selectedUiIndex();
        if (ui >= 0)
            eng.setSlotGate (ui, on);
        listPanel.refresh();
    };

    // ---- panels ----
    listPanel.onRowClicked = [this] (int uiIndex)
    {
        selectSlotById (eng.slotIdAt (uiIndex), true);
    };

    listPanel.onRowMenu = [this] (int uiIndex)
    {
        handleRowMenu (uiIndex);
    };

    listPanel.onRowDelete = [this] (int uiIndex)
    {
        removeSlotByUiIndex (uiIndex);
    };

    listPanel.onAddClicked = [this] { openAddDialog(); };
    listPanel.onClearAll = [this] { clearAllSamples(); };

    listPanel.onReorder = [this] (int fromIndex, int toIndex)
    {
        eng.moveSlot (fromIndex, toIndex);
        refreshAll();
        showStatus (theme::u8 ("Orden manual activado: arrastra las filas para reordenar   \u00B7   clic derecho \u2192 Reordenar por nombre (autom\u00E1tico)"), false);
        proc.updateHostDisplay();
    };
}

// ================================================================================================
// Sync engine -> UI
// ================================================================================================

void ShotSamplerEditor::updateFadeKnobStates()
{
    const bool on = fadeSwitch.getState();
    fadeKnob.setControlEnabled (on);
    doubleHitKnob.setControlEnabled (on);
}

void ShotSamplerEditor::updateTimeKnobState()
{
    const bool has = selectedId >= 0 && eng.isSlotInUse (selectedId);
    const bool stretch = has && eng.slotById (selectedId).params.mode.load() == 1;
    timeKnob.setControlEnabled (has && stretch);
}

void ShotSamplerEditor::updateRepeatSwitchState()
{
    // "Permitir repetir" only makes sense in Random mode: disabled (greyed, not clickable) otherwise.
    repeatSwitch.setControlEnabled (eng.globals.randomMode.load());
}

void ShotSamplerEditor::updateStartClickSwitchState()
{
    // "Permitir clic" only makes sense while Inicio RND > 0: disabled (greyed, not clickable) otherwise.
    startClickSwitch.setControlEnabled (eng.globals.startRandomMs.load() > 0.0f);
}

void ShotSamplerEditor::updateFadeRndKnobState()
{
    // "Curva RND" shapes the Fade RND fade-out: disabled while Fade RND is 0.
    fadeRandomCurveKnob.setControlEnabled (eng.globals.fadeRandomMs.load() > 0.0f);
}

float ShotSamplerEditor::selectedFadeRndMaxMs() const
{
    // Fade RND maximum is proportional to the selected sample duration: max(500 ms, 100 % of the
    // sample). With no sample selected the classic 500 ms range is shown.
    if (selectedId >= 0 && eng.isSlotInUse (selectedId))
    {
        const auto& s = eng.slotById (selectedId);
        if (s.owner != nullptr)
            return shotsampler::fadeRandomMaxMs (s.owner->lengthSeconds());
    }
    return shotsampler::kFadeRandomBaseMaxMs;
}

void ShotSamplerEditor::updateFadeRndKnobRange()
{
    const float maxMs = selectedFadeRndMaxMs();
    fadeRandomKnob.setMaxValue ((double) maxMs);

    // The stored value is NOT clamped down when a shorter sample is selected: it is only displayed
    // clamped to the current knob range, and the engine caps each trigger proportionally to the
    // sample actually played. That way a big Fade RND set on a long sample survives selecting a
    // short one (and saving/reloading the project).
    const double shown = juce::jmin ((double) eng.globals.fadeRandomMs.load (std::memory_order_relaxed),
                                     (double) maxMs);
    fadeRandomKnob.setValue (shown, false);

    updateFadeRndKnobState();
    waveform.repaint();   // the Fade RND zone uses the same proportional cap
}

void ShotSamplerEditor::setSampleAccent (juce::Colour c)
{
    gainKnob.setAccent (c);
    panKnob.setAccent (c);
    pitchKnob.setAccent (c);
    centsKnob.setAccent (c);
    timeKnob.setAccent (c);
    trimKnob.setAccent (c);
    modeSwitch.setAccent (c);
    reverseSwitch.setAccent (c);
    gateSwitch.setAccent (c);
}

void ShotSamplerEditor::syncGlobalControls()
{
    randomSwitch.setState (eng.globals.randomMode.load(), false);
    repeatSwitch.setState (eng.globals.allowRepeat.load(), false);
    fadeSwitch.setState (eng.globals.fadeEnabled.load(), false);
    startClickSwitch.setState (eng.globals.allowStartClick.load(), false);
    trimAllSwitch.setState (eng.globals.trimLinkAll.load(), false);
    applyAllSwitch.setState (eng.globals.applyAllLink.load(), false);

    fadeKnob.setValue (eng.globals.fadeMs.load(), false);
    doubleHitKnob.setValue (eng.globals.doubleHitMs.load(), false);
    releaseKnob.setValue (eng.globals.releaseMs.load(), false);
    velocityKnob.setValue (eng.globals.velocity.load(), false);
    masterKnob.setValue (eng.globals.masterDb.load(), false);
    startRandomKnob.setValue (eng.globals.startRandomMs.load(), false);
    fadeRandomCurveKnob.setValue (eng.globals.fadeRandomCurve.load(), false);

    updateFadeKnobStates();
    updateRepeatSwitchState();
    updateStartClickSwitchState();
    updateFadeRndKnobRange();     // dynamic max + clamped value + "Curva RND" state
}

void ShotSamplerEditor::syncSampleControls()
{
    const bool has = selectedId >= 0 && eng.isSlotInUse (selectedId);

    if (has)
    {
        const auto& s = eng.slotById (selectedId);
        setSampleAccent (juce::Colour (s.colourArgb));

        gainKnob.setValue (s.params.gainDb.load(), false);
        panKnob.setValue (s.params.pan.load(), false);
        pitchKnob.setValue (s.params.semis.load(), false);
        centsKnob.setValue (s.params.cents.load(), false);
        timeKnob.setValue (shotsampler::timeOffsetFromPct (s.params.timePct.load()), false);
        trimKnob.setValue (s.params.trimPct.load(), false);
        modeSwitch.setIndex (s.params.mode.load(), false);
        reverseSwitch.setState (s.params.reverse.load(), false);
        gateSwitch.setState (s.params.gate.load(), false);

        gainKnob.setControlEnabled (true);
        panKnob.setControlEnabled (true);
        pitchKnob.setControlEnabled (true);
        centsKnob.setControlEnabled (true);
        trimKnob.setControlEnabled (true);
        modeSwitch.setControlEnabled (true);
        reverseSwitch.setControlEnabled (true);
        gateSwitch.setControlEnabled (true);
        updateTimeKnobState();
    }
    else
    {
        setSampleAccent (theme::accent);

        gainKnob.setValue (0.0, false);
        panKnob.setValue (0.0, false);
        pitchKnob.setValue (0.0, false);
        centsKnob.setValue (0.0, false);
        timeKnob.setValue (0.0, false);   // Time 0 = original duration
        trimKnob.setValue (shotsampler::kTrimDefaultPct, false);   // Trim 50 % by default
        modeSwitch.setIndex (0, false);
        reverseSwitch.setState (false, false);
        gateSwitch.setState (false, false);

        gainKnob.setControlEnabled (false);
        panKnob.setControlEnabled (false);
        pitchKnob.setControlEnabled (false);
        centsKnob.setControlEnabled (false);
        timeKnob.setControlEnabled (false);
        trimKnob.setControlEnabled (false);
        modeSwitch.setControlEnabled (false);
        reverseSwitch.setControlEnabled (false);
        gateSwitch.setControlEnabled (false);
    }

    updateFadeRndKnobRange();     // selecting another sample changes the Fade RND maximum
}

int ShotSamplerEditor::selectedUiIndex() const
{
    return selectedId < 0 ? -1 : eng.findUiIndexForSlotId (selectedId);
}

void ShotSamplerEditor::refreshAll()
{
    if (selectedId >= 0 && ! eng.isSlotInUse (selectedId))
        selectedId = -1;

    if (playingId >= 0 && ! eng.isSlotInUse (playingId))
        playingId = -1;

    listPanel.setSelected (selectedUiIndex());
    listPanel.setPlayingSlot (playingId >= 0 ? eng.findUiIndexForSlotId (playingId) : -1);
    listPanel.refresh();

    waveform.setSlot (selectedId);
    syncGlobalControls();
    syncSampleControls();
    repaint();
}

// ================================================================================================
// Actions
// ================================================================================================

void ShotSamplerEditor::selectSlotById (int slotId, bool audition)
{
    selectedId = (slotId >= 0 && eng.isSlotInUse (slotId)) ? slotId : -1;

    listPanel.setSelected (selectedUiIndex());
    waveform.setSlot (selectedId);
    syncSampleControls();

    if (audition && selectedId >= 0)
    {
        const int ui = eng.findUiIndexForSlotId (selectedId);
        if (ui >= 0)
            eng.auditionSlot (ui);
    }
}

void ShotSamplerEditor::withSelectedSlot (const std::function<void (shotsampler::SampleSlot&)>& fn)
{
    if (selectedId < 0 || ! eng.isSlotInUse (selectedId))
        return;

    fn (eng.slotById (selectedId));
}

void ShotSamplerEditor::showStatus (const juce::String& text, bool isError)
{
    statusText = text;
    statusIsError = isError;
    statusShownAt = juce::Time::getMillisecondCounterHiRes();
    repaint (statusArea());
}

void ShotSamplerEditor::addFiles (const juce::StringArray& paths)
{
    int added = 0, failed = 0, full = 0;
    juce::String firstError;
    int firstNewId = -1;

    for (const auto& p : paths)
    {
        const juce::File f (p);

        if (! f.existsAsFile() || ! shotsampler::SampleLoader::isSupportedExtension (p))
        {
            ++failed;
            continue;
        }

        if (eng.getNumSlots() >= shotsampler::kMaxSlots)
        {
            ++full;
            continue;
        }

        juce::String err;
        const int idx = eng.addFile (f, err);

        if (idx >= 0)
        {
            if (firstNewId < 0)
                firstNewId = eng.slotIdAt (idx);
            ++added;
        }
        else
        {
            ++failed;
            if (firstError.isEmpty())
                firstError = err;
        }
    }

    if (added > 0 || failed > 0 || full > 0)
    {
        refreshAll();
        proc.updateHostDisplay();
    }

    if (selectedId < 0 && firstNewId >= 0)
        selectSlotById (firstNewId, false);

    if (added > 0)
    {
        juce::String msg = theme::u8 ("Se ") + (added == 1 ? theme::u8 ("a\u00F1adi\u00F3") : theme::u8 ("a\u00F1adieron")) + " "
                         + juce::String (added) + (added == 1 ? " sample" : " samples");

        if (failed > 0)
            msg << theme::u8 ("   \u00B7   ") << failed << " ignorado" << (failed == 1 ? "" : "s") << theme::u8 (" (no compatible)");
        if (full > 0)
            msg << theme::u8 ("   \u00B7   l\u00EDmite de 30 alcanzado: ") << full << " ignorado" << (full == 1 ? "" : "s");

        showStatus (msg, false);
    }
    else if (full > 0)
    {
        showStatus (theme::u8 ("M\u00E1ximo 30 samples alcanzado: no se a\u00F1adi\u00F3 ninguno"), true);
    }
    else if (failed > 0)
    {
        showStatus (firstError.isNotEmpty() ? (theme::u8 ("No se pudo a\u00F1adir: ") + firstError)
                                            : theme::u8 ("Archivos no compatibles (usa WAV, AIFF, FLAC, MP3, OGG o WavPack .wv)"), true);
    }
}

void ShotSamplerEditor::openAddDialog()
{
    chooser = std::make_unique<juce::FileChooser> (theme::u8 ("A\u00F1adir samples"), juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                    "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg;*.wv");

    auto safe = juce::Component::SafePointer<ShotSamplerEditor> (this);

    chooser->launchAsync (juce::FileBrowserComponent::openMode
                              | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectMultipleItems,
                          [safe] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr)
                                  return;

                              const auto results = fc.getResults();
                              if (results.isEmpty())
                                  return;

                              juce::StringArray paths;
                              for (const auto& f : results)
                                  paths.add (f.getFullPathName());

                              safe->addFiles (paths);
                          });
}

void ShotSamplerEditor::clearAllSamples()
{
    const int count = eng.getNumSlots();

    if (count <= 0)
    {
        showStatus (theme::u8 ("No hay samples que quitar"), false);
        return;
    }

    auto safe = juce::Component::SafePointer<ShotSamplerEditor> (this);
    const juce::String question = theme::u8 ("\u00BFQuitar los ") + juce::String (count)
                                + (count == 1 ? theme::u8 (" sample de la lista?") : theme::u8 (" samples de la lista?"));

    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::QuestionIcon)
                                      .withTitle (theme::u8 ("Quitar todos los samples"))
                                      .withMessage (question)
                                      .withButton (theme::u8 ("Quitar todos"))
                                      .withButton ("Cancelar")
                                      .withAssociatedComponent (this),
                                  [safe] (int result)
                                  {
                                      if (safe == nullptr || result != 1)
                                          return;

                                      auto& ed = *safe;
                                      ed.eng.removeAllSlots();
                                      ed.selectedId = -1;
                                      ed.playingId = -1;
                                      ed.listPanel.setPlayingSlot (-1);
                                      ed.listPanel.setSelected (-1);
                                      ed.refreshAll();
                                      ed.showStatus (theme::u8 ("Se quitaron todos los samples"), false);
                                      ed.proc.updateHostDisplay();
                                  });
}

void ShotSamplerEditor::openReplaceDialog (int slotId)
{
    pendingReplaceId = slotId;

    chooser = std::make_unique<juce::FileChooser> ("Reemplazar archivo", juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                    "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg;*.wv");

    auto safe = juce::Component::SafePointer<ShotSamplerEditor> (this);

    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr)
                                  return;

                              auto& ed = *safe;
                              const int id = ed.pendingReplaceId;
                              ed.pendingReplaceId = -1;

                              const auto results = fc.getResults();
                              if (results.isEmpty() || id < 0)
                                  return;

                              const int ui = ed.eng.findUiIndexForSlotId (id);
                              if (ui < 0)
                                  return;

                              juce::String err;
                              const int newUi = ed.eng.replaceSlotFile (ui, results[0], err);

                              if (newUi >= 0)
                              {
                                  ed.refreshAll();
                                  ed.selectSlotById (id, false);
                                  ed.showStatus ("Sample reemplazado: " + results[0].getFileName(), false);
                                  ed.proc.updateHostDisplay();
                              }
                              else
                              {
                                  ed.showStatus (err.isNotEmpty() ? ("No se pudo reemplazar: " + err) : "No se pudo reemplazar el archivo", true);
                              }
                          });
}

void ShotSamplerEditor::removeSlotByUiIndex (int uiIndex)
{
    const int id = eng.slotIdAt (uiIndex);
    if (id < 0)
        return;

    const juce::String removedName = eng.slotAt (uiIndex).fileName;
    const bool wasSelected = (id == selectedId);

    if (wasSelected)
        selectedId = -1;

    if (id == playingId)
    {
        playingId = -1;
        listPanel.setPlayingSlot (-1);
    }

    eng.removeSlot (uiIndex);

    // If the removed sample was the edited one, move the selection to its neighbour
    // (the one that now occupies the same row, or the previous one if it was the last).
    int selectAfter = -1;
    if (wasSelected)
    {
        const int newCount = eng.getNumSlots();
        if (newCount > 0)
            selectAfter = eng.slotIdAt (juce::jmin (uiIndex, newCount - 1));
    }

    refreshAll();

    if (selectAfter >= 0)
        selectSlotById (selectAfter, false);

    showStatus (theme::u8 ("Sample eliminado: ") + removedName, false);
    proc.updateHostDisplay();
}

void ShotSamplerEditor::handleRowMenu (int uiIndex)
{
    const int slotId = eng.slotIdAt (uiIndex);
    if (slotId < 0)
        return;

    juce::PopupMenu menu;
    menu.addItem (1, "Escuchar");
    menu.addItem (2, "Reemplazar archivo...");
    menu.addItem (3, theme::u8 ("Reiniciar par\u00E1metros"));
    menu.addSeparator();
    menu.addItem (4, "Eliminar");
    menu.addSeparator();
    menu.addItem (5, theme::u8 ("Reordenar por nombre (autom\u00E1tico)"), eng.isManualOrder());

    auto safe = juce::Component::SafePointer<ShotSamplerEditor> (this);
    const auto mouse = juce::Desktop::getInstance().getMainMouseSource().getScreenPosition();

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (juce::Rectangle<int> ((int) mouse.x, (int) mouse.y, 1, 1)),
                        [safe, slotId] (int result)
                        {
                            if (safe == nullptr || result == 0)
                                return;

                            auto& ed = *safe;
                            const int ui = ed.eng.findUiIndexForSlotId (slotId);
                            if (ui < 0)
                                return;

                            switch (result)
                            {
                                case 1:
                                    ed.selectSlotById (slotId, true);
                                    break;

                                case 2:
                                    ed.openReplaceDialog (slotId);
                                    break;

                                case 3:
                                    ed.eng.resetSlotParams (ui);
                                    ed.syncSampleControls();
                                    ed.waveform.refresh();
                                    ed.showStatus (theme::u8 ("Par\u00E1metros reiniciados"), false);
                                    break;

                                case 4:
                                    ed.removeSlotByUiIndex (ui);
                                    break;

                                case 5:
                                    ed.eng.sortByName();
                                    ed.refreshAll();
                                    ed.showStatus (theme::u8 ("Lista ordenada por nombre (modo autom\u00E1tico)"), false);
                                    ed.proc.updateHostDisplay();
                                    break;

                                default:
                                    break;
                            }
                        });
}

// ================================================================================================
// Timer
// ================================================================================================

void ShotSamplerEditor::timerCallback()
{
    eng.collectGarbage();

    const uint32_t rev = eng.getStateRevision();
    if (rev != lastSeenRevision)
    {
        lastSeenRevision = rev;
        refreshAll();
    }

    const uint32_t tc = eng.getTriggerCounter();
    const double now = juce::Time::getMillisecondCounterHiRes();

    if (tc != lastSeenTriggerCounter)
    {
        lastSeenTriggerCounter = tc;
        const int id = eng.getLastTriggeredSlot();

        if (id != playingId)
        {
            playingId = id;
            listPanel.setPlayingSlot (playingId >= 0 ? eng.findUiIndexForSlotId (playingId) : -1);
        }

        playingShownAt = now;
    }
    else if (playingId >= 0 && now - playingShownAt > 190.0)
    {
        playingId = -1;
        listPanel.setPlayingSlot (-1);
    }

    if (statusText.isNotEmpty() && now - statusShownAt > 4500.0)
    {
        statusText.clear();
        repaint (statusArea());
    }
}

// ================================================================================================
// File drag & drop
// ================================================================================================

bool ShotSamplerEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    return ! files.isEmpty();
}

void ShotSamplerEditor::fileDragEnter (const juce::StringArray&, int, int)
{
    if (! dragOver)
    {
        dragOver = true;
        repaint();
    }
}

void ShotSamplerEditor::fileDragMove (const juce::StringArray&, int, int)
{
    if (! dragOver)
    {
        dragOver = true;
        repaint();
    }
}

void ShotSamplerEditor::fileDragExit (const juce::StringArray&)
{
    if (dragOver)
    {
        dragOver = false;
        repaint();
    }
}

void ShotSamplerEditor::filesDropped (const juce::StringArray& files, int, int)
{
    dragOver = false;
    repaint();
    addFiles (files);
}

// ================================================================================================
// Layout
// ================================================================================================

namespace
{
    constexpr int kTopBarH = 142;   // extra row under Inicio RND for the "Permitir clic" switch
    constexpr int kPad = 12;
    constexpr int kStatusH = 22;
    constexpr int kSamplePanelH = 150;   // knobs + Trim group card (no hint paragraph)

    // Sample panel: 5 knobs (Ganancia, Pan, Pitch, Cents, Time), the Trim knob + "Aplicar a todos"
    // switch inside one group card, and the mode + switches column on the right (636 px min width).
    constexpr int kSampleRightX = 478;
    constexpr int kSampleRightW = 150;

    // Group cards: Inicio RND + "Permitir clic" (top bar) and Trim + "Aplicar a todos" (sample panel).
    constexpr int kStartGroupX = 494, kStartGroupY = 5,  kStartGroupW = 136, kStartGroupH = 132;
    constexpr int kTrimGroupX  = 317, kTrimGroupY  = 6,  kTrimGroupW  = 152, kTrimGroupH  = 130;
}

juce::Rectangle<int> ShotSamplerEditor::listArea() const
{
    // the list column grows a bit with the window (310 px at the minimum size, capped at 400 px)
    const int listW = juce::jlimit (300, 400, (int) std::lround ((double) getWidth() * 0.316));
    return { kPad, kTopBarH + 8, listW, getHeight() - kTopBarH - 8 - kStatusH };
}

juce::Rectangle<int> ShotSamplerEditor::waveArea() const
{
    const auto list = listArea();
    const int x = list.getRight() + 10;
    const int contentH = getHeight() - kTopBarH - 8 - kStatusH;
    // The sample panel is a compact fixed-height strip; the waveform takes all the remaining height.
    const int waveH = juce::jmax (220, contentH - kSamplePanelH - 8);
    return { x, list.getY(), getWidth() - x - kPad, waveH };
}

juce::Rectangle<int> ShotSamplerEditor::samplePanelArea() const
{
    const auto wave = waveArea();
    const int y = wave.getBottom() + 8;
    return { wave.getX(), y, wave.getWidth(), listArea().getBottom() - y };
}

juce::Rectangle<int> ShotSamplerEditor::statusArea() const
{
    return { 16, getHeight() - kStatusH + 2, getWidth() - 32, 16 };
}

void ShotSamplerEditor::resized()
{
    listPanel.setBounds (listArea());
    waveform.setBounds (waveArea());

    // ---- top bar ----
    randomSwitch.setBounds (20, 62, 140, 20);
    repeatSwitch.setBounds (20, 86, 150, 20);

    fadeKnob.setBounds        (180, 9, 62, 100);
    doubleHitKnob.setBounds   (242, 9, 62, 100);
    releaseKnob.setBounds     (304, 9, 62, 100);
    velocityKnob.setBounds    (366, 9, 62, 100);
    masterKnob.setBounds      (428, 9, 62, 100);
    startRandomKnob.setBounds (531, 9, 62, 100);
    startClickSwitch.setBounds (kStartGroupX + 3, 112, kStartGroupW - 6, 20);   // inside Inicio RND card
    fadeRandomKnob.setBounds  (635, 9, 62, 100);
    fadeRandomCurveKnob.setBounds (697, 9, 62, 100);

    fadeSwitch.setBounds (778, 61, 190, 20);

    // ---- per-sample controls ----
    const auto sp = samplePanelArea();

    gainKnob.setBounds      (sp.getX() + 8,   sp.getY() + 10, 60, 96);
    panKnob.setBounds       (sp.getX() + 68,  sp.getY() + 10, 60, 96);
    pitchKnob.setBounds     (sp.getX() + 128, sp.getY() + 10, 60, 96);
    centsKnob.setBounds     (sp.getX() + 188, sp.getY() + 10, 60, 96);
    timeKnob.setBounds      (sp.getX() + 248, sp.getY() + 10, 60, 96);

    // Trim knob + "Aplicar a todos" switch live inside the same group card.
    trimKnob.setBounds      (sp.getX() + kTrimGroupX + 46, sp.getY() + 10, 60, 96);
    trimAllSwitch.setBounds (sp.getX() + kTrimGroupX + 3, sp.getY() + 110, kTrimGroupW - 6, 20);

    const int rx = sp.getX() + kSampleRightX;
    modeSwitch.setBounds     (rx, sp.getY() + 17, kSampleRightW, 26);
    applyAllSwitch.setBounds (rx, sp.getY() + 47, kSampleRightW, 20);
    reverseSwitch.setBounds  (rx, sp.getY() + 69, kSampleRightW, 20);
    gateSwitch.setBounds     (rx, sp.getY() + 91, kSampleRightW, 20);
}

// ================================================================================================
// Painting
// ================================================================================================

void ShotSamplerEditor::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg);

    const int w = getWidth();

    // ---------------- top bar background ----------------
    {
        const juce::Rectangle<int> tb (0, 0, w, kTopBarH);
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xFF1F232A), 0.0f, 0.0f,
                                                 juce::Colour (0xFF15181D), 0.0f, (float) kTopBarH, false));
        g.fillRect (tb);
        g.setColour (theme::strokeSoft);
        g.fillRect (0, kTopBarH - 1, w, 1);

        // separators
        g.setColour (theme::strokeSoft);
        g.fillRect (178, 24, 1, 94);
        g.fillRect (770, 24, 1, 94);

        // group card: Inicio RND + "Permitir clic" (one visual unit)
        {
            const juce::Rectangle<float> card ((float) kStartGroupX, (float) kStartGroupY,
                                               (float) kStartGroupW, (float) kStartGroupH);
            g.setColour (juce::Colour (0xFF20252D));
            g.fillRoundedRectangle (card, 9.0f);
            g.setColour (theme::accent.withAlpha (0.38f));
            g.drawRoundedRectangle (card.reduced (0.5f), 8.5f, 1.0f);
        }

        // title
        g.setFont (theme::font (19.0f, true));
        const float shotW = theme::textWidth ("SHOT ", 19.0f, true);
        g.setColour (theme::text);
        g.drawText ("SHOT", juce::Rectangle<float> (20.0f, 12.0f, 80.0f, 24.0f), juce::Justification::centredLeft, false);
        g.setColour (theme::accent);
        g.drawText ("SAMPLER", juce::Rectangle<float> (20.0f + shotW, 12.0f, 120.0f, 24.0f), juce::Justification::centredLeft, false);

        g.setFont (theme::font (9.0f, true));
        g.setColour (theme::textFaint);
        g.drawText (theme::u8 ("SAMPLER INSTRUMENT  \u00B7  VST3"), juce::Rectangle<float> (21.0f, 38.0f, 160.0f, 14.0f), juce::Justification::centredLeft, false);
    }

    // ---------------- sample controls panel ----------------
    {
        const auto sp = samplePanelArea();
        g.setColour (theme::panel);
        g.fillRoundedRectangle (sp.toFloat(), 10.0f);
        g.setColour (theme::strokeSoft);
        g.drawRoundedRectangle (sp.toFloat().reduced (0.5f), 9.5f, 1.0f);

        // group card: Trim + "Aplicar a todos" (one visual unit, tinted with the sample colour)
        {
            juce::Colour cardAccent = theme::accent;
            if (selectedId >= 0 && eng.isSlotInUse (selectedId))
                cardAccent = juce::Colour (eng.slotById (selectedId).colourArgb);

            const juce::Rectangle<float> card (sp.getX() + (float) kTrimGroupX, sp.getY() + (float) kTrimGroupY,
                                               (float) kTrimGroupW, (float) kTrimGroupH);
            g.setColour (theme::panelHi.withAlpha (0.85f));
            g.fillRoundedRectangle (card, 9.0f);
            g.setColour (cardAccent.withAlpha (0.40f));
            g.drawRoundedRectangle (card.reduced (0.5f), 8.5f, 1.0f);
        }

        // "MODO" caption above the segmented switch
        g.setFont (theme::font (9.5f, true));
        g.setColour (theme::textDim);
        g.drawText ("MODO", sp.getX() + kSampleRightX, sp.getY() + 3, 120, 12, juce::Justification::centredLeft, false);
    }

    // ---------------- status line ----------------
    {
        const bool hasStatus = statusText.isNotEmpty();
        g.setFont (theme::font (10.5f));
        g.setColour (hasStatus ? (statusIsError ? theme::danger : theme::textDim.brighter (0.2f)) : theme::textFaint);
        g.drawText (hasStatus ? statusText
                              : theme::u8 ("Arrastra samples desde el navegador de FL Studio o pulsa A\u00F1adir   \u00B7   Clic en un sample para escucharlo y editarlo"),
                    statusArea(), juce::Justification::centredLeft, true);
    }
}

void ShotSamplerEditor::paintOverChildren (juce::Graphics& g)
{
    if (! dragOver)
        return;

    g.setColour (juce::Colours::black.withAlpha (0.66f));
    g.fillRect (getLocalBounds());

    auto r = getLocalBounds().toFloat().reduced (10.0f);
    juce::Path outline;
    outline.addRoundedRectangle (r, 12.0f);

    const float dashLens[] = { 12.0f, 8.0f };
    juce::Path dashed;
    juce::PathStrokeType stroke (2.0f);
    stroke.createDashedStroke (dashed, outline, dashLens, 2);

    g.setColour (theme::accent);
    g.strokePath (dashed, stroke);

    g.setFont (theme::font (22.0f, true));
    g.setColour (theme::accent);
    g.drawText (theme::u8 ("SUELTA PARA A\u00D1ADIR SAMPLES"), getLocalBounds().withTrimmedTop (-26), juce::Justification::centred, false);

    g.setFont (theme::font (12.0f));
    g.setColour (theme::textDim);
    g.drawText (theme::u8 ("WAV  \u00B7  AIFF  \u00B7  FLAC  \u00B7  MP3  \u00B7  OGG  \u00B7  WV     \u00B7     m\u00E1ximo 30 samples"),
                getLocalBounds().withTrimmedTop (34), juce::Justification::centred, false);
}
