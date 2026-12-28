/**
 * @file context_file.h
 * @brief Reads and writes the saved state of a context, encrypted
 *
 * A state can have several gigabytes, so it is encrypted in parts and never needs a second
 * copy in memory. Each part belongs to its context and position: a file that was changed,
 * cut off or exchanged is not read.
 */

#pragma once

#include "snapllm/document_keys.h"
#include "snapllm/kv_cache.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace snapllm::context_file {

/// Writes one file. Without a successful finish(), the unfinished file is deleted.
class Writer {
public:
    Writer(std::filesystem::path file, std::string context_id, DocumentKeys& keys);
    ~Writer();
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    bool begin(const KVCacheFileHeader& header);
    bool write(const void* data, size_t size);
    /// Everything is on the disk. The file is kept from now on.
    bool finish();
    const std::string& error() const { return error_; }

private:
    bool write_part(std::string_view plain);

    std::filesystem::path file_;
    std::string context_id_;
    DocumentKeys& keys_;
    std::ofstream output_;
    std::string waiting_;       // Less than one part
    uint64_t part_ = 0;
    bool finished_ = false;
    std::string error_;
};

/// Reads a file of this version, or a readable one that SnapLLM 1.18 and earlier wrote.
class Reader {
public:
    Reader(const std::filesystem::path& file, std::string context_id, DocumentKeys& keys);

    /// The header, whose fields are not checked yet. False if it cannot be read or decrypted.
    bool begin(KVCacheFileHeader& header);
    bool encrypted() const { return encrypted_; }
    /// Size of the header and the data, as if the file was not encrypted.
    uint64_t plain_size() const { return plain_size_; }
    bool read(void* data, size_t size);

private:
    bool open_part(std::string& content, uint64_t part, size_t plain_size);
    /// Decrypts the next parts at the same time.
    bool read_parts();

    std::string context_id_;
    DocumentKeys& keys_;
    std::ifstream input_;
    uint64_t file_size_ = 0;
    uint64_t plain_size_ = 0;
    uint64_t left_ = 0;         // Data that was not decrypted yet
    bool encrypted_ = false;
    std::vector<std::string> parts_;    // Decrypted
    size_t current_ = 0;        // Of parts_
    size_t used_ = 0;           // Of the current part
    uint64_t part_ = 1;
};

}  // namespace snapllm::context_file
