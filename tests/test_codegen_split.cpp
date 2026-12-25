// End-to-end codegen test on a synthetic DOL:
//  - --split 1 mantiene il file unico legacy e ripulisce parti/header stale;
//  - --split 2 genera l'header condiviso con preambolo e prototipi una sola volta,
//    file principale e parti lo includono senza duplicarli;
//  - il passaggio da split 2 a split 1 rimuove header condiviso e file parte.
#include "recompiler_api.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

static int failures = 0;

static void Check(bool cond, const char* what) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

static std::string ReadText(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void WriteText(const fs::path& p, const std::string& s) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << s;
}

static bool Contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

static size_t Count(const std::string& text, const std::string& needle) {
    size_t n = 0;
    for (size_t pos = text.find(needle); pos != std::string::npos;
         pos = text.find(needle, pos + needle.size())) {
        ++n;
    }
    return n;
}

static int Run(const std::string& dolPath, const std::string& outPath, const std::string& split,
               std::string& captured) {
    std::vector<std::string> args = {"wiirecomp", dolPath, outPath};
    if (!split.empty()) {
        args.push_back("--split");
        args.push_back(split);
    }
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    std::ostringstream out;
    std::streambuf* old = std::cout.rdbuf(out.rdbuf());
    int rc = RunWiiRecompiler((int)args.size(), argv.data());
    std::cout.rdbuf(old);
    captured = out.str();
    return rc;
}

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: test_codegen_split <test.dol> <out_dir> <large.dol>\n");
        return 2;
    }
    const std::string dolPath = argv[1];
    const fs::path outRoot = argv[2];
    const std::string largeDolPath = argv[3];

    // --- --split 1: file unico legacy + pulizia file stale ---
    {
        const fs::path dir = outRoot / "single";
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
        WriteText(dir / "recompiled_game_shared.hpp", "// stale header\n");
        WriteText(dir / "recompiled_game_3.cpp", "// stale part\n");

        std::string log;
        const fs::path mainPath = dir / "recompiled_game.cpp";
        int rc = Run(dolPath, mainPath.string(), "1", log);
        Check(rc == 0, "split 1 exit code");
        Check(!fs::exists(dir / "recompiled_game_shared.hpp"), "split 1 removes stale shared header");
        Check(!fs::exists(dir / "recompiled_game_3.cpp"), "split 1 removes stale part");

        const std::string main = ReadText(mainPath);
        Check(Contains(main, "#include <windows.h>"), "split 1 keeps inline preamble");
        Check(Contains(main, "#include \"wii_runtime.hpp\""), "split 1 keeps runtime includes");
        Check(Contains(main, "using namespace WiiPort;"), "split 1 keeps using namespace");
        Check(Contains(main, "namespace WiiPort { PPCContext g_GameContext; }"),
              "split 1 defines g_GameContext");
        Check(!Contains(main, "_shared.hpp"), "split 1 does not include shared header");
        Check(Count(main, "void Func_0x80004000(PPCContext* ctx);") == 1,
              "split 1 has prototype once");
        Check(Contains(main, "[HOOKS] Funzioni libogc agganciate:"), "runtime hook summary present");
        Check(Contains(main, "(hook emessi: "), "runtime hook summary reports emitted count");
        Check(Contains(main, "(saltati:"), "runtime hook summary reports skipped hooks");

        Check(Contains(log, "[LIFTER] Diagnostica: "), "stdout lifter diagnostics");
        Check(Contains(log, "[HOOKS] Hook emessi: "), "stdout hook diagnostics");
        Check(Contains(log, "[HOOKS]   saltato: "), "stdout skipped hook details");
    }

    // --- --split 2: header condiviso, nessuna duplicazione in main/parti ---
    std::string partText;
    std::string headerText;
    {
        const fs::path dir = outRoot / "split";
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);

        std::string log;
        const fs::path mainPath = dir / "recompiled_game.cpp";
        int rc = Run(dolPath, mainPath.string(), "2", log);
        Check(rc == 0, "split 2 exit code");

        const fs::path headerPath = dir / "recompiled_game_shared.hpp";
        const fs::path partPath = dir / "recompiled_game_1.cpp";
        Check(fs::exists(headerPath), "split 2 creates shared header");
        Check(fs::exists(partPath), "split 2 creates part file");
        if (!fs::exists(headerPath) || !fs::exists(partPath)) return 1;

        headerText = ReadText(headerPath);
        partText = ReadText(partPath);
        const std::string main = ReadText(mainPath);

        Check(Contains(headerText, "#pragma once"), "shared header has pragma once");
        Check(Contains(headerText, "#include <windows.h>"), "shared header has preamble");
        Check(Contains(headerText, "using namespace WiiPort;"), "shared header has using namespace");
        Check(Contains(headerText, "extern PPCContext g_GameContext;"),
              "shared header declares g_GameContext extern");
        Check(Count(headerText, "(PPCContext* ctx);") == 2, "shared header lists all prototypes once");

        Check(Contains(main, "#include \"recompiled_game_shared.hpp\""), "main includes shared header");
        Check(!Contains(main, "#include <windows.h>"), "main has no duplicated preamble");
        Check(!Contains(main, "void Func_0x80004000(PPCContext* ctx);"),
              "main has no duplicated prototype");
        Check(Contains(main, "namespace WiiPort { PPCContext g_GameContext; }"),
              "main defines g_GameContext");
        Check(Contains(main, "void Func_0x"), "main still holds chunk 0 body");

        Check(Contains(partText, "#include \"recompiled_game_shared.hpp\""), "part includes shared header");
        Check(!Contains(partText, "#include <windows.h>"), "part has no duplicated preamble");
        Check(!Contains(partText, "using namespace WiiPort;"), "part does not repeat using namespace");
        Check(!Contains(partText, "(PPCContext* ctx);"), "part has no prototypes");
        Check(Contains(partText, "void Func_0x"), "part has generated function body");

        // I prototipi dei due corpi compaiono solo nell'header condiviso.
        const std::string all = main + partText;
        Check(Count(all, "void Func_0x80004000(PPCContext* ctx);") == 0,
              "no prototype duplicates outside shared header");
        Check(Count(all, "void Func_0x80004030(PPCContext* ctx);") == 0,
              "no prototype duplicates for helper outside shared header");
        Check(Contains(headerText, "void Func_0x80004000(PPCContext* ctx);"),
              "shared header declares entry function");
        Check(Contains(headerText, "void Func_0x80004030(PPCContext* ctx);"),
              "shared header declares helper function");
    }

    // --- Ritorno a --split 1 nello stesso output: rimuove header e parti ---
    {
        const fs::path dir = outRoot / "split";
        const fs::path mainPath = dir / "recompiled_game.cpp";
        std::string log;
        int rc = Run(dolPath, mainPath.string(), "1", log);
        Check(rc == 0, "split 2 -> split 1 exit code");
        Check(!fs::exists(dir / "recompiled_game_shared.hpp"), "switch to split 1 removes shared header");
        Check(!fs::exists(dir / "recompiled_game_1.cpp"), "switch to split 1 removes part file");
        const std::string main = ReadText(mainPath);
        Check(Contains(main, "#include <windows.h>"), "switch to split 1 restores inline preamble");
        Check(Count(main, "(PPCContext* ctx);") == 2, "switch to split 1 restores inline prototypes");
    }

    // --- Input piccolo: default (auto) resta file unico ---
    {
        const fs::path dir = outRoot / "auto_small";
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
        const fs::path mainPath = dir / "recompiled_game.cpp";
        std::string log;
        int rc = Run(dolPath, mainPath.string(), "", log);
        Check(rc == 0, "default auto small exit code");
        Check(!fs::exists(dir / "recompiled_game_shared.hpp"), "default auto small stays single file");
        Check(fs::exists(mainPath), "default auto small writes main file");
    }

    // --- DOL grande: auto (default) e --split 1 alzano comunque il numero di TU ---
    for (const auto& [name, split] : std::vector<std::pair<const char*, std::string>>{
             {"auto_large", ""}, {"floor_large", "1"}}) {
        const fs::path dir = outRoot / name;
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
        const fs::path mainPath = dir / "recompiled_game.cpp";
        std::string log;
        int rc = Run(largeDolPath, mainPath.string(), split, log);
        Check(rc == 0, "large DOL split exit code");
        Check(fs::exists(dir / "recompiled_game_shared.hpp"), "large DOL creates shared header");
        Check(fs::exists(dir / "recompiled_game_1.cpp"), "large DOL creates at least one part");
        Check(Contains(log, "[SPLIT] Suddivisione in "), "large DOL logs effective split");
        if (split == "1")
            Check(Contains(log, "[SPLIT] Limite dimensione TU: split 1 ->"),
                  "large DOL raises even explicit split 1");
    }

    if (failures != 0) {
        std::fprintf(stderr, "%d codegen split check(s) failed\n", failures);
        return 1;
    }
    std::printf("ALL CODEGEN SPLIT TESTS PASSED\n");
    return 0;
}
