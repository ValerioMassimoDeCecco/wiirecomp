with open('boot(1).dol', 'rb') as f:
    dol = f.read()

import struct
text0_off = struct.unpack('>I', dol[0:4])[0]
text0_addr = struct.unpack('>I', dol[0x48:0x4C])[0]
text0_size = struct.unpack('>I', dol[0x90:0x94])[0]

# In boot(1).dol we know:
# memalign is at 0x8003697C
# _memalign_r is at 0x80037410
# printf is at 0x80036E44
# puts is at 0x80039238

print(f"memalign: 0x8003697C")
print(f"_memalign_r: 0x80037410")

# In mallocr.c, malloc, free, realloc, calloc, memalign are together.
# Let's inspect the functions between 0x80036000 and 0x80038000!
with open('recompiled_game.cpp', 'r') as f:
    text = f.read()

import re
funcs = re.findall(r'void Func_(0x8003[67][0-9A-Fa-f]{3})\(PPCContext\* ctx\) \{', text)
print(f"Found {len(funcs)} functions between 0x80036000 and 0x80037FFF:")
for fn in funcs:
    idx = text.find(f'void Func_{fn}(')
    snippet = text[idx:idx+400]
    first_lines = [l.strip() for l in snippet.splitlines()[:6]]
    print(f"{fn}: {' | '.join(first_lines[2:5])}")
