#include "core/I18n.hpp"
#include "core/PathUtil.hpp"
#include "ui/MainController.hpp"

#include "lazcpp.hpp"
#ifdef LAZCPP_USE_EMBEDDED
#include "lazcpp_embedded.hpp"
#endif

#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

namespace {

std::string getExecutableDir(const char *argv0) {
    namespace fs = std::filesystem;
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 4] = {};
    DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
    if (n > 0) {
        return lazplot::pathutil::pathToUtf8(fs::path(buf, buf + n).parent_path());
    }
#elif defined(__APPLE__)
    uint32_t sz = 0;
    _NSGetExecutablePath(nullptr, &sz);
    if (sz > 0) {
        std::string tmp(sz, '\0');
        if (_NSGetExecutablePath(tmp.data(), &sz) == 0) {
            std::error_code ec;
            fs::path p = fs::weakly_canonical(fs::path(tmp.c_str()), ec);
            if (!ec) return p.parent_path().string();
        }
    }
#else
    char buf[4096] = {};
    ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        return fs::path(std::string(buf, static_cast<size_t>(n))).parent_path().string();
    }
#endif
    if (argv0 && *argv0) {
        std::error_code ec;
        fs::path p = fs::weakly_canonical(lazplot::pathutil::utf8ToPath(argv0), ec);
        if (!ec) return p.parent_path().string();
    }
    return {};
}

std::vector<std::string> getUtf8Args(int argc, char **argv) {
    std::vector<std::string> args;
#ifdef _WIN32
    int wargc = 0;
    LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (wargv && wargc > 0) {
        args.reserve(static_cast<size_t>(wargc));
        for (int i = 0; i < wargc; ++i) {
            args.push_back(lazplot::pathutil::pathToUtf8(std::filesystem::path(wargv[i])));
        }
        LocalFree(wargv);
        return args;
    }
    if (wargv) LocalFree(wargv);
#endif
    args.reserve(static_cast<size_t>(argc > 0 ? argc : 0));
    for (int i = 0; i < argc; ++i) {
        args.emplace_back(argv[i] ? argv[i] : "");
    }
    return args;
}

#ifdef _WIN32
bool isStdHandleValid(DWORD stdId) {
    HANDLE h = GetStdHandle(stdId);
    return h != nullptr && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
}

// In WIN32 GUI subsystem, attach parent console only when needed, checking stdout and stderr
// independently so redirected pipes/files (e.g. 2>err.log or PowerShell | Out-Host) are never clobbered.
bool attachConsoleIfNeeded() {
    bool outValid = isStdHandleValid(STD_OUTPUT_HANDLE);
    bool errValid = isStdHandleValid(STD_ERROR_HANDLE);
    if (outValid && errValid) return true;
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
        return outValid || errValid;
    }
    if (!outValid) {
        (void)std::freopen("CONOUT$", "w", stdout);
    }
    if (!errValid) {
        (void)std::freopen("CONOUT$", "w", stderr);
    }
    return true;
}

void reportFatalStartupError(const std::string &msg, bool headless) {
    bool hasConsole = attachConsoleIfNeeded();
    std::fprintf(stderr, "FATAL: %s\n", msg.c_str());
    std::fflush(stderr);
    if (!headless && !hasConsole) {
        std::wstring wmsg = lazplot::pathutil::utf8ToPath(msg).wstring();
        MessageBoxW(nullptr, wmsg.c_str(), L"lazplot - Startup Error", MB_OK | MB_ICONERROR);
    }
}
#else
void reportFatalStartupError(const std::string &msg, bool) {
    std::fprintf(stderr, "FATAL: %s\n", msg.c_str());
    std::fflush(stderr);
}
#endif

void printUsage() {
    std::printf(
        "lazplot - Cross-Platform Real-Time Oscilloscope & Protocol Analyzer\n"
        "Usage: lazplot [options]\n"
        "  --demo             Start immediately with built-in demo telemetry\n"
        "  --dark             Start in native dark mode\n"
        "  --lang <code>      Set UI language (auto|en|zh-CN|zh-TW|ja|ko|de|fr|es|ru|custom)\n"
        "  --dump-lang        Print the English external language pack (.ini) template\n"
        "  --portable         Store lazplot.ini beside the executable\n"
        "  --lfm <path>       Load UI layout from an external .lfm file\n"
        "  --inspect [dir]    Run 4-tab layout audit and capture PNGs to [dir]\n"
        "  -h, --help         Show this help message\n");
    std::fflush(stdout);
}

} // namespace

int main(int argc, char **argv) {
    auto args = getUtf8Args(argc, argv);
    lazplot::LaunchOptions opts;
    opts.exeDir = getExecutableDir(args.empty() ? nullptr : args[0].c_str());

    bool showHelp = false;
    bool dumpLang = false;
    std::string cliError;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string &arg = args[i];
        if (arg == "-h" || arg == "--help") {
            showHelp = true;
        } else if (arg == "--dump-lang") {
            dumpLang = true;
        } else if (arg == "--demo") {
            opts.demoAutoStart = true;
        } else if (arg == "--dark") {
            opts.forceDark = true;
        } else if (arg == "--lang") {
            if (i + 1 >= args.size()) {
                cliError = "--lang requires a language code argument";
                break;
            }
            opts.langOverride = args[++i];
        } else if (arg == "--portable") {
            opts.portable = true;
        } else if (arg == "--lfm") {
            if (i + 1 >= args.size()) {
                cliError = "--lfm requires a file path argument";
                break;
            }
            opts.lfmOverridePath = args[++i];
        } else if (arg == "--inspect") {
            opts.inspectMode = true;
            if (i + 1 < args.size() && !args[i + 1].empty() && args[i + 1][0] != '-') {
                opts.inspectOutDir = args[++i];
            }
        } else if (arg.rfind("-psn_", 0) == 0) {
            // macOS LaunchServices process serial number flag
            continue;
        } else {
            cliError = "Unknown command-line option: " + arg;
            break;
        }
    }

    if (showHelp) {
#ifdef _WIN32
        (void)attachConsoleIfNeeded();
#endif
        printUsage();
        return 0;
    }
    if (dumpLang) {
#ifdef _WIN32
        (void)attachConsoleIfNeeded();
#endif
        std::string tpl = lazplot::I18n::dumpTemplateIni();
        std::fwrite(tpl.data(), 1, tpl.size(), stdout);
        std::fflush(stdout);
        return 0;
    }
    if (!cliError.empty()) {
        reportFatalStartupError(cliError + "\nRun 'lazplot --help' for usage.", opts.inspectMode);
        return 2;
    }

#ifdef _WIN32
    if (opts.inspectMode) {
        (void)attachConsoleIfNeeded();
    }
#endif

    try {
        laz::Runtime runtime;
        runtime.setExceptionHandler([](const std::exception &ex) {
            std::fprintf(stderr, "[lazplot callback exception] %s\n", ex.what());
        });

        auto app = laz::Application::instance();
        app.title("lazplot").initialize();

        auto form = app.createForm();
        lazplot::MainController controller(app, form, opts);

        std::string err;
        if (!controller.init(&err)) {
            reportFatalStartupError("lazplot init failed: " + err, opts.inspectMode);
            return 2;
        }

        if (opts.inspectMode) {
            return controller.runInspect();
        }

        app.run();
        return 0;
    } catch (const std::exception &ex) {
        reportFatalStartupError(ex.what(), opts.inspectMode);
        return 1;
    }
}
