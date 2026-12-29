#include "snapllm/image_request.h"

#include "snapllm/server_limits.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <optional>

namespace snapllm {
namespace {

using nlohmann::json;

/// Whole numbers without a sign, such as "1024".
std::optional<int> read_length(const std::string& text) {
    if (text.empty() || text.size() > 4) return std::nullopt;
    int value = 0;
    for (const char digit : text) {
        if (digit < '0' || digit > '9') return std::nullopt;
        value = value * 10 + (digit - '0');
    }
    return value;
}

}  // namespace

bool read_image_request(const json& body, ImageRequest& request, std::string& error) {
    const auto fail = [&](const std::string& text) {
        error = text;
        return false;
    };
    if (!body.is_object()) return fail("Request body must be a JSON object");
    // Clients may send null for a setting they leave out
    const auto find = [&](const char* name) -> const json* {
        const auto field = body.find(name);
        return field == body.end() || field->is_null() ? nullptr : &*field;
    };
    const auto read_text = [&](const char* name, std::string& value, size_t most) {
        const json* field = find(name);
        if (!field) return true;
        if (!field->is_string()) return fail("'" + std::string(name) + "' must be a text");
        value = field->get<std::string>();
        return value.size() <= most || fail("'" + std::string(name) + "' can have at most " + std::to_string(most) + " bytes");
    };
    const auto read_whole = [&](const char* name, auto& value, int64_t least, int64_t most) {
        const json* field = find(name);
        if (!field) return true;
        // Unsigned ones could be too large for the comparison
        if (!field->is_number_integer() || (field->is_number_unsigned() && field->get<uint64_t>() > static_cast<uint64_t>(most)) ||
            field->get<int64_t>() < least || field->get<int64_t>() > most) {
            return fail("'" + std::string(name) + "' must be a whole number from " + std::to_string(least) + " to " +
                        std::to_string(most));
        }
        value = static_cast<std::decay_t<decltype(value)>>(field->get<int64_t>());
        return true;
    };

    if (!read_text("model", request.model, limits::kMaximumStringBytes) ||
        !read_text("prompt", request.prompt, ImageRequest::kMaxPromptBytes) ||
        !read_text("negative_prompt", request.negative_prompt, ImageRequest::kMaxPromptBytes)) return false;
    if (request.prompt.empty()) return fail("'prompt' must be a text that is not empty");
    if (!read_whole("n", request.count, 1, ImageRequest::kMaxImages) ||
        !read_whole("steps", request.steps, limits::kMinimumDiffusionSteps, limits::kMaximumDiffusionSteps) ||
        !read_whole("seed", request.seed, -1, ImageRequest::kMaxSeed)) return false;
    if (const json* scale = find("cfg_scale")) {
        if (!scale->is_number() || !(scale->get<double>() >= 0.0 && scale->get<double>() <= 30.0)) {
            return fail("'cfg_scale' must be a number from 0 to 30");
        }
        request.cfg_scale = scale->get<float>();
    }

    std::string size;
    if (!read_text("size", size, limits::kMaximumStringBytes)) return false;
    if (!size.empty() && size != "auto") {
        const size_t middle = size.find('x');
        const auto width = read_length(size.substr(0, middle));
        const auto height = middle == std::string::npos ? std::nullopt : read_length(size.substr(middle + 1));
        if (!width || !height) return fail("'size' must be auto, or width and height such as 1024x1024");
        if (*width % 16 != 0 || *height % 16 != 0) return fail("Width and height in 'size' must be multiples of 16");
        if (!limits::is_valid_diffusion_request(*width, *height, 1)) {
            return fail("'size' must be from 64x64 to 4096x4096");
        }
        request.width = *width;
        request.height = *height;
    }

    std::string quality;
    if (!read_text("quality", quality, limits::kMaximumStringBytes)) return false;
    if (quality == "low") request.effort = -1;
    else if (quality.empty() || quality == "auto" || quality == "medium" || quality == "standard") request.effort = 0;
    else if (quality == "high" || quality == "hd") request.effort = 1;
    else if (quality == "xhigh") request.effort = 2;
    else if (quality == "max") request.effort = 3;
    else return fail("'quality' must be auto, low, medium, high, xhigh or max");

    std::string format, reply, background;
    if (!read_text("output_format", format, limits::kMaximumStringBytes) ||
        !read_text("response_format", reply, limits::kMaximumStringBytes) ||
        !read_text("background", background, limits::kMaximumStringBytes) ||
        !read_whole("output_compression", request.jpeg_quality, 0, 100)) return false;
    if (!format.empty() && format != "png" && format != "jpeg") return fail("'output_format' must be png or jpeg");
    if (!reply.empty() && reply != "b64_json" && reply != "url") return fail("'response_format' must be b64_json or url");
    if (background == "transparent") return fail("These models cannot make a transparent background");
    request.jpeg = format == "jpeg";
    request.jpeg_quality = std::max(request.jpeg_quality, 1);
    request.url = reply == "url";
    if (request.url && request.jpeg) return fail("With 'response_format' url, 'output_format' must be png");

    if (const json* stream = find("stream")) {
        if (!stream->is_boolean()) return fail("'stream' must be a boolean");
        if (stream->get<bool>()) return fail("'stream' is not supported for images");
    }
    return true;
}

ImageDefaults image_defaults(const std::string& architecture, const std::string& file, int effort) {
    std::string name = std::filesystem::u8path(file).filename().u8string();
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    // These are trained to need few steps, and look burnt with a high scale
    for (const char* fast : {"turbo", "lightning", "schnell", "lcm", "hyper"}) {
        if (name.find(fast) != std::string::npos) return {effort < 0 ? 2 : effort == 0 ? 4 : 8, 1.0f};
    }
    static constexpr int kSteps[] = {10, 20, 30, 40, 50};
    const int steps = kSteps[std::clamp(effort + 1, 0, 4)];
    if (architecture == "flux") return {steps, 1.0f};
    if (architecture == "sd3" || architecture == "sd35") return {steps, 4.5f};
    return {steps, 7.0f};
}

}  // namespace snapllm
