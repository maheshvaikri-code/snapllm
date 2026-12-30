#include "../src/trusted_certificates.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using snapllm::other_certificates;

int main() {
    const auto home = fs::temp_directory_path() /
        ("snapllm-trust-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto file = home / "cert.pem", folder = home / "certs", red_hat = home / "red-hat.crt", suse = home / "suse.pem";
    fs::create_directories(folder);
    const auto make = [](const fs::path& path) { std::ofstream(path) << "x"; };

    // Nothing is there, also not the folder
    assert(other_certificates(file, folder, {red_hat, suse}).empty());
    assert(other_certificates(file, home / "missing", {red_hat, suse}).empty());

    // The first one that exists; a folder is none
    make(suse);
    assert(other_certificates(file, folder, {red_hat, suse}) == suse);
    assert(other_certificates(file, home / "missing", {folder, suse}) == suse);
    make(red_hat);
    assert(other_certificates(file, folder, {red_hat, suse}) == red_hat);

    // OpenSSL does not find these names in its folder
    for (const auto* name : {"ca-bundle.crt", "5ed36f99.r0", "5ed36f9.0", "5ed36f99.", "5ed36g99.0", "README"}) make(folder / name);
    assert(other_certificates(file, folder, {red_hat}) == red_hat);

    make(folder / "5ed36f99.0");
    assert(other_certificates(file, folder, {red_hat}).empty());
    make(file);
    assert(other_certificates(file, home / "missing", {red_hat}).empty());

    fs::remove_all(home);
    std::cout << "trusted certificates: ok\n";
}
