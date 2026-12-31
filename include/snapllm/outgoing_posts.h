/**
 * @file outgoing_posts.h
 * @brief Sends JSON to addresses that an admin has entered, for example webhooks
 *
 * It connects to the address that was checked, does not follow redirects, and can be ended early.
 */

#pragma once

#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace snapllm {

class OutgoingPosts {
public:
    using Headers = std::vector<std::pair<std::string, std::string>>;
    struct Reply {
        int status = 0;                 ///< 0 if there was no answer
        std::string server;             ///< Name of the server
        std::string problem;            ///< Why nothing was sent or answered
        bool try_again = false;         ///< With no answer: it may work later
        int retry_after = 0;            ///< Seconds that the server asks for
        std::string body;               ///< As much as was asked for
        bool complete = false;          ///< The body is whole, or `enough` said so
        std::string content_type;
        std::string session;            ///< Mcp-Session-Id
    };
    struct Options {
        size_t keep_bytes = 0;          ///< Of the body. 0: it is not read
        std::chrono::milliseconds longest{15000};
        bool internet = true;           ///< Otherwise only addresses in this network
        /// Gets the body so far. Returns true to end the request, since the rest is not needed.
        std::function<bool(const std::string& body)> enough{};
        std::string method = "POST";
        std::string content_type = "application/json";
    };

    Reply post(const std::string& url, const Headers& headers, const std::string& body, size_t keep_bytes = 0,
               std::chrono::seconds longest = std::chrono::seconds(15));
    Reply post(const std::string& url, const Headers& headers, const std::string& body, const Options& options);
    /// Ends the requests that are sent now, and begins no new ones. Does not wait.
    void cancel();
    /// As `cancel`, but waits until they have ended.
    void stop();

private:
    struct Sender;

    std::mutex mutex_;
    std::vector<Sender*> senders_;
    bool stopped_ = false;
};

}  // namespace snapllm
