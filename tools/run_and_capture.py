import ctypes
from ctypes import wintypes
import subprocess
import time
import sys
import os
import shutil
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
user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]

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

def setup_desktop():
    hwinsta = user32.OpenWindowStationW("WinSta0", False, 0x037F)
    if hwinsta:
        user32.SetProcessWindowStation(hwinsta)
    hdesk = user32.OpenDesktopW("Default", 0, False, 0x01FF)
    if hdesk:
        user32.SetThreadDesktop(hdesk)
    return hdesk

def find_hwnd_for_pid(pid):
    hdesk = setup_desktop()
    found = []

    def enum_cb(hwnd, lparam):
        p = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p))
        if p.value == pid:
            rect = RECT()
            user32.GetWindowRect(hwnd, ctypes.byref(rect))
            w = rect.right - rect.left
            h = rect.bottom - rect.top
            length = user32.GetWindowTextLengthW(hwnd)
            title = ""
            if length > 0:
                buf = ctypes.create_unicode_buffer(length + 1)
                user32.GetWindowTextW(hwnd, buf, length + 1)
                title = buf.value
            if w > 100 and h > 100:
                found.append((hwnd, title, rect, w, h))
        return True

    if hdesk:
        DESKENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
        user32.EnumDesktopWindows(hdesk, DESKENUMPROC(enum_cb), 0)
    else:
        WNDENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
        user32.EnumWindows(WNDENUMPROC(enum_cb), 0)

    if found:
        return found[0]
    return (None, None, None, 0, 0)

def capture_hwnd(hwnd, w, h, output_path):
    hdc_window = user32.GetDC(hwnd)
    hdc_mem = gdi32.CreateCompatibleDC(hdc_window)
    hbm = gdi32.CreateCompatibleBitmap(hdc_window, w, h)
    old_bm = gdi32.SelectObject(hdc_mem, hbm)

    PW_RENDERFULLCONTENT = 2
    res = user32.PrintWindow(hwnd, hdc_mem, PW_RENDERFULLCONTENT)
    if not res:
        print("[CAPTURE] PrintWindow failed, trying standard PrintWindow...")
        res = user32.PrintWindow(hwnd, hdc_mem, 0)
    if not res:
        print("[CAPTURE] PrintWindow failed, trying BitBlt...")
        SRCCOPY = 0x00CC0020
        gdi32.BitBlt(hdc_mem, 0, 0, w, h, hdc_window, 0, 0, SRCCOPY)

    bmi = BITMAPINFOHEADER()
    bmi.biSize = ctypes.sizeof(BITMAPINFOHEADER)
    bmi.biWidth = w
    bmi.biHeight = -h  # top-down
    bmi.biPlanes = 1
    bmi.biBitCount = 32
    bmi.biCompression = 0

    buf = (ctypes.c_char * (w * h * 4))()
    gdi32.GetDIBits(hdc_mem, hbm, 0, h, buf, ctypes.byref(bmi), 0)

    gdi32.SelectObject(hdc_mem, old_bm)
    gdi32.DeleteObject(hbm)
    gdi32.DeleteDC(hdc_mem)
    user32.ReleaseDC(hwnd, hdc_window)

    im = Image.frombuffer('RGBA', (w, h), bytes(buf), 'raw', 'BGRA', 0, 1)
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    im.save(output_path)
    print(f"[CAPTURE] Successfully saved screenshot ({w}x{h}) to: {output_path}")

def run_and_capture(duration_sec=4.0, output_path="screenshot.png"):
    exe_path = os.path.abspath(r"build\Release\Game_Native.exe")
    cwd = os.path.abspath(r".")
    
    print(f"[LAUNCH] Starting {exe_path} in {cwd}...")
    proc = subprocess.Popen([exe_path], cwd=cwd)
    print(f"[LAUNCH] Process PID: {proc.pid}")

    start_time = time.time()
    hwnd, title, rect, w, h = None, None, None, 0, 0
    while time.time() - start_time < 8.0:
        hwnd, title, rect, w, h = find_hwnd_for_pid(proc.pid)
        if hwnd:
            break
        hw = user32.FindWindowW("WiiNativeGameWindow", None)
        if not hw:
            hw = user32.FindWindowW(None, "Wii Game - Native Windows Port (DirectX 12)")
        if hw:
            r = RECT()
            user32.GetWindowRect(hw, ctypes.byref(r))
            length = user32.GetWindowTextLengthW(hw)
            buf = ctypes.create_unicode_buffer(length + 1)
            user32.GetWindowTextW(hw, buf, length + 1)
            hwnd, title, rect, w, h = hw, buf.value, r, r.right - r.left, r.bottom - r.top
            break
        time.sleep(0.3)

    print(f"[FIND] Window HWND: {hwnd}, title: '{title}', size: {w}x{h}")

    if not hwnd:
        # Fallback to searching by window title
        def title_cb(h_wnd, lparam):
            nonlocal hwnd, title, rect, w, h
            length = user32.GetWindowTextLengthW(h_wnd)
            if length > 0:
                buf = ctypes.create_unicode_buffer(length + 1)
                user32.GetWindowTextW(h_wnd, buf, length + 1)
                if "Wii Game" in buf.value:
                    r = RECT()
                    user32.GetWindowRect(h_wnd, ctypes.byref(r))
                    hwnd, title, rect, w, h = h_wnd, buf.value, r, r.right - r.left, r.bottom - r.top
            return True
        hdesk = setup_desktop()
        DESKENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
        user32.EnumDesktopWindows(hdesk, DESKENUMPROC(title_cb), 0)
        print(f"[FIND FALLBACK] Window HWND: {hwnd}, title: '{title}', size: {w}x{h}")

    wait_remaining = max(0.5, duration_sec - 1.5)
    time.sleep(wait_remaining)

    if hwnd:
        capture_hwnd(hwnd, w, h, output_path)
    else:
        print("[ERROR] Could not find HWND for Game_Native.exe!")

    print("[SHUTDOWN] Terminating process...")
    proc.terminate()
    try:
        proc.wait(timeout=2)
    except subprocess.TimeoutExpired:
        proc.kill()
    print("[SHUTDOWN] Process terminated.")

if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "screenshot.png"
    dur = float(sys.argv[2]) if len(sys.argv) > 2 else 4.0
    run_and_capture(dur, out)
