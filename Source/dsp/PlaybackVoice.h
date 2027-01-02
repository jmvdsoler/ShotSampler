#pragma once

#include "ShotTypes.h"
#include "PvStretcher.h"

namespace shotsampler
{
    /** Plain copy of a slot's parameters, taken at trigger time. */
    struct SlotParamsSnapshot
    {
        float gainDb = 0.0f, pan = 0.0f, semis = 0.0f, cents = 0.0f;
        float timePct = 100.0f, start = 0.0f, end = 1.0f;
        int mode = 0;
        bool reverse = false, gate = false;

        static SlotParamsSnapshot capture (const SlotParams& p) noexcept
        {
            SlotParamsSnapshot s;
            s.gainDb  = p.gainDb.load (std::memory_order_relaxed);
            s.pan     = p.pan.load (std::memory_order_relaxed);
            s.semis   = p.semis.load (std::memory_order_relaxed);
            s.cents   = p.cents.load (std::memory_order_relaxed);
            s.timePct = p.timePct.load (std::memory_order_relaxed);
            s.start   = p.start.load (std::memory_order_relaxed);
            s.end     = p.end.load (std::memory_order_relaxed);
            s.mode    = p.mode.load (std::memory_order_relaxed);
            s.reverse = p.reverse.load (std::memory_order_relaxed);
            s.gate    = p.gate.load (std::memory_order_relaxed);
            return s;
        }
    };

    /**
        One playing sample. Audio-thread only.

        - Resample mode: polyphase windowed-sinc interpolation (band-limited, anti-aliased when the
          read rate is above 1), varispeed.
        - Stretch mode: phase vocoder with identity phase locking (PvStretcher) time-stretches the
          source by T * pitchRatio, then the stretched stream is read through the same polyphase
          sinc interpolator at pitchRatio.
        - Choke / release: raised-cosine fade-out applied on top of the voice gain.
        - The incoming voice never has a fade-in.
    */
    class PlaybackVoice
    {
    public:
        static constexpr int kSincPhases  = 128;
        static constexpr int kSincMaxTaps = 64;    // up to 32 taps on each side (rate <= ~4 keeps the full 8-sample half-width)

        void start (const SampleAsset* asset, const SlotParamsSnapshot& p, int midiNote,
                    float velocityGain, double hostSampleRate, float startJitterSeconds = 0.0f,
                    float fadeOutSeconds = 0.0f, float fadeOutCurve = 0.0f,
                    bool allowStartClick = false) noexcept
        {
            // The sample is the physically trimmed window of the asset: Start/End are relative to it
            // and the read pointers begin at its first sample (the full buffer never moves). The
            // packed window is read once so start and length always belong to the same cut, even if
            // the Trim knob is moved concurrently.
            const std::uint64_t trimRange = asset->getTrimRangePacked();
            const int trimStart = (int) (trimRange >> 32);
            const int trimEnd   = (int) (trimRange & 0xffffffffull);
            const int srcLen    = juce::jmax (1, trimEnd - trimStart);

            srcL = asset->audio.getReadPointer (0) + trimStart;
            srcR = asset->audio.getReadPointer (1) + trimStart;

            note = midiNote;
            gate = p.gate;
            releasing = false;
            fading = false;
            fadeTotal = 0;
            fadeElapsed = 0;
            fadeInTotal = 0;
            fadeInElapsed = 0;
            active = true;

            double s = juce::jlimit (0.0, 1.0, (double) p.start);
            double e = juce::jlimit (0.0, 1.0, (double) p.end);
            if (e < s) std::swap (s, e);

            int rs = juce::jlimit (0, srcLen - 1, (int) std::floor (s * (double) srcLen));
            int re = juce::jlimit (rs + 1, srcLen, (int) std::ceil (e * (double) srcLen));

            // "Inicio RND": start a random amount of milliseconds further into the sample,
            // relative to the Start marker (never past the last sample of the region).
            if (startJitterSeconds > 0.0f)
            {
                const int regionLenBefore = re - rs;
                int off = (int) std::llround ((double) startJitterSeconds * asset->sourceSampleRate);
                off = juce::jlimit (0, juce::jmax (0, regionLenBefore - 1), off);
                rs += off;
            }

            regionStart = rs;
            regionLen = re - rs;
            reverse = p.reverse;

            // "Inicio RND" anti-click: jumping to a random point can start on a non-zero sample value
            // (a click). Unless the user enables "Permitir clic", a tiny raised-cosine fade-in
            // (~3 ms) removes the discontinuity without an audible fade. Off when Inicio RND is 0.
            if (startJitterSeconds > 0.0f && ! allowStartClick)
                fadeInTotal = juce::jlimit (1, regionLen,
                                            (int) std::llround ((double) kAntiClickMs * 0.001 * hostSampleRate));

            const double srRatio = asset->sourceSampleRate / hostSampleRate;
            const double totalSemis = (double) p.semis + (double) p.cents * 0.01 + (double) (midiNote - kRootNote);
            pitchRatio = std::pow (2.0, totalSemis / 12.0);

            const float gain = juce::Decibels::decibelsToGain (p.gainDb) * velocityGain;
            float panL = 1.0f, panR = 1.0f;
            panGains (p.pan, panL, panR);
            gainL = gain * panL;
            gainR = gain * panR;

            mode = p.mode;
            readPos = 0.0;
            readRate = pitchRatio * srRatio;

            // Converts the read position into logical source samples (for the end fade-out):
            // 1 in Resample; 1 / (T * pitchRatio) in Stretch (the stretched stream runs S times slower).
            fadeSrcScale = 1.0;

            if (mode == (int) PwMode::Stretch)
            {
                const double T = juce::jlimit ((double) kTimeMinPct * 0.01, (double) kTimeMaxPct * 0.01,
                                               (double) p.timePct * 0.01);
                // Stretch the source by T * pitchRatio, then read it at pitchRatio:
                // net duration = T, net pitch = pitchRatio. The same clamped S is used by the
                // stretcher and by fadeSrcScale so the voice always ends exactly at T.
                const double S = juce::jlimit ((double) PvStretcher::kMinStretch,
                                               (double) PvStretcher::kMaxStretch,
                                               T * pitchRatio);
                pv.reset (srcL, srcR, regionStart, regionLen, reverse, S);
                fadeSrcScale = 1.0 / S;
                stretchEndPos = (double) regionLen * S;   // exact output length = region * T * srRatio
            }

            // "Fade RND": the last fadeOutSamples of the (trimmed) region are faded out with a
            // raised-cosine curve. The length is random per trigger and expressed in source-time ms
            // (same timeline as the Start/End handles and the waveform), so the fade always ends
            // exactly on the End marker; with Time stretch the fade lasts proportionally longer.
            // "Curva RND" (fadeOutCurve 0..1) raises the curve to (1 + 3 * curve): 0 keeps the plain
            // raised cosine and higher values make the fade drop earlier and sound more pronounced.
            fadeOutSamples = 0;
            fadeOutExponent = 1.0f + 3.0f * juce::jlimit (0.0f, 1.0f, fadeOutCurve);

            if (fadeOutSeconds > 0.0f)
            {
                const int samples = (int) std::llround ((double) fadeOutSeconds * asset->sourceSampleRate);
                fadeOutSamples = juce::jlimit (0, regionLen, samples);
            }

            buildSincTable (readRate);
        }

        bool isActive() const noexcept       { return active; }
        int  getNote() const noexcept        { return note; }
        bool isGate() const noexcept         { return gate; }
        bool isReleasing() const noexcept    { return releasing; }
        bool isFading() const noexcept       { return fading; }

        /** 0 = free, 1 = not fading, <1 = fading (fraction of fade remaining). Used for voice stealing. */
        float getFadeFractionRemaining() const noexcept
        {
            if (! active) return 0.0f;
            if (! fading) return 1.0f;
            return fadeTotal > 0 ? (float) (fadeTotal - fadeElapsed) / (float) fadeTotal : 0.0f;
        }

        void beginChoke (int fadeSamples) noexcept   { beginFade (fadeSamples); }

        void beginRelease (int fadeSamples) noexcept
        {
            if (! active) return;
            releasing = true;
            beginFade (fadeSamples);
        }

        void kill() noexcept { active = false; }

        void renderAdd (float* outL, float* outR, int numSamples) noexcept
        {
            if (! active) return;

            constexpr float pi = juce::MathConstants<float>::pi;

            for (int i = 0; i < numSamples; ++i)
            {
                float l, r;
                if (! readNext (l, r))
                {
                    active = false;
                    return;
                }

                float fg = 1.0f;

                // "Inicio RND" anti-click fade-in (only when the random start is active and the user
                // did not allow the deliberate click).
                if (fadeInElapsed < fadeInTotal)
                {
                    fg *= 0.5f * (1.0f - std::cos (pi * (float) fadeInElapsed / (float) fadeInTotal));
                    ++fadeInElapsed;
                }

                if (fading)
                {
                    if (fadeElapsed >= fadeTotal)
                    {
                        active = false;
                        return;
                    }
                    fg = 0.5f * (1.0f + std::cos (pi * (float) fadeElapsed / (float) fadeTotal));
                    ++fadeElapsed;
                }

                // "Fade RND": raised-cosine fade-out over the last fadeOutSamples (source time) of the region.
                if (fadeOutSamples > 0)
                {
                    const double srcPos = readPos * fadeSrcScale;
                    const double remaining = (double) regionLen - srcPos;

                    if (remaining <= 0.0)
                    {
                        active = false;      // past the End marker: nothing more to play
                        return;
                    }

                    if (remaining < (double) fadeOutSamples)
                    {
                        const float t = 1.0f - (float) (remaining / (double) fadeOutSamples);
                        const float c = 0.5f * (1.0f + std::cos (pi * t));
                        fg *= fadeOutExponent > 1.0001f ? std::pow (c, fadeOutExponent) : c;
                    }
                }

                outL[i] += l * gainL * fg;
                outR[i] += r * gainR * fg;
            }
        }

    private:
        /**
            Builds a polyphase windowed-sinc kernel table for the current read rate.
            cutoff = min(1, 1/rate): when the source is read faster than its own rate (pitch up or
            a higher-rate source on a lower-rate host), the kernel also low-passes the input to
            prevent aliasing.
        */
        void buildSincTable (double rate) noexcept
        {
            const double cutoff = juce::jmin (1.0, 1.0 / juce::jmax (1.0e-6, rate));

            int radius = (int) std::ceil (8.0 / cutoff);
            radius = juce::jlimit (8, kSincMaxTaps / 2, radius);

            sincRadius = radius;
            sincTaps = 2 * radius;

            constexpr double pi = juce::MathConstants<double>::pi;

            // kSincPhases + 1 rows: row 128 (frac = 1.0) is the fractional-delay counterpart of row 0,
            // so the read path can linearly interpolate between adjacent phases.
            for (int ph = 0; ph <= kSincPhases; ++ph)
            {
                const double frac = (double) ph / (double) kSincPhases;
                float* row = sincTable[ph];
                double sum = 0.0;

                for (int k = 0; k < sincTaps; ++k)
                {
                    const double x = (double) (k - radius + 1) - frac;   // tap position relative to the read position
                    const double u = x / (double) radius;                // window coordinate (Blackman)
                    double w = 0.0;
                    if (std::abs (u) < 1.0)
                        w = 0.42 + 0.5 * std::cos (pi * u) + 0.08 * std::cos (2.0 * pi * u);

                    const double sx = cutoff * x;
                    const double sinc = std::abs (sx) < 1.0e-9 ? 1.0 : std::sin (pi * sx) / (pi * sx);
                    const double c = cutoff * sinc * w;
                    row[k] = (float) c;
                    sum += c;
                }

                const float inv = (float) (1.0 / sum);
                for (int k = 0; k < sincTaps; ++k)
                    row[k] *= inv;
            }
        }

        void beginFade (int fadeSamples) noexcept
        {
            if (! active) return;

            if (fadeSamples <= 0)
            {
                active = false;
                return;
            }

            if (! fading)
            {
                fading = true;
                fadeTotal = fadeSamples;
                fadeElapsed = 0;
            }
            else
            {
                const int remaining = fadeTotal - fadeElapsed;
                if (fadeSamples < remaining)
                    fadeTotal = fadeElapsed + fadeSamples;
            }
        }

        inline bool readNext (float& l, float& r) noexcept
        {
            if (mode == (int) PwMode::Stretch)
            {
                // End exactly after the requested Time duration: the vocoder's last hop can extend
                // past regionLen * S (very noticeable at extreme negative Time values), so clamp
                // the stretched stream to the right length here.
                if (readPos >= stretchEndPos)
                    return false;

                if (! pv.prepare (readPos, sincRadius))
                    return false;

                const int64_t i = (int64_t) std::floor (readPos);
                const float frac = (float) (readPos - (double) i);
                const float pf = frac * (float) kSincPhases;
                const int p0 = juce::jlimit (0, kSincPhases - 1, (int) pf);
                const float w1 = pf - (float) p0;
                const float w0 = 1.0f - w1;
                const float* c0 = sincTable[p0];
                const float* c1 = sincTable[p0 + 1];
                const int64_t first = i - sincRadius + 1;

                float a0 = 0.0f, b0 = 0.0f, a1 = 0.0f, b1 = 0.0f;
                for (int k = 0; k < sincTaps; ++k)
                {
                    const float sl = pv.tap (0, first + k);
                    const float sr = pv.tap (1, first + k);
                    a0 += c0[k] * sl;
                    b0 += c0[k] * sr;
                    a1 += c1[k] * sl;
                    b1 += c1[k] * sr;
                }

                l = w0 * a0 + w1 * a1;
                r = w0 * b0 + w1 * b1;
                readPos += readRate;
                return true;
            }

            // Resample mode: band-limited read straight from the source region.
            if (readPos >= (double) regionLen)
                return false;

            const int64_t i = (int64_t) std::floor (readPos);
            const float frac = (float) (readPos - (double) i);
            const float pf = frac * (float) kSincPhases;
            const int p0 = juce::jlimit (0, kSincPhases - 1, (int) pf);
            const float w1 = pf - (float) p0;
            const float w0 = 1.0f - w1;
            const float* c0 = sincTable[p0];
            const float* c1 = sincTable[p0 + 1];
            const int64_t first = i - sincRadius + 1;

            float a0 = 0.0f, b0 = 0.0f, a1 = 0.0f, b1 = 0.0f;

            for (int k = 0; k < sincTaps; ++k)
            {
                const int64_t logical = juce::jlimit ((int64_t) 0, (int64_t) (regionLen - 1), first + k);
                const int src = regionStart + (reverse ? (regionLen - 1 - (int) logical) : (int) logical);
                const float sl = srcL[src];
                const float sr = srcR[src];
                a0 += c0[k] * sl;
                b0 += c0[k] * sr;
                a1 += c1[k] * sl;
                b1 += c1[k] * sr;
            }

            l = w0 * a0 + w1 * a1;
            r = w0 * b0 + w1 * b1;
            readPos += readRate;
            return true;
        }

        const float* srcL = nullptr;
        const float* srcR = nullptr;

        int regionStart = 0;
        int regionLen = 1;
        bool reverse = false;
        int mode = 0;
        int note = kRootNote;
        bool gate = false;
        bool releasing = false;

        double pitchRatio = 1.0;
        double readPos = 0.0;
        double readRate = 1.0;

        float gainL = 0.0f, gainR = 0.0f;

        bool active = false;
        bool fading = false;
        int fadeTotal = 0;
        int fadeElapsed = 0;

        int fadeInTotal = 0;           // "Inicio RND" anti-click micro-fade-in (host samples, 0 = off)
        int fadeInElapsed = 0;

        int fadeOutSamples = 0;        // "Fade RND" length in source samples (0 = off)
        float fadeOutExponent = 1.0f;  // "Curva RND": 1 = raised cosine, up to 4 = more pronounced
        double fadeSrcScale = 1.0;     // readPos -> logical source samples
        double stretchEndPos = 0.0;    // Stretch: readPos at the end of the requested Time duration

        int sincRadius = 8;
        int sincTaps = 16;
        alignas (64) float sincTable[kSincPhases + 1][kSincMaxTaps] {};

        PvStretcher pv;
    };
}
