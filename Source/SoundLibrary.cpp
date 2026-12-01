#include "SoundLibrary.h"

namespace {

std::shared_ptr<band::SampleData> loadWithJuce (juce::AudioFormatManager& fm, const std::string& path)
{
    juce::File f (juce::String::fromUTF8 (path.c_str()));
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
    if (r == nullptr || r->lengthInSamples <= 0) return nullptr;

    auto s = std::make_shared<band::SampleData>();
    s->channels = (int) juce::jlimit (1u, 2u, r->numChannels);
    s->frames = (int64_t) r->lengthInSamples;
    s->sampleRate = r->sampleRate;
    juce::AudioBuffer<float> buf (s->channels, (int) s->frames);
    r->read (&buf, 0, (int) s->frames, 0, true, s->channels > 1);
    s->data.resize ((size_t) (s->frames * s->channels));
    for (int c = 0; c < s->channels; ++c)
    {
        const float* src = buf.getReadPointer (c);
        for (int64_t i = 0; i < s->frames; ++i) s->data[(size_t) (i * s->channels + c)] = src[i];
    }
    const auto& md = r->metadataValues;
    if (md.containsKey ("Loop0Start") && md.containsKey ("Loop0End"))
    {
        s->loopStart = md["Loop0Start"].getLargeIntValue();
        s->loopEnd = md["Loop0End"].getLargeIntValue();
    }
    return s;
}

} // namespace

SoundLibrary::SoundLibrary (band::BandEngine& e)
    : juce::Thread ("AutoBand sounds"), engine (e), folder (defaultFolder())
{
}

SoundLibrary::~SoundLibrary()
{
    stopThread (10000);
}

juce::File SoundLibrary::defaultFolder()
{
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("AutoBand").getChildFile ("Suoni");
}

void SoundLibrary::setFolder (const juce::File& f)
{
    { const juce::ScopedLock sl (lock); folder = f; }
    reload();
}

juce::File SoundLibrary::getFolder() const
{
    const juce::ScopedLock sl (lock);
    return folder;
}

bool SoundLibrary::folderLooksValid() const
{
    return getFolder().getChildFile ("drums.sfz").existsAsFile();
}

void SoundLibrary::reload()
{
    if (isThreadRunning()) { pendingReload = true; return; }
    wantDownload = false;
    startThread();
}

void SoundLibrary::download()
{
    if (isThreadRunning()) return;
    wantDownload = true;
    startThread();
}

juce::String SoundLibrary::getStatus() const
{
    const juce::ScopedLock sl (lock);
    return status;
}

void SoundLibrary::setStatus (const juce::String& s)
{
    const juce::ScopedLock sl (lock);
    status = s;
}

void SoundLibrary::run()
{
    if (wantDownload.exchange (false))
        if (! doDownload()) { progress = -1.0f; return; }
    do { doLoad(); } while (pendingReload.exchange (false) && ! threadShouldExit());
    progress = -1.0f;
}

bool SoundLibrary::doDownload()
{
    const juce::File dest = getFolder();
    const juce::File tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("AutoBand-Suoni.zip");
    tmp.deleteFile();
    setStatus ("Scarico i suoni...");
    progress = 0.0f;

    auto opts = juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                    .withConnectionTimeoutMs (20000)
                    .withNumRedirectsToFollow (10);
    std::unique_ptr<juce::InputStream> in (juce::URL (kDownloadUrl).createInputStream (opts));
    if (in == nullptr) { setStatus ("Download non riuscito: controlla la connessione"); return false; }

    {
        juce::FileOutputStream out (tmp);
        if (! out.openedOk()) { setStatus ("Non posso scrivere il file temporaneo"); return false; }
        const juce::int64 total = in->getTotalLength();
        juce::HeapBlock<char> buf (1 << 16);
        juce::int64 got = 0;
        while (! threadShouldExit())
        {
            const int n = in->read (buf.getData(), 1 << 16);
            if (n <= 0) break;
            out.write (buf.getData(), (size_t) n);
            got += n;
            if (total > 0) progress = 0.9f * (float) got / (float) total;
            setStatus ("Scarico i suoni... " + juce::String (got / (1024 * 1024)) + " MB");
        }
        if (threadShouldExit()) return false;
        if (got < 1000) { setStatus ("Download non riuscito"); return false; }
    }

    setStatus ("Estraggo i suoni...");
    juce::ZipFile zip (tmp);
    dest.createDirectory();
    // lo zip contiene la cartella "AutoBand-Suoni/": la estraiamo e la spostiamo al posto giusto
    const juce::File work = dest.getParentDirectory().getChildFile ("_estrazione");
    work.deleteRecursively();
    work.createDirectory();
    const auto res = zip.uncompressTo (work, true);
    tmp.deleteFile();
    if (res.failed()) { setStatus ("Estrazione non riuscita: " + res.getErrorMessage()); return false; }
    juce::File src = work.getChildFile ("AutoBand-Suoni");
    if (! src.isDirectory()) src = work;
    for (const auto& entry : juce::RangedDirectoryIterator (src, false, "*", juce::File::findFilesAndDirectories))
    {
        const juce::File target = dest.getChildFile (entry.getFile().getFileName());
        target.deleteRecursively();
        entry.getFile().moveFileTo (target);
    }
    work.deleteRecursively();
    return true;
}

void SoundLibrary::doLoad()
{
    const juce::File dir = getFolder();
    if (! dir.getChildFile ("drums.sfz").existsAsFile())
    {
        loaded = false;
        setStatus ("Suoni campionati non trovati");
        return;
    }

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    const band::SampleLoader loader = [&fm] (const std::string& p) { return loadWithJuce (fm, p); };

    struct Item { const char* file; int slot; const char* label; };
    const Item items[] = {
        { "drums.sfz",   band::BandEngine::SlotDrums,   "batteria" },
        { "bass.sfz",    band::BandEngine::SlotBass,    "basso" },
        { "upright.sfz", band::BandEngine::SlotUpright, "contrabbasso" },
        { "rhodes.sfz",  band::BandEngine::SlotKeys,    "Rhodes" },
    };
    int ok = 0, k = 0;
    juce::String missing;
    for (const auto& it : items)
    {
        if (threadShouldExit()) return;
        progress = 0.9f + 0.1f * (float) k++ / 4.0f;
        setStatus (juce::String ("Carico ") + it.label + "...");
        const juce::File f = dir.getChildFile (it.file);
        if (! f.existsAsFile()) { missing << it.label << " "; continue; }
        auto inst = band::SfzInstrument::load (f.getFullPathName().toStdString(), loader);
        if (inst == nullptr || inst->empty()) { missing << it.label << " "; continue; }
        engine.sampler (it.slot).setInstrument (inst.get());
        owned.push_back (std::move (inst));
        ++ok;
    }
    loaded = ok > 0;
    setStatus (ok == 4 ? juce::String ("Suoni campionati pronti")
                       : "Suoni caricati " + juce::String (ok) + "/4 (mancano: " + missing.trim() + ")");
}
