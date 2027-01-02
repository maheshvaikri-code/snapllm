/**
 * @file model_downloads.h
 * @brief Downloads models from Hugging Face into the models folder, one after the other
 *
 * A file gets its name only after its checksum was right. Until then it ends in ".part", and a download
 * that was interrupted goes on from there, also after a restart.
 */

#pragma once

#include "hub_account.h"
#include "model_hub.h"
#include "outgoing_posts.h"

#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace snapllm {

class ModelDownloads {
public:
    enum class State { Waiting, Loading, Checking, Done, Failed };
    struct Shown {
        std::string id;
        std::string repository;
        std::string file;              ///< Path of the first file in the repository
        std::string path;              ///< Where it is, or will be, on this computer
        State state = State::Waiting;
        uint64_t size = 0;
        uint64_t received = 0;
        uint64_t per_second = 0;
        std::string problem;
    };
    struct Failure {
        int status = 0;                ///< For the client. 0: it worked
        std::string message;
    };

    /// `address` is Hugging Face or a copy of it in the own network.
    ModelDownloads(std::filesystem::path saved, std::string address, hub::Account& account);
    ~ModelDownloads();
    void start();
    /// Ends requests, so that `stop` is quick. Files that are not complete stay, to go on later.
    void cancel();
    void stop();

    Failure search(const std::string& query, std::vector<hub::Found>& found);
    Failure look(const std::string& repository, hub::Repository& result);
    /// Looks the file up again, so that size and checksum do not come from the client.
    Failure add(const std::string& repository, const std::string& file, const std::filesystem::path& folder, Shown& added);
    /// Asks Hugging Face whose token it is, and keeps it for models with conditions.
    Failure save_token(const std::string& token);
    /// Cancels a download and deletes what it has so far. One that is done is only taken off the list.
    bool remove(const std::string& id, Shown& removed);
    std::vector<Shown> list() const;

    /// Why nothing can be saved in a folder, or an empty text.
    static std::string folder_problem(const std::filesystem::path& folder);

private:
    struct Entry;

    Failure ask(const std::string& path, std::string& reply);
    /// Whether the account may have a file of a model with conditions.
    Failure check_access(const hub::Repository& repository, const hub::File& file);
    void work();
    std::string load(Entry& entry);
    std::string load_file(Entry& entry, const hub::File& file);
    std::string receive(Entry& entry, const hub::File& file, const std::filesystem::path& part);
    std::string check_file(Entry& entry, const hub::File& file, const std::filesystem::path& path);
    bool given_up(const Entry& entry) const;
    bool pause(const Entry& entry, int seconds);
    void count(Entry& entry, uint64_t bytes);
    Shown shown(const Entry& entry) const;
    void save() const;                 ///< With the mutex
    void read();

    const std::filesystem::path saved_;
    const std::string address_;
    hub::Account& account_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<std::shared_ptr<Entry>> entries_;
    bool stopping_ = false;
    std::shared_ptr<OutgoingPosts> questions_ = std::make_shared<OutgoingPosts>();
    std::thread thread_;
};

}  // namespace snapllm
