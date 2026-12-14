from PIL import Image

dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

# Check matching rows (448-479)
print('Matching rows (448-479):')
for r in range(448, 480):
    print(f'  Row {r}:')
    for c in range(5):  # first 5 columns
        dl = d_data[r * 640 + c]
        nl = n_data[r * 640 + c]
        match = "MATCH" if dl == nl else "diff"
        print(f'    Col {c}: dolphin={dl}, native={nl} {match}')

# Check worst rows (129-133)
print('\\nWorst rows (129-133):')
for r in range(129, 134):
    print(f'  Row {r}:')
    for c in range(5):
        dl = d_data[r * 640 + c]
        nl = n_data[r * 640 + c]
        match = "MATCH" if dl == nl else "diff"
        print(f'    Col {c}: dolphin={dl}, native={nl} {match}')

# Check a middle row with partial diffs
print('\\nMiddle row (200):')
r = 200
print(f'  Row {r}:')
for c in range(5):
    dl = d_data[r * 640 + c]
    nl = n_data[r * 640 + c]
    match = "MATCH" if dl == nl else "diff"
    print(f'    Col {c}: dolphin={dl}, native={nl} {match}')

# Check row 100
print('\\nRow 100:')
r = 100
print(f'  Row {r}:')
for c in range(5):
    dl = d_data[r * 640 + c]
    nl = n_data[r * 640 + c]
    match = "MATCH" if dl == nl else "diff"
    print(f'    Col {c}: dolphin={dl}, native={nl} {match}')

# Check row 300
print('\\nRow 300:')
r = 300
print(f'  Row {r}:')
for c in range(5):
    dl = d_data[r * 640 + c]
    nl = n_data[r * 640 + c]
    match = "MATCH" if dl == nl else "diff"
    print(f'    Col {c}: dolphin={dl}, native={nl} {match}')
