"""Launch the native Wii runtime, drive scripted keyboard/mouse input, capture window shots.

Usage:
  python tools/run_game.py --exe build/Release/WiiRuntimeStub.exe --disc "FIFA 15 ... .wbfs" \
      --duration 45 --shots 4,8,12,20,30,44 --keys 9:RETURN,14:RETURN --outdir run_out

Keys are sent as tap (down 80ms, up) to the focused game window; mouse moves are absolute
fractions of the client area. Everything is best-effort: missing window shots are reported,
never fatal, so a run always leaves its log behind for inspection.
"""
import argparse
import ctypes
from ctypes import wintypes
import os
import subprocess
import sys
import time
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
gdi32.GetDIBits.argtypes = [wintypes.HDC, wintypes.HBITMAP, wintypes.UINT, wintypes.UINT,
                            ctypes.c_void_p, ctypes.c_void_p, wintypes.UINT]
gdi32.DeleteObject.argtypes = [wintypes.HGDIOBJ]
gdi32.DeleteDC.argtypes = [wintypes.HDC]
user32.PrintWindow.argtypes = [wintypes.HWND, wintypes.HDC, wintypes.UINT]
user32.PrintWindow.restype = wintypes.BOOL
user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user32.PostMessageW.restype = wintypes.BOOL


class RECT(ctypes.Structure):
    _fields_ = [('left', wintypes.LONG), ('top', wintypes.LONG),
                ('right', wintypes.LONG), ('bottom', wintypes.LONG)]


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [
        ('biSize', wintypes.DWORD), ('biWidth', wintypes.LONG), ('biHeight', wintypes.LONG),
        ('biPlanes', wintypes.WORD), ('biBitCount', wintypes.WORD),
        ('biCompression', wintypes.DWORD), ('biSizeImage', wintypes.DWORD),
        ('biXPelsPerMeter', wintypes.LONG), ('biYPelsPerMeter', wintypes.LONG),
        ('biClrUsed', wintypes.DWORD), ('biClrImportant', wintypes.DWORD),
    ]


def attach_desktop():
    hwinsta = user32.OpenWindowStationW("WinSta0", False, 0x037F)
    if hwinsta:
        user32.SetProcessWindowStation(hwinsta)
    hdesk = user32.OpenDesktopW("Default", 0, False, 0x01FF)
    if hdesk:
        user32.SetThreadDesktop(hdesk)
    return hdesk


def find_window(pid):
    hdesk = attach_desktop()
    found = []

    def cb(hwnd, _):
        p = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p))
        if p.value != pid or not user32.IsWindowVisible(hwnd):
            return True
        r = RECT()
        user32.GetWindowRect(hwnd, ctypes.byref(r))
        w, h = r.right - r.left, r.bottom - r.top
        if w < 100 or h < 100:
            return True
        n = user32.GetWindowTextLengthW(hwnd)
        buf = ctypes.create_unicode_buffer(n + 1)
        user32.GetWindowTextW(hwnd, buf, n + 1)
        found.append((hwnd, buf.value, r, w, h))
        return True

    if hdesk:
        proc = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)(cb)
        user32.EnumDesktopWindows(hdesk, proc, 0)
    else:
        proc = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)(cb)
        user32.EnumWindows(proc, 0)
    return found[0] if found else (None, None, None, 0, 0)


def capture(hwnd, w, h, path):
    hdc = user32.GetDC(hwnd)
    mem = gdi32.CreateCompatibleDC(hdc)
    bmp = gdi32.CreateCompatibleBitmap(hdc, w, h)
    old = gdi32.SelectObject(mem, bmp)
    ok = user32.PrintWindow(hwnd, mem, 2)
    if not ok:
        gdi32.BitBlt(mem, 0, 0, w, h, hdc, 0, 0, 0x00CC0020)
    bmi = BITMAPINFOHEADER()
    bmi.biSize = ctypes.sizeof(BITMAPINFOHEADER)
    bmi.biWidth = w
    bmi.biHeight = -h
    bmi.biPlanes = 1
    bmi.biBitCount = 32
    buf = (ctypes.c_char * (w * h * 4))()
    gdi32.GetDIBits(mem, bmp, 0, h, buf, ctypes.byref(bmi), 0)
    gdi32.SelectObject(mem, old)
    gdi32.DeleteObject(bmp)
    gdi32.DeleteDC(mem)
    user32.ReleaseDC(hwnd, hdc)
    Image.frombuffer('RGBA', (w, h), bytes(buf), 'raw', 'BGRA', 0, 1).save(path)


KEYEVENTF_KEYUP = 0x0002
INPUT_KEYBOARD = 1


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [('wVk', wintypes.WORD), ('wScan', wintypes.WORD),
                ('dwFlags', wintypes.DWORD), ('time', wintypes.DWORD),
                ('dwExtraInfo', ctypes.POINTER(ctypes.c_ulong))]


class _INPUTunion(ctypes.Union):
    _fields_ = [('ki', KEYBDINPUT)]


class INPUT(ctypes.Structure):
    _fields_ = [('type', wintypes.DWORD), ('u', _INPUTunion)]


SEND_INPUT = False


def send_key(hwnd, vk, hold_ms=80):
    def ev(flags):
        inp = INPUT(type=INPUT_KEYBOARD)
        inp.u.ki.wVk = vk
        inp.u.ki.dwFlags = flags
        user32.SendInput(1, ctypes.byref(inp), ctypes.sizeof(INPUT))
    # PostMessage reaches the native runtime even when the foreground lock refuses SetForegroundWindow.
    # Dolphin's DInput keyboard device polls the global key state, so it needs SendInput instead.
    if hwnd:
        user32.PostMessageW(hwnd, 0x0100, vk, 0)
    if SEND_INPUT or not hwnd:
        ev(0)
    time.sleep(hold_ms / 1000.0)
    if hwnd:
        user32.PostMessageW(hwnd, 0x0101, vk, 0)
    if SEND_INPUT or not hwnd:
        ev(KEYEVENTF_KEYUP)


def send_mouse_abs(hwnd, fx, fy):
    r = RECT()
    user32.GetClientRect(hwnd, ctypes.byref(r))
    x = r.left + int((r.right - r.left) * fx)
    y = r.top + int((r.bottom - r.top) * fy)
    pt = wintypes.POINT(x, y)
    user32.ClientToScreen(hwnd, ctypes.byref(pt))
    user32.SetCursorPos(pt.x, pt.y)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exe', required=True)
    ap.add_argument('--disc', default='')
    ap.add_argument('--extra', action='append', default=[], help='extra arguments before the disc path')
    ap.add_argument('--duration', type=float, default=30.0)
    ap.add_argument('--shots', default='')
    ap.add_argument('--keys', default='')
    ap.add_argument('--send-input', action='store_true',
                    help='also inject keys with SendInput (needed by Dolphin DInput)')
    ap.add_argument('--outdir', default='run_out')
    args = ap.parse_args()

    global SEND_INPUT
    SEND_INPUT = args.send_input
    os.makedirs(args.outdir, exist_ok=True)
    cmd = [os.path.abspath(args.exe)] + args.extra
    if args.disc:
        cmd.append(os.path.abspath(args.disc))
    log_path = os.path.abspath('native_runtime.log')
    if os.path.exists(log_path):
        os.remove(log_path)
    print('[LAUNCH]', cmd, flush=True)
    proc = subprocess.Popen(cmd, cwd=os.path.abspath('.'))

    hwnd, title, rect, w, h = None, None, None, 0, 0
    deadline = time.time() + 10
    while time.time() < deadline:
        hwnd, title, rect, w, h = find_window(proc.pid)
        if hwnd:
            break
        time.sleep(0.25)
    print('[WINDOW]', hwnd, repr(title), f'{w}x{h}', flush=True)

    shots = sorted(float(x) for x in args.shots.split(',') if x.strip())
    keys = []
    for item in args.keys.split(','):
        if not item.strip():
            continue
        t, vk = item.split(':')
        keys.append((float(t), vk.strip()))
    keys.sort()
    start = time.time()
    shot_idx = 0
    key_idx = 0
    while time.time() - start < args.duration:
        t = time.time() - start
        while key_idx < len(keys) and t >= keys[key_idx][0]:
            name = keys[key_idx][1]
            vk = getattr(wintypes, 'VK_' + name) if hasattr(wintypes, 'VK_' + name) else None
            if vk is None:
                vk = ord(name.upper()) if len(name) == 1 else {'RETURN': 0x0D, 'SPACE': 0x20,
                    'UP': 0x26, 'DOWN': 0x28, 'LEFT': 0x25, 'RIGHT': 0x27,
                    'ESCAPE': 0x1B, 'TAB': 0x09}.get(name)
            if hwnd:
                user32.ShowWindow(hwnd, 9)
                user32.SetForegroundWindow(hwnd)
                time.sleep(0.05)
            print(f'[KEY] t={t:.1f} {name} vk={vk}', flush=True)
            if vk:
                send_key(hwnd, vk)
            key_idx += 1
        while shot_idx < len(shots) and t >= shots[shot_idx]:
            if hwnd:
                hwnd, title, rect, w, h = find_window(proc.pid)
                path = os.path.join(args.outdir, f'shot_{shots[shot_idx]:05.1f}s.png')
                try:
                    capture(hwnd, w, h, path)
                    print('[SHOT]', path, flush=True)
                except Exception as exc:  # noqa: BLE001 - diagnostics harness
                    print('[SHOT-FAIL]', exc, flush=True)
            shot_idx += 1
        if proc.poll() is not None:
            print('[EXIT] process ended early rc=', proc.returncode, flush=True)
            break
        time.sleep(0.05)

    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.kill()
    print('[DONE] log:', log_path, flush=True)
    if os.path.exists(log_path):
        with open(log_path, 'r', encoding='utf-8', errors='replace') as f:
            lines = f.readlines()
        print('[LOG] last lines:', flush=True)
        for line in lines[-25:]:
            print('   ', line.rstrip(), flush=True)


if __name__ == '__main__':
    main()
