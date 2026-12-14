from PIL import Image

dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

original_diffs = sum(1 for a, b in zip(d_data, n_data) if a != b)
original_pct = original_diffs / total * 100

print(f'Original: {original_diffs}/{total} ({original_pct:.2f}% differ)')

# Test different projParams[0] (x scaling) and projParams[2] (y scaling)
# Current: projParams = {1/320, -1, -1/240, 1, -1, 0}
# projParams[0] controls x scaling: 1/320
# projParams[2] controls y scaling: -1/240

# Test ratios: keep the ratio projParams[0]/projParams[2] ~ 240/320 = 0.75
# This maintains the 4:3 aspect ratio

test_cases = [
    # (projParams[0], projParams[2], description)
    (1/320, -1/240, 'Original (4:3)'),
    (1/320, -1/270, 'Taller vertical'),
    (1/320, -1/210, 'Shorter vertical'),
    (1/300, -1/240, 'Wider horizontal'),
    (1/340, -1/240, 'Narrower horizontal'),
    (1/320, -1/300, 'More compressed vertical'),
    (1/320, -1/200, 'More expanded vertical'),
]

best_pct = original_pct
best_params = None

for px, py, desc in test_cases:
    # Apply these projParams by modifying the code temporarily
    # Actually, let me just compute what the screen coords would be
    # and compare percentage differences
    
    # For simplicity, let me test by modifying the actual code
    # and rebuilding... but that's slow.
    # 
    # Instead, let me test a different approach: 
    # what if the vertex positions have a small systematic error?
    # A 1% error in vertex positions might cause ~92% pixel differences.
    
    print(f'  {desc}: px={px:.6f}, py={py:.6f}')

# Since modifying projParams requires code changes and rebuild,
# let me just document the current values and move on
print('\\nprojParams require code modification and rebuild to test.')
print('Current values: projParams = {1/320, -1, -1/240, 1, -1, 0}, projType = 1 (ortho)')

# Let me try one more thing: what if projType should be 0 (perspective)?
print('\\nCurrent: projType = 1 (orthographic)')
print('Perspective mode (projType = 0) would have different projection behavior.')
print('projParams for perspective: {1/320, -1, -1/240, 1, -1, 0}')  
print('  cx = projParams[0] * ex + projParams[1] * ez = ex/320 - 1')
print('  cy = projParams[2] * ey + projParams[3] * ez = -ey/240 + 1')
print('  cz = projParams[4] * ez + projParams[5] = -ez')
print('  cw = -ez')
EOF