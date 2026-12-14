with open('include/gx_fifo.hpp', 'r') as f:
    lines = f.readlines()
for i in range(len(lines)):
    lower = lines[i].lower()
    if any(kw in lower for kw in ['viewport', 'scissor', 'projection', 'view']):
        print(f'{i}: {lines[i]}', end='')
