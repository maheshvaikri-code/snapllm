/**
 * @file server_documents.cpp
 * @brief Endpoints for collections of documents, and chats that use them
 */

#include "http_library.h"

#include "snapllm/server.h"
#include "snapllm/tool_messages.h"

#include "found_passages.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <filesystem>

namespace snapllm {
namespace {
using json = nlohmann::json;

constexpr size_t kMaxNameBytes = 255;
constexpr size_t kMaxTextBytes = 8 * 1024 * 1024;
constexpr size_t kMaxQuestionBytes = 2000;
constexpr size_t kMinPassageBytes = 40;
constexpr size_t kTextsInOneStep = 64;       // Providers limit how much one request can have
constexpr uint64_t kMaxFound = 20;
constexpr uint64_t kDefaultFound = 5;

std::string dump(const json& payload) {
    return payload.dump(-1, ' ', false, json::error_handler_t::replace);
}

bool may_change(const Caller& caller, const DocumentCollection& collection) {
    return caller.role == Role::Admin || collection.owner == caller.key_id;
}

/// Reads a name for people. Returns false and explains why if it cannot be used.
bool read_name(const json& body, std::string& name, std::string& error) {
    if (!body.contains("name") || !body["name"].is_string()) {
        error = "'name' must be a string";
        return false;
    }
    name = body["name"].get<std::string>();
    const bool blank = name.find_first_not_of(" \t\r\n") == std::string::npos;
    const bool control = std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 0x20 || c == 0x7F; });
    if (blank || control || name.size() > kMaxNameBytes) {
        error = "'name' must have 1 to 255 bytes and no line breaks";
        return false;
    }
    return true;
}

json document_json(const DocumentInfo& document) {
    return {{"id", document.id}, {"name", document.name}, {"created_at", document.created_at},
            {"bytes", document.bytes}, {"passages", document.passages}};
}

/// The question of a chat. A short one such as "And in 2023?" needs the one before it.
std::string question_of(const json& messages) {
    std::string question;
    for (auto message = messages.rbegin(); message != messages.rend(); ++message) {
        if (message->value("role", "user") != "user" || !message->contains("content")) continue;
        const json& content = (*message)["content"];
        std::string text = content.is_string() ? content.get<std::string>() : "";
        // Pictures are not part of the search
        for (const auto& part : content.is_array() ? content : json::array()) {
            if (part.is_object() && part.contains("text") && part["text"].is_string()) text += (text.empty() ? "" : "\n\n") + part["text"].get<std::string>();
        }
        if (text.empty()) continue;
        if (question.empty()) {
            question = text;
            if (words_of(question).size() >= 6) break;
        } else {
            question = shortened(text, kMaxQuestionBytes / 2) + "\n" + question;
            break;
        }
    }
    return question;
}

}  // namespace

json found_passages_json(const std::vector<FoundPassage>& passages) {
    json result = json::array();
    for (size_t i = 0; i < passages.size(); ++i) {
        const auto& document = *passages[i].document;
        const uint32_t page = document.passages[passages[i].passage].page;
        result.push_back({{"number", i + 1}, {"document_id", document.id}, {"document", document.name},
                          {"page", page > 0 ? json(page) : json()},
                          {"text", document.passage_text(passages[i].passage)},
                          {"similarity", passages[i].similarity}});
    }
    return result;
}

std::string SnapLLMServer::collection_json(const DocumentCollection& collection, const Caller& caller,
                                           bool with_documents) const {
    uint64_t bytes = 0;
    json documents = json::array();
    for (const auto& document : collection.documents) {
        bytes += document.bytes;
        if (with_documents) documents.push_back(document_json(document));
    }
    json result = {{"id", collection.id}, {"name", collection.name}, {"embedding_model", collection.model},
                   {"shared", collection.shared}, {"created_at", collection.created_at},
                   {"owner_name", collection.owner == caller.key_id ? "" : caller_name(collection.owner)},
                   {"can_change", may_change(caller, collection)}, {"document_count", collection.documents.size()},
                   {"passage_count", collection.passages()}, {"bytes", bytes}};
    if (with_documents) result["documents"] = std::move(documents);
    return dump(result);
}

std::optional<DocumentCollection> SnapLLMServer::usable_collection(const Caller& caller, const std::string& id,
                                                                   httplib::Response& res, bool to_change) {
    auto collection = documents_->find(id);
    // Others must not learn that a private collection exists
    if (!collection || (!collection->shared && !may_change(caller, *collection))) {
        send_error(res, "Collection not found", "not_found", 404);
        return std::nullopt;
    }
    if (to_change && !may_change(caller, *collection)) {
        send_error(res, "Only the person who created this collection can change it", "permission_error", 403);
        return std::nullopt;
    }
    return collection;
}

void SnapLLMServer::send_documents_error(httplib::Response& res, const std::string& error, bool conflict) {
    if (error.empty()) send_error(res, "Not found. It may just have been deleted", "not_found", 404);
    else send_error(res, error, conflict ? "invalid_request_error" : "server_error", conflict ? 409 : 500);
}

void SnapLLMServer::handle_collections_list(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    std::string list;
    for (const auto& collection : documents_->list()) {
        if (!collection.shared && !may_change(caller, collection)) continue;
        list += (list.empty() ? "" : ",") + collection_json(collection, caller, false);
    }
    std::string unreadable;
    if (caller.role == Role::Admin && documents_->unreadable() > 0) {
        unreadable = R"(,"unreadable":)" + std::to_string(documents_->unreadable());
    }
    send_json(res, R"({"status":"success","collections":[)" + list + "]" + unreadable + "}");
}

void SnapLLMServer::handle_collection_get(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    const Caller caller = identify(req);
    if (const auto collection = usable_collection(caller, id, res, false)) {
        send_json(res, R"({"status":"success","collection":)" + collection_json(*collection, caller, true) + "}");
    }
}

void SnapLLMServer::handle_collection_create(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    const json body = json::parse(req.body, nullptr, false);
    DocumentCollection collection;
    std::string error;
    if (!body.is_object()) return send_error(res, "Request body must be a JSON object");
    if (!read_name(body, collection.name, error)) return send_error(res, error);
    if (!body.contains("embedding_model") || !body["embedding_model"].is_string() ||
        body["embedding_model"].get_ref<const std::string&>().empty()) {
        return send_error(res, "'embedding_model' must name an embedding model");
    }
    if (body.contains("shared") && !body["shared"].is_boolean()) return send_error(res, "'shared' must be a boolean");
    collection.model = body["embedding_model"].get<std::string>();
    collection.shared = body.value("shared", false);
    collection.owner = caller.key_id;
    const auto choice = pick_embedding_models(collection.model, caller, req, res);
    if (choice.models.empty()) return;
    // The name can be anything, but the file is mostly called like the model
    std::string known_as = collection.model + " " + choice.models.front();
    if (const auto info = manager_->get_model_info(choice.models.front())) {
        known_as += " " + std::filesystem::path(info->path).filename().string();
    }
    collection.prefixes = embedding_prefixes(known_as);
    if (!documents_->create(collection, error)) return send_documents_error(res, error, true);
    send_json(res, R"({"status":"success","collection":)" + collection_json(collection, caller, true) + "}", 201);
}

void SnapLLMServer::handle_collection_update(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    const Caller caller = identify(req);
    if (!usable_collection(caller, id, res, true)) return;
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object()) return send_error(res, "Request body must be a JSON object");
    std::string error;
    std::optional<std::string> name;
    std::optional<bool> shared;
    if (body.contains("name") && !read_name(body, name.emplace(), error)) return send_error(res, error);
    if (body.contains("shared")) {
        if (!body["shared"].is_boolean()) return send_error(res, "'shared' must be a boolean");
        shared = body["shared"].get<bool>();
    }
    if (!documents_->update(id, name, shared, error)) return send_documents_error(res, error, true);
    const auto collection = documents_->find(id);
    if (!collection) return send_documents_error(res, {}, false);
    send_json(res, R"({"status":"success","collection":)" + collection_json(*collection, caller, true) + "}");
}

void SnapLLMServer::handle_collection_delete(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    if (!usable_collection(identify(req), id, res, true)) return;
    std::string error;
    if (!documents_->remove(id, error)) return send_documents_error(res, error, false);
    send_json(res, dump({{"status", "success"}, {"id", id}}));
}

void SnapLLMServer::handle_document_delete(const httplib::Request& req, httplib::Response& res, const std::string& id,
                                           const std::string& document) {
    if (!usable_collection(identify(req), id, res, true)) return;
    std::string error;
    if (!documents_->remove_document(id, document, error)) return send_documents_error(res, error, false);
    send_json(res, dump({{"status", "success"}, {"id", document}}));
}

bool SnapLLMServer::embed_for_collection(const httplib::Request& req, Caller caller,
                                         const DocumentCollection& collection, const ModelChoice& choice,
                                         const std::vector<std::string>& texts, std::vector<float>& vectors,
                                         size_t& dimensions, std::string& model_hash, ChatStats& stats) {
    vectors.clear();
    dimensions = collection.dimensions;
    model_hash = collection.model_hash;
    for (size_t begin = 0; begin < texts.size(); begin += kTextsInOneStep) {
        const auto first = texts.begin() + static_cast<std::ptrdiff_t>(begin);
        const std::vector<std::string> step(first, first + static_cast<std::ptrdiff_t>(std::min(kTextsInOneStep, texts.size() - begin)));
        std::vector<std::vector<float>> made;
        std::string model;
        embed_texts(req, caller, choice, step, 0, made, stats, model);
        // Recorded after each step, so that the limits of the key also hold for long documents
        if (stats.error.empty() || stats.error_status == 499) {
            UsageAmount amount;
            amount.requests = begin == 0 ? 1 : 0;
            amount.input_tokens = stats.prompt_tokens;
            amount.latency_ms = stats.prefill_ms;
            amount.cost = stats.cost;
            record_usage(caller, model, amount);
        }
        if (!stats.error.empty()) return false;
        const std::string hash = manager_->is_loaded(model) ? manager_->get_bridge()->model_file_hash(model) : "";
        DocumentCollection known = collection;
        known.dimensions = dimensions;
        known.model_hash = model_hash;
        const size_t width = made.front().size();
        stats.error = DocumentStore::mismatch(known, hash, width);
        if (!stats.error.empty()) {
            stats.error_status = 409;
            return false;
        }
        dimensions = width;
        if (model_hash.empty()) model_hash = hash;
        for (const auto& vector : made) vectors.insert(vectors.end(), vector.begin(), vector.end());
        if (caller.role != Role::Admin && begin + kTextsInOneStep < texts.size()) {
            // A long document takes a while. What an admin changes meanwhile counts for the rest of it
            Caller now = identify(req);
            std::string problem = now.team_problem();
            if (problem.empty() && (now.key_id != caller.key_id || !role_allows(now.role, req.method, req.path) ||
                    resolve_model(collection.model, text_models(), now).problem == ModelChoice::Problem::NotAllowed)) {
                problem = "This account may not add documents here any more";
            }
            const auto refusal = problem.empty() ? usage_->admit(now, false) : std::nullopt;
            if (!problem.empty() || refusal) {
                stats.error = refusal ? refusal->message : problem;
                stats.error_status = refusal ? 429 : 403;
                return false;
            }
            caller = std::move(now);
        }
    }
    return true;
}

void SnapLLMServer::handle_document_add(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    const Caller caller = identify(req);
    total_requests_++;
    const auto collection = usable_collection(caller, id, res, true);
    if (!collection) return;
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object()) return send_error(res, "Request body must be a JSON object with text as UTF-8");
    Document document;
    std::string error;
    if (!read_name(body, document.name, error)) return send_error(res, error);
    if (!body.contains("text") || !body["text"].is_string()) return send_error(res, "'text' must be a string");
    document.text = body["text"].get<std::string>();
    if (document.text.size() > kMaxTextBytes) {
        return send_error(res, "A document can have at most 8 MB of text. Split it into several", "invalid_request_error", 413);
    }
    document.text.erase(std::remove_if(document.text.begin(), document.text.end(), [](char c) { return c == '\r' || c == '\0'; }),
                        document.text.end());
    auto choice = pick_embedding_models(collection->model, caller, req, res);
    if (choice.models.empty()) return;
    // The whole text, since a value could be in two passages
    std::vector<guardrails::Match> matches;
    if (!guard_parts(choice, document.text, matches, res)) return;

    size_t size = collection->passage_size;
    std::string model_hash;
    for (;; size /= 2) {
        document.passages = cut_into_passages(document.text, size);
        if (document.passages.empty()) return send_error(res, "The document has no text. Scanned pages have to be turned into text first");
        if (document.passages.size() > DocumentStore::kMaxPassages) return send_documents_error(res, "The document is too long", true);
        std::vector<std::string> texts;
        for (const auto& passage : document.passages) {
            texts.push_back(collection->prefixes.document + guardrails::mask_part(document.text, passage.start, passage.start + passage.size, matches));
        }
        ChatStats stats;
        if (embed_for_collection(req, caller, *collection, choice, texts, document.vectors, document.dimensions, model_hash, stats)) break;
        // Models differ in how long a text they read, and other servers do not say it
        if (stats.error_status == 400 && !stats.refused_by_rule && size / 2 >= kMinPassageBytes) continue;
        return send_error(res, stats.error, stats.error_status < 500 ? "invalid_request_error" : "server_error", stats.error_status);
    }
    bool replaced = false;
    const auto added = documents_->add(id, std::move(document), model_hash, size, replaced, error);
    if (!added) return send_documents_error(res, error, true);
    send_json(res, dump({{"status", "success"}, {"document", document_json(*added)}, {"replaced", replaced}}), 201);
}

std::optional<std::vector<FoundPassage>> SnapLLMServer::find_passages(
    const httplib::Request& req, const Caller& caller, const std::string& id, const std::string& question,
    size_t limit, httplib::Response& res) {
    const auto collection = usable_collection(caller, id, res, false);
    if (!collection) return std::nullopt;
    if (collection->documents.empty()) return std::vector<FoundPassage>{};
    auto choice = pick_embedding_models(collection->model, caller, req, res);
    if (choice.models.empty()) return std::nullopt;
    std::vector<guardrails::Match> matches;
    const std::string whole = shortened(question, kMaxQuestionBytes);
    if (!guard_parts(choice, whole, matches, res)) return std::nullopt;
    std::vector<float> vector;
    size_t dimensions = 0;
    std::string model_hash;
    for (size_t size = kMaxQuestionBytes;; size /= 2) {
        ChatStats stats;
        if (embed_for_collection(req, caller, *collection, choice, {collection->prefixes.question + guardrails::mask_part(whole, 0, shortened(whole, size).size(), matches)},
                                 vector, dimensions, model_hash, stats)) break;
        if (stats.error_status == 400 && !stats.refused_by_rule && size / 2 >= kMinPassageBytes) continue;
        send_error(res, stats.error, stats.error_status < 500 ? "invalid_request_error" : "server_error", stats.error_status);
        return std::nullopt;
    }
    std::string error;
    auto documents = documents_->open(id, error);
    if (!documents) {
        send_documents_error(res, error, false);
        return std::nullopt;
    }
    // A document may have been replaced by one of another model since the check above
    documents->erase(std::remove_if(documents->begin(), documents->end(),
                                    [&](const auto& document) { return document->dimensions != vector.size(); }),
                     documents->end());
    return search_documents(*documents, vector, shortened(question, kMaxQuestionBytes), limit);
}

void SnapLLMServer::handle_document_search(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    total_requests_++;
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object()) return send_error(res, "Request body must be a JSON object");
    if (!body.contains("question") || !body["question"].is_string() || words_of(body["question"].get<std::string>()).empty()) {
        return send_error(res, "'question' must be a text");
    }
    uint64_t limit = kDefaultFound;
    if (body.contains("limit")) {
        const json& value = body["limit"];
        if (!value.is_number_unsigned() || value.get<uint64_t>() < 1 || value.get<uint64_t>() > kMaxFound) {
            return send_error(res, "'limit' must be a whole number from 1 to 20");
        }
        limit = value.get<uint64_t>();
    }
    const auto found = find_passages(req, identify(req), id, body["question"].get<std::string>(), limit, res);
    if (found) send_json(res, dump({{"status", "success"}, {"passages", found_passages_json(*found)}}));
}

std::optional<std::vector<FoundPassage>> SnapLLMServer::add_passages_to_chat(
    const httplib::Request& req, const Caller& caller, const std::string& id, const std::string& body,
    std::vector<ChatMessageData>& messages, httplib::Response& res) {
    const std::string question = question_of(json::parse(body)["messages"]);
    const auto target = std::find_if(messages.rbegin(), messages.rend(),
                                     [](const ChatMessageData& message) { return message.role == "user"; });
    if (question.empty() || target == messages.rend()) {
        send_error(res, "A chat with a 'collection' needs a question from the user");
        return std::nullopt;
    }
    auto found = find_passages(req, caller, id, question, kDefaultFound, res);
    if (!found) return std::nullopt;
    if (found->empty()) {
        send_error(res, "This collection has no documents yet", "invalid_request_error", 409);
        return std::nullopt;
    }
    // With the question and not at the start, so that the conversation before it stays in memory
    target->content = question_with_passages(target->content, *found);
    return found;
}

}  // namespace snapllm
