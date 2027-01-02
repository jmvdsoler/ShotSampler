#pragma once

#include "Theme.h"
#include <cmath>
#include <functional>

// ================================================================================================
// Rotary knob with label + value readout. Vertical drag, Shift = fine, double click or middle
// mouse button (scroll-wheel button) = default value, mouse wheel = one step.
// ================================================================================================
class KnobControl : public juce::Component
{
public:
    KnobControl();

    void configure (const juce::String& labelText, double minValue, double maxValue, double defaultValue,
                    double stepValue, int decimalsToShow, const juce::String& suffixText, juce::Colour accentColour);

    void setValue (double newValue, bool sendNotification);
    /** Changes the maximum without notifying (used for ranges that follow the selected sample,
        e.g. Fade RND proportional to its duration). The current value is clamped to the new range. */
    void setMaxValue (double newMaxValue);
    double getValue() const noexcept { return value; }
    double getMaxValue() const noexcept { return maxV; }
    void setAccent (juce::Colour c) { accent = c; repaint(); }
    void setControlEnabled (bool shouldBeEnabled);
    bool isControlEnabled() const noexcept { return enabledLook; }
    juce::String getValueText() const;

    std::function<void (double)> onValueChange;
    std::function<juce::String (double)> valueFormatter;

    void paint (juce::Graphics& g) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;
    void mouseEnter (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

private:
    double quantise (double v) const;
    double clampValue (double v) const;

    juce::String label, suffix;
    double minV = 0.0, maxV = 1.0, defV = 0.0, stepV = 0.0, value = 0.0;
    int decimals = 0;
    juce::Colour accent = theme::accent;
    bool enabledLook = true, hover = false, dragging = false;
    double dragStartValue = 0.0;
    int dragStartY = 0;
};

// ================================================================================================
// Pill toggle switch with label.
// ================================================================================================
class SwitchButton : public juce::Component
{
public:
    SwitchButton (const juce::String& labelText, juce::Colour accentColour, bool initialState = false);

    void setState (bool shouldBeOn, bool sendNotification);
    bool getState() const noexcept { return on; }
    void setAccent (juce::Colour c) { accent = c; repaint(); }
    void setLabelText (const juce::String& t) { label = t; repaint(); }
    void setControlEnabled (bool shouldBeEnabled)
    {
        if (enabledLook == shouldBeEnabled)
            return;
        enabledLook = shouldBeEnabled;
        hover = false;
        setMouseCursor (shouldBeEnabled ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
    bool isControlEnabled() const noexcept { return enabledLook; }

    std::function<void (bool)> onChange;

    void paint (juce::Graphics& g) override;
    void mouseUp (const juce::MouseEvent& e) override;
    void mouseEnter (const juce::MouseEvent&) override { hover = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override  { hover = false; repaint(); }

private:
    juce::String label;
    juce::Colour accent;
    bool on = false, hover = false, enabledLook = true;
};

// ================================================================================================
// Two-option segmented control (e.g. RESAMPLE | STRETCH).
// ================================================================================================
class SegmentedSwitch : public juce::Component
{
public:
    SegmentedSwitch (const juce::String& leftText, const juce::String& rightText, juce::Colour accentColour);

    void setIndex (int newIndex, bool sendNotification);
    int getIndex() const noexcept { return index; }
    void setAccent (juce::Colour c) { accent = c; repaint(); }
    void setControlEnabled (bool shouldBeEnabled) { enabledLook = shouldBeEnabled; repaint(); }
    bool isControlEnabled() const noexcept { return enabledLook; }

    std::function<void (int)> onChange;

    void paint (juce::Graphics& g) override;
    void mouseUp (const juce::MouseEvent& e) override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent&) override { hoverIndex = -1; repaint(); }

private:
    int indexForX (int x) const noexcept;

    juce::String texts[2];
    int index = 0, hoverIndex = -1;
    juce::Colour accent;
    bool enabledLook = true;
};

// ================================================================================================
// Small filled button (e.g. "+ Añadir").
// ================================================================================================
class FlatButton : public juce::Component
{
public:
    FlatButton (const juce::String& buttonText, juce::Colour buttonColour,
                juce::Colour buttonTextColour = juce::Colour (0xFF15171A));

    void setControlEnabled (bool shouldBeEnabled) { enabledLook = shouldBeEnabled; repaint(); }
    void setText (const juce::String& t) { text = t; repaint(); }

    std::function<void()> onClick;

    void paint (juce::Graphics& g) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;
    void mouseEnter (const juce::MouseEvent&) override { hover = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override  { hover = false; pressed = false; repaint(); }

private:
    juce::String text;
    juce::Colour colour, textColour;
    bool hover = false, pressed = false, enabledLook = true;
};
