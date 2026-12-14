from PIL import Image

dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

# Test: change scissor Y1 to crop the bottom rows
# Original: scissorY1 = 479 (rows 0-479 visible)
# Test: scissorY1 = 447 (rows 0-447 visible, rows 448-479 clipped)

# Original comparison
original_diffs = sum(1 for a, b in zip(d_data, n_data) if a != b)
print(f'Original: {original_diffs}/{total} ({original_diffs/total*100:.2f}% differ)')

# Test: clip scissor at row 447
# If we set scissorY1 = 447, rows 448-479 would be clipped (black)
# The native already has black there, so this might improve the match

# Actually, let me think about this differently.
# The scissor controls what portion of the rasterized image is visible.
# If scissorY1 = 447, then only rows 0-447 would be drawn.
# Rows 448-479 would be clipped.

# But both native and Dolphin already have black in rows 448-479.
# So clipping at 447 shouldn't change the comparison for those rows.
# The question is whether it affects how the top 448 rows are rendered.

# Let me just test: what if we compare only rows 0-447?
content_diffs = sum(1 for r in range(448) for c in range(640) if d_data[r*640+c] != n_data[r*640+c])
content_pct = content_diffs / (448 * 640) * 100
print(f'\\nContent rows 0-447 only: {content_diffs}/{448*640} ({content_pct:.2f}% differ)')

# What if we artificially clip the native to only show rows 0-447?
# And compare with Dolphin rows 0-447?
native_cropped = native.crop((0, 0, 640, 448))
native_cropped_data = list(native_cropped.getdata())
# Dolphin rows 0-447
dolphin_content = [d_data[r*640:(r+1)*640] for r in range(448)]
native_content = [native_cropped_data[r*640:(r+1)*640] for r in range(448)]

cropped_diffs = sum(1 for r in range(448) for c in range(640) if dolphin_content[r][c] != native_content[r][c])
cropped_pct = cropped_diffs / (448 * 640) * 100
print(f'\\nCropped native (0-447) vs Dolphin (0-447): {cropped_diffs}/{448*640} ({cropped_pct:.2f}% differ)')

# Improvement percentage
improvement = original_diffs/total*100 - cropped_pct
print(f'\\nImprovement: {original_diffs/total*100 - cropped_pct:.2f} percentage points (from {original_diffs/total*100:.2f}%)')

# Also test: what if we compare rows 32-479 (skipping first 32 rows)?
print('\\nRows 32-479 comparison:')
rows32_diffs = sum(1 for r in range(32, 480) for c in range(640) if d_data[r*640+c] != n_data[r*640+c])
rows32_pct = rows32_diffs / ((480-32) * 640) * 100
print(f'  {rows32_diffs}/{(480-32)*640} ({rows32_pct:.2f}% differ)')

# And rows 0-447 vs rows 32-479
print('\\nRows 0-447 vs Rows 32-395 (shifted):')
shift_diffs = sum(1 for r in range(32, 448) for c in range(640) if d_data[r*640+c] != n_data[(r-32)*640+c])
shift_pct = shift_diffs / ((448-32) * 640) * 100
print(f'  {shift_diffs}/{(448-32)*640} ({shift_pct:.2f}% differ) - shift up 32 rows')
EOF