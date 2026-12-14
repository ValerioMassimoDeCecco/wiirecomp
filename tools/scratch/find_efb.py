with open('include/gx_fifo.hpp', 'r') as f:
    lines = f.readlines()
for i in range(len(lines)):
    lower = lines[i].lower()
    if 'executeefbcopy' in lower or 'efbcopy' in lower or ('copydisp' in lower and 'execute' in lower):
        print(f'{i}: {lines[i]}', end='')
