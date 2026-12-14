with open('include/gx_fifo.hpp', 'r') as f:
    lines = f.readlines()
for i in range(778, 795):
    print(f'{i}: {lines[i]}', end='')
