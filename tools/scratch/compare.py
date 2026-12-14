import os, glob, hashlib
from PIL import Image

native_dir = r"run_diag\native_ref\native_run"
dolphin_dir = r"run_diag\dolphin_ref\dolphin_run"

print('=== Native captures ===')
for f in sorted(glob.glob(os.path.join(native_dir, "*.png"))):
    im = Image.open(f).convert('RGB')
    h = hashlib.md5(open(f,'rb').read()).hexdigest()[:10]
    print(os.path.basename(f), im.size, h)

print()
print('=== Dolphin captures ===')
for f in sorted(glob.glob(os.path.join(dolphin_dir, "*.png"))):
    im = Image.open(f).convert('RGB')
    h = hashlib.md5(open(f,'rb').read()).hexdigest()[:10]
    print(os.path.basename(f), im.size, h)
