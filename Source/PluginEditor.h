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
    void setupBox (juce::ComboBox& box, juce::Label& label, const juce::String& text,
                   const juce::String& paramId, std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>& att);
    void chooseFolder();

    AutoBandProcessor& proc;

    juce::TextButton playButton { "Play" };
    juce::ComboBox styleBox, keyBox, modeBox, soundBox, bassBox;
    juce::Label styleLabel, keyLabel, modeLabel, soundLabel, bassLabel;
    juce::Slider bpm, intensity, surprise, follow, inputGain, humanize;
    juce::Label bpmL, intensityL, surpriseL, followL, inputGainL, humanizeL;
    juce::ToggleButton internalToggle { "Suono interno" }, syncToggle { "Segui la DAW" };
    juce::ToggleButton monitorToggle { "Senti l'ingresso" };
    juce::TextButton downloadButton { "Scarica i suoni" }, folderButton { "Cartella..." };
    std::unique_ptr<juce::FileChooser> chooser;

    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::unique_ptr<SA> bpmA, intensityA, surpriseA, followA, inputGainA, humanizeA;
    std::unique_ptr<CA> styleA, keyA, modeA, soundA, bassA;
    std::unique_ptr<BA> playA, internalA, syncA, monitorA;

    juce::Rectangle<int> displayArea, metersArea, soundStatusArea;
    juce::String chordText { "-" }, nextText, keyText, barText, announceText, heardText, soundStatus, inputWarning;
    int beat = 0;
    float bandIntensity = 0, inputIntensity = 0, soundProgress = -1.0f;
    float outDb = -100.0f, inDb = -100.0f, outHold = -100.0f, inHold = -100.0f;
    int silentTicks = 0;
    bool isPlaying = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoBandEditor)
};
