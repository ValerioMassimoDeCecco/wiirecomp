# Wii Native Windows Porting System (WiiRecomp)

> **Stato: sperimentale.** WiiRecomp traduce il codice macchina PowerPC 750CL di un eseguibile
> Wii (`.dol`) in C++ e lo esegue su Windows dentro un runtime che reimplementa memoria, GPU,
> audio, IOS e input. Le istruzioni del gioco girano come codice x86-64 nativo: non c'è un
> emulatore di istruzioni PowerPC nel percorso caldo. **GPU, DSP audio e IOS non sono nativi**:
> sono reimplementati ad alto livello (HLE) o emulati in software
> ([Che cosa viene eseguito davvero](#-che-cosa-viene-eseguito-davvero)).
> Un solo titolo commerciale (FIFA 15) è stato portato fino al gameplay; il percorso usato
> dall'utente finale ("Converti in EXE Windows", senza compilatore) è un **runtime JIT**, non una
> ricompilazione statica. Limiti: [Limiti noti](#-limiti-noti) ·
> [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).

Obiettivo dichiarato: giochi basati su RVL SDK; il supporto è oggi limitato al titolo di riferimento.

Il progetto include anche **WiiRecomp Studio**, un'interfaccia grafica desktop moderna per Windows con supporto Drag & Drop e console delle operazioni in tempo reale.

**Progress:** [TRACKING.md](TRACKING.md)

---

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
mixer AX, non il codice ricompilato: il profilo espone questi costi in `gxProc`, `gxRast` e
`gxTex`.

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

---

## 🌟 Caratteristiche Principali

* **Esecuzione CPU senza emulazione di istruzioni (AOT):** il bytecode PowerPC 750CL viene
  disassemblato, analizzato per flussi di controllo (CFG) e tradotto in C++ compilato da MSVC.
  Il codice generato opera su un register file esplicito (`PPCContext`: `r0-r31`, `f0-f31`,
  `cr`, `lr`, `ctr`, `xer`, `gqr0-7`) e su memoria big-endian accessibile tramite
  `g_Memory.Read32`/`Write32`; il costo per accesso (controllo di range, intercetto MMIO,
  `byteswap`) è il prezzo pagato per avere un modello di memoria fedele al guest. Non è
  "zero overhead": è **nessuna emulazione della CPU**, con overhead misurabile su memoria e
  dispatch dei salti indiretti. I numeri reali sono nel profiler (`[PROF]`, vedi
  [Come verificare da soli](#-come-verificare-da-soli)).
* **Interfaccia Grafica Dedicata (WiiRecomp Studio):**
  * Selezione del file `.dol` con esplora file o **Drag & Drop** diretto nella finestra.
  * Console di logging streaming in tempo reale integrata con visualizzazione a colori e avanzamento dettagliato.
  * Pipeline automatizzata completa: ricompilazione statica, setup dell'ambiente, build MSVC e pulsante di avvio immediato a 1 clic.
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
* **Sottosistemi Hardware Wii Emulati & Bypass:**
  * **Memory Management:** Spazio di memoria continuo per MEM1 (24 MB fisici estendibili fino a 128 MB) e MEM2 (64 MB).
  * **Video Interface & I2C Bypass:** Emulazione dei registri video e bypass dei loop di bit-banging I2C verso gli encoder TV.
  * **Bootstrap & Subsys:** Bypass automatico delle routine di unwinding frame GCC e threading LWP non native su Windows.
  * **Audio: mixer DSP/AX in software (HLE) + uscita XAudio2.** Il microcodice DSP non viene
    eseguito: la lista comandi AX viene interpretata in C++ in ordine (SETUP/dpop, voci in lista
    collegata con mixer_control e rampe di volume, filtri LPF e biquad IIR, bus aux e surround,
    compressore, voci remote Wiimote; sorgenti DSP-ADPCM / PCM8 / PCM16) e il buffer AI (formato
    R,L) viene suonato tramite XAudio2. Il device host è aperto a **48 kHz**: i flussi AI a
    32 kHz (bit AIDFR di AI_CONTROL) vengono ricampionati in lineare, con volume AI applicato.
    Il DMA ARAM (`0xCC005020..2A`, ARAM = MEM2) è emulato con interrupt ARINT (03.021–03.024,
    `done` in TRACKING.md; test in `tests/test_audio_ax.cpp`). Limiti residui: layout PB delle
    vecchie versioni ucode non rilevato automaticamente, ricampionamento polifase assente
    (fallback lineare), ITD non implementato.
  * **Controlli (XInput & Mouse IR):** Mappatura immediata per controller Xbox e puntatore IR del telecomando Wii pilotabile via mouse.

---

## 🏗️ Struttura del Repository

```
wiirecomp/
├── include/
│   ├── wii_types.hpp             # Registri CPU PowerPC (r0-r31, f0-f31, gqr0-gqr7, cr, lr, ctr, xer)
│   ├── ppc_bitops.hpp            # Istruzioni bitfield e maschere PowerPC (rlwinm, rlwimi, rlwnm)
│   ├── ppc_lifter.hpp            # Analizzatore CFG e Traduttore AOT da bytecode Broadway a C++
│   ├── ppc_jit_x64.hpp           # JIT x86-64 dei blocchi PowerPC (fallback dei salti indiretti, runtime 2-click)
│   ├── dol_loader.hpp            # Parser del formato eseguibile Nintendo (.DOL)
│   ├── rel_loader.hpp            # Parser e linker a runtime per moduli rilocabili (.REL)
│   ├── rel_runtime.hpp           # Runtime dei moduli REL/RSO caricati a runtime
│   ├── rso_loader.hpp            # Loader moduli RSO (relocazioni + symbol table)
│   ├── gx_fifo.hpp               # CP/GX FIFO, XF/TEV/texture e rasterizer software su CPU
│   ├── ios_ipc.hpp               # Gestore richieste IPC verso Starlet/IOS (/dev/di, /dev/fs)
│   ├── iso_fs_reader.hpp         # Virtual File System (VFS) e parser delle immagini disco Wii
│   ├── wbfs_reader.hpp           # Lettore di immagini disco .wbfs
│   ├── symbol_map_importer.hpp   # Importatore mappe di simboli (.map da Ghidra, IDA Pro, Dolphin)
│   ├── libogc_resolver.hpp       # Riconoscimento delle funzioni libogc per firma
│   ├── libogc_signatures.hpp     # Firme di riferimento delle funzioni libogc
│   ├── mod_engine.hpp            # Sistema di hooking C++ per patch a runtime, ultrawide e modding
│   ├── config_manager.hpp        # Gestione configurazione runtime (config.ini)
│   ├── native_renderer_d3d12.hpp # Presentazione DirectX 12 dell'XFB (quad fullscreen YUYV->RGBA); shader TEV non collegato
│   ├── audio_xaudio2.hpp         # Uscita audio XAudio2 a 48 kHz (ricampionamento AI 32/48 kHz)
│   ├── input_manager.hpp         # Mappatura controller XInput e puntatore mouse IR
│   ├── wiipack.hpp               # Payload .dol incorporato nell'exe della conversione 2-click
│   └── wii_runtime.hpp           # Memory Manager globale (MEM1, MEM2, MMIO e Dispatch Table)
├── src/
│   ├── gui/
│   │   └── main_gui.cpp          # Interfaccia grafica desktop Windows (WiiRecomp Studio)
│   ├── recompiler/
│   │   └── main.cpp              # Tool CLI per la ricompilazione statica AOT (.DOL -> C++)
│   └── runtime/
│       ├── native_main.cpp       # Entry point nativo Windows (WinMain) e thread di rendering D3D12
│       └── standalone_entry.cpp  # Runtime JIT standalone della conversione 2-click
├── tools/
│   ├── disasm.py                 # Disassemblatore rapido per istruzioni e funzioni PowerPC
│   ├── check_win.py              # Script di diagnostica finestre e thread
│   ├── test_emu.py               # Framework per il test di emulazione istruzioni PPC
│   ├── trace_fn.py               # Utilità di tracing chiamate di funzione
│   ├── tracking_to_md.py         # Genera TRACKING.md da anywii-tracking.json
│   ├── generate_test_dol.py      # Generatore sintetico di file .DOL di test
│   └── scratch/                  # Script di indagine one-off, fuori dalla toolchain
├── tests/                        # Test CTest (REL loader, Wiimote feedback, WiiPack, JIT+GX, AX audio, IOS di sistema)
├── docs/                         # Specifica, modello di esecuzione, compatibilità, evidence/
├── CMakeLists.txt                # Configurazione di build CMake per MSVC / Visual Studio 2022
├── config.ini                    # Configurazione grafica e controlli (risoluzione, VSync, fullscreen)
├── .gitignore                    # Regole di esclusione file compilati, binari e log
├── recompiled_game.cpp           # Artefatto generato (19 MB, da FIFA 15): non è codice scritto a mano
└── README.md                     # Documentazione ufficiale del progetto
```

---

## 🛠️ Requisiti di Sistema e Compilazione

### Prerequisiti
* **Sistema Operativo:** Windows 10 o Windows 11 (64-bit).
* **IDE / Compilatore:** Visual Studio 2022 (Community, Professional o Enterprise) con carico di lavoro *Sviluppo di applicazioni desktop con C++*.
* **Build System:** CMake 3.20 o superiore.
* **Grafica:** Scheda video con supporto per DirectX 12 (Direct3D 12 Feature Level 11_0 o superiore).

### Configurazione del Progetto con CMake
Apri un terminale (Prompt dei comandi o PowerShell) nella cartella root del progetto:

```powershell
cmake -B build -G "Visual Studio 17 2022" -A x64
```

### Compilazione di Tutti i Target
Per compilare la toolchain, la GUI e l'eseguibile di gioco in configurazione **Release**:

```powershell
cmake --build build --config Release
```

Al termine della compilazione, nella directory `build/Release/` troverai:

1. `WiiRecomp_Studio.exe`: interfaccia grafica (contiene già lo stub incorporato).
2. `wiirecomp.exe`: CLI del ricompilatore statico (`.dol` → C++).
3. `WiiRuntimeStub.exe`: runtime standalone **JIT** usato dalla conversione 2-click.
4. `Game_Native.exe`: eseguibile del gioco **ricompilato in C++** (percorso A, richiede MSVC).

`Game_Native.exe` esiste solo se `recompiled_game.cpp` è presente e viene generato per il `.dol`
in uso: un file generato da un altro gioco contiene funzioni e hook che non esistono in questo.

---

## 🖥️ Utilizzo dell'Interfaccia Grafica: WiiRecomp Studio

**WiiRecomp Studio** è progettato per semplificare l'intero processo di conversione da file `.dol` a file `.exe`:

1. Avvia `build/Release/WiiRecomp_Studio.exe`.
2. Trascina un file `.dol` all'interno della finestra oppure clicca sul pulsante **"Sfoglia..."**.
3. Clicca su **"Avvia Ricompilazione e Build"**:
   - Il sistema esegue la traduzione statica da PowerPC a C++.
   - Il sistema richiama il compilatore MSVC per generare il binario nativo Windows.
   - Tutti i passaggi e l'output della compilazione appaiono in tempo reale nel box console inferiore.
4. Una volta completata la procedura, clicca sul pulsante **"Avvia Gioco Ricompilato"** per eseguire direttamente il gioco.

Il pulsante **"Converti in EXE Windows"** è invece il percorso B descritto in *🛤️ Due percorsi di
esecuzione*: produce un singolo `.exe` con stub JIT e payload `.dol` incorporato, senza MSVC.

---

## 💻 Utilizzo da Riga di Comando (CLI)

Se preferisci utilizzare gli strumenti da riga di comando o integrarli in script automatizzati:

### 1. Traduzione del file .DOL in codice C++
```powershell
.\build\Release\wiirecomp.exe percorso\del\gioco.dol recompiled_game.cpp
```

*Opzionale:* se disponi di un file di mappa dei simboli:
```powershell
.\build\Release\wiirecomp.exe percorso\del\gioco.dol recompiled_game.cpp --symbols simboli.map
```

### 2. Copia del file DOL per le sezioni statiche
```powershell
Copy-Item percorso\del\gioco.dol build\Release\boot.dol -Force
```

### 3. Compilazione dell'Eseguibile Nativo
```powershell
cmake --build build --config Release --target Game_Native
```

### 4. Esecuzione
```powershell
.\build\Release\Game_Native.exe
```

---

## ⚙️ Configurazione Runtime (`config.ini`)

Il file `config.ini` permette di personalizzare l'esperienza di esecuzione:

```ini
[Graphics]
WindowWidth=1920
WindowHeight=1080
Fullscreen=false
VSync=true
FPSUncap=false

[Audio]
Volume=1.0

[Input]
MouseSensitivity=1.0
InvertPitch=false
```

---

## 📄 Note Legali e Licenza

Questo progetto è pubblicato per scopi di ricerca e preservazione software. Il repository
contiene esclusivamente il sorgente del ricompilatore e del runtime: nessun binario, firmware,
chiave o risorsa coperta da copyright Nintendo o di terzi. Per eseguirlo servono una copia
legittima del gioco e l'immagine disco originale. La licenza del codice non è ancora stata
scelta: sarà indicata in un file `LICENSE`.

---

## 🚩 Limiti noti

* **Un titolo di riferimento.** FIFA 15 è l'unico gioco portato fino al gameplay; non esiste
  ancora una lista di compatibilità (voce 07.051, `todo`).
* **GPU emulata su CPU.** Non c'è un backend GX su Direct3D 12/Vulkan: la rasterizzazione è
  software (`gx_fifo.hpp`). È il collo di bottiglia principale.
* **Hook libogc non agganciati sul titolo di riferimento:** `[HOOKS] Funzioni libogc
  riconosciute: 0/41` sul log di FIFA 15 (RVL SDK). Il resolver funziona ma le firme di
  riferimento provengono da un'altra toolchain (X004, `wip`).
* **Audio AX non verificato su titolo:** filtri AX/IIR, surround, ARAM DMA e uscita host a
  48 kHz sono implementati e testati su PB sintetici (03.021–03.024 `done`), ma nel log di
  FIFA 15 non compaiono voci AX: su quel titolo la via AX resta non esercitata.
* **Eccezioni e cache parziali:** FPU-unavailable, alignment e la maggior parte delle
  program exception non vengono sollevate; `dcbf`/`dcbst`/`dcbt` sono NOP e la locked cache
  manca (01.007, 01.008 `wip`). Le flag di eccezione FPSCR non sono modellate.
* **VI:** il formato TV (VI_DCR) seleziona refresh (PAL 50 Hz / NTSC 60 Hz), linee del
  fascio e altezza XFB (576/480); TFBL/BFBL sono decodificati separatamente e in
  interlacciato con buffer di campo distinti i campi sono presentati a metà frame
  (solo le righe del campo corrente); il presenter D3D12 applica il letterbox
  all'aspect di configurazione (04.031 `done`).
* **Rete e SD con limiti:** i socket SO, l'avvio KD e la configurazione NCD
  (`/dev/net/ncd/manage`, persistita in `nand/shared2/sys/net/02/config.dat`) passano a
  Winsock host e `/dev/sdio` usa un'immagine `sd.img` locale; per la posta e i download
  WiiConnect24 sono implementati la macchina a stati dell'account e i percorsi di
  errore WC24 (i server sono spenti dal 2013). Lo stack USB espone una tastiera HID virtuale su `/dev/usb/oh0` e
  `/dev/usb/hid` (report dalla tastiera host), mentre `/dev/usb/ven` enumera correttamente
  zero device: i device USB host reali (strumenti, Wii Speak, storage) non sono
  collegati (05.036, 05.038 `wip`). MotionPlus, accelerometro (inclinazione/shake
  sintetici da mouse e stick) e accelerometro Nunchuk sono implementati (06.042–06.045 `done`).
* **NAND/update partition non supportati:** nessuna installazione di titoli o canali
  (X003); i salvataggi vanno nella cartella locale `nand/`. I parser lato host coprono
  archivi ARC/U8, texture TPL, directory BRRES e i contenuti TEX0/MDL0 (header,
  proprietà, sezioni, materiali, oggetti), BRLYT (sezioni e albero di pane) e i
  chunk di animazione CHR0/CLR0/PAT0/SRT0/SHP0/VIS0/SCN0 (header, entry e tracce
  chiave) e i corpi materiali BRLYT completi (bitfield mat1: texture map, SRT,
  texgen, channel control, swap table, stadi TEV/indiretti, alpha compare, blend);
  resta fuori solo la scrittura/autoring di questi formati (04.032, 04.033 `wip`).
* **Nessuna suite di regressione per sottosistema:** esistono harness (`tools/test_emu.py`,
  `test_ctest` su REL/Wiimote/WiiPack/JIT-GX) ma non una suite homebrew completa (07.050 `wip`).

Dettaglio per voce, con evidenze nel codice: [TRACKING.md](TRACKING.md).

## ❓ FAQ

**"Quindi è nativo o no?"**
Il codice del gioco sì: viene ricompilato in C++ e compilato in un binario x86-64 che esegue le
sue istruzioni senza un emulatore di CPU. La piattaforma no: GPU, audio e IOS sono reimplementati
(HLE/software). "Nativo" senza qualificare *cosa* è ambiguo, e nella documentazione di questo
progetto si usa solo con il significato della tabella in
[⚖️ "Nativo", "ricompilato", "emulato"](#-nativo-ricompilato-emulato-cosa-significa-in-questo-progetto).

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
Trasparenza sullo sviluppo: sezione in preparazione. La domanda è aperta; la risposta non è
ancora stata scritta.

**"Come faccio a verificare invece di fidarmi?"**
[Come verificare da soli](#-come-verificare-da-soli).

---

## 🔬 Come verificare da soli

Le affermazioni di questo README sono verificabili con tre comandi e un log.

1. **Composizione dell'esecuzione** — lancia `Game_Native.exe` e leggi la riga `[PROF]` ogni
   2 secondi: contiene `steps` (istruzioni eseguite), `jit=`, `int=` (passi JIT vs interprete),
   `comp=` (blocchi compilati), `inv=` (invalidazioni), oltre a `gxProc/gxRast/gxTex/gxCp`.
   Se il codice fosse interamente AOT, `jit=` sarebbe ~0: non lo è (vedi *🛤️ Due percorsi di
   esecuzione* e X001 in TRACKING.md).
2. **Dove sta il tempo** — nella stessa riga, `gxRast` (rasterizer software) e `gxTex` spiegano
   perché la GPU emulata domina: è la prova che il rendering non è nativo.
3. **Hook e sottosistemi** — le righe `[HOOKS]`, `[VI]`, `[BT-HID]`, `[REL]`, `[D3D12]`
   mostrano quali parti sono reimplementate e quali agganciate.

Riproducibilità: `native_runtime.log` **non** è versionato (è in `.gitignore`), quindi i
riferimenti a quel file non sono verificabili da un lettore esterno. Le voci di TRACKING.md
puntano a file e simboli del repository.

---

## 🩺 Risoluzione Problemi

### Schermata piena di rumore colorato (o scura) all'avvio di un `.dol`
Il runtime mostra come immagine la memoria puntata dall'indirizzo XFB. Se quell'indirizzo e' sbagliato si vede "rumore".
Cause tipiche e controlli:

1. **`recompiled_game.cpp` vecchio.** Va rigenerato per *ogni* `.dol` (WiiRecomp Studio lo fa a ogni build, oppure `wiirecomp.exe gioco.dol recompiled_game.cpp`). Un `recompiled_game.cpp` generato da un altro DOL contiene hook per indirizzi che in questo DOL non esistono.
2. **Funzioni libogc non riconosciute.** Il ricompilatore individua per *firma* (non per indirizzo) le funzioni da agganciare e stampa `[LIBOGC] Funzioni libogc riconosciute: N/M`. Se `VIDEO_SetNextFramebuffer` risulta non trovata, il DOL usa una versione di libogc diversa da quella di riferimento. Le firme si rigenerano con `python tools/gen_signatures.py recompiled_game.cpp include/libogc_signatures.hpp` partendo da un `recompiled_game.cpp` generato dal DOL di riferimento.
3. **Console del gioco.** All'avvio vengono stampate le righe `[HOOKS] ...` e `[VI] XFB (...) = 0x...`: indicano quali hook sono attivi e quale framebuffer e' stato registrato. Il log completo e' in `native_runtime.log`.

Il renderer non disegna piu' un XFB non valido (non allineato a 32 byte o fuori dalla RAM): in quel caso si vede solo lo sfondo scuro.
