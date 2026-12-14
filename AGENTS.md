# WiiRecomp

- `src/` — C++ core: `runtime/`, `recompiler/`, `gui/`.
- `include/` — headers; `gx_fifo.hpp` is the GX (GPU) command parser, `native_renderer_d3d12.hpp` the D3D12 backend.
- `tools/` — Python helpers for building, launching and capturing (`run_game.py`).
- `tests/` — standalone C++ test programs.
- `CMakeLists.txt` — the build; Release binary lands in `build/Release/`.
- Never read or edit generated data: `build/`, `nand/`, `run_out/`, `run_diag/`, `__pycache__/`, root `*.log` (except `docs/evidence/*.log`), `*.bmp`, `*.png`, `*.obj`, `*.exe`, `*.wbfs`, `*.dol`.
- One-off investigation scripts live in `tools/scratch/` (`disasm_*`, `check_*`, `compare_*`, `trace_*`, `test_*`, `find_*`, `search_*`): they are not part of the toolchain.
