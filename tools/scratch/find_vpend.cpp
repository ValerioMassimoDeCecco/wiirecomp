with open('include/gx_fifo.hpp', 'r') as f:
    lines = f.readlines()
for i in range(len(lines)):
    lower = lines[i].lower()
    if 'vpend' in lower or ('offx' in lower and 'reg' in lower) or ('offy' in lower and 'reg' in lower):
        print(f'{i}: {lines[i]}', end='')
