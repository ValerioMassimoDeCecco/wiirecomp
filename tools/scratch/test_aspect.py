from PIL import Image

dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

print(f'Direct 640x480: {sum(1 for a, b in zip(d_data, n_data) if a != b)}/{total} ({sum(1 for a, b in zip(d_data, n_data) if a != b)/total*100:.2f}%)')

# Try different aspect ratio corrections
# Wii native is 4:3 (640x480), but window is 16:9

# Test various resize targets
for target_w, target_h in [(720, 480), (640, 576), (854, 480), (1024, 576), (1280, 720)]:
    native_resized = native.resize((target_w, target_h), Image.BILINEAR)
    dolphin_resized = dolphin.resize((target_w, target_h), Image.BILINEAR)
    
    nx_data = list(native_resized.getdata())
    dx_data = list(dolphin_resized.getdata())
    
    diffs = sum(1 for a, b in zip(nx_data, dx_data) if a != b)
    pct = diffs / (target_w * target_h) * 100
    print(f'Resize to {target_w}x{target_h}: {diffs}/{target_w*target_h} ({pct:.2f}%)')

# Try the key insight: the -342 viewport offset
# If we interpret this as the viewport starting at Y=342 instead of Y=0
# Then rows 0-341 would be outside the visible area (black)
# And rows 342-479 would be visible

# But our pattern shows rows 0-447 have content and 448-479 are black
# So maybe the visible area is rows 0-447 (448 rows), and black starts at 448

# 448 = 480 - 32. Hmm.
# Or: visible = 448 rows out of 480 = 93.33% visible

# What if the -342 is actually a Y offset in a different coordinate system?
# The Wii display has an effective visible area starting after some bezel/offset

# Let me test: crop native to different heights and compare
for crop_h in [448, 440, 432, 425, 400, 384]:
    if crop_h < 480:
        native_cropped = native.crop((0, 0, 640, crop_h))
        # Dolphin is 480 tall, so we need to compare crop_h rows vs 480 rows
        # or resize dolphin to crop_h
        native_data = list(native_cropped.getdata())
        # Compare first crop_h rows of dolphin
        dolphin_first = [d_data[r*640:(r+1)*640] for r in range(crop_h)]
        diffs = sum(1 for r in range(crop_h) for c in range(640) if dolphin_first[r][c] != native_data[r*640+c])
        pct = diffs / (crop_h * 640) * 100
        print(f'Crop native to {crop_h}x640 vs dolphin first {crop_h} rows: {diffs}/{crop_h*640} ({pct:.2f}%)')

# What if we compare native rows 342-479 (138 rows) vs dolphin rows 0-137?
print('\\nNative rows 342-479 vs Dolphin rows 0-137:')
native_mid = [d_data[r*640:(r+1)*640] for r in range(342, 480)]
dolphin_top = [d_data[r*640:(r+1)*640] for r in range(0, 138)]
diffs = sum(1 for r in range(138) for c in range(640) if native_mid[r-342][c] != dolphin_top[r][c])
pct = diffs / (138 * 640) * 100
print(f'  {diffs}/{138*640} ({pct:.2f}%)')

# And the reverse: dolphin rows 342-479 vs native rows 0-137
print('Dolphin rows 342-479 vs Native rows 0-137:')
dolphin_mid = [d_data[r*640:(r+1)*640] for r in range(342, 480)]
native_top = [d_data[r*640:(r+1)*640] for r in range(0, 138)]
diffs2 = sum(1 for r in range(138) for c in range(640) if dolphin_mid[r-342][c] != native_top[r][c])
pct2 = diffs2 / (138 * 640) * 100
print(f'  {diffs2}/{138*640} ({pct2:.2f}%)')
EOF