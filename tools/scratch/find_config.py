with open('include/config_manager.hpp', 'r') as f:
    lines = f.readlines()
for i in range(len(lines)):
    lower = lines[i].lower()
    if any(kw in lower for kw in ['aspect', 'resolution', 'width', 'height', 'internal', 'scale', 'ssaa', 'window']):
        print(f'{i}: {lines[i]}', end='')
