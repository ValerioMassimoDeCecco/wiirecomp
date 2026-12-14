with open('include/gx_fifo.hpp', 'r') as f:
    lines = f.readlines()
for i, line in enumerate(lines, 1):
    lower = line.lower()
    if 'matrix' in lower or 'transform' in lower:
        print(f'{i}: {line}', end='')
