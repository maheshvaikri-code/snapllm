#include "snapllm/chat_pictures.h"

#include "snapllm/server_limits.h"

#include <algorithm>
#include <cctype>

namespace snapllm {
namespace {

using json = nlohmann::json;

std::string base64(std::string_view bytes) {
    static constexpr char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    text.reserve((bytes.size() + 2) / 3 * 4);
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const size_t count = std::min<size_t>(3, bytes.size() - i);
        uint32_t value = 0;
        for (size_t k = 0; k < 3; ++k) value = value << 8 | (k < count ? static_cast<unsigned char>(bytes[i + k]) : 0u);
        for (size_t k = 0; k < 4; ++k) text += k <= count ? kLetters[value >> (18 - 6 * k) & 63] : '=';
    }
    return text;
}

bool is_text(const json& object, const char* field) {
    return object.is_object() && object.contains(field) && object[field].is_string();
}

}  // namespace

std::string without_marks(std::string text) {
    if (text.find(kPictureMark) == std::string::npos) return text;
    std::string clean;
    clean.reserve(text.size());
    for (const char letter : text) {
        clean += letter;
        // Looks at the result, because removing one can make another
        if (clean.size() >= 3 && clean.compare(clean.size() - 3, 3, kPictureMark) == 0) clean.resize(clean.size() - 3);
    }
    return clean;
}

std::string picture_type(std::string_view bytes) {
    const auto starts = [&](std::string_view with) { return bytes.substr(0, with.size()) == with; };
    if (starts("\x89PNG\r\n\x1A\n")) return "image/png";
    if (starts("\xFF\xD8\xFF")) return "image/jpeg";
    if (starts("GIF87a") || starts("GIF89a")) return "image/gif";
    if (starts("RIFF") && bytes.size() > 12 && bytes.substr(8, 4) == "WEBP") return "image/webp";
    return {};
}

bool add_picture(std::string_view encoded, ChatMessageData& message, std::string& error) {
    if (!limits::is_valid_base64_image_size(encoded.size())) {
        error = "A picture is empty or too large";
        return false;
    }
    const auto bytes = limits::decode_base64_strict(encoded);
    if (!bytes || bytes->empty()) {
        error = "A picture is not valid base64";
        return false;
    }
    auto picture = std::make_shared<ChatPicture>();
    picture->bytes.assign(bytes->begin(), bytes->end());
    picture->type = picture_type(picture->bytes);  // Not what the client says
    if (picture->type.empty()) {
        error = "A picture must be a PNG, JPEG, WebP or GIF file";
        return false;
    }
    message.content += kPictureMark;
    message.pictures.push_back(std::move(picture));
    return true;
}

bool add_picture_url(const json& part, ChatMessageData& message, std::string& error) {
    if (!part.contains("image_url")) {
        error = "A part of the type 'image_url' must have an 'image_url'";
        return false;
    }
    const json& holder = part["image_url"];  // A text in /v1/responses
    if (!holder.is_string() && !is_text(holder, "url")) {
        error = "'image_url' must have a 'url'";
        return false;
    }
    const std::string_view url = holder.is_string() ? holder.get_ref<const std::string&>() : holder["url"].get_ref<const std::string&>();
    // Loading an address for a client would let it reach what only this server can reach
    const size_t comma = url.substr(0, 200).find(',');
    std::string start(url.substr(0, comma == std::string_view::npos ? 0 : comma));
    std::transform(start.begin(), start.end(), start.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (start.rfind("data:", 0) != 0 || start.size() < 7 || start.compare(start.size() - 7, 7, ";base64") != 0) {
        error = "SnapLLM does not load pictures from addresses. Send the picture itself, as 'data:image/png;base64,...'";
        return false;
    }
    return add_picture(url.substr(comma + 1), message, error);
}

bool add_picture_block(const json& block, ChatMessageData& message, std::string& error) {
    const json source = block.value("source", json());
    if (!is_text(source, "type") || source["type"] != "base64" || !is_text(source, "data")) {
        error = "SnapLLM does not load pictures from addresses or files. Send the picture itself, with a 'source' of the type 'base64'";
        return false;
    }
    return add_picture(source["data"].get_ref<const std::string&>(), message, error);
}

bool read_content(const json& value, ChatMessageData& message, std::string& error) {
    message.content.clear();
    message.pictures.clear();
    if (value.is_string()) {
        message.content = without_marks(value.get<std::string>());
        return true;
    }
    bool after_text = false;
    const bool is_list = value.is_array();
    for (const auto& part : is_list ? value : json::array()) {
        const json type = part.is_object() ? part.value("type", json()) : json();
        if (type == "text" && is_text(part, "text")) {
            if (after_text) message.content += "\n\n";
            message.content += without_marks(part["text"].get<std::string>());
            after_text = !message.content.empty();
            continue;
        }
        after_text = false;
        if (type == "image_url") {
            if (!add_picture_url(part, message, error)) return false;
        } else if (type == "image") {
            if (!add_picture_block(part, message, error)) return false;
        } else {
            error = "Message 'content' must be a string or an array of texts and pictures";
            return false;
        }
    }
    if (!is_list) error = "Message 'content' must be a string or an array of texts and pictures";
    return is_list;
}

size_t count_pictures(const std::vector<ChatMessageData>& messages) {
    size_t count = 0;
    for (const auto& message : messages) count += message.pictures.size();
    return count;
}

json openai_content(const ChatMessageData& message) {
    if (message.pictures.empty()) return message.content;
    json parts = json::array();
    size_t start = 0;
    const auto add_text = [&](size_t end) {
        if (end > start) parts.push_back({{"type", "text"}, {"text", message.content.substr(start, end - start)}});
    };
    for (const auto& picture : message.pictures) {
        const size_t at = message.content.find(kPictureMark, start);
        if (at == std::string::npos) break;
        add_text(at);
        start = at + 3;
        parts.push_back({{"type", "image_url"}, {"image_url", {{"url", "data:" + picture->type + ";base64," + base64(picture->bytes)}}}});
    }
    add_text(message.content.size());
    return parts;
}

}  // namespace snapllm
