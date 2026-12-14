from PIL import Image

dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

best_pct = 92.62
best_vpOffY = 0
best_shift = 0

for vpOffY in range(0, 1000, 5):
    shift = vpOffY - 342
    
    native_shifted = Image.new('RGB', (640, 480), (0, 0, 0))
    if shift > 0:
        if shift < 480:
            content = native.crop((0, shift, 640, 480))
            native_shifted.paste(content, (0, 0))
    elif shift < 0:
        shift_abs = -shift
        if shift_abs < 480:
            content = native.crop((0, 0, 640, 480 - shift_abs))
            native_shifted.paste(content, (0, shift_abs))
    else:
        native_shifted = native
    
    shifted_data = list(native_shifted.getdata())
    diffs = sum(1 for a, b in zip(d_data, shifted_data) if a != b)
    pct = diffs / total * 100
    
    if pct < best_pct:
        best_pct = pct
        best_vpOffY = vpOffY
        best_shift = shift
        print(f'vpOffY={vpOffY} (shift={shift}): {diffs}/{total} ({pct:.2f}%) - NEW BEST!')

print(f'\\nBest: vpOffY={best_vpOffY}, shift={best_shift}, pct={best_pct:.2f}%')
print(f'Improvement: {92.62 - best_pct:.2f} percentage points')
