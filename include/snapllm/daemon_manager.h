#pragma once

#include <string>
#include <vector>

namespace snapllm {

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
