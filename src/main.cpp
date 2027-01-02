/**
 * @file main.cpp
 * @brief SnapLLM CLI - Switch models in a snap!
 */

#include "snapllm/vpid_workspace.h"
#include "snapllm/dequant_cache.h"
#include "snapllm/model_manager.h"
#include "snapllm/model_hub.h"
#include "snapllm/server.h"
#include "snapllm/daemon_manager.h"
#include "snapllm/listening_port.h"
#include "snapllm/server_security.h"
#include "snapllm/backup.h"
#include "snapllm/version.h"
#include "snapllm/ison/ison_formatter.hpp"
#include "nlohmann/json.hpp"
#ifdef SNAPLLM_HAS_DIFFUSION
#include "snapllm/diffusion_bridge.h"
#include "snapllm/model_types.h"
#endif
#ifdef SNAPLLM_HAS_MULTIMODAL
#include "snapllm/multimodal_bridge.h"
#include "snapllm/chat_pictures.h"
#endif
#include <iostream>
#include <string>
#include <memory>
#include <fstream>
#include <vector>
#include <chrono>
#include <iomanip>
#include <cstdlib>
#include <filesystem>
#include <algorithm>
#include <cstring>
#include <atomic>
#include <csignal>
#include <optional>
#include <thread>
#include <sstream>
#include <random>

using json = nlohmann::json;

#ifdef _WIN32
#include <windows.h>
#include <io.h>
#define isatty _isatty
#define fileno _fileno
#else
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#include <cerrno>
#endif

// Get default workspace path based on OS
std::string get_default_workspace() {
#ifdef _WIN32
    const char* userprofile = std::getenv("USERPROFILE");
    if (userprofile) {
        return std::string(userprofile) + "\\SnapLLM_Workspace";
    }
    const char* homedrive = std::getenv("HOMEDRIVE");
    const char* homepath = std::getenv("HOMEPATH");
    if (homedrive && homepath) {
        return std::string(homedrive) + std::string(homepath) + "\\SnapLLM_Workspace";
    }
    return "C:\\SnapLLM_Workspace";  // Fallback to C: drive
#else
    const char* home = std::getenv("HOME");
    if (home) {
        return std::string(home) + "/SnapLLM_Workspace";
    }
    return "/tmp/SnapLLM_Workspace";  // Fallback for Linux
#endif
}

static std::string get_default_config_path() {
    const char* env_config = std::getenv("SNAPLLM_CONFIG_PATH");
    if (env_config && std::strlen(env_config) > 0) {
        return std::string(env_config);
    }
#ifdef _WIN32
    const char* appdata = std::getenv("APPDATA");
    if (appdata) {
        return std::string(appdata) + "\\SnapLLM\\config.json";
    }
    const char* userprofile = std::getenv("USERPROFILE");
    if (userprofile) {
        return std::string(userprofile) + "\\SnapLLM\\config.json";
    }
    return "C:\\SnapLLM\\config.json";
#else
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg) {
        return std::string(xdg) + "/snapllm/config.json";
    }
    const char* home = std::getenv("HOME");
    if (home) {
        return std::string(home) + "/.config/snapllm/config.json";
    }
    return "/tmp/snapllm/config.json";
#endif
}

static std::filesystem::path get_api_key_path(const std::string& config_path) {
    const char* key_file_env = std::getenv("SNAPLLM_API_KEY_FILE");
    return key_file_env && *key_file_env
        ? std::filesystem::path(key_file_env)
        : std::filesystem::path(config_path).parent_path() / "api_key";
}

static std::string load_or_generate_api_key(const std::filesystem::path& key_path) {
    std::ifstream input(key_path);
    std::string key;
    if (input && std::getline(input, key) && snapllm::security::meets_api_key_policy(key)) {
        // Keys written by earlier releases used the default permissions.
        std::error_code ignored;
        std::filesystem::permissions(
            key_path,
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
            ignored);
        return key;
    }
    input.close();  // Windows cannot replace an open file
    key = snapllm::security::generate_api_key();
    if (!snapllm::security::write_api_key_file(key_path, key)) {
        std::cerr << "[Server] Warning: could not store the API key in " << key_path
                  << "; a new key will be generated on the next start\n";
    }
    return key;
}

/// Reads a line from the terminal without showing it, or from a pipe.
static std::string read_passphrase(const char* question) {
    const bool terminal = isatty(fileno(stdin));
#ifdef _WIN32
    const HANDLE console = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (terminal && GetConsoleMode(console, &mode)) SetConsoleMode(console, mode & ~DWORD{ENABLE_ECHO_INPUT});
#else
    termios shown{};
    const bool changed = terminal && tcgetattr(STDIN_FILENO, &shown) == 0;
    if (changed) {
        termios hidden = shown;
        hidden.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden);
    }
#endif
    if (terminal) std::cerr << question << std::flush;
    std::string line;
    std::getline(std::cin, line);
    if (!line.empty() && line.back() == '\r') line.pop_back();
#ifdef _WIN32
    if (terminal && mode != 0) SetConsoleMode(console, mode);
#else
    if (changed) tcsetattr(STDIN_FILENO, TCSAFLUSH, &shown);
#endif
    if (terminal) std::cerr << "\n";
    return line;
}

/// Carries out --backup or --restore. The server may be running.
static int run_backup_command(bool restore, const std::filesystem::path& file,
                              const std::filesystem::path& config_file) {
    using namespace snapllm;
    namespace fs = std::filesystem;
    const auto fail = [](const std::string& message) {
        std::cerr << message << "\n";
        return 1;
    };
    encryption::SecretBox secrets(config_file.parent_path());
    std::string error;
    std::error_code problem;
    if (restore) {
        std::ifstream input(file, std::ios::binary);
        if (!input) return fail("The backup " + file.string() + " cannot be read");
        const std::string text{std::istreambuf_iterator<char>(input), {}};
        const auto opened = backup::open(text, read_passphrase("Passphrase of the backup: "), error);
        if (!opened) return fail(error);
        std::vector<std::string> parts;
        for (const auto& [part, content] : opened->parts) parts.push_back(part);
        if (!backup::prepare_restore(*opened, parts, config_file, secrets, error)) return fail(error);
        std::cout << "The backup is checked. It is restored the next time the SnapLLM server starts.\n";
        return 0;
    }
    if (fs::exists(file, problem) || problem) return fail(file.string() + " exists already. Choose another name.");
    const std::string passphrase = read_passphrase("Passphrase for the backup (at least 12 characters): ");
    if (isatty(fileno(stdin)) && read_passphrase("Repeat it: ") != passphrase) {
        return fail("The passphrases are different");
    }
    const auto text = backup::create(config_file, secrets, passphrase, error);
    if (!text) return fail(error);
    if (!security::write_private_file(file, *text)) return fail(file.string() + " could not be written");
    std::cout << "Saved " << file.string() << ". Without the passphrase it cannot be restored.\n";
    return 0;
}

/// Replaces the files if a backup is waiting to be restored.
static void finish_restore(const std::filesystem::path& config_file) {
    using snapllm::backup::Applied;
    const auto applied = snapllm::backup::apply_restore(config_file);
    if (applied.result == Applied::Result::Restored) {
        std::cout << "[Restore] The backup was restored. The earlier files are in " << applied.previous << std::endl;
    } else if (applied.result == Applied::Result::Failed) {
        std::cerr << "[Restore] The backup could not be restored, and will be tried again at the next start: "
                  << applied.error << std::endl;
    }
}

/// Copies the settings aside if another version ran the last time.
static void copy_settings_before_new_version(const std::filesystem::path& config_file) {
    const auto copies = snapllm::backup::copy_before_new_version(config_file, SNAPLLM_VERSION);
    const std::string last = copies.last_version.empty() ? "an earlier version" : copies.last_version;
    if (!copies.folder.empty()) {
        std::cout << "[Upgrade] SnapLLM " << SNAPLLM_VERSION << " uses the settings of " << last
                  << ". Copies of them are in " << copies.folder << std::endl;
    }
    if (!copies.error.empty()) {
        std::cerr << "[Upgrade] The settings could not be copied before SnapLLM " << SNAPLLM_VERSION
                  << " uses them: " << copies.error << std::endl;
    }
}

/**
 * Replace this process with a fresh copy of itself. The process ID stays the
 * same, so Docker and the daemon PID file keep tracking the right process.
 * Returns only on failure.
 */
static int restart_process(char* argv[]) {
#ifdef _WIN32
    (void)argv;
    return 1;
#else
    const std::string executable = snapllm::program_path();
    // Do not leak sockets, model files, or device handles into the new image.
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator("/dev/fd", error)) {
        const int fd = std::atoi(entry.path().filename().c_str());
        if (fd > STDERR_FILENO) fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    setenv("SNAPLLM_RESTARTED", "1", 1);
    std::cout << "[Server] Restarting..." << std::endl;
    execv(executable.c_str(), argv);
    std::cerr << "[Server] Restart failed: " << std::strerror(errno) << "\n";
    return 1;
#endif
}

/// The signal that asked the server to stop, or 0.
static volatile std::sig_atomic_t stop_signal = 0;

extern "C" void on_stop_signal(int signal) {
    stop_signal = signal;
    std::signal(signal, SIG_DFL);      // The second one ends the program at once
}

/// Ends the server in an orderly way when the system or the user stops it: no new requests,
/// time for replies that are being written, and nothing that was counted is lost.
class StopWatch {
public:
    explicit StopWatch(snapllm::SnapLLMServer& server) : server_(server), thread_([this] { watch(); }) {}
    ~StopWatch() {
        done_ = true;
        thread_.join();
    }

private:
    // Docker ends a container 10 seconds after it asked it to stop
    static constexpr std::chrono::seconds kPatience{8};
    static constexpr std::chrono::seconds kPatienceWithOthers{6};   // So that the rest can end in order

    void watch() {
        std::optional<std::chrono::steady_clock::time_point> asked;
        while (!done_) {
            if (stop_signal != 0) {
                if (!asked) asked = std::chrono::steady_clock::now();
                server_.stop();        // Again each time, in case it was not listening yet
                const auto waited = std::chrono::steady_clock::now() - *asked;
                if (waited > kPatienceWithOthers) server_.cut_off_other_servers();
                if (waited > kPatience) {
                    server_.save_usage();
                    std::cerr << "[Server] Requests that were still running have been cut off" << std::endl;
                    std::_Exit(0);     // All files are complete at any time
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    snapllm::SnapLLMServer& server_;
    std::atomic<bool> done_{false};
    std::thread thread_;
};

static bool load_config_file(const std::string& path, json& out, std::string& error) {
    if (path.empty()) return false;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return false;
    }
    std::ifstream in(path);
    if (!in) {
        error = "Failed to open config file: " + path;
        return false;
    }
    try {
        in >> out;
        return true;
    } catch (const std::exception& e) {
        error = std::string("Failed to parse config file: ") + e.what();
        return false;
    }
}

static bool try_get_string(const json& root, const char* section, const char* key, std::string& out) {
    if (root.contains(section) && root[section].is_object()) {
        const auto& section_obj = root[section];
        if (section_obj.contains(key) && section_obj[key].is_string()) {
            out = section_obj[key].get<std::string>();
            return true;
        }
    }
    if (root.contains(key) && root[key].is_string()) {
        out = root[key].get<std::string>();
        return true;
    }
    return false;
}

static bool try_get_int(const json& root, const char* section, const char* key, int& out) {
    if (root.contains(section) && root[section].is_object()) {
        const auto& section_obj = root[section];
        if (section_obj.contains(key) && section_obj[key].is_number_integer()) {
            out = section_obj[key].get<int>();
            return true;
        }
    }
    if (root.contains(key) && root[key].is_number_integer()) {
        out = root[key].get<int>();
        return true;
    }
    return false;
}

static bool try_get_bool(const json& root, const char* section, const char* key, bool& out) {
    if (root.contains(section) && root[section].is_object()) {
        const auto& section_obj = root[section];
        if (section_obj.contains(key) && section_obj[key].is_boolean()) {
            out = section_obj[key].get<bool>();
            return true;
        }
    }
    if (root.contains(key) && root[key].is_boolean()) {
        out = root[key].get<bool>();
        return true;
    }
    return false;
}

using namespace snapllm;
using namespace snapllm::ison_fmt;

// Enable ANSI escape sequences on Windows console
bool enable_ansi_console() {
#ifdef _WIN32
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut == INVALID_HANDLE_VALUE) return false;

    DWORD dwMode = 0;
    if (!GetConsoleMode(hOut, &dwMode)) return false;

    dwMode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING;
    if (!SetConsoleMode(hOut, dwMode)) return false;

    // Set console to UTF-8
    SetConsoleOutputCP(CP_UTF8);
    return true;
#else
    return true;
#endif
}

void print_banner() {
    // Try to enable ANSI colors on Windows
    bool ansi_enabled = enable_ansi_console();

    // ANSI color codes: Blue for "Snap", Orange for "LLM"
    const char* BLUE = ansi_enabled ? "\033[38;5;33m" : "";
    const char* ORANGE = ansi_enabled ? "\033[38;5;208m" : "";
    const char* RESET = ansi_enabled ? "\033[0m" : "";
    const char* BOLD = ansi_enabled ? "\033[1m" : "";

    std::cout << BOLD << "\n";
    std::cout << BLUE << "  ███████╗███╗   ██╗ █████╗ ██████╗ " << ORANGE << "██╗     ██╗     ███╗   ███╗\n";
    std::cout << BLUE << "  ██╔════╝████╗  ██║██╔══██╗██╔══██╗" << ORANGE << "██║     ██║     ████╗ ████║\n";
    std::cout << BLUE << "  ███████╗██╔██╗ ██║███████║██████╔╝" << ORANGE << "██║     ██║     ██╔████╔██║\n";
    std::cout << BLUE << "  ╚════██║██║╚██╗██║██╔══██║██╔═══╝ " << ORANGE << "██║     ██║     ██║╚██╔╝██║\n";
    std::cout << BLUE << "  ███████║██║ ╚████║██║  ██║██║     " << ORANGE << "███████╗███████╗██║ ╚═╝ ██║\n";
    std::cout << BLUE << "  ╚══════╝╚═╝  ╚═══╝╚═╝  ╚═╝╚═╝     " << ORANGE << "╚══════╝╚══════╝╚═╝     ╚═╝\n";
    std::cout << RESET << "\n";
    std::cout << "                    " << ORANGE << "* " << RESET << "Switch models in a snap!" << ORANGE << " *" << RESET << "\n";
    std::cout << "                         v" << SNAPLLM_VERSION << "\n";
    std::cout << "                  Developed by AroorA AI Lab\n";
    std::cout << std::endl;
}

void print_usage() {
    std::cout << "Usage: snapllm [OPTIONS]\n\n";
    std::cout << "Text LLM Options:\n";
    std::cout << "  --workspace-root PATH     Root directory for model workspaces (default: ~/SnapLLM_Workspace)\n";
    std::cout << "  --load-model NAME PATH    Load and dequantize a model (can specify multiple times)\n";
    std::cout << "  --switch-model NAME       Switch to a different model\n";
    std::cout << "  --prompt TEXT             Generate text with current model\n";
    std::cout << "  --generate PROMPT         Generate text from prompt\n";
    std::cout << "  --multi-model-test        Run multi-model switching benchmark\n";
    std::cout << "  --list-models             List loaded models\n";
    std::cout << "  --stats                   Show statistics\n";
    std::cout << "  --enable-validation       Enable tensor validation at all stages\n";
    std::cout << "\nSampling Parameters:\n";
    std::cout << "  --max-tokens N            Maximum tokens to generate (default: 2000)\n";
    std::cout << "  --temperature FLOAT       Sampling temperature (default: 0.8)\n";
    std::cout << "  --top-p FLOAT             Top-p (nucleus) sampling (default: 0.95)\n";
    std::cout << "  --top-k INT               Top-k sampling (default: 40)\n";
    std::cout << "  --repeat-penalty FLOAT    Repetition penalty (default: 1.1)\n";
    std::cout << "  --presence-penalty FLOAT  Presence penalty (default: 0.0)\n";
    std::cout << "  --frequency-penalty FLOAT Frequency penalty (default: 0.0)\n";
    std::cout << "  --seed INT                Random seed (-1 for random)\n";
    std::cout << "  --stop TEXT               Stop sequence (can use multiple times)\n";
    std::cout << "\nGPU Configuration:\n";
    std::cout << "  --gpu-layers N            Number of layers on GPU (-1=auto, 0=CPU-only, 999=all)\n";
    std::cout << "  --vram-budget MB          VRAM budget in MB (default: 0, as much as the GPU has free)\n";
    std::cout << "\nServer Mode (OpenAI-compatible HTTP API):\n";
    std::cout << "  --server                  Start HTTP server mode\n";
    std::cout << "  -hf, --hf-model MODEL     Also download a model from Hugging Face and load it, such as Qwen/Qwen3-4B-GGUF:Q4_K_M\n";
    std::cout << "                            Without :Q4_K_M, the file that fits this computer best\n";
    std::cout << "  SNAPLLM_HF_MODEL          The same\n";
    std::cout << "  --daemon                  Start the local API as a user-level background process\n";
    std::cout << "  --daemon-stop             Stop the user-level background process\n";
    std::cout << "  --daemon-status           Show daemon status\n";
    std::cout << "  --backup FILE             Save settings, keys, sign-on, routes, servers and usage, encrypted\n";
    std::cout << "  --restore FILE            Restore a backup at the next start of the server\n";
    std::cout << "  --host HOST               Server host (default: 127.0.0.1)\n";
    std::cout << "  --port PORT               Server port (default: 6930)\n";
    std::cout << "  --ui-dir PATH             Web UI files directory (default: ui, next to the folder of the program)\n";
    std::cout << "  SNAPLLM_API_KEY           Optional stable API key (generated automatically off loopback)\n";
    std::cout << "  --tls-cert FILE           Answer https:// with this certificate and its chain, in PEM format\n";
    std::cout << "  --tls-key FILE            Its private key, without a passphrase\n";
    std::cout << "  SNAPLLM_TLS_CERT, SNAPLLM_TLS_KEY   The same\n";
    std::cout << "  SNAPLLM_NETWORK_GUARD     reverse-proxy or loopback-port-publish (required off loopback without a certificate)\n";
    std::cout << "  --cors-origin ORIGIN      Allow an exact browser origin (repeatable)\n";
    std::cout << "  --trusted-proxy ADDRESS   Believe X-Forwarded-For of this proxy, e.g. 127.0.0.1 or 10.0.0.0/8 (repeatable)\n";
    std::cout << "  SNAPLLM_TRUSTED_PROXIES   The same as a list with commas\n";
#ifdef SNAPLLM_HAS_DIFFUSION
    std::cout << "\nImage Generation Options:\n";
    std::cout << "  --load-diffusion NAME PATH  Load a diffusion model (SD/SDXL/FLUX)\n";
    std::cout << "  --generate-image PROMPT     Generate image from prompt\n";
    std::cout << "  --output PATH               Output path for generated image\n";
    std::cout << "  --width N                   Image width (default: 512)\n";
    std::cout << "  --height N                  Image height (default: 512)\n";
    std::cout << "  --steps N                   Sampling steps (default: 20)\n";
    std::cout << "  --cfg-scale N               CFG scale (default: 7.0)\n";
    std::cout << "  --seed N                    Random seed (-1 for random)\n";
    std::cout << "  --negative PROMPT           Negative prompt\n";
#endif
#ifdef SNAPLLM_HAS_MULTIMODAL
    std::cout << "\nMultimodal (Vision) Options:\n";
    std::cout << "  --multimodal MODEL MMPROJ   Load multimodal model with projector\n";
    std::cout << "  --image PATH                Image file for vision input (can specify multiple)\n";
    std::cout << "  --vision-prompt TEXT        Question. <__media__> is the place of the picture, else it is at the end\n";
    std::cout << "  --max-tokens N              Maximum tokens to generate (default: 512)\n";
#endif
    std::cout << "  --help                    Show this help\n";
    std::cout << "\nExamples:\n";
    std::cout << "  # Load multiple models and test switching\n";
    std::cout << "  snapllm --load-model medicine D:\\Models\\medicine-llm.Q8_0.gguf \\\n";
    std::cout << "          --load-model legal D:\\Models\\legal-llama.gguf \\\n";
    std::cout << "          --multi-model-test\n\n";
    std::cout << "  # Load single model and generate\n";
    std::cout << "  snapllm --load-model medicine D:\\Models\\medicine-llm.Q8_0.gguf \\\n";
    std::cout << "          --prompt \"What is diabetes?\"\n\n";
#ifdef SNAPLLM_HAS_DIFFUSION
    std::cout << "  # Generate image with diffusion model\n";
    std::cout << "  snapllm --load-diffusion sdxl D:\\Models\\sd_xl_base_1.0.safetensors \\\n";
    std::cout << "          --generate-image \"A beautiful sunset over mountains\" \\\n";
    std::cout << "          --output sunset.png --width 1024 --height 1024\n\n";
#endif
    std::cout << "\nNOTE: Per-model workspaces are stored at <workspace-root>/<model>/<quant>/" << std::endl;
}

// Multi-model test with switching
void run_multi_model_test(std::shared_ptr<ModelManager> manager,
                          const std::vector<std::pair<std::string, std::string>>& model_prompts) {
    std::cout << "\n";
    std::cout << "============================================================\n";
    std::cout << "  MULTI-MODEL SWITCHING BENCHMARK\n";
    std::cout << "============================================================\n\n";

    auto loaded = manager->get_loaded_models();
    std::cout << "Loaded models: " << loaded.size() << "\n";
    for (const auto& m : loaded) {
        std::cout << "  - " << m << "\n";
    }
    std::cout << "\n";

    // Run tests for each model
    for (const auto& [model_name, prompt] : model_prompts) {
        std::cout << "------------------------------------------------------------\n";
        std::cout << "MODEL: " << model_name << "\n";
        std::cout << "PROMPT BYTES: " << prompt.size() << "\n";
        std::cout << "------------------------------------------------------------\n";

        // Time the model switch
        auto switch_start = std::chrono::high_resolution_clock::now();
        bool switched = manager->switch_model(model_name);
        auto switch_end = std::chrono::high_resolution_clock::now();

        if (!switched) {
            std::cout << "ERROR: Failed to switch to model: " << model_name << "\n\n";
            continue;
        }

        auto switch_us = std::chrono::duration_cast<std::chrono::microseconds>(switch_end - switch_start);
        std::cout << "SWITCH TIME: " << (switch_us.count() / 1000.0) << " ms\n\n";

        // Generate response
        auto gen_start = std::chrono::high_resolution_clock::now();
        std::string response = manager->generate(prompt, 50);
        auto gen_end = std::chrono::high_resolution_clock::now();

        double gen_ms = std::chrono::duration<double, std::milli>(gen_end - gen_start).count();
        double tok_per_sec = 50.0 / (gen_ms / 1000.0);

        std::cout << "RESPONSE:\n" << response << "\n\n";
        std::cout << "GENERATION: " << std::fixed << std::setprecision(2)
                  << gen_ms << " ms | " << tok_per_sec << " tok/s\n\n";
    }

    // Final summary
    std::cout << "============================================================\n";
    std::cout << "  BENCHMARK COMPLETE\n";
    std::cout << "============================================================\n";
    std::cout << "Model switch test completed; see measured timings above.\n\n";
}

// Check if launched by double-click (no console parent)
bool is_interactive_launch() {
#ifdef _WIN32
    DWORD processList[2];
    DWORD count = GetConsoleProcessList(processList, 2);
    // If only 1 process attached to console, we created it (double-click)
    return count <= 1;
#else
    return !isatty(fileno(stdin));
#endif
}

void wait_for_keypress() {
    std::cout << "\nPress Enter to exit...";
    std::cin.get();
}

constexpr const char* kDefaultHost = "127.0.0.1";
constexpr int kDefaultPort = 6930;

/// Linux keeps the port of an ended server of versions up to 1.18.1 for a minute.
constexpr std::chrono::seconds kPortPatience{65};

/// Asks for the port before all other settings are read.
static std::string port_problem_at_start(int argc, char** argv, const std::string& config_path) {
    std::string host = kDefaultHost, text;
    int port = kDefaultPort, number = 0;
    json saved;
    if (load_config_file(config_path, saved, text)) {
        if (try_get_string(saved, "server", "host", text) && !text.empty()) host = text;
        if (try_get_int(saved, "server", "port", number) && number >= 1 && number <= 65535) port = number;
    }
    for (int i = 1; i + 1 < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--host") host = argv[++i];
        else if (arg == "--port") port = std::atoi(argv[++i]);
    }
    if (port < 1 || port > 65535 || !security::is_valid_bind_host(host)) return {};  // Later there is a better message
    return port_problem(host, port, kPortPatience);
}

/// Two servers would overwrite each other's keys, usage and settings. Returns false if there is another one.
static bool lock_settings(security::FileLock& lock, const std::string& config_path) {
    namespace fs = std::filesystem;
    const fs::path folder = fs::path(config_path).parent_path();
    std::error_code ignored;
    fs::create_directories(folder, ignored);
    using State = security::FileLock::State;
    State state = lock.take(folder / ".lock");
    for (int i = 0; i < 50 && state == State::Busy; ++i) {   // One that is ending needs up to 8 seconds
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        state = lock.take(folder / ".lock");
    }
    if (state == State::Busy) {
        std::cerr << "[Server] Another SnapLLM uses the settings in " << folder.string() << ". Stop it, or give this one a folder "
                     "of its own with SNAPLLM_CONFIG_PATH=/other/folder/config.json\n";
        return false;
    }
    return true;  // The server tells if it cannot write there
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--version") {
        std::cout << "SnapLLM " << SNAPLLM_VERSION << '\n';
        return 0;
    }
    print_banner();

    // If no arguments and launched interactively (double-click), show help and wait
    if (argc == 1) {
        std::cout << "No arguments provided. Showing help:\n\n";
        print_usage();

        if (is_interactive_launch()) {
            wait_for_keypress();
        }
        return 0;
    }

    // Parse arguments
    std::string workspace_root = get_default_workspace();
    bool list_mode = false;
    bool stats_mode = false;
    bool enable_validation = false;
    bool multi_model_test = false;
    OutputFormat output_format = OutputFormat::Plain;

    // Support multiple models
    std::vector<std::pair<std::string, std::string>> models_to_load;  // (name, path)
    std::string switch_model_name;
    std::string generate_prompt;
    std::string prompt_text;
    bool stream_mode = false;
    std::string batch_prompts_file;

    // Sampling parameters (API-compatible)
    float temperature = 0.8f;
    float top_p = 0.95f;
    int top_k = 40;
    float repeat_penalty = 1.1f;
    float presence_penalty = 0.0f;
    float frequency_penalty = 0.0f;
    int gen_seed = -1;
    std::vector<std::string> stop_sequences;
    int max_tokens = 2000;
    
    // GPU configuration
    int gpu_layers = -1;  // -1 = auto-detect
    size_t vram_budget = 0;  // 0 = auto-detect

    // Server mode options
    bool server_mode = false;
    bool daemon_mode = false;
    bool daemon_stop_mode = false;
    bool daemon_status_mode = false;
    bool daemon_child = false;
    std::string server_host = kDefaultHost;
    int server_port = kDefaultPort;
    bool cors_enabled = true;
    int timeout_seconds = 600;
    int max_concurrent_requests = 8;
    int max_active_inferences = 1;
    std::string default_models_path;
    int max_models = 10;
    int default_ram_budget_mb = 16384;
    std::string default_strategy = "balanced";
    bool enable_gpu = true;
    CachePrecision cache_precision = CachePrecision::FP8;
    int chat_context_size = 8192;
    int parallel_chats = 4;
    int batch_parallel = 2;
    int chat_memory = 1;
    bool context_compaction = true;
    bool guess_ahead = true;
    bool save_replies = false;
    int saved_replies_minutes = 60;
    int saved_replies_mb = 64;
    bool cloud_providers = false;
    int compaction_percent = 75;
    std::vector<std::string> launch_managed_fields;
    std::string ui_dir = "";
    std::string config_path = get_default_config_path();
    std::string server_api_key;
    std::vector<std::string> allowed_origins;
    std::vector<std::string> trusted_proxies;
    std::string tls_cert;
    std::string tls_key;
    // A mistake here must not lead to a server without encryption
    for (const auto& [name, file] : {std::pair<const char*, std::string*>{"SNAPLLM_TLS_CERT", &tls_cert}, {"SNAPLLM_TLS_KEY", &tls_key}}) {
        const char* value = std::getenv(name);
        if (value && !*value) {
            std::cerr << name << " is empty. Name a file, or remove the variable for a server without HTTPS\n";
            return 1;
        }
        if (value) *file = value;
    }
    std::string hub_model;             // On Hugging Face
    if (const char* model = std::getenv("SNAPLLM_HF_MODEL"); model && *model && argc > 1) {
        const auto is_server = [](const char* arg) { return std::string(arg).rfind("--server", 0) == 0 || std::string(arg) == "--daemon-child" || std::string(arg) == "--daemon"; };
        if (std::any_of(argv + 1, argv + argc, is_server)) hub_model = model;
    }
    std::string deployment_workspace_root;
    std::string deployment_models_path;
    if (const char* env_workspace = std::getenv("SNAPLLM_WORKSPACE_ROOT");
        env_workspace && *env_workspace) {
        deployment_workspace_root = env_workspace;
        workspace_root = deployment_workspace_root;
    }
    if (const char* env_models = std::getenv("SNAPLLM_MODELS_PATH");
        env_models && *env_models) {
        deployment_models_path = env_models;
        default_models_path = deployment_models_path;
    }
    if (const char* env_api_key = std::getenv("SNAPLLM_API_KEY")) {
        server_api_key = env_api_key;
    }
    if (const char* env_origins = std::getenv("SNAPLLM_CORS_ORIGINS")) {
        std::stringstream origins_stream(env_origins);
        std::string origin;
        while (std::getline(origins_stream, origin, ',')) {
            if (!origin.empty()) {
                allowed_origins.push_back(origin);
            }
        }
    }

    if (const char* env_proxies = std::getenv("SNAPLLM_TRUSTED_PROXIES")) {
        std::stringstream proxies_stream(env_proxies);
        std::string proxy;
        while (std::getline(proxies_stream, proxy, ',')) {
            if (!proxy.empty()) trusted_proxies.push_back(proxy);
        }
    }

    security::FileLock config_lock;    // Until the program ends
    // All of this must happen before the settings are read
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--backup" || arg == "--restore") {
            if (i + 1 >= argc) {
                std::cerr << arg << " needs a file name\n";
                return 1;
            }
            return run_backup_command(arg == "--restore", argv[i + 1], config_path);
        }
        if (arg == "--server" || arg == "--daemon-child") {
            // A server that is refused must not touch the settings of the one that runs
            std::string status;
            if (std::find(argv, argv + argc, std::string("--daemon-child")) != argv + argc && daemon_status(status)) {
                std::cerr << "[Server] SnapLLM daemon is already running\n";
                return 1;
            }
            if (const auto problem = port_problem_at_start(argc, argv, config_path); !problem.empty()) {
                std::cerr << "[Server] " << problem << "\n";
                return 1;
            }
            if (!lock_settings(config_lock, config_path)) return 1;
            copy_settings_before_new_version(config_path);
            finish_restore(config_path);
            break;
        }
    }

    // Load persisted configuration defaults (CLI args override these)
    json persisted_config;
    std::string config_error;
    if (load_config_file(config_path, persisted_config, config_error)) {
        std::string config_workspace;
        if (try_get_string(persisted_config, "workspace", "root", config_workspace) && !config_workspace.empty()) {
            workspace_root = config_workspace;
        }
        std::string config_models_path;
        if (try_get_string(persisted_config, "workspace", "default_models_path", config_models_path) && !config_models_path.empty()) {
            default_models_path = config_models_path;
        }
        std::string config_host;
        if (try_get_string(persisted_config, "server", "host", config_host) && !config_host.empty()) {
            server_host = config_host;
        }
        int config_port = 0;
        if (try_get_int(persisted_config, "server", "port", config_port) && config_port >= 1 && config_port <= 65535) {
            server_port = config_port;
        }
        bool config_cors = cors_enabled;
        if (try_get_bool(persisted_config, "server", "cors_enabled", config_cors)) {
            cors_enabled = config_cors;
        }
        int config_timeout = 0;
        if (try_get_int(persisted_config, "server", "timeout_seconds", config_timeout) && config_timeout >= 30 && config_timeout <= 86400) {
            timeout_seconds = config_timeout;
        }
        int config_max_concurrent = 0;
        if (try_get_int(persisted_config, "server", "max_concurrent_requests", config_max_concurrent) && config_max_concurrent >= 1 && config_max_concurrent <= 128) {
            max_concurrent_requests = config_max_concurrent;
        }
        int config_max_active = 0;
        if (try_get_int(persisted_config, "server", "max_active_inferences", config_max_active) && config_max_active >= 1 && config_max_active <= max_concurrent_requests) {
            max_active_inferences = config_max_active;
        }
        int config_max_models = 0;
        if (try_get_int(persisted_config, "runtime", "max_models", config_max_models) && config_max_models >= 1 && config_max_models <= 64) {
            max_models = config_max_models;
        }
        int config_ram_budget = 0;
        if (try_get_int(persisted_config, "runtime", "default_ram_budget_mb", config_ram_budget) && config_ram_budget >= 512 && config_ram_budget <= 1048576) {
            default_ram_budget_mb = config_ram_budget;
        }
        std::string config_strategy;
        if (try_get_string(persisted_config, "runtime", "default_strategy", config_strategy) && !config_strategy.empty()) {
            std::string normalized = config_strategy;
            std::transform(normalized.begin(), normalized.end(), normalized.begin(), ::tolower);
            const std::vector<std::string> allowed = {"balanced", "conservative", "aggressive", "performance"};
            if (std::find(allowed.begin(), allowed.end(), normalized) != allowed.end()) {
                default_strategy = normalized;
            }
        }
        bool config_gpu = enable_gpu;
        if (try_get_bool(persisted_config, "runtime", "enable_gpu", config_gpu)) {
            enable_gpu = config_gpu;
        }
        std::string config_precision;
        if (try_get_string(persisted_config, "runtime", "cache_precision", config_precision)) {
            cache_precision = parse_cache_precision(config_precision).value_or(cache_precision);
        }
        int config_context = chat_context_size;
        if (try_get_int(persisted_config, "runtime", "chat_context_size", config_context) &&
            config_context >= 2048 && config_context <= 32768) {
            chat_context_size = config_context;
        }
        int config_parallel = parallel_chats;
        if (try_get_int(persisted_config, "runtime", "parallel_chats", config_parallel) &&
            config_parallel >= 1 && config_parallel <= 16) {
            parallel_chats = config_parallel;
        }
        int config_batch = batch_parallel;
        if (try_get_int(persisted_config, "runtime", "batch_parallel", config_batch) && config_batch >= 1 && config_batch <= 32) {
            batch_parallel = config_batch;
        }
        // Before there was this setting, each inference slot had memory of its own
        int config_memory = max_active_inferences;
        try_get_int(persisted_config, "runtime", "chat_memory", config_memory);
        chat_memory = std::clamp(config_memory, 1, 16);
        try_get_bool(persisted_config, "runtime", "context_compaction", context_compaction);
        try_get_bool(persisted_config, "runtime", "guess_ahead", guess_ahead);
        try_get_bool(persisted_config, "runtime", "save_replies", save_replies);
        const auto read_number = [&](const char* name, int& target, int most) {
            int value = target;
            if (try_get_int(persisted_config, "runtime", name, value) && value >= 1 && value <= most) target = value;
        };
        read_number("saved_replies_minutes", saved_replies_minutes, 10080);
        read_number("saved_replies_mb", saved_replies_mb, 4096);
        try_get_bool(persisted_config, "runtime", "cloud_providers", cloud_providers);
        int config_percent = compaction_percent;
        if (try_get_int(persisted_config, "runtime", "compaction_percent", config_percent) &&
            config_percent >= 50 && config_percent <= 90) {
            compaction_percent = config_percent;
        }
    } else if (!config_error.empty()) {
        std::cerr << "[Config] Warning: " << config_error << std::endl;
    }

    // Deployment-provided mounts win over a config file that came from
    // somewhere else: a shared Docker config volume may contain a native
    // Windows path from an earlier run. A path the user saved while this same
    // deployment was running is a deliberate choice, so that one is kept.
    auto apply_deployment_path = [&](const std::string& deployed, const char* record_key,
                                     std::string& path) {
        if (deployed.empty()) return;
        std::string recorded;
        std::error_code path_error;
        const bool chosen_here =
            try_get_string(persisted_config, "workspace", record_key, recorded) &&
            recorded == deployed && std::filesystem::is_directory(path, path_error);
        if (!chosen_here) path = deployed;
    };
    apply_deployment_path(deployment_workspace_root, "deployment_root", workspace_root);
    apply_deployment_path(deployment_models_path, "deployment_models_path", default_models_path);

    // Resolve relative settings once at startup so the API, scanner, and
    // model loader all see the same absolute, normalized path. This also
    // makes a config written from a different working directory deterministic.
    auto normalize_config_path = [](const std::string& value) {
        if (value.empty()) return value;
        std::error_code path_error;
        const std::filesystem::path path(value);
        const auto absolute = path.is_absolute()
            ? path
            : std::filesystem::absolute(path, path_error);
        if (path_error) return path.lexically_normal().string();
        return absolute.lexically_normal().string();
    };
    workspace_root = normalize_config_path(workspace_root);
    default_models_path = normalize_config_path(default_models_path);

#ifdef SNAPLLM_HAS_DIFFUSION
    // Diffusion model support
    std::vector<std::pair<std::string, std::string>> diffusion_models_to_load;
    std::string image_prompt;
    std::string output_path = "output.png";
    std::string negative_prompt;
    int img_width = 512;
    int img_height = 512;
    int steps = 20;
    float cfg_scale = 7.0f;
    int64_t seed = -1;

    // Video generation support
    std::vector<std::pair<std::string, std::string>> video_models_to_load;
    std::string video_prompt;
    std::string video_output_path = "output_frames";
    int num_frames = 24;
    int fps = 8;
#endif

#ifdef SNAPLLM_HAS_MULTIMODAL
    // Multimodal (vision) support
    std::string multimodal_model_path;
    std::string multimodal_mmproj_path;
    std::vector<std::string> vision_image_paths;
    std::string vision_prompt;
    // max_tokens already defined above in sampling parameters
#endif

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];

        if (arg == "--help") {
            print_usage();
            return 0;
        }
        else if (arg == "--workspace-root" && i + 1 < argc) {
            workspace_root = argv[++i];
            launch_managed_fields.push_back("workspace_root");
        }
        else if (arg == "--load-model" && i + 2 < argc) {
            std::string name = argv[++i];
            std::string path = argv[++i];
            models_to_load.push_back({name, path});
        }
        else if (arg == "--switch-model" && i + 1 < argc) {
            switch_model_name = argv[++i];
        }
        else if (arg == "--generate" && i + 1 < argc) {
            generate_prompt = argv[++i];
        }
        else if (arg == "--prompt" && i + 1 < argc) {
            prompt_text = argv[++i];
        }
        else if (arg == "--stream") {
            stream_mode = true;
        }
        else if (arg == "--batch-prompts" && i + 1 < argc) {
            batch_prompts_file = argv[++i];
        }
        else if (arg == "--list-models") {
            list_mode = true;
        }
        else if (arg == "--stats") {
            stats_mode = true;
        }
        else if (arg == "--enable-validation") {
            enable_validation = true;
        }
        else if (arg == "--multi-model-test") {
            multi_model_test = true;
        }
        else if (arg == "--format" && i + 1 < argc) {
            output_format = ISONFormatter::parse_format(argv[++i]);
        }
        // Sampling parameter parsing
        else if (arg == "--temperature" && i + 1 < argc) {
            temperature = std::stof(argv[++i]);
        }
        else if (arg == "--top-p" && i + 1 < argc) {
            top_p = std::stof(argv[++i]);
        }
        else if (arg == "--top-k" && i + 1 < argc) {
            top_k = std::stoi(argv[++i]);
        }
        else if (arg == "--repeat-penalty" && i + 1 < argc) {
            repeat_penalty = std::stof(argv[++i]);
        }
        else if (arg == "--gpu-layers" && i + 1 < argc) {
            gpu_layers = std::clamp(std::stoi(argv[++i]), -1, 999);
        }
        else if (arg == "--vram-budget" && i + 1 < argc) {
            vram_budget = std::stoull(argv[++i]);
        }
        else if (arg == "--presence-penalty" && i + 1 < argc) {
            presence_penalty = std::stof(argv[++i]);
        }
        else if (arg == "--frequency-penalty" && i + 1 < argc) {
            frequency_penalty = std::stof(argv[++i]);
        }
        else if ((arg == "--seed" || arg == "--gen-seed") && i + 1 < argc) {
            gen_seed = std::stoi(argv[++i]);
#ifdef SNAPLLM_HAS_DIFFUSION
            seed = gen_seed;  // Image and video generation
#endif
        }
        else if (arg == "--stop" && i + 1 < argc) {
            stop_sequences.push_back(argv[++i]);
        }
        else if (arg == "--max-tokens" && i + 1 < argc) {
            max_tokens = std::stoi(argv[++i]);
        }
        // Server mode options
        else if (arg == "--server") {
            server_mode = true;
        }
        else if (arg == "-hf" || arg == "--hf-model") {
            if (i + 1 >= argc) {
                std::cerr << arg << " needs a model, such as Qwen/Qwen3-4B-GGUF:Q4_K_M\n";
                return 1;
            }
            hub_model = argv[++i];
        }
        else if (arg == "--daemon") {
            daemon_mode = true;
            server_mode = true;
        }
        else if (arg == "--daemon-stop") {
            daemon_stop_mode = true;
        }
        else if (arg == "--daemon-status") {
            daemon_status_mode = true;
        }
        else if (arg == "--daemon-child") {
            daemon_child = true;
            server_mode = true;
        }
        else if (arg == "--host" && i + 1 < argc) {
            server_host = argv[++i];
            launch_managed_fields.push_back("host");
        }
        else if (arg == "--port" && i + 1 < argc) {
            server_port = std::stoi(argv[++i]);
            launch_managed_fields.push_back("port");
        }
        else if (arg == "--ui-dir" && i + 1 < argc) {
            ui_dir = argv[++i];
        }
        else if (arg == "--cors-origin" && i + 1 < argc) {
            allowed_origins.push_back(argv[++i]);
        }
        else if (arg.rfind("--tls", 0) == 0) {
            if ((arg != "--tls-cert" && arg != "--tls-key") || i + 1 >= argc || !*argv[i + 1]) {
                std::cerr << "Write --tls-cert FILE and --tls-key FILE. This does not fit: " << arg << "\n";
                return 1;
            }
            (arg == "--tls-cert" ? tls_cert : tls_key) = argv[++i];
        }
        else if (arg == "--trusted-proxy" && i + 1 < argc) {
            trusted_proxies.push_back(argv[++i]);
        }
#ifdef SNAPLLM_HAS_DIFFUSION
        else if (arg == "--load-diffusion" && i + 2 < argc) {
            std::string name = argv[++i];
            std::string path = argv[++i];
            diffusion_models_to_load.push_back({name, path});
        }
        else if (arg == "--generate-image" && i + 1 < argc) {
            image_prompt = argv[++i];
        }
        else if (arg == "--output" && i + 1 < argc) {
            output_path = argv[++i];
        }
        else if (arg == "--width" && i + 1 < argc) {
            img_width = std::stoi(argv[++i]);
        }
        else if (arg == "--height" && i + 1 < argc) {
            img_height = std::stoi(argv[++i]);
        }
        else if (arg == "--steps" && i + 1 < argc) {
            steps = std::stoi(argv[++i]);
        }
        else if (arg == "--cfg-scale" && i + 1 < argc) {
            cfg_scale = std::stof(argv[++i]);
        }
        else if (arg == "--negative" && i + 1 < argc) {
            negative_prompt = argv[++i];
        }
        // Video generation options
        else if (arg == "--load-video" && i + 2 < argc) {
            std::string name = argv[++i];
            std::string path = argv[++i];
            video_models_to_load.push_back({name, path});
        }
        else if (arg == "--generate-video" && i + 1 < argc) {
            video_prompt = argv[++i];
        }
        else if (arg == "--frames" && i + 1 < argc) {
            num_frames = std::stoi(argv[++i]);
        }
        else if (arg == "--fps" && i + 1 < argc) {
            fps = std::stoi(argv[++i]);
        }
        else if (arg == "--video-output" && i + 1 < argc) {
            video_output_path = argv[++i];
        }
#endif
#ifdef SNAPLLM_HAS_MULTIMODAL
        // Multimodal options
        else if (arg == "--multimodal" && i + 2 < argc) {
            multimodal_model_path = argv[++i];
            multimodal_mmproj_path = argv[++i];
        }
        else if (arg == "--image" && i + 1 < argc) {
            vision_image_paths.push_back(argv[++i]);
        }
        else if (arg == "--vision-prompt" && i + 1 < argc) {
            vision_prompt = argv[++i];
        }
        else if (arg == "--max-tokens" && i + 1 < argc) {
            max_tokens = std::stoi(argv[++i]);
        }
#endif
    }

    if (!hub_model.empty() && !hub::read_wanted(hub_model)) {
        std::cerr << "'" << hub_model << "' is not a model on Hugging Face. Write it like Qwen/Qwen3-4B-GGUF:Q4_K_M\n";
        return 1;
    }
    if (!hub_model.empty() && !server_mode && !daemon_status_mode && !daemon_stop_mode) {
        std::cerr << "-hf starts a server with a model. Add --server or --daemon\n";
        return 1;
    }

    if (daemon_status_mode) {
        std::string status;
        daemon_status(status);
        std::cout << "SnapLLM daemon: " << status << "\n";
        return 0;
    }
    if (daemon_stop_mode) {
        std::string error;
        if (!daemon_stop(error)) { std::cerr << error << "\n"; return 1; }
        std::cout << "SnapLLM daemon stop requested\n";
        return 0;
    }
    if (daemon_mode && !daemon_child) {
        std::vector<std::string> child_args{"--server", "--daemon-child"};
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg != "--daemon") child_args.push_back(arg);
        }
        std::string error;
        try {  // Nobody sees what the daemon writes
            if (tls_cert.empty() != tls_key.empty()) throw std::invalid_argument("HTTPS needs both --tls-cert and --tls-key");
            if (!tls_cert.empty()) snapllm::ServerCertificate(tls_cert, tls_key);
        } catch (const std::exception& problem) {
            std::cerr << problem.what() << "\n";
            return 1;
        }
        std::string status;
        if (!daemon_status(status)) error = port_problem(server_host, server_port, kPortPatience);
        if (!error.empty()) { std::cerr << error << "\n"; return 1; }
        if (!daemon_start(program_path(), child_args, error)) { std::cerr << error << "\n"; return 1; }
        std::cout << "SnapLLM daemon started (pid file: " << daemon_pid_path() << ")\n";
        return 0;
    }

#ifdef SNAPLLM_HAS_DIFFUSION
    if (!video_models_to_load.empty() || !video_prompt.empty()) {
        std::cerr << "Video generation is not supported in this build. Use image diffusion instead." << std::endl;
        return 1;
    }
#endif

    std::cout << "\n=== SnapLLM with Per-Model Workspaces ===\n";
    std::cout << "Workspace root: " << workspace_root << "\n";
    std::cout << "Per-model workspaces will be created automatically at:\n";
    std::cout << "  <workspace_root>/<model_name>/<quant_type>/workspace.bin\n\n";

    // Server mode constructs its single owning manager inside SnapLLMServer.
    std::shared_ptr<ModelManager> manager;
    if (!server_mode) {
        manager = std::make_shared<ModelManager>(workspace_root);
        if (enable_validation) {
            std::cout << "\n=== Enabling Tensor Validation ===" << std::endl;
            manager->enable_validation(true);
        }
    }

    // Create GPU config from CLI args
    GPUConfig cli_gpu_config;
    if (gpu_layers == 0) {
        cli_gpu_config = GPUConfig::cpu_only();
    } else if (gpu_layers > 0) {
        cli_gpu_config = GPUConfig::with_layers(gpu_layers);
    } else {
        cli_gpu_config = GPUConfig::auto_detect();
    }
    if (vram_budget > 0) {
        cli_gpu_config.vram_budget_mb = vram_budget;
    }

    std::cout << "[GPU Config] Layers: " << (gpu_layers < 0 ? "auto" : std::to_string(gpu_layers))
              << ", VRAM budget: " << (vram_budget == 0 ? "auto" : std::to_string(vram_budget) + " MB") << "\n";

    // Server mode owns its own manager and loads models exactly once below.
    if (!server_mode) {
        for (const auto& [name, path] : models_to_load) {
            std::cout << "\n=== Loading Model: " << name << " ===\n";
            std::cout << "Path: " << path << "\n\n";

            if (manager->load_model(name, path, false, DomainType::General, cli_gpu_config)) {
                std::cout << "Model '" << name << "' loaded successfully!\n";
            } else {
                std::cerr << "Failed to load model: " << name << "\n";
                return 1;
            }
        }
    }

    // =========================================================================
    // Server Mode - Start HTTP server and block
    // =========================================================================
    if (server_mode) {
        std::unique_ptr<DaemonChildGuard> daemon_guard;
        try {
            if (daemon_child) daemon_guard = std::make_unique<DaemonChildGuard>();
        } catch (const std::exception& problem) {
            std::cerr << "[Server] " << problem.what() << "\n";
            return 1;
        }
        // Again, because a restore can bring another port
        if (const auto problem = port_problem(server_host, server_port); !problem.empty()) {
            std::cerr << "[Server] " << problem << "\n";
            return 1;
        }
        // Auto-detect Web UI directory if not explicitly set
        if (ui_dir.empty()) {
            // Next to the folder of the program, as in the downloads. Not in the current folder: whoever can
            // write there could show a page that gets the key of the user
            namespace fs = std::filesystem;
            std::error_code ec;
            const fs::path program = program_path();
            const auto candidate = program.parent_path().parent_path() / "ui";
            if (!program.empty() && fs::is_directory(candidate, ec)) ui_dir = candidate.string();
        }

        const bool api_key_from_environment = !server_api_key.empty();
        const auto api_key_path = get_api_key_path(config_path);
        if (!security::is_loopback_host(server_host) && server_api_key.empty()) {
            server_api_key = load_or_generate_api_key(api_key_path);
            // Not the key itself, because others may read what a server writes
            std::cout << "[Server] The admin API key is in " << api_key_path.string() << "\n";
        }

        ServerConfig config;
        config.host = server_host;
        config.port = server_port;
        config.workspace_root = workspace_root;
        config.gpu_layers = cli_gpu_config.n_gpu_layers;
        config.vram_budget_mb = cli_gpu_config.vram_budget_mb;
        config.cors_enabled = cors_enabled;
        config.timeout_seconds = timeout_seconds;
        config.max_concurrent_requests = max_concurrent_requests;
        config.max_active_inferences = max_active_inferences;
        config.default_models_path = default_models_path;
        config.max_models = max_models;
        config.default_ram_budget_mb = default_ram_budget_mb;
        config.default_strategy = default_strategy;
        config.enable_gpu = enable_gpu;
        config.config_path = config_path;
        config.ui_dir = ui_dir;
        config.api_key = server_api_key;
        config.allowed_origins = allowed_origins;
        config.trusted_proxies = trusted_proxies;
        config.tls_cert = tls_cert;
        config.tls_key = tls_key;
        config.cache_precision = cache_precision;
        config.chat_context_size = chat_context_size;
        config.parallel_chats = parallel_chats;
        config.batch_parallel = batch_parallel;
        config.chat_memory = chat_memory;
        config.context_compaction = context_compaction;
        config.guess_ahead = guess_ahead;
        config.save_replies = save_replies;
        config.saved_replies_minutes = saved_replies_minutes;
        config.saved_replies_mb = saved_replies_mb;
        config.cloud_providers = cloud_providers;
        config.compaction_percent = compaction_percent;
        config.api_key_path = api_key_path.string();
        config.api_key_from_environment = api_key_from_environment;
        config.deployment_workspace_root = deployment_workspace_root;
        config.deployment_models_path = deployment_models_path;
        config.launch_managed_fields = launch_managed_fields;
        config.hub_model = hub_model;
#ifndef _WIN32
        config.restart_supported = true;
#endif

        std::unique_ptr<SnapLLMServer> server;
        try {
            server = std::make_unique<SnapLLMServer>(config);
        } catch (const std::exception& e) {
            std::cerr << "[Server] Configuration rejected: " << e.what() << "\n";
            return 1;
        }

        std::signal(SIGINT, on_stop_signal);
        std::signal(SIGTERM, on_stop_signal);
        if (daemon_guard) daemon_guard->ready();
        auto stop_watch = std::make_unique<StopWatch>(*server);

        auto server_manager = server->get_model_manager();
        for (const auto& [name, path] : models_to_load) {
            if (!server_manager->load_model(name, path, false, DomainType::General, cli_gpu_config)) {
                std::cerr << "[Server] Warning: Could not load model '" << name << "'\n";
            }
        }

        // Start server (blocking call)
        if (!server->start()) {
            std::cerr << "[Server] Failed to start HTTP server\n";
            return 1;
        }

        stop_watch.reset();
        if (server->restart_requested() && stop_signal == 0) {
            // Release models and the PID file before the new image starts.
            server_manager.reset();
            server.reset();
            daemon_guard.reset();
            return restart_process(argv);
        }
        return 0;  // Server exited cleanly
    }

    // Multi-model test mode
    if (multi_model_test && models_to_load.size() >= 2) {
        // Define prompts for each model type
        std::vector<std::pair<std::string, std::string>> model_prompts;

        for (const auto& [name, path] : models_to_load) {
            std::string prompt;
            if (name.find("medicine") != std::string::npos || name.find("med") != std::string::npos) {
                prompt = "What is diabetes and how is it treated?";
            } else if (name.find("legal") != std::string::npos || name.find("law") != std::string::npos) {
                prompt = "What is a contract and what makes it valid?";
            } else if (name.find("code") != std::string::npos || name.find("coding") != std::string::npos) {
                prompt = "Write a Python function to check if a number is prime";
            } else {
                prompt = "Explain artificial intelligence in simple terms";
            }
            model_prompts.push_back({name, prompt});
        }

        // Run the test multiple times with switching
        std::cout << "\n=== Running Multi-Model Switch Test ===\n";

        // First pass
        run_multi_model_test(manager, model_prompts);

        // Switch back and forth to demonstrate speed
        std::cout << "\n=== Rapid Switching Test ===\n";
        for (int round = 1; round <= 3; round++) {
            std::cout << "Round " << round << ":\n";
            for (const auto& [name, _] : model_prompts) {
                auto start = std::chrono::high_resolution_clock::now();
                manager->switch_model(name);
                auto end = std::chrono::high_resolution_clock::now();
                auto us = std::chrono::duration_cast<std::chrono::microseconds>(end - start);
                std::cout << "  " << name << ": " << (us.count() / 1000.0) << " ms\n";
            }
        }
        std::cout << "\n";
    }

    // Single model prompt test
    if (!prompt_text.empty() && !models_to_load.empty()) {
        std::string model_name = models_to_load[0].first;

        std::cout << "\n=== Inference Test ===\n";
        if (!manager->switch_model(model_name)) {
            std::cerr << "Failed to set current model for inference\n";
            return 1;
        }

        std::cout << "Model: " << model_name << "\n";
        std::cout << "Prompt bytes: " << prompt_text.size() << "\n\n";

        size_t actual_tokens = 0;
        auto start = std::chrono::high_resolution_clock::now();
        std::string result;
        
        if (stream_mode) {
            // True token-by-token streaming
            std::cout << "[Streaming output]" << std::endl;
            actual_tokens = manager->generate_streaming(
                prompt_text,
                [&result](const std::string& token, int token_id, bool is_eos) {
                    if (!is_eos && token_id >= 0) {
                        std::cout << token << std::flush;
                        result += token;
                    }
                    return true;  // Continue generation
                },
                max_tokens, temperature, top_p, top_k, repeat_penalty
            );
            std::cout << std::endl;
        } else {
            // Standard batch generation
            result = manager->generate(prompt_text, max_tokens, &actual_tokens, temperature, top_p, top_k, repeat_penalty);
        }
        auto end = std::chrono::high_resolution_clock::now();

        double elapsed_ms = std::chrono::duration<double, std::milli>(end - start).count();
        double tokens_per_sec = (actual_tokens > 0) ? (actual_tokens / elapsed_ms) * 1000.0 : 0.0;

        // Output based on format
        if (output_format == OutputFormat::ISON || output_format == OutputFormat::JSON) {
            InferenceMetadata meta;
            meta.model_name = model_name;
            meta.prompt = prompt_text;
            meta.tokens_generated = actual_tokens;
            meta.generation_time_ms = elapsed_ms;
            meta.tokens_per_second = tokens_per_sec;

            std::string ison_output = ISONFormatter::format_response(result, meta);

            if (output_format == OutputFormat::JSON) {
                std::cout << ISONFormatter::to_json(ison_output) << std::endl;
            } else {
                std::cout << "\n" << ison_output << std::endl;
            }
        } else {
            std::cout << "\n=== Generation Complete ===\n";
            std::cout << result << "\n\n";
            std::cout << "=== Performance ===\n";
            std::cout << "  Tokens: " << actual_tokens << "\n";
            std::cout << "  Time: " << std::fixed << std::setprecision(2) << elapsed_ms << " ms\n";
            std::cout << "  Speed: " << std::fixed << std::setprecision(2) << tokens_per_sec << " tok/s\n";
        }
    }

    // Switch model mode
    if (!switch_model_name.empty()) {
        std::cout << "\n=== Switching Model ===\n";
        auto start = std::chrono::high_resolution_clock::now();
        if (manager->switch_model(switch_model_name)) {
            auto end = std::chrono::high_resolution_clock::now();
            auto us = std::chrono::duration_cast<std::chrono::microseconds>(end - start);
            std::cout << "Switched to '" << switch_model_name << "' in " << (us.count() / 1000.0) << " ms\n";
        } else {
            std::cerr << "Failed to switch model\n";
            return 1;
        }
    }

    // Generate mode
    if (!generate_prompt.empty()) {
        std::cout << "\n=== Generating ===\n";
        std::string result = manager->generate(generate_prompt, max_tokens, nullptr, temperature, top_p, top_k, repeat_penalty);
        std::cout << "Result: " << result << "\n";
    }

    // List models mode
    if (list_mode) {
        std::cout << "\n=== Loaded Models ===\n";
        auto models = manager->get_loaded_models();
        if (models.empty()) {
            std::cout << "No models loaded.\n";
        } else {
            std::cout << "Current: " << manager->get_current_model() << "\n\n";
            for (const auto& name : models) {
                std::cout << "  - " << name;
                if (name == manager->get_current_model()) std::cout << " (active)";
                std::cout << "\n";
            }
        }
    }

    // Stats mode
    if (stats_mode) {
        manager->print_cache_stats();
    }

#ifdef SNAPLLM_HAS_DIFFUSION
    // =============================================
    // DIFFUSION MODEL SUPPORT
    // =============================================

    // Create diffusion bridge if needed
    std::unique_ptr<DiffusionBridge> diffusion_bridge;

    if (!diffusion_models_to_load.empty() || !image_prompt.empty() ||
        !video_models_to_load.empty() || !video_prompt.empty()) {
        std::cout << "\n=== SnapLLM Diffusion Support ===\n";
        diffusion_bridge = std::make_unique<DiffusionBridge>(
            (std::filesystem::path(workspace_root) / "diffusion").string());

        // Set progress callback
        diffusion_bridge->set_progress_callback([](int step, int total, double time_ms) {
            std::cout << "\r  Step " << step << "/" << total
                      << " (" << std::fixed << std::setprecision(1) << time_ms << " ms)"
                      << std::flush;
        });
    }

    // Load diffusion models
    for (const auto& [name, path] : diffusion_models_to_load) {
        std::cout << "\n=== Loading Diffusion Model: " << name << " ===\n";
        std::cout << "Path: " << path << "\n";

        if (diffusion_bridge->load_model(name, path)) {
            std::cout << "Diffusion model '" << name << "' loaded successfully!\n";
        } else {
            std::cerr << "Failed to load diffusion model: " << name << "\n";
            return 1;
        }
    }

    // Generate image if requested
    if (!image_prompt.empty() && !diffusion_models_to_load.empty()) {
        std::string model_name = diffusion_models_to_load[0].first;

        std::cout << "\n=== Image Generation ===\n";
        std::cout << "Model: " << model_name << "\n";
        std::cout << "Prompt bytes: " << image_prompt.size() << "\n";
        std::cout << "Size: " << img_width << "x" << img_height << "\n";
        std::cout << "Steps: " << steps << "\n";
        std::cout << "CFG Scale: " << cfg_scale << "\n";
        if (!negative_prompt.empty()) {
            std::cout << "Negative prompt bytes: " << negative_prompt.size() << "\n";
        }
        std::cout << "\nGenerating...\n";

        // Create params
        ImageGenerationParams params;
        params.prompt = image_prompt;
        params.negative_prompt = negative_prompt;
        params.size.width = img_width;
        params.size.height = img_height;
        params.steps = steps;
        params.cfg_scale = cfg_scale;
        params.seed = seed;

        auto start = std::chrono::high_resolution_clock::now();
        GenerationResult result = diffusion_bridge->generate_image(model_name, params);
        auto end = std::chrono::high_resolution_clock::now();

        double elapsed_ms = std::chrono::duration<double, std::milli>(end - start).count();

        std::cout << "\n";  // Newline after progress

        if (result.success && !result.images.empty()) {
            // Save first image
            if (DiffusionBridge::save_image(result.images[0], result.image_size, output_path)) {
                std::cout << "=== Image Generated Successfully ===\n";
                std::cout << "  Output: " << output_path << "\n";
                std::cout << "  Size: " << result.image_size.width << "x" << result.image_size.height << "\n";
                std::cout << "  Time: " << std::fixed << std::setprecision(2) << elapsed_ms / 1000.0 << " s\n";
                std::cout << "  Speed: " << std::fixed << std::setprecision(2) << (steps / (elapsed_ms / 1000.0)) << " it/s\n";
            } else {
                std::cerr << "Failed to save image to: " << output_path << "\n";
                return 1;
            }
        } else {
            std::cerr << "Image generation failed: " << result.error_message << "\n";
            return 1;
        }
    }

    // Load video models
    for (const auto& [name, path] : video_models_to_load) {
        std::cout << "\n=== Loading Video Model: " << name << " ===\n";
        std::cout << "Path: " << path << "\n";

        if (diffusion_bridge->load_model(name, path)) {
            std::cout << "Video model '" << name << "' loaded successfully!\n";
        } else {
            std::cerr << "Failed to load video model: " << name << "\n";
            return 1;
        }
    }

    // Generate video if requested
    if (!video_prompt.empty() && !video_models_to_load.empty()) {
        std::string model_name = video_models_to_load[0].first;

        std::cout << "\n=== Video Generation ===\n";
        std::cout << "Model: " << model_name << "\n";
        std::cout << "Prompt bytes: " << video_prompt.size() << "\n";
        std::cout << "Frames: " << num_frames << "\n";
        std::cout << "FPS: " << fps << "\n";
        std::cout << "Size: " << img_width << "x" << img_height << "\n";
        std::cout << "Steps: " << steps << "\n";
        if (!negative_prompt.empty()) {
            std::cout << "Negative prompt bytes: " << negative_prompt.size() << "\n";
        }
        std::cout << "\nGenerating video...\n";

        // Create video params
        VideoGenerationParams params;
        params.prompt = video_prompt;
        params.negative_prompt = negative_prompt;
        params.frame_size.width = img_width;
        params.frame_size.height = img_height;
        params.num_frames = num_frames;
        params.fps = fps;
        params.steps = steps;
        params.cfg_scale = cfg_scale;
        params.seed = seed;

        auto start = std::chrono::high_resolution_clock::now();
        GenerationResult result = diffusion_bridge->generate_video(model_name, params);
        auto end = std::chrono::high_resolution_clock::now();

        double elapsed_ms = std::chrono::duration<double, std::milli>(end - start).count();

        std::cout << "\n";  // Newline after progress

        if (result.success && !result.frames.empty()) {
            // Save frames as PNG sequence
            std::cout << "=== Video Generated Successfully ===\n";
            std::cout << "  Frames: " << result.frames.size() << "\n";
            std::cout << "  Size: " << result.image_size.width << "x" << result.image_size.height << "\n";
            std::cout << "  Time: " << std::fixed << std::setprecision(2) << elapsed_ms / 1000.0 << " s\n";

            // Save each frame
            for (size_t i = 0; i < result.frames.size(); i++) {
                std::string frame_path = video_output_path + "_" + std::to_string(i) + ".png";
                if (DiffusionBridge::save_image(result.frames[i], result.image_size, frame_path)) {
                    std::cout << "  Saved: " << frame_path << "\n";
                }
            }
            std::cout << "\nVideo frames saved to: " << video_output_path << "_*.png\n";
        } else {
            std::cerr << "Video generation failed: " << result.error_message << "\n";
            return 1;
        }
    }
#endif

#ifdef SNAPLLM_HAS_MULTIMODAL
    // =============================================
    // MULTIMODAL (VISION) SUPPORT
    // =============================================

    if (!multimodal_model_path.empty() && !multimodal_mmproj_path.empty()) {
        std::cout << "\n=== SnapLLM Multimodal Support ===\n";

        auto multimodal_bridge = std::make_unique<MultimodalBridge>();

        // Configure and load model
        MultimodalConfig mm_config;
        mm_config.model_path = multimodal_model_path;
        mm_config.mmproj_path = multimodal_mmproj_path;
        mm_config.use_gpu = true;
        mm_config.n_gpu_layers = gpu_layers;  // Use CLI-specified GPU layers (-1=auto, 0=CPU, N=specific)
        mm_config.ctx_size = 4096;

        std::cout << "Loading model: " << multimodal_model_path << "\n";
        std::cout << "MMProj: " << multimodal_mmproj_path << "\n";

        if (!multimodal_bridge->load_model(mm_config)) {
            std::cerr << "Failed to load multimodal model\n";
            return 1;
        }

        std::cout << "Model info: " << multimodal_bridge->get_model_info() << "\n";
        std::cout << "Vision support: " << (multimodal_bridge->supports_vision() ? "yes" : "no") << "\n";
        std::cout << "Audio support: " << (multimodal_bridge->supports_audio() ? "yes" : "no") << "\n";

        // Generate if we have a prompt
        if (!vision_prompt.empty()) {
            std::cout << "\n=== Multimodal Generation ===\n";
            std::cout << "Prompt bytes: " << vision_prompt.size() << "\n";

            // Load images
            ChatMessageData message{"user", without_marks(vision_prompt), {}};
            const std::string place = "<__media__>";
            for (const auto& path : vision_image_paths) {
                std::ifstream file(path, std::ios::binary);
                auto picture = std::make_shared<ChatPicture>();
                picture->bytes.assign(std::istreambuf_iterator<char>(file), {});
                picture->type = picture_type(picture->bytes);
                if (picture->type.empty()) {
                    std::cerr << "Warning: Failed to load image: " << path << "\n";
                    continue;
                }
                const size_t at = message.content.find(place);
                if (at == std::string::npos) message.content += kPictureMark;
                else message.content.replace(at, place.size(), kPictureMark);
                message.pictures.push_back(std::move(picture));
            }

            std::cout << "Images: " << message.pictures.size() << "\n";
            std::cout << "Max tokens: " << max_tokens << "\n";
            std::cout << "\nGenerating...\n\n";

            // Stream callback
            const auto callback = [](const std::string& token, int, bool) {
                std::cout << token << std::flush;
                return true;
            };
            ChatOptions options;
            options.max_tokens = max_tokens;
            ChatStats stats;
            multimodal_bridge->chat(multimodal_bridge->get_model_name(), {message}, callback, options, stats);
            std::cout << "\n\n";
            if (!stats.error.empty()) {
                std::cerr << "Generation failed: " << stats.error << "\n";
                return 1;
            }
            std::cout << "=== Generation Complete ===\n" << std::fixed << std::setprecision(2)
                      << "  Tokens: " << stats.generated_tokens << "\n"
                      << "  Encode time: " << stats.prefill_ms << " ms\n"
                      << "  Generate time: " << stats.generation_ms << " ms\n";
        }
    }
#endif

    std::cout << "\n";
    return 0;
}
