#pragma once
// Piccolo strato di compatibilita' di piattaforma.
// Su Windows include <windows.h> (comportamento identico alla build originale).
// Su Linux/Ubuntu fornisce solo i simboli Win32 usati dal codice portabile:
// orologio, Sleep, OutputDebugStringA, codici tasto virtuali (VK_*) e alias
// dei tipi interi Win32 ricorrenti. Nessuna dipendenza esterna.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#if defined(_WIN32)
#include <windows.h>
#else
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <unistd.h>

// Alias dei tipi Win32 usati nei file condivisi.
using DWORD = uint32_t;
using WORD = uint16_t;
using BYTE = uint8_t;
using UINT = unsigned int;
using BOOL = int;
using ULONGLONG = unsigned long long;
using LONGLONG = long long;
using LONG = int32_t;
using SHORT = int16_t;
using USHORT = uint16_t;
using UCHAR = uint8_t;
using LPVOID = void*;
using HANDLE = void*;
using HWND = void*;
using HINSTANCE = void*;
using HMODULE = void*;
using HDC = void*;
using HBITMAP = void*;
using HBRUSH = void*;
using HFONT = void*;
using HGDIOBJ = void*;
using HPEN = void*;
using HRGN = void*;
using HGLOBAL = void*;
using HRSRC = void*;
using HCURSOR = void*;
using HICON = void*;
using LRESULT = intptr_t;
using WPARAM = uintptr_t;
using LPARAM = intptr_t;
using UINT_PTR = uintptr_t;
using INT_PTR = intptr_t;
using LONG_PTR = intptr_t;
using ULONG_PTR = uintptr_t;
using COLORREF = uint32_t;
using ATOM = uint16_t;
using WCHAR = wchar_t;
using LPWSTR = wchar_t*;
using LPCWSTR = const wchar_t*;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef ERROR_SUCCESS
#define ERROR_SUCCESS 0L
#endif

inline void Sleep(unsigned int ms) {
    if (ms == 0u) {
        std::this_thread::yield();
    } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
}

inline uint64_t GetTickCount64() {
    using namespace std::chrono;
    return (uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

inline void OutputDebugStringA(const char*) {}

// Codici tasto virtuali Win32 usati da input_manager / runtime / test.
#ifndef VK_LBUTTON
#define VK_LBUTTON 0x01
#define VK_RBUTTON 0x02
#define VK_MBUTTON 0x04
#define VK_XBUTTON1 0x05
#define VK_XBUTTON2 0x06
#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_ESCAPE 0x1B
#define VK_SPACE 0x20
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_END 0x23
#define VK_HOME 0x24
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_INSERT 0x2D
#define VK_DELETE 0x2E
#define VK_LWIN 0x5B
#define VK_NUMPAD2 0x62
#define VK_NUMPAD4 0x64
#define VK_NUMPAD6 0x66
#define VK_NUMPAD8 0x68
#define VK_F1 0x70
#define VK_F2 0x71
#define VK_F3 0x72
#define VK_F4 0x73
#define VK_F5 0x74
#define VK_F6 0x75
#define VK_F7 0x76
#define VK_F8 0x77
#define VK_F9 0x78
#define VK_F10 0x79
#define VK_F11 0x7A
#define VK_F12 0x7B
#define VK_LSHIFT 0xA0
#define VK_RSHIFT 0xA1
#define VK_LCONTROL 0xA2
#define VK_RCONTROL 0xA3
#define VK_LMENU 0xA4
#define VK_RMENU 0xA5
#endif

#endif // _WIN32
