---
name: build-run-log
description: Build a requested WiiRecomp CMake target in Release, launch the game with tools/run_game.py under a timeout, save the complete log to a file, and report only the first compile error, new compiler warnings, and the last relevant runtime log lines. Use when asked to build, run, or inspect a build/runtime log.
---

# Build, run and log

Keep the build and runtime logs on disk, and keep the reply short: first compile
error, new warnings, last relevant runtime lines.

## 1. Build the requested target in Release

Use the exact target name requested (available targets: `wiirecomp`,
`WiiRecomp_Studio`, `Game_Native`; with `-DWII_BUILD_TESTS=ON` also
`WiiRecomp_Tests`). Never invent a target. Create a timestamped log directory
first:

```powershell
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$logDir = "run_out/build-run-log/$stamp"
New-Item -ItemType Directory -Force $logDir | Out-Null
```

`run_out/` is git-ignored, so full logs stay out of git. Build output goes to
`<logDir>/build.log`.

**Windows** (MinGW Makefiles with the installed LLVM-MinGW toolchain; binaries land in `build/Release/`):

```powershell
# Configure only if build/CMakeCache.txt is missing. Add -DWII_BUILD_TESTS=ON for WiiRecomp_Tests.
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DWII_BUILD_TESTS=OFF
cmake --build build --parallel --target <Target> 2>&1 | Tee-Object -FilePath "$logDir/build.log"
$buildCode = $LASTEXITCODE
```

If you must use the Visual Studio generator, pass `-G "Visual Studio 17 2022" -A x64`
explicitly (the CMake on PATH otherwise defaults to Ninja, which rejects `-A x64`)
and use `--config Release`. On MSVC, `WiiRecomp_Studio` and `wiirecomp` currently
fail at `src/recompiler/main.cpp(70,73)` (`std::max` vs `windows.h` macros).

**Linux** (binaries land in `build-linux/Release/`):

```bash
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release -DWII_BUILD_TESTS=ON
set -o pipefail
cmake --build build-linux --parallel --target <Target> 2>&1 | tee "$logDir/build.log"
buildCode=$?
```

The build must be Release (`--config Release` / `-DCMAKE_BUILD_TYPE=Release`).

### Report compile results

- **If the build fails:** find the first compiler/linker error in `build.log`
  (`error C....`, `fatal error`, `error:` or linker `error LNK....`) and report
  only that error with its file:line and message, plus `build.log` path and exit
  code. Do not paste the rest of the output, and stop here.
- **If the build succeeds:** extract warnings (`warning C....`, `warning:`),
  normalize each to `file(line): warning ...` and deduplicate. Compare with the
  previous `build-warnings.txt` under `run_out/build-run-log/` (baseline), then
  save the current list as `<logDir>/build-warnings.txt`. Report only warnings
  not present in the baseline; if no baseline exists, say so and report the
  warning count and the unique warnings briefly. Never list unchanged warnings.

## 2. Run with `tools/run_game.py` and a timeout

`run_game.py` is Windows-only and drives the windowed runtime
(`Game_Native.exe` or `WiiRecomp_Studio.exe`). It always needs `--duration`:
this is the timeout, after which the script terminates (then kills) the process.
Never start the runtime without `--duration`.

`run_game.py` deletes and rewrites `native_runtime.log` in the current working
directory at every launch, and prints only the last 25 lines. Therefore run it
from a dedicated working directory so the repo-root `native_runtime.log` is not
clobbered and the full log is kept:

```powershell
$runDir = Join-Path $logDir 'run'
New-Item -ItemType Directory -Force $runDir | Out-Null
$exe = (Resolve-Path 'build/Release/<Exe>').Path
# $disc: user-provided path; otherwise reuse the path in build/Release/game_path.txt (or boot.dol next to the exe)
Push-Location $runDir
python "$repo\tools\run_game.py" --exe "$exe" [--disc "$disc"] --duration 30 --outdir "$runDir\shots" *>&1 | Tee-Object -FilePath "$logDir\run_game.log"
Pop-Location
# Full runtime log is $runDir\native_runtime.log; copy it to an archive name before any re-run:
Copy-Item "$runDir\native_runtime.log" "$logDir\runtime-full.log"
```

Use an absolute `$repo` path (the repo root). `--duration` is in seconds and
must be positive (default 30 if the user does not specify one). Use `--keys`
and `--shots` only when requested. Do not use `run_game.py` for `wiirecomp`
(CLI, no window). On Linux `run_game.py` is unavailable: use
`timeout --kill-after=5s <seconds> ./build-linux/Release/<Exe>` with the same
log-saving approach, and label it as not using `run_game.py`.

### Report runtime results

Read the full log from disk (`<logDir>/runtime-full.log`) and report:

- whether `run_game.py` reported an early `[EXIT]` or reached the timeout;
- any error/crash lines (`ERR`, `FATAL`, `crash`, unhandled exception);
- the last ~15-25 relevant lines (skip repetitive inspection spam such as
  `[FIBER] switch`, `[IPCTRACE]`, `[BT-IOCTL...]` and heartbeat loops);
- the full log path (`<logDir>/runtime-full.log`) and build log path.

Do not paste the entire log.
