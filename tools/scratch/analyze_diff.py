from PIL import Image
import hashlib

# Load both images
native_bmp = Image.open('native_xfb.bmp').convert('RGB')
dolphin_png = Image.open(r'run_diag\dolphin_ref\dolphin_run\shot_015.0s.png').convert('RGB')

# Resize native to dolphin size for comparison
native_resized = native_bmp.resize(dolphin_png.size, Image.BILINEAR)

# Compare
diffs = 0
total = dolphin_png.size[0] * dolphin_png.size[1]
native_data = list(native_resized.getdata())
dolphin_data = list(dolphin_png.getdata())

# Count diffs per color channel
channel_diffs = [0, 0, 0]

for i in range(total):
    if native_data[i] != dolphin_data[i]:
        diffs += 1
        for ch in range(3):
            if native_data[i][ch] != dolphin_data[i][ch]:
                channel_diffs[ch] += 1

pct = (diffs / total) * 100
native_md5 = hashlib.md5(open('native_xfb.bmp','rb').read()).hexdigest()[:8]
dolphin_md5 = hashlib.md5(open(r'run_diag\dolphin_ref\dolphin_run\shot_015.0s.png','rb').read()).hexdigest()[:8]

print(f"Total differing pixels: {diffs}/{total} ({pct:.2f}%)")
print(f"Channel diffs - R: {channel_diffs[0]}, G: {channel_diffs[1]}, B: {channel_diffs[2]}")
print(f"Native BMP MD5: {native_md5}")
print(f"Dolphin PNG MD5: {dolphin_md5}")

# Show some specific pixel comparisons
print("\nSample pixel comparisons (native -> dolphin):")
for i in [0, 1, 2, 300, 500, 1000, 2000, 3000, 5000, 10000]:
    if i < total:
        nl = native_data[i] if i < len(native_data) else "N/A"
        dl = dolphin_data[i] if i < len(dolphin_data) else "N/A"
        print(f"  Pixel {i}: native={nl}, dolphin={dl}")
