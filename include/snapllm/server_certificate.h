/**
 * @file server_certificate.h
 * @brief The certificate with which SnapLLM answers https:// requests itself
 *
 * The files are read again while the server runs, so a renewed certificate needs no restart.
 * Needs a build with SNAPLLM_HTTPS.
 */

#pragma once

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace httplib {
class Server;
}

namespace snapllm {

class ServerCertificate {
public:
    struct State {
        int64_t starts_at = 0;                  ///< Unix time
        int64_t ends_at = 0;
        std::vector<std::string> names;         ///< Host names and addresses it is for
        std::string problem;                    ///< Why the files on disk are not used, or empty
    };

    /// Throws std::invalid_argument with the reason if they cannot be used.
    ServerCertificate(std::filesystem::path certificate, std::filesystem::path key);
    ~ServerCertificate();
    ServerCertificate(const ServerCertificate&) = delete;
    ServerCertificate& operator=(const ServerCertificate&) = delete;

    /// A server that uses the certificate at the time of each new connection. This object must outlive it.
    std::unique_ptr<httplib::Server> make_server();
    /// Looks every few seconds whether the files have changed.
    void watch();
    State state() const;
    /// Whether it is for this host name or address, as it is in an address, with or without a port.
    bool covers(std::string host) const;
    /// Throws std::invalid_argument if the server could not start again with the files as they are now.
    void check_files() const;

private:
    struct Loaded;
    /// Nothing if they are as before.
    std::shared_ptr<const Loaded> read(bool always) const;
    void look_again();

    std::filesystem::path certificate_path_;
    std::filesystem::path key_path_;
    mutable std::mutex mutex_;
    std::shared_ptr<const Loaded> loaded_;
    std::string problem_;
    std::string last_failure_;                  ///< Of the last look. The files may be written one after the other
    bool stopping_ = false;
    std::condition_variable wake_;
    std::thread thread_;
};

}  // namespace snapllm
