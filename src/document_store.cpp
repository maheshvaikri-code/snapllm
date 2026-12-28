#include "snapllm/document_store.h"
#include "snapllm/log_line.h"

#include "snapllm/saved_file.h"
#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>

namespace snapllm {
namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

constexpr int kFileVersion = 1;        ///< Of the content
constexpr int kSealedVersion = 2;      ///< Of collection.json, whose content is encrypted
constexpr const char* kIndexFile = "collection.json";
constexpr const char* kDocumentEnding = ".document";
constexpr const char* kCollectionStart = "col_";
constexpr const char* kDocumentStart = "doc_";
constexpr size_t kMaxDimensions = 65536;

std::string new_id(const char* start) { return start + security::generate_api_key().substr(0, 16); }

/// Ids become names of files, so nothing else is accepted.
bool is_id(const std::string& text, const std::string& start) {
    return text.size() == start.size() + 16 && text.compare(0, start.size(), start) == 0 &&
           text.find_first_not_of("0123456789abcdef", start.size()) == std::string::npos;
}

std::string dump(const json& content) { return content.dump(-1, ' ', false, json::error_handler_t::replace); }

json to_json(const DocumentCollection& collection) {
    json documents = json::array();
    for (const auto& document : collection.documents) {
        documents.push_back({{"id", document.id}, {"name", document.name}, {"created_at", document.created_at},
                             {"bytes", document.bytes}, {"passages", document.passages}});
    }
    return {{"version", kFileVersion}, {"id", collection.id}, {"name", collection.name},
            {"owner", collection.owner}, {"shared", collection.shared}, {"created_at", collection.created_at},
            {"model", collection.model}, {"model_hash", collection.model_hash},
            {"dimensions", collection.dimensions}, {"passage_size", collection.passage_size},
            {"document_prefix", collection.prefixes.document}, {"question_prefix", collection.prefixes.question},
            {"documents", std::move(documents)}};
}

DocumentCollection from_json(const json& content) {
    if (content.at("version").get<int>() != kFileVersion) throw std::runtime_error("unknown version");
    DocumentCollection collection;
    collection.id = content.at("id").get<std::string>();
    collection.name = content.at("name").get<std::string>();
    collection.owner = content.at("owner").get<std::string>();
    collection.shared = content.at("shared").get<bool>();
    collection.created_at = content.at("created_at").get<int64_t>();
    collection.model = content.at("model").get<std::string>();
    collection.model_hash = content.at("model_hash").get<std::string>();
    collection.dimensions = content.at("dimensions").get<uint64_t>();
    collection.passage_size = content.at("passage_size").get<uint64_t>();
    collection.prefixes = {content.at("document_prefix").get<std::string>(), content.at("question_prefix").get<std::string>()};
    for (const auto& item : content.at("documents")) {
        DocumentInfo document{item.at("id").get<std::string>(), item.at("name").get<std::string>(),
                              item.at("created_at").get<int64_t>(), item.at("bytes").get<uint64_t>(),
                              item.at("passages").get<uint64_t>()};
        if (!is_id(document.id, kDocumentStart)) throw std::runtime_error("wrong document id");
        collection.documents.push_back(std::move(document));
    }
    return collection;
}

std::string read_file(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

// A file only opens in its own place, so that nobody can exchange them
std::string context_of(const std::string& collection) { return "collection " + collection; }
std::string context_of(const std::string& collection, const std::string& document) {
    return "document " + collection + " " + document;
}

}  // namespace

uint64_t DocumentCollection::passages() const {
    uint64_t count = 0;
    for (const auto& document : documents) count += document.passages;
    return count;
}

std::string document_to_file(const Document& document) {
    json passages = json::array();
    for (const auto& passage : document.passages) passages.push_back({passage.start, passage.size, passage.page});
    std::string content = dump({{"version", kFileVersion}, {"id", document.id}, {"name", document.name},
                                {"text_bytes", document.text.size()}, {"dimensions", document.dimensions},
                                {"passages", std::move(passages)}}) + "\n" + document.text;
    const size_t start = content.size();
    content.resize(start + document.vectors.size() * sizeof(float));
    if (!document.vectors.empty()) {
        std::memcpy(content.data() + start, document.vectors.data(), document.vectors.size() * sizeof(float));
    }
    return content;
}

std::optional<Document> document_from_file(const std::string& content) {
    try {
        const size_t line = content.find('\n');
        if (line == std::string::npos) return std::nullopt;
        const json head = json::parse(content.begin(), content.begin() + static_cast<std::ptrdiff_t>(line));
        if (head.at("version").get<int>() != kFileVersion) return std::nullopt;
        Document document;
        document.id = head.at("id").get<std::string>();
        document.name = head.at("name").get<std::string>();
        document.dimensions = head.at("dimensions").get<size_t>();
        const auto text_bytes = head.at("text_bytes").get<size_t>();
        const json& passages = head.at("passages");
        if (document.dimensions == 0 || document.dimensions > kMaxDimensions || text_bytes > content.size() ||
            passages.size() > DocumentStore::kMaxPassages) return std::nullopt;
        const size_t numbers = passages.size() * document.dimensions;
        if (content.size() != line + 1 + text_bytes + numbers * sizeof(float)) return std::nullopt;
        document.text = content.substr(line + 1, text_bytes);
        for (const auto& item : passages) {
            const Passage passage{item.at(0).get<uint32_t>(), item.at(1).get<uint32_t>(), item.at(2).get<uint32_t>()};
            if (passage.start > text_bytes || passage.size > text_bytes - passage.start) return std::nullopt;
            document.passages.push_back(passage);
        }
        document.vectors.resize(numbers);
        if (numbers > 0) {
            std::memcpy(document.vectors.data(), content.data() + line + 1 + text_bytes, numbers * sizeof(float));
        }
        document.index_words();
        return document;
    } catch (const json::exception&) {
        return std::nullopt;
    }
}

DocumentStore::DocumentStore(fs::path folder, DocumentKeys& keys, size_t max_memory)
    : folder_(std::move(folder)), keys_(keys), max_memory_(max_memory) {
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder_, error)) {
        const std::string id = entry.path().filename().string();
        std::error_code ignored;
        if (!is_id(id, kCollectionStart) || !entry.is_directory(ignored)) continue;
        const fs::path index = entry.path() / kIndexFile;
        std::error_code missing;
        if (!fs::exists(index, missing)) {
            if (!missing) fs::remove_all(entry.path(), ignored);  // It was being deleted
            continue;
        }
        std::set<std::string> known{kIndexFile};
        try {
            json content = json::parse(read_file(index));
            const bool sealed = content.is_object() && content.value("version", json()) == json(kSealedVersion);
            if (sealed) {
                const auto data = encryption::from_base64(content.at("sealed").get_ref<const std::string&>());
                const auto plain = data ? keys_.open(*data, context_of(id)) : std::nullopt;
                if (!plain) throw std::runtime_error("its key is missing, or it was changed");
                content = json::parse(*plain);
            }
            auto collection = from_json(content);
            if (collection.id != id) throw std::runtime_error("wrong id");
            if (!sealed) encrypt_earlier_files(collection);
            for (const auto& document : collection.documents) known.insert(document.id + kDocumentEnding);
            collections_.emplace(id, std::move(collection));
        } catch (const std::exception& e) {
            ++unreadable_;
            LogLine(std::cerr) << "[Documents] " << index << " could not be read: " << e.what() << ". "
                      << saved_file::problem(index, kSealedVersion) << std::endl;
            continue;
        }
        // Left over if SnapLLM was stopped while it saved or deleted a document
        std::vector<fs::path> left_over;
        for (const auto& file : fs::directory_iterator(entry.path(), ignored)) {
            const std::string name = file.path().filename().string();
            const bool ours = name.rfind(kDocumentStart, 0) == 0 || name.rfind(kIndexFile, 0) == 0;
            if (ours && !known.count(name)) left_over.push_back(file.path());
        }
        for (const auto& path : left_over) fs::remove(path, ignored);
    }
}

fs::path DocumentStore::file_of(const std::string& id, const std::string& document) const {
    return folder_ / id / (document + kDocumentEnding);
}

bool DocumentStore::save(const DocumentCollection& collection, std::string& error) const {
    const auto sealed = keys_.seal(dump(to_json(collection)), context_of(collection.id), error);
    if (!sealed) return false;
    const json content = {{"version", kSealedVersion}, {"sealed", encryption::to_base64(*sealed)}};
    if (security::write_private_file(folder_ / collection.id / kIndexFile, content.dump() + "\n")) return true;
    error = "The documents could not be saved. Is the disk full?";
    return false;
}

bool DocumentStore::save_document(const std::string& id, const Document& document, std::string& error) const {
    const auto sealed = keys_.seal(document_to_file(document), context_of(id, document.id), error);
    if (!sealed) return false;
    if (security::write_private_file(file_of(id, document.id), *sealed)) return true;
    error = "The document could not be saved. Is the disk full?";
    return false;
}

std::optional<Document> DocumentStore::read_document(const std::string& id, const std::string& document) const {
    const auto plain = keys_.open(read_file(file_of(id, document)), context_of(id, document));
    return plain ? document_from_file(*plain) : std::nullopt;
}

void DocumentStore::encrypt_earlier_files(const DocumentCollection& collection) const {
    std::string error;
    for (const auto& info : collection.documents) {
        // After an interruption, some are encrypted already
        const auto document = document_from_file(read_file(file_of(collection.id, info.id)));
        if (document && document->id == info.id && !save_document(collection.id, *document, error)) {
            throw std::runtime_error(error);
        }
    }
    if (!save(collection, error)) throw std::runtime_error(error);
}

std::vector<DocumentCollection> DocumentStore::list() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<DocumentCollection> collections;
    for (const auto& [id, collection] : collections_) collections.push_back(collection);
    return collections;
}

std::optional<DocumentCollection> DocumentStore::find(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = collections_.find(id);
    return found == collections_.end() ? std::nullopt : std::optional(found->second);
}

bool DocumentStore::create(DocumentCollection& collection, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t owned = 0;
    for (const auto& [id, other] : collections_) {
        if (other.owner != collection.owner) continue;
        ++owned;
        if (other.name == collection.name) {
            error = "You already have a collection with this name";
            return false;
        }
    }
    if (owned >= kMaxCollections) {
        error = "You can have at most " + std::to_string(kMaxCollections) + " collections";
        return false;
    }
    collection.id = new_id(kCollectionStart);
    collection.created_at = static_cast<int64_t>(std::time(nullptr));
    if (!save(collection, error)) return false;
    collections_[collection.id] = collection;
    return true;
}

bool DocumentStore::update(const std::string& id, const std::optional<std::string>& name,
                           std::optional<bool> shared, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = collections_.find(id);
    if (found == collections_.end()) return false;
    DocumentCollection changed = found->second;
    if (name) changed.name = *name;
    if (shared) changed.shared = *shared;
    for (const auto& [other_id, other] : collections_) {
        if (other_id != id && other.owner == changed.owner && other.name == changed.name) {
            error = "There already is a collection with this name";
            return false;
        }
    }
    if (!save(changed, error)) return false;
    found->second = std::move(changed);
    return true;
}

bool DocumentStore::remove(const std::string& id, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!collections_.count(id)) return false;
    std::error_code failed;
    // Without this file the rest is deleted at the next start, if that fails now
    fs::remove(folder_ / id / kIndexFile, failed);
    if (failed) {
        error = "The collection could not be deleted";
        return false;
    }
    collections_.erase(id);
    loaded_.erase(id);
    fs::remove_all(folder_ / id, failed);
    if (failed) LogLine(std::cerr) << "[Documents] Some files of a deleted collection are left until the next start\n";
    return true;
}

std::string DocumentStore::mismatch(const DocumentCollection& collection, const std::string& model_hash,
                                    size_t dimensions) {
    if (collection.dimensions == 0) return {};
    const bool other_file = !collection.model_hash.empty() && !model_hash.empty() && collection.model_hash != model_hash;
    if (!other_file && collection.dimensions == dimensions) return {};
    return "'" + collection.model + "' is now a different model than the one that read these documents. Load the "
           "earlier model under this name, or create a new collection and add the documents again";
}

std::optional<DocumentInfo> DocumentStore::add(const std::string& id, Document document,
                                               const std::string& model_hash, uint64_t passage_size,
                                               bool& replaced, std::string& error) {
    document.id = new_id(kDocumentStart);
    document.index_words();
    const DocumentInfo info{document.id, document.name, static_cast<int64_t>(std::time(nullptr)),
                            document.text.size(), document.passages.size()};
    const size_t dimensions = document.dimensions;
    // Large, so it is written before the lock. It only counts once collection.json names it.
    if (!find(id)) return std::nullopt;
    const fs::path file = file_of(id, info.id);
    std::error_code ignored;
    std::string not_written;
    const bool written = save_document(id, document, not_written);
    const auto kept = std::make_shared<const Document>(std::move(document));
    const size_t bytes = kept->memory();

    std::string old_document;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = collections_.find(id);
        const auto refuse = [&](const std::string& reason) {
            error = reason;
            fs::remove(file, ignored);
            // If the collection was deleted in the meantime, writing created its folder again
            if (found == collections_.end()) fs::remove(folder_ / id, ignored);
            return std::nullopt;
        };
        if (found == collections_.end()) return refuse({});
        if (!written) return refuse(not_written);
        DocumentCollection changed = found->second;
        const std::string wrong_model = mismatch(changed, model_hash, dimensions);
        if (!wrong_model.empty()) return refuse(wrong_model);
        const auto same = std::find_if(changed.documents.begin(), changed.documents.end(),
                                       [&](const DocumentInfo& other) { return other.name == info.name; });
        replaced = same != changed.documents.end();
        if (replaced) {
            old_document = same->id;
            *same = info;
        } else {
            changed.documents.push_back(info);
        }
        if (changed.dimensions == 0) {
            changed.dimensions = dimensions;
            changed.model_hash = model_hash;
            changed.passage_size = passage_size;
        }
        uint64_t owned = changed.passages();
        for (const auto& [other_id, other] : collections_) {
            if (other_id != id && other.owner == changed.owner) owned += other.passages();
        }
        if (changed.documents.size() > kMaxDocuments) return refuse("A collection can have at most 10,000 documents");
        if (changed.passages() > kMaxPassages) {
            return refuse("The collection would get too large: it can have at most 50,000 passages");
        }
        if (owned > kMaxPassagesOfOwner) {
            return refuse("Your collections would get too large: together they can have at most 200,000 passages");
        }
        std::string reason;
        if (!save(changed, reason)) return refuse(reason);
        found->second = std::move(changed);
        if (replaced) forget(id, old_document);
        keep(id, kept, bytes);
        free_memory(id);
    }
    if (replaced) fs::remove(file_of(id, old_document), ignored);
    return info;
}

bool DocumentStore::remove_document(const std::string& id, const std::string& document, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = collections_.find(id);
    if (found == collections_.end()) return false;
    DocumentCollection changed = found->second;
    const auto end = std::remove_if(changed.documents.begin(), changed.documents.end(),
                                    [&](const DocumentInfo& other) { return other.id == document; });
    if (end == changed.documents.end()) return false;
    changed.documents.erase(end, changed.documents.end());
    if (changed.documents.empty()) {     // Any model can read the next one
        changed.dimensions = 0;
        changed.model_hash.clear();
        changed.passage_size = DocumentCollection{}.passage_size;
    }
    if (!save(changed, error)) return false;
    found->second = std::move(changed);
    forget(id, document);
    std::error_code ignored;             // Otherwise deleted at the next start
    fs::remove(file_of(id, document), ignored);
    return true;
}

std::optional<std::vector<std::shared_ptr<const Document>>> DocumentStore::open(const std::string& id,
                                                                                std::string& error) {
    std::vector<std::shared_ptr<const Document>> documents;
    std::vector<DocumentInfo> missing;
    // Returns false if the collection does not exist
    const auto collect = [&] {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = collections_.find(id);
        if (found == collections_.end()) return false;
        documents.clear();
        missing.clear();
        Loaded& loaded = loaded_[id];
        loaded.last_used = ++uses_;
        for (const auto& info : found->second.documents) {
            const auto known = loaded.documents.find(info.id);
            if (known != loaded.documents.end()) documents.push_back(known->second);
            else missing.push_back(info);
        }
        return true;
    };
    if (!collect()) return std::nullopt;
    if (missing.empty()) return documents;

    std::lock_guard<std::mutex> reading(reading_mutex_);
    if (!collect()) return std::nullopt;  // Another request may have read them
    for (const auto& info : missing) {
        auto document = read_document(id, info.id);
        std::shared_ptr<const Document> ready;
        if (document && document->id == info.id) ready = std::make_shared<const Document>(std::move(*document));
        const size_t bytes = ready ? ready->memory() : 0;
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = collections_.find(id);
        if (found == collections_.end()) return std::nullopt;
        const auto& listed = found->second.documents;
        if (std::none_of(listed.begin(), listed.end(), [&](const auto& other) { return other.id == info.id; })) {
            continue;                    // Deleted in the meantime
        }
        if (!ready || ready->dimensions != found->second.dimensions) {
            error = "The saved document '" + info.name + "' is damaged. Delete it and add it again";
            return std::nullopt;
        }
        documents.push_back(ready);
        keep(id, ready, bytes);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    free_memory(id);
    return documents;
}

size_t DocumentStore::memory() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t bytes = 0;
    for (const auto& [id, loaded] : loaded_) bytes += loaded.bytes;
    return bytes;
}

void DocumentStore::keep(const std::string& id, const std::shared_ptr<const Document>& document, size_t bytes) {
    Loaded& loaded = loaded_[id];
    loaded.last_used = ++uses_;
    if (loaded.documents.emplace(document->id, document).second) loaded.bytes += bytes;
}

void DocumentStore::forget(const std::string& id, const std::string& document) {
    const auto loaded = loaded_.find(id);
    if (loaded == loaded_.end()) return;
    const auto known = loaded->second.documents.find(document);
    if (known == loaded->second.documents.end()) return;
    loaded->second.bytes -= known->second->memory();
    loaded->second.documents.erase(known);
}

void DocumentStore::free_memory(const std::string& in_use) {
    size_t bytes = 0;
    for (const auto& [id, loaded] : loaded_) bytes += loaded.bytes;
    while (bytes > max_memory_) {
        auto oldest = loaded_.end();
        for (auto entry = loaded_.begin(); entry != loaded_.end(); ++entry) {
            if (entry->first == in_use || entry->second.bytes == 0) continue;
            if (oldest == loaded_.end() || entry->second.last_used < oldest->second.last_used) oldest = entry;
        }
        if (oldest == loaded_.end()) return;
        bytes -= oldest->second.bytes;
        loaded_.erase(oldest);
    }
}

}  // namespace snapllm
