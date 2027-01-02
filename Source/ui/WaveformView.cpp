#include "WaveformView.h"

WaveformView::WaveformView (shotsampler::Engine& e) : engine (e)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

const shotsampler::SampleSlot* WaveformView::currentSlot() const
{
    if (slotId < 0 || slotId >= shotsampler::kMaxSlots)
        return nullptr;

    if (! engine.isSlotInUse (slotId))
        return nullptr;

    const auto& s = engine.slotById (slotId);
    return s.owner != nullptr ? &s : nullptr;
}

bool WaveformView::hasValidSlot() const
{
    return currentSlot() != nullptr;
}

void WaveformView::setSlot (int newSlotId)
{
    slotId = newSlotId;
    drag = Handle::None;
    hoverHandle = Handle::None;
    refresh();
}

void WaveformView::refresh()
{
    if (const auto* slot = currentSlot())
    {
        const auto* asset = slot->owner.get();
        // Peaks depend on the decoded asset AND on its physical trim window (the Trim knob cuts the
        // sample, so the waveform is recomputed over the trimmed audio).
        if (asset != nullptr && (asset->uid != peaksUid
                                 || asset->getTrimStart() != peaksTrimStart
                                 || asset->getTrimEnd() != peaksTrimEnd))
            computePeaks();
    }
    else
    {
        peaksUid = 0;
        peaksTrimStart = peaksTrimEnd = 0;
        peaksMin.clear();
        peaksMax.clear();
    }

    repaint();
}

void WaveformView::computePeaks()
{
    peaksUid = 0;
    peaksMin.assign ((size_t) kNumBins, 0.0f);
    peaksMax.assign ((size_t) kNumBins, 0.0f);

    const auto* slot = currentSlot();
    if (slot == nullptr)
        return;

    const auto* asset = slot->owner.get();
    if (asset == nullptr)
        return;

    // Only the trimmed sample is drawn: the waveform fills the view with the audio that is played.
    const int n = juce::jmax (1, asset->getTrimLength());
    const float* L = asset->getTrimmedReadPointer (0);
    const float* R = asset->getTrimmedReadPointer (1);

    float maxAbs = 1.0e-4f;

    for (int b = 0; b < kNumBins; ++b)
    {
        int s0 = (int) ((int64_t) b * n / kNumBins);
        int s1 = (int) ((int64_t) (b + 1) * n / kNumBins);
        s1 = juce::jlimit (0, n, s1);
        s0 = juce::jlimit (0, n, s0);

        float mn = 0.0f, mx = 0.0f;

        if (s1 > s0)
        {
            mn = 1.0e9f;
            mx = -1.0e9f;
            for (int i = s0; i < s1; ++i)
            {
                const float v = 0.5f * (L[i] + R[i]);
                if (v < mn) mn = v;
                if (v > mx) mx = v;
            }
        }

        peaksMin[(size_t) b] = mn;
        peaksMax[(size_t) b] = mx;
        maxAbs = juce::jmax (maxAbs, juce::jmax (std::abs (mn), std::abs (mx)));
    }

    displayScale = juce::jmin (0.94f / maxAbs, 64.0f);
    peaksUid = asset->uid;
    peaksTrimStart = asset->getTrimStart();
    peaksTrimEnd = asset->getTrimEnd();
}

juce::Rectangle<float> WaveformView::waveRect() const
{
    auto b = getLocalBounds().toFloat();
    return b.reduced (18.0f, 0.0f).withTrimmedTop (50.0f).withTrimmedBottom (14.0f);
}

float WaveformView::xForHandle (Handle h) const
{
    const auto wr = waveRect();
    const auto* slot = currentSlot();
    if (slot == nullptr)
        return wr.getX();

    float v = 0.0f;
    if (h == Handle::Start) v = slot->params.start.load();
    else if (h == Handle::End) v = slot->params.end.load();

    v = juce::jlimit (0.0f, 1.0f, v);
    return wr.getX() + wr.getWidth() * v;
}

WaveformView::Handle WaveformView::handleAt (juce::Point<float> p) const
{
    if (! hasValidSlot())
        return Handle::None;

    const auto wr = waveRect();
    if (p.y < wr.getY() - 14.0f || p.y > wr.getBottom() + 10.0f)
        return Handle::None;

    const float ds = std::abs (p.x - xForHandle (Handle::Start));
    const float de = std::abs (p.x - xForHandle (Handle::End));

    const bool nearS = ds <= kHandleGrabPx;
    const bool nearE = de <= kHandleGrabPx;

    if (nearS && nearE) return ds <= de ? Handle::Start : Handle::End;
    if (nearS) return Handle::Start;
    if (nearE) return Handle::End;
    return Handle::None;
}

void WaveformView::setHandlePosition (Handle h, float norm)
{
    auto* slot = const_cast<shotsampler::SampleSlot*> (currentSlot());
    if (slot == nullptr || h == Handle::None)
        return;

    const auto* asset = slot->owner.get();
    if (asset == nullptr)
        return;

    const int n = juce::jmax (1, asset->getTrimLength());
    const float gap = juce::jmax (0.0005f, 8.0f / (float) n);

    float s = juce::jlimit (0.0f, 1.0f, slot->params.start.load());
    float e = juce::jlimit (0.0f, 1.0f, slot->params.end.load());
    norm = juce::jlimit (0.0f, 1.0f, norm);

    if (h == Handle::Start)
        s = juce::jmax (0.0f, juce::jmin (norm, e - gap));
    else
        e = juce::jmin (1.0f, juce::jmax (norm, s + gap));

    slot->params.start.store (s);
    slot->params.end.store (e);

    if (onParamsChanged != nullptr)
        onParamsChanged();

    repaint();
}

void WaveformView::resetHandle (Handle h)
{
    auto* slot = const_cast<shotsampler::SampleSlot*> (currentSlot());
    if (slot == nullptr)
        return;

    if (h == Handle::Start)
        slot->params.start.store (0.0f);
    else if (h == Handle::End)
        slot->params.end.store (1.0f);
    else
        return;

    if (onParamsChanged != nullptr)
        onParamsChanged();

    repaint();
}

void WaveformView::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();

    g.setColour (theme::panel);
    g.fillRoundedRectangle (bounds, 10.0f);
    g.setColour (theme::strokeSoft);
    g.drawRoundedRectangle (bounds.reduced (0.5f), 9.5f, 1.0f);

    const auto* slot = currentSlot();

    if (slot == nullptr)
    {
        g.setFont (theme::font (15.0f, true));
        g.setColour (theme::textDim);
        g.drawText (theme::u8 ("Arrastra tus samples aqu\u00ED"), getLocalBounds().withTrimmedBottom (22), juce::Justification::centred, false);

        g.setFont (theme::font (11.0f));
        g.setColour (theme::textFaint);
        g.drawText (theme::u8 ("desde el navegador de FL Studio o pulsa A\u00F1adir   \u00B7   WAV, AIFF, FLAC, MP3, OGG, WV   \u00B7   hasta 30 samples"),
                    getLocalBounds().withTrimmedTop (30), juce::Justification::centred, false);
        return;
    }

    const auto* asset = slot->owner.get();
    if (asset == nullptr)
        return;

    const juce::Colour col (slot->colourArgb);

    // ---------------- header info ----------------
    const float start = juce::jlimit (0.0f, 1.0f, slot->params.start.load());
    const float end   = juce::jlimit (0.0f, 1.0f, slot->params.end.load());

    auto header = bounds.reduced (16.0f, 0.0f).withHeight (46.0f);

    g.setFont (theme::font (14.0f, true));
    g.setColour (theme::text);
    g.drawText (slot->fileName, header.withTrimmedTop (9.0f).withHeight (19.0f).withTrimmedRight (150.0f).toNearestInt(),
                juce::Justification::centredLeft, true);

    juce::String info;
    info << juce::String (asset->lengthSeconds(), 2) << theme::u8 (" s   \u00B7   ")
         << juce::String (asset->sourceSampleRate / 1000.0, 1) << theme::u8 (" kHz   \u00B7   ")
         << (asset->sourceChannels <= 1 ? juce::String ("Mono")
                                        : (asset->sourceChannels == 2 ? theme::u8 ("Est\u00E9reo")
                                                                      : juce::String (asset->sourceChannels) + " canales"));

    if (start > 0.0005f || end < 0.9995f)
        info << theme::u8 ("   \u00B7   Recorte: ") << juce::String ((double) (end - start) * asset->lengthSeconds(), 2) << " s";

    g.setFont (theme::font (10.5f));
    g.setColour (theme::textFaint);
    g.drawText (info, header.withTrimmedTop (29.0f).withHeight (15.0f).toNearestInt(), juce::Justification::centredLeft, false);

    g.setFont (theme::font (10.0f, true));
    g.setColour (col.withAlpha (0.9f));
    g.drawText ("CLIC PARA ESCUCHAR", header.withTrimmedTop (12.0f).withHeight (16.0f).withTrimmedRight (2.0f).toNearestInt(),
                juce::Justification::centredRight, false);

    // ---------------- waveform ----------------
    const auto wr = waveRect();
    const float mid = wr.getCentreY();
    const float halfH = wr.getHeight() * 0.5f - 2.0f;
    const float binW = wr.getWidth() / (float) kNumBins;
    const float x0 = wr.getX();

    g.setColour (juce::Colours::white.withAlpha (0.05f));
    g.fillRect (wr.getX(), mid - 0.5f, wr.getWidth(), 1.0f);

    if ((int) peaksMin.size() == kNumBins)
    {
        const int startBin = (int) std::floor (start * (float) kNumBins);
        const int endBin   = (int) std::ceil  (end   * (float) kNumBins);

        const juce::Colour colActive = col.brighter (0.12f);
        const juce::Colour colDim = col.withMultipliedSaturation (0.45f).withMultipliedBrightness (0.55f).withAlpha (0.8f);

        for (int b = 0; b < kNumBins; ++b)
        {
            float mn = juce::jlimit (-1.0f, 1.0f, peaksMin[(size_t) b] * displayScale);
            float mx = juce::jlimit (-1.0f, 1.0f, peaksMax[(size_t) b] * displayScale);

            float yTop = mid - mx * halfH;
            float yBottom = mid - mn * halfH;
            if (yBottom - yTop < 1.0f)
            {
                yTop = mid - 0.5f;
                yBottom = mid + 0.5f;
            }

            const bool inRegion = (b >= startBin && b < endBin);
            g.setColour (inRegion ? colActive : colDim);
            g.fillRect (x0 + (float) b * binW, yTop, juce::jmax (1.0f, binW + 0.6f), yBottom - yTop);
        }
    }

    const float xs = xForHandle (Handle::Start);
    const float xe = xForHandle (Handle::End);

    // dim the areas outside the trimmed region
    g.setColour (juce::Colours::black.withAlpha (0.30f));
    if (xs > wr.getX())
        g.fillRect (wr.getX(), wr.getY() - 3.0f, xs - wr.getX(), wr.getHeight() + 6.0f);
    if (xe < wr.getRight())
        g.fillRect (xe, wr.getY() - 3.0f, wr.getRight() - xe, wr.getHeight() + 6.0f);

    // "Inicio RND" zone: from the Start marker up to Start + startRandomMs (clamped to End)
    {
        const float jitterMs = engine.globals.startRandomMs.load (std::memory_order_relaxed);
        const double sr = asset->sourceSampleRate > 0.0 ? asset->sourceSampleRate : 44100.0;
        const double totalSamples = (double) juce::jmax (1, asset->getTrimLength());
        const float zoneEnd = juce::jmin (end, start + (float) ((double) jitterMs * 0.001 * sr / totalSamples));

        if (jitterMs > 0.0f && zoneEnd > start)
        {
            const float zx0 = wr.getX() + wr.getWidth() * start;
            const float zx1 = wr.getX() + wr.getWidth() * zoneEnd;
            const juce::Rectangle<float> zone (zx0, wr.getY() - 4.0f, zx1 - zx0, wr.getHeight() + 8.0f);

            g.setColour (col.brighter (0.45f).withAlpha (0.16f));
            g.fillRect (zone);

            juce::Path zonePath;
            zonePath.addRectangle (zone);
            const float dashLens[] = { 4.0f, 3.0f };
            juce::Path dashedZone;
            juce::PathStrokeType (1.0f).createDashedStroke (dashedZone, zonePath, dashLens, 2);
            g.setColour (col.brighter (0.5f).withAlpha (0.65f));
            g.strokePath (dashedZone, juce::PathStrokeType (1.0f));

            if (zone.getWidth() >= 52.0f)
            {
                g.setFont (theme::font (9.0f, true));
                g.setColour (col.brighter (0.6f).withAlpha (0.95f));
                g.drawText ("RND " + juce::String ((int) std::lround (jitterMs)) + " ms",
                            juce::Rectangle<int> ((int) zone.getX() + 5, (int) zone.getY() + 3, 100, 12),
                            juce::Justification::centredLeft, false);
            }
        }
    }

    // "Fade RND" zone: the last fadeRandomMs of playback, i.e. the stretch before the End marker.
    // (In reverse playback the sound ends near the Start marker, so the zone is drawn there.)
    // The maximum is proportional to the sample duration, exactly as the engine caps it on trigger.
    {
        const float fadeMs = juce::jmin (engine.globals.fadeRandomMs.load (std::memory_order_relaxed),
                                         shotsampler::fadeRandomMaxMs (asset->lengthSeconds()));

        if (fadeMs > 0.0f)
        {
            const double tSr = asset->sourceSampleRate > 0.0 ? asset->sourceSampleRate : 44100.0;
            const double totalSamples = (double) juce::jmax (1, asset->getTrimLength());
            const float span = (float) ((double) fadeMs * 0.001 * tSr / totalSamples);
            const bool rev = slot->params.reverse.load();

            const float zoneStart = rev ? start : juce::jmax (start, end - span);
            const float zoneEnd   = rev ? juce::jmin (end, start + span) : end;

            if (zoneEnd > zoneStart)
            {
                const float zx0 = wr.getX() + wr.getWidth() * zoneStart;
                const float zx1 = wr.getX() + wr.getWidth() * zoneEnd;
                const juce::Rectangle<float> zone (zx0, wr.getY() - 4.0f, zx1 - zx0, wr.getHeight() + 8.0f);

                g.setColour (col.brighter (0.45f).withAlpha (0.16f));
                g.fillRect (zone);

                juce::Path zonePath;
                zonePath.addRectangle (zone);
                const float dashLens[] = { 4.0f, 3.0f };
                juce::Path dashedZone;
                juce::PathStrokeType (1.0f).createDashedStroke (dashedZone, zonePath, dashLens, 2);
                g.setColour (col.brighter (0.5f).withAlpha (0.65f));
                g.strokePath (dashedZone, juce::PathStrokeType (1.0f));

                if (zone.getWidth() >= 92.0f)
                {
                    g.setFont (theme::font (9.0f, true));
                    g.setColour (col.brighter (0.6f).withAlpha (0.95f));
                    g.drawText ("FADE RND " + juce::String ((int) std::lround (fadeMs)) + " ms",
                                juce::Rectangle<int> ((int) zone.getX() + 5, (int) zone.getY() + 3, 140, 12),
                                juce::Justification::centredLeft, false);
                }
            }
        }
    }

    auto drawHandle = [&] (float x, bool active)
    {
        g.setColour ((active ? juce::Colours::white : col.brighter (0.2f)).withAlpha (0.95f));
        g.fillRect (x - 1.0f, wr.getY() - 8.0f, 2.0f, wr.getHeight() + 16.0f);

        auto flag = juce::Rectangle<float> (x - 5.5f, wr.getY() - 10.0f, 11.0f, 16.0f);
        g.setColour (active ? juce::Colours::white : col.brighter (0.2f));
        g.fillRoundedRectangle (flag, 3.5f);

        g.setColour (juce::Colour (0xFF15171A).withAlpha (0.75f));
        g.fillRect (x - 1.5f, flag.getY() + 4.0f, 1.0f, 8.0f);
        g.fillRect (x + 0.5f, flag.getY() + 4.0f, 1.0f, 8.0f);
    };

    drawHandle (xs, hoverHandle == Handle::Start || drag == Handle::Start);
    drawHandle (xe, hoverHandle == Handle::End || drag == Handle::End);
}

void WaveformView::mouseMove (const juce::MouseEvent& e)
{
    if (drag != Handle::None)
        return;

    const Handle h = handleAt (e.position);
    if (h != hoverHandle)
    {
        hoverHandle = h;
        setMouseCursor (h == Handle::None ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::LeftRightResizeCursor);
        repaint();
    }
}

void WaveformView::mouseDown (const juce::MouseEvent& e)
{
    const auto* slot = currentSlot();
    if (slot == nullptr)
        return;

    const Handle h = handleAt (e.position);
    const bool middleButton = e.mods.isMiddleButtonDown();

    if (h != Handle::None)
    {
        // Middle mouse button on a handle = same as double click: reset it to its default position.
        if (middleButton)
        {
            resetHandle (h);
            return;
        }

        drag = h;
        hoverHandle = h;
        repaint();
        return;
    }

    if (middleButton)
        return;

    if (waveRect().contains (e.position))
        engine.auditionSlot (engine.findUiIndexForSlotId (slotId));
}

void WaveformView::mouseDrag (const juce::MouseEvent& e)
{
    if (drag == Handle::None)
        return;

    const auto wr = waveRect();
    const float norm = (e.position.x - wr.getX()) / juce::jmax (1.0f, wr.getWidth());
    setHandlePosition (drag, norm);
}

void WaveformView::mouseUp (const juce::MouseEvent&)
{
    if (drag != Handle::None)
    {
        drag = Handle::None;
        repaint();
    }
}

void WaveformView::mouseDoubleClick (const juce::MouseEvent& e)
{
    const Handle h = handleAt (e.position);
    if (h != Handle::None)
        resetHandle (h);
}

void WaveformView::mouseExit (const juce::MouseEvent&)
{
    if (hoverHandle != Handle::None && drag == Handle::None)
    {
        hoverHandle = Handle::None;
        repaint();
    }
}
