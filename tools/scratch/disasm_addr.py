"""Disassemble a range of a big-endian PowerPC DOL with capstone.

Usage: python tools/scratch/disasm_addr.py <dol> <hex_addr> [count]
"""
import struct
import sys

from capstone import Cs, CS_ARCH_PPC, CS_MODE_32, CS_MODE_BIG_ENDIAN


def parse_dol(path):
    with open(path, 'rb') as f:
        data = f.read()
    text_offsets = struct.unpack('>7I', data[0:28])
    data_offsets = struct.unpack('>11I', data[28:72])
    text_addrs = struct.unpack('>7I', data[72:100])
    data_addrs = struct.unpack('>11I', data[100:144])
    text_sizes = struct.unpack('>7I', data[144:172])
    data_sizes = struct.unpack('>11I', data[172:216])
    bss_addr, bss_size, entry = struct.unpack('>3I', data[216:228])
    sections = []
    for i in range(7):
        if text_sizes[i]:
            sections.append((text_addrs[i], data[text_offsets[i]:text_offsets[i] + text_sizes[i]]))
    for i in range(11):
        if data_sizes[i]:
            sections.append((data_addrs[i], data[data_offsets[i]:data_offsets[i] + data_sizes[i]]))
    return {'entry': entry, 'bss_addr': bss_addr, 'bss_size': bss_size,
            'sections': sections}


def read_bytes(dol, addr, count):
    for base, data in dol['sections']:
        if base <= addr and addr + count <= base + len(data):
            off = addr - base
            return data[off:off + count]
    raise KeyError(hex(addr))


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    dol = parse_dol(sys.argv[1])
    addr = int(sys.argv[2], 0)
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 16
    md = Cs(CS_ARCH_PPC, CS_MODE_32 | CS_MODE_BIG_ENDIAN)
    for ins in md.disasm(read_bytes(dol, addr, count * 4), addr):
        print(f'0x{ins.address:08X}: {ins.mnemonic:8s} {ins.op_str}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
