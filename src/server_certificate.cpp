#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/server_certificate.h"

#include "snapllm/encryption.h"
#include "snapllm/log_line.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <stdexcept>

#ifdef SNAPLLM_HAS_HTTPS
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

namespace snapllm {

#ifndef SNAPLLM_HAS_HTTPS

struct ServerCertificate::Loaded {};

ServerCertificate::ServerCertificate(std::filesystem::path, std::filesystem::path) {
    throw std::invalid_argument("This build of SnapLLM cannot use https://. Build it with OpenSSL 3 and -DSNAPLLM_HTTPS=ON, or use a "
                                "reverse proxy");
}
ServerCertificate::~ServerCertificate() = default;
std::unique_ptr<httplib::Server> ServerCertificate::make_server() { return nullptr; }
void ServerCertificate::watch() {}
ServerCertificate::State ServerCertificate::state() const { return {}; }
bool ServerCertificate::covers(std::string) const { return false; }
void ServerCertificate::check_files() const {}

#else

namespace {

constexpr auto kLookEvery = std::chrono::seconds(5);
constexpr uintmax_t kMaxFileBytes = 1024 * 1024;

template <auto Function>
struct Free {
    template <typename Thing>
    void operator()(Thing* thing) const { Function(thing); }
};
void free_chain(STACK_OF(X509)* chain) { sk_X509_pop_free(chain, X509_free); }
void free_names(GENERAL_NAMES* names) { GENERAL_NAMES_free(names); }

using Bio = std::unique_ptr<BIO, Free<BIO_free>>;
using Certificate = std::unique_ptr<X509, Free<X509_free>>;
using Chain = std::unique_ptr<STACK_OF(X509), Free<free_chain>>;
using PrivateKey = std::unique_ptr<EVP_PKEY, Free<EVP_PKEY_free>>;

std::string read_file(const std::filesystem::path& path, const char* what) {
    std::error_code error;
    const auto bytes = std::filesystem::file_size(path, error);  // Fails for folders
    std::ifstream input(path, std::ios::binary);
    if (error || !input || bytes > kMaxFileBytes) throw std::invalid_argument(std::string("The ") + what + " " + path.string() + " cannot be read");
    return {std::istreambuf_iterator<char>(input), {}};
}

Bio memory(const std::string& text) { return Bio(BIO_new_mem_buf(text.data(), static_cast<int>(text.size()))); }

/// Otherwise OpenSSL asks in the terminal, and the server waits.
int no_passphrase(char*, int, int, void*) { return -1; }

std::vector<std::string> names_of(X509* certificate) {
    std::vector<std::string> names;
    const std::unique_ptr<GENERAL_NAMES, Free<free_names>> list(
        static_cast<GENERAL_NAMES*>(X509_get_ext_d2i(certificate, NID_subject_alt_name, nullptr, nullptr)));
    for (int i = 0; list && i < sk_GENERAL_NAME_num(list.get()) && names.size() < 20; ++i) {
        const GENERAL_NAME* name = sk_GENERAL_NAME_value(list.get(), i);
        if (name->type != GEN_DNS && name->type != GEN_IPADD) continue;
        const ASN1_STRING* value = name->type == GEN_DNS ? name->d.dNSName : name->d.iPAddress;
        const unsigned char* data = ASN1_STRING_get0_data(value);
        const int length = ASN1_STRING_length(value);
        if (name->type == GEN_DNS) {
            names.emplace_back(reinterpret_cast<const char*>(data), static_cast<size_t>(length));
        } else {
            char text[INET6_ADDRSTRLEN] = {};
            if ((length == 4 || length == 16) && inet_ntop(length == 4 ? AF_INET : AF_INET6, data, text, sizeof(text))) names.emplace_back(text);
        }
    }
    return names;
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return text;
}

/// Seconds since 1970, or nothing if it is not a date.
std::optional<int64_t> unix_time(const ASN1_TIME* time) {
    int days = 0;
    int seconds = 0;
    if (ASN1_TIME_diff(&days, &seconds, nullptr, time) != 1) return std::nullopt;
    return static_cast<int64_t>(std::time(nullptr)) + int64_t{days} * 86400 + seconds;
}

}  // namespace

struct ServerCertificate::Loaded {
    std::string checksum;                       ///< Of both files
    Certificate certificate;
    Chain chain;
    PrivateKey key;
    int64_t starts_at = 0;
    int64_t ends_at = 0;
    std::vector<std::string> names;

    bool use_for(SSL* connection) const {
        return SSL_use_certificate(connection, certificate.get()) == 1 && SSL_use_PrivateKey(connection, key.get()) == 1 &&
               SSL_set1_chain(connection, chain.get()) == 1;
    }
    bool valid_now() const {
        const auto now = static_cast<int64_t>(std::time(nullptr));
        return starts_at <= now && now < ends_at;
    }
};

ServerCertificate::ServerCertificate(std::filesystem::path certificate, std::filesystem::path key)
    : certificate_path_(std::move(certificate)), key_path_(std::move(key)) {
    loaded_ = read(true);
    if (!loaded_->valid_now()) {
        LogLine(std::cerr) << "[HTTPS] The certificate " << (loaded_->ends_at <= std::time(nullptr) ? "has expired" : "is not valid yet")
                           << ". Browsers and programs will refuse it" << std::endl;
    }
#ifndef _WIN32
    std::error_code error;
    const auto rights = std::filesystem::status(key_path_, error).permissions();
    if (!error && (rights & std::filesystem::perms::others_read) != std::filesystem::perms::none) {
        LogLine(std::cerr) << "[HTTPS] Every user of this computer can read the private key " << key_path_.string() << std::endl;
    }
#endif
}

ServerCertificate::~ServerCertificate() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

std::shared_ptr<const ServerCertificate::Loaded> ServerCertificate::read(bool always) const {
    const std::string certificates = read_file(certificate_path_, "certificate");
    std::string key = read_file(key_path_, "private key");
    struct Wipe {
        std::string& text;
        ~Wipe() { encryption::wipe(text); }
    } wipe{key};
    auto loaded = std::make_shared<Loaded>();
    encryption::Key none;
    none.bytes.fill(0);
    loaded->checksum = encryption::checksum(none, certificates) + encryption::checksum(none, key);
    if (!always) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (loaded_->checksum == loaded->checksum) return nullptr;
    }

    ERR_clear_error();
    const Bio input = memory(certificates);
    loaded->certificate.reset(PEM_read_bio_X509(input.get(), nullptr, no_passphrase, nullptr));
    if (!loaded->certificate) throw std::invalid_argument("The certificate " + certificate_path_.string() + " is not a certificate in PEM format");
    loaded->chain.reset(sk_X509_new_null());
    while (Certificate next{PEM_read_bio_X509(input.get(), nullptr, no_passphrase, nullptr)}) {
        if (!loaded->chain || sk_X509_push(loaded->chain.get(), next.get()) == 0) throw std::invalid_argument("There is not enough memory for the certificate");
        next.release();  // The list has it now
    }
    if (ERR_GET_REASON(ERR_peek_last_error()) != PEM_R_NO_START_LINE) {  // Which is how the file ends
        ERR_clear_error();
        throw std::invalid_argument("The certificate " + certificate_path_.string() + " is damaged");
    }
    loaded->key.reset(PEM_read_bio_PrivateKey(memory(key).get(), nullptr, no_passphrase, nullptr));
    const bool fits = loaded->key && X509_check_private_key(loaded->certificate.get(), loaded->key.get()) == 1;
    ERR_clear_error();
    if (!loaded->key) {
        throw std::invalid_argument("The private key " + key_path_.string() + " is not a key in PEM format, or it has a passphrase, which SnapLLM does not support");
    }
    if (!fits) throw std::invalid_argument("The private key " + key_path_.string() + " does not belong to the certificate");

    // OpenSSL also refuses weak keys and signatures, but only when they are used
    const std::unique_ptr<SSL_CTX, Free<SSL_CTX_free>> context(SSL_CTX_new(TLS_server_method()));
    const std::unique_ptr<SSL, Free<SSL_free>> trial(context ? SSL_new(context.get()) : nullptr);
    if (!trial || !loaded->use_for(trial.get())) {
        const char* reason = ERR_reason_error_string(ERR_peek_last_error());
        const std::string text = reason ? reason : "unknown reason";
        ERR_clear_error();
        throw std::invalid_argument("The certificate " + certificate_path_.string() + " cannot be used: " + text);
    }

    const auto starts = unix_time(X509_get0_notBefore(loaded->certificate.get()));
    const auto ends = unix_time(X509_get0_notAfter(loaded->certificate.get()));
    if (!starts || !ends) throw std::invalid_argument("The certificate " + certificate_path_.string() + " has no valid beginning or end");
    loaded->starts_at = *starts;
    loaded->ends_at = *ends;
    loaded->names = names_of(loaded->certificate.get());
    return loaded;
}

std::unique_ptr<httplib::Server> ServerCertificate::make_server() {
    // Chosen for each connection: replacing it in the context would need all handshakes to wait, and the
    // function of the library for that leaves the old intermediate certificates in place
    const auto choose = [](SSL* connection, void* owner) -> int {
        auto& self = *static_cast<ServerCertificate*>(owner);
        std::shared_ptr<const Loaded> now;
        {
            std::lock_guard<std::mutex> lock(self.mutex_);
            now = self.loaded_;
        }
        return now->use_for(connection);
    };
    auto server = std::make_unique<httplib::SSLServer>([&](httplib::tls::ctx_t context) {
        auto* openssl = static_cast<SSL_CTX*>(context);
        SSL_CTX_set_cert_cb(openssl, choose, this);
        return SSL_CTX_set_min_proto_version(openssl, TLS1_2_VERSION) == 1;
    });
    if (!server->is_valid()) throw std::invalid_argument("HTTPS could not be started");
    return server;
}

void ServerCertificate::watch() {
    thread_ = std::thread([this] {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!wake_.wait_for(lock, kLookEvery, [this] { return stopping_; })) {
            lock.unlock();
            look_again();
            lock.lock();
        }
    });
}

void ServerCertificate::look_again() {
    std::string failure;
    try {
        if (auto loaded = read(false)) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (loaded_->valid_now() && !loaded->valid_now()) {
                throw std::invalid_argument("The certificate " + certificate_path_.string() + " has expired or is not valid yet");
            }
            loaded_ = std::move(loaded);
            LogLine() << "[HTTPS] New connections use the new certificate" << std::endl;
        }
    } catch (const std::exception& problem) {
        failure = problem.what();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (failure.empty()) {
        problem_.clear();
    } else if (failure == last_failure_ && failure != problem_) {  // The second time
        problem_ = failure;
        LogLine(std::cerr) << "[HTTPS] The earlier certificate stays in use. " << failure << std::endl;
    }
    last_failure_ = std::move(failure);
}

ServerCertificate::State ServerCertificate::state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return {loaded_->starts_at, loaded_->ends_at, loaded_->names, problem_};
}

bool ServerCertificate::covers(std::string host) const {
    if (const size_t colon = host.rfind(':'); colon != std::string::npos && host.find(']', colon) == std::string::npos) host.resize(colon);
    if (host.size() > 2 && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
    host = lower(std::move(host));
    const size_t dot = host.find('.');
    const auto names = state().names;
    return !host.empty() && std::any_of(names.begin(), names.end(), [&](const std::string& entry) {
        const std::string name = lower(entry);
        // *.example.com stands for one part
        return name == host || (name.rfind("*.", 0) == 0 && dot != std::string::npos && dot > 0 && name.substr(1) == host.substr(dot));
    });
}

void ServerCertificate::check_files() const { read(true); }

#endif

}  // namespace snapllm
