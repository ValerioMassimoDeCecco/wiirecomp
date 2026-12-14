from PIL import Image
import hashlib

# Load images
native_bmp = Image.open('native_xfb.bmp').convert('RGB')
dolphin_png = Image.open(r'run_diag\dolphin_ref\dolphin_run\shot_015.0s.png').convert('RGB')

# Resize native to dolphin size for comparison
native_resized = native_bmp.resize(dolphin_png.size, Image.BILINEAR)

# Compare
diffs = 0
total = dolphin_png.size[0] * dolphin_png.size[1]
native_data = list(native_resized.getdata())
dolphin_data = list(dolphin_png.getdata())

channel_diffs = [0, 0, 0]
for i in range(total):
    if native_data[i] != dolphin_data[i]:
        diffs += 1
        for ch in range(3):
            if native_data[i][ch] != dolphin_data[i][ch]:
                channel_diffs[ch] += 1

pct = (diffs / total) * 100
print(f'Total differing pixels: {diffs}/{total} ({pct:.2f}%)')
print(f'Channel diffs - R: {channel_diffs[0]}, G: {channel_diffs[1]}, B: {channel_diffs[2]}')

# Mean brightness
native_bright = sum(sum(p) for p in native_data) / (total * 3)
dolphin_bright = sum(sum(p) for p in dolphin_data) / (total * 3)
print(f'Native mean brightness: {native_bright:.1f}')
print(f'Dolphin mean brightness: {dolphin_bright:.1f}')
print(f'Ratio: {native_bright/dolphin_bright:.3f}')

# Check: what if we scale native by 1/0.54 = 1.85?
scale_factor = dolphin_bright / native_bright
print(f'Scale factor needed: {scale_factor:.3f}')

# Try scaling native brightness by applying factor to pixel values
# Simple approach: multiply each pixel by scale_factor and clamp
scaled_data = []
for p in native_data:
    scaled = tuple(min(255, int(c * scale_factor)) for c in p)
    scaled_data.append(scaled)

# Compare scaled native with Dolphin
scaled_diffs = 0
for i in range(total):
    if scaled_data[i] != dolphin_data[i]:
        scaled_diffs += 1
scaled_pct = (scaled_diffs / total) * 100
print(f'After brightness scaling: {scaled_diffs}/{total} ({scaled_pct:.2f}% differ)')

# Also try: what if the output formula >> 8 should be different?
# Let's try >> 7 (divide by 128 instead of 256)
scaled_data2 = []
for p in native_data:
    # out = mat * (l + l/128) / 128  instead of / 256
    # This is equivalent to multiplying by 2, roughly
    scaled = tuple(min(255, int(c * 2)) for c in p)  # rough approximation
    scaled_data2.append(scaled)

scaled_diffs2 = 0
for i in range(total):
    if scaled_data2[i] != dolphin_data[i]:
        scaled_diffs2 += 1
scaled_pct2 = (scaled_diffs2 / total) * 100
print(f'After doubling brightness: {scaled_diffs2}/{total} ({scaled_pct2:.2f}% differ)')
