import struct, sys
sys.path.insert(0, 'tools/scratch')
from disasm_addr import parse_dol

dol = parse_dol(sys.argv[1])
targets = {int(x, 0) for x in sys.argv[2:]}
for base, data in dol['sections']:
    for off in range(0, len(data) - 3, 4):
        w = struct.unpack('>I', data[off:off+4])[0]
        op = w >> 26
        addr = base + off
        if op == 18:  # b / bl
            li = w & 0x03FFFFFC
            if li & 0x02000000:
                li |= 0xFC000000
            tgt = li if (w & 2) else (addr + li)
            tgt &= 0xFFFFFFFF
            kind = 'bl' if (w & 1) else 'b'
            if tgt in targets:
                print(f"{addr:#010x}: {kind} {tgt:#010x}  word={w:#010x}")
        elif op == 16:  # bc / bcl
            bd = w & 0xFFFC
            if bd & 0x8000:
                bd |= 0xFFFF0000
            tgt = bd if (w & 2) else (addr + bd)
            tgt &= 0xFFFFFFFF
            if tgt in targets:
                print(f"{addr:#010x}: bc {tgt:#010x}  word={w:#010x}")
print("done")
