with open('boot(1).dol', 'rb') as f:
    dol = f.read()

import struct
text0_off = struct.unpack('>I', dol[0:4])[0]
text0_addr = struct.unpack('>I', dol[0x48:0x4C])[0]
text0_size = struct.unpack('>I', dol[0x90:0x94])[0]

# In boot(1).dol:
# memalign is at 0x8003697C
# _memalign_r is at 0x80037410
# What does _memalign_r call?
def inspect_calls(func_addr, max_len=1000):
    foff = text0_off + (func_addr - text0_addr)
    for i in range(0, max_len, 4):
        w = struct.unpack('>I', dol[foff+i:foff+i+4])[0]
        a = func_addr + i
        if w == 0x4E800020:
            print(f"  0x{a:08X}: blr")
            break
        if (w & 0xFC000003) == 0x48000001: # bl
            simm = w & 0x03FFFFFC
            if simm & 0x02000000:
                simm -= 0x04000000
            target = a + simm
            print(f"  0x{a:08X}: bl 0x{target:08X}")
        elif (w & 0xFC000003) == 0x48000000: # b
            simm = w & 0x03FFFFFC
            if simm & 0x02000000:
                simm -= 0x04000000
            target = a + simm
            if target < func_addr or target > func_addr + max_len:
                print(f"  0x{a:08X}: b 0x{target:08X} (tail call)")

print("=== Calls in _memalign_r (0x80037410) ===")
inspect_calls(0x80037410)
