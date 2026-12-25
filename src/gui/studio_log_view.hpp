#pragma once

#include "build_log.hpp"
#include <richedit.h>
#include <climits>
#include <queue>
#include <utility>
#include <vector>

class StudioLogView {
    struct Line {
        std::wstring text;
        BuildLogLevel level;
    };

    HWND edit_ = nullptr;
    unsigned levels_ = 7;
    std::vector<Line> lines_;

    static COLORREF Color(BuildLogLevel level) {
        switch (level) {
        case BuildLogLevel::Warning: return RGB(255, 215, 91);
        case BuildLogLevel::Error: return RGB(255, 111, 111);
        default: return RGB(245, 245, 245);
        }
    }

    void AppendColored(const std::wstring& text, BuildLogLevel level) {
        if (text.empty()) return;
        CHARRANGE end{LONG_MAX, LONG_MAX};
        SendMessageW(edit_, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&end));
        CHARFORMAT2W format{};
        format.cbSize = sizeof(format);
        format.dwMask = CFM_COLOR;
        format.crTextColor = Color(level);
        SendMessageW(edit_, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&format));
        SendMessageW(edit_, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
    }

    void AddVisible(const Line& line, std::wstring& run, BuildLogLevel& level) {
        if (!Enabled(line.level)) return;
        if (!run.empty() && level != line.level) {
            AppendColored(run, level);
            run.clear();
        }
        level = line.level;
        run += line.text;
        run += L"\r\n";
    }

    void FinishUpdate(bool follow, const CHARRANGE& selection, int firstLine) {
        if (follow) {
            SendMessageW(edit_, EM_SCROLLCARET, 0, 0);
        } else {
            CHARRANGE saved = selection;
            SendMessageW(edit_, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&saved));
            const int current = (int)SendMessageW(edit_, EM_GETFIRSTVISIBLELINE, 0, 0);
            SendMessageW(edit_, EM_LINESCROLL, 0, firstLine - current);
        }
        SendMessageW(edit_, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(edit_, nullptr, TRUE);
    }

    void Rebuild() {
        if (!edit_) return;
        SendMessageW(edit_, WM_SETREDRAW, FALSE, 0);
        SetWindowTextW(edit_, L"");
        std::wstring run;
        BuildLogLevel level = BuildLogLevel::Info;
        for (const auto& line : lines_) AddVisible(line, run, level);
        AppendColored(run, level);
        FinishUpdate(true, {}, 0);
    }

public:
    void Attach(HWND edit) {
        edit_ = edit;
        SendMessageW(edit_, EM_SETBKGNDCOLOR, FALSE, RGB(32, 36, 41));
        SendMessageW(edit_, EM_EXLIMITTEXT, 0, 0x7ffffffe);
        SendMessageW(edit_, EM_SETUNDOLIMIT, 0, 0);
    }

    void SetFont(HFONT font, UINT dpi) {
        if (!edit_ || !font || !dpi) return;
        LOGFONTW lf{};
        if (!GetObjectW(font, sizeof(lf), &lf)) return;
        CHARFORMAT2W format{};
        format.cbSize = sizeof(format);
        format.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR;
        format.yHeight = MulDiv(-lf.lfHeight, 1440, (int)dpi);
        format.crTextColor = Color(BuildLogLevel::Info);
        lstrcpynW(format.szFaceName, lf.lfFaceName, LF_FACESIZE);
        SendMessageW(edit_, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));
    }

    bool Enabled(BuildLogLevel level) const { return (levels_ & (unsigned)level) != 0; }

    void Toggle(BuildLogLevel level) {
        levels_ ^= (unsigned)level;
        Rebuild();
    }

    void Append(std::queue<std::wstring>& pending) {
        if (!edit_ || pending.empty()) return;
        CHARRANGE selection{};
        SendMessageW(edit_, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
        const int first = (int)SendMessageW(edit_, EM_GETFIRSTVISIBLELINE, 0, 0);
        SCROLLINFO scroll{sizeof(scroll), SIF_RANGE | SIF_PAGE | SIF_POS};
        const bool atBottom = !GetScrollInfo(edit_, SB_VERT, &scroll) ||
                              scroll.nPos + (int)scroll.nPage >= scroll.nMax;
        const bool follow = atBottom && selection.cpMin == selection.cpMax;
        SendMessageW(edit_, WM_SETREDRAW, FALSE, 0);
        std::wstring run;
        BuildLogLevel level = BuildLogLevel::Info;
        bool changed = false;
        while (!pending.empty()) {
            auto text = std::move(pending.front());
            pending.pop();
            const auto severity = ClassifyBuildLogLine(text);
            lines_.push_back({std::move(text), severity});
            changed = changed || Enabled(severity);
            AddVisible(lines_.back(), run, level);
        }
        AppendColored(run, level);
        if (changed) FinishUpdate(follow, selection, first);
        else SendMessageW(edit_, WM_SETREDRAW, TRUE, 0);
    }

    void Clear() {
        lines_.clear();
        if (edit_) SetWindowTextW(edit_, L"");
    }

    std::wstring VisibleText() const {
        std::wstring result;
        for (const auto& line : lines_) {
            if (Enabled(line.level)) {
                result += line.text;
                result += L"\r\n";
            }
        }
        return result;
    }
};
