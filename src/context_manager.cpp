/**
 * @file context_manager.cpp
 * @brief Context Manager Implementation - vPID Level 2
 *
 * SnapLLM Context Manager - KV Cache Persistence and Indexed Lookup
 *
 * This module implements the L2 layer of vPID architecture, extending
 * the model persistence (L1) to include context-level KV cache persistence.
 *
 * Key Innovation:
 * - Pre-compute KV cache at document ingestion time (O(n²))
 * - Query uses a hash-indexed cached KV entry plus model generation work
 * - Same vPID philosophy: "Don't recompute what's already computed"
 */

#include "snapllm/context_manager.h"
#include "snapllm/context_file.h"
#include "snapllm/log_line.h"
#include "snapllm/model_manager.h"
#include "snapllm/server_security.h"
#include "snapllm/vpid_bridge.h"
#include "snapllm/tiered_memory_allocator.h"
#include "nlohmann/json.hpp"
extern "C" {
#include "sha256.h"
}
#include <iostream>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <cctype>
#include <random>
#include <cstring>
#include <mutex>
#include <cerrno>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#include <windows.h>
#endif

namespace snapllm {

//=============================================================================
// Utility Functions
//=============================================================================

/**
 * @brief Generate a unique context ID
 */
std::string generate_context_id() {
    // Generate UUID-like ID: ctx_<timestamp>_<random>
    auto now = std::chrono::system_clock::now();
    auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()
    ).count();

    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<uint32_t> dis(0, 0xFFFFFFFF);

    std::stringstream ss;
    ss << "ctx_" << std::hex << timestamp << "_" << dis(gen);
    return ss.str();
}

uint32_t compute_checksum(const void* data, size_t size) {
    return kv_cache_detail::compute_checksum(data, size);
}

namespace {

constexpr uintmax_t kMaximumContextMetadataBytes = 128 * 1024;
constexpr uintmax_t kMaximumAggregateContextMetadataBytes = 64 * 1024 * 1024;
constexpr size_t kMaximumPersistedContexts = 10000;

bool is_safe_metadata_identifier(const std::string& value) {
    if (value.empty() || value.size() > 255) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char character) {
        return std::isalnum(character) || character == '_' ||
               character == '-' || character == '.';
    });
}

fs::path temporary_cache_path(const fs::path& destination) {
    std::random_device random;
    std::ostringstream suffix;
    suffix << ".tmp." << std::hex << random() << random();
    fs::path temporary = destination;
    temporary += suffix.str();
    return temporary;
}

bool replace_file_atomically(
    const fs::path& temporary,
    const fs::path& destination,
    std::error_code& error
) {
#ifdef _WIN32
    if (::MoveFileExW(
            temporary.c_str(),
            destination.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return true;
    }
    error = std::error_code(static_cast<int>(::GetLastError()), std::system_category());
    return false;
#else
    if (std::rename(temporary.c_str(), destination.c_str()) == 0) {
        return true;
    }
    error = std::error_code(errno, std::generic_category());
    return false;
#endif
}

/// The header has room for the first 63 characters of a model ID only.
bool identifiers_match(
    const KVCacheFileHeader& header, const std::string& context_id, const std::string& model_id) {
    KVCacheFileHeader expected;
    expected.set_model_id(model_id);
    return !model_id.empty() && header.get_context_id() == context_id &&
           header.get_model_id() == expected.get_model_id();
}

/// What the metadata of a context is encrypted for.
std::string details_of(const std::string& context_id) { return "context " + context_id + " details"; }

} // namespace

//=============================================================================
// ContextManager Implementation
//=============================================================================

ContextManager::ContextManager(
    ModelManager* model_manager,
    const WorkspacePaths& paths,
    DocumentKeys& keys
)
    : model_manager_(model_manager)
    , paths_(paths)
    , keys_(keys)
    , allocator_(nullptr)
{
    // Create default TieredMemoryAllocator
    TieredAllocatorConfig config;
    config.gpu_capacity_bytes = 6ULL * 1024 * 1024 * 1024;  // 6GB GPU
    config.cpu_capacity_bytes = 8ULL * 1024 * 1024 * 1024;  // 8GB CPU
    allocator_ = std::make_shared<TieredMemoryAllocator>(config);

    LogLine() << "[SnapLLM] ContextManager initialized (vPID L2)" << std::endl;
    LogLine() << "[SnapLLM] Context workspace: " << paths_.contexts.string() << std::endl;
    LogLine() << "[SnapLLM] Tiers: hot=" << paths_.contexts_hot.string()
              << ", warm=" << paths_.contexts_warm.string()
              << ", cold=" << paths_.contexts_cold.string() << std::endl;

    // Restore persisted contexts from disk
    restore_persisted_contexts();
}

ContextManager::ContextManager(
    ModelManager* model_manager,
    const WorkspacePaths& paths,
    DocumentKeys& keys,
    std::shared_ptr<IMemoryAllocator> allocator
)
    : model_manager_(model_manager)
    , paths_(paths)
    , keys_(keys)
    , allocator_(allocator)
{
    LogLine() << "[SnapLLM] ContextManager initialized with custom allocator (vPID L2)" << std::endl;
    LogLine() << "[SnapLLM] Context workspace: " << paths_.contexts.string() << std::endl;

    // Restore persisted contexts from disk
    restore_persisted_contexts();
}

ContextManager::~ContextManager() {
    LogLine() << "[SnapLLM] ContextManager shutting down" << std::endl;

    // No manager-owned task may observe partially destroyed state.
    stopping_ = true;
    background_tasks_.shutdown();

    // Save all dirty contexts to disk
    std::unique_lock<std::shared_mutex> lock(mutex_);
    for (auto& [id, entry] : contexts_) {
        if (entry.dirty) {
            save_to_disk(entry);
        }
    }
}

//=============================================================================
// Lifecycle Operations
//=============================================================================

ContextHandle ContextManager::generate_handle() {
    // Unique across restarts, because saved contexts keep their ID
    ContextHandle handle;
    handle.id = generate_context_id();
    handle.valid = true;
    handle.created_at = std::chrono::system_clock::now();
    return handle;
}

std::future<ContextHandle> ContextManager::ingest_async(const ContextSpec& spec) {
    return background_tasks_.submit([this, spec]() {
        return ingest_sync(spec);
    });
}

std::optional<ContextHandle> ContextManager::reuse_existing(
    const ContextSpec& spec, const std::string& content_hash,
    const std::string& model_hash, bool& saved) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    const auto known = hash_index_.find(spec.model_id + ":" + content_hash);
    if (known == hash_index_.end()) return std::nullopt;
    const auto it = contexts_.find(known->second);
    if (it == contexts_.end() || it->second.metadata.model_hash != model_hash) {
        return std::nullopt;
    }
    ContextEntry& entry = it->second;
    if (!spec.name.empty()) entry.metadata.name = spec.name;
    entry.metadata.ttl_seconds = spec.ttl_seconds;
    entry.metadata.expires_at =
        std::chrono::system_clock::now() + std::chrono::seconds(spec.ttl_seconds);
    if (entry.dirty) {
        entry.dirty = !save_to_disk(entry);
        entry.metadata.saved = !entry.dirty;
    } else {
        save_metadata(entry);
    }
    saved = entry.metadata.saved;
    update_access_locked(entry.handle.id);
    return entry.handle;
}

ContextHandle ContextManager::ingest_sync(const ContextSpec& spec, ContextIngestResult* result) {
    ContextIngestResult ignored;
    ContextIngestResult& outcome = result ? *result : ignored;
    outcome = {};
    ContextHandle failed;
    failed.valid = false;

    remove_expired();
    LogLine() << "[SnapLLM] Ingesting context for model '" << spec.model_id << "' ("
              << spec.content.size() << " chars)" << std::endl;
    const auto start = std::chrono::steady_clock::now();
    if (!model_manager_) {
        outcome.error = {DocumentError::Kind::ModelUnavailable, "No model is available"};
        return failed;
    }

    const std::string content_hash =
        spec.content_hash.empty() ? compute_content_hash(spec.content) : spec.content_hash;
    const std::string model_hash = model_manager_->get_bridge()->model_file_hash(spec.model_id);
    if (!model_hash.empty()) {
        if (auto existing = reuse_existing(spec, content_hash, model_hash, outcome.saved)) {
            outcome.reused = true;
            LogLine() << "[SnapLLM] Reusing context '" << existing->id << "'" << std::endl;
            return *existing;
        }
    }

    DocumentState document;
    try {
        outcome.error = model_manager_->read_document(
            spec.model_id, spec.content, spec.context_size, document);
    } catch (const std::bad_alloc&) {
        outcome.error = {DocumentError::Kind::Failed, "Not enough memory to read this document"};
    }
    if (outcome.error) {
        LogLine(std::cerr) << "[SnapLLM] Context not ingested: " << outcome.error.message << std::endl;
        return failed;
    }

    const ContextHandle handle = generate_handle();
    ContextEntry entry;
    entry.handle = handle;
    entry.tier = "hot";
    entry.kv_cache = std::make_shared<KVCache>();
    entry.kv_cache->context_id = handle.id;
    entry.kv_cache->model_id = spec.model_id;
    entry.kv_cache->shape.num_layers = document.num_layers;
    entry.kv_cache->shape.num_heads = document.num_heads;
    entry.kv_cache->shape.head_dim = document.head_dim;
    entry.kv_cache->shape.sequence_length = static_cast<uint32_t>(document.token_count);
    entry.kv_cache->layers.resize(1);
    entry.kv_cache->layers[0].keys = std::move(document.data);
    const size_t bytes = entry.kv_cache->memory_bytes();

    ContextMetadata& metadata = entry.metadata;
    metadata.id = handle.id;
    metadata.name = spec.name.empty() ? handle.id : spec.name;
    metadata.model_id = spec.model_id;
    metadata.shape = entry.kv_cache->shape;
    metadata.token_count = entry.kv_cache->shape.sequence_length;
    metadata.content_hash = content_hash;
    metadata.model_hash = document.model_hash;
    metadata.precision = document.precision;
    metadata.source = spec.source;
    metadata.tier = "hot";
    metadata.storage_size_bytes = bytes;
    metadata.ttl_seconds = spec.ttl_seconds;
    metadata.priority = spec.priority;
    metadata.status = ResourceStatus::Ready;
    metadata.stats.created_at = std::chrono::system_clock::now();
    metadata.stats.last_accessed = metadata.stats.created_at;
    metadata.expires_at = metadata.stats.created_at + std::chrono::seconds(spec.ttl_seconds);

    // Persist before publishing the entry. This keeps blocking filesystem I/O
    // outside the contexts lock.
    entry.dirty = !save_to_disk(entry);
    metadata.saved = outcome.saved = !entry.dirty;

    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        contexts_[handle.id] = std::move(entry);
        hash_index_[spec.model_id + ":" + content_hash] = handle.id;
        stats_.total_contexts++;
        stats_.hot_contexts++;
        stats_.total_memory_bytes += bytes;
        stats_.hot_memory_bytes += bytes;
        enforce_memory_limit_locked(handle.id);
    }

    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start);
    LogLine() << "[SnapLLM] Context '" << handle.id << "' ingested in " << elapsed.count()
              << " ms (" << bytes / (1024 * 1024) << " MB)" << std::endl;
    return handle;
}

void ContextManager::release_memory_locked(ContextEntry& entry) {
    const size_t bytes = entry.kv_cache ? entry.kv_cache->memory_bytes() : 0;
    const auto subtract = [](size_t& total, size_t amount) {
        total = total > amount ? total - amount : 0;
    };
    subtract(stats_.total_memory_bytes, bytes);
    if (entry.tier == "hot") {
        stats_.hot_contexts--;
        subtract(stats_.hot_memory_bytes, bytes);
    } else if (entry.tier == "warm") {
        stats_.warm_contexts--;
        subtract(stats_.warm_memory_bytes, bytes);
    } else {
        return;  // Already on disk only
    }
    stats_.cold_contexts++;
    stats_.cold_memory_bytes += entry.metadata.storage_size_bytes;
    entry.kv_cache.reset();
    entry.tier = entry.metadata.tier = "cold";
    entry.metadata.status = ResourceStatus::Evicted;
}

void ContextManager::enforce_memory_limit_locked(const std::string& keep_id) {
    while (stats_.total_memory_bytes > memory_limit_bytes_) {
        ContextEntry* oldest = nullptr;
        for (auto& [id, entry] : contexts_) {
            // A context without a copy on disk would be lost
            if (id == keep_id || !entry.kv_cache || entry.dirty) continue;
            if (!oldest || entry.metadata.stats.last_accessed <
                               oldest->metadata.stats.last_accessed) {
                oldest = &entry;
            }
        }
        if (!oldest) return;
        LogLine() << "[SnapLLM] Memory limit reached; context '" << oldest->handle.id
                  << "' stays on disk only" << std::endl;
        release_memory_locked(*oldest);
    }
}

bool ContextManager::unload(const ContextHandle& handle) {
    std::unique_lock<std::shared_mutex> lock(mutex_);

    auto it = contexts_.find(handle.id);
    if (it == contexts_.end()) {
        return false;
    }

    // Save to disk if dirty
    if (it->second.dirty) {
        if (!save_to_disk(it->second)) {
            return false;
        }
        it->second.dirty = false;
        it->second.metadata.saved = true;
    }

    release_memory_locked(it->second);

    LogLine() << "[SnapLLM] Context '" << handle.id << "' unloaded from memory" << std::endl;

    return true;
}

bool ContextManager::remove(const ContextHandle& handle) {
    std::unique_lock<std::shared_mutex> lock(mutex_);

    auto it = contexts_.find(handle.id);
    if (it == contexts_.end()) {
        return false;
    }

    {
        std::unique_lock<std::mutex> encrypting(encrypting_mutex_);
        if (encrypting_ == handle.id) {
            stop_encrypting_ = true;
            encrypting_changed_.wait(encrypting, [&] { return encrypting_ != handle.id; });
        }
    }

    // Delete persisted state before publishing the in-memory removal.
    std::error_code ec;
    for (const auto& tier : {"hot", "warm", "cold"}) {
        auto path = paths_.get_context_cache_path(handle.id, tier);
        const bool exists = fs::exists(path, ec);
        if (ec || (exists && !fs::remove(path, ec)) || ec) {
            return false;
        }
    }
    auto meta_path = paths_.get_context_metadata_path(handle.id);
    const bool metadata_exists = fs::exists(meta_path, ec);
    if (ec || (metadata_exists && !fs::remove(meta_path, ec)) || ec) {
        return false;
    }

    // Update stats only after filesystem deletion succeeds.
    size_t mem = it->second.kv_cache ? it->second.kv_cache->memory_bytes() : 0;
    stats_.total_memory_bytes =
        stats_.total_memory_bytes > mem ? stats_.total_memory_bytes - mem : 0;
    stats_.total_contexts--;

    if (it->second.tier == "hot") {
        stats_.hot_contexts--;
        stats_.hot_memory_bytes -= mem;
    } else if (it->second.tier == "warm") {
        stats_.warm_contexts--;
        stats_.warm_memory_bytes -= mem;
    } else {
        stats_.cold_contexts--;
        const size_t stored = it->second.metadata.storage_size_bytes;
        stats_.cold_memory_bytes =
            stats_.cold_memory_bytes > stored ? stats_.cold_memory_bytes - stored : 0;
    }

    // Remove from map
    const auto indexed = hash_index_.find(
        it->second.metadata.model_id + ":" + it->second.metadata.content_hash);
    if (indexed != hash_index_.end() && indexed->second == handle.id) {
        hash_index_.erase(indexed);
    }
    contexts_.erase(it);

    LogLine() << "[SnapLLM] Context '" << handle.id << "' removed completely" << std::endl;

    return true;
}

bool ContextManager::is_loaded(const ContextHandle& handle) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    auto it = contexts_.find(handle.id);
    if (it == contexts_.end()) {
        return false;
    }

    return it->second.kv_cache != nullptr;
}

bool ContextManager::ensure_loaded(const ContextHandle& handle) {
    // Check if already loaded
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        auto it = contexts_.find(handle.id);
        if (it != contexts_.end() && it->second.kv_cache != nullptr) {
            return true;  // Already loaded
        }
    }

    // Need to reload from disk
    std::unique_lock<std::shared_mutex> lock(mutex_);

    auto it = contexts_.find(handle.id);
    if (it == contexts_.end()) {
        return false;
    }

    if (it->second.kv_cache != nullptr) {
        return true;  // Already loaded by another thread
    }

    // Load from disk
    if (!load_from_disk(handle.id, it->second)) {
        return false;
    }

    const size_t loaded_bytes = it->second.kv_cache ? it->second.kv_cache->memory_bytes() : 0;
    if (stats_.cold_contexts > 0) {
        stats_.cold_contexts--;
    }
    stats_.cold_memory_bytes =
        stats_.cold_memory_bytes > it->second.metadata.storage_size_bytes
            ? stats_.cold_memory_bytes - it->second.metadata.storage_size_bytes
            : 0;
    stats_.warm_contexts++;
    stats_.warm_memory_bytes += loaded_bytes;
    stats_.total_memory_bytes += loaded_bytes;
    it->second.tier = "warm";  // Reloaded goes to warm tier
    it->second.metadata.tier = "warm";
    it->second.metadata.status = ResourceStatus::Ready;

    it->second.metadata.stats.last_accessed = std::chrono::system_clock::now();
    enforce_memory_limit_locked(handle.id);

    LogLine() << "[SnapLLM] Context '" << handle.id << "' reloaded from disk" << std::endl;

    return true;
}

//=============================================================================
// Query Operations
//=============================================================================

ContextQueryResult ContextManager::run_query(
    const ContextHandle& handle,
    const std::string& query,
    const ContextQueryConfig& config,
    const TokenCallback& callback
) {
    using Status = ContextQueryResult::Status;
    ContextQueryResult result;
    const auto start = std::chrono::steady_clock::now();
    const auto fail = [&](Status status, std::string message) {
        result.status = status;
        result.text = "Error: " + message;
        result.error_message = std::move(message);
        record_cache_miss();
        return result;
    };

    remove_expired();
    const bool loaded = ensure_loaded(handle);
    std::shared_ptr<const KVCache> cache;  // Stays valid if the context is removed
    ContextMetadata metadata;
    bool found = false;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        const auto it = contexts_.find(handle.id);
        found = it != contexts_.end();
        if (found && loaded && it->second.kv_cache) {
            update_access_locked(handle.id);
            cache = it->second.kv_cache;
            metadata = it->second.metadata;
        }
    }
    if (!found) return fail(Status::ContextNotFound, "Context not found");
    if (!cache || !cache->is_raw_state()) {
        return fail(Status::ContextUnavailable,
                    "The saved context could not be read. Delete it and ingest the document again.");
    }
    if (!model_manager_) return fail(Status::BackendUnavailable, "No model is available");

    ChatOptions options;
    options.max_tokens = static_cast<int>(config.max_tokens);
    options.temperature = config.temperature;
    options.top_p = config.top_p;
    options.top_k = config.top_k;
    options.repeat_penalty = config.repeat_penalty;
    options.no_think = config.no_think;
    options.context_size = config.context_size;
    ChatStats stats;
    const DocumentError error = model_manager_->query_document(
        metadata.model_id,
        {cache->layers[0].keys, metadata.token_count, metadata.precision, metadata.model_hash},
        query, options, callback, stats);
    if (error) {
        const Status status =
            error.kind == DocumentError::Kind::ModelUnavailable ? Status::ModelNotLoaded :
            error.kind == DocumentError::Kind::ModelChanged ? Status::ModelChanged :
            error.kind == DocumentError::Kind::TooLong ? Status::TooLong :
            Status::BackendUnavailable;
        return fail(status, error.message);
    }

    result.text = chat::visible_reply(stats.raw_reply);
    result.cache_hit = true;
    result.usage.context_tokens = metadata.token_count;
    result.usage.query_tokens = static_cast<uint32_t>(stats.prompt_tokens - stats.reused_tokens);
    result.usage.generated_tokens = static_cast<uint32_t>(stats.generated_tokens);
    if (stats.hit_length_limit) {
        result.cut_off_by =
            stats.generated_tokens >= config.max_tokens ? "max_tokens" : "context_size";
    }
    result.latency_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    record_query_success(result.latency_ms);
    return result;
}

ContextQueryResult ContextManager::query(
    const ContextHandle& handle,
    const std::string& query,
    const ContextQueryConfig& config
) {
    return run_query(handle, query, config, [](const std::string&, int, bool) { return true; });
}

ContextQueryResult ContextManager::query_streaming(
    const ContextHandle& handle,
    const std::string& query,
    TokenCallback callback,
    const ContextQueryConfig& config
) {
    return run_query(handle, query, config, callback);
}

ContextQueryResult ContextManager::query_multi(
    const std::vector<ContextHandle>& handles,
    const std::string& query,
    const ContextQueryConfig& config
) {
    ContextQueryResult result;

    // Ensure all contexts are loaded
    for (const auto& handle : handles) {
        if (!ensure_loaded(handle)) {
            result.text = "Error: One or more contexts could not be loaded";
            return result;
        }
    }

    // TODO: Implement multi-context RAG with merged KV caches
    // This would concatenate or interleave KV caches from multiple contexts

    LogLine() << "[SnapLLM] Multi-context query with " << handles.size() << " contexts" << std::endl;

    result.text = "[Placeholder: Multi-context RAG will be implemented in Phase 1.3]";
    result.status = ContextQueryResult::Status::Unsupported;
    result.error_message = "multi-context queries are not implemented";
    result.cache_hit = false;

    return result;
}

//=============================================================================
// Access Operations
//=============================================================================

std::shared_ptr<const KVCache> ContextManager::get_kv_cache(const ContextHandle& handle) {
    if (!ensure_loaded(handle)) {
        return nullptr;
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    auto it = contexts_.find(handle.id);
    if (it == contexts_.end() || !it->second.kv_cache) {
        return nullptr;
    }

    update_access_locked(handle.id);
    return std::make_shared<const KVCache>(*it->second.kv_cache);
}

std::optional<ContextMetadata> ContextManager::get_metadata(const ContextHandle& handle) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    auto it = contexts_.find(handle.id);
    if (it == contexts_.end()) {
        return std::nullopt;
    }

    return it->second.metadata;
}

ContextStatus ContextManager::get_status(const ContextHandle& handle) const {
    ContextStatus status;
    status.context_id = handle.id;

    std::shared_lock<std::shared_mutex> lock(mutex_);

    auto it = contexts_.find(handle.id);
    if (it == contexts_.end()) {
        status.state = ResourceStatus::Unknown;
        return status;
    }

    const auto& entry = it->second;
    status.state = entry.metadata.status;
    status.token_count = entry.metadata.token_count;
    status.num_layers = entry.metadata.shape.num_layers;
    status.memory_bytes = entry.kv_cache ? entry.kv_cache->memory_bytes() : 0;
    status.tier = entry.tier;
    status.access_count = entry.kv_cache ? entry.kv_cache->access_count : 0;
    status.created_at = entry.metadata.stats.created_at;
    status.last_accessed = entry.metadata.stats.last_accessed;
    status.progress = entry.metadata.status == ResourceStatus::Ready ? 1.0f : 0.0f;

    return status;
}

std::vector<ContextHandle> ContextManager::list() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    std::vector<ContextHandle> handles;
    handles.reserve(contexts_.size());

    for (const auto& [id, entry] : contexts_) {
        handles.push_back(entry.handle);
    }

    return handles;
}

std::vector<ContextHandle> ContextManager::list_by_tier(const std::string& tier) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    std::vector<ContextHandle> handles;

    for (const auto& [id, entry] : contexts_) {
        if (tier == "all" || entry.tier == tier) {
            handles.push_back(entry.handle);
        }
    }

    return handles;
}

std::vector<ContextHandle> ContextManager::list_by_model(const std::string& model_id) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    std::vector<ContextHandle> handles;

    for (const auto& [id, entry] : contexts_) {
        if (entry.metadata.model_id == model_id) {
            handles.push_back(entry.handle);
        }
    }

    return handles;
}

//=============================================================================
// Tiering Operations
//=============================================================================

bool ContextManager::promote(const ContextHandle& handle, const std::string& target_tier) {
    std::unique_lock<std::shared_mutex> lock(mutex_);

    auto it = contexts_.find(handle.id);
    if (it == contexts_.end()) {
        return false;
    }

    std::string current_tier = it->second.tier;

    // Check valid promotion
    if (target_tier == "hot" && (current_tier == "warm" || current_tier == "cold")) {
        // Ensure loaded into memory
        if (!it->second.kv_cache) {
            lock.unlock();
            if (!ensure_loaded(handle)) {
                return false;
            }
            lock.lock();
            it = contexts_.find(handle.id);
            if (it == contexts_.end() || !it->second.kv_cache) {
                return false;
            }
            current_tier = it->second.tier;
            if (current_tier != "warm" && current_tier != "cold") {
                return false;
            }
        }

        // Use allocator for tier promotion if available
        if (allocator_) {
            MemoryTier mem_target = MemoryTier::GPU_HBM;
            if (!allocator_->promote(handle.id, mem_target)) {
                LogLine() << "[SnapLLM] Allocator promotion to GPU failed, using CPU" << std::endl;
            }
        }

        // Update tier stats
        size_t mem = it->second.kv_cache->memory_bytes();
        if (current_tier == "warm") {
            stats_.warm_contexts--;
            stats_.warm_memory_bytes -= mem;
        } else {
            stats_.cold_contexts--;
            stats_.cold_memory_bytes -= mem;
        }
        stats_.hot_contexts++;
        stats_.hot_memory_bytes += mem;

        it->second.tier = "hot";
        it->second.metadata.tier = "hot";

        LogLine() << "[SnapLLM] Context '" << handle.id << "' promoted to hot tier" << std::endl;
        return true;
    }

    if (target_tier == "warm" && current_tier == "cold") {
        // Load into CPU memory
        if (!it->second.kv_cache) {
            lock.unlock();
            if (!ensure_loaded(handle)) {
                return false;
            }
            lock.lock();
            it = contexts_.find(handle.id);
            if (it == contexts_.end() || !it->second.kv_cache) {
                return false;
            }
            if (it->second.tier == "warm") {
                return true;
            }
            if (it->second.tier != "cold") {
                return false;
            }
            current_tier = it->second.tier;
        }

        // Use allocator for tier promotion if available
        if (allocator_) {
            allocator_->promote(handle.id, MemoryTier::CPU_RAM);
        }

        size_t mem = it->second.kv_cache->memory_bytes();
        stats_.cold_contexts--;
        stats_.cold_memory_bytes -= mem;
        stats_.warm_contexts++;
        stats_.warm_memory_bytes += mem;

        it->second.tier = "warm";
        it->second.metadata.tier = "warm";

        LogLine() << "[SnapLLM] Context '" << handle.id << "' promoted to warm tier" << std::endl;
        return true;
    }

    return false;  // Invalid promotion
}

bool ContextManager::demote(const ContextHandle& handle, const std::string& target_tier) {
    std::unique_lock<std::shared_mutex> lock(mutex_);

    auto it = contexts_.find(handle.id);
    if (it == contexts_.end()) {
        return false;
    }

    // Copy the tier before mutating the entry below. A reference would observe
    // the later "cold" assignment and debit the wrong tier's counters.
    const std::string current_tier = it->second.tier;
    size_t mem = it->second.kv_cache ? it->second.kv_cache->memory_bytes() : 0;

    if (target_tier == "warm" && current_tier == "hot") {
        // Use allocator for tier demotion if available
        if (allocator_) {
            allocator_->demote(handle.id, MemoryTier::CPU_RAM);
        }

        stats_.hot_contexts--;
        stats_.hot_memory_bytes -= mem;
        stats_.warm_contexts++;
        stats_.warm_memory_bytes += mem;

        it->second.tier = "warm";
        it->second.metadata.tier = "warm";

        LogLine() << "[SnapLLM] Context '" << handle.id << "' demoted to warm tier" << std::endl;
        return true;
    }

    if (target_tier == "cold" && (current_tier == "hot" || current_tier == "warm")) {
        // Free the memory only once a copy is on disk
        if (it->second.dirty) {
            if (!save_to_disk(it->second)) {
                return false;
            }
            it->second.dirty = false;
            it->second.metadata.saved = true;
        }

        // Use allocator for tier demotion (to SSD = memory free)
        if (allocator_) {
            allocator_->demote(handle.id, MemoryTier::SSD_NVME);
        }

        release_memory_locked(it->second);

        LogLine() << "[SnapLLM] Context '" << handle.id << "' demoted to cold tier (memory freed)" << std::endl;
        return true;
    }

    return false;
}

bool ContextManager::warm(const ContextHandle& handle) {
    return promote(handle, "hot");
}

//=============================================================================
// Statistics
//=============================================================================

size_t ContextManager::memory_usage() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return stats_.total_memory_bytes;
}

size_t ContextManager::count() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return contexts_.size();
}

ContextManager::Stats ContextManager::get_stats() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    Stats stats = stats_;

    // Calculate average latency
    uint64_t count = query_count_.load();
    if (count > 0) {
        stats.avg_query_latency_ms = static_cast<double>(query_latency_sum_.load()) / (count * 1000.0);
    }

    return stats;
}

//=============================================================================
// Configuration
//=============================================================================

void ContextManager::set_memory_limit(size_t bytes) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    memory_limit_bytes_ = bytes;
    enforce_memory_limit_locked("");
}

size_t ContextManager::remove_expired() {
    const auto now = std::chrono::system_clock::now();
    std::vector<ContextHandle> expired;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        for (const auto& [id, entry] : contexts_) {
            if (entry.metadata.ttl_seconds > 0 && entry.metadata.expires_at <= now) {
                expired.push_back(entry.handle);
            }
        }
    }
    size_t removed = 0;
    for (const auto& handle : expired) {
        if (remove(handle)) ++removed;
    }
    return removed;
}

//=============================================================================
// Private Helpers
//=============================================================================

bool ContextManager::save_to_disk(const ContextEntry& entry) {
    if (!entry.kv_cache) {
        return false;
    }
    KVCacheFileHeader header;
    std::memset(&header, 0, sizeof(header));
    std::memcpy(header.magic, "SKVC", sizeof(header.magic));
    header.version = kv_cache_detail::KVC_FORMAT_VERSION;
    if (entry.handle.id.empty() ||
        entry.handle.id.size() >= sizeof(header.context_id) ||
        entry.metadata.model_id.empty()) {
        LogLine(std::cerr) << "[SnapLLM] Refusing to persist cache with invalid identifier length" << std::endl;
        return false;
    }

    // The data never changes, so one copy serves every tier
    const auto path = paths_.get_context_cache_path(entry.handle.id, "cold");

    LogLine() << "[SnapLLM] Saving context '" << entry.handle.id << "' to " << path.string() << std::endl;

    // Create directories if needed
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) {
        LogLine(std::cerr) << "[SnapLLM] Failed to create cache directory: " << ec.message() << std::endl;
        return false;
    }

    header.set_context_id(entry.handle.id);
    header.set_model_id(entry.metadata.model_id);
    header.set_shape(entry.kv_cache->shape);
    const bool raw_state = entry.kv_cache->is_raw_state();
    if (raw_state) header.flags = KVCacheFileHeader::FLAG_RAW_STATE;
    const size_t tensor_size = raw_state ? entry.kv_cache->memory_bytes()
                                         : entry.kv_cache->shape.layer_tensor_size();
    const size_t data_size = raw_state ? tensor_size : entry.kv_cache->shape.total_size();
    if (tensor_size == 0 || data_size == 0 ||
        (!raw_state && entry.kv_cache->layers.size() != entry.kv_cache->shape.num_layers)) {
        LogLine(std::cerr) << "[SnapLLM] Refusing to persist invalid KV cache shape" << std::endl;
        return false;
    }
    for (const auto& layer : entry.kv_cache->layers) {
        if (raw_state) break;
        if (layer.keys.size() != tensor_size || layer.values.size() != tensor_size) {
            LogLine(std::cerr) << "[SnapLLM] Refusing to persist inconsistent KV cache layers" << std::endl;
            return false;
        }
    }

    header.data_size = data_size;
    header.created_timestamp = std::chrono::duration_cast<std::chrono::seconds>(
        entry.metadata.stats.created_at.time_since_epoch()
    ).count();

    header.header_checksum = kv_cache_detail::compute_header_checksum(header);

    size_t validated_tensor_size = 0;
    const auto validation_error = kv_cache_detail::validate_file_header(
        header,
        sizeof(header) + header.data_size,
        validated_tensor_size
    );
    if (validation_error != kv_cache_detail::HeaderValidationError::None ||
        validated_tensor_size != tensor_size) {
        LogLine(std::cerr) << "[SnapLLM] Refusing to persist invalid KV cache: "
                  << kv_cache_detail::validation_error_message(validation_error) << std::endl;
        return false;
    }

    const fs::path temporary_path = temporary_cache_path(path);
    {
        context_file::Writer file(temporary_path, entry.handle.id, keys_);
        bool written = file.begin(header);
        for (const auto& layer : entry.kv_cache->layers) {
            written = written && file.write(layer.keys.data(), layer.keys.size()) &&
                      file.write(layer.values.data(), layer.values.size());
        }
        if (!written || !file.finish()) {
            LogLine(std::cerr) << "[SnapLLM] Context not saved: " << file.error() << std::endl;
            return false;
        }
    }

    if (!replace_file_atomically(temporary_path, path, ec)) {
        LogLine(std::cerr) << "[SnapLLM] Failed to atomically replace cache file: "
                  << ec.message() << std::endl;
        fs::remove(temporary_path, ec);
        return false;
    }

    if (!save_metadata(entry)) {
        fs::remove(path, ec);  // Unusable without its metadata
        return false;
    }
    LogLine() << "[SnapLLM] Context saved successfully" << std::endl;
    return true;
}

bool ContextManager::save_metadata(const ContextEntry& entry) {
    const auto seconds = [](std::chrono::system_clock::time_point time) {
        return std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count();
    };
    const auto path = paths_.get_context_metadata_path(entry.handle.id);
    const ContextMetadata& metadata = entry.metadata;
    const nlohmann::json json = {
        {"context_id", entry.handle.id},
        {"model_id", metadata.model_id},
        {"model_hash", metadata.model_hash},
        {"precision", cache_precision_name(metadata.precision)},
        {"name", metadata.name},
        {"source", metadata.source},
        {"content_hash", metadata.content_hash},
        {"priority", metadata.priority},
        {"token_count", metadata.token_count},
        {"storage_size_bytes", metadata.storage_size_bytes},
        {"created_at", seconds(metadata.stats.created_at)},
        {"ttl_seconds", metadata.ttl_seconds},
        {"expires_at", metadata.ttl_seconds > 0 ? seconds(metadata.expires_at) : 0}
    };
    std::string error;
    const auto sealed = keys_.seal(json.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                                   details_of(entry.handle.id), error);
    if (!sealed) {
        LogLine(std::cerr) << "[SnapLLM] Context not saved: " << error << std::endl;
        return false;
    }
    const nlohmann::json content = {{"version", 2}, {"sealed", encryption::to_base64(*sealed)}};
    if (!security::write_private_file(path, content.dump() + "\n")) {
        LogLine(std::cerr) << "[SnapLLM] Failed to write context metadata" << std::endl;
        return false;
    }
    return true;
}

bool ContextManager::load_from_disk(const std::string& context_id, ContextEntry& entry) {
    // Try each tier
    for (const auto& tier : {"hot", "warm", "cold"}) {
        auto path = paths_.get_context_cache_path(context_id, tier);
        if (!fs::exists(path)) {
            continue;
        }

        LogLine() << "[SnapLLM] Loading context '" << context_id << "' from " << path.string() << std::endl;

        context_file::Reader file(path, context_id, keys_);
        KVCacheFileHeader header;
        if (!file.begin(header) || (!file.encrypted() && !entry.readable)) {
            LogLine(std::cerr) << "[SnapLLM] The file of the context is damaged, or its key is missing" << std::endl;
            continue;
        }

        size_t tensor_size = 0;
        const auto validation_error =
            kv_cache_detail::validate_file_header(header, file.plain_size(), tensor_size);
        if (validation_error != kv_cache_detail::HeaderValidationError::None) {
            LogLine(std::cerr) << "[SnapLLM] Invalid KV cache file: "
                      << kv_cache_detail::validation_error_message(validation_error) << std::endl;
            continue;
        }
        if (!identifiers_match(header, context_id, entry.metadata.model_id)) {
            LogLine(std::cerr) << "[SnapLLM] KV cache identifier mismatch" << std::endl;
            continue;
        }

        std::shared_ptr<KVCache> kv_cache;
        try {
            kv_cache = std::make_shared<KVCache>();
            kv_cache->context_id = header.get_context_id();
            kv_cache->model_id = entry.metadata.model_id;
            kv_cache->shape = header.get_shape();
            if (header.is_raw_state()) {
                kv_cache->layers.resize(1);
                kv_cache->layers[0].keys.resize(tensor_size);
            } else {
                kv_cache->allocate();
            }
        } catch (const std::bad_alloc&) {
            LogLine(std::cerr) << "[SnapLLM] Insufficient memory to load KV cache" << std::endl;
            continue;
        } catch (const std::length_error&) {
            LogLine(std::cerr) << "[SnapLLM] KV cache allocation exceeds platform limits" << std::endl;
            continue;
        }
        if (!header.is_raw_state() && kv_cache->layers.size() != header.num_layers) {
            LogLine(std::cerr) << "[SnapLLM] Failed to allocate KV cache layers" << std::endl;
            continue;
        }

        kv_cache_detail::CRC32 data_checksum;
        bool read_succeeded = true;
        for (auto& layer : kv_cache->layers) {
            if (layer.keys.size() != tensor_size ||
                layer.values.size() != (header.is_raw_state() ? 0 : tensor_size) ||
                !file.read(layer.keys.data(), layer.keys.size()) ||
                !file.read(layer.values.data(), layer.values.size())) {
                read_succeeded = false;
                break;
            }
            if (file.encrypted()) continue;  // Changes were noticed when it was decrypted
            data_checksum.update(layer.keys.data(), layer.keys.size());
            data_checksum.update(layer.values.data(), layer.values.size());
        }
        if (!read_succeeded) {
            LogLine(std::cerr) << "[SnapLLM] The data of the context is damaged or incomplete" << std::endl;
            continue;
        }
        if (!file.encrypted() && data_checksum.value() != header.data_checksum) {
            LogLine(std::cerr) << "[SnapLLM] KV cache data checksum mismatch" << std::endl;
            continue;
        }

        // Fill entry
        entry.handle.id = context_id;
        entry.handle.valid = true;
        entry.kv_cache = std::move(kv_cache);
        entry.tier = "warm";  // Loaded from disk goes to warm
        entry.dirty = false;

        entry.metadata.id = context_id;
        entry.metadata.shape = header.get_shape();
        entry.metadata.token_count = header.sequence_length;
        entry.metadata.tier = "warm";
        entry.metadata.storage_size_bytes = header.data_size;
        entry.metadata.status = ResourceStatus::Ready;

        LogLine() << "[SnapLLM] Context loaded: " << entry.kv_cache->shape.sequence_length
                  << " tokens, " << (entry.kv_cache->memory_bytes() / (1024 * 1024)) << " MB" << std::endl;

        return true;
    }

    return false;
}

void ContextManager::restore_persisted_contexts() {
    // Scan metadata folder for persisted contexts
    auto metadata_path = paths_.contexts / "metadata";
    if (!fs::exists(metadata_path)) {
        LogLine() << "[SnapLLM] No persisted contexts found" << std::endl;
        return;
    }

    // Left behind if SnapLLM was ended while it wrote a file
    for (const auto& folder : {paths_.contexts_hot, paths_.contexts_warm, paths_.contexts_cold}) {
        std::error_code problem;
        for (fs::directory_iterator file(folder, problem), end; !problem && file != end; file.increment(problem)) {
            std::error_code ignored;
            if (file->path().filename().string().find(".kvc.tmp.") != std::string::npos) fs::remove(file->path(), ignored);
        }
    }

    std::vector<std::string> earlier;
    int restored_count = 0;
    uintmax_t aggregate_metadata_bytes = 0;

    size_t scanned_entries = 0;
    for (const auto& entry : fs::directory_iterator(metadata_path)) {
        if (++scanned_entries > kMaximumPersistedContexts) {
            LogLine(std::cerr) << "[SnapLLM] Persisted context limit reached; remaining metadata skipped"
                      << std::endl;
            break;
        }
        if (entry.path().extension() != ".json") {
            continue;
        }
        std::error_code size_error;
        const auto metadata_size = fs::file_size(entry.path(), size_error);
        if (size_error || metadata_size > kMaximumContextMetadataBytes) {
            LogLine(std::cerr) << "[SnapLLM] Skipping oversized or unreadable context metadata: "
                      << entry.path().filename().string() << std::endl;
            continue;
        }
        if (aggregate_metadata_bytes >
            kMaximumAggregateContextMetadataBytes - metadata_size) {
            LogLine(std::cerr) << "[SnapLLM] Aggregate persisted metadata limit reached"
                      << std::endl;
            break;
        }
        aggregate_metadata_bytes += metadata_size;

        std::string context_id = entry.path().stem().string();
        if (!is_safe_metadata_identifier(context_id)) {
            continue;
        }

        // Read metadata JSON
        std::ifstream meta_file(entry.path());
        if (!meta_file) {
            continue;
        }

        std::string json_content((std::istreambuf_iterator<char>(meta_file)),
                                  std::istreambuf_iterator<char>());
        meta_file.close();

        std::string model_id;
        int token_count = 0;
        ContextMetadata saved;
        bool readable = false;
        try {
            auto metadata = nlohmann::json::parse(json_content);
            if (metadata.is_object() && metadata.contains("sealed")) {
                const auto sealed = metadata["sealed"].is_string()
                    ? encryption::from_base64(metadata["sealed"].get_ref<const std::string&>()) : std::nullopt;
                const auto plain = sealed ? keys_.open(*sealed, details_of(context_id)) : std::nullopt;
                if (!plain) {
                    ++unreadable_;
                    continue;
                }
                metadata = nlohmann::json::parse(*plain);
            } else {
                readable = true;
            }
            if (!metadata.is_object() ||
                metadata.value("context_id", std::string()) != context_id) {
                continue;
            }
            model_id = metadata.value("model_id", std::string());
            token_count = metadata.value("token_count", 0);
            saved.name = metadata.value("name", context_id);
            saved.source = metadata.value("source", std::string());
            saved.content_hash = metadata.value("content_hash", std::string());
            saved.model_hash = metadata.value("model_hash", std::string());
            saved.priority = metadata.value("priority", std::string("normal"));
            saved.precision = parse_cache_precision(
                metadata.value("precision", std::string())).value_or(CachePrecision::FP16);
            saved.ttl_seconds = metadata.value("ttl_seconds", 0U);
            const auto time = [&metadata](const char* key) {
                return std::chrono::system_clock::time_point(
                    std::chrono::seconds(metadata.value(key, std::int64_t{0})));
            };
            saved.stats.created_at = saved.stats.last_accessed = time("created_at");
            saved.expires_at = time("expires_at");
        } catch (const nlohmann::json::exception&) {
            continue;
        }
        if (model_id.empty() || model_id.size() > 255 || token_count < 0) {
            continue;
        }

        // Check if KV cache file exists
        bool has_kv_file = false;
        size_t storage_size = 0;
        for (const auto& t : {"hot", "warm", "cold"}) {
            auto kv_path = paths_.get_context_cache_path(context_id, t);
            if (fs::exists(kv_path)) {
                context_file::Reader cache_file(kv_path, context_id, keys_);
                KVCacheFileHeader header;
                if (cache_file.begin(header)) {
                    size_t tensor_size = 0;
                    if (kv_cache_detail::validate_file_header(
                            header, cache_file.plain_size(), tensor_size) ==
                            kv_cache_detail::HeaderValidationError::None &&
                        identifiers_match(header, context_id, model_id)) {
                        has_kv_file = true;
                        readable = readable || !cache_file.encrypted();
                        storage_size = static_cast<size_t>(header.data_size);
                        break;
                    }
                }
            }
        }

        if (!has_kv_file) {
            ++unreadable_;
            continue;
        }

        // Register in context index (don't load KV data yet - lazy loading)
        ContextEntry ctx_entry;
        ctx_entry.handle.id = context_id;
        ctx_entry.handle.valid = true;
        ctx_entry.tier = "cold";  // Start as cold (on disk)
        ctx_entry.dirty = false;
        ctx_entry.readable = readable;
        if (readable) earlier.push_back(context_id);
        ctx_entry.kv_cache = nullptr;  // Not loaded yet

        ctx_entry.metadata = std::move(saved);
        ctx_entry.metadata.saved = true;
        ctx_entry.metadata.id = context_id;
        ctx_entry.metadata.model_id = model_id;
        ctx_entry.metadata.token_count = token_count;
        ctx_entry.metadata.tier = "cold";
        ctx_entry.metadata.storage_size_bytes = storage_size;
        ctx_entry.metadata.status = ResourceStatus::Evicted;

        if (!ctx_entry.metadata.content_hash.empty()) {
            hash_index_[model_id + ":" + ctx_entry.metadata.content_hash] = context_id;
        }
        contexts_[context_id] = std::move(ctx_entry);
        stats_.total_contexts++;
        stats_.cold_contexts++;
        stats_.cold_memory_bytes += storage_size;
        restored_count++;
    }

    const size_t expired = remove_expired();
    LogLine() << "[SnapLLM] Restored " << restored_count - static_cast<int>(expired)
              << " saved contexts" << std::endl;
    if (unreadable_ > 0) {
        LogLine(std::cerr) << "[SnapLLM] " << unreadable_ << " saved contexts cannot be opened, because they are "
                  << "damaged or their key is missing" << std::endl;
    }
    if (!earlier.empty()) {
        background_tasks_.submit([this, earlier]() { encrypt_earlier_files(earlier); });
    }
}

void ContextManager::encrypt_earlier_files(const std::vector<std::string>& context_ids) {
    LogLine() << "[SnapLLM] Encrypting " << context_ids.size() << " saved contexts of an earlier version" << std::endl;
    size_t failed = 0;
    for (const auto& id : context_ids) {
        if (stopping_) return;  // The rest follows after the next start
        try {
            if (!encrypt_earlier_file(id)) ++failed;
        } catch (const std::exception&) {
            ++failed;
        }
    }
    if (stopping_) return;
    if (failed == 0) {
        LogLine() << "[SnapLLM] Saved contexts are encrypted now" << std::endl;
    } else {
        LogLine(std::cerr) << "[SnapLLM] " << failed << " saved contexts could not be encrypted and are still "
                  << "readable. SnapLLM tries it again at the next start" << std::endl;
    }
}

ContextManager::Copied ContextManager::encrypt_copy(
    const std::string& context_id, const fs::path& source, const fs::path& copy) {
    context_file::Reader input(source, context_id, keys_);
    KVCacheFileHeader header;
    size_t tensor_size = 0;
    if (!input.begin(header) ||
        kv_cache_detail::validate_file_header(header, input.plain_size(), tensor_size) !=
            kv_cache_detail::HeaderValidationError::None) {
        return Copied::No;
    }
    if (input.encrypted()) return Copied::AlreadyEncrypted;
    context_file::Writer output(copy, context_id, keys_);
    KVCacheFileHeader changed = header;
    changed.data_checksum = 0;
    changed.header_checksum = kv_cache_detail::compute_header_checksum(changed);
    bool written = output.begin(changed);
    kv_cache_detail::CRC32 checksum;
    std::vector<char> data(4 * 1024 * 1024);
    for (uint64_t left = header.data_size; written && left > 0;) {
        if (stopping_ || stop_encrypting_) return Copied::No;
        const auto count = static_cast<size_t>((std::min<uint64_t>)(left, data.size()));
        written = input.read(data.data(), count) && output.write(data.data(), count);
        checksum.update(data.data(), count);
        left -= count;
    }
    // A damaged file stays as it is, so that the damage is still noticed
    return written && checksum.value() == header.data_checksum && output.finish() ? Copied::Yes : Copied::No;
}

bool ContextManager::encrypt_earlier_file(const std::string& context_id) {
    fs::path source;
    const fs::path destination = paths_.get_context_cache_path(context_id, "cold");
    const fs::path temporary = temporary_cache_path(destination);
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        if (contexts_.count(context_id) == 0) return true;  // Deleted meanwhile
        for (const auto& tier : {"hot", "warm", "cold"}) {
            std::error_code ignored;
            source = paths_.get_context_cache_path(context_id, tier);
            if (fs::exists(source, ignored)) break;
        }
        std::lock_guard<std::mutex> encrypting(encrypting_mutex_);
        encrypting_ = context_id;
        stop_encrypting_ = false;
    }
    // Without the lock, so that contexts can be used meanwhile. The data of a context never changes.
    const auto done = [this] {
        std::lock_guard<std::mutex> encrypting(encrypting_mutex_);
        encrypting_.clear();
        encrypting_changed_.notify_all();
    };
    Copied copied = Copied::No;
    try {
        copied = encrypt_copy(context_id, source, temporary);
    } catch (...) {
        done();
        throw;
    }
    done();

    std::unique_lock<std::shared_mutex> lock(mutex_);
    std::error_code problem;
    const auto found = contexts_.find(context_id);
    if (found == contexts_.end()) {
        fs::remove(temporary, problem);
        return true;
    }
    if (copied == Copied::No) return false;
    if (copied == Copied::Yes) {
        if (!replace_file_atomically(temporary, destination, problem)) {
            fs::remove(temporary, problem);
            return false;
        }
        if (source != destination && !fs::remove(source, problem)) return false;
    }
    if (!save_metadata(found->second)) return false;
    found->second.readable = false;
    return true;
}

void ContextManager::update_access_locked(const std::string& context_id) {
    auto it = contexts_.find(context_id);
    if (it != contexts_.end()) {
        it->second.metadata.stats.last_accessed = std::chrono::system_clock::now();
        it->second.metadata.stats.access_count++;
        if (it->second.kv_cache) {
            it->second.kv_cache->touch();
        }
    }
}

void ContextManager::record_cache_miss() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    stats_.cache_misses++;
}

void ContextManager::record_query_success(double latency_ms) {
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        stats_.queries_total++;
        stats_.cache_hits++;
    }
    if (latency_ms > 0.0) {
        query_latency_sum_.fetch_add(
            static_cast<uint64_t>(latency_ms * 1000),
            std::memory_order_relaxed);
        query_count_.fetch_add(1, std::memory_order_relaxed);
    }
}

//=============================================================================
// MCB Auto-Context Operations (Model Context Bucket)
//=============================================================================

std::string ContextManager::compute_content_hash(const std::string& content) {
    unsigned char digest[SHA256_DIGEST_SIZE]{};
    sha256_hash(
        digest,
        reinterpret_cast<const unsigned char*>(content.data()),
        content.size());
    std::stringstream ss;
    ss << std::hex << std::setfill('0');
    for (const unsigned char byte : digest) {
        ss << std::setw(2) << static_cast<unsigned int>(byte);
    }
    return ss.str();
}

std::optional<ContextHandle> ContextManager::find_by_hash(
    const std::string& model_id,
    const std::string& content_hash
) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    // Build lookup key: model_id:content_hash
    std::string key = model_id + ":" + content_hash;

    auto it = hash_index_.find(key);
    if (it == hash_index_.end()) {
        return std::nullopt;
    }

    // Get the context handle
    auto ctx_it = contexts_.find(it->second);
    if (ctx_it == contexts_.end()) {
        return std::nullopt;
    }

    return ctx_it->second.handle;
}

ContextHandle ContextManager::find_or_create(
    const std::string& model_id,
    const std::string& content,
    const std::string& name
) {
    ContextSpec spec;
    spec.content = content;
    spec.model_id = model_id;
    spec.name = name;
    spec.priority = "high";
    return ingest_sync(spec);
}

} // namespace snapllm
