"""Locate the load base of Game_Native.exe from a raw stack trace and resolve symbols.

Usage: python tools/scratch/resolve_stack.py <addr> [<addr> ...]
Addresses are the hex values printed by CaptureStackBackTrace.
Symbols come from build/Release/Game_Native.map.

The base is derived from the known RVA of Func_0x8001BF3C (the halt loop) and then
every frame is resolved against the map's public symbols.
"""
import re
import sys

MAP = 'build/Release/Game_Native.map'
PREFERRED = 0x140000000
HALT_RVA = 0x0011BFF0


def load_symbols():
    syms = []
    pat = re.compile(r'^\s+([0-9a-f]{4}):([0-9a-f]{8})\s+(\S+)\s+([0-9a-f]{16})\s')
    with open(MAP, 'r', errors='replace') as f:
        for line in f:
            m = pat.match(line)
            if not m:
                continue
            name, base = m.group(3), int(m.group(4), 16)
            if base < PREFERRED:
                continue
            syms.append((base - PREFERRED, name))
    syms.sort()
    return syms


def lookup(syms, rva):
    lo, hi = 0, len(syms) - 1
    best = None
    while lo <= hi:
        mid = (lo + hi) // 2
        if syms[mid][0] <= rva:
            best = mid
            lo = mid + 1
        else:
            hi = mid - 1
    if best is None:
        return None
    nxt = syms[best + 1][0] if best + 1 < len(syms) else syms[best][0] + 0x10000
    return syms[best][1], rva - syms[best][0], nxt - syms[best][0]


def main():
    frames = [int(a, 16) for a in sys.argv[1:]]
    syms = load_symbols()
    print(f'{len(syms)} symbols')

    candidates = []
    for fr in frames:
        c = (fr - HALT_RVA) & ~0xFFFF
        rva = fr - c
        if 0 <= rva - HALT_RVA < 0x400:
            candidates.append(c)
    if not candidates:
        print('no candidate base (was Func_0x8001BF3C on the stack?)')
        for fr in frames:
            print(f'  maybe base {((fr - HALT_RVA) & ~0xFFFF):#x}')
        return 1
    base = candidates[0]
    print(f'base={base:#x}')
    for i, fr in enumerate(frames):
        got = lookup(syms, fr - base)
        if got:
            print(f'[{i:2d}] {fr:#x} -> {got[0]}+0x{got[1]:x} (size 0x{got[2]:x})')
        else:
            print(f'[{i:2d}] {fr:#x} -> ?')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
