/**
 * @file document_store.h
 * @brief Collections of documents that can be searched, in private files
 *
 * Each collection is a folder with collection.json and one file for each document, which
 * holds its text and vectors. All of them are encrypted. Documents are read into memory when they are searched.
 */

#pragma once

#include "snapllm/document_keys.h"
#include "snapllm/document_search.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace snapllm {

struct DocumentInfo {
    std::string id;
    std::string name;
    int64_t created_at = 0;
    uint64_t bytes = 0;            ///< Of the text
    uint64_t passages = 0;
};

struct DocumentCollection {
    std::string id;                ///< Not secret; used in URLs
    std::string name;
    std::string owner;             ///< Id of the API key or person who created it
    bool shared = false;           ///< Everybody who may use models can search it
    int64_t created_at = 0;
    std::string model;             ///< Embedding model or route
    EmbeddingPrefixes prefixes;
    // Known after the first document. Vectors of different models cannot be compared.
    std::string model_hash;        ///< SHA-256 of the model file; empty on other servers
    uint64_t dimensions = 0;
    uint64_t passage_size = 1000;  ///< Bytes; less if the model reads only short texts
    std::vector<DocumentInfo> documents;

    uint64_t passages() const;
};

class DocumentStore {
public:
    static constexpr size_t kMaxCollections = 100;          ///< Of one owner
    static constexpr size_t kMaxDocuments = 10'000;         ///< In a collection
    static constexpr size_t kMaxPassages = 50'000;          ///< In a collection
    static constexpr size_t kMaxPassagesOfOwner = 200'000;
    static constexpr size_t kMaxMemory = 512 * 1024 * 1024; ///< Collections that were not used lately are dropped

    DocumentStore(std::filesystem::path folder, DocumentKeys& keys, size_t max_memory = kMaxMemory);

    std::vector<DocumentCollection> list() const;
    std::optional<DocumentCollection> find(const std::string& id) const;

    /// Sets the id and the date. These return false and explain why if nothing was changed;
    /// the explanation is empty if the collection or the document does not exist.
    bool create(DocumentCollection& collection, std::string& error);
    bool update(const std::string& id, const std::optional<std::string>& name, std::optional<bool> shared,
                std::string& error);
    bool remove(const std::string& id, std::string& error);

    /// Adds a document that has passages and vectors, and replaces the one with the same name.
    /// `model_hash` and `passage_size` are kept if it is the first document.
    std::optional<DocumentInfo> add(const std::string& id, Document document, const std::string& model_hash,
                                    uint64_t passage_size, bool& replaced, std::string& error);
    bool remove_document(const std::string& id, const std::string& document, std::string& error);

    /// Why vectors of this model do not fit the collection; empty if they do.
    static std::string mismatch(const DocumentCollection& collection, const std::string& model_hash,
                                size_t dimensions);

    /// All documents of a collection, ready for a search.
    std::optional<std::vector<std::shared_ptr<const Document>>> open(const std::string& id, std::string& error);

    /// Collections that are on disk but cannot be read, for example without their key.
    size_t unreadable() const { return unreadable_; }
    /// Bytes of the documents in memory.
    size_t memory() const;

private:
    struct Loaded {
        std::unordered_map<std::string, std::shared_ptr<const Document>> documents;
        size_t bytes = 0;
        uint64_t last_used = 0;
    };
    std::filesystem::path file_of(const std::string& id, const std::string& document) const;
    bool save(const DocumentCollection& collection, std::string& error) const;
    bool save_document(const std::string& id, const Document& document, std::string& error) const;
    std::optional<Document> read_document(const std::string& id, const std::string& document) const;
    /// Development versions saved collections readable.
    void encrypt_earlier_files(const DocumentCollection& collection) const;
    /// Keeps a document in memory. Needs mutex_.
    void keep(const std::string& id, const std::shared_ptr<const Document>& document, size_t bytes);
    void forget(const std::string& id, const std::string& document);
    void free_memory(const std::string& in_use);

    const std::filesystem::path folder_;
    DocumentKeys& keys_;
    const size_t max_memory_;
    size_t unreadable_ = 0;
    mutable std::mutex mutex_;
    std::mutex reading_mutex_;     ///< Taken before mutex_: files are read by one request at a time
    std::map<std::string, DocumentCollection> collections_;
    std::unordered_map<std::string, Loaded> loaded_;
    uint64_t uses_ = 0;
};

/// The content of a document's file. Reading it returns nothing if it is damaged.
std::string document_to_file(const Document& document);
std::optional<Document> document_from_file(const std::string& content);

}  // namespace snapllm
