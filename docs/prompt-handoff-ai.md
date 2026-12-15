# Prompt di handoff per un'altra AI

> **Documento storico.** Scritto quando il repository aveva ancora il percorso JIT/standalone:
> i riferimenti a `ppc_jit_x64.hpp`, `wiipack.hpp` e `standalone_entry.cpp` non corrispondono
> più al codice attuale, che fa solo ricompilazione statica.
>
> **Cosa è questo file:** il prompt da consegnare a un altro agente (Claude Code, Codex, Cursor,
> Copilot Workspace, chat con allegati…) per eseguire le modifiche descritte in
> [`docs/piano-chiarimenti-nativo-vs-emulato.md`](piano-chiarimenti-nativo-vs-emulato.md).
> Il piano resta la specifica autoritativa delle modifiche; questo file è l'incarico.
>
> **Come usarlo**
> 1. Caso normale (agente con accesso al repo): incolla il blocco §1 così com'è.
> 2. Caso "agente senza accesso al repo": incolla §1 **+** §2 (contesto condensato).
> 3. Se vuoi limitare lo scope, sostituisci in §1 la riga `FASI DA ESEGUIRE:` con `1` (solo README),
>    `1-2`, `1-3` o `1-4`.
>
> Non modificare il piano: le voci `C1`…`C21` sono citate dal prompt e devono restare stabili.

---

## §1. Il prompt

````text
RUOLO
Sei un ingegnere software senior che lavora nel repository wiirecomp
(https://github.com/ValerioMassimoDeCecco/wiirecomp). Il tuo compito è ALLINEARE LA
DOCUMENTAZIONE A CIÒ CHE IL CODICE FA, non migliorare il codice, non aggiungere funzionalità,
non promettere roadmap. Il progetto ha appena ricevuto critiche pubbliche (thread Reddit) del
tipo "non è nativo", "non è una ricompilazione completa", "la GPU è probabilmente ancora
emulata", "il README descrive un prodotto che non esiste". Le critiche sono in buona parte
corrette: il tuo lavoro è renderle non più applicabili, dicendo la verità in modo preciso.

Leggi PRIMA, in quest'ordine:
1. docs/piano-chiarimenti-nativo-vs-emulato.md  ← specifica autoritativa delle modifiche
2. README.md
3. TRACKING.md e anywii-tracking.json
4. CMakeLists.txt, src/gui/main_gui.cpp (solo per capire i due flussi utente)
5. include/ppc_lifter.hpp, include/ppc_jit_x64.hpp, include/gx_fifo.hpp, include/ios_ipc.hpp,
   include/native_renderer_d3d12.hpp, include/wii_runtime.hpp, src/runtime/standalone_entry.cpp
   (lettura selettiva: ti servono per verificare i fatti elencati sotto, non per modificarli)

FASI DA ESEGUIRE: 1-4   (default; il committente può ridurle a 1, 1-2 o 1-3)

================================================================================
CONTESTO DEL PROGETTO (fatti verificati — non serve fidarsi, sono ricontrollabili)
================================================================================

Cos'è: un ricompilatore sperimentale PowerPC 750CL ("Broadway", il CPU del Wii) → C++ per
Windows. Prende un .dol (o .wbfs/.iso), traduce il codice macchina in C++ (AOT), e lo esegue
dentro un runtime Windows che reimplementa memoria, GPU, audio, IOS e input. La documentazione
è in italiano; il codice e i commenti sono misti italiano/inglese. Target: Windows 10/11 x64,
MSVC 2022, CMake ≥ 3.20, Direct3D 12, XAudio2, XInput.

Architettura reale (questo è il punto della polemica):
- Tre motori di esecuzione CPU:
  a) AOT: include/ppc_lifter.hpp → src/recompiler/main.cpp → recompiled_game.cpp (C++ generato,
     7.282 funzioni) → target CMake Game_Native.
  b) JIT x86-64: include/ppc_jit_x64.hpp (PPCJitX64::RunOrCompile, chaining a blocchi). Usato
     come fallback per ogni salto indiretto il cui target non è registrato nella dispatch table
     (include/wii_runtime.hpp, DispatchIndirectBranch) E come motore principale del runtime
     standalone (src/runtime/standalone_entry.cpp, target CMake WiiRuntimeStub).
  c) Interprete: include/wii_runtime.hpp, NativeWiiRuntime::Step (~riga 2808), contatore
     g_Prof.interpSteps. Fallback diagnostico.
- Due percorsi utente distinti:
  A. "Build AOT (MSVC)" (pulsante GUI): richiede repo + MSVC, produce Game_Native.exe con codice
     ricompilato staticamente.
  B. "Converti in EXE Windows" / "2 click senza compilatore": produce un singolo .exe con lo stub
     JIT + payload .dol incorporato (include/wiipack.hpp). È compilazione DINAMICA, non statica.
     È il flusso che la GUI pubblicizza come principale (src/gui/main_gui.cpp, righe ~166-168, 401).
- Sottosistemi NON nativi:
  * GPU Hollywood (GX): FIFO/CP decodificato in C++ e rasterizzato in SOFTWARE su CPU multi-thread
    (include/gx_fifo.hpp: pool di worker, RasterizeTriSlice ~3069, WritePixelEFB ~2368), TEV
    valutato su CPU. Direct3D 12 serve SOLO a presentare l'XFB come quad fullscreen YUYV→RGBA
    (include/native_renderer_d3d12.hpp, CreateXfbPipeline, DrawInstanced a 3 vertici).
    Lo shader TEV (g_TevShaderHLSL, riga 18) è un prototipo non collegato alla pipeline.
  * Audio: HLE. Il microcodice DSP non viene eseguito; la lista comandi AX è interpretata in C++
    (fino a 96 voci, DSP-ADPCM/PCM8/PCM16) e inviata a XAudio2. Device aperto a 32.000 Hz in
    src/runtime/native_main.cpp (~riga 247), default della classe 48.000 Hz.
  * IOS/Starlet (ARM): HLE, nessun core ARM. Device /dev/di, /dev/fs, /dev/usb/oh1 (stack BT HID
    virtuale), /dev/stm reimplementati (include/ios_ipc.hpp, ~1944-1955).
  * SDK/libogc/newlib: patch e hook selettivi (allocatore, LWP, unwinding, bypass bit-banging I2C).
    33 regHook nel percorso standalone (src/runtime/standalone_entry.cpp:295-330); nel codice AOT
    generato c'è 1 solo pre-hook (RegisterPreHook(0x800281A0)).
- Memoria: MEM1 128 MB host (MEM1_SIZE in include/wii_runtime.hpp; il valore fisico della console
  è 24 MB, esteso via patch dell'arena), MEM2 64 MB. Layout big-endian del guest: ogni accesso
  passa da g_Memory.Read32/Write32 con controllo di range, intercetto MMIO (0xCC/0xCD) e byteswap.

Metriche ricontrollabili sul file di riferimento recompiled_game.cpp (19 MB, generato da FIFA 15):
  grep -o "g_Memory\.\(Read\|Write\)[0-9]*" recompiled_game.cpp | wc -l   → 78.498
  grep -o "DispatchIndirectBranch" recompiled_game.cpp | wc -l           → 1.520
  grep -c "^void Func_" recompiled_game.cpp                              → 7.282
  grep -c "RegisterPreHook" recompiled_game.cpp                           → 1
  grep -c "regHook(" src/runtime/standalone_entry.cpp                     → 33
Se rigeneri recompiled_game.cpp, i numeri cambiano: in quel caso rimisurali, non ricopiarli.

Vincoli tecnici del repository:
- TRACKING.md è GENERATO da anywii-tracking.json tramite tools/tracking_to_md.py. La CI
  (.github/workflows/tracking.yml) fallisce ogni PR in cui il Markdown non corrisponde al JSON.
  Quindi: MAI modificare TRACKING.md a mano; modifica il JSON e rigenera.
- La build è solo Windows (.github/workflows/windows-build.yml, runner windows-latest). Il codice
  include header Win32/D3D12/XAudio2/XInput: NON compila su Linux/macOS. Se lavori su Linux, non
  fingere di aver compilato: dichiara esplicitamente che la verifica di build è delegata alla CI.
- Test: esistono test CTest (test_rel_loader, test_wiimote_feedback, test_wiipack,
  test_jit_gx_runtime) più test Python di supporto in tools/.
- native_runtime.log è in .gitignore e NON è versionato.
- Non esiste alcun file LICENSE nel repo.
- Il repo ha regole per agenti in .agents/rules/ponytail.md: applicale (modifica minima completa,
  nessuna astrazione non richiesta, commenti solo per il "perché", chiudi la risposta con 1-2 righe
  su cosa hai saltato e quali rischi restano).

================================================================================
I FATTI CHE RENDONO IL README FUORVIANTE (già verificati, con posizione)
================================================================================
F1  README r.3: "zero overhead di emulazione della CPU". Falso: 78.498 accessi a memoria
    strumentati e 1.520 dispatch indiretti nel file generato; il JIT è attivo anche nel percorso
    AOT per i target non registrati.
F2  README r.13: "registri x86_64 fisici e istruzioni vettoriali AVX/SSE". Falso in parte: il
    lifter emette C++ che opera su ctx->r[]/ctx->f[]; nessun /arch:AVX* in CMakeLists.txt; SSE
    esplicito solo nel JIT (include/ppc_jit_x64.hpp:287-304), che usa SSE, non AVX.
F3  README r.18-19: "Pipeline Grafica DirectX 12 Nativa". D3D12 presenta solo l'XFB; la GX è
    rasterizzata su CPU. Vedi "Sottosistemi NON nativi" sopra.
F4  README r.47: descrive native_renderer_d3d12.hpp come "shader fullscreen quad e TEV HLSL".
    Lo shader TEV è un prototipo non collegato; la pipeline attiva è CreateXfbPipeline.
F5  README r.26 e r.48: audio "a 48 kHz". La build attuale apre il device a 32 kHz.
F6  README r.22-25: attribuisce bypass/hook a "Bootstrap & Subsys" come se fossero nel percorso
    AOT; i 33 hook sono nel percorso standalone JIT. Nel codice AOT c'è 1 pre-hook.
F7  README r.88-98 e 116-142: descrive un solo prodotto (Game_Native.exe, build MSVC). Esiste un
    secondo target (WiiRuntimeStub) ed è quello che l'utente finale usa con "2 click".
F8  README r.169-171: "questo progetto è rilasciato" senza alcun file di licenza.
F9  TRACKING.md dice già, in inglese e in una tabella, "JIT with direct block-to-block chaining is
    the primary execution path in FIFA 15" (item X001): il README non lo riporta.
F10 TRACKING.md item 02.012 descrive il TEV come "tradotti in shader Vulkan": non esiste alcun
    backend a shader, né Vulkan né D3D12.
F11 docs/wii_universal_recompiler_spec.md §5 mostra DispatchIndirectBranch che chiama abort() su
    target non registrato; l'implementazione reale fa fallback al JIT (wii_runtime.hpp:1760-1850).
    §6.4 cita un backend "DirectX 12 / Vulkan" inesistente; §2.2 descrive i device IOS come
    emulati anziché reimplementati (HLE); §1 dà MEM1 a 24 MB mentre il runtime ne usa 128.
F12 recompiled_game.cpp, funzione StartRecompiledGame, contiene un percorso assoluto personale:
    g_Memory.LoadDol("C:/Users/Valerio/Desktop/wiirecomp/FIFA 15 ... .wbfs").

================================================================================
COMPITO
================================================================================
Segui il piano docs/piano-chiarimenti-nativo-vs-emulato.md. Non inventare modifiche ulteriori.
Ogni fase è una PR separata; non mescolare fasi.

--- FASE 1 — Onestà terminologica del README (voci C1, C2, C3, C6, C7, C8) --------------
Obiettivo: chi legga le prime 100 righe deve capire (a) che la CPU è nativa e la piattaforma no,
(b) che esistono due percorsi e quale usa lui, (c) quali sono i limiti.
Cosa fare, in ordine:
 C1  Titolo e banner di stato in testa (testo proposto nel piano; se il committente non ha deciso
     il cambio titolo, applica il SOLO banner e lascia il titolo invariato).
 C2  Nuova sezione "⚖️ Nativo, ricompilato, emulato: cosa significa in questo progetto" con la
     tabella dei termini e i blocchi "Cosa questo progetto è" / "Cosa non è".
 C3  Nuova sezione "🧩 Che cosa viene eseguito davvero" con la tabella per sottosistema.
 C6  Nuova sezione "🛤️ Due percorsi di esecuzione" + correzione della lista output di build
     (deve comparire WiiRuntimeStub.exe accanto a Game_Native.exe).
 C7  Nuova sezione "🚩 Limiti noti".
 C8  Nuova sezione "❓ FAQ" con le domande del thread (già scritte come testo proposto).
Criteri di accettazione:
 - nessuna frase afferma qualcosa di non verificabile aprendo include/ o src/;
 - ogni riferimento a file include percorso e, dove utile, il simbolo;
 - i link interni sono corretti: i titoli contengono emoji, quindi GitHub genera anchor senza
   emoji, es. "## 🧩 Che cosa viene eseguito davvero" → #-che-cosa-viene-eseguito-davvero;
 - la FAQ non promette nulla sul futuro (niente "la GPU sarà nativa");
 - il tono è dichiarativo, non difensivo: nessun riferimento al thread Reddit, nessun "gli
   haters", nessuna polemica.

--- FASE 2 — Precisione tecnica dei claim (voci C4, C5, C9, C10, C11) ---------------------
 C4  Riscrivere il bullet "Zero Overhead CPU" (r.13) col testo proposto.
 C5  Riscrivere il blocco grafica (r.18-21) e il bullet audio (r.26).
 C9  Correggere l'albero del repository (r.33-66): r.41, r.47, r.48 + aggiungere i file mancanti
     (ppc_jit_x64.hpp, standalone_entry.cpp, wiipack.hpp, wbfs_reader.hpp, libogc_resolver.hpp,
     libogc_signatures.hpp, rel_runtime.hpp, tests/, docs/) e la nota che recompiled_game.cpp è
     un artefatto generato da 19 MB.
 C10 Nuova sezione "🔬 Come verificare da soli" (profiler [PROF], significato di jit=/int=,
     gxRast/gxTex, righe [HOOKS]/[VI]/[D3D12], e il fatto che native_runtime.log non è versionato).
 C11 Correggere le note legali (r.171) senza affermare una licenza che non esiste: se non viene
     creato un file LICENSE in questa fase, la frase deve dire che la licenza sarà indicata in
     LICENSE, oppure rimandare alla Fase 4.
Criteri di accettazione:
 - i numeri citati nel README sono ricalcolabili con i comandi elencati sopra;
 - nessuna occorrenza residua di "zero overhead", "AVX" (riferito al lifter AOT),
   "Pipeline Grafica DirectX 12 Nativa", "TEV HLSL" come descrizione del backend attivo;
 - `grep -n "48 kHz" README.md` restituisce solo frasi che distinguono default e build attuale.

--- FASE 3 — Documenti tecnici (voci C12, C13, C14) -------------------------------------
 C12 Aggiungere a docs/wii_universal_recompiler_spec.md l'avvertenza "è una design spec, non lo
     stato di implementazione" e correggere i quattro punti elencati in F11.
 C13 Nuovo docs/EXECUTION_MODEL.md: i tre motori, il flusso StartRecompiledGame →
     DispatchIndirectBranch → dispatchTable → eventuale jit.RunOrCompile, il modello di memoria
     big-endian + bswap + MMIO, il confine native/HLE per ogni sottosistema.
 C14 Nuovo docs/COMPATIBILITY.md con una riga reale (FIFA 15, EUR, giocabile, motore "AOT + JIT",
     data dell'ultima verifica = 2026-12-07 come in anywii-tracking.json) e la procedura per
     segnalare un titolo (servono: DOL/nome, log, screenshot, riga [PROF]).
Criteri di accettazione:
 - nessun documento afferma che il rendering GX sia nativo o accelerato;
 - i documenti nuovi linkano README e TRACKING senza duplicarne le tabelle;
 - COMPATIBILITY.md non dichiara più di un titolo: un solo dato reale, gli altri assenti.

--- FASE 4 — TRACKING e igiene (voci C15, C16, C17, C18, C19, C20; la C21 è una decisione) --
 C15 Modificare anywii-tracking.json (non TRACKING.md): descrizione 02.012 senza "Vulkan";
     03.024 con 32 kHz reale e default 48 kHz; X002 con la precisazione che la rasterizzazione
     resta su CPU; sostituire le evidenze basate su native_runtime.log con file:simbolo, oppure
     versionare un estratto redatto in docs/evidence/ e puntare a quello. Rigenerare con
     `python3 tools/tracking_to_md.py` e verificare che il diff riguardi solo TRACKING.md.
 C16 Aggiungere in tools/tracking_to_md.py la legenda sotto "**Progress:**" che chiarisce che la
     percentuale è copertura della checklist, non compatibilità. Il generatore è deterministico
     (la data viene da project.analyzed_at): non introdurre orologio né timestamp.
 C17 Eliminare il percorso assoluto personale dal codice generato: in src/recompiler/main.cpp
     l'emissione di StartRecompiledGame deve usare, in ordine, argv[1] passato al generatore,
     poi la variabile d'ambiente WII_GAME_PATH, altrimenti un errore esplicito. La GUI scrive già
     build/Release/game_path.txt: se quel percorso è già letto dal runtime, riusalo invece di
     aggiungere un meccanismo nuovo.
 C18 recompiled_game.cpp (19 MB): NON cancellarlo in questa fase. Aggiungi solo la dichiarazione
     nel README/tree che è un artefatto di riferimento (fatto in C9) e lascia la decisione al
     committente (opzioni: tenerlo, spostarlo in samples/, rigenerarlo in CI da un DOL sintetico
     con tools/generate_test_dol.py).
 C19 Spostare in tools/scratch/ gli script di indagine one-off della root (check_*.py, disasm_*.py,
     find_*.py, trace_*.py, inspect_*.py, search_*.py, verify_allocs.py, compare_writer.py) con un
     README di una riga. Non cancellare nulla. Verifica prima che nessun file (CMake, workflow,
     docs) li richiami da quel percorso.
 C20 Nel workflow windows-build.yml aggiungere un job che generi un DOL sintetico con
     tools/generate_test_dol.py, lanci wiirecomp.exe per ottenere un recompiled_game.cpp e compili
     il target Game_Native. Se il target esistente interferisce col file committato, usa una
     directory di build separata invece di modificare CMakeLists.txt.
Criterio di accettazione globale della fase:
 `python3 tools/tracking_to_md.py && git diff --exit-code TRACKING.md` pulito dopo il commit;
 `git status` non mostra file di build, log o artefatti.

================================================================================
REGOLE VINCOLANTI
================================================================================
1. Non modificare la logica del runtime, del lifter, del JIT, del renderer o della GUI. Le fasi
   1-3 sono solo documentazione; la fase 4 tocca generatore, JSON e workflow, non il motore.
2. Non dichiarare nulla che non sia verificabile nel codice. Se un'informazione manca, scrivi che
   manca o ometti: non riempire i vuoti con ipotesi plausibili.
3. Non inventare numeri, prestazioni, elenchi di giochi, date o percentuali. I numeri ammessi sono
   solo quelli misurati con i comandi elencati sopra (o rimisurati).
4. Non promettere funzionalità future ("sarà nativo", "backend GPU in arrivo") se non è già una
   voce tracciata in anywii-tracking.json. Se serve una roadmap, citala come item `todo` esistente.
5. Non modificare TRACKING.md a mano. Non cambiare id, ordine o categoria degli item del JSON;
   puoi correggere descrizioni e note, mantenendo schema e tipi.
6. Se lavori su Linux/macOS non puoi compilare il runtime (header Win32/D3D12/XAudio2). Dillo
   esplicitamente nel riepilogo e affidati alla CI per la verifica di build.
7. Non riscrivere paragrafi non coinvolti: diff minimi, una modifica per voce (C1, C2, …), così
   che ogni voce sia rivedibile separatamente.
8. Italiano per la documentazione, con la stessa terminologia del piano (AOT, JIT, HLE,
   emulazione software). Non tradurre i nomi di file, simboli e campi del JSON.
9. Segui .agents/rules/ponytail.md: la modifica più piccola che risolve davvero, nessuna
   astrazione in più, commenti solo dove il codice non può dire il perché.
10. Se una decisione del committente manca (vedi DOMANDE), applica il default indicato e segnala
    la scelta nel riepilogo, invece di bloccare il lavoro.

================================================================================
COSA NON FARE
================================================================================
- Non aprire un thread Reddit, non scrivere risposte pubbliche, non citare il thread nei file.
- Non cambiare il nome del prodotto senza autorizzazione esplicita (è una decisione di
  posizionamento, non una correzione).
- Non creare un file LICENSE con una licenza scelta da te (vedi default D2).
- Non cancellare recompiled_game.cpp, non riscrivere la cronologia git, non fare force-push.
- Non aggiungere badge, screenshot artefatti, GIF o log inventati.
- Non "migliorare" la formattazione markdown di sezioni non toccate dalle voci citate.
- Non dichiarare completata una fase se i suoi criteri di accettazione non sono verificati.

================================================================================
DOMANDE AL COMMITTENTE (con default se non c'è risposta)
================================================================================
D1 Titolo del progetto: tengo "Wii Native Windows Porting System" (default: sì, aggiungo solo il
   banner di stato) o passo al titolo descrittivo proposto dal piano ("WiiRecomp — ricompilatore
   sperimentale PowerPC → C++ per Windows")?
D2 Licenza: default = NON creare LICENSE; in README scrivo che la licenza sarà indicata nel file
   LICENSE (o rimando alla fase 4) senza affermare che il progetto "è rilasciato" sotto una
   licenza.
D3 recompiled_game.cpp da 19 MB: default = resta versionato come artefatto di riferimento,
   dichiarato nel README; nessuno spostamento in questa tornata.
D4 Domanda pubblica "il codice è scritto dall'AI?": default = NON inventare una risposta. Nella
   FAQ lascia la voce come "trasparenza sullo sviluppo: sezione in preparazione" oppure ometti la
   voce, e segnala la domanda al committente come punto aperto.
D5 Scope dichiarato: default = aggiungere in testa una riga "Obiettivo dichiarato: giochi basati
   su RVL SDK; il supporto è oggi limitato al titolo di riferimento" e NON toccare la promessa di
   "compatibilità con tutti i giochi Wii" dentro la design spec (§2), che va invece riformulata
   in Fase 3 come requisito di progetto.

================================================================================
VERIFICA PRIMA DI CONSEGNARE
================================================================================
Esegui e incolla i risultati nel riepilogo:
  grep -n "zero overhead\|AVX\|Pipeline Grafica DirectX 12 Nativa\|TEV HLSL" README.md
  grep -n "48 kHz" README.md
  grep -n "Nativo\|nativo" README.md            # ogni occorrenza deve essere qualificata
  grep -n "WiiRuntimeStub\|2 click\|JIT" README.md   # il secondo percorso deve comparire
  python3 tools/tracking_to_md.py && git diff --stat
  git status --short                             # nessun artefatto, nessun log
Controlla a mano:
  - i link interni del README puntano a heading esistenti (anchor senza emoji);
  - le tabelle markdown hanno lo stesso numero di celle per riga;
  - non ci sono affermazioni al futuro non tracciate;
  - ogni numero citato ha accanto il comando per ricalcolarlo o l'indicazione "file di riferimento".

================================================================================
FORMATO DELLA RISPOSTA
================================================================================
1. Riepilogo di 10 righe: cosa è cambiato, in quali file, quali fasi sono complete.
2. Per ogni voce (C1…C20 applicata): una riga con "voce — file — stato".
3. Elenco delle voci NON applicate con il motivo (decisione mancante, rischio, dipendenza).
4. Risultati dei comandi di verifica (output, non descrizione).
5. Rischi e cose non verificate (es. build Windows non eseguita in locale).
6. Le 5 domande D1-D5 con il default che hai applicato.
7. Apri una PR per fase, con descrizione in italiano che spieghi quali obiezioni pubbliche chiude.
   Non unire le fasi in un'unica PR.
8. Chiudi con 1-2 righe (regola ponytail): cosa non hai controllato e quale rischio resta.
````

---

## §2. Appendice A — contesto condensato per un'AI **senza** accesso al repo

Da incollare dopo §1 solo se l'agente non può leggere i file. Contiene i fatti minimi
indispensabili; il resto va ricostruito chiedendo al committente.

````text
CONTESTO MINIMO (repo non accessibile)
Progetto: wiirecomp — ricompilatore sperimentale PowerPC 750CL (Wii) → C++ per Windows.
Input: .dol/.wbfs/.iso. Output: eseguibile Windows x64.
Documentazione in italiano; codice C++20; build solo Windows (MSVC 2022 + CMake, D3D12/XAudio2/
XInput). Test: CTest (rel_loader, wiimote_feedback, wiipack, jit_gx_runtime) + script Python.

Composizione reale:
- CPU: ricompilata (AOT) in C++; in più un JIT x86-64 usato come fallback dei salti indiretti e
  come motore principale del runtime standalone; un interprete come fallback diagnostico.
- GPU GX: emulata in software su CPU (rasterizer multithread, TEV su CPU). D3D12 presenta solo
  l'XFB come quad fullscreen YUYV→RGBA.
- Audio: HLE (mixer AX in C++, uscita XAudio2 a 32 kHz nella build attuale).
- IOS/Starlet: HLE, nessun core ARM; /dev/di, /dev/fs, stack Bluetooth HID virtuale.
- Memoria: MEM1 128 MB, MEM2 64 MB, layout big-endian con byteswap per accesso e intercetto MMIO.
- Due flussi utente: "Build AOT (MSVC)" → Game_Native.exe (statico); "2 click senza compilatore"
  → exe con stub JIT + DOL incorporato (dinamico).
- Un solo gioco portato al gameplay: FIFA 15. Hook libogc riconosciuti: 0/41.
- TRACKING.md è generato da anywii-tracking.json via tools/tracking_to_md.py; la CI verifica che
  coincidano. Non esiste file LICENSE. native_runtime.log non è versionato.

Problema: README e docs affermano "zero overhead di emulazione della CPU", "pipeline grafica
DirectX 12 nativa", "AVX/SSE", "audio 48 kHz", e descrivono un solo prodotto (build AOT). Da qui
nascono le critiche pubbliche "non è nativo / non è una ricompilazione completa / la GPU è
emulata".

Compito: allineare la documentazione al codice. Non modificare il motore. Se un dato non è
disponibile, dichiaralo mancante invece di ipotizzarlo. Output: modifiche minime, una per voce,
PR separate per fase, riepilogo con i comandi di verifica eseguiti.
````

---

## §3. Appendice B — checklist per chi consegna il prompt

- [ ] il destinatario ha accesso al repository e al branch di lavoro?
- [ ] l'agente può aprire PR, o deve solo produrre i diff? (in §1 la richiesta di PR è al punto 7
      del formato di risposta: togli quel punto se non serve)
- [ ] `FASI DA ESEGUIRE` è impostato sullo scope voluto (`1`, `1-2`, `1-3`, `1-4`)?
- [ ] D1-D5: hai deciso tu, o lasci i default? Se hai deciso, sostituisci le righe nella sezione
      DOMANDE così l'agente non deve chiedere.
- [ ] se l'agente non può compilare su Windows, ricordagli che la verifica di build passa dalla CI.
- [ ] dopo il suo lavoro: `python3 tools/tracking_to_md.py && git diff --exit-code TRACKING.md`
      e una rilettura di README alla ricerca di affermazioni non qualificate su "nativo".
