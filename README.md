# Voice Cleaner

App desktop (JUCE / C++) per pulire la voce dal microfono in tempo reale e preparare registrazioni.
Un solo progetto, un solo codice per macOS e Windows.

| Cartella | Cosa c'è |
|---|---|
| `Source/` | L'app: ingresso microfono → dxRevive Pro → equalizzatore a 5 bande (si regola trascinando i punti del grafico) → compressore → altri plug-in VST3 → loudness/limiter → uscita virtuale, registrazione, ascolto |
| `Source/matchmic/` | Motore **Match Mic** (C++ nativo, nessun Python) |
| `third_party/rnnoise/` | RNNoise (BSD-3), la pulizia dal rumore di Match Mic |
| `tools/matchmic_test.cpp` | Prova del motore da riga di comando (`selfcheck`, `run`) |
| `tools/matchmic-py/` | Versione di riferimento in Python (DeepFilterNet su MLX): solo Mac Apple Silicon, qualità di pulizia più alta, non usata dall'app |
| `voicedesigner/` | **Voice Designer**: crea voci da una descrizione a parole (Qwen3-TTS su MLX). Solo Mac Apple Silicon, programma a parte |
| `backup/` | Copie delle versioni precedenti dell'app (Mac) |

## Match Mic

Nell'app, pulsante **Match Mic**: trascini la registrazione **pulita** (sorgente) e una o più registrazioni di altri
microfoni. Ognuna viene ripulita dal rumore, portata allo stesso timbro e allo stesso loudness della sorgente
(che non viene toccata) e salvata in WAV 24 bit nella cartella `Match Mic` accanto alla sorgente.

Limiti noti: la pulizia (RNNoise) è più semplice di DeepFilterNet; non toglie il riverbero della stanza; per due persone
diverse il timbro si avvicina solo in modo ampio (tetto regolabile); il file viene letto tutto in memoria.

## Compilare

Servono CMake ≥ 3.22 e un compilatore C++17. JUCE 8.0.9 si scarica da solo al primo giro.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
build/matchmic_test_artefacts/Release/matchmic_test selfcheck   # su Windows: .exe
```

- **macOS** (Apple Silicon): Xcode Command Line Tools. App in `build/VoiceCleaner_artefacts/Release/Voice Cleaner.app`.
  Per Mac Intel aggiungere `x86_64` a `CMAKE_OSX_ARCHITECTURES` in `CMakeLists.txt`.
- **Windows**: Visual Studio 2022 (carico "Sviluppo desktop con C++"). Stessi comandi da "x64 Native Tools Prompt".
  La build Windows si fa su GitHub Actions (`.github/workflows/build.yml`) ad ogni push; non ancora provata su un PC Windows.

## dxRevive Pro

Rumore e riverbero, subito dopo l'ingresso: **ingresso → dxRevive Pro → equalizzatore → compressore** (poi eventuali altri
plug-in, volume d'uscita e loudness), nello stesso ordine in cui le sezioni compaiono nella finestra. Pulsante ON/OFF e
pulsante **Impostazioni** che apre la finestra originale del plug-in con tutti i suoi comandi. Al primo avvio: algoritmo più forte e quantità
al 100%. Vale anche per Match Mic.

dxRevive Pro di Accentize va installato e attivato a parte (VST3, licenza Accentize): non è incluso
nell'app, che lo cerca nella cartella VST3 standard. Senza, la sezione resta spenta.

## Uscita verso le altre app

L'app manda la voce pulita su un cavo audio virtuale: **BlackHole 2ch** su Mac, **VB-Cable** su Windows (da installare a parte).
Sono riconosciuti anche i nomi di Voicemeeter e di altri "CABLE Input/Output".

## Voice Designer (solo Mac)

```bash
cd voicedesigner
uv venv --python 3.12 .venv && uv pip install --python .venv/bin/python mlx-audio gradio soundfile
./run.sh        # apre http://127.0.0.1:7860
```

La descrizione della voce funziona meglio in inglese; il menu **Genere** fissa uomo/donna.
