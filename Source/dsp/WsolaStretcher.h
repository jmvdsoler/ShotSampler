#pragma once

#include "ShotTypes.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace shotsampler
{
    /**
        Real-time WSOLA time-stretcher (v2).

        - Frame 2048 samples, synthesis hop 1024, Hann overlap-add (COLA).
        - The analysis frame is searched around the ideal position k*Hop/S. The candidate chosen
          is the one that best continues the previously selected frame: normalised
          cross-correlation (NCC) over the whole overlap region (1024 samples), so loud passages
          can no longer win over correctly aligned ones.
        - Near-ties (perfectly periodic material) are resolved towards the ideal position, which
          keeps the long-term stretch factor exact.
        - Sub-sample alignment: the correlation peak is refined on a 1/16-sample grid (plus a
          parabolic fit) and frames are placed with cubic interpolation. This removes the
          frame-rate phase jitter of integer placement.
        - The first half of frame 0 is emitted unwindowed so the attack stays intact.
        - Works directly on the source region (no copies), supports reverse playback and
          zero-pads outside the region. No allocations, no locks.
    */
    class WsolaStretcher
    {
    public:
        static constexpr int kWindow    = 2048;
        static constexpr int kHop       = kWindow / 2;
        static constexpr int kSearch    = 1024;
        static constexpr int kCorrLen   = kHop;          // NCC covers the whole overlap
        static constexpr int kFineLen   = 512;           // NCC length used for the sub-sample refinement
        static constexpr int kFineSteps = 16;            // sub-sample grid: 1/16 sample
        static constexpr int kRing      = 4 * kWindow;   // power of two
        static constexpr int kRingMask  = kRing - 1;
        static constexpr int kScratch   = 2 * kSearch + kCorrLen + 8;

        void reset (const float* left, const float* right,
                    int regionStart, int regionLength, bool reversed, double stretchFactor) noexcept
        {
            srcL         = left;
            srcR         = right;
            regionStart_ = regionStart;
            regionLen    = juce::jmax (1, regionLength);
            rev          = reversed;
            S            = juce::jlimit (0.02, 64.0, stretchFactor);
            nextFrame    = 0;
            lastC        = 0.0;
            finalEnd     = 0;
            writtenEnd   = 0;
            exhausted    = false;
            streamEnd    = 0.0;
        }

        /** Convenience read with cubic interpolation (used by the quality bench / simple callers). */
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

        /**
            Makes sure every sample up to floor(pos) + extra is final (or the stream is exhausted).
            Returns false when pos is past the end of the stretched stream.
        */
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

    private:

        inline float inputAt (int ch, int64_t u) const noexcept
        {
            if (u < 0 || u >= (int64_t) regionLen)
                return 0.0f;
            const int src = regionStart_ + (rev ? (regionLen - 1 - (int) u) : (int) u);
            return ch == 0 ? srcL[src] : srcR[src];
        }

        inline float monoAt (int64_t u) const noexcept
        {
            if (u < 0 || u >= (int64_t) regionLen)
                return 0.0f;
            const int src = regionStart_ + (rev ? (regionLen - 1 - (int) u) : (int) u);
            return 0.5f * (srcL[src] + srcR[src]);
        }

        inline float interpolatedAt (int ch, double u) const noexcept
        {
            const int64_t i = (int64_t) std::floor (u);
            const float t = (float) (u - (double) i);
            return cubic (inputAt (ch, i - 1), inputAt (ch, i), inputAt (ch, i + 1), inputAt (ch, i + 2), t);
        }

        inline float monoInterpolated (double u) const noexcept
        {
            const int64_t i = (int64_t) std::floor (u);
            const float t = (float) (u - (double) i);
            return cubic (monoAt (i - 1), monoAt (i), monoAt (i + 1), monoAt (i + 2), t);
        }

        static inline float cubic (float y0, float y1, float y2, float y3, float t) noexcept
        {
            const float a = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
            const float b =  y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
            const float c = -0.5f * y0 + 0.5f * y2;
            return ((a * t + b) * t + c) * t + y1;
        }

        /** Sub-sample refinement of the correlation peak around an integer position. */
        double refinePosition (int center, double targetEnergy) const noexcept
        {
            constexpr int kSteps = kFineSteps;
            double bestNcc = -1.0e9;
            int bestQ = 0;
            double vals[2 * kSteps + 1];

            for (int q = -kSteps; q <= kSteps; ++q)
            {
                const double pos = (double) center + (double) q / (double) kSteps;
                double dot = 0.0, energy = 0.0;

                for (int j = 0; j < kFineLen; ++j)
                {
                    const float v = monoInterpolated (pos + (double) j);
                    dot += (double) v * (double) target[j];
                    energy += (double) v * v;
                }

                const double ncc = dot / std::sqrt (juce::jmax (1.0e-12, energy * targetEnergy));
                vals[q + kSteps] = ncc;

                if (ncc > bestNcc)
                {
                    bestNcc = ncc;
                    bestQ = q;
                }
            }

            double delta = (double) bestQ;

            if (bestQ > -kSteps && bestQ < kSteps)
            {
                const double y0 = vals[bestQ - 1 + kSteps];
                const double y1 = vals[bestQ + kSteps];
                const double y2 = vals[bestQ + 1 + kSteps];
                const double den = y0 - 2.0 * y1 + y2;
                if (std::abs (den) > 1.0e-12)
                    delta += juce::jlimit (-0.5, 0.5, 0.5 * (y0 - y2) / den);
            }

            return juce::jlimit (0.0, (double) (regionLen - 1), (double) center + delta / (double) kSteps);
        }

        bool generateFrame() noexcept
        {
            const int k = nextFrame;
            const double idealD = (double) k * (double) kHop / S;

            if (idealD >= (double) regionLen)
            {
                exhausted = true;
                streamEnd = (double) writtenEnd;
                return false;
            }

            double c = 0.0;

            if (k > 0)
            {
                // Natural continuation of the previously selected frame (double precision).
                const double natural = lastC + (double) kHop;

                double targetEnergy = 0.0;
                for (int j = 0; j < kCorrLen; ++j)
                {
                    const float v = monoInterpolated (natural + (double) j);
                    target[j] = v;
                    targetEnergy += (double) v * v;
                }

                const int idealInt = (int) std::floor (idealD);
                const int lo = juce::jmax (0, idealInt - kSearch);
                const int hi = juce::jmin (idealInt + kSearch, regionLen - 1);

                if (hi >= lo && targetEnergy > 1.0e-12)
                {
                    const int count = (hi - lo) + kCorrLen;
                    for (int j = 0; j < count; ++j)
                        scratchA[j] = monoAt ((int64_t) lo + j);

                    // Sliding energy of the candidate window.
                    double candEnergy = 0.0;
                    for (int j = 0; j < kFineLen; ++j)
                        candEnergy += (double) scratchA[j] * (double) scratchA[j];

                    // (energy of the full kCorrLen window: add the remaining part)
                    for (int j = kFineLen; j < kCorrLen; ++j)
                        candEnergy += (double) scratchA[j] * (double) scratchA[j];

                    double best = -1.0e9;

                    for (int cand = lo; cand <= hi; ++cand)
                    {
                        const float* p = scratchA + (cand - lo);
                        double dot = 0.0;
                        for (int j = 0; j < kCorrLen; ++j)
                            dot += (double) p[j] * (double) target[j];

                        const double ncc = dot / std::sqrt (juce::jmax (1.0e-12, candEnergy * targetEnergy));
                        scores[cand - lo] = (float) ncc;

                        if (ncc > best)
                            best = ncc;

                        if (cand < hi)
                        {
                            const double out = (double) scratchA[cand - lo];
                            const double in  = (double) scratchA[(cand - lo) + kCorrLen];
                            candEnergy += in * in - out * out;
                        }
                    }

                    // Among the (near-)best matches, prefer the one closest to the ideal position:
                    // keeps the long-term stretch factor exact for perfectly periodic material.
                    int bestCand = lo;
                    double bestDist = 1.0e30;

                    for (int cand = lo; cand <= hi; ++cand)
                    {
                        if ((double) scores[cand - lo] >= best - 2.0e-4)
                        {
                            const double dist = std::abs ((double) cand - idealD);
                            if (dist < bestDist)
                            {
                                bestDist = dist;
                                bestCand = cand;
                            }
                        }
                    }

                    c = refinePosition (bestCand, targetEnergy);
                }
                else
                {
                    c = juce::jlimit (0.0, (double) (regionLen - 1), idealD);
                }
            }

            lastC = c;

            const int64_t start = (int64_t) k * kHop;
            const float invHop  = juce::MathConstants<float>::pi / (float) kHop;

            // Clear the part of the ring that is newly touched by this frame.
            if (k == 0)
            {
                for (int ch = 0; ch < 2; ++ch)
                    for (int j = 0; j < kWindow; ++j)
                        ring[ch][(int) ((start + j) & kRingMask)] = 0.0f;
            }
            else
            {
                for (int ch = 0; ch < 2; ++ch)
                    for (int j = kHop; j < kWindow; ++j)
                        ring[ch][(int) ((start + j) & kRingMask)] = 0.0f;
            }

            // Overlap-add the windowed frame (fractional read at c).
            for (int j = 0; j < kWindow; ++j)
            {
                float w;
                if (k == 0)
                    w = (j < kHop) ? 1.0f : 0.5f * (1.0f + std::cos (invHop * (float) (j - kHop)));
                else
                    w = 0.5f * (1.0f - std::cos (invHop * (float) j));

                const double u = c + (double) j;
                const int ridx = (int) ((start + j) & kRingMask);

                ring[0][ridx] += interpolatedAt (0, u) * w;
                ring[1][ridx] += interpolatedAt (1, u) * w;
            }

            writtenEnd = (int) start + kWindow;
            finalEnd   = (int) start + kHop;
            nextFrame  = k + 1;
            return true;
        }

        const float* srcL = nullptr;
        const float* srcR = nullptr;
        int regionStart_ = 0;
        int regionLen = 1;
        bool rev = false;
        double S = 1.0;

        int nextFrame = 0;
        double lastC = 0.0;
        int finalEnd = 0;      // samples < finalEnd are final overlap-add results
        int writtenEnd = 0;    // samples < writtenEnd have been written at least once
        bool exhausted = false;
        double streamEnd = 0.0;

        float ring[2][kRing] {};
        float scratchA[kScratch] {};
        float target[kCorrLen] {};
        float scores[2 * kSearch + 1] {};
    };
}
