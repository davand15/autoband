#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <vector>
#include "BandEngine.h"
#include "SoundLibrary.h"

class AutoBandProcessor : public juce::AudioProcessor
{
public:
    AutoBandProcessor();
    ~AutoBandProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 2.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    bool isStandalone() const { return wrapperType == wrapperType_Standalone; }

    juce::AudioProcessorValueTreeState apvts;
    band::BandEngine engine;
    SoundLibrary sounds { engine };

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    std::atomic<float>* pPlay = nullptr;
    std::atomic<float>* pBpm = nullptr;
    std::atomic<float>* pStyle = nullptr;
    std::atomic<float>* pKey = nullptr;
    std::atomic<float>* pMode = nullptr;
    std::atomic<float>* pIntensity = nullptr;
    std::atomic<float>* pSurprise = nullptr;
    std::atomic<float>* pFollow = nullptr;
    std::atomic<float>* pInputGain = nullptr;
    std::atomic<float>* pInternal = nullptr;
    std::atomic<float>* pHostSync = nullptr;
    std::atomic<float>* pMonitor = nullptr;
    std::atomic<float>* pSampled = nullptr;
    std::atomic<float>* pBassType = nullptr;
    std::atomic<float>* pHumanize = nullptr;

    std::vector<float> inMono;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoBandProcessor)
};
