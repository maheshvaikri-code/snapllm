#include "snapllm/model_downloads.h"

#include "snapllm/log_line.h"
#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

extern "C" {
#include "sha256.h"
}

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace snapllm {
namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

constexpr size_t kMaxWaiting = 20;
constexpr size_t kMaxListed = 50;
constexpr size_t kMaxReplyBytes = 8 * 1024 * 1024;
constexpr size_t kMaxAddressBytes = 8192;
constexpr int kMaxRedirects = 4;
constexpr int kMaxAttempts = 6;                        ///< In a row, without any progress
constexpr uint64_t kProgress = 1024 * 1024;
constexpr uint64_t kSpareBytes = 1024 * 1024 * 1024;   ///< What stays free on the disk

std::string dump(const json& content) { return content.dump(2, ' ', false, json::error_handler_t::replace); }

std::string in_gigabytes(uint64_t bytes) {
    char text[40];
    std::snprintf(text, sizeof(text), "%.1f GB", static_cast<double>(bytes) / 1e9);
    return text;
}

/// A new version of a file does not go on with the beginning of the old one.
fs::path part_of(const fs::path& folder, const hub::File& file) {
    return folder / (file.name() + "." + file.sha256.substr(0, 12) + ".part");
}

/// So that a file with its final name is whole also after a power failure.
bool write_through(const fs::path& path) {
#ifdef _WIN32
    const HANDLE file = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const bool written = ::FlushFileBuffers(file) != 0;
    return ::CloseHandle(file) != 0 && written;
#else
    const int file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (file < 0) return false;
    const bool written = ::fsync(file) == 0;
    return ::close(file) == 0 && written;
#endif
}

class Checksum {
public:
    Checksum() { sha256_init(&state_); }
    void add(const char* data, size_t length) { sha256_update(&state_, reinterpret_cast<const unsigned char*>(data), length); }
    std::string text() {
        unsigned char digest[SHA256_DIGEST_SIZE]{};
        sha256_final(&state_, digest);
        std::string result;
        for (const unsigned char byte : digest) {
            result += "0123456789abcdef"[byte >> 4];
            result += "0123456789abcdef"[byte & 15];
        }
        return result;
    }

private:
    sha256_t state_{};
};

/// Why Hugging Face does not send a file of a model with conditions
std::string refusal(int status, const std::string& repository) {
    const std::string page = "https://huggingface.co/" + repository;
    if (status == 0) return "The makers of this model want you to accept their conditions first. Do that on " + page +
                            ". Then an admin has to save a Hugging Face token under Server Settings";
    if (status == 401) return "Hugging Face does not accept the saved token any more. An admin can save a new one under Server Settings";
    return "The Hugging Face account of this server may not download this model. Accept the conditions on " + page +
           " with that account. Some makers look at each request, which can take days. A token with chosen rights also needs the right to read public gated repositories";
}

}  // namespace

struct ModelDownloads::Entry {
    std::string id;
    std::string repository;
    std::string commit;
    bool gated = false;                ///< Needs the token
    std::vector<hub::File> files;
    fs::path folder;
    State state = State::Waiting;
    std::string problem;
    std::atomic<bool> removed{false};
    std::atomic<uint64_t> received{0}, per_second{0};
    Clock::time_point since{};         ///< Of the speed
    uint64_t at_since = 0;
    std::shared_ptr<OutgoingPosts> posts = std::make_shared<OutgoingPosts>();

    uint64_t size() const {
        uint64_t all = 0;
        for (const auto& file : files) all += file.size;
        return all;
    }
    void delete_parts() const {
        std::error_code ignored;
        for (const auto& file : files) fs::remove(part_of(folder, file), ignored);
    }
};

ModelDownloads::ModelDownloads(fs::path saved, std::string address, hub::Account& account)
    : saved_(std::move(saved)), address_(std::move(address)), account_(account) { read(); }

ModelDownloads::~ModelDownloads() { stop(); }

void ModelDownloads::start() {
    if (!thread_.joinable()) thread_ = std::thread([this] { work(); });
}

void ModelDownloads::cancel() {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
    questions_->cancel();
    for (const auto& entry : entries_) entry->posts->cancel();
    changed_.notify_all();
}

void ModelDownloads::stop() {
    cancel();
    if (thread_.joinable()) thread_.join();
}

std::string ModelDownloads::folder_problem(const fs::path& folder) {
    std::error_code error;
    if (!fs::is_directory(folder, error)) return "The models folder " + folder.string() + " does not exist";
#ifdef _WIN32
    const bool writable = ::_waccess(folder.c_str(), 2) == 0;
#else
    const bool writable = ::access(folder.c_str(), W_OK | X_OK) == 0;
#endif
    return writable ? "" : "SnapLLM may not write into the models folder " + folder.string();
}

ModelDownloads::Failure ModelDownloads::ask(const std::string& path, std::string& text) {
    OutgoingPosts::Options options;
    options.method = "GET";
    options.content_type.clear();
    options.keep_bytes = kMaxReplyBytes;
    options.longest = std::chrono::seconds(20);
    options.silent = std::chrono::seconds(10);
    auto reply = questions_->post(address_ + path, {{"Accept", "application/json"}}, "", options);
    if (reply.status == 0) return {502, reply.problem};
    // Also for names that do not exist, so that nobody learns which private ones there are
    if (reply.status == 401 || reply.status == 403 || reply.status == 404) return {404, "Hugging Face has no public model with this name"};
    if (reply.status == 429) return {503, "Hugging Face gets too many requests from this network. Try again in a few minutes"};
    if (reply.status != 200 || !reply.complete) return {502, reply.server + " answered with status " + std::to_string(reply.status)};
    text = std::move(reply.body);
    return {};
}

ModelDownloads::Failure ModelDownloads::search(const std::string& query, std::vector<hub::Found>& found) {
    std::string text;
    if (auto failure = ask(hub::search_path(query), text); failure.status != 0) return failure;
    auto result = hub::read_search(text);
    if (!result) return {502, "The answer of Hugging Face could not be read"};
    found = std::move(*result);
    return {};
}

ModelDownloads::Failure ModelDownloads::look(const std::string& repository, hub::Repository& result) {
    if (!hub::is_repository_name(repository)) return {400, "'repository' must look like Qwen/Qwen3-4B-GGUF"};
    std::string text;
    if (auto failure = ask(hub::repository_path(repository), text); failure.status != 0) return failure;
    auto read = hub::read_repository(text);
    if (!read) return {502, "The answer of Hugging Face could not be read"};
    result = std::move(*read);
    return {};
}

ModelDownloads::Failure ModelDownloads::save_token(const std::string& token) {
    if (!hub::is_token(token)) return {400, "This is not a Hugging Face token. It looks like hf_..., without spaces"};
    if (!hub::is_safe_for_tokens(address_)) return {409, "The token would be sent without encryption. SNAPLLM_HUGGING_FACE_URL has to begin with https://"};
    OutgoingPosts::Options options;
    options.method = "GET";
    options.content_type.clear();
    options.keep_bytes = kMaxReplyBytes;
    options.longest = std::chrono::seconds(20);
    options.silent = std::chrono::seconds(10);
    const auto reply = questions_->post(address_ + "/api/whoami-v2", {{"Accept", "application/json"}, {"Authorization", "Bearer " + token}}, "", options);
    if (reply.status == 0) return {502, reply.problem};
    if (reply.status == 401 || reply.status == 403) return {400, "Hugging Face does not know this token. Was it copied completely, or deleted there?"};
    if (reply.status == 429) return {503, "Hugging Face gets too many requests. Try again in a few minutes"};
    hub::Account::Shown shown;
    if (reply.status != 404) {                             // Copies of Hugging Face may not know who it is
        const auto person = reply.status == 200 && reply.complete ? hub::read_person(reply.body) : std::nullopt;
        if (!person) return {502, "The answer of Hugging Face could not be read"};
        shown = {person->name, person->can_write};
    }
    const std::string problem = account_.save(token, shown);
    return problem.empty() ? Failure{} : Failure{500, problem};
}

ModelDownloads::Failure ModelDownloads::check_access(const hub::Repository& repository, const hub::File& file) {
    const std::string token = account_.token();
    if (token.empty()) return {400, refusal(0, repository.id)};
    OutgoingPosts::Options options;
    options.method = "GET";
    options.content_type.clear();
    options.longest_address = kMaxAddressBytes;
    options.longest = std::chrono::seconds(20);
    options.silent = std::chrono::seconds(10);
    // Where the file is does not matter here, so a redirect is enough
    const auto reply = questions_->post(address_ + hub::file_path(repository.id, repository.commit, file.path),
                                        {{"Range", "bytes=0-0"}, {"Authorization", "Bearer " + token}}, "", options);
    if (reply.status == 0) return {502, reply.problem};
    if (reply.status == 401 || reply.status == 403) return {409, refusal(reply.status, repository.id)};
    if (reply.status == 429) return {503, "Hugging Face gets too many requests. Try again in a few minutes"};
    if (reply.status >= 400) return {502, reply.server + " answered with status " + std::to_string(reply.status)};
    return {};
}

ModelDownloads::Failure ModelDownloads::add(const std::string& repository, const std::string& file, const fs::path& folder, Shown& added) {
    hub::Repository found;
    if (auto failure = look(repository, found); failure.status != 0) return failure;
    const auto choice = std::find_if(found.choices.begin(), found.choices.end(), [&](const auto& one) { return one.path() == file; });
    if (choice == found.choices.end()) return {404, "There is no GGUF file '" + file.substr(0, 200) + "' with a checksum in " + found.id};

    if (found.gated) {
        if (auto failure = check_access(found, choice->files.front()); failure.status != 0) return failure;
    }

    std::error_code error;
    fs::create_directories(folder, error);
    if (const std::string problem = folder_problem(folder); !problem.empty()) return {409, problem};

    auto entry = std::make_shared<Entry>();
    entry->id = "download_" + security::generate_api_key().substr(0, 16);
    entry->repository = found.id;
    entry->commit = found.commit;
    entry->gated = found.gated;
    entry->files = choice->files;
    entry->folder = folder;
    uint64_t missing = 0;
    for (const auto& one : entry->files) {
        const auto there = fs::file_size(folder / one.name(), error);
        if (!error && there != one.size) return {409, "There is already another file named " + one.name() + " in the models folder. Rename or move it first"};
        const bool whole = !error;
        const auto begun = fs::file_size(part_of(folder, one), error);
        missing += whole ? 0 : one.size - (error ? 0 : (std::min)(one.size, static_cast<uint64_t>(begun)));
    }
    const auto disk = fs::space(folder, error);
    if (!error && disk.available < missing + kSpareBytes) {
        return {409, "Not enough space: " + in_gigabytes(missing) + " are needed and 1 GB should stay free, but the disk of the models folder has " +
                     in_gigabytes(disk.available)};
    }

    std::lock_guard<std::mutex> lock(mutex_);
    size_t waiting = 0;
    for (auto at = entries_.begin(); at != entries_.end();) {
        const auto& other = *at;
        const bool open = other->state != State::Done && other->state != State::Failed;
        waiting += open;
        const bool same_name = std::any_of(other->files.begin(), other->files.end(), [&](const auto& one) {
            return other->folder == folder && std::any_of(entry->files.begin(), entry->files.end(), [&](const auto& mine) { return mine.name() == one.name(); });
        });
        if (same_name && open) return {409, other->files.front().name() + " is already being downloaded"};
        if (same_name) {                                   // This one takes its place
            for (size_t i = 0; i < other->files.size(); ++i) {
                const auto& old = other->files[i];
                const bool goes_on = std::any_of(entry->files.begin(), entry->files.end(), [&](const auto& mine) {
                    return mine.name() == old.name() && mine.sha256 == old.sha256;
                });
                if (!goes_on) fs::remove(part_of(folder, old), error);
            }
            at = entries_.erase(at);
        } else {
            ++at;
        }
    }
    if (stopping_) return {503, "The server is stopping"};
    if (waiting >= kMaxWaiting) return {429, "There are already " + std::to_string(kMaxWaiting) + " downloads. Wait until one has finished"};
    while (entries_.size() >= kMaxListed) {
        const auto done = std::find_if(entries_.begin(), entries_.end(), [](const auto& one) { return one->state == State::Done; });
        if (done == entries_.end()) return {409, "The list is full. Remove downloads that failed first"};
        entries_.erase(done);
    }
    entries_.push_back(entry);
    save();
    added = shown(*entry);
    changed_.notify_all();
    return {};
}

bool ModelDownloads::remove(const std::string& id, Shown& removed) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto at = std::find_if(entries_.begin(), entries_.end(), [&](const auto& entry) { return entry->id == id; });
    if (at == entries_.end()) return false;
    const auto entry = *at;
    removed = shown(*entry);
    entry->removed = true;
    entry->posts->cancel();
    // If it runs now, its thread deletes the files after it has closed them
    if (entry->state == State::Waiting || entry->state == State::Failed) entry->delete_parts();
    entries_.erase(at);
    save();
    changed_.notify_all();
    return true;
}

std::vector<ModelDownloads::Shown> ModelDownloads::list() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Shown> result;
    for (const auto& entry : entries_) result.push_back(shown(*entry));
    return result;
}

ModelDownloads::Shown ModelDownloads::shown(const Entry& entry) const {
    return {entry.id, entry.repository, entry.files.front().path, (entry.folder / entry.files.front().name()).string(), entry.state, entry.size(),
            entry.state == State::Done ? entry.size() : entry.received.load(), entry.state == State::Loading ? entry.per_second.load() : 0, entry.problem};
}

bool ModelDownloads::given_up(const Entry& entry) const {
    if (entry.removed) return true;
    std::lock_guard<std::mutex> lock(mutex_);
    return stopping_;
}

bool ModelDownloads::pause(const Entry& entry, int seconds) {
    std::unique_lock<std::mutex> lock(mutex_);
    return !changed_.wait_for(lock, std::chrono::seconds(seconds), [&] { return stopping_ || entry.removed; });
}

void ModelDownloads::count(Entry& entry, uint64_t bytes) {
    const uint64_t all = entry.received += bytes;
    const auto now = Clock::now();
    const double seconds = std::chrono::duration<double>(now - entry.since).count();
    if (seconds < 2) return;
    entry.per_second = all > entry.at_since ? static_cast<uint64_t>(static_cast<double>(all - entry.at_since) / seconds) : 0;
    entry.since = now;
    entry.at_since = all;
}

void ModelDownloads::work() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (true) {
        std::shared_ptr<Entry> entry;
        changed_.wait(lock, [&] {
            for (const auto& one : entries_) if (!entry && one->state == State::Waiting) entry = one;
            return stopping_ || entry;
        });
        if (stopping_) return;
        entry->state = State::Loading;
        lock.unlock();
        std::string problem;
        try {
            problem = load(*entry);
        } catch (const std::exception& error) {
            problem = error.what();
        }
        if (entry->removed) entry->delete_parts();
        lock.lock();
        if (entry->removed) continue;
        if (stopping_) return;                             // It is saved as one that goes on
        entry->problem = problem;
        entry->state = problem.empty() ? State::Done : State::Failed;
        LogLine() << "[Downloads] " << entry->files.front().name() << ": " << (problem.empty() ? "complete, and its checksum is right" : problem) << std::endl;
        save();
    }
}

std::string ModelDownloads::load(Entry& entry) {
    entry.received = 0;
    entry.since = Clock::now();
    entry.at_since = 0;
    for (const auto& file : entry.files) {
        const std::string problem = load_file(entry, file);
        if (!problem.empty() || given_up(entry)) return problem;
    }
    return {};
}

std::string ModelDownloads::load_file(Entry& entry, const hub::File& file) {
    const fs::path path = entry.folder / file.name();
    std::error_code error;
    const auto state = [&](State value) {
        std::lock_guard<std::mutex> lock(mutex_);
        entry.state = value;
    };
    if (fs::exists(path, error)) {                         // Perhaps from a download in the browser
        state(State::Checking);
        const std::string problem = check_file(entry, file, path);
        state(State::Loading);
        return problem.empty() ? "" : "There is already another file named " + file.name() + " in the models folder";
    }
    const fs::path part = part_of(entry.folder, file);
    if (std::string problem = receive(entry, file, part); !problem.empty() || given_up(entry)) return problem;
    std::array<char, 4> start{};
    std::ifstream(part, std::ios::binary).read(start.data(), start.size());
    if (std::string(start.data(), start.size()) != "GGUF") {
        fs::remove(part, error);
        return file.name() + " is not a GGUF file";
    }
    if (!write_through(part)) return "The file could not be saved. Is the disk full?";
    if (fs::exists(path, error)) return "There is already another file named " + file.name() + " in the models folder";
    fs::rename(part, path, error);
    return error ? "The file could not be renamed: " + error.message() : "";
}

/// Reads a file that is there. It counts as received.
std::string ModelDownloads::check_file(Entry& entry, const hub::File& file, const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::vector<char> block(1024 * 1024);
    Checksum checksum;
    uint64_t all = 0;
    while (input.read(block.data(), static_cast<std::streamsize>(block.size())) || input.gcount() > 0) {
        if (given_up(entry)) return {};
        checksum.add(block.data(), static_cast<size_t>(input.gcount()));
        all += static_cast<uint64_t>(input.gcount());
        count(entry, static_cast<uint64_t>(input.gcount()));
    }
    return all == file.size && checksum.text() == file.sha256 ? "" : "another file";
}

std::string ModelDownloads::receive(Entry& entry, const hub::File& file, const fs::path& part) {
    std::error_code error;
    Checksum checksum;
    uint64_t done = 0;
    const uint64_t before = entry.received;                // Of the other files
    {
        std::ifstream input(part, std::ios::binary);       // What an interrupted download has left
        std::vector<char> block(1024 * 1024);
        while (input && (input.read(block.data(), static_cast<std::streamsize>(block.size())) || input.gcount() > 0)) {
            if (given_up(entry)) return {};
            checksum.add(block.data(), static_cast<size_t>(input.gcount()));
            done += static_cast<uint64_t>(input.gcount());
        }
    }
    std::ofstream output(part, std::ios::binary | std::ios::app);
    const auto begin_again = [&] {
        output.close();
        output.open(part, std::ios::binary | std::ios::trunc);
        checksum = Checksum();
        done = 0;
        entry.received = before;
    };
    if (done > file.size) begin_again();
    entry.received = before + done;
    entry.at_since = entry.received;                       // What was there already says nothing about the speed
    entry.since = Clock::now();

    std::string problem;
    for (int attempt = 0; done < file.size;) {
        if (!output) return "The file could not be written into the models folder. Is the disk full?";
        if (given_up(entry)) return {};
        if (attempt == kMaxAttempts) return problem;
        if (attempt > 0 && !pause(entry, 1 << attempt)) return {};
        const uint64_t start = done;
        ++attempt;
        bool full = false, too_long = false, wrong_part = false;
        OutgoingPosts::Options options;
        options.method = "GET";
        options.content_type.clear();
        options.longest_address = kMaxAddressBytes;
        options.longest = std::chrono::hours(24 * 7);
        options.silent = std::chrono::seconds(30);
        options.receive = [&](int status, const char* data, size_t length) {
            if (status == 200 && start > 0 && done == start && !wrong_part) {
                begin_again();                             // The server sends all of it
                wrong_part = true;
            }
            if (length > file.size - done) {
                too_long = true;
                return false;
            }
            output.write(data, static_cast<std::streamsize>(length));
            full = !output;
            if (full) return false;
            checksum.add(data, length);
            done += length;
            count(entry, length);
            return true;
        };
        OutgoingPosts::Headers headers{{"Accept-Encoding", "identity"}};
        if (start > 0) headers.emplace_back("Range", "bytes=" + std::to_string(start) + "-");
        std::string url = address_ + hub::file_path(entry.repository, entry.commit, file.path);
        const std::string token = entry.gated ? account_.token() : "";
        if (entry.gated && token.empty()) return refusal(0, entry.repository);
        OutgoingPosts::Reply reply;
        for (int step = 0; step <= kMaxRedirects; ++step) {
            auto sent = headers;
            // The servers that have the files get a signed address instead
            if (!token.empty() && hub::is_same_server(address_, url)) sent.emplace_back("Authorization", "Bearer " + token);
            reply = entry.posts->post(url, sent, "", options);
            if (reply.status < 300 || reply.status > 308 || reply.status == 304) break;
            const auto next = hub::next_address(url, reply.location);
            if (!next) return "Hugging Face wanted to send the file from a server that is not its own";
            url = *next;
        }
        output.flush();
        if (given_up(entry)) return {};
        if (full || !output) return "The file could not be written into the models folder. Is the disk full?";
        if (too_long) {
            output.close();
            fs::remove(part, error);
            return "The file is larger than announced";
        }
        if (entry.gated && (reply.status == 401 || reply.status == 403) && hub::is_same_server(address_, url)) return refusal(reply.status, entry.repository);
        if (reply.status == 401 || reply.status == 403 || reply.status == 404 || reply.status == 410) {
            return reply.server + " does not offer this file any more (status " + std::to_string(reply.status) + ")";
        }
        problem = reply.status == 0 ? reply.problem : reply.status == 200 || reply.status == 206
                ? "The connection to " + reply.server + " broke off" : reply.server + " answered with status " + std::to_string(reply.status);
        if (done > start + kProgress || (wrong_part && done > kProgress)) attempt = 1;
        if (reply.retry_after > 0 && done < file.size && !pause(entry, (std::min)(reply.retry_after, 120))) return {};
    }
    output.close();
    if (!output) return "The file could not be written into the models folder. Is the disk full?";
    if (checksum.text() == file.sha256) return {};
    fs::remove(part, error);
    return "The checksum of " + file.name() + " is wrong, so it was deleted. Try again";
}

void ModelDownloads::save() const {
    json list = json::array();
    for (const auto& entry : entries_) {
        if (entry->state == State::Done) continue;
        json files = json::array();
        for (const auto& file : entry->files) files.push_back({{"path", file.path}, {"size", file.size}, {"sha256", file.sha256}});
        list.push_back({{"id", entry->id}, {"repository", entry->repository}, {"commit", entry->commit}, {"gated", entry->gated}, {"files", std::move(files)},
                        {"folder", entry->folder.u8string()}, {"problem", entry->problem}});
    }
    if (!security::write_private_file(saved_, dump({{"version", 1}, {"downloads", std::move(list)}}))) {
        LogLine(std::cerr) << "[Downloads] The list could not be saved in " << saved_.string() << std::endl;
    }
}

void ModelDownloads::read() {
    std::ifstream input(saved_, std::ios::binary);
    if (!input) return;
    try {
        const json content = json::parse(input);
        if (content.at("version") != 1) return;
        for (const auto& item : content.at("downloads")) {
            auto entry = std::make_shared<Entry>();
            entry->id = item.at("id").get<std::string>();
            entry->repository = item.at("repository").get<std::string>();
            entry->commit = item.at("commit").get<std::string>();
            entry->gated = item.value("gated", false);
            entry->folder = fs::u8path(item.at("folder").get<std::string>());
            entry->problem = item.at("problem").get<std::string>();
            entry->state = entry->problem.empty() ? State::Waiting : State::Failed;
            bool usable = hub::is_repository_name(entry->repository) && hub::is_commit(entry->commit);
            for (const auto& file : item.at("files")) {
                entry->files.push_back({file.at("path").get<std::string>(), file.at("size").get<uint64_t>(), file.at("sha256").get<std::string>()});
                usable = usable && hub::is_file_name(entry->files.back().name()) && hub::is_checksum(entry->files.back().sha256);
            }
            if (usable && !entry->files.empty() && entries_.size() < kMaxListed) entries_.push_back(std::move(entry));
        }
    } catch (const std::exception&) {
        LogLine(std::cerr) << "[Downloads] " << saved_.string() << " could not be read. Start the downloads again; they go on where they were" << std::endl;
    }
}

}  // namespace snapllm
