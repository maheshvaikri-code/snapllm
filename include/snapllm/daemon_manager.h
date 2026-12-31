#pragma once

#include <string>
#include <vector>

namespace snapllm {

/// The file of this program. Empty if the system does not say.
std::string program_path();
/// An argument for a command line of Windows, so that the program gets exactly this text.
std::string windows_quoted(const std::string& argument);

std::string daemon_pid_path();
bool daemon_start(const std::string& executable, const std::vector<std::string>& args,
                  std::string& error);
bool daemon_stop(std::string& error);
bool daemon_status(std::string& status);

/// Marks this process as the daemon. Throws if there is one already.
class DaemonChildGuard {
public:
    DaemonChildGuard();
    ~DaemonChildGuard();
    /// Tells the command that started the daemon that nothing is wrong with its settings.
    void ready();
    DaemonChildGuard(const DaemonChildGuard&) = delete;
    DaemonChildGuard& operator=(const DaemonChildGuard&) = delete;

private:
#ifdef _WIN32
    void* file_ = nullptr;
#else
    int file_ = -1;
#endif
};

} // namespace snapllm
