from find_all_functions import parse_dol
import struct

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

def search_inst(dol, val):
    hits = []
    for s in dol['sections']:
        if not s['isText']: continue
        for i in range(len(s['data'])//4):
            w = struct.unpack('>I', s['data'][i*4:i*4+4])[0]
            if w == val:
                hits.append(s['addr'] + i*4)
    return hits

print("Choices 0x5469843E hits:", [hex(h) for h in search_inst(choices, 0x5469843E)])
print("BetterPi 0x5469843E hits:", [hex(h) for h in search_inst(betterpi, 0x5469843E)])
