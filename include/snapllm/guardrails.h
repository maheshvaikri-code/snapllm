/**
 * @file guardrails.h
 * @brief Finds secrets and personal data in requests before a model gets them
 *
 * The rules help against mistakes, not against somebody who hides data on purpose. Nothing
 * that they find is logged or stored.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace snapllm::guardrails {

enum class Rule { Secrets, Cards, Ibans, SocialSecurity, Emails, Words };
constexpr size_t kRuleCount = 6;
inline constexpr std::string_view kRuleNames[kRuleCount] = {"secrets", "cards", "ibans", "us_ssn", "emails", "words"};

enum class Action { Off, Mask, Block };
inline constexpr std::string_view kActionNames[] = {"off", "mask", "block"};

/// Which models the rules are for.
enum class Reach { Cloud, Servers, All };       ///< Servers: every model that is not on this computer
inline constexpr std::string_view kReachNames[] = {"cloud", "servers", "all"};

/// Where a model runs.
enum class Place { Here, Server, Cloud };

constexpr size_t kMaxWords = 200;
constexpr size_t kMaxWordBytes = 200;
constexpr int kVersion = 1;                     ///< Of the file, see saved_file.h

struct Settings {
    Reach applies_to = Reach::Cloud;
    std::array<Action, kRuleCount> actions{};   ///< All off
    std::vector<std::string> words;

    Action& action(Rule rule) { return actions[static_cast<size_t>(rule)]; }
    bool on() const;
};

std::optional<Action> parse_action(std::string_view name);
std::optional<Reach> parse_reach(std::string_view name);
/// Tidies up the words. Explains what is wrong with the settings, or returns an empty text.
std::string check(Settings& settings);
/// Throws if the text is not valid.
Settings read(const std::string& text);
std::string write(const Settings& settings);

// ----------------------------------------------------------------------------
// Finding
// ----------------------------------------------------------------------------

struct Match {
    size_t begin = 0;
    size_t end = 0;
    Rule rule = Rule::Secrets;
};

/// Settings that are ready to be used. Does not change, so all threads can share it.
class Checker {
public:
    explicit Checker(Settings settings);
    const Settings& settings() const { return settings_; }
    Action action(Rule rule) const { return settings_.actions[static_cast<size_t>(rule)]; }
    /// In the order of the text. Those of different rules can overlap.
    std::vector<Match> find(std::string_view text) const;

    /// Words that begin the same share their first nodes, so many words take no longer than one.
    struct Node {
        std::map<char, size_t> next;
        bool word = false;                      ///< One ends here
    };

private:
    Settings settings_;
    std::vector<Node> words_;                   ///< In small letters. The first node is the start
};

/// A part of a text without what was found in the whole text, also if only a piece of it is in this part.
std::string mask_part(std::string_view text, size_t begin, size_t end, const std::vector<Match>& matches);

/// How often each rule masked or blocked something.
struct Counts {
    struct Count {
        std::atomic<uint64_t> masked{0};
        std::atomic<uint64_t> blocked{0};
    };
    std::array<Count, kRuleCount> rules;
};

/// Checks the texts of one request, when a model needs them for the first time. The same value
/// gets the same number everywhere in the request, so that a model can still tell them apart.
class RequestCheck {
public:
    /// `fixed` cannot be masked, so a match there blocks. The texts must outlive this object.
    /// Without a checker the rules could not be read, and nothing may leave this computer.
    RequestCheck(std::shared_ptr<const Checker> checker, Counts& counts, std::vector<std::string_view> texts,
                 std::string_view fixed = {});

    struct Answer {
        std::string refusal;                            ///< Why the model gets nothing, or empty
        int status = 400;
        const std::vector<std::string>* texts = nullptr;  ///< Use these instead, if not null
        bool stay_in_network = false;                   ///< The server must not pass it on to a provider
    };
    /// Without `count`, only to find out: the model may not be used in the end.
    Answer look(Place place, bool count = true);

    /// The masked texts, or null if nothing has to be masked. Not counted.
    const std::vector<std::string>* masked();
    /// What was found, per rule.
    const std::array<uint64_t, kRuleCount>& found();

private:
    void run();

    std::shared_ptr<const Checker> checker_;
    Counts& counts_;
    std::vector<std::string_view> texts_;
    std::string_view fixed_;
    bool done_ = false;
    bool blocked_ = false;
    bool counted_masked_ = false;
    bool counted_blocked_ = false;
    std::array<uint64_t, kRuleCount> found_{};
    std::array<bool, kRuleCount> blocking_{};
    std::vector<std::string> masked_;                   ///< Empty if nothing was found
};

// ----------------------------------------------------------------------------
// Settings
// ----------------------------------------------------------------------------

/// Keeps the settings in a private file.
class Guardrails {
public:
    explicit Guardrails(std::filesystem::path path);
    /// Why the file could not be read, or empty. It is then not overwritten.
    const std::string& problem() const { return problem_; }
    Settings settings() const;
    bool save(Settings settings, std::string& error);
    RequestCheck check(std::vector<std::string_view> texts, std::string_view fixed = {}) const;
    /// For checks that are not counted.
    std::shared_ptr<const Checker> checker() const;
    const Counts& counts() const { return counts_; }

private:
    std::filesystem::path path_;
    std::string problem_;
    mutable std::mutex mutex_;
    std::shared_ptr<const Checker> checker_;            ///< Null if there is a problem
    mutable Counts counts_;
};

}  // namespace snapllm::guardrails
