<p align="center">
  <img src="assets/logo.jpeg" alt="WiiRecomp — Static Recompilation for Windows and Linux" width="420">
</p>

# Wii Native Porting System (WiiRecomp)

> **Status: experimental.** WiiRecomp translates the PowerPC 750CL machine code of a Wii
> executable (`.dol`) into C++ and runs it on Windows and Linux inside a runtime that reimplements
> memory, GPU, audio, IOS and input. The game's instructions execute as native x86-64 code: there is no
> PowerPC instruction interpreter on the hot path. **GPU, audio DSP and IOS are not native**:
> they are reimplemented at a high level (HLE) or emulated in software
> ([What actually runs](#-what-actually-runs)).
> The project does **static (AOT) recompilation only**: there is no JIT path and no "2-click"
> compiler-free conversion. A single commercial title (FIFA 15) has been brought to gameplay.
> Limitations: [Known limitations](#-known-limitations) ·
> [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).

Declared goal: games built on the RVL SDK; support is currently limited to the reference title.

The project also includes **WiiRecomp Studio**, a modern Windows and Linux desktop GUI with drag & drop and
a real-time operations console.

**Progress:** [TRACKING.md](TRACKING.md)

---

## ⚖️ "Native", "recompiled", "emulated": what these words mean here

In recomp circles these three words are used interchangeably, and almost every heated discussion
starts there. In this project they have precise meanings:

| Term | Meaning in WiiRecomp | Code example |
| :--- | :--- | :--- |
| **Static (AOT) recompilation** | The PowerPC instructions of a `.dol` are translated once into C++; the compiler produces an x86-64 binary that executes those instructions without runtime fetch/decode | `include/ppc_lifter.hpp` → `src/recompiler/main.cpp` → `recompiled_game.cpp` |
| **HLE (High-Level Emulation)** | A hardware subsystem is not emulated: its *interface* is reimplemented in C++ with equivalent behavior | `include/ios_ipc.hpp` (IOS/Starlet), `ProcessAxCommandList` (DSP/AX) |
| **Software emulation** | Hardware behavior is reproduced in software without dedicated acceleration | `include/gx_fifo.hpp` (CPU GX rasterizer) |
| **Native (in this README)** | Machine code of the game's CPU executed directly by the host CPU, with no per-instruction interpretative loop | `Game_Native.exe` (Windows), `Game_Native` (Linux) |

**What this project is:** an experimental PowerPC→C++ recompiler with Windows and Linux runtimes that
reimplement the console's peripherals. The game's CPU is native; the platform is not.

**What this project is not:**

* not a **source port**: there is no original game code, no manual reverse engineering of game
  logic, and no part of the game was rewritten by hand;
* not a **general-purpose emulator**: it does not emulate the CPU (it translates it), does not
  emulate Starlet (it reimplements it), and does not have an extensive compatibility list;
* not **complete**: see [Known limitations](#-known-limitations).

## 🧩 What actually runs

| Subsystem | Implementation | Guest code native? |
| :--- | :--- | :--- |
| **Broadway CPU (PPC 750CL)** | A single engine: AOT C++ (target `Game_Native`); fallback interpreter for indirect branches whose target was not statically translated | **Yes** |
| **MEM1/MEM2 memory + MMIO** | Host buffers (128 MB / 64 MB) with the guest's big-endian layout; every access goes through `Read32`/`Write32` with `byteswap` and MMIO interception | Execution yes, memory model no |
| **Hollywood GPU (GX)** | FIFO/CP decoded in C++; **multi-threaded software rasterizer on CPU** (binned by bands, 2–16 workers); TEV evaluated on CPU; EFB→XFB copies emulated | **No** (software emulation) |
| **Video presentation** | Direct3D 12 on Windows, SDL2 on Linux: just a fullscreen quad/texture converting the XFB from YUYV 4:2:2 to RGBA, with VSync and scaling | n/a — the only "native" piece of the graphics path |
| **Audio (DSP/AX)** | HLE: software AX mixer (up to 96 voices, ADPCM/PCM) + XAudio2 output on Windows, SDL2 output on Linux | **No** (HLE) |
| **IOS / Starlet (ARM)** | HLE: no ARM core emulated; `/dev/di`, `/dev/fs`, `/dev/usb/oh1` (virtual BT HID stack), `/dev/stm` reimplemented in C++ | **No** (HLE) |
| **SDK / libogc / newlib** | Selective patches and hooks (allocator, LWP, frame unwinding, I2C bit-banging bypass toward TV encoders) | **Partial**: parts replaced by host code |
| **Input** | XInput on Windows, SDL2 GameController/keyboard/mouse on Linux → Wiimote, Nunchuk, Classic Controller, GameCube ports state; virtual HID over emulated BT | n/a |

**Practical consequence:** the heavy load is not the game's CPU but the emulated subsystems. If a
game cannot hold its frame rate, the usual cause is the software GX rasterizer or the AX mixer,
not the recompiled code: the profile exposes these costs in `gxProc`, `gxRast` and `gxTex`.

## 🛤️ A single execution path

| | **AOT build** |
| :--- | :--- |
| What it produces | `recompiled_game.cpp` (generated C++) → `Game_Native.exe` (Windows) / `Game_Native` (Linux) |
| CPU engine | **AOT**: reachable code is translated offline; unregistered indirect branches use the fallback interpreter |
| Requires compiler/CMake | Yes (Visual Studio 2022 or MinGW-w64 on Windows; GCC/Clang, CMake, SDL2 and OpenSSL dev on Linux) |
| Type of conversion | static, offline |
| CMake target | `Game_Native` |

`Game_Native.exe` (Windows) / `Game_Native` (Linux) is the project's only runnable artifact. The runtime (`wii_runtime.hpp`,
`gx_fifo.hpp`, `ios_ipc.hpp`) is the same for every game: only the `recompiled_game.cpp`
generated from the `.dol` in use changes. There is no dynamic compilation: no PowerPC instruction
is translated while the game runs.

---

## 🌟 Main features

* **CPU execution without instruction emulation (AOT):** PowerPC 750CL bytecode is disassembled,
  analyzed for control flow (CFG) and translated into C++, then compiled into an x86-64
  executable (MSVC or GCC). The generated code works on an explicit register file
  (`PPCContext`: `r0-r31`, `f0-f31`, `cr`, `lr`, `ctr`, `xer`, `gqr0-7`) and on big-endian
  memory accessed through `g_Memory.Read32`/`Write32`; the per-access cost (range check, MMIO
  interception, `byteswap`) is the price for a guest-faithful memory model. It is not
  "zero overhead": it is **no CPU emulation**, with measurable overhead on memory and indirect
  branch dispatch. Real numbers are in the profiler (`[PROF]`, see
  [Verify it yourself](#-verify-it-yourself)).
* **Dedicated GUI (WiiRecomp Studio):**
  * File selection with a file dialog or **drag & drop** straight into the window.
  * Integrated real-time streaming log console with colored output and detailed progress.
  * Fully automated pipeline: static recompilation, environment setup, CMake build and a
    one-click launch button.
* **Graphics: DirectX 12 GX backend on Windows (default) / CPU rasterizer fallback, SDL2 (Linux) presentation**
  * **GX (Hollywood):** command processor FIFO (`WGPIPE` at `0xCC008000`), XF transforms and
    lighting stay on the CPU front-end; rasterization, the 16-stage TEV (including indirect
    texturing), blend/Z/alpha test, fog, EFB pixel-format quantization/dithering and the EFB
    render target run on the **GPU via DirectX 12** (`gx_d3d12_backend.hpp`, generated HLSL per
    GX state, `gx_backend=d3d12` in `config.ini` or `WII_GX_BACKEND`). EFB→XFB/GX_CopyTex read
    the GPU target back to `efbColor`. Any draw the backend rejects falls back to the CPU
    software rasterizer, which remains the default on Linux and in the tests.
  * **Native presentation:** on Windows the XFB is converted in a pixel shader from
    **YUYV 4:2:2** to **RGBA32** and presented as a fullscreen quad with Direct3D 12; on Linux
    the same conversion feeds an SDL2 streaming texture. Both support VSync and scaling
    (1080p, 1440p, 4K, ultrawide 21:9 / 32:9).
  * **Video Interface:** `VI_TFBL`/`VI_BFBL` register emulation, with the current TV-format path
    (see 04.031 in TRACKING.md).
* **Emulated Wii hardware subsystems & bypasses:**
  * **Memory Management:** contiguous memory space for MEM1 (24 MB physical, extendable up to
    128 MB) and MEM2 (64 MB).
  * **Video Interface & I2C bypass:** video register emulation and bypass of I2C bit-banging
    loops toward TV encoders.
  * **Bootstrap & subsystem:** automatic bypass of GCC frame unwinding routines and LWP
    threading that are not native on the host.
  * **Audio: software DSP/AX mixer (HLE) + XAudio2 (Windows) / SDL2 (Linux) output.** DSP microcode is not executed: the
    AX command list is interpreted in C++ in order (SETUP/dpop, linked-list voices with
    mixer_control and volume ramps, LPF and biquad IIR filters, aux and surround buses,
    compressor, Wiimote remote voices; DSP-ADPCM / PCM8 / PCM16 sources) and the AI buffer
    (R,L format) is played through XAudio2 on Windows or SDL2 on Linux. The host device is opened at **48 kHz**: AI streams
    at 32 kHz (AIDFR bit of AI_CONTROL) are resampled linearly, with AI volume applied.
    ARAM DMA (`0xCC005020..2A`, ARAM = MEM2) is emulated with ARINT interrupts (03.021–03.024,
    `done` in TRACKING.md; test in `tests/test_audio_ax.cpp`). Remaining limits: PB layout of
    older ucode versions is not auto-detected, no polyphase resampling (linear fallback), no
    ITD.
  * **Controls (XInput/SDL2 & mouse IR):** ready-made mapping for Xbox controllers on Windows and
    SDL2 game controllers on Linux, plus a Wii remote IR pointer driven by the mouse.

---

## 🏗️ Repository layout

```
wiirecomp/
├── include/
│   ├── wii_types.hpp             # PowerPC CPU registers (r0-r31, f0-f31, gqr0-gqr7, cr, lr, ctr, xer)
│   ├── ppc_bitops.hpp            # PowerPC bitfield instructions and masks (rlwinm, rlwimi, rlwnm)
│   ├── ppc_lifter.hpp            # CFG analyzer and AOT translator from Broadway bytecode to C++
│   ├── dol_loader.hpp            # Nintendo executable format (.DOL) parser
│   ├── rel_loader.hpp            # Relocatable module (.REL) parser and runtime linker
│   ├── rel_runtime.hpp           # Runtime for REL/RSO modules loaded at runtime
│   ├── rso_loader.hpp            # RSO module loader (relocations + symbol table)
│   ├── gx_fifo.hpp               # CP/GX FIFO, XF/TEV/texture and CPU software rasterizer
│   ├── ios_ipc.hpp               # IPC request handler toward Starlet/IOS (/dev/di, /dev/fs)
│   ├── iso_fs_reader.hpp         # Virtual File System (VFS) and Wii disc image parser
│   ├── wbfs_reader.hpp           # .wbfs disc image reader
│   ├── symbol_map_importer.hpp   # Symbol map importer (.map from Ghidra, IDA Pro, Dolphin)
│   ├── libogc_resolver.hpp       # Signature-based libogc function recognition
│   ├── libogc_signatures.hpp     # Reference libogc function signatures
│   ├── mod_engine.hpp            # C++ hooking system for runtime patches, ultrawide and modding
│   ├── config_manager.hpp        # Runtime configuration handling (config.ini)
│   ├── gx_d3d12_backend.hpp      # DirectX 12 GX backend: EFB render target, generated TEV HLSL, texture/PSO cache
│   ├── native_renderer_d3d12.hpp # DirectX 12 XFB presentation (YUYV->RGBA fullscreen quad)
│   ├── native_renderer_sdl.hpp   # SDL2 XFB presentation for Linux
│   ├── audio_xaudio2.hpp         # 48 kHz XAudio2 audio output (AI 32/48 kHz resampling)
│   ├── audio_sdl.hpp             # SDL2 audio output for Linux
│   ├── input_manager.hpp         # XInput/SDL2 controller mapping and mouse IR pointer
│   ├── input_sdl.hpp             # SDL2 input backend for Linux
│   ├── platform_compat.hpp       # POSIX/Win32 shims and ucontext fibers for Linux
│   └── wii_runtime.hpp           # Global memory manager (MEM1, MEM2, MMIO and dispatch table)
├── src/
│   ├── gui/
│   │   ├── main_gui.cpp          # Windows desktop GUI (WiiRecomp Studio)
│   │   └── main_gui_qt.cpp       # Linux desktop GUI (WiiRecomp Studio, Qt 6)
│   ├── recompiler/
│   │   └── main.cpp              # CLI tool for static AOT recompilation (.DOL -> C++)
│   └── runtime/
│       ├── native_main.cpp       # Native Windows entry point (WinMain) and D3D12 render thread
│       └── native_main_linux.cpp # Native Linux entry point (SDL2 window, audio and input)
├── tools/
│   ├── disasm.py                 # Quick PowerPC instruction/function disassembler
│   ├── check_win.py              # Window and thread diagnostics script
│   ├── test_emu.py               # PPC instruction emulation test framework
│   ├── trace_fn.py               # Function call tracing utility
│   ├── tracking_to_md.py         # Generates TRACKING.md from anywii-tracking.json
│   ├── generate_test_dol.py      # Synthetic .DOL test file generator
│   └── scratch/                  # One-off investigation scripts, outside the toolchain
├── installer/
│   ├── WiiRecompStudio.iss       # Windows Inno Setup installer (custom directory and shortcuts)
│   └── linux/
│       ├── build-appimage.sh     # Builds the native x86_64 AppImage
│       ├── install.sh            # Customizable Linux install/uninstall (prefix, desktop entry)
│       ├── AppRun                # AppImage launcher
│       └── wii-recomp-studio.desktop
├── tests/                        # CTest suite (REL loader, Wiimote feedback, asset formats, AX audio, system IOS)
├── docs/                         # Spec, execution model, compatibility, evidence/
├── CMakeLists.txt                # CMake build configuration (MSVC / MinGW-w64 / GCC / Clang)
├── config.ini                    # Graphics and controls configuration (resolution, VSync, fullscreen)
├── .gitignore                    # Exclusion rules for build outputs, binaries and logs
└── README.md                     # Official project documentation
```

---

## 🛠️ System requirements and build

### Prerequisites
* **Windows:** Windows 10 or Windows 11 (64-bit), Visual Studio 2022 (Community, Professional or
  Enterprise) with the *Desktop development with C++* workload or MinGW-w64 (GCC 13+), and a GPU
  with DirectX 12 support (Direct3D 12 Feature Level 11_0 or higher). Building the Studio
  installer also requires Inno Setup 6 (`ISCC.exe`, installed by CI).
* **Linux:** x86-64 distribution with GCC or Clang (C++20), CMake 3.20+, pkg-config, Qt 6
  Widgets/Network development files, SDL2 and OpenSSL development files. On Debian/Ubuntu:
  ```bash
  sudo apt-get install cmake g++ pkg-config qt6-base-dev libsdl2-dev libssl-dev
  ```
  Only `cmake`, `g++`, `pkg-config`, `libsdl2-dev` and `libssl-dev` are needed to compile a game
  from a Studio workspace or the CLI; Qt 6 is needed to build Studio itself.
* **Build system:** CMake 3.20 or newer.

### Configuring the project with CMake
**Windows** — open PowerShell or Command Prompt in the project root:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
```

With MinGW-w64:

```powershell
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
```

**Linux** — open a terminal in the project root:

```bash
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release
```

### Building all targets
To build the toolchain, the GUI and the game executable in **Release** configuration:

```powershell
cmake --build build --config Release
```

On Linux:

```bash
cmake --build build-linux --parallel
```

For detailed build diagnostics, configure and build with the following commands
when using the Visual Studio generator.

```powershell
cmake -S . -B build --trace-expand -DWII_VERBOSE_BUILD_LOG=ON
cmake --build build --config Release --verbose -- /verbosity:diagnostic
```

For Ninja or MinGW Makefiles, omit `-- /verbosity:diagnostic`. The option enables
compiler and linker diagnostics. CMake's expanded trace shows configuration
operations line by line. Compiler and linker output depends on the toolchain.
Parallel jobs can interleave their output.

Studio enables these diagnostics automatically and saves each run as UTF-8 in
`logs/compilazione-*.log` under the project or Studio workspace. The console
shows the log path at the start. GitHub Actions also runs with detailed
diagnostics. Logs can be large and may contain local paths or environment
values. Review them before sharing.

When the build finishes, `build/Release/` (or `build-linux/Release/` on Linux) contains:

1. `WiiRecomp_Studio.exe` / `WiiRecomp_Studio`: GUI to select the `.dol` and start the build.
2. `wiirecomp.exe` / `wiirecomp`: static recompiler CLI (`.dol` → C++).
3. `Game_Native.exe` / `Game_Native`: the game executable **recompiled to C++** (static recompilation only).

`recompiled_game.cpp` is generated locally by Studio or `wiirecomp.exe` / `wiirecomp` and is not
tracked in git. `Game_Native.exe` / `Game_Native` only exists if it is present and was generated
for the `.dol` in use: a file generated from another game contains functions and hooks that do not
exist in this one.

### Installing Studio (per-OS, customizable)

**Windows — Inno Setup installer.** Download `WiiRecomp_Studio_Setup.exe` from the GitHub release.
The installer is per-user (no administrator rights) and lets you customize:

* the installation directory (default `%LOCALAPPDATA%\Programs\WiiRecomp Studio`);
* Start Menu shortcut and optional Desktop shortcut.

For unattended or scripted installs, pass Inno Setup options, for example:

```powershell
.\WiiRecomp_Studio_Setup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART `
  /DIR="D:\Tools\WiiRecomp Studio" /TASKS="startmenuicon,desktopicon"
```

Uninstall from Windows Settings → Apps, or run `unins000.exe` in the installation directory.
To build the installer locally (requires Inno Setup 6):

```powershell
$env:WII_STUDIO_VERSION = "0.4.17"
$env:WII_STUDIO_EXE = (Resolve-Path build\Release\WiiRecomp_Studio.exe).Path
& "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" /Obuild\installer installer\WiiRecompStudio.iss
```

**Linux — AppImage + customizable local install.** Download
`WiiRecomp_Studio-x86_64.AppImage` from the GitHub release (native Qt 6 build, no Wine). You can:

* run it directly: `chmod +x WiiRecomp_Studio-x86_64.AppImage && ./WiiRecomp_Studio-x86_64.AppImage`;
* install it into any prefix with the helper script (binary in `<prefix>/bin`, optional
  `.desktop` entry and icon in `<prefix>/share`):

```bash
./installer/linux/install.sh --appimage ./WiiRecomp_Studio-x86_64.AppImage --prefix "$HOME/.local"
# custom directory, e.g. /opt/wiirecomp (with sudo) or any writable path:
./installer/linux/install.sh --appimage ./WiiRecomp_Studio-x86_64.AppImage --prefix /opt/wiirecomp
# skip desktop entry/icon:
./installer/linux/install.sh --appimage ./WiiRecomp_Studio-x86_64.AppImage --prefix "$HOME/.local" --no-desktop
# uninstall from the same prefix:
./installer/linux/install.sh --prefix "$HOME/.local" --uninstall
```

`install.sh` also accepts `--binary build-linux/Release/WiiRecomp_Studio` to install a source
build, and without `--appimage`/`--binary` it auto-detects a built AppImage or source binary in
the repository. Compiling a game from Studio on Linux requires a local CMake, C++ compiler,
pkg-config, SDL2 and OpenSSL development packages (`libsdl2-dev`, `libssl-dev` on Debian/Ubuntu).

**Source build (both OSes):** launch `build/Release/WiiRecomp_Studio.exe` on Windows or
`build-linux/Release/WiiRecomp_Studio` on Linux.

---

## 🖥️ Using the GUI: WiiRecomp Studio

**WiiRecomp Studio** simplifies the process from a `.dol` file to a recompiled native executable:

1. Install or launch Studio as described in
   [Installing Studio](#-installing-studio-per-os-customizable): `WiiRecomp_Studio_Setup.exe` on
   Windows, the AppImage or `installer/linux/install.sh` on Linux, or the source build.
2. Drag a `.dol` (or `.wbfs`/`.iso`) into the window or click **"Sfoglia..."** (Browse).
3. Click **"Ricompila in EXE"** (Recompile):
   - the system performs the static PowerPC → C++ translation;
   - it invokes CMake and the C++ compiler to produce `Game_Native.exe` on Windows or
     `Game_Native` on Linux;
   - every step and all compiler output appear in real time in the lower console.
     Use **Info**, **Warning**, and **Errori** to show or hide each level. Messages are
     white, yellow, and red respectively. The console scrolls vertically.
     **Copia log** copies the visible messages, and **Pulisci log** clears the console.
     The complete build log remains on disk.
4. When done, click **"Avvia gioco"** (Launch game).

There is no compiler-free mode: CMake and an installed C++ toolchain are always required.
Studio is fully self-contained, though: the static recompiler is linked into it
and the native runtime sources are embedded as resources. Launched inside a repository checkout
it builds there; launched on its own it extracts the runtime into
`%LOCALAPPDATA%\WiiRecomp\versions\<version>-<commit>` on Windows or
`$XDG_DATA_HOME/WiiRecomp/versions/<version>-<commit>` (default `~/.local/share/...`) on Linux,
configures the build on first use, and works there — no separate source tree or `wiirecomp` needed.

Use **Controlla aggiornamenti** in the Studio window to check GitHub. On Windows, when an update is
available, choose **Aggiorna ora** to download and install it, or **Apri pagina della release**
to view it on GitHub. Studio restarts after installation. Versions before 0.4.9 require
installing the first setup manually. The installer is per-user and can be removed from
Windows Settings. On Linux the same button opens the release page when a newer version exists;
download the new AppImage and, if installed, re-run `installer/linux/install.sh` with it. Each Studio build uses its own workspace. Previous workspaces and their
files remain available, including older `WiiRecomp_Workspace` folders next to older copies.

Compilation uses every core: the generated C++ is split into at least one translation unit per
physical core, and into more when needed to keep each unit under ~1.5 MiB of generated C++
(balanced by function size; large DOLs would otherwise make each compiler instance hold a huge
front-end tree and exhaust RAM when built in parallel). The runtime headers are precompiled
(PCH), and the build runs with `cmake --build --parallel`. This is a pure build-time
optimization — the resulting executable is unchanged. The CLI accepts `--split N` as the minimum
TU count, or `--split auto` (the default) to choose by size (small inputs stay single-file) for
scripting.

---

## 💻 Command-line usage (CLI)

If you prefer command-line tools or want to script the pipeline:

### 1. Translate the .DOL into C++ code
**Windows:**
```powershell
.\build\Release\wiirecomp.exe path\to\game.dol recompiled_game.cpp
```
**Linux:**
```bash
./build-linux/Release/wiirecomp path/to/game.dol recompiled_game.cpp
```

*Optional:* if you have a symbol map file:

```powershell
.\build\Release\wiirecomp.exe path\to\game.dol recompiled_game.cpp --symbols symbols.map
```
```bash
./build-linux/Release/wiirecomp path/to/game.dol recompiled_game.cpp --symbols symbols.map
```

### 2. Copy the DOL file for the static sections
**Windows:**
```powershell
Copy-Item path\to\game.dol build\Release\boot.dol -Force
```
**Linux:**
```bash
cp path/to/game.dol build-linux/Release/boot.dol
```

### 3. Build the native executable
**Windows:**
```powershell
cmake --build build --config Release --target Game_Native
```
**Linux:**
```bash
cmake --build build-linux --parallel --target Game_Native
```

### 4. Run
**Windows:**
```powershell
.\build\Release\Game_Native.exe
```
**Linux:**
```bash
./build-linux/Release/Game_Native
```

The runtime reads `game_path.txt` next to the executable or `boot.dol` in `build/Release/`
(Windows) or `build-linux/Release/` (Linux).

---

## ⚙️ Runtime configuration (`config.ini`)

For `cube_wiimote.dol`, move the pointer within the focused game window to press
the corresponding Wiimote directions. The central 30% of each axis is neutral.
The left and right mouse buttons map to A and B. Recompile the DOL in Studio
after updating WiiRecomp to include the runtime changes.

The `config.ini` file lets you customize the execution experience:

```ini
# Graphics
width=1920
height=1080
fullscreen=0
vsync=1
aspectRatio=0
deinterlace=weave
gx_filter=hw
gx_backend=d3d12
targetFps=60

# Audio
masterVolume=1.0

# Input
extension=nunchuk
```

---

## 📄 Legal notes and license

This project is published for software research and preservation. The repository contains only
the recompiler and runtime source: no binary, firmware, key or resource covered by Nintendo or
third-party copyright. Running it requires a legitimate copy of the game and the original disc
image. The code license has not been chosen yet: it will be stated in a `LICENSE` file.

---

## 🚩 Known limitations

* **1:1 visual parity with the Wii has not been reached.** The GX rasterizer is a
  reimplementation, not a hardware clone. Bilinear texture filtering (`GX_LINEAR` magnification
  and minification), mipmap selection with point/linear mip filtering and LOD bias/clamping, and
  EFB dithering are implemented; anisotropic filtering, EFB pixel-format quantisation when
  dithering is off, texture-copy filtering/deflicker, VI gamma and the 1-pixel behaviour of shared
  triangle edges are not. The error has **never been measured**:
  the comparison tool (`tools/frame_diff.py`) and the deterministic capture switches exist, the
  baseline numbers do not, so the gap is known qualitatively, not numerically. Declared target:
  **L0** (geometric parity) as the short-term goal and **L1** (static shading) as the direction;
  **L3** (bit-exact) is out of scope. Gap list with code locations, measurement plan and priorities:
  [docs/visual-parity-plan.md](docs/visual-parity-plan.md).
* **One reference title.** FIFA 15 is the only game brought to gameplay; the compatibility list
  ([docs/COMPATIBILITY.md](docs/COMPATIBILITY.md), item 07.051) contains only that title.
* **GPU emulated on the CPU.** There is no GX backend on Direct3D 12/Vulkan: rasterization is
  software (`gx_fifo.hpp`). It is the main bottleneck.
* **libogc hooks not matched on the reference title:** `[HOOKS] Funzioni libogc riconosciute:
  0/41` in the FIFA 15 log (RVL SDK). The resolver works, but the reference signatures come from
  a different toolchain (X004, `wip`). On the bare-metal libogc test target `cube.dol` the resolver
  matches 4/41, including the inlined variants of `video_setnextfb`/`video_waitvsync`
  (`tests/test_libogc_resolver.cpp`); the remaining 29 keys do not exist in that binary.
* **AX audio not verified on a title:** AX/IIR filters, surround, ARAM DMA and 48 kHz host
  output are implemented and tested on synthetic PB streams (03.021–03.024 `done`), but the
  FIFA 15 log shows no AX voices: on that title the AX path remains unexercised.
* **Partial exceptions and cache:** FPU-unavailable, alignment and most program exceptions are
  not raised; `dcbf`/`dcbst`/`dcbt` are NOPs and the locked cache is missing (01.007, 01.008).
  FPSCR exception flags are not modeled.
* **VI:** the TV format (VI_DCR) selects refresh rate (PAL 50 Hz / NTSC 60 Hz), beam lines and
  XFB height (576/480); TFBL/BFBL are decoded separately. `TFBL != BFBL` is **not** treated as
  "two half-frames" by default: titles (libogc among them) often rewrite only TFBL, using it as a
  double buffer while BFBL keeps an older address, so both pointers differ while every buffer holds
  a full frame. Presenting only the current field's rows ("one row on, one row off") halved the
  vertical resolution and cut the console font's glyphs in half — their 1-pixel horizontal strokes
  disappeared entirely; the runtime now presents the whole current buffer and `WII_FIELDS=separate`
  restores the old half-frame path for titles with genuinely separate field buffers. A single-buffer
  interlaced XFB (`TFBL == BFBL`, the normal case) is presented **woven**: the whole frame, no
  row is ever blanked — the previous "one row on, one row off" scan halved vertical resolution
  at 30 Hz and made 1-pixel glyph strokes look broken; `WII_DEINTERLACE=bob` (or
  `deinterlace=bob` in `config.ini`) switches to line doubling of the current field. The VI
  vertical beam register (`0xCC00202C`) is derived from the real timebase (frame period
  `60750000/viRefreshHz`), so a guest vsync poll waits for the next retrace instead of advancing on
  every read; the presenter snapshots the XFB before the YUYV→RGBA conversion and uploads/presents
  one frame per new guest frame (`Present(1)`), so the buffer stays quiescent while it is copied.
  The D3D12 (Windows) and SDL2 (Linux) presenters apply letterboxing to the configured aspect
  ratio, and `WII_PRESENT_DUMP=<file.bmp>` saves the presented frame (post YUYV→RGBA, at XFB
  resolution, before the presenter rescale) as an input for frame comparisons with Dolphin
  (04.031 `done`). For repeatable captures:
  `WII_DUMP_FRAME=<N>` writes that single presented frame (to the `WII_PRESENT_DUMP` path),
  `WII_XFB_DUMP=<path>` writes the raw YUYV XFB next to a `.txt` with its dimensions, and
  `WII_QUIT_AFTER=<N>` exits after N presented frames; `python tools/frame_diff.py a.bmp b.png
  --align 3 --json report.json` compares two frames (see `--selftest` and the tool's docstring).
  A dump is a comparison aid, not evidence of parity: see
  [docs/visual-parity-plan.md](docs/visual-parity-plan.md).
* **Presenter upscaling:** the XFB (640×480 or 640×576) is scaled to the window sampling at texel
  centres (`WII_PRESENT_FILTER=sharp`, the default): every framebuffer row keeps full brightness,
  which is what the 8×16 font the libogc console writes straight into the framebuffer needs — a
  bilinear upscale smears each 1-pixel glyph row over 2–3 rows, and the baseline row (the last
  inked row of every glyph) ends up at half brightness, so the text looked cut off at the bottom.
  Pixels are crisp and 3D edges are blockier; `WII_PRESENT_FILTER=linear` restores the old bilinear
  filter. The texel-centre snap is applied only while upscaling: when the window is smaller than
  the XFB (a 720-pixel frame in a ~700-pixel viewport, for instance) nearest sampling would skip
  whole columns and break the glyph strokes, so the bilinear filter is kept in that case. The default `aspectRatio` in `config.ini` is now `0` (Auto, the aspect from the VI timing
  registers, no distortion, like Dolphin's default); `-1` (ForceWide) stretches a 4:3 frame to
  fill a 16:9 window, which widens every glyph by ~33%.
* **Texture filtering:** GX `TexMode0` (all eight maps, BP `0x80-0x87`/`0xA0-0xA7`) decodes the
  wrap modes, magnification/minification/mipmap filters, `diag_lod`, signed LOD bias, `max_aniso`
  and `lod_clamp`; `TexMode1` decodes min/max LOD. With `GX_LINEAR` the sampler does a 4-tap
  bilinear fetch (half-texel offset, hardware wrap rules), and with mip filtering enabled it
  decodes the mip chain, computes screen-space LOD from derivatives and samples point or linear
  mip levels (trilinear blend), covered by `tests/test_gx_visual.cpp` and
  `tests/test_gx_runtime.cpp`. Limitations remain: anisotropic filtering is not implemented
  (`max_aniso` is parsed but filtering stays isotropic); TCG texture-coordinate scale registers
  (`BP 0x30-0x3F`) are not decoded, so the auto scale is assumed to equal the level-0 texture
  size; and the indirect LOD offset (`indUtcLod`) is not resolved or applied. With
  `mipmapFilter == None` the single-texture raster fast path still uses bilinear sampling when
  mag/min filtering is linear, while the legacy 6-argument `EvaluateTEV` and multi-texture
  non-mip paths remain point-sampled. `gx_filter=fast` in `config.ini` (or `WII_GX_FILTER=fast`;
  the legacy `WII_TEX_FILTER=nearest` still works) ignores the filter bits and forces point
  sampling of level 0: it is the quick way to tell a filtering problem from a content problem,
  and the fast path when frame rate matters. `gx_filter=hw` (default) follows the `TexMode0`
  filter bits. Mip/LOD parity (S3) has not been measured against Dolphin or hardware yet
  (02.013, 02.015).
* **EFB dithering and pixel format:** `CMODE0` bit 2 (dither) is decoded and applied on the EFB
  write as the hardware 2x2 Bayer matrix followed by RGBA6 quantisation. Quantisation runs only
  together with dithering, so with dithering off the EFB keeps 8 bits and `RGBA6`/`RGB565` targets
  are not quantised (02.016, gap G6 in the parity plan).
* **Networking and SD with limits:** SO sockets, KD boot and NCD configuration
  (`/dev/net/ncd/manage`, persisted in `nand/shared2/sys/net/02/config.dat`) are routed to host
  sockets (Winsock on Windows, POSIX on Linux) and `/dev/sdio` uses a local `sd.img` image; for mail and WiiConnect24 downloads, the
  account state machine and WC24 error paths are implemented (the servers have been offline since
  2013). The USB stack exposes a virtual HID keyboard on `/dev/usb/oh0` and `/dev/usb/hid`
  (host keyboard reports), while `/dev/usb/ven` correctly enumerates zero devices: real host USB
  devices (instruments, Wii Speak, storage) are not connected (05.036, 05.038 `wip`). MotionPlus,
  accelerometer (synthetic tilt/shake from mouse and stick) and Nunchuk accelerometer are
  implemented (06.042–06.045 `done`).
* **NAND/update partition not supported:** no title or channel installation (X003); saves go to
  the local `nand/` folder. Host-side parsers cover ARC/U8 archives, TPL textures, BRRES
  directories and TEX0/MDL0 contents (header, properties, sections, materials, objects), BRLYT
  (sections and pane tree) and the CHR0/CLR0/PAT0/SRT0/SHP0/VIS0/SCN0 animation chunks (header,
  entries and key tracks), plus complete BRLYT material bodies (mat1 bitfields: texture map, SRT,
  texgen, channel control, swap table, TEV/indirect stages, alpha compare, blend); only
  writing/authoring these formats is out of scope (04.032, 04.033 `wip`).
* **No per-subsystem regression suite:** harnesses exist (`tools/test_emu.py`, CTest on
  REL/Wiimote/asset formats/AX/IOS) but not a complete homebrew suite (07.050 `wip`).

Per-item details, with code evidence: [TRACKING.md](TRACKING.md).

## ❓ FAQ

**"So is it native or not?"**
The game's code is: it is recompiled to C++ and built into an x86-64 binary that executes its
instructions without a CPU emulator. The platform is not: GPU, audio and IOS are reimplemented
(HLE/software). "Native" without saying *what* is ambiguous, and in this project's documentation
it is used only with the meaning from the table in
[⚖️ "Native", "recompiled", "emulated"](#-native-recompiled-emulated-what-these-words-mean-here).

**"Is it a complete recompilation?"**
The CPU is (AOT recompilation: 7,282 functions generated for the reference title). The rest is
not: GX emulated on the host GPU (DirectX 12 on Windows, CPU fallback), software AX mixer, IOS reimplemented without an ARM core. No known
recomp project is "complete" in the strict sense: the part that remains emulated is almost always
the GPU.

**"Is the GPU emulated?"**
Yes. On Windows the GX rasterizer and TEV run on the GPU through DirectX 12 (draw calls with a
generated TEV pixel shader, EFB render target with readback for copies); the FIFO/XF front-end
and lighting stay on the CPU, and any draw the backend rejects falls back to the multi-threaded
CPU rasterizer (default on Linux).

**"Why did it used to say 'zero overhead'?"**
Because the wording was imprecise: the absence of a CPU emulator does not imply the absence of
overhead. Generated code goes through `Read32`/`Write32` for every memory access (range check +
MMIO + `byteswap`) and through `DispatchIndirectBranch` for indirect branches. The documentation
now says so, and the profiler measures it.

**"How many games work?"**
One, brought to gameplay (FIFA 15). Everything else is untested. The page
[docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) contains only that title and explains what is
needed to add another one.

**"Is the code written by AI?"**
Development transparency: section in preparation. The question is open; the answer has not been
written yet.

**"How can I verify this instead of trusting it?"**
[Verify it yourself](#-verify-it-yourself).

---

## 🔬 Verify it yourself

The claims in this README can be checked with three commands and one log.

1. **Execution composition** — run `Game_Native.exe` (Windows) or `Game_Native` (Linux) and read
   the `[PROF]` line every 2 seconds (currently emitted by the Windows runtime only):
   it contains `steps` (instructions executed), `int=` (instructions executed by the fallback
   interpreter), `topOp`, plus `gxProc/gxRast/gxTex/gxCp`. The build is AOT-only: there is no
   dynamic compiler, so `jit=` and `comp=` stay 0.
2. **Where the time goes** — in the same line, `gxRast` (software rasterizer) and `gxTex` explain
   why the emulated GPU dominates: it is the proof that rendering is not native.
3. **Hooks and subsystems** — the `[HOOKS]`, `[VI]`, `[BT-HID]`, `[REL]`, `[D3D12]`/`[SDL2]` lines show
   which parts are reimplemented and which are hooked.

A worked example on the bare-metal `cube.dol` target is in
`docs/evidence/cube-dol-run.log`: `[HOOKS] 4/41`, `[PROF2] ... step=0.0ms ... disp=0/0`
(the main loop runs in the translated code, no fallback dispatch) and the VI XFB address.

Reproducibility: `native_runtime.log` is **not** versioned (it is in `.gitignore`), so references
to that file cannot be verified by an outside reader. TRACKING.md entries point to repository
files and symbols.

---

## 🩺 Troubleshooting

### Screen full of colored noise (or dark) when a `.dol` starts
The runtime displays, as the image, the memory pointed to by the XFB address. If that address is
wrong, you see "noise". Typical causes and checks:

1. **Stale `recompiled_game.cpp`.** It must be regenerated for *every* `.dol` (WiiRecomp Studio
   does this on each build, or run `wiirecomp.exe game.dol recompiled_game.cpp` on Windows /
   `wiirecomp game.dol recompiled_game.cpp` on Linux). A
   `recompiled_game.cpp` generated from another DOL contains hooks for addresses that do not
   exist in this DOL.
2. **Unrecognized libogc functions.** The recompiler finds functions to hook *by signature* (not
   by address) and prints `[LIBOGC] Funzioni libogc riconosciute: N/M`. If
   `VIDEO_SetNextFramebuffer` is not found, the DOL uses a libogc version different from the
   reference one. Two kinds of line follow, and neither means the build is broken:
   * `opzionale : <nome>` — the function is not hooked (its output stays inside the game, e.g.
     `printf` when the console write is not redirected), which is harmless;
   * `allocatore libc: originale del DOL (cluster incompleto: ...)` — `malloc`/`free`/`calloc`/
     `sbrk_r` must be hooked *all together or not at all*: a native `malloc` freed by the game's
     `free` (or the reverse) would corrupt the heap. When a single one cannot be resolved, every
     heap hook is dropped on purpose and the game keeps its own allocator. Signatures are regenerated with
   `python tools/gen_signatures.py recompiled_game.cpp include/libogc_signatures.hpp`, starting
   from a `recompiled_game.cpp` generated from the reference DOL.
3. **Game console.** At startup the `[HOOKS] ...` and `[VI] XFB (...) = 0x...` lines are printed:
   they show which hooks are active and which framebuffer was registered. The full log is in
   `native_runtime.log`.

The renderer no longer draws an invalid XFB (not 32-byte aligned or outside RAM): in that case you
only see the dark background.
