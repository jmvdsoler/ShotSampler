#pragma once

#include "Theme.h"
#include "../dsp/Engine.h"
#include <functional>
#include <vector>

// ================================================================================================
// Waveform display for the selected sample: header info, trimmed region, draggable Start/End
// handles and click-to-audition.
// ================================================================================================
class WaveformView : public juce::Component
{
public:
    explicit WaveformView (shotsampler::Engine& engine);

    void setSlot (int slotId);      // physical slot id, -1 = none
    void refresh();

    std::function<void()> onParamsChanged;

    void paint (juce::Graphics& g) override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent& e) override;

private:
    enum class Handle { None, Start, End };

    bool hasValidSlot() const;
    const shotsampler::SampleSlot* currentSlot() const;
    juce::Rectangle<float> waveRect() const;
    float xForHandle (Handle h) const;
    Handle handleAt (juce::Point<float> p) const;
    void computePeaks();
    void setHandlePosition (Handle h, float norm);
    void resetHandle (Handle h);     // double click / middle click on a handle: Start -> 0, End -> 1

    shotsampler::Engine& engine;
    int slotId = -1;
    std::uint64_t peaksUid = 0;
    int peaksTrimStart = 0, peaksTrimEnd = 0;   // trim window the cached peaks were computed for
    std::vector<float> peaksMin, peaksMax;
    float displayScale = 1.0f;
    Handle drag = Handle::None, hoverHandle = Handle::None;

    static constexpr int kNumBins = 1400;
    static constexpr float kHandleGrabPx = 9.0f;
};
