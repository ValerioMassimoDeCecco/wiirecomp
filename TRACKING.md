# AnyWii Tracking

**Analyzed:** 2026-12-07

**Summary:** 60 total, 36 done, 20 wip, 4 todo

**Progress:** `[###############---------]` 60%

**Fix applied 2026-12-07:** JIT call/return bookkeeping in `include/wii_runtime.hpp` — replaced `unwindCallStack(ctx->pc)` with `interpCallStack.pop_back()` on `EXIT_RETURN` path. The original unwind logic searched for a matching program counter in OSEnableInterrupts (a simple inline that sets MSR EE and returns via `blr`), which never matched, so the call stack grew by one entry per loop iteration until the 180-depth guard falsely fired `[RSO] Stopping runaway RSO recursion depth=180`, killing the game thread (rc=0, stale XFB). Fix balances push/pop, allowing FIFA to pass the abort point and reach the match at ~60 FPS with live XFB.

## CPU Broadway (PowerPC 750CL)

| Status | Name | Description | Notes | Evidence |
| --- | --- | --- | --- | --- |
| `done` | `01.001` Istruzioni intere | add, sub, logiche, rotate, shift, mul/div | Integer core is exercised by FIFA 15. No per-opcode regression suite yet. | `include/ppc_lifter.hpp (opcodes 14/15/18-31/32-47: add/sub/logical/rotate/shift/mul-div, lmw/stmw, lswi/stswi)`<br>`include/ppc_jit_x64.hpp (PPCJitX64::CompileBlock integer ops)`<br>`native_runtime.log (FIFA 15 runs at 22-60 FPS)` |
| `done` | `01.002` Istruzioni floating point | fadd, fmul, fmadd, conversioni | FPSCR exception flags are not fully modeled. Denormal/NaN behavior is approximate. | `include/ppc_lifter.hpp (opcodes 59/63: fadd/fsub/fmul/fdiv/fmadd/fmsub/fres/frsqrte/fctiw/frsp/fcmp)`<br>`include/wii_runtime.hpp (single-precision ops computed in double then rounded)` |
| `done` | `01.003` Paired singles | ps_add, ps_mul, ps_merge, ps_madd | Used heavily by the FIFA 15 vertex path. Paired-single exception flags are stubs. | `include/ppc_lifter.hpp (opcode 4: ps_add/ps_sub/ps_mul/ps_madd/ps_merge/ps_sum/ps_sel/ps_neg/ps_abs/ps_cmp)`<br>`include/wii_types.hpp (paired-single register bank and helpers)` |
| `done` | `01.004` Load/store quantizzati | psq_l, psq_st e registri GQR | GQR scale/type handling is implemented. No dedicated quantized load/store tests. | `include/ppc_lifter.hpp (psq_l/psq_st/psq_lx/psq_stx/psq_lu/psq_stu)`<br>`include/wii_types.hpp (GQR banks)` |
| `done` | `01.005` Branch, link register e CTR | bl, blr, bctr, salti indiretti e tabelle di salto | Computed jumps, block-to-block chaining, and RFI unwinding work in FIFA 15 and regression tests. Exception-return edge cases remain lightly tested. | `include/ppc_lifter.hpp (b/bl/bc/bclr/bcctr cases; emits DispatchIndirectBranch)`<br>`include/ppc_jit_x64.hpp (direct x64 block-to-block chaining with callDepth tracking)`<br>`include/wii_runtime.hpp (dispatchTable, PPC_HandleRfi)`<br>`tests/test_jit_gx_runtime.cpp (b/bl/blr/bctr chaining and InvalidateRange tests)` |
| `done` | `01.006` Registri speciali (SPR) | XER, MSR, HID, timebase | HID register values are stored, but cache/BAT side effects are not modeled. | `include/wii_runtime.hpp (PPC_GetSPR/PPC_SetSPR: XER, MSR, HID0/1/2/4, DEC, TB)`<br>`include/ppc_lifter.hpp (mfspr/mtspr/mftb)`<br>`native_runtime.log ([IRQ] DEC ... curThread=...)` |
| `wip` | `01.007` Cache e locked cache | dcbz, dcbz_l, dcbf, icbi | dcbf/dcbst/dcbt compile to NOPs and locked-cache (LC) DMA is absent. Correct for current games, not hardware-complete. | `include/wii_runtime.hpp (PPC_Dcbz)`<br>`include/ppc_lifter.hpp (dcbz/dcbz_l; icbi calls jit.InvalidateRange)`<br>`include/ppc_jit_x64.hpp (InvalidateRange)` |
| `wip` | `01.008` Eccezioni e interrupt | decrementer, external, FPU unavailable | FPU-unavailable, alignment and most program exceptions are not raised. Only SDK-needed paths are emulated. | `include/wii_runtime.hpp (CheckPendingInterrupts: DEC at 0x80000900, external at 0x80000500; PPC_SystemCall, PPC_CheckTrap, PPC_HandleRfi)`<br>`native_runtime.log ([IRQ] DEC and ExtInt delivered)` |

## GPU Hollywood (GX)

| Status | Name | Description | Notes | Evidence |
| --- | --- | --- | --- | --- |
| `wip` | `02.009` Vertex descriptor e formati | posizione, normali, colori, texcoord | Position, color and texcoord attributes are decoded; normals are skipped and not stored, so hardware lighting cannot use them. | `include/gx_fifo.hpp (VCD/VAT parsing, VtxAttrLayout, DecodeTransformVertex)` |
| `wip` | `02.010` Trasformazioni XF | matrici di posizione, normali, texgen | Position and texgen transforms work; normal-matrix transforms are absent because normals/lighting are not implemented. | `include/gx_fifo.hpp (XF position matrix + projection, texgen matrices, viewport)` |
| `wip` | `02.011` Illuminazione | 8 luci hardware, canali colore | Only ambient/material color channels are wired. The 8 XF lights and diffuse/specular equations are missing. | `include/gx_fifo.hpp (xfAmbColor, xfMatColor, xfColorChan)` |
| `done` | `02.012` Stadi TEV | fino a 16 stadi, tradotti in shader Vulkan | Implemented as a CPU evaluator with multi-stage specialized fast paths, not Vulkan shaders. All 16 stages and compare/select operations are covered. | `include/gx_fifo.hpp (TEVStage[16], EvalTevStage/EvalTevCompareRGB, BuildQueuedState, TEV fast-path specializations)`<br>`tests/test_jit_gx_runtime.cpp (multi-stage fast vs generic TEV bit-exact parity)` |
| `done` | `02.013` Formati texture | I4, I8, IA4, IA8, RGB565, RGB5A3, RGBA8, CMPR | All listed formats decode with correct tiling. No sRGB/linear conversion. | `include/gx_fifo.hpp (ComputeTextureByteLen and decoders for I4/I8/IA4/IA8/RGB565/RGB5A3/RGBA8/CMPR)` |
| `done` | `02.014` Texture con palette | CI4, CI8, CI14X2 e TLUT | Palette cache is keyed by TLUT signature. CI14X2 uses 4x4 tiles as expected. | `include/gx_fifo.hpp (TMEM TLUT, LOAD_TLUT0/1, TX_SETTLUT, CI4/CI8/CI14X2 decode)` |
| `done` | `02.015` Texturing indiretto | bump e warp tramite stadi indiretti | 4 indirect stages, ITF_8/5/4/3 formats, static/dynamic matrices, wrap modes and bump alpha apply on active draws with zero overhead on non-indirect paths. Mipmap LOD offset (utcLod) is parsed without mip selection. | `include/gx_fifo.hpp (GENMODE numIndStages, IND_MTXA/B/C 0x06-0x0E, IND_IMASK 0x0F, IND_CMD 0x10-0x1F, RAS1_SS 0x25-0x26, RAS1_IREF 0x27, EvaluateTEVIndirect)`<br>`tests/test_jit_gx_runtime.cpp (BP register decode, passthrough parity, static/dynamic matrix warp, wrap, addPrev, bump alpha, affine &amp; perspective quad raster tests)` |
| `done` | `02.016` Blend, Z-mode e alpha test | operazioni di fusione e profondità | All blend factors, subtract, Z functions and alpha-test logic are implemented in the software rasterizer. | `include/gx_fifo.hpp (ZMODE, CMODE0/1, AlphaPass, WriteColorEFB, ZPass24)`<br>`native_runtime.log (transparent menu/world geometry renders)` |
| `done` | `02.017` Nebbia (fog) | fog lineare, esponenziale | Hardware BP fog registers (ortho and perspective; linear, exp, exp2, backward-exp, backward-exp2) apply before blending with zero overhead when disabled. Fog range adjustment LUT (0xE8) is not modeled. | `include/gx_fifo.hpp (BP 0xEE-0xF2 FOG_PARAM_0..3/FOG_COLOR, ApplyFog in WriteColorEFB)`<br>`tests/test_jit_gx_runtime.cpp (ortho/perspective linear, exp, b-exp, zEnable=0 fog tests)` |
| `done` | `02.018` EFB e copie verso XFB | copy to texture, copy to XFB, clear | Copy-to-texture only supports RGBA8. Other EFB copy formats are ignored. | `include/gx_fifo.hpp (ExecuteEFBCopy: clear, GX_CopyDisp YUYV to XFB, GX_CopyTex RGBA8)`<br>`native_runtime.log (xfb=120/60.0fps, nonBlack=306528, FB=0x0172EE60)` |
| `done` | `02.019` Display list | CP, comandi FIFO, draw call | Display-list call and primitive decoding work. CP timing/token behavior is not cycle-accurate. | `include/gx_fifo.hpp (GXCommandProcessor::ProcessFifo/ProcessStreamPtr, 0x40 display-list call, 0x80-0xBF draw primitives)` |
| `wip` | `02.020` Anti-aliasing e viewport | scissor, MSAA, risoluzione interna | Scissor and viewport are honored; there is no MSAA or supersampling. EFB is fixed at 720x576. | `include/gx_fifo.hpp (scissorX0/Y0/X1/Y1, vpHalfW/H, vpOffX/Y/Z, vpZRange)` |

## Audio (DSP e AX)

| Status | Name | Description | Notes | Evidence |
| --- | --- | --- | --- | --- |
| `wip` | `03.021` Microcodice AX | mixer a voci, pan, volume, filtri | Software AX mixer exists but lacks AX filters/IIR, surround and exact 48 kHz mixing. No AX-VOICE lines appear in the FIFA 15 log. | `include/wii_runtime.hpp (ProcessAxCommandList: 96 voices, PB parsing, ADPCM/PCM sources, volume/aux mixing)` |
| `done` | `03.022` Decodifica ADPCM | DSP-ADPCM, PCM8 e PCM16 | Decoder handles all three formats and persists predictor state in the PB. Not covered by an automated test. | `include/wii_runtime.hpp (ProcessAxCommandList nextSample: DSP-ADPCM fmt 0, PCM16 fmt 10, PCM8 fmt 25)` |
| `todo` | `03.023` ARAM | memoria audio e trasferimenti DMA | No ARAM aperture or DMA emulation; AX/AI buffers are read directly from MEM1/MEM2. Add ARAM only if a target game needs it. |  |
| `done` | `03.024` Streaming AI | uscita audio a 48 kHz | AI DMA streams through XAudio2 at 32 kHz in the current build; the class default is 48 kHz. | `include/audio_xaudio2.hpp (XAudio2Manager::Initialize/StreamSamples, PCM16 stereo)`<br>`include/wii_runtime.hpp (AI DMA callback onAiDma)`<br>`src/runtime/native_main.cpp (g_Audio.Initialize(32000), onAiDma -&gt; StreamSamples)` |
| `done` | `03.025` Altoparlante del Wiimote | stream di dati audio verso il controller | Decodes Wiimote 4-bit Yamaha ADPCM and signed 8-bit PCM streams (up to 48 kHz) into a dedicated XAudio2 source voice. Mute stops host playback cleanly. | `include/ios_ipc.hpp (DeviceUsbBt: 0x14 enable, 0x18 speaker stream, 0x19 mute, 0xA20001..0A config, Yamaha ADPCM-B &amp; signed 8-bit PCM DecodeSpeakerData)`<br>`include/audio_xaudio2.hpp + src/runtime/native_main.cpp (XAudio2Manager::StreamSpeakerSamples wired to onSpeakerSamples)`<br>`tests/test_wiimote_feedback.cpp (speaker enable/mute/config and ADPCM-B + PCM8 decode assertions)` |

## Librerie di sistema (SDK)

| Status | Name | Description | Notes | Evidence |
| --- | --- | --- | --- | --- |
| `done` | `04.026` Caricatore DOL | segmenti, entry point, BSS | DOL and WBFS-embedded DOL loading works. No ELF entry support. | `include/dol_loader.hpp (7 text + 11 data sections, entry point, BSS)`<br>`include/wii_runtime.hpp (BSS zeroing, section copy)`<br>`native_runtime.log (10 non-empty sections, EntryPoint 0x80006310)` |
| `wip` | `04.027` Moduli REL e RSO | relocation e collegamento dinamico | REL support is wired and tested with a synthetic module (all supported relocation types land at the expected addresses). RSO support is still missing. Loading a real game REL and calling its prolog on the FIFA 15 disc has not been exercised yet. | `include/rel_loader.hpp (RelModuleLoader::Parse/Apply: sezioni, import table, ADDR32/ADDR16_LO/HI/HA/ADDR24/ADDR16/ADDR14/REL24/REL14 + BRTAKEN, codici 201/202/203)`<br>`include/rel_runtime.hpp (LoadRelModuleFromMemory/LoadRelModuleFromDisc: copia in MEM2, rilocazione, prolog via DispatchIndirectBranch)`<br>`tools/generate_test_rel.py + tests/test_rel_loader.cpp (14 rilocazioni verificate, test eseguito)` |
| `wip` | `04.028` Thread, mutex e code messaggi | OSThread, OSMutex, OSMessageQueue | OSThread switching works via Win32 fibers. OSMutex/OSMessageQueue rely on recompiled SDK code and have no dedicated hooks or stress test. | `include/wii_runtime.hpp (GuestFiber, EnsureBootFiber/EnsureIdleFiber, PPC_SetMSR yield)`<br>`native_runtime.log (two guest contexts 0x80113EB8 and 0x801142D0)` |
| `done` | `04.029` Allocatori e heap | MEM1 e MEM2, MEMAllocator | MEM1 is expanded to 128 MB instead of the Wii's 24 MB. Allocator layout works for FIFA 15 but is not hardware-accurate. | `include/wii_runtime.hpp (128 MB MEM1 / 64 MB MEM2, arenaLo/arenaHi, MEM2 arena at 0x90000800)`<br>`src/recompiler/main.cpp (malloc/memalign/sbrk hooks)` |
| `done` | `04.030` Allarmi e timer | OSAlarm, OSGetTime | OSAlarm/OSGetTime run as recompiled SDK code over the emulated timebase/decrementer. No standalone alarm test. | `include/wii_runtime.hpp (GetTimeBaseTicks, decrementer arming, DEC IRQ at 0x80000900, mftb)`<br>`native_runtime.log ([IRQ] DEC 0x80000900 fire)` |
| `wip` | `04.031` Video Interface (VI) | modalità video, sincronizzazione, rapporto 4:3 e 16:9 | Only a fixed 720x576/60 Hz path is emulated. Mode switching, interlace/progressive selection and true 4:3 letterboxing are missing. | `include/wii_runtime.hpp (VI retrace every ~16.7 ms, TFBL/BFBL XFB address, VI width register)`<br>`include/config_manager.hpp (aspectRatio default 16:9)`<br>`include/ios_ipc.hpp (SYSCONF IPL.AR=16:9, IPL.PGS=480p, IPL.E60=60Hz)` |
| `wip` | `04.032` File system del disco (DVD) | DVDOpen, DVDRead, archivi ARC | DVD/FST and WBFS work. ARC archives are not parsed and only the DATA partition is mounted. | `include/ios_ipc.hpp (DeviceDiscInterface /dev/di sector reads)`<br>`include/iso_fs_reader.hpp (FST VFS) and include/wbfs_reader.hpp (WBFS/ISO + AES partition)`<br>`native_runtime.log (diRead and FST files loaded from FIFA wbfs)` |
| `todo` | `04.033` Formati asset | TPL, BRRES, BRLYT, U8 | No TPL/BRRES/BRLYT/U8 parsers. GX textures are decoded from guest memory, so container-level asset support is absent. |  |

## IOS e sistema operativo Wii

| Status | Name | Description | Notes | Evidence |
| --- | --- | --- | --- | --- |
| `done` | `05.034` File system NAND | salvataggi, ISFS | Filesystem is a host-folder mapping, not a raw NAND image. Save containers work; block-level NAND behavior is not modeled. | `include/ios_ipc.hpp (DeviceFileSystem: ISFS format/stats/mkdir/attr/delete/rename/create/readdir, mapped to nand/)`<br>`native_runtime.log (/dev/fs SYSCONF reads)` |
| `wip` | `05.035` Ioctl del kernel IOS | /dev/es, /dev/fs, /dev/di, /dev/stm | /dev/es, /dev/fs and /dev/di are functional. /dev/stm immediate/eventhook return zeroed stub data. | `include/ios_ipc.hpp (DeviceES, DeviceFileSystem, DeviceDiscInterface; /dev/stm fallback stub)`<br>`native_runtime.log (IPC opens /dev/es, /dev/fs, /dev/stm)` |
| `wip` | `05.036` Lettore SD e USB | /dev/sdio, /dev/usb | USB Bluetooth HID for Wiimote/Nunchuk works. SDIO is absent and other USB classes are stubs. | `include/ios_ipc.hpp (DeviceUsbBt at /dev/usb/oh1/57e/305; /dev/usb/oh0\|ven\|hid generic stubs)`<br>`native_runtime.log ([BT-HCI] op=0x0C13, [BT-HID] reports)` |
| `wip` | `05.037` Impostazioni di sistema | SYSCONF, lingua, regione, Mii | SYSCONF, language, aspect and region data are synthetic but valid. No Mii database or /shared2/menu support. | `include/ios_ipc.hpp (DeviceSysconfFile builds SCv0 with IPL.AR/LNG/PGS/E60/SND and BT pairs; DeviceSettingFile)`<br>`native_runtime.log (/shared2/sys/SYSCONF and setting.txt reads)` |
| `wip` | `05.038` Rete | socket (SO), NCD, DNS | No SO sockets, NCD, DNS or netconf. Network-dependent games will fail at startup or hang. | `include/ios_ipc.hpp (/dev/net/kd/request and /dev/net/ip/top registered as DeviceGenericStub)`<br>`native_runtime.log (IPC open of /dev/net/kd/request)` |
| `done` | `05.039` Gestione energia | reset, spegnimento, pulsante POWER | Delivers POWER (0x00000800) and RESET (0x00020000) events through async /dev/stm/eventhook with immediate shutdown/hot-reset IOCTL support and host window wiring. Standby idle mode exits the host runtime. | `include/ios_ipc.hpp (DeviceStm for /dev/stm/immediate &amp; /dev/stm/eventhook: 0x1000 async hook, 0x2001..2004 reset/shutdown/idle, 0x3002 release, 0x5001 dimming)`<br>`include/wii_runtime.hpp + src/runtime/native_main.cpp (PI RSWST bit 16 on 0xCC003000, WM_CLOSE POWER event + fallback timeout, F9 RESET event)`<br>`tests/test_wiimote_feedback.cpp (async STM eventhook, RESET/POWER delivery, release and shutdown tests)` |

## Input

| Status | Name | Description | Notes | Evidence |
| --- | --- | --- | --- | --- |
| `done` | `06.040` Pulsanti del Wiimote | A, B, 1, 2, D-pad, +, −, Home | Host mapping is fixed and only slot 0 is fed. No remapping UI. | `include/input_manager.hpp (InputManager::Poll: XInput + keyboard + mouse for A/B/1/2/±/Home/D-pad)`<br>`include/ios_ipc.hpp (DeviceUsbBt pad.buttons -&gt; HID reports)`<br>`native_runtime.log ([BT-HID] input reports)` |
| `done` | `06.041` Puntatore IR | posizione tramite barra sensore, mappato su mouse | IR is a single synthesized dot pair from host mouse coordinates. Real sensor-bar blob tracking and camera sensitivity are not modeled. | `include/input_manager.hpp (mouse position -&gt; irX/irY, right-stick fallback)`<br>`include/ios_ipc.hpp (WriteIr10/WriteIr12, 10B/12B IR reports)` |
| `wip` | `06.042` Accelerometro | KPAD e WPAD, scuotimento e inclinazione | Accelerometer data is static/host-injected. No shake/tilt gesture input or MotionPlus gyro. | `include/input_manager.hpp (VirtualWiimoteState accelX/Y/Z defaults 0/0/1)`<br>`include/ios_ipc.hpp (BuildStatusReport and accelerometer report/calibration bytes)` |
| `wip` | `06.043` Nunchuk | stick e accelerometro | Stick and C/Z work. The Nunchuk accelerometer is not exposed to the host and extension hot-plug is fixed. | `include/input_manager.hpp (nunchukStickX/Y, btnC/btnZ)`<br>`include/ios_ipc.hpp (Nunchuk extension ID/calibration and reports)` |
| `done` | `06.044` Classic Controller | stick analogici e trigger | Classic Controller reports, dual sticks, analog triggers, all 15 buttons and extension config/wiring work across XInput, keyboard and virtual BT HID. Classic Controller Pro works via the same 0x01 report format. | `include/ios_ipc.hpp (DeviceUsbBt Classic ID 00 00 A4 20 01 01, 0xA40020 calibration, WriteExt6 report format)`<br>`include/input_manager.hpp + include/config_manager.hpp + src/runtime/native_main.cpp (dual sticks, triggers, buttons, extension=classic config)`<br>`tests/test_wiimote_feedback.cpp (Classic ID/calibration/packed 6-byte HID report and config round-trip)` |
| `todo` | `06.045` Wii MotionPlus | giroscopio | MotionPlus register space (0xA60000) is explicitly answered with a HID read error. No gyro support. |  |
| `done` | `06.046` Rumble e LED del Wiimote | vibrazione e indicatore giocatore | Player 1-4 LEDs and rumble are wired to the window title indicator and XInput slot 0. Only slot 0 is mapped, matching InputManager. | `include/ios_ipc.hpp (DeviceUsbBt::HandleAclOut decodes 0x11 LEDs and bit-0 rumble on 0x10-0x1A; BuildStatusReport reflects LED flags)`<br>`include/input_manager.hpp (InputManager::ApplyFeedback/Shutdown -&gt; XInputSetState; FormatWiimoteWindowTitle)`<br>`src/runtime/native_main.cpp (syncs playerLeds/rumble to g_Input.ApplyFeedback and SetWindowTextW; calls g_Input.Shutdown on exit)`<br>`tests/test_wiimote_feedback.cpp + native_runtime.log ([BT-HID] LED=0x1 rumble=0 on FIFA 15)` |
| `done` | `06.047` Controller GameCube | porte PAD per i giochi retrocompatibili | Standard GameCube controller commands (GetType 0x09000000, Poll, Origin, Recalibrate), SIPOLL auto-polling, SI IRQ 0x08 and rumble across ports 0-3 work. Specialized peripherals (GBA/DK Bongos/wavebird/keyboard) return NOREP. | `include/wii_runtime.hpp (SiPadInput[4], HandleSiRead/Write across 0xCC/0xCD006400-FF, SIPOLL/SICOMCSR/SISR W1C, SI PI IRQ 0x08)`<br>`include/input_manager.hpp + src/runtime/native_main.cpp (XInput 0-3 + keyboard/mouse -&gt; siPadInput[0..3] &amp; siRumble feedback)`<br>`tests/test_wiimote_feedback.cpp (0x00/0x40/0x41/0x42 Joybus commands, SIPOLL RDST clear, NOREP, PI IRQ and multi-slot InputManager tests)` |

## Strumenti del progetto

| Status | Name | Description | Notes | Evidence |
| --- | --- | --- | --- | --- |
| `done` | `07.048` Lettore e analizzatore di eseguibili | parsing DOL, mappa dei simboli | Map importer supports CodeWarrior/Ghidra/Dolphin text formats. No PDB/ELF symbol reader. | `include/dol_loader.hpp (DolExecutable::LoadFromFile/LoadFromMemory: 7 text + 11 data slots, entry/BSS)`<br>`include/symbol_map_importer.hpp (SymbolMapImporter::LoadMapFile)`<br>`src/recompiler/main.cpp (--symbols)`<br>`native_runtime.log (DOL loaded from WBFS, EntryPoint 0x80006310)` |
| `done` | `07.049` Ricompilatore statico PPC → x86-64 | generazione del codice nativo | Generated code is tightly coupled to the runtime headers. No standalone LLVM backend or non-Windows output. | `src/recompiler/main.cpp (C++ codegen, hooks, dispatch table)`<br>`include/ppc_lifter.hpp (AOT lifter) and include/ppc_jit_x64.hpp (JIT)`<br>`recompiled_game.cpp (19 MB generated) and Game_Native.exe`<br>`native_runtime.log (FIFA 15 boots and plays)` |
| `wip` | `07.050` Test di regressione | suite di homebrew per ogni funzione | Tooling exists but there is no homebrew regression suite covering each subsystem. Add automated GX/AX/IPC tests. | `tools/test_emu.py (PPC instruction emulation harness)`<br>`tools/test_resolver.py (signature resolver test)`<br>`tools/generate_test_dol.py (synthetic DOL generator)` |
| `todo` | `07.051` Pagina di compatibilità | elenco giochi con stato di avvio e giocabilità | No game compatibility database or page. Only FIFA 15 is used as the reference title in the log. |  |

## Extra items

### CPU Broadway (PowerPC 750CL)

| Status | Name | Description | Notes | Evidence |
| --- | --- | --- | --- | --- |
| `done` | `X001` JIT x86-64 di fallback | compilazione dinamica dei blocchi non coperti dal lifter AOT | JIT with direct block-to-block chaining is the primary execution path in FIFA 15. Register allocation stays lightweight per block. | `include/ppc_jit_x64.hpp (PPCJitX64::RunOrCompile/CompileBlock, 4-way block chaining, fctiwz/cntlzw/mulhw/divw, InvalidateRange)`<br>`include/wii_runtime.hpp (DispatchIndirectBranch fallback)`<br>`tests/test_jit_gx_runtime.cpp (opcode, block chaining, invalidation and MMIO bail tests)` |

### GPU Hollywood (GX)

| Status | Name | Description | Notes | Evidence |
| --- | --- | --- | --- | --- |
| `done` | `X002` Renderer DirectX 12 e presentazione XFB | decodifica YUYV dell'XFB e presentazione con VSync | D3D12 is used only for the final XFB quad; GX rasterization stays on the CPU. No shader-based GX backend. | `include/native_renderer_d3d12.hpp (D3D12Renderer::Initialize/RenderFrame, YUYV-&gt;RGBA, Present(1,0))`<br>`native_runtime.log ([D3D12] pipeline inizializzata; xfb=120/60fps)` |

### Librerie di sistema (SDK)

| Status | Name | Description | Notes | Evidence |
| --- | --- | --- | --- | --- |
| `done` | `X003` Immagini disco WBFS/ISO e VFS FST | mount di WBFS, ISO e cartelle estratte con partizione DATA e FST | WBFS and ISO DATA partitions work. No update partition, ARC or NAND title installation. | `include/wbfs_reader.hpp (DiscImageReader::Open/ReadPartition, AES partition)`<br>`include/iso_fs_reader.hpp (WiiFileSystem::MountFromFST/MountExtractedFolder)`<br>`native_runtime.log ([DOL] Caricato ... .wbfs, 10 sezioni)` |
| `wip` | `X004` Resolver di firme libogc | riconoscimento e hook delle funzioni libogc/newlib per firma | Resolver is wired but FIFA 15 (RVL SDK) matched 0/41 signatures. Regenerate signatures or add RVL-SDK signatures. | `include/libogc_resolver.hpp (ResolveLibogcSymbols)`<br>`include/libogc_signatures.hpp (signature table)`<br>`native_runtime.log ([HOOKS] Funzioni libogc agganciate: 0/41)` |

### Input

| Status | Name | Description | Notes | Evidence |
| --- | --- | --- | --- | --- |
| `wip` | `X005` Stack Bluetooth virtuale (HCI/L2CAP/HID) | emulazione del dongle USB Broadcom e del Wiimote/Nunchuk | HCI/L2CAP/HID, Nunchuk, Classic Controller, speaker output and extension encryption work. MotionPlus (0xA60000) is missing. | `include/ios_ipc.hpp (DeviceUsbBt: HandleHciCmd/HandleAclOut/BuildStatusReport/PushPeriodicInputReport/WriteExt6/DecodeSpeakerData)`<br>`tests/test_wiimote_feedback.cpp (LED, rumble, status, Classic Controller and Wiimote speaker HID tests)` |
| `done` | `X009` Backend input host (XInput/tastiera/mouse) | mappatura di gamepad, tastiera e mouse sullo stato Wiimote/Nunchuk | Supports Wiimote, Nunchuk and Classic Controller on slot 0 plus GameCube controller ports 0-3 via XInput/keyboard/mouse. No GUI remapper yet. | `include/input_manager.hpp (InputManager::Poll: XInput slots 0-3, keyboard, mouse, dual sticks/triggers)`<br>`include/config_manager.hpp + src/runtime/native_main.cpp (btPadInput[0] for Nunchuk/Classic + siPadInput[0..3] and rumble feedback for GameCube PAD)` |

### Strumenti del progetto

| Status | Name | Description | Notes | Evidence |
| --- | --- | --- | --- | --- |
| `wip` | `X006` Motore mod (widescreen/FPS/FOV) | hook C++ e patch di aspect ratio, framerate e FOV | Hooks are used for diagnostics. PatchProjectionMatrix and framerate/FOV patches are not wired into the GX pipeline. | `include/mod_engine.hpp (ModEngine::RegisterPreHook/RegisterPostHook, PatchProjectionMatrix)`<br>`src/runtime/native_main.cpp (g_ModEngine.RegisterPreHook(0x80024C60))` |
| `done` | `X007` Profiler runtime | contatori FPS, passi JIT, tempi GX/AX e heartbeat | Per-subsystem timings are coarse and always-on; there is no in-game overlay or export. | `include/wii_types.hpp (ProfCounters, g_Prof, ProfUs)`<br>`src/runtime/native_main.cpp ([PROF] and [HEARTBEAT] logging)`<br>`native_runtime.log ([PROF] xfb=120(60.0fps) ... gxProc/gxRast/gxTex)` |
| `done` | `X008` WiiRecomp Studio (GUI) | GUI Win32 per selezionare il DOL, ricompilare e avviare il gioco | Supports 2-click standalone Windows .exe export without a compiler as well as developer AOT C++/MSVC builds. No per-game profile editor yet. | `src/gui/main_gui.cpp + src/gui/studio.rc (standalone 2-click converter embedding WiiRuntimeStub, plus AOT CMake pipeline)`<br>`include/wiipack.hpp + src/runtime/standalone_entry.cpp (self-contained .dol/.wbfs/.iso packing and JIT runtime)`<br>`tests/test_wiipack.cpp (round-trip pack/unpack regression test)` |
