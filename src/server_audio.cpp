/**
 * @file server_audio.cpp
 * @brief Speech to text and text to speech, as in the OpenAI API
 */

#include "http_library.h"  // First: it sets up the Windows socket headers
#include "snapllm/server.h"

#include "snapllm/audio_request.h"
#include "snapllm/log_line.h"
#include "snapllm/speech_engine.h"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <memory>
#include <utility>

namespace snapllm {
namespace {

using nlohmann::json;

std::string dump(const json& value) { return value.dump(-1, ' ', false, json::error_handler_t::replace); }

const char* error_type(int status) { return status < 500 ? "invalid_request_error" : "server_error"; }

void add_result(ChatStats& stats, const SpeechEngine::Result& result) {
    stats.error = result.error;
    stats.error_status = result.status;
    stats.prompt_tokens = result.input_tokens;
    stats.generated_tokens = result.output_tokens;
    stats.prefill_ms = result.read_ms;
    stats.generation_ms = result.write_ms;
    stats.hit_length_limit = result.cut_off;
}

/// Whether the guardrails keep this request from a model.
bool is_refused(const guardrails::RequestCheck::Answer& allowed, ChatStats& stats) {
    if (allowed.refusal.empty()) return false;
    stats.error = allowed.refusal;
    stats.error_status = allowed.status;
    stats.refused_by_rule = true;
    return true;
}

}  // namespace

std::vector<std::string> SnapLLMServer::speech_models(std::optional<SpeechKind> kind) const {
    std::vector<std::string> names;
    for (const auto& model : speech_->models()) if (!kind || model.kind == *kind) names.push_back(model.name);
    return names;
}

ModelChoice SnapLLMServer::pick_speech_models(const std::string& name, SpeechKind kind, const Caller& caller,
                                              httplib::Response& res) {
    auto usable = speech_models(kind);
    // Prices for audio are not known here, so budgets could not count providers
    for (auto& model : remote_->models(false)) usable.push_back(std::move(model));
    auto choice = resolve_model(name, usable, caller);
    if (!choice.models.empty()) return choice;
    if (choice.problem == ModelChoice::Problem::NotLoaded) {
        const bool listens = kind == SpeechKind::Listens;
        const auto finds = [&](const std::vector<std::string>& models) { return !resolve_model(name, models, caller).models.empty(); };
        std::string error;
        if (finds(speech_models(std::nullopt))) {
            error = listens ? "speaks and cannot write down speech. Use it with /v1/audio/speech"
                            : "writes down speech and cannot speak. Use it with /v1/audio/transcriptions";
        } else if (finds(manager_->get_loaded_models())) {
            error = listens ? "cannot write down speech. Load one that does, such as Qwen3-ASR"
                            : "cannot speak. Load one that does, such as Qwen3-TTS";
        } else if (finds(remote_->models())) {
            error = "belongs to a cloud provider. SnapLLM uses those only for text";
        }
        if (!error.empty()) {
            send_error(res, "The model '" + name + "' " + error, "route_rejected", 422);
            return {};
        }
    }
    send_choice_error(choice, res);
    return {};
}

void SnapLLMServer::finish_audio(const Caller& caller, const std::string& model, const ChatStats& stats) {
    if (!stats.error.empty()) total_errors_++;
    if (stats.hit_length_limit) {
        LogLine(std::cerr) << "[Server] '" << model << "' did not find the end and was stopped" << std::endl;
    }
    total_tokens_ += stats.generated_tokens;
    // Also when the client left: it was partly computed
    if (stats.error.empty() || stats.generated_tokens > 0 || stats.error_status == 499) record_chat_metrics(caller, model, stats);
}

void SnapLLMServer::handle_transcription(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    total_requests_++;
    if (came_in_circle(req)) {
        return send_error(res, "The connected servers lead back to this one", "loop_detected", 508);
    }
    try {
        if (!req.form.has_file("file")) {
            return send_error(res, "Send the recording as multipart/form-data, with the fields 'file' and 'model'");
        }
        std::vector<std::pair<std::string, std::string>> fields;
        for (const auto& [name, field] : req.form.fields) fields.emplace_back(name, field.content);
        TranscriptionRequest request;
        std::string error;
        if (!read_transcription_request(fields, request, error)) return send_error(res, error);
        auto file = std::make_shared<const httplib::FormData>(req.form.get_file("file"));
        if (file->content.empty()) return send_error(res, "The recording is empty");
        const ModelChoice choice = pick_speech_models(request.model, SpeechKind::Listens, caller, res);
        if (choice.models.empty()) return;
        ChatOptions options;
        bill_to(options, caller, req);
        options.via = req.get_header_value(RemoteServers::kViaHeader);

        /// `write` gets the text as it is written, and returns false when nobody waits for more.
        const auto run = [this, caller, request, file, choice, options](
            const std::function<bool(const std::string&)>& write, const std::function<bool()>& wanted,
            Transcript& transcript, ChatStats& stats, std::string& model) {
            auto guard = guardrails_->check({request.prompt});
            Attempt attempt;
            attempt.operation = "transcription";
            attempt.wanted = wanted;
            attempt.texts = 1;
            attempt.bytes = [&] { return request.prompt.size(); };
            attempt.run = [&](const std::string& name, bool remote, const std::function<void()>& wrote) {
                const auto allowed = guard.look(place_of(name, remote));
                if (is_refused(allowed, stats)) return;
                TranscriptionRequest checked = request;
                if (allowed.texts) checked.prompt = allowed.texts->front();
                transcript = {};
                bool first = true;
                const auto pass_on = [&](const std::string& text) {
                    if (std::exchange(first, false) && request.stream) wrote();
                    return write(text);
                };
                if (remote) {
                    ChatOptions limited = options;
                    if (allowed.stay_in_network) limited.allow_cloud = false;
                    remote_->transcribe(name, checked, file->content, file->filename, limited, transcript, stats);
                    if (stats.error.empty() && !transcript.text.empty()) pass_on(transcript.text);
                } else {
                    add_result(stats, speech_->transcribe(name, file->content, checked, pass_on, wanted, transcript));
                }
            };
            const bool share = choice.mode == RouteMode::Share && choice.models.size() > 1;
            run_with_fallback(choice, {}, share ? routing_cursor_.fetch_add(1, std::memory_order_relaxed) : 0,
                              attempt, options, stats, model);
            finish_audio(caller, model, stats);
        };

        if (!request.stream) {
            Transcript transcript;
            ChatStats stats;
            std::string model;
            const auto wanted = [&req] { return !req.is_connection_closed(); };
            // Written in one piece at the end, so another model can still take over
            run([&](const std::string&) { return true; }, wanted, transcript, stats, model);
            if (!stats.error.empty()) return send_error(res, stats.error, error_type(stats.error_status), stats.error_status);
            res.set_header("X-SnapLLM-Model", model);
            res.status = 200;
            res.set_content(transcription_reply(transcript, request.format, stats.prompt_tokens, stats.generated_tokens),
                            content_type_of(request.format));
            return;
        }
        res.set_header("Cache-Control", "no-cache");
        res.set_header("Connection", "keep-alive");
        res.set_chunked_content_provider("text/event-stream", [this, run](size_t, httplib::DataSink& sink) {
            const auto send = [&sink](const json& event) {
                const std::string data = "data: " + dump(event) + "\n\n";
                sink.write(data.data(), data.size());
            };
            Transcript transcript;
            ChatStats stats;
            std::string model;
            const auto wanted = [&] { return sink.is_writable(); };
            try {
                run([&](const std::string& text) {
                    if (!wanted()) return false;
                    send({{"type", "transcript.text.delta"}, {"delta", text}});
                    return true;
                }, wanted, transcript, stats, model);
            } catch (const std::exception& e) {  // Such as too little memory. Nobody else catches it here
                LogLine(std::cerr) << "[Server] Transcription failed: " << e.what() << std::endl;
                stats.error = "The recording could not be written down";
                stats.error_status = 500;
            }
            if (stats.error.empty()) {
                send({{"type", "transcript.text.done"}, {"text", transcript.text}, {"model", model},
                      {"usage", {{"type", "tokens"}, {"input_tokens", stats.prompt_tokens}, {"output_tokens", stats.generated_tokens},
                                 {"total_tokens", stats.prompt_tokens + stats.generated_tokens}}}});
            } else {
                count_model_failure(stats.error_status);
                send({{"type", "error"}, {"error", {{"message", stats.error}, {"type", error_type(stats.error_status)},
                                                    {"code", stats.error_status}}}});
            }
            sink.done();
            return false;
        });
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

void SnapLLMServer::handle_speech(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    total_requests_++;
    if (came_in_circle(req)) {
        return send_error(res, "The connected servers lead back to this one", "loop_detected", 508);
    }
    try {
        SpeechRequest request;
        std::string error;
        if (!read_speech_request(json::parse(req.body), request, error)) return send_error(res, error);
        const ModelChoice choice = pick_speech_models(request.model, SpeechKind::Speaks, caller, res);
        if (choice.models.empty()) return;
        ChatOptions options;
        bill_to(options, caller, req);
        options.via = req.get_header_value(RemoteServers::kViaHeader);

        // The instructions are only for other servers, but the rules are the same for all
        auto guard = guardrails_->check({request.input, request.instructions});
        Attempt attempt;
        attempt.operation = "speech";
        attempt.wanted = [&req] { return !req.is_connection_closed(); };
        attempt.texts = 1;
        attempt.bytes = [&] { return request.input.size() + request.instructions.size(); };
        std::string sound, type, model;
        ChatStats stats;
        attempt.run = [&](const std::string& name, bool remote, const std::function<void()>&) {
            const auto allowed = guard.look(place_of(name, remote));
            if (is_refused(allowed, stats)) return;
            SpeechRequest checked = request;
            if (allowed.texts) {
                checked.input = (*allowed.texts)[0];
                checked.instructions = (*allowed.texts)[1];
            }
            if (remote) {
                ChatOptions limited = options;
                if (allowed.stay_in_network) limited.allow_cloud = false;
                return remote_->speak(name, checked, limited, sound, type, stats);
            }
            std::vector<int16_t> samples;
            int rate = 0;
            add_result(stats, speech_->speak(name, checked, [&req] { return !req.is_connection_closed(); }, samples, rate));
            if (!stats.error.empty()) return;
            const bool plain = checked.format == "pcm";
            sound = plain ? pcm_bytes(samples) : wav_file(samples, rate);
            type = plain ? "audio/pcm;rate=" + std::to_string(rate) : "audio/wav";
        };
        const bool share = choice.mode == RouteMode::Share && choice.models.size() > 1;
        run_with_fallback(choice, {}, share ? routing_cursor_.fetch_add(1, std::memory_order_relaxed) : 0,
                          attempt, options, stats, model);
        finish_audio(caller, model, stats);
        if (!stats.error.empty()) return send_error(res, stats.error, error_type(stats.error_status), stats.error_status);
        res.set_header("X-SnapLLM-Model", model);
        res.status = 200;
        res.set_content(std::move(sound), type);
    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

}  // namespace snapllm
