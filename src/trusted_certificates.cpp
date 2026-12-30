#include "http_library.h"  // First: it sets up the Windows socket headers

#include "trusted_certificates.h"

#include <algorithm>
#include <cstdlib>
#include <system_error>

#ifdef SNAPLLM_HAS_HTTPS
#include <openssl/x509.h>
#endif

namespace snapllm {
namespace {

/// Such as 5ed36f99.0
bool named_by_number(const std::string& name) {
    return name.size() > 9 && name[8] == '.' && name.find_first_not_of("0123456789abcdef") == 8 &&
           name.find_first_not_of("0123456789", 9) == std::string::npos;
}

}  // namespace

std::filesystem::path other_certificates(const std::filesystem::path& file, const std::filesystem::path& folder,
                                         const std::vector<std::filesystem::path>& others) {
    std::error_code error;
    if (std::filesystem::is_regular_file(file, error)) return {};
    for (std::filesystem::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error)) {
        if (named_by_number(entry->path().filename().string())) return {};
    }
    const auto found = std::find_if(others.begin(), others.end(), [](const auto& other) {
        std::error_code ignored;
        return std::filesystem::is_regular_file(other, ignored);
    });
    return found == others.end() ? std::filesystem::path() : *found;
}

void trust_like_this_computer([[maybe_unused]] httplib::Client& client) {
#if defined(SNAPLLM_HAS_HTTPS) && !defined(_WIN32) && !defined(__APPLE__)
    // These variables say where they are, and OpenSSL reads them
    if (std::getenv(X509_get_default_cert_file_env()) || std::getenv(X509_get_default_cert_dir_env())) return;
    static const std::string bundle = other_certificates(X509_get_default_cert_file(), X509_get_default_cert_dir(), {
        "/etc/ssl/certs/ca-certificates.crt",                 // Debian, Ubuntu, Arch, Alpine
        "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",  // Fedora, Red Hat
        "/etc/pki/tls/certs/ca-bundle.crt",                   // Their older versions
        "/etc/ssl/ca-bundle.pem",                             // openSUSE
        "/var/lib/ca-certificates/ca-bundle.pem",
    }).string();
    if (!bundle.empty()) client.set_ca_cert_path(bundle);
#endif
}

}  // namespace snapllm
