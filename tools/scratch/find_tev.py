with open('include/gx_fifo.hpp', 'r') as f:
    lines = f.readlines()
for i in range(1320, min(1360, len(lines))):
    print(f'{i}: {lines[i]}', end='')
