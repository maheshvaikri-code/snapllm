#include "snapllm/model_hub.h"

#include "snapllm/remote_address.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <cstdio>
#include <map>

namespace snapllm::hub {
namespace {

using json = nlohmann::json;

constexpr size_t kMaxFound = 50;
constexpr size_t kMaxFiles = 2000;
constexpr size_t kMaxParts = 200;
constexpr size_t kMaxNameBytes = 200;
constexpr uint64_t kMaxFileBytes = uint64_t{1} << 41;  // 2 TB

bool is_hex(const std::string& text, size_t length) {
    return text.size() == length && text.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool is_letter_or_digit(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

std::string lower(std::string text) {
    for (char& c : text) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}

bool ends_with(const std::string& text, const std::string& end) {
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

std::string encoded(const std::string& text, const char* also) {
    std::string result;
    for (const char c : text) {
        if (is_letter_or_digit(c) || std::string("-._~").find(c) != std::string::npos || std::string(also).find(c) != std::string::npos) {
            result += c;
        } else {
            char code[4];
            std::snprintf(code, sizeof(code), "%%%02X", static_cast<unsigned char>(c));
            result += code;
        }
    }
    return result;
}

std::string text_of(const json& object, const char* name) {
    const auto found = object.find(name);
    return found != object.end() && found->is_string() ? found->get<std::string>() : "";
}

uint64_t number_of(const json& object, const char* name) {
    const auto found = object.find(name);
    return found != object.end() && found->is_number_unsigned() ? found->get<uint64_t>() : 0;
}

std::string license_of(const json& model) {
    const auto tags = model.find("tags");
    if (tags == model.end() || !tags->is_array()) return {};
    for (const auto& tag : *tags) {
        if (!tag.is_string()) continue;
        const auto text = tag.get<std::string>();
        if (text.rfind("license:", 0) == 0 && text.size() <= 60 &&
            std::all_of(text.begin() + 8, text.end(), [](char c) { return is_letter_or_digit(c) || c == '-' || c == '.' || c == '_'; })) {
            return text.substr(8);
        }
    }
    return {};
}

struct Part {
    std::string series;                ///< The path without the numbers
    size_t number = 1, of = 1;
};

/// "model-00002-of-00005.gguf" is the second of five.
Part part_of(const std::string& path) {
    constexpr size_t kTail = 20;       // -00002-of-00005.gguf
    if (path.size() > kTail) {
        const std::string tail = path.substr(path.size() - kTail);
        const auto digits = [&](size_t from) { return tail.find_first_not_of("0123456789", from) == from + 5; };
        if (tail[0] == '-' && digits(1) && tail.compare(6, 4, "-of-") == 0 && digits(10)) {
            return {path.substr(0, path.size() - kTail), std::stoul(tail.substr(1, 5)), std::stoul(tail.substr(10, 5))};
        }
    }
    return {path, 1, 1};
}

bool is_path(const std::string& path) {
    if (path.empty() || path.size() > 500) return false;
    for (size_t start = 0; start <= path.size();) {
        const size_t end = std::min(path.find('/', start), path.size());
        if (!is_file_name(path.substr(start, end - start))) return false;
        start = end + 1;
    }
    return true;
}

std::optional<ServerUrl> origin_of(const std::string& url) {
    const size_t scheme = url.find("://");
    if (scheme == std::string::npos) return std::nullopt;
    std::string ignored;
    return parse_server_url(url.substr(0, url.find_first_of("/?#", scheme + 3)), ignored);
}

}  // namespace

uint64_t Choice::size() const {
    uint64_t all = 0;
    for (const auto& file : files) all += file.size;
    return all;
}

bool is_repository_name(const std::string& text) {
    const size_t slash = text.find('/');
    if (slash == std::string::npos || text.size() > 200) return false;
    for (const auto& part : {text.substr(0, slash), text.substr(slash + 1)}) {
        if (part.empty() || !is_letter_or_digit(part.front()) || part.find("..") != std::string::npos ||
            !std::all_of(part.begin(), part.end(), [](char c) { return is_letter_or_digit(c) || c == '-' || c == '_' || c == '.'; })) return false;
    }
    return true;
}

bool is_file_name(const std::string& text) {
    if (text.empty() || text.size() > kMaxNameBytes || !(is_letter_or_digit(text.front()) || text.front() == '_') ||
        text.back() == '.' || text.back() == ' ') return false;
    if (!std::all_of(text.begin(), text.end(), [](char c) { return is_letter_or_digit(c) || std::string(" -_.+()[]=,@").find(c) != std::string::npos; })) return false;
    // Windows opens a device for these, whatever follows the point
    const std::string stem = lower(text.substr(0, text.find('.')));
    for (const char* device : {"con", "prn", "aux", "nul"}) if (stem == device) return false;
    return !(stem.size() == 4 && (stem.rfind("com", 0) == 0 || stem.rfind("lpt", 0) == 0) && stem[3] >= '0' && stem[3] <= '9');
}

std::optional<Wanted> read_wanted(std::string text) {
    for (const char* start : {"https://", "huggingface.co/", "hf.co/"}) {
        if (text.rfind(start, 0) == 0) text.erase(0, std::string(start).size());
    }
    const size_t colon = text.find(':');
    Wanted result{text.substr(0, colon), colon == std::string::npos ? "" : text.substr(colon + 1)};
    const bool usable = is_repository_name(result.repository) && (colon == std::string::npos || is_path(result.tag));
    return usable ? std::optional(result) : std::nullopt;
}

std::optional<size_t> find_choice(const std::vector<Choice>& choices, const std::string& tag) {
    const std::string wanted = lower(tag);
    if (wanted.empty()) return std::nullopt;
    std::vector<size_t> exact, similar;
    for (size_t i = 0; i < choices.size(); ++i) {
        const std::string path = lower(choices[i].path());
        const std::string name = part_of(path.substr(path.rfind('/') + 1)).series;
        const std::string stem = ends_with(name, ".gguf") ? name.substr(0, name.size() - 5) : name;
        if (path == wanted || lower(choices[i].files.front().name()) == wanted) return i;
        if (choices[i].projector || !ends_with(stem, wanted)) continue;
        // "q4_0" is not the end of "iq4_0", and "ud-q4_k_m" is another kind than "q4_k_m"
        const std::string before = stem.substr(0, stem.size() - wanted.size());
        if (!before.empty() && (is_letter_or_digit(before.back()) || before.back() == '_')) continue;
        (ends_with(before, "-ud-") ? similar : exact).push_back(i);
    }
    const auto& found = exact.empty() ? similar : exact;
    return found.size() == 1 ? std::optional(found.front()) : std::nullopt;
}

bool is_checksum(const std::string& text) { return is_hex(text, 64); }
bool is_commit(const std::string& text) { return is_hex(text, 40); }

std::optional<std::vector<Found>> read_search(const std::string& reply) {
    const json list = json::parse(reply, nullptr, false);
    if (!list.is_array()) return std::nullopt;
    std::vector<Found> result;
    for (const auto& model : list) {
        if (!model.is_object() || result.size() == kMaxFound) continue;
        const std::string id = text_of(model, "id");
        if (is_repository_name(id)) result.push_back({id, license_of(model), number_of(model, "downloads")});
    }
    return result;
}

bool is_helper_file(const std::string& name) {
    const std::string lowered = lower(name);
    for (const char* start : {"mtp-", "dflash-", "dspark-", "eagle-", "eagle3-", "imatrix"}) if (lowered.rfind(start, 0) == 0) return true;
    return lowered.find("imatrix.gguf") != std::string::npos;
}

std::optional<Repository> read_repository(const std::string& reply) {
    const json model = json::parse(reply, nullptr, false);
    if (!model.is_object()) return std::nullopt;
    Repository result;
    result.id = text_of(model, "id");
    result.commit = text_of(model, "sha");
    result.license = license_of(model);
    if (const auto gguf = model.find("gguf"); gguf != model.end() && gguf->is_object()) result.architecture = text_of(*gguf, "architecture");
    // false, "auto" or "manual"
    const auto gated = model.find("gated");
    result.gated = gated != model.end() && !(gated->is_boolean() && !gated->get<bool>()) && !gated->is_null();
    const auto files = model.find("siblings");
    if (!is_repository_name(result.id) || !is_commit(result.commit) || files == model.end() || !files->is_array()) return std::nullopt;

    std::map<std::string, std::map<size_t, File>> series;  // Parts by number
    std::map<std::string, size_t> wanted;
    size_t count = 0;
    for (const auto& entry : *files) {
        if (!entry.is_object() || ++count > kMaxFiles) continue;
        const auto lfs = entry.find("lfs");
        if (lfs == entry.end() || !lfs->is_object()) continue;
        File file{text_of(entry, "rfilename"), number_of(*lfs, "size"), text_of(*lfs, "sha256")};
        if (!is_path(file.path) || is_helper_file(file.name()) || !ends_with(file.path, ".gguf") || file.size == 0 || file.size > kMaxFileBytes || !is_checksum(file.sha256)) continue;
        const Part part = part_of(file.path);
        if (part.number == 0 || part.number > part.of || part.of > kMaxParts) continue;
        const std::string name = part.series + "/" + std::to_string(part.of);
        series[name][part.number] = std::move(file);
        wanted[name] = part.of;
    }
    for (auto& [name, parts] : series) {
        if (parts.size() != wanted[name]) continue;        // It could not be loaded
        Choice choice;
        for (auto& [number, file] : parts) choice.files.push_back(std::move(file));
        choice.projector = lower(choice.files.front().name()).find("mmproj") != std::string::npos;
        result.choices.push_back(std::move(choice));
    }
    std::stable_sort(result.choices.begin(), result.choices.end(), [](const Choice& x, const Choice& y) {
        return x.projector != y.projector ? y.projector : x.size() < y.size();
    });
    return result;
}

std::string search_path(const std::string& query) {
    return "/api/models?filter=gguf&sort=downloads&direction=-1&limit=20&search=" + encoded(query, "");
}

std::string repository_path(const std::string& id) { return "/api/models/" + encoded(id, "/") + "?blobs=true"; }

std::string file_path(const std::string& repository, const std::string& commit, const std::string& path) {
    return "/" + encoded(repository, "/") + "/resolve/" + commit + "/" + encoded(path, "/");
}

std::optional<Person> read_person(const std::string& reply) {
    const json content = json::parse(reply, nullptr, false);
    if (!content.is_object()) return std::nullopt;
    Person result{text_of(content, "name"), true};
    if (result.name.empty() || result.name.size() > 100) return std::nullopt;
    const auto auth = content.find("auth");
    if (auth == content.end() || !auth->is_object()) return result;
    const auto token = auth->find("accessToken");
    if (token == auth->end() || !token->is_object()) return result;
    const std::string role = text_of(*token, "role");
    result.can_write = role != "read" && role != "fineGrained";  // The rights of the second kind were chosen one by one
    return result;
}

bool is_same_server(const std::string& address, const std::string& other) {
    const auto one = origin_of(address), two = origin_of(other);
    return one && two && one->origin() == two->origin();
}

std::optional<std::string> next_address(const std::string& current, const std::string& location) {
    const auto from = origin_of(current);
    if (!from || location.empty()) return std::nullopt;
    if (location.front() == '/' && location.compare(0, 2, "//") != 0) return from->origin() + location;
    const auto to = origin_of(location);
    if (!to) return std::nullopt;
    if (to->origin() == from->origin()) return location;
    const std::string host = lower(to->host);
    const bool theirs = host == "huggingface.co" || ends_with(host, ".huggingface.co") || host == "hf.co" || ends_with(host, ".hf.co");
    return to->https && theirs ? std::optional(location) : std::nullopt;
}

}  // namespace snapllm::hub
