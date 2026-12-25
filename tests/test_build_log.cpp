#ifdef _WIN32
#include "../src/gui/studio_log_view.hpp"

static bool Contains(HWND edit, const wchar_t* text) {
    FINDTEXTW find{{0, -1}, const_cast<wchar_t*>(text)};
    return SendMessageW(edit, EM_FINDTEXTW, FR_DOWN, reinterpret_cast<LPARAM>(&find)) >= 0;
}

static COLORREF TextColor(HWND edit, LONG start) {
    CHARRANGE range{start, start + 1};
    SendMessageW(edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
    CHARFORMAT2W format{};
    format.cbSize = sizeof(format);
    SendMessageW(edit, EM_GETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&format));
    return format.crTextColor;
}

int main() {
    if (!DecodeOutputLine("").empty()) return 1;
    if (DecodeOutputLine("caff\xC3\xA8") != L"caff\u00e8") return 2;
    const char invalid[] = "\xFF";
    wchar_t expected = 0;
    if (!MultiByteToWideChar(CP_OEMCP, 0, invalid, 1, &expected, 1)) return 3;
    if (DecodeOutputLine(invalid) != std::wstring(1, expected)) return 4;
    using Level = BuildLogLevel;
    struct Case { const wchar_t* line; Level level; };
    const Case cases[] = {
        {L"[INFO] compilazione avviata", Level::Info},
        {L"[ATTENZIONE] file mancante", Level::Warning},
        {L"[FATALE] compilazione fallita", Level::Error},
        {L"src.cpp(12): warning C4996: deprecated", Level::Warning},
        {L"main.cpp:12: error: invalid type", Level::Error},
        {L"LINK : fatal error LNK1104: file not found", Level::Error},
        {L"CMake Warning (dev) at CMakeLists.txt", Level::Warning},
        {L"CMake Error at CMakeLists.txt", Level::Error},
        {L"[PROC] Terminato exitCode=2", Level::Error},
        {L"cl.exe /WX /we4996", Level::Info},
        {L"0 errors, 0 warnings", Level::Info}
    };
    for (const auto& test : cases) if (ClassifyBuildLogLine(test.line) != test.level) return 5;

    HMODULE rich = LoadLibraryW(L"Msftedit.dll");
    if (!rich) return 6;
    HWND edit = CreateWindowExW(0, L"RICHEDIT50W", L"", WS_POPUP | WS_VSCROLL |
        ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY, 0, 0, 400, 200,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!edit) { FreeLibrary(rich); return 7; }
    StudioLogView view;
    view.Attach(edit);
    std::queue<std::wstring> lines;
    lines.push(L"info");
    lines.push(L"[WARNING] warning");
    lines.push(L"[ERROR] error");
    view.Append(lines);
    if (!lines.empty() || !Contains(edit, L"info") || !Contains(edit, L"warning") || !Contains(edit, L"error")) return 8;
    if (TextColor(edit, 0) != RGB(245, 245, 245) ||
        TextColor(edit, 5) != RGB(255, 215, 91) ||
        TextColor(edit, 23) != RGB(255, 111, 111)) return 9;
    view.Toggle(Level::Warning);
    if (Contains(edit, L"warning") || view.VisibleText() != L"info\r\n[ERROR] error\r\n") return 10;
    lines.push(L"[WARNING] hidden");
    view.Append(lines);
    if (Contains(edit, L"hidden")) return 11;
    view.Toggle(Level::Warning);
    if (!Contains(edit, L"hidden")) return 12;
    view.Clear();
    if (!view.VisibleText().empty() || Contains(edit, L"hidden")) return 13;
    DestroyWindow(edit);
    FreeLibrary(rich);
    return 0;
}
#else
#include "../src/gui/build_log.hpp"

int main() {
    if (!DecodeOutputLine("").empty()) return 1;
    if (DecodeOutputLine("caff\xC3\xA8") != L"caff\u00e8") return 2;
    if (DecodeOutputLine("\xFF") != std::wstring(1, L'\uFFFD')) return 4;
    using Level = BuildLogLevel;
    struct Case { const wchar_t* line; Level level; };
    const Case cases[] = {
        {L"[INFO] compilazione avviata", Level::Info},
        {L"[ATTENZIONE] file mancante", Level::Warning},
        {L"[FATALE] compilazione fallita", Level::Error},
        {L"src.cpp(12): warning C4996: deprecated", Level::Warning},
        {L"main.cpp:12: error: invalid type", Level::Error},
        {L"LINK : fatal error LNK1104: file not found", Level::Error},
        {L"CMake Warning (dev) at CMakeLists.txt", Level::Warning},
        {L"CMake Error at CMakeLists.txt", Level::Error},
        {L"[PROC] Terminato exitCode=2", Level::Error},
        {L"cl.exe /WX /we4996", Level::Info},
        {L"0 errors, 0 warnings", Level::Info}
    };
    for (const auto& test : cases) if (ClassifyBuildLogLine(test.line) != test.level) return 5;
    return 0;
}
#endif
