#include "Engine.h"
#include <algorithm>
#include <limits>

namespace shotsampler
{
    // ============================================================================================
    // Construction / lifetime
    // ============================================================================================

    Engine::Engine()
    {
        PvStretcher::prepareStatics();   // build the shared FFT/window tables now (message thread)

        rngState = (uint64_t) juce::Time::getHighResolutionTicks() | 1ull;
        rngState ^= (uint64_t) (juce::pointer_sized_int) this * 0x9E3779B97F4A7C15ull;
        if (rngState == 0)
            rngState = 0x9E3779B97F4A7C15ull;

        colourRng.setSeed ((juce::int64) juce::Time::currentTimeMillis() ^ (juce::int64) (juce::pointer_sized_int) this);
        uiOrder.fill (0);
        publishOrder();
    }

    Engine::~Engine()
    {
        for (auto& v : voices)
            v.kill();
    }

    void Engine::resetParams (SlotParams& p) noexcept
    {
        p.gainDb.store (0.0f);
        p.pan.store (0.0f);
        p.semis.store (0.0f);
        p.cents.store (0.0f);
        p.timePct.store (100.0f);
        p.start.store (0.0f);
        p.end.store (1.0f);
        p.mode.store (0);
        p.reverse.store (false);
        p.gate.store (false);
        p.trimPct.store (kTrimDefaultPct);
    }

    void Engine::applyTrim (SampleSlot& s) noexcept
    {
        if (s.owner == nullptr)
            return;

        // "Trim" (like FL Studio's Sampler TRIM knob) physically cuts the sample: the asset's trim
        // window is set to the audible range of its full audio. 0 % = no trim (whole sample). The
        // Start/End handles (relative to the trimmed sample) are intentionally left untouched, so
        // they never move when the knob changes. The asset peak is always above the threshold, so
        // the window can never collapse.
        const float pct = juce::jlimit (0.0f, kTrimMaxPct, s.params.trimPct.load (std::memory_order_relaxed));
        if (pct <= 0.0f)
        {
            s.owner->resetTrimRange();
            return;
        }

        const TrimSampleRange r = computeAutoTrimSamples (*s.owner, trimThresholdDb (pct));
        s.owner->setTrimRange (r.start, r.end);
    }

    int Engine::findUiIndexForSlotId (int slotId) const noexcept
    {
        for (int i = 0; i < uiCount; ++i)
            if (uiOrder[(size_t) i] == slotId)
                return i;
        return -1;
    }

    int Engine::allocFreeSlot() const noexcept
    {
        bool used[kMaxSlots] {};
        for (int i = 0; i < uiCount; ++i)
            used[uiOrder[(size_t) i]] = true;

        for (int k = 0; k < kMaxSlots; ++k)
            if (! used[k])
                return k;

        return -1;
    }

    uint32_t Engine::randomColour()
    {
        const float h = colourRng.nextFloat();
        const float s = 0.55f + 0.32f * colourRng.nextFloat();
        const float v = 0.98f;

        const float hh = h * 6.0f;
        const int sector = (int) std::floor (hh);
        const float f = hh - (float) sector;
        const float p = v * (1.0f - s);
        const float q = v * (1.0f - s * f);
        const float t = v * (1.0f - s * (1.0f - f));

        float r = 0.0f, g = 0.0f, b = 0.0f;
        switch (sector % 6)
        {
            case 0:  r = v; g = t; b = p; break;
            case 1:  r = q; g = v; b = p; break;
            case 2:  r = p; g = v; b = t; break;
            case 3:  r = p; g = q; b = v; break;
            case 4:  r = t; g = p; b = v; break;
            default: r = v; g = p; b = q; break;
        }

        auto to8 = [] (float x) -> uint32_t
        {
            return (uint32_t) juce::jlimit (0, 255, (int) std::lround (x * 255.0f));
        };

        return 0xFF000000u | (to8 (r) << 16) | (to8 (g) << 8) | to8 (b);
    }

    // ============================================================================================
    // Slot ordering / asset lifetime (message thread)
    // ============================================================================================

    int Engine::compareSlotIds (int idA, int idB) const noexcept
    {
        const auto& a = slots[(size_t) idA];
        const auto& b = slots[(size_t) idB];

        const int c = naturalCompare (a.fileName, b.fileName);
        if (c != 0)
            return c;

        const int p = a.filePath.compareIgnoreCase (b.filePath);
        if (p != 0)
            return p;

        return idA < idB ? -1 : (idA > idB ? 1 : 0);
    }

    void Engine::publishOrder()
    {
        const uint32_t v = orderVersion.load (std::memory_order_relaxed);
        orderVersion.store (v + 1, std::memory_order_release);   // odd: writing

        for (int i = 0; i < uiCount; ++i)
            orderSlots[i] = uiOrder[(size_t) i];
        orderCount = uiCount;

        orderVersion.store (v + 2, std::memory_order_release);   // even: stable
    }

    void Engine::rebuildOrder()
    {
        std::array<int, kMaxSlots> ids {};
        for (int i = 0; i < uiCount; ++i)
            ids[(size_t) i] = uiOrder[(size_t) i];

        std::sort (ids.begin(), ids.begin() + uiCount,
                   [this] (int a, int b) { return compareSlotIds (a, b) < 0; });

        uiOrder = ids;
        publishOrder();
        stateRevision.fetch_add (1, std::memory_order_release);
    }

    void Engine::commitOrderChange()
    {
        if (manualOrder)
        {
            publishOrder();
            stateRevision.fetch_add (1, std::memory_order_release);
        }
        else
        {
            rebuildOrder();
        }
    }

    void Engine::moveSlot (int fromUiIndex, int toUiIndex)
    {
        if (fromUiIndex < 0 || fromUiIndex >= uiCount || toUiIndex < 0 || toUiIndex >= uiCount
            || fromUiIndex == toUiIndex)
            return;

        const int id = uiOrder[(size_t) fromUiIndex];

        if (fromUiIndex < toUiIndex)
            for (int i = fromUiIndex; i < toUiIndex; ++i)
                uiOrder[(size_t) i] = uiOrder[(size_t) i + 1];
        else
            for (int i = fromUiIndex; i > toUiIndex; --i)
                uiOrder[(size_t) i] = uiOrder[(size_t) i - 1];

        uiOrder[(size_t) toUiIndex] = id;
        manualOrder = true;

        publishOrder();
        stateRevision.fetch_add (1, std::memory_order_release);
    }

    void Engine::sortByName()
    {
        manualOrder = false;
        rebuildOrder();
    }

    void Engine::retire (SampleAsset::Ptr asset)
    {
        if (asset != nullptr)
            retired.push_back ({ std::move (asset), juce::Time::getMillisecondCounterHiRes() });
    }

    void Engine::collectGarbage()
    {
        if (retired.empty())
            return;

        const double now = juce::Time::getMillisecondCounterHiRes();
        retired.erase (std::remove_if (retired.begin(), retired.end(),
                                       [now] (const Retired& r) { return now - r.timeMs > kAssetGraceMs; }),
                       retired.end());
    }

    int Engine::addAssetInternal (SampleAsset::Ptr asset, const juce::String& path,
                                  const SlotParams* keepParams, uint32_t colourArgb)
    {
        if (asset == nullptr || uiCount >= kMaxSlots)
            return -1;

        const int id = allocFreeSlot();
        if (id < 0)
            return -1;

        auto& s = slots[(size_t) id];
        s.owner = asset;
        s.fileName = asset->fileName;
        s.filePath = path;
        s.colourArgb = colourArgb != 0 ? colourArgb : randomColour();

        if (keepParams != nullptr)
        {
            s.params.gainDb.store  (keepParams->gainDb.load());
            s.params.pan.store     (keepParams->pan.load());
            s.params.semis.store   (keepParams->semis.load());
            s.params.cents.store   (keepParams->cents.load());
            s.params.timePct.store (keepParams->timePct.load());
            s.params.start.store   (keepParams->start.load());
            s.params.end.store     (keepParams->end.load());
            s.params.mode.store    (keepParams->mode.load());
            s.params.reverse.store (keepParams->reverse.load());
            s.params.gate.store    (keepParams->gate.load());
            s.params.trimPct.store (keepParams->trimPct.load());
        }
        else
        {
            resetParams (s.params);
        }

        // "Aplicar a todos": a sample added while the link is ON inherits the shared Trim % (all
        // existing samples share the same value while linked, so the first slot is representative).
        if (globals.trimLinkAll.load (std::memory_order_relaxed) && uiCount > 0)
            s.params.trimPct.store (slotAt (0).params.trimPct.load (std::memory_order_relaxed),
                                    std::memory_order_relaxed);

        // "Aplicar a todos" (right column): a sample added while the link is ON inherits the shared
        // Modo, Reverse and Gate as well.
        if (globals.applyAllLink.load (std::memory_order_relaxed) && uiCount > 0)
        {
            const auto& src = slotAt (0).params;
            s.params.mode.store    (src.mode.load (std::memory_order_relaxed), std::memory_order_relaxed);
            s.params.reverse.store (src.reverse.load (std::memory_order_relaxed), std::memory_order_relaxed);
            s.params.gate.store    (src.gate.load (std::memory_order_relaxed), std::memory_order_relaxed);
        }

        // Applies the physical trim window (default 50 % = classic auto-trim; the new asset starts
        // with its whole audio) and never touches Start/End.
        applyTrim (s);

        s.asset.store (asset.get(), std::memory_order_release);
        uiOrder[(size_t) uiCount++] = id;

        commitOrderChange();     // automatic: sorted by name; manual: appended at the end
        collectGarbage();
        return findUiIndexForSlotId (id);
    }

    int Engine::addAsset (SampleAsset::Ptr asset, const juce::String& sourcePath,
                          const SlotParams* keepParams, uint32_t colourArgb)
    {
        if (uiCount >= kMaxSlots)
            return -1;

        return addAssetInternal (asset, sourcePath, keepParams, colourArgb);
    }

    int Engine::addFile (const juce::File& file, juce::String& message)
    {
        if (uiCount >= kMaxSlots)
        {
            message = utf8 ("M\u00E1ximo 30 samples alcanzado");
            return -1;
        }

        auto asset = loader.loadFromFile (file, message);
        if (asset == nullptr)
            return -1;

        return addAssetInternal (asset, file.getFullPathName(), nullptr, 0);
    }

    void Engine::removeSlot (int uiIndex)
    {
        if (uiIndex < 0 || uiIndex >= uiCount)
            return;

        const int id = uiOrder[(size_t) uiIndex];

        for (int i = uiIndex; i + 1 < uiCount; ++i)
            uiOrder[(size_t) i] = uiOrder[(size_t) i + 1];
        --uiCount;

        auto& s = slots[(size_t) id];
        retire (std::move (s.owner));
        s.asset.store (nullptr, std::memory_order_release);

        commitOrderChange();
        collectGarbage();
    }

    void Engine::removeAllSlots()
    {
        for (int i = 0; i < uiCount; ++i)
        {
            auto& s = slots[(size_t) uiOrder[(size_t) i]];
            retire (std::move (s.owner));
            s.asset.store (nullptr, std::memory_order_release);
        }

        uiCount = 0;
        manualOrder = false;     // an empty list starts again in automatic (by name) mode
        publishOrder();
        stateRevision.fetch_add (1, std::memory_order_release);
        collectGarbage();
    }

    int Engine::replaceSlotFile (int uiIndex, const juce::File& file, juce::String& message)
    {
        if (uiIndex < 0 || uiIndex >= uiCount)
            return -1;

        auto asset = loader.loadFromFile (file, message);
        if (asset == nullptr)
            return -1;

        const int id = uiOrder[(size_t) uiIndex];
        auto& s = slots[(size_t) id];

        retire (std::move (s.owner));
        s.owner = asset;
        s.fileName = asset->fileName;
        s.filePath = file.getFullPathName();
        s.asset.store (asset.get(), std::memory_order_release);

        // Fresh sample: Start/End handles back to the whole (trimmed) sample; the Trim knob value is
        // kept and applied physically to the new file.
        s.params.start.store (0.0f, std::memory_order_relaxed);
        s.params.end.store (1.0f, std::memory_order_relaxed);
        applyTrim (s);

        commitOrderChange();     // manual: the slot keeps its place; automatic: re-sorted by the new name
        collectGarbage();
        return findUiIndexForSlotId (id);
    }

    void Engine::resetSlotParams (int uiIndex)
    {
        if (uiIndex < 0 || uiIndex >= uiCount)
            return;

        resetParams (slotAt (uiIndex).params);   // Trim 50 %, Start/End 0..1
        applyTrim (slotAt (uiIndex));            // physical trim window at the default 50 %
        if (globals.applyAllLink.load (std::memory_order_relaxed))
            applySlotParamsToAll (uiIndex);      // Modo, Reverse and Gate reset on every sample too
        stateRevision.fetch_add (1, std::memory_order_release);
    }

    void Engine::setSlotMode (int uiIndex, int mode)
    {
        if (uiIndex < 0 || uiIndex >= uiCount)
            return;

        const int m = (mode == (int) PwMode::Stretch) ? 1 : 0;
        if (globals.applyAllLink.load (std::memory_order_relaxed))
        {
            for (int i = 0; i < uiCount; ++i)
                slotAt (i).params.mode.store (m, std::memory_order_relaxed);
        }
        else
        {
            slotAt (uiIndex).params.mode.store (m, std::memory_order_relaxed);
        }

        stateRevision.fetch_add (1, std::memory_order_release);
    }

    void Engine::setSlotReverse (int uiIndex, bool reverse)
    {
        if (uiIndex < 0 || uiIndex >= uiCount)
            return;

        if (globals.applyAllLink.load (std::memory_order_relaxed))
        {
            for (int i = 0; i < uiCount; ++i)
                slotAt (i).params.reverse.store (reverse, std::memory_order_relaxed);
        }
        else
        {
            slotAt (uiIndex).params.reverse.store (reverse, std::memory_order_relaxed);
        }

        stateRevision.fetch_add (1, std::memory_order_release);
    }

    void Engine::setSlotGate (int uiIndex, bool gate)
    {
        if (uiIndex < 0 || uiIndex >= uiCount)
            return;

        if (globals.applyAllLink.load (std::memory_order_relaxed))
        {
            for (int i = 0; i < uiCount; ++i)
                slotAt (i).params.gate.store (gate, std::memory_order_relaxed);
        }
        else
        {
            slotAt (uiIndex).params.gate.store (gate, std::memory_order_relaxed);
        }

        stateRevision.fetch_add (1, std::memory_order_release);
    }

    void Engine::applySlotParamsToAll (int uiIndex)
    {
        if (uiIndex < 0 || uiIndex >= uiCount)
            return;

        const auto& src = slotAt (uiIndex).params;
        const int mode = src.mode.load (std::memory_order_relaxed);
        const bool reverse = src.reverse.load (std::memory_order_relaxed);
        const bool gate = src.gate.load (std::memory_order_relaxed);

        for (int i = 0; i < uiCount; ++i)
        {
            auto& p = slotAt (i).params;
            p.mode.store (mode, std::memory_order_relaxed);
            p.reverse.store (reverse, std::memory_order_relaxed);
            p.gate.store (gate, std::memory_order_relaxed);
        }

        stateRevision.fetch_add (1, std::memory_order_release);
    }

    void Engine::setSlotTrim (int uiIndex, float pct)
    {
        if (uiIndex < 0 || uiIndex >= uiCount)
            return;

        const float clamped = juce::jlimit (0.0f, kTrimMaxPct, pct);

        if (globals.trimLinkAll.load (std::memory_order_relaxed))
        {
            // "Aplicar a todos": the same Trim % is applied to every sample at once.
            for (int i = 0; i < uiCount; ++i)
            {
                auto& s = slotAt (i);
                s.params.trimPct.store (clamped, std::memory_order_relaxed);
                applyTrim (s);   // cuts each sample itself; Start/End handles are not moved
            }
        }
        else
        {
            auto& s = slotAt (uiIndex);
            s.params.trimPct.store (clamped, std::memory_order_relaxed);
            applyTrim (s);       // cuts the sample itself; Start/End handles are not moved
        }

        stateRevision.fetch_add (1, std::memory_order_release);
    }

    void Engine::auditionSlot (int uiIndex)
    {
        pushAudition (slotIdAt (uiIndex));
    }

    // ============================================================================================
    // State
    // ============================================================================================

    juce::MemoryBlock Engine::saveState() const
    {
        juce::MemoryBlock block;

        {
            juce::MemoryOutputStream os (block, false);

            os.writeInt (kStateMagic);
            os.writeInt (kStateVersion);

            os.writeBool (globals.randomMode.load());
            os.writeBool (globals.allowRepeat.load());
            os.writeBool (globals.fadeEnabled.load());
            os.writeFloat (globals.fadeMs.load());
            os.writeFloat (globals.doubleHitMs.load());
            os.writeFloat (globals.releaseMs.load());
            os.writeFloat (globals.velocity.load());
            os.writeFloat (globals.masterDb.load());
            os.writeFloat (globals.startRandomMs.load());
            os.writeFloat (globals.fadeRandomMs.load());
            os.writeBool (manualOrder);
            os.writeFloat (globals.fadeRandomCurve.load());
            os.writeBool (globals.trimLinkAll.load());       // v9: "Aplicar a todos" (Trim) switch
            os.writeBool (globals.allowStartClick.load());   // v10: "Permitir clic" (Inicio RND)
            os.writeBool (globals.applyAllLink.load());      // v10: "Aplicar a todos" (Modo/Reverse/Gate)

            os.writeInt (uiCount);

            for (int i = 0; i < uiCount; ++i)
            {
                const auto& s = slotAt (i);
                os.writeString (s.fileName);
                os.writeString (s.filePath);
                os.writeInt ((int) s.colourArgb);

                os.writeFloat (s.params.gainDb.load());
                os.writeFloat (s.params.pan.load());
                os.writeFloat (s.params.semis.load());
                os.writeFloat (s.params.cents.load());
                os.writeFloat (s.params.timePct.load());
                os.writeFloat (s.params.start.load());
                os.writeFloat (s.params.end.load());
                os.writeInt   (s.params.mode.load());
                os.writeBool  (s.params.reverse.load());
                os.writeBool  (s.params.gate.load());
                os.writeFloat (s.params.trimPct.load());      // v8: single physical Trim knob (Start/End relative to the trimmed sample)

                const auto* bytes = static_cast<const char*> (s.owner->originalFile.getData());
                const int size = (int) s.owner->originalFile.getSize();
                os.writeInt (size);
                os.write (bytes, (size_t) size);
            }
        }

        return block;
    }

    bool Engine::loadState (const void* data, size_t size)
    {
        if (data == nullptr || size < 24)
            return false;

        juce::MemoryInputStream in (data, size, false);

        if (in.readInt() != kStateMagic)
            return false;

        const int version = in.readInt();
        if (version < 1 || version > kStateVersion)
            return false;

        const bool rnd       = in.readBool();
        const bool rep       = in.readBool();
        const bool fadeOn    = in.readBool();
        const float fadeMs   = in.readFloat();
        const float dblMs    = in.readFloat();
        const float relMs    = in.readFloat();
        const float vel      = in.readFloat();
        const float masterDb = in.readFloat();
        const float startRndMs = version >= 2 ? in.readFloat() : 0.0f;
        const float fadeRndMs  = version >= 3 ? in.readFloat() : 0.0f;
        const bool savedManual = version >= 4 ? in.readBool() : false;
        const float fadeRndCurve = version >= 6 ? in.readFloat() : 0.0f;
        const bool savedTrimLinkAll = version >= 9 ? in.readBool() : false;
        const bool savedAllowStartClick = version >= 10 ? in.readBool() : false;
        const bool savedApplyAllLink = version >= 10 ? in.readBool() : false;

        // The global block must be complete (otherwise a truncated state with 0 slots would look valid).
        if (in.getNumBytesRemaining() < 4)
            return false;

        const int n = in.readInt();
        if (n < 0 || n > kMaxSlots || (n > 0 && in.getNumBytesRemaining() <= 0))
            return false;

        struct LoadedSlot
        {
            juce::String name, path;
            uint32_t colour = 0;
            float gainDb = 0, pan = 0, semis = 0, cents = 0, timePct = 100, start = 0, end = 1;
            float trimPct = kTrimDefaultPct;
            int mode = 0;
            bool reverse = false, gate = false;
            bool legacyTrimState = false;   // v1..v7: start/end are markers over the full audio
            bool legacyTrimOn = true;
            SampleAsset::Ptr asset;
        };

        std::vector<LoadedSlot> loaded;
        loaded.reserve ((size_t) n);

        for (int i = 0; i < n; ++i)
        {
            if (in.getNumBytesRemaining() <= 0)
                return false;

            LoadedSlot it;
            it.name   = in.readString();
            it.path   = in.readString();
            it.colour = (uint32_t) in.readInt();

            it.gainDb  = in.readFloat();
            it.pan     = in.readFloat();
            it.semis   = in.readFloat();
            it.cents   = in.readFloat();
            it.timePct = in.readFloat();
            it.start   = in.readFloat();
            it.end     = in.readFloat();
            it.mode    = in.readInt();
            it.reverse = in.readBool();
            it.gate    = in.readBool();

            if (version >= 8)
            {
                it.trimPct = in.readFloat();                    // single physical Trim knob (0..100 %)
            }
            else
            {
                it.legacyTrimState = true;
                it.legacyTrimOn = version >= 5 ? in.readBool() : true;   // older projects default to Trim ON
                if (version >= 6)
                    (void) in.readFloat();                      // v6 trimExtraMs / v7 trimExtraPct: superseded by trimPct
            }

            const int fileSize = in.readInt();
            if (fileSize <= 0 || (int64_t) fileSize > (int64_t) in.getNumBytesRemaining())
                return false;

            juce::MemoryBlock bytes ((size_t) fileSize);
            if (in.read (bytes.getData(), (size_t) fileSize) != fileSize)
                return false;

            juce::String err;
            auto asset = loader.loadFromBytes (bytes, it.name.isNotEmpty() ? it.name : juce::String ("Sample"), err);
            if (asset != nullptr)
            {
                it.asset = asset;
                loaded.push_back (std::move (it));
            }
        }

        // ---- Everything parsed: commit (message thread). ----
        for (int i = 0; i < uiCount; ++i)
        {
            auto& s = slots[(size_t) uiOrder[(size_t) i]];
            retire (std::move (s.owner));
            s.asset.store (nullptr, std::memory_order_release);
        }
        uiCount = 0;
        manualOrder = savedManual;
        publishOrder();   // empty for a moment, so the audio thread stops picking stale slots

        globals.randomMode.store (rnd);
        globals.allowRepeat.store (rep);
        globals.fadeEnabled.store (fadeOn);
        globals.fadeMs.store (juce::jlimit (0.0f, 500.0f, fadeMs));
        globals.doubleHitMs.store (juce::jlimit (0.0f, 300.0f, dblMs));
        globals.releaseMs.store (juce::jlimit (0.0f, 500.0f, relMs));
        globals.velocity.store (juce::jlimit (0.0f, 100.0f, vel));
        globals.masterDb.store (juce::jlimit (-24.0f, 12.0f, masterDb));
        globals.startRandomMs.store (juce::jlimit (0.0f, 200.0f, startRndMs));
        globals.fadeRandomMs.store (juce::jlimit (0.0f, kFadeRandomMaxMsLimit, fadeRndMs));
        globals.fadeRandomCurve.store (juce::jlimit (0.0f, kFadeRandomCurveMaxPct, fadeRndCurve));
        globals.trimLinkAll.store (savedTrimLinkAll);
        globals.allowStartClick.store (savedAllowStartClick);
        globals.applyAllLink.store (savedApplyAllLink);

        for (auto& it : loaded)
        {
            const int id = allocFreeSlot();
            if (id < 0)
                break;

            auto& s = slots[(size_t) id];
            s.owner = it.asset;
            s.fileName = it.name.isNotEmpty() ? it.name : it.asset->fileName;
            s.filePath = it.path;
            s.colourArgb = it.colour != 0 ? it.colour : randomColour();

            s.params.gainDb.store  (juce::jlimit (-24.0f, 12.0f, it.gainDb));
            s.params.pan.store     (juce::jlimit (-1.0f, 1.0f, it.pan));
            s.params.semis.store   (juce::jlimit (-24.0f, 24.0f, it.semis));
            s.params.cents.store   (juce::jlimit (-100.0f, 100.0f, it.cents));
            s.params.timePct.store (juce::jlimit (kTimeMinPct, kTimeMaxPct, it.timePct));
            s.params.mode.store    (it.mode == (int) PwMode::Stretch ? 1 : 0);
            s.params.reverse.store (it.reverse);
            s.params.gate.store    (it.gate);

            if (it.legacyTrimState)
            {
                // Old versions (v1..v7) applied the trim to the Start/End markers over the full sample.
                // Migrate that playable region into the sample's physical trim window (playback stays
                // the same) and leave the handles at the ends of the trimmed sample. With Trim OFF the
                // full sample is kept and the saved markers are preserved.
                if (it.legacyTrimOn)
                {
                    const int fullLen = it.asset->getFullNumSamples();
                    if (fullLen > 1)
                    {
                        const int s0 = juce::jlimit (0, fullLen - 1,
                                                     (int) std::llround ((double) juce::jlimit (0.0f, 1.0f, it.start) * (double) fullLen));
                        const int s1 = juce::jlimit (s0 + 1, fullLen,
                                                     (int) std::llround ((double) juce::jlimit (0.0f, 1.0f, it.end) * (double) fullLen));
                        it.asset->setTrimRange (s0, s1);
                    }

                    s.params.trimPct.store (kTrimDefaultPct);
                    s.params.start.store (0.0f);
                    s.params.end.store (1.0f);
                }
                else
                {
                    it.asset->resetTrimRange();
                    s.params.trimPct.store (0.0f);
                    s.params.start.store (juce::jlimit (0.0f, 1.0f, it.start));
                    s.params.end.store (juce::jlimit (0.0f, 1.0f, it.end));
                }
            }
            else
            {
                // v8+: Start/End are relative to the trimmed sample. Rebuild the physical trim window
                // from the saved Trim knob, then restore the markers on top of it (manual handles are
                // kept). applyTrim never modifies Start/End.
                s.params.trimPct.store (juce::jlimit (0.0f, kTrimMaxPct, it.trimPct));
                s.params.start.store (juce::jlimit (0.0f, 1.0f, it.start));
                s.params.end.store (juce::jlimit (0.0f, 1.0f, it.end));
                applyTrim (s);
            }

            s.asset.store (it.asset.get(), std::memory_order_release);
            uiOrder[(size_t) uiCount++] = id;
        }

        // Items were restored in their saved order: manual keeps it, automatic re-sorts by name.
        commitOrderChange();
        collectGarbage();
        return true;
    }

    // ============================================================================================
    // Audition queue (lock-free SPSC)
    // ============================================================================================

    void Engine::pushAudition (int slotId) noexcept
    {
        if (slotId < 0)
            return;

        const uint32_t head = auditionHead.load (std::memory_order_relaxed);
        const uint32_t tail = auditionTail.load (std::memory_order_acquire);
        if (head - tail >= kAuditionQueueSize)
            return;

        auditionData[head % kAuditionQueueSize] = slotId;
        auditionHead.store (head + 1, std::memory_order_release);
    }

    int Engine::popAudition() noexcept
    {
        const uint32_t tail = auditionTail.load (std::memory_order_relaxed);
        const uint32_t head = auditionHead.load (std::memory_order_acquire);
        if (tail == head)
            return -1;

        const int slotId = auditionData[tail % kAuditionQueueSize];
        auditionTail.store (tail + 1, std::memory_order_release);
        return slotId;
    }

    // ============================================================================================
    // Audio thread
    // ============================================================================================

    void Engine::prepare (double sampleRate)
    {
        hostSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;

        for (auto& v : voices)
            v.kill();

        engineTime = 0;
        lastTriggerTime = 0;
        hasLastTrigger = false;

        seqPos = 0;
        bagCount = 0;
        bagPos = 0;
        lastPos = -1;

        while (popAudition() >= 0) {}
        lastTriggeredSlot.store (-1, std::memory_order_relaxed);
    }

    int Engine::getActiveVoiceCount() const noexcept
    {
        int count = 0;
        for (const auto& v : voices)
            if (v.isActive())
                ++count;
        return count;
    }

    void Engine::refreshAudioOrder() noexcept
    {
        const uint32_t v = orderVersion.load (std::memory_order_acquire);
        if (v == audioOrderVersion || (v & 1u) != 0)
            return;

        for (int attempt = 0; attempt < 8; ++attempt)
        {
            const uint32_t v1 = orderVersion.load (std::memory_order_acquire);
            if ((v1 & 1u) != 0)
                continue;

            int count = orderCount;
            count = juce::jlimit (0, kMaxSlots, count);

            for (int i = 0; i < count; ++i)
                audioOrder[i] = orderSlots[i];

            std::atomic_thread_fence (std::memory_order_acquire);

            const uint32_t v2 = orderVersion.load (std::memory_order_acquire);
            if (v1 == v2)
            {
                audioOrderCount = count;
                audioOrderVersion = v2;
                bagCount = 0;
                bagPos = 0;
                lastPos = -1;
                if (seqPos >= audioOrderCount)
                    seqPos = 0;
                return;
            }
        }
    }

    void Engine::refillBag (int n) noexcept
    {
        for (int i = 0; i < n; ++i)
            bag[i] = i;

        for (int i = n - 1; i > 0; --i)
        {
            const int j = nextRandomInt (i + 1);
            std::swap (bag[i], bag[j]);
        }

        // Never start a new bag with the sample that was played last.
        if (n > 1 && bag[0] == lastPos)
        {
            const int j = 1 + nextRandomInt (n - 1);
            std::swap (bag[0], bag[j]);
        }

        bagCount = n;
        bagPos = 0;
    }

    int Engine::selectSlot() noexcept
    {
        refreshAudioOrder();

        const int n = audioOrderCount;
        if (n <= 0)
            return -1;

        const bool random  = globals.randomMode.load (std::memory_order_relaxed);
        const bool repeats = globals.allowRepeat.load (std::memory_order_relaxed);

        if (! random)
        {
            if (seqPos >= n || seqPos < 0)
                seqPos = 0;

            const int pos = seqPos;
            seqPos = (seqPos + 1) % n;
            return audioOrder[pos];
        }

        int pos;

        if (repeats)
        {
            // Pure random: any sample, the same one may repeat.
            pos = nextRandomInt (n);
        }
        else
        {
            // Shuffle bag: no repeats until every sample has played.
            if (bagPos >= bagCount)
                refillBag (n);

            // Never play the same sample twice in a row (covers mode toggling mid-bag).
            if (bagPos < bagCount && bag[bagPos] == lastPos && bagPos + 1 < bagCount)
                std::swap (bag[bagPos], bag[bagPos + 1]);

            pos = bag[bagPos++];
        }

        lastPos = pos;
        return audioOrder[pos];
    }

    void Engine::triggerNote (int note, float velocity, int64_t timeSamples) noexcept
    {
        const int slotId = selectSlot();
        if (slotId < 0)
            return;

        triggerSlotByIndex (slotId, note, velocity, timeSamples);
    }

    void Engine::triggerSlotByIndex (int slotId, int note, float velocity, int64_t timeSamples) noexcept
    {
        if (slotId < 0 || slotId >= kMaxSlots)
            return;

        auto& slot = slots[(size_t) slotId];
        SampleAsset* asset = slot.asset.load (std::memory_order_acquire);
        if (asset == nullptr)
            return;

        // ---- choke the previous voices ----
        const bool  fadeOn  = globals.fadeEnabled.load (std::memory_order_relaxed);
        const float fadeMs  = globals.fadeMs.load (std::memory_order_relaxed);
        const float dblMs   = globals.doubleHitMs.load (std::memory_order_relaxed);
        const int64_t dblSamples = (int64_t) ((double) dblMs * 0.001 * hostSampleRate + 0.5);
        const int64_t delta = timeSamples - lastTriggerTime;
        const bool rapid = hasLastTrigger && dblSamples > 0 && delta >= 0 && delta <= dblSamples;

        int chokeSamples = 0;   // 0 = hard cut
        if (fadeOn && fadeMs > 0.0f)
        {
            const float effMs = rapid ? juce::jmin (fadeMs, kAntiClickMs) : fadeMs;
            chokeSamples = juce::jmax (1, (int) ((double) effMs * 0.001 * hostSampleRate + 0.5));
        }

        for (auto& v : voices)
            if (v.isActive())
                v.beginChoke (chokeSamples);

        lastTriggerTime = timeSamples;
        hasLastTrigger = true;

        // ---- start the new voice (always at full level, no fade-in) ----
        PlaybackVoice* target = nullptr;
        for (auto& v : voices)
        {
            if (! v.isActive())
            {
                target = &v;
                break;
            }
        }

        if (target == nullptr)
        {
            target = &voices[0];
            float best = target->getFadeFractionRemaining();
            for (auto& v : voices)
            {
                const float f = v.getFadeFractionRemaining();
                if (f < best)
                {
                    best = f;
                    target = &v;
                }
            }
        }

        const SlotParamsSnapshot snap = SlotParamsSnapshot::capture (slot.params);
        const float velAmount = globals.velocity.load (std::memory_order_relaxed) * 0.01f;
        const float velGain = juce::jlimit (0.0f, 1.0f, 1.0f - velAmount * (1.0f - juce::jlimit (0.0f, 1.0f, velocity)));

        // "Inicio RND": a fresh random offset in [0, startRandomMs] on every trigger.
        float jitterSeconds = 0.0f;
        const float startRndMs = globals.startRandomMs.load (std::memory_order_relaxed);
        if (startRndMs > 0.0f)
            jitterSeconds = (float) (((double) nextRandom() * (1.0 / 4294967296.0)) * (double) startRndMs * 0.001);

        // "Fade RND": a fresh random fade-out length in [0, fadeRandomMs] for the end of the sample.
        // "Curva RND" shapes that fade (0 = raised cosine, 100 = most pronounced); it has no effect
        // while Fade RND is 0 (the knob is disabled in the UI too).
        float fadeOutSeconds = 0.0f;
        float fadeOutCurve = 0.0f;
        const float fadeRndMs = globals.fadeRandomMs.load (std::memory_order_relaxed);
        if (fadeRndMs > 0.0f)
        {
            // The maximum random fade is proportional to the duration of the sample being played
            // (100 %, at least 500 ms): long samples can fade much more than 500 ms, short ones keep
            // the classic range. The knob's UI range follows the selected sample's duration.
            const float effFadeMs = juce::jmin (fadeRndMs, fadeRandomMaxMs (asset->lengthSeconds()));
            fadeOutSeconds = (float) (((double) nextRandom() * (1.0 / 4294967296.0)) * (double) effFadeMs * 0.001);
            fadeOutCurve = juce::jlimit (0.0f, 1.0f,
                                         globals.fadeRandomCurve.load (std::memory_order_relaxed) / kFadeRandomCurveMaxPct);
        }

        const bool allowStartClick = globals.allowStartClick.load (std::memory_order_relaxed);
        target->start (asset, snap, note, velGain, hostSampleRate, jitterSeconds, fadeOutSeconds, fadeOutCurve,
                       allowStartClick);

        lastTriggeredSlot.store (slotId, std::memory_order_relaxed);
        triggerCounter.fetch_add (1, std::memory_order_release);
    }

    void Engine::releaseNote (int note, int64_t /*timeSamples*/) noexcept
    {
        const float relMs = globals.releaseMs.load (std::memory_order_relaxed);
        const int relSamples = relMs > 0.0f ? juce::jmax (1, (int) ((double) relMs * 0.001 * hostSampleRate + 0.5)) : 0;

        for (auto& v : voices)
        {
            if (v.isActive() && v.isGate() && ! v.isReleasing() && v.getNote() == note)
                v.beginRelease (relSamples);
        }
    }

    void Engine::releaseAll() noexcept
    {
        const float relMs = globals.releaseMs.load (std::memory_order_relaxed);
        const int relSamples = relMs > 0.0f ? juce::jmax (1, (int) ((double) relMs * 0.001 * hostSampleRate + 0.5)) : 0;

        for (auto& v : voices)
            if (v.isActive() && ! v.isReleasing())
                v.beginRelease (relSamples);
    }

    void Engine::killAll() noexcept
    {
        for (auto& v : voices)
            v.kill();
    }

    void Engine::renderRange (float* outL, float* outR, int numSamples) noexcept
    {
        for (auto& v : voices)
            if (v.isActive())
                v.renderAdd (outL, outR, numSamples);
    }

    void Engine::process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
    {
        const int numSamples = buffer.getNumSamples();
        const int numCh = buffer.getNumChannels();

        buffer.clear();

        if (numCh < 2 || numSamples <= 0)
            return;

        float* outL = buffer.getWritePointer (0);
        float* outR = buffer.getWritePointer (1);

        // Auditions requested from the UI start at the beginning of this block.
        for (int slotId = popAudition(); slotId >= 0; slotId = popAudition())
            triggerSlotByIndex (slotId, kRootNote, 1.0f, engineTime);

        int cursor = 0;

        for (const auto metadata : midi)
        {
            const auto msg = metadata.getMessage();
            const int off = juce::jlimit (cursor, numSamples, metadata.samplePosition);

            if (off > cursor)
            {
                renderRange (outL + cursor, outR + cursor, off - cursor);
                cursor = off;
            }

            const int64_t t = engineTime + cursor;

            if (msg.isNoteOn())
                triggerNote (msg.getNoteNumber(), msg.getFloatVelocity(), t);
            else if (msg.isNoteOff())
                releaseNote (msg.getNoteNumber(), t);
            else if (msg.isAllNotesOff())
                releaseAll();
            else if (msg.isAllSoundOff())
                killAll();
        }

        if (cursor < numSamples)
            renderRange (outL + cursor, outR + cursor, numSamples - cursor);

        const float masterGain = juce::Decibels::decibelsToGain (globals.masterDb.load (std::memory_order_relaxed));
        if (masterGain != 1.0f)
            buffer.applyGain (0, numSamples, masterGain);

        engineTime += numSamples;
    }
}
