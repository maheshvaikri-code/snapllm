#include "snapllm/context_file.h"
#include "snapllm/context_manager.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

int failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

void test_shutdown_joins_owned_task() {
    snapllm::context_detail::BackgroundTaskGroup tasks;
    std::promise<void> started;
    std::promise<void> release;
    std::atomic<bool> completed{false};

    auto release_future = release.get_future().share();
    auto result = tasks.submit([&]() {
        started.set_value();
        release_future.wait();
        completed.store(true, std::memory_order_release);
        return 42;
    });

    started.get_future().wait();
    release.set_value();
    tasks.shutdown();

    expect(completed.load(std::memory_order_acquire),
           "shutdown must join manager-owned work");
    expect(result.get() == 42, "joined task must preserve its future result");
}

void test_content_hash_is_sha256() {
    expect(
        snapllm::ContextManager::compute_content_hash("abc") ==
            "ba7816bf8f01cfea414140de5dae2223"
            "b00361a396177a9cb410ff61f20015ad",
        "content hashes must be canonical SHA-256");
    expect(
        snapllm::ContextManager::compute_content_hash("").size() == 64,
        "content hashes must contain 64 hexadecimal characters");
}

void test_task_failure_is_propagated() {
    snapllm::context_detail::BackgroundTaskGroup tasks;
    auto result = tasks.submit([]() -> int {
        throw std::runtime_error("expected");
    });
    tasks.shutdown();

    bool caught = false;
    try {
        static_cast<void>(result.get());
    } catch (const std::runtime_error&) {
        caught = true;
    }
    expect(caught, "task exceptions must be delivered through the future");
}

void test_shutdown_rejects_new_work() {
    snapllm::context_detail::BackgroundTaskGroup tasks;
    tasks.shutdown();

    bool rejected = false;
    try {
        static_cast<void>(tasks.submit([] {}));
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    expect(rejected, "shutdown task groups must reject new work");
}

void test_query_failure_state_is_explicit() {
    snapllm::ContextQueryResult result;
    expect(result.ok(), "default query result should represent success");

    result.status = snapllm::ContextQueryResult::Status::ContextNotFound;
    result.error_message = "context not found";
    expect(!result.ok(), "typed query failure must not report success");
    expect(!result.error_message.empty(), "typed failure should carry context");
}

void test_cold_restore_promote_and_remove_accounting() {
    namespace fs = std::filesystem;
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root =
        fs::temp_directory_path() / ("snapllm-context-lifecycle-" + std::to_string(unique));
    const auto paths = snapllm::WorkspacePaths::from_home(root);
    for (const auto& directory : paths.get_required_directories()) {
        fs::create_directories(directory);
    }

    const std::string context_id = "ctx_restored";
    snapllm::KVCacheShape shape;
    shape.num_layers = 1;
    shape.num_heads = 1;
    shape.head_dim = 2;
    shape.sequence_length = 2;
    shape.dtype = snapllm::KVDataType::FP16;

    snapllm::KVCacheFileHeader header;
    header.set_context_id(context_id);
    header.set_model_id("model_test");
    header.set_shape(shape);
    header.data_size = shape.total_size();
    std::vector<std::byte> data(header.data_size, std::byte{0x2a});
    header.data_checksum =
        snapllm::kv_cache_detail::compute_checksum(data.data(), data.size());
    header.header_checksum =
        snapllm::kv_cache_detail::compute_header_checksum(header);

    {
        std::ofstream cache(
            paths.get_context_cache_path(context_id, "cold"),
            std::ios::binary | std::ios::trunc);
        cache.write(reinterpret_cast<const char*>(&header), sizeof(header));
        cache.write(reinterpret_cast<const char*>(data.data()),
                    static_cast<std::streamsize>(data.size()));
    }
    {
        std::ofstream metadata(paths.get_context_metadata_path(context_id));
        metadata << "{\"context_id\":\"" << context_id
                 << "\",\"model_id\":\"model_test\",\"token_count\":2,"
                    "\"tier\":\"cold\",\"storage_size_bytes\":"
                 << header.data_size << "}";
    }

    {
        snapllm::encryption::SecretBox secrets(root);
        snapllm::DocumentKeys keys(root / "document_keys.json", secrets);
        snapllm::ContextManager manager(nullptr, paths, keys, nullptr);
        snapllm::ContextHandle handle;
        handle.id = context_id;
        handle.valid = true;
        const auto restored = manager.get_stats();
        expect(restored.total_contexts == 1 && restored.cold_contexts == 1,
               "restored context must start in the cold tier");
        expect(restored.cold_memory_bytes == header.data_size,
               "restored cold bytes must be accounted");

        expect(manager.promote(handle, "hot"),
               "cold context must load and promote to hot");
        const auto promoted = manager.get_stats();
        expect(promoted.hot_contexts == 1 && promoted.warm_contexts == 0 &&
                   promoted.cold_contexts == 0,
               "promotion must transfer tier counts exactly once");
        expect(promoted.hot_memory_bytes == header.data_size &&
                   promoted.warm_memory_bytes == 0 &&
                   promoted.cold_memory_bytes == 0 &&
                   promoted.total_memory_bytes == header.data_size,
               "promotion must transfer memory accounting without underflow");

        expect(manager.demote(handle, "cold"),
               "hot context must demote to cold tier");
        const auto demoted = manager.get_stats();
        expect(demoted.hot_contexts == 0,
               "demotion must release the hot context count");
        expect(demoted.cold_contexts == 1,
               "demotion must add one cold context");
        expect(demoted.total_memory_bytes == 0,
               "demotion must release resident memory");
        expect(fs::exists(paths.get_context_cache_path(context_id, "cold")),
               "demotion must persist the cache in the cold tier");
        expect(!fs::exists(paths.get_context_cache_path(context_id, "hot")),
               "demotion must remove the stale hot-tier cache");

        expect(manager.remove(handle), "restored context must be removable");
        const auto removed = manager.get_stats();
        expect(removed.total_contexts == 0 && removed.total_memory_bytes == 0 &&
                   removed.hot_memory_bytes == 0,
               "remove must release restored context accounting");
    }

    std::error_code cleanup_error;
    fs::remove_all(root, cleanup_error);
    expect(!cleanup_error, "temporary lifecycle workspace cleanup");
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

void write_file(const std::filesystem::path& path, const std::string& content) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << content;
}

void test_encrypted_context_files() {
    namespace fs = std::filesystem;
    using namespace snapllm;
    const fs::path root = fs::temp_directory_path() / ("snapllm-context-file-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    encryption::SecretBox secrets(root);
    DocumentKeys keys(root / "document_keys.json", secrets);
    const fs::path file = root / "state";
    constexpr size_t part = 4 * 1024 * 1024;

    const auto save = [&](const std::string& data, size_t step) {
        KVCacheFileHeader header;
        header.set_context_id("ctx_a");
        header.data_size = data.size();
        context_file::Writer output(file, "ctx_a", keys);
        bool written = output.begin(header);
        for (size_t i = 0; i < data.size(); i += step) {
            written = written && output.write(data.data() + i, (std::min)(step, data.size() - i));
        }
        return written && output.finish();
    };
    const auto load = [&](const std::string& id, size_t step) -> std::string {
        context_file::Reader input(file, id, keys);
        KVCacheFileHeader header;
        if (!input.begin(header) || !input.encrypted() ||
            input.plain_size() != sizeof(header) + header.data_size) return "unreadable";
        std::string data(header.data_size, '\0');
        for (size_t i = 0; i < data.size(); i += step) {
            if (!input.read(data.data() + i, (std::min)(step, data.size() - i))) return "damaged";
        }
        char more;
        return input.read(&more, 1) ? "too long" : data;
    };
    std::string data;
    for (const size_t size : {size_t{1}, part - 1, part, part + 1, 2 * part, 2 * part + 12345}) {
        while (data.size() < size) data += static_cast<char>(data.size() * 7 + data.size() / 251);
        data.resize(size);
        expect(save(data, 1000003) && load("ctx_a", 777777) == data && load("ctx_a", size) == data,
               "a file is read as it was written");
        expect(save(data, size) && load("ctx_a", 5000000) == data, "a file is written at once");
    }
#ifndef _WIN32
    expect((fs::status(file).permissions() & fs::perms::others_all) == fs::perms::none &&
               (fs::status(file).permissions() & fs::perms::group_all) == fs::perms::none, "a file is private");
#endif
    const std::string whole = read_file(file);
    expect(whole.find(data.substr(100, 40)) == std::string::npos, "a file is not readable");
    expect(load("ctx_b", part) == "unreadable", "the file of another context is not opened");
    const size_t sealed_part = part + DocumentKeys::kAddedBytes;
    const size_t first = 18 + sizeof(KVCacheFileHeader) + DocumentKeys::kAddedBytes;
    for (const size_t position : {size_t{30}, size_t{100}, first + 100, first + sealed_part + 100, whole.size() - 1}) {
        std::string changed = whole;
        changed[position] ^= 1;
        write_file(file, changed);
        const auto read = load("ctx_a", part);
        expect(read == "unreadable" || read == "damaged", "a changed file is noticed");
    }
    write_file(file, whole.substr(0, first) + whole.substr(first + sealed_part, sealed_part) +
                     whole.substr(first, sealed_part) + whole.substr(first + 2 * sealed_part));
    expect(load("ctx_a", part) == "damaged", "exchanged parts are noticed");
    for (const size_t size : {size_t{0}, size_t{10}, first - 1, first, first + sealed_part, first + sealed_part + 20,
                              whole.size() - 1}) {
        write_file(file, whole.substr(0, size));
        expect(load("ctx_a", part) == "unreadable", "a file that was cut off is noticed");
    }
    {
        context_file::Writer output(root / "unfinished", "ctx_a", keys);
        expect(output.begin({}) && output.write("a", 1), "start a file");
    }
    expect(!fs::exists(root / "unfinished"), "an unfinished file is deleted");
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

void test_contexts_of_earlier_versions_are_encrypted() {
    namespace fs = std::filesystem;
    using namespace snapllm;
    const fs::path root = fs::temp_directory_path() / ("snapllm-context-earlier-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto paths = WorkspacePaths::from_home(root);
    for (const auto& directory : paths.get_required_directories()) fs::create_directories(directory);

    const std::string text = "Readable text in the state of a model. ";
    std::string state;
    while (state.size() < 9 * 1024 * 1024) state += text;
    const auto write_earlier = [&](const std::string& id, const char* tier, bool damaged) {
        KVCacheShape shape;
        shape.num_layers = shape.num_heads = shape.head_dim = 1;
        shape.sequence_length = 2;
        KVCacheFileHeader header;
        header.set_context_id(id);
        header.set_model_id("model_test");
        header.set_shape(shape);
        header.flags = KVCacheFileHeader::FLAG_RAW_STATE;
        header.data_size = state.size();
        header.data_checksum = kv_cache_detail::compute_checksum(state.data(), state.size()) + (damaged ? 1 : 0);
        header.header_checksum = kv_cache_detail::compute_header_checksum(header);
        write_file(paths.get_context_cache_path(id, tier),
                   std::string(reinterpret_cast<const char*>(&header), sizeof(header)) + state);
        write_file(paths.get_context_metadata_path(id),
                   R"({"context_id":")" + id + R"(","model_id":"model_test","token_count":2,"name":"Secret plans",)"
                   R"("content_hash":"hash-)" + id + R"("})");
    };
    write_earlier("ctx_one", "cold", false);
    write_earlier("ctx_two", "hot", false);
    write_earlier("ctx_damaged", "cold", true);
    std::map<std::string, uintmax_t> size_before;
    for (const char* id : {"ctx_one", "ctx_two"}) size_before[id] = fs::file_size(paths.get_context_metadata_path(id));
    const fs::path left_behind = paths.contexts_cold / "ctx_one.kvc.tmp.1234";
    write_file(left_behind, "unfinished");

    encryption::SecretBox secrets(root);
    const auto encrypted = [&](const std::string& id) {
        const auto cache = read_file(paths.get_context_cache_path(id, "cold"));
        const auto details = read_file(paths.get_context_metadata_path(id));
        return !cache.empty() && cache.find(text) == std::string::npos &&
               details.find("Secret plans") == std::string::npos && details.find("content_hash") == std::string::npos;
    };
    const auto holds_state = [&](ContextManager& manager, const std::string& id) {
        ContextHandle handle;
        handle.id = id;
        handle.valid = true;
        const auto cache = manager.get_kv_cache(handle);
        const auto metadata = manager.get_metadata(handle);
        return cache && metadata && metadata->name == "Secret plans" && cache->layers[0].keys.size() == state.size() &&
               std::memcmp(cache->layers[0].keys.data(), state.data(), state.size()) == 0;
    };
    {
        DocumentKeys keys(root / "document_keys.json", secrets);
        ContextManager manager(nullptr, paths, keys, nullptr);
        expect(manager.count() == 3 && manager.unreadable() == 0, "contexts of an earlier version are there");
        expect(!fs::exists(left_behind), "unfinished files are deleted");
        expect(holds_state(manager, "ctx_two"), "they can be used at once");
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        // Without opening the files: on Windows, they could not be replaced then
        const auto waiting = [&](const std::string& id) {
            std::error_code ignored;
            return fs::file_size(paths.get_context_metadata_path(id), ignored) == size_before.at(id);
        };
        while ((waiting("ctx_one") || waiting("ctx_two")) && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        expect(encrypted("ctx_one") && encrypted("ctx_two"), "they are encrypted in the background");
        expect(holds_state(manager, "ctx_one"), "and can still be read");
    }
    expect(!fs::exists(paths.get_context_cache_path("ctx_two", "hot")), "the readable file is gone");
    {
        DocumentKeys keys(root / "document_keys.json", secrets);
        ContextManager manager(nullptr, paths, keys, nullptr);
        expect(manager.count() == 3 && holds_state(manager, "ctx_one") && holds_state(manager, "ctx_two"),
               "encrypted contexts survive a restart");
        ContextHandle damaged;
        damaged.id = "ctx_damaged";
        damaged.valid = true;
        expect(!manager.get_kv_cache(damaged), "damage is not hidden by encrypting");
        expect(manager.remove(damaged), "a damaged context can be deleted");
    }
    for (int delay = 0; delay < 20; ++delay) {
        write_earlier("ctx_deleted", "cold", delay % 2 == 1);
        DocumentKeys keys(root / "document_keys.json", secrets);
        ContextManager manager(nullptr, paths, keys, nullptr);
        std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        ContextHandle handle;
        handle.id = "ctx_deleted";
        handle.valid = true;
        expect(manager.remove(handle) && !fs::exists(paths.get_context_cache_path("ctx_deleted", "cold")) &&
                   !fs::exists(paths.get_context_metadata_path("ctx_deleted")),
               "a context can be deleted while it is encrypted");
    }
    for (const auto& file : fs::directory_iterator(paths.contexts_cold)) {
        expect(file.path().filename().string().find("ctx_deleted") == std::string::npos, "nothing of it is left");
    }
    const auto details = read_file(paths.get_context_metadata_path("ctx_one"));
    write_file(paths.get_context_metadata_path("ctx_one"), read_file(paths.get_context_metadata_path("ctx_two")));
    {
        DocumentKeys keys(root / "document_keys.json", secrets);
        ContextManager manager(nullptr, paths, keys, nullptr);
        expect(manager.count() == 1 && manager.unreadable() == 1, "details of another context are not used");
    }
    write_file(paths.get_context_metadata_path("ctx_one"), details);
    {
        DocumentKeys none(root / "other_keys.json", secrets);
        ContextManager manager(nullptr, paths, none, nullptr);
        expect(manager.count() == 0 && manager.unreadable() == 2 && encrypted("ctx_one"),
               "without the key nothing is deleted");
    }
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

void test_unknown_model_ingest_fails_without_allocation() {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("snapllm-context-unknown-model-" + std::to_string(unique));
    const auto paths = snapllm::WorkspacePaths::from_home(root);
    for (const auto& directory : paths.get_required_directories()) {
        std::filesystem::create_directories(directory);
    }

    {
        snapllm::encryption::SecretBox secrets(root);
        snapllm::DocumentKeys keys(root / "document_keys.json", secrets);
        snapllm::ContextManager manager(nullptr, paths, keys, nullptr);
        snapllm::ContextSpec spec(std::string(1024 * 1024, 'x'), "missing-model");
        const auto handle = manager.ingest_sync(spec);
        expect(!handle.valid, "unknown-model ingest must fail closed");
        const auto stats = manager.get_stats();
        expect(stats.total_contexts == 0 && stats.total_memory_bytes == 0,
               "unknown-model ingest must not publish or allocate a context");
    }

    std::error_code cleanup_error;
    std::filesystem::remove_all(root, cleanup_error);
    expect(!cleanup_error, "unknown-model temporary workspace cleanup");
}

} // namespace

int main() {
    test_content_hash_is_sha256();
    test_shutdown_joins_owned_task();
    test_task_failure_is_propagated();
    test_shutdown_rejects_new_work();
    test_query_failure_state_is_explicit();
    test_cold_restore_promote_and_remove_accounting();
    test_encrypted_context_files();
    test_contexts_of_earlier_versions_are_encrypted();
    test_unknown_model_ingest_fails_without_allocation();

    if (failures != 0) {
        std::cerr << failures << " context lifecycle test(s) failed\n";
        return 1;
    }
    std::cout << "All context lifecycle tests passed\n";
    return 0;
}
