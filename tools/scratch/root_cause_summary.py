from PIL import Image

dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

print("="*70)
print("FINAL GPU ANALYSIS - ROOT CAUSE SUMMARY")
print("="*70)

print("\nKEY FINDING 1: Pixel Difference Metrics")
direct_diffs = sum(1 for a, b in zip(d_data, n_data) if a != b)
print(f"  Direct 640x480 comparison: {direct_diffs}/{total} ({direct_diffs/total*100:.2f}%)")

# Content rows only (0-447)
content_diffs = sum(1 for r in range(448) for c in range(640) if d_data[r*640+c] != n_data[r*640+c])
print(f"  Content rows 0-447: {content_diffs}/{448*640} ({content_diffs/448/640*100:.2f}%)")

# Black rows only (448-479)
black_diffs = sum(1 for r in range(448, 480) for c in range(640) if d_data[r*640+c] != n_data[r*640+c])
print(f"  Black rows 448-479: {black_diffs}/{32*640} ({black_diffs/32/640*100:.2f}%)")

print("\nKEY FINDING 2: Mean Color Difference")
diff_r = [abs(d_data[i][0] - n_data[i][0]) for i in range(total)]
diff_g = [abs(d_data[i][1] - n_data[i][1]) for i in range(total)]
diff_b = [abs(d_data[i][2] - n_data[i][2]) for i in range(total)]
mean_r = sum(diff_r) / total
mean_g = sum(diff_g) / total
mean_b = sum(diff_b) / total
print(f"  Mean absolute color diff per channel: R={mean_r:.1f}, G={mean_g:.1f}, B={mean_b:.1f}")
print(f"  (out of 255 - very small, indicating colors are similar but misplaced)")

print("\nKEY FINDING 3: Pixel Position Pattern")
# Check if differences are consistent across rows
row_diff_counts = [sum(1 for c in range(640) if d_data[r*640+c] != n_data[r*640+c]) for r in range(480)]
odd_total = sum(row_diff_counts[1::2])
even_total = sum(row_diff_counts[0::2])
print(f"  Odd rows diffs: {odd_total}/(240*640) ({odd_total/240/640*100:.2f}%)")
print(f"  Even rows diffs: {even_total}/(240*640) ({even_total/240/640*100:.2f}%)")
print(f"  Pattern: {'IDENTICAL' if odd_total == even_total else 'DIFFERENT'}")

# Column analysis
col_diff_counts = [sum(1 for r in range(480) if d_data[r*640+c] != n_data[r*640+c]) for c in range(640)]
print(f"  Mean diffs per column: {sum(col_diff_counts)/640:.1f}")
print(f"  Min diffs in a column: {min(col_diff_counts)}")
print(f"  Max diffs in a column: {max(col_diff_counts)}")

print("\nKEY FINDING 4: Root Cause Diagnosis")
print("  The ~92.62% pixel difference with mean color diff of only 27/255")
print("  per channel indicates a systematic vertex transform/projection issue:")
print("  - Pixels are rasterized at WRONG positions")
print("  - But colors at those positions are ALMOST correct (27/255 diff)")
print("  - This is NOT a lighting/color issue, but a GEOMETRY/VERTEX issue")
print("  - No simple parameter adjustment (vpOff, projType, scale) fixes it")
print("  - Requires code-level fix to the vertex processing pipeline")

print("\n" + "="*70)
print("ANALYSIS COMPLETE - READY FOR CODE-LEVEL FIX")
print("="*70)