#include "snapllm/context_file.h"

#include <algorithm>
#include <cstring>
#include <future>
#include <string_view>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace snapllm::context_file {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view kStart = "snapllm-context:1\n";
/// Plain bytes of each part after the header. Only the last one can be smaller.
constexpr size_t kPartBytes = 4 * 1024 * 1024;
/// Loading a context is meant to be fast, and one core decrypts less than a disk can read.
constexpr size_t kPartsAtOnce = 4;
constexpr size_t kSealedPart = kPartBytes + DocumentKeys::kAddedBytes;
constexpr size_t kSealedHeader = sizeof(KVCacheFileHeader) + DocumentKeys::kAddedBytes;

std::string context_of(const std::string& context_id, uint64_t part) {
    return "context " + context_id + " part " + std::to_string(part);
}

bool to_disk(const fs::path& file) {
#ifdef _WIN32
    (void)file;
    return true;
#else
    const int opened = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
    if (opened < 0) return false;
    const bool done = ::fsync(opened) == 0;
    return ::close(opened) == 0 && done;
#endif
}

}  // namespace

Writer::Writer(fs::path file, std::string context_id, DocumentKeys& keys)
    : file_(std::move(file)), context_id_(std::move(context_id)), keys_(keys) {}

Writer::~Writer() {
    if (finished_) return;
    output_.close();
    std::error_code ignored;
    fs::remove(file_, ignored);
}

bool Writer::begin(const KVCacheFileHeader& header) {
    output_.open(file_, std::ios::binary | std::ios::trunc);
    std::error_code problem;
    if (output_) fs::permissions(file_, fs::perms::owner_read | fs::perms::owner_write, problem);
    if (!output_ || problem) {
        error_ = "the file could not be created";
        return false;
    }
    output_.write(kStart.data(), static_cast<std::streamsize>(kStart.size()));
    return write_part({reinterpret_cast<const char*>(&header), sizeof(header)});
}

bool Writer::write_part(std::string_view plain) {
    const auto sealed = keys_.seal(plain, context_of(context_id_, part_++), error_);
    if (!sealed) return false;
    output_.write(sealed->data(), static_cast<std::streamsize>(sealed->size()));
    if (!output_) error_ = "writing failed. Is the disk full?";
    return static_cast<bool>(output_);
}

bool Writer::write(const void* data, size_t size) {
    std::string_view rest(static_cast<const char*>(data), size);
    while (!rest.empty()) {
        if (waiting_.empty() && rest.size() >= kPartBytes) {
            if (!write_part(rest.substr(0, kPartBytes))) return false;
            rest.remove_prefix(kPartBytes);
            continue;
        }
        const size_t count = std::min(rest.size(), kPartBytes - waiting_.size());
        waiting_.append(rest.substr(0, count));
        rest.remove_prefix(count);
        if (waiting_.size() < kPartBytes) break;
        if (!write_part(waiting_)) return false;
        waiting_.clear();
    }
    return true;
}

bool Writer::finish() {
    if (!waiting_.empty() && !write_part(waiting_)) return false;
    output_.close();
    if (output_.fail() || !to_disk(file_)) {
        error_ = "writing failed. Is the disk full?";
        return false;
    }
    return finished_ = true;
}

Reader::Reader(const fs::path& file, std::string context_id, DocumentKeys& keys)
    : context_id_(std::move(context_id)), keys_(keys), input_(file, std::ios::binary) {
    std::error_code problem;
    file_size_ = fs::file_size(file, problem);
    if (problem) file_size_ = 0;
}

bool Reader::begin(KVCacheFileHeader& header) {
    char start[kStart.size()];
    if (!input_ || file_size_ < sizeof(KVCacheFileHeader) || !input_.read(start, sizeof(start))) return false;
    encrypted_ = std::string_view(start, sizeof(start)) == kStart;
    if (!encrypted_) {
        plain_size_ = file_size_;
        input_.seekg(0);
        return static_cast<bool>(input_.read(reinterpret_cast<char*>(&header), sizeof(header)));
    }
    if (file_size_ < kStart.size() + kSealedHeader) return false;
    const uint64_t data = file_size_ - kStart.size() - kSealedHeader;
    const uint64_t last = data % kSealedPart;
    if (last != 0 && last <= DocumentKeys::kAddedBytes) return false;
    left_ = data / kSealedPart * kPartBytes + (last ? last - DocumentKeys::kAddedBytes : 0);
    plain_size_ = sizeof(header) + left_;
    std::string first(kSealedHeader, '\0');
    if (!input_.read(first.data(), static_cast<std::streamsize>(first.size())) ||
        !open_part(first, 0, sizeof(header))) return false;
    std::memcpy(&header, first.data(), sizeof(header));
    return true;
}

bool Reader::open_part(std::string& content, uint64_t part, size_t plain_size) {
    auto plain = keys_.open(content, context_of(context_id_, part));
    if (!plain || plain->size() != plain_size) return false;
    content = std::move(*plain);
    return true;
}

bool Reader::read_parts() {
    parts_.clear();
    current_ = used_ = 0;
    std::vector<std::future<bool>> opened;
    parts_.reserve(kPartsAtOnce);           // The parts must not move while they are decrypted
    bool complete = left_ > 0;
    while (complete && left_ > 0 && parts_.size() < kPartsAtOnce) {
        const auto size = static_cast<size_t>(std::min<uint64_t>(left_, kPartBytes));
        auto& content = parts_.emplace_back(size + DocumentKeys::kAddedBytes, '\0');
        complete = static_cast<bool>(input_.read(content.data(), static_cast<std::streamsize>(content.size())));
        if (!complete) break;
        left_ -= size;
        opened.push_back(std::async([this, &content, part = part_++, size] { return open_part(content, part, size); }));
    }
    for (auto& result : opened) complete = result.get() && complete;
    if (!complete) parts_.clear();
    return complete;
}

bool Reader::read(void* data, size_t size) {
    auto* out = static_cast<char*>(data);
    if (!encrypted_) return size == 0 || input_.read(out, static_cast<std::streamsize>(size));
    while (size > 0) {
        if (current_ == parts_.size() && !read_parts()) return false;
        const std::string& part = parts_[current_];
        const size_t count = std::min(size, part.size() - used_);
        std::memcpy(out, part.data() + used_, count);
        used_ += count;
        if (used_ == part.size()) {
            ++current_;
            used_ = 0;
        }
        out += count;
        size -= count;
    }
    return true;
}

}  // namespace snapllm::context_file
