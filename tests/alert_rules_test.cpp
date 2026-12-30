#include "snapllm/alert_rules.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <filesystem>
#include <iostream>
#include <stdexcept>

using namespace snapllm;
using namespace snapllm::alerts;
using json = nlohmann::json;

namespace {

constexpr int64_t kNow = 1'800'000'000;
constexpr Moment kMoment{kNow, 5000};

Moment after(int64_t seconds) { return {kNow + seconds, 5000 + seconds}; }

Level budget(double used, bool refused = false) {
    return {"team", "team_1", "Support", true, "2026-12-01", true, used, 50.0, refused};
}

std::vector<std::string> types(const std::vector<Alert>& alerts) {
    std::vector<std::string> found;
    for (const auto& alert : alerts) found.push_back(alert.type);
    return found;
}
using Types = std::vector<std::string>;

void check_key_ends() {
    Watch watch;
    std::vector<KeyEnd> keys;
    const auto look = [&](int64_t seconds) { return types(watch.look({{}, {}, 0, keys}, 80, after(seconds))); };
    keys = {{"key_1", "Bot", kNow, kNow + 90 * kDay}};
    assert(look(0).empty() && look(83 * kDay - 1).empty());
    const auto week = watch.look({{}, {}, 0, keys}, 80, after(83 * kDay));
    assert(types(week) == Types{"key.expiring"} && week[0].topic == "limits" && week[0].data["expires_at"] == kNow + 90 * kDay);
    assert(week[0].message == "The API key 'Bot' expires in less than 7 days. Give it more time, or renew it with a new end.");
    assert(look(84 * kDay).empty());
    const auto day = watch.look({{}, {}, 0, keys}, 80, after(89 * kDay));
    assert(types(day) == Types{"key.expiring"} && day[0].message.find("less than a day") != std::string::npos);
    assert(look(90 * kDay - 1).empty() && look(90 * kDay) == Types{"key.expired"} && look(95 * kDay).empty());

    // More time, and then its end again
    keys[0].expires_at = kNow + 200 * kDay;
    assert(look(95 * kDay).empty() && look(200 * kDay) == Types{"key.expired"} && look(200 * kDay).empty());

    // Whoever makes a key for a short time knows its end
    keys = {{"key_2", "Job", kNow, kNow + 2 * kDay}, {"key_3", "Week", kNow, kNow + 10 * kDay}};
    assert(look(5 * kDay).empty() && look(9 * kDay) == Types{"key.expiring"} && look(11 * kDay) == Types{"key.expired"});

    keys.clear();
    for (size_t i = 0; i < kMaxLimitAlerts + 3; ++i) keys.push_back({"key_" + std::to_string(i) + "x", "K", kNow, kNow + 30 * kDay});
    const auto many = watch.look({{}, {}, 0, keys}, 80, after(30 * kDay));
    assert(many.size() == kMaxLimitAlerts + 1 && many.back().type == "key.more" && many.back().data["count"] == 3);
    assert(look(30 * kDay).empty());

    const auto place = Watch::wrong_place("key_1", "Bot\nline", "192.0.2.1", kNow);
    assert(place.topic == "security" && place.data["address"] == "192.0.2.1" &&
           place.message.find("'Bot line' was refused") != std::string::npos);
}

void check_limits() {
    Watch watch;
    const auto look = [&](std::vector<Level> levels) { return types(watch.look({std::move(levels), {}, 0}, 80, kMoment)); };
    assert(look({budget(39.99)}).empty());
    const auto alerts = watch.look({{budget(40)}, {}, 0}, 80, kMoment);
    assert(types(alerts) == Types{"limit.warning"} && alerts[0].topic == "limits" && alerts[0].time == kNow);
    assert(alerts[0].message == "The team 'Support' used 80% of its cloud budget for this month: $40.00 of $50.00.");
    assert(alerts[0].data["scope"] == "team" && alerts[0].data["percent"] == 80 && alerts[0].data["unit"] == "usd");
    assert(look({budget(45)}).empty());                             // Reported once
    assert(look({budget(50)}) == Types{"limit.reached"} && look({budget(51)}).empty());
    assert(look({budget(20)}).empty() && look({budget(41)}) == Types{"limit.warning"});  // After a higher limit

    // A refused chat is news, but not if it was just a very long one. Others can still fit
    Watch other;
    assert(other.look({{budget(10, true)}, {}, 0}, 80, kMoment).empty());
    assert(types(other.look({{budget(48, true)}, {}, 0}, 80, kMoment)) == Types{"limit.refused"});
    assert(other.look({{budget(48.5, true)}, {}, 0}, 80, kMoment).empty());
    assert(types(other.look({{budget(50, true)}, {}, 0}, 80, kMoment)) == Types{"limit.reached"});

    // A new month, another account, and no limit
    Level next = budget(45);
    next.since = "2027-01-01";
    assert(types(other.look({{next}, {}, 0}, 80, kMoment)) == Types{"limit.warning"});
    Level key{"api_key", "key_1", "Bot\nfake line", false, "2026-12-28", false, 1234567, 1234567, false};
    const auto reached = other.look({{next, key}, {}, 0}, 80, kMoment);
    assert(types(reached) == Types{"limit.reached"});
    assert(reached[0].message == "The API key 'Bot fake line' used 100% of its tokens for today: 1,234,567 of "
                                 "1,234,567 tokens. Further requests are refused.");
    key.limit = 0;
    assert(other.look({{next, key}, {}, 0}, 80, kMoment).empty());

    // Many at once become a few, with the most important ones first
    std::vector<Level> many;
    for (int i = 0; i < 300; ++i) many.push_back({"api_key", "key_" + std::to_string(i), "Key", false, "2026-12-01", true, 90, 100, false});
    many.push_back(budget(45));
    Watch crowded;
    const auto few = crowded.look({many, {}, 0}, 80, kMoment);
    assert(few.size() == kMaxLimitAlerts + 1 && few.front().data["scope"] == "team" && few.back().type == "limit.more" &&
           few.back().message.rfind("281 more", 0) == 0);
    assert(crowded.look({many, {}, 0}, 80, kMoment).empty());

    Level tiny = budget(3e7);
    tiny.limit = 0.001;
    assert(Watch().look({{tiny}, {}, 0}, 80, kMoment).at(0).data["percent"] == 1000000000);

    // A restart does not report it again
    Watch restarted;
    restarted.set_lasting(other.lasting());
    assert(restarted.look({{next}, {}, 0}, 80, kMoment).empty());
}

void check_servers() {
    Watch watch;
    const auto look = [&](std::optional<bool> online, int64_t time) {
        return types(watch.look({{}, {{"gpu", online}}, 0}, 80, after(time)));
    };
    assert(look(std::nullopt, 0).empty() && look(true, 10).empty());
    assert(look(false, 20).empty() && look(true, 50).empty());      // A short break
    assert(look(false, 100).empty() && look(false, 159).empty());
    assert(look(false, 160) == Types{"server.offline"} && look(false, 900).empty());
    assert(look(std::nullopt, 910).empty());                        // Just after a restart
    assert(look(true, 920) == Types{"server.online"} && look(true, 930).empty());
    look(false, 1000);
    assert(look(false, 1100) == Types{"server.offline"});
    assert(watch.look({}, 80, after(1200)).empty() && watch.lasting().empty());  // Removed
}

void check_certificate() {
    Watch watch;
    const auto look = [&](int64_t days, int64_t ends, int64_t lasts = 90) {
        Situation now;
        now.certificate_lasts = lasts * kDay;
        now.certificate_ends = kMoment.wall + ends * kDay;
        return types(watch.look(now, 80, after(days * kDay)));
    };
    assert(look(0, 20).empty() && look(5, 20).empty());
    assert(look(7, 20) == Types{"certificate.expiring"} && look(10, 20).empty());
    assert(look(19, 20) == Types{"certificate.expiring"} && look(19, 20).empty());
    assert(look(20, 20) == Types{"certificate.expired"} && look(21, 20).empty());
    assert(look(21, 90).empty() && watch.lasting().empty());  // Renewed
    assert(look(80, 90) == Types{"certificate.expiring"});
    // Those of six days are renewed in time without an alert each time
    assert(look(90, 96, 6).empty() && look(94, 96, 6).empty() && look(94, 100, 6).empty());
    assert(look(99, 100, 6) == Types{"certificate.expiring"} && look(100, 100, 6) == Types{"certificate.expired"});
}

void check_audit_forwarding() {
    Watch watch;
    const auto look = [&](std::optional<int64_t> failing, int64_t time) {
        Situation now;
        now.audit_forwarded = true;
        now.audit_failing = failing;
        return types(watch.look(now, 80, after(time)));
    };
    assert(look(std::nullopt, 0).empty() && look(0, 10).empty() && look(200, 210).empty());
    assert(look(300, 310) == Types{"audit.not_forwarded"} && look(900, 910).empty());
    assert(look(std::nullopt, 920).empty());                        // Just after a restart
    assert(look(1, 925).empty());
    assert(look(0, 930) == Types{"audit.forwarded"} && look(0, 940).empty());
    assert(look(300, 1300) == Types{"audit.not_forwarded"});
    assert(watch.look({}, 80, after(1400)).empty() && watch.lasting().empty());  // Turned off
}

void check_errors() {
    Watch watch;
    const auto look = [&](uint64_t failed, int64_t time) { return types(watch.look({{}, {}, failed}, 80, after(time))); };
    assert(look(500, 0).empty());                                   // From before
    assert(look(509, 30).empty() && look(510, 60) == Types{"requests.failing"});
    assert(look(600, 90).empty());                                  // Not every time
    assert(look(700, 60 + kErrorPause) == Types{} && look(720, 90 + kErrorPause) == Types{"requests.failing"});
    Watch slow;
    for (int minute = 0; minute < 60; ++minute) {
        assert(slow.look({{}, {}, static_cast<uint64_t>(minute / 2)}, 80, after(minute * 60)).empty());
    }
    // A clock that is set back changes nothing
    Watch clock;
    assert(clock.wrong_keys("192.0.2.1", kMoment) && clock.wrong_keys("192.0.2.1", {kNow - 9999, 5000 + kWrongKeysPause}));

    std::deque<Alert> newest_first;
    for (int i = 0; i < 9; ++i) newest_first.push_front({std::to_string(i), "x", i % 2 ? "limits" : "security", i, "", {}});
    newest_first.push_front({"9", "x", "security", 9, "", {}});  // Now six
    std::deque<Alert> oldest_first(newest_first.rbegin(), newest_first.rend());
    limit_security(newest_first, false);
    limit_security(oldest_first, true);
    assert(newest_first.size() == 9 && newest_first.back().id == "1" && oldest_first.size() == 9 && oldest_first.front().id == "1");

    const auto alert = watch.wrong_keys("192.0.2.1", kMoment);
    assert(alert && alert->topic == "security" && alert->message.find("192.0.2.1") != std::string::npos);
    assert(!watch.wrong_keys("192.0.2.2", after(kWrongKeysPause - 1)) && watch.wrong_keys("192.0.2.2", after(kWrongKeysPause)));
}

Webhook valid() {
    Webhook webhook;
    webhook.id = "webhook_1";
    webhook.name = "Ops";
    webhook.topics = {"limits", "servers"};
    webhook.url = "https://hooks.example.com/services/T0/B0/token-in-path?sig=%2Fabc";
    webhook.secret = new_signing_secret();
    return webhook;
}

void check_webhooks() {
    assert(check(valid()).empty() && valid().wants("limits") && !valid().wants("errors"));
    std::string error;
    const auto address = split_address(valid().url, error);
    assert(address && address->origin == "https://hooks.example.com:443" && address->path == "/services/T0/B0/token-in-path?sig=%2Fabc");
    assert(split_address("http://[::1]:80/v1/", error)->path == "/v1/" && split_address("http://a?b", error)->path == "/?b");
    assert(shown_address(valid().url).find("token") == std::string::npos);
    for (const char* bad : {"", "hooks.example.com", "ftp://a/b", "https://user:pw@a/b", "https:///b", "https://a/b c", "https://a/b#c",
                            "https://a/b\r\nX: y", "https://a\\@b/", "https://a:99999/", "https://a/\xc3\xa9"}) {
        Webhook webhook = valid();
        webhook.url = bad;
        assert(!check(webhook).empty());
    }
    for (const auto& change : std::vector<void (*)(Webhook&)>{
             [](Webhook& w) { w.name = ""; }, [](Webhook& w) { w.name = "a\nb"; }, [](Webhook& w) { w.format = "email"; },
             [](Webhook& w) { w.topics = {}; }, [](Webhook& w) { w.topics = {"limits", "limits"}; },
             [](Webhook& w) { w.topics = {"test"}; }, [](Webhook& w) { w.url = "https://a/" + std::string(kMaxAddressBytes, 'a'); }}) {
        Webhook webhook = valid();
        change(webhook);
        assert(!check(webhook).empty());
    }
}

void check_messages() {
    // RFC 4231, test cases 2 and 6
    const auto hex = [](const std::string& bytes) {
        std::string text;
        for (const unsigned char byte : bytes) {
            text += "0123456789abcdef"[byte >> 4];
            text += "0123456789abcdef"[byte & 15];
        }
        return text;
    };
    assert(hex(hmac_sha256("Jefe", "what do ya want for nothing?")) ==
           "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    assert(hex(hmac_sha256(std::string(131, '\xaa'), "Test Using Larger Than Block-Size Key - Hash Key First")) ==
           "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
    // The public example of the Standard Webhooks specification, in two parts for scanners that look for secrets
    assert(signature(std::string("whsec_") + "MfKQ9r8GKYqrTwjUPD8ILPZIo2LaLaSw", "msg_p5jXN8AQM9LWM0D4loKWxJek", 1614265330,
                     "{\"test\": 2432232314}") == "v1,g0hM9SsE+OTPJTGt/tmIKtSyZlE3uFJELVlNIOLJ1OE=");
    assert(signature("whsec_!", "a", 1, "b").empty());

    Alert alert = test_alert(kNow);
    alert.message = "The team '<!channel> [x](http://a) @everyone' & more";
    Webhook webhook = valid();
    const json plain = json::parse(body_of(webhook, alert));
    assert(plain["type"] == "test" && plain["timestamp"] == "2027-01-15T08:00:00Z" && plain["data"]["message"] == alert.message);
    webhook.format = "slack";
    assert(json::parse(body_of(webhook, alert))["text"] ==
           "SnapLLM: The team '&lt;!channel&gt; [x](http://a) @everyone' &amp; more");
    webhook.format = "discord";
    const json discord = json::parse(body_of(webhook, alert));
    assert(discord["allowed_mentions"]["parse"] == json::array() && discord["allowed_mentions"]["parse"].empty());
    assert(discord["content"].get<std::string>().find("\\[x\\]\\(http") != std::string::npos);
    webhook.format = "microsoft_teams";
    const json card = json::parse(body_of(webhook, alert))["attachments"][0]["content"];
    assert(card["body"][0]["text"].get<std::string>().find("(x)(http") != std::string::npos);
}

void check_file() {
    const auto folder = std::filesystem::temp_directory_path() / ("snapllm-alerts-" + std::to_string(std::rand()));
    std::filesystem::create_directories(folder / "a");
    std::filesystem::create_directories(folder / "b");
    encryption::SecretBox secrets(folder / "a");
    encryption::SecretBox others(folder / "b");
    std::string error;
    Settings settings;
    settings.webhooks = {valid()};
    const auto text = write(settings, secrets, error);
    assert(text && text->find("token-in-path") == std::string::npos && text->find("whsec_") == std::string::npos);
    const auto same = read(*text, secrets);
    assert(same.webhooks[0].url == valid().url && same.webhooks[0].secret == settings.webhooks[0].secret);

    // Without the key nothing is lost, and nothing can be sent
    const auto locked = read(*text, others);
    assert(locked.webhooks[0].url.empty() && !locked.webhooks[0].unreadable_url.empty());
    assert(read(*write(locked, others, error), secrets).webhooks[0].url == valid().url);
    assert(read(write_plain(settings), others).webhooks[0].url == valid().url);

    json file = json::parse(*text);
    // An address cannot be moved to another webhook
    json moved = file;
    moved["webhooks"][0]["id"] = "webhook_2";
    assert(read(moved.dump(), secrets).webhooks[0].url.empty());
    json twice = file;
    twice["webhooks"].push_back(file["webhooks"][0]);
    json version = file, percent = file, topic = file;
    version["version"] = 2;
    percent["warn_at_percent"] = 0;
    topic["webhooks"][0]["topics"] = {"x"};
    for (const auto& bad : {json(), json::array(), twice, version, percent, topic}) {
        bool refused = false;
        try {
            read(bad.dump(), secrets);
        } catch (const std::runtime_error&) {
            refused = true;
        }
        assert(refused);
    }
    const Alert alert = test_alert(kNow);
    assert(to_json(alert_from(to_json(alert))) == to_json(alert));
    std::filesystem::remove_all(folder);
}

}  // namespace

int main() {
    check_limits();
    check_key_ends();
    check_servers();
    check_certificate();
    check_audit_forwarding();
    check_errors();
    check_webhooks();
    check_messages();
    check_file();
    std::cout << "alert_rules_test passed" << std::endl;
}
