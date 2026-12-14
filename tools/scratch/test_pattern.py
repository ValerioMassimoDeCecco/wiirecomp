from PIL import Image

# Load XFB images
dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

# Both are 640x480
d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

# Compute per-channel differences
diff_r = [abs(d[0] - n[0]) for d, n in zip(d_data, n_data)]
diff_g = [abs(d[1] - n[1]) for d, n in zip(d_data, n_data)]
diff_b = [abs(d[2] - n[2]) for d, n in zip(d_data, n_data)]

# Mean absolute difference per channel
mean_r = sum(diff_r) / total
mean_g = sum(diff_g) / total
mean_b = sum(diff_b) / total
print(f'Mean absolute difference per channel:')
print(f'  R: {mean_r:.1f}')
print(f'  G: {mean_g:.1f}')
print(f'  B: {mean_b:.1f}')
print(f'  Total: {(mean_r + mean_g + mean_b) / 3:.1f}')

# Check min/max difference
min_r = min(diff_r); max_r = max(diff_r)
min_g = min(diff_g); max_g = max(diff_g)
min_b = min(diff_b); max_b = max(diff_b)
print(f'\\nMin/Max diff per channel:')
print(f'  R: {min_r}/{max_r}')
print(f'  G: {min_g}/{max_g}')
print(f'  B: {min_b}/{max_b}')

# Check how many pixels have small diff
counts = [1, 2, 5, 10, 20]
for c in counts:
    r = sum(1 for d in diff_r if d <= c)
    g = sum(1 for d in diff_g if d <= c)
    b = sum(1 for d in diff_b if d <= c)
    print(f'Pixels with diff <= {c}: R={r} ({r/total*100:.1f}%), G={g} ({g/total*100:.1f}%), B={b} ({b/total*100:.1f}%)')

# Check per-row analysis
print(f'\\nPer-row differing pixel counts:')
row_diffs = []
for r in range(480):
    row_start = r * 640
    row_end = row_start + 640
    row_d = sum(1 for i in range(row_start, row_end) if d_data[i] != n_data[i])
    row_diffs.append(row_diffs)
    
# Actually let me redo this
row_diffs = []
for r in range(480):
    row_start = r * 640
    row_end = row_start + 640
    diff_count = sum(1 for i in range(row_start, row_end) if d_data[i] != n_data[i])
    row_diffs.append(diff_count)

print(f'  Mean per row: {sum(row_diffs)/480:.1f}')
print(f'  Min per row: {min(row_diffs)}')
print(f'  Max per row: {max(row_diffs)}')

# Check if differences are uniform across rows
print(f'  Row with most diffs: {max(row_diffs)} ({max(row_diffs)/640*100:.1f}% of row)')
print(f'  Row with least diffs: {min(row_diffs)} ({min(row_diffs)/640*100:.1f}% of row)')

# Check channel-by-channel matching
print(f'\\nChannel matching:')
match_rgb = sum(1 for d, n in zip(d_data, n_data) if d == n)
print(f'  Pixels with exact RGB match: {match_rgb}/{total} ({match_rgb/total*100:.2f}%)')
match_any = sum(1 for d, n in zip(d_data, n_data) if d[0]==n[0] or d[1]==n[1] or d[2]==n[2])
print(f'  Pixels with at least one channel match: {match_any}/{total} ({match_any/total*100:.2f}%)')
