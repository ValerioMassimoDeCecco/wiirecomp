# Piano di chiarimento: "nativo" vs "emulato" (esito discussione Reddit)

> **Documento storico.** Descrive lo stato del repository prima della rimozione del percorso
> JIT/standalone: i riferimenti a `ppc_jit_x64.hpp`, `wiipack.hpp` e `standalone_entry.cpp` non
> corrispondono più al codice attuale, che fa solo ricompilazione statica.
>
> **Stato del documento:** è un *piano*, non una modifica applicata. Nessun file del
> repository è stato toccato per produrlo. Ogni voce indica file, righe, testo attuale
> e testo proposto, così che le modifiche possano essere applicate (o scartate) una per una.

---

## 0. Sintesi esecutiva

La discussione Reddit non contesta la qualità del codice: contesta **il vocabolario**.
I punti sollevati sono quattro, tutti verificabili nel repository:

1. **"la ricompilazione è nativa"** → vero per la CPU, falso se applicato all'intero sistema.
   Nel repo la CPU è effettivamente ricompilata in C++ (`recompiled_game.cpp`, 7.282 funzioni),
   ma **GPU, audio e IOS non sono nativi**: sono HLE/software.
2. **"molti progetti non sono ricompilazioni complete, la GPU può restare emulata"** → è
   *esattamente* il caso di questo repo, e il README oggi non lo dice.
3. **"non è un port completo"** → vero: un solo titolo portato al gameplay, hook libogc 0/41.
4. **"non si capisce cosa faccia davvero il progetto"** → conseguenza diretta dei punti 1–3:
   il README descrive un prodotto unico ("AOT, zero overhead, pipeline grafica nativa D3D12")
   mentre il repository contiene **due percorsi di esecuzione diversi**, di cui quello che
   l'utente finale usa con "2 click, nessun compilatore" è un **runtime JIT**, non una
   ricompilazione statica.

Il piano quindi non riscrive il progetto: **allinea la documentazione a ciò che il codice fa**,
e lo fa con testo pronto da incollare, una tabella di composizione per sottosistema e una FAQ
che risponde alle obiezioni con riferimenti a file e righe.

**Regola guida proposta per tutte le modifiche:** nessuna frase del README deve affermare
qualcosa che non sia verificabile aprendo `include/` e `src/` — o che TRACKING.md non
qualifichi già come `wip`/`todo`.

---

## 1. Verifica dei fatti: cosa dicono README / TRACKING / codice

### 1.1 Claim del README messi alla prova

| # | Claim (README) | Riga | Evidenza nel codice | Verdetto |
|---|---|---|---|---|
| A | "zero overhead di emulazione della CPU" | 3 | Nessun interprete PowerPC nel percorso caldo **nel caso AOT**, ma: ogni accesso a memoria passa da `g_Memory.Read32/Write32` (controllo range + intercetto MMIO + `_byteswap_ulong`), 78.498 call site nel solo `recompiled_game.cpp` (`include/wii_runtime.hpp:600-660`), e 1.520 siti `DispatchIndirectBranch` | **Impreciso**: è "nessuna emulazione di *istruzioni* CPU", non "zero overhead" |
| B | "compilato da MSVC con registri x86_64 fisici e istruzioni vettoriali AVX/SSE" | 13 | Il lifter emette C++ che opera su `ctx->r[]`/`ctx->f[]` (struct `PPCContext`), non su registri host mappati; nessun flag `/arch:AVX*` in `CMakeLists.txt`; l'unico codice che emette SSE esplicitamente è il JIT (`include/ppc_jit_x64.hpp:287-304`), che usa SSE, non AVX | **Parzialmente falso** |
| C | "Pipeline Grafica DirectX 12 **Nativa**" | 18-19 | Direct3D 12 serve **solo** a presentare l'XFB come quad fullscreen YUYV→RGBA (`include/native_renderer_d3d12.hpp:329,353,460,474`). La rasterizzazione GX è un **software rasterizer multi-thread su CPU** (`include/gx_fifo.hpp:502-560`, `RasterizeTriSlice`, `WritePixelEFB`, TEV su CPU) | **Falso se riferito al rendering**; vero solo per la presentazione |
| D | tree: "`native_renderer_d3d12.hpp` # Backend grafico DirectX 12 con shader fullscreen quad e **TEV HLSL**" | 47 | Lo shader TEV esiste come costante `g_TevShaderHLSL` (`:18`) ma la pipeline creata e usata è `CreateXfbPipeline` (XFB), non una pipeline GX. TRACKING lo conferma: "Implemented as a CPU evaluator … not Vulkan shaders" (02.012) e "No shader-based GX backend" (X002) | **Fuorviante** |
| E | "Audio XAudio2 … a **48 kHz**" | 26, 48 | `g_Audio.Initialize(32000)` (`src/runtime/native_main.cpp:247`); il default della classe è 48000 (`include/audio_xaudio2.hpp:41`); TRACKING 03.024 ammette "32 kHz in the current build" | **Incoerente** |
| F | "Sottosistemi Hardware Wii Emulati & Bypass" + "Bootstrap & Subsys: bypass … threading LWP" | 22-25 | Corretto, ma i 33 hook/bypass (`src/runtime/standalone_entry.cpp:295-330`) sono nel percorso **standalone JIT**. Nel percorso AOT il codice generato contiene **1** pre-hook (`recompiled_game.cpp`, `RegisterPreHook(0x800281A0)`) | **Attribuito al percorso sbagliato** |
| G | Il README descrive **un solo** prodotto (`Game_Native.exe`, build con MSVC) | 88-98, 116-142 | Esistono due target: `Game_Native` (AOT C++ + MSVC) e `WiiRuntimeStub` (JIT, "conversione 2-click senza compilatore", `CMakeLists.txt:44-71`), ed è il secondo che la GUI pubblicizza come flusso principale (`src/gui/main_gui.cpp:166-168,401`) | **Omesso: è il punto centrale della polemica** |
| H | "Interfaccia … pipeline automatizzata completa: ricompilazione statica … build MSVC" | 17 | Vero per il pulsante "Build AOT (MSVC)"; il pulsante "Converti in EXE Windows" produce un **exe con stub JIT + payload DOL** (`include/wiipack.hpp`, `src/runtime/standalone_entry.cpp`) | **Parziale** |
| I | "rilasciato" + "Note Legali e Licenza" | 169-171 | Non esiste alcun file `LICENSE`/`COPYING` nel repo | **Senza base** |

### 1.2 Il dato che nessuno può contestare (e che oggi manca dal README)

Il repository contiene **tre motori di esecuzione**, non uno:

| Motore | File | Quando viene usato |
|---|---|---|
| **AOT C++** (ricompilazione statica) | `include/ppc_lifter.hpp` → `src/recompiler/main.cpp` → `recompiled_game.cpp` | target `Game_Native`; 7.282 funzioni generate, registrate in `InitializeGameDispatchTable()` |
| **JIT x86-64** (ricompilazione dinamica) | `include/ppc_jit_x64.hpp` (`RunOrCompile`, chaining 4-way) | (a) fallback per ogni salto indiretto il cui target non è registrato (`include/wii_runtime.hpp:1760-1850`); (b) **motore principale** della conversione 2-click |
| **Interprete** (fallback diagnostico) | `include/wii_runtime.hpp:2808` (`Step`), contatore `g_Prof.interpSteps` | quando il JIT recede (bail) su MMIO o su casi non coperti |

E TRACKING.md lo dice già esplicitamente, in inglese, in un posto che nessuno legge prima di
commentare: **"JIT with direct block-to-block chaining is the primary execution path in
FIFA 15"** (item X001). Se questa frase fosse nel README, metà del thread non esisterebbe.

### 1.3 Perché la critica "non è una ricompilazione completa" è tecnicamente corretta

Composizione reale dell'esecuzione, per sottosistema:

| Sottosistema | Implementazione | Codice guest eseguito nativamente? |
|---|---|---|
| CPU Broadway (PPC 750CL) | AOT → C++ → x86-64, con JIT e interprete come fallback | **Sì** (con `ctx->r[]` come register file, non registri host mappati) |
| Memoria MEM1/MEM2 + MMIO | buffer host 128 MB / 64 MB, layout big-endian, `bswap` per accesso, intercetto MMIO | Sì l'esecuzione, **no il modello**: la semantica di memoria è reinterpretata |
| GPU Hollywood (GX) | FIFO/CP decodificato in C++, **rasterizer software su CPU** (2–16 worker), TEV valutato su CPU, copie EFB→XFB emulate | **No** |
| Presentazione video | D3D12: quad fullscreen, YUYV→RGBA, VSync | n/a (è il solo pezzo realmente "nativo" della grafica) |
| Audio DSP/AX | HLE: mixer AX software 96 voci + XAudio2 | **No** |
| IOS / Starlet (ARM) | HLE: nessun core ARM; `/dev/di`, `/dev/fs`, `/dev/usb/oh1` (BT HID), STM reimplementati (`include/ios_ipc.hpp:1944-1955`) | **No** |
| SDK / libogc / newlib | patch e hook selettivi (malloc, LWP, frame unwinding, bypass I2C) | Parziale: parti sostituite da codice host |
| Input | XInput → stato Wiimote/Classic/GameCube, BT HID virtuale | n/a |

In altri termini: **è "nativo" tutto il codice del gioco, e niente dell'hardware.** È una
posizione perfettamente difendibile — la stessa di molti progetti di recomp — ma va scritta,
perché il README attuale lascia intendere il contrario ("Pipeline Grafica DirectX 12 Nativa").

---

## 2. Le obiezioni del thread → la modifica che le chiude

| Obiezione (parafrasi dal thread) | Cosa manca oggi | Voce di piano |
|---|---|---|
| "il delfino è native C++ anche" / "ricompilare è nativo, è nel nome" | Una **definizione operativa** di "nativo" applicata a questo progetto, e la distinzione tra codice guest ricompilato e piattaforma reimplementata | C1, C2, C3 |
| "molti progetti non sono ricompilazioni complete, la GPU può restare emulata" | La dichiarazione esplicita che **qui** la GPU è emulata in software, l'audio è HLE, l'IOS è HLE | C3, C5, C7 |
| "non è un port completo / è solo un gioco" | Stato reale (1 titolo), hook libogc 0/41, limiti noti | C7, C14 |
| "zero overhead / pipeline nativa" → percepito come marketing | Rimozione o riformulazione dei claim non verificabili; numeri al posto di aggettivi | C4, C5, C10 |
| "ai slop / OP non sa di cosa parla" | Documentazione verificabile: percorsi file:riga, log riproducibili, niente evidenze non versionate | C10, C12, C15 |

---

## 3. Piano delle modifiche — Blocco A: README.md

### C1 — Titolo e "stato del progetto" in testa

**File:** `README.md`, righe 1-7
**Problema:** il titolo ("Wii **Native** Windows Porting System") e l'assenza di un banner di stato fanno arrivare il lettore ai bullet "zero overhead / pipeline nativa" senza alcun contesto. Il 90% delle critiche del thread nasce da queste prime 13 righe.
**Risponde a:** tutte.

Testo attuale (r. 1-7):

```markdown
# Wii Native Windows Porting System (WiiRecomp)

Un sistema professionale a **Ricompilazione Statica AOT (Ahead-of-Time)** e **Runtime Nativo Windows (DirectX 12 / XAudio2 / XInput)** per convertire ed eseguire file eseguibili per Nintendo Wii (`.dol`) direttamente su Windows come binari x86_64 nativi, con zero overhead di emulazione della CPU.

Il progetto include anche **WiiRecomp Studio**, un'interfaccia grafica desktop moderna per Windows con supporto Drag & Drop e console delle operazioni in tempo reale.

**Progress:** [TRACKING.md](TRACKING.md)
```

Testo proposto:

```markdown
# WiiRecomp — ricompilatore sperimentale PowerPC (Broadway) → C++ per Windows

WiiRecomp traduce il codice macchina PowerPC 750CL di un eseguibile Wii (`.dol`) in codice C++
compilabile con MSVC, e lo esegue su Windows dentro un runtime che reimplementa memoria, GPU,
audio, IOS e input. Le istruzioni del gioco vengono eseguite come codice x86-64 nativo: non c'è
un emulatore di istruzioni PowerPC nel percorso caldo. **GPU, DSP audio e IOS non sono eseguiti
in modo nativo**: sono reimplementati ad alto livello (HLE) o emulati in software. La mappa
completa è in [Che cosa viene eseguito davvero](#-che-cosa-viene-eseguito-davvero).

> **Stato: sperimentale.** Un solo titolo commerciale (FIFA 15) è stato portato fino al gameplay;
> il percorso usato dall'utente finale ("Converti in EXE Windows", senza compilatore) è un
> **runtime JIT**, non una ricompilazione statica. Dettagli e limiti:
> [Limiti noti](#-limiti-noti) · [TRACKING.md](TRACKING.md) · [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).

Il progetto include anche **WiiRecomp Studio**, un'interfaccia grafica desktop Windows con
Drag & Drop e console delle operazioni in tempo reale.
```

**Nota per il maintainer:** cambiare il titolo è una decisione di posizionamento (vedi §6, D1).
In alternativa minima, mantenere il titolo e aggiungere il solo banner.

---

### C2 — Nuova sezione: "Nativo, ricompilato, emulato" (glossario operativo)

**File:** `README.md`, da inserire subito prima di `## 🌟 Caratteristiche Principali` (r. 11)
**Perché:** la lite nel thread è al 100% terminologica. Definire i termini *prima* dei bullet elimina l'ambiguità su cui si è accanita la discussione.

Testo proposto:

```markdown
## ⚖️ "Nativo", "ricompilato", "emulato": cosa significa in questo progetto

Nel mondo delle recomp questi tre termini vengono usati in modo intercambiabile, e quasi tutte
le discussioni accese nascono da lì. Qui sono usati con questo significato puntuale:

| Termine | Significato in WiiRecomp | Esempio nel codice |
| :--- | :--- | :--- |
| **Ricompilazione statica (AOT)** | Le istruzioni PowerPC di un `.dol` vengono tradotte una volta sola in C++; MSVC produce un binario x86-64 che esegue quelle istruzioni senza fetch/decode a runtime | `include/ppc_lifter.hpp` → `src/recompiler/main.cpp` → `recompiled_game.cpp` |
| **Ricompilazione dinamica (JIT)** | I blocchi PowerPC vengono tradotti in x86-64 mentre il gioco gira, e messi in cache | `include/ppc_jit_x64.hpp` |
| **HLE (High-Level Emulation)** | Un sottosistema hardware non viene emulato: la sua *interfaccia* viene reimplementata in C++ con comportamento equivalente | `include/ios_ipc.hpp` (IOS/Starlet), `ProcessAxCommandList` (DSP/AX) |
| **Emulazione software** | Il comportamento hardware viene riprodotto in software ma senza accelerazione dedicata | `include/gx_fifo.hpp` (rasterizer GX su CPU) |
| **Nativo (in questo README)** | Codice macchina della CPU del gioco eseguito direttamente dalla CPU host, senza un ciclo interpretativo per istruzione | `Game_Native.exe` |

**Cosa questo progetto è:** un ricompilatore PowerPC→C++ sperimentale con un runtime Windows
che reimplementa le periferiche della console. La CPU del gioco è nativa; la piattaforma no.

**Cosa questo progetto non è:**

* non è un **port sorgente**: non esiste codice originale del gioco, non c'è reverse engineering
  manuale della logica di gioco, e nessuna parte del gioco è stata riscritta a mano;
* non è un **emulatore generalista**: non emula la CPU (la traduce), non emula lo Starlet
  (lo reimplementa), non ha una lista di compatibilità;
* non è **completo**: vedi [Limiti noti](#-limiti-noti).
```

---

### C3 — Nuova sezione: "Che cosa viene eseguito davvero" (tabella di composizione)

**File:** `README.md`, subito dopo C2
**Perché:** è la risposta diretta e una volta per tutte a *"molti di questi progetti non sono ricompilazioni complete e contengono parti emulate (ad esempio la GPU)"*. Meglio dirlo noi, con i file, che sentirselo dire nei commenti.

Testo proposto:

```markdown
## 🧩 Che cosa viene eseguito davvero

| Sottosistema | Implementazione | Codice guest nativo? |
| :--- | :--- | :--- |
| **CPU Broadway (PPC 750CL)** | Tre motori: AOT C++ (target `Game_Native`), JIT x86-64 (fallback per salti indiretti non registrati e motore del runtime standalone), interprete (fallback diagnostico) | **Sì** |
| **Memoria MEM1/MEM2 + MMIO** | Buffer host (128 MB / 64 MB) con layout big-endian del guest; ogni accesso passa da `Read32`/`Write32` con `byteswap` e intercetto MMIO | Sì l'esecuzione, no il modello di memoria |
| **GPU Hollywood (GX)** | FIFO/CP decodificato in C++; **rasterizer software multi-thread su CPU** (binnato per bande, 2–16 worker); TEV valutato su CPU; copie EFB→XFB emulate | **No** (emulazione software) |
| **Presentazione video** | Direct3D 12: solo quad fullscreen che converte l'XFB YUYV 4:2:2 in RGBA, con VSync e scaling | n/a — è l'unico pezzo "nativo" della grafica |
| **Audio (DSP/AX)** | HLE: mixer AX software (fino a 96 voci, ADPCM/PCM) + uscita XAudio2 | **No** (HLE) |
| **IOS / Starlet (ARM)** | HLE: nessun core ARM emulato; `/dev/di`, `/dev/fs`, `/dev/usb/oh1` (stack BT HID virtuale), `/dev/stm` reimplementati in C++ | **No** (HLE) |
| **SDK / libogc / newlib** | Patch e hook selettivi (allocatore, LWP, unwinding frame, bypass bit-banging I2C verso gli encoder TV) | **Parziale**: parti sostituite da codice host |
| **Input** | XInput/tastiera/mouse → stato Wiimote, Nunchuk, Classic Controller, porte GameCube; HID virtuale via BT emulato | n/a |

**Conseguenza pratica:** il carico pesante non sta nella CPU del gioco ma nei sottosistemi
emulati. Se un gioco non regge il frame rate, la causa tipica è il rasterizer software GX o il
mixer AX, non il codice ricompilato — ed è la ragione per cui un backend GX su GPU è la voce
più richiesta e più utile nella roadmap.
```

---

### C4 — Riscrittura del bullet "Zero Overhead CPU"

**File:** `README.md`, riga 13
**Problema:** "zero overhead" è falso (78.498 accessi a memoria instrumentati, 1.520 dispatch indiretti, JIT nel percorso AOT) e "AVX/SSE" è falso (nessun `/arch:AVX`; il lifter non mappa registri host). È il claim più citato come prova di "marketing" nel thread.

Sostituzione proposta:

```markdown
* **Esecuzione CPU senza emulazione di istruzioni (AOT):** il bytecode PowerPC 750CL viene
  disassemblato, analizzato per flussi di controllo (CFG) e tradotto in C++ compilato da MSVC.
  Il codice generato opera su un register file esplicito (`PPCContext`: `r0-r31`, `f0-f31`,
  `cr`, `lr`, `ctr`, `xer`, `gqr0-7`) e su memoria big-endian accessibile tramite
  `g_Memory.Read32`/`Write32`; il costo per accesso (controllo di range, intercetto MMIO,
  `byteswap`) è il prezzo pagato per avere un modello di memoria fedele al guest. Non è
  "zero overhead": è **nessuna emulazione della CPU**, con overhead misurabile su memoria e
  dispatch dei salti indiretti. I numeri reali sono nel profiler (`[PROF]`, vedi
  [Come verificare da soli](#-come-verificare-da-soli)).
```

---

### C5 — Correzione del blocco grafico e del blocco audio

**File:** `README.md`, righe 18-21 (grafica) e 26 (audio)

Grafica — testo attuale:

```markdown
* **Pipeline Grafica DirectX 12 Nativa:**
  * Supporto nativo per **XFB (External FrameBuffer)** a risoluzione originale o scalata a risoluzioni arbitrarie (1080p, 1440p, 4K, Ultrawide 21:9 / 32:9).
  * Conversione hardware in pixel shader da spazio colore **YUYV 4:2:2** a **RGBA32** a 60 FPS con VSync.
  * Emulazione hardware dei registri del Video Interface (`VI_TFBL`, `VI_BFBL`) e pipeline di rendering geometrico GX FIFO (`WGPIPE` a `0xCC008000`).
```

Testo proposto:

```markdown
* **Grafica: rasterizzazione GX su CPU + presentazione DirectX 12**
  * **GX (Hollywood) emulato in software:** command processor FIFO (`WGPIPE` a `0xCC008000`),
    trasformazioni XF, illuminazione, TEV a 16 stadi, texturing (incluse palette CI4/CI8/CI14X2
    e stadi indiretti), blend/Z/alpha test, fog e copie EFB→XFB sono implementati in C++ e
    rasterizzati **su CPU** in multithreading. Non esiste un backend GX su shader.
  * **Presentazione nativa in Direct3D 12:** l'XFB viene convertito in pixel shader da
    **YUYV 4:2:2** a **RGBA32** e presentato come quad fullscreen, con VSync e scaling
    (1080p, 1440p, 4K, Ultrawide 21:9 / 32:9). Lo shader TEV presente in
    `native_renderer_d3d12.hpp` è un prototipo non collegato alla pipeline attiva.
  * **Video Interface:** emulazione dei registri `VI_TFBL`/`VI_BFBL` con path fisso 720x576
    (vedi `wip` 04.031 in TRACKING.md).
```

Audio — testo attuale (r. 26):

```markdown
  * **Audio XAudio2:** Streaming audio PCM 16-bit stereo a 48 kHz con buffer circolare a bassa latenza.
```

Testo proposto:

```markdown
  * **Audio: mixer DSP/AX in software (HLE) + uscita XAudio2.** Il microcodice DSP non viene
    eseguito: la lista comandi AX viene interpretata in C++ (fino a 96 voci, sorgenti DSP-ADPCM /
    PCM8 / PCM16, pan e volumi) e inviata a XAudio2 in PCM 16-bit stereo. La build attuale apre
    il device a **32 kHz** (`src/runtime/native_main.cpp`), mentre il formato nativo Wii è 48 kHz:
    la differenza è tracciata come `wip` (03.021, 03.024). Mancano filtri AX/IIR, surround e ARAM.
```

---

### C6 — Nuova sezione: "Due percorsi di esecuzione" + aggiornamento degli output di build

**File:** `README.md`: nuova sezione dopo la tabella C3; correzione delle righe 95-98 e 102-112.
**Perché:** è l'omissione più grave rispetto alla polemica. La GUI vende "2 click senza compilatore" (`main_gui.cpp:166`), che produce un exe **con stub JIT** — ma il README descrive solo la build AOT con MSVC. Chi legge il codice e poi il README conclude che il README mente.

Testo proposto (nuova sezione):

```markdown
## 🛤️ Due percorsi di esecuzione (e perché la differenza conta)

| | **A. Build AOT (sviluppatore)** | **B. Conversione 2-click (utente)** |
| :--- | :--- | :--- |
| Cosa produce | `recompiled_game.cpp` (C++ generato) → `Game_Native.exe` | `*.exe` singolo con stub `WiiRuntimeStub` + payload `.dol`/`.wbfs` incorporato |
| Motore CPU | **AOT** (con JIT per i salti indiretti non risolti staticamente) | **JIT x86-64** |
| Richiede MSVC/CMake | Sì | No |
| Tipo di conversione | statica, offline | dinamica, a runtime |
| Target CMake | `Game_Native` | `WiiRuntimeStub` (`WII_STANDALONE_RUNTIME`) |

Entrambi i percorsi usano lo stesso runtime (`wii_runtime.hpp`, `gx_fifo.hpp`, `ios_ipc.hpp`):
cambia solo chi traduce il codice PowerPC. Quando il README dice "ricompilazione" si riferisce
al percorso A; il percorso B è, a tutti gli effetti, **compilazione dinamica**, la stessa
famiglia tecnica di un emulatore con dynarec — senza però emulazione della CPU a runtime.
```

Aggiornamento output di build (r. 95-98), testo attuale:

```markdown
Al termine della compilazione, nella directory `build/Release/` troverai:
1. `WiiRecomp_Studio.exe`: Interfaccia grafica completa per l'utente.
2. `wiirecomp.exe`: Eseguibile da riga di comando per la ricompilazione statica.
3. `Game_Native.exe`: Il gioco ricompilato ed eseguito nativamente con DirectX 12.
```

Testo proposto:

```markdown
Al termine della compilazione, nella directory `build/Release/` troverai:

1. `WiiRecomp_Studio.exe`: interfaccia grafica (contiene già lo stub incorporato).
2. `wiirecomp.exe`: CLI del ricompilatore statico (`.dol` → C++).
3. `WiiRuntimeStub.exe`: runtime standalone **JIT** usato dalla conversione 2-click.
4. `Game_Native.exe`: eseguibile del gioco **ricompilato in C++** (percorso A, richiede MSVC).

`Game_Native.exe` esiste solo se `recompiled_game.cpp` è presente e viene generato per il `.dol`
in uso: un file generato da un altro gioco contiene funzioni e hook che non esistono in questo.
```

---

### C7 — Nuova sezione: "Limiti noti"

**File:** `README.md`, prima di "Risoluzione Problemi" (r. 175)
**Perché:** chiude l'accusa "non è un port completo" trasformandola in una dichiarazione di scope, e rende TRACKING.md leggibile (oggi i `wip`/`todo` sono sepolti in inglese dentro una tabella).

Testo proposto:

```markdown
## 🚩 Limiti noti

* **Un titolo di riferimento.** FIFA 15 è l'unico gioco portato fino al gameplay; non esiste
  ancora una lista di compatibilità (voce 07.051, `todo`).
* **GPU emulata su CPU.** Non c'è un backend GX su Direct3D 12/Vulkan: la rasterizzazione è
  software (`gx_fifo.hpp`). È il collo di bottiglia principale.
* **Hook libogc non agganciati sul titolo di riferimento:** `[HOOKS] Funzioni libogc
  riconosciute: 0/41` sul log di FIFA 15 (RVL SDK). Il resolver funziona ma le firme di
  riferimento provengono da un'altra toolchain (X004, `wip`).
* **Audio incompleto:** mancano filtri AX/IIR, surround, ARAM (03.021 `wip`, 03.023 `todo`);
  il device è aperto a 32 kHz invece di 48 kHz.
* **Eccezioni e cache parziali:** FPU-unavailable, alignment e la maggior parte delle
  program exception non vengono sollevate; `dcbf`/`dcbst`/`dcbt` sono NOP e la locked cache
  manca (01.007, 01.008 `wip`). Le flag di eccezione FPSCR non sono modellate.
* **VI a path fisso** 720x576/60 Hz; niente cambio modalità, interlace/progressive o
  letterbox 4:3 (04.031 `wip`).
* **MotionPlus assente** (06.045 `todo`); accelerometro statico (06.042 `wip`).
* **NAND/update partition non supportati:** nessuna installazione di titoli, ARC o canali
  (X003); i salvataggi vanno nella cartella locale `nand/`.
* **Nessuna suite di regressione per sottosistema:** esistono harness (`tools/test_emu.py`,
  `test_ctest` su REL/Wiimote/WiiPack/JIT-GX) ma non una suite homebrew completa (07.050 `wip`).

Dettaglio per voce, con evidenze nel codice: [TRACKING.md](TRACKING.md).
```

---

### C8 — Nuova sezione: FAQ (le domande del thread, con risposta breve)

**File:** `README.md`, dopo C7
**Perché:** intercetta esattamente le domande che arrivano da fuori, evitando che ogni nuovo
thread riparta da zero. Il testo è scritto per poter essere citato direttamente in risposta.

Testo proposto:

```markdown
## ❓ FAQ

**"Quindi è nativo o no?"**
Il codice del gioco sì: viene ricompilato in C++ e compilato in un binario x86-64 che esegue le
sue istruzioni senza un emulatore di CPU. La piattaforma no: GPU, audio e IOS sono reimplementati
(HLE/software). "Nativo" senza qualificare *cosa* è ambiguo, e nella documentazione di questo
progetto si usa solo con il significato della tabella in [⚖️](#-nativo-ricompilato-emulato-cosa-significa-in-questo-progetto).

**"È una ricompilazione completa?"**
La CPU sì (nel percorso AOT: 7.282 funzioni generate per il titolo di riferimento). Il resto no:
rasterizzazione GX su CPU, mixer AX software, IOS reimplementato senza core ARM. Nessun progetto
di recomp conosciuto è "completo" in senso stretto: la parte che resta emulata è, quasi sempre,
la GPU.

**"La GPU è emulata?"**
Sì, in software, su CPU multithread. Direct3D 12 presenta solo il framebuffer finale. Non c'è
traduzione di display list GX in draw call o in shader.

**"Perché prima si parlava di 'zero overhead'?"**
Perché la formulazione era imprecisa: l'assenza di un emulatore di CPU non implica assenza di
overhead. Il codice generato passa da `Read32`/`Write32` per ogni accesso a memoria
(range check + MMIO + `byteswap`) e da `DispatchIndirectBranch` per i salti indiretti. Oggi la
documentazione dice questo, e il profiler lo misura.

**"Quanti giochi funzionano?"**
Uno, portato fino al gameplay (FIFA 15). Il resto è non testato. Non c'è una pagina di
compatibilità perché non ci sono ancora dati sufficienti: [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md)
spiega cosa serve per aggiungerne uno.

**"Il codice è scritto dall'AI?"**
Risposta da definire dal maintainer (vedi §6, D4). Qualunque sia la risposta, va scritta qui e
sostenuta con fatti verificabili (test, log, commit): il silenzio, se la domanda è già pubblica,
viene interpretato nel modo peggiore.

**"Come faccio a verificare invece di fidarmi?"**
[Come verificare da soli](#-come-verificare-da-soli).
```

---

### C9 — Correzione dell'albero del repository

**File:** `README.md`, righe 33-66

Modifiche puntuali:

* riga 47: `native_renderer_d3d12.hpp # Backend grafico DirectX 12 con shader fullscreen quad e TEV HLSL` → `... # Presentazione DirectX 12 dell'XFB (quad fullscreen YUYV→RGBA); shader TEV non collegato`
* riga 48: `audio_xaudio2.hpp # Backend audio streaming XAudio2 a 48 kHz` → `... # Uscita audio XAudio2 (default 48 kHz; build attuale 32 kHz)`
* riga 41: `gx_fifo.hpp # Command processor FIFO per la GPU Hollywood` → `... # CP/GX FIFO, XF/TEV/texture e rasterizer software su CPU`
* aggiungere al tree i file oggi assenti ma centrali:
  `ppc_jit_x64.hpp` (JIT x86-64 dei blocchi), `wii_runtime.hpp` (già presente), `standalone_entry.cpp` (runtime JIT 2-click), `wiipack.hpp` (payload DOL incorporato), `wbfs_reader.hpp`, `libogc_resolver.hpp` + `libogc_signatures.hpp`, `rel_runtime.hpp`, `tests/`, `docs/`.
* aggiungere in coda al tree una riga di avvertenza: `recompiled_game.cpp` è un **artefatto generato** (19 MB, generato da FIFA 15), non codice scritto a mano.

---

### C10 — Nuova sezione: "Come verificare da soli"

**File:** `README.md`, dopo C7/C8
**Perché:** risponde all'accusa di non verificabilità ("ai slop"). Trasforma il README da vetrina a documento tecnico: chiunque può riprodurre i numeri e contestarli nel merito.

Testo proposto:

```markdown
## 🔬 Come verificare da soli

Le affermazioni di questo README sono verificabili con tre comandi e un log.

1. **Composizione dell'esecuzione** — lancia `Game_Native.exe` e leggi la riga `[PROF]` ogni
   2 secondi: contiene `steps` (istruzioni eseguite), `jit=`, `int=` (passi JIT vs interprete),
   `comp=` (blocchi compilati), `inv=` (invalidazioni), oltre a `gxProc/gxRast/gxTex/gxCp`.
   Se il codice fosse interamente AOT, `jit=` sarebbe ~0: non lo è (vedi C6 e X001 in TRACKING).
2. **Dove sta il tempo** — nella stessa riga, `gxRast` (rasterizer software) e `gxTex` spiegano
   perché la GPU emulata domina: è la prova che il rendering non è nativo.
3. **Hook e sottosistemi** — le righe `[HOOKS]`, `[VI]`, `[BT-HID]`, `[REL]`, `[D3D12]`
   mostrano quali parti sono reimplementate e quali agganciate.

Riproducibilità: `native_runtime.log` **non** è versionato (è in `.gitignore`), quindi i
riferimenti a quel file in TRACKING.md non sono verificabili da un lettore esterno. Vedi C15:
si propone di versionare un log redatto in `docs/evidence/`.
```

---

### C11 — Note legali e licenza

**File:** `README.md`, righe 169-171 + nuovo file `LICENSE` (decisione D2)
**Problema:** "Questo progetto è rilasciato…" senza alcun file di licenza. In un thread già ostile, è un dettaglio che viene usato come prova di approssimazione.

Testo proposto (r. 171):

```markdown
Questo progetto è pubblicato per scopi di ricerca e preservazione software. Il repository
contiene esclusivamente il sorgente del ricompilatore e del runtime: nessun binario, firmware,
chiave o risorsa coperta da copyright Nintendo o di terzi. Per eseguirlo servono una copia
legittima del gioco e l'immagine disco originale. Licenza del codice: vedi [LICENSE](LICENSE).
```

---

## 4. Piano delle modifiche — Blocco B: documenti tecnici

### C12 — `docs/wii_universal_recompiler_spec.md`: dichiarare che è una specifica, non uno stato

**Problema:** il documento descrive l'architettura al futuro ("deve implementare", "deve
intercettare"), ma è scritto in modo da sembrare la descrizione del software attuale; inoltre
contiene almeno un punto **non più vero**:

* §5, `DispatchIndirectBranch`: "Salto indiretto non registrato → `[FATAL]` + `abort()`".
  L'implementazione reale **non** abortisce: fa fallback al JIT (`include/wii_runtime.hpp:1760-1850`).
* §6.4: "comandi stream diretti verso il backend DirectX 12 / **Vulkan**" — non esiste alcun
  backend Vulkan né stream diretto: si passa dal rasterizer software.
* §1.2 e §2.2 descrivono i device IOS come se fossero emulati (esecuzione del microkernel):
  in realtà sono HLE.
* §1, tabella memoria: MEM1 reale nel runtime è 128 MB (`MEM1_SIZE = 128*1024*1024`), non 24 MB;
  il valore fisico della console è 24 MB e viene esteso via patch dell'arena.

Modifiche proposte:

1. header (dopo il titolo):
   ```markdown
   > **Natura del documento:** specifica di progetto (*design spec*). Descrive l'architettura
   > prevista e i dettagli hardware che il runtime deve riprodurre; **non** è una descrizione
   > dello stato di implementazione. Lo stato reale è in [TRACKING.md](../TRACKING.md); la
   > composizione effettiva in [README → Che cosa viene eseguito davvero](../README.md#-che-cosa-viene-eseguito-davvero).
   ```
2. §5: sostituire il blocco `DispatchIndirectBranch` con la versione reale (dispatch table → JIT)
   oppure marcarlo esplicitamente `Esempio didattico semplificato`.
3. §6.4: rimuovere "Vulkan"; specificare "rasterizer software su CPU".
4. §2.2: sostituire "emula" con "reimplementa (HLE)" nella colonna Descrizione dei device.

### C13 — Nuovo `docs/EXECUTION_MODEL.md`

**Contenuto minimo:** i tre motori (AOT/JIT/interprete) con il flusso di controllo reale
(`StartRecompiledGame` → `DispatchIndirectBranch` → `dispatchTable[idx]` → eventuale
`jit.RunOrCompile`), il modello di memoria (big-endian + `bswap` + MMIO), il confine
native/HLE per ogni sottosistema, e la tabella "chi chiama chi" per GX e IOS.

**Perché:** la tabella C3 nel README è volutamente sintetica; un documento dedicato evita che
il README torni a essere il posto dove si accumulano dettagli che poi divergano dal codice.

### C14 — Nuovo `docs/COMPATIBILITY.md` (chiude la voce 07.051, oggi `todo`)

**Contenuto minimo:**

| Gioco | Regione/versione | Stato | Motore usato | Ultima verifica | Note |
| :--- | :--- | :--- | :--- | :--- | :--- |
| FIFA 15 – Legacy Edition | EUR (De,Es,It) | giocabile | AOT + JIT | 2026-12-07 | riferimento; hook libogc 0/41 |

più una sezione "come segnalare un titolo" (serve: DOL, log, screenshot, riga `[PROF]`) e una
colonna esplicita **"motore"** — così la tabella stessa comunica che esiste più di un percorso.

---

## 5. Piano delle modifiche — Blocco C: TRACKING

### C15 — TRACKING.md è generato: va corretto nel JSON, non nel Markdown

**Vincolo tecnico (importante):** `TRACKING.md` è prodotto da `tools/tracking_to_md.py` a partire
da `anywii-tracking.json`, e la CI (`/.github/workflows/tracking.yml`) **fallisce la PR** se il
Markdown non corrisponde al JSON. Quindi:

* **non** modificare `TRACKING.md` a mano;
* modificare `anywii-tracking.json` e rigenerare con `python3 tools/tracking_to_md.py`.

Correzioni da fare nel JSON:

| Item | Campo | Problema | Correzione proposta |
| :--- | :--- | :--- | :--- |
| 02.012 TEV | `description` | "tradotti in shader **Vulkan**" — non esiste alcun backend a shader | "valutati su CPU (evaluator a stadi, con fast path specializzati)" |
| 02.012 TEV | `notes` | già corretto in nota, contraddice la descrizione | allineare la descrizione alla nota |
| 03.024 Streaming AI | `description`/`notes` | "uscita audio a 48 kHz" vs 32 kHz reale | "device aperto a 32 kHz nella build attuale (default classe 48 kHz)" |
| X002 Renderer D3D12 | `notes` | corretto, ma la `description` dice "presentazione XFB" senza dire che il rendering è su CPU | aggiungere "la rasterizzazione GX resta software su CPU" |
| 01.001 / 02.009 … | `evidence` | molte voci citano `native_runtime.log`, file **non versionato** | sostituire con riferimenti a file:simbolo; dove serve il log, versionare un estratto redatto in `docs/evidence/` e puntare a quello |
| tutte | — | il "65% progress" viene letto come "% di compatibilità" | aggiungere una legenda in testa al Markdown generato: "copertura della checklist dei sottosistemi, non percentuale di giochi funzionanti" |

### C16 — Legenda nel generatore

**File:** `tools/tracking_to_md.py`, funzione che compone l'header
**Modifica:** una riga subito sotto `**Progress:**`, es.

```text
> Copertura della checklist hardware/software: non è una percentuale di giochi funzionanti
> né una stima di completezza del porting. Vedi "Limiti noti" nel README.
```

**Verifica:** `python3 tools/tracking_to_md.py && git diff --exit-code TRACKING.md` deve
rimanere deterministico (il generatore non usa l'orologio: vincolo già documentato nel file).

---

## 6. Piano delle modifiche — Blocco D: igiene del repository (le "prove" del thread)

Queste voci non sono semantiche, ma sono quelle che in un thread pubblico fanno dire "non è un
progetto, è un esperimento personale". Sono a basso costo e alto impatto.

### C17 — Percorso assoluto personale nel codice generato

`recompiled_game.cpp` (funzione `StartRecompiledGame`, r. ~273551):

```cpp
g_Memory.LoadDol("C:/Users/Valerio/Desktop/wiirecomp/FIFA 15 - Legacy Edition (Europe) (De,Es,It).wbfs");
```

**Rischio:** chiunque apra il file (ed è il file più grande del repo, quindi il primo che si
guarda) legge un percorso locale dell'autore come argomento di `LoadDol`.
**Modifica proposta (nel generatore, `src/recompiler/main.cpp`):** emettere, in ordine di
precedenza, `argv[1]`/`game_path.txt` (la GUI lo scrive già) → variabile d'ambiente
`WII_GAME_PATH` → errore esplicito. Nessun percorso assoluto hardcoded.

### C18 — `recompiled_game.cpp` (19 MB) versionato

**Situazione:** è un artefatto generato, committato perché il target CMake `Game_Native` esiste
solo se il file c'è (`CMakeLists.txt:25`).
**Opzioni (decisione D3):**
1. tenerlo, ma dichiararlo nel README e nel tree come artefatto di riferimento (costo zero);
2. spostarlo in `samples/fifa15/` con generazione documentata, togliendolo dal percorso di build
   di default;
3. toglierlo dal versionamento e generare un `.dol` sintetico in CI (`tools/generate_test_dol.py`
   esiste già) per far esistere il target.
La (3) è la più pulita e non richiede asset protetti.

### C19 — ~30 script Python one-off nella root

File come `check_free.py`, `disasm_d1bc.py`, `find_wpad_all.py`, `trace_vinit.py` sono script di
indagine su indirizzi specifici di FIFA 15. **Modifica:** spostarli in `tools/scratch/` (o
`tools/fifa15/`) con un README di una riga ("script di indagine, non parte della toolchain").
Nessuna cancellazione: la storia è utile, il disordine no.

### C20 — CI: compilare anche il percorso AOT

`.github/workflows/windows-build.yml` compila `WiiRecomp_Studio` e i test, **non**
`Game_Native`. **Modifica:** aggiungere un job che generi `recompiled_game.cpp` da un `.dol`
sintetico (`tools/generate_test_dol.py`) e compili `Game_Native`: è la prova, eseguibile da
chiunque, che il percorso AOT è reale e non solo descritto.

### C21 — Nome del prodotto

"Wii Native Windows Porting System" contiene già tre affermazioni discutibili ("native",
"porting", "system"). Vedi D1.

---

## 7. Ordine di applicazione consigliato (4 PR, nessuna dipendenza circolare)

| PR | Contenuto | Voci | Rischio | Effetto sulla discussione |
| :--- | :--- | :--- | :--- | :--- |
| 1 | Onestà terminologica del README | C1, C2, C3, C6, C7, C8 | nullo (solo doc) | chiude il 90% delle obiezioni |
| 2 | Precisione tecnica e claim | C4, C5, C9, C10, C11 | nullo | elimina le frasi citate come "marketing" |
| 3 | Documenti | C12, C13, C14 | nullo | dà a chi vuole contestare nel merito qualcosa da leggere |
| 4 | TRACKING + igiene | C15, C16, C17, C18, C19, C20 | medio (build/CI) | toglie gli appigli "sloppy" |

**Checklist di verifica per ogni PR**

- [ ] nessuna frase afferma qualcosa di non verificabile aprendo `include/` o `src/`;
- [ ] ogni riferimento a file include il percorso esatto (e il simbolo, non solo il file);
- [ ] `python3 tools/tracking_to_md.py` non produce diff se il JSON non è cambiato;
- [ ] i link interni del README (`#-nativo-ricompilato-...`) risolvono;
- [ ] se si tocca il generatore, `Game_Native` compila su `windows-latest`;
- [ ] i claim numerici (7.282 funzioni, 1.520 dispatch, 78.498 accessi) sono ricalcolabili con
      i comandi indicati in C10 — meglio riportarli come "nel file di riferimento" che come verità
      assolute.

---

## 8. Decisioni che spettano al maintainer

**D1 — Titolo e identità.** Tenere "Wii Native Windows Porting System" (e correggere solo il
corpo) oppure passare a un nome che non contenga "native"/"porting"? La prima è più rapida, la
seconda chiude il tema alla radice. *Consiglio: titolo descrittivo + banner di stato.*

**D2 — Licenza.** Senza `LICENSE`, la frase "questo progetto è rilasciato" non ha contenuto.
Serve una scelta esplicita (MIT/Apache-2.0/GPL-3.0 o "tutti i diritti riservati"). Attenzione:
se il lifter incorpora tabelle derivate da documentazione hardware, va verificata la
compatibilità.

**D3 — `recompiled_game.cpp` da 19 MB.** Versionato come riferimento, spostato in `samples/`, o
rimosso e rigenerato in CI da un DOL sintetico?

**D4 — Trasparenza sullo sviluppo.** La domanda "è AI slop?" è già pubblica. Va deciso *se* e
*come* rispondere nella FAQ (C8). Non è una questione tecnica: qualunque risposta coerente con i
fatti è accettabile, l'assenza di risposta no.

**D5 — Ampiezza dello scope dichiarato.** Il README promette "compatibilità con tutti i giochi
Wii senza eccezioni" nella spec (§2) e "porting system" nel titolo, ma i dati dicono un titolo.
Allineare la promessa a un obiettivo dichiarato ("target: giochi RVL SDK, roadmap GPU") è la
modifica con il miglior rapporto costo/credibilità.

---

## 9. Cosa **non** propongo di fare

* **Non** toccare la logica del runtime o del lifter: la discussione non riguarda i bug ma le
  parole. Mescolare correzioni di codice e riscritture di documentazione renderebbe le PR
  non verificabili.
* **Non** dichiarare una percentuale di compatibilità: non esistono dati per farlo (07.051 `todo`).
* **Non** scrivere nella FAQ che "la GPU sarà nativa": oggi non c'è un backend GX su GPU, e una
  promessa in più è esattamente ciò che ha innescato il thread.
* **Non** rispondere al thread con un elenco di funzionalità: la risposta più efficace è un link
  alla sezione "Che cosa viene eseguito davvero" con la tabella e i percorsi dei file.

---

## Appendice — Indice delle evidenze citate

| Riferimento | Cosa dimostra |
| :--- | :--- |
| `include/ppc_lifter.hpp` | lifter AOT: CFG → C++, register file esplicito (`ctx->r`) |
| `include/ppc_jit_x64.hpp` | JIT x86-64, SSE (`:287-304`), chaining a blocchi |
| `include/wii_runtime.hpp:600-660` | `Read32`/`Write32`: range check, MMIO, `byteswap` |
| `include/wii_runtime.hpp:1760-1850` | `DispatchIndirectBranch` → dispatch table → fallback JIT |
| `include/gx_fifo.hpp:502-560`, `:2368`, `:3069` | worker pool del rasterizer software, `WritePixelEFB`, `RasterizeTriSlice` (GX su CPU) |
| `include/native_renderer_d3d12.hpp:18,329,353,460,474` | shader TEV non collegato; pipeline XFB; present |
| `include/ios_ipc.hpp:1944-1955` | device IOS mappati in HLE (nessun ARM) |
| `src/runtime/native_main.cpp:247` | audio a 32 kHz |
| `src/runtime/standalone_entry.cpp:295-330` | 33 hook/bypass nel percorso JIT standalone |
| `src/recompiler/main.cpp`, `recompiled_game.cpp` | 7.282 funzioni, 1.520 `DispatchIndirectBranch`, 78.498 accessi a memoria, 1 pre-hook |
| `CMakeLists.txt:25-71` | due target distinti: `Game_Native` (AOT) e `WiiRuntimeStub` (JIT) |
| `src/gui/main_gui.cpp:166-168,401,413` | la GUI pubblicizza il 2-click JIT come flusso principale |
| `anywii-tracking.json` + `tools/tracking_to_md.py` + `.github/workflows/tracking.yml` | TRACKING.md è generato e verificato in CI |
| assenza di `LICENSE` | claim di licenza senza base |
