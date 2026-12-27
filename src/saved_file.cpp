#include "snapllm/saved_file.h"

#include "nlohmann/json.hpp"

#include <fstream>
#include <iterator>

namespace snapllm::saved_file {

bool is_newer(const std::string& text, int known_version) {
    const auto content = nlohmann::json::parse(text, nullptr, false);
    if (!content.is_object()) return false;
    const auto version = content.find("version");
    return version != content.end() && version->is_number_integer() && *version > known_version;
}

std::string problem(const std::filesystem::path& file, int known_version) {
    std::ifstream input(file, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(input), {}};
    const std::string name = file.filename().string();
    if (is_newer(text, known_version)) {
        return name + " was saved by a newer version of SnapLLM and is left as it is. Install that version "
                      "again, or see 'Going back' in docs/UPGRADING.md.";
    }
    return name + " is damaged. Repair or remove it, then restart SnapLLM.";
}

}  // namespace snapllm::saved_file
