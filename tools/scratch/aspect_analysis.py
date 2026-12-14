from PIL import Image

dolphin = Image.open('dolphin_xfb.bmp').convert('RGB')
native = Image.open('native_xfb.bmp').convert('RGB')

d_data = list(dolphin.getdata())
n_data = list(native.getdata())
total = 480 * 640

print("Aspect ratio analysis:")
print(f"656/519 = {656/519:.4f}")
print(f"4/3 = {4/3:.4f}")
print(f"16/9 = {16/9:.4f}")
print(f"5/4 = {5/4:.4f}")

# The dolphin XFB is 640x480 (confirmed), but the screenshot size 656x519
# is likely due to the Dolphin UI overlay or rendering offset, not the actual XFB.
# The actual comparison is at 640x480.

print("\nKey finding: The aspect ratio mismatch between 4:3 (Wii native) and 16:9")
print("(wii_recomp window config) is unlikely to be the direct cause of the")
print("~92% pixel difference, since both XFB images are 640x480 (4:3).")
print("The window size (1920x1080) is just the display window, not the internal resolution.")

print("\nThe root cause is likely in the vertex transformation/projection pipeline,")
print("causing pixels to be rasterized at slightly different positions while")
print("retaining similar color values (mean diff 27/255).")
EOF