/**
 * @file model_hub.h
 * @brief Reads what Hugging Face says about its models, and decides what may be downloaded
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace snapllm::hub {

constexpr const char* kAddress = "https://huggingface.co";

struct File {
    std::string path;                  ///< In the repository, such as "Q4/model-00001-of-00002.gguf"
    uint64_t size = 0;
    std::string sha256;                ///< 64 hexadecimal digits in lower case

    std::string name() const { return path.substr(path.rfind('/') + 1); }
};

/// What a user chooses: one file, or a large model in several.
struct Choice {
    std::vector<File> files;
    bool projector = false;            ///< The second file (mmproj) of a model for pictures or speech

    std::string path() const { return files.front().path; }
    uint64_t size() const;
};

struct Repository {
    std::string id;                    ///< Such as "Qwen/Qwen3-4B-GGUF"
    std::string commit;                ///< Of the files below, which then cannot change
    std::string license;               ///< May be empty
    std::string architecture;          ///< Such as "qwen3", may be empty
    bool gated = false;                ///< Only for people who accepted its conditions there
    std::vector<Choice> choices;       ///< From small to large
};

/// A model as people write it: "Qwen/Qwen3-4B-GGUF:Q4_K_M", also with "hf.co/" or "https://huggingface.co/" before it
struct Wanted {
    std::string repository;
    std::string tag;                   ///< A kind such as "Q4_K_M", or the name of a file. May be empty

    std::string text() const { return tag.empty() ? repository : repository + ":" + tag; }
};
std::optional<Wanted> read_wanted(std::string text);
/// The file that a tag means. Nothing if there is none, or if it is not clear.
std::optional<size_t> find_choice(const std::vector<Choice>& choices, const std::string& tag);

struct Found {
    std::string id;
    std::string license;
    uint64_t downloads = 0;
};

/// "owner/name", with characters that are safe in an address.
bool is_repository_name(const std::string& text);
/// A file name that every system can store, and that leads to no other folder.
bool is_file_name(const std::string& text);
/// Repositories also have small files that help a model guess faster. Alone, they cannot chat.
bool is_helper_file(const std::string& name);
bool is_checksum(const std::string& text);
bool is_commit(const std::string& text);

/// Empty if the reply cannot be used.
std::optional<std::vector<Found>> read_search(const std::string& reply);
/// Leaves out everything that cannot be downloaded safely: other formats, and files without a checksum.
std::optional<Repository> read_repository(const std::string& reply);

std::string search_path(const std::string& query);
std::string repository_path(const std::string& id);
std::string file_path(const std::string& repository, const std::string& commit, const std::string& path);

struct Person {
    std::string name;
    bool can_write = false;            ///< Or nobody knows what the token allows
};
/// Whose token it is. Empty if the reply cannot be used.
std::optional<Person> read_person(const std::string& reply);
/// Whether both are on the same server, with the same port and protocol.
bool is_same_server(const std::string& address, const std::string& other);

/// Hugging Face sends large files from other servers. Returns the address to go on with, or nothing
/// if it is neither on the same server nor on one of Hugging Face.
std::optional<std::string> next_address(const std::string& current, const std::string& location);

}  // namespace snapllm::hub
