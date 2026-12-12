import struct
from find_all_functions import parse_dol

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

# In BetterPi, 0x8003D6C4 begins:
# 9421FFE8 7C0802A6 93E10014 7C7F1B78 7C832378 93A1000C 93C10010 7CDD3378 9001001C 7CBE2B78
pattern = [0x9421FFE8, 0x7C0802A6, 0x93E10014, 0x7C7F1B78, 0x7C832378, 0x93A1000C, 0x93C10010]

def search_pattern(dol, pat):
    hits = []
    for s in dol['sections']:
        if not s['isText']: continue
        n = len(s['data']) // 4
        for i in range(n - len(pat)):
            words = [struct.unpack('>I', s['data'][(i+k)*4:(i+k)*4+4])[0] for k in range(len(pat))]
            if all((words[k] & 0xFFFF0000) == (pat[k] & 0xFFFF0000) for k in range(len(pat))):
                hits.append(s['addr'] + i*4)
    return hits

print("Choices pattern hits for newlib _write_r:", [hex(h) for h in search_pattern(choices, pattern)])
print("BetterPi pattern hits for newlib _write_r:", [hex(h) for h in search_pattern(betterpi, pattern)])
