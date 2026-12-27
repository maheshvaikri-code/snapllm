/**
 * @file saved_file.h
 * @brief Why a file with settings cannot be read
 *
 * Each of these files has a "version", which is increased when an older SnapLLM would
 * misunderstand the content.
 */

#pragma once

#include <filesystem>
#include <string>

namespace snapllm::saved_file {

/// Whether the text is from a newer SnapLLM than one that knows this version.
bool is_newer(const std::string& text, int known_version);

/// What to tell the user about a file that could not be read. Such a file is not changed.
std::string problem(const std::filesystem::path& file, int known_version);

}  // namespace snapllm::saved_file
