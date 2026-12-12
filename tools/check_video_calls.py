with open('boot(1).dol', 'rb') as f:
    dol = f.read()

import struct
text0_off = struct.unpack('>I', dol[0:4])[0]
text0_addr = struct.unpack('>I', dol[0x48:0x4C])[0]

def inspect_calls(func_addr, max_len=1000):
    foff = text0_off + (func_addr - text0_addr)
    for i in range(0, max_len, 4):
        w = struct.unpack('>I', dol[foff+i:foff+i+4])[0]
        a = func_addr + i
        if w == 0x4E800020:
            print(f"  blr at 0x{a:08X}")
            break
        if (w & 0xFC000003) == 0x48000001: # bl
            simm = w & 0x03FFFFFC
            if simm & 0x02000000:
                simm -= 0x04000000
            target = a + simm
            print(f"  0x{a:08X}: bl 0x{target:08X}")

print("=== Calls in Choices VIDEO_Init (0x80021284) ===")
inspect_calls(0x80021284)
