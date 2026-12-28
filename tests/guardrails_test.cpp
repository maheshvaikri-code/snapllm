#include "snapllm/guardrails.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace snapllm::guardrails;

namespace {

Settings all(Action action, std::vector<std::string> words = {}) {
    Settings settings;
    settings.applies_to = Reach::All;
    settings.actions.fill(action);
    settings.words = std::move(words);
    assert(check(settings).empty());
    return settings;
}

std::string masked(const std::string& text, const Settings& settings = all(Action::Mask)) {
    Counts counts;
    RequestCheck check(std::make_shared<const Checker>(settings), counts, {text});
    const auto answer = check.look(Place::Cloud);
    assert(answer.refusal.empty());
    return answer.texts ? answer.texts->front() : text;
}

void same(const std::string& text) {
    const std::string result = masked(text);
    if (result != text) std::cerr << "Changed: " << text << "\n     to: " << result << std::endl;
    assert(result == text);
}

void becomes(const std::string& text, const std::string& expected) {
    const std::string result = masked(text);
    if (result != expected) std::cerr << "Got: " << result << "\n for: " << text << std::endl;
    assert(result == expected);
}

/// In two parts, so that this file does not look as if it had secrets.
std::string join(const std::string& a, const std::string& b) { return a + b; }

void check_secrets() {
    const std::string body = "a1B2c3D4e5F6g7H8i9J0k1L2m3N4o5P6q7R8s9T0";
    for (const char* prefix : {"sk-", "sk-ant-api03-", "sk-proj-", "snapllm_", "ghp_", "github_pat_", "glpat-", "xoxb-",
                               "sk_live_", "whsec_", "hf_", "npm_", "gsk_", "xai-", "AIza"}) {
        becomes("My key is " + join(prefix, body) + ", thanks", "My key is [secret 1 removed], thanks");
    }
    becomes(join("AKIA", "IOSFODNN7EXAMPLE"), "[secret 1 removed]");
    becomes("aws_secret_access_key = " + join("wJalrXUtnFEMI/K7MDENG", "/bPxRfiCYEXAMPLEKEY"), "aws_secret_access_key = [secret 1 removed]");
    becomes("\"SecretAccessKey\": \"" + join("wJalrXUtnFEMI/K7MDENG", "/bPxRfiCYEXAMPLEKEY") + "\"", "\"SecretAccessKey\": \"[secret 1 removed]\"");
    becomes("postgres://admin:hunter2@db:5432/x", "postgres://admin:[secret 1 removed]@db:5432/x");
    becomes("https://u:p@ss@db/", "https://u:[secret 1 removed]@db/");
    const std::string web_token = join("eyJhbGciOiJIUzI1NiJ9", ".eyJzdWIiOiIxMjM0In0") + ".dozjgNryP4J3jVmNHl0w5N_XgL0n3I9PlFUP0THsR8U";
    becomes("Bearer " + web_token + ".", "Bearer [secret 1 removed].");
    // As a text inside JSON
    becomes(R"({"env":"A=1\n)" + join("sk-", body) + R"("})", R"({"env":"A=1\n[secret 1 removed]"})");

    const std::string key = join("-----BEGIN RSA PRIVATE", " KEY-----\n") + body + body + "\n" + body + "\n-----END RSA PRIVATE KEY-----";
    becomes("a " + key + " b " + key, "a [secret 1 removed] b [secret 1 removed]");
    std::string escaped;
    for (const char c : key) escaped += c == '\n' ? "\\n" : std::string(1, c);
    becomes("{\"k\":\"" + escaped + "\"}", "{\"k\":\"[secret 1 removed]\"}");
    becomes(key.substr(0, key.size() - 40), "[secret 1 removed]");          // Cut off

    for (const char* text : {"sk-learn-is-a-package-for-machine-learning", "task-12345678901234567890123", "ghp_short",
                             "Files start with -----BEGIN PRIVATE KEY----- and end with -----END PRIVATE KEY-----",
                             "http://localhost:8080/a@b", "redis://user:${PASSWORD}@host", "https://<user>:<password>@host",
                             "eyJ is how they start", "AKIA is a prefix", "secret_access_key: see the wiki", "-----BEGIN CERTIFICATE-----"}) same(text);
    for (const char* text : {"snapllm_guardrail_findings_total", "sk-cube-grid-item-container-1", "hf_hub_download_with_retries_v2_helper",
                             "npm_config_registry_url_for_project_v2_x", "snapllm_model_ttft_seconds_p95_total"}) same(text);
    // Inside other formats
    becomes(R"("\u003c)" + join("sk-", body) + R"(\u003e")", R"("\u003c[secret 1 removed]\u003e")");
    becomes(R"(postgres:\/\/u:hunter2@db\/x)", R"(postgres:\/\/u:[secret 1 removed]@db\/x)");
    becomes("a?key%3D" + join("sk-", body), "a?key%3D[secret 1 removed]");
    becomes("\x1b[1;31m" + join("sk-", body), "\x1b[1;31m[secret 1 removed]");
    becomes(R"(C:\new\)" + join("sk-", body), R"(C:\new\[secret 1 removed])");
}

void check_numbers() {
    for (const char* card : {"4111111111111111", "4111 1111 1111 1111", "4111-1111-1111-1111", "5555555555554444", "2223003122003222",
                             "378282246310005", "3782 822463 10005", "6011111111111117", "3530111333300000", "30569309025904",
                             "4111\xC2\xA0" "1111\xC2\xA0" "1111\xC2\xA0" "1111", "4111\xE2\x80\x93" "1111\xE2\x80\x93" "1111\xE2\x80\x93" "1111"}) {
        becomes(std::string("Card: ") + card + ".", "Card: [card number 1 removed].");
        becomes(std::string("\xE5\x8D\xA1") + card + "\xE5\x8D\xA1", "\xE5\x8D\xA1[card number 1 removed]\xE5\x8D\xA1");
    }
    becomes("5104 4111 1111 1111 1111", "[card number 1 removed]");
    becomes(R"("\u00a04111\u00a01111\u00a01111\u00a01111")", R"("\u00a0[card number 1 removed]")");
    becomes(R"(\u0022DE89370400440532013000\u0022)", R"(\u0022[bank account 1 removed]\u0022)");
    becomes("1 4111 1111 1111 1111 12/28 123", "1 [card number 1 removed] 12/28 123");
    for (const char* text : {"4111111111111112", "1700000000000", "0.4111111111111111", "4111111111111111.5", "a4111111111111111f",
                             "4 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1", "41111111111111111111111111", "0000000000000000", "+1 415 555 2671"}) same(text);

    for (const char* iban : {"DE89370400440532013000", "DE89 3704 0044 0532 0130 00", "gb29nwbk60161331926819", "NO93 8601 1117 947",
                             "FR14 2004 1010 0505 0001 3M02 606", "MT84MALT011000012345MTLCAST001S"}) {
        becomes(std::string("IBAN ") + iban + " is mine", "IBAN [bank account 1 removed] is mine");
    }
    for (const char* text : {"DE89370400440532013001", "DE8937040044053201300", "XX89370400440532013000", "DE12 is a code"}) same(text);

    becomes("SSN 536-90-4399", "SSN [social security number 1 removed]");
    for (const char* text : {"000-12-3456", "666-12-3456", "900-12-3456", "123-00-4567", "123-45-0000", "1-536-90-4399", "536-90-4399-1", "2026-12-28"}) same(text);
}

void check_emails() {
    for (const char* email : {"ann@example.com", "ann.lee+tag@mail.example.co.uk", "j\xC3\xBCrgen@m\xC3\xBCller.de", "a_b%c@example.museum"}) {
        becomes(std::string("Write to <") + email + ">.", "Write to <[email address 1 removed]>.");
        becomes(std::string("mailto:") + email, "mailto:[email address 1 removed]");
        becomes(std::string("'") + email + "'", "'[email address 1 removed]'");
        becomes(std::string("line\\n") + email, "line\\n[email address 1 removed]");
        becomes(std::string("user=") + email + "&x=1", "user=[email address 1 removed]&x=1");
    }
    becomes("\xE9\x82\xAE\xE7\xAE\xB1" "ann@example.com", "\xE9\x82\xAE\xE7\xAE\xB1[email address 1 removed]");
    becomes("ann@example.com, bob@example.com, ann@example.com",
            "[email address 1 removed], [email address 2 removed], [email address 1 removed]");
    for (const char* after : {".\xE2\x80\x9D", ".\xE2\x80\x94" "Ann", ".\xE8\xAF\xB7", ".I will", ".2nd", "...", ".", "-", "-Ann", "!"}) {
        becomes(std::string("Ask bob@example.com") + after, std::string("Ask [email address 1 removed]") + after);
    }
    becomes("?to=bob%40example.com", "?to=[email address 1 removed]");
    becomes("postgres://user:hunter2@db.example.com/x", "postgres://user:[secret 1 removed]@db.example.com/x");
    becomes("https://a.com/x:y@bob@example.com", "https://a.com/x:y@[email address 1 removed]");
    for (const char* text : {"react@18.3.0-canary.abcdef", "git@github.com:a/b.git", "@app.route('/')", "icon@2x.png", "npm i foo@1.2.3", "a@b", "@", "x @ y.com", "ann@", "ann@.com"}) same(text);
}

void check_words() {
    const Settings settings = all(Action::Mask, {"Project Falcon", " M\xC3\x9CLLER  AG ", "\xE7\xA7\x98", "C++", "project falcon"});
    assert(settings.words.size() == 4 && settings.words[1] == "M\xC3\x9CLLER AG");
    assert(masked("the PROJECT\n  falcon is", settings) == "the [private term 1 removed] is");
    assert(masked("PROJECT FALCON_KEY", settings) == "[private term 1 removed]_KEY");
    assert(masked("Project Falcons", settings) == "Project Falcons" && masked("subproject falcon", settings) == "subproject falcon");
    assert(masked("m\xC3\xBCller ag", settings) == "[private term 1 removed]");
    assert(masked("\xE4\xBF\x9D\xE7\xA7\x98\xE5\x90\x97", settings) == "\xE4\xBF\x9D[private term 1 removed]\xE5\x90\x97");
    // Not inside assert, where the compiler of Microsoft cannot read them
    std::string text = R"({"n":"m\u00fcller ag","p":"Project\nFalcon"})";
    std::string expected = R"({"n":"[private term 1 removed]","p":"[private term 2 removed]"})";
    assert(masked(text, settings) == expected);
    const Settings others = all(Action::Mask, {R"(C:\secret)", "fran", "Pr", "\xC5\xA0koda", "\xD0\x81\xD0\xBB\xD0\xBA\xD0\xB8\xD0\xBD", "\xCE\x86\xCE\x9B\xCE\xA6\xCE\x91", "\xC3\x9C" "ber"});
    text = R"({"path":"C:\\secret"})";
    expected = R"({"path":"[private term 1 removed]"})";
    assert(masked(text, others) == expected);
    for (const char* same_text : {"fran\xC3\xA7" "ais", "Pr\xC3\xBC" "fung", "\xC3\xBC\xC3\xBC" "ber"}) assert(masked(same_text, others) == same_text);
    for (const char* word : {"\xC5\xA1koda", "\xD1\x91\xD0\xBB\xD0\xBA\xD0\xB8\xD0\xBD", "\xCE\xAC\xCE\xBB\xCF\x86\xCE\xB1", "\xC3\xBC" "ber", "FRAN"}) {
        assert(masked(word, others) == "[private term 1 removed]");
    }
    assert(masked("in C++.", settings) == "in [private term 1 removed].");
    Settings cyrillic = all(Action::Mask, {"\xD0\xA0\xD0\x90\xD0\xA8"});
    assert(masked("\xD1\x80\xD0\xB0\xD1\x88", cyrillic) == "[private term 1 removed]");
    for (const auto& words : {std::vector<std::string>{"a"}, {std::string(201, 'a')}, {std::string("a\x01", 2)}, std::vector<std::string>(201, "")}) {
        Settings bad;
        bad.words = words;
        for (size_t i = 0; words.size() > 200 && i < words.size(); ++i) bad.words[i] = "word" + std::to_string(i);
        assert(!check(bad).empty());
    }
}

void check_places() {
    Counts counts;
    Settings settings;
    settings.action(Rule::Emails) = Action::Mask;
    settings.action(Rule::Cards) = Action::Block;
    settings.action(Rule::Secrets) = Action::Block;
    const std::string email = "ann@example.com";
    const std::string both = "ann@example.com 4111111111111111";
    const std::string harmless = "Hello";
    const auto look = [&](Reach reach, Place place, const std::vector<std::string>& texts, const std::string& fixed = "") {
        settings.applies_to = reach;
        RequestCheck check(std::make_shared<const Checker>(settings), counts, {texts.begin(), texts.end()}, fixed);
        const auto answer = check.look(place);
        const auto again = check.look(place);
        assert(answer.refusal == again.refusal && answer.texts == again.texts);
        return !answer.refusal.empty() ? "refused" : answer.stay_in_network ? "stays" : answer.texts ? "masked" : "same";
    };
    using Result = std::string;
    assert(look(Reach::Cloud, Place::Cloud, {harmless}) == Result("same"));
    assert(look(Reach::Cloud, Place::Here, {both}) == Result("same") && look(Reach::Servers, Place::Here, {both}) == Result("same"));
    // Another SnapLLM could pass it on to a provider
    assert(look(Reach::Cloud, Place::Server, {email}) == Result("stays") && look(Reach::Cloud, Place::Server, {harmless}) == Result("same"));
    assert(counts.rules[4].masked == 0 && counts.rules[1].blocked == 0);
    assert(look(Reach::Cloud, Place::Cloud, {email}) == Result("masked") && counts.rules[4].masked == 1);
    assert(look(Reach::Cloud, Place::Cloud, {email, both}) == Result("refused"));
    assert(counts.rules[1].blocked == 1 && counts.rules[4].masked == 1);
    assert(look(Reach::Servers, Place::Server, {email}) == Result("masked") && look(Reach::All, Place::Here, {email}) == Result("masked"));
    const std::string schema = "{\"schema\":\"" + email + "\"}";
    assert(look(Reach::All, Place::Here, {harmless}, schema) == Result("refused"));  // Cannot be masked

    RequestCheck check(std::make_shared<const Checker>(settings), counts, {both});
    assert(check.look(Place::Cloud).refusal ==
           "The request contains a payment card number. The guardrails of this server do not let a model in the cloud get that");
    RequestCheck off(std::make_shared<const Checker>(Settings{}), counts, {both});
    assert(!off.look(Place::Cloud).texts && off.look(Place::Cloud).refusal.empty());
    RequestCheck unreadable(nullptr, counts, {harmless});
    assert(unreadable.look(Place::Here).refusal.empty() && unreadable.look(Place::Server).status == 502 &&
           !unreadable.look(Place::Cloud).refusal.empty());

    // The same value has the same number in all texts, and overlapping matches become one
    const std::string first = "ann@example.com and bob@example.com";
    settings.action(Rule::Words) = Action::Mask;
    settings.words = {"example"};
    RequestCheck texts(std::make_shared<const Checker>(settings), counts, {first, harmless, "bob@example.com"});
    const auto answer = texts.look(Place::Cloud);
    assert((*answer.texts == std::vector<std::string>{"[email address 1 removed] and [email address 2 removed]", harmless, "[email address 2 removed]"}));
}

/// Parts of a text do not have pieces of what was found in all of it.
void check_parts() {
    const Checker checker(all(Action::Mask));
    const std::string text = "Pay 4111 1111 1111 1111 to ann@example.com now";
    const auto matches = checker.find(text);
    assert(matches.size() == 2);
    assert(mask_part(text, 0, text.size(), matches) == "Pay [card number removed] to [email address removed] now");
    assert(mask_part(text, 0, 13, matches) == "Pay [card number removed]" && mask_part(text, 13, 26, matches) == "[card number removed] to");
    assert(mask_part(text, 0, 4, matches) == "Pay " && mask_part(text, 43, 46, matches) == "now" && mask_part(text, 0, 5, {}) == "Pay 4");
}

/// No text may take much longer than others of its size.
void check_speed() {
    std::vector<std::string> words;
    for (int i = 0; i < 200; ++i) words.push_back("- a- a- a- a- a- a- a- a- a " + std::to_string(i));
    const Checker checker(all(Action::Mask, words));
    for (const std::string part : {"a", "a ", "- a", "1", "1 ", "4111 ", "-", "sk-a", "-eyJaaaa", "eyJaaaaaaaaaaaa.", "://", "://a:", "@", "a@a.", "a.@", "-----BEGIN PRIVATE KEY-----",
                                   "-----BEGIN PRIVATE KEY-----\n-----END ", "secret_access_key", "DE89", "DE8 ", "\\n", "%41", "\\u0041", "\x1b[1m", "a:", "a.a", "\xC3\x9C", "\xE7", "xoxe.a", "SG.", "ghp_"}) {
        std::string text;
        while (text.size() < 500'000) text += part;
        const auto start = std::chrono::steady_clock::now();
        checker.find(text);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (seconds > 1.0) std::cerr << "Slow: " << part << " " << seconds << " s" << std::endl;
        assert(seconds < 10.0);
    }
}

void check_file() {
    const auto folder = std::filesystem::temp_directory_path() / ("snapllm-guardrails-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto file = folder / "guardrails.json";
    std::string error;
    {
        Guardrails guardrails(file);
        assert(guardrails.problem().empty() && !guardrails.settings().on() && guardrails.settings().applies_to == Reach::Cloud);
        assert(guardrails.save(all(Action::Block, {"Falcon"}), error));
        Settings bad;
        bad.words = {"x"};
        assert(!guardrails.save(bad, error) && !error.empty() && guardrails.settings().words.size() == 1);
    }
    {
        const Guardrails guardrails(file);
        const auto settings = guardrails.settings();
        assert(settings.applies_to == Reach::All && settings.words == std::vector<std::string>{"Falcon"} && settings.on());
        assert(std::all_of(settings.actions.begin(), settings.actions.end(), [](Action action) { return action == Action::Block; }));
    }
    for (const char* text : {"{", "[]", R"({"version": 2})", R"({"version":1,"applies_to":"cloud","rules":{},"words":[]})"}) {
        std::ofstream(file, std::ios::trunc) << text;
        Guardrails guardrails(file);
        assert(!guardrails.problem().empty() && !guardrails.save(Settings{}, error));
        const std::string harmless = "Hello";
        assert(!guardrails.check({harmless}).look(Place::Cloud).refusal.empty());
    }
    std::filesystem::remove_all(folder);
}

}  // namespace

int main() {
    check_secrets();
    check_numbers();
    check_emails();
    check_words();
    check_places();
    check_parts();
    check_speed();
    check_file();
    std::cout << "Guardrails passed" << std::endl;
    return 0;
}
