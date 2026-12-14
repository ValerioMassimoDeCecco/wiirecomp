import os, glob, hashlib
from PIL import Image

native_dir = r'run_diag\nav_test2'
dolphin_dir = r'run_diag\dolphin_ref\dolphin_run'

# Get matching shot names (by time index)
native_files = sorted([os.path.basename(f) for f in glob.glob(os.path.join(native_dir, '*.png'))])
dolphin_files = sorted([os.path.basename(f) for f in glob.glob(os.path.join(dolphin_dir, '*.png'))])

# Compare first pair
nf = native_files[0]
df = dolphin_files[0]

native_path = os.path.join(native_dir, nf)
dolphin_path = os.path.join(dolphin_dir, df)

im_n = Image.open(native_path).convert('RGB')
im_d = Image.open(dolphin_path).convert('RGB')

# Resize dolphin to match native dimensions
im_d_resized = im_d.resize(im_n.size, Image.BILINEAR)

# Compare pixels
nx_data = list(im_n.getdata())
dx_data = list(im_d_resized.getdata())

diffs = sum(1 for a, b in zip(nx_data, dx_data) if a != b)
total = len(nx_data)
pct = (diffs / total) * 100

native_md5 = hashlib.md5(open(native_path, 'rb').read()).hexdigest()[:8]
dolphin_md5 = hashlib.md5(open(dolphin_path, 'rb').read()).hexdigest()[:8]

print(f'{nf} vs {df}:')
print(f'  Native: {im_n.size}, Dolphin: {im_d.size}')
print(f'  Resized Dolphin to: {im_d_resized.size}')
print(f'  Diff pixels: {diffs}/{total} ({pct:.2f}%)')
print(f'  MD5 native={native_md5}, dolphin={dolphin_md5}')

# Mean brightness
native_bright = sum(sum(p) for p in nx_data) / (total * 3)
dolphin_bright = sum(sum(p) for p in dx_data) / (total * 3)
print(f'  Native mean brightness: {native_bright:.1f}')
print(f'  Dolphin mean brightness: {dolphin_bright:.1f}')
print(f'  Ratio: {native_bright/dolphin_bright:.3f}')

# Show some sample pixels
print('Sample pixel comparisons:')
for i in [0, 1, 100, 500, 1000, 2000, 3000]:
    if i < total:
        nl = nx_data[i]
        dl = dx_data[i]
        print(f'  Pixel {i}: native={nl}, dolphin={dl}')
