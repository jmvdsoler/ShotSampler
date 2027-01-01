#include "SampleLoader.h"

#include <wavpack.h>

#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

namespace shotsampler
{
    namespace
    {
        std::uint64_t nextAssetUid() noexcept
        {
            static std::atomic<std::uint64_t> counter { 1 };
            return counter.fetch_add (1, std::memory_order_relaxed);
        }

        // ------------------------------------------------------------------------------------------
        // WavPack (.wv) decoding from an in-memory buffer (the file bytes are already kept in
        // SampleAsset::originalFile for embedding in the plugin state, so no temp files are needed).
        // ------------------------------------------------------------------------------------------
        struct WvMemoryReader
        {
            unsigned char* data = nullptr;
            size_t size = 0;
            size_t pos = 0;
        };

        int32_t wvRead (void* id, void* out, int32_t bcount)
        {
            auto* r = static_cast<WvMemoryReader*> (id);
            if (bcount <= 0 || r->pos >= r->size)
                return 0;

            const size_t n = juce::jmin ((size_t) bcount, r->size - r->pos);
            std::memcpy (out, r->data + r->pos, n);
            r->pos += n;
            return (int32_t) n;
        }

        int64_t wvGetPos (void* id)
        {
            return (int64_t) static_cast<WvMemoryReader*> (id)->pos;
        }

        int wvSetPosAbs (void* id, int64_t pos)
        {
            auto* r = static_cast<WvMemoryReader*> (id);
            if (pos < 0 || (uint64_t) pos > (uint64_t) r->size)
                return -1;
            r->pos = (size_t) pos;
            return 0;
        }

        int wvSetPosRel (void* id, int64_t delta, int mode)
        {
            auto* r = static_cast<WvMemoryReader*> (id);
            int64_t base = 0;

            if (mode == SEEK_CUR)      base = (int64_t) r->pos;
            else if (mode == SEEK_END) base = (int64_t) r->size;

            const int64_t target = base + delta;
            if (target < 0 || (uint64_t) target > (uint64_t) r->size)
                return -1;

            r->pos = (size_t) target;
            return 0;
        }

        int wvPushBack (void* id, int c)
        {
            auto* r = static_cast<WvMemoryReader*> (id);
            if (r->pos == 0)
                return EOF;
            r->data[--r->pos] = (unsigned char) c;
            return c;
        }

        int64_t wvGetLength (void* id)
        {
            return (int64_t) static_cast<WvMemoryReader*> (id)->size;
        }

        int wvCanSeek (void*)
        {
            return 1;
        }
    }

    SampleLoader::SampleLoader()
    {
        // Explicit list: deterministic regardless of JUCE_USE_* flags.
        formats.registerFormat (new juce::WavAudioFormat(),  true);
        formats.registerFormat (new juce::AiffAudioFormat(), true);
        formats.registerFormat (new juce::FlacAudioFormat(), true);
        formats.registerFormat (new juce::OggVorbisAudioFormat(), true);
        formats.registerFormat (new juce::MP3AudioFormat(),  true);
    }

    bool SampleLoader::isSupportedExtension (const juce::String& path)
    {
        const auto ext = juce::File (path).getFileExtension().toLowerCase();
        return ext == ".wav" || ext == ".wave"
            || ext == ".aif" || ext == ".aiff"
            || ext == ".flac"
            || ext == ".mp3"
            || ext == ".ogg"
            || ext == ".wv";
    }

    SampleAsset::Ptr SampleLoader::loadFromFile (const juce::File& file, juce::String& error) const
    {
        if (! file.existsAsFile())
        {
            error = "El archivo no existe";
            return nullptr;
        }

        juce::FileInputStream in (file);
        if (! in.openedOk())
        {
            error = "No se pudo abrir el archivo";
            return nullptr;
        }

        juce::MemoryBlock bytes;
        in.readIntoMemoryBlock (bytes);

        if (bytes.getSize() == 0)
        {
            error = utf8 ("El archivo est\u00E1 vac\u00EDo");
            return nullptr;
        }

        return loadFromBytes (bytes, file.getFileName(), error);
    }

    SampleAsset::Ptr SampleLoader::loadFromBytes (const juce::MemoryBlock& bytes,
                                                  const juce::String& fileName,
                                                  juce::String& error) const
    {
        SampleAsset::Ptr asset = new SampleAsset();
        asset->fileName = fileName;
        asset->originalFile = bytes;
        return decode (asset, error);
    }

    SampleAsset::Ptr SampleLoader::decode (SampleAsset::Ptr asset, juce::String& error) const
    {
        // WavPack files (used by FL Studio's own packs, ".wv") are recognised by their "wvpk" magic,
        // so both freshly added files and audio embedded in saved projects go through the same path.
        if (asset->originalFile.getSize() >= 4
            && std::memcmp (asset->originalFile.getData(), "wvpk", 4) == 0)
            return decodeWavPack (asset, error);

        auto stream = std::make_unique<juce::MemoryInputStream> (asset->originalFile, false);
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (std::move (stream)));

        if (reader == nullptr)
        {
            error = utf8 ("Formato no soportado o archivo da\u00F1ado");
            return nullptr;
        }

        const auto length64 = reader->lengthInSamples;
        if (length64 <= 0 || reader->numChannels == 0)
        {
            error = "El archivo no contiene audio";
            return nullptr;
        }

        const int maxSamples = std::numeric_limits<int>::max() / 8;
        const int numSamples = (int) juce::jmin<int64_t> (length64, (int64_t) maxSamples);

        asset->uid = nextAssetUid();
        asset->sourceSampleRate = reader->sampleRate > 0.0 ? reader->sampleRate : 44100.0;
        asset->sourceChannels = (int) reader->numChannels;
        asset->audio.setSize (2, numSamples, false, false, true);
        asset->audio.clear();

        if (reader->numChannels == 1)
        {
            juce::AudioBuffer<float> mono (1, numSamples);
            reader->read (&mono, 0, numSamples, 0, true, false);
            asset->audio.copyFrom (0, 0, mono, 0, 0, numSamples);
            asset->audio.copyFrom (1, 0, mono, 0, 0, numSamples);
        }
        else
        {
            reader->read (&asset->audio, 0, numSamples, 0, true, true);
        }

        return asset;
    }

    SampleAsset::Ptr SampleLoader::decodeWavPack (SampleAsset::Ptr asset, juce::String& error) const
    {
        WvMemoryReader reader;
        reader.data = static_cast<unsigned char*> (asset->originalFile.getData());
        reader.size = asset->originalFile.getSize();
        reader.pos = 0;

        WavpackStreamReader64 callbacks {};
        callbacks.read_bytes = wvRead;
        callbacks.write_bytes = nullptr;
        callbacks.get_pos = wvGetPos;
        callbacks.set_pos_abs = wvSetPosAbs;
        callbacks.set_pos_rel = wvSetPosRel;
        callbacks.push_back_byte = wvPushBack;
        callbacks.get_length = wvGetLength;
        callbacks.can_seek = wvCanSeek;
        callbacks.truncate_here = nullptr;
        callbacks.close = nullptr;

        char wvError[128] = {};
        const int openFlags = OPEN_NORMALIZE | OPEN_ALT_TYPES | OPEN_DSD_AS_PCM;

        WavpackContext* wpc = WavpackOpenFileInputEx64 (&callbacks, &reader, nullptr, wvError, openFlags, 0);
        if (wpc == nullptr)
        {
            error = juce::String ("WavPack: ") + (wvError[0] != 0 ? wvError : "no se pudo abrir el archivo");
            return nullptr;
        }

        const int numChannels = WavpackGetNumChannels (wpc);
        const uint32_t rate = WavpackGetSampleRate (wpc);
        const int bits = juce::jmax (1, WavpackGetBitsPerSample (wpc));
        const bool isFloat = (WavpackGetMode (wpc) & MODE_FLOAT) != 0;
        const int64_t total64 = WavpackGetNumSamples64 (wpc);

        if (total64 <= 0 || numChannels <= 0)
        {
            WavpackCloseFile (wpc);
            error = "WavPack: el archivo no contiene audio";
            return nullptr;
        }

        const int maxSamples = std::numeric_limits<int>::max() / 8;
        const int numSamples = (int) juce::jmin<int64_t> (total64, (int64_t) maxSamples);

        asset->uid = nextAssetUid();
        asset->sourceSampleRate = rate > 0 ? (double) rate : 44100.0;
        asset->sourceChannels = numChannels;
        asset->audio.setSize (2, numSamples, false, false, true);
        asset->audio.clear();

        // Integer modes return samples in their native bit depth (low bits of the int32);
        // float mode returns IEEE-754 bit patterns normalised to +/- 1.0 (OPEN_NORMALIZE).
        const double intScale = 1.0 / std::ldexp (1.0, bits - 1);

        constexpr int kBlock = 4096;
        std::vector<int32_t> buffer ((size_t) kBlock * (size_t) numChannels);
        int done = 0;

        while (done < numSamples)
        {
            const uint32_t want = (uint32_t) juce::jmin (kBlock, numSamples - done);
            const uint32_t got = WavpackUnpackSamples (wpc, buffer.data(), want);

            if (got == 0)
                break;

            float* dstL = asset->audio.getWritePointer (0) + done;
            float* dstR = asset->audio.getWritePointer (1) + done;

            for (uint32_t i = 0; i < got; ++i)
            {
                const int32_t* frame = buffer.data() + (size_t) i * (size_t) numChannels;
                float l, r;

                if (isFloat)
                {
                    float f0 = 0.0f, f1 = 0.0f;
                    std::memcpy (&f0, &frame[0], sizeof (float));
                    if (numChannels >= 2)
                        std::memcpy (&f1, &frame[1], sizeof (float));
                    else
                        f1 = f0;
                    l = std::isfinite (f0) ? f0 : 0.0f;
                    r = std::isfinite (f1) ? f1 : 0.0f;
                }
                else
                {
                    const double s0 = (double) frame[0] * intScale;
                    const double s1 = numChannels >= 2 ? (double) frame[1] * intScale : s0;
                    l = (float) s0;
                    r = (float) s1;
                }

                dstL[i] = l;
                dstR[i] = r;
            }

            done += (int) got;
        }

        WavpackCloseFile (wpc);

        if (done <= 0)
        {
            error = "WavPack: no se pudo decodificar el audio";
            return nullptr;
        }

        if (done < numSamples)
            asset->audio.setSize (2, done, true, false, false);

        return asset;
    }
}
