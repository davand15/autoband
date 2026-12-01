#include "PluginEditor.h"

namespace {
const juce::Colour kBg     { 0xff15171c };
const juce::Colour kPanel  { 0xff1f232b };
const juce::Colour kAccent { 0xffffb347 };
const juce::Colour kBlue   { 0xff5aa9ff };
const juce::Colour kGreen  { 0xff6fd08c };
const juce::Colour kRed    { 0xffff6b6b };

juce::String chordName (int enc)
{
    if (enc < 0) return "-";
    return juce::String (band::noteName (enc / 16)) + band::qualityName (enc % 16);
}

juce::Font font (float h, bool bold = false)
{
    return juce::Font (juce::FontOptions (h, bold ? juce::Font::bold : juce::Font::plain));
}

juce::String utf8 (const char* s) { return juce::String::fromUTF8 (s); }
} // namespace

AutoBandEditor::AutoBandEditor (AutoBandProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    auto& apvts = proc.apvts;

    playButton.setClickingTogglesState (true);
    playButton.setColour (juce::TextButton::buttonOnColourId, kGreen.darker (0.3f));
    addAndMakeVisible (playButton);
    playA = std::make_unique<BA> (apvts, "play", playButton);

    setupBox (styleBox, styleLabel, "Stile", "style", styleA);
    setupBox (keyBox, keyLabel, utf8 ("Tonalit\xc3\xa0 di partenza"), "key", keyA);
    setupBox (modeBox, modeLabel, "Chi comanda", "mode", modeA);
    setupBox (soundBox, soundLabel, "Suoni", "sampled", soundA);
    setupBox (bassBox, bassLabel, "Basso", "bassType", bassA);

    setupKnob (bpm, bpmL, "Tempo");
    setupKnob (intensity, intensityL, utf8 ("Intensit\xc3\xa0"));
    setupKnob (surprise, surpriseL, "Sorpresa");
    setupKnob (follow, followL, "Quanto ti segue");
    setupKnob (inputGain, inputGainL, "Ingresso (dB)");
    setupKnob (humanize, humanizeL, "Umanizzazione");
    bpmA       = std::make_unique<SA> (apvts, "bpm", bpm);
    intensityA = std::make_unique<SA> (apvts, "intensity", intensity);
    surpriseA  = std::make_unique<SA> (apvts, "surprise", surprise);
    followA    = std::make_unique<SA> (apvts, "follow", follow);
    inputGainA = std::make_unique<SA> (apvts, "inputGain", inputGain);
    humanizeA  = std::make_unique<SA> (apvts, "humanize", humanize);

    addAndMakeVisible (internalToggle);
    internalA = std::make_unique<BA> (apvts, "internal", internalToggle);
    addAndMakeVisible (monitorToggle);
    monitorA = std::make_unique<BA> (apvts, "monitor", monitorToggle);
    addChildComponent (syncToggle);
    syncToggle.setVisible (! proc.isStandalone());
    syncA = std::make_unique<BA> (apvts, "hostSync", syncToggle);

    addAndMakeVisible (downloadButton);
    downloadButton.onClick = [this] { proc.sounds.download(); };
    addAndMakeVisible (folderButton);
    folderButton.onClick = [this] { chooseFolder(); };

    setSize (1000, 680);
    startTimerHz (30);
}

AutoBandEditor::~AutoBandEditor() { stopTimer(); }

void AutoBandEditor::setupBox (juce::ComboBox& box, juce::Label& label, const juce::String& text,
                               const juce::String& paramId, std::unique_ptr<CA>& att)
{
    if (auto* c = dynamic_cast<juce::AudioParameterChoice*> (proc.apvts.getParameter (paramId)))
        box.addItemList (c->choices, 1);
    addAndMakeVisible (box);
    label.setText (text, juce::dontSendNotification);
    label.setFont (font (13.0f));
    label.setColour (juce::Label::textColourId, juce::Colours::grey);
    label.attachToComponent (&box, false);
    att = std::make_unique<CA> (proc.apvts, paramId, box);
}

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

void AutoBandEditor::chooseFolder()
{
    chooser = std::make_unique<juce::FileChooser> ("Cartella dei suoni di AutoBand", proc.sounds.getFolder());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this] (const juce::FileChooser& fc)
                          {
                              const auto f = fc.getResult();
                              if (f.isDirectory()) proc.sounds.setFolder (f);
                          });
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
    keyText = utf8 ("Tonalit\xc3\xa0: ") + band::noteName (ui.key.load());
    barText = "Battuta " + juce::String (ui.bar.load() + 1) + " / " + juce::String (ui.sectionLength.load());

    const juce::String arg = band::noteName (ui.announceArg.load());
    switch (ui.announce.load())
    {
        case band::BandEngine::BreakNext:
            announceText = "BREAK alla prossima battuta: la band si ferma sull'1, riempi tu!"; break;
        case band::BandEngine::KeyChangeNext:
            announceText = utf8 ("Cambio di tonalit\xc3\xa0 in arrivo -> ") + arg; break;
        case band::BandEngine::BreakAndKeyChange:
            announceText = utf8 ("BREAK e poi nuova tonalit\xc3\xa0 -> ") + arg; break;
        case band::BandEngine::FollowingChords:
            announceText = "Ti seguo: suono i tuoi accordi"; break;
        case band::BandEngine::BackToLead:
            announceText = utf8 ("Non sento pi\xc3\xb9 accordi: riprendo io il giro"); break;
        case band::BandEngine::FollowingYou:
            announceText = utf8 ("Ti seguo: nuova tonalit\xc3\xa0 ") + arg; break;
        default: announceText = {}; break;
    }
    if (! isPlaying) announceText = {};

    const int heard = ui.heard.load();
    heardText = heard >= 0 ? "Sento: " + chordName (heard) : juce::String();

    // livelli (sempre attivi, anche a band ferma)
    outDb = ui.outputPeakDb.load();
    inDb = ui.inputLevelDb.load() + 3.0f;        // RMS -> circa picco
    outHold = std::max (outDb, outHold - 0.7f);
    inHold = std::max (inDb, inHold - 0.7f);

    const bool listening = modeBox.getSelectedItemIndex() == 1;
    silentTicks = inDb < -70.0f ? silentTicks + 1 : 0;
    inputWarning = (listening && silentTicks > 60)
        ? utf8 ("Non sento lo strumento: controlla l'ingresso (in Options \xe2\x86\x92 Audio/MIDI Settings togli \"Mute audio input\")")
        : juce::String();

    soundStatus = proc.sounds.getStatus();
    soundProgress = proc.sounds.getProgress();
    const bool busy = proc.sounds.isBusy();
    downloadButton.setEnabled (! busy);
    folderButton.setEnabled (! busy);
    downloadButton.setButtonText (proc.sounds.isLoaded() ? "Riscarica i suoni" : "Scarica i suoni");

    const bool hostDriven = ! proc.isStandalone() && syncToggle.getToggleState();
    playButton.setEnabled (! hostDriven);
    playButton.setButtonText (hostDriven ? "Play dalla DAW" : (playButton.getToggleState() ? "Stop" : "Play"));

    repaint (displayArea);
    repaint (soundStatusArea);
}

void AutoBandEditor::paint (juce::Graphics& g)
{
    g.fillAll (kBg);

    g.setColour (kPanel);
    g.fillRoundedRectangle (displayArea.toFloat(), 14.0f);

    auto area = displayArea.reduced (24, 14);
    auto top = area.removeFromTop (24);
    g.setColour (juce::Colours::grey);
    g.setFont (font (16.0f));
    g.drawText (keyText, top, juce::Justification::centredLeft);
    g.drawText (barText, top, juce::Justification::centredRight);

    auto chordArea = area.removeFromTop (110);
    g.setColour (juce::Colours::white);
    g.setFont (font (96.0f, true));
    g.drawFittedText (chordText, chordArea, juce::Justification::centred, 1);

    g.setColour (kBlue);
    g.setFont (font (28.0f));
    g.drawText (nextText, area.removeFromTop (34), juce::Justification::centred);

    auto dots = area.removeFromTop (30);
    const int d = 18, gap = 22;
    int x = dots.getCentreX() - (4 * d + 3 * gap) / 2;
    for (int i = 0; i < 4; ++i)
    {
        const bool on = isPlaying && i == beat;
        g.setColour (on ? (i == 0 ? kAccent : juce::Colours::white) : juce::Colours::grey.withAlpha (0.35f));
        g.fillEllipse ((float) x, (float) dots.getCentreY() - d / 2.0f, (float) d, (float) d);
        x += d + gap;
    }

    g.setColour (kAccent);
    g.setFont (font (19.0f, true));
    g.drawText (announceText, area.removeFromTop (28), juce::Justification::centred);

    // misuratori grandi in dB, sempre attivi
    auto m = area.removeFromBottom (78);
    auto drawMeter = [&g] (juce::Rectangle<int> r, const juce::String& label, float db, float hold, float activity, juce::Colour c)
    {
        auto lab = r.removeFromLeft (64);
        g.setColour (juce::Colours::white.withAlpha (0.8f));
        g.setFont (font (15.0f, true));
        g.drawText (label, lab, juce::Justification::centredLeft);
        auto val = r.removeFromRight (70);
        g.setFont (font (14.0f));
        g.drawText (db < -89.0f ? juce::String ("-inf") : juce::String (db, 1) + " dB", val, juce::Justification::centredRight);

        auto bar = r.reduced (6, 4).toFloat();
        g.setColour (juce::Colours::black.withAlpha (0.45f));
        g.fillRoundedRectangle (bar, 4.0f);
        auto pos = [&bar] (float v) { return bar.getX() + bar.getWidth() * juce::jlimit (0.0f, 1.0f, (v + 60.0f) / 60.0f); };
        const float xv = pos (db);
        juce::ColourGradient grad (c, bar.getX(), 0, kRed, bar.getRight(), 0, false);
        grad.addColour (0.8, kAccent);
        g.setGradientFill (grad);
        g.fillRoundedRectangle (bar.withRight (std::max (bar.getX(), xv)), 4.0f);
        g.setColour (juce::Colours::white);
        g.fillRect (juce::Rectangle<float> (pos (hold) - 1.0f, bar.getY(), 2.0f, bar.getHeight()));
        g.setColour (juce::Colours::white.withAlpha (0.25f));
        for (int t : { -48, -36, -24, -12, -6 })
            g.fillRect (juce::Rectangle<float> (pos ((float) t), bar.getBottom() - 4.0f, 1.0f, 4.0f));
        // piccola barra di attività (intensità che la band percepisce / usa)
        g.setColour (c.withAlpha (0.6f));
        g.fillRect (juce::Rectangle<float> (bar.getX(), bar.getBottom() + 1.0f, bar.getWidth() * juce::jlimit (0.0f, 1.0f, activity), 2.0f));
    };
    auto heardArea = m.removeFromRight (170);
    drawMeter (m.removeFromTop (36), "Band", outDb, outHold, bandIntensity, kBlue);
    m.removeFromTop (4);
    drawMeter (m.removeFromTop (36), "Tu", inDb, inHold, inputIntensity, kGreen);
    g.setColour (kGreen);
    g.setFont (font (18.0f, true));
    g.drawText (heardText, heardArea, juce::Justification::centredRight);

    if (inputWarning.isNotEmpty())
    {
        g.setColour (kRed);
        g.setFont (font (14.0f, true));
        g.drawFittedText (inputWarning, area.removeFromBottom (22), juce::Justification::centred, 1);
    }

    // stato dei suoni
    auto ss = soundStatusArea;
    g.setColour (juce::Colours::lightgrey);
    g.setFont (font (14.0f));
    g.drawFittedText (soundStatus, ss.removeFromTop (18), juce::Justification::centredLeft, 1);
    if (soundProgress >= 0.0f)
    {
        auto pb = ss.removeFromTop (8).toFloat().reduced (0, 1);
        g.setColour (juce::Colours::black.withAlpha (0.5f));
        g.fillRoundedRectangle (pb, 3.0f);
        g.setColour (kAccent);
        g.fillRoundedRectangle (pb.withWidth (pb.getWidth() * juce::jlimit (0.0f, 1.0f, soundProgress)), 3.0f);
    }
}

void AutoBandEditor::resized()
{
    auto r = getLocalBounds().reduced (16);
    displayArea = r.removeFromTop (350);
    r.removeFromTop (32);

    auto row = r.removeFromTop (30);
    playButton.setBounds (row.removeFromLeft (140));
    row.removeFromLeft (16);
    styleBox.setBounds (row.removeFromLeft (160));
    row.removeFromLeft (12);
    keyBox.setBounds (row.removeFromLeft (110));
    row.removeFromLeft (12);
    modeBox.setBounds (row.removeFromLeft (170));
    row.removeFromLeft (16);
    auto toggles = row.removeFromLeft (150);
    internalToggle.setBounds (toggles.removeFromTop (15));
    monitorToggle.setBounds (toggles.withHeight (15));
    row.removeFromLeft (8);
    syncToggle.setBounds (row.removeFromLeft (130).removeFromTop (15));

    r.removeFromTop (32);
    auto row2 = r.removeFromTop (30);
    soundBox.setBounds (row2.removeFromLeft (140));
    row2.removeFromLeft (12);
    bassBox.setBounds (row2.removeFromLeft (150));
    row2.removeFromLeft (16);
    downloadButton.setBounds (row2.removeFromLeft (150));
    row2.removeFromLeft (8);
    folderButton.setBounds (row2.removeFromLeft (100));
    row2.removeFromLeft (16);
    soundStatusArea = row2;

    r.removeFromTop (30);
    auto knobs = r;
    const int w = knobs.getWidth() / 6;
    for (auto* s : { &bpm, &intensity, &surprise, &follow, &inputGain, &humanize })
        s->setBounds (knobs.removeFromLeft (w).reduced (10, 0));
}
