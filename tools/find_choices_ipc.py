with open('boot(1).dol', 'rb') as f:
    dol = f.read()

import struct
text0_off = struct.unpack('>I', dol[0:4])[0]
text0_addr = struct.unpack('>I', dol[0x48:0x4C])[0]
text0_size = struct.unpack('>I', dol[0x90:0x94])[0]

# Search for mfmsr followed by rlwinm .., 17, 15 and mtmsr
hits = []
for i in range(0, text0_size - 16, 4):
    w1 = struct.unpack('>I', dol[text0_off+i:text0_off+i+4])[0]
    # mfmsr rD: 0x7C..00A6
    if (w1 & 0xFC1FFFFF) == 0x7C0000A6:
        w2 = struct.unpack('>I', dol[text0_off+i+4:text0_off+i+8])[0]
        w3 = struct.unpack('>I', dol[text0_off+i+8:text0_off+i+12])[0]
        # check if w2 or w3 is rlwinm rX, rY, 0, 17, 15 (0x54..045E or 0x55..045E or 0x57..045E)
        if (w2 & 0xFC00FFFF) == 0x5400045E or (w3 & 0xFC00FFFF) == 0x5400045E:
            addr = text0_addr + i
            hits.append((addr, w1, w2, w3))

print("Choices interrupt disable hits:", len(hits))
for h in hits:
    print(f"  0x{h[0]:08X}: 0x{h[1]:08X} 0x{h[2]:08X} 0x{h[3]:08X}")
