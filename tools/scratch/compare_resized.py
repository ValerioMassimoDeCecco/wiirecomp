from PIL import Image
import hashlib

# Load both images
native_bmp = Image.open('native_xfb.bmp').convert('RGB')
dolphin_png = Image.open(r'run_diag\dolphin_ref\dolphin_run\shot_015.0s.png').convert('RGB')

# Resize both to a common smaller size for comparison
size = (100, 100)
native_small = native_bmp.resize(size, Image.BILINEAR)
dolphin_small = dolphin_png.resize(size, Image.BILINEAR)

# Compare
diffs = 0
total = size[0] * size[1]
native_data = list(native_small.getdata())
dolphin_data = list(dolphin_small.getdata())

for i in range(total):
    if native_data[i] != dolphin_data[i]:
        diffs += 1

pct = (diffs / total) * 100
print(f"Resized to {size}: {diffs}/{total} ({pct:.2f}%) differ")

# Show some pixels
print("Sample pixels (native -> dolphin):")
for i in [0, 10, 50, 90]:
    if i < total:
        nl = native_data[i]
        dl = dolphin_data[i]
        print(f"  Pixel {i}: native={nl}, dolphin={dl}")

# Also check mean brightness
native_bright = sum(sum(p) for p in native_data) / (total * 3)
dolphin_bright = sum(sum(p) for p in dolphin_data) / (total * 3)
print(f"\nNative mean brightness: {native_bright:.1f}")
print(f"Dolphin mean brightness: {dolphin_bright:.1f}")
