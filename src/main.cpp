#include "AppPaths.hpp"
#include "CrashHandler.hpp"
#include "CrashReporterDialog.hpp"
#include "Lektra.hpp"
#include "StdinFile.hpp"
#include "argparse.hpp"

#include <QApplication>
#include <QLocale>
#include <QSurfaceFormat>
#include <QTranslator>
#include <fcntl.h>
#include <qcoreapplication.h>
#include <signal.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#ifdef __GLIBC__
    #include <malloc.h>
#endif

#if defined(__linux__) || (defined(__APPLE__) && defined(__MACH__))
    #ifdef __APPLE__
        #include <mach-o/dyld.h>
    #endif
    #include <sys/resource.h>
    #include <unistd.h>
#elif _WIN32
    #define WIN32_LEAN_AND_MEAN
    #include <io.h>
    #include <windows.h>
    #include <shellapi.h>
#endif

#if defined(__linux__) || (defined(__APPLE__) && defined(__MACH__))
static std::string
get_self_executable_path()
{
    #ifdef __APPLE__
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size == 0)
        return std::string{};

    std::vector<char> buf(size);
    if (_NSGetExecutablePath(buf.data(), &size) != 0)
        return std::string{};

    return std::string(buf.data());
    #else
    char buf[PATH_MAX + 1];
    const ssize_t n = ::readlink("/proc/self/exe", buf, PATH_MAX);
    if (n <= 0)
        return std::string{};
    buf[n] = '\0';
    return std::string(buf);
    #endif
}

static void
detach_stdio_to_devnull()
{
    int fd = ::open("/dev/null", O_RDWR);
    if (fd < 0)
        return;
    ::dup2(fd, STDIN_FILENO);
    ::dup2(fd, STDOUT_FILENO);
    ::dup2(fd, STDERR_FILENO);
    if (fd > STDERR_FILENO)
        ::close(fd);
}

static int
spawn_detached_child(int argc, char *argv[])
{
    // Double-fork so the child cannot accidentally regain a controlling TTY.
    pid_t pid = ::fork();
    if (pid < 0)
        return 1;
    if (pid > 0)
        return 0; // parent exits immediately

    if (::setsid() < 0)
        _exit(1);

    pid = ::fork();
    if (pid < 0)
        _exit(1);
    if (pid > 0)
        _exit(0); // first child exits

    ::signal(SIGHUP, SIG_IGN);
    detach_stdio_to_devnull();

    std::string exe = get_self_executable_path();
    if (exe.empty())
        exe = argv[0];

    std::vector<char *> new_argv;
    new_argv.reserve(static_cast<size_t>(argc) + 2);

    new_argv.push_back(const_cast<char *>(exe.c_str()));
    new_argv.push_back(const_cast<char *>("--foreground"));

    for (int i = 1; i < argc; ++i)
    {
        // Avoid duplicate flag if user passed it manually.
        if (std::string_view(argv[i]) == "--foreground")
            continue;
        new_argv.push_back(argv[i]);
    }
    new_argv.push_back(nullptr);

    ::execv(new_argv[0], new_argv.data());
    _exit(1);
}

#elif _WIN32
// The arguments as UTF-8. The ones main() gets are in the ANSI code page, where
// characters it does not have are already lost.
static std::vector<std::string>
utf8_arguments(int argc, char *argv[])
{
    std::vector<std::string> args;
    int count = 0;
    if (LPWSTR *wide = CommandLineToArgvW(GetCommandLineW(), &count))
    {
        for (int i = 0; i < count; ++i)
            args.push_back(QString::fromWCharArray(wide[i]).toStdString());
        LocalFree(wide);
    }
    if (args.empty())
        for (int i = 0; i < argc; ++i)
            args.push_back(QString::fromLocal8Bit(argv[i]).toStdString());
    return args;
}

static std::wstring
get_self_executable_path()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD capacity = static_cast<DWORD>(path.size());
        const DWORD size = GetModuleFileNameW(nullptr, path.data(), capacity);
        if (size == 0)
            return {};
        if (size < capacity)
        {
            path.resize(size);
            return path;
        }
        path.resize(path.size() * 2); // it was cut off
    }
}

// Quotes an argument so that the new process reads it back unchanged:
// backslashes are only special before a quote.
static std::wstring
quoted_argument(const std::wstring &arg)
{
    std::wstring out  = L"\"";
    size_t backslashes = 0;
    for (const wchar_t c : arg)
    {
        if (c == L'\\')
        {
            ++backslashes;
            continue;
        }
        out.append(c == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
        backslashes = 0;
        out += c;
    }
    out.append(backslashes * 2, L'\\');
    out += L'"';
    return out;
}

// `argv` is UTF-8, see utf8_arguments()
static int
spawn_detached_child(int argc, char *argv[])
{
    const std::wstring exe = get_self_executable_path();
    if (exe.empty())
        return 1;

    // Windows requires a single string for arguments, not an array
    std::wstring commandLine = quoted_argument(exe) + L" --foreground";

    for (int i = 1; i < argc; ++i)
    {
        if (std::string_view(argv[i]) == "--foreground")
            continue;

        commandLine += L' ';
        commandLine
            += quoted_argument(QString::fromUtf8(argv[i]).toStdWString());
    }

    STARTUPINFOW si        = {sizeof(si)};
    PROCESS_INFORMATION pi = {0};

    // DETACHED_PROCESS: Disconnects from the parent console (Windows equivalent
    // of detaching stdio) CREATE_BREAKAWAY_FROM_JOB: Ensures the child isn't
    // killed if the parent is in a job
    DWORD flags
        = DETACHED_PROCESS | CREATE_BREAKAWAY_FROM_JOB | CREATE_NO_WINDOW;

    BOOL success = CreateProcessW(
        exe.c_str(),     // Application Name
        &commandLine[0], // Command Line (must be modifiable buffer)
        NULL,            // Process Attributes
        NULL,            // Thread Attributes
        FALSE,           // Inherit Handles
        flags,           // Creation Flags
        NULL,            // Environment
        NULL,            // Current Directory
        &si,             // Startup Info
        &pi              // Process Information
    );

    if (success)
    {
        // We don't need to communicate with the child, so close these handles
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return 0; // Parent exits/continues
    }

    return 1; // Failed to spawn
}
#endif

void
init_args(argparse::ArgumentParser &program)
{
    program.add_argument("--about")
        .help("Show about dialog")
        .default_value(false)
        .implicit_value(true);

    auto &config_group = program.add_mutually_exclusive_group();

    config_group.add_argument("-c", "--config")
        .help("Path to a config.toml or init.lua file, selected by "
              "extension. Only that file is loaded — a .toml path loads "
              "just that config (compiled-in defaults otherwise, no "
              "init.lua), a .lua path loads just that script (no "
              "config.toml)")
        .nargs(1)
        .metavar("CONFIG_PATH");

    config_group.add_argument("--no-config")
        .help("Start with the default configuration: load neither "
              "config.toml nor init.lua")
        .flag();

    program.add_argument("--command")
        .help(
            "Execute one or more valid lektra command (see `--list-commands`) "
            "on startup (separate multiple commands with ';')")
        .default_value(std::string{})
        .metavar("COMMAND(s)");

    program.add_argument("--foreground")
        .help("Run in the foreground (do not detach from the terminal)")
        .default_value(false)
        .implicit_value(true);

    program.add_argument("--hsplit")
        .help("Open file(s) in horizontal split (one above the other)")
        .flag();

    program.add_argument("--layout")
        .help("Set initial layout (single, vertical, horizontal, book, grid)")
        .default_value(std::string{"vertical"})
        .metavar("LAYOUT");

    program.add_argument("--list-commands")
        .help("List available commands and exit")
        .flag();

    program.add_argument("-p", "--page")
        .help("Page number to go to")
        .scan<'i', int>()
        .default_value(-1)
        .metavar("PAGE_NUMBER");

    program.add_argument("-s", "--session")
        .help("Load a session")
        .nargs(1)
        .metavar("SESSION_NAME");

#ifdef WITH_SYNCTEX
    program.add_argument("--synctex-forward")
        .help(
            "Format: "
            "--synctex-forward={pdf-file-path}#{src-file-path}:{line}:{column}")
        .default_value(std::string{})
        .metavar("SYNCTEX_FORMAT");
#endif

    program.add_argument("--sync-views")
        .help("Sync zoom and scroll of all views of the tab once the files "
              "are open (for use with --vsplit or --hsplit)")
        .flag();

    program.add_argument("--tutorial")
        .help("Start with the tutorial file open")
        .flag();

    program.add_argument("--single-instance")
        .help("Force single-instance mode for this invocation")
        .flag();

    program.add_argument("--socket")
        .help("Listen on the given socket path (overrides the default IPC "
              "socket)")
        .default_value(std::string{})
        .metavar("SOCKET_PATH");

    program.add_argument("--vsplit")
        .help("Open file(s) in vertical split (side by side)")
        .flag();

    program.add_argument("-n", "--new-window")
        .help("Open in a separate window, even if single-instance mode is on")
        .flag();

    program.add_argument("--crash-reporter")
        .help("Internal: show crash reporter dialog for the given log file")
        .default_value(std::string{})
        .metavar("LOG_PATH");

    program.add_argument("files").remaining().metavar("FILE_PATH(s)")
        .help("Files to open; - reads a document from stdin");
}

#ifdef _WIN32
// Lektra is a GUI-subsystem program, so it has no console of its own. When it
// is started from a terminal, attach to that terminal so --help, --version,
// --list-commands and error messages are visible, as on Linux. Streams that
// were already redirected (to a file or a pipe) are left alone.
static void
attach_parent_console()
{
    if (!AttachConsole(ATTACH_PARENT_PROCESS))
        return;

    if (!_isatty(_fileno(stdout)))
        freopen("CONOUT$", "w", stdout);
    if (!_isatty(_fileno(stderr)))
        freopen("CONOUT$", "w", stderr);
    if (!_isatty(_fileno(stdin)))
        freopen("CONIN$", "r", stdin);
}
#endif

int
main(int argc, char *argv[])
{
#ifdef __GLIBC__
    // Give the memory of page pictures and decoded images back to the system
    // when it is freed. By default glibc raises this limit as large blocks are
    // freed, and then keeps hundreds of MB of them.
    if (!std::getenv("MALLOC_MMAP_THRESHOLD_"))
        mallopt(M_MMAP_THRESHOLD, 256 * 1024);
#endif

#ifdef _WIN32
    attach_parent_console();

    // Used for everything but QApplication, which reads the wide command line
    // itself as long as it is given the original argv.
    static std::vector<std::string> utf8Args = utf8_arguments(argc, argv);
    static std::vector<char *> utf8Argv;
    for (std::string &arg : utf8Args)
        utf8Argv.push_back(arg.data());
    utf8Argv.push_back(nullptr);
    const int argCount = static_cast<int>(utf8Args.size());
    char **args        = utf8Argv.data();
#else
    const int argCount = argc;
    char **args        = argv;
#endif

    // `lektra -`: save stdin to a file now, while the pipe is still there (the
    // detached process has none), and carry on with that file's path
    static std::string stdinPath;
    for (int i = 1; i < argCount; ++i)
    {
        if (std::string_view(args[i]) != "-")
            continue;

        if (stdinPath.empty())
        {
            QString error;
            const QString path = StdinFile::spool(error);
#ifdef _WIN32
            stdinPath = path.toStdString();
#else
            stdinPath = path.toLocal8Bit().toStdString();
#endif
            if (stdinPath.empty())
            {
                fprintf(stderr, "lektra: %s\n", qPrintable(error));
                return 1;
            }
        }
        args[i] = stdinPath.data();
    }

    argparse::ArgumentParser program("lektra", APP_VERSION,
                                     argparse::default_arguments::all);
    init_args(program);
    try
    {
        program.parse_args(argCount, args);
    }
    catch (const std::exception &e)
    {
        fprintf(stderr, "%s\n", e.what());
        return 1;
    }

    // Crash reporter mode: launched by the crash handler — show the dialog and
    // exit. Must be checked before the detach logic so the reporter process
    // isn't re-forked.
    if (program.is_used("--crash-reporter"))
    {
        const QString logPath = QString::fromStdString(
            program.get<std::string>("--crash-reporter"));
        QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
            Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
        QApplication app(argc, argv);
#ifdef _WIN32
        app.setWindowIcon(QIcon(":/resources/lektra.ico"));
#else
        app.setWindowIcon(QIcon(":/resources/png/lektra.png"));
#endif
        CrashReporterDialog dlg(logPath);
        dlg.exec();
        return 0;
    }

    // Zed-style behavior: by default, detach from the terminal so the shell
    // returns immediately. Use --foreground to disable this (useful for
    // debugging/logging).
    bool foreground   = program.is_used("--foreground");
    bool listCommands = program.is_used("--list-commands");
    bool showVersion  = program.is_used("version");

    if (!(foreground || listCommands || showVersion))
        return spawn_detached_child(argCount, args);

    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);

    QSurfaceFormat fmt;
    fmt.setDepthBufferSize(24);
    fmt.setStencilBufferSize(8);
    QSurfaceFormat::setDefaultFormat(fmt);

    QApplication app(argc, argv);

#ifdef _WIN32
    app.setWindowIcon(QIcon(":/resources/lektra.ico"));
#else
    app.setWindowIcon(QIcon(":/resources/png/lektra.png"));
#endif

    // Load correct localization file
    QTranslator *translator = new QTranslator(&app);

    QLocale locale = QLocale::system();

    const QStringList searchPaths
        = {QCoreApplication::applicationDirPath() + "/translations",
           QString("%1/share/lektra/translations").arg(APP_INSTALL_PREFIX)};

    bool loaded = false;

    for (const QString &path : searchPaths)
    {
        if (translator->load(locale, "lektra", ".", path))
        {
            loaded = true;
            break;
        }
    }

    if (loaded)
    {
        app.installTranslator(translator);
        qDebug() << "Loaded language: " << translator->language();
    }
    else
    {
        delete translator;
    }

    CrashHandler::install();

    Lektra d;
    d.Read_args_parser(program);

    if (listCommands || showVersion)
        return 0;

    return app.exec();
}
