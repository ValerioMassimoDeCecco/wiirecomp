# Modello di esecuzione

Come il runtime esegue il codice del gioco, dove finisce il codice ricompilato e dove inizia la
reimplementazione della piattaforma. La composizione per sottosistema è riassunta in
[README → Che cosa viene eseguito davvero](../README.md#-che-cosa-viene-eseguito-davvero);
lo stato delle voci è in [TRACKING.md](../TRACKING.md). Questo documento non duplica né l'una
né l'altro: descrive solo il flusso.

## 1. Tre motori CPU

| Motore | Implementazione | Quando entra in gioco |
| :--- | :--- | :--- |
| **AOT** | `include/ppc_lifter.hpp` → `src/recompiler/main.cpp` → `recompiled_game.cpp` (target CMake `Game_Native`) | Codice generato offline, una funzione C++ per ogni funzione PowerPC |
| **JIT x86-64** | `include/ppc_jit_x64.hpp`, `PPCJitX64::RunOrCompile` | Fallback per i salti indiretti non registrati; motore principale del runtime standalone (`src/runtime/standalone_entry.cpp`) |
| **Interprete** | `include/wii_runtime.hpp`, `NativeWiiRuntime::Step` | Quando anche il JIT recede (MMIO o casi non coperti); contatore `g_Prof.interpSteps` |

## 2. Flusso di controllo

### 2.1 Percorso AOT (`Game_Native.exe`)

1. `StartRecompiledGame` (emesso dal generatore in `src/recompiler/main.cpp`) carica il `.dol`
   e chiama `InitializeGameDispatchTable()`: ogni funzione generata viene registrata nella
   dispatch table all'indice `(addr & 0x017FFFFF) >> 2`.
2. La funzione di ingresso entra nel codice C++ generato. I salti diretti sono chiamate dirette;
   i branch indiretti (`bctr`, `bctrl`, `blr` verso target non statico) passano da
   `g_Memory.DispatchIndirectBranch` (`include/wii_runtime.hpp`).
3. `DispatchIndirectBranch` cerca il target nella tabella. Se è registrato, lo chiama; altrimenti
   chiama il JIT (`PPCJitX64::RunOrCompile`), che traduce il blocco e lo concatena ai successivi.
4. Se il JIT recede (es. istruzione che tocca MMIO), si esegue un passo di interprete e si
   ritorna al punto 3. È il motivo per cui il profilo `[PROF]` mostra contemporaneamente
   `jit=` e `int=` diversi da zero anche nel percorso AOT.

### 2.2 Percorso standalone (`WiiRuntimeStub.exe`, conversione 2-click)

1. `StartRecompiledGame` in `src/runtime/standalone_entry.cpp` risolve l'input nell'ordine:
   payload incorporato (`include/wiipack.hpp`) → `argv[1]` → `boot.dol` accanto all'eseguibile.
2. Non esiste codice AOT: ogni funzione viene compilata dal JIT alla prima esecuzione e poi
   concatenata ai blocchi successivi. Il resto del flusso (dispatch, MMIO, interprete) è lo
   stesso del percorso AOT.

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

- **Nativo**: il codice macchina del gioco (AOT o JIT) e la CPU host che lo esegue.
- **Emulazione software**: GPU Hollywood (GX) — FIFO/CP in C++, rasterizer multithread su CPU,
  TEV valutato su CPU (`include/gx_fifo.hpp`).
- **HLE**: IOS/Starlet (`include/ios_ipc.hpp`), DSP/AX (`ProcessAxCommandList`), device
  `/dev/di`, `/dev/fs`, `/dev/usb/oh1`, `/dev/stm`.
- **Solo presentazione**: `include/native_renderer_d3d12.hpp` converte l'XFB YUYV in RGBA e lo
  disegna come quad fullscreen; non riceve display list GX.

## 5. Chi chiama chi

**GX.** Il codice del gioco scrive comandi su `WGPIPE` (`0xCC008000`) → `GXCommandProcessor`
decodifica registri CP/XF/BP e vertex stream → il rasterizer software (`RasterizeTriSlice`)
riempie l'EFB (`WritePixelEFB`) → la copia EFB→XFB produce il framebuffer in memoria guest →
`D3D12Renderer::RenderFrame` presenta l'XFB.

**IOS.** Il codice del gioco invia un messaggio IPC su `0xCD000000` → `IOSIPCServer` instrada
per device → il gestore C++ del device (`DeviceDiscInterface`, `DeviceFileSystem`, `DeviceUsbBt`,
`DeviceStm`) risponde scrivendo nella coda IPC. Nessun core ARM viene eseguito.

## 6. Verifica

Il profiler stampa una riga `[PROF]` ogni 2 secondi con `steps`, `jit=`, `int=`, `comp=`, `inv=`,
`gxProc/gxRast/gxTex/gxCp`; le righe `[HOOKS]`, `[VI]`, `[D3D12]` mostrano quali parti sono
reimplementate. `native_runtime.log` non è versionato: per i riferimenti verificabili valgono
file e simboli citati qui e in TRACKING.md.
