#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/outgoing_posts.h"

#include "snapllm/alert_rules.h"
#include "snapllm/remote_address.h"
#include "trusted_certificates.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <optional>
#include <system_error>
#include <thread>

namespace snapllm {
namespace {

constexpr auto kLongestLookup = std::chrono::seconds(5);

/// Like resolve_allowed, which can take minutes and cannot be ended early. A lookup that takes
/// too long goes on alone and is forgotten.
std::optional<std::string> resolve_soon(const ServerUrl& url, bool internet, const std::function<bool()>& stopped, std::string& error) {
    struct Lookup {
        std::mutex mutex;
        std::condition_variable done;
        bool finished = false;
        std::optional<std::string> address;
        std::string error;
    };
    static std::atomic<int> running{0};
    constexpr int kMaxRunning = 8;
    error = "The name of the server could not be looked up in time";
    if (running.fetch_add(1) >= kMaxRunning) {
        running.fetch_sub(1);
        return std::nullopt;
    }
    const auto lookup = std::make_shared<Lookup>();
    try {
        std::thread([lookup, url, internet] {
            std::string problem;
            std::optional<std::string> address;
            try {
                address = resolve_allowed(url, internet, problem);
            } catch (const std::exception& failure) {
                problem = failure.what();
            }
            running.fetch_sub(1);
            std::lock_guard<std::mutex> lock(lookup->mutex);
            lookup->address = std::move(address);
            lookup->error = std::move(problem);
            lookup->finished = true;
            lookup->done.notify_all();
        }).detach();
    } catch (const std::system_error&) {
        running.fetch_sub(1);
        return std::nullopt;
    }
    const auto end = std::chrono::steady_clock::now() + kLongestLookup;
    std::unique_lock<std::mutex> lock(lookup->mutex);
    while (!lookup->finished) {
        if (stopped() || std::chrono::steady_clock::now() >= end) return std::nullopt;
        lookup->done.wait_for(lock, std::chrono::milliseconds(100));
    }
    error = lookup->error;
    return lookup->address;
}

}  // namespace

struct OutgoingPosts::Sender {
    httplib::Client client;
    explicit Sender(const std::string& origin) : client(origin) { trust_like_this_computer(client); }
};

void OutgoingPosts::cancel() {
    std::lock_guard<std::mutex> lock(mutex_);
    stopped_ = true;
    for (auto* sender : senders_) sender->client.stop();
}

void OutgoingPosts::stop() {
    while (true) {
        cancel();  // Again, because a request that only just begins does not notice it
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (senders_.empty()) return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

OutgoingPosts::Reply OutgoingPosts::post(const std::string& url, const Headers& headers, const std::string& body,
                                         size_t keep_bytes, std::chrono::seconds longest) {
    return post(url, headers, body, Options{keep_bytes, longest, true, {}});
}

OutgoingPosts::Reply OutgoingPosts::post(const std::string& url, const Headers& headers, const std::string& body,
                                         const Options& options) {
    const size_t keep_bytes = options.keep_bytes;
    Reply reply;
    const auto address = alerts::split_address(url, reply.problem);
    const auto server = address ? parse_server_url(address->origin, reply.problem) : std::nullopt;
    if (!server) return reply;
    reply.server = server->host;
#ifndef SNAPLLM_HAS_HTTPS
    if (server->https) {
        reply.problem = "This build of SnapLLM cannot use https:// addresses";
        return reply;
    }
#endif
    // Connects to the address that was checked, and does not follow redirects
    reply.try_again = true;
    const auto ip = resolve_soon(*server, options.internet, [this] {
        std::lock_guard<std::mutex> lock(mutex_);
        return stopped_;
    }, reply.problem);
    if (!ip) return reply;

    httplib::Request request;
    request.method = "POST";
    request.path = address->path;
    request.body = body;
    for (const auto& [name, value] : headers) request.set_header(name, value);
    request.set_header("Content-Type", "application/json");
    request.set_header("User-Agent", "SnapLLM");
    request.response_handler = [&](const httplib::Response& response) {
        reply.status = response.status;
        reply.content_type = response.get_header_value("Content-Type");
        reply.session = response.get_header_value("Mcp-Session-Id");
        const std::string wait = response.get_header_value("Retry-After");
        if (!wait.empty() && wait.size() <= 6 && std::all_of(wait.begin(), wait.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            reply.retry_after = std::stoi(wait);
        }
        return keep_bytes > 0;  // Otherwise the rest of the answer is not needed, however long it is
    };
    const auto end = std::chrono::steady_clock::now() + options.longest;
    request.content_receiver = [&](const char* data, size_t length, size_t, size_t) {
        // The library looks at the clock only when it has to wait for more
        if (std::chrono::steady_clock::now() >= end) return false;
        reply.body.append(data, std::min(length, keep_bytes - reply.body.size()));
        if (options.enough && options.enough(reply.body)) {
            reply.complete = true;
            return false;
        }
        return reply.body.size() < keep_bytes;
    };

    Sender sender(server->origin());
    sender.client.set_direct_hostname_addr_map({{server->host, *ip}});
    sender.client.set_follow_location(false);
    sender.client.set_path_encode(false);                   // The address stays exactly as it was entered
    sender.client.set_connection_timeout(std::min(std::chrono::milliseconds(5000), options.longest));
    sender.client.set_read_timeout(std::max(std::chrono::milliseconds(10000), options.longest));
    sender.client.set_write_timeout(10);
    sender.client.set_max_timeout(options.longest);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_) {
            reply.problem = "The server is stopping";
            return reply;
        }
        senders_.push_back(&sender);
    }
    struct Registered {                                     // Also if something throws
        OutgoingPosts& owner;
        Sender* sender;
        ~Registered() {
            std::lock_guard<std::mutex> lock(owner.mutex_);
            owner.senders_.erase(std::find(owner.senders_.begin(), owner.senders_.end(), sender));
        }
    } registered{*this, &sender};
    request.start_time_ = std::chrono::steady_clock::now();  // The library needs it for the longest time
    const auto result = sender.client.send(request);
    reply.complete = reply.complete || static_cast<bool>(result);
    if (reply.status == 0) {
        reply.problem = std::chrono::steady_clock::now() >= end ? server->host + " did not answer in time"
                                                               : "No connection to " + server->host + ": " + httplib::to_string(result.error());
    } else {
        reply.problem.clear();
    }
    return reply;
}

}  // namespace snapllm
