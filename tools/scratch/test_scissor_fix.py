from PIL import Image

# Load XFB images
dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

# Both are 640x480
d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

# Original comparison
diffs_orig = sum(1 for a, b in zip(d_data, n_data) if a != b)
print(f'Original: {diffs_orig}/{total} ({diffs_orig/total*100:.2f}% differ)')

# Test 1: Change -342 to -310 (increase by 32)
# This simulates a fix where the scissor offset is adjusted
# We'll compare by applying a vertical shift to the native image

# Test: shift native up by 32 rows (simulating a scissor fix)
native_shifted = native.crop((0, 32, 640, 480))  # Remove top 32 rows
# Need to pad with black to maintain 640x480
native_padded = Image.new('RGB', (640, 480), (0, 0, 0))
native_pasted = native_paste = native_padded.paste(native_shifted, (0, 0)) if native_shifted.size == (640, 448) else None

# Actually let me do this properly
native_shifted_data = []
if native.size[1] > 32:
    # Remove top 32 rows, add 32 rows of black at bottom
    native_top = native.crop((0, 32, 640, 480))  # rows 32-479
    native_bottom = Image.new('RGB', (640, 32), (0, 0, 0))  # black rows
    native_shifted = Image.new('RGB', (640, 480))
    native_shifted.paste(native_top, (0, 0))
    native_shifted.paste(native_bottom, (0, 32))
    
    shifted_data = list(native_shifted.getdata())
    diffs_shifted = sum(1 for a, b in zip(d_data, shifted_data) if a != b)
    print(f'Shift native up 32 rows: {diffs_shifted}/{total} ({diffs_shifted/total*100:.2f}% differ)')

# Test: shift native down by 32 rows
native_shifted2 = Image.new('RGB', (640, 480), (0, 0, 0))
native_top2 = Image.new('RGB', (640, 32), (0, 0, 0))  # black rows at top
native_bottom2 = native.crop((0, 0, 640, 480))  # rows 0-478... wait
# Actually shift down: take native rows 0-447 and put them at rows 32-479, rows 0-31 are black
if native.size[1] >= 450:
    native_shifted2 = Image.new('RGB', (640, 480), (0, 0, 0))
    # Black top rows 0-31
    # Native content rows 32-479 come from original rows 0-447
    content = native.crop((0, 0, 640, 448))  # first 448 rows
    native_shifted2.paste(content, (0, 32))  # paste at row 32
    
    shifted2_data = list(native_shifted2.getdata())
    diffs_shifted2 = sum(1 for a, b in zip(d_data, shifted2_data) if a != b)
    print(f'Shift native down 32 rows: {diffs_shifted2}/{total} ({diffs_shifted2/total*100:.2f}% differ)')

# Test: what if we just shift by trying different offsets?
for offset in range(0, 50, 4):
    native_shifted = Image.new('RGB', (640, 480), (0, 0, 0))
    if offset < native.size[1]:
        # Paste native content starting at row `offset`
        content_height = min(native.size[1] - offset, 480 - offset)
        content = native.crop((0, offset, 640, offset + content_height))
        native_shifted.paste(content, (0, offset))
    
    shifted_data = list(native_shifted.getdata())
    diffs = sum(1 for a, b in zip(d_data, shifted_data) if a != b)
    pct = diffs / total * 100
    if pct < diffs_orig/total*100:
        print(f'Shift native down {offset} rows: {diffs}/{total} ({pct:.2f}% differ) - IMPROVEMENT!')

# Also test: shift up
for offset in range(0, 50, 4):
    native_shifted = Image.new('RGB', (640, 480), (0, 0, 0))
    # Paste native content, shifting up (removing top rows, adding bottom rows)
    content_height = min(native.size[1], 480 + offset)
    if content_height > 0:
        content = native.crop((0, 0, 640, content_height))
        # If content is taller than 480, crop it
        if content.height > 480:
            content = content.crop((0, 0, 640, 480))
        native_shifted.paste(content, (0, 0))
    
    shifted_data = list(native_shifted.getdata())
    diffs = sum(1 for a, b in zip(d_data, shifted_data) if a != b)
    pct = diffs / total * 100
    if pct < diffs_orig/total*100:
        print(f'Shift native up {offset} rows: {diffs}/{total} ({pct:.2f}% differ) - IMPROVEMENT!')

print(f'\\nOriginal diffs: {diffs_orig}/{total} ({diffs_orig/total*100:.2f}%)')
