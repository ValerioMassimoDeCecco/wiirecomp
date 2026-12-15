import sys
from PIL import Image

for path in sys.argv[1:]:
    im = Image.open(path).convert('RGB')
    w, h = im.size
    px = im.load()
    # salta la title bar della finestra (misure sul solo client area, come il render pane Dolphin)
    top = 34 if 'dolphin' in path.lower() else 34
    minx, miny, maxx, maxy = w, h, -1, -1
    for y in range(top, h):
        for x in range(w):
            r, g, b = px[x, y]
            if max(r, g, b) > 60:
                if x < minx: minx = x
                if x > maxx: maxx = x
                if y < miny: miny = y
                if y > maxy: maxy = y
    ch = h - top
    print(f"{path}: size={w}x{h} (client {w}x{ch})")
    if maxx >= 0:
        tw, th = maxx - minx + 1, maxy - miny + 1
        print(f"  text bbox x: {minx}..{maxx} ({minx/w:.3f}..{maxx/w:.3f})  y: {miny-top}..{maxy-top} ({(miny-top)/ch:.3f}..{(maxy-top)/ch:.3f})")
        print(f"  text w/h ratio: {tw/th:.3f}")
    print(f"  corners(client): TL={px[2,max(top+2,0)]} TR={px[w-3,max(top+2,0)]} BL={px[2,h-3]} BR={px[w-3,h-3]} center={px[w//2,h//2]}")
    print(f"  mid-right: {px[int(w*0.97), h//2]}  mid-left: {px[int(w*0.03), h//2]}")
