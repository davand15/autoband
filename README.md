# AutoBand

Una band virtuale (batteria, basso, piano elettrico) che **improvvisa** e che **ti ascolta**.
Si compila come app standalone e come plugin VST3 (e AU su Mac).

## Le due modalità

- **La band guida**: la band sceglie gli accordi, cambia tonalità, fa break e fill, alza e abbassa
  l'intensità. La manopola *Sorpresa* decide quanto è imprevedibile. Tu segui leggendo lo schermo:
  accordo attuale (grande), accordo successivo e gli avvisi una battuta prima ("BREAK", "Cambio di tonalità → F").
- **La band ti segue**: ascolta quello che suoni.
  - **Accordi (chitarra, piano, anche in audio)**: riconosce l'accordo che stai suonando e la band
    lo suona con te: basso e piano cambiano accordo circa un movimento dopo di te. Lo schermo mostra
    "Sento: Am7". Se per 2 battute non sente accordi chiari (pause, assoli), la band riprende il suo giro.
  - **Assolo a note singole**: non cambia accordi, ma capisce la tonalità e, se ti sposti stabilmente,
    la band ti segue in quella nuova (così anche con le note MIDI).
  - **Dinamica**: volume e densità di quello che suoni regolano l'intensità della band.

Stili: Jazz swing (walking bass, ride, comping con voicing rootless), Blues shuffle (12 battute, con
varianti jazz blues), Funk (sedicesimi, riff di basso e stab che si ripetono per sezione, bridge).

## Compilare

Servono: CMake ≥ 3.22, git e un compilatore C++17.
- **Windows**: Visual Studio 2022 (workload "Sviluppo di applicazioni desktop con C++")
- **Mac**: Xcode (o i Command Line Tools)

JUCE viene scaricato da solo la prima volta.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

Risultati:
- Standalone: `build/AutoBand_artefacts/Release/Standalone/`
- VST3: `build/AutoBand_artefacts/Release/VST3/AutoBand.vst3` → copialo in
  `C:\Program Files\Common Files\VST3` (Windows) o `~/Library/Audio/Plug-Ins/VST3` (Mac)


## Suoni campionati

AutoBand suona con campioni di strumenti veri (circa 35 MB):
batteria DRSKit di DrumGizmo (CC-BY-4.0), basso elettrico Growlybass (CC0), contrabbasso pizzicato
di D. Smolken (CC0) e Rhodes jRhodes3c. Nell'app premi **Scarica i suoni**: finiscono in
`Musica/AutoBand/Suoni` e vengono caricati da soli a ogni avvio. Con **Cartella...** puoi sceglierne un'altra.

- **Suoni**: Campionati o Sintetici.
- **Basso**: Automatico (contrabbasso nel jazz, elettrico negli altri stili), Elettrico o Contrabbasso.
- **Umanizzazione**: piccole variazioni di tempo e dinamica, come un musicista vero.

Il pacchetto si costruisce con `tools/build_soundpack.py` (lo fa GitHub Actions e lo pubblica come release `suoni-v1`).

## Mac

Serve Xcode 12.4 o più recente (quindi macOS 10.15.4 Catalina o successivo) e CMake
(`brew install cmake`, oppure l'app da cmake.org). Poi nel Terminale, dentro la cartella AutoBand:

```bash
cmake -B build -G Xcode
cmake --build build --config Release
```

L'app è in `build/AutoBand_artefacts/Release/Standalone/AutoBand.app`; i plugin AU e VST3 vanno
copiati in `~/Library/Audio/Plug-Ins/Components` e `~/Library/Audio/Plug-Ins/VST3`.
Al primo avvio macOS chiede il permesso per il microfono/ingresso audio: concedilo.
Se macOS blocca l'app perché "non verificata": clic destro sull'app → Apri.

## Latenza: come impostarla

1. Nella standalone apri **Options → Audio/MIDI Settings**:
   - Windows: scegli il driver **ASIO** della tua scheda (non "Windows Audio").
   - Buffer: **64 o 128 campioni** (a 48 kHz sono 1,3–2,7 ms per direzione).
2. L'ingresso parte **silenziato** per evitare il feedback: clicca sull'avviso in alto e attivalo.
3. **Usa le cuffie** in modalità "ti segue": se la band esce dalle casse, il microfono la risente e
   la band finisce per seguire sé stessa.
4. Se suoni una tastiera MIDI, collegala: il MIDI è istantaneo e permette anche di riconoscere la tonalità.

Nella DAW la latenza è quella del tuo progetto. Con *Segui la DAW* attivo la band prende il tempo
dal progetto e parte e si ferma con il play.

## Usare i tuoi suoni (consigliato)

I suoni interni sono solo di servizio. AutoBand manda MIDI: **batteria sul canale 10** (mappa GM),
**basso sul canale 2**, **piano sul canale 3**. Nella DAW:

1. Crea una traccia per la chitarra con il suo ingresso, armata e con il monitoraggio attivo.
   Inserisci AutoBand come effetto/strumento su questa traccia e attiva **Senti l'ingresso**
   (così senti la chitarra e la band ascolta lo stesso segnale). Spegni **Suono interno**.
2. Crea tre tracce strumento (batteria, basso, piano) con i tuoi strumenti virtuali.
3. Manda il MIDI in uscita di AutoBand a ciascuna, filtrando il canale (10, 2, 3).
4. Premi play nella DAW: con "Segui la DAW" attivo, la band parte e prende il tempo dal progetto.

In REAPER: sulla traccia AutoBand apri *Routing* → *Add new send* verso ogni traccia strumento, con
audio *None* e MIDI dal canale 10 / 2 / 3 verso *All*.

## Comandi

| Controllo | Cosa fa |
|---|---|
| Play | Avvia/ferma (nella DAW lo comanda il trasporto, se "Segui la DAW" è attivo) |
| Stile / Tonalità di partenza | Cambiano alla battuta successiva |
| Chi comanda | "La band guida" o "La band ti segue" |
| Tempo | BPM (nella DAW lo prende dal progetto) |
| Intensità | Livello di base: densità di batteria, comping, walking vs two-feel |
| Sorpresa | Quanto spesso modula, fa break, sostituisce accordi, cambia groove |
| Quanto ti segue | In "ti segue": 0 = ignora quello che suoni, 1 = intensità tutta guidata da te |
| Ingresso (dB) | Guadagno dell'ingresso usato per l'ascolto |
| Senti l'ingresso | Mescola la tua chitarra all'uscita della band |

## Struttura del codice

- `Source/BandEngine.*`: armonia, groove, improvvisazione, ascolto. C++ puro, senza allocazioni nel thread audio.
- `Source/Synths.h`: sintetizzatori (cassa, rullante, hi-hat, ride, crash, basso, piano FM).
- `Source/PluginProcessor.*`, `Source/PluginEditor.*`: integrazione JUCE e interfaccia.

## Idee per i prossimi passi

- Seguire il basso elettrico: oggi la band riconosce gli accordi, non le linee di basso.
- Seguire il tempo del musicista (beat tracking) e non solo l'intensità.
- Altri stili (bossa, rock, gospel) e form complete (AABA, rhythm changes).
- Campioni veri al posto dei sintetizzatori.
