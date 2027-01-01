#pragma once

#include "ShotTypes.h"
#include <juce_audio_formats/juce_audio_formats.h>

namespace shotsampler
{
    /** Decodes audio files (WAV / AIFF / FLAC / MP3 / OGG / WavPack .wv) into immutable SampleAssets. */
    class SampleLoader
    {
    public:
        SampleLoader();

        juce::ReferenceCountedObjectPtr<SampleAsset> loadFromFile (const juce::File& file, juce::String& error) const;
        juce::ReferenceCountedObjectPtr<SampleAsset> loadFromBytes (const juce::MemoryBlock& bytes,
                                                                     const juce::String& fileName,
                                                                     juce::String& error) const;

        static bool isSupportedExtension (const juce::String& path);

    private:
        juce::ReferenceCountedObjectPtr<SampleAsset> decode (SampleAsset::Ptr asset, juce::String& error) const;
        juce::ReferenceCountedObjectPtr<SampleAsset> decodeWavPack (SampleAsset::Ptr asset, juce::String& error) const;

        mutable juce::AudioFormatManager formats;
    };
}
