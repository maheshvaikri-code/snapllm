/**
 * @file trusted_certificates.h
 * @brief Finds the certificates that this computer trusts
 *
 * An OpenSSL that is linked into the program looks for them in one folder, but Linux
 * distributions keep them in different ones. Windows and macOS have functions for this,
 * which cpp-httplib uses.
 */

#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace httplib { class Client; }

namespace snapllm {

/// The first of `others` that exists, or nothing if OpenSSL finds certificates itself:
/// in its file, or in its folder, where their names are made of a number.
std::filesystem::path other_certificates(const std::filesystem::path& file, const std::filesystem::path& folder,
                                         const std::vector<std::filesystem::path>& others);

/// Call this for every client that may connect to https://.
void trust_like_this_computer(httplib::Client& client);

}  // namespace snapllm
