from PIL import Image
import os

# Check image properties
native_bmp = Image.open('native_xfb.bmp')
dolphin_png = Image.open(r'run_diag\dolphin_ref\dolphin_run\shot_015.0s.png')

print("Native BMP:")
print(f"  Size: {native_bmp.size}")
print(f"  Mode: {native_bmp.mode}")
print(f"  Size in bytes: {os.path.getsize('native_xfb.bmp')}")

print("\nDolphin PNG:")
print(f"  Size: {dolphin_png.size}")
print(f"  Mode: {dolphin_png.mode}")
print(f"  Size in bytes: {os.path.getsize(r'run_diag\dolphin_ref\dolphin_run\shot_015.0s.png')}")

# Check if palette vs RGB
print(f"\nNative BMP palette: {native_bmp.palette}")
print(f"Dolphin PNG palette: {dolphin_png.palette}")

# Check DPI
print(f"\nNative BMP DPI: {native_bmp.info.get('dpi', 'N/A')}")
print(f"Dolphin PNG DPI: {dolphin_png.info.get('dpi', 'N/A')}")
