import struct, sys
sys.path.insert(0, 'tools/scratch')
from disasm_addr import parse_dol

dol = parse_dol(sys.argv[1])
# find mtspr/mfspr to SPR 22 (DEC) and SPR 18/19 (?? tb) writers: op31, xo 467 mtspr / 339 mfspr
for base, data in dol['sections']:
    for off in range(0, len(data) - 3, 4):
        w = struct.unpack('>I', data[off:off+4])[0]
        if (w >> 26) != 31:
            continue
        xo = (w >> 1) & 0x3FF
        spr = ((w >> 16) & 31) | ((w >> 11) & 31) << 5
        if spr == 22 and xo in (467, 339):
            kind = 'mtspr DEC' if xo == 467 else 'mfspr DEC'
            print(f"{base+off:#010x}: {kind} word={w:#010x}")
print("done")
