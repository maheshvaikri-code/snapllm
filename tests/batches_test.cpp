#include "snapllm/batches.h"
#include "snapllm/server_security.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>

using namespace snapllm;
using namespace snapllm::batches;
namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {
int failures = 0;

void check(bool ok, const std::string& what, const std::string& detail = "") {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << ": " << detail << "\n";
}

const std::string kChat = "/v1/chat/completions";

std::string line(const std::string& id, const std::string& model = "m", const std::string& more = "") {
    return "{\"custom_id\":\"" + id + "\",\"method\":\"POST\",\"url\":\"" + kChat + "\",\"body\":{\"model\":\"" + model + "\",\"n\":\"" + id + "\"" + more + "}}\n";
}

bool wait_for(const std::function<bool()>& ready, int seconds = 10) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (!ready()) {
        if (std::chrono::steady_clock::now() > end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

std::vector<json> lines_of(const std::string& text) {
    std::vector<json> result;
    size_t at = 0;
    while (at < text.size()) {
        const size_t end = text.find('\n', at);
        result.push_back(json::parse(text.substr(at, end - at)));
        at = end + 1;
    }
    return result;
}

void check_reading() {
    const auto read = [](const std::string& text, size_t& wrong, std::string& message) {
        std::vector<LineProblem> problems;
        const auto requests = read_requests(text, kChat, problems);
        wrong = problems.empty() ? 0 : problems.front().line;
        message = problems.empty() ? "" : problems.front().message;
        return requests;
    };
    size_t at = 0;
    std::string message;
    const auto good = read("\xEF\xBB\xBF" + line("a") + "\r\n  \n" + line("b", "other", ",\"stream\":false"), at, message);
    check(good && good->size() == 2 && (*good)[1].custom_id == "b" && (*good)[1].model == "other", "two requests", message);
    check(good && (*good)[0].body == "{\"model\":\"m\",\"n\":\"a\"}", "the body keeps its order", good ? (*good)[0].body : "");
    const std::pair<std::string, const char*> wrong[] = {
        {"{", "not a JSON object"}, {"[]", "not a JSON object"}, {"{}", "custom_id"},
        {"{\"custom_id\":5}", "custom_id"}, {"{\"custom_id\":\"" + std::string(513, 'x') + "\"}", "custom_id"},
        {"{\"custom_id\":\"b\"}", "method"}, {"{\"custom_id\":\"b\",\"method\":\"POST\",\"url\":\"/v1/embeddings\"}", "url"},
        {"{\"custom_id\":\"b\",\"method\":\"POST\",\"url\":\"" + kChat + "\",\"body\":[]}", "body"},
        {line("a"), "same"}, {line("b", "m", ",\"stream\":true"), "stream"}, {std::string(100000, '['), "levels"}};
    for (const auto& [text, part] : wrong) {
        check(!read(line("a") + "\n" + text, at, message) && at == 3 && message.find(part) != std::string::npos, part, std::to_string(at) + message);
    }
    check(!read("\n \n", at, message) && at == 0, "an empty file", message);
    std::vector<LineProblem> problems;
    std::string many;
    for (int i = 0; i < 100; ++i) many += "x\n";
    check(!read_requests(many, kChat, problems) && problems.size() == 20, "20 problems are enough", std::to_string(problems.size()));
    many.clear();
    for (size_t i = 0; i <= kMaxRequests; ++i) many += line(std::to_string(i));
    problems.clear();
    check(!read_requests(many, kChat, problems) && problems.size() == 1 && problems[0].line == kMaxRequests + 1, "too many requests");
}

struct Place {
    fs::path folder;
    encryption::SecretBox secrets;
    DocumentKeys keys;
    std::atomic<int64_t> time{1'000'000};

    explicit Place(const std::string& name)
        : folder(fs::temp_directory_path() / ("snapllm-batches-" + security::generate_api_key().substr(0, 12) + name)),
          secrets((fs::create_directories(folder), folder / "secret")), keys(folder / "keys.json", secrets) {}
    ~Place() {
        std::error_code ignored;
        fs::remove_all(folder, ignored);
    }
    std::unique_ptr<Queue> closed() { return std::make_unique<Queue>(folder / "batches", keys, [this] { return time.load(); }); }
    std::unique_ptr<Queue> open() {
        auto queue = closed();
        check(queue->open() && queue->not_ready().empty(), "open", queue->not_ready());
        return queue;
    }
    size_t count() const {
        size_t files = 0;
        std::error_code error;
        for (const auto& entry : fs::directory_iterator(folder / "batches", error)) files += entry.path().filename() != ".lock";
        return files;
    }
    std::string all() const {
        std::string text;
        for (const auto& entry : fs::directory_iterator(folder / "batches")) {
            std::ifstream input(entry.path(), std::ios::binary);
            text.append(std::istreambuf_iterator<char>(input), {});
        }
        return text;
    }
};

Batch wish(const std::string& owner, const std::string& file, int64_t until) {
    Batch batch;
    batch.owner = owner;
    batch.input_file = file;
    batch.endpoint = kChat;
    batch.expires_at = until;
    return batch;
}

Answer done(int status = 200, const std::string& body = "{\"ok\":true}") {
    Answer answer;
    answer.status = status;
    answer.body = body;
    answer.request_id = "req_1";
    return answer;
}

std::string upload(Queue& queue, const std::string& owner, const std::string& text) {
    Problem problem;
    const auto file = queue.add_file(owner, "in.jsonl", text, problem);
    check(file.has_value(), "upload", problem.message);
    return file ? file->id : "";
}

Batch create(Queue& queue, Place& place, const std::string& text, const std::string& owner = "one") {
    Problem problem;
    const auto batch = queue.create(wish(owner, upload(queue, owner, text), place.time + 1000), problem);
    check(batch.has_value(), "create", problem.message);
    return batch.value_or(Batch{});
}

bool ends(const Queue& queue, const std::string& id, Status status) {
    const bool ok = wait_for([&] { const auto one = queue.find(id); return one && !one->active(); });
    const auto one = queue.find(id);
    check(ok && one->status == status, std::string("ends as ") + status_name(status), one ? status_name(one->status) + (" " + one->waits_for) : "gone");
    return ok;
}

const auto always = [](const Batch&, const std::string&) { return true; };

void check_files() {
    Place place("files");
    auto queue = place.open();
    const std::string id = upload(*queue, "one", "hello secret words");
    check(place.all().find("secret words") == std::string::npos && place.all().find("in.jsonl") == std::string::npos, "encrypted");
    check(queue->content("one", id) == "hello secret words", "read by its owner");
    check(!queue->content("two", id) && !queue->file("two", id) && queue->files("two").empty() && !queue->remove_file("two", id), "not by others");
    check(!queue->content("one", "../secret") && !queue->content("one", "file-"), "ids are not paths");
    queue.reset();
    queue = place.open();
    check(queue->content("one", id) == "hello secret words" && queue->files("one").size() == 1, "after a restart");
    Problem problem;
    check(!queue->create(wish("two", id, place.time + 10), problem) && problem.status == 404, "a batch with the file of somebody else");
    // Somebody exchanges two files
    const std::string other = upload(*queue, "one", "other content");
    fs::copy_file(place.folder / "batches" / (id + ".data"), place.folder / "batches" / (other + ".data"), fs::copy_options::overwrite_existing);
    check(!queue->content("one", other), "an exchanged file does not open");
    place.time += kKeepSeconds + 1;
    check(!queue->file("one", id) && queue->files("one").empty() && !queue->content("one", id), "expired files are gone");
    queue->start([](const auto&, const auto&, const auto&) { return done(); }, always, 1);
    check(wait_for([&] { return place.count() == 0; }), "expired files are deleted", std::to_string(place.count()));
}

void check_limits() {
    Place place("limits");
    auto queue = place.open();
    Problem problem;
    const std::string id = upload(*queue, "one", line("a"));
    for (size_t i = 0; i < kMaxActiveOfOwner; ++i) check(queue->create(wish("one", id, place.time + 10), problem).has_value(), "one more batch", problem.message);
    const size_t before = place.count();
    check(!queue->create(wish("one", id, place.time + 10), problem) && problem.status == 429, "too many batches", problem.message);
    check(place.count() == before, "nothing is left of it");
    for (size_t i = 1; i < kMaxFilesOfOwner; ++i) queue->add_file("one", "x", "x", problem);
    problem = {};
    check(!queue->add_file("one", "x", "x", problem) && problem.status == 400, "too many files");
    check(queue->add_file("two", "x", "x", problem).has_value(), "others have their own limit");
    for (const auto& batch : queue->list("one")) queue->cancel(batch.id);
    problem = {};
    queue->start([](const auto&, const auto&, const auto&) { return Answer{}; }, [](const auto&, const auto&) { return true; }, 1);
    check(wait_for([&] {
        const auto all = queue->list("one");
        return std::none_of(all.begin(), all.end(), [](const Batch& batch) { return batch.active(); });
    }), "all are cancelled");
    check(!queue->create(wish("one", id, place.time + 10), problem) && problem.status == 400, "no room for results", problem.message);

    const std::string wrong = upload(*queue, "two", "oops");
    std::string first, second;
    for (size_t i = 0; i < kMaxBatchesOfOwner + 1; ++i) {
        ++place.time;
        const auto batch = queue->create(wish("two", wrong, place.time + 10), problem);
        if (i == 0 && batch) first = batch->id;
        if (i == 1 && batch) second = batch->id;
    }
    check(queue->list("two").size() == kMaxBatchesOfOwner && !queue->find(first) && queue->find(second), "the oldest makes room",
          std::to_string(queue->list("two").size()));
}

void check_answers() {
    Place place("answers");
    auto queue = place.open();
    std::atomic<int> running{0}, most{0}, bad_gateway{0}, loaded{0};
    queue->start([&](const Batch&, const std::string& body, const std::function<bool()>&) {
        const int now = ++running;
        int seen = most;
        while (now > seen && !most.compare_exchange_weak(seen, now)) {}
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        --running;
        const json content = json::parse(body);
        const std::string name = content["n"];
        if (name == "wrong") return done(400, "{\"error\":{\"message\":\"no\"}}");
        if (name == "text") return done(200, "not json \xff");
        if (name == "throws") throw std::runtime_error("oh");
        if (name == "again" || name == "never") {
            Answer answer = done(name == "again" && ++bad_gateway > 2 ? 200 : 502);
            answer.kind = answer.status == 200 ? Answer::Kind::Done : Answer::Kind::Again;
            answer.wait = std::chrono::seconds(0);
            return answer;
        }
        if (content["model"] == "later" && !loaded) {
            Answer answer;
            answer.kind = Answer::Kind::ModelMissing;
            answer.reason = "not loaded";
            answer.wait = std::chrono::seconds(1);
            return answer;
        }
        return done(200, "{\"n\":\"" + name + "\"}");
    }, always, 4);
    std::string text = line("wrong") + line("later", "later") + line("again") + line("never") + line("throws") + line("text");
    for (int i = 0; i < 60; ++i) text += line("r" + std::to_string(i));
    const Batch batch = create(*queue, place, text);
    check(wait_for([&] {
        const auto one = queue->find(batch.id);
        return one->completed + one->failed == 65 && one->waits_for == "not loaded";
    }), "everything but the missing model", std::to_string(queue->find(batch.id)->completed));
    loaded = 1;
    ends(*queue, batch.id, Status::Completed);
    const Batch end = *queue->find(batch.id);
    check(end.total == 66 && end.completed == 63 && end.failed == 3 && end.waits_for.empty(), "counted",
          std::to_string(end.completed) + " " + std::to_string(end.failed));
    check(most > 1 && most <= 4, "at the same time", std::to_string(most));
    const auto good = lines_of(queue->content("one", end.output_file).value_or(""));
    const auto bad = lines_of(queue->content("one", end.error_file).value_or(""));
    check(good.size() == 63 && good[0]["custom_id"] == "later" && good[1]["custom_id"] == "again" && good[2]["custom_id"] == "text" &&
              good[62]["custom_id"] == "r59" && good[62]["response"]["body"]["n"] == "r59" && good[62]["error"].is_null(), "answers in order");
    check(bad.size() == 3 && bad[0]["response"]["status_code"] == 400 && bad[1]["response"]["status_code"] == 502 &&
              bad[2]["error"]["code"] == "server_error" && bad[2]["response"].is_null(), "errors", bad.empty() ? "" : bad[0].dump());
    check(!queue->content("two", end.output_file), "results of others");
    check(place.count() == 2 + 1 + 4, "the parts are deleted", std::to_string(place.count()));
    check(!queue->cancel(batch.id), "it has ended");
    const std::string input = end.input_file;
    Problem problem;
    const auto twin = queue->create(wish("one", input, place.time + 1000), problem);
    ends(*queue, twin->id, Status::Completed);
    check(!queue->remove("two", twin->id) && queue->remove("one", twin->id) && !queue->find(twin->id), "delete a batch");
    check(queue->file("one", input) && !queue->file("one", twin->output_file) && !queue->file("one", twin->error_file), "its results, but not the shared input");

    const Batch wrong = create(*queue, place, line("a") + "oops\n");
    check(wrong.status == Status::Failed && wrong.problems.size() == 1 && wrong.problems[0].line == 2, "a wrong line");
    queue.reset();
    queue = place.open();
    check(queue->find(wrong.id)->problems.size() == 1 && queue->find(batch.id)->completed == 63 &&
              queue->list().size() == 2 && queue->list("two").empty(), "after a restart");
}

void check_restart() {
    Place place("restart");
    std::atomic<int> sent{0};
    std::atomic<bool> hold{true};
    const auto run = [&](const Batch&, const std::string& body, const std::function<bool()>& wanted) {
        if (json::parse(body)["n"] == "5" && hold) {
            while (wanted()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            Answer answer;
            answer.kind = Answer::Kind::Stopped;
            return answer;
        }
        ++sent;
        return done();
    };
    auto queue = place.open();
    queue->start(run, always, 1);
    std::string text;
    for (int i = 0; i < 10; ++i) text += line(std::to_string(i));
    const Batch batch = create(*queue, place, text);
    check(wait_for([&] { return sent == 5; }), "the first five");
    queue->stop();
    check(queue->find(batch.id)->completed == 5 && queue->find(batch.id)->active(), "stopped in the middle");
    {   // A result that was cut off while it was being written
        std::ofstream results(place.folder / "batches" / (batch.id + ".results"), std::ios::binary | std::ios::app);
        results << std::string("\x50\0\0\0half", 8);
    }
    hold = false;
    queue.reset();
    queue = place.open();
    check(queue->find(batch.id)->completed == 5, "known after the restart", std::to_string(queue->find(batch.id)->completed));
    queue->start(run, always, 1);
    ends(*queue, batch.id, Status::Completed);
    check(sent == 10, "nothing is sent twice", std::to_string(sent));
    check(lines_of(queue->content("one", queue->find(batch.id)->output_file).value_or("")).size() == 10, "all ten results");
    check(!queue->content("one", batch.id), "a batch is not a file");
}

/// After a power cut the end of a file can be zeros, and a disk can lose parts of it.
void check_damage() {
    Place place("damage");
    const auto answer = [](const Batch&, const std::string&, const std::function<bool()>&) { return done(); };
    std::string text;
    for (int i = 0; i < 6; ++i) text += line(std::to_string(i));
    auto queue = place.open();
    const Batch batch = create(*queue, place, text);
    std::atomic<int> sent{0};
    queue->start([&](const Batch&, const std::string& body, const std::function<bool()>& wanted) {
        while (sent >= 3 && wanted()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        Answer stopped;
        stopped.kind = Answer::Kind::Stopped;
        if (!wanted()) return stopped;
        ++sent;
        return answer({}, body, wanted);
    }, always, 1);
    check(wait_for([&] { return queue->find(batch.id)->completed == 3; }), "three answers");
    queue.reset();
    const fs::path results = place.folder / "batches" / (batch.id + ".results"), requests = place.folder / "batches" / (batch.id + ".requests");
    const auto spoil = [](const fs::path& file, std::streamoff at) {
        std::fstream bytes(file, std::ios::binary | std::ios::in | std::ios::out);
        bytes.seekp(at);
        bytes << "XX";
    };
    spoil(results, 60);                                                          // The first answer
    spoil(requests, static_cast<std::streamoff>(fs::file_size(requests)) - 30);  // The last request
    { std::ofstream(results, std::ios::binary | std::ios::app) << std::string(301, '\0'); }
    { std::ofstream(place.folder / "batches" / (batch.id + ".info.tmp.7")) << "half"; }
    queue = place.open();
    check(queue->find(batch.id) && queue->find(batch.id)->completed == 2, "the others are still there");
    check(!fs::exists(place.folder / "batches" / (batch.id + ".info.tmp.7")), "half written files are deleted");
    queue->start(answer, always, 2);
    ends(*queue, batch.id, Status::Completed);
    const Batch end = *queue->find(batch.id);
    const auto good = lines_of(queue->content("one", end.output_file).value_or(""));
    const auto bad = lines_of(queue->content("one", end.error_file).value_or(""));
    check(good.size() == 5 && good[0]["custom_id"] == "0" && good[4]["custom_id"] == "4" && bad.size() == 1 && bad[0]["error"]["code"] == "server_error",
          "only the lost request fails", std::to_string(good.size()) + " " + std::to_string(bad.size()));
}

/// Another program with the same workspace must not touch anything.
void check_one_owner() {
    Place place("owner");
    auto first = place.open();
    const Batch batch = create(*first, place, line("a"));
    auto second = place.closed();
    check(!second->open() && second->not_ready().find("Another") == 0, "only one works in the folder", second->not_ready());
    std::atomic<int> sent{0};
    const auto run = [&](const Batch&, const std::string&, const std::function<bool()>&) { ++sent; return done(); };
    second->start(run, always, 2);
    Problem problem;
    check(second->list().empty() && !second->add_file("one", "x", "x", problem) && problem.status == 503, "and it says so");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    check(sent == 0, "nothing is sent");
    first.reset();
    check(wait_for([&] { return second->not_ready().empty(); }), "it takes over");
    ends(*second, batch.id, Status::Completed);
    check(sent == 1, "once");
}

/// A server that is down costs no request its attempts. A request that always fails has three while
/// others are answered. If it is the last one, nothing shows that it is to blame, and it has 20 in all.
void check_outage() {
    Place place("outage");
    auto queue = place.open();
    std::atomic<int> calls{0}, tries{0};
    std::atomic<bool> down{true};
    queue->start([&](const Batch&, const std::string& body, const std::function<bool()>&) {
        // Without a pause between them, the attempts of a request would soon be used up
        if (++calls > 200) wait_for([&] { return !down; });
        const bool bad = json::parse(body)["n"] == "bad";
        if (bad) ++tries;
        Answer answer = done(down || bad ? 502 : 200);
        if (answer.status == 502) answer.kind = Answer::Kind::Again;
        answer.wait = std::chrono::seconds(0);
        return answer;
    }, always, 2);
    std::string text = line("bad");
    for (int i = 0; i < 30; ++i) text += line(std::to_string(i));
    const Batch batch = create(*queue, place, text);
    check(wait_for([&] { return calls > 200; }), "many attempts");
    check(queue->find(batch.id)->failed == 0, "nothing is given up", std::to_string(queue->find(batch.id)->failed));
    down = false;
    ends(*queue, batch.id, Status::Completed);
    check(queue->find(batch.id)->completed == 30 && queue->find(batch.id)->failed == 1, "all but the bad one");
    check(tries <= 20, "which is not tried forever", std::to_string(tries));
}

/// A batch with a slow model leaves room for another one.
void check_shares() {
    Place place("shares");
    auto queue = place.open();
    std::string text;
    for (int i = 0; i < 300; ++i) text += line(std::to_string(i));
    const Batch slow = create(*queue, place, text, "one"), fast = create(*queue, place, text, "two");
    queue->start([&](const Batch& batch, const std::string&, const std::function<bool()>& wanted) {
        for (int i = 0; batch.owner == "one" && i < 500 && wanted(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return done();
    }, always, 2);
    check(ends(*queue, fast.id, Status::Completed) && queue->find(slow.id)->completed < 30, "the fast one", std::to_string(queue->find(slow.id)->completed));
}

/// Fewer places than threads: a refused request must not hold up the others.
void check_places() {
    Place place("places");
    auto queue = place.open();
    std::atomic<int> here{0}, most{0};
    queue->start([&](const Batch&, const std::string&, const std::function<bool()>&) {
        const int now = ++here;
        if (now > most) most = now;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        --here;
        return done();
    }, [&](const Batch&, const std::string&) { return here < 3; }, 4);
    std::string text;
    for (int i = 0; i < 150; ++i) text += line(std::to_string(i));
    const auto begin = std::chrono::steady_clock::now();
    const Batch batch = create(*queue, place, text);
    ends(*queue, batch.id, Status::Completed);
    const auto took = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    check(took < 4, "all places are used", std::to_string(took));  // One after another with pauses takes 30 s
}

void check_stopping() {
    Place place("stopping");
    std::atomic<int> sent{0};
    std::atomic<bool> hold{true}, people{false}, gone{false}, paused{false};
    auto queue = place.open();
    queue->start([&](const Batch&, const std::string& body, const std::function<bool()>& wanted) {
        Answer answer;
        answer.wait = std::chrono::seconds(1);
        answer.reason = "budget";
        answer.kind = gone ? Answer::Kind::OwnerGone : Answer::Kind::Wait;
        if (gone || paused) return answer;
        while (hold && json::parse(body)["n"] == "b" && wanted()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        answer.kind = Answer::Kind::Stopped;
        if (!wanted()) return answer;
        ++sent;
        return done();
    }, [&](const Batch&, const std::string&) { return !people; }, 2);
    const std::string text = line("a") + line("b") + line("c", "other");
    const auto errors = [&](const std::string& id) { return lines_of(queue->content("one", queue->find(id)->error_file).value_or("")); };

    Batch batch = create(*queue, place, text);
    check(wait_for([&] { return queue->find(batch.id)->completed == 2; }), "a and c");
    check(queue->cancel(batch.id) && ends(*queue, batch.id, Status::Cancelled), "cancel");
    auto left = errors(batch.id);
    check(left.size() == 1 && left[0]["custom_id"] == "b" && left[0]["error"]["code"] == "batch_cancelled", "what was cancelled");
    check(queue->find(batch.id)->has_output && queue->find(batch.id)->failed == 1, "the rest stays");

    batch = create(*queue, place, text);
    check(wait_for([&] { return queue->find(batch.id)->completed == 2; }), "a and c again");
    place.time += 2000;
    ends(*queue, batch.id, Status::Expired);
    left = errors(batch.id);
    check(left.size() == 1 && left[0]["error"]["code"] == "batch_expired", "what expired");

    paused = true;
    hold = false;
    batch = create(*queue, place, text);
    check(wait_for([&] { return queue->find(batch.id)->waits_for == "budget"; }), "it waits");
    paused = false;
    ends(*queue, batch.id, Status::Completed);

    people = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    batch = create(*queue, place, text);
    sent = 0;
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    check(sent == 0, "people go first");
    people = false;
    ends(*queue, batch.id, Status::Completed);

    gone = true;
    batch = create(*queue, place, text);
    ends(*queue, batch.id, Status::Cancelled);
    check(errors(batch.id).size() == 3 && !queue->find(batch.id)->has_output, "without an owner");
}

/// Two large batches of different owners both go on.
void check_turns() {
    Place place("turns");
    auto queue = place.open();
    std::vector<std::string> order;
    std::string text;
    for (int i = 0; i < 20; ++i) text += line(std::to_string(i));
    const Batch first = create(*queue, place, text, "one");
    const Batch second = create(*queue, place, text, "two");
    queue->start([&](const Batch& batch, const std::string&, const std::function<bool()>&) {
        order.push_back(batch.owner);
        return done();
    }, always, 1);
    ends(*queue, first.id, Status::Completed);
    ends(*queue, second.id, Status::Completed);
    queue->stop();
    bool alternates = order.size() == 40;
    for (size_t i = 1; i < order.size(); ++i) alternates = alternates && order[i] != order[i - 1];
    check(alternates, "they take turns");
}

void check_full_disk() {
#ifndef _WIN32
    Place place("full");
    auto queue = place.open();
    std::atomic<int> sent{0};
    const Batch batch = create(*queue, place, line("a") + line("b"));
    // A folder in its place cannot be written like a file
    const fs::path results = place.folder / "batches" / (batch.id + ".results");
    fs::create_directories(results);
    queue->start([&](const Batch&, const std::string&, const std::function<bool()>&) { ++sent; return done(); }, always, 1);
    check(wait_for([&] { return queue->find(batch.id)->waits_for.find("disk") != std::string::npos; }), "it says why");
    check(sent == 1, "no more requests, whose answers could be lost", std::to_string(sent));
    fs::remove(results);
    check(wait_for([&] { return !queue->find(batch.id)->active(); }, 25), "it goes on by itself", queue->find(batch.id)->waits_for);
    check(queue->find(batch.id)->completed == 2 && sent == 2, "the kept answer is used", std::to_string(sent));
#endif
}

}  // namespace

int main() {
    check_reading();
    check_files();
    check_limits();
    check_answers();
    check_restart();
    check_stopping();
    check_damage();
    check_one_owner();
    check_outage();
    check_shares();
    check_places();
    check_turns();
    check_full_disk();
    if (failures == 0) std::cout << "batches: ok\n";
    return failures == 0 ? 0 : 1;
}
