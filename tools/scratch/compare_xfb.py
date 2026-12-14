from PIL import Image
import hashlib

# Compare native XFB BMP with Dolphin PNG (resized)
native_bmp = Image.open('native_xfb.bmp').convert('RGB')
dolphin_png = Image.open(r'run_diag\dolphin_ref\dolphin_run\shot_015.0s.png').convert('RGB')

# Resize dolphin to match native XFB dimensions
dolphin_resized = dolphin_png.resize(native_bmp.size, Image.BILINEAR)

# Compare pixels
diffs = 0
total = native_bmp.size[0] * native_bmp.size[1]
native_data = list(native_bmp.getdata())
dolphin_data = list(dolphin_resized.getdata())

for i in range(total):
    if native_data[i] != dolphin_data[i]:
        diffs += 1

pct = (diffs / total) * 100
native_md5 = hashlib.md5(open('native_xfb.bmp','rb').read()).hexdigest()[:8]
dolphin_md5 = hashlib.md5(open(r'run_diag\dolphin_ref\dolphin_run\shot_015.0s.png','rb').read()).hexdigest()[:8]

print(f"Native XFB BMP: {native_bmp.size}")
print(f"Dolphin PNG resized: {dolphin_resized.size}")
print(f"Differing pixels: {diffs}/{total} ({pct:.2f}%)")
print(f"Native BMP MD5: {native_md5}")
print(f"Dolphin PNG MD5: {dolphin_md5}")

# Show some diff locations
diff_locations = []
for i in range(total):
    if native_data[i] != dolphin_data[i]:
        diff_locations.append(i)
        
print(f"Total diff locations: {len(diff_locations)}")
if diff_locations:
    print(f"First 10 diff locations: {diff_locations[:10]}")
    for idx in diff_locations[:5]:
        print(f"  Pixel {idx}: native={native_data[idx]}, dolphin={dolphin_data[idx]}")
