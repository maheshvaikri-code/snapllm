/**
 * @file tool_servers.h
 * @brief Servers whose tools models can use, over the Model Context Protocol
 *
 * An admin allows each tool with the description it has at that time. This description is
 * saved and shown to models. If the server changes it later, the tool pauses until an
 * admin allows it again, because a description can also give a model instructions.
 */

#pragma once

#include "snapllm/outgoing_posts.h"
#include "snapllm/tool_servers_file.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace snapllm {

class ToolServers {
public:
    enum class State { Unknown, Online, Offline };
    struct Shown {
        enum class State { New, Allowed, Changed, Missing, Unusable };
        mcp::Tool tool;                 ///< As the server describes it now
        std::optional<mcp::Tool> allowed;  ///< If that differs
        State state = State::New;
        std::string problem;
        std::string fingerprint;        ///< Of what the server says now
    };
    struct Entry {
        ToolServer server;
        State state = State::Unknown;
        std::string error;
        std::vector<Shown> tools;
    };
    /// A tool that a model can use.
    struct Usable {
        std::string name;               ///< For models
        std::string server;
        std::string url;                ///< Of the server
        bool internet = false;
        mcp::Tool tool;
    };
    struct Outcome {
        nlohmann::json result;          ///< See mcp::clean_result
        std::string error;              ///< Why the tool was not used, or empty
        int status = 502;
    };

    ToolServers(std::filesystem::path path, encryption::SecretBox& secrets);

    /// Like RemoteServers::save. With another address, all tools have to be allowed again.
    bool save(ToolServer server, const std::optional<std::string>& api_key, const std::string& previous_name, std::string& error);
    /// Returns false and sets no error if there is no such server.
    bool remove(const std::string& name, std::string& error);
    /// `allow` has fingerprints by name, so that nobody allows something else than what they saw.
    bool choose(const std::string& name, const std::map<std::string, std::string>& allow,
                const std::vector<std::string>& forbid, std::string& error);
    /// Asks the server for its tools now. Returns false if there is no such server.
    bool check(const std::string& name);

    std::vector<Entry> list() const;
    std::vector<Usable> usable() const;
    std::optional<Usable> find(const std::string& shown_name) const;
    /// `owner` is the API key of the request. Each one has its own session with the server.
    /// `wanted` says whether somebody still waits for the result.
    Outcome call(const Usable& tool, const nlohmann::json& arguments, const std::string& owner,
                 const std::function<bool()>& wanted);
    /// Ends calls that are running, and begins no new ones. Does not wait.
    void cancel() { posts_.cancel(); }

private:
    using Clock = std::chrono::steady_clock;
    struct Session {
        std::string id;                 ///< Empty if the server does not use any
        std::string version;            ///< Of the protocol
        Clock::time_point used;
    };
    struct Slot {
        ToolServer server;
        uint64_t revision = 0;          ///< Changes when the server is edited
        State state = State::Unknown;
        std::string error;
        std::vector<mcp::OfferedTool> offered;
        Clock::time_point checked{};
        std::string version;            ///< Of the protocol for new sessions. Empty if not known yet
        bool refreshing = false;        ///< Its tools are asked for now
        std::map<std::string, Session> sessions;
    };
    struct Answer {
        nlohmann::json result;
        std::string error;
        int status = 502;
        bool from_tool = false;         ///< The server answered that it did not work
    };

    /// Sends one message. Without `reply` it is a notification.
    OutgoingPosts::Reply post(const ToolServer& server, const nlohmann::json& message, const std::string& version,
                              const std::string& session, Clock::time_point end, std::optional<nlohmann::json>& reply);
    /// Finds out the version and greets the server, if that is needed.
    bool prepare(const ToolServer& server, uint64_t revision, const std::string& owner, std::string& version,
                 std::string& session, Clock::time_point end, Answer& answer);
    Answer ask(const ToolServer& server, uint64_t revision, const std::string& owner, const std::string& method,
               const nlohmann::json& params, Clock::time_point end);
    void refresh(const ToolServer& server, uint64_t revision);
    bool write(std::vector<Slot> slots, std::string& error);
    Slot* find_slot(uint64_t revision);
    /// What is needed to talk to a server, without the tools that are allowed, which can be long.
    static ToolServer connection(const Slot& slot);
    /// Whether the server still offers what the admin allowed.
    static bool in_use(const Slot& slot, const mcp::Tool& allowed);
    static Usable usable_tool(const Slot& slot, const mcp::Tool& allowed);

    std::filesystem::path path_;
    encryption::SecretBox& secrets_;
    mutable std::mutex mutex_;
    std::condition_variable refreshed_;
    std::vector<Slot> slots_;
    uint64_t next_revision_ = 1;
    std::string problem_;               ///< Why the file could not be read. It is then not overwritten
    OutgoingPosts posts_;
};

}  // namespace snapllm
