#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <queue>
#include <sstream>
#include <filesystem>
#include <fstream>
#include <iostream>
#include "recompiler_api.hpp"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(linker,"\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

// Custom Window Messages
#define WM_APP_APPEND_LOG   (WM_APP + 1)
#define WM_APP_BUILD_DONE   (WM_APP + 2)

// UI IDs
#define IDC_EDIT_DOL_PATH   101
#define IDC_BTN_BROWSE      102
#define IDC_BTN_RUN         104
#define IDC_EDIT_CONSOLE    105
#define IDC_STATIC_STATUS   106
#define IDC_BTN_COMPILE     107

// Global State
HINSTANCE g_hInstance = nullptr;
HWND g_hWndMain = nullptr;
HWND g_hEditDol = nullptr;
HWND g_hBtnBrowse = nullptr;
HWND g_hBtnCompile = nullptr;
HWND g_hBtnRun = nullptr;
HWND g_hEditConsole = nullptr;
HWND g_hStaticStatus = nullptr;

HFONT g_hFontUI = nullptr;
HFONT g_hFontConsole = nullptr;
HBRUSH g_hConsoleBgBrush = nullptr;

std::mutex g_LogMutex;
std::queue<std::wstring> g_LogQueue;
std::thread g_WorkerThread;
std::wstring g_SelectedDolPath;
std::filesystem::path g_LastBuiltExe;
std::filesystem::path g_ProjectRoot;
bool g_HasRepoSources = false;

void AppendConsoleLog(const std::wstring& line) {
    {
        std::lock_guard<std::mutex> lock(g_LogMutex);
        g_LogQueue.push(line);
    }
    if (g_hWndMain) {
        PostMessageW(g_hWndMain, WM_APP_APPEND_LOG, 0, 0);
    }
}

static std::filesystem::path ExeDirectory() {
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0) return std::filesystem::current_path();
    return std::filesystem::path(buf).parent_path();
}

// Cartella di lavoro accanto all'exe quando i sorgenti del repo non ci sono:
// contiene il runtime nativo estratto dalle risorse incorporate (RCDATA).
static std::filesystem::path WorkspacePath() {
    return ExeDirectory() / L"WiiRecomp_Workspace";
}

// Trova la root del progetto cercando CMakeLists.txt:
// 1) cartella corrente e antenati (repo usato da terminale/IDE)
// 2) cartella dell'exe e antenati (exe lanciato dentro il repo)
// 3) workspace con runtime integrato accanto all'exe (exe scaricato da solo)
std::filesystem::path FindProjectRoot(bool& outHasRepo) {
    auto searchUp = [](std::filesystem::path cur) {
        for (int i = 0; i < 5; ++i) {
            if (std::filesystem::exists(cur / "CMakeLists.txt")) return cur;
            if (cur.has_parent_path() && cur.parent_path() != cur) cur = cur.parent_path();
            else break;
        }
        return std::filesystem::path();
    };
    std::filesystem::path found = searchUp(std::filesystem::current_path());
    if (found.empty()) found = searchUp(ExeDirectory());
    if (!found.empty()) { outHasRepo = true; return found; }
    std::filesystem::path ws = WorkspacePath();
    if (std::filesystem::exists(ws / "CMakeLists.txt")) { outHasRepo = true; return ws; }
    outHasRepo = false;
    return std::filesystem::current_path();
}

// --- Runtime incorporato -------------------------------------------------
// CMake genera embedded_runtime.rc con include/*.hpp e
// src/runtime/native_main.cpp come risorse RCDATA numeriche: la risorsa 1 e'
// il manifesto (un percorso relativo per riga), la 1001+i contiene l'i-esimo
// file. Se i sorgenti del repo non sono presenti, l'exe li estrae in
// WiiRecomp_Workspace e lavora li'.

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
        if (!res) continue;
        HGLOBAL h = LoadResource(g_hInstance, res);
        if (!h) continue;
        const void* data = LockResource(h);
        DWORD size = SizeofResource(g_hInstance, res);
        if (!data || size == 0) continue;
        std::filesystem::path out = baseDir / std::filesystem::path(rel);
        std::error_code ec;
        std::filesystem::create_directories(out.parent_path(), ec);
        std::ofstream f(out, std::ios::binary | std::ios::trunc);
        if (f) {
            f.write(static_cast<const char*>(data), size);
            if (f) any = true;
        }
    }
    return any;
}

static bool WriteWorkspaceCMakeLists(const std::filesystem::path& ws) {
    static const char* kCMake = R"CMAKE(cmake_minimum_required(VERSION 3.20)
project(WiiRecompWorkspace CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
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
target_precompile_headers(Game_Native PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include/wii_runtime.hpp ${CMAKE_CURRENT_SOURCE_DIR}/include/ppc_bitops.hpp ${CMAKE_CURRENT_SOURCE_DIR}/include/mod_engine.hpp ${CMAKE_CURRENT_SOURCE_DIR}/include/rel_runtime.hpp)
if(MSVC)
    target_compile_options(Game_Native PRIVATE /bigobj /MP)
endif()
target_link_libraries(Game_Native PRIVATE d3d12 dxgi d3dcompiler ${WII_XAUDIO2} ${WII_XINPUT} bcrypt winmm)
)CMAKE";
    std::ofstream f(ws / "CMakeLists.txt", std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << kCMake;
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
static void UpdateCompileButtonState() {
    if (!g_hBtnCompile) return;
    bool fileOk = !g_SelectedDolPath.empty() && std::filesystem::exists(g_SelectedDolPath);
    EnableWindow(g_hBtnCompile, (g_HasRepoSources && fileOk) ? TRUE : FALSE);
    if (!g_hStaticStatus) return;
    if (!g_HasRepoSources) {
        SetWindowTextW(g_hStaticStatus, L"Runtime non disponibile: impossibile creare la cartella di lavoro.");
    } else if (fileOk) {
        SetWindowTextW(g_hStaticStatus, L"File pronto: clicca '2. Ricompila in EXE (AOT)'.");
    } else {
        SetWindowTextW(g_hStaticStatus, L"Pronto: scegli il file (1) e ricompila (2).");
    }
}

static void FlushConsoleQueueNow() {
    std::wstring textToAppend;
    {
        std::lock_guard<std::mutex> lock(g_LogMutex);
        while (!g_LogQueue.empty()) {
            textToAppend += g_LogQueue.front() + L"\r\n";
            g_LogQueue.pop();
        }
    }
    if (!textToAppend.empty() && g_hEditConsole) {
        int len = GetWindowTextLengthW(g_hEditConsole);
        SendMessageW(g_hEditConsole, EM_SETSEL, (WPARAM)len, (LPARAM)len);
        SendMessageW(g_hEditConsole, EM_REPLACESEL, FALSE, (LPARAM)textToAppend.c_str());
        SendMessageW(g_hEditConsole, EM_SCROLLCARET, 0, 0);
    }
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

    // Lettura dello stream in tempo reale
    CHAR chBuf[512];
    DWORD dwRead;
    std::string lineAccumulator;

    while (ReadFile(hChildStd_OUT_Rd, chBuf, sizeof(chBuf) - 1, &dwRead, nullptr) && dwRead > 0) {
        chBuf[dwRead] = '\0';
        for (DWORD i = 0; i < dwRead; ++i) {
            char c = chBuf[i];
            if (c == '\r') continue;
            if (c == '\n') {
                int wlen = MultiByteToWideChar(CP_UTF8, 0, lineAccumulator.c_str(), -1, nullptr, 0);
                if (wlen > 0) {
                    std::wstring wline(wlen - 1, L'\0');
                    MultiByteToWideChar(CP_UTF8, 0, lineAccumulator.c_str(), -1, &wline[0], wlen);
                    AppendConsoleLog(wline);
                }
                lineAccumulator.clear();
            } else {
                lineAccumulator.push_back(c);
            }
        }
    }

    if (!lineAccumulator.empty()) {
        int wlen = MultiByteToWideChar(CP_UTF8, 0, lineAccumulator.c_str(), -1, nullptr, 0);
        if (wlen > 0) {
            std::wstring wline(wlen - 1, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, lineAccumulator.c_str(), -1, &wline[0], wlen);
            AppendConsoleLog(wline);
        }
    }

    WaitForSingleObject(pi.hProcess, INFINITE);

    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hChildStd_OUT_Rd);

    return (exitCode == 0);
}

static bool IsSupportedWiiInput(const std::filesystem::path& p) {
    std::wstring ext = p.extension().wstring();
    for (wchar_t& ch : ext) ch = (wchar_t)towlower(ch);
    return ext == L".dol" || ext == L".wbfs" || ext == L".iso";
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
        int wlen = MultiByteToWideChar(CP_UTF8, 0, line_.c_str(), -1, nullptr, 0);
        if (wlen > 1) {
            std::wstring wline(wlen - 1, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, line_.c_str(), -1, wline.data(), wlen);
            AppendConsoleLog(wline);
        } else {
            AppendConsoleLog(L"");
        }
        line_.clear();
    }
    std::string line_;
};

static bool RunRecompilerInline(const std::filesystem::path& dolPath, const std::filesystem::path& outPath) {
    std::string dolArg = dolPath.string();
    std::string outArg = outPath.string();
    std::string splitArg = "--split=" + std::to_string(PhysicalCoreCount());
    char* argv[] = { const_cast<char*>("wiirecomp"), dolArg.data(), outArg.data(), splitArg.data(), nullptr };

    GuiLogStreambuf capture;
    std::streambuf* oldOut = std::cout.rdbuf(&capture);
    std::streambuf* oldErr = std::cerr.rdbuf(&capture);
    int rc = RunWiiRecompiler(4, argv);
    std::cout.rdbuf(oldOut);
    std::cerr.rdbuf(oldErr);
    return rc == 0;
}

// Procedura di compilazione asincrona
void CompilationTask(std::wstring dolPathStr) {
    std::filesystem::path dolPath(dolPathStr);
    std::filesystem::path root = g_ProjectRoot;

    AppendConsoleLog(L"============================================================");
    AppendConsoleLog(L"  AVVIO PIPELINE DI RICOMPILAZIONE WIIRECOMP");
    AppendConsoleLog(L"============================================================");
    AppendConsoleLog(L"[INFO] File selezionato: " + dolPath.filename().wstring());
    AppendConsoleLog(L"[INFO] Directory radice progetto: " + root.wstring());

    // 1. Traduzione statica in-process: il motore del recompiler è linkato in questo exe.
    AppendConsoleLog(L"");
    AppendConsoleLog(L"[STEP 1/3] Traduzione statica AOT del bytecode PowerPC -> C++...");
    std::filesystem::path recompiledCpp = root / "recompiled_game.cpp";

    if (!RunRecompilerInline(dolPath, recompiledCpp)) {
        AppendConsoleLog(L"[FATALE] Ricompilazione PowerPC fallita!");
        PostMessageW(g_hWndMain, WM_APP_BUILD_DONE, FALSE, 0);
        return;
    }
    AppendConsoleLog(L"[STEP 1/3] OK! File recompiled_game.cpp generato con successo.");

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
        if (extLower == L".dol") {
            AppendConsoleLog(L"[STEP 2/3] Copia delle sezioni statiche in build/Release/boot.dol...");
            std::filesystem::path destDol = root / "build" / "Release" / "boot.dol";
            std::filesystem::copy_file(dolPath, destDol, std::filesystem::copy_options::overwrite_existing);
            AppendConsoleLog(L"[STEP 2/3] OK! File DOL aggiornato per il runtime.");
        } else {
            AppendConsoleLog(L"[STEP 2/3] Immagine disco WBFS/ISO collegata direttamente a Game_Native.");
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
            std::wstring cmdCfg = L"\"" + cmakeExe + L"\" -S . -B build -G \"" + generators[gi] + L"\" -DCMAKE_BUILD_TYPE=Release";
            configured = RunProcessCapture(cmdCfg, root);
        }
        if (!configured) {
            std::error_code ec;
            std::filesystem::remove(root / "build" / "CMakeCache.txt", ec);
            std::filesystem::remove_all(root / "build" / "CMakeFiles", ec);
            std::wstring cmdCfg = L"\"" + cmakeExe + L"\" -S . -B build -DCMAKE_BUILD_TYPE=Release";
            configured = RunProcessCapture(cmdCfg, root);
        }
        if (!configured) {
            AppendConsoleLog(L"[FATALE] Configurazione CMake fallita! Installa CMake 3.20+ e un compilatore C++ (Visual Studio 2022 oppure MinGW-w64 GCC), poi riprova.");
            PostMessageW(g_hWndMain, WM_APP_BUILD_DONE, FALSE, 0);
            return;
        }
    }

    // 5. Compilazione C++ con CMake / MSBuild in Release
    AppendConsoleLog(L"");
    AppendConsoleLog(L"[STEP 3/3] Compilazione eseguibile nativo Game_Native.exe con CMake / DirectX 12 (parallela su " + std::to_wstring(LogicalCoreCount()) + L" core)...");
    std::wstring cmdBuildGame = L"\"" + cmakeExe + L"\" --build build --config Release --parallel " + std::to_wstring(LogicalCoreCount()) + L" --target Game_Native";

    if (!RunProcessCapture(cmdBuildGame, root)) {
        AppendConsoleLog(L"[FATALE] Compilazione C++ di Game_Native.exe fallita!");
        PostMessageW(g_hWndMain, WM_APP_BUILD_DONE, FALSE, 0);
        return;
    }

    AppendConsoleLog(L"");
    AppendConsoleLog(L"============================================================");
    AppendConsoleLog(L"  COMPILAZIONE COMPLETATA CON SUCCESSO! [100%]");
    AppendConsoleLog(L"  Eseguibile pronto: build/Release/Game_Native.exe");
    AppendConsoleLog(L"============================================================");

    PostMessageW(g_hWndMain, WM_APP_BUILD_DONE, TRUE, 0);
}

// Procedura finestra principale
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_hWndMain = hwnd;

            // Attivazione Dark Mode sulla barra del titolo Windows
            BOOL darkMode = TRUE;
            DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));

            // Font moderni
            g_hFontUI = CreateFontW(18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            g_hFontConsole = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");

            g_hConsoleBgBrush = CreateSolidBrush(RGB(18, 20, 24));

            // Label File DOL / WBFS / ISO
            HWND hLbl = CreateWindowW(L"STATIC", L"1. Seleziona o trascina un file Wii (.wbfs, .iso, .dol):",
                WS_CHILD | WS_VISIBLE, 20, 18, 420, 22, hwnd, nullptr, g_hInstance, nullptr);
            SendMessageW(hLbl, WM_SETFONT, (WPARAM)g_hFontUI, TRUE);

            // Edit Path DOL
            g_hEditDol = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 20, 42, 650, 30, hwnd, (HMENU)IDC_EDIT_DOL_PATH, g_hInstance, nullptr);
            SendMessageW(g_hEditDol, WM_SETFONT, (WPARAM)g_hFontUI, TRUE);

            // Tasto Sfoglia
            g_hBtnBrowse = CreateWindowW(L"BUTTON", L"1. Sfoglia...",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 680, 41, 130, 32, hwnd, (HMENU)IDC_BTN_BROWSE, g_hInstance, nullptr);
            SendMessageW(g_hBtnBrowse, WM_SETFONT, (WPARAM)g_hFontUI, TRUE);

            // Tasto Ricompilazione Statica AOT + build CMake
            g_hBtnCompile = CreateWindowW(L"BUTTON", L"2. Ricompila in EXE (AOT)",
                WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 20, 85, 240, 38, hwnd, (HMENU)IDC_BTN_COMPILE, g_hInstance, nullptr);
            SendMessageW(g_hBtnCompile, WM_SETFONT, (WPARAM)g_hFontUI, TRUE);
            EnableWindow(g_hBtnCompile, g_HasRepoSources ? TRUE : FALSE);

            // Tasto Esegui Gioco
            g_hBtnRun = CreateWindowW(L"BUTTON", L"3. Avvia Gioco (.exe)",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 270, 85, 170, 38, hwnd, (HMENU)IDC_BTN_RUN, g_hInstance, nullptr);
            SendMessageW(g_hBtnRun, WM_SETFONT, (WPARAM)g_hFontUI, TRUE);
            EnableWindow(g_hBtnRun, FALSE);

            // Label Stato
            g_hStaticStatus = CreateWindowW(L"STATIC",
                g_HasRepoSources ? L"Pronto: scegli il file (1) e ricompila (2)." : L"Avvia Studio dalla cartella del progetto (CMake/MSVC richiesti).",
                WS_CHILD | WS_VISIBLE, 450, 92, 380, 28, hwnd, (HMENU)IDC_STATIC_STATUS, g_hInstance, nullptr);
            SendMessageW(g_hStaticStatus, WM_SETFONT, (WPARAM)g_hFontUI, TRUE);

            // Label Console
            HWND hLblConsole = CreateWindowW(L"STATIC", L"Console Output Operazioni in Tempo Reale:",
                WS_CHILD | WS_VISIBLE, 20, 135, 400, 22, hwnd, nullptr, g_hInstance, nullptr);
            SendMessageW(hLblConsole, WM_SETFONT, (WPARAM)g_hFontUI, TRUE);

            // Edit Multiline Console Box
            g_hEditConsole = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                20, 160, 790, 410, hwnd, (HMENU)IDC_EDIT_CONSOLE, g_hInstance, nullptr);
            SendMessageW(g_hEditConsole, WM_SETFONT, (WPARAM)g_hFontConsole, TRUE);

            // Abilita Drag and Drop
            DragAcceptFiles(hwnd, TRUE);

            // Nessun repo trovato: estrai il runtime incorporato nella cartella di lavoro
            if (!g_HasRepoSources) {
                AppendConsoleLog(L"[INFO] Cartella sorgenti del progetto non trovata: uso il runtime integrato nell'exe.");
                std::filesystem::path ws = WorkspacePath();
                if (ExtractEmbeddedRuntime(ws) && WriteWorkspaceCMakeLists(ws)) {
                    g_ProjectRoot = ws;
                    g_HasRepoSources = true;
                    AppendConsoleLog(L"[INFO] Runtime estratto in: " + ws.wstring());
                    AppendConsoleLog(L"[INFO] Per compilare servono CMake 3.20+ e un compilatore C++ (Visual Studio 2022 o MinGW-w64 GCC).");
                } else {
                    AppendConsoleLog(L"[ATTENZIONE] Impossibile estrarre il runtime integrato in '" + ws.wstring() + L"'. La ricompilazione non e' disponibile.");
                }
            }

            // Se passato da riga di comando (es. trascinando un .wbfs/.dol sull'icona dell'exe), precompila il campo
            int argc = 0;
            LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
            if (argv && argc >= 2) {
                std::filesystem::path cliPath(argv[1]);
                if (std::filesystem::exists(cliPath) && IsSupportedWiiInput(cliPath)) {
                    g_SelectedDolPath = cliPath.wstring();
                    SetWindowTextW(g_hEditDol, g_SelectedDolPath.c_str());
                    SetWindowTextW(g_hStaticStatus, L"File pronto: clicca '2. Ricompila in EXE (AOT)'.");
                }
            }
            if (argv) LocalFree(argv);

            if (g_SelectedDolPath.empty() && g_HasRepoSources) {
                std::filesystem::path defaultDol = g_ProjectRoot / "channel-test" / "betterpii" / "apps" / "betterpii" / "boot.dol";
                if (!std::filesystem::exists(defaultDol)) {
                    defaultDol = g_ProjectRoot / "build" / "Release" / "boot.dol";
                }
                if (!std::filesystem::exists(defaultDol)) {
                    defaultDol = g_ProjectRoot / "boot.dol";
                }
                if (std::filesystem::exists(defaultDol)) {
                    g_SelectedDolPath = defaultDol.wstring();
                    SetWindowTextW(g_hEditDol, g_SelectedDolPath.c_str());
                }
            }

            // Verifica se Game_Native.exe esiste già (solo repo)
            if (g_HasRepoSources) {
                std::filesystem::path gameExe = g_ProjectRoot / "build" / "Release" / "Game_Native.exe";
                if (std::filesystem::exists(gameExe)) {
                    g_LastBuiltExe = gameExe;
                    EnableWindow(g_hBtnRun, TRUE);
                }
            }

            UpdateCompileButtonState();

            return 0;
        }

        case WM_SIZE: {
            int width = LOWORD(lParam);
            int height = HIWORD(lParam);
            if (width > 300 && height > 250) {
                SetWindowPos(g_hEditDol, nullptr, 20, 42, width - 180, 30, SWP_NOZORDER);
                SetWindowPos(g_hBtnBrowse, nullptr, width - 150, 41, 130, 32, SWP_NOZORDER);
                SetWindowPos(g_hStaticStatus, nullptr, 450, 92, (width > 640) ? (width - 470) : 120, 28, SWP_NOZORDER);
                SetWindowPos(g_hEditConsole, nullptr, 20, 160, width - 40, height - 180, SWP_NOZORDER);
            }
            return 0;
        }

        case WM_DROPFILES: {
            HDROP hDrop = (HDROP)wParam;
            wchar_t filePath[MAX_PATH];
            if (DragQueryFileW(hDrop, 0, filePath, MAX_PATH)) {
                std::filesystem::path dropPath(filePath);
                if (!IsSupportedWiiInput(dropPath)) {
                    MessageBoxW(hwnd, L"Puoi trascinare solo file Nintendo Wii / GameCube (.wbfs, .iso, .dol)!\nNon trascinare eseguibili Windows (.exe).", L"File non valido", MB_OK | MB_ICONWARNING);
                } else {
                    g_SelectedDolPath = filePath;
                    SetWindowTextW(g_hEditDol, filePath);
                    UpdateCompileButtonState();
                }
            }
            DragFinish(hDrop);
            return 0;
        }

        case WM_CTLCOLORSTATIC: {
            HDC hdcStatic = (HDC)wParam;
            HWND hStatic = (HWND)lParam;
            if (hStatic == g_hEditConsole) {
                SetTextColor(hdcStatic, RGB(0, 240, 160)); // Cyan-Green terminal text
                SetBkColor(hdcStatic, RGB(18, 20, 24));    // Dark terminal background
                return (LRESULT)g_hConsoleBgBrush;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDC_EDIT_DOL_PATH && HIWORD(wParam) == EN_CHANGE) {
                wchar_t curPath[MAX_PATH] = L"";
                GetWindowTextW(g_hEditDol, curPath, MAX_PATH);
                g_SelectedDolPath = curPath;
                UpdateCompileButtonState();
                return 0;
            }
            if (id == IDC_BTN_BROWSE) {
                wchar_t szFile[MAX_PATH] = L"";
                OPENFILENAMEW ofn = {};
                ofn.lStructSize = sizeof(OPENFILENAMEW);
                ofn.hwndOwner = hwnd;
                ofn.lpstrFilter = L"Giochi Wii (*.wbfs;*.iso;*.dol)\0*.wbfs;*.iso;*.dol\0Immagini WBFS/ISO (*.wbfs;*.iso)\0*.wbfs;*.iso\0Eseguibili DOL (*.dol)\0*.dol\0Tutti i file (*.*)\0*.*\0";
                ofn.lpstrFile = szFile;
                ofn.nMaxFile = MAX_PATH;
                ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_EXPLORER;

                if (GetOpenFileNameW(&ofn)) {
                    g_SelectedDolPath = szFile;
                    SetWindowTextW(g_hEditDol, szFile);
                    UpdateCompileButtonState();
                }
            } else if (id == IDC_BTN_COMPILE) {
                if (!g_HasRepoSources) {
                    MessageBoxW(hwnd, L"Runtime non disponibile: la cartella sorgenti non e' stata trovata e il runtime integrato non puo' essere estratto.", L"Build non disponibile", MB_OK | MB_ICONINFORMATION);
                    return 0;
                }
                wchar_t curPath[MAX_PATH] = L"";
                GetWindowTextW(g_hEditDol, curPath, MAX_PATH);
                g_SelectedDolPath = curPath;

                if (g_SelectedDolPath.empty() || !std::filesystem::exists(g_SelectedDolPath)) {
                    MessageBoxW(hwnd, L"Seleziona un file .wbfs, .iso o .dol valido prima di avviare la compilazione!", L"Attenzione", MB_OK | MB_ICONWARNING);
                    return 0;
                }

                std::filesystem::path checkPath(g_SelectedDolPath);
                if (!IsSupportedWiiInput(checkPath)) {
                    MessageBoxW(hwnd, L"Il file selezionato non e' supportato!\nSeleziona un file .wbfs, .iso o .dol di un gioco Nintendo Wii / GameCube, non un eseguibile Windows (.exe).", L"File non valido", MB_OK | MB_ICONERROR);
                    return 0;
                }

                // Disabilita controlli durante la compilazione
                EnableWindow(g_hBtnCompile, FALSE);
                EnableWindow(g_hBtnBrowse, FALSE);
                EnableWindow(g_hBtnRun, FALSE);
                SetWindowTextW(g_hStaticStatus, L"Stato: Ricompilazione e compilazione in corso...");
                SetWindowTextW(g_hEditConsole, L""); // Pulisci console

                if (g_WorkerThread.joinable()) {
                    g_WorkerThread.join();
                }

                g_WorkerThread = std::thread(CompilationTask, g_SelectedDolPath);
            } else if (id == IDC_BTN_RUN) {
                std::filesystem::path gameExe = g_LastBuiltExe;
                if (gameExe.empty() || !std::filesystem::exists(gameExe)) {
                    gameExe = g_ProjectRoot / "build" / "Release" / "Game_Native.exe";
                }
                if (!std::filesystem::exists(gameExe)) {
                    gameExe = g_ProjectRoot / "Game_Native.exe";
                }

                if (std::filesystem::exists(gameExe)) {
                    ShellExecuteW(nullptr, L"open", gameExe.c_str(), nullptr, gameExe.parent_path().c_str(), SW_SHOW);
                    SetWindowTextW(g_hStaticStatus, L"Gioco avviato con successo!");
                } else {
                    MessageBoxW(hwnd, L"Eseguibile non trovato! Premi prima '2. Ricompila in EXE (AOT)'.", L"Errore", MB_OK | MB_ICONERROR);
                }
            }
            return 0;
        }

        case WM_APP_APPEND_LOG: {
            FlushConsoleQueueNow();
            return 0;
        }

        case WM_APP_BUILD_DONE: {
            BOOL ok = (BOOL)wParam;
            UpdateCompileButtonState();
            EnableWindow(g_hBtnBrowse, TRUE);
            if (ok) {
                g_LastBuiltExe = g_ProjectRoot / "build" / "Release" / "Game_Native.exe";
                EnableWindow(g_hBtnRun, TRUE);
                SetWindowTextW(g_hStaticStatus, L"Build AOT completata! Pronto.");
            } else {
                SetWindowTextW(g_hStaticStatus, L"Errore build AOT. Controlla la console.");
            }
            return 0;
        }

        case WM_DESTROY: {
            if (g_WorkerThread.joinable()) {
                g_WorkerThread.detach();
            }
            if (g_hFontUI) DeleteObject(g_hFontUI);
            if (g_hFontConsole) DeleteObject(g_hFontConsole);
            if (g_hConsoleBgBrush) DeleteObject(g_hConsoleBgBrush);
            PostQuitMessage(0);
            return 0;
        }

        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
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

    const wchar_t CLASS_NAME[] = L"WiiRecompStudioGUI";

    WNDCLASSW wc = {};
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.lpszClassName = CLASS_NAME;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);

    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        CLASS_NAME,
        L"WiiRecomp Studio - Recompilazione Statica Wii -> Windows (AOT)",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 860, 640,
        nullptr, nullptr, hInstance, nullptr
    );

    if (!hwnd) return 1;

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return (int)msg.wParam;
}
