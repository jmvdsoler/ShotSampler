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

    // "Trim" knob (per sample, 0..100 %, like FL Studio's Sampler TRIM knob): cuts the sample itself
    // (leading/trailing silence is physically removed: the waveform shows only the trimmed audio and
    // playback uses only that part; Start/End handles stay at the ends).
    //   0 %          = no trim (the whole sample is kept)
    //   just above 0 = only near-silence is removed (-100 dB relative to the peak)
    //   50 % (def.)  = -60 dB relative to the peak (the classic automatic trim)
    //   100 %        = most aggressive: -24 dB relative to the peak (threshold-like FL's TRIM at max)
    inline constexpr float kTrimMaxPct = 100.0f;
    inline constexpr float kTrimDefaultPct = 50.0f;
    inline constexpr float kTrimMinThresholdDb = -100.0f;
    inline constexpr float kTrimBaseThresholdDb = -60.0f;
    inline constexpr float kTrimMaxThresholdDb = -24.0f;

    /** Silence threshold (dB relative to the asset peak) for a Trim knob value pct > 0 (0 = no trim). */
    inline float trimThresholdDb (float pct) noexcept
    {
        pct = juce::jlimit (0.0f, kTrimMaxPct, pct);
        if (pct <= kTrimDefaultPct)
            return kTrimMinThresholdDb
                 + (kTrimBaseThresholdDb - kTrimMinThresholdDb) * (pct / kTrimDefaultPct);
        return kTrimBaseThresholdDb
             + (kTrimMaxThresholdDb - kTrimBaseThresholdDb)
                 * ((pct - kTrimDefaultPct) / (kTrimMaxPct - kTrimDefaultPct));
    }

    // "Curva RND": emphasis of the Fade RND shape (0 = raised cosine, 100 = most pronounced).
    inline constexpr float kFadeRandomCurveMaxPct = 100.0f;

    // "Fade RND": the maximum random fade-out is proportional to the sample duration (up to 100 %
    // of the sample), with a 500 ms floor so short samples keep the classic 0-500 ms range.
    inline constexpr float kFadeRandomBaseMaxMs = 500.0f;
    inline constexpr float kFadeRandomDurationFraction = 1.0f;
    inline constexpr float kFadeRandomMaxMsLimit = 600000.0f;

    /** Maximum Fade RND (ms) for a sample of the given duration: max(500 ms, 100 % of the sample). */
    inline float fadeRandomMaxMs (double sampleDurationSeconds) noexcept
    {
        const double proportional = juce::jmax (0.0, sampleDurationSeconds) * 1000.0 * (double) kFadeRandomDurationFraction;
        return (float) juce::jlimit ((double) kFadeRandomBaseMaxMs, (double) kFadeRandomMaxMsLimit, proportional);
    }

    // "Time" knob (Stretch mode only): bipolar UI control -200..+200 with 0 = original duration.
    // It maps to the actual playback time percentage used by the engine:
    //   0 .. +200  -> 100 % .. 300 %  (linear: +50 = 150 % duration, +200 = 300 %)
    //  -99 .. 0    ->   1 % .. 100 %  (linear: -50 = 50 % duration, -99 = 1 %)
    // -200 .. -99  -> 1 % .. 0.1 %   (geometric, extreme shortening for long samples)
    inline constexpr float kTimeOffsetMin = -200.0f;
    inline constexpr float kTimeOffsetMax = 200.0f;
    inline constexpr float kTimeMinPct = 0.1f;
    inline constexpr float kTimeMaxPct = 300.0f;

    /** UI Time offset (-200..+200, 0 = original) -> actual playback time percentage (0.1..300 %). */
    inline float timePctFromOffset (float offset) noexcept
    {
        offset = juce::jlimit (kTimeOffsetMin, kTimeOffsetMax, offset);
        if (offset >= -99.0f)
            return 100.0f + offset;
        const float t = juce::jlimit (0.0f, 1.0f, (-offset - 99.0f) / 101.0f);
        return std::pow (0.1f, t);                        // 1 % down to 0.1 % at -200
    }

    /** Actual playback time percentage (0.1..300 %) -> UI Time offset (-200..+200). */
    inline float timeOffsetFromPct (float pct) noexcept
    {
        if (pct >= 1.0f)
            return juce::jlimit (kTimeOffsetMin, kTimeOffsetMax, pct - 100.0f);
        pct = juce::jlimit (kTimeMinPct, 1.0f, pct);
        const float t = juce::jlimit (0.0f, 1.0f, std::log (pct) / std::log (0.1f));
        return -(99.0f + 101.0f * t);
    }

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
        std::atomic<float> timePct { 100.0f };  // 0.1 .. 300 (%) actual playback time; UI shows offset -200..+200
        std::atomic<float> start   { 0.0f };    // 0 .. 1 of the source length
        std::atomic<float> end     { 1.0f };    // 0 .. 1
        std::atomic<int>   mode    { 0 };       // PwMode
        std::atomic<bool>  reverse { false };
        std::atomic<bool>  gate    { false };
        std::atomic<float> trimPct { kTrimDefaultPct }; // 0 = no trim (full sample); 0..100 = silence threshold (see trimThresholdDb)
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
        std::atomic<float> fadeRandomMs  { 0.0f };   // 0 .. fadeRandomMaxMs(sample): random fade-out length at the end of the sample, in ms
        std::atomic<float> fadeRandomCurve { 0.0f }; // 0 .. 100 (%): Fade RND shape emphasis (0 = raised cosine, 100 = max pronounced)
        std::atomic<bool>  trimLinkAll  { false };   // "Aplicar a todos" (under Trim): the Trim knob sets the same % on every sample
        std::atomic<bool>  allowStartClick { false }; // "Permitir clic" (under Inicio RND): no anti-click micro-fade at the random start
        std::atomic<bool>  applyAllLink { false };   // "Aplicar a todos" (right column): Mode, Reverse and Gate set on one sample apply to every sample
    };

    /**
        Audio asset: the decoded full audio (never modified) plus an optional physical trim window.
        The trim window [trimStart, trimEnd) selects which part of 'audio' is the actual sample: the
        waveform only draws that part, and playback (and the Start/End handles) are relative to it.
        'audio' is immutable and shared with playing voices; the window is updated in place through a
        single atomic 64-bit value (0 = whole sample), so the audio thread always reads a consistent
        pair. A SampleAsset's trim window belongs to the slot that owns it.
    */
    struct SampleAsset : public juce::ReferenceCountedObject
    {
        using Ptr = juce::ReferenceCountedObjectPtr<SampleAsset>;

        juce::AudioBuffer<float> audio;      // always stereo (mono sources are duplicated); full audio
        double sourceSampleRate = 44100.0;
        int sourceChannels = 1;
        juce::String fileName;               // file name only (used for sorting / display)
        juce::MemoryBlock originalFile;      // original file bytes, embedded in the plugin state
        std::uint64_t uid = 0;               // unique per decoded asset (cache invalidation)

        std::atomic<std::uint64_t> trimRange { 0 };   // packed (trimStart << 32) | trimEnd; 0 = whole sample

        int getFullNumSamples() const noexcept { return audio.getNumSamples(); }

        std::uint64_t getTrimRangePacked() const noexcept
        {
            const auto v = trimRange.load (std::memory_order_acquire);
            if (v != 0)
                return v;

            const auto n = (std::uint64_t) (std::uint32_t) juce::jmax (0, audio.getNumSamples());
            return n;                                  // start 0 (high 32 bits), end n (low 32 bits)
        }

        /** Sets the physical trim window [startSample, endSample) (clamped, at least one sample). */
        void setTrimRange (int startSample, int endSample) noexcept
        {
            const int n = audio.getNumSamples();
            if (n <= 0)
            {
                trimRange.store (0, std::memory_order_release);
                return;
            }

            const int s = juce::jlimit (0, n - 1, startSample);
            const int e = juce::jlimit (s + 1, n, endSample);

            if (s == 0 && e == n)
            {
                trimRange.store (0, std::memory_order_release);   // whole sample (canonical zero)
                return;
            }

            trimRange.store (((std::uint64_t) (std::uint32_t) s << 32) | (std::uint64_t) (std::uint32_t) e,
                             std::memory_order_release);
        }

        void resetTrimRange() noexcept { trimRange.store (0, std::memory_order_release); }

        int getTrimStart() const noexcept  { return (int) (getTrimRangePacked() >> 32); }
        int getTrimEnd() const noexcept    { return (int) (getTrimRangePacked() & 0xffffffffull); }
        int getTrimLength() const noexcept { return juce::jmax (0, getTrimEnd() - getTrimStart()); }

        /** Pointer to sample 0 of the trimmed sample (i.e. the full audio at trimStart). */
        const float* getTrimmedReadPointer (int channel) const noexcept
        {
            return audio.getReadPointer (channel) + getTrimStart();
        }

        /** Duration of the (trimmed) sample: what the waveform shows and what is played. */
        double lengthSeconds() const noexcept
        {
            return sourceSampleRate > 0.0 ? (double) getTrimLength() / sourceSampleRate : 0.0;
        }

        double fullLengthSeconds() const noexcept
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

    /** Sample window [start, end) of the audible part inside the full audio. */
    struct TrimSampleRange
    {
        int start = 0;
        int end = 0;
    };

    /**
        Automatic trim: finds the audible part of an asset (leading and trailing near-silence removed).
        A sample counts as audible when either channel reaches 'relThresholdDb' below the asset peak
        (with an absolute -100 dBFS floor, so silent assets stay whole). The Trim knob maps its
        percentage to 'relThresholdDb' through trimThresholdDb: 50 % = -60 dB (classic auto-trim),
        higher values also remove quieter noise floors and tails (100 % = -24 dB). A tiny margin is
        kept on both sides so slow attacks and decays are not clipped. This always scans the full
        decoded audio, never a previous trim window. Runs on the message thread only.
    */
    inline TrimSampleRange computeAutoTrimSamples (const SampleAsset& asset,
                                                   float relThresholdDb = -60.0f, double marginMs = 2.0) noexcept
    {
        const int numChannels = asset.audio.getNumChannels();
        const int n = asset.audio.getNumSamples();
        TrimSampleRange out { 0, juce::jmax (0, n) };
        if (n <= 1 || numChannels <= 0)
            return out;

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
            return out;                   // silent asset: leave it whole

        const float threshold = juce::jmax (peak * std::pow (10.0f, relThresholdDb / 20.0f), floorAmp);

        int first = 0;
        while (first < n && levelAt (first) < threshold)
            ++first;
        if (first >= n)
            return out;

        int last = n - 1;
        while (last > first && levelAt (last) < threshold)
            --last;

        const double sr = asset.sourceSampleRate > 0.0 ? asset.sourceSampleRate : 44100.0;
        const int margin = (int) std::llround (marginMs * 0.001 * sr);

        out.start = juce::jlimit (0, n - 1, first - margin);
        out.end   = juce::jlimit (out.start + 1, n, last + 1 + margin);
        return out;
    }

    /** Same as computeAutoTrimSamples but normalised to [0, 1] over the full decoded audio. */
    inline TrimRegion computeAutoTrim (const SampleAsset& asset,
                                       float relThresholdDb = -60.0f, double marginMs = 2.0) noexcept
    {
        TrimRegion r;
        const int n = asset.audio.getNumSamples();
        if (n <= 0)
            return r;

        const TrimSampleRange s = computeAutoTrimSamples (asset, relThresholdDb, marginMs);
        r.start = (float) ((double) s.start / (double) n);
        r.end   = (float) ((double) s.end / (double) n);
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
