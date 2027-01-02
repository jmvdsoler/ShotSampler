#include "Widgets.h"

// ================================================================================================
// KnobControl
// ================================================================================================

KnobControl::KnobControl() = default;

void KnobControl::configure (const juce::String& labelText, double minValue, double maxValue, double defaultValue,
                             double stepValue, int decimalsToShow, const juce::String& suffixText, juce::Colour accentColour)
{
    label = labelText;
    minV = minValue;
    maxV = maxValue;
    defV = juce::jlimit (minV, maxV, defaultValue);
    stepV = stepValue;
    decimals = decimalsToShow;
    suffix = suffixText;
    accent = accentColour;
    value = defV;
    repaint();
}

double KnobControl::clampValue (double v) const
{
    return juce::jlimit (minV, maxV, v);
}

double KnobControl::quantise (double v) const
{
    v = clampValue (v);
    if (stepV > 0.0)
        v = defV + std::round ((v - defV) / stepV) * stepV;

    const double p = std::pow (10.0, (double) decimals);
    v = std::round (v * p) / p;
    return clampValue (v);
}

void KnobControl::setValue (double newValue, bool sendNotification)
{
    const double q = quantise (newValue);
    if (q == value)
        return;

    value = q;
    repaint();

    if (sendNotification && onValueChange != nullptr)
        onValueChange (value);
}

void KnobControl::setMaxValue (double newMaxValue)
{
    newMaxValue = juce::jmax (minV + 1.0e-6, newMaxValue);
    if (std::abs (newMaxValue - maxV) < 1.0e-9)
        return;

    maxV = newMaxValue;
    value = quantise (value);     // clamp the shown value to the new range
    repaint();
}

void KnobControl::setControlEnabled (bool shouldBeEnabled)
{
    if (enabledLook == shouldBeEnabled)
        return;

    enabledLook = shouldBeEnabled;
    if (! enabledLook)
    {
        dragging = false;
        hover = false;
    }
    repaint();
}

juce::String KnobControl::getValueText() const
{
    if (valueFormatter != nullptr)
        return valueFormatter (value);

    juce::String s = juce::String (value, decimals);
    if (suffix.isNotEmpty())
        s << " " << suffix;
    return s;
}

void KnobControl::paint (juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();

    auto labelArea = b.removeFromTop (13.0f);
    auto valueArea = b.removeFromBottom (15.0f);

    // Labels may be a little wider than the knob itself (long names on narrow knobs).
    g.setFont (theme::font (9.0f, true));
    g.setColour (enabledLook ? theme::textDim : theme::textFaint);
    g.drawText (label.toUpperCase(), labelArea.expanded (6.0f, 0.0f), juce::Justification::centred, false);

    const float side = juce::jmin (b.getWidth(), b.getHeight());
    const auto knobArea = b.withSizeKeepingCentre (side, side);
    const auto c = knobArea.getCentre();
    const float r = side * 0.5f - 2.5f;
    const float startA = juce::MathConstants<float>::pi * 1.25f;
    const float endA   = juce::MathConstants<float>::pi * 2.75f;
    const float t = (maxV > minV) ? (float) juce::jlimit (0.0, 1.0, (value - minV) / (maxV - minV)) : 0.0f;

    const juce::PathStrokeType arcStroke (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

    juce::Path trackPath;
    trackPath.addCentredArc (c.x, c.y, r, r, 0.0f, startA, endA - startA, true);
    g.setColour (theme::track);
    g.strokePath (trackPath, arcStroke);

    if (t > 0.001f)
    {
        juce::Path valuePath;
        valuePath.addCentredArc (c.x, c.y, r, r, 0.0f, startA, (endA - startA) * t, true);
        g.setColour (enabledLook ? accent : theme::textFaint);
        g.strokePath (valuePath, arcStroke);
    }

    // knob body
    const float bodyR = r - 7.5f;
    juce::ColourGradient grad (enabledLook ? theme::knobBodyHi : theme::knobBody,
                               c.x, c.y - bodyR,
                               enabledLook ? theme::knobBody : theme::knobBody.darker (0.25f),
                               c.x, c.y + bodyR, false);
    g.setGradientFill (grad);
    g.fillEllipse (c.x - bodyR, c.y - bodyR, bodyR * 2.0f, bodyR * 2.0f);
    g.setColour (juce::Colours::black.withAlpha (0.55f));
    g.drawEllipse (c.x - bodyR, c.y - bodyR, bodyR * 2.0f, bodyR * 2.0f, 1.0f);

    // pointer
    const float angle = startA + (endA - startA) * t;
    const float sx = std::sin (angle), cy = -std::cos (angle);
    const float outer = bodyR * 0.74f;
    const float inner = bodyR * 0.22f;

    g.setColour (enabledLook ? ((hover || dragging) ? juce::Colours::white : accent) : theme::textFaint);
    g.drawLine (c.x + sx * inner, c.y + cy * inner, c.x + sx * outer, c.y + cy * outer, 2.4f);
    g.setColour (juce::Colours::black.withAlpha (0.35f));
    g.fillEllipse (c.x - 2.0f, c.y - 2.0f, 4.0f, 4.0f);

    // value readout
    g.setFont (theme::font (10.5f, true));
    g.setColour (enabledLook ? theme::text : theme::textFaint);
    g.drawText (getValueText(), valueArea, juce::Justification::centred, false);
}

void KnobControl::mouseDown (const juce::MouseEvent& e)
{
    if (! enabledLook)
        return;

    // Middle mouse button (pressing the scroll wheel) does the same as a double click:
    // it returns the knob to its default value and does not start a drag.
    if (e.mods.isMiddleButtonDown())
    {
        setValue (defV, true);
        return;
    }

    dragging = true;
    dragStartValue = value;
    dragStartY = e.getPosition().y;
    setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    repaint();
}

void KnobControl::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging || ! enabledLook)
        return;

    const double dy = (double) (dragStartY - e.getPosition().y);
    const double fine = e.mods.isShiftDown() ? 0.15 : 1.0;
    const double range = maxV - minV;
    const double newValue = dragStartValue + dy * (range / 190.0) * fine;
    setValue (newValue, true);
}

void KnobControl::mouseUp (const juce::MouseEvent&)
{
    if (! dragging)
        return;

    dragging = false;
    setMouseCursor (juce::MouseCursor::NormalCursor);
    repaint();
}

void KnobControl::mouseDoubleClick (const juce::MouseEvent&)
{
    if (! enabledLook)
        return;

    setValue (defV, true);
}

void KnobControl::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
{
    if (! enabledLook)
        return;

    const double step = stepV > 0.0 ? stepV : (maxV - minV) / 100.0;
    const double dir = wheel.deltaY > 0.0f ? 1.0 : (wheel.deltaY < 0.0f ? -1.0 : 0.0);
    if (dir != 0.0)
        setValue (value + dir * step, true);
}

void KnobControl::mouseEnter (const juce::MouseEvent&)
{
    hover = true;
    repaint();
}

void KnobControl::mouseExit (const juce::MouseEvent&)
{
    hover = false;
    repaint();
}

// ================================================================================================
// SwitchButton
// ================================================================================================

SwitchButton::SwitchButton (const juce::String& labelText, juce::Colour accentColour, bool initialState)
    : label (labelText), accent (accentColour), on (initialState)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void SwitchButton::setState (bool shouldBeOn, bool sendNotification)
{
    if (on == shouldBeOn)
        return;

    on = shouldBeOn;
    repaint();

    if (sendNotification && onChange != nullptr)
        onChange (on);
}

void SwitchButton::paint (juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();

    const float pillH = 18.0f;
    const float pillW = 34.0f;
    auto pill = juce::Rectangle<float> (b.getX(), b.getCentreY() - pillH * 0.5f, pillW, pillH);

    // Disabled switches are clearly dimmed and ignore clicks (e.g. "Permitir repetir" without Random).
    const bool active = enabledLook;
    g.setColour (active ? (on ? accent : (hover ? theme::track.brighter (0.15f) : theme::track))
                        : theme::track.darker (0.25f));
    g.fillRoundedRectangle (pill, pillH * 0.5f);
    g.setColour (active ? (on ? accent.brighter (0.3f) : theme::stroke)
                        : theme::strokeSoft);
    g.drawRoundedRectangle (pill.reduced (0.5f), pillH * 0.5f - 0.5f, 1.0f);

    const float d = 14.0f;
    const float kx = on ? pill.getRight() - d - 2.0f : pill.getX() + 2.0f;
    const auto knob = juce::Rectangle<float> (kx, pill.getCentreY() - d * 0.5f, d, d);
    g.setColour (! active ? theme::textFaint
                          : (on ? juce::Colour (0xFF15171A) : juce::Colour (0xFFAEB6C2)));
    g.fillEllipse (knob);

    g.setFont (theme::font (10.5f, true));
    g.setColour (! active ? theme::textFaint
                          : (on ? theme::text : (hover ? theme::textDim.brighter (0.3f) : theme::textDim)));
    g.drawText (label.toUpperCase(), b.withTrimmedLeft (pillW + 8.0f), juce::Justification::centredLeft, true);
}

void SwitchButton::mouseUp (const juce::MouseEvent& e)
{
    if (! enabledLook || ! e.mouseWasClicked())
        return;

    if (getLocalBounds().contains (e.getPosition()))
        setState (! on, true);
}

// ================================================================================================
// SegmentedSwitch
// ================================================================================================

SegmentedSwitch::SegmentedSwitch (const juce::String& leftText, const juce::String& rightText, juce::Colour accentColour)
    : accent (accentColour)
{
    texts[0] = leftText;
    texts[1] = rightText;
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void SegmentedSwitch::setIndex (int newIndex, bool sendNotification)
{
    newIndex = juce::jlimit (0, 1, newIndex);
    if (index == newIndex)
        return;

    index = newIndex;
    repaint();

    if (sendNotification && onChange != nullptr)
        onChange (index);
}

int SegmentedSwitch::indexForX (int x) const noexcept
{
    return x >= getWidth() / 2 ? 1 : 0;
}

void SegmentedSwitch::paint (juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    g.setColour (theme::track);
    g.fillRoundedRectangle (b, 6.0f);

    const auto leftHalf = b.removeFromLeft (b.getWidth() * 0.5f);
    const auto selected = (index == 1) ? b : leftHalf;

    juce::Rectangle<float> inner = selected.reduced (2.0f);
    g.setColour (enabledLook ? accent : theme::textFaint.withAlpha (0.5f));
    g.fillRoundedRectangle (inner, 4.5f);

    auto leftArea = getLocalBounds().withWidth (getWidth() / 2);
    auto rightArea = getLocalBounds().withTrimmedLeft (getWidth() / 2);

    g.setFont (theme::font (10.0f, true));

    auto drawLabel = [&] (const juce::String& text, juce::Rectangle<int> area, int option)
    {
        const bool isSelected = index == option;
        juce::Colour c;
        if (isSelected)
            c = enabledLook ? juce::Colour (0xFF15171A) : theme::bg;
        else
            c = (hoverIndex == option && enabledLook) ? theme::text : theme::textDim;

        g.setColour (c);
        g.drawText (text.toUpperCase(), area, juce::Justification::centred, false);
    };

    drawLabel (texts[0], leftArea, 0);
    drawLabel (texts[1], rightArea, 1);
}

void SegmentedSwitch::mouseUp (const juce::MouseEvent& e)
{
    if (! enabledLook || ! e.mouseWasClicked())
        return;

    if (getLocalBounds().contains (e.getPosition()))
        setIndex (indexForX (e.getPosition().x), true);
}

void SegmentedSwitch::mouseMove (const juce::MouseEvent& e)
{
    const int h = getLocalBounds().contains (e.getPosition()) ? indexForX (e.getPosition().x) : -1;
    if (h != hoverIndex)
    {
        hoverIndex = h;
        repaint();
    }
}

// ================================================================================================
// FlatButton
// ================================================================================================

FlatButton::FlatButton (const juce::String& buttonText, juce::Colour buttonColour, juce::Colour buttonTextColour)
    : text (buttonText), colour (buttonColour), textColour (buttonTextColour)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void FlatButton::paint (juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();

    juce::Colour c = colour;
    if (! enabledLook) c = theme::track;
    else if (pressed)  c = colour.darker (0.25f);
    else if (hover)    c = colour.brighter (0.12f);

    g.setColour (c);
    g.fillRoundedRectangle (b, 6.0f);

    g.setFont (theme::font (10.5f, true));
    g.setColour (enabledLook ? textColour : theme::textFaint);
    g.drawText (text.toUpperCase(), getLocalBounds(), juce::Justification::centred, false);
}

void FlatButton::mouseDown (const juce::MouseEvent&)
{
    if (! enabledLook)
        return;

    pressed = true;
    repaint();
}

void FlatButton::mouseUp (const juce::MouseEvent& e)
{
    const bool wasPressed = pressed;
    pressed = false;
    repaint();

    if (wasPressed && enabledLook && e.mouseWasClicked() && getLocalBounds().contains (e.getPosition()))
        if (onClick != nullptr)
            onClick();
}
