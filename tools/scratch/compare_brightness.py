from PIL import Image
import hashlib

# Load both images, convert to same mode
native_bmp = Image.open('native_xfb.bmp').convert('RGB')
dolphin_png = Image.open(r'run_diag\dolphin_ref\dolphin_run\shot_015.0s.png').convert('RGB')

# Resize native to dolphin size
native_resized = native_bmp.resize(dolphin_png.size, Image.BILINEAR)

# Compare
diffs = 0
total = dolphin_png.size[0] * dolphin_png.size[1]
native_data = list(native_resized.getdata())
dolphin_data = list(dolphin_png.getdata())

# Compute mean brightness for each
native_brightness = sum(sum(p) for p in native_data) / (total * 3)
dolphin_brightness = sum(sum(p) for p in dolphin_data) / (total * 3)

print(f"Native mean brightness (0-255): {native_brightness:.1f}")
print(f"Dolphin mean brightness (0-255): {dolphin_brightness:.1f}")
print(f"Ratio: {native_brightness/dolphin_brightness:.2f}")

# Also check histogram comparison
native_hist = [0] * 256
dolphin_hist = [0] * 256

for p in native_data:
    native_hist[p[0]] += 1
    native_hist[p[1]] += 1
    native_hist[p[2]] += 1

for p in dolphin_data:
    dolphin_hist[p[0]] += 1
    dolphin_hist[p[1]] += 1
    dolphin_hist[p[2]] += 1

print("\nNative histogram (top 5 values):")
for i in range(255, -1, -1):
    if native_hist[i] > 0:
        print(f"  Value {i}: {native_hist[i]} pixels")
        if sum(native_hist[j] for j in range(max(0,i-5), min(256,i+6))) > 1000:
            break

print("\nDolphin histogram (top 5 values):")
for i in range(255, -1, -1):
    if dolphin_hist[i] > 0:
        print(f"  Value {i}: {dolphin_hist[i]} pixels")
        if sum(dolphin_hist[j] for j in range(max(0,i-5), min(256,i+6))) > 1000:
            break
