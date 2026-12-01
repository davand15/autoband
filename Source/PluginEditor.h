#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

class AutoBandEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit AutoBandEditor (AutoBandProcessor&);
    ~AutoBandEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void setupKnob (juce::Slider& s, juce::Label& l, const juce::String& name);

    AutoBandProcessor& proc;

    juce::TextButton playButton { "Play" };
    juce::ComboBox styleBox, keyBox, modeBox;
    juce::Label styleLabel, keyLabel, modeLabel;
    juce::Slider bpm, intensity, surprise, follow, inputGain;
    juce::Label bpmL, intensityL, surpriseL, followL, inputGainL;
    juce::ToggleButton internalToggle { "Suono interno" }, syncToggle { "Segui la DAW" };
    juce::ToggleButton monitorToggle { "Senti l'ingresso" };

    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::unique_ptr<SA> bpmA, intensityA, surpriseA, followA, inputGainA;
    std::unique_ptr<CA> styleA, keyA, modeA;
    std::unique_ptr<BA> playA, internalA, syncA, monitorA;

    juce::Rectangle<int> displayArea;
    juce::String chordText { "-" }, nextText, keyText, barText, announceText, heardText;
    int beat = 0;
    float bandIntensity = 0, inputIntensity = 0;
    bool isPlaying = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoBandEditor)
};
