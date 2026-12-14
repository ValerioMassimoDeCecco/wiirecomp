from PIL import Image
import hashlib

dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

# Both are 640x480, compare directly
total = dolphin.size[0] * dolphin.size[1]
d_data = list(dolphin.getdata())
n_data = list(native.getdata())

diffs = sum(1 for a, b in zip(d_data, n_data) if a != b)
pct = (diffs / total) * 100

print(f'Direct comparison (640x480):')
print(f'  Diff pixels: {diffs}/{total} ({pct:.2f}%)')

# Mean brightness
d_bright = sum(sum(p) for p in d_data) / (total * 3)
n_bright = sum(sum(p) for p in n_data) / (total * 3)
print(f'  Dolphin mean brightness: {d_bright:.1f}')
print(f'  Native mean brightness: {n_bright:.1f}')
print(f'  Ratio native/dolphin: {n_bright/d_bright:.3f}')

# Show some pixels
print('Sample pixels:')
for i in [0, 1, 100, 200, 300]:
    if i < total:
        dl = d_data[i]
        nl = n_data[i]
        print(f'  Pixel {i}: dolphin={dl}, native={nl}')
