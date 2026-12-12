import ctypes
from ctypes import wintypes
import sys
import os
from PIL import Image

user32 = ctypes.windll.user32
gdi32 = ctypes.windll.gdi32

user32.GetDC.restype = wintypes.HDC
user32.GetDC.argtypes = [wintypes.HWND]
user32.ReleaseDC.argtypes = [wintypes.HWND, wintypes.HDC]
gdi32.CreateCompatibleDC.restype = wintypes.HDC
gdi32.CreateCompatibleDC.argtypes = [wintypes.HDC]
gdi32.CreateCompatibleBitmap.restype = wintypes.HBITMAP
gdi32.CreateCompatibleBitmap.argtypes = [wintypes.HDC, ctypes.c_int, ctypes.c_int]
gdi32.SelectObject.restype = wintypes.HGDIOBJ
gdi32.SelectObject.argtypes = [wintypes.HDC, wintypes.HGDIOBJ]
gdi32.BitBlt.argtypes = [wintypes.HDC, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                         wintypes.HDC, ctypes.c_int, ctypes.c_int, wintypes.DWORD]
gdi32.GetDIBits.argtypes = [wintypes.HDC, wintypes.HBITMAP, wintypes.UINT, wintypes.UINT, ctypes.c_void_p, ctypes.c_void_p, wintypes.UINT]
gdi32.DeleteObject.argtypes = [wintypes.HGDIOBJ]
gdi32.DeleteDC.argtypes = [wintypes.HDC]

class RECT(ctypes.Structure):
    _fields_ = [
        ('left', wintypes.LONG),
        ('top', wintypes.LONG),
        ('right', wintypes.LONG),
        ('bottom', wintypes.LONG)
    ]

user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(RECT)]
user32.GetWindowTextLengthW.argtypes = [wintypes.HWND]
user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.IsWindowVisible.argtypes = [wintypes.HWND]
user32.PrintWindow.argtypes = [wintypes.HWND, wintypes.HDC, wintypes.UINT]
user32.PrintWindow.restype = wintypes.BOOL

class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [
        ('biSize', wintypes.DWORD),
        ('biWidth', wintypes.LONG),
        ('biHeight', wintypes.LONG),
        ('biPlanes', wintypes.WORD),
        ('biBitCount', wintypes.WORD),
        ('biCompression', wintypes.DWORD),
        ('biSizeImage', wintypes.DWORD),
        ('biXPelsPerMeter', wintypes.LONG),
        ('biYPelsPerMeter', wintypes.LONG),
        ('biClrUsed', wintypes.DWORD),
        ('biClrImportant', wintypes.DWORD),
    ]

def find_game_window():
    hwinsta = user32.OpenWindowStationW("WinSta0", False, 0x037F)
    if hwinsta:
        user32.SetProcessWindowStation(hwinsta)
    hdesk = user32.OpenDesktopW("Default", 0, False, 0x01FF)
    if hdesk:
        user32.SetThreadDesktop(hdesk)

    found_hwnd = []
    def check_hwnd(hwnd):
        rect = RECT()
        user32.GetWindowRect(hwnd, ctypes.byref(rect))
        w = rect.right - rect.left
        h = rect.bottom - rect.top
        length = user32.GetWindowTextLengthW(hwnd)
        if length > 0 and w > 200 and h > 200:
            buf = ctypes.create_unicode_buffer(length + 1)
            user32.GetWindowTextW(hwnd, buf, length + 1)
            t = buf.value
            if "Wii Game" in t or "DirectX 12" in t or "WiiNative" in t:
                found_hwnd.append((hwnd, t, rect, w, h))

    if hdesk:
        def desk_cb(hwnd, lparam):
            check_hwnd(hwnd)
            return True
        DESKENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
        user32.EnumDesktopWindows(hdesk, DESKENUMPROC(desk_cb), 0)
    else:
        def enum_cb(hwnd, lparam):
            check_hwnd(hwnd)
            return True
        WNDENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
        user32.EnumWindows(WNDENUMPROC(enum_cb), 0)

    return found_hwnd[0] if found_hwnd else (None, None, None, 0, 0)

def capture_screen_or_window(output_path="screenshot.png"):
    hwnd, title, rect, gw, gh = find_game_window()
    if not hwnd:
        print("Warning: Game window not found, falling back to full desktop")
        gx = 0
        gy = 0
        gw = user32.GetSystemMetrics(0)
        gh = user32.GetSystemMetrics(1)
        target_hwnd = None
    else:
        gx = max(0, rect.left)
        gy = max(0, rect.top)
        print(f"Found game window HWND {hwnd}: '{title}' ({gw}x{gh})")
        target_hwnd = hwnd

    hdc_screen = user32.GetDC(None)
    hdc_mem = gdi32.CreateCompatibleDC(hdc_screen)
    hbm = gdi32.CreateCompatibleBitmap(hdc_screen, gw, gh)
    old_bm = gdi32.SelectObject(hdc_mem, hbm)
    
    # Try PrintWindow with PW_RENDERFULLCONTENT (2) first if we have target_hwnd
    success = False
    if target_hwnd:
        PW_RENDERFULLCONTENT = 2
        res = user32.PrintWindow(target_hwnd, hdc_mem, PW_RENDERFULLCONTENT)
        if res:
            success = True
            print("Captured window via PrintWindow (PW_RENDERFULLCONTENT)")
    
    if not success:
        SRCCOPY = 0x00CC0020
        gdi32.BitBlt(hdc_mem, 0, 0, gw, gh, hdc_screen, gx, gy, SRCCOPY)
        print("Captured via BitBlt from screen DC")
    
    bmi = BITMAPINFOHEADER()
    bmi.biSize = ctypes.sizeof(BITMAPINFOHEADER)
    bmi.biWidth = gw
    bmi.biHeight = -gh  # top-down
    bmi.biPlanes = 1
    bmi.biBitCount = 32
    bmi.biCompression = 0
    
    buf = (ctypes.c_char * (gw * gh * 4))()
    gdi32.GetDIBits(hdc_mem, hbm, 0, gh, buf, ctypes.byref(bmi), 0)
    
    gdi32.SelectObject(hdc_mem, old_bm)
    gdi32.DeleteObject(hbm)
    gdi32.DeleteDC(hdc_mem)
    user32.ReleaseDC(None, hdc_screen)
    
    im = Image.frombuffer('RGBA', (gw, gh), bytes(buf), 'raw', 'BGRA', 0, 1)
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    im.save(output_path)
    print(f"Saved screenshot ({gw}x{gh}) to {output_path}")
    return output_path

if __name__ == '__main__':
    out = sys.argv[1] if len(sys.argv) > 1 else "screenshot.png"
    capture_screen_or_window(out)
