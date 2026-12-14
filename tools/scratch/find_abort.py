from find_all_functions import parse_dol
choices = parse_dol('boot(1).dol')

# Search for "abort" or "Assertion" in choices data
for s in choices['sections']:
    for w in [b'abort', b'Abort', b'assertion', b'Assertion']:
        idx = 0
        while True:
            idx = s['data'].find(w, idx)
            if idx == -1: break
            print(f"Found {w} at 0x{s['addr'] + idx:08X}")
            idx += len(w)
