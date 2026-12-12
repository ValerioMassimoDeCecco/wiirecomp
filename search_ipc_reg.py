from find_all_functions import parse_dol
import struct

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

def search_cd00_6430(dol):
    hits = []
    for s in dol['sections']:
        if not s['isText']: continue
        for i in range(len(s['data'])//4 - 2):
            w1 = struct.unpack('>I', s['data'][i*4:i*4+4])[0]
            w2 = struct.unpack('>I', s['data'][i*4+4:i*4+8])[0]
            if (w1 & 0xFC1F0000) == 0x3C000000 and (w1 & 0xFFFF) == 0xCD00:
                if (w2 & 0xFFFF) in (0x6430, 0x6400, 0x6404, 0x6408, 0x640C, 0x6410, 0x6414):
                    hits.append(s['addr'] + i*4)
    return hits

print("Choices 0xCD00 hits:", [hex(h) for h in search_cd00_6430(choices)])
print("BetterPi 0xCD00 hits:", [hex(h) for h in search_cd00_6430(betterpi)])
