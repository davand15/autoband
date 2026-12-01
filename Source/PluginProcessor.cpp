#include "PluginProcessor.h"
#include "PluginEditor.h"

AutoBandProcessor::AutoBandProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
    pPlay      = apvts.getRawParameterValue ("play");
    pBpm       = apvts.getRawParameterValue ("bpm");
    pStyle     = apvts.getRawParameterValue ("style");
    pKey       = apvts.getRawParameterValue ("key");
    pMode      = apvts.getRawParameterValue ("mode");
    pIntensity = apvts.getRawParameterValue ("intensity");
    pSurprise  = apvts.getRawParameterValue ("surprise");
    pFollow    = apvts.getRawParameterValue ("follow");
    pInputGain = apvts.getRawParameterValue ("inputGain");
    pInternal  = apvts.getRawParameterValue ("internal");
    pHostSync  = apvts.getRawParameterValue ("hostSync");
    pMonitor   = apvts.getRawParameterValue ("monitor");
    pSampled   = apvts.getRawParameterValue ("sampled");
    pBassType  = apvts.getRawParameterValue ("bassType");
    pHumanize  = apvts.getRawParameterValue ("humanize");

    sounds.reload();   // carica il pacchetto suoni dalla cartella predefinita, se c'è
}

juce::AudioProcessorValueTreeState::ParameterLayout AutoBandProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;

    StringArray keys;
    for (int i = 0; i < 12; ++i) keys.add (band::noteName (i));

    l.add (std::make_unique<AudioParameterBool>   (ParameterID { "play", 1 }, "Play", false));
    l.add (std::make_unique<AudioParameterFloat>  (ParameterID { "bpm", 1 }, "Tempo (BPM)",
                                                   NormalisableRange<float> (40.0f, 280.0f, 1.0f), 120.0f));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "style", 1 }, "Stile",
                                                   StringArray { "Jazz swing", "Blues shuffle", "Funk" }, 0));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "key", 1 }, String::fromUTF8 ("Tonalit\xc3\xa0"), keys, 0));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "mode", 1 }, "Modo",
                                                   StringArray { "La band guida", "La band ti segue" }, 0));
    l.add (std::make_unique<AudioParameterFloat>  (ParameterID { "intensity", 1 }, String::fromUTF8 ("Intensit\xc3\xa0"),
                                                   NormalisableRange<float> (0.0f, 1.0f), 0.5f));
    l.add (std::make_unique<AudioParameterFloat>  (ParameterID { "surprise", 1 }, "Sorpresa",
                                                   NormalisableRange<float> (0.0f, 1.0f), 0.5f));
    l.add (std::make_unique<AudioParameterFloat>  (ParameterID { "follow", 1 }, "Quanto ti segue",
                                                   NormalisableRange<float> (0.0f, 1.0f), 0.7f));
    l.add (std::make_unique<AudioParameterFloat>  (ParameterID { "inputGain", 1 }, "Guadagno ingresso (dB)",
                                                   NormalisableRange<float> (-12.0f, 36.0f, 0.5f), 0.0f));
    l.add (std::make_unique<AudioParameterBool>   (ParameterID { "internal", 1 }, "Suono interno", true));
    l.add (std::make_unique<AudioParameterBool>   (ParameterID { "hostSync", 1 }, "Segui la DAW", true));
    l.add (std::make_unique<AudioParameterBool>   (ParameterID { "monitor", 1 }, "Senti l'ingresso", false));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "sampled", 1 }, "Suoni",
                                                   StringArray { "Sintetici", "Campionati" }, 1));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "bassType", 1 }, "Basso",
                                                   StringArray { "Automatico", "Elettrico", "Contrabbasso" }, 0));
    l.add (std::make_unique<AudioParameterFloat>  (ParameterID { "humanize", 1 }, "Umanizzazione",
                                                   NormalisableRange<float> (0.0f, 1.0f), 0.5f));
    return l;
}

void AutoBandProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engine.prepare (sampleRate, (uint32_t) juce::Random::getSystemRandom().nextInt());
    inMono.assign ((size_t) juce::jmax (1, samplesPerBlock), 0.0f);
}

bool AutoBandProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    const auto in = layouts.getMainInputChannelSet();
    return in.isDisabled() || in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
}

void AutoBandProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    if (n <= 0 || buffer.getNumChannels() == 0) return;

    // 1) ingresso: mix mono di quello che suoni tu
    const int numIn = juce::jmin (getTotalNumInputChannels(), buffer.getNumChannels());
    if ((int) inMono.size() < n) inMono.resize ((size_t) n);
    if (numIn > 0)
    {
        std::fill (inMono.begin(), inMono.begin() + n, 0.0f);
        const float g = 1.0f / (float) numIn;
        for (int ch = 0; ch < numIn; ++ch)
        {
            const float* d = buffer.getReadPointer (ch);
            for (int i = 0; i < n; ++i) inMono[(size_t) i] += d[i] * g;
        }
    }

    // 2) parametri
    band::BandEngine::Params p;
    p.bpm           = pBpm->load();
    p.style         = (int) pStyle->load();
    p.key           = (int) pKey->load();
    p.mode          = (int) pMode->load();
    p.intensity     = pIntensity->load();
    p.surprise      = pSurprise->load();
    p.follow        = pFollow->load();
    p.inputGain     = juce::Decibels::decibelsToGain (pInputGain->load());
    p.internalSound = pInternal->load() > 0.5f;
    p.sampled       = pSampled->load() > 0.5f;
    p.bassType      = (int) pBassType->load();
    p.humanize      = pHumanize->load();

    // 3) trasporto: nella DAW segue il play del progetto, da sola usa il tasto Play
    const bool useHost = ! isStandalone() && pHostSync->load() > 0.5f;
    bool hostPlaying = false;
    double hostPpq = 0.0;
    if (useHost)
    {
        if (auto* ph = getPlayHead())
        {
            if (auto pos = ph->getPosition())
            {
                if (auto bpm = pos->getBpm()) p.bpm = (float) *bpm;
                hostPlaying = pos->getIsPlaying();
                hostPpq = pos->getPpqPosition().orFallback (0.0);
            }
        }
    }
    engine.setParams (p);

    const bool wantPlay = useHost ? hostPlaying : pPlay->load() > 0.5f;
    if (wantPlay && ! engine.isPlaying())      engine.start (useHost ? hostPpq : 0.0);
    else if (! wantPlay && engine.isPlaying()) engine.stop();

    // 4) MIDI in: le note che suoni aiutano la band a capire tonalità e intensità
    for (const auto metadata : midi)
    {
        const auto msg = metadata.getMessage();
        if (msg.isNoteOn()) engine.playerNote (msg.getNoteNumber(), msg.getFloatVelocity());
    }
    midi.clear();

    // 5) audio della band
    buffer.clear();
    float* L = buffer.getWritePointer (0);
    float* R = buffer.getNumChannels() > 1 && getTotalNumOutputChannels() > 1 ? buffer.getWritePointer (1) : nullptr;
    engine.process (L, R, numIn > 0 ? inMono.data() : nullptr, n);

    // facoltativo: la tua chitarra mescolata alla band (utile nella DAW, dove AutoBand sta sulla traccia della chitarra)
    if (numIn > 0 && pMonitor->load() > 0.5f)
        for (int ch = 0; ch < juce::jmin (2, getTotalNumOutputChannels(), buffer.getNumChannels()); ++ch)
            buffer.addFrom (ch, 0, inMono.data(), n);

    // 6) MIDI out: batteria ch10, basso ch2, piano ch3 (per usare i tuoi strumenti virtuali)
    const band::BandEngine::MidiOut* mo = nullptr;
    const int nm = engine.getMidiOut (mo);
    for (int i = 0; i < nm; ++i)
        midi.addEvent (juce::MidiMessage ((int) mo[i].status, (int) mo[i].data1, (int) mo[i].data2),
                       juce::jlimit (0, n - 1, mo[i].sampleOffset));
}

void AutoBandProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("soundFolder", sounds.getFolder().getFullPathName(), nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void AutoBandProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
        {
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
            const juce::String folder = apvts.state.getProperty ("soundFolder").toString();
            if (folder.isNotEmpty() && juce::File (folder) != sounds.getFolder())
                sounds.setFolder (juce::File (folder));
        }

    // all'apertura la band non parte da sola
    if (auto* play = apvts.getParameter ("play"))
        play->setValueNotifyingHost (0.0f);
}

juce::AudioProcessorEditor* AutoBandProcessor::createEditor()
{
    return new AutoBandEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AutoBandProcessor();
}
