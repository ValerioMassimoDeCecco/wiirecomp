import struct, sys
sys.path.insert(0, 'tools/scratch')
from disasm_addr import parse_dol

dol = parse_dol(sys.argv[1])
for base, data in dol['sections']:
    for off in range(0, len(data) - 3, 4):
        w = struct.unpack('>I', data[off:off+4])[0]
        addr = base + off
        # addi rD, r13, -0x7e10  (s_sleepQueue)
        if (w >> 26) == 14 and ((w >> 16) & 31) == 13 and (w & 0xFFFF) == 0x81F0:
            print(f"{addr:#010x}: addi r{(w>>21)&31}, r13, -0x7e10  word={w:#010x}")
print("done")
