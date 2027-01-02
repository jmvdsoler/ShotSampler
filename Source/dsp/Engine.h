#pragma once

#include "ShotTypes.h"
#include "PlaybackVoice.h"
#include "SampleLoader.h"
#include <array>
#include <vector>

namespace shotsampler
{
    struct SampleSlot
    {
        SlotParams params;
        std::atomic<SampleAsset*> asset { nullptr };   // published pointer for the audio thread
        SampleAsset::Ptr owner;                        // message-thread ownership of the same asset

        juce::String fileName;                         // display name (file name)
        juce::String filePath;                         // original full path (reference / relink info)
        uint32_t colourArgb = 0xFFFF9F43u;
    };

    /**
        ShotSampler core: owns the slots, the voice pool and all real-time behaviour.

        Threading model
        - Message thread (UI / host state): addFile / removeSlot / replaceSlotFile / reset / loadState.
          Assets are immutable once published; replaced assets are retired and only freed after a
          3 second grace period, so the audio thread never touches freed memory.
        - Audio thread: process(). Reads/writes atomics only; the slot order is exchanged through
          a single-writer seqlock. No locks, no allocations, no file I/O.
    */
    class Engine
    {
    public:
        Engine();
        ~Engine();

        GlobalParams globals;

        // ------------------------------------------------------------------ message thread
        int  addFile (const juce::File& file, juce::String& message);
        int  addAsset (SampleAsset::Ptr asset, const juce::String& sourcePath = {},
                       const SlotParams* keepParams = nullptr, uint32_t colourArgb = 0);
        void removeSlot (int uiIndex);
        void removeAllSlots();
        int  replaceSlotFile (int uiIndex, const juce::File& file, juce::String& message);

        /** Manual order ("drag to reorder"): moves a slot and switches the list to manual ordering.
            In manual mode new samples are appended at the end instead of being re-sorted by name. */
        void moveSlot (int fromUiIndex, int toUiIndex);
        /** Back to automatic ordering: sort by natural file name (also accepts new samples sorted). */
        void sortByName();
        bool isManualOrder() const noexcept { return manualOrder; }
        void resetSlotParams (int uiIndex);
        /** Per-sample "Trim" knob (%, 0..100): physically trims leading/trailing silence from the
            sample (0 = full sample, 50 = -60 dB threshold, 100 = -24 dB). The Start/End handles are
            not touched: they stay relative to the trimmed sample. While globals.trimLinkAll
            ("Aplicar a todos") is ON the same value is applied to every sample at once. */
        void setSlotTrim (int uiIndex, float pct);
        /** Per-sample "Modo" (0 = Resample, 1 = Stretch), "Reverse" and "Gate". While
            globals.applyAllLink ("Aplicar a todos", right column) is ON, the value is also applied
            to every sample at once. */
        void setSlotMode (int uiIndex, int mode);
        void setSlotReverse (int uiIndex, bool reverse);
        void setSlotGate (int uiIndex, bool gate);
        /** Copies Mode, Reverse and Gate from the given slot to every sample (when the link is
            switched ON). */
        void applySlotParamsToAll (int uiIndex);
        void collectGarbage();
        void auditionSlot (int uiIndex);

        int getNumSlots() const noexcept              { return uiCount; }
        int slotIdAt (int uiIndex) const noexcept     { return (uiIndex >= 0 && uiIndex < uiCount) ? uiOrder[(size_t) uiIndex] : -1; }
        int findUiIndexForSlotId (int slotId) const noexcept;
        bool isSlotInUse (int slotId) const noexcept  { return findUiIndexForSlotId (slotId) >= 0; }
        SampleSlot& slotAt (int uiIndex) noexcept     { return slots[(size_t) uiOrder[(size_t) uiIndex]]; }
        const SampleSlot& slotAt (int uiIndex) const noexcept { return slots[(size_t) uiOrder[(size_t) uiIndex]]; }
        SampleSlot& slotById (int slotId) noexcept    { return slots[(size_t) slotId]; }
        const SampleSlot& slotById (int slotId) const noexcept { return slots[(size_t) slotId]; }

        uint32_t getStateRevision() const noexcept    { return stateRevision.load (std::memory_order_acquire); }
        void bumpStateRevision() noexcept             { stateRevision.fetch_add (1, std::memory_order_release); }

        juce::MemoryBlock saveState() const;
        bool loadState (const void* data, size_t size);

        // ------------------------------------------------------------------ audio thread
        void prepare (double sampleRate);
        void release() noexcept { for (auto& v : voices) v.kill(); }
        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi);

        uint32_t getTriggerCounter() const noexcept   { return triggerCounter.load (std::memory_order_acquire); }
        int getLastTriggeredSlot() const noexcept     { return lastTriggeredSlot.load (std::memory_order_relaxed); }
        int getActiveVoiceCount() const noexcept;     // diagnostics / tests

    private:
        // message-thread helpers
        int  allocFreeSlot() const noexcept;
        int  addAssetInternal (SampleAsset::Ptr asset, const juce::String& path, const SlotParams* keepParams, uint32_t colourArgb);
        void rebuildOrder();
        void publishOrder();
        void commitOrderChange();     // manual: publish as-is; automatic: sort by name
        int  compareSlotIds (int idA, int idB) const noexcept;
        uint32_t randomColour();
        void retire (SampleAsset::Ptr asset);
        static void resetParams (SlotParams& p) noexcept;
        /** Applies the slot's Trim knob: sets the physical trim window of the asset (or full sample). */
        static void applyTrim (SampleSlot& s) noexcept;

        // audio-thread helpers
        void refreshAudioOrder() noexcept;
        int  selectSlot() noexcept;
        void refillBag (int n) noexcept;
        inline uint32_t nextRandom() noexcept
        {
            rngState ^= rngState >> 12;
            rngState ^= rngState << 25;
            rngState ^= rngState >> 27;
            return (uint32_t) ((rngState * 2685821657736338717ull) >> 32);
        }
        inline int nextRandomInt (int n) noexcept { return (int) (nextRandom() % (uint32_t) n); }

        void triggerNote (int note, float velocity, int64_t timeSamples) noexcept;
        void triggerSlotByIndex (int slotId, int note, float velocity, int64_t timeSamples) noexcept;
        void releaseNote (int note, int64_t timeSamples) noexcept;
        void releaseAll() noexcept;
        void killAll() noexcept;
        void renderRange (float* outL, float* outR, int numSamples) noexcept;
        void pushAudition (int slotId) noexcept;
        int  popAudition() noexcept;

        // ------------------------------------------------------------------ data
        SampleLoader loader;
        std::array<SampleSlot, kMaxSlots> slots;
        std::array<int, kMaxSlots> uiOrder {};
        int uiCount = 0;
        bool manualOrder = false;                       // message thread only

        std::array<PlaybackVoice, kMaxVoices> voices;
        double hostSampleRate = 48000.0;

        // Published play order (single writer = message thread, readers = audio thread).
        std::atomic<uint32_t> orderVersion { 0 };   // seqlock: odd while being written
        int orderSlots[kMaxSlots] {};
        int orderCount = 0;

        // Audio-thread cache of the play order.
        int audioOrder[kMaxSlots] {};
        int audioOrderCount = 0;
        uint32_t audioOrderVersion = 0;

        // Selection state (audio thread only).
        int seqPos = 0;
        int bag[kMaxSlots] {};
        int bagCount = 0;
        int bagPos = 0;
        int lastPos = -1;
        uint64_t rngState = 0x9E3779B97F4A7C15ull;

        int64_t engineTime = 0;
        int64_t lastTriggerTime = 0;
        bool hasLastTrigger = false;

        std::atomic<uint32_t> triggerCounter { 0 };
        std::atomic<int> lastTriggeredSlot { -1 };
        std::atomic<uint32_t> stateRevision { 1 };

        // Audition requests: lock-free SPSC queue (UI -> audio).
        static constexpr uint32_t kAuditionQueueSize = 64;
        int auditionData[kAuditionQueueSize] {};
        std::atomic<uint32_t> auditionHead { 0 };
        std::atomic<uint32_t> auditionTail { 0 };

        // Retired assets waiting out the grace period.
        struct Retired
        {
            SampleAsset::Ptr asset;
            double timeMs;
        };
        std::vector<Retired> retired;
        juce::Random colourRng;

        static constexpr double kAssetGraceMs = 3000.0;
        static constexpr int kStateMagic = 0x5348534D;   // 'SHSM'
        static constexpr int kStateVersion = 10;         // v2: startRandomMs, v3: fadeRandomMs, v4: manualOrder, v5: trim flag, v6: trimExtraMs + fadeRandomCurve, v8: trimPct (single physical Trim knob; older trim fields/markers migrated), v9: trimLinkAll, v10: allowStartClick + applyAllLink
    };
}
