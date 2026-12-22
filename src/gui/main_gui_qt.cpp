// WiiRecomp Studio — interfaccia grafica nativa Linux (Qt6 Widgets).
#include <QApplication>
#include <QMainWindow>
#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QProgressBar>
#include <QTextEdit>
#include <QFileDialog>
#include <QMessageBox>
#include <QTimer>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QDirIterator>
#include <QStandardPaths>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDesktopServices>
#include <QTextCursor>
#include <QTextCharFormat>
#include <QCloseEvent>
#include <QClipboard>
#include <QScrollBar>
#include <QFont>
#include <QDateTime>
#include <QFileInfo>
#include <QSet>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <queue>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "wii_types.hpp"
#include "wbfs_reader.hpp"
#include "recompiler_api.hpp"
#include "build_log.hpp"
#include "studio_version.hpp"

// --- Log globale thread-safe (worker -> UI tramite timer) ------------------
namespace {

struct LogLine {
    QString text;
    BuildLogLevel level;
};

std::mutex g_LogMutex;
std::queue<QString> g_LogQueue;
std::ofstream g_BuildLog;
std::atomic<bool> g_BuildDone{false};
std::atomic<bool> g_BuildOk{false};

void AppendConsoleLog(const QString& line) {
    std::lock_guard<std::mutex> lock(g_LogMutex);
    g_LogQueue.push(line);
    if (g_BuildLog.is_open()) {
        const QByteArray bytes = line.toUtf8();
        g_BuildLog.write(bytes.constData(), bytes.size());
        g_BuildLog.put('\n');
        if (!g_BuildLog) {
            g_BuildLog.close();
            g_LogQueue.push(QStringLiteral("[ATTENZIONE] Scrittura del log su disco fallita."));
        }
    }
}

void AppendConsoleLog(const std::string& line) {
    AppendConsoleLog(QString::fromUtf8(line.data(), (int)line.size()));
}

struct BuildLog {
    explicit BuildLog(const std::filesystem::path& root) {
        const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd-HH-mm-ss-zzz"));
        const QString name = QStringLiteral("compilazione-%1-%2.log").arg(stamp).arg((qint64)::getpid());
        const auto dir = root / "logs";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        bool opened;
        {
            std::lock_guard<std::mutex> lock(g_LogMutex);
            if (!ec) g_BuildLog.open(dir / name.toStdString(), std::ios::binary | std::ios::out);
            opened = g_BuildLog.is_open();
        }
        AppendConsoleLog(opened ? QStringLiteral("[LOG] ") + QDir::toNativeSeparators(QString::fromStdString((dir / name.toStdString()).string()))
                                : QStringLiteral("[ATTENZIONE] Impossibile aprire il log su disco."));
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
        if (failed) AppendConsoleLog(QStringLiteral("[ATTENZIONE] Chiusura del log su disco fallita."));
    }
};

std::filesystem::path ExeDirectory() {
    return std::filesystem::path(QCoreApplication::applicationDirPath().toStdString());
}

std::filesystem::path WorkspacePath() {
    const QString xdg = qEnvironmentVariable("XDG_DATA_HOME");
    std::filesystem::path base;
    if (!xdg.isEmpty()) {
        base = std::filesystem::path(xdg.toStdString()) / "WiiRecomp";
    } else {
        const QString home = QDir::homePath();
        if (!home.isEmpty()) base = std::filesystem::path(home.toStdString()) / ".local" / "share" / "WiiRecomp";
        else base = ExeDirectory() / "WiiRecomp_Workspace";
    }
    return base / "versions" / (std::string(kStudioVersion) + "-" + WiiPort::BuildCommit());
}

std::filesystem::path FindProjectRoot(bool& outHasRepo) {
    auto searchUp = [](std::filesystem::path cur) {
        for (int i = 0; i < 5; ++i) {
            std::error_code ec;
            if (std::filesystem::exists(cur / "CMakeLists.txt", ec) &&
                std::filesystem::exists(cur / "src/gui/main_gui.cpp", ec)) return cur;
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

bool ExtractEmbeddedRuntime(const std::filesystem::path& baseDir) {
    QDirIterator it(QStringLiteral(":/"), QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    bool any = false;
    while (it.hasNext()) {
        const QString res = it.next();
        const QString rel = res.mid(2); // rimuove ":/"
        if (!rel.startsWith(QStringLiteral("include/")) && !rel.startsWith(QStringLiteral("src/"))) continue;
        QFile in(res);
        if (!in.open(QIODevice::ReadOnly)) return false;
        const QByteArray data = in.readAll();
        in.close();
        const std::filesystem::path out = baseDir / std::filesystem::path(rel.toStdString());
        std::error_code ec;
        std::filesystem::create_directories(out.parent_path(), ec);
        std::ofstream f(out, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(data.constData(), data.size());
        f.close();
        if (!f) return false;
        any = true;
    }
    return any;
}

bool WriteWorkspaceCMakeLists(const std::filesystem::path& ws) {
    static const char* kCMake = R"CMAKE(cmake_minimum_required(VERSION 3.20)
project(WiiRecompWorkspace CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(WII_VERBOSE_BUILD_LOG "Show compiler and linker diagnostics" OFF)
if(WII_VERBOSE_BUILD_LOG)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-v> $<$<COMPILE_LANGUAGE:CXX>:-ftime-report>)
    add_link_options($<$<LINK_LANGUAGE:CXX>:LINKER:--verbose>)
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Release")
include_directories(include)
find_package(OpenSSL REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
find_package(Threads REQUIRED)
file(GLOB RECOMPILED_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/recompiled_game*.cpp")
add_executable(Game_Native src/runtime/native_main_linux.cpp ${RECOMPILED_SOURCES})
target_compile_options(Game_Native PRIVATE -O2)
target_compile_definitions(Game_Native PRIVATE NOMINMAX)
file(GLOB WII_GAME_SHARED_HEADER CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/recompiled_game_shared.hpp")
target_precompile_headers(Game_Native PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include/wii_runtime.hpp ${CMAKE_CURRENT_SOURCE_DIR}/include/ppc_bitops.hpp ${CMAKE_CURRENT_SOURCE_DIR}/include/mod_engine.hpp ${CMAKE_CURRENT_SOURCE_DIR}/include/rel_runtime.hpp ${WII_GAME_SHARED_HEADER})
target_link_libraries(Game_Native PRIVATE OpenSSL::Crypto PkgConfig::SDL2 Threads::Threads)
)CMAKE";
    std::ofstream f(ws / "CMakeLists.txt", std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << kCMake;
    f << "add_compile_definitions(WII_BUILD_COMMIT=" << WiiPort::BuildCommit() << ")\n";
    return static_cast<bool>(f);
}

bool PrepareStudioWorkspace(const std::filesystem::path& ws) {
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

QString FindCMakeExe() {
    const QString found = QStandardPaths::findExecutable(QStringLiteral("cmake"));
    return found.isEmpty() ? QStringLiteral("cmake") : found;
}

int LogicalCoreCount() {
    unsigned n = std::thread::hardware_concurrency();
    if (n < 1) n = 1;
    if (n > 64) n = 64;
    return (int)n;
}

int PhysicalCoreCount() {
    QFile f(QStringLiteral("/proc/cpuinfo"));
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QSet<QString> cores;
        QString phys, core;
        bool hasPhys = false, hasCore = false;
        while (!f.atEnd()) {
            const QString line = QString::fromLatin1(f.readLine()).trimmed();
            if (line.isEmpty()) {
                if (hasCore) cores.insert((hasPhys ? phys : QStringLiteral("0")) + QLatin1Char(':') + core);
                phys.clear(); core.clear(); hasPhys = hasCore = false;
                continue;
            }
            if (line.startsWith(QStringLiteral("physical id"))) {
                phys = line.section(QLatin1Char(':'), 1).trimmed(); hasPhys = true;
            } else if (line.startsWith(QStringLiteral("core id"))) {
                core = line.section(QLatin1Char(':'), 1).trimmed(); hasCore = true;
            }
        }
        if (hasCore) cores.insert((hasPhys ? phys : QStringLiteral("0")) + QLatin1Char(':') + core);
        if (!cores.isEmpty()) return cores.size();
    }
    return LogicalCoreCount();
}

bool IsDevicePathQ(const QString& path) {
    return WiiPort::DiscImageReader::IsDevicePath(path.toStdString());
}

bool IsSupportedWiiInput(const std::filesystem::path& p) {
    QString ext = QString::fromStdString(p.extension().string()).toLower();
    if (ext == QStringLiteral(".dol") || ext == QStringLiteral(".wbfs") || ext == QStringLiteral(".iso")) return true;
    const std::string raw = p.string();
    return WiiPort::DiscImageReader::IsDevicePath(raw) && WiiPort::DiscImageReader::IsDiscImage(raw);
}

bool HasSelectedFileQ(const QString& path) {
    if (path.isEmpty()) return false;
    if (IsDevicePathQ(path)) return true;
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::path(path.toStdString()), ec);
}

QString FormatLabelQ(const QString& path) {
    const QString ext = QFileInfo(path).suffix().toLower();
    if (ext == QStringLiteral("dol")) return QStringLiteral("DOL");
    if (ext == QStringLiteral("wbfs")) return QStringLiteral("WBFS");
    if (ext == QStringLiteral("iso")) return QStringLiteral("ISO");
    if (IsDevicePathQ(path)) return QStringLiteral("DISC");
    return QStringLiteral("—");
}

class GuiLogStreambuf : public std::streambuf {
public:
    GuiLogStreambuf() = default;
protected:
    int_type overflow(int_type ch) override {
        if (ch != traits_type::eof()) {
            const char c = traits_type::to_char_type(ch);
            if (c == '\n') FlushLine();
            else if (c != '\r') line_.push_back(c);
        }
        return ch;
    }
    int sync() override {
        if (!line_.empty()) FlushLine();
        return 0;
    }
private:
    void FlushLine() {
        AppendConsoleLog(line_);
        line_.clear();
    }
    std::string line_;
};

bool RunRecompilerInline(const std::filesystem::path& dolPath, const std::filesystem::path& outPath) {
    std::string dolArg = dolPath.string();
    std::string outArg = outPath.string();
    std::string splitArg = "--split=" + std::to_string(PhysicalCoreCount());
    char* argv[] = { const_cast<char*>("wiirecomp"), dolArg.data(), outArg.data(), splitArg.data(), nullptr };

    AppendConsoleLog(QStringLiteral("[RECOMP] Avvio recompiler in-process: input=") +
                     QString::fromStdString(dolPath.string()) + QStringLiteral(" output=") +
                     QString::fromStdString(outPath.string()) + QStringLiteral(" split=") +
                     QString::number(PhysicalCoreCount()));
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
    AppendConsoleLog(QStringLiteral("[RECOMP] Recompiler terminato rc=") + QString::number(rc));
    return rc == 0;
}

bool RunProcessCapture(const QString& program, const QStringList& args, const std::filesystem::path& workingDir) {
    const QString cmdDisplay = program + QLatin1Char(' ') + args.join(QLatin1Char(' '));
    AppendConsoleLog(QStringLiteral("[PROC] Avvio: ") + cmdDisplay);
    QProcess proc;
    proc.setWorkingDirectory(QString::fromStdString(workingDir.string()));
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start(program, args);
    if (!proc.waitForStarted(10000)) {
        AppendConsoleLog(QStringLiteral("[ERRORE] Impossibile avviare il processo: ") + cmdDisplay + QStringLiteral(" (") + proc.errorString() + QLatin1Char(')'));
        return false;
    }
    const qint64 pid = proc.processId();
    AppendConsoleLog(QStringLiteral("[PROC] Avviato PID=") + QString::number(pid) + QStringLiteral(": ") + cmdDisplay);

    QByteArray accumulator;
    auto drainLines = [&](bool flushPartial) {
        int nl = -1;
        while ((nl = accumulator.indexOf('\n')) >= 0) {
            QByteArray line = accumulator.left(nl);
            accumulator.remove(0, nl + 1);
            if (line.endsWith('\r')) line.chop(1);
            AppendConsoleLog(QString::fromUtf8(line));
        }
        if (flushPartial && !accumulator.isEmpty()) {
            if (accumulator.endsWith('\r')) accumulator.chop(1);
            AppendConsoleLog(QString::fromUtf8(accumulator));
            accumulator.clear();
        }
    };
    while (proc.state() != QProcess::NotRunning) {
        proc.waitForReadyRead(100);
        accumulator += proc.readAll();
        drainLines(false);
    }
    proc.waitForFinished(5000);
    accumulator += proc.readAll();
    drainLines(true);

    const int exitCode = proc.exitStatus() == QProcess::NormalExit ? proc.exitCode() : -1;
    AppendConsoleLog(QStringLiteral("[PROC] Terminato PID=") + QString::number(pid) +
                     QStringLiteral(" exitCode=") + QString::number(exitCode));
    return exitCode == 0;
}

void CompilationTask(QString dolPathStr, std::filesystem::path root, QString cmakeExe) {
    const std::filesystem::path dolPath(dolPathStr.toStdString());
    BuildLog log(root);

    AppendConsoleLog(QStringLiteral("============================================================"));
    AppendConsoleLog(QStringLiteral("  AVVIO PIPELINE DI RICOMPILAZIONE WIIRECOMP"));
    AppendConsoleLog(QStringLiteral("============================================================"));
    AppendConsoleLog(QStringLiteral("[BOOT] WiiRecomp Studio build commit: ") + QString::fromStdString(WiiPort::BuildCommit()));
    AppendConsoleLog(QStringLiteral("[INFO] File selezionato: ") + QString::fromStdString(dolPath.filename().string()) +
                     QStringLiteral(" (") + QString::fromStdString(dolPath.string()) + QLatin1Char(')'));
    AppendConsoleLog(QStringLiteral("[INFO] Directory radice progetto: ") + QString::fromStdString(root.string()));
    AppendConsoleLog(QStringLiteral("[INFO] Core logici=") + QString::number(LogicalCoreCount()) +
                     QStringLiteral(" core fisici=") + QString::number(PhysicalCoreCount()));

    AppendConsoleLog(QStringLiteral(""));
    AppendConsoleLog(QStringLiteral("[STEP 1/3] Traduzione statica AOT del bytecode PowerPC -> C++..."));
    const std::filesystem::path recompiledCpp = root / "recompiled_game.cpp";
    if (!RunRecompilerInline(dolPath, recompiledCpp)) {
        AppendConsoleLog(QStringLiteral("[FATALE] Ricompilazione PowerPC fallita!"));
        g_BuildOk.store(false);
        g_BuildDone.store(true);
        return;
    }
    {
        std::error_code ec;
        const auto sz = std::filesystem::file_size(recompiledCpp, ec);
        AppendConsoleLog(QStringLiteral("[STEP 1/3] OK! File recompiled_game.cpp generato con successo") +
                         (ec ? QStringLiteral(".") : QStringLiteral(" (%1 byte).").arg((qulonglong)sz)));
    }

    AppendConsoleLog(QStringLiteral(""));
    const QString extLower = QFileInfo(dolPathStr).suffix().toLower();
    try {
        std::filesystem::create_directories(root / "build" / "Release");
        auto WriteGamePathFile = [&](const std::filesystem::path& txtPath) {
            std::ofstream f(txtPath, std::ios::binary | std::ios::trunc);
            if (f) {
                const std::string u8 = dolPath.string();
                f.write(u8.data(), (std::streamsize)u8.size());
            }
        };
        WriteGamePathFile(root / "game_path.txt");
        WriteGamePathFile(root / "build" / "Release" / "game_path.txt");
        AppendConsoleLog(QStringLiteral("[STEP 2/3] Scritto game_path.txt in root e build/Release: ") +
                         QString::fromStdString(dolPath.string()));
        if (extLower == QStringLiteral("dol")) {
            AppendConsoleLog(QStringLiteral("[STEP 2/3] Copia delle sezioni statiche in build/Release/boot.dol..."));
            const std::filesystem::path destDol = root / "build" / "Release" / "boot.dol";
            std::filesystem::copy_file(dolPath, destDol, std::filesystem::copy_options::overwrite_existing);
            std::error_code ec;
            const auto sz = std::filesystem::file_size(destDol, ec);
            AppendConsoleLog(QStringLiteral("[STEP 2/3] OK! File DOL aggiornato per il runtime") +
                             (ec ? QStringLiteral(".") : QStringLiteral(" (%1 byte).").arg((qulonglong)sz)));
        } else {
            AppendConsoleLog(QStringLiteral("[STEP 2/3] Immagine disco WBFS/ISO collegata direttamente a Game_Native: ") +
                             QString::fromStdString(dolPath.string()));
        }
    } catch (const std::exception& e) {
        AppendConsoleLog(QStringLiteral("[ATTENZIONE] Preparazione percorso gioco: ") + QString::fromUtf8(e.what()));
    }

    if (!std::filesystem::exists(root / "build" / "CMakeCache.txt")) {
        AppendConsoleLog(QStringLiteral(""));
        AppendConsoleLog(QStringLiteral("[STEP 0] Configurazione CMake del progetto (una tantum, richiede CMake + compilatore)..."));
        const QStringList cfgArgs = {
            QStringLiteral("-S"), QStringLiteral("."), QStringLiteral("-B"), QStringLiteral("build"),
            QStringLiteral("-DCMAKE_BUILD_TYPE=Release"), QStringLiteral("-DWII_VERBOSE_BUILD_LOG=ON")
        };
        if (!RunProcessCapture(cmakeExe, cfgArgs, root)) {
            AppendConsoleLog(QStringLiteral("[FATALE] Configurazione CMake fallita! Installa CMake 3.20+ e un compilatore C++ (GCC/Clang), poi riprova."));
            g_BuildOk.store(false);
            g_BuildDone.store(true);
            return;
        }
    } else {
        const QStringList cfgArgs = {
            QStringLiteral("-S"), QStringLiteral("."), QStringLiteral("-B"), QStringLiteral("build"),
            QStringLiteral("-DWII_VERBOSE_BUILD_LOG=ON")
        };
        if (!RunProcessCapture(cmakeExe, cfgArgs, root)) {
            AppendConsoleLog(QStringLiteral("[FATALE] Configurazione CMake fallita!"));
            g_BuildOk.store(false);
            g_BuildDone.store(true);
            return;
        }
    }

    AppendConsoleLog(QStringLiteral(""));
    AppendConsoleLog(QStringLiteral("[STEP 3/3] Compilazione eseguibile nativo Game_Native con CMake / SDL2 (parallela su ") +
                     QString::number(LogicalCoreCount()) + QStringLiteral(" core)..."));
    const QStringList buildArgs = {
        QStringLiteral("--build"), QStringLiteral("build"), QStringLiteral("--config"), QStringLiteral("Release"),
        QStringLiteral("--verbose"), QStringLiteral("--parallel"), QString::number(LogicalCoreCount()),
        QStringLiteral("--target"), QStringLiteral("Game_Native")
    };
    if (!RunProcessCapture(cmakeExe, buildArgs, root)) {
        AppendConsoleLog(QStringLiteral("[FATALE] Compilazione C++ di Game_Native fallita!"));
        g_BuildOk.store(false);
        g_BuildDone.store(true);
        return;
    }

    const std::filesystem::path builtExe = root / "build" / "Release" / "Game_Native";
    {
        std::error_code ec;
        const auto sz = std::filesystem::file_size(builtExe, ec);
        AppendConsoleLog(QStringLiteral("[BUILD] Eseguibile nativo: ") + QString::fromStdString(builtExe.string()) +
                         (ec ? QStringLiteral(" (file_size non disponibile)") : QStringLiteral(" (%1 byte)").arg((qulonglong)sz)));
    }
    const bool ok = std::filesystem::exists(builtExe);
    if (!ok) AppendConsoleLog(QStringLiteral("[FATALE] Game_Native non trovato dopo la compilazione."));
    AppendConsoleLog(QStringLiteral(""));
    AppendConsoleLog(QStringLiteral("============================================================"));
    if (ok) {
        AppendConsoleLog(QStringLiteral("  COMPILAZIONE COMPLETATA CON SUCCESSO! [100%]"));
        AppendConsoleLog(QStringLiteral("  Eseguibile pronto: build/Release/Game_Native"));
    } else {
        AppendConsoleLog(QStringLiteral("  COMPILAZIONE NON RIUSCITA"));
    }
    AppendConsoleLog(QStringLiteral("============================================================"));
    AppendConsoleLog(QStringLiteral("[INFO] Fine pipeline. Tutti i comandi di compilazione sono stati tracciati sopra."));
    g_BuildOk.store(ok);
    g_BuildDone.store(true);
}

} // namespace

// --- Finestra principale ----------------------------------------------------
class MainWindow : public QMainWindow {
public:
    MainWindow(std::filesystem::path root, bool hasRepo)
        : projectRoot_(std::move(root)), hasRepoSources_(hasRepo) {
        setWindowTitle(QStringLiteral("WiiRecomp Studio ") + QString::fromUtf8(kStudioVersion));
        setMinimumSize(760, 620);
        resize(1120, 860);
        setAcceptDrops(true);
        buildUi();
        logTimer_ = new QTimer(this);
        logTimer_->setInterval(40);
        connect(logTimer_, &QTimer::timeout, this, [this]() { tick(); });
        logTimer_->start();
        discTimer_ = new QTimer(this);
        discTimer_->setInterval(1500);
        connect(discTimer_, &QTimer::timeout, this, [this]() { trySelectDetectedDisc(false); });
        discTimer_->start();
    }

    ~MainWindow() override {
        if (workerThread_.joinable()) workerThread_.detach();
    }

    void initialize() {
        AppendConsoleLog(QStringLiteral("[BOOT] WiiRecomp Studio commit=") + QString::fromStdString(WiiPort::BuildCommit()));
        AppendConsoleLog(QStringLiteral("[GUI] Radice progetto=") + QString::fromStdString(projectRoot_.string()) +
                         QStringLiteral(" sorgentiRepo=") + (hasRepoSources_ ? QStringLiteral("si") : QStringLiteral("no")));

        if (!hasRepoSources_) {
            AppendConsoleLog(QStringLiteral("[INFO] Cartella sorgenti del progetto non trovata: uso il runtime integrato nell'eseguibile."));
            const std::filesystem::path ws = WorkspacePath();
            if (PrepareStudioWorkspace(ws)) {
                projectRoot_ = ws;
                hasRepoSources_ = true;
                AppendConsoleLog(QStringLiteral("[INFO] Runtime estratto in: ") + QString::fromStdString(ws.string()));
                AppendConsoleLog(QStringLiteral("[INFO] Per compilare servono CMake 3.20+ e un compilatore C++ (GCC/Clang)."));
            } else {
                AppendConsoleLog(QStringLiteral("[ATTENZIONE] Impossibile estrarre il runtime integrato in '") +
                                 QString::fromStdString(ws.string()) + QStringLiteral("'. La ricompilazione non e' disponibile."));
                statusLabel_->setText(QStringLiteral("Runtime non disponibile: impossibile creare il workspace."));
                statusLabel_->setStyleSheet(QStringLiteral("color:#B42318;"));
            }
        }

        const QStringList args = QCoreApplication::arguments();
        if (args.size() >= 2) {
            const std::filesystem::path cliPath(args[1].toStdString());
            if ((std::filesystem::exists(cliPath) || IsDevicePathQ(args[1])) && IsSupportedWiiInput(cliPath)) {
                selectedPath_ = IsDevicePathQ(args[1])
                    ? QString::fromStdString(WiiPort::DiscImageReader::NormalizePath(cliPath.string()))
                    : args[1];
                refreshSelectedDiscLabel();
            }
        }
        if (selectedPath_.isEmpty()) trySelectDetectedDisc(true);
        if (selectedPath_.isEmpty() && hasRepoSources_) {
            std::filesystem::path defaultDol = projectRoot_ / "channel-test" / "betterpii" / "apps" / "betterpii" / "boot.dol";
            if (!std::filesystem::exists(defaultDol)) defaultDol = projectRoot_ / "build" / "Release" / "boot.dol";
            if (!std::filesystem::exists(defaultDol)) defaultDol = projectRoot_ / "boot.dol";
            if (std::filesystem::exists(defaultDol)) {
                selectedPath_ = QString::fromStdString(defaultDol.string());
                autoSelectedFallback_ = true;
            }
        }
        if (HasSelectedFileQ(selectedPath_)) {
            statusLabel_->setText(QStringLiteral("File pronto: avvia Ricompila in EXE."));
            statusLabel_->setStyleSheet(QStringLiteral("color:#1F6B45;"));
        }
        if (hasRepoSources_) {
            const std::filesystem::path gameExe = projectRoot_ / "build" / "Release" / "Game_Native";
            if (std::filesystem::exists(gameExe)) {
                lastBuiltExe_ = gameExe;
                runReady_ = HasSelectedFileQ(selectedPath_);
                AppendConsoleLog(QStringLiteral("[GUI] Game_Native trovato: ") + QString::fromStdString(gameExe.string()));
            }
        }
        updateUiState();
        tick();
    }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override {
        if (compiling_ || updateBusy_ || !event->mimeData()->hasUrls()) return;
        for (const QUrl& url : event->mimeData()->urls()) {
            if (url.isLocalFile() && IsSupportedWiiInput(std::filesystem::path(url.toLocalFile().toStdString()))) {
                event->acceptProposedAction();
                return;
            }
        }
    }

    void dropEvent(QDropEvent* event) override {
        if (compiling_ || updateBusy_ || !event->mimeData()->hasUrls()) return;
        for (const QUrl& url : event->mimeData()->urls()) {
            if (!url.isLocalFile()) continue;
            const QString path = url.toLocalFile();
            if (!IsSupportedWiiInput(std::filesystem::path(path.toStdString()))) {
                QMessageBox::warning(this, QStringLiteral("File non valido"),
                    QStringLiteral("Puoi trascinare solo file Nintendo Wii / GameCube (.wbfs, .iso, .dol)!"));
                return;
            }
            setSelectedFile(path);
            event->acceptProposedAction();
            return;
        }
    }

    void closeEvent(QCloseEvent* event) override {
        if (workerThread_.joinable()) workerThread_.detach();
        event->accept();
    }

private:
    void buildUi() {
        auto* central = new QWidget(this);
        central->setObjectName(QStringLiteral("central"));
        setCentralWidget(central);
        auto* root = new QVBoxLayout(central);
        root->setContentsMargins(28, 24, 28, 24);
        root->setSpacing(12);

        auto* title = new QLabel(QStringLiteral("<span style='font-size:22pt; font-weight:600'>WiiRecomp Studio</span>"
                                                " <span style='font-size:12pt; color:#6E675C'>v%1</span>")
                                     .arg(QString::fromUtf8(kStudioVersion)), central);
        root->addWidget(title);

        auto* fileCard = new QFrame(central);
        fileCard->setStyleSheet(QStringLiteral("QFrame { background:#FFFFFF; border:1px solid #D8D2C6; border-radius:8px; }"));
        auto* cardLayout = new QVBoxLayout(fileCard);
        cardLayout->setContentsMargins(16, 14, 16, 14);
        cardLayout->setSpacing(8);
        auto* caption = new QLabel(QStringLiteral("Gioco selezionato"), fileCard);
        caption->setStyleSheet(QStringLiteral("color:#6E675C; font-weight:600; border:none;"));
        cardLayout->addWidget(caption);
        auto* fileRow = new QHBoxLayout();
        pathLabel_ = new QLabel(QStringLiteral("—"), fileCard);
        pathLabel_->setStyleSheet(QStringLiteral("color:#24211C; border:none;"));
        pathLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        formatLabel_ = new QLabel(QStringLiteral("—"), fileCard);
        formatLabel_->setStyleSheet(QStringLiteral("color:#1F6B45; font-weight:600; border:none;"));
        fileRow->addWidget(pathLabel_, 1);
        fileRow->addWidget(formatLabel_);
        cardLayout->addLayout(fileRow);

        auto* buttonRow = new QHBoxLayout();
        buttonRow->setSpacing(10);
        browseBtn_ = new QPushButton(QStringLiteral("Sfoglia..."), fileCard);
        compileBtn_ = new QPushButton(QStringLiteral("Ricompila in EXE"), fileCard);
        runBtn_ = new QPushButton(QStringLiteral("Avvia gioco"), fileCard);
        updateBtn_ = new QPushButton(QStringLiteral("Controlla aggiornamenti"), fileCard);
        compileBtn_->setStyleSheet(QStringLiteral("QPushButton { background:#1F6B45; color:#FFFFFF; border:none; border-radius:6px; padding:9px 16px; font-weight:600; }"
                                                  "QPushButton:disabled { background:#B9C7BF; color:#F4F4F4; }"));
        runBtn_->setStyleSheet(QStringLiteral("QPushButton { background:#1F6B45; color:#FFFFFF; border:none; border-radius:6px; padding:9px 16px; font-weight:600; }"
                                              "QPushButton:disabled { background:#B9C7BF; color:#F4F4F4; }"));
        buttonRow->addWidget(browseBtn_);
        buttonRow->addWidget(compileBtn_);
        buttonRow->addWidget(runBtn_);
        buttonRow->addStretch(1);
        buttonRow->addWidget(updateBtn_);
        cardLayout->addLayout(buttonRow);
        root->addWidget(fileCard);

        connect(browseBtn_, &QPushButton::clicked, this, [this]() { browse(); });
        connect(compileBtn_, &QPushButton::clicked, this, [this]() { startCompile(); });
        connect(runBtn_, &QPushButton::clicked, this, [this]() { runGame(); });
        connect(updateBtn_, &QPushButton::clicked, this, [this]() { checkUpdates(); });

        statusLabel_ = new QLabel(QStringLiteral("Seleziona un file .wbfs, .iso o .dol per iniziare."), central);
        statusLabel_->setStyleSheet(QStringLiteral("color:#6E675C;"));
        root->addWidget(statusLabel_);

        progress_ = new QProgressBar(central);
        progress_->setRange(0, 0);
        progress_->setTextVisible(false);
        progress_->setFixedHeight(10);
        progress_->setVisible(false);
        root->addWidget(progress_);

        auto* logToolbar = new QHBoxLayout();
        logToolbar->setSpacing(8);
        auto* logCaption = new QLabel(QStringLiteral("Console di compilazione"), central);
        logCaption->setStyleSheet(QStringLiteral("color:#6E675C; font-weight:600;"));
        logToolbar->addWidget(logCaption);
        logToolbar->addStretch(1);
        auto makeFilter = [&](const QString& text, BuildLogLevel level) {
            auto* b = new QPushButton(text, central);
            b->setCheckable(true);
            b->setChecked(true);
            b->setStyleSheet(QStringLiteral("QPushButton { padding:4px 10px; } QPushButton:checked { background:#1F6B45; color:#FFFFFF; border-color:#1F6B45; }"));
            connect(b, &QPushButton::toggled, this, [this, level](bool on) { setLevelEnabled(level, on); });
            logToolbar->addWidget(b);
        };
        makeFilter(QStringLiteral("Info"), BuildLogLevel::Info);
        makeFilter(QStringLiteral("Warning"), BuildLogLevel::Warning);
        makeFilter(QStringLiteral("Errori"), BuildLogLevel::Error);
        auto* copyBtn = new QPushButton(QStringLiteral("Copia log"), central);
        auto* clearBtn = new QPushButton(QStringLiteral("Pulisci log"), central);
        logToolbar->addWidget(copyBtn);
        logToolbar->addWidget(clearBtn);
        root->addLayout(logToolbar);
        connect(copyBtn, &QPushButton::clicked, this, [this]() {
            flushLogQueue();
            const QString text = visibleText();
            if (!text.isEmpty()) QApplication::clipboard()->setText(text);
        });
        connect(clearBtn, &QPushButton::clicked, this, [this]() { clearLog(); });

        logView_ = new QTextEdit(central);
        logView_->setReadOnly(true);
        logView_->setFont(QFont(QStringLiteral("monospace"), 10));
        logView_->setStyleSheet(QStringLiteral("QTextEdit { background:#202429; color:#F5F5F5; border:1px solid #D8D2C6; border-radius:6px; padding:8px; }"));
        root->addWidget(logView_, 1);

        setStyleSheet(QStringLiteral(
            "QMainWindow, QWidget#central { background:#F7F4EE; }"
            "QPushButton { background:#FFFFFF; border:1px solid #D8D2C6; border-radius:6px; padding:8px 14px; color:#24211C; }"
            "QPushButton:hover { background:#EFEAE0; }"
            "QPushButton:disabled { color:#9A948A; background:#F0ECE4; }"
            "QProgressBar { border:1px solid #D8D2C6; border-radius:4px; background:#EBE6DC; }"
            "QProgressBar::chunk { background:#1F6B45; }"));
    }

    void tick() {
        flushLogQueue();
        if (g_BuildDone.exchange(false)) finishBuild(g_BuildOk.load());
    }

    void flushLogQueue() {
        std::queue<QString> pending;
        {
            std::lock_guard<std::mutex> lock(g_LogMutex);
            pending.swap(g_LogQueue);
        }
        while (!pending.empty()) {
            const QString text = pending.front();
            pending.pop();
            const BuildLogLevel level = ClassifyBuildLogLine(text.toStdWString());
            lines_.push_back({text, level});
            if (levelEnabled(level)) appendLineToView(text, level, false);
        }
    }

    bool levelEnabled(BuildLogLevel level) const {
        return (levels_ & (unsigned)level) != 0;
    }

    void setLevelEnabled(BuildLogLevel level, bool on) {
        if (on) levels_ |= (unsigned)level;
        else levels_ &= ~(unsigned)level;
        rebuildView();
    }

    void appendLineToView(const QString& text, BuildLogLevel level, bool forceScroll) {
        if (!logView_) return;
        QTextEdit* view = logView_;
        auto* bar = view->verticalScrollBar();
        const bool atBottom = forceScroll || (bar->value() >= bar->maximum() - 4);
        QTextCharFormat fmt;
        switch (level) {
            case BuildLogLevel::Warning: fmt.setForeground(QColor(0xFF, 0xD7, 0x5B)); break;
            case BuildLogLevel::Error: fmt.setForeground(QColor(0xFF, 0x6F, 0x6F)); break;
            default: fmt.setForeground(QColor(0xF5, 0xF5, 0xF5)); break;
        }
        QTextCursor cursor(view->document());
        cursor.movePosition(QTextCursor::End);
        if (!view->document()->isEmpty()) cursor.insertText(QStringLiteral("\n"), fmt);
        cursor.insertText(text, fmt);
        if (atBottom) {
            bar->setValue(bar->maximum());
        }
    }

    void rebuildView() {
        if (!logView_) return;
        logView_->clear();
        for (const auto& line : lines_) {
            if (levelEnabled(line.level)) appendLineToView(line.text, line.level, true);
        }
        auto* bar = logView_->verticalScrollBar();
        bar->setValue(bar->maximum());
    }

    void clearLog() {
        {
            std::lock_guard<std::mutex> lock(g_LogMutex);
            std::queue<QString> empty;
            g_LogQueue.swap(empty);
        }
        lines_.clear();
        if (logView_) logView_->clear();
    }

    QString visibleText() const {
        QStringList out;
        for (const auto& line : lines_) if (levelEnabled(line.level)) out.append(line.text);
        return out.join(QStringLiteral("\n"));
    }

    void setStatus(const QString& text, const char* color) {
        statusLabel_->setText(text);
        statusLabel_->setStyleSheet(QStringLiteral("color:") + QString::fromLatin1(color) + QLatin1Char(';'));
    }

    void updateUiState() {
        const bool fileOk = HasSelectedFileQ(selectedPath_);
        browseBtn_->setEnabled(!compiling_ && !updateBusy_);
        compileBtn_->setEnabled(!compiling_ && !updateBusy_ && hasRepoSources_ && fileOk);
        runBtn_->setEnabled(!compiling_ && !updateBusy_ && runReady_ && !lastBuiltExe_.empty() &&
                            std::filesystem::exists(lastBuiltExe_));
        updateBtn_->setEnabled(!compiling_ && !updateBusy_);
        progress_->setVisible(compiling_);
    }

    void setSelectedFile(const QString& path) {
        selectedPath_ = path;
        autoSelectedFallback_ = false;
        runReady_ = false;
        AppendConsoleLog(QStringLiteral("[GUI] File gioco selezionato: ") + path);
        refreshSelectedDiscLabel();
        if (HasSelectedFileQ(selectedPath_)) setStatus(QStringLiteral("File pronto: avvia Ricompila in EXE."), "#1F6B45");
        else setStatus(QString(), "#6E675C");
        updateUiState();
    }

    void refreshSelectedDiscLabel() {
        selectedDiscLabel_.clear();
        const std::string raw = selectedPath_.toStdString();
        if (!WiiPort::DiscImageReader::IsDevicePath(raw)) {
            pathLabel_->setText(selectedPath_.isEmpty() ? QStringLiteral("—") : selectedPath_);
            formatLabel_->setText(FormatLabelQ(selectedPath_));
            return;
        }
        WiiPort::DiscImageReader::DiscHeaderInfo info;
        if (WiiPort::DiscImageReader::ReadRawDiscHeader(raw, info) && !info.gameTitle.empty()) {
            selectedDiscLabel_ = QString::fromStdString(info.gameTitle);
            AppendConsoleLog(QStringLiteral("[DISC] Disco Wii/GameCube: ") + QString::fromStdString(info.gameId) +
                             QStringLiteral(" - ") + QString::fromStdString(info.gameTitle));
        }
        pathLabel_->setText(selectedDiscLabel_.isEmpty() ? selectedPath_ : selectedDiscLabel_ + QStringLiteral(" (") + selectedPath_ + QLatin1Char(')'));
        formatLabel_->setText(FormatLabelQ(selectedPath_));
    }

    bool trySelectDetectedDisc(bool force) {
        if (compiling_ || updateBusy_) return false;
        if (!selectedPath_.isEmpty() && !autoSelectedFallback_) return false;
        const quint64 now = (quint64)::GetTickCount64();
        if (!force && lastDiscScanTick_ != 0 && now - lastDiscScanTick_ < 1500) return false;
        lastDiscScanTick_ = now;
        const std::string disc = WiiPort::DiscImageReader::FindOpticalDiscDrive();
        if (disc.empty()) return false;
        setSelectedFile(QString::fromStdString(disc));
        return true;
    }

    void browse() {
        if (compiling_ || updateBusy_) return;
        const QString start = selectedPath_.isEmpty() ? QDir::homePath() : QFileInfo(selectedPath_).absolutePath();
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Seleziona gioco Wii"), start,
            QStringLiteral("Giochi Wii (*.wbfs *.iso *.dol);;Immagini WBFS/ISO (*.wbfs *.iso);;Eseguibili DOL (*.dol);;Tutti i file (*)"));
        if (path.isEmpty()) return;
        if (!IsSupportedWiiInput(std::filesystem::path(path.toStdString()))) {
            QMessageBox::warning(this, QStringLiteral("File non valido"),
                QStringLiteral("Puoi selezionare solo file Nintendo Wii / GameCube (.wbfs, .iso, .dol)!"));
            return;
        }
        setSelectedFile(path);
    }

    void startCompile() {
        if (compiling_ || updateBusy_) return;
        if (!hasRepoSources_) {
            QMessageBox::information(this, QStringLiteral("Build non disponibile"),
                QStringLiteral("Runtime non disponibile: la cartella sorgenti non e' stata trovata e il runtime integrato non puo' essere estratto."));
            return;
        }
        if (selectedPath_.isEmpty() || !HasSelectedFileQ(selectedPath_)) {
            QMessageBox::warning(this, QStringLiteral("Attenzione"),
                QStringLiteral("Seleziona un file .wbfs, .iso o .dol valido prima di avviare la compilazione!"));
            return;
        }
        if (!IsSupportedWiiInput(std::filesystem::path(selectedPath_.toStdString()))) {
            QMessageBox::critical(this, QStringLiteral("File non valido"),
                QStringLiteral("Il file selezionato non e' supportato!\nSeleziona un file .wbfs, .iso o .dol."));
            return;
        }
        if (workerThread_.joinable()) workerThread_.join();
        compiling_ = true;
        autoSelectedFallback_ = false;
        runReady_ = false;
        setStatus(QStringLiteral("Compilazione in corso..."), "#1F6B45");
        clearLog();
        updateUiState();
        g_BuildDone.store(false);
        g_BuildOk.store(false);
        workerThread_ = std::thread(CompilationTask, selectedPath_, projectRoot_, FindCMakeExe());
    }

    void finishBuild(bool ok) {
        if (workerThread_.joinable()) workerThread_.join();
        compiling_ = false;
        if (ok) {
            lastBuiltExe_ = projectRoot_ / "build" / "Release" / "Game_Native";
            runReady_ = true;
            setStatus(QStringLiteral("Compilazione completata: avvia gioco."), "#1F6B45");
        } else {
            runReady_ = false;
            setStatus(QStringLiteral("Compilazione non riuscita: controlla l'output qui sotto."), "#B42318");
        }
        updateUiState();
    }

    void runGame() {
        if (updateBusy_) return;
        std::filesystem::path gameExe = lastBuiltExe_;
        if (gameExe.empty() || !std::filesystem::exists(gameExe)) gameExe = projectRoot_ / "build" / "Release" / "Game_Native";
        if (!std::filesystem::exists(gameExe)) gameExe = projectRoot_ / "Game_Native";
        if (!std::filesystem::exists(gameExe)) {
            AppendConsoleLog(QStringLiteral("[RUN] Eseguibile non trovato: ") + QString::fromStdString(gameExe.string()));
            setStatus(QStringLiteral("Eseguibile non trovato: esegui prima Ricompila in EXE."), "#B42318");
            updateUiState();
            return;
        }
        AppendConsoleLog(QStringLiteral("[RUN] Avvio ") + QString::fromStdString(gameExe.string()) +
                         QStringLiteral(" (workingDir=") + QString::fromStdString(gameExe.parent_path().string()) + QLatin1Char(')'));
        const bool started = QProcess::startDetached(QString::fromStdString(gameExe.string()), QStringList(),
                                                     QString::fromStdString(gameExe.parent_path().string()));
        if (!started) {
            AppendConsoleLog(QStringLiteral("[RUN] Avvio fallito"));
            setStatus(QStringLiteral("Avvio del gioco fallito."), "#B42318");
        } else {
            AppendConsoleLog(QStringLiteral("[RUN] Processo avviato"));
            setStatus(QStringLiteral("Gioco avviato."), "#1F6B45");
        }
        updateUiState();
    }

    void checkUpdates() {
        if (compiling_ || updateBusy_) return;
        updateBusy_ = true;
        updateBtn_->setText(QStringLiteral("Controllo..."));
        updateUiState();
        auto* nam = new QNetworkAccessManager(this);
        QNetworkRequest req(QUrl(QStringLiteral("https://api.github.com/repos/ValerioMassimoDeCecco/wiirecomp/releases/latest")));
        req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("WiiRecomp-Studio"));
        req.setTransferTimeout(8000);
        QNetworkReply* reply = nam->get(req);
        connect(reply, &QNetworkReply::finished, this, [this, reply, nam]() {
            reply->deleteLater();
            nam->deleteLater();
            updateBusy_ = false;
            updateBtn_->setText(QStringLiteral("Controlla aggiornamenti"));
            updateUiState();
            if (reply->error() != QNetworkReply::NoError) {
                QMessageBox::information(this, QStringLiteral("Aggiornamenti Studio"),
                    QStringLiteral("Impossibile controllare gli aggiornamenti. Verifica la connessione e riprova."));
                return;
            }
            const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
            const QString tag = doc.object().value(QStringLiteral("tag_name")).toString();
            const auto latest = ParseStudioVersion(tag.toStdString());
            const auto current = ParseStudioVersion(kStudioVersion);
            if (latest && current && *latest > *current) {
                const auto answer = QMessageBox::question(this, QStringLiteral("Aggiornamenti Studio"),
                    QStringLiteral("È disponibile WiiRecomp Studio %1.\nAprire la pagina della release?").arg(tag),
                    QMessageBox::Yes | QMessageBox::No);
                if (answer == QMessageBox::Yes) {
                    QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/ValerioMassimoDeCecco/wiirecomp/releases/latest")));
                }
            } else {
                QMessageBox::information(this, QStringLiteral("Aggiornamenti Studio"),
                    QStringLiteral("Studio è aggiornato. Versione installata %1.").arg(QString::fromUtf8(kStudioVersion)));
            }
        });
    }

    std::filesystem::path projectRoot_;
    bool hasRepoSources_ = false;
    QString selectedPath_;
    QString selectedDiscLabel_;
    bool autoSelectedFallback_ = false;
    std::filesystem::path lastBuiltExe_;
    bool compiling_ = false;
    bool runReady_ = false;
    bool updateBusy_ = false;
    quint64 lastDiscScanTick_ = 0;
    unsigned levels_ = 7;
    std::vector<LogLine> lines_;
    std::thread workerThread_;
    QTimer* logTimer_ = nullptr;
    QTimer* discTimer_ = nullptr;
    QLabel* pathLabel_ = nullptr;
    QLabel* formatLabel_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QTextEdit* logView_ = nullptr;
    QPushButton* browseBtn_ = nullptr;
    QPushButton* compileBtn_ = nullptr;
    QPushButton* runBtn_ = nullptr;
    QPushButton* updateBtn_ = nullptr;
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("WiiRecomp Studio"));
    QApplication::setApplicationVersion(QString::fromUtf8(kStudioVersion));

    bool hasRepo = false;
    const std::filesystem::path root = FindProjectRoot(hasRepo);
    MainWindow window(root, hasRepo);
    window.show();
    window.initialize();
    return app.exec();
}
