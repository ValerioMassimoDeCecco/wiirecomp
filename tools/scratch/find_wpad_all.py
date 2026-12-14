from find_all_functions import parse_dol
import struct

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

# Let's inspect wpad_b fallback in choices
for s in choices['sections']:
    if not s['isText']: continue
    for i in range(len(s['data'])//4 - 3):
        w1, w2, w3 = struct.unpack('>3I', s['data'][i*4:i*4+12])
        if (w1 == 0x28030004 or w1 == 0x28030005) and (w2 & 0xFFFF0000) == 0x41810000 and w3 == 0x1C630154:
            print("Choices wpad_b at 0x%08X" % (s['addr'] + i*4))

for s in betterpi['sections']:
    if not s['isText']: continue
    for i in range(len(s['data'])//4 - 3):
        w1, w2, w3 = struct.unpack('>3I', s['data'][i*4:i*4+12])
        if (w1 == 0x28030004 or w1 == 0x28030005) and (w2 & 0xFFFF0000) == 0x41810000 and w3 == 0x1C630154:
            print("BetterPi wpad_b at 0x%08X" % (s['addr'] + i*4))
