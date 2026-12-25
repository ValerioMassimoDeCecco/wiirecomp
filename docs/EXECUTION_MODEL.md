# Modello di esecuzione

Come il runtime esegue il codice del gioco, dove finisce il codice ricompilato e dove inizia la
reimplementazione della piattaforma. La composizione per sottosistema è riassunta in
[README → What actually runs](../README.md#-what-actually-runs);
lo stato delle voci è in [TRACKING.md](../TRACKING.md). Questo documento non duplica né l'una
né l'altro: descrive solo il flusso.

## 1. Due motori CPU

| Motore | Implementazione | Quando entra in gioco |
| :--- | :--- | :--- |
| **AOT** | `include/ppc_lifter.hpp` → `src/recompiler/main.cpp` → `recompiled_game.cpp` (target CMake `Game_Native`) | Codice generato offline, una funzione C++ per ogni funzione PowerPC |
| **Interprete** | `include/wii_runtime.hpp`, `NativeWiiRuntime::Step` | Fallback per i salti indiretti il cui target non è registrato nella dispatch table; contatore `g_Prof.interpSteps` |

Non esiste un compilatore dinamico: nessuna istruzione PowerPC viene tradotta mentre il gioco gira.

## 2. Flusso di controllo (`Game_Native.exe` su Windows, `Game_Native` su Linux)

1. `StartRecompiledGame` (emesso dal generatore in `src/recompiler/main.cpp`) carica il `.dol`
   e chiama `InitializeGameDispatchTable()`: ogni funzione generata viene registrata nella
   dispatch table all'indice `(addr & 0x017FFFFF) >> 2`.
2. La funzione di ingresso entra nel codice C++ generato. I salti diretti sono chiamate dirette;
   i branch indiretti (`bctr`, `bctrl`, `blr` verso target non statico) passano da
   `g_Memory.DispatchIndirectBranch` (`include/wii_runtime.hpp`).
3. `DispatchIndirectBranch` cerca il target nella tabella. Se è registrato, lo chiama; altrimenti
   esegue il loop dell'interprete (`NativeWiiRuntime::Step`) finché il controllo non torna a un
   indirizzo registrato o il gioco termina.
4. Il profilo `[PROF]` mostra `int=` per i passi eseguiti dall'interprete di fallback; i campi
   `jit=` e `comp=` restano a zero perché non esiste un motore dinamico.

## 3. Modello di memoria

- Il guest è big-endian; l'host è little-endian. Ogni accesso passa da `Read16/Read32/Write*`
  in `include/wii_runtime.hpp`, che applicano `_byteswap_*` sul valore.
- MEM1 è allocata come buffer host da `MEM1_SIZE` (128 MB) e MEM2 da `MEM2_SIZE` (64 MB);
  l'arena libogc viene spostata oltre i 24 MB fisici via patch delle variabili SDA.
- Gli indirizzi `0xCC......` (legacy) e `0xCD......` (Hollywood) non sono memoria: vengono
  intercettati e instradati ai gestori MMIO (GX, PE, VI, IPC, DSP, AI).
- `recompiled_game.cpp` esprime gli accessi come `g_Memory.Read32`/`Write32`: il controllo di
  range, l'intercetto MMIO e il byteswap sono il costo per un modello di memoria fedele.

## 4. Confine native/HLE

- **Nativo**: il codice macchina del gioco (AOT) e la CPU host che lo esegue.
- **Emulazione software**: GPU Hollywood (GX) — FIFO/CP in C++, rasterizer multithread su CPU,
  TEV valutato su CPU (`include/gx_fifo.hpp`).
- **HLE**: IOS/Starlet (`include/ios_ipc.hpp`), DSP/AX (`ProcessAxCommandList`), device
  `/dev/di`, `/dev/fs`, `/dev/usb/oh1`, `/dev/stm`.
- **Solo presentazione**: `include/native_renderer_d3d12.hpp` (Windows) e
  `include/native_renderer_sdl.hpp` (Linux) convertono l'XFB YUYV in RGBA e lo disegnano come quad
  fullscreen; non ricevono display list GX.

## 5. Chi chiama chi

**GX.** Il codice del gioco scrive comandi su `WGPIPE` (`0xCC008000`) → `GXCommandProcessor`
decodifica registri CP/XF/BP e vertex stream → il rasterizer software (`RasterizeTriSlice`)
riempie l'EFB (`WritePixelEFB`) → la copia EFB→XFB produce il framebuffer in memoria guest →
`D3D12Renderer::RenderFrame` (Windows) o `SDL2Renderer::RenderFrame` (Linux) presenta l'XFB.

**IOS.** Il codice del gioco invia un messaggio IPC su `0xCD000000` → `IOSIPCServer` instrada
per device → il gestore C++ del device (`DeviceDiscInterface`, `DeviceFileSystem`, `DeviceUsbBt`,
`DeviceStm`) risponde scrivendo nella coda IPC. Nessun core ARM viene eseguito.

## 6. Verifica

Il profiler stampa una riga `[PROF]` ogni 2 secondi (runtime Windows) con `steps`, `int=`, `topOp`,
`gxProc/gxRast/gxTex/gxCp`; le righe `[HOOKS]`, `[VI]`, `[D3D12]` (Windows) / `[SDL2]` (Linux)
mostrano quali parti sono reimplementate. `native_runtime.log` non è versionato: per i riferimenti
verificabili valgono file e simboli citati qui e in TRACKING.md.
