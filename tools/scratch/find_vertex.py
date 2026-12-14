#!/usr/bin/env python
with open('include/gx_fifo.hpp', 'r') as f:
    lines = f.readlines()
for i in range(1249, min(1360, len(lines))):
    print(f'{i}: {lines[i]}', end='')
