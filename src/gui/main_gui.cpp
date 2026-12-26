// Le macro min/max di windows.h (windef.h) spaccano ogni std::max/std::min:
// C2589 "'(': illegal token on right side of '::'". Stesso pattern degli
// header del repo (wii_runtime.hpp & co.), che NOMINMAX devono vederlo
// prima di includere <windows.h>.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dbt.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <winhttp.h>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <array>
#include <cstring>
#include <mutex>
#include <queue>
#include <sstream>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <algorithm>
#include <cmath>
#include "wii_types.hpp"
#include "wbfs_reader.hpp"
#include "recompiler_api.hpp"
#include "build_log.hpp"
#include "studio_version.hpp"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(linker,"\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif

// Custom Window Messages
#define WM_APP_APPEND_LOG   (WM_APP + 1)
#define WM_APP_BUILD_DONE   (WM_APP + 2)
#define WM_APP_UPDATE_DONE  (WM_APP + 3)
#define WM_APP_UPDATE_PROGRESS (WM_APP + 4)
#define WM_APP_UPDATE_DOWNLOADED (WM_APP + 5)

// UI IDs
#define IDC_BTN_BROWSE      102
#define IDC_BTN_RUN         104
#define IDC_BTN_COMPILE     107
#define IDC_CHECK_UPDATES   108
#define IDC_LOG_COPY        112
#define IDC_LOG_CLEAR       113
#define IDT_MARQUEE         1

// Palette minimal dark (mockup minimal_dark.png)
static const COLORREF kColorBg        = RGB(12, 13, 15);     // #0C0D0F
static const COLORREF kColorCard      = RGB(18, 19, 22);     // #121316
static const COLORREF kColorCardLine  = RGB(34, 36, 41);     // #222429
static const COLORREF kColorText      = RGB(236, 236, 238);  // #ECECEE
static const COLORREF kColorSecondary = RGB(139, 141, 148);  // #8B8D94
static const COLORREF kColorMuted     = RGB(98, 101, 109);   // #62656D
static const COLORREF kColorTag       = RGB(85, 88, 95);     // #55585F
static const COLORREF kColorSubtle    = RGB(124, 127, 135);  // #7C7F87
static const COLORREF kColorAccent    = RGB(145, 201, 219);  // #91C9DB
static const COLORREF kColorBtnDark   = RGB(23, 24, 28);     // #17181C
static const COLORREF kColorWarn      = RGB(196, 160, 90);   // #C4A05A
static const COLORREF kColorError     = RGB(212, 106, 106);  // #D46A6A

// DPI corrente della finestra (96 = 100%).
static UINT g_Dpi = 96;
static inline int Dp(int v) { return MulDiv(v, (int)g_Dpi, 96); }
static inline float Dpf(float v) { return v * (float)g_Dpi / 96.0f; }
static inline UINT QueryWindowDpi(HWND hwnd) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
        auto fn = reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow"));
        if (fn) {
            UINT d = fn(hwnd);
            if (d) return d;
        }
    }
    HDC dc = GetDC(hwnd);
    int d = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(hwnd, dc);
    return d > 0 ? (UINT)d : 96u;
}

// Global State
HINSTANCE g_hInstance = nullptr;
HWND g_hWndMain = nullptr;
HWND g_hBtnBrowse = nullptr;
HWND g_hBtnCompile = nullptr;
HWND g_hBtnRun = nullptr;

HFONT g_hFontHeading = nullptr;
HFONT g_hFontButton = nullptr;
HFONT g_hFontStatus = nullptr;
HFONT g_hFontLabel = nullptr;
HFONT g_hFontFooter = nullptr;
HFONT g_hFontMono = nullptr;
HBRUSH g_hBgBrush = nullptr;
HBRUSH g_hBorderBrush = nullptr;
HBRUSH g_hAccentBrush = nullptr;
HBRUSH g_hThumbBrush = nullptr;

bool g_Compiling = false;
bool g_RunReady = false;
UINT_PTR g_MarqueeTimer = 0;
int g_MarqueePos = 0;
int g_HoverButton = 0;
enum class StatusKind { None, Info, Success, Error };
std::wstring g_StatusText;
StatusKind g_StatusKind = StatusKind::None;

std::mutex g_LogMutex;
std::queue<std::wstring> g_LogQueue;
bool g_LogMessagePending = false;
std::ofstream g_BuildLog;

// Output disegnato direttamente in main_gui.cpp (studio_log_view.hpp resta per i test).
struct LogEntry {
    std::wstring text;
    BuildLogLevel level;
};
struct LogRow {
    std::wstring text;
    bool first;
    BuildLogLevel level;
};
std::vector<LogEntry> g_LogLines;
std::vector<LogRow> g_LogRows;
unsigned long long g_LogVersion = 0;
unsigned long long g_LogRowsVersion = ~0ull;
int g_LogRowsWidth = -1;
int g_LogScroll = 0;
bool g_LogFollow = true;

std::thread g_WorkerThread;
std::thread g_UpdateThread;
std::wstring g_UpdateResult;
std::wstring g_UpdateInstaller;
std::string g_UpdateTag;
bool g_UpdateAvailable = false;
bool g_UpdateBusy = false;
std::atomic_bool g_UpdateCancel{false};
std::wstring g_SelectedDolPath;
std::wstring g_SelectedDiscLabel;
bool g_AutoSelectedFallback = false;
std::filesystem::path g_LastBuiltExe;
std::filesystem::path g_ProjectRoot;
bool g_HasRepoSources = false;

static std::wstring AsciiToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int wlen = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    if (wlen <= 0) return std::wstring();
    std::wstring out((size_t)wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), wlen);
    return out;
}

static void CheckStudioUpdates(HWND hwnd) {
    g_UpdateAvailable = false;
    g_UpdateTag.clear();
    g_UpdateResult = L"Impossibile controllare gli aggiornamenti. Verifica la connessione e riprova.";
    HINTERNET session = WinHttpOpen(L"WiiRecomp-Studio",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET host = nullptr, request = nullptr;
    std::string body;
    if (session) {
        WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
        host = WinHttpConnect(session, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    }
    if (host) request = WinHttpOpenRequest(host, L"GET",
        L"/repos/ValerioMassimoDeCecco/wiirecomp/releases/latest", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    DWORD status = 0, statusSize = sizeof(status);
    bool ok = request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                  WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
              WinHttpReceiveResponse(request, nullptr) &&
              WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                  WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX) &&
              status == 200;
    if (ok) {
        char buffer[4096];
        DWORD count = 0;
        do {
            if (!WinHttpReadData(request, buffer, sizeof(buffer), &count)) { ok = false; break; }
            body.append(buffer, count);
            if (body.size() > 262144) { ok = false; break; }
        } while (count);
    }
    if (request) WinHttpCloseHandle(request);
    if (host) WinHttpCloseHandle(host);
    if (session) WinHttpCloseHandle(session);
    if (ok) {
        const auto key = body.find("\"tag_name\"");
        const auto colon = key == std::string::npos ? key : body.find(':', key + 10);
        const auto start = colon == std::string::npos ? colon : body.find('"', colon + 1);
        const auto end = start == std::string::npos ? start : body.find('"', start + 1);
        if (end != std::string::npos) {
            const auto tag = body.substr(start + 1, end - start - 1);
            const auto latest = ParseStudioVersion(tag);
            const auto current = ParseStudioVersion(kStudioVersion);
            if (latest && current) {
                g_UpdateAvailable = *latest > *current;
                if (g_UpdateAvailable) g_UpdateTag = tag;
                g_UpdateResult = g_UpdateAvailable
                    ? L"È disponibile WiiRecomp Studio " + AsciiToWide(tag) + L"."
                    : L"Studio è aggiornato. Versione installata " + AsciiToWide(kStudioVersion) + L".";
            }
        }
    }
    PostMessageW(hwnd, WM_APP_UPDATE_DONE, 0, 0);
}

static void DownloadStudioUpdate(HWND hwnd, std::string tag) {
    g_UpdateInstaller.clear();
    g_UpdateResult = L"Impossibile scaricare l'installer. Verifica la connessione e riprova.";
    const auto assetPath = StudioInstallerPath(tag);
    if (!assetPath) { PostMessageW(hwnd, WM_APP_UPDATE_DOWNLOADED, 0, 0); return; }
    HINTERNET session = WinHttpOpen(L"WiiRecomp-Studio", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET host = nullptr, request = nullptr;
    if (session) {
        WinHttpSetTimeouts(session, 10000, 10000, 30000, 30000);
        host = WinHttpConnect(session, L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    }
    const std::wstring path = AsciiToWide(*assetPath);
    if (host) request = WinHttpOpenRequest(host, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    DWORD status = 0, size = sizeof(status), expected = 0;
    bool ok = request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                  WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
              WinHttpReceiveResponse(request, nullptr) &&
              WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                  WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) && status == 200;
    if (ok) {
        size = sizeof(expected);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &expected, &size, WINHTTP_NO_HEADER_INDEX);
    }
    wchar_t temp[MAX_PATH] = {};
    std::wstring dir, installer;
    HANDLE file = INVALID_HANDLE_VALUE;
    if (ok) {
        const DWORD length = GetTempPathW(MAX_PATH, temp);
        if (length && length < MAX_PATH) {
            dir = std::wstring(temp) + L"WiiRecompUpdate-" + std::to_wstring(GetCurrentProcessId()) +
                  L"-" + std::to_wstring(GetTickCount64());
            if (CreateDirectoryW(dir.c_str(), nullptr)) {
                installer = dir + L"\\WiiRecomp_Studio_Setup.exe";
                file = CreateFileW(installer.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            }
        }
        ok = file != INVALID_HANDLE_VALUE;
    }
    uint64_t received = 0;
    int lastPercent = -1;
    while (ok && !g_UpdateCancel.load()) {
        char buffer[32768];
        DWORD count = 0, written = 0;
        if (!WinHttpReadData(request, buffer, sizeof(buffer), &count)) { ok = false; break; }
        if (!count) break;
        if (!WriteFile(file, buffer, count, &written, nullptr) || written != count) { ok = false; break; }
        received += count;
        if (expected) {
            const int percent = (int)std::min<uint64_t>(100, received * 100 / expected);
            if (percent != lastPercent) PostMessageW(hwnd, WM_APP_UPDATE_PROGRESS, percent, 0);
            lastPercent = percent;
        }
    }
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (request) WinHttpCloseHandle(request);
    if (host) WinHttpCloseHandle(host);
    if (session) WinHttpCloseHandle(session);
    ok = ok && !g_UpdateCancel.load() && received > 0 && (!expected || received == expected);
    if (ok) g_UpdateInstaller = installer;
    else {
        if (!installer.empty()) DeleteFileW(installer.c_str());
        if (!dir.empty()) RemoveDirectoryW(dir.c_str());
    }
    PostMessageW(hwnd, WM_APP_UPDATE_DOWNLOADED, ok ? 1 : 0, 0);
}

static int ChooseStudioUpdate(HWND hwnd) {
    const TASKDIALOG_BUTTON buttons[] = {
        {201, L"Aggiorna ora"},
        {202, L"Apri pagina della release"}
    };
    TASKDIALOGCONFIG dialog = {};
    dialog.cbSize = sizeof(dialog);
    dialog.hwndParent = hwnd;
    dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    dialog.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    dialog.pszWindowTitle = L"Aggiornamenti Studio";
    dialog.pszMainInstruction = g_UpdateResult.c_str();
    dialog.pszContent = L"Puoi installare l'aggiornamento ora oppure consultare la release su GitHub.";
    dialog.cButtons = ARRAYSIZE(buttons);
    dialog.pButtons = buttons;
    dialog.nDefaultButton = 201;
    int choice = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&dialog, &choice, nullptr, nullptr))) {
        const int answer = MessageBoxW(hwnd,
            (g_UpdateResult + L"\nSì per aggiornare, No per aprire la pagina della release.").c_str(),
            L"Aggiornamenti Studio", MB_YESNOCANCEL | MB_ICONINFORMATION);
        choice = answer == IDYES ? 201 : answer == IDNO ? 202 : IDCANCEL;
    }
    return choice;
}

void AppendConsoleLog(const std::wstring& line) {
    bool notify;
    {
        std::lock_guard<std::mutex> lock(g_LogMutex);
        notify = g_hWndMain && !g_LogMessagePending;
        if (notify) g_LogMessagePending = true;
        g_LogQueue.push(line);
        if (g_BuildLog.is_open()) {
            std::wstring record = line + L"\r\n";
            int size = WideCharToMultiByte(CP_UTF8, 0, record.data(), (int)record.size(), nullptr, 0, nullptr, nullptr);
            std::string bytes(size, '\0');
            if (size) WideCharToMultiByte(CP_UTF8, 0, record.data(), (int)record.size(), bytes.data(), size, nullptr, nullptr);
            g_BuildLog.write(bytes.data(), bytes.size());
            if (!g_BuildLog) {
                g_BuildLog.close();
                g_LogQueue.push(L"[ATTENZIONE] Scrittura del log su disco fallita.");
            }
        }
    }
    if (notify && g_hWndMain) {
        PostMessageW(g_hWndMain, WM_APP_APPEND_LOG, 0, 0);
    }
}

struct BuildLog {
    explicit BuildLog(const std::filesystem::path& root) {
        SYSTEMTIME now;
        GetLocalTime(&now);
        auto dir = root / L"logs";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        auto name = L"compilazione-" + std::to_wstring(now.wYear) + L"-" +
            std::to_wstring(now.wMonth) + L"-" + std::to_wstring(now.wDay) + L"-" +
            std::to_wstring(now.wHour) + L"-" + std::to_wstring(now.wMinute) + L"-" +
            std::to_wstring(now.wSecond) + L"-" + std::to_wstring(now.wMilliseconds) +
            L"-" + std::to_wstring(GetCurrentProcessId()) + L".log";
        bool opened;
        {
            std::lock_guard<std::mutex> lock(g_LogMutex);
            if (!ec) g_BuildLog.open(dir / name, std::ios::binary | std::ios::out);
            opened = g_BuildLog.is_open();
        }
        AppendConsoleLog(opened ? L"[LOG] " + (dir / name).wstring()
                                : L"[ATTENZIONE] Impossibile aprire il log su disco.");
    }
    ~BuildLog() {
        bool failed = false;
        {
            std::lock_guard<std::mutex> lock(g_LogMutex);
            if (g_BuildLog.is_open()) {
                g_BuildLog.close();
                failed = !g_BuildLog;
            }
        }
        if (failed) AppendConsoleLog(L"[ATTENZIONE] Chiusura del log su disco fallita.");
    }
};


static std::filesystem::path ExeDirectory() {
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0) return std::filesystem::current_path();
    return std::filesystem::path(buf).parent_path();
}

// I dati dell'utente restano disponibili anche dopo l'aggiornamento o la rimozione di Studio.
static std::filesystem::path WorkspacePath() {
    wchar_t local[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    const auto base = length && length < MAX_PATH ? std::filesystem::path(local) / L"WiiRecomp"
                                                  : ExeDirectory() / L"WiiRecomp_Workspace";
    return base / L"versions" /
           (AsciiToWide(kStudioVersion) + L"-" + AsciiToWide(WiiPort::BuildCommit()));
}

// Trova la root del progetto cercando CMakeLists.txt:
// 1) cartella corrente e antenati (repo usato da terminale/IDE)
// 2) cartella dell'exe e antenati (exe lanciato dentro il repo)
// 3) workspace utente con runtime integrato
std::filesystem::path FindProjectRoot(bool& outHasRepo) {
    auto searchUp = [](std::filesystem::path cur) {
        for (int i = 0; i < 5; ++i) {
            if (std::filesystem::exists(cur / "CMakeLists.txt") &&
                std::filesystem::exists(cur / "src/gui/main_gui.cpp")) return cur;
            if (cur.has_parent_path() && cur.parent_path() != cur) cur = cur.parent_path();
            else break;
        }
        return std::filesystem::path();
    };
    std::filesystem::path found = searchUp(std::filesystem::current_path());
    if (found.empty()) found = searchUp(ExeDirectory());
    if (!found.empty()) { outHasRepo = true; return found; }
    outHasRepo = false;
    return WorkspacePath();
}

// --- Runtime incorporato -------------------------------------------------
// CMake genera embedded_runtime.rc con include/*.hpp e
// src/runtime/native_main.cpp come risorse RCDATA numeriche: la risorsa 1 e'
// il manifesto (un percorso relativo per riga), la 1001+i contiene l'i-esimo
// file. Senza il repo, l'exe li estrae nel workspace utente.

static bool ExtractEmbeddedRuntime(const std::filesystem::path& baseDir) {
    const wchar_t* kRcData = MAKEINTRESOURCEW(10); // RT_RCDATA
    HRSRC hm = FindResourceW(g_hInstance, MAKEINTRESOURCEW(1), kRcData);
    if (!hm) return false;
    HGLOBAL hg = LoadResource(g_hInstance, hm);
    if (!hg) return false;
    const char* mdata = static_cast<const char*>(LockResource(hg));
    DWORD msize = SizeofResource(g_hInstance, hm);
    if (!mdata || msize == 0) return false;
    std::string manifest(mdata, msize);

    bool any = false;
    std::istringstream lines(manifest);
    std::string rel;
    int idx = 0;
    while (std::getline(lines, rel)) {
        if (!rel.empty() && rel.back() == '\r') rel.pop_back();
        if (rel.empty()) continue;
        HRSRC res = FindResourceW(g_hInstance, MAKEINTRESOURCEW(1001 + idx), kRcData);
        ++idx;
        if (!res) return false;
        HGLOBAL h = LoadResource(g_hInstance, res);
        if (!h) return false;
        const void* data = LockResource(h);
        DWORD size = SizeofResource(g_hInstance, res);
        if (!data || size == 0) return false;
        std::filesystem::path out = baseDir / std::filesystem::path(rel);
        std::error_code ec;
        std::filesystem::create_directories(out.parent_path(), ec);
        std::ofstream f(out, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(static_cast<const char*>(data), size);
        f.close();
        if (!f) return false;
        any = true;
    }
    return any;
}

static bool WriteWorkspaceCMakeLists(const std::filesystem::path& ws);

static bool PrepareStudioWorkspace(const std::filesystem::path& ws) {
    std::error_code ec;
    const auto ready = ws / ".studio-ready";
    if (std::filesystem::exists(ready, ec) && std::filesystem::exists(ws / "CMakeLists.txt", ec))
        return true;
    if (!ExtractEmbeddedRuntime(ws) || !WriteWorkspaceCMakeLists(ws)) return false;
    std::ofstream marker(ready, std::ios::binary);
    marker << WiiPort::BuildCommit();
    marker.close();
    return static_cast<bool>(marker);
}

static bool WriteWorkspaceCMakeLists(const std::filesystem::path& ws) {
    static const char* kCMake = R"CMAKE(cmake_minimum_required(VERSION 3.20)
project(WiiRecompWorkspace CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(WII_VERBOSE_BUILD_LOG "Show compiler and linker diagnostics" OFF)
if(WII_VERBOSE_BUILD_LOG)
    if(MSVC)
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/showIncludes>)
        add_link_options($<$<LINK_LANGUAGE:CXX>:/VERBOSE>)
    else()
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-v> $<$<COMPILE_LANGUAGE:CXX>:-ftime-report>)
        add_link_options($<$<LINK_LANGUAGE:CXX>:LINKER:--verbose>)
    endif()
endif()
if(NOT MSVC)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Release")
endif()
include_directories(include)
if(MINGW)
    add_link_options(-static -static-libgcc -static-libstdc++)
    set(WII_XINPUT xinput1_4)
    set(WII_XAUDIO2 xaudio2_8)
else()
    set(WII_XINPUT xinput)
    set(WII_XAUDIO2 xaudio2)
endif()
file(GLOB RECOMPILED_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/recompiled_game*.cpp")
add_executable(Game_Native WIN32 src/runtime/native_main.cpp ${RECOMPILED_SOURCES})
if(NOT MSVC)
    target_compile_options(Game_Native PRIVATE -O2)
endif()
target_compile_definitions(Game_Native PRIVATE NOMINMAX)
file(GLOB WII_GAME_SHARED_HEADER CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/recompiled_game_shared.hpp")
target_precompile_headers(Game_Native PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include/wii_runtime.hpp ${CMAKE_CURRENT_SOURCE_DIR}/include/ppc_bitops.hpp ${CMAKE_CURRENT_SOURCE_DIR}/include/mod_engine.hpp ${CMAKE_CURRENT_SOURCE_DIR}/include/rel_runtime.hpp ${WII_GAME_SHARED_HEADER})
if(MSVC)
    target_compile_options(Game_Native PRIVATE /bigobj /MP)
endif()
target_link_libraries(Game_Native PRIVATE d3d12 dxgi d3dcompiler ${WII_XAUDIO2} ${WII_XINPUT} bcrypt winmm)
)CMAKE";
    std::ofstream f(ws / "CMakeLists.txt", std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << kCMake;
    f << "add_compile_definitions(WII_BUILD_COMMIT=" << WiiPort::BuildCommit() << ")\n";
    return static_cast<bool>(f);
}

// Percorso completo di cmake.exe: PATH, poi gli shim di scoop come fallback.
static std::wstring FindCMakeExe() {
    wchar_t buf[MAX_PATH] = {};
    DWORD n = SearchPathW(nullptr, L"cmake.exe", nullptr, MAX_PATH, buf, nullptr);
    if (n > 0 && n < MAX_PATH) return buf;
    wchar_t prof[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH) > 0) {
        std::filesystem::path scoop = std::filesystem::path(prof) / L"scoop" / L"shims" / L"cmake.exe";
        if (std::filesystem::exists(scoop)) return scoop.wstring();
    }
    return L"cmake.exe";
}

// Numero di core logici: guida il parallelismo di CMake (--parallel).
static int LogicalCoreCount() {
    SYSTEM_INFO si = {};
    GetSystemInfo(&si);
    int n = (int)si.dwNumberOfProcessors;
    if (n < 1) n = 1;
    if (n > 64) n = 64;
    return n;
}

// Numero di core fisici: guida lo split dei TU generati. Ogni TU extra duplica
// l'ottimizzazione degli header runtime, quindi il numero di TU ottimale e'
// circa i core fisici, non quelli logici (misurato: 4 TU = 125s, 8 TU = 200s).
static int PhysicalCoreCount() {
    DWORD len = 0;
    if (!GetLogicalProcessorInformation(nullptr, &len) && GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        return LogicalCoreCount();
    }
    std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> buf(len / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
    if (!GetLogicalProcessorInformation(buf.data(), &len)) return LogicalCoreCount();
    int cores = 0;
    for (const auto& e : buf) {
        if (e.Relationship == RelationProcessorCore) ++cores;
    }
    return cores > 0 ? cores : LogicalCoreCount();
}

// Abilita "2. Ricompila" solo quando il progetto e' pronto (repo o workspace
// con runtime integrato) e il file selezionato esiste.
// Esegue un comando da riga di comando e cattura stdout/stderr in streaming
bool RunProcessCapture(const std::wstring& cmdLine, const std::filesystem::path& workingDir);

// Logga a video il comando che sta per essere eseguito, poi lo esegue in streaming.
static bool LogAndRun(const std::wstring& tag, const std::wstring& cmdLine, const std::filesystem::path& workingDir) {
    AppendConsoleLog(tag + L" " + cmdLine);
    return RunProcessCapture(cmdLine, workingDir);
}

// --- UI: risorse, layout e disegno (minimal dark) -------------------------
static HFONT MakeUiFont(int px, int weight, const wchar_t* face) {
    return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, face);
}

static void CreateUiResources() {
    g_hFontHeading = MakeUiFont(Dp(26), 600, L"Segoe UI");
    g_hFontButton  = MakeUiFont(Dp(12), 600, L"Segoe UI");
    g_hFontStatus  = MakeUiFont(Dp(14), FW_NORMAL, L"Segoe UI");
    g_hFontLabel   = MakeUiFont(Dp(13), 600, L"Segoe UI");
    g_hFontFooter  = MakeUiFont(Dp(12), FW_NORMAL, L"Segoe UI");
    g_hFontMono    = MakeUiFont(Dp(13), FW_NORMAL, L"Consolas");
    g_hBgBrush = CreateSolidBrush(kColorBg);
    g_hBorderBrush = CreateSolidBrush(kColorCardLine);
    g_hAccentBrush = CreateSolidBrush(kColorAccent);
    g_hThumbBrush = CreateSolidBrush(RGB(45, 48, 55));
    g_LogRowsVersion = ~0ull;
    g_LogRowsWidth = -1;
}

static void ApplyUiFonts() {
    if (g_hBtnBrowse) SendMessageW(g_hBtnBrowse, WM_SETFONT, (WPARAM)g_hFontButton, TRUE);
    if (g_hBtnCompile) SendMessageW(g_hBtnCompile, WM_SETFONT, (WPARAM)g_hFontButton, TRUE);
    if (g_hBtnRun) SendMessageW(g_hBtnRun, WM_SETFONT, (WPARAM)g_hFontButton, TRUE);
}

static void DestroyUiResources() {
    if (g_hFontHeading) { DeleteObject(g_hFontHeading); g_hFontHeading = nullptr; }
    if (g_hFontButton) { DeleteObject(g_hFontButton); g_hFontButton = nullptr; }
    if (g_hFontStatus) { DeleteObject(g_hFontStatus); g_hFontStatus = nullptr; }
    if (g_hFontLabel) { DeleteObject(g_hFontLabel); g_hFontLabel = nullptr; }
    if (g_hFontFooter) { DeleteObject(g_hFontFooter); g_hFontFooter = nullptr; }
    if (g_hFontMono) { DeleteObject(g_hFontMono); g_hFontMono = nullptr; }
    if (g_hBgBrush) { DeleteObject(g_hBgBrush); g_hBgBrush = nullptr; }
    if (g_hBorderBrush) { DeleteObject(g_hBorderBrush); g_hBorderBrush = nullptr; }
    if (g_hAccentBrush) { DeleteObject(g_hAccentBrush); g_hAccentBrush = nullptr; }
    if (g_hThumbBrush) { DeleteObject(g_hThumbBrush); g_hThumbBrush = nullptr; }
}

static bool HasSelectedFile() {
    if (g_SelectedDolPath.empty()) return false;
    if (WiiPort::DiscImageReader::IsDevicePath(std::filesystem::path(g_SelectedDolPath).string())) return true;
    std::error_code ec;
    return std::filesystem::exists(g_SelectedDolPath, ec);
}

static std::wstring FormatLabel(const std::wstring& path) {
    std::wstring ext = std::filesystem::path(path).extension().wstring();
    for (wchar_t& c : ext) c = (wchar_t)towlower(c);
    if (ext == L".dol") return L"DOL";
    if (ext == L".wbfs") return L"WBFS";
    if (ext == L".iso") return L"ISO";
    if (WiiPort::DiscImageReader::IsDevicePath(std::filesystem::path(path).string())) return L"DISC";
    return L"\u2014";
}

static std::wstring SelectedFileDisplayName() {
    if (!g_SelectedDiscLabel.empty()) return g_SelectedDiscLabel;
    return std::filesystem::path(g_SelectedDolPath).filename().wstring();
}

static void RefreshSelectedDiscLabel() {
    g_SelectedDiscLabel.clear();
    const std::string raw = std::filesystem::path(g_SelectedDolPath).string();
    if (!WiiPort::DiscImageReader::IsDevicePath(raw)) return;
    WiiPort::DiscImageReader::DiscHeaderInfo info;
    if (!WiiPort::DiscImageReader::ReadRawDiscHeader(raw, info)) return;
    if (!info.gameTitle.empty()) g_SelectedDiscLabel = AsciiToWide(info.gameTitle);
    AppendConsoleLog(L"[DISC] Disco Wii/GameCube: " + AsciiToWide(info.gameId) + L" - " + AsciiToWide(info.gameTitle));
}

static bool RunButtonAvailable() {
    if (g_Compiling || !g_RunReady || g_LastBuiltExe.empty()) return false;
    std::error_code ec;
    return std::filesystem::exists(g_LastBuiltExe, ec);
}

static std::wstring DefaultStatusText() {
    return HasSelectedFile() ? L"File pronto: avvia Ricompila in EXE." : L"Scegli un file per iniziare";
}

static bool EqualsNoCase(const std::wstring& a, const wchar_t* b) {
    const size_t n = wcslen(b);
    if (a.size() != n) return false;
    for (size_t i = 0; i < n; ++i) {
        if (towlower(a[i]) != towlower(b[i])) return false;
    }
    return true;
}

// I tag interni di Studio ([INFO], [PROC], [BOOT]...) non vengono mostrati: resta il messaggio.
static LogEntry NormalizeLogLine(const std::wstring& raw) {
    LogEntry entry{raw, ClassifyBuildLogLine(raw)};
    if (!raw.empty() && raw[0] == L'[') {
        const size_t close = raw.find(L']');
        if (close != std::wstring::npos && close <= 24) {
            const std::wstring tag = raw.substr(1, close - 1);
            static const wchar_t* kStudioTags[] = {
                L"info", L"errore", L"attenzione", L"fatale", L"warn", L"warning",
                L"error", L"fatal", L"boot", L"gui", L"log", L"disc", L"proc",
                L"recomp", L"run", L"build", L"cmake-cfg",
                L"step 1/3", L"step 2/3", L"step 3/3"
            };
            bool studioTag = false;
            for (const wchar_t* t : kStudioTags) {
                if (EqualsNoCase(tag, t)) { studioTag = true; break; }
            }
            if (studioTag) {
                size_t start = close + 1;
                while (start < raw.size() && raw[start] == L' ') ++start;
                entry.text = raw.substr(start);
            }
        }
    }
    return entry;
}

static const wchar_t* LevelTag(BuildLogLevel level) {
    if (level == BuildLogLevel::Warning) return L"warn";
    if (level == BuildLogLevel::Error) return L"error";
    return L"info";
}

static COLORREF LevelTagColor(BuildLogLevel level) {
    if (level == BuildLogLevel::Warning) return kColorWarn;
    if (level == BuildLogLevel::Error) return kColorError;
    return kColorTag;
}

static COLORREF LevelMsgColor(BuildLogLevel level) {
    if (level == BuildLogLevel::Warning) return RGB(166, 158, 140);
    if (level == BuildLogLevel::Error) return RGB(208, 134, 134);
    return kColorSecondary;
}

static inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

// Rettangolo arrotondato con antialiasing 1px, composto sopra un fondo tinta unita.
static void FillRoundedAA(HDC dc, const RECT& rc, int radius, COLORREF fill, COLORREF border,
                          int borderW, COLORREF backdrop) {
    const int w = (int)(rc.right - rc.left);
    const int h = (int)(rc.bottom - rc.top);
    if (w <= 0 || h <= 0) return;
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = mem ? CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!mem || !bmp || !bits) {
        if (mem) DeleteDC(mem);
        if (bmp) DeleteObject(bmp);
        HBRUSH fallback = CreateSolidBrush(fill);
        HGDIOBJ oldBr = SelectObject(dc, fallback);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius * 2, radius * 2);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBr);
        DeleteObject(fallback);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    const float hx = (float)w * 0.5f, hy = (float)h * 0.5f;
    const float rad = (float)std::min(radius, std::min(w, h) / 2);
    const float bw = (float)std::max(0, borderW);
    const float backR = (float)GetRValue(backdrop), backG = (float)GetGValue(backdrop), backB = (float)GetBValue(backdrop);
    const float fillR = (float)GetRValue(fill), fillG = (float)GetGValue(fill), fillB = (float)GetBValue(fill);
    const float lineR = (float)GetRValue(border), lineG = (float)GetGValue(border), lineB = (float)GetBValue(border);
    unsigned char* dst = static_cast<unsigned char*>(bits);
    for (int y = 0; y < h; ++y) {
        const float py = (float)y + 0.5f - hy;
        const float qy = std::fabs(py) - (hy - rad);
        unsigned char* row = dst + (size_t)y * w * 4;
        for (int x = 0; x < w; ++x) {
            const float px = (float)x + 0.5f - hx;
            const float qx = std::fabs(px) - (hx - rad);
            const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
            const float d = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - rad;
            const float aOut = Clamp01(0.5f - d);
            const float aIn = bw > 0.0f ? Clamp01(0.5f - (d + bw)) : aOut;
            const float aLine = aOut - aIn;
            const float aBack = 1.0f - aOut;
            unsigned char* p = row + x * 4;
            p[0] = (unsigned char)std::clamp((int)(backB * aBack + lineB * aLine + fillB * aIn + 0.5f), 0, 255);
            p[1] = (unsigned char)std::clamp((int)(backG * aBack + lineG * aLine + fillG * aIn + 0.5f), 0, 255);
            p[2] = (unsigned char)std::clamp((int)(backR * aBack + lineR * aLine + fillR * aIn + 0.5f), 0, 255);
            p[3] = 255;
        }
    }
    BitBlt(dc, rc.left, rc.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

// Icona della scheda: cerchio esterno, alone e anello cyan, campionati 4x4 per pixel.
static void DrawCardIcon(HDC dc, int cx, int cy) {
    int size = Dp(80);
    if (size < 40) size = 40;
    if (size & 1) ++size;
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = size;
    bmi.bmiHeader.biHeight = -size;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = mem ? CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!mem || !bmp || !bits) {
        if (mem) DeleteDC(mem);
        if (bmp) DeleteObject(bmp);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    const float outerIn = Dpf(34.55f), outerOut = Dpf(35.55f);
    const float ringIn = Dpf(8.7f), ringOut = Dpf(10.3f);
    const float glowEnd = Dpf(23.5f);
    const float half = (float)size * 0.5f;
    const float cardR = 18.0f, cardG = 19.0f, cardB = 22.0f;
    const float glowR = 31.0f, glowG = 37.0f, glowB = 42.0f;
    unsigned char* dst = static_cast<unsigned char*>(bits);
    const int ss = 4;
    for (int y = 0; y < size; ++y) {
        unsigned char* row = dst + (size_t)y * size * 4;
        for (int x = 0; x < size; ++x) {
            float sr = 0.0f, sg = 0.0f, sb = 0.0f;
            for (int sy = 0; sy < ss; ++sy) {
                const float dy = (float)y + (sy + 0.5f) / ss - half;
                for (int sx = 0; sx < ss; ++sx) {
                    const float dx = (float)x + (sx + 0.5f) / ss - half;
                    const float d = std::sqrt(dx * dx + dy * dy);
                    float r = cardR, g = cardG, b = cardB;
                    if (d >= ringIn && d <= ringOut) {
                        r = 145.0f; g = 201.0f; b = 219.0f;
                    } else if (d > ringOut && d < glowEnd) {
                        const float t = Clamp01((glowEnd - d) / (glowEnd - ringOut));
                        r = cardR + (glowR - cardR) * t;
                        g = cardG + (glowG - cardG) * t;
                        b = cardB + (glowB - cardB) * t;
                    } else if (d >= outerIn && d <= outerOut) {
                        r = 81.0f; g = 84.0f; b = 91.0f;
                    }
                    sr += r; sg += g; sb += b;
                }
            }
            const float inv = 1.0f / (float)(ss * ss);
            unsigned char* p = row + x * 4;
            p[0] = (unsigned char)std::clamp((int)(sb * inv + 0.5f), 0, 255);
            p[1] = (unsigned char)std::clamp((int)(sg * inv + 0.5f), 0, 255);
            p[2] = (unsigned char)std::clamp((int)(sr * inv + 0.5f), 0, 255);
            p[3] = 255;
        }
    }
    BitBlt(dc, cx - size / 2, cy - size / 2, size, size, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

struct UiLayout {
    RECT card;
    int iconCx;
    int iconCy;
    RECT browse;
    RECT action;
    RECT status;
    RECT compile;
    RECT run;
    int separatorY;
    RECT marquee;
    RECT outputLabel;
    int contentLeft;
    int contentRight;
    RECT logView;
    int logTop;
    int rowPitch;
    int msgX;
    RECT footerLeft;
    RECT footerRight;
};

static UiLayout ComputeLayout(HWND hwnd) {
    RECT rc = {};
    if (hwnd) GetClientRect(hwnd, &rc);
    const int w = std::max(1, (int)(rc.right - rc.left));
    const int h = std::max(1, (int)(rc.bottom - rc.top));
    const int sideMin = Dp(24);
    int cw = Dp(880);
    if (cw > w - 2 * sideMin) cw = std::max(1, w - 2 * sideMin);
    const int cx0 = (w - cw) / 2;
    const int cx1 = cx0 + cw;

    UiLayout L = {};
    L.contentLeft = cx0;
    L.contentRight = cx1;
    L.card = {cx0, Dp(57), cx1, Dp(57) + Dp(376)};
    L.iconCx = (cx0 + cx1) / 2;
    L.iconCy = L.card.top + Dp(102);
    L.browse = {L.iconCx - Dp(61), L.card.top + Dp(266), L.iconCx + Dp(61), L.card.top + Dp(310)};
    L.action = {cx0, L.card.bottom + Dp(20), cx1, L.card.bottom + Dp(64)};
    const int runW = Dp(127), compileW = Dp(160), gap = Dp(12);
    L.run = {cx1 - runW, L.action.top, cx1, L.action.bottom};
    L.compile = {L.run.left - gap - compileW, L.action.top, L.run.left - gap, L.action.bottom};
    L.status = {cx0, L.action.top + Dp(12), L.compile.left - Dp(16), L.action.bottom};
    L.separatorY = L.action.bottom + Dp(56);
    L.marquee = {cx0, L.separatorY - Dp(1), cx1, L.separatorY + Dp(3)};
    L.outputLabel = {cx0, L.separatorY + Dp(21), cx1, L.separatorY + Dp(60)};
    L.rowPitch = Dp(32);
    L.logTop = L.separatorY + Dp(55);
    L.msgX = cx0 + Dp(52);
    const int footerTop = h - Dp(26);
    L.footerLeft = {Dp(24), footerTop, std::max(Dp(24), cx1), footerTop + Dp(24)};
    L.footerRight = {cx0, footerTop, std::max(cx0 + 1, w - Dp(25)), footerTop + Dp(24)};
    const int logBottom = std::max(L.logTop, footerTop - Dp(10));
    L.logView = {cx0, L.logTop, std::max(cx0, cx1 - Dp(12)), logBottom};
    return L;
}

static void LayoutUi(HWND hwnd) {
    if (!hwnd) return;
    const UiLayout L = ComputeLayout(hwnd);
    auto place = [](HWND child, const RECT& r) {
        if (!child) return;
        MoveWindow(child, r.left, r.top, std::max(1, (int)(r.right - r.left)),
                   std::max(1, (int)(r.bottom - r.top)), TRUE);
    };
    place(g_hBtnBrowse, L.browse);
    place(g_hBtnCompile, L.compile);
    place(g_hBtnRun, L.run);
}

static LRESULT CALLBACK ButtonSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                           UINT_PTR uIdSubclass, DWORD_PTR) {
    if (msg == WM_MOUSEMOVE) {
        if (g_HoverButton != (int)uIdSubclass) {
            g_HoverButton = (int)uIdSubclass;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
    } else if (msg == WM_MOUSELEAVE) {
        if (g_HoverButton == (int)uIdSubclass) {
            g_HoverButton = 0;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, ButtonSubclassProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

static void DrawOwnerButton(const DRAWITEMSTRUCT* dis) {
    if (!dis) return;
    HDC dc = dis->hDC;
    const RECT rc = dis->rcItem;
    const int id = (int)dis->CtlID;
    const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    const bool pressed = (dis->itemState & ODS_SELECTED) != 0 && !disabled;
    const bool focused = (dis->itemState & ODS_FOCUS) != 0 && !disabled;
    const bool hot = g_HoverButton == id && !disabled;
    const bool primary = id == IDC_BTN_BROWSE;

    COLORREF fill, border, text, backdrop;
    int borderW = std::max(1, Dp(1));
    if (primary && !disabled) {
        backdrop = kColorCard;
        fill = pressed ? RGB(210, 211, 214) : hot ? RGB(226, 227, 229) : kColorText;
        border = fill;
        borderW = 0;
        text = kColorBg;
    } else {
        backdrop = primary ? kColorCard : kColorBg;
        fill = pressed ? RGB(16, 17, 20) : hot ? RGB(31, 33, 37) : kColorBtnDark;
        border = disabled ? kColorCardLine : (hot || pressed) ? RGB(48, 51, 58) : RGB(42, 45, 51);
        text = disabled ? kColorMuted : kColorText;
    }
    FillRoundedAA(dc, rc, Dp(8), fill, border, borderW, backdrop);

    wchar_t label[128] = {};
    GetWindowTextW(dis->hwndItem, label, 128);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, text);
    HGDIOBJ oldFont = SelectObject(dc, g_hFontButton);
    RECT tr = rc;
    if (pressed) OffsetRect(&tr, 0, Dp(1));
    DrawTextW(dc, label, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldFont);

    if (focused) {
        RECT fr = rc;
        InflateRect(&fr, -Dp(4), -Dp(4));
        DrawFocusRect(dc, &fr);
    }
}

static void WrapLogText(HDC dc, const std::wstring& text, int maxWidth, std::vector<std::wstring>& out) {
    if (text.empty()) {
        out.push_back(L"");
        return;
    }
    const int maxW = std::max(Dp(40), maxWidth);
    const size_t n = text.size();
    size_t pos = 0;
    while (pos < n) {
        while (pos < n && text[pos] == L' ') ++pos;
        if (pos >= n) break;
        int fit = 0;
        SIZE sz = {};
        GetTextExtentExPointW(dc, text.c_str() + pos, (int)(n - pos), maxW, &fit, nullptr, &sz);
        if (fit <= 0) fit = 1;
        if (pos + (size_t)fit < n) {
            const size_t brk = text.rfind(L' ', pos + (size_t)fit - 1);
            if (brk != std::wstring::npos && brk > pos) fit = (int)(brk - pos);
        }
        size_t len = (size_t)fit;
        while (len > 0 && text[pos + len - 1] == L' ') --len;
        out.push_back(text.substr(pos, len));
        pos += (size_t)fit;
    }
    if (out.empty()) out.push_back(L"");
}

static void EnsureLogRows(HDC dc, int msgWidth) {
    if (g_LogRowsVersion == g_LogVersion && g_LogRowsWidth == msgWidth) return;
    g_LogRows.clear();
    HGDIOBJ oldFont = g_hFontMono ? SelectObject(dc, g_hFontMono) : nullptr;
    std::vector<std::wstring> wrapped;
    for (const auto& entry : g_LogLines) {
        wrapped.clear();
        WrapLogText(dc, entry.text, msgWidth, wrapped);
        const bool blank = entry.text.empty();
        for (size_t i = 0; i < wrapped.size(); ++i) {
            g_LogRows.push_back({ std::move(wrapped[i]), i == 0 && !blank, entry.level });
        }
    }
    if (oldFont) SelectObject(dc, oldFont);
    g_LogRowsVersion = g_LogVersion;
    g_LogRowsWidth = msgWidth;
}

static void PaintUi(HWND hwnd, HDC dc) {
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    FillRect(dc, &rc, g_hBgBrush);

    const UiLayout L = ComputeLayout(hwnd);
    const bool hasFile = HasSelectedFile();
    SetBkMode(dc, TRANSPARENT);

    // Scheda principale con icona, titolo e pulsante di scelta file.
    FillRoundedAA(dc, L.card, Dp(16), kColorCard, kColorCardLine, std::max(1, Dp(1)), kColorBg);
    DrawCardIcon(dc, L.iconCx, L.iconCy);

    HGDIOBJ oldFont = SelectObject(dc, g_hFontHeading);
    if (!hasFile) {
        RECT hr = {L.card.left, L.card.top + Dp(168), L.card.right, L.card.top + Dp(220)};
        SetTextColor(dc, kColorText);
        DrawTextW(dc, L"Trascina qui il tuo gioco", -1, &hr,
                  DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, g_hFontMono);
        SetTextColor(dc, kColorSubtle);
        RECT sr = {L.card.left, L.card.top + Dp(216), L.card.right, L.card.top + Dp(250)};
        DrawTextW(dc, L".wbfs  \u00b7  .iso  \u00b7  .dol", -1, &sr,
                  DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    } else {
        const std::wstring name = SelectedFileDisplayName();
        RECT hr = {L.card.left + Dp(32), L.card.top + Dp(168), L.card.right - Dp(32), L.card.top + Dp(220)};
        SetTextColor(dc, kColorText);
        DrawTextW(dc, name.c_str(), -1, &hr,
                  DT_CENTER | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        const std::wstring sub = FormatLabel(g_SelectedDolPath) + L"  \u00b7  " +
                                 std::filesystem::path(g_SelectedDolPath).wstring();
        SelectObject(dc, g_hFontMono);
        SetTextColor(dc, kColorSubtle);
        RECT sr = {L.card.left + Dp(32), L.card.top + Dp(216), L.card.right - Dp(32), L.card.top + Dp(250)};
        DrawTextW(dc, sub.c_str(), -1, &sr,
                  DT_CENTER | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    SelectObject(dc, oldFont);

    // Riga azione: stato del passo a sinistra (i pulsanti sono figli owner-draw).
    if (!g_StatusText.empty()) {
        SelectObject(dc, g_hFontStatus);
        SetTextColor(dc, g_StatusKind == StatusKind::Success ? kColorAccent
                           : g_StatusKind == StatusKind::Error ? kColorError : kColorSecondary);
        RECT sr = L.status;
        DrawTextW(dc, g_StatusText.c_str(), -1, &sr,
                  DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, oldFont);
    }

    // Separatore con sottile barra indeterminata durante la compilazione.
    RECT sep = {L.contentLeft, L.separatorY, L.contentRight, L.separatorY + std::max(1, Dp(1))};
    FillRect(dc, &sep, g_hBorderBrush);
    if (g_Compiling) {
        const int width = (int)(L.contentRight - L.contentLeft);
        const int seg = std::max(Dp(80), width / 6);
        const int span = width + seg;
        if (span > 0) {
            const int pos = ((g_MarqueePos % span) + span) % span;
            const int x0 = std::max((int)L.contentLeft, (int)L.contentLeft + pos - seg);
            const int x1 = std::min((int)L.contentRight, (int)L.contentLeft + pos);
            if (x1 > x0) {
                RECT fill = {x0, L.separatorY, x1, L.separatorY + std::max(2, Dp(2))};
                FillRect(dc, &fill, g_hAccentBrush);
            }
        }
    }

    // Etichetta e output.
    SelectObject(dc, g_hFontLabel);
    SetTextColor(dc, kColorText);
    RECT ol = L.outputLabel;
    DrawTextW(dc, L"Output", -1, &ol, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldFont);

    SelectObject(dc, g_hFontMono);
    const int wrapWidth = (int)(L.contentRight - L.msgX);
    EnsureLogRows(dc, wrapWidth);
    const int viewH = (int)(L.logView.bottom - L.logView.top);
    const int visibleRows = L.rowPitch > 0 ? std::max(0, viewH / L.rowPitch) : 0;
    const int totalRows = (int)g_LogRows.size();
    const int maxScroll = std::max(0, totalRows - visibleRows);
    if (g_LogFollow) g_LogScroll = maxScroll;
    g_LogScroll = std::clamp(g_LogScroll, 0, maxScroll);
    if (visibleRows > 0 && totalRows > 0) {
        const int saved = SaveDC(dc);
        IntersectClipRect(dc, L.logView.left, L.logView.top, L.logView.right + Dp(12), L.logView.bottom);
        for (int r = 0; r < visibleRows; ++r) {
            const int idx = g_LogScroll + r;
            if (idx >= totalRows) break;
            const LogRow& row = g_LogRows[(size_t)idx];
            const int top = L.logTop + r * L.rowPitch;
            if (row.first) {
                SetTextColor(dc, LevelTagColor(row.level));
                RECT tr = {L.logView.left, top, L.msgX, top + L.rowPitch};
                DrawTextW(dc, LevelTag(row.level), -1, &tr,
                          DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
            }
            SetTextColor(dc, LevelMsgColor(row.level));
            RECT mr = {L.msgX, top, L.logView.right + Dp(12), top + L.rowPitch};
            DrawTextW(dc, row.text.c_str(), -1, &mr,
                      DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        }
        RestoreDC(dc, saved);
        if (maxScroll > 0) {
            const int trackW = std::max(2, Dp(3));
            const int x = (int)L.contentRight - trackW;
            const int thumbH = std::max(Dp(24), (int)((long long)viewH * visibleRows / totalRows));
            const int thumbY = (int)L.logView.top +
                               (int)((long long)(viewH - thumbH) * g_LogScroll / maxScroll);
            RECT thumb = {x, thumbY, x + trackW, thumbY + thumbH};
            FillRect(dc, &thumb, g_hThumbBrush);
        }
    }
    SelectObject(dc, oldFont);

    // Piè di pagina.
    SelectObject(dc, g_hFontFooter);
    SetTextColor(dc, kColorMuted);
    RECT fl = L.footerLeft;
    DrawTextW(dc, L"Ricompilazione statica Wii \u2192 Windows (AOT)", -1, &fl,
              DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    RECT fr = L.footerRight;
    DrawTextW(dc, L"CMake 3.20+ \u00b7 Visual Studio 2022 o MinGW-w64", -1, &fr,
              DT_RIGHT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldFont);
}

static void ScrollLog(HWND hwnd, int deltaRows) {
    if (!hwnd || deltaRows == 0) return;
    const UiLayout L = ComputeLayout(hwnd);
    if (g_hFontMono) {
        HDC dc = GetDC(hwnd);
        if (dc) {
            HGDIOBJ old = SelectObject(dc, g_hFontMono);
            EnsureLogRows(dc, (int)(L.contentRight - L.msgX));
            SelectObject(dc, old);
            ReleaseDC(hwnd, dc);
        }
    }
    const int viewH = (int)(L.logView.bottom - L.logView.top);
    const int visibleRows = L.rowPitch > 0 ? std::max(0, viewH / L.rowPitch) : 0;
    const int maxScroll = std::max(0, (int)g_LogRows.size() - visibleRows);
    g_LogScroll = std::clamp(g_LogScroll + deltaRows, 0, maxScroll);
    g_LogFollow = g_LogScroll >= maxScroll;
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void UpdateUiState() {
    const bool fileOk = HasSelectedFile();
    if (g_Compiling || g_UpdateBusy) g_HoverButton = 0;
    if (g_hBtnBrowse) {
        EnableWindow(g_hBtnBrowse, (!g_Compiling && !g_UpdateBusy) ? TRUE : FALSE);
        InvalidateRect(g_hBtnBrowse, nullptr, FALSE);
    }
    if (g_hBtnCompile) {
        EnableWindow(g_hBtnCompile, (!g_Compiling && !g_UpdateBusy && g_HasRepoSources && fileOk) ? TRUE : FALSE);
        InvalidateRect(g_hBtnCompile, nullptr, FALSE);
    }
    if (g_hBtnRun) {
        EnableWindow(g_hBtnRun, (!g_UpdateBusy && RunButtonAvailable()) ? TRUE : FALSE);
        InvalidateRect(g_hBtnRun, nullptr, FALSE);
    }
    LayoutUi(g_hWndMain);
    if (g_hWndMain) InvalidateRect(g_hWndMain, nullptr, FALSE);
}

static void SetSelectedFile(const std::wstring& path) {
    g_SelectedDolPath = path;
    g_AutoSelectedFallback = false;
    g_RunReady = false;
    AppendConsoleLog(L"[INFO] File gioco selezionato: " + path);
    RefreshSelectedDiscLabel();
    g_StatusText = DefaultStatusText();
    g_StatusKind = StatusKind::Info;
    UpdateUiState();
}

static ULONGLONG g_LastDiscScanTick = 0;
static bool TrySelectDetectedDisc(bool force = false) {
    if (g_Compiling || g_UpdateBusy) return false;
    if (!g_SelectedDolPath.empty() && !g_AutoSelectedFallback) return false;
    const ULONGLONG now = GetTickCount64();
    if (!force && g_LastDiscScanTick && now - g_LastDiscScanTick < 1500) return false;
    g_LastDiscScanTick = now;
    const std::string disc = WiiPort::DiscImageReader::FindOpticalDiscDrive();
    if (disc.empty()) return false;
    SetSelectedFile(AsciiToWide(disc));
    return true;
}

static void FlushConsoleQueueNow() {
    std::queue<std::wstring> pending;
    {
        std::lock_guard<std::mutex> lock(g_LogMutex);
        pending.swap(g_LogQueue);
        g_LogMessagePending = false;
    }
    bool changed = false;
    while (!pending.empty()) {
        g_LogLines.push_back(NormalizeLogLine(pending.front()));
        pending.pop();
        changed = true;
    }
    if (changed) ++g_LogVersion;
}

static void ClearConsoleNow() {
    {
        std::lock_guard<std::mutex> lock(g_LogMutex);
        std::queue<std::wstring> empty;
        g_LogQueue.swap(empty);
        g_LogMessagePending = false;
    }
    g_LogLines.clear();
    ++g_LogVersion;
    g_LogScroll = 0;
    g_LogFollow = true;
}

static void CopyConsole() {
    FlushConsoleQueueNow();
    std::wstring text;
    for (const auto& entry : g_LogLines) {
        if (entry.text.empty()) {
            text += L"\r\n";
            continue;
        }
        text += LevelTag(entry.level);
        text += L"   ";
        text += entry.text;
        text += L"\r\n";
    }
    if (text.empty()) return;
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
    bool copied = false;
    if (data) {
        if (void* dest = GlobalLock(data)) {
            std::memcpy(dest, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(data);
            if (OpenClipboard(g_hWndMain)) {
                if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data)) copied = true;
                CloseClipboard();
            }
        }
        if (!copied) GlobalFree(data);
    }
    if (!copied) MessageBoxW(g_hWndMain, L"Impossibile copiare l'output negli appunti.", L"Output", MB_OK | MB_ICONWARNING);
}

// Esegue un comando da riga di comando e cattura stdout/stderr in streaming
bool RunProcessCapture(const std::wstring& cmdLine, const std::filesystem::path& workingDir) {
    SECURITY_ATTRIBUTES saAttr = {};
    saAttr.nLength = sizeof(SECURITY_ATTRIBUTES);
    saAttr.bInheritHandle = TRUE;
    saAttr.lpSecurityDescriptor = nullptr;

    HANDLE hChildStd_OUT_Rd = nullptr;
    HANDLE hChildStd_OUT_Wr = nullptr;

    if (!CreatePipe(&hChildStd_OUT_Rd, &hChildStd_OUT_Wr, &saAttr, 0)) {
        AppendConsoleLog(L"[ERRORE] Impossibile creare la pipe di output.");
        return false;
    }
    SetHandleInformation(hChildStd_OUT_Rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si = {};
    si.cb = sizeof(STARTUPINFOW);
    si.hStdError = hChildStd_OUT_Wr;
    si.hStdOutput = hChildStd_OUT_Wr;
    si.dwFlags |= STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi = {};

    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    std::wstring wDir = workingDir.wstring();

    BOOL success = CreateProcessW(
        nullptr,
        cmdBuf.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        wDir.c_str(),
        &si,
        &pi
    );

    CloseHandle(hChildStd_OUT_Wr);

    if (!success) {
        CloseHandle(hChildStd_OUT_Rd);
        AppendConsoleLog(L"[ERRORE] Impossibile avviare il processo: " + cmdLine);
        return false;
    }
    AppendConsoleLog(L"[PROC] Avviato PID=" + std::to_wstring(pi.dwProcessId) + L": " + cmdLine);

    // Lettura dello stream in tempo reale
    CHAR chBuf[16384];
    DWORD dwRead;
    std::string lineAccumulator;

    while (ReadFile(hChildStd_OUT_Rd, chBuf, sizeof(chBuf) - 1, &dwRead, nullptr) && dwRead > 0) {
        for (DWORD i = 0; i < dwRead; ++i) {
            char c = chBuf[i];
            if (c == '\r') continue;
            if (c == '\n') {
                AppendConsoleLog(DecodeOutputLine(lineAccumulator));
                lineAccumulator.clear();
            } else {
                lineAccumulator.push_back(c);
            }
        }
    }

    if (!lineAccumulator.empty()) {
        AppendConsoleLog(DecodeOutputLine(lineAccumulator));
    }

    WaitForSingleObject(pi.hProcess, INFINITE);

    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    AppendConsoleLog(L"[PROC] Terminato PID=" + std::to_wstring(pi.dwProcessId) + L" exitCode=" + std::to_wstring(exitCode));

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hChildStd_OUT_Rd);

    return (exitCode == 0);
}

static bool IsSupportedWiiInput(const std::filesystem::path& p) {
    std::wstring ext = p.extension().wstring();
    for (wchar_t& ch : ext) ch = (wchar_t)towlower(ch);
    if (ext == L".dol" || ext == L".wbfs" || ext == L".iso") return true;
    const std::string raw = p.string();
    return WiiPort::DiscImageReader::IsDevicePath(raw) && WiiPort::DiscImageReader::IsDiscImage(raw);
}

// Esegue il ricompilatore statico dentro la GUI (nessun wiirecomp.exe esterno da avviare)
// e riversa l'output nella console dell'interfaccia riga per riga.
class GuiLogStreambuf : public std::streambuf {
public:
    GuiLogStreambuf() = default;
protected:
    int_type overflow(int_type ch) override {
        if (ch != traits_type::eof()) {
            char c = traits_type::to_char_type(ch);
            if (c == '\n') {
                FlushLine();
            } else if (c != '\r') {
                line_.push_back(c);
            }
        }
        return ch;
    }
    int sync() override {
        if (!line_.empty()) FlushLine();
        return 0;
    }
private:
    void FlushLine() {
        AppendConsoleLog(DecodeOutputLine(line_));
        line_.clear();
    }
    std::string line_;
};

static bool RunRecompilerInline(const std::filesystem::path& dolPath, const std::filesystem::path& outPath) {
    std::string dolArg = dolPath.string();
    std::string outArg = outPath.string();
    std::string splitArg = "--split=" + std::to_string(PhysicalCoreCount());
    char* argv[] = { const_cast<char*>("wiirecomp"), dolArg.data(), outArg.data(), splitArg.data(), nullptr };

    AppendConsoleLog(L"[RECOMP] Avvio recompiler in-process: input=" + dolPath.wstring() +
                    L" output=" + outPath.wstring() + L" split=" + std::to_wstring(PhysicalCoreCount()));
    GuiLogStreambuf capture;
    std::streambuf* oldOut = std::cout.rdbuf(&capture);
    std::streambuf* oldErr = std::cerr.rdbuf(&capture);
    int rc = RunWiiRecompiler(4, argv);
    std::cout.flush();
    std::cerr.flush();
    std::cout.rdbuf(oldOut);
    std::cerr.rdbuf(oldErr);
    std::cout.flush();
    std::cerr.flush();
    AppendConsoleLog(L"[RECOMP] Recompiler terminato rc=" + std::to_wstring(rc));
    return rc == 0;
}

// Procedura di compilazione asincrona
void CompilationTask(std::wstring dolPathStr) {
    std::filesystem::path dolPath(dolPathStr);
    std::filesystem::path root = g_ProjectRoot;
    BuildLog log(root);

    AppendConsoleLog(L"============================================================");
    AppendConsoleLog(L"  AVVIO PIPELINE DI RICOMPILAZIONE WIIRECOMP");
    AppendConsoleLog(L"============================================================");
    AppendConsoleLog(L"[BOOT] WiiRecomp Studio build commit: " + AsciiToWide(WiiPort::BuildCommit()));
    AppendConsoleLog(L"[INFO] File selezionato: " + dolPath.filename().wstring() + L" (" + dolPath.wstring() + L")");
    AppendConsoleLog(L"[INFO] Directory radice progetto: " + root.wstring());
    AppendConsoleLog(L"[INFO] Core logici=" + std::to_wstring(LogicalCoreCount()) + L" core fisici=" + std::to_wstring(PhysicalCoreCount()));

    // 1. Traduzione statica in-process: il motore del recompiler è linkato in questo exe.
    AppendConsoleLog(L"");
    AppendConsoleLog(L"[STEP 1/3] Traduzione statica AOT del bytecode PowerPC -> C++...");
    std::filesystem::path recompiledCpp = root / "recompiled_game.cpp";

    if (!RunRecompilerInline(dolPath, recompiledCpp)) {
        AppendConsoleLog(L"[FATALE] Ricompilazione PowerPC fallita!");
        PostMessageW(g_hWndMain, WM_APP_BUILD_DONE, FALSE, 0);
        return;
    }
    {
        std::error_code ec;
        auto sz = std::filesystem::file_size(recompiledCpp, ec);
        AppendConsoleLog(L"[STEP 1/3] OK! File recompiled_game.cpp generato con successo" +
                         (ec ? L"." : L" (" + std::to_wstring((unsigned long long)sz) + L" byte)."));
    }

    // 3. Collegamento risorse disco (game_path.txt per .wbfs/.iso oppure copia in boot.dol per .dol)
    AppendConsoleLog(L"");
    std::wstring extLower = dolPath.extension().wstring();
    for (auto& ch : extLower) ch = (wchar_t)towlower(ch);
    try {
        std::filesystem::create_directories(root / "build" / "Release");
        auto WriteGamePathFile = [&](const std::filesystem::path& txtPath) {
            HANDLE hf = CreateFileW(txtPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hf != INVALID_HANDLE_VALUE) {
                std::string u8 = dolPath.string();
                DWORD written = 0;
                WriteFile(hf, u8.data(), (DWORD)u8.size(), &written, nullptr);
                CloseHandle(hf);
            }
        };
        WriteGamePathFile(root / "game_path.txt");
        WriteGamePathFile(root / "build" / "Release" / "game_path.txt");
        AppendConsoleLog(L"[STEP 2/3] Scritto game_path.txt in root e build/Release: " + dolPath.wstring());
        if (extLower == L".dol") {
            AppendConsoleLog(L"[STEP 2/3] Copia delle sezioni statiche in build/Release/boot.dol...");
            std::filesystem::path destDol = root / "build" / "Release" / "boot.dol";
            std::filesystem::copy_file(dolPath, destDol, std::filesystem::copy_options::overwrite_existing);
            std::error_code ec;
            auto sz = std::filesystem::file_size(destDol, ec);
            AppendConsoleLog(L"[STEP 2/3] OK! File DOL aggiornato per il runtime" +
                             (ec ? L"." : L" (" + std::to_wstring((unsigned long long)sz) + L" byte)."));
        } else {
            AppendConsoleLog(L"[STEP 2/3] Immagine disco WBFS/ISO collegata direttamente a Game_Native: " + dolPath.wstring());
        }
    } catch (const std::exception& e) {
        AppendConsoleLog(L"[ATTENZIONE] Preparazione percorso gioco: " + std::wstring(e.what(), e.what() + strlen(e.what())));
    }

    // 4. Configurazione CMake se la build non e' mai stata generata (workspace integrato o repo vergine)
    std::wstring cmakeExe = FindCMakeExe();
    if (!std::filesystem::exists(root / "build" / "CMakeCache.txt")) {
        AppendConsoleLog(L"");
        AppendConsoleLog(L"[STEP 0] Configurazione CMake del progetto (una tantum, richiede CMake + compilatore)...");
        bool configured = false;
        const wchar_t* generators[] = { L"Ninja", L"MinGW Makefiles", nullptr };
        for (int gi = 0; generators[gi] && !configured; ++gi) {
            std::error_code ec;
            std::filesystem::remove(root / "build" / "CMakeCache.txt", ec);
            std::filesystem::remove_all(root / "build" / "CMakeFiles", ec);
            std::wstring cmdCfg = L"\"" + cmakeExe + L"\" -S . -B build --trace-expand -G \"" + generators[gi] + L"\" -DCMAKE_BUILD_TYPE=Release -DWII_VERBOSE_BUILD_LOG=ON";
            AppendConsoleLog(L"[CMAKE-CFG] Tentativo generatore: " + std::wstring(generators[gi]));
            AppendConsoleLog(L"[CMAKE-CFG] " + cmdCfg);
            configured = RunProcessCapture(cmdCfg, root);
            AppendConsoleLog(std::wstring(L"[CMAKE-CFG] Esito generatore ") + generators[gi] + L": " + (configured ? L"OK" : L"FALLITO"));
        }
        if (!configured) {
            std::error_code ec;
            std::filesystem::remove(root / "build" / "CMakeCache.txt", ec);
            std::filesystem::remove_all(root / "build" / "CMakeFiles", ec);
            std::wstring cmdCfg = L"\"" + cmakeExe + L"\" -S . -B build --trace-expand -DCMAKE_BUILD_TYPE=Release -DWII_VERBOSE_BUILD_LOG=ON";
            AppendConsoleLog(L"[CMAKE-CFG] Fallback generatore default");
            AppendConsoleLog(L"[CMAKE-CFG] " + cmdCfg);
            configured = RunProcessCapture(cmdCfg, root);
            AppendConsoleLog(std::wstring(L"[CMAKE-CFG] Esito configurazione: ") + (configured ? L"OK" : L"FALLITO"));
        }
        if (!configured) {
            AppendConsoleLog(L"[FATALE] Configurazione CMake fallita! Installa CMake 3.20+ e un compilatore C++ (Visual Studio 2022 oppure MinGW-w64 GCC), poi riprova.");
            PostMessageW(g_hWndMain, WM_APP_BUILD_DONE, FALSE, 0);
            return;
        }
    } else {
        std::wstring cmdCfg = L"\"" + cmakeExe + L"\" -S . -B build --trace-expand -DWII_VERBOSE_BUILD_LOG=ON";
        if (!LogAndRun(L"[CMAKE-CFG]", cmdCfg, root)) {
            AppendConsoleLog(L"[FATALE] Configurazione CMake fallita!");
            PostMessageW(g_hWndMain, WM_APP_BUILD_DONE, FALSE, 0);
            return;
        }
    }

    // 5. Compilazione C++ con CMake / MSBuild in Release
    AppendConsoleLog(L"");
    AppendConsoleLog(L"[STEP 3/3] Compilazione eseguibile nativo Game_Native.exe con CMake / DirectX 12 (parallela su " + std::to_wstring(LogicalCoreCount()) + L" core)...");
    AppendConsoleLog(L"[INFO] Processi paralleli attivi: " + std::to_wstring(LogicalCoreCount()) + L" core logici;");
    AppendConsoleLog(L"[INFO] Uscita di compilazione in tempo reale in basso (ogni comando per-core e' tracciato).");
    std::wstring cmdBuildGame = L"\"" + cmakeExe + L"\" --build build --config Release --verbose --parallel " + std::to_wstring(LogicalCoreCount()) + L" --target Game_Native";
    std::error_code ec;
    for (const wchar_t* solution : {L"WiiUniversalRecompiler.sln", L"WiiUniversalRecompiler.slnx",
                                    L"WiiRecompWorkspace.sln", L"WiiRecompWorkspace.slnx"}) {
        if (std::filesystem::exists(root / "build" / solution, ec)) {
            cmdBuildGame += L" -- /verbosity:diagnostic";
            break;
        }
    }

    if (!LogAndRun(L"[BUILD]", cmdBuildGame, root)) {
        AppendConsoleLog(L"[FATALE] Compilazione C++ di Game_Native.exe fallita!");
        PostMessageW(g_hWndMain, WM_APP_BUILD_DONE, FALSE, 0);
        return;
    }

    std::filesystem::path builtExe = root / "build" / "Release" / "Game_Native.exe";
    {
        std::error_code ec;
        auto sz = std::filesystem::file_size(builtExe, ec);
        AppendConsoleLog(L"[BUILD] Eseguibile nativo: " + builtExe.wstring() +
                         (ec ? L" (file_size non disponibile)" : L" (" + std::to_wstring((unsigned long long)sz) + L" byte)"));
    }

    AppendConsoleLog(L"");
    AppendConsoleLog(L"============================================================");
    AppendConsoleLog(L"  COMPILAZIONE COMPLETATA CON SUCCESSO! [100%]");
    AppendConsoleLog(L"  Eseguibile pronto: build/Release/Game_Native.exe");
    AppendConsoleLog(L"============================================================");
    AppendConsoleLog(L"[INFO] Fine pipeline. Tutti i comandi di compilazione sono stati tracciati sopra.");

    PostMessageW(g_hWndMain, WM_APP_BUILD_DONE, TRUE, 0);
}

// Procedura finestra principale
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_hWndMain = hwnd;
            g_Dpi = QueryWindowDpi(hwnd);

            // Barra del titolo nativa di Windows, tema scuro.
            BOOL darkMode = TRUE;
            DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));
            COLORREF borderColor = kColorCardLine;
            COLORREF captionColor = kColorBg;
            COLORREF textColor = kColorSecondary;
            DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));
            DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &captionColor, sizeof(captionColor));
            DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &textColor, sizeof(textColor));

            CreateUiResources();
            g_hBtnBrowse = CreateWindowW(L"BUTTON", L"Sfoglia file",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0,
                hwnd, (HMENU)IDC_BTN_BROWSE, g_hInstance, nullptr);
            g_hBtnCompile = CreateWindowW(L"BUTTON", L"Ricompila in EXE",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0,
                hwnd, (HMENU)IDC_BTN_COMPILE, g_hInstance, nullptr);
            g_hBtnRun = CreateWindowW(L"BUTTON", L"Avvia gioco",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0,
                hwnd, (HMENU)IDC_BTN_RUN, g_hInstance, nullptr);
            SetWindowSubclass(g_hBtnBrowse, ButtonSubclassProc, IDC_BTN_BROWSE, 0);
            SetWindowSubclass(g_hBtnCompile, ButtonSubclassProc, IDC_BTN_COMPILE, 0);
            SetWindowSubclass(g_hBtnRun, ButtonSubclassProc, IDC_BTN_RUN, 0);
            ApplyUiFonts();

            // Abilita Drag and Drop
            DragAcceptFiles(hwnd, TRUE);

            // Nessun repo trovato: estrai il runtime incorporato nella cartella di lavoro
            if (!g_HasRepoSources) {
                AppendConsoleLog(L"Cartella sorgenti del progetto non trovata: uso il runtime integrato nell'exe.");
                std::filesystem::path ws = WorkspacePath();
                if (PrepareStudioWorkspace(ws)) {
                    g_ProjectRoot = ws;
                    g_HasRepoSources = true;
                    AppendConsoleLog(L"Runtime estratto in: " + ws.wstring());
                    AppendConsoleLog(L"Per compilare servono CMake 3.20+ e un compilatore C++ (Visual Studio 2022 o MinGW-w64 GCC).");
                } else {
                    AppendConsoleLog(L"[ATTENZIONE] Impossibile estrarre il runtime integrato in '" + ws.wstring() + L"'. La ricompilazione non e' disponibile.");
                    g_StatusText = L"Runtime non disponibile: impossibile creare il workspace.";
                    g_StatusKind = StatusKind::Error;
                }
            }

            // Se passato da riga di comando (es. trascinando un .wbfs/.dol sull'icona dell'exe), selezionalo.
            int argc = 0;
            LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
            if (argv && argc >= 2) {
                std::filesystem::path cliPath(argv[1]);
                const std::string cliRaw = cliPath.string();
                if ((std::filesystem::exists(cliPath) || WiiPort::DiscImageReader::IsDevicePath(cliRaw)) &&
                    IsSupportedWiiInput(cliPath)) {
                    g_SelectedDolPath = WiiPort::DiscImageReader::IsDevicePath(cliRaw)
                        ? AsciiToWide(WiiPort::DiscImageReader::NormalizePath(cliRaw))
                        : cliPath.wstring();
                    RefreshSelectedDiscLabel();
                }
            }
            if (argv) LocalFree(argv);

            if (g_SelectedDolPath.empty()) {
                TrySelectDetectedDisc(true);
            }

            if (HasSelectedFile()) {
                g_StatusText = L"File pronto: avvia Ricompila in EXE.";
                g_StatusKind = StatusKind::Info;
            } else if (g_StatusText.empty()) {
                g_StatusText = DefaultStatusText();
                g_StatusKind = StatusKind::Info;
            }

            // Verifica se Game_Native.exe esiste già (solo repo): l'avvio resta disponibile
            // solo quando c'è anche un file selezionato.
            if (g_HasRepoSources) {
                std::filesystem::path gameExe = g_ProjectRoot / "build" / "Release" / "Game_Native.exe";
                if (std::filesystem::exists(gameExe)) {
                    g_LastBuiltExe = gameExe;
                    g_RunReady = HasSelectedFile();
                }
            }

            UpdateUiState();
            FlushConsoleQueueNow();
            return 0;
        }

        case WM_ACTIVATE:
            if (LOWORD(wParam) != WA_INACTIVE) {
                TrySelectDetectedDisc();
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);

        case WM_DEVICECHANGE:
            if (wParam == DBT_DEVICEARRIVAL) {
                TrySelectDetectedDisc();
            }
            return TRUE;

        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            const UINT dpi = hwnd ? QueryWindowDpi(hwnd) : g_Dpi;
            mmi->ptMinTrackSize.x = MulDiv(900, (int)dpi, 96);
            mmi->ptMinTrackSize.y = MulDiv(800, (int)dpi, 96);
            return 0;
        }

        case WM_DPICHANGED: {
            g_Dpi = HIWORD(wParam);
            DestroyUiResources();
            CreateUiResources();
            ApplyUiFonts();
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                    suggested->right - suggested->left, suggested->bottom - suggested->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            LayoutUi(hwnd);
            InvalidateRect(hwnd, nullptr, TRUE);
            return 0;
        }

        case WM_SIZE: {
            if (wParam == SIZE_MINIMIZED) return 0;
            LayoutUi(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT rc = {};
            GetClientRect(hwnd, &rc);
            const int cw = std::max(1, (int)(rc.right - rc.left));
            const int ch = std::max(1, (int)(rc.bottom - rc.top));
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, cw, ch);
            HGDIOBJ oldBmp = SelectObject(mem, bmp);
            PaintUi(hwnd, mem);
            BitBlt(dc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
            SelectObject(mem, oldBmp);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DRAWITEM: {
            const int id = (int)wParam;
            if (id == IDC_BTN_BROWSE || id == IDC_BTN_COMPILE || id == IDC_BTN_RUN) {
                DrawOwnerButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
                return TRUE;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        case WM_DROPFILES: {
            HDROP hDrop = (HDROP)wParam;
            if (g_Compiling || g_UpdateBusy) {
                DragFinish(hDrop);
                return 0;
            }
            wchar_t filePath[MAX_PATH] = L"";
            if (DragQueryFileW(hDrop, 0, filePath, MAX_PATH)) {
                std::filesystem::path dropPath(filePath);
                if (!IsSupportedWiiInput(dropPath)) {
                    MessageBoxW(hwnd, L"Puoi trascinare solo file Nintendo Wii / GameCube (.wbfs, .iso, .dol)!\nNon trascinare eseguibili Windows (.exe).", L"File non valido", MB_OK | MB_ICONWARNING);
                } else {
                    SetSelectedFile(filePath);
                }
            }
            DragFinish(hDrop);
            return 0;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDC_LOG_COPY) { CopyConsole(); return 0; }
            if (id == IDC_LOG_CLEAR) {
                ClearConsoleNow();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (id == IDC_CHECK_UPDATES) {
                if (!g_Compiling && !g_UpdateBusy && !g_UpdateThread.joinable()) {
                    g_UpdateBusy = true;
                    g_UpdateCancel.store(false);
                    g_StatusText = L"Controllo aggiornamenti...";
                    g_StatusKind = StatusKind::Info;
                    UpdateUiState();
                    g_UpdateThread = std::thread(CheckStudioUpdates, hwnd);
                }
                return 0;
            }
            if (id == IDC_BTN_BROWSE) {
                if (g_Compiling || g_UpdateBusy) return 0;
                wchar_t szFile[MAX_PATH] = L"";
                OPENFILENAMEW ofn = {};
                ofn.lStructSize = sizeof(OPENFILENAMEW);
                ofn.hwndOwner = hwnd;
                ofn.lpstrFilter = L"Giochi Wii (*.wbfs;*.iso;*.dol)\0*.wbfs;*.iso;*.dol\0Immagini WBFS/ISO (*.wbfs;*.iso)\0*.wbfs;*.iso\0Eseguibili DOL (*.dol)\0*.dol\0Tutti i file (*.*)\0*.*\0";
                ofn.lpstrFile = szFile;
                ofn.nMaxFile = MAX_PATH;
                ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_EXPLORER;

                if (GetOpenFileNameW(&ofn)) {
                    std::filesystem::path chosen(szFile);
                    if (!IsSupportedWiiInput(chosen)) {
                        MessageBoxW(hwnd, L"Puoi selezionare solo file Nintendo Wii / GameCube (.wbfs, .iso, .dol)!\nNon selezionare eseguibili Windows (.exe).", L"File non valido", MB_OK | MB_ICONWARNING);
                    } else {
                        SetSelectedFile(szFile);
                    }
                }
            } else if (id == IDC_BTN_COMPILE) {
                if (g_Compiling || g_UpdateBusy) return 0;
                if (!g_HasRepoSources) {
                    MessageBoxW(hwnd, L"Runtime non disponibile: la cartella sorgenti non e' stata trovata e il runtime integrato non puo' essere estratto.", L"Build non disponibile", MB_OK | MB_ICONINFORMATION);
                    return 0;
                }
                if (g_SelectedDolPath.empty() || !HasSelectedFile()) {
                    MessageBoxW(hwnd, L"Seleziona un file .wbfs, .iso o .dol valido prima di avviare la compilazione!", L"Attenzione", MB_OK | MB_ICONWARNING);
                    return 0;
                }
                std::filesystem::path checkPath(g_SelectedDolPath);
                if (!IsSupportedWiiInput(checkPath)) {
                    MessageBoxW(hwnd, L"Il file selezionato non e' supportato!\nSeleziona un file .wbfs, .iso o .dol di un gioco Nintendo Wii / GameCube, non un eseguibile Windows (.exe).", L"File non valido", MB_OK | MB_ICONERROR);
                    return 0;
                }

                // Avvio pipeline: barra indeterminata e scelta file bloccata.
                g_Compiling = true;
                g_AutoSelectedFallback = false;
                g_RunReady = false;
                g_StatusText = L"Compilazione in corso...";
                g_StatusKind = StatusKind::Info;
                g_MarqueePos = 0;
                ClearConsoleNow();
                SetWindowTextW(g_hBtnCompile, L"Compilazione...");
                if (!g_MarqueeTimer) g_MarqueeTimer = SetTimer(hwnd, IDT_MARQUEE, 30, nullptr);
                UpdateUiState();

                if (g_WorkerThread.joinable()) {
                    g_WorkerThread.join();
                }
                g_WorkerThread = std::thread(CompilationTask, g_SelectedDolPath);
            } else if (id == IDC_BTN_RUN) {
                if (g_UpdateBusy) return 0;
                std::filesystem::path gameExe = g_LastBuiltExe;
                if (gameExe.empty() || !std::filesystem::exists(gameExe)) {
                    gameExe = g_ProjectRoot / "build" / "Release" / "Game_Native.exe";
                }
                if (!std::filesystem::exists(gameExe)) {
                    gameExe = g_ProjectRoot / "Game_Native.exe";
                }

                if (std::filesystem::exists(gameExe)) {
                    AppendConsoleLog(L"[RUN] Avvio " + gameExe.wstring() + L" (workingDir=" + gameExe.parent_path().wstring() + L")");
                    HINSTANCE hInst = ShellExecuteW(nullptr, L"open", gameExe.c_str(), nullptr, gameExe.parent_path().c_str(), SW_SHOW);
                    if ((INT_PTR)hInst <= 32) {
                        AppendConsoleLog(L"[RUN] Avvio fallito: ShellExecuteW=" + std::to_wstring((unsigned long long)(INT_PTR)hInst));
                    } else {
                        AppendConsoleLog(L"[RUN] Processo avviato: ShellExecuteW OK");
                    }
                    g_StatusText = L"Gioco avviato.";
                    g_StatusKind = StatusKind::Success;
                    UpdateUiState();
                } else {
                    AppendConsoleLog(L"[RUN] Eseguibile non trovato: " + gameExe.wstring());
                    g_StatusText = L"Eseguibile non trovato: esegui prima Ricompila in EXE.";
                    g_StatusKind = StatusKind::Error;
                    UpdateUiState();
                }
            }
            return 0;
        }

        case WM_TIMER: {
            if (wParam == IDT_MARQUEE && g_Compiling) {
                g_MarqueePos += std::max(1, Dp(8));
                if (g_MarqueePos > 1000000) g_MarqueePos = 0;
                const UiLayout L = ComputeLayout(hwnd);
                RECT pr = L.marquee;
                InflateRect(&pr, 0, Dp(2));
                InvalidateRect(hwnd, &pr, FALSE);
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        case WM_MOUSEWHEEL: {
            const int delta = (short)HIWORD(wParam);
            ScrollLog(hwnd, -delta * 3 / WHEEL_DELTA);
            return 0;
        }

        case WM_CONTEXTMENU: {
            if ((HWND)wParam != hwnd) return DefWindowProcW(hwnd, msg, wParam, lParam);
            FlushConsoleQueueNow();
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            if (lParam == -1) {
                RECT rc = {};
                GetClientRect(hwnd, &rc);
                pt.x = (rc.left + rc.right) / 2;
                pt.y = (rc.top + rc.bottom) / 2;
                ClientToScreen(hwnd, &pt);
            }
            HMENU menu = CreatePopupMenu();
            if (!menu) return 0;
            const bool canCopy = !g_LogLines.empty();
            const bool canUpdate = !g_Compiling && !g_UpdateBusy && !g_UpdateThread.joinable();
            AppendMenuW(menu, MF_STRING | (canCopy ? 0 : MF_GRAYED), IDC_LOG_COPY, L"Copia output\tCtrl+C");
            AppendMenuW(menu, MF_STRING, IDC_LOG_CLEAR, L"Pulisci output");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | (canUpdate ? 0 : MF_GRAYED), IDC_CHECK_UPDATES, L"Controlla aggiornamenti");
            SetForegroundWindow(hwnd);
            const int cmd = (int)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                                  pt.x, pt.y, hwnd, nullptr);
            DestroyMenu(menu);
            if (cmd) SendMessageW(hwnd, WM_COMMAND, (WPARAM)cmd, 0);
            return 0;
        }

        case WM_APP_APPEND_LOG: {
            FlushConsoleQueueNow();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_APP_UPDATE_DONE: {
            if (g_UpdateThread.joinable()) g_UpdateThread.join();
            int choice = IDCANCEL;
            if (g_UpdateAvailable) choice = ChooseStudioUpdate(hwnd);
            else MessageBoxW(hwnd, g_UpdateResult.c_str(), L"Aggiornamenti Studio", MB_ICONINFORMATION | MB_OK);
            if (choice == 201) {
                g_StatusText = L"Download...";
                g_StatusKind = StatusKind::Info;
                InvalidateRect(hwnd, nullptr, FALSE);
                g_UpdateThread = std::thread(DownloadStudioUpdate, hwnd, g_UpdateTag);
                return 0;
            }
            if (choice == 202 && (INT_PTR)ShellExecuteW(hwnd, L"open",
                L"https://github.com/ValerioMassimoDeCecco/wiirecomp/releases/latest",
                nullptr, nullptr, SW_SHOWNORMAL) <= 32)
                MessageBoxW(hwnd, L"Impossibile aprire la pagina della release.", L"Aggiornamenti Studio", MB_ICONERROR | MB_OK);
            g_UpdateBusy = false;
            g_StatusText = DefaultStatusText();
            g_StatusKind = StatusKind::Info;
            UpdateUiState();
            return 0;
        }

        case WM_APP_UPDATE_PROGRESS: {
            g_StatusText = L"Download " + std::to_wstring((unsigned)wParam) + L"%";
            g_StatusKind = StatusKind::Info;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_APP_UPDATE_DOWNLOADED: {
            if (g_UpdateThread.joinable()) g_UpdateThread.join();
            if (wParam && (INT_PTR)ShellExecuteW(hwnd, L"open", g_UpdateInstaller.c_str(),
                L"/SILENT /NORESTART /RESTARTSTUDIO=1", nullptr, SW_SHOWNORMAL) > 32) {
                DestroyWindow(hwnd);
                return 0;
            }
            MessageBoxW(hwnd, wParam ? L"Impossibile avviare l'installer scaricato." : g_UpdateResult.c_str(),
                L"Aggiornamenti Studio", MB_ICONERROR | MB_OK);
            g_UpdateBusy = false;
            g_StatusText = DefaultStatusText();
            g_StatusKind = StatusKind::Info;
            UpdateUiState();
            return 0;
        }

        case WM_APP_BUILD_DONE: {
            BOOL ok = (BOOL)wParam;
            g_Compiling = false;
            if (g_MarqueeTimer) {
                KillTimer(hwnd, IDT_MARQUEE);
                g_MarqueeTimer = 0;
            }
            SetWindowTextW(g_hBtnCompile, L"Ricompila in EXE");
            if (ok) {
                g_LastBuiltExe = g_ProjectRoot / "build" / "Release" / "Game_Native.exe";
                g_RunReady = true;
                g_StatusText = L"Compilazione completata: avvia gioco.";
                g_StatusKind = StatusKind::Success;
            } else {
                g_RunReady = false;
                g_StatusText = L"Compilazione non riuscita: controlla l'output qui sotto.";
                g_StatusKind = StatusKind::Error;
            }
            UpdateUiState();
            return 0;
        }

        case WM_DESTROY: {
            g_UpdateCancel.store(true);
            if (g_UpdateThread.joinable()) g_UpdateThread.join();
            if (g_MarqueeTimer) {
                KillTimer(hwnd, IDT_MARQUEE);
                g_MarqueeTimer = 0;
            }
            g_hWndMain = nullptr;
            if (g_WorkerThread.joinable()) {
                g_WorkerThread.detach();
            }
            DestroyUiResources();
            PostQuitMessage(0);
            return 0;
        }

        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
    {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        bool dpiSet = false;
        if (user32) {
            typedef BOOL (WINAPI *SetProcessDpiAwarenessContextFn)(HANDLE);
            auto fn = reinterpret_cast<SetProcessDpiAwarenessContextFn>(
                GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
            if (fn) dpiSet = fn(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4))) != FALSE;
        }
        if (!dpiSet) SetProcessDPIAware();
    }

    g_hInstance = hInstance;
    g_ProjectRoot = FindProjectRoot(g_HasRepoSources);

    // Rendi visibili gli strumenti del percorso tipico (scoop/MinGW) anche quando
    // l'exe viene lanciato da Explorer con un PATH minimo: servono a CMake e al compilatore.
    {
        wchar_t prof[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH) > 0) {
            std::wstring prefix;
            std::filesystem::path mingwBin = std::filesystem::path(prof) / L"scoop" / L"apps" / L"mingw" / L"current" / L"bin";
            std::filesystem::path shims = std::filesystem::path(prof) / L"scoop" / L"shims";
            if (std::filesystem::exists(mingwBin)) prefix += mingwBin.wstring() + L";";
            if (std::filesystem::exists(shims)) prefix += shims.wstring() + L";";
            if (!prefix.empty()) {
                wchar_t curPath[32768] = {};
                DWORD n = GetEnvironmentVariableW(L"PATH", curPath, 32768);
                std::wstring updated = prefix + (n > 0 ? curPath : L"");
                SetEnvironmentVariableW(L"PATH", updated.c_str());
            }
        }
    }

    INITCOMMONCONTROLSEX icex = {};
    icex.dwSize = sizeof(INITCOMMONCONTROLSEX);
    icex.dwICC = ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icex);

    // DPI dello schermo primario per dimensionare la finestra iniziale.
    HDC screenDc = GetDC(nullptr);
    if (screenDc) {
        int d = GetDeviceCaps(screenDc, LOGPIXELSX);
        if (d > 0) g_Dpi = (UINT)d;
        ReleaseDC(nullptr, screenDc);
    }

    int winW = MulDiv(1264, (int)g_Dpi, 96);
    int winH = MulDiv(944, (int)g_Dpi, 96);
    int winX = CW_USEDEFAULT;
    int winY = CW_USEDEFAULT;
    RECT work = {};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0) &&
        work.right > work.left && work.bottom > work.top) {
        const int workW = (int)(work.right - work.left);
        const int workH = (int)(work.bottom - work.top);
        if (winW > workW) winW = workW;
        if (winH > workH) winH = workH;
        winX = work.left + (workW - winW) / 2;
        winY = work.top + (workH - winH) / 2;
    }

    const wchar_t CLASS_NAME[] = L"WiiRecompStudioGUI";

    HBRUSH classBrush = CreateSolidBrush(kColorBg);
    WNDCLASSW wc = {};
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.lpszClassName = CLASS_NAME;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = classBrush;

    RegisterClassW(&wc);

    const std::wstring windowTitle = L"WiiRecomp Studio";
    HWND hwnd = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        CLASS_NAME,
        windowTitle.c_str(),
        WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
        winX, winY, winW, winH,
        nullptr, nullptr, hInstance, nullptr
    );

    if (!hwnd) {
        if (classBrush) DeleteObject(classBrush);
        return 1;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    ACCEL accel = { FVIRTKEY | FCONTROL, 'C', IDC_LOG_COPY };
    HACCEL hAccel = CreateAcceleratorTableW(&accel, 1);
    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (!hAccel || !TranslateAcceleratorW(hwnd, hAccel, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (hAccel) DestroyAcceleratorTable(hAccel);

    if (classBrush) DeleteObject(classBrush);
    return (int)msg.wParam;
}
