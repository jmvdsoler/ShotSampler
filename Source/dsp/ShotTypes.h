#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace shotsampler
{
    inline constexpr int kMaxSlots  = 30;
    inline constexpr int kMaxVoices = 32;

    // Micro-fade used when two triggers fall inside the double-hit window.
    inline constexpr float kAntiClickMs = 3.0f;

    // Extra cut on top of the automatic trim ("Trim extra" knob), per sample.
    inline constexpr float kTrimExtraMaxMs = 100.0f;

    // "Curva RND": emphasis of the Fade RND shape (0 = raised cosine, 100 = most pronounced).
    inline constexpr float kFadeRandomCurveMaxPct = 100.0f;

    // Note that plays a sample at its original pitch (same as FL Studio's default channel note).
    inline constexpr int kRootNote = 60;

    enum class PwMode : int
    {
        Resample = 0,   // varispeed (band-limited polyphase sinc): pitch and duration are linked
        Stretch  = 1    // phase vocoder (identity phase locking) + resample: pitch and duration independent
    };

    struct SlotParams
    {
        std::atomic<float> gainDb  { 0.0f };    // -24 .. +12 dB
        std::atomic<float> pan     { 0.0f };    // -1 .. +1
        std::atomic<float> semis   { 0.0f };    // -24 .. +24
        std::atomic<float> cents   { 0.0f };    // -100 .. +100
        std::atomic<float> timePct { 100.0f };  // 50 .. 200 (%)
        std::atomic<float> start   { 0.0f };    // 0 .. 1 of the source length
        std::atomic<float> end     { 1.0f };    // 0 .. 1
        std::atomic<int>   mode    { 0 };       // PwMode
        std::atomic<bool>  reverse { false };
        std::atomic<bool>  gate    { false };
        std::atomic<bool>  trim    { true };    // auto-trim leading/trailing silence (default ON, applied on load)
        std::atomic<float> trimExtraMs { 0.0f }; // 0 .. 100: extra ms cut from both ends on top of auto-trim (only while Trim is ON)
    };

    struct GlobalParams
    {
        std::atomic<bool>  randomMode   { false };
        std::atomic<bool>  allowRepeat  { false };
        std::atomic<bool>  fadeEnabled  { true };
        std::atomic<float> fadeMs       { 30.0f };   // 0 .. 500
        std::atomic<float> doubleHitMs  { 80.0f };   // 0 .. 300
        std::atomic<float> releaseMs    { 10.0f };   // 0 .. 500
        std::atomic<float> velocity     { 70.0f };   // 0 .. 100 (%)
        std::atomic<float> masterDb     { 0.0f };    // -24 .. +12 dB
        std::atomic<float> startRandomMs { 0.0f };   // 0 .. 200: random start offset added to Start, in ms of the sample
        std::atomic<float> fadeRandomMs  { 0.0f };   // 0 .. 500: random fade-out length at the end of the sample, in ms
        std::atomic<float> fadeRandomCurve { 0.0f }; // 0 .. 100 (%): Fade RND shape emphasis (0 = raised cosine, 100 = max pronounced)
    };

    /** Immutable audio asset. Once published to a slot it is never modified. */
    struct SampleAsset : public juce::ReferenceCountedObject
    {
        using Ptr = juce::ReferenceCountedObjectPtr<SampleAsset>;

        juce::AudioBuffer<float> audio;      // always stereo (mono sources are duplicated)
        double sourceSampleRate = 44100.0;
        int sourceChannels = 1;
        juce::String fileName;               // file name only (used for sorting / display)
        juce::MemoryBlock originalFile;      // original file bytes, embedded in the plugin state
        std::uint64_t uid = 0;               // unique per decoded asset (cache invalidation)

        double lengthSeconds() const noexcept
        {
            return sourceSampleRate > 0.0 ? (double) audio.getNumSamples() / sourceSampleRate : 0.0;
        }
    };

    /** Normalised region [start, end] of a sample after automatic silence trimming. */
    struct TrimRegion
    {
        float start = 0.0f;
        float end   = 1.0f;
    };

    /**
        Automatic trim: finds the audible part of an asset (leading and trailing near-silence removed).
        A sample counts as audible when either channel reaches 'relThresholdDb' below the asset peak
        (with an absolute -100 dBFS floor, so silent assets stay whole). A tiny margin is kept on both
        sides so slow attacks and decay tails are never clipped. Runs on the message thread only.
    */
    inline TrimRegion computeAutoTrim (const SampleAsset& asset,
                                       float relThresholdDb = -60.0f, double marginMs = 2.0) noexcept
    {
        TrimRegion r;

        const int numChannels = asset.audio.getNumChannels();
        const int n = asset.audio.getNumSamples();
        if (n <= 1 || numChannels <= 0)
            return r;

        const float* L = asset.audio.getReadPointer (0);
        const float* R = numChannels > 1 ? asset.audio.getReadPointer (1) : L;

        auto levelAt = [L, R] (int i) noexcept
        {
            return juce::jmax (std::abs (L[i]), std::abs (R[i]));
        };

        float peak = 0.0f;
        for (int i = 0; i < n; ++i)
            peak = juce::jmax (peak, levelAt (i));

        const float floorAmp = 1.0e-5f;   // -100 dBFS
        if (peak < floorAmp)
            return r;                     // silent asset: leave it whole

        const float threshold = juce::jmax (peak * std::pow (10.0f, relThresholdDb / 20.0f), floorAmp);

        int first = 0;
        while (first < n && levelAt (first) < threshold)
            ++first;
        if (first >= n)
            return r;

        int last = n - 1;
        while (last > first && levelAt (last) < threshold)
            --last;

        const double sr = asset.sourceSampleRate > 0.0 ? asset.sourceSampleRate : 44100.0;
        const int margin = (int) std::llround (marginMs * 0.001 * sr);

        const int s0 = juce::jlimit (0, n - 1, first - margin);
        const int s1 = juce::jlimit (s0 + 1, n, last + 1 + margin);

        r.start = (float) ((double) s0 / (double) n);
        r.end   = (float) ((double) s1 / (double) n);
        return r;
    }

    /** juce::String(const char*) assumes ASCII; use this for UTF-8 literals with accents. */
    inline juce::String utf8 (const char* s)
    {
        return juce::String::fromUTF8 (s);
    }

    /** Equal-power pan gains for a pan value in [-1, 1]. */
    inline void panGains (float pan, float& left, float& right) noexcept
    {
        const float angle = (juce::jlimit (-1.0f, 1.0f, pan) + 1.0f) * 0.25f * juce::MathConstants<float>::pi;
        left  = std::cos (angle);
        right = std::sin (angle);
    }

    /** Natural ("human") compare: case-insensitive and numeric chunks compared as numbers. */
    inline int naturalCompare (const juce::String& a, const juce::String& b)
    {
        const int n1 = a.length();
        const int n2 = b.length();
        int i = 0, j = 0;

        while (i < n1 && j < n2)
        {
            const auto c1 = a[i];
            const auto c2 = b[j];

            if (juce::CharacterFunctions::isDigit (c1) && juce::CharacterFunctions::isDigit (c2))
            {
                int a0 = i, b0 = j;
                while (a0 < n1 && a[a0] == '0') ++a0;
                while (b0 < n2 && b[b0] == '0') ++b0;
                int ae = a0, be = b0;
                while (ae < n1 && juce::CharacterFunctions::isDigit (a[ae])) ++ae;
                while (be < n2 && juce::CharacterFunctions::isDigit (b[be])) ++be;

                const int lenA = ae - a0;
                const int lenB = be - b0;
                if (lenA != lenB)
                    return lenA < lenB ? -1 : 1;

                for (int k = 0; k < lenA; ++k)
                    if (a[a0 + k] != b[b0 + k])
                        return a[a0 + k] < b[b0 + k] ? -1 : 1;

                i = ae;
                j = be;
            }
            else
            {
                const auto l1 = juce::CharacterFunctions::toLowerCase (c1);
                const auto l2 = juce::CharacterFunctions::toLowerCase (c2);
                if (l1 != l2)
                    return l1 < l2 ? -1 : 1;
                ++i;
                ++j;
            }
        }

        if (i < n1) return 1;
        if (j < n2) return -1;
        return 0;
    }
}
