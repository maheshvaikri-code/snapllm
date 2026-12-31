#include "snapllm/chat_session.h"
#include "snapllm/log_line.h"

#include "snapllm/chat_engine.h"
#include "snapllm/chat_markup.h"
#include "snapllm/chat_sampling.h"
#include "snapllm/server_security.h"
#include "snapllm/vpid_bridge.h"

#include "llama.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <sstream>

namespace snapllm {

namespace chat {

namespace {
constexpr const char* kWhitespace = " \t\r\n";
const std::string kThinkOpen = "<think>";
const std::string kThinkClose = "</think>";

std::string trim(const std::string& text) {
    const auto first = text.find_first_not_of(kWhitespace);
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(kWhitespace) - first + 1);
}
}  // namespace

size_t common_prefix(const std::vector<int32_t>& a, const std::vector<int32_t>& b) {
    const size_t limit = std::min(a.size(), b.size());
    size_t count = 0;
    while (count < limit && a[count] == b[count]) ++count;
    return count;
}

std::string visible_reply(const std::string& raw) {
    EmptyThinkFilter filter;
    std::string text = filter.push(raw);
    text += filter.finish();
    return trim(text);
}

std::string closed_reasoning(const std::string& chat_template) {
    // The template contains the line breaks as escape sequences
    return chat_template.find("enable_thinking") != std::string::npos &&
           chat_template.find("<think>\\n\\n</think>\\n\\n") != std::string::npos
        ? "<think>\n\n</think>\n\n" : "";
}

uint64_t fingerprint(const std::string& model,
                     const std::vector<ChatMessageData>& messages, size_t count) {
    uint64_t hash = 14695981039346656037ULL;  // FNV-1a
    const auto add = [&hash](const std::string& text) {
        for (const char character : text) {
            hash = (hash ^ static_cast<unsigned char>(character)) * 1099511628211ULL;
        }
        hash = (hash ^ 0xFFU) * 1099511628211ULL;  // Separator; never valid UTF-8
    };
    add(model);
    for (size_t i = 0; i < std::min(count, messages.size()); ++i) {
        add(messages[i].role);
        add(messages[i].content);
    }
    return hash;
}

std::vector<uint64_t> history_hashes(const std::string& scope,
                                     const std::vector<ChatMessageData>& messages) {
    uint64_t hash = 14695981039346656037ULL;  // FNV-1a
    const auto add = [&hash](const std::string& text) {
        for (const char character : text) {
            hash = (hash ^ static_cast<unsigned char>(character)) * 1099511628211ULL;
        }
        hash = (hash ^ 0xFFU) * 1099511628211ULL;  // Separator; never valid UTF-8
    };
    add(scope);
    std::vector<uint64_t> hashes;
    hashes.reserve(messages.size());
    for (const auto& message : messages) {
        add(message.role);
        add(message.role == "assistant" ? visible_reply(message.content) : message.content);
        hashes.push_back(hash);
    }
    return hashes;
}

void ReplyStore::put(uint64_t history, std::string raw) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto remove = [this](std::list<std::pair<uint64_t, std::string>>::iterator entry) {
        bytes_ -= entry->second.size();
        by_history_.erase(entry->first);
        entries_.erase(entry);
    };
    if (const auto known = by_history_.find(history); known != by_history_.end()) remove(known->second);
    bytes_ += raw.size();
    entries_.emplace_front(history, std::move(raw));
    by_history_[history] = entries_.begin();
    while (bytes_ > kMaxBytes || entries_.size() > 10000) remove(std::prev(entries_.end()));
}

std::string ReplyStore::find(uint64_t history, const std::string& shown) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto known = by_history_.find(history);
    if (known == by_history_.end() || visible_reply(known->second->second) != visible_reply(shown)) {
        return shown;
    }
    entries_.splice(entries_.begin(), entries_, known->second);
    return known->second->second;
}

std::string EmptyThinkFilter::push(const std::string& text) {
    if (!active_) return text;
    held_ += text;
    if (!skip_whitespace_) {
        const auto start = held_.find_first_not_of(kWhitespace);
        if (start == std::string::npos) return {};
        if (held_.compare(start, kThinkOpen.size(), kThinkOpen,
                          0, std::min(kThinkOpen.size(), held_.size() - start)) != 0) {
            return finish();  // Not a reasoning block
        }
        if (held_.size() - start < kThinkOpen.size()) return {};
        const auto inner = held_.find_first_not_of(kWhitespace, start + kThinkOpen.size());
        if (inner == std::string::npos) return {};
        const auto available = std::min(kThinkClose.size(), held_.size() - inner);
        if (held_.compare(inner, available, kThinkClose, 0, available) != 0) {
            return finish();  // Contains reasoning; keep it
        }
        if (available < kThinkClose.size()) return {};
        held_.erase(0, inner + kThinkClose.size());
        skip_whitespace_ = true;
    }
    const auto rest = held_.find_first_not_of(kWhitespace);
    if (rest == std::string::npos) return {};
    held_.erase(0, rest);
    return finish();
}

std::string EmptyThinkFilter::finish() {
    active_ = false;
    return std::exchange(held_, {});
}

void CompactionStore::put(uint64_t key, std::string summary) {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.remove_if([key](const auto& entry) { return entry.first == key; });
    entries_.emplace_front(key, std::move(summary));
    if (entries_.size() > kCapacity) entries_.pop_back();
}

std::optional<CompactionStore::Match> CompactionStore::find(
    const std::string& model, const std::vector<ChatMessageData>& messages) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (entries_.empty()) return std::nullopt;
    for (size_t count = messages.size(); count-- > 1;) {
        const uint64_t key = fingerprint(model, messages, count);
        for (const auto& [stored, summary] : entries_) {
            if (stored == key) return Match{count, summary};
        }
    }
    return std::nullopt;
}

}  // namespace chat

// =============================================================================
// Engines
// =============================================================================

/// Several conversations of a model, and the settings they were made with.
struct ChatSession {
    std::unique_ptr<ChatEngine> engine;
    int requested_size = 0;
    size_t parallel = 1;
    size_t full_conversations = 1;
    CachePrecision precision = CachePrecision::FP8;
    bool guess_ahead = true;       ///< Only counts for models that need memory for it
    bool guesses_need_memory = false;
    uint64_t used = 0;
};

namespace {
/// Finished conversations that stay loaded besides the running ones.
constexpr size_t kIdleConversations = 12;
}  // namespace

void VPIDBridge::set_chat_limits(int parallel, int full_conversations) {
    chat_parallel_ = static_cast<size_t>(std::max(parallel, 1));
    chat_full_conversations_ = static_cast<size_t>(std::max(full_conversations, 1));
    inference_gate_.set_group_limit(chat_parallel_);
}

std::shared_ptr<ChatSession> VPIDBridge::chat_session(
    const std::string& model_name, const ChatOptions& options, bool create) {
    const CachePrecision precision = cache_precision();
    const size_t parallel = chat_parallel_;
    const size_t full_conversations = chat_full_conversations_;
    // One at a time, so that two chats do not both make an engine
    std::lock_guard<std::mutex> creating(chat_session_creation_mutex_);
    std::shared_ptr<ChatSession> outdated;
    {
        std::lock_guard<std::mutex> lock(chat_sessions_mutex_);
        const auto found = chat_sessions_.find(model_name);
        if (found != chat_sessions_.end()) {
            const auto& session = found->second;
            if (session->requested_size == options.context_size && session->precision == precision &&
                session->parallel == parallel && session->full_conversations == full_conversations &&
                (session->guess_ahead == options.guess_ahead || !session->guesses_need_memory) &&
                !session->engine->broken()) {
                session->used = ++chat_session_clock_;
                return session;
            }
            if (create) {
                outdated = std::move(found->second);
                chat_sessions_.erase(found);
            }
        }
    }
    if (!create) return nullptr;
    outdated.reset();  // Frees its memory first, unless chats still use it

    int size = options.context_size;
    uint32_t taken_back = 0;
    std::shared_ptr<void> lease;
    {
        std::lock_guard<std::mutex> lock(models_mutex_);
        const auto model = loaded_models_.find(model_name);
        if (model == loaded_models_.end()) return nullptr;
        taken_back = tokens_to_take_back(model->second);
        size = std::min(size, std::max(llama_model_n_ctx_train(model->second), 512));
        lease = context_lifetimes_.acquire(model_name);
    }
    // Fewer or smaller conversations are better than none when memory is short
    llama_context* context = nullptr;
    for (size_t count = full_conversations; !context;) {
        context = create_inference_context(
            model_name, size * static_cast<int>(count), 512, precision,
            static_cast<int>(parallel + kIdleConversations),
            options.guess_ahead ? taken_back : 0);
        if (context) break;
        if (count > 1) {
            count = 1;
            continue;
        }
        size /= 2;
        if (size < 1024) return nullptr;
    }
    auto session = std::make_shared<ChatSession>();
    session->engine = std::make_unique<ChatEngine>(context, std::move(lease), static_cast<size_t>(size));
    session->requested_size = options.context_size;
    session->parallel = parallel;
    session->full_conversations = full_conversations;
    session->precision = precision;
    session->guess_ahead = options.guess_ahead;
    session->guesses_need_memory = taken_back > 0;

    std::vector<std::shared_ptr<ChatSession>> discarded;  // Freed after unlocking
    std::lock_guard<std::mutex> lock(chat_sessions_mutex_);
    session->used = ++chat_session_clock_;
    chat_sessions_[model_name] = session;
    while (chat_sessions_.size() > kMaxChatSessions) {
        const auto oldest = std::min_element(
            chat_sessions_.begin(), chat_sessions_.end(),
            [](const auto& a, const auto& b) { return a.second->used < b.second->used; });
        discarded.push_back(std::move(oldest->second));
        chat_sessions_.erase(oldest);
    }
    return session;
}

std::vector<ChatSessionInfo> VPIDBridge::chat_session_infos() {
    std::vector<ChatSessionInfo> infos;
    std::lock_guard<std::mutex> lock(chat_sessions_mutex_);
    for (const auto& [name, session] : chat_sessions_) {
        const auto conversations = session->engine->conversations(name);
        infos.insert(infos.end(), conversations.begin(), conversations.end());
    }
    std::stable_sort(infos.begin(), infos.end(), [](const auto& a, const auto& b) {
        return a.model_name < b.model_name;
    });
    return infos;
}

void VPIDBridge::release_chat_sessions() {
    std::unordered_map<std::string, std::shared_ptr<EmbeddingEngine>> engines;  // Freed after unlocking
    {
        std::lock_guard<std::mutex> lock(embedding_engines_mutex_);
        engines.swap(embedding_engines_);
    }
    std::unordered_map<std::string, std::shared_ptr<ChatSession>> released;  // Freed after unlocking
    std::lock_guard<std::mutex> lock(chat_sessions_mutex_);
    released.swap(chat_sessions_);
}

// =============================================================================
// Prompt construction
// =============================================================================

namespace {

constexpr const char* kDefaultSystemPrompt =
    "You are a helpful AI assistant. Always respond in English.";
constexpr const char* kSummaryHeading = "\n\nSummary of the earlier conversation:\n";
constexpr const char* kSummaryRequest =
    "Summarise our conversation so far for your own later reference. Keep names, "
    "numbers, decisions, preferences and open questions. Use at most 150 words and "
    "write only the summary.";
constexpr int kSummaryTokens = 320;

std::string render(const llama_model* model, const std::vector<ChatMessageData>& messages,
                   bool add_reply_start) {
    const char* chat_template = llama_model_chat_template(model, nullptr);
    if (chat_template) {
        std::vector<llama_chat_message> items;
        size_t bytes = 1024;
        for (const auto& message : messages) {
            items.push_back({message.role.c_str(), message.content.c_str()});
            bytes += message.content.size() + 64;
        }
        std::vector<char> buffer(bytes);
        int32_t length = llama_chat_apply_template(
            chat_template, items.data(), items.size(), add_reply_start,
            buffer.data(), static_cast<int32_t>(buffer.size()));
        if (length > static_cast<int32_t>(buffer.size())) {
            buffer.resize(static_cast<size_t>(length));
            length = llama_chat_apply_template(
                chat_template, items.data(), items.size(), add_reply_start,
                buffer.data(), static_cast<int32_t>(buffer.size()));
        }
        if (length > 0) return {buffer.data(), static_cast<size_t>(length)};
    }
    std::string text;
    for (const auto& message : messages) {
        text += message.role == "system" ? "System: "
              : message.role == "assistant" ? "Assistant: " : "User: ";
        text += message.content + "\n\n";
    }
    return add_reply_start ? text + "Assistant:" : text;
}

/// Random, so that no text can have it.
const std::string& seam() {
    static const std::string value = "~" + security::generate_api_key() + "~";
    return value;
}

std::vector<int32_t> tokenize(const llama_model* model, const std::string& text,
                              bool prompt_start = true, bool parse_markup = true) {
    const llama_vocab* vocab = llama_model_get_vocab(model);
    const auto bytes = static_cast<int32_t>(text.size());
    const int32_t count = -llama_tokenize(
        vocab, text.c_str(), bytes, nullptr, 0, prompt_start, parse_markup);
    std::vector<int32_t> tokens(static_cast<size_t>(std::max(count, 0)));
    if (tokens.empty() ||
        llama_tokenize(vocab, text.c_str(), bytes, tokens.data(), count,
                       prompt_start, parse_markup) < 0) {
        return {};
    }
    return tokens;
}

/// Special tokens of the model. Of a reply that is read again, only those that end one can be wrong: it may
/// have others that the model wrote itself.
ChatMarkup markup_of(const llama_vocab* vocab, bool only_ends = false) {
    std::vector<std::string> marks;
    for (llama_token token = 0; token < llama_vocab_n_tokens(vocab); ++token) {
        if ((llama_vocab_get_attr(vocab, token) & (LLAMA_TOKEN_ATTR_CONTROL | LLAMA_TOKEN_ATTR_UNKNOWN)) == 0) continue;
        if (only_ends && !llama_vocab_is_eog(vocab, token)) continue;
        marks.emplace_back(llama_vocab_get_text(vocab, token));
    }
    return ChatMarkup(marks, seam());
}

/// A text to go on with, or one with a gap to fill. Empty if the model cannot fill gaps.
std::vector<int32_t> build_plain_prompt(const llama_model* model, const std::vector<ChatMessageData>& texts) {
    // Editors that know the model write its markup into the prompt themselves
    if (texts.size() < 2) return tokenize(model, texts.front().content);
    const llama_vocab* vocab = llama_model_get_vocab(model);
    const llama_token before = llama_vocab_fim_pre(vocab);
    const llama_token after = llama_vocab_fim_suf(vocab);
    const llama_token gap = llama_vocab_fim_mid(vocab);
    if (before == LLAMA_TOKEN_NULL || after == LLAMA_TOKEN_NULL || gap == LLAMA_TOKEN_NULL) return {};
    std::vector<int32_t> prompt;
    if (llama_vocab_get_add_bos(vocab)) prompt.push_back(llama_vocab_bos(vocab));
    const auto add = [&](llama_token mark, const std::string& text) {
        prompt.push_back(mark);
        const auto tokens = tokenize(model, text, false, false);
        prompt.insert(prompt.end(), tokens.begin(), tokens.end());
    };
    add(before, texts[0].content);
    add(after, texts[1].content);
    prompt.push_back(gap);
    return prompt;
}

/// Whether a request to skip reasoning means anything to this model.
bool understands_no_think(const llama_model* model) {
    const char* chat_template = llama_model_chat_template(model, nullptr);
    return !chat_template || std::string(chat_template).find("think") != std::string::npos;
}

/// What to put before a reply that should not contain reasoning; often empty.
std::string reply_prefix(const llama_model* model, bool no_think) {
    const char* chat_template = no_think ? llama_model_chat_template(model, nullptr) : nullptr;
    return chat_template ? chat::closed_reasoning(chat_template) : std::string();
}

/// The conversation as the model sees it, from message `start` on.
std::vector<int32_t> build_prompt(
    const llama_model* model, const std::vector<ChatMessageData>& messages, size_t start,
    const std::string& summary, bool no_think, const std::string& scope,
    chat::ReplyStore& replies, bool add_reply_start) {
    std::string system;
    std::vector<ChatMessageData> view(1);
    const std::string prefix = reply_prefix(model, no_think);
    const bool mark_no_think = no_think && prefix.empty() && understands_no_think(model);
    const llama_vocab* vocab = llama_model_get_vocab(model);
    const ChatMarkup markup = markup_of(vocab), reply_ends = markup_of(vocab, true);
    const auto history = chat::history_hashes(scope, messages);

    for (size_t i = 0; i < messages.size(); ++i) {
        ChatMessageData message = messages[i];
        if (message.role == "system" || message.role == "developer") {
            // System instructions always stay, even when older turns are replaced
            system += (system.empty() ? "" : "\n\n") + markup.protect(message.content);
            continue;
        }
        if (i < start) continue;
        if (message.role == "assistant") {
            // Use the exact text the model produced, so it is recognised as loaded
            if (i > 0) message.content = replies.find(history[i - 1], message.content);
            message.content = reply_ends.protect(message.content);
        } else {
            message.role = "user";
            message.content = markup.protect(message.content);
            // On every user message, so earlier ones do not change later
            if (mark_no_think) message.content += "\n/no_think";
        }
        view.push_back(std::move(message));
    }
    if (system.empty()) system = kDefaultSystemPrompt;
    if (!summary.empty()) system += kSummaryHeading + markup.protect(summary);
    view[0] = {"system", system};
    return tokenize_chat(vocab, render(model, view, add_reply_start) + (add_reply_start ? prefix : ""));
}

bool is_system(const ChatMessageData& message) {
    return message.role == "system" || message.role == "developer";
}

/// A context for a single answer about a document.
struct DocumentSession {
    llama_context* context = nullptr;
    std::vector<int32_t> tokens;      // What the context currently holds

    DocumentSession() = default;
    DocumentSession(const DocumentSession&) = delete;
    DocumentSession& operator=(const DocumentSession&) = delete;
    ~DocumentSession() {
        if (context) llama_free(context);
    }
};

/// Appends tokens to what the session holds.
bool read_tokens(DocumentSession& session, std::vector<int32_t> pending) {
    const size_t batch_size = llama_n_batch(session.context);
    for (size_t done = 0; done < pending.size(); done += batch_size) {
        const size_t count = std::min(batch_size, pending.size() - done);
        if (llama_decode(session.context, llama_batch_get_one(
                pending.data() + done, static_cast<int32_t>(count))) != 0) {
            return false;
        }
        session.tokens.insert(session.tokens.end(), pending.begin() + static_cast<std::ptrdiff_t>(done),
                              pending.begin() + static_cast<std::ptrdiff_t>(done + count));
    }
    // Reading is asynchronous on a GPU; wait so that timings are real
    llama_synchronize(session.context);
    return true;
}

double elapsed_ms(std::chrono::steady_clock::time_point since) {
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - since).count();
}

/// Writes a reply to what was read last.
void generate_reply(DocumentSession& session, const ChatOptions& options,
                    const TokenCallback& callback, ChatStats& stats) {
    const llama_vocab* vocab = llama_model_get_vocab(llama_get_model(session.context));
    llama_sampler* sampler = llama_sampler_chain_init(llama_sampler_chain_default_params());
    llama_sampler_chain_add(sampler, llama_sampler_init_penalties(
        llama_vocab_n_tokens(vocab), options.max_tokens, options.repeat_penalty, 0.0f, 0.0f));
    llama_sampler_chain_add(sampler, llama_sampler_init_top_k(options.top_k));
    llama_sampler_chain_add(sampler, llama_sampler_init_top_p(options.top_p, 1));
    llama_sampler_chain_add(sampler, llama_sampler_init_min_p(0.05f, 1));
    llama_sampler_chain_add(sampler, llama_sampler_init_temp(options.temperature));
    llama_sampler_chain_add(sampler, llama_sampler_init_dist(0));
    const std::unique_ptr<llama_sampler, decltype(&llama_sampler_free)> owned(
        sampler, llama_sampler_free);

    const auto generation_start = std::chrono::steady_clock::now();
    const size_t capacity = llama_n_ctx(session.context);
    stats.hit_length_limit = true;
    while (stats.generated_tokens < static_cast<size_t>(options.max_tokens)) {
        llama_token token = llama_sampler_sample(sampler, session.context, -1);
        if (llama_vocab_is_eog(vocab, token)) {
            stats.hit_length_limit = false;
            break;
        }
        char piece[256];
        const int length = llama_token_to_piece(vocab, token, piece, sizeof(piece), 0, true);
        const std::string text(piece, static_cast<size_t>(std::max(length, 0)));
        stats.raw_reply += text;
        ++stats.generated_tokens;
        if (!callback(text, token, false)) {
            stats.hit_length_limit = false;
            break;
        }
        if (session.tokens.size() >= capacity) break;
        if (llama_decode(session.context, llama_batch_get_one(&token, 1)) != 0) {
            stats.error = "The model stopped unexpectedly";
            break;
        }
        session.tokens.push_back(token);
    }
    stats.generation_ms = elapsed_ms(generation_start);
    callback("", -1, true);
}

}  // namespace

// =============================================================================
// Chat generation
// =============================================================================

/// Lets a request use the GPU. Chats with the same model are computed together.
namespace {
/// What is remembered about a chat is found only with the same model and API key.
std::string chat_scope(const std::string& model_name, const ChatOptions& options) {
    return model_name + '\n' + options.owner;
}
}  // namespace

std::string protect_markup(const llama_vocab* vocab, const std::string& text) { return markup_of(vocab).protect(text); }

std::vector<int32_t> tokenize_chat(const llama_vocab* vocab, const std::string& text) {
    std::vector<int32_t> tokens;
    bool first = true;
    for (const auto& part : ChatMarkup::parts(text, seam())) {
        const auto bytes = static_cast<int32_t>(part.size());
        const int32_t count = -llama_tokenize(vocab, part.c_str(), bytes, nullptr, 0, first, true);
        const size_t before = tokens.size();
        if (count > 0) {
            tokens.resize(before + static_cast<size_t>(count));
            if (llama_tokenize(vocab, part.c_str(), bytes, tokens.data() + before, count, first, true) < 0) return {};
        }
        first = false;
    }
    return tokens;
}

std::string chat_text(const llama_model* model, const std::vector<ChatMessageData>& messages, bool no_think) {
    std::vector<ChatMessageData> view;
    std::string system;
    const std::string prefix = reply_prefix(model, no_think);
    const bool mark_no_think = no_think && prefix.empty() && understands_no_think(model);
    // The whole text is turned into tokens at once, so an invisible character has to keep the parts apart
    const llama_vocab* vocab = llama_model_get_vocab(model);
    const ChatMarkup markup = markup_of(vocab), reply_ends = markup_of(vocab, true);
    const auto plain = [](const ChatMarkup& marks, const std::string& text) {
        std::string result;
        for (const auto& part : ChatMarkup::parts(marks.protect(text), seam())) result += (result.empty() ? "" : "\u200b") + part;
        return result;
    };
    for (const auto& message : messages) {
        if (is_system(message)) {
            system += (system.empty() ? "" : "\n\n") + plain(markup, message.content);
            continue;
        }
        const bool reply = message.role == "assistant";
        view.push_back({reply ? "assistant" : "user", plain(reply ? reply_ends : markup, message.content)});
        if (mark_no_think && message.role != "assistant") view.back().content += "\n/no_think";
    }
    if (!system.empty()) view.insert(view.begin(), {"system", system});
    return render(model, view, true) + prefix;
}

std::vector<int32_t> VPIDBridge::tokenize_text(const llama_model* model, const std::string& text) {
    return tokenize(model, text, true, false);
}

void VPIDBridge::generate_chat(
    const std::string& model_name, const std::vector<ChatMessageData>& messages,
    const TokenCallback& callback, const ChatOptions& options, ChatStats& stats) {
    ChatSlot slot(*this, model_name);
    const auto session = chat_session(model_name, options, true);
    if (!session) {
        stats.error = "Not enough memory to start a conversation";
        callback("", -1, true);
        return;
    }
    ChatEngine& engine = *session->engine;
    const llama_model* model = engine.model();
    const size_t capacity = engine.conversation_size();
    const size_t reply_room = std::min<size_t>(
        static_cast<size_t>(options.max_tokens), capacity / 4);
    const std::string scope = chat_scope(model_name, options);
    if (options.plain) {
        const auto prompt = build_plain_prompt(model, messages);
        if (prompt.empty()) {
            stats.error = messages.size() > 1 ? "The model '" + model_name + "' cannot fill gaps. Leave out 'suffix', or use a "
                                                "model for code such as Qwen2.5-Coder" : "The prompt is empty";
        } else if (prompt.size() + 16 > capacity) {
            stats.error = "This text is too long for the conversation size (" + std::to_string(capacity) +
                " tokens). Shorten it or raise Conversation Size in Settings.";
        } else {
            engine.run(prompt, options, callback, stats);
        }
        callback("", -1, true);
        return;
    }

    size_t start = 0;
    std::string summary;
    if (auto replaced = compactions_.find(scope, messages)) {
        start = replaced->covered;
        summary = std::move(replaced->summary);
    }
    const auto build = [&] {
        return build_prompt(model, messages, start, summary, options.no_think, scope, replies_, true);
    };
    auto prompt = build();
    if (prompt.size() + reply_room > capacity) {
        // Drop to half the size, so this does not happen again on every message
        const size_t original_start = start;
        std::vector<size_t> beginnings;
        for (size_t next = start + 1; next < messages.size(); ++next) {
            if (!is_system(messages[next]) && messages[next].role != "assistant") beginnings.push_back(next);
        }
        // Each try reads the whole text, so by halves
        const auto fits = [&](size_t next) {
            start = next;
            prompt = build();
            return prompt.size() <= capacity / 2;
        };
        if (prompt.size() > capacity / 2 && !beginnings.empty() && fits(beginnings.back())) {
            size_t low = 0, high = beginnings.size() - 1;
            while (low < high) {
                const size_t middle = low + (high - low) / 2;
                if (fits(beginnings[middle])) high = middle;
                else low = middle + 1;
            }
            if (start != beginnings[high]) fits(beginnings[high]);
        }
        if (start != original_start) {
            LogLine() << "[Chat] Conversation is full; the oldest messages are left out" << std::endl;
            compactions_.put(chat::fingerprint(scope, messages, start), summary);
        }
    }
    if (prompt.empty() || prompt.size() + 16 > capacity) {
        stats.prompt_tokens = prompt.size();
        stats.error = "This message is too long for the conversation size (" +
            std::to_string(capacity) + " tokens). Shorten it or raise Conversation Size in Settings.";
        callback("", -1, true);
        return;
    }

    engine.run(prompt, options, callback, stats);
    LogLine() << "[Chat] " << stats.prompt_tokens << " prompt tokens (" << stats.reused_tokens
         << " already loaded) in " << stats.prefill_ms << " ms, " << stats.generated_tokens
         << " generated in " << stats.generation_ms << " ms\n";
    if (stats.error.empty() && options.reuse_session && !messages.empty()) {
        replies_.put(chat::history_hashes(scope, messages).back(),
                     reply_prefix(model, options.no_think) + stats.raw_reply);
    }
    callback("", -1, true);
}

bool VPIDBridge::compact_chat(
    const std::string& model_name, std::vector<ChatMessageData> messages,
    const std::string& reply, const ChatOptions& options) {
    // Needs an earlier exchange to summarise and the latest one to keep
    if (!options.compaction || !options.reuse_session || messages.size() < 3 ||
        messages.back().role != "user") {
        return false;
    }
    ChatSlot slot(*this, model_name);
    const auto session = chat_session(model_name, options, false);
    if (!session) return false;
    ChatEngine& engine = *session->engine;
    const llama_model* model = engine.model();
    const size_t capacity = engine.conversation_size();
    const std::string scope = chat_scope(model_name, options);

    const size_t keep_from = messages.size() - 1;
    size_t start = 0;
    std::string summary;
    if (auto replaced = compactions_.find(scope, messages)) {
        start = replaced->covered;
        summary = std::move(replaced->summary);
    }
    if (start >= keep_from) return false;  // Only the latest exchange is left

    messages.push_back({"assistant", reply});
    // Keep earlier messages as they were read; only the request asks for no reasoning
    messages.push_back({"user", kSummaryRequest});
    if (!options.no_think) messages.back().content += "\n/no_think";
    const auto prompt = build_prompt(
        model, messages, start, summary, options.no_think, scope, replies_, true);
    if (prompt.size() * 100 < capacity * static_cast<size_t>(options.compaction_percent)) return false;
    // Without room for a summary, the next request drops old messages instead
    if (prompt.empty() || prompt.size() + kSummaryTokens > capacity) return false;

    ChatOptions summary_options = options;
    summary_options.max_tokens = kSummaryTokens;
    summary_options.temperature = 0.0f;
    summary_options.grammar.clear();
    const auto ignore = [](const std::string&, int, bool) { return true; };
    ChatStats stats;
    engine.run(prompt, summary_options, ignore, stats);
    if (!stats.error.empty()) return false;
    messages.pop_back();

    const std::string text = chat::visible_reply(stats.raw_reply);
    if (text.empty() || text.find("<think>") != std::string::npos) return false;
    compactions_.put(chat::fingerprint(scope, messages, keep_from), text);
    engine.forget(options.owner, prompt);
    // Load the shorter conversation now so the next reply starts at once
    const auto compacted = build_prompt(
        model, messages, keep_from, text, options.no_think, scope, replies_, false);
    if (compacted.empty() || compacted.size() > capacity) return true;
    summary_options.max_tokens = 0;
    ChatStats loaded;
    engine.run(compacted, summary_options, ignore, loaded);
    LogLine() << "[Chat] Compacted the conversation from " << prompt.size() << " to "
              << compacted.size() << " tokens" << std::endl;
    return true;
}

// =============================================================================
// Documents that are read once and queried many times
// =============================================================================

namespace {

constexpr const char* kDocumentHeading =
    "\n\nUse the following document to answer the user's questions.\n\n";
constexpr const char* kDocumentMark = "SNAPLLM-DOCUMENT-GOES-HERE";
constexpr const char* kQuestionMark = "SNAPLLM-QUESTION-GOES-HERE";
constexpr size_t kDocumentReplyRoom = 512;

/// The model's chat format around a document and a question about it.
struct DocumentFrame {
    std::string before;   // Up to the document
    std::string between;  // From the document to the question
    std::string after;    // From the question to the reply
};

DocumentFrame document_frame(const llama_model* model) {
    const std::string text = render(
        model,
        {{"system", std::string(kDefaultSystemPrompt) + kDocumentHeading + kDocumentMark},
         {"user", kQuestionMark}},
        true);
    const std::string document_mark = kDocumentMark;
    const std::string question_mark = kQuestionMark;
    const auto document = text.find(document_mark);
    const auto question = text.find(question_mark);
    if (document == std::string::npos || question == std::string::npos || question < document) {
        // The template drops system messages; use a plain format instead
        return {std::string(kDefaultSystemPrompt) + kDocumentHeading, "\n\nUser: ", "\n\nAssistant:"};
    }
    const auto between = document + document_mark.size();
    return {text.substr(0, document), text.substr(between, question - between),
            text.substr(question + question_mark.size())};
}

void append(std::vector<int32_t>& tokens, const std::vector<int32_t>& more) {
    tokens.insert(tokens.end(), more.begin(), more.end());
}

/// Tokens the model can handle at most; 0 in the file means unknown.
size_t model_limit(const llama_model* model) {
    const int32_t trained = llama_model_n_ctx_train(model);
    return trained > 0 ? static_cast<size_t>(trained) : static_cast<size_t>(INT32_MAX);
}

}  // namespace

llama_model* VPIDBridge::find_model(const std::string& model_name, std::string& file_hash) const {
    std::lock_guard<std::mutex> lock(models_mutex_);
    const auto model = loaded_models_.find(model_name);
    if (model == loaded_models_.end()) return nullptr;
    const auto hash = model_file_hashes_.find(model_name);
    file_hash = hash == model_file_hashes_.end() ? std::string() : hash->second;
    return model->second;
}

std::string VPIDBridge::model_file_hash(const std::string& model_name) const {
    std::lock_guard<std::mutex> lock(models_mutex_);
    const auto hash = model_file_hashes_.find(model_name);
    return hash == model_file_hashes_.end() ? std::string() : hash->second;
}

DocumentError VPIDBridge::read_document(
    const std::string& model_name, const std::string& content, int context_size,
    DocumentState& document) {
    using Kind = DocumentError::Kind;
    // The slot also keeps the model from being unloaded until this returns
    ChatSlot slot(*this);
    const llama_model* model = find_model(model_name, document.model_hash);
    if (!model) return {Kind::ModelUnavailable, "Model '" + model_name + "' is not loaded"};

    auto tokens = tokenize(model, document_frame(model).before);
    // Text in a document is never treated as chat markup
    append(tokens, tokenize(model, content, false, false));

    const size_t limit = std::min(static_cast<size_t>(std::max(context_size, 0)), model_limit(model));
    const size_t room = std::min(kDocumentReplyRoom, limit / 4);
    if (tokens.size() + room > limit) {
        const bool model_decides = model_limit(model) <= static_cast<size_t>(std::max(context_size, 0));
        return {Kind::TooLong,
                "This document has " + std::to_string(tokens.size()) + " tokens, but only " +
                std::to_string(limit - room) + " fit. " +
                (model_decides ? "That is the limit of this model. Split the document."
                               : "Split the document or raise Conversation Size in Settings.")};
    }

    DocumentSession session;
    document.precision = cache_precision();
    session.context = create_inference_context(
        model_name, static_cast<int>(tokens.size()), 512, document.precision);
    if (!session.context) return {Kind::Failed, "Not enough memory to read this document"};
    if (!read_tokens(session, tokens)) return {Kind::Failed, "The model could not read this document"};

    const size_t size = llama_state_seq_get_size(session.context, 0);
    document.data.resize(size);
    if (size == 0 ||
        llama_state_seq_get_data(session.context, document.data.data(), size, 0) != size) {
        return {Kind::Failed, "This model's context cannot be saved"};
    }
    document.token_count = tokens.size();
    document.num_layers = static_cast<uint32_t>(std::max(llama_model_n_layer(model), 1));
    document.num_heads = static_cast<uint32_t>(std::max(llama_model_n_head(model), 1));
    document.head_dim = std::max(
        static_cast<uint32_t>(llama_model_n_embd(model)) / document.num_heads, 1U);
    return {};
}

DocumentError VPIDBridge::query_document(
    const std::string& model_name, const DocumentRef& document, const std::string& query,
    const ChatOptions& options, const TokenCallback& callback, ChatStats& stats) {
    using Kind = DocumentError::Kind;
    ChatSlot slot(*this);
    std::string hash;
    const llama_model* model = find_model(model_name, hash);
    if (!model) return {Kind::ModelUnavailable, "Model '" + model_name + "' is not loaded"};
    if (hash != document.model_hash) {
        return {Kind::ModelChanged, "This context was made with a different model file than the one "
                                    "now loaded as '" + model_name + "'. Ingest the document again."};
    }

    const auto prefill_start = std::chrono::steady_clock::now();
    const auto frame = document_frame(model);
    auto question = tokenize(model, frame.between, false);
    append(question, tokenize(model, query, false, false));
    const std::string prefix = reply_prefix(model, options.no_think);
    const bool mark_no_think = options.no_think && prefix.empty() && understands_no_think(model);
    append(question, tokenize(
        model, (mark_no_think ? "\n/no_think" : "") + frame.after + prefix, false));

    // A saved document stays usable after the size in Settings was lowered
    const size_t used = document.token_count + question.size();
    const size_t limit = std::min(
        std::max(static_cast<size_t>(std::max(options.context_size, 0)),
                 document.token_count + 2 * kDocumentReplyRoom),
        model_limit(model));
    if (used + 16 > limit) {
        return {Kind::TooLong, "This question is too long: the document and the question have " +
                               std::to_string(used) + " tokens, and " + std::to_string(limit) +
                               " fit including the answer."};
    }

    // Only as large as this answer needs
    const size_t size = std::min(limit, used + static_cast<size_t>(std::max(options.max_tokens, 1)));
    DocumentSession session;
    session.context = create_inference_context(
        model_name, static_cast<int>(size), 512, document.precision);
    if (!session.context) return {Kind::Failed, "Not enough memory to open this context"};
    if (llama_state_seq_set_data(
            session.context, document.data.data(), document.data.size(), 0) != document.data.size()) {
        return {Kind::Failed, "This context does not fit the model as it is loaded now. "
                              "Ingest the document again."};
    }
    session.tokens.resize(document.token_count);
    if (!read_tokens(session, question)) return {Kind::Failed, "The model could not read the question"};
    stats.prompt_tokens = used;
    stats.reused_tokens = document.token_count;
    stats.prefill_ms = elapsed_ms(prefill_start);

    generate_reply(session, options, callback, stats);
    LogLine() << "[Context] " << document.token_count << " document tokens reused, "
              << question.size() << " read in " << stats.prefill_ms << " ms, "
              << stats.generated_tokens << " generated in " << stats.generation_ms << " ms" << std::endl;
    if (!stats.error.empty()) return {Kind::Failed, stats.error};
    return {};
}

}  // namespace snapllm
