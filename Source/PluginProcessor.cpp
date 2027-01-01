#include "PluginProcessor.h"
#include "PluginEditor.h"

ShotSamplerAudioProcessor::ShotSamplerAudioProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
}

void ShotSamplerAudioProcessor::prepareToPlay (double sampleRate, int /*samplesPerBlock*/)
{
    engine.prepare (sampleRate);
}

void ShotSamplerAudioProcessor::releaseResources()
{
    engine.release();
}

bool ShotSamplerAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (layouts.getMainInputChannelSet() != juce::AudioChannelSet::disabled())
        return false;

    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void ShotSamplerAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    engine.process (buffer, midiMessages);
}

juce::AudioProcessorEditor* ShotSamplerAudioProcessor::createEditor()
{
    return new ShotSamplerEditor (*this);
}

void ShotSamplerAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    destData = engine.saveState();
}

void ShotSamplerAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (data != nullptr && sizeInBytes > 0)
        engine.loadState (data, (size_t) sizeInBytes);
}

// Entry point used by the JUCE plugin wrappers (VST3, standalone, ...).
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ShotSamplerAudioProcessor();
}
