from PIL import Image

# Load XFB images
dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

# Both are 640x480
d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

# Compute per-row differing pixel counts
row_diffs = []
for r in range(480):
    row_start = r * 640
    row_end = row_start + 640
    diff_count = sum(1 for i in range(row_start, row_end) if d_data[i] != n_data[i])
    row_diffs.append(diff_count)

# Also compute per-row mean color difference
row_mean_diff = []
for r in range(480):
    row_start = r * 640
    row_end = row_start + 640
    diffs = [abs(d_data[i][c] - n_data[i][c]) for c in range(3) for i in range(row_start, row_end)]
    row_mean_diff.append(sum(diffs) / (3 * 640))

# Print rows with 0 or 640 diffs, and some sample rows
print('Rows with 0 differing pixels:')
zero_rows = [r for r, d in enumerate(row_diffs) if d == 0]
print(f'  Count: {len(zero_rows)}')
if zero_rows:
    print(f'  First 10: {zero_rows[:10]}')
    print(f'  Last 10: {zero_rows[-10:]}')

print()
print('Rows with 640 differing pixels:')
max_rows = [r for r, d in enumerate(row_diffs) if d == 640]
print(f'  Count: {len(max_rows)}')
if max_rows:
    print(f'  First 10: {max_rows[:10]}')
    print(f'  Last 10: {max_rows[-10:]}')

print()
print('Row difference statistics:')
print(f'  Mean: {sum(row_diffs)/480:.1f}')
print(f'  Min: {min(row_diffs)}')
print(f'  Max: {max(row_diffs)}')
print(f'  Median: {sorted(row_diffs)[240]:.1f}')

print()
print('Rows with smallest differences (best match):')
best_rows = sorted(range(480), key=lambda r: row_diffs[r])[:10]
for r in best_rows:
    print(f'  Row {r}: {row_diffs[r]} diffs, mean color diff: {row_mean_diff[r]:.1f}')

print()
print('Rows with largest differences (worst match):')
worst_rows = sorted(range(480), key=lambda r: row_diffs[r], reverse=True)[:10]
for r in worst_rows:
    print(f'  Row {r}: {row_diffs[r]} diffs, mean color diff: {row_mean_diff[r]:.1f}')

# Check if there's a vertical pattern
print()
print('Checking for vertical striped pattern...')
# Check if odd/even rows differ differently
odd_diff = sum(row_diffs[1::2]) / (240 * 640) * 100  # 240 odd rows
even_diff = sum(row_diffs[0::2]) / (240 * 640) * 100  # 240 even rows
print(f'  Odd rows diff: {odd_diff:.1f}%')
print(f'  Even rows diff: {even_diff:.1f}%')
