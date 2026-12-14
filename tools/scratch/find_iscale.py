with open('include/gx_fifo.hpp', 'r') as f:
    lines = f.readlines()
for i in range(len(lines)):
    lower = lines[i].lower()
    if 'internalscale' in lower or 'internal_scale' in lower or 'iscale' in lower:
        print(f'{i}: {lines[i]}', end='')
