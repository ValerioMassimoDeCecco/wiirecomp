from PIL import Image

dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

original_diffs = sum(1 for a, b in zip(d_data, n_data) if a != b)
original_pct = original_diffs / total * 100

print(f'Original: {original_diffs}/{total} ({original_pct:.2f}% differ)')

# Test different vpOffY values
# The formula is: sy = (vpOffY - 342 + cy*invW*vpHalfH) * iscale
# With defaults: vpHalfH = -240, iscale = 1
# vpOffY - 342 currently = 240 (since vpOffY = 342 + 240)
# Changing vpOffY changes the effective vertical offset

best_pct = original_pct
best_vpOffY = None

# Test vpOffY values that change (vpOffY - 342)
# Current: vpOffY = 342 + 240 = 582, so vpOffY - 342 = 240
for delta in range(-50, 51):  # Change vpOffY - 342 by delta
    # New vpOffY = 342 + 240 + delta = 582 + delta
    # But we just need to track the effective shift: delta
    
    # Simulate: the viewport shift effectively shifts the image vertically
    # Positive delta shifts image down, negative shifts up
    
    # Shift native image vertically by delta rows
    shift = delta
    native_shifted = Image.new('RGB', (640, 480), (0, 0, 0))
    if shift >= 0 and shift < 480:
        # Content from row 'shift' goes to row 0
        content = native.crop((0, shift, 640, 480))
        native_shifted.paste(content, (0, 0))
    elif shift < 0 and -shift < 480:
        # shift is negative, shift up
        shift_abs = -shift
        content = native.crop((0, 0, 640, 480 - shift_abs))
        native_shifted.paste(content, (0, shift_abs))
    else:
        native_shifted = native
    
    shifted_data = list(native_shifted.getdata())
    diffs = sum(1 for a, b in zip(d_data, shifted_data) if a != b)
    pct = diffs / total * 100
    
    improvement = original_pct - pct
    if improvement > 0:
        print(f'vpOffY delta={delta} (shift={shift} rows): {diffs}/{total} ({pct:.2f}%), improvement: {improvement:.2f}%')
        if pct < best_pct:
            best_pct = pct
            best_vpOffY = delta

print(f'\\nBest: delta={best_vpOffY}, pct={best_pct:.2f}%')
print(f'Improvement: {original_pct - best_pct:.2f} percentage points')
EOF