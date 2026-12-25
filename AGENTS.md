# WiiRecomp

## Mandatory workflow

- **CodeGraph (mandatory):** `.codegraph/` is present and must be used. Before grep/find or reading files to understand or locate code, run `codegraph explore "<symbol names or question>"` (or use the `codegraph_codegraph_explore` MCP tool when available). Name files/symbols in the query to get verbatim source with line numbers. Skip CodeGraph only if `.codegraph/` is missing.
- **Ponytail (mandatory):** Follow `.agents/rules/ponytail.md` on every task. Default to the smallest complete change, prefer the smallest clear fix over broad refactors, and in replies name what was skipped and any risk. Use ponytail skills (`/ponytail`, `/ponytail-review`, `/ponytail-audit`, etc.) when applicable.

## Project layout

- `src/` — C++ core: `runtime/`, `recompiler/`, `gui/` (Windows Win32 Studio and Linux Qt6 Studio).
- `include/` — headers; `gx_fifo.hpp` is the GX (GPU) command parser, `native_renderer_d3d12.hpp` the Windows D3D12 backend, `native_renderer_sdl.hpp` the Linux SDL2 backend.
- `tools/` — Python helpers for building, launching and capturing (`run_game.py`).
- `installer/` — Windows Inno Setup installer and Linux AppImage/install helper.
- `tests/` — standalone C++ test programs.
- `CMakeLists.txt` — the cross-platform build; Release binaries land in `build/Release/` (Windows) or `build-linux/Release/` (Linux).
- Never read or edit generated data: `build/`, `nand/`, `run_out/`, `run_diag/`, `__pycache__/`, root `*.log` (except `docs/evidence/*.log`), `*.bmp`, `*.png`, `*.obj`, `*.exe`, `*.wbfs`, `*.dol`.
- One-off investigation scripts live in `tools/scratch/` (`disasm_*`, `check_*`, `compare_*`, `trace_*`, `test_*`, `find_*`, `search_*`): they are not part of the toolchain.
