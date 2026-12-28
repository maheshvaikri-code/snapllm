#include "snapllm/guardrails.h"

#include "snapllm/saved_file.h"
#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <tuple>

// Every search here takes time in proportion to the text, however the text looks. That is
// why there are no regular expressions, not even for the words of an administrator.

namespace snapllm::guardrails {
namespace {

using json = nlohmann::json;

bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool is_alnum(char c) { return is_digit(c) || is_letter(c); }
bool is_token(char c) { return is_alnum(c) || c == '-' || c == '_'; }
bool is_space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
unsigned char byte(char c) { return static_cast<unsigned char>(c); }

bool starts_with(std::string_view text, size_t at, std::string_view what) {
    return text.size() - at >= what.size() && text.compare(at, what.size(), what) == 0;
}

/// Whether something can begin here. Also after a line break in JSON inside a text, as in "\nsk-...",
/// and after a colour in the output of a terminal
bool begins(std::string_view text, size_t at) {
    if (at == 0 || !is_alnum(text[at - 1])) return true;
    if (at >= 2 && text[at - 2] == '\\' && std::string_view("nrtbf").find(text[at - 1]) != std::string_view::npos) return true;
    if (text[at - 1] != 'm') return false;
    size_t start = at - 1;
    while (start > 0 && at - start < 16 && (is_digit(text[start - 1]) || text[start - 1] == ';')) --start;
    return start >= 2 && text[start - 1] == '[' && text[start - 2] == '\x1b';
}

bool ends(std::string_view text, size_t at) { return at >= text.size() || !is_alnum(text[at]); }

/// Whether a Latin, Greek or Cyrillic letter of two bytes, or one of a similar script, starts or ends here
bool two_bytes_at(std::string_view text, size_t at) {
    return at + 1 < text.size() && byte(text[at]) >= 0xC3 && byte(text[at]) <= 0xDF && (byte(text[at + 1]) & 0xC0) == 0x80;
}
bool two_bytes_before(std::string_view text, size_t at) { return at >= 2 && two_bytes_at(text, at - 2); }

/// Small letters for Latin, Greek and Cyrillic, where both have two bytes, so that the length stays the same.
std::string small_letters(std::string_view text) {
    std::string result(text);
    for (size_t i = 0; i < result.size(); ++i) {
        if (result[i] >= 'A' && result[i] <= 'Z') result[i] = static_cast<char>(result[i] + 0x20);
        if (!two_bytes_at(result, i)) continue;
        unsigned int c = (byte(result[i]) & 0x1Fu) << 6 | (byte(result[i + 1]) & 0x3Fu);
        const bool even = c % 2 == 0;
        if (c >= 0xC0 && c <= 0xDE && c != 0xD7) c += 0x20;
        else if (c == 0x178) c = 0xFF;
        else if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) c += even ? 0 : 1;
        else if (c >= 0x100 && c <= 0x177 && c != 0x130 && c != 0x131 && c != 0x138) c += even ? 1 : 0;
        else if (c == 0x386) c = 0x3AC;
        else if (c >= 0x388 && c <= 0x38A) c += 0x25;
        else if (c == 0x38C) c = 0x3CC;
        else if (c == 0x38E || c == 0x38F) c += 0x3F;
        else if (c >= 0x391 && c <= 0x3AB) c += 0x20;
        else if (c == 0x3C2) c = 0x3C3;         // Sigma at the end of a word
        else if (c >= 0x400 && c <= 0x40F) c += 0x50;
        else if (c >= 0x410 && c <= 0x42F) c += 0x20;
        result[i] = static_cast<char>(0xC0 | c >> 6);
        result[++i] = static_cast<char>(0x80 | (c & 0x3F));
    }
    return result;
}

/// A text without the escapes of JSON and web addresses, and where each byte was before.
struct Plain {
    std::string text;
    std::vector<uint32_t> from;                 ///< One more than the text has bytes
};

int hex_value(char c) {
    if (is_digit(c)) return c - '0';
    const char small = static_cast<char>(c | 0x20);
    return small >= 'a' && small <= 'f' ? small - 'a' + 10 : -1;
}

/// The number at this place, or -1.
int hex_number(std::string_view text, size_t at, size_t digits) {
    if (text.size() < at + digits) return -1;
    int number = 0;
    for (size_t i = at; i < at + digits; ++i) {
        const int digit = hex_value(text[i]);
        if (digit < 0) return -1;
        number = number * 16 + digit;
    }
    return number;
}

/// Nothing if there are no escapes.
std::optional<Plain> without_escapes(std::string_view text) {
    if (text.find_first_of("\\%") == std::string_view::npos) return std::nullopt;
    Plain plain;
    plain.text.reserve(text.size());
    plain.from.reserve(text.size() + 1);
    bool changed = false;
    for (size_t i = 0; i < text.size();) {
        size_t length = 1;
        std::string value(1, text[i]);
        if (text[i] == '%') {
            if (const int number = hex_number(text, i + 1, 2); number >= 0) {
                value[0] = static_cast<char>(number);
                length = 3;
            }
        } else if (text[i] == '\\' && i + 1 < text.size()) {
            constexpr std::string_view kEscapes = "\"\\/nrtbf";
            constexpr std::string_view kMeanings = "\"\\/\n\r\t\b\f";
            const size_t known = kEscapes.find(text[i + 1]);
            const int number = text[i + 1] == 'u' ? hex_number(text, i + 2, 4) : -1;
            if (known != std::string_view::npos) {
                value[0] = kMeanings[known];
                length = 2;
            } else if (number >= 0) {           // Halves of a pair stay separate. No rule needs them
                const unsigned int c = static_cast<unsigned int>(number);
                value = c < 0x80 ? std::string(1, static_cast<char>(c))
                      : c < 0x800 ? std::string{static_cast<char>(0xC0 | c >> 6), static_cast<char>(0x80 | (c & 0x3F))}
                                  : std::string{static_cast<char>(0xE0 | c >> 12), static_cast<char>(0x80 | (c >> 6 & 0x3F)),
                                                static_cast<char>(0x80 | (c & 0x3F))};
                length = 6;
            }
        }
        changed = changed || length > 1;
        plain.text += value;
        plain.from.insert(plain.from.end(), value.size(), static_cast<uint32_t>(i));
        i += length;
    }
    plain.from.push_back(static_cast<uint32_t>(text.size()));
    if (!changed) return std::nullopt;
    return plain;
}

/// The length of what people and programs put between groups of digits, or 0.
size_t separator(std::string_view text, size_t at) {
    if (at >= text.size()) return 0;
    if (text[at] == ' ' || text[at] == '-') return 1;
    if (starts_with(text, at, "\xC2\xA0")) return 2;                                     // No-break space
    for (const char* other : {"\xE2\x80\xAF", "\xE2\x80\x87", "\xE2\x80\x89", "\xE2\x80\x91", "\xE2\x80\x93"}) {
        if (starts_with(text, at, other)) return 3;                                      // Narrow spaces, dashes
    }
    return 0;
}

// ----------------------------------------------------------------------------
// Secrets
// ----------------------------------------------------------------------------

struct Prefix {
    std::string_view text;
    size_t least;                               ///< Characters that follow
    bool strict = false;                        ///< Names of other things begin like this too
};
constexpr Prefix kPrefixes[] = {
    {"sk-", 20, true},                          // OpenAI, Anthropic, OpenRouter, DeepSeek, ...
    {"snapllm_", 20, true},
    {"ghp_", 30}, {"gho_", 30}, {"ghu_", 30}, {"ghs_", 30}, {"ghr_", 30}, {"github_pat_", 22},
    {"glpat-", 20}, {"gldt-", 20}, {"glrt-", 20},
    {"xoxb-", 10}, {"xoxa-", 10}, {"xoxp-", 10}, {"xoxr-", 10}, {"xoxs-", 10},
    {"xoxe-", 10}, {"xoxe.", 10}, {"xapp-", 10},
    {"sk_live_", 16}, {"sk_test_", 16}, {"rk_live_", 16}, {"rk_test_", 16}, {"whsec_", 24},
    {"AIza", 35}, {"ya29.", 20}, {"GOCSPX-", 20},
    {"hf_", 30, true}, {"npm_", 36, true}, {"pypi-", 50}, {"dop_v1_", 40}, {"SG.", 40}, {"glsa_", 30},
    {"shpat_", 32}, {"shpss_", 32}, {"xai-", 40}, {"gsk_", 40}, {"r8_", 37}, {"pplx-", 40}, {"nvapi-", 40},
    {"AGE-SECRET-KEY-1", 40}, {"dckr_pat_", 20}, {"lin_api_", 30}, {"tskey-", 16}, {"sbp_", 40},
};
constexpr std::string_view kAwsPrefixes[] = {"AKIA", "ASIA", "ABIA", "ACCA"};

class SecretFinder {
public:
    SecretFinder(std::string_view text, std::vector<Match>& found) : text_(text), found_(found) {}

    void find() {
        for (size_t i = 0; i < text_.size();) {
            size_t begin = i;
            size_t end = 0;
            const char c = text_[i];
            if (c == ':') end = password(i, begin);
            else if (c == '-') end = private_key(i);
            else if (is_letter(c) && begins(text_, i)) end = token(i);
            if (end == 0) {
                ++i;
                continue;
            }
            found_.push_back({begin, end, Rule::Secrets});
            i = end;
        }
        aws_secrets();
    }

private:
    size_t run(size_t at) const {
        while (at < text_.size() && is_token(text_[at])) ++at;
        return at;
    }

    size_t token(size_t at) {
        for (const auto& prefix : kPrefixes) {
            if (prefix.text[0] != text_[at] || !starts_with(text_, at, prefix.text)) continue;
            constexpr size_t kLooksAt = 200;
            const size_t body = at + prefix.text.size();
            const size_t limit = std::min(text_.size(), body + kLooksAt);
            size_t end = body;
            bool digit = false;                 // Names of variables usually have neither
            bool capital = false;
            bool small = false;
            size_t unbroken = 0;                // Letters and digits in a row
            bool digit_in_row = false;
            bool long_row = false;
            // Some have parts with dots in between
            while (end < limit && (is_token(text_[end]) || (text_[end] == '.' && end + 1 < text_.size() && is_token(text_[end + 1])))) {
                const char c = text_[end];
                digit = digit || is_digit(c);
                capital = capital || (c >= 'A' && c <= 'Z');
                small = small || (c >= 'a' && c <= 'z');
                unbroken = is_alnum(c) ? unbroken + 1 : 0;
                digit_in_row = unbroken > 0 && (digit_in_row || is_digit(c));
                long_row = long_row || (unbroken >= 16 && digit_in_row);
                const bool random = prefix.strict ? long_row : digit || (capital && small);
                if (++end - body >= prefix.least && random) return run(end);
            }
        }
        for (const auto prefix : kAwsPrefixes) {
            if (!starts_with(text_, at, prefix)) continue;
            size_t end = at + prefix.size();
            while (end < text_.size() && (is_digit(text_[end]) || (text_[end] >= 'A' && text_[end] <= 'Z'))) {
                if (++end - at > 20) break;
            }
            if (end - at == 20 && ends(text_, end)) return end;
        }
        return web_token(at);
    }

    /// JSON Web Tokens: three parts, of which two are JSON
    size_t web_token(size_t at) {
        if (at < next_web_token_ || !starts_with(text_, at, "eyJ")) return 0;
        const size_t first = run(at);
        next_web_token_ = first;                // Another start in the same part would end there too
        if (first - at < 12 || !starts_with(text_, first, ".eyJ")) return 0;
        const size_t second = run(first + 1);
        if (second >= text_.size() || text_[second] != '.') return 0;
        const size_t third = run(second + 1);
        return third - second > 10 ? third : 0;
    }

    /// "scheme://user:password@host"
    size_t password(size_t at, size_t& begin) const {
        if (!starts_with(text_, at, "://")) return 0;
        constexpr size_t kLongest = 300;
        const size_t limit = std::min(text_.size(), at + 3 + kLongest);
        size_t colon = 0;
        size_t sign = 0;
        for (size_t i = at + 3; i < limit; ++i) {
            const char c = text_[i];
            if (is_space(c) || std::string_view("/?#\"'`<>\\").find(c) != std::string_view::npos) break;
            if (c == ':' && colon == 0) colon = i;
            if (c == '@') sign = i;
        }
        if (colon == 0 || sign <= colon + 1) return 0;
        begin = colon + 1;
        return std::string_view("${[*%").find(text_[begin]) != std::string_view::npos &&
               std::string_view("$}]*%").find(text_[sign - 1]) != std::string_view::npos ? 0 : sign;  // A placeholder
    }

    /// From "-----BEGIN ... PRIVATE KEY" to the end of the key
    size_t private_key(size_t at) {
        constexpr std::string_view kBegin = "-----BEGIN ";
        constexpr size_t kLongestTitle = 60;
        constexpr size_t kLooksForKey = 2000;
        if (!starts_with(text_, at, kBegin)) return 0;
        const size_t title = at + kBegin.size();
        const size_t dashes = text_.substr(title, kLongestTitle).find("-----");
        if (dashes == std::string_view::npos ||
            text_.substr(title, dashes).find("PRIVATE KEY") == std::string_view::npos) return 0;
        const size_t body = title + dashes + 5;
        size_t length = 0;                      // Text about keys has no long run of Base64
        for (size_t i = body; i < text_.size() && i < body + kLooksForKey && length < 40; ++i) {
            length = is_alnum(text_[i]) || text_[i] == '+' || text_[i] == '/' ? length + 1 : 0;
        }
        if (length < 40) return 0;
        if (next_end_ < body) next_end_ = std::min(text_.find("-----END ", body), text_.size());
        if (next_end_ >= text_.size()) return text_.size();
        const size_t last = text_.substr(next_end_ + 9, kLongestTitle).find("-----");
        return last == std::string_view::npos ? next_end_ + 9 : next_end_ + 9 + last + 5;
    }

    /// These have no prefix, but they are often next to their name
    void aws_secrets() {
        const std::string small = small_letters(text_);
        for (const std::string_view name : {"secret_access_key", "secretaccesskey"}) {
            for (size_t at = small.find(name); at != std::string::npos; at = small.find(name, at + 1)) {
                size_t begin = at + name.size();
                const size_t limit = std::min(small.size(), begin + 12);
                while (begin < limit && (is_space(small[begin]) || std::string_view("\"'=:\\>").find(small[begin]) != std::string_view::npos)) ++begin;
                size_t end = begin;
                while (end < small.size() && end - begin <= 40 && (is_alnum(small[end]) || small[end] == '/' || small[end] == '+')) ++end;
                if (end - begin == 40) found_.push_back({begin, end, Rule::Secrets});
            }
        }
    }

    std::string_view text_;
    std::vector<Match>& found_;
    size_t next_web_token_ = 0;
    size_t next_end_ = 0;
};

// ----------------------------------------------------------------------------
// Numbers
// ----------------------------------------------------------------------------

bool passes_luhn(std::string_view digits) {
    int sum = 0;
    for (size_t i = 0; i < digits.size(); ++i) {
        int digit = digits[digits.size() - 1 - i] - '0';
        if (i % 2 == 1) digit = digit * 2 > 9 ? digit * 2 - 9 : digit * 2;
        sum += digit;
    }
    return sum % 10 == 0;
}

bool is_card(std::string_view digits) {
    const auto start = [&](size_t count) { return std::stoi(std::string(digits.substr(0, count))); };
    const size_t size = digits.size();
    if (size < 14 || size > 19) return false;
    const int two = start(2);
    const int three = start(3);
    const int four = start(4);
    const bool known =
        (digits[0] == '4' && (size == 16 || size == 19)) ||                                          // Visa
        (size == 16 && ((two >= 51 && two <= 55) || (four >= 2221 && four <= 2720))) ||              // Mastercard
        (size == 15 && (two == 34 || two == 37)) ||                                                  // American Express
        (size == 14 && (two == 36 || two == 38 || two == 39 || (three >= 300 && three <= 305))) ||   // Diners Club
        (size >= 16 && (four == 6011 || two == 65 || (three >= 644 && three <= 649) ||               // Discover
                        (four >= 3528 && four <= 3589) || two == 62 || two == 81 ||                  // JCB, UnionPay
                        (two == 60 && three != 601) || four == 2200 || four == 2201 || four == 2202 ||  // RuPay, Mir
                        four == 2203 || four == 2204 || two == 50 || (two >= 56 && two <= 58)));     // Maestro
    return known && passes_luhn(digits);
}

/// Only as they are printed, so that tables of numbers are left alone
bool is_card_format(const std::vector<size_t>& groups) {
    using Groups = std::vector<size_t>;
    return groups.size() == 1 || groups == Groups{4, 4, 4, 4} || groups == Groups{4, 6, 5} || groups == Groups{4, 6, 4} ||
           groups == Groups{4, 4, 4, 4, 3} || groups == Groups{6, 13} || groups == Groups{8, 8} || groups == Groups{4, 4, 4, 3} ||
           groups == Groups{4, 4, 4, 2};
}

void find_cards(std::string_view text, std::vector<Match>& found) {
    size_t i = 0;
    while (i < text.size()) {
        const bool decimal = i >= 2 && text[i - 1] == '.' && is_digit(text[i - 2]);
        if (!is_digit(text[i]) || !begins(text, i) || decimal) {
            ++i;
            continue;
        }
        // From this group of digits on
        std::string digits;
        std::vector<size_t> groups;
        size_t end = 0;
        size_t first_group_end = 0;
        for (size_t at = i; groups.size() < 5;) {
            const size_t begin = at;
            while (at < text.size() && is_digit(text[at])) ++at;
            if (first_group_end == 0) first_group_end = at;
            if (at == begin || digits.size() + (at - begin) > 19) break;
            digits.append(text.substr(begin, at - begin));
            groups.push_back(at - begin);
            const bool fraction = at + 1 < text.size() && text[at] == '.' && is_digit(text[at + 1]);
            if (ends(text, at) && !fraction && is_card_format(groups) && is_card(digits)) end = at;
            const size_t gap = separator(text, at);
            if (gap == 0) break;
            at += gap;
        }
        if (end > 0) found.push_back({i, end, Rule::Cards});
        i = first_group_end;                    // The next group can begin a card as well
    }
}

/// How long an IBAN of this country is, or 0.
size_t iban_length(char first, char second) {
    constexpr std::string_view kLengths =
        "AD24AE23AL28AT20AZ28BA20BE16BG22BH22BI27BR29BY28CH21CR22CY28CZ24DE22DJ27DK18DO28EE20EG29ES24FI18FK18"
        "FO18FR27GB22GE22GI23GL18GR27GT28HN28HR21HU28IE22IL23IQ23IS26IT27JO30KW30KZ20LB28LC32LI21LT20LU20LV21"
        "LY25MC27MD24ME22MK19MN20MR27MT31MU30NI28NL18NO15OM23PK24PL28PS29PT25QA29RO24RS22RU33SA24SC31SD18SE24"
        "SI19SK24SM27SO23ST25SV28TL23TN24TR26UA29VA22VG24XK20YE30";
    for (size_t i = 0; i < kLengths.size(); i += 4) {
        if (kLengths[i] == first && kLengths[i + 1] == second) {
            return static_cast<size_t>((kLengths[i + 2] - '0') * 10 + (kLengths[i + 3] - '0'));
        }
    }
    return 0;
}

void find_ibans(std::string_view text, std::vector<Match>& found) {
    const auto capital = [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 0x20) : c; };
    for (size_t i = 0; i + 15 <= text.size(); ++i) {
        if (!is_letter(text[i]) || !is_letter(text[i + 1]) || !is_digit(text[i + 2]) || !begins(text, i)) continue;
        const size_t length = iban_length(capital(text[i]), capital(text[i + 1]));
        std::string characters;
        size_t at = i;
        while (characters.size() < length && at < text.size()) {
            if (!is_alnum(text[at])) {
                at += separator(text, at);
                if (at >= text.size() || !is_alnum(text[at])) break;
            }
            characters.push_back(capital(text[at++]));
        }
        if (length == 0 || characters.size() < length || !ends(text, at)) continue;
        std::rotate(characters.begin(), characters.begin() + 4, characters.end());
        int rest = 0;
        for (const char c : characters) rest = is_digit(c) ? (rest * 10 + (c - '0')) % 97 : (rest * 100 + (c - 'A' + 10)) % 97;
        if (rest != 1) continue;
        found.push_back({i, at, Rule::Ibans});
        i = at - 1;
    }
}

void find_social_security(std::string_view text, std::vector<Match>& found) {
    constexpr std::string_view kShape = "000-00-0000";
    for (size_t i = 0; i + kShape.size() <= text.size(); ++i) {
        if (!is_digit(text[i]) || !begins(text, i) || (i > 0 && text[i - 1] == '-')) continue;
        size_t at = 0;
        while (at < kShape.size() && (kShape[at] == '-' ? text[i + at] == '-' : is_digit(text[i + at]))) ++at;
        const size_t end = i + kShape.size();
        if (at < kShape.size() || !ends(text, end) || (end < text.size() && text[end] == '-')) continue;
        const std::string_view number = text.substr(i, kShape.size());
        const std::string_view area = number.substr(0, 3);
        if (area == "000" || area == "666" || area[0] == '9' || number.substr(4, 2) == "00" || number.substr(7) == "0000") continue;
        found.push_back({i, end, Rule::SocialSecurity});
        i = end - 1;
    }
}

// ----------------------------------------------------------------------------
// Email addresses and own words
// ----------------------------------------------------------------------------

/// Whether this @ ends the name and password in "scheme://name:password@host"
bool is_login(std::string_view text, size_t sign) {
    constexpr size_t kLongest = 300;
    bool colon = false;
    for (size_t i = sign; i > 0 && sign - i < kLongest; --i) {
        const char c = text[i - 1];
        if (c == '/') return colon && i >= 3 && text[i - 2] == '/' && text[i - 3] == ':';
        if (is_space(c) || std::string_view("?#\"'`<>\\").find(c) != std::string_view::npos) return false;
        colon = colon || c == ':';
    }
    return false;
}

/// How much of this can be the last part of a host name, or 0. "com-Ann" begins with one.
size_t top_level(std::string_view label) {
    if (label.substr(0, 4) == "xn--") return label.size();
    const size_t letters = std::min(label.find_first_of("0123456789-"), label.size());
    return letters < 2 ? 0 : letters;
}

void find_emails(std::string_view text, std::vector<Match>& found) {
    constexpr size_t kLongestName = 64;
    constexpr size_t kLongestHost = 255;
    for (size_t sign = text.find('@'); sign != std::string_view::npos; sign = text.find('@', sign + 1)) {
        size_t begin = sign;
        while (begin > 0 && sign - begin < kLongestName) {
            if (is_alnum(text[begin - 1]) || std::string_view("._%+-'&=!#$*/^{|}~").find(text[begin - 1]) != std::string_view::npos) --begin;
            else if (two_bytes_before(text, begin)) begin -= 2;
            else break;
        }
        if (begin > 0 && text[begin - 1] == '\\' && begin < sign && std::string_view("nrt").find(text[begin]) != std::string_view::npos) ++begin;
        // What belongs to the text around it: 'name@example.com', key=name@example.com, /name@...
        for (size_t i = begin; i < sign; ++i) {
            if (std::string_view("'=/{|}*$#!&").find(text[i]) != std::string_view::npos) begin = i + 1;
        }
        while (begin < sign && text[begin] == '.') ++begin;

        size_t end = sign + 1;
        while (end < text.size() && end - sign <= kLongestHost) {
            if (is_alnum(text[end]) || text[end] == '-') ++end;
            else if (two_bytes_at(text, end)) end += 2;
            else if (text[end] == '.' && end > sign + 1 && end + 1 < text.size() && (is_alnum(text[end + 1]) || two_bytes_at(text, end + 1))) ++end;
            else break;
        }
        // Without the beginning of the next sentence: "name@example.com.Then"
        const auto last_dot = [&] {
            const size_t found_at = text.substr(sign, end - sign).rfind('.');
            return found_at == std::string_view::npos ? 0 : sign + found_at;
        };
        size_t dot = last_dot();
        for (; dot > 0; dot = last_dot()) {
            const size_t length = top_level(text.substr(dot + 1, end - dot - 1));
            end = dot + (length > 0 ? 1 + length : 0);
            if (length > 0) break;
        }
        if (begin == sign || dot == 0) continue;
        const std::string_view name = text.substr(begin, sign - begin);
        const std::string_view host = text.substr(sign + 1, end - sign - 1);
        const bool image = host.size() > 2 && is_digit(host[0]) && host[1] == 'x' && host[2] == '.';  // "icon@2x.png"
        const size_t major = host.find_first_not_of("0123456789");
        const bool version = major > 0 && major != std::string_view::npos && host[major] == '.' && is_digit(host[major + 1]);  // "react@18.3.0-beta.x"
        if (name == "git" || image || version || is_login(text, sign)) continue;  // git@github.com is an address of a repository
        found.push_back({begin, end, Rule::Emails});
    }
}

void find_words(const std::string& text, const std::vector<Checker::Node>& words, std::vector<Match>& found) {
    for (size_t i = 0; i < text.size(); ++i) {
        // Not in the middle of a longer word. Chinese and Japanese have no spaces between words
        const bool letter = is_alnum(text[i]) || two_bytes_at(text, i);
        if (letter && (!begins(text, i) || two_bytes_before(text, i))) continue;
        size_t end = i;
        size_t node = 0;
        for (size_t at = i; at < text.size();) {
            const bool space = is_space(text[at]);                       // Also a line break
            const auto next = words[node].next.find(space ? ' ' : text[at]);
            if (next == words[node].next.end()) break;
            node = next->second;
            ++at;
            while (space && at < text.size() && is_space(text[at])) ++at;
            const bool inside = (is_alnum(text[at - 1]) || two_bytes_before(text, at)) && (!ends(text, at) || two_bytes_at(text, at));
            if (words[node].word && !inside) end = at;
        }
        if (end == i) continue;
        found.push_back({i, end, Rule::Words});
        i = end - 1;
    }
}

template <typename Value, size_t Count>
std::optional<Value> parse(const std::string_view (&names)[Count], std::string_view name) {
    const auto found = std::find(std::begin(names), std::end(names), name);
    if (found == std::end(names)) return std::nullopt;
    return static_cast<Value>(found - std::begin(names));
}

/// What stands in place of a value, and what the user is told
constexpr std::string_view kLabels[kRuleCount] = {"secret", "card number", "bank account", "social security number", "email address", "private term"};
constexpr std::string_view kDescriptions[kRuleCount] = {
    "an API key or another secret", "a payment card number", "a bank account number (IBAN)",
    "a US social security number", "an email address", "a word that is kept private"};
constexpr std::string_view kPlaces[] = {"a model on this server", "a model on another server", "a model in the cloud"};

}  // namespace

// ============================================================================
// Settings
// ============================================================================

bool Settings::on() const {
    return std::any_of(actions.begin(), actions.end(), [](Action action) { return action != Action::Off; });
}

std::optional<Action> parse_action(std::string_view name) { return parse<Action>(kActionNames, name); }
std::optional<Reach> parse_reach(std::string_view name) { return parse<Reach>(kReachNames, name); }

std::string check(Settings& settings) {
    std::vector<std::string> words;
    std::vector<std::string> known;
    for (const auto& given : settings.words) {
        std::string word;
        for (const char c : given) {
            if (is_space(c)) {
                if (!word.empty() && word.back() != ' ') word += ' ';
            } else if (byte(c) < 0x20 || c == 0x7f) {
                return "Words must not contain control characters";
            } else {
                word += c;
            }
        }
        if (!word.empty() && word.back() == ' ') word.pop_back();
        if (word.empty()) continue;
        if (word.size() < 2 || word.size() > kMaxWordBytes) {
            return "Each word or phrase must have 2 to " + std::to_string(kMaxWordBytes) + " characters";
        }
        const std::string small = small_letters(word);
        if (std::find(known.begin(), known.end(), small) != known.end()) continue;
        known.push_back(small);
        words.push_back(word);
    }
    if (words.size() > kMaxWords) return "There can be at most " + std::to_string(kMaxWords) + " words";
    settings.words = std::move(words);
    return {};
}

Settings read(const std::string& text) {
    if (saved_file::is_newer(text, kVersion)) throw std::runtime_error("The guardrails are from a newer version");
    const json content = json::parse(text);
    Settings settings;
    const auto reach = parse_reach(content.at("applies_to").get<std::string>());
    if (!reach) throw std::runtime_error("Unknown models");
    settings.applies_to = *reach;
    const json& rules = content.at("rules");
    for (size_t i = 0; i < kRuleCount; ++i) {
        const auto action = parse_action(rules.at(std::string(kRuleNames[i])).get<std::string>());
        if (!action) throw std::runtime_error("Unknown action");
        settings.actions[i] = *action;
    }
    settings.words = content.at("words").get<std::vector<std::string>>();
    if (!check(settings).empty()) throw std::runtime_error("Invalid words");
    return settings;
}

std::string write(const Settings& settings) {
    json rules = json::object();
    for (size_t i = 0; i < kRuleCount; ++i) {
        rules[std::string(kRuleNames[i])] = kActionNames[static_cast<size_t>(settings.actions[i])];
    }
    return json{{"version", kVersion}, {"applies_to", kReachNames[static_cast<size_t>(settings.applies_to)]},
                {"rules", std::move(rules)}, {"words", settings.words}}
               .dump(2, ' ', false, json::error_handler_t::replace) + "\n";
}

// ============================================================================
// Finding
// ============================================================================

Checker::Checker(Settings settings) : settings_(std::move(settings)), words_(1) {
    for (const auto& word : settings_.words) {
        size_t node = 0;
        for (const char c : small_letters(word)) {
            const auto [next, added] = words_[node].next.try_emplace(c, words_.size());
            node = next->second;
            if (added) words_.emplace_back();
        }
        words_[node].word = node != 0;
    }
}

std::vector<Match> Checker::find(std::string_view text) const {
    std::vector<Match> found;
    if (!settings_.on()) return found;
    const auto look = [&](std::string_view in, std::vector<Match>& matches) {
        if (action(Rule::Secrets) != Action::Off) SecretFinder(in, matches).find();
        if (action(Rule::Cards) != Action::Off) find_cards(in, matches);
        if (action(Rule::Ibans) != Action::Off) find_ibans(in, matches);
        if (action(Rule::SocialSecurity) != Action::Off) find_social_security(in, matches);
        if (action(Rule::Emails) != Action::Off) find_emails(in, matches);
        if (action(Rule::Words) != Action::Off && !settings_.words.empty()) find_words(small_letters(in), words_, matches);
    };
    look(text, found);
    if (const auto plain = without_escapes(text)) {
        std::vector<Match> more;
        look(plain->text, more);
        for (auto& match : more) found.push_back({plain->from[match.begin], plain->from[match.end], match.rule});
    }
    std::sort(found.begin(), found.end(), [](const Match& a, const Match& b) {
        return std::tie(a.rule, a.begin, a.end) < std::tie(b.rule, b.begin, b.end);
    });
    // The same value is often found twice
    std::vector<Match> result;
    for (const auto& match : found) {
        if (!result.empty() && result.back().rule == match.rule && match.begin < result.back().end) {
            result.back().end = std::max(result.back().end, match.end);
        } else {
            result.push_back(match);
        }
    }
    std::stable_sort(result.begin(), result.end(), [](const Match& a, const Match& b) { return a.begin < b.begin; });
    return result;
}

std::string mask_part(std::string_view text, size_t begin, size_t end, const std::vector<Match>& matches) {
    std::string result;
    size_t copied = begin;
    for (const auto& match : matches) {
        if (match.end <= copied) continue;
        if (match.begin >= end) break;
        if (match.begin >= copied) result.append(text.substr(copied, match.begin - copied));
        result += "[" + std::string(kLabels[static_cast<size_t>(match.rule)]) + " removed]";
        copied = std::min(match.end, end);
    }
    result.append(text.substr(copied, end - copied));
    return result;
}

RequestCheck::RequestCheck(std::shared_ptr<const Checker> checker, Counts& counts, std::vector<std::string_view> texts,
                           std::string_view fixed)
    : checker_(std::move(checker)), counts_(counts), texts_(std::move(texts)), fixed_(fixed) {}

void RequestCheck::run() {
    if (std::exchange(done_, true)) return;
    std::map<std::pair<Rule, std::string>, size_t> numbers;
    std::array<size_t, kRuleCount> last{};
    const auto note = [&](const Match& match, bool can_mask) {
        const size_t rule = static_cast<size_t>(match.rule);
        found_[rule]++;
        if (can_mask && checker_->action(match.rule) != Action::Block) return;
        blocked_ = true;
        blocking_[rule] = true;
    };
    for (const auto& match : checker_->find(fixed_)) note(match, false);
    for (size_t i = 0; i < texts_.size(); ++i) {
        const std::string_view text = texts_[i];
        const auto matches = checker_->find(text);
        for (const auto& match : matches) note(match, true);
        if (matches.empty() || blocked_) continue;
        if (masked_.empty()) masked_.assign(texts_.begin(), texts_.end());
        std::string result;
        size_t copied = 0;
        for (size_t first = 0; first < matches.size();) {
            const Rule rule = matches[first].rule;
            const size_t begin = matches[first].begin;
            size_t end = matches[first].end;
            for (++first; first < matches.size() && matches[first].begin < end; ++first) end = std::max(end, matches[first].end);
            size_t& number = numbers[{rule, std::string(text.substr(begin, end - begin))}];
            if (number == 0) number = ++last[static_cast<size_t>(rule)];
            result.append(text.substr(copied, begin - copied));
            result += "[" + std::string(kLabels[static_cast<size_t>(rule)]) + " " + std::to_string(number) + " removed]";
            copied = end;
        }
        result.append(text.substr(copied));
        masked_[i] = std::move(result);
    }
    if (blocked_) masked_.clear();
}

const std::vector<std::string>* RequestCheck::masked() {
    if (!checker_ || !checker_->settings().on()) return nullptr;
    run();
    return masked_.empty() ? nullptr : &masked_;
}

const std::array<uint64_t, kRuleCount>& RequestCheck::found() {
    if (checker_) run();
    return found_;
}

RequestCheck::Answer RequestCheck::look(Place place, bool count) {
    Answer answer;
    if (!checker_) {
        if (place == Place::Here) return answer;
        answer.refusal = "The saved guardrails cannot be read, so nothing may leave this server. "
                         "An administrator finds the reason on the page Guardrails";
        answer.status = 502;                    // As if the other server failed
        return answer;
    }
    const Reach reach = checker_->settings().applies_to;
    if (!checker_->settings().on() || (place == Place::Here && reach != Reach::All)) return answer;
    run();
    if (!blocked_ && masked_.empty()) return answer;
    if (place == Place::Server && reach == Reach::Cloud) {
        answer.stay_in_network = true;          // It may see this, but not pass it on
        return answer;
    }
    if (!blocked_) {
        answer.texts = &masked_;
        if (count && !std::exchange(counted_masked_, true)) {
            for (size_t i = 0; i < kRuleCount; ++i) counts_.rules[i].masked += found_[i];
        }
        return answer;
    }
    std::string list;
    size_t left = static_cast<size_t>(std::count(blocking_.begin(), blocking_.end(), true));
    for (size_t i = 0; i < kRuleCount; ++i) {
        if (!blocking_[i]) continue;
        list += (list.empty() ? "" : left == 1 ? " and " : ", ") + std::string(kDescriptions[i]);
        --left;
        if (count && !counted_blocked_) counts_.rules[i].blocked++;
    }
    counted_blocked_ = counted_blocked_ || count;
    answer.refusal = "The request contains " + list + ". The guardrails of this server do not let " +
                     std::string(kPlaces[static_cast<size_t>(place)]) + " get that";
    return answer;
}

// ============================================================================
// Guardrails
// ============================================================================

Guardrails::Guardrails(std::filesystem::path path) : path_(std::move(path)) {
    std::error_code error;
    if (!std::filesystem::exists(path_, error) && !error) {
        checker_ = std::make_shared<const Checker>(Settings{});
        return;
    }
    try {
        std::ifstream input(path_, std::ios::binary);
        checker_ = std::make_shared<const Checker>(read(std::string{std::istreambuf_iterator<char>(input), {}}));
    } catch (const std::exception&) {
        problem_ = saved_file::problem(path_, kVersion);
    }
}

Settings Guardrails::settings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return checker_ ? checker_->settings() : Settings{};
}

bool Guardrails::save(Settings settings, std::string& error) {
    error = problem_.empty() ? guardrails::check(settings) : problem_;
    if (!error.empty()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!security::write_private_file(path_, write(settings))) {
        error = "The guardrails could not be saved";
        return false;
    }
    checker_ = std::make_shared<const Checker>(std::move(settings));
    return true;
}

std::shared_ptr<const Checker> Guardrails::checker() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return checker_;
}

RequestCheck Guardrails::check(std::vector<std::string_view> texts, std::string_view fixed) const {
    return RequestCheck(checker(), counts_, std::move(texts), fixed);
}

}  // namespace snapllm::guardrails
