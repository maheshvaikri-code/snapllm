/**
 * @file document_search.h
 * @brief Cuts documents into passages and finds those that fit a question
 *
 * Passages are found by meaning (vectors of an embedding model) and by their words, so
 * that names and numbers are found too. Everything is compared; there is no index that
 * could miss something.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace snapllm {

/// A part of a document's text.
struct Passage {
    uint32_t start = 0;
    uint32_t size = 0;
    uint32_t page = 0;             ///< From 1; 0 if the document has no pages
};

/// Cuts between paragraphs or sentences where possible. Passages have at most `size` bytes
/// (at least 32) and overlap a little. A form feed separates pages.
std::vector<Passage> cut_into_passages(const std::string& text, size_t size);

/// The words of a text in lower case. Chinese and Japanese are split into pairs of signs.
std::vector<std::string> words_of(const std::string& text);

/// The start of a text, at most `size` bytes, without half a character at the end.
std::string shortened(const std::string& text, size_t size);

struct Document {
    std::string id;
    std::string name;
    std::string text;
    std::vector<Passage> passages;
    size_t dimensions = 0;
    std::vector<float> vectors;    ///< `dimensions` numbers for each passage, of length 1

    /// Must be called once the name, text and passages are complete.
    void index_words();
    std::string passage_text(size_t passage) const;
    /// Bytes in memory, roughly.
    size_t memory() const;

    std::unordered_map<std::string, std::vector<std::pair<uint32_t, uint32_t>>> words;  ///< Passage and count
    std::vector<uint32_t> lengths; ///< Words in each passage
};

struct FoundPassage {
    std::shared_ptr<const Document> document;
    size_t passage = 0;
    float similarity = 0.0F;       ///< Of the meaning, from -1 to 1
};

/// The best passages first. All documents must have as many dimensions as `vector`.
std::vector<FoundPassage> search_documents(const std::vector<std::shared_ptr<const Document>>& documents,
                                           const std::vector<float>& vector, const std::string& question,
                                           size_t limit);

/// What some embedding models want before a document and before a question.
struct EmbeddingPrefixes {
    std::string document;
    std::string question;
};
/// Judged by the name of the model or of its file.
EmbeddingPrefixes embedding_prefixes(const std::string& model);

/// The question together with the passages that a model should answer it with.
std::string question_with_passages(const std::string& question, const std::vector<FoundPassage>& passages);

}  // namespace snapllm
