#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>
#include <atomic>
#include <memory>
#include <vector>
#include "BandEngine.h"

// Carica il pacchetto suoni (file .sfz + FLAC) in un thread separato e lo consegna al motore.
// Sa anche scaricarlo da GitHub la prima volta.
class SoundLibrary : private juce::Thread
{
public:
    static constexpr const char* kDownloadUrl =
        "https://github.com/davand15/autoband/releases/download/suoni-v1/AutoBand-Suoni.zip";

    explicit SoundLibrary (band::BandEngine& e);
    ~SoundLibrary() override;

    static juce::File defaultFolder();
    void setFolder (const juce::File& f);           // e ricarica
    juce::File getFolder() const;
    void reload();
    void download();                                // scarica e poi carica
    bool folderLooksValid() const;

    juce::String getStatus() const;
    float getProgress() const { return progress.load(); }   // 0..1 durante download/caricamento, -1 altrimenti
    bool isBusy() const { return isThreadRunning(); }
    bool isLoaded() const { return loaded.load(); }

private:
    void run() override;
    void setStatus (const juce::String& s);
    bool doDownload();
    void doLoad();

    band::BandEngine& engine;
    mutable juce::CriticalSection lock;
    juce::File folder;
    juce::String status;
    std::atomic<float> progress { -1.0f };
    std::atomic<bool> loaded { false }, wantDownload { false }, pendingReload { false };

    // Gli strumenti già consegnati al motore restano vivi fino alla chiusura (il thread audio può usarli).
    std::vector<std::unique_ptr<band::SfzInstrument>> owned;
};
