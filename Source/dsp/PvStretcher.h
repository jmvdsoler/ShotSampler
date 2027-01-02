#pragma once

#include "ShotTypes.h"
#include <algorithm>
#include <cmath>

namespace shotsampler
{
    /**
        Real-time phase vocoder time-stretcher with identity phase locking (Laroche & Dolson).

        - FFT 2048, synthesis hop 512 (75% overlap). Analysis window: Hamming (main lobe +-2 bins,
          sidelobes -43 dB) with a peak floor at 1.5% of the frame maximum; synthesis window
          normalised so that the weighted overlap-add is exactly 1. Analysis hop = 512 / S.
        - Phase propagation per bin from the instantaneous frequency, then identity phase locking:
          the phase advance computed at each spectral peak is applied to every bin of its region of
          influence, keeping the analysis-phase relationship inside the region. This preserves the
          coherence of partials, so chords, two-tone beats, vocals and sustained instruments stay
          stable instead of "wobbling".
        - Attack protection: frame 0 is emitted with a flat analysis window and a complementary
          synthesis window, so the first hop is the raw (unprocessed) input and the processed
          frames cross-fade in over one FFT window. One-shot attacks stay intact.
        - Same streaming contract as WsolaStretcher: prepare()/tap() give access to the produced
          stream (fractional reading and interpolation are done by the voice), readAt() is a
          convenience cubic read for tools.
        - No allocations, no locks, works directly on the source region (supports reverse).
    */
    class PvStretcher
    {
    public:
        static constexpr int kFftSize  = 4096;
        static constexpr int kHop      = 1024;                 // synthesis hop (N / 4)
        static constexpr int kHalf     = kFftSize / 2;
        static constexpr int kNumBins  = kHalf + 1;
        static constexpr int kRing     = 4 * kFftSize;        // 16384, power of two
        static constexpr int kRingMask = kRing - 1;

        // Valid stretch-factor range (net analysis hop = kHop / S). The wide bounds cover Time
        // 0.1-300 % combined with low/high notes and extreme pitch settings.
        static constexpr double kMinStretch = 0.00001;
        static constexpr double kMaxStretch = 1024.0;

        /** Call once from the message thread so the shared tables are built before audio starts. */
        static void prepareStatics() { (void) tables(); }

        void reset (const float* left, const float* right,
                    int regionStart, int regionLength, bool reversed, double stretchFactor) noexcept
        {
            srcL         = left;
            srcR         = right;
            regionStart_ = regionStart;
            regionLen    = juce::jmax (1, regionLength);
            rev          = reversed;
            S            = juce::jlimit (kMinStretch, kMaxStretch, stretchFactor);
            Ha           = (double) kHop / S;

            nextFrame  = 0;
            prevStart  = 0;
            finalEnd   = 0;
            writtenEnd = 0;
            exhausted  = false;
            streamEnd  = 0.0;

            for (int ch = 0; ch < 2; ++ch)
                for (int b = 0; b < kNumBins; ++b)
                {
                    prevPhase[ch][b] = 0.0f;
                    synthPhase[ch][b] = 0.0f;
                }
        }

        /** Makes sure every sample up to floor(pos) + extra is final (or the stream is exhausted). */
        bool prepare (double pos, int extra) noexcept
        {
            if (pos < 0.0)
                return true;

            const auto i = (int64_t) std::floor (pos);

            while (! exhausted && finalEnd < i + extra + 1)
                if (! generateFrame())
                    break;

            return ! (exhausted && pos >= streamEnd - 1.0);
        }

        /** Final stretched sample at an absolute stream index (zero outside the written region). */
        inline float tap (int ch, int64_t idx) const noexcept
        {
            if (idx < 0 || idx >= (int64_t) writtenEnd)
                return 0.0f;
            return ring[ch][(int) (idx & kRingMask)];
        }

        /** Convenience cubic read (used by the quality bench and simple callers). */
        bool readAt (double pos, float& outL, float& outR) noexcept
        {
            if (pos < 0.0)
            {
                outL = outR = 0.0f;
                return true;
            }

            if (! prepare (pos, 2))
                return false;

            const auto i = (int64_t) std::floor (pos);
            const float t = (float) (pos - (double) i);

            outL = cubic (tap (0, i - 1), tap (0, i), tap (0, i + 1), tap (0, i + 2), t);
            outR = cubic (tap (1, i - 1), tap (1, i), tap (1, i + 1), tap (1, i + 2), t);
            return true;
        }

    private:
        // ------------------------------------------------------------------ shared read-only tables
        struct Tables
        {
            int   bitRev[kFftSize];
            float cosT[kFftSize / 2];
            float sinT[kFftSize / 2];
            float winA[kFftSize];        // analysis window: 4-term Blackman-Harris (sidelobes < -92 dB)
            float winS[kFftSize];        // synthesis window: winA / overlap-add energy (exact COLA)
            float firstSynth[kFftSize];  // synthesis window of the attack-preserving frame 0

            Tables() noexcept
            {
                int bits = 0;
                while ((1 << bits) < kFftSize) ++bits;

                for (int i = 0; i < kFftSize; ++i)
                {
                    int r = 0;
                    for (int b = 0; b < bits; ++b)
                        if ((i & (1 << b)) != 0)
                            r |= 1 << (bits - 1 - b);
                    bitRev[i] = r;
                }

                const double twoPi = 2.0 * juce::MathConstants<double>::pi;

                for (int k = 0; k < kFftSize / 2; ++k)
                {
                    cosT[k] = (float) std::cos (twoPi * (double) k / (double) kFftSize);
                    sinT[k] = (float) std::sin (twoPi * (double) k / (double) kFftSize);
                }

                // 4-term Blackman-Harris window (periodic form over the FFT size, sidelobes < -92 dB)
                for (int n = 0; n < kFftSize; ++n)
                {
                    const double x = twoPi * (double) n / (double) kFftSize;
                    winA[n] = (float) (0.35875 - 0.48829 * std::cos (x) + 0.14128 * std::cos (2.0 * x) - 0.01168 * std::cos (3.0 * x));
                }

                // Overlap-add energy of the analysis window for each position inside a hop:
                // sum of winA^2 over the 4 frames that overlap (hop = N/4). Synthesis uses
                // winA / energy so that sum_k winA[n-kH] * winS[n-kH] == 1 exactly.
                double energy[kHop];

                for (int m = 0; m < kHop; ++m)
                {
                    double e = 0.0;
                    for (int j = 0; j < kFftSize / kHop; ++j)
                    {
                        const double w = (double) winA[m + j * kHop];
                        e += w * w;
                    }
                    energy[m] = e;
                }

                for (int n = 0; n < kFftSize; ++n)
                    winS[n] = (float) ((double) winA[n] / energy[n % kHop]);

                // Complementary synthesis window of frame 0: 1 - (overlap-add weight of frames 1..3).
                for (int n = 0; n < kFftSize; ++n)
                {
                    double comp = 0.0;
                    for (int m = 1; m * kHop <= n; ++m)
                        comp += (double) winA[n - m * kHop] * (double) winS[n - m * kHop];

                    firstSynth[n] = (float) std::max (0.0, 1.0 - comp);
                }
            }
        };

        static const Tables& tables() noexcept
        {
            static const Tables t;
            return t;
        }

        static inline float cubic (float y0, float y1, float y2, float y3, float t) noexcept
        {
            const float a = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
            const float b =  y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
            const float c = -0.5f * y0 + 0.5f * y2;
            return ((a * t + b) * t + c) * t + y1;
        }

        inline float inputAt (int ch, int64_t u) const noexcept
        {
            if (u < 0 || u >= (int64_t) regionLen)
                return 0.0f;
            const int src = regionStart_ + (rev ? (regionLen - 1 - (int) u) : (int) u);
            return ch == 0 ? srcL[src] : srcR[src];
        }

        /** In-place radix-2 complex FFT. Forward: e^(-j 2 pi k n / N); inverse is scaled by 1/N. */
        void fft (float* re, float* im, bool inverse) const noexcept
        {
            const auto& t = tables();

            for (int i = 0; i < kFftSize; ++i)
            {
                const int j = t.bitRev[i];
                if (j > i)
                {
                    std::swap (re[i], re[j]);
                    std::swap (im[i], im[j]);
                }
            }

            for (int len = 2; len <= kFftSize; len <<= 1)
            {
                const int half = len >> 1;
                const int step = kFftSize / len;

                for (int i = 0; i < kFftSize; i += len)
                {
                    for (int j = 0; j < half; ++j)
                    {
                        const float wr = t.cosT[j * step];
                        const float wi = inverse ? t.sinT[j * step] : -t.sinT[j * step];

                        const int a = i + j;
                        const int b = a + half;

                        const float tr = re[b] * wr - im[b] * wi;
                        const float ti = re[b] * wi + im[b] * wr;

                        re[b] = re[a] - tr;
                        im[b] = im[a] - ti;
                        re[a] += tr;
                        im[a] += ti;
                    }
                }
            }

            if (inverse)
            {
                const float inv = 1.0f / (float) kFftSize;
                for (int i = 0; i < kFftSize; ++i)
                {
                    re[i] *= inv;
                    im[i] *= inv;
                }
            }
        }

        bool generateFrame() noexcept
        {
            const int k = nextFrame;
            const double aD = (double) k * Ha;

            if (aD >= (double) regionLen)
            {
                exhausted = true;
                streamEnd = (double) writtenEnd;
                return false;
            }

            const int i0 = (int) std::llround (aD);
            const int64_t outStart = (int64_t) k * kHop;
            const auto& t = tables();
            const float* winA = t.winA;
            const float* winS = t.winS;

            // ---- clear the ring region that is newly touched by this frame ----
            if (k == 0)
            {
                for (int ch = 0; ch < 2; ++ch)
                    for (int n = 0; n < kFftSize; ++n)
                        ring[ch][(int) ((outStart + n) & kRingMask)] = 0.0f;
            }
            else
            {
                // Only the last hop of the frame [(k+3)*Hop, (k+4)*Hop) is fresh memory: the rest
                // still holds the overlap-add tails of the previous frames.
                for (int ch = 0; ch < 2; ++ch)
                    for (int n = 3 * kHop; n < kFftSize; ++n)
                        ring[ch][(int) ((outStart + n) & kRingMask)] = 0.0f;
            }

            if (k == 0)
            {
                // Attack-preserving first frame: raw input through the complementary synthesis window,
                // and phase state seeded from its (flat-windowed) spectrum.
                for (int n = 0; n < kFftSize; ++n)
                {
                    const float w = t.firstSynth[n];
                    const int ridx = (int) ((outStart + n) & kRingMask);
                    ring[0][ridx] += inputAt (0, (int64_t) i0 + n) * w;
                    ring[1][ridx] += inputAt (1, (int64_t) i0 + n) * w;
                }

                // Phase state seeded from the Blackman-Harris analysis of the same input frame, so the
                // window's own phase reference is identical to the following frames.
                for (int ch = 0; ch < 2; ++ch)
                {
                    for (int n = 0; n < kFftSize; ++n)
                    {
                        fftRe[n] = inputAt (ch, (int64_t) i0 + n) * winA[n];
                        fftIm[n] = 0.0f;
                    }

                    fft (fftRe, fftIm, false);

                    for (int b = 0; b < kNumBins; ++b)
                    {
                        const float ph = std::atan2 (fftIm[b], fftRe[b]);
                        prevPhase[ch][b] = ph;
                        synthPhase[ch][b] = ph;
                    }
                }
            }
            else
            {
                constexpr float twoPiF = 2.0f * juce::MathConstants<float>::pi;
                constexpr float piF = juce::MathConstants<float>::pi;

                const int delta = juce::jmax (1, i0 - prevStart);
                const float dRatio = (float) kHop / (float) delta;

                for (int ch = 0; ch < 2; ++ch)
                {
                    // ---- windowed analysis frame ----
                    for (int n = 0; n < kFftSize; ++n)
                    {
                        fftRe[n] = inputAt (ch, (int64_t) i0 + n) * winA[n];
                        fftIm[n] = 0.0f;
                    }

                    fft (fftRe, fftIm, false);

                    // ---- magnitudes, phases, free-running phase propagation ----
                    for (int b = 0; b < kNumBins; ++b)
                    {
                        const float re = fftRe[b];
                        const float im = fftIm[b];
                        const float mag = std::sqrt (re * re + im * im);
                        const float phase = std::atan2 (im, re);

                        magBuf[b] = mag;
                        curPhase[b] = phase;

                        const float omega = twoPiF * (float) b / (float) kFftSize;
                        float dev = phase - prevPhase[ch][b] - omega * (float) delta;
                        dev -= twoPiF * std::floor ((dev + piF) / twoPiF);        // wrap to [-pi, pi)

                        freePhase[b] = synthPhase[ch][b] + omega * (float) kHop + dev * dRatio;
                        prevPhase[ch][b] = phase;
                    }

                    // ---- spectral peaks ----
                    // Only local maxima above a floor (1.5% of the strongest bin in this frame) are
                    // treated as peaks: keeps window-sidelobe ripples from becoming spurious partials
                    // while every partial within ~36 dB of the loudest one still gets its own peak.
                    float maxMag = 0.0f;
                    for (int b = 0; b < kNumBins; ++b)
                        maxMag = juce::jmax (maxMag, magBuf[b]);

                    const float peakFloor = maxMag * 0.015f;

                    int numPeaks = 0;
                    for (int b = 1; b < kHalf; ++b)
                        if (magBuf[b] > magBuf[b - 1] && magBuf[b] >= magBuf[b + 1] && magBuf[b] >= peakFloor)
                            peakIdx[numPeaks++] = b;

                    if (numPeaks > 0)
                    {
                        // identity phase locking: peak phase advance + analysis phase offset inside
                        // each peak's region of influence (bounded by the minima between peaks)
                        int prevBoundary = -1;

                        for (int p = 0; p < numPeaks; ++p)
                        {
                            int hi;

                            if (p == numPeaks - 1)
                            {
                                hi = kHalf;
                            }
                            else
                            {
                                int minB = peakIdx[p] + 1;
                                float minV = magBuf[minB];

                                for (int b = peakIdx[p] + 2; b < peakIdx[p + 1]; ++b)
                                {
                                    if (magBuf[b] < minV)
                                    {
                                        minV = magBuf[b];
                                        minB = b;
                                    }
                                }
                                hi = minB;
                            }

                            const float peakSynth = freePhase[peakIdx[p]];
                            const float peakAna = curPhase[peakIdx[p]];

                            for (int b = prevBoundary + 1; b <= hi; ++b)
                                locked[b] = peakSynth + (curPhase[b] - peakAna);

                            prevBoundary = hi;
                        }
                    }
                    else
                    {
                        for (int b = 0; b < kNumBins; ++b)
                            locked[b] = freePhase[b];
                    }

                    locked[0] = 0.0f;        // DC real
                    locked[kHalf] = 0.0f;    // Nyquist real

                    // ---- synthesis spectrum (Hermitian) ----
                    for (int b = 0; b < kNumBins; ++b)
                    {
                        // Keep the synthesis phase wrapped to [-pi, pi): keeps float precision high
                        // (an unwrapped phase growing by thousands of radians would add a systematic
                        // rounding error on every frame and make the pitch drift slowly).
                        float ph = locked[b];
                        ph -= twoPiF * std::floor ((ph + piF) / twoPiF);

                        const float re = magBuf[b] * std::cos (ph);
                        const float im = magBuf[b] * std::sin (ph);

                        fftRe[b] = re;
                        fftIm[b] = im;
                        synthPhase[ch][b] = ph;

                        if (b > 0 && b < kHalf)
                        {
                            fftRe[kFftSize - b] = re;
                            fftIm[kFftSize - b] = -im;
                        }
                    }

                    fft (fftRe, fftIm, true);

                    // ---- overlap-add ----
                    for (int n = 0; n < kFftSize; ++n)
                        ring[ch][(int) ((outStart + n) & kRingMask)] += fftRe[n] * winS[n];
                }
            }

            prevStart  = i0;
            writtenEnd = (int) outStart + kFftSize;
            finalEnd   = (int) outStart + kHop;
            nextFrame  = k + 1;
            return true;
        }

        const float* srcL = nullptr;
        const float* srcR = nullptr;
        int regionStart_ = 0;
        int regionLen = 1;
        bool rev = false;
        double S = 1.0;
        double Ha = 512.0;

        int nextFrame = 0;
        int prevStart = 0;
        int finalEnd = 0;
        int writtenEnd = 0;
        bool exhausted = false;
        double streamEnd = 0.0;

        alignas (64) float prevPhase[2][kNumBins] {};
        alignas (64) float synthPhase[2][kNumBins] {};
        alignas (64) float fftRe[kFftSize] {};
        alignas (64) float fftIm[kFftSize] {};

        float magBuf[kNumBins] {};
        float curPhase[kNumBins] {};
        float freePhase[kNumBins] {};
        float locked[kNumBins] {};
        int   peakIdx[kNumBins] {};

        alignas (64) float ring[2][kRing] {};
    };
}

