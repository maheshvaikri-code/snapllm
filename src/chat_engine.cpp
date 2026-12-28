#include "snapllm/chat_engine.h"
#include "snapllm/log_line.h"

#include "snapllm/draft.h"

#include "llama.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace snapllm {
namespace {

using Clock = std::chrono::steady_clock;

/// How long reading a prompt may hold up the chats that are being written.
constexpr double kReadingStepMs = 200.0;

/// The start of a reply is part of its prompt, and may look different in later prompts.
constexpr size_t kChangedEnd = 4;

/// Fewer tokens are read again faster than a bookmark is worth.
constexpr size_t kWorthBookmark = 64;
/// Texts with a gap that an API key keeps in memory, besides the one it goes on with.
constexpr size_t kOtherGaps = 1;

/// The beginning that chats have in common, and the last two prompts.
constexpr size_t kBookmarks = 3;

/// Guessed tokens in one step, of all chats together.
constexpr size_t kDraftedTokens = 32;

/// The same for one chat with a model that needs memory for every token it can take back.
/// More is a little faster, but 8 tokens already take 100 MB with Qwen3.5-0.8B.
constexpr uint32_t kTakenBack = 8;

double elapsed_ms(Clock::time_point since) {
    return std::chrono::duration<double, std::milli>(Clock::now() - since).count();
}

struct SamplerDeleter {
    void operator()(llama_sampler* sampler) const { llama_sampler_free(sampler); }
};
using Sampler = std::unique_ptr<llama_sampler, SamplerDeleter>;

Sampler make_sampler(const llama_vocab* vocab, const ChatOptions& options) {
    Sampler sampler(llama_sampler_chain_init(llama_sampler_chain_default_params()));
    llama_sampler_chain_add(sampler.get(), llama_sampler_init_penalties(
        llama_vocab_n_tokens(vocab), options.max_tokens, options.repeat_penalty, 0.0f, 0.0f));
    llama_sampler_chain_add(sampler.get(), llama_sampler_init_top_k(options.top_k));
    llama_sampler_chain_add(sampler.get(), llama_sampler_init_top_p(options.top_p, 1));
    llama_sampler_chain_add(sampler.get(), llama_sampler_init_min_p(0.05f, 1));
    llama_sampler_chain_add(sampler.get(), llama_sampler_init_temp(options.temperature));
    llama_sampler_chain_add(sampler.get(), llama_sampler_init_dist(0));
    return sampler;
}

/// Null if llama.cpp does not accept the grammar.
Sampler make_grammar(const llama_vocab* vocab, const std::string& grammar) {
    try {
        return Sampler(llama_sampler_init_grammar(vocab, grammar.c_str(), "root"));
    } catch (const std::exception& error) {
        LogLine(std::cerr) << "[Chat] Grammar: " << error.what() << std::endl;
        return nullptr;
    }
}

/// The next token that fits the grammar, or -1 if there is none.
int32_t sample_with_grammar(llama_sampler* sampler, llama_sampler* grammar, llama_context* context,
                            int32_t output) {
    const llama_vocab* vocab = llama_model_get_vocab(llama_get_model(context));
    const float* logits = llama_get_logits_ith(context, output);
    if (!logits) return -1;
    const auto fits = [](const llama_token_data& entry) { return !std::isinf(entry.logit) && !std::isnan(entry.logit); };
    const auto choose = [&](std::vector<llama_token_data>& entries) {
        llama_token_data_array array = {entries.data(), entries.size(), -1, false};
        llama_sampler_apply(sampler, &array);
        return array.selected < 0 ? -1 : array.data[array.selected].id;
    };
    // Checking every token takes long, and most of the time the model's own choice fits
    for (const bool only_fitting : {false, true}) {
        std::vector<llama_token_data> entries(static_cast<size_t>(llama_vocab_n_tokens(vocab)));
        for (size_t i = 0; i < entries.size(); ++i) entries[i] = {static_cast<llama_token>(i), logits[i], 0.0f};
        if (only_fitting) {
            llama_token_data_array array = {entries.data(), entries.size(), -1, false};
            llama_sampler_apply(grammar, &array);
            entries.erase(std::remove_if(entries.begin(), entries.end(),
                                         [&](const auto& entry) { return !fits(entry); }), entries.end());
            if (entries.empty()) return -1;
        }
        const int32_t token = choose(entries);
        if (token < 0) return -1;
        llama_token_data single = {token, 1.0f, 0.0f};
        llama_token_data_array array = {&single, 1, -1, false};
        llama_sampler_apply(grammar, &array);
        if (!fits(single)) continue;
        llama_sampler_accept(sampler, token);
        if (!llama_vocab_is_eog(vocab, token)) llama_sampler_accept(grammar, token);
        return token;
    }
    return -1;
}

/// Tokens of several conversations that are computed in one step.
class Batch {
public:
    explicit Batch(llama_context* context) : data_(llama_batch_ext_init(context)) {}
    ~Batch() { llama_batch_ext_free(data_); }
    Batch(const Batch&) = delete;
    Batch& operator=(const Batch&) = delete;

    /// Returns the position in the batch.
    int32_t add(int32_t token, size_t position, int32_t sequence, bool output) {
        const int32_t index = llama_batch_ext_add_token(data_, sequence, token);
        if (index < 0) throw std::runtime_error("A token could not be added to a batch");
        const auto pos = static_cast<llama_pos>(position);
        llama_batch_ext_set_pos(data_, index, &pos);
        llama_batch_ext_set_output_logits(data_, index, output);
        return index;
    }
    int32_t compute(llama_context* context) {
        return llama_process(context, LLAMA_PROCESS_TYPE_DECODE, data_);
    }

private:
    llama_batch_ext* data_;
};

}  // namespace

struct ChatEngine::Job {
    // Set by the caller
    const std::vector<int32_t>& prompt;
    const ChatOptions& options;

    // Used by the engine's thread only
    Conversation* conversation = nullptr;
    Sampler sampler;
    Sampler grammar;
    int32_t next_token = -1;       ///< Written, but not computed yet
    Drafter drafter;
    int written = 0;
    std::vector<size_t> bookmarks; ///< Where to set them while the prompt is read, in order
    Clock::time_point started;

    // Shared; protected by the mutex
    std::deque<std::pair<int32_t, std::string>> pieces;
    size_t reused = 0;
    double prefill_ms = 0.0;
    Clock::time_point writing_since;
    bool cancelled = false;
    bool hit_length_limit = false;
    bool done = false;
    std::string error;
    std::condition_variable changed;

    Job(const std::vector<int32_t>& prompt_, const ChatOptions& options_)
        : prompt(prompt_), options(options_) {}
    bool reading() const { return next_token < 0; }
};

/// What one computation adds to a conversation.
struct ChatEngine::Step {
    Job* job;
    size_t prompt_tokens;          ///< 0 if it adds the token written last
    int32_t output;                ///< Position in the batch, or -1. Those of the draft follow
    std::vector<int32_t> draft;    ///< Guesses of what comes after the token written last
    std::vector<std::pair<int32_t, std::string>> written;  ///< The new tokens
    bool stuck = false;            ///< No token fits after them
};

uint32_t tokens_to_take_back(const llama_model* model) {
    // Part of the memory of these models is one state for the whole conversation. llama.cpp can
    // go back a few tokens by keeping their input and reading the right ones again. For other
    // models of this kind it copies the state for every token, which takes far too much memory.
    char architecture[64] = {};
    llama_model_meta_val_str(model, "general.architecture", architecture, sizeof(architecture));
    for (const char* supported : {"qwen35", "qwen35moe", "qwen4exp"}) {
        if (std::strcmp(architecture, supported) == 0) return kTakenBack;
    }
    return 0;
}

namespace {

bool keeps_one_state(const llama_model* model) {
    return llama_model_is_recurrent(model) || llama_model_is_hybrid(model);
}

}  // namespace

ChatEngine::ChatEngine(llama_context* context, std::shared_ptr<void> lease, size_t conversation_size)
    : context_(context), lease_(std::move(lease)),
      conversation_size_(std::min<size_t>(conversation_size, llama_n_ctx(context))),
      memory_(llama_n_ctx(context)), max_conversations_(llama_n_seq_max(context)),
      divisible_(!keeps_one_state(llama_get_model(context))),
      longest_draft_(divisible_ ? kDraftedTokens : llama_n_rs_seq(context)),
      thread_([this] { work(); }) {}

ChatEngine::~ChatEngine() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    work_.notify_all();
    thread_.join();
    llama_free(context_);          // Before the lease ends
}

const llama_model* ChatEngine::model() const { return llama_get_model(context_); }

bool ChatEngine::broken() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return broken_;
}

std::vector<ChatSessionInfo> ChatEngine::conversations(const std::string& model_name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ChatSessionInfo> infos;
    for (const auto& conversation : conversations_) {
        if (!conversation.keep) continue;
        infos.push_back({model_name, conversation.tokens.size(), conversation_size_, conversation.busy});
    }
    return infos;
}

// =============================================================================
// Called by the requests
// =============================================================================

void ChatEngine::run(const std::vector<int32_t>& prompt, const ChatOptions& options,
                     const Callback& callback, ChatStats& stats) {
    stats.prompt_tokens = prompt.size();
    const auto job = std::make_shared<Job>(prompt, options);
    if (!options.grammar.empty() && options.max_tokens > 0) {
        job->grammar = make_grammar(llama_model_get_vocab(model()), options.grammar);
        if (!job->grammar) {
            stats.error = "The JSON schema cannot be used. Make it simpler";
            return;
        }
    }
    std::unique_lock<std::mutex> lock(mutex_);
    if (broken_) {
        stats.error = "The model stopped unexpectedly";
        stats.error_status = 500;
        return;
    }
    waiting_.push_back(job);
    work_.notify_all();

    // The engine uses the prompt and the options until the job is done
    const auto wait_for_end = [&] {
        job->cancelled = true;
        work_.notify_all();
        job->changed.wait(lock, [&] { return job->done; });
    };
    bool stopped = false;
    while (!stopped) {
        job->changed.wait(lock, [&] { return !job->pieces.empty() || job->done; });
        stats.reused_tokens = job->reused;
        stats.prefill_ms = job->prefill_ms;
        if (job->pieces.empty()) break;
        const auto pieces = std::exchange(job->pieces, {});
        lock.unlock();
        try {
            for (const auto& [token, text] : pieces) {
                stats.raw_reply += text;
                ++stats.generated_tokens;
                if (!callback(text, token, false)) {
                    stopped = true;
                    break;
                }
            }
        } catch (...) {
            lock.lock();
            wait_for_end();
            throw;
        }
        lock.lock();
    }
    if (stopped) wait_for_end();
    stats.generation_ms = stats.generated_tokens > 0 ? elapsed_ms(job->writing_since) : 0.0;
    stats.hit_length_limit = !stopped && job->hit_length_limit;
    if (!stopped && !job->error.empty()) {
        stats.error = job->error;
        stats.error_status = 500;
    }
}

void ChatEngine::forget(const std::string& owner, const std::vector<int32_t>& prompt) {
    // Only marked here, because the context belongs to the engine's thread. It counts
    // as the oldest one from now on.
    std::lock_guard<std::mutex> lock(mutex_);
    Conversation* best = nullptr;
    size_t most = 0;
    for (auto& conversation : conversations_) {
        if (conversation.busy || conversation.owner != owner) continue;
        const size_t shared = shared_tokens(conversation, prompt);
        if (shared > most) {
            best = &conversation;
            most = shared;
        }
    }
    if (best) best->used = 0;
}

// =============================================================================
// The engine's thread
// =============================================================================

void ChatEngine::work() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (true) {
        work_.wait(lock, [this] { return stop_ || !waiting_.empty() || !running_.empty(); });
        if (stop_ && waiting_.empty() && running_.empty()) return;
        try {
            for (size_t i = running_.size(); i-- > 0;) {
                if (running_[i]->cancelled) finish(*running_[i]);
            }
            start_waiting_jobs();
            if (!running_.empty()) compute(lock);
        } catch (const std::exception& error) {
            if (!lock.owns_lock()) lock.lock();
            LogLine(std::cerr) << "[Chat] " << error.what() << std::endl;
            fail("The model stopped unexpectedly");
        }
    }
}

size_t ChatEngine::shared_tokens(const Conversation& conversation,
                                 const std::vector<int32_t>& prompt) const {
    // The last token is always read again: its output starts the reply
    return std::min(chat::common_prefix(conversation.tokens, prompt), prompt.size() - 1);
}

size_t ChatEngine::memory_in_use() const {
    size_t tokens = 0;
    for (const auto& conversation : conversations_) {
        tokens += conversation.busy ? conversation.reserved : conversation.tokens.size();
    }
    return tokens;
}

void ChatEngine::erase(Conversation& conversation) {
    while (!conversation.bookmarks.empty()) remove_bookmark(conversation, conversation.bookmarks.size() - 1);
    llama_memory_seq_rm(llama_get_memory(context_), conversation.sequence, -1, -1);
    conversations_.remove_if([&](const Conversation& entry) { return &entry == &conversation; });
}

bool ChatEngine::drop_oldest(const Conversation* except) {
    Conversation* oldest = nullptr;
    for (auto& conversation : conversations_) {
        if (conversation.busy || &conversation == except) continue;
        if (!oldest || conversation.used < oldest->used) oldest = &conversation;
    }
    if (!oldest) return false;
    erase(*oldest);
    return true;
}

void ChatEngine::start_waiting_jobs() {
    while (!waiting_.empty()) {
        const auto job = waiting_.front();
        if (job->cancelled) {
            job->done = true;
            job->changed.notify_all();
        } else if (!start(*job)) {
            return;  // Later ones wait too, or a long prompt might never get its turn
        } else {
            running_.push_back(job);
        }
        waiting_.pop_front();
    }
}

bool ChatEngine::start(Job& job) {
    const size_t reply = static_cast<size_t>(std::max(job.options.max_tokens, 0));
    const size_t needed = std::min(job.prompt.size() + reply, conversation_size_);
    size_t busy = 0;
    size_t busy_memory = 0;
    for (const auto& conversation : conversations_) {
        if (!conversation.busy) continue;
        ++busy;
        busy_memory += conversation.reserved;
    }
    if (busy >= max_conversations_ || busy_memory + needed > memory_) return false;

    if (reply > 0) job.sampler = make_sampler(llama_model_get_vocab(model()), job.options);
    job.started = Clock::now();
    Conversation& conversation = place(job);
    conversation.keep = job.options.reuse_session;
    conversation.busy = true;
    conversation.reserved = needed;
    job.conversation = &conversation;
    while (memory_in_use() > memory_ && drop_oldest()) {}
    return true;
}

/// How much of `shared` tokens the memory can go on from.
size_t ChatEngine::reusable_tokens(const Conversation& conversation, size_t shared) const {
    if (divisible_ || shared == conversation.tokens.size()) return shared;
    size_t tokens = 0;
    for (const auto& bookmark : conversation.bookmarks) {
        if (bookmark.tokens <= shared) tokens = bookmark.tokens;
    }
    return tokens;
}

void ChatEngine::remove_bookmark(Conversation& conversation, size_t index) {
    const auto entry = conversation.bookmarks.begin() + static_cast<std::ptrdiff_t>(index);
    llama_memory_seq_rm(llama_get_memory(context_), entry->sequence, -1, -1);
    conversation.bookmarks.erase(entry);
}

/// A sequence that nothing uses. If there is none, the oldest finished conversation goes, or a
/// bookmark. Keeps the conversation `except` and the sequence `needed`. -1 if nothing can go.
int32_t ChatEngine::free_sequence(const Conversation* except, int32_t needed) {
    while (true) {
        std::vector<bool> taken(max_conversations_, false);
        for (const auto& conversation : conversations_) {
            taken[static_cast<size_t>(conversation.sequence)] = true;
            for (const auto& bookmark : conversation.bookmarks) taken[static_cast<size_t>(bookmark.sequence)] = true;
        }
        const auto free = std::find(taken.begin(), taken.end(), false);
        if (free != taken.end()) return static_cast<int32_t>(free - taken.begin());
        if (drop_oldest(except)) continue;
        bool removed = false;
        for (auto& conversation : conversations_) {
            for (size_t i = 0; i < conversation.bookmarks.size() && !removed; ++i) {
                if (conversation.bookmarks[i].sequence == needed) continue;
                remove_bookmark(conversation, i);
                removed = true;
            }
            if (removed) break;
        }
        if (!removed) return -1;
    }
}

/// Remembers the memory of a conversation as it is now.
void ChatEngine::set_bookmark(Conversation& conversation) {
    auto& bookmarks = conversation.bookmarks;
    if (!bookmarks.empty() && bookmarks.back().tokens == conversation.tokens.size()) return;
    if (bookmarks.size() >= kBookmarks) remove_bookmark(conversation, 1);
    const int32_t sequence = free_sequence(&conversation, -1);
    if (sequence < 0) return;
    // llama.cpp copies the state only when one of both goes on
    llama_memory_seq_cp(llama_get_memory(context_), conversation.sequence, sequence, -1, -1);
    bookmarks.push_back({sequence, conversation.tokens.size()});
}

/// While someone types in an editor, every letter is a new text with a gap. Only the latest ones
/// stay, or they would push the conversations of others out of the memory.
void ChatEngine::drop_old_gaps(const std::string& owner, const Conversation* except) {
    while (true) {
        Conversation* oldest = nullptr;
        size_t count = 0;
        for (auto& conversation : conversations_) {
            if (conversation.busy || !conversation.has_gap || conversation.owner != owner ||
                &conversation == except) continue;
            ++count;
            if (!oldest || conversation.used < oldest->used) oldest = &conversation;
        }
        if (count <= kOtherGaps) return;
        erase(*oldest);
    }
}

/// Finds or makes a conversation that holds as much of the prompt as possible.
ChatEngine::Conversation& ChatEngine::place(Job& job) {
    llama_memory_t memory = llama_get_memory(context_);
    // The text after a gap is read again whenever the text before it changes
    size_t fixed = job.prompt.size();
    const llama_token gap = llama_vocab_fim_suf(llama_model_get_vocab(model()));
    if (job.options.plain && gap != LLAMA_TOKEN_NULL) {
        fixed = static_cast<size_t>(std::find(job.prompt.begin(), job.prompt.end(), gap) - job.prompt.begin());
    }
    const bool has_gap = fixed < job.prompt.size();
    Conversation* source = nullptr;
    size_t keep = 0;
    size_t most_shared = 0;
    if (job.options.reuse_session) {
        for (auto& conversation : conversations_) {
            // Others could find out what someone has written by how fast it is read
            if (!conversation.keep || conversation.owner != job.options.owner) continue;
            const size_t shared = shared_tokens(conversation, job.prompt);
            const size_t reusable = reusable_tokens(conversation, shared);
            most_shared = std::max(most_shared, shared);
            if (reusable > keep || (reusable == keep && reusable > 0 && source->busy)) {
                source = &conversation;
                keep = reusable;
            }
        }
    }

    // What contains the whole earlier prompt continues that conversation, or repeats it,
    // and takes its place; the reply may have changed, for example lost its reasoning.
    // Others only have the same beginning, such as a long system prompt. Both stay loaded.
    Conversation* target = source && !source->busy && keep + kChangedEnd >= source->prompt_size
        ? source : nullptr;
    if (has_gap) drop_old_gaps(job.options.owner, source);
    // Where the memory comes from, if not all of a conversation is kept
    int32_t from = source ? source->sequence : -1;
    if (source && !divisible_ && keep < source->tokens.size()) {
        for (const auto& bookmark : source->bookmarks) {
            if (bookmark.tokens == keep) from = bookmark.sequence;
        }
    }
    int32_t sequence = -1;
    if (!target) {
        sequence = free_sequence(source, from);
        if (sequence < 0 && !source->busy) {
            target = source;  // The only one that is not busy
        } else if (sequence < 0) {
            keep = 0;         // Its bookmark takes the last sequence
            sequence = free_sequence(nullptr, -1);
        }
    }
    if (target) {
        if (divisible_) {
            llama_memory_seq_rm(memory, target->sequence, static_cast<llama_pos>(keep), -1);
        } else if (from != target->sequence) {
            llama_memory_seq_rm(memory, target->sequence, -1, -1);
            llama_memory_seq_cp(memory, from, target->sequence, -1, -1);
        }
    } else {
        conversations_.emplace_back();
        target = &conversations_.back();
        target->sequence = sequence;
        target->owner = job.options.owner;
        // Both use the same memory for what they have in common. Models with one state can only
        // share all of a sequence; llama.cpp ends the program if some get a part of one.
        if (keep > 0) {
            llama_memory_seq_cp(memory, from, sequence, divisible_ ? 0 : -1,
                                divisible_ ? static_cast<llama_pos>(keep) : -1);
        }
    }
    // Some models can only keep all of their memory or nothing. One state has only its last position.
    const auto last = static_cast<llama_pos>(keep) - 1;
    if (keep > 0 && (llama_memory_seq_pos_min(memory, target->sequence) != (divisible_ ? 0 : last) ||
                     llama_memory_seq_pos_max(memory, target->sequence) != last)) {
        keep = 0;
    }
    if (keep == 0) llama_memory_seq_rm(memory, target->sequence, -1, -1);
    while (!target->bookmarks.empty() && target->bookmarks.back().tokens > keep) {
        remove_bookmark(*target, target->bookmarks.size() - 1);
    }
    target->tokens.assign(job.prompt.begin(), job.prompt.begin() + static_cast<std::ptrdiff_t>(keep));
    target->prompt_size = fixed;
    target->has_gap = has_gap;
    job.reused = keep;

    if (!divisible_ && job.options.reuse_session) {
        // Where this prompt left another one, a third may do the same. The next message of this
        // chat differs from here on where the reply starts, and that of an editor at the gap.
        const size_t end = fixed - std::min(fixed, kChangedEnd);
        if (most_shared >= keep + kWorthBookmark && most_shared < end) job.bookmarks.push_back(most_shared);
        if (end >= kWorthBookmark && end > keep) job.bookmarks.push_back(end);
    }
    return *target;
}

/// Guesses what comes after the token that was written last. Never more than the chat may
/// still write or has reserved memory for.
std::vector<int32_t> ChatEngine::draft(Job& job, size_t most) const {
    if (longest_draft_ == 0 || !job.options.guess_ahead) return {};
    const auto& conversation = *job.conversation;
    const size_t used = conversation.tokens.size() + 1;
    const auto left = static_cast<size_t>(job.options.max_tokens - job.written);
    if (left <= 1 || conversation.reserved <= used + 1) return {};
    return job.drafter.propose(conversation.tokens, job.next_token,
                               std::min({most, longest_draft_, left - 1, conversation.reserved - used - 1}));
}

/// Adds a token to every chat that is being written, and parts of the prompts to be read.
void ChatEngine::compute(std::unique_lock<std::mutex>& lock) {
    const size_t batch_size = llama_n_batch(context_);
    Batch batch(context_);
    std::vector<Step> steps;
    const auto writers = static_cast<size_t>(std::count_if(running_.begin(), running_.end(),
                                                           [](const auto& job) { return !job->reading(); }));
    size_t used = 0;
    for (const auto& job : running_) {
        if (job->reading()) continue;
        const auto& conversation = *job->conversation;
        Step step{job.get(), 0, -1, {}, {}};
        size_t position = conversation.tokens.size();
        step.output = batch.add(job->next_token, position++, conversation.sequence, true);
        step.draft = draft(*job, kDraftedTokens / writers);
        for (const int32_t token : step.draft) batch.add(token, position++, conversation.sequence, true);
        used += 1 + step.draft.size();
        steps.push_back(std::move(step));
    }
    const bool writing = !steps.empty();
    size_t room = batch_size - used;
    if (writing) room = std::min(room, reading_step_);
    size_t read = 0;
    for (const auto& job : running_) {
        if (!job->reading() || room == 0) continue;
        const auto& conversation = *job->conversation;
        const size_t begin = conversation.tokens.size();
        size_t count = std::min(room, job->prompt.size() - begin);
        for (const size_t bookmark : job->bookmarks) {
            if (bookmark > begin) count = std::min(count, bookmark - begin);
        }
        const bool complete = begin + count == job->prompt.size();
        int32_t last = -1;
        for (size_t i = begin; i < begin + count; ++i) {
            last = batch.add(job->prompt[i], i, conversation.sequence,
                             complete && i + 1 == begin + count);
        }
        steps.push_back({job.get(), count, complete ? last : -1, {}, {}});
        room -= count;
        read += count;
    }

    // Requests may be added or cancelled meanwhile, but only this thread removes jobs
    lock.unlock();
    const auto start = Clock::now();
    int32_t result = batch.compute(context_);
    while (result == 1) {  // No memory left; finished conversations can go
        lock.lock();
        const bool freed = drop_oldest();
        lock.unlock();
        if (!freed) break;
        result = batch.compute(context_);
    }
    const llama_vocab* vocab = llama_model_get_vocab(model());
    if (result == 0) {
        llama_synchronize(context_);
        for (auto& step : steps) {
            if (step.output < 0 || !step.job->sampler) continue;
            // The model chooses each token as usual. As long as it chooses what was guessed,
            // the next output is already there.
            for (size_t i = 0; i <= step.draft.size(); ++i) {
                const int32_t output = step.output + static_cast<int32_t>(i);
                const int32_t token = step.job->grammar
                    ? sample_with_grammar(step.job->sampler.get(), step.job->grammar.get(), context_, output)
                    : llama_sampler_sample(step.job->sampler.get(), context_, output);
                if (token < 0) {
                    step.stuck = true;
                    break;
                }
                char piece[256];
                const int length = llama_token_to_piece(vocab, token, piece, sizeof(piece), 0, true);
                step.written.emplace_back(token, std::string(piece, static_cast<size_t>(std::max(length, 0))));
                if (i == step.draft.size() || token != step.draft[i]) break;
            }
        }
    }
    const double step_ms = elapsed_ms(start);
    lock.lock();
    if (result != 0) {
        fail("The model stopped unexpectedly");
        return;
    }
    if (read >= 32 && step_ms > 0.0) {
        reading_step_ = std::clamp<size_t>(
            static_cast<size_t>(static_cast<double>(read) * kReadingStepMs / step_ms), 32, batch_size);
    }

    for (auto& step : steps) {
        Job& job = *step.job;
        auto& tokens = job.conversation->tokens;
        if (step.prompt_tokens == 0) {
            tokens.push_back(job.next_token);
        } else {
            const auto begin = job.prompt.begin() + static_cast<std::ptrdiff_t>(tokens.size());
            tokens.insert(tokens.end(), begin, begin + static_cast<std::ptrdiff_t>(step.prompt_tokens));
            if (std::find(job.bookmarks.begin(), job.bookmarks.end(), tokens.size()) != job.bookmarks.end()) {
                set_bookmark(*job.conversation);
            }
            if (step.output >= 0) {
                job.prefill_ms = elapsed_ms(job.started);
                job.writing_since = Clock::now();
            }
        }
        if (step.output < 0) continue;
        const size_t right = step.written.size() - (step.stuck || step.written.empty() ? 0 : 1);
        tokens.insert(tokens.end(), step.draft.begin(), step.draft.begin() + static_cast<std::ptrdiff_t>(right));
        if (right < step.draft.size()) {
            if (!llama_memory_seq_rm(llama_get_memory(context_), job.conversation->sequence,
                                     static_cast<llama_pos>(tokens.size()), -1)) {
                throw std::runtime_error("A wrong guess could not be taken back");
            }
        }
        job.drafter.learn(step.draft.size(), right);
        bool ended = step.stuck || step.written.empty();
        for (auto& [token, piece] : step.written) {
            if (llama_vocab_is_eog(vocab, token)) {
                ended = true;
                break;
            }
            job.pieces.emplace_back(token, std::move(piece));
            job.next_token = token;
            ++job.written;
        }
        if (ended) {
            if (step.stuck && job.grammar) job.error = "The model found no way to continue in the required format";
            finish(job);
        } else if (job.written >= job.options.max_tokens || tokens.size() >= conversation_size_) {
            job.hit_length_limit = true;
            finish(job);
        } else {
            job.changed.notify_all();
        }
    }
}

void ChatEngine::finish(Job& job) {
    Conversation& conversation = *job.conversation;
    conversation.busy = false;
    conversation.used = ++clock_;
    if (!conversation.keep) erase(conversation);
    job.done = true;
    job.changed.notify_all();
    running_.erase(std::find_if(running_.begin(), running_.end(),
                                [&](const auto& entry) { return entry.get() == &job; }));
}

void ChatEngine::fail(const std::string& error) {
    broken_ = true;  // The bridge makes a new engine for the next chat
    running_.insert(running_.end(), waiting_.begin(), waiting_.end());
    waiting_.clear();
    conversations_.clear();
    for (const auto& job : running_) {
        job->error = error;
        job->done = true;
        job->changed.notify_all();
    }
    running_.clear();
}

}  // namespace snapllm
