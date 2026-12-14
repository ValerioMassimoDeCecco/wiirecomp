from PIL import Image

dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

# Column analysis
col_diffs = []
for c in range(640):
    diffs = sum(1 for r in range(480) if d_data[r*640+c] != n_data[r*640+c])
    col_diffs.append(diffs)

# Columns with most/least diffs
print('Column diff stats:')
print(f'  Mean per column: {sum(col_diffs)/640:.1f}')
print(f'  Min: {min(col_diffs)} at column {col_diffs.index(min(col_diffs))}')
print(f'  Max: {max(col_diffs)} at column {col_diffs.index(max(col_diffs))}')

always_diff = sum(1 for c in range(640) if col_diffs[c] == 480)
always_match = sum(1 for c in range(640) if col_diffs[c] == 0)
print(f'  Columns where all pixels differ: {always_diff}')
print(f'  Columns where all pixels match: {always_match}')

print(f'\\nColumn 0 diffs: {col_diffs[0]}')
print(f'Column 1 diffs: {col_diffs[1]}')
print(f'Column 319 diffs: {col_diffs[319]}')
print(f'Column 639 diffs: {col_diffs[639]}')

# Check if there's a pattern: do columns at the edges differ more?
edge_diffs = sum(col_diffs[:10]) + sum(col_diffs[-10:])
middle_diffs = sum(col_diffs[320-5:320+5])
print(f'\\nEdge columns (first/last 10): {edge_diffs} diffs')
print(f'Middle columns (315-325): {middle_diffs} diffs')

# Check row vs column pattern more carefully
# Are the differences consistent across rows (suggesting vertical shift)
# or columns (suggesting horizontal shift)?
row_pattern = []
for r in range(480):
    row_diff_count = sum(1 for c in range(640) if d_data[r*640+c] != n_data[r*640+c])
    row_pattern.append(row_diff_count)

# Check if odd/even rows differ differently
odd_total = sum(row_pattern[1::2])
even_total = sum(row_pattern[0::2])
print(f'\\nOdd rows total diffs: {odd_total} ({odd_total/total*100:.1f}%)')
print(f'Even rows total diffs: {even_total} ({even_total/total*100:.1f}%)')

# Check column difference consistency
# If differences are similar across all rows, it's a horizontal/column issue
# If differences vary by row, it's a vertical/row issue
row_var = sum((x - sum(row_pattern)/480)**2 for x in row_pattern) / 480
print(f'\\nRow variance: {row_var:.1f}')
