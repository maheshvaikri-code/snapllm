#include "snapllm/daemon_manager.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <libproc.h>
#include <mach-o/dyld.h>
#endif
#endif

namespace fs = std::filesystem;
namespace snapllm {
namespace {
fs::path state_dir() {
#ifdef _WIN32
    const char* appdata = std::getenv("LOCALAPPDATA");
    return appdata ? fs::path(appdata) / "SnapLLM" : fs::temp_directory_path() / "SnapLLM";
#else
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    if (runtime) return fs::path(runtime) / "snapllm";
    const char* home = std::getenv("HOME");
    return home ? fs::path(home) / ".local" / "state" / "snapllm" : fs::temp_directory_path() / "snapllm";
#endif
}
// The running daemon locks its file. The system ends the lock with the process, also after a crash. The
// number in a file that is left behind may belong to any other program by now.
constexpr const char* kLocked = "locked";
constexpr const char* kReady = "ready";
#ifdef _WIN32
constexpr unsigned long long kLargestPid = 0xFFFFFFFF;
#else
constexpr unsigned long long kLargestPid = 0x7FFFFFFF;
#endif

/// For files of versions up to 1.18.1, which did not lock them.
bool is_snapllm(unsigned long pid) {
    std::string program;
#ifdef _WIN32
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    char name[MAX_PATH * 4];
    DWORD length = sizeof(name);
    if (QueryFullProcessImageNameA(process, 0, name, &length)) program.assign(name, length);
    CloseHandle(process);
#elif defined(__APPLE__)
    char name[PROC_PIDPATHINFO_MAXSIZE];
    const int length = proc_pidpath(static_cast<int>(pid), name, sizeof(name));
    if (length > 0) program.assign(name, static_cast<size_t>(length));
#else
    std::error_code error;
    program = fs::read_symlink("/proc/" + std::to_string(pid) + "/exe", error).string();
#endif
    program = fs::path(program).filename().string();
    std::transform(program.begin(), program.end(), program.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return program.find("snapllm") != std::string::npos;
}

/// True if a process has the lock.
bool is_locked() {
#ifdef _WIN32
    HANDLE file = CreateFileW(fs::path(daemon_pid_path()).c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(file);
    return false;
#else
    const int file = open(daemon_pid_path().c_str(), O_RDWR | O_CLOEXEC);
    if (file < 0) return false;
    struct flock lock{};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    const bool locked = fcntl(file, F_GETLK, &lock) == 0 && lock.l_type != F_UNLCK;
    close(file);
    return locked;
#endif
}

/// The process number of the running daemon, or 0.
unsigned long running_pid() {
    const bool locked = is_locked();
    std::ifstream in(daemon_pid_path());
    std::string number, kind;
    in >> number >> kind;
    // Never 0 or a negative one: a signal to those reaches many processes
    if (number.empty() || number.size() > 10 || number.find_first_not_of("0123456789") != std::string::npos) return 0;
    const unsigned long long value = std::stoull(number);
    if (value <= 1 || value > kLargestPid) return 0;
    const auto pid = static_cast<unsigned long>(value);
    if (kind == kLocked) return locked ? pid : 0;
    return is_snapllm(pid) ? pid : 0;
}

bool is_ready() {
    std::ifstream in(daemon_pid_path());
    std::string number, kind, state;
    in >> number >> kind >> state;
    return state == kReady;
}
}

std::string program_path() {
#ifdef _WIN32
    char buffer[32768];
    const DWORD length = GetModuleFileNameA(nullptr, buffer, sizeof(buffer));
    return length < sizeof(buffer) ? std::string(buffer, length) : std::string();
#else
    std::string path = "/proc/self/exe";
#ifdef __APPLE__
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    path.assign(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) return {};
    path.resize(std::strlen(path.c_str()));
#endif
    std::error_code error;
    const fs::path real = fs::canonical(path, error);
    return error ? path : real.string();   // It may have been replaced by a newer one
#endif
}

std::string windows_quoted(const std::string& argument) {
    std::string result = "\"";
    size_t backslashes = 0;
    for (const char c : argument) {
        if (c == '\\') {
            ++backslashes;
            continue;
        }
        // Before a quote, each backslash counts only half
        result.append(c == '"' ? backslashes * 2 + 1 : backslashes, '\\');
        backslashes = 0;
        result += c;
    }
    return result.append(backslashes * 2, '\\') + "\"";
}

std::string daemon_pid_path() {
    return (state_dir() / "snapllm.pid").string();
}

bool daemon_start(const std::string& executable, const std::vector<std::string>& args,
                  std::string& error) {
    if (running_pid() != 0) { error = "SnapLLM daemon is already running"; return false; }
    std::error_code ec;
    fs::create_directories(state_dir(), ec);
    if (ec) { error = "Cannot create daemon state directory: " + ec.message(); return false; }
#ifdef _WIN32
    std::string command = windows_quoted(executable);
    for (const auto& arg : args) command += " " + windows_quoted(arg);
    STARTUPINFOA startup{}; startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessA(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr, &startup, &process)) {
        error = "CreateProcess failed: " + std::to_string(GetLastError()); return false;
    }
    CloseHandle(process.hThread);
    const unsigned long child = process.dwProcessId;
    const auto ended = [&] { return WaitForSingleObject(process.hProcess, 0) == WAIT_OBJECT_0; };
#else
    const pid_t child = fork();
    if (child < 0) { error = std::strerror(errno); return false; }
    if (child == 0) {
        if (setsid() < 0) _exit(127);
        int null_fd = open("/dev/null", O_RDWR);
        if (null_fd >= 0) { dup2(null_fd, STDIN_FILENO); dup2(null_fd, STDOUT_FILENO); dup2(null_fd, STDERR_FILENO); close(null_fd); }
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(executable.c_str()));
        for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
        argv.push_back(nullptr);
        execv(executable.c_str(), argv.data());
        _exit(127);
    }
    const auto ended = [&] { return waitpid(child, nullptr, WNOHANG) == child; };
#endif
    // Nobody sees what it writes, so at least tell when it does not begin. Another command may have started one, too.
    const auto ready = [&] { return is_ready() && running_pid() == static_cast<unsigned long>(child); };
    bool failed = false, started = ready();
    for (int i = 0; i < 600 && !failed && !started; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        failed = ended();
        started = !failed && ready();
    }
#ifdef _WIN32
    CloseHandle(process.hProcess);
#endif
    if (failed) error = "SnapLLM ended at once. Use --server instead of --daemon to see why.";
    else if (!started) error = "SnapLLM is still starting after 30 seconds. Look again with --daemon-status.";
    return started;
}

bool daemon_stop(std::string& error) {
    const unsigned long pid = running_pid();
    if (pid == 0) { error = "SnapLLM daemon is not running"; return false; }
#ifdef _WIN32
    HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    const bool ok = process && TerminateProcess(process, 0) != 0;
    if (process) CloseHandle(process);
#else
    const bool ok = kill(static_cast<pid_t>(pid), SIGTERM) == 0;
#endif
    if (!ok) { error = "Failed to stop SnapLLM daemon"; return false; }
    return true;
}

bool daemon_status(std::string& status) {
    const unsigned long pid = running_pid();
    status = pid == 0 ? "stopped" : "running (pid " + std::to_string(pid) + ")";
    return pid != 0;
}

DaemonChildGuard::DaemonChildGuard() {
    std::error_code ec; fs::create_directories(state_dir(), ec);
    const std::string content = std::to_string(
#ifdef _WIN32
        GetCurrentProcessId()
#else
        getpid()
#endif
        ) + "\n";
#ifdef _WIN32
    // Others can read it, but not write. Somebody who looks at the lock has it for a moment.
    for (int i = 0; i < 20; ++i) {
        file_ = CreateFileW(fs::path(daemon_pid_path()).c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (file_ != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    if (file_ == INVALID_HANDLE_VALUE) {
        file_ = nullptr;
        if (is_locked()) throw std::runtime_error("SnapLLM daemon is already running");
        return;  // It works without the file, but --daemon-stop does not find it
    }
    const std::string text = content + kLocked + "\n";
    DWORD written = 0;
    WriteFile(file_, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
#else
    const std::string path = daemon_pid_path();
    while (true) {
        file_ = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (file_ < 0) return;  // It works without the file, but --daemon-stop does not find it
        struct flock lock{};
        lock.l_type = F_WRLCK;
        lock.l_whence = SEEK_SET;
        const bool locked = fcntl(file_, F_SETLK, &lock) == 0;
        if (!locked && (errno == EACCES || errno == EAGAIN)) {
            close(file_);
            throw std::runtime_error("SnapLLM daemon is already running");
        }
        struct stat mine{}, there{};
        if (fstat(file_, &mine) != 0 || stat(path.c_str(), &there) != 0 || mine.st_ino != there.st_ino) {
            close(file_);  // The one before has just removed it
            continue;
        }
        const std::string text = content + (locked ? kLocked : "unlocked") + "\n";
        if (ftruncate(file_, 0) != 0 || write(file_, text.data(), text.size()) != static_cast<ssize_t>(text.size())) {
            std::fprintf(stderr, "[Server] The process number could not be saved\n");
        }
        return;
    }
#endif
}

void DaemonChildGuard::ready() {
    const std::string text = std::string(kReady) + "\n";
#ifdef _WIN32
    DWORD written = 0;
    if (file_) WriteFile(file_, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
#else
    if (file_ >= 0 && write(file_, text.data(), text.size()) < 0) std::fprintf(stderr, "[Server] The process file could not be written\n");
#endif
}

DaemonChildGuard::~DaemonChildGuard() {
    std::error_code ec;
#ifdef _WIN32
    if (!file_) return;
    CloseHandle(file_);
    fs::remove(daemon_pid_path(), ec);
#else
    if (file_ < 0) return;
    fs::remove(daemon_pid_path(), ec);  // Before the lock ends, or it could be the file of the next one
    close(file_);
#endif
}
} // namespace snapllm
