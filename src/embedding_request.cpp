#include "snapllm/embedding_request.h"

#include "snapllm/json_input.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace snapllm {
namespace {

using json = nlohmann::ordered_json;

constexpr uint64_t kMaxPlausibleTokens = 100'000'000;

void append_base64(std::string& out, const std::vector<float>& vector) {
    static constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint32_t bits = 0;
    int count = 0;
    for (const float value : vector) {
        uint32_t word = 0;
        std::memcpy(&word, &value, sizeof(word));
        for (int shift = 0; shift < 32; shift += 8) {  // Lowest byte first, on every computer
            bits = (bits << 8) | ((word >> shift) & 0xffU);
            if (++count < 3) continue;
            for (int digit = 18; digit >= 0; digit -= 6) out += kDigits[(bits >> digit) & 63U];
            bits = 0;
            count = 0;
        }
    }
    if (count == 0) return;
    bits <<= 8 * (3 - count);
    for (int i = 0; i < 4; ++i) out += i <= count ? kDigits[(bits >> (18 - 6 * i)) & 63U] : '=';
}

void append_numbers(std::string& out, const std::vector<float>& vector) {
    out += '[';
    for (size_t i = 0; i < vector.size(); ++i) {
        char text[32];
        const int length = std::snprintf(text, sizeof(text), "%.9g", static_cast<double>(vector[i]));
        std::replace(text, text + length, ',', '.');  // In case of a locale
        if (i > 0) out += ',';
        out.append(text, static_cast<size_t>(length));
    }
    out += ']';
}

}  // namespace

bool read_embedding_request(const json& body, EmbeddingRequest& request, std::string& error) {
    const auto fail = [&](const char* text) {
        error = text;
        return false;
    };
    if (!body.is_object()) return fail("Request body must be a JSON object");
    const auto model = body.find("model");
    if (model == body.end() || !model->is_string() || model->get_ref<const std::string&>().empty()) {
        return fail("'model' must name an embedding model");
    }
    request.model = model->get<std::string>();
    if (request.model.size() > 1024) return fail("'model' is too long");

    const auto input = body.find("input");
    if (input == body.end()) return fail("Missing 'input'");
    if (input->is_string()) {
        request.texts.push_back(input->get<std::string>());
    } else if (input->is_array()) {
        if (input->empty()) return fail("'input' must not be empty");
        for (const auto& text : *input) {
            if (text.is_number() || text.is_array()) {
                return fail("'input' must be text. Token numbers differ between models, so they cannot be used; "
                            "in LangChain set check_embedding_ctx_length=False");
            }
            if (!text.is_string()) return fail("'input' must be a text or a list of texts");
            if (request.texts.size() == EmbeddingRequest::kMaxTexts) return fail("'input' can have at most 2048 texts");
            request.texts.push_back(text.get<std::string>());
        }
    } else {
        return fail("'input' must be a text or a list of texts");
    }
    size_t bytes = 0;
    for (const auto& text : request.texts) {
        if (text.empty()) return fail("A text in 'input' is empty");
        bytes += text.size();
    }
    if (bytes > EmbeddingRequest::kMaxBytes) return fail("'input' can have at most 8 MB of text");

    const auto dimensions = body.find("dimensions");
    if (dimensions != body.end() && !dimensions->is_null()) {
        if (!dimensions->is_number_integer() || *dimensions < 1 || *dimensions > EmbeddingRequest::kMaxDimensions) {
            return fail("'dimensions' must be a whole number from 1 to 65536");
        }
        request.dimensions = dimensions->get<size_t>();
    }
    const auto format = body.find("encoding_format");
    if (format != body.end() && !format->is_null()) {
        if (*format != "float" && *format != "base64") return fail("'encoding_format' must be float or base64");
        request.base64 = *format == "base64";
    }
    return true;
}

std::string embedding_reply(const std::vector<std::vector<float>>& vectors, bool base64,
                            const std::string& model, size_t tokens) {
    std::string out = "{\"object\":\"list\",\"data\":[";
    if (!vectors.empty()) out.reserve(vectors.size() * (vectors.front().size() * (base64 ? 6 : 13) + 64) + 256);
    for (size_t i = 0; i < vectors.size(); ++i) {
        out += i > 0 ? ",{" : "{";
        out += "\"object\":\"embedding\",\"index\":" + std::to_string(i) + ",\"embedding\":";
        if (base64) {
            out += '"';
            append_base64(out, vectors[i]);
            out += '"';
        } else {
            append_numbers(out, vectors[i]);
        }
        out += '}';
    }
    const std::string count = std::to_string(tokens);
    return out + "],\"model\":" + json(model).dump(-1, ' ', false, json::error_handler_t::replace) +
           ",\"usage\":{\"prompt_tokens\":" + count + ",\"total_tokens\":" + count + "}}";
}

bool read_embedding_reply(const std::string& reply, size_t count, std::vector<std::vector<float>>& vectors,
                          size_t& tokens) {
    constexpr size_t kMostNumbers = 10'000;      // For one text. Large models have about 4000
    const size_t most = (count + 1) * kMostNumbers;
    if (count_json(reply, ",", most) > most) return false;
    const json body = parse_json_input(reply);
    if (!body.is_object()) return false;
    const auto data = body.find("data");
    if (data == body.end() || !data->is_array() || data->size() != count) return false;
    vectors.assign(count, {});
    size_t position = 0;
    for (const auto& item : *data) {
        if (!item.is_object()) return false;
        size_t index = position++;
        if (const auto given = item.find("index"); given != item.end() && !given->is_null()) {
            if (!given->is_number_unsigned() || given->get<uint64_t>() >= count) return false;
            index = given->get<size_t>();
        }
        const auto numbers = item.find("embedding");
        if (numbers == item.end() || !numbers->is_array() || numbers->empty() ||
            numbers->size() > EmbeddingRequest::kMaxDimensions || !vectors[index].empty()) {
            return false;
        }
        vectors[index].reserve(numbers->size());
        for (const auto& number : *numbers) {
            if (!number.is_number()) return false;
            const float value = number.get<float>();
            if (!std::isfinite(value)) return false;
            vectors[index].push_back(value);
        }
    }
    for (const auto& vector : vectors) {
        if (vector.size() != vectors.front().size()) return false;
    }
    tokens = 0;
    const auto usage = body.find("usage");
    if (usage != body.end() && usage->is_object()) {
        const auto prompt = usage->find("prompt_tokens");
        if (prompt != usage->end() && prompt->is_number_unsigned() && prompt->get<uint64_t>() <= kMaxPlausibleTokens) {
            tokens = prompt->get<size_t>();
        }
    }
    return true;
}

bool is_one_model(const std::vector<std::string>& models) {
    const auto name = [](const std::string& model) { return model.substr(model.find('/') + 1); };
    return std::all_of(models.begin(), models.end(),
                       [&](const std::string& model) { return name(model) == name(models.front()); });
}

}  // namespace snapllm
