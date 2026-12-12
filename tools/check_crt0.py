with open('boot(1).dol', 'rb') as f:
    dol = f.read()

import struct
text0_off = struct.unpack('>I', dol[0:4])[0]
text0_addr = struct.unpack('>I', dol[0x48:0x4C])[0]

def print_range(addr, count):
    foff = text0_off + (addr - text0_addr)
    for i in range(count):
        a = addr + i*4
        w = struct.unpack('>I', dol[foff+i*4:foff+i*4+4])[0]
        print(f"  0x{a:08X}: 0x{w:08X}")

print("=== Choices 0x80003F00 (Entry) ===")
print_range(0x80003F00, 30)

print("=== Choices 0x80003F78 ===")
print_range(0x80003F78, 30)
