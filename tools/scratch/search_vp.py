with open('include/gx_fifo.hpp', 'r') as f:
    lines = f.readlines()
for i in range(len(lines)):
    lower = lines[i].lower()
    if 'vp' in lower and ('off' in lower or 'offset' in lower):
        print(f'{i}: {lines[i]}', end='')
