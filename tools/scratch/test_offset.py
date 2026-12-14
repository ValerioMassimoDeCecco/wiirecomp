from PIL import Image

dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

d_data = list(dolphin.getdata())
total = 480 * 640
original_diffs = sum(1 for a, b in zip(d_data, list(native.getdata())) if a != b)
original_pct = original_diffs / total * 100

print(f'Original: {original_diffs}/{total} ({original_pct:.2f}% differ)')

# Systematically try shifting native vertically by various offsets
best_pct = original_pct
best_offset = 0
best_direction = 'none'

for direction in ['down', 'up']:
    for offset in range(1, 50):
        native_shifted = Image.new('RGB', (640, 480), (0, 0, 0))
        
        if direction == 'down':
            # Shift down: content from native rows 0 to 479-offset goes to rows offset to 479
            # Rows 0 to offset-1 are black
            if offset < native.size[1]:
                content = native.crop((0, 0, 640, min(native.size[1], 480 - offset)))
                native_shifted.paste(content, (0, offset))
        else:  # up
            # Shift up: content from native rows offset to 479 goes to rows 0 to 479-offset
            # Rows 480-offset to 479 are black (but we only have 480 rows total)
            content_height = min(native.size[1] - offset, 480)
            if content_height > 0:
                content = native.crop((0, offset, 640, offset + content_height))
                # Crop to 480 height if needed
                if content.height > 480:
                    content = content.crop((0, 0, 640, 480))
                native_shifted.paste(content, (0, 0))
        
        shifted_data = list(native_shifted.getdata())
        diffs = sum(1 for a, b in zip(d_data, shifted_data) if a != b)
        pct = diffs / total * 100
        
        if pct < best_pct:
            best_pct = pct
            best_offset = offset
            best_direction = direction
            print(f'  {direction} {offset} rows: {diffs}/{total} ({pct:.2f}% differ) - NEW BEST!')

print(f'\\nBest: {best_direction} {best_offset} rows: {best_diffs if "best_diffs" in dir() else "?"}/{total} ({best_pct:.2f}% differ)')
print(f'  Improvement: {original_pct - best_pct:.2f} percentage points')
