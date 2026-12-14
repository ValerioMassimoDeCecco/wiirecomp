from PIL import Image
import hashlib

# Load XFB images
dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

# Both are 640x480
total = dolphin.size[0] * dolphin.size[1]
d_data = list(dolphin.getdata())
n_data = list(native.getdata())

# Original comparison
diffs_orig = sum(1 for a, b in zip(d_data, n_data) if a != b)
print(f'Original: {diffs_orig}/{total} ({diffs_orig/total*100:.2f}% differ)')

# Try horizontal flip of native
native_flipped_h = native.transpose(Image.FLIP_LEFT_RIGHT)
n_flipped_h_data = list(native_flipped_h.getdata())
diffs_flipped_h = sum(1 for a, b in zip(d_data, n_flipped_h_data) if a != b)
print(f'Flip H: {diffs_flipped_h}/{total} ({diffs_flipped_h/total*100:.2f}% differ)')

# Try vertical flip of native
native_flipped_v = native.transpose(Image.FLIP_TOP_BOTTOM)
n_flipped_v_data = list(native_flipped_v.getdata())
diffs_flipped_v = sum(1 for a, b in zip(d_data, n_flipped_v_data) if a != b)
print(f'Flip V: {diffs_flipped_v}/{total} ({diffs_flipped_v/total*100:.2f}% differ)')

# Try 180 rotation
native_rotated = native.transpose(Image.ROTATE_180)
n_rotated_data = list(native_rotated.getdata())
diffs_rotated = sum(1 for a, b in zip(d_data, n_rotated_data) if a != b)
print(f'Rotate 180: {diffs_rotated}/{total} ({diffs_rotated/total*100:.2f}% differ)')

# Try resize/resample comparison at different sizes
# Compare at dolphin size (656x519) after scaling
native_scaled = native.resize((656, 519), Image.BILINEAR)
n_scaled_data = list(native_scaled.getdata())
diffs_scaled = sum(1 for a, b in zip(d_data, n_scaled_data) if a != b)
print(f'Scale to 656x519: {diffs_scaled}/{340464} ({diffs_scaled/340464*100:.2f}% differ)')

# Native at 640x480 vs dolphin at 640x480 already done
# Mean brightness comparison
d_bright = sum(sum(p) for p in d_data) / (total * 3)
n_bright = sum(sum(p) for p in n_data) / (total * 3)
print(f'\\nDolphin mean brightness: {d_bright:.1f}')
print(f'Native mean brightness: {n_bright:.1f}')
print(f'Ratio: {n_bright/d_bright:.3f}')

# Check flipped versions
for name, data in [('Flipped H', n_flipped_h_data), ('Flipped V', n_flipped_v_data), ('Rotated', n_rotated_data)]:
    fb = sum(sum(p) for p in data) / (total * 3)
    print(f'{name} mean brightness: {fb:.1f}, ratio: {fb/d_bright:.3f}')
