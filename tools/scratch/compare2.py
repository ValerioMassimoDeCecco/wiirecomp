import os, glob, hashlib
from PIL import Image

native_dir = r"run_diag\native_ref\native_run"
dolphin_dir = r"run_diag\dolphin_ref\dolphin_run"

# Get matching shot names
native_files = sorted([os.path.basename(f) for f in glob.glob(os.path.join(native_dir, "*.png"))])
dolphin_files = sorted([os.path.basename(f) for f in glob.glob(os.path.join(dolphin_dir, "*.png"))])

print("Native shots:", native_files)
print("Dolphin shots:", dolphin_files)

# Compare each pair
for nf, df in zip(native_files, dolphin_files):
    native_path = os.path.join(native_dir, nf)
    dolphin_path = os.path.join(dolphin_dir, df)
    
    try:
        im_n = Image.open(native_path).convert('RGB')
        im_d = Image.open(dolphin_path).convert('RGB')
        
        # Resize dolphin to match native dimensions
        im_d_resized = im_d.resize(im_n.size, Image.BILINEAR)
        
        # Get pixel data
        nx_data = list(im_n.getdata())
        dx_data = list(im_d_resized.getdata())
        
        # Count differences
        diff_count = sum(1 for a, b in zip(nx_data, dx_data) if a != b)
        total = len(nx_data)
        diff_pct = (diff_count / total) * 100 if total > 0 else 0
        
        # Check if MD5 hashes match
        with open(native_path, 'rb') as f:
            native_md5 = hashlib.md5(f.read()).hexdigest()[:8]
        with open(dolphin_path, 'rb') as f:
            dolphin_md5 = hashlib.md5(f.read()).hexdigest()[:8]
        
        match_md5 = "MD5 MATCH" if native_md5 == dolphin_md5 else "MD5 DIFFER"
        
        print(f"\n{nf}:")
        print(f"  Native: {im_n.size}, Dolphin: {im_d.size}")
        print(f"  Resized Dolphin to: {im_d_resized.size}")
        print(f"  Diff pixels: {diff_count}/{total} ({diff_pct:.2f}%)")
        print(f"  {match_md5} (native={native_md5}, dolphin={dolphin_md5})")
        
        # Show some different pixels
        if diff_count > 0 and diff_count < 20:
            diff_locations = []
            for i, (a, b) in enumerate(zip(nx_data, dx_data)):
                if a != b:
                    diff_locations.append(i)
            print(f"  Different pixel indices: {diff_locations[:20]}")
            for idx in diff_locations[:5]:
                print(f"    idx {idx}: native={nx_data[idx]}, dolphin={dx_data[idx]}")
                
    except Exception as e:
        print(f"\n{nf}: ERROR - {e}")
