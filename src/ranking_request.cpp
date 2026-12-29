#include "snapllm/ranking_request.h"

#include "snapllm/json_input.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>

namespace snapllm {
namespace {

using json = nlohmann::ordered_json;

constexpr uint64_t kMaxPlausibleTokens = 100'000'000;

/// A whole number of at least 1. Leaves `value` as it is if it is missing.
bool read_count(const json& body, const char* name, size_t& value) {
    const auto found = body.find(name);
    if (found == body.end() || found->is_null()) return true;
    if (!found->is_number_integer() || (!found->is_number_unsigned() && found->get<int64_t>() < 1)) return false;
    if (found->get<uint64_t>() < 1) return false;
    value = static_cast<size_t>(std::min<uint64_t>(found->get<uint64_t>(), 1'000'000));
    return true;
}

}  // namespace

bool read_ranking_request(const json& body, RankingRequest& request, std::string& error) {
    const auto fail = [&](const char* text) {
        error = text;
        return false;
    };
    if (!body.is_object()) return fail("Request body must be a JSON object");
    const auto model = body.find("model");
    if (model == body.end() || !model->is_string() || model->get_ref<const std::string&>().empty()) {
        return fail("'model' must name a ranking model");
    }
    request.model = model->get<std::string>();
    if (request.model.size() > 1024) return fail("'model' is too long");

    const auto query = body.find("query");
    if (query == body.end() || !query->is_string() || query->get_ref<const std::string&>().empty()) {
        return fail("'query' must be a text");
    }
    request.query = query->get<std::string>();
    if (request.query.size() > RankingRequest::kMaxQueryBytes) return fail("'query' can have at most 64 KB");

    const auto documents = body.find("documents");
    if (documents == body.end() || !documents->is_array() || documents->empty()) {
        return fail("'documents' must be a list of texts");
    }
    if (documents->size() > RankingRequest::kMaxDocuments) return fail("'documents' can have at most 1000 texts");
    size_t bytes = 0;
    for (const auto& document : *documents) {
        const json* text = &document;
        if (document.is_object()) {
            const auto field = document.find("text");
            if (field == document.end()) return fail("A document must be a text, or an object with 'text'");
            text = &*field;
        }
        if (!text->is_string()) return fail("A document must be a text, or an object with 'text'");
        request.documents.push_back(text->get<std::string>());
        if (request.documents.back().empty()) return fail("A text in 'documents' is empty");
        bytes += request.documents.back().size();
    }
    if (bytes > RankingRequest::kMaxBytes) return fail("'documents' can have at most 8 MB of text");

    if (!read_count(body, "top_n", request.top_n)) return fail("'top_n' must be a whole number of at least 1");
    if (!read_count(body, "max_tokens_per_doc", request.max_tokens_per_document)) {
        return fail("'max_tokens_per_doc' must be a whole number of at least 1");
    }
    const auto with_text = body.find("return_documents");
    if (with_text != body.end() && !with_text->is_null()) {
        if (!with_text->is_boolean()) return fail("'return_documents' must be true or false");
        request.return_documents = with_text->get<bool>();
    }
    return true;
}

json ranking_reply(const RankingRequest& request, const std::vector<float>& scores,
                   const std::string& model, size_t tokens) {
    std::vector<size_t> order(scores.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return scores[a] > scores[b]; });
    if (request.top_n > 0 && request.top_n < order.size()) order.resize(request.top_n);
    json results = json::array();
    for (const size_t index : order) {
        json result = {{"index", index}, {"relevance_score", scores[index]}};
        if (request.return_documents) result["document"] = {{"text", request.documents[index]}};
        results.push_back(std::move(result));
    }
    return {{"object", "list"}, {"model", model}, {"results", std::move(results)},
            {"usage", {{"prompt_tokens", tokens}, {"total_tokens", tokens}}}};
}

bool read_ranking_reply(const std::string& reply, size_t count, std::vector<float>& scores, size_t& tokens) {
    const json body = parse_json_input(reply);
    if (!body.is_object()) return false;
    const auto results = body.find("results");
    if (results == body.end() || !results->is_array() || results->size() != count) return false;
    scores.assign(count, 0.0F);
    std::vector<bool> known(count, false);
    for (const auto& result : *results) {
        if (!result.is_object()) return false;
        const auto index = result.find("index");
        const auto score = result.find("relevance_score");
        if (index == result.end() || !index->is_number_unsigned() || index->get<uint64_t>() >= count ||
            score == result.end() || !score->is_number()) {
            return false;
        }
        const auto place = index->get<size_t>();
        const float value = score->get<float>();
        if (known[place] || !std::isfinite(value)) return false;
        known[place] = true;
        scores[place] = value;
    }
    tokens = 0;
    const auto usage = body.find("usage");
    if (usage != body.end() && usage->is_object()) {
        for (const char* name : {"prompt_tokens", "total_tokens"}) {  // vLLM has only the second
            const auto used = usage->find(name);
            if (used != usage->end() && used->is_number_unsigned() && used->get<uint64_t>() <= kMaxPlausibleTokens) {
                tokens = std::max(tokens, used->get<size_t>());
            }
        }
    }
    return true;
}

}  // namespace snapllm
