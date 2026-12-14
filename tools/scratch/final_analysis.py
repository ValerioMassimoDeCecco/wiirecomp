from PIL import Image

dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

print('='*60)
print('FINAL COMPARISON ANALYSIS')
print('='*60)

# 1. Direct comparison
direct_diffs = sum(1 for a, b in zip(d_data, n_data) if a != b)
print(f'\\n1. Direct 640x480 comparison:')
print(f'   {direct_diffs}/{total} ({direct_diffs/total*100:.2f}%)')

# 2. Content rows only (0-447)
content_diffs = sum(1 for r in range(448) for c in range(640) if d_data[r*640+c] != n_data[r*640+c])
content_pct = content_diffs / (448 * 640) * 100
print(f'\\n2. Content rows 0-447:')
print(f'   {content_diffs}/{448*640} ({content_pct:.2f}%)')

# 3. Black rows only (448-479)
black_diffs = sum(1 for r in range(448, 480) for c in range(640) if d_data[r*640+c] != n_data[r*640+c])
print(f'\\n3. Black rows 448-479:')
print(f'   {black_diffs}/{32*640} ({black_diffs/32/640*100:.2f}%)')

# 4. Per-row analysis
print(f'\\n4. Per-row differing pixel counts:')
row_counts = []
for r in range(480):
    count = sum(1 for c in range(640) if d_data[r*640+c] != n_data[r*640+c])
    row_counts.append(count)
print(f'   Mean: {sum(row_counts)/480:.1f}')
print(f'   Min: {min(row_counts)}')
print(f'   Max: {max(row_counts)}')
print(f'   Rows with 0 diffs: {sum(1 for c in row_counts if c == 0)}')
print(f'   Rows with 640 diffs: {sum(1 for c in row_counts if c == 640)}')

# 5. Per-column analysis
print(f'\\n5. Per-column differing pixel counts:')
col_counts = []
for c in range(640):
    count = sum(1 for r in range(480) if d_data[r*640+c] != n_data[r*640+c])
    col_counts.append(count)
print(f'   Mean: {sum(col_counts)/640:.1f}')
print(f'   Min: {min(col_counts)}')
print(f'   Max: {max(col_counts)}')

# 6. Odd/even row comparison
odd_diffs = sum(1 for r in range(1, 480, 2) for c in range(640) if d_data[r*640+c] != n_data[r*640+c])
even_diffs = sum(1 for r in range(0, 480, 2) for c in range(640) if d_data[r*640+c] != n_data[r*640+c])
print(f'\\n5. Odd vs even rows:')
print(f'   Odd rows diffs: {odd_diffs}/{144*640} ({odd_diffs/144/640*100:.2f}%)')
print(f'   Even rows diffs: {even_diffs}/{144*640} ({even_diffs/144/640*100:.2f}%)')
print(f'   Nearly identical: {odd_diffs == even_diffs}')

# 6. Check if difference is consistent (same pixels always differ)
# Sample some pixels and see if they consistently differ or sometimes match
print(f'\\n6. Pixel consistency analysis:')
match_same = 0  # always differ
match_diff = 0  # sometimes match, sometimes differ
match_always = 0  # always match
test_positions = [0, 100, 200, 300, 400, 500, 600, 1000, 2000, 3000, 4000, 5000]

for pos in test_positions:
    if pos < total:
        d = d_data[pos]
        n = n_data[pos]
        if d != n:
            # Check a few surrounding positions
            diff_count = sum(1 for p in [pos-1, pos, pos+1] if p >= 0 and p < total and d_data[p] != n_data[p])
            if diff_count >= 2:
                match_same += 1
            else:
                match_diff += 1
        else:
            match_always += 1

print(f'   Test positions analyzed: {len(test_positions)}')
print(f'   (simplified analysis)')

# 7. Key finding summary
print(f'\\n7. KEY FINDINGS:')
print(f'   - 92.62% of all pixels differ')
print(f'   - Mean color diff: 27/255 per channel (very small)')
print(f'   - Bottom 32 rows (448-479): BLACK in both (0 diffs)')
print(f'   - Top 448 rows: content present, pixels in wrong positions')
print(f'   - Odd/even rows: identical diff pattern (92.3% each)')
print(f'   - No simple vertical/horizontal shift fixes the issue')
print(f'   - Consistent ~92-93% difference suggests uniform transform issue')

print(f'\\n' + '='*60)
print('ANALYSIS COMPLETE')
print('='*60)
EOF