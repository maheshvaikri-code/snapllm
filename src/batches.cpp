#include "snapllm/batches.h"

#include "snapllm/json_input.h"
#include "snapllm/log_line.h"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <utility>

namespace snapllm::batches {
namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

constexpr int kVersion = 1;            ///< Of the files with information
constexpr int kWithPersonalKey = 2;    ///< Programs that ignore the key would use the rights of its owner
constexpr const char* kInfo = ".info";
constexpr const char* kData = ".data";
constexpr const char* kRequests = ".requests";
constexpr const char* kResults = ".results";
constexpr const char* kFileStart = "file-";
constexpr const char* kBatchStart = "batch_";
constexpr size_t kIdLength = 24;
constexpr size_t kMaxProblems = 20;
constexpr size_t kMaxIdBytes = 512;
constexpr int kMaxAttempts = 3;        ///< While other requests to the model work
constexpr int kMaxAttemptsInAll = 20;
constexpr std::chrono::seconds kLongestPause{300};
constexpr std::chrono::milliseconds kLook{200};  ///< Whether a model is free now
constexpr std::chrono::seconds kDiskWait{5};   ///< Until it is tried again
constexpr size_t kRecordHead = 4;      ///< Its length

std::string new_id(const char* start) { return start + security::generate_api_key().substr(0, kIdLength); }

/// Ids become names of files, so nothing else is accepted.
bool is_id(const std::string& text, const std::string& start) {
    return text.size() == start.size() + kIdLength && text.compare(0, start.size(), start) == 0 &&
           text.find_first_not_of("0123456789abcdef", start.size()) == std::string::npos;
}

std::string dump(const json& content) { return content.dump(-1, ' ', false, json::error_handler_t::replace); }

std::string read_all(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

std::string with_length(const std::string& record) {
    std::string result;
    for (int i = 0; i < 4; ++i) result += static_cast<char>(record.size() >> (8 * i) & 0xFF);
    return result + record;
}

uint32_t length_at(const char* bytes) {
    uint32_t size = 0;
    for (int i = 0; i < 4; ++i) size |= static_cast<uint32_t>(static_cast<unsigned char>(bytes[i])) << (8 * i);
    return size;
}

// A record only opens in its own place, so that nobody can exchange them
std::string context_of(const std::string& id, const char* ending, size_t number) {
    return "batches " + id + ending + " " + std::to_string(number);
}

constexpr const char* kStatusNames[] = {"failed", "in_progress", "finalizing", "completed", "expired", "cancelling", "cancelled"};

json file_info(const File& file) {
    return {{"version", kVersion}, {"owner", file.owner}, {"name", file.name}, {"purpose", file.purpose}, {"bytes", file.bytes},
            {"created_at", file.created_at}, {"expires_at", file.expires_at}};
}

File file_from(const std::string& id, const json& info) {
    return {id, info.at("owner").get<std::string>(), info.at("name").get<std::string>(), info.at("purpose").get<std::string>(),
            info.at("bytes").get<uint64_t>(), info.at("created_at").get<int64_t>(), info.at("expires_at").get<int64_t>()};
}

json batch_info(const Batch& batch) {
    json problems = json::array();
    for (const auto& problem : batch.problems) problems.push_back({{"message", problem.message}, {"line", problem.line}});
    return {{"version", batch.personal_key.empty() ? kVersion : kWithPersonalKey}, {"owner", batch.owner}, {"endpoint", batch.endpoint},
            {"input_file", batch.input_file}, {"output_file", batch.output_file}, {"error_file", batch.error_file},
            {"has_output", batch.has_output}, {"has_errors", batch.has_errors}, {"local_only", batch.local_only}, {"personal_key", batch.personal_key}, {"window", batch.window},
            {"metadata", batch.metadata}, {"problems", std::move(problems)}, {"status", status_name(batch.status)},
            {"created_at", batch.created_at}, {"expires_at", batch.expires_at}, {"finalizing_at", batch.finalizing_at},
            {"cancelling_at", batch.cancelling_at}, {"ended_at", batch.ended_at},
            {"total", batch.total}, {"completed", batch.completed}, {"failed", batch.failed}};
}

Batch batch_from(const std::string& id, const json& info) {
    Batch batch;
    batch.id = id;
    for (const auto& [field, target] : std::initializer_list<std::pair<const char*, std::string*>>{
             {"owner", &batch.owner}, {"endpoint", &batch.endpoint},
             {"input_file", &batch.input_file}, {"output_file", &batch.output_file}, {"error_file", &batch.error_file}, {"window", &batch.window}}) {
        *target = info.at(field).get<std::string>();
    }
    if (!is_id(batch.output_file, kFileStart) || !is_id(batch.error_file, kFileStart)) throw std::runtime_error("wrong file id");
    batch.has_output = info.at("has_output").get<bool>();
    batch.has_errors = info.at("has_errors").get<bool>();
    batch.local_only = info.at("local_only").get<bool>();
    batch.personal_key = info.value("personal_key", std::string());
    batch.metadata = info.at("metadata").get<std::map<std::string, std::string>>();
    for (const auto& problem : info.at("problems")) {
        batch.problems.push_back({problem.at("message").get<std::string>(), problem.at("line").get<size_t>()});
    }
    const std::string status = info.at("status").get<std::string>();
    const auto known = std::find(std::begin(kStatusNames), std::end(kStatusNames), status);
    if (known == std::end(kStatusNames)) throw std::runtime_error("unknown status");
    batch.status = static_cast<Status>(known - std::begin(kStatusNames));
    batch.created_at = info.at("created_at").get<int64_t>();
    batch.expires_at = info.at("expires_at").get<int64_t>();
    batch.finalizing_at = info.at("finalizing_at").get<int64_t>();
    batch.cancelling_at = info.at("cancelling_at").get<int64_t>();
    batch.ended_at = info.at("ended_at").get<int64_t>();
    batch.total = info.at("total").get<size_t>();
    batch.completed = info.at("completed").get<size_t>();
    batch.failed = info.at("failed").get<size_t>();
    return batch;
}

/// A line of the file with results or errors.
std::string result_line(const std::string& custom_id, const json& response, const json& error) {
    return dump({{"id", new_id("batch_req_")}, {"custom_id", custom_id}, {"response", response}, {"error", error}});
}

}  // namespace

const char* status_name(Status status) { return kStatusNames[static_cast<size_t>(status)]; }

std::optional<std::vector<Request>> read_requests(const std::string& text, const std::string& endpoint, std::vector<LineProblem>& problems) {
    std::vector<Request> requests;
    std::set<std::string> ids;
    size_t number = 0;
    size_t at = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;  // Some editors begin a file with this
    while (at < text.size() && problems.size() < kMaxProblems) {
        const size_t end = std::min(text.find('\n', at), text.size());
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        ++number;
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        const auto wrong = [&](const std::string& message) { problems.push_back({message, number}); };
        if (requests.size() >= kMaxRequests) {
            wrong("A batch can have at most " + std::to_string(kMaxRequests) + " requests");
            break;
        }
        if (const auto problem = json_size_problem(line); !problem.empty()) { wrong("It has " + std::string(problem)); continue; }
        const auto item = nlohmann::ordered_json::parse(line, nullptr, false);
        if (!item.is_object()) { wrong("This is not a JSON object"); continue; }
        const auto text_of = [&](const char* field) {
            return item.contains(field) && item[field].is_string() ? item[field].get<std::string>() : std::string();
        };
        Request request;
        request.custom_id = text_of("custom_id");
        if (request.custom_id.empty() || request.custom_id.size() > kMaxIdBytes) { wrong("'custom_id' must be a text with 1 to 512 bytes"); continue; }
        if (!ids.insert(request.custom_id).second) { wrong("Another request has the same 'custom_id'"); continue; }
        if (text_of("method") != "POST") { wrong("'method' must be POST"); continue; }
        if (text_of("url") != endpoint) { wrong("'url' must be the endpoint of the batch, " + endpoint); continue; }
        if (!item.contains("body") || !item["body"].is_object()) { wrong("'body' must be an object"); continue; }
        const auto& body = item["body"];
        if (body.contains("stream") && body["stream"] != false && !body["stream"].is_null()) { wrong("'stream' cannot be used in a batch"); continue; }
        if (body.contains("model") && body["model"].is_string()) request.model = body["model"].get<std::string>();
        request.body = body.dump(-1, ' ', false, nlohmann::ordered_json::error_handler_t::replace);
        requests.push_back(std::move(request));
    }
    if (problems.empty() && requests.empty()) problems.push_back({"The file has no requests", 0});
    if (!problems.empty()) return std::nullopt;
    return requests;
}

// =============================================================================
// Files
// =============================================================================

Queue::Queue(fs::path folder, DocumentKeys& keys, Clock clock)
    : folder_(std::move(folder)), keys_(keys), clock_(clock ? std::move(clock) : [] { return static_cast<int64_t>(std::time(nullptr)); }) {
}

Queue::~Queue() { stop(); }

bool Queue::open() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (ready_) return true;
    }
    std::error_code ignored;
    fs::create_directories(folder_, ignored);
    const auto state = lock_.take(folder_ / ".lock");
    if (state != security::FileLock::State::Taken) {
        const std::string reason = state == security::FileLock::State::Busy
            ? "Another SnapLLM with the same workspace works on the batches" : "The folder for batches cannot be used";
        std::lock_guard<std::mutex> lock(mutex_);
        if (why_not_ != reason) LogLine(std::cerr) << "[Batches] " << reason << ": " << folder_ << std::endl;
        why_not_ = reason;
        return false;
    }
    load();                            // Nobody else looks before `ready_`
    std::lock_guard<std::mutex> lock(mutex_);
    ready_ = true;
    why_not_.clear();
    changed_.notify_all();
    return true;
}

std::string Queue::not_ready() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return why_not_;
}

bool Queue::save_info(const std::string& id, const json& info, std::string& error) const {
    const auto sealed = keys_.seal(dump(info), context_of(id, kInfo, 0), error);
    if (!sealed) return false;
    if (security::write_private_file(path(id, kInfo), *sealed)) return true;
    error = "It could not be saved. Is the disk full?";
    return false;
}

std::optional<json> Queue::read_info(const fs::path& file, const std::string& id) const {
    const auto plain = keys_.open(read_all(file), context_of(id, kInfo, 0));
    if (!plain) return std::nullopt;
    json info = json::parse(*plain, nullptr, false);
    if (!info.is_object()) return std::nullopt;
    const json version = info.value("version", json());
    if (version != json(kVersion) && version != json(kWithPersonalKey)) return std::nullopt;
    return info;
}

bool Queue::save_file(const File& file, const std::string& content, std::string& error) const {
    const auto sealed = keys_.seal(content, context_of(file.id, kData, 0), error);
    if (!sealed) return false;
    if (!security::write_private_file(path(file.id, kData), *sealed)) {
        error = "The file could not be saved. Is the disk full?";
        return false;
    }
    if (save_info(file.id, file_info(file), error)) return true;
    erase_file(file.id);
    return false;
}

bool Queue::save_batch(const Batch& batch, std::string& error) const { return save_info(batch.id, batch_info(batch), error); }

void Queue::erase_file(const std::string& id) const {
    std::error_code ignored;
    for (const char* ending : {kInfo, kData, kRequests, kResults}) fs::remove(path(id, ending), ignored);
}

void Queue::load() {
    std::error_code error;
    std::vector<std::string> left_over;
    std::set<std::string> known;
    std::vector<std::pair<std::string, fs::path>> infos;
    for (const auto& entry : fs::directory_iterator(folder_, error)) {
        const std::string name = entry.path().filename().string();
        const std::string id = name.substr(0, name.find('.'));
        if (!is_id(id, kFileStart) && !is_id(id, kBatchStart)) continue;
        if (name.find(".tmp") != std::string::npos) {  // SnapLLM was stopped while it was written
            std::error_code ignored;
            fs::remove(entry.path(), ignored);
            continue;
        }
        if (entry.path().extension() == kInfo) infos.emplace_back(id, entry.path());
        else left_over.push_back(id);
    }
    for (const auto& [id, file] : infos) {
        known.insert(id);
        try {
            const auto info = read_info(file, id);
            if (!info) throw std::runtime_error("its key is missing, or it was changed");
            if (is_id(id, kFileStart)) {
                files_.emplace(id, file_from(id, *info));
                continue;
            }
            auto work = std::make_shared<Work>();
            work->batch = batch_from(id, *info);
            if (work->batch.active()) resume(*work);
            batches_.emplace(id, std::move(work));
        } catch (const std::exception& e) {
            LogLine(std::cerr) << "[Batches] " << file << " could not be read: " << e.what() << std::endl;
        }
    }
    // SnapLLM was stopped while these were written or deleted
    for (const auto& id : left_over) if (known.count(id) == 0) erase_file(id);
}

bool Queue::is_full(const std::string& owner, uint64_t more, Problem& problem) const {
    size_t count = 0;
    uint64_t bytes = more;
    for (const auto& [id, file] : files_) {
        if (file.owner != owner) continue;
        ++count;
        bytes += file.bytes;
    }
    if (count < kMaxFilesOfOwner && bytes <= kMaxBytesOfOwner) return false;
    problem = {400, "There are too many files. Delete some first: at most " + std::to_string(kMaxFilesOfOwner) + " with 1 GB in all"};
    return true;
}

std::optional<File> Queue::add_file(const std::string& owner, const std::string& name, const std::string& content, Problem& problem) {
    File file{new_id(kFileStart), owner, name, "batch", content.size(), now(), now() + kKeepSeconds};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!ready_) problem = {503, why_not_};
        if (!ready_ || is_full(owner, content.size(), problem)) return std::nullopt;
    }
    std::string error;
    if (!save_file(file, content, error)) {
        problem = {507, error};
        return std::nullopt;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (is_full(owner, content.size(), problem)) {  // Others were faster
        erase_file(file.id);
        return std::nullopt;
    }
    files_.emplace(file.id, file);
    return file;
}

std::vector<File> Queue::files(const std::string& owner) const {
    std::vector<File> result;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& [id, file] : files_) if (file.owner == owner && file.expires_at > now()) result.push_back(file);
    }
    std::stable_sort(result.begin(), result.end(), [](const File& a, const File& b) { return a.created_at > b.created_at; });
    return result;
}

std::optional<File> Queue::file(const std::string& owner, const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = files_.find(id);
    if (found == files_.end() || found->second.owner != owner || found->second.expires_at <= now()) return std::nullopt;
    return found->second;
}

std::optional<std::string> Queue::content(const std::string& owner, const std::string& id) const {
    if (!file(owner, id)) return std::nullopt;
    return keys_.open(read_all(path(id, kData)), context_of(id, kData, 0));
}

bool Queue::remove_file(const std::string& owner, const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = files_.find(id);
    if (found == files_.end() || found->second.owner != owner) return false;
    files_.erase(found);
    erase_file(id);
    return true;
}

// =============================================================================
// Batches
// =============================================================================

std::string Queue::read_record(const std::string& id, const char* ending, Place place, size_t number) const {
    std::ifstream input(path(id, ending), std::ios::binary);
    input.seekg(static_cast<std::streamoff>(place.offset));
    std::string sealed(place.size, '\0');
    if (!input.read(sealed.data(), static_cast<std::streamsize>(sealed.size()))) throw std::runtime_error("The batch could not be read");
    auto plain = keys_.open(sealed, context_of(id, ending, number));
    if (!plain) throw std::runtime_error("The batch was changed");
    return std::move(*plain);
}

std::optional<Batch> Queue::create(Batch batch, Problem& problem) {
    const auto refused = [&] {
        if (!ready_) {
            problem = {503, why_not_};
            return true;
        }
        const auto count = std::count_if(batches_.begin(), batches_.end(), [&](const auto& one) {
            return one.second->batch.owner == batch.owner && one.second->batch.active();
        });
        if (static_cast<size_t>(count) < kMaxActiveOfOwner) return is_full(batch.owner, 0, problem);  // Its results need room
        problem = {429, "At most " + std::to_string(kMaxActiveOfOwner) + " batches can be in progress. Wait for one to finish"};
        return true;
    };
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (refused()) return std::nullopt;
    }
    const auto text = content(batch.owner, batch.input_file);
    if (!text) {
        problem = {404, "The input file was not found"};
        return std::nullopt;
    }
    std::string error;
    const auto not_saved = [&] {
        erase_file(batch.id);
        problem = {507, error};
        return std::nullopt;
    };
    batch.id = new_id(kBatchStart);
    batch.output_file = new_id(kFileStart);
    batch.error_file = new_id(kFileStart);
    batch.created_at = now();
    auto work = std::make_shared<Work>();
    const auto requests = read_requests(*text, batch.endpoint, batch.problems);
    if (requests) {
        batch.status = Status::InProgress;
        batch.total = requests->size();
        std::string records;
        std::map<std::string, uint32_t> model_numbers;
        for (size_t i = 0; i < requests->size(); ++i) {
            const Request& request = (*requests)[i];
            const auto sealed = keys_.seal(dump({{"custom_id", request.custom_id}, {"model", request.model}, {"body", request.body}}),
                                           context_of(batch.id, kRequests, i), error);
            if (!sealed) return not_saved();
            work->requests.push_back({records.size() + kRecordHead, static_cast<uint32_t>(sealed->size())});
            records += with_length(*sealed);
            const auto known = model_numbers.emplace(request.model, static_cast<uint32_t>(work->models.size()));
            if (known.second) work->models.push_back({request.model, {}, {}, {}, 0, 0, false});
            work->model_of.push_back(known.first->second);
            work->models[known.first->second].waiting.push_back(static_cast<uint32_t>(i));
        }
        if (!security::write_private_file(path(batch.id, kRequests), records)) {
            error = "The batch could not be saved. Is the disk full?";
            return not_saved();
        }
    } else {
        batch.status = Status::Failed;
        batch.ended_at = now();
    }
    if (!save_batch(batch, error)) return not_saved();
    work->batch = batch;
    std::lock_guard<std::mutex> lock(mutex_);
    if (refused()) {                   // Others were faster
        erase_file(batch.id);
        return std::nullopt;
    }
    size_t count = 1;
    auto oldest = batches_.end();
    for (auto it = batches_.begin(); it != batches_.end(); ++it) {
        const Batch& other = it->second->batch;
        if (other.owner != batch.owner) continue;
        ++count;
        if (!other.active() && (oldest == batches_.end() || other.ended_at < oldest->second->batch.ended_at)) oldest = it;
    }
    if (count > kMaxBatchesOfOwner && oldest != batches_.end()) {
        erase_file(oldest->first);
        batches_.erase(oldest);
    }
    batches_.emplace(batch.id, std::move(work));
    changed_.notify_all();
    return batch;
}

/// Finds the records of a batch that was not finished, and what is still to do. After a power cut or
/// an error of the disk some cannot be read. The others still count.
void Queue::resume(Work& work) const {
    const Batch& batch = work.batch;
    const auto places = [&](const char* ending, uint64_t& end) {
        std::vector<Place> found;
        std::error_code error;
        const auto size = fs::file_size(path(batch.id, ending), error);
        std::ifstream input(path(batch.id, ending), std::ios::binary);
        end = 0;
        char head[kRecordHead];
        while (!error && end + kRecordHead <= size && input.read(head, kRecordHead)) {
            const uint32_t length = length_at(head);
            if (length > size - end - kRecordHead) break;  // It was being written
            found.push_back({end + kRecordHead, length});
            end += kRecordHead + length;
            input.seekg(static_cast<std::streamoff>(end));
        }
        return found;
    };
    const auto read = [&](const char* ending, Place place, size_t number) {
        try {
            return json::parse(read_record(batch.id, ending, place, number));
        } catch (const std::exception&) {
            return json();
        }
    };
    uint64_t end = 0;
    work.requests = places(kRequests, end);
    work.requests.resize(batch.total);
    const auto results = places(kResults, work.results_end);
    std::error_code error;             // Without the part that was being written, new ones can follow
    if (const auto size = fs::file_size(path(batch.id, kResults), error); !error && size > work.results_end) {
        fs::resize_file(path(batch.id, kResults), work.results_end);
    }
    work.records = results.size();
    std::vector<bool> done(batch.total, false);
    work.batch.completed = work.batch.failed = 0;
    size_t unreadable = 0;
    for (size_t i = 0; i < results.size(); ++i) {
        const json item = read(kResults, results[i], i);
        if (!item.is_object()) {
            ++unreadable;
            continue;
        }
        const auto request = item.at("request").get<uint32_t>();
        const bool good = item.at("good").get<bool>();
        if (request >= batch.total || done[request]) continue;
        done[request] = true;
        work.results.push_back({request, good, results[i], i});
        work.result_bytes += results[i].size;
        ++(good ? work.batch.completed : work.batch.failed);
    }
    std::map<std::string, uint32_t> model_numbers;
    for (uint32_t i = 0; i < batch.total; ++i) {
        std::string name;
        if (!done[i]) {
            const json item = read(kRequests, work.requests[i], i);
            if (item.is_object()) name = item.at("model").get<std::string>();
            else ++unreadable;
        }
        const auto known = model_numbers.emplace(name, static_cast<uint32_t>(work.models.size()));
        if (known.second) work.models.push_back({name, {}, {}, {}, 0, 0, false});
        work.model_of.push_back(known.first->second);
        if (!done[i]) work.models[known.first->second].waiting.push_back(i);
    }
    if (unreadable > 0) {
        LogLine(std::cerr) << "[Batches] " << unreadable << " records of " << batch.id << " cannot be read. Lost answers are asked for again" << std::endl;
    }
}

std::vector<Batch> Queue::list(const std::string& owner) const {
    std::vector<Batch> result;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& [id, work] : batches_) if (owner.empty() || work->batch.owner == owner) result.push_back(work->batch);
    }
    std::stable_sort(result.begin(), result.end(), [](const Batch& a, const Batch& b) { return a.created_at > b.created_at; });
    return result;
}

std::optional<Batch> Queue::find(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = batches_.find(id);
    if (found == batches_.end()) return std::nullopt;
    return found->second->batch;
}

bool Queue::cancel(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = batches_.find(id);
    if (found == batches_.end()) return false;
    Batch& batch = found->second->batch;
    if (batch.status == Status::Cancelling) return true;
    if (batch.status != Status::InProgress || found->second->closing) return false;
    batch.status = Status::Cancelling;
    batch.cancelling_at = now();
    batch.waits_for.clear();
    std::string error;
    if (!save_batch(batch, error)) LogLine(std::cerr) << "[Batches] " << error << std::endl;  // It still ends now
    changed_.notify_all();
    return true;
}

bool Queue::remove(const std::string& owner, const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = batches_.find(id);
    if (found == batches_.end() || found->second->batch.owner != owner || found->second->batch.active()) return false;
    const Batch batch = found->second->batch;
    batches_.erase(found);
    const auto erase = [&](const std::string& file) {
        const auto known = files_.find(file);
        if (known == files_.end() || known->second.owner != owner) return;
        files_.erase(known);
        erase_file(file);
    };
    erase(batch.output_file);
    erase(batch.error_file);
    if (std::none_of(batches_.begin(), batches_.end(), [&](const auto& one) { return one.second->batch.input_file == batch.input_file; })) {
        erase(batch.input_file);
    }
    erase_file(id);
    return true;
}

// =============================================================================
// Work
// =============================================================================

bool Queue::save_result(Work& work, Work::Result result, const std::string& line) {
    std::string error;
    const auto sealed = keys_.seal(dump({{"request", result.request}, {"good", result.good}, {"line", line}}),
                                   context_of(work.batch.id, kResults, work.records), error);
    if (!sealed) return false;
    if (!security::append_private_file(path(work.batch.id, kResults), with_length(*sealed))) {
        std::error_code ignored;       // A part of it may be there
        fs::resize_file(path(work.batch.id, kResults), work.results_end, ignored);
        return false;
    }
    result.number = work.records++;
    result.place = {work.results_end + kRecordHead, static_cast<uint32_t>(sealed->size())};
    work.results_end += kRecordHead + sealed->size();
    work.result_bytes += sealed->size();
    work.results.push_back(result);
    return true;
}

void Queue::add_result(Work& work, uint32_t request, bool good, const std::string& line) {
    ++(good ? work.batch.completed : work.batch.failed);
    if (work.unsaved.empty() && save_result(work, {request, good, {}, 0}, line)) return;
    work.unsaved.push_back({{request, good, {}, 0}, line});  // It may have cost money, so it is not thrown away
    work.reason = "The results cannot be saved. Is the disk full?";
    work.from = Steady::now() + kDiskWait;
}

bool Queue::needs_closing(const Work& work) const {
    if (work.closing || work.running > 0 || !work.batch.active() || Steady::now() < work.close_from) return false;
    if (work.batch.status != Status::InProgress || now() >= work.batch.expires_at) return true;
    return std::all_of(work.models.begin(), work.models.end(), [](const auto& model) { return model.waiting.empty(); });
}

bool Queue::begin_next(WorkPtr& work, uint32_t& request) {
    if (batches_.empty()) return false;
    const auto time = Steady::now();
    // Batches take turns, and the one with the fewest requests at work comes first. So neither a
    // large one nor one with a slow model holds up the others
    WorkPtr best;
    std::string best_id;
    size_t best_model = 0;
    auto next = batches_.upper_bound(last_);
    for (size_t i = 0; i < batches_.size(); ++i, ++next) {
        if (next == batches_.end()) next = batches_.begin();
        Work& one = *next->second;
        if (one.batch.status != Status::InProgress || time < one.from || now() >= one.batch.expires_at) continue;
        while (!one.unsaved.empty() && save_result(one, one.unsaved.front().first, one.unsaved.front().second)) one.unsaved.erase(one.unsaved.begin());
        if (!one.unsaved.empty()) {
            one.from = time + kDiskWait;
            continue;
        }
        one.batch.waits_for.clear();
        for (size_t number = 0; number < one.models.size(); ++number) {
            const auto& model = one.models[number];
            if (model.waiting.empty()) continue;
            if (time < model.from) {
                one.batch.waits_for = model.reason;
                continue;
            }
            if (!best || one.running < best->running) {
                best = next->second;
                best_id = next->first;
                best_model = number;
            }
            break;
        }
    }
    if (!best) return false;
    auto& waiting = best->models[best_model].waiting;
    request = waiting.front();
    waiting.pop_front();
    ++best->running;
    last_ = best_id;
    work = std::move(best);
    return true;
}

void Queue::put_back(Work& work, uint32_t request, bool to_the_end) {
    auto& waiting = work.models[work.model_of[request]].waiting;
    if (to_the_end) waiting.push_back(request);
    else waiting.push_front(request);
}

/// While a server is down nothing works, and that must not cost any request its attempts. If others
/// with the same model are answered, it is because of this one.
bool Queue::gives_up(Work& work, uint32_t request) {
    const auto& model = work.models[work.model_of[request]];
    auto& tried = work.attempts[request];
    if (tried.all == 0 || model.answered > tried.answered) ++tried.alone;
    tried.answered = model.answered;
    return ++tried.all >= kMaxAttemptsInAll || tried.alone >= kMaxAttempts;
}

void Queue::close(const WorkPtr& work, std::unique_lock<std::mutex>& lock) {
    Work& one = *work;
    one.closing = true;
    if (one.batch.status == Status::InProgress && now() < one.batch.expires_at) {
        one.batch.status = Status::Finalizing;
        one.batch.finalizing_at = now();
    }
    // Nobody else changes these while it is closed
    Batch batch = one.batch;
    const bool cancelled = batch.status == Status::Cancelling;
    const bool finished = batch.status == Status::Finalizing;
    lock.unlock();

    std::string error;
    File output{batch.output_file, batch.owner, batch.id + "_output.jsonl", "batch_output", 0, now(), now() + kKeepSeconds};
    File problems{batch.error_file, batch.owner, batch.id + "_errors.jsonl", "batch_output", 0, now(), now() + kKeepSeconds};
    bool saved = false;
    try {
        while (!one.unsaved.empty()) {
            if (!save_result(one, one.unsaved.front().first, one.unsaved.front().second)) throw std::runtime_error("The results cannot be saved. Is the disk full?");
            one.unsaved.erase(one.unsaved.begin());
        }
        // In the order of the input file
        std::vector<int64_t> result_of(batch.total, -1);
        for (size_t i = 0; i < one.results.size(); ++i) result_of[one.results[i].request] = static_cast<int64_t>(i);
        std::string good, bad;
        size_t left_out = 0;
        for (uint32_t i = 0; i < batch.total; ++i) {
            if (result_of[i] >= 0) {
                const auto number = static_cast<size_t>(result_of[i]);
                const auto& result = one.results[number];
                std::string line;
                try {
                    line = json::parse(read_record(batch.id, kResults, result.place, result.number)).at("line").get<std::string>();
                } catch (const std::exception&) {
                    line = result_line("", nullptr, {{"code", "server_error"}, {"message", "The saved answer of request " + std::to_string(i + 1) + " cannot be read"}});
                    if (result.good) {
                        --batch.completed;
                        ++batch.failed;
                    }
                    bad += line + "\n";
                    continue;
                }
                (result.good ? good : bad) += line + "\n";
                continue;
            }
            ++left_out;
            std::string id;
            try {
                id = json::parse(read_record(batch.id, kRequests, one.requests[i], i)).at("custom_id").get<std::string>();
            } catch (const std::exception&) {}  // The error still counts
            bad += result_line(id, nullptr, cancelled ? json{{"code", "batch_cancelled"}, {"message", "The batch was cancelled before this request was sent"}}
                                                      : json{{"code", "batch_expired"}, {"message", "This request was not answered in time"}}) + "\n";
        }
        batch.failed += left_out;
        batch.has_output = !good.empty();
        batch.has_errors = !bad.empty();
        output.bytes = good.size();
        problems.bytes = bad.size();
        batch.status = finished ? Status::Completed : cancelled ? Status::Cancelled : Status::Expired;
        batch.ended_at = now();
        batch.waits_for.clear();
        saved = (!batch.has_output || save_file(output, good, error)) && (!batch.has_errors || save_file(problems, bad, error)) && save_batch(batch, error);
    } catch (const std::exception& e) {
        error = e.what();
    }
    if (saved) {
        std::error_code ignored;       // Everything is in the two files now
        fs::remove(path(batch.id, kRequests), ignored);
        fs::remove(path(batch.id, kResults), ignored);
    }

    lock.lock();
    one.closing = false;
    if (!saved) {
        LogLine(std::cerr) << "[Batches] " << batch.id << " could not be finished: " << error << std::endl;
        one.batch.waits_for = error;
        one.close_from = Steady::now() + std::chrono::seconds(30);
        return;
    }
    if (batch.has_output) files_[output.id] = output;
    if (batch.has_errors) files_[problems.id] = problems;
    one = Work{};
    one.batch = std::move(batch);
}

void Queue::clean_up() {
    if (now() - cleaned_at_ < 600 && now() >= cleaned_at_) return;
    cleaned_at_ = now();
    for (auto it = files_.begin(); it != files_.end();) {
        if (it->second.expires_at > now()) { ++it; continue; }
        erase_file(it->first);
        it = files_.erase(it);
    }
    for (auto it = batches_.begin(); it != batches_.end();) {
        const Batch& batch = it->second->batch;
        if (batch.active() || batch.ended_at + kKeepSeconds > now()) { ++it; continue; }
        erase_file(it->first);
        it = batches_.erase(it);
    }
}

void Queue::work_loop(size_t number) {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_ && !ready_) {
        if (number == 0) {
            lock.unlock();
            open();
            lock.lock();
        }
        if (!ready_ && !stopping_) changed_.wait_for(lock, std::chrono::seconds(1));
    }
    while (!stopping_) {
        clean_up();
        const auto ready = std::find_if(batches_.begin(), batches_.end(), [&](const auto& one) { return needs_closing(*one.second); });
        if (ready != batches_.end()) {
            const WorkPtr work = ready->second;
            close(work, lock);
            continue;
        }
        const bool busy = std::any_of(batches_.begin(), batches_.end(), [](const auto& one) { return one.second->batch.active(); });
        if (!busy) {
            changed_.wait_for(lock, std::chrono::minutes(10));
            continue;
        }
        WorkPtr work;
        uint32_t request = 0;
        if (number >= parallel_ || !begin_next(work, request)) {
            changed_.wait_for(lock, kLook);
            continue;
        }
        const Batch batch = work->batch;
        const Place place = work->requests[request];
        const bool too_long = work->result_bytes > kMaxResultBytes;
        const std::string name = work->models[work->model_of[request]].name;
        lock.unlock();                 // It may ask others
        if (!may_begin_(batch, name)) {
            lock.lock();
            --work->running;
            put_back(*work, request);
            const size_t number_of_model = work->model_of[request];
            auto& model = work->models[number_of_model];
            model.from = Steady::now() + kLook;
            model.reason.clear();
            if (!std::exchange(model.refused, true)) refused_.emplace_back(work, number_of_model);
            continue;
        }
        lock.lock();
        ++running_;
        lock.unlock();

        Answer answer;
        std::string custom_id;
        json response;
        json problem;
        try {
            const json item = json::parse(read_record(batch.id, kRequests, place, request));
            custom_id = item.at("custom_id").get<std::string>();
            if (too_long) {
                problem = {{"code", "output_too_long"}, {"message", "The answers of this batch are too long together. Use several batches"}};
            } else {
                answer = run_(batch, item.at("body").get_ref<const std::string&>(), [this, &work] {
                    std::lock_guard<std::mutex> guard(mutex_);
                    return !stopping_ && work->batch.status == Status::InProgress && now() < work->batch.expires_at;
                });
            }
        } catch (const std::exception& e) {
            LogLine(std::cerr) << "[Batches] A request of " << batch.id << " failed: " << e.what() << std::endl;
            answer = {};
            problem = {{"code", "server_error"}, {"message", "The request could not be processed"}};
        }

        lock.lock();
        --work->running;
        --running_;
        for (const auto& [other, number_of_model] : std::exchange(refused_, {})) {
            if (number_of_model >= other->models.size()) continue;  // The batch has ended
            other->models[number_of_model].refused = false;
            other->models[number_of_model].from = {};
        }
        auto& model = work->models[work->model_of[request]];
        auto kind = answer.kind;
        if (kind == Answer::Kind::Again && gives_up(*work, request)) kind = Answer::Kind::Done;
        switch (kind) {
        case Answer::Kind::Done: {
            const bool good = problem.is_null() && answer.status >= 200 && answer.status < 300;
            if (problem.is_null()) {
                json body = json::parse(answer.body, nullptr, false);
                response = {{"status_code", answer.status}, {"request_id", answer.request_id}, {"body", body.is_discarded() ? json(answer.body) : std::move(body)}};
            }
            work->attempts.erase(request);
            if (answer.status < 500) {
                ++model.answered;
                model.failed_in_row = 0;
            }
            add_result(*work, request, good, result_line(custom_id, response, problem));
            break;
        }
        case Answer::Kind::ModelMissing:
            put_back(*work, request);
            model.from = Steady::now() + answer.wait;
            model.reason = answer.reason;
            break;
        case Answer::Kind::Again:
            put_back(*work, request, true);
            model.from = Steady::now() + std::min(answer.wait * (1 << std::min<size_t>(model.failed_in_row++, 5)), kLongestPause);
            model.reason = answer.reason;
            break;
        case Answer::Kind::Wait:
            put_back(*work, request);
            work->from = Steady::now() + answer.wait;
            work->batch.waits_for = answer.reason;
            break;
        case Answer::Kind::OwnerGone:
            put_back(*work, request);
            if (work->batch.status == Status::InProgress) {
                work->batch.status = Status::Cancelling;
                work->batch.cancelling_at = now();
            }
            break;
        case Answer::Kind::Stopped:
            put_back(*work, request);
            break;
        }
        if (!work->reason.empty() && !work->unsaved.empty()) work->batch.waits_for = work->reason;
        changed_.notify_one();
    }
}

void Queue::start(Run run, MayBegin may_begin, size_t parallel) {
    std::lock_guard<std::mutex> lock(mutex_);
    run_ = std::move(run);
    may_begin_ = std::move(may_begin);
    stopping_ = false;
    parallel_ = std::max<size_t>(parallel, 1);
    while (threads_.size() < parallel_) threads_.emplace_back(&Queue::work_loop, this, threads_.size());
}

void Queue::set_parallel(size_t requests) {
    std::lock_guard<std::mutex> lock(mutex_);
    parallel_ = std::max<size_t>(requests, 1);
    if (!run_ || stopping_) return;
    while (threads_.size() < parallel_) threads_.emplace_back(&Queue::work_loop, this, threads_.size());
    changed_.notify_all();
}

void Queue::cancel_running() {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
    changed_.notify_all();
}

void Queue::stop(const std::function<void()>& hurry) {
    cancel_running();
    if (hurry) {
        std::unique_lock<std::mutex> lock(mutex_);
        while (running_ > 0) {
            lock.unlock();
            hurry();
            lock.lock();
            changed_.wait_for(lock, std::chrono::milliseconds(20));
        }
    }
    std::vector<std::thread> threads;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        threads.swap(threads_);
    }
    for (auto& thread : threads) thread.join();
}

}  // namespace snapllm::batches
