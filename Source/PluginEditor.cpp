#include "PluginEditor.h"

namespace {
const juce::Colour kBg     { 0xff15171c };
const juce::Colour kPanel  { 0xff1f232b };
const juce::Colour kAccent { 0xffffb347 };
const juce::Colour kBlue   { 0xff5aa9ff };
const juce::Colour kGreen  { 0xff6fd08c };

juce::String chordName (int enc)
{
    if (enc < 0) return "-";
    return juce::String (band::noteName (enc / 16)) + band::qualityName (enc % 16);
}

juce::Font font (float h, bool bold = false)
{
    return juce::Font (juce::FontOptions (h, bold ? juce::Font::bold : juce::Font::plain));
}
} // namespace

AutoBandEditor::AutoBandEditor (AutoBandProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    auto& apvts = proc.apvts;

    playButton.setClickingTogglesState (true);
    playButton.setColour (juce::TextButton::buttonOnColourId, kGreen.darker (0.3f));
    addAndMakeVisible (playButton);
    playA = std::make_unique<BA> (apvts, "play", playButton);

    auto setupBox = [this, &apvts] (juce::ComboBox& box, juce::Label& label, const juce::String& text,
                                    const juce::String& paramId, std::unique_ptr<CA>& att)
    {
        if (auto* c = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (paramId)))
            box.addItemList (c->choices, 1);
        addAndMakeVisible (box);
        label.setText (text, juce::dontSendNotification);
        label.setFont (font (13.0f));
        label.setColour (juce::Label::textColourId, juce::Colours::grey);
        label.attachToComponent (&box, false);
        att = std::make_unique<CA> (apvts, paramId, box);
    };
    setupBox (styleBox, styleLabel, "Stile", "style", styleA);
    setupBox (keyBox, keyLabel, juce::String::fromUTF8 ("Tonalit\xc3\xa0 di partenza"), "key", keyA);
    setupBox (modeBox, modeLabel, "Chi comanda", "mode", modeA);

    setupKnob (bpm, bpmL, "Tempo");
    setupKnob (intensity, intensityL, juce::String::fromUTF8 ("Intensit\xc3\xa0"));
    setupKnob (surprise, surpriseL, "Sorpresa");
    setupKnob (follow, followL, "Quanto ti segue");
    setupKnob (inputGain, inputGainL, "Ingresso (dB)");
    bpmA       = std::make_unique<SA> (apvts, "bpm", bpm);
    intensityA = std::make_unique<SA> (apvts, "intensity", intensity);
    surpriseA  = std::make_unique<SA> (apvts, "surprise", surprise);
    followA    = std::make_unique<SA> (apvts, "follow", follow);
    inputGainA = std::make_unique<SA> (apvts, "inputGain", inputGain);

    addAndMakeVisible (internalToggle);
    internalA = std::make_unique<BA> (apvts, "internal", internalToggle);
    addAndMakeVisible (monitorToggle);
    monitorA = std::make_unique<BA> (apvts, "monitor", monitorToggle);
    addChildComponent (syncToggle);
    syncToggle.setVisible (! proc.isStandalone());
    syncA = std::make_unique<BA> (apvts, "hostSync", syncToggle);

    setSize (980, 580);
    startTimerHz (30);
}

AutoBandEditor::~AutoBandEditor() { stopTimer(); }

void AutoBandEditor::setupKnob (juce::Slider& s, juce::Label& l, const juce::String& name)
{
    s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 20);
    s.setColour (juce::Slider::rotarySliderFillColourId, kBlue);
    addAndMakeVisible (s);
    l.setText (name, juce::dontSendNotification);
    l.setJustificationType (juce::Justification::centred);
    l.setFont (font (13.0f));
    l.attachToComponent (&s, false);
}

void AutoBandEditor::timerCallback()
{
    auto& ui = proc.engine.ui;
    isPlaying = ui.playing.load();
    beat = ui.beat.load();
    bandIntensity = ui.intensity.load();
    inputIntensity = ui.inputIntensity.load();

    chordText = isPlaying ? chordName (ui.chord.load()) : "-";
    const int nc = ui.nextChord.load();
    nextText = ! isPlaying ? juce::String() : (nc < 0 ? "Poi: ?" : "Poi: " + chordName (nc));
    keyText = juce::String::fromUTF8 ("Tonalit\xc3\xa0: ") + band::noteName (ui.key.load());
    barText = "Battuta " + juce::String (ui.bar.load() + 1) + " / " + juce::String (ui.sectionLength.load());

    const juce::String arg = band::noteName (ui.announceArg.load());
    switch (ui.announce.load())
    {
        case band::BandEngine::BreakNext:
            announceText = "BREAK alla prossima battuta: la band si ferma sull'1, riempi tu!"; break;
        case band::BandEngine::KeyChangeNext:
            announceText = juce::String::fromUTF8 ("Cambio di tonalit\xc3\xa0 in arrivo -> ") + arg; break;
        case band::BandEngine::BreakAndKeyChange:
            announceText = juce::String::fromUTF8 ("BREAK e poi nuova tonalit\xc3\xa0 -> ") + arg; break;
        case band::BandEngine::FollowingChords:
            announceText = "Ti seguo: suono i tuoi accordi"; break;
        case band::BandEngine::BackToLead:
            announceText = juce::String::fromUTF8 ("Non sento pi\xc3\xb9 accordi: riprendo io il giro"); break;
        case band::BandEngine::FollowingYou:
            announceText = juce::String::fromUTF8 ("Ti seguo: nuova tonalit\xc3\xa0 ") + arg; break;
        default: announceText = {}; break;
    }
    if (! isPlaying) announceText = {};

    const int heard = ui.heard.load();
    heardText = heard >= 0 ? "Sento: " + chordName (heard) : juce::String();

    const bool hostDriven = ! proc.isStandalone() && syncToggle.getToggleState();
    playButton.setEnabled (! hostDriven);
    playButton.setButtonText (hostDriven ? "Play dalla DAW" : (playButton.getToggleState() ? "Stop" : "Play"));

    repaint (displayArea);
}

void AutoBandEditor::paint (juce::Graphics& g)
{
    g.fillAll (kBg);

    auto r = displayArea.toFloat();
    g.setColour (kPanel);
    g.fillRoundedRectangle (r, 14.0f);

    auto area = displayArea.reduced (24, 16);
    auto top = area.removeFromTop (24);
    g.setColour (juce::Colours::grey);
    g.setFont (font (16.0f));
    g.drawText (keyText, top, juce::Justification::centredLeft);
    g.drawText (barText, top, juce::Justification::centredRight);

    // accordo attuale, gigante
    auto chordArea = area.removeFromTop (120);
    g.setColour (juce::Colours::white);
    g.setFont (font (100.0f, true));
    g.drawFittedText (chordText, chordArea, juce::Justification::centred, 1);

    // prossimo accordo
    g.setColour (kBlue);
    g.setFont (font (30.0f));
    g.drawText (nextText, area.removeFromTop (38), juce::Justification::centred);

    // movimenti della battuta
    auto dots = area.removeFromTop (34);
    const int d = 18, gap = 22;
    int x = dots.getCentreX() - (4 * d + 3 * gap) / 2;
    for (int i = 0; i < 4; ++i)
    {
        const bool on = isPlaying && i == beat;
        g.setColour (on ? (i == 0 ? kAccent : juce::Colours::white) : juce::Colours::grey.withAlpha (0.35f));
        g.fillEllipse ((float) x, (float) dots.getCentreY() - d / 2.0f, (float) d, (float) d);
        x += d + gap;
    }

    // annunci della band
    g.setColour (kAccent);
    g.setFont (font (19.0f, true));
    g.drawText (announceText, area.removeFromTop (30), juce::Justification::centred);

    // misuratori: intensità della band e quanto stai suonando tu
    auto meters = area.removeFromBottom (36);
    auto drawMeter = [&g] (juce::Rectangle<int> m, const juce::String& label, float v, juce::Colour c)
    {
        g.setColour (juce::Colours::grey);
        g.setFont (font (13.0f));
        g.drawText (label, m.removeFromLeft (70), juce::Justification::centredLeft);
        auto bar = m.reduced (0, 6).toFloat();
        g.setColour (juce::Colours::black.withAlpha (0.4f));
        g.fillRoundedRectangle (bar, 4.0f);
        g.setColour (c);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, v)), 4.0f);
    };
    auto heardArea = meters.removeFromRight (150);
    auto left = meters.removeFromLeft (meters.getWidth() / 2).reduced (8, 0);
    drawMeter (left, "Band", bandIntensity, kBlue);
    drawMeter (meters.reduced (8, 0), "Tu", inputIntensity, kGreen);
    g.setColour (kGreen);
    g.setFont (font (16.0f, true));
    g.drawText (heardText, heardArea, juce::Justification::centredRight);
}

void AutoBandEditor::resized()
{
    auto r = getLocalBounds().reduced (16);
    displayArea = r.removeFromTop (330);
    r.removeFromTop (34);

    auto row = r.removeFromTop (32);
    playButton.setBounds (row.removeFromLeft (150));
    row.removeFromLeft (16);
    styleBox.setBounds (row.removeFromLeft (170));
    row.removeFromLeft (12);
    keyBox.setBounds (row.removeFromLeft (110));
    row.removeFromLeft (12);
    modeBox.setBounds (row.removeFromLeft (170));
    row.removeFromLeft (12);
    auto toggles = row.removeFromLeft (150);
    internalToggle.setBounds (toggles.removeFromTop (16));
    monitorToggle.setBounds (toggles.withHeight (16));
    row.removeFromLeft (8);
    syncToggle.setBounds (row.removeFromLeft (130).removeFromTop (16));

    r.removeFromTop (30);
    auto knobs = r;
    const int w = knobs.getWidth() / 5;
    for (auto* s : { &bpm, &intensity, &surprise, &follow, &inputGain })
        s->setBounds (knobs.removeFromLeft (w).reduced (12, 0));
}
