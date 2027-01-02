#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/WaveformView.h"
#include "ui/SampleListPanel.h"

class ShotSamplerAudioProcessor;

class ShotSamplerEditor : public juce::AudioProcessorEditor,
                          public juce::FileDragAndDropTarget,
                          private juce::Timer
{
public:
    explicit ShotSamplerEditor (ShotSamplerAudioProcessor& processor);
    ~ShotSamplerEditor() override;

    void paint (juce::Graphics& g) override;
    void paintOverChildren (juce::Graphics& g) override;
    void resized() override;

    // FileDragAndDropTarget
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray& files, int x, int y) override;
    void fileDragMove (const juce::StringArray& files, int x, int y) override;
    void fileDragExit (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

private:
    void timerCallback() override;

    // layout
    juce::Rectangle<int> listArea() const;
    juce::Rectangle<int> waveArea() const;
    juce::Rectangle<int> samplePanelArea() const;
    juce::Rectangle<int> statusArea() const;

    // setup
    void configureGlobalControls();
    void configureSampleControls();
    void wireCallbacks();

    // sync engine -> UI
    void syncGlobalControls();
    void syncSampleControls();
    void updateFadeKnobStates();
    void updateTimeKnobState();
    void updateRepeatSwitchState();
    void updateStartClickSwitchState();
    void updateFadeRndKnobState();
    void updateFadeRndKnobRange();
    float selectedFadeRndMaxMs() const;
    void refreshAll();

    // actions
    void selectSlotById (int slotId, bool audition);
    int  selectedUiIndex() const;
    void addFiles (const juce::StringArray& paths);
    void openAddDialog();
    void clearAllSamples();
    void openReplaceDialog (int slotId);
    void handleRowMenu (int uiIndex);
    void removeSlotByUiIndex (int uiIndex);
    void showStatus (const juce::String& text, bool isError = false);
    void withSelectedSlot (const std::function<void (shotsampler::SampleSlot&)>& fn);
    void setSampleAccent (juce::Colour c);

    ShotSamplerAudioProcessor& proc;
    shotsampler::Engine& eng;

    // state
    int selectedId = -1;
    int playingId = -1;
    double playingShownAt = 0.0;
    uint32_t lastSeenRevision = 0;
    uint32_t lastSeenTriggerCounter = 0;
    juce::String statusText;
    bool statusIsError = false;
    double statusShownAt = 0.0;
    bool dragOver = false;

    std::unique_ptr<juce::FileChooser> chooser;
    int pendingReplaceId = -1;

    // global controls
    SwitchButton randomSwitch { "Random", theme::accent, false };
    SwitchButton repeatSwitch { "Permitir repetir", theme::accent, false };
    SwitchButton fadeSwitch { "Fade entre samples", theme::accent, true };
    SwitchButton startClickSwitch { "Permitir clic", theme::accent, false };   // Inicio RND: deliberate click
    KnobControl fadeKnob, doubleHitKnob, releaseKnob, velocityKnob, masterKnob, startRandomKnob, fadeRandomKnob, fadeRandomCurveKnob;

    // per-sample controls (reused for the selected sample)
    KnobControl gainKnob, panKnob, pitchKnob, centsKnob, timeKnob, trimKnob;
    SegmentedSwitch modeSwitch { "Resample", "Stretch", theme::accent };
    SwitchButton trimAllSwitch { "Aplicar a todos", theme::accent, false };    // Trim knob -> every sample (under Trim)
    SwitchButton applyAllSwitch { "Aplicar a todos", theme::accent, false };   // Mode/Reverse/Gate -> every sample (right column)
    SwitchButton reverseSwitch { "Reverse", theme::accent, false };
    SwitchButton gateSwitch { theme::u8 ("Gate \u00B7 duraci\u00F3n"), theme::accent, false };

    // panels
    SampleListPanel listPanel;
    WaveformView waveform;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ShotSamplerEditor)
};
