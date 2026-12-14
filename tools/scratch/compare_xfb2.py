from PIL import Image
import hashlib

# Compare native XFB BMP with Dolphin PNG at Dolphin's native resolution
native_bmp = Image.open('native_xfb.bmp').convert('RGB')
dolphin_png = Image.open(r'run_diag\dolphin_ref\dolphin_run\shot_015.0s.png').convert('RGB')

print(f"Native BMP size: {native_bmp.size}")
print(f"Dolphin PNG size: {dolphin_png.size}")

# Compare at native BMP size (crop or resize)
# Since sizes are different (640x480 vs 656x519), let's resize both to a common size
# Resize native to dolphin size
native_resized = native_bmp.resize(dolphin_png.size, Image.BILINEAR)

# Compare pixels
diffs = 0
total = dolphin_png.size[0] * dolphin_png.size[1]
native_data = list(native_resized.getdata())
dolphin_data = list(dolphin_png.getdata())

for i in range(total):
    if native_data[i] != dolphin_data[i]:
        diffs += 1

pct = (diffs / total) * 100
native_md5 = hashlib.md5(open('native_xfb.bmp','rb').read()).hexdigest()[:8]
dolphin_md5 = hashlib.md5(open(r'run_diag\dolphin_ref\dolphin_run\shot_015.0s.png','rb').read()).hexdigest()[:8]

print(f"\nResized native to dolphin size: {native_resized.size}")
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
