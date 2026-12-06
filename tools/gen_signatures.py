#!/usr/bin/env python3
"""
Genera include/libogc_signatures.hpp: firme "relocabili" delle funzioni libogc/newlib
che il ricompilatore deve intercettare (hook).

Perche' esiste: gli indirizzi (0x80018F5C, 0x8001ACF8, ...) cambiano da un DOL all'altro.
Usarli cosi' come sono significa agganciare funzioni sbagliate in qualsiasi DOL diverso
da quello di riferimento. Le firme invece identificano la funzione dal suo CODICE.

Uso:
    python tools/gen_signatures.py recompiled_game.cpp [include/libogc_signatures.hpp]

Il file recompiled_game.cpp di input deve essere stato generato dal DOL di riferimento
(contiene i commenti /* 0xADDR: 0xWORD */ con le istruzioni originali).
"""
import re, sys

# chiave -> indirizzo nel DOL di riferimento
HOOKS = {
    "crt0":            0x80004020,
    "init_cpp":        0x80004170,
    "init_user_rt":    0x80005634,
    "init_array":      0x8003D780,
    "register_frame":  0x8003A084,
    "vi_write_i2c":    0x8001815C,
    "vi_init_encoder": 0x8001952C,
    "video_init":      0x800197F8,
    "con_initex":      0x800187F4,
    "video_setnextfb": 0x80018F5C,
    "video_waitvsync": 0x80018DE0,
    "arena1lo":        0x8001ACF8,
    "arena1hi":        0x8001AD30,
    "subsys_init":     0x8001A89C,
    "lwp_heap_alloc":  0x8001773C,
    "lwp_dispatch_a":  0x80016BF0,
    "lwp_dispatch_b":  0x80016C78,
    "lwp_misc":        0x800255BC,
    "wpad_init":       0x80007630,
    "wpad_a":          0x80007928,
    "wpad_b":          0x800079B8,
    "wpad_c":          0x800079E0,
    "wpad_d":          0x80007904,
    "ipc_a":           0x8001C5E0,
    "ipc_b":           0x8001C57C,
    "ipc_init":        0x8001D5EC,
    "dsp_init":        0x8001B744,
    "sys_init":        0x8001B8FC,
    "memalign":        0x80032D44,
    "memalign_r":      0x80030490,
    "free":            0x80031604,
    "free_r":          0x80030588,
    "exit":            0x800329A4,
    "sbrk_r":          0x80020290,
    "abort":           0x8002ED58,
    "calloc":          0x8002FF14,
    "calloc_r":        0x800302D0,
    "malloc":          0x800315D4,
    "malloc_r":        0x8003064C,
    "write_r":         0x8003D6C4,
}

MIN_WORDS = 12                      # sotto questa soglia le firme sono troppo generiche
LENGTHS = (12, 16, 24, 32, 48, 64)

def mask_word(w):
    """Maschera le parti che cambiano con la posizione/linking (immediati, target di salto)."""
    op = w >> 26
    if op == 18:                    # b / bl / ba / bla : azzera LI
        return (w & 0xFC000003, 0xFC000003)
    if op == 16:                    # bc : azzera BD
        return (w & 0xFFFF0003, 0xFFFF0003)
    # forme D con immediato/spiazzamento a 16 bit (addi, lis, ori, lwz, stw, lfd, ...)
    if op in (7, 8, 10, 11, 12, 13, 14, 15, 24, 25, 26, 27, 28, 29) or 32 <= op <= 55:
        return (w & 0xFFFF0000, 0xFFFF0000)
    return (w, 0xFFFFFFFF)

def main():
    if len(sys.argv) < 2:
        print(__doc__); sys.exit(1)
    src_path = sys.argv[1]
    out_path = sys.argv[2] if len(sys.argv) > 2 else "include/libogc_signatures.hpp"
    src = open(src_path, encoding="utf-8", errors="replace").read()

    words = {}
    for m in re.finditer(r"/\* 0x([0-9A-Fa-f]{8}): 0x([0-9A-Fa-f]{8}) \*/", src):
        words[int(m.group(1), 16)] = int(m.group(2), 16)
    if not words:
        sys.exit("Nessuna istruzione trovata: il file non e' un output di wiirecomp?")
    addrs = sorted(words)

    def sig(addr, n):
        out = []
        for i in range(n):
            w = words.get(addr + 4 * i)
            if w is None:
                return None
            out.append(mask_word(w))
        return out

    def matches(s):
        hits = []
        for a in addrs:
            ok = True
            for i, (v, m) in enumerate(s):
                w = words.get(a + 4 * i)
                if w is None or (w & m) != v:
                    ok = False
                    break
            if ok:
                hits.append(a)
        return hits

    entries = []
    for key, addr in HOOKS.items():
        if addr not in words:
            print(f"[!] {key}: 0x{addr:08X} non presente nel file, saltata")
            continue
        chosen = None
        for n in LENGTHS:
            s = sig(addr, n)
            if s is None:
                break
            if matches(s) == [addr]:
                chosen = s
                break
        if chosen is None:
            print(f"[!] {key}: nessuna firma univoca, saltata")
            continue
        entries.append((key, addr, chosen))
        print(f"[ok] {key:16s} 0x{addr:08X}  {len(chosen)} parole")

    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("// AUTO-GENERATO da tools/gen_signatures.py - NON MODIFICARE A MANO\n")
        f.write("// Firme relocabili (immediati e target di salto mascherati) delle funzioni libogc/newlib da agganciare.\n")
        f.write("#pragma once\n#include <cstdint>\n#include <cstddef>\n\nnamespace WiiPort {\n\n")
        f.write("struct LibogcSignature {\n    const char* key;\n    uint32_t refAddr;   // indirizzo nel DOL di riferimento\n"
                "    uint32_t count;\n    const uint32_t* value;\n    const uint32_t* mask;\n};\n\n")
        for key, addr, s in entries:
            f.write(f"static const uint32_t kSigV_{key}[] = {{ " + ", ".join(f"0x{v:08X}" for v, _ in s) + " };\n")
            f.write(f"static const uint32_t kSigM_{key}[] = {{ " + ", ".join(f"0x{m:08X}" for _, m in s) + " };\n")
        f.write("\nstatic const LibogcSignature kLibogcSignatures[] = {\n")
        for key, addr, s in entries:
            f.write(f'    {{ "{key}", 0x{addr:08X}, {len(s)}, kSigV_{key}, kSigM_{key} }},\n')
        f.write("};\nstatic const size_t kLibogcSignatureCount = sizeof(kLibogcSignatures) / sizeof(kLibogcSignatures[0]);\n\n} // namespace WiiPort\n")
    print(f"Scritto {out_path} con {len(entries)} firme")

if __name__ == "__main__":
    main()
