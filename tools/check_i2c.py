def search_i2c(path):
    with open(path, 'rb') as f:
        dol = f.read()
    import struct
    text0_off = struct.unpack('>I', dol[0:4])[0]
    text0_addr = struct.unpack('>I', dol[0x48:0x4C])[0]
    text0_size = struct.unpack('>I', dol[0x90:0x94])[0]
    hits = []
    for i in range(0, text0_size-4, 4):
        w = struct.unpack('>I', dol[text0_off+i:text0_off+i+4])[0]
        # check for 0x00C0, 0x00C4, 0x00C8 with lis 0xCD80 or 0xCC00
        if (w & 0xFFFF) in (0x00C0, 0x00C4, 0x00C8):
            addr = text0_addr + i
            w_prev = struct.unpack('>I', dol[text0_off+i-4:text0_off+i])[0]
            hits.append((addr, w, w_prev))
    return hits

print("Choices I2C hits:", len(search_i2c('boot(1).dol')))
for h in search_i2c('boot(1).dol')[:10]:
    print(f"  0x{h[0]:08X}: 0x{h[1]:08X} (prev: 0x{h[2]:08X})")

print("BetterPii I2C hits:", len(search_i2c('channel-test/betterpii/apps/betterpii/boot.dol')))
for h in search_i2c('channel-test/betterpii/apps/betterpii/boot.dol')[:10]:
    print(f"  0x{h[0]:08X}: 0x{h[1]:08X} (prev: 0x{h[2]:08X})")
