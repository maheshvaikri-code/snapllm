// Requests, replies and cutting of audio. Needs no model.

#include "snapllm/audio_request.h"

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace snapllm;
using nlohmann::json;
using Format = TranscriptionRequest::Format;
using Fields = std::vector<std::pair<std::string, std::string>>;

static int failures = 0;

static void check_that(bool ok, const std::string& what, const std::string& details = "") {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << " " << details << "\n";
}

static void test_transcription_requests() {
    TranscriptionRequest request;
    std::string error;
    check_that(read_transcription_request({{"model", "ears"}, {"language", "de"}, {"prompt", "SnapLLM"}, {"response_format", "srt"},
                                           {"temperature", "0.2"}, {"stream", "false"}, {"chunking_strategy", "auto"}}, request, error),
               "a request", error);
    check_that(request.model == "ears" && request.language == "de" && request.format == Format::Srt && request.needs_times() &&
                   std::abs(request.temperature - 0.2) < 1e-9, "its values");
    const std::vector<Fields> wrong = {
        {}, {{"model", ""}}, {{"model", "a"}, {"response_format", "xml"}}, {{"model", "a"}, {"response_format", "diarized_json"}},
        {{"model", "a"}, {"temperature", "2"}}, {{"model", "a"}, {"temperature", "nan"}}, {{"model", "a"}, {"temperature", "0.1x"}},
        {{"model", "a"}, {"language", "German"}}, {{"model", "a"}, {"language", "<|"}}, {{"model", "a"}, {"stream", "yes"}},
        {{"model", "a"}, {"stream", "true"}, {"response_format", "vtt"}}, {{"model", "a"}, {"timestamp_granularities[]", "word"}},
        {{"model", "a"}, {"file", "text"}}, {{"model", "a"}, {"prompt", std::string(20000, 'x')}}};
    Fields many = {{"model", "a"}};
    for (int i = 0; i < 100; ++i) many.emplace_back("keywords[]", std::string(1000, '<'));
    TranscriptionRequest too_long;
    check_that(!read_transcription_request(many, too_long, error) && too_long.prompt.size() < 20000, "many keywords");
    for (size_t i = 0; i < wrong.size(); ++i) {
        TranscriptionRequest ignored;
        check_that(!read_transcription_request(wrong[i], ignored, error) && !error.empty(), "wrong request", std::to_string(i));
    }
}

static void test_transcription_replies() {
    const Transcript said{"Hi. Bye.", "english", 3661.5, {{0.0, 1.25, "Hi."}, {3600.0, 3661.5, "Bye\n\n--> now."}}};
    const json plain = json::parse(transcription_reply(said, Format::Json, 10, 5));
    check_that(plain["text"] == "Hi. Bye." && plain["usage"]["total_tokens"] == 15, "json", plain.dump());
    const json verbose = json::parse(transcription_reply(said, Format::VerboseJson, 10, 5));
    check_that(verbose["segments"].size() == 2 && verbose["segments"][1]["id"] == 1 && verbose["usage"]["seconds"] == 3662, "verbose_json", verbose.dump());
    const std::string srt = transcription_reply(said, Format::Srt, 0, 0);
    check_that(srt == "1\n00:00:00,000 --> 00:00:01,250\nHi.\n\n2\n01:00:00,000 --> 01:01:01,500\nBye -> now.\n\n", "srt", srt);
    const std::string vtt = transcription_reply(said, Format::Vtt, 0, 0);
    check_that(vtt.rfind("WEBVTT\n\n00:00:00.000 --> 00:00:01.250\nHi.\n", 0) == 0, "vtt", vtt);
    check_that(transcription_reply(said, Format::Text, 0, 0) == "Hi. Bye.\n", "text");

    Transcript read;
    size_t in = 0, out = 0;
    std::string error;
    check_that(read_transcription_reply(verbose.dump(), true, read, in, out, error) && read.parts.size() == 2 && read.language == "english", "reads its own reply", error);
    read = {};
    check_that(read_transcription_reply(plain.dump(), false, read, in, out, error) && in == 10 && out == 5, "usage of another server");
    check_that(!read_transcription_reply(plain.dump(), true, read, in, out, error), "no times");
    for (const char* bad : {"", "[]", "{}", "{\"text\": 5}", "nonsense"}) {
        check_that(!read_transcription_reply(bad, false, read, in, out, error), "wrong reply", bad);
    }
    read = {};
    check_that(read_transcription_reply("{\"text\":\"a\",\"segments\":[5,{\"text\":1},{\"text\":\"b\",\"start\":\"x\",\"end\":-5}],"
                                        "\"usage\":{\"input_tokens\":-1}}", true, read, in, out, error) && read.parts.size() == 1 &&
                   read.parts[0].end == 0.0 && in == 0, "strange values of another server");
}

static void test_speech_requests() {
    SpeechRequest request;
    std::string error;
    check_that(read_speech_request({{"model", "mouth"}, {"input", "Hello"}, {"voice", {{"id", "alloy"}}}, {"speed", 1.5}, {"response_format", "wav"}}, request, error) &&
                   request.voice == "alloy" && request.speed == 1.5, "a request", error);
    for (const json& wrong : std::vector<json>{
             json::array(), json::object(), {{"model", "m"}}, {{"model", "m"}, {"input", " \n"}}, {{"model", "m"}, {"input", 5}},
             {{"model", "m"}, {"input", std::string(4097, 'a')}}, {{"model", "m"}, {"input", "a"}, {"speed", 5}},
             {{"model", "m"}, {"input", "a"}, {"speed", "1"}}, {{"model", "m"}, {"input", "a"}, {"response_format", "ogg"}},
             {{"model", "m"}, {"input", "a"}, {"voice", {{"name", "x"}}}}, {{"model", "m"}, {"input", "a"}, {"language", "DE"}},
             {{"model", "m"}, {"input", "a"}, {"stream_format", "sse"}}}) {
        SpeechRequest ignored;
        check_that(!read_speech_request(wrong, ignored, error), "wrong request", wrong.dump().substr(0, 100));
    }
    check_that(language_name("de") == "german" && language_name("xx").empty(), "names of languages");
    check_that(language_code_of("Hello") == "en" && language_code_of("\u4F60\u597D") == "zh" && language_code_of("\u3053\u3093\u306B\u3061\u306F") == "ja" &&
                   language_code_of("\uC548\uB155") == "ko" && language_code_of("\u041F\u0440\u0438\u0432\u0435\u0442") == "ru" &&
                   language_code_of("\xE4\xBD") == "en", "languages by letters");
    const std::string wav = wav_file({0, 1, -2}, 24000);
    check_that(wav.size() == 50 && wav.substr(0, 4) == "RIFF" && wav.substr(44) == std::string("\0\0\1\0\xFE\xFF", 6), "a WAV file");
}

static void test_cutting() {
    constexpr int kRate = 1000;
    const auto sound = [](std::vector<float>& samples, int count, float volume) {
        for (int i = 0; i < count; ++i) samples.push_back(i % 2 == 0 ? volume : -volume);
    };
    std::vector<float> samples;
    check_that(split_at_pauses(samples, kRate, 5000).empty(), "nothing");
    sound(samples, 60000, 0.0f);
    check_that(split_at_pauses(samples, kRate, 5000).empty(), "silence");
    samples.clear();
    sound(samples, 4000, 0.5f);
    sound(samples, 300, 0.01f);
    sound(samples, 4000, 0.5f);
    auto cut = split_at_pauses(samples, kRate, 5000);
    check_that(cut.size() == 2 && cut[0].end >= 4000 && cut[0].end <= 4300 && cut[1].begin == cut[0].end && cut[1].end == samples.size(), "at a pause");
    samples.clear();
    sound(samples, 23456, 0.5f);
    cut = split_at_pauses(samples, kRate, 5000);
    size_t expected = 0;
    for (const auto& stretch : cut) {
        check_that(stretch.begin == expected && stretch.end > stretch.begin && stretch.end - stretch.begin <= 5000, "without pauses, nothing is lost");
        expected = stretch.end;
    }
    check_that(expected == samples.size(), "up to the end");
    samples.assign(3000, NAN);
    check_that(split_at_pauses(samples, kRate, 5000).empty(), "not a number");

    const auto pieces = split_sentences("One two. Three four! Five", 10);
    check_that(pieces == std::vector<std::string>{"One two.", "Three", "four! Five"}, "sentences", json(pieces).dump());
    std::string joined;
    for (const auto& piece : split_sentences(std::string("\u4F60\u597D\u4F60\u597D\u4F60\u597D"), 7)) {
        check_that(piece.size() == 6, "whole letters", std::to_string(piece.size()));
        joined += piece;
    }
    check_that(joined.size() == 18, "all letters");
    check_that(split_sentences("  ", 10).empty() && split_sentences("a", 10).size() == 1, "short texts");
    check_that(split_sentences(std::string(50, '\x80'), 10).size() < 50, "broken letters end");
}

static void test_sound_types() {
    for (const char* good : {"audio/mpeg", "audio/wav", "audio/pcm;rate=24000", "audio/L16; rate=24000"}) {
        check_that(sound_type(good) == good, "a sound", good);
    }
    for (const std::string& bad : {std::string(), std::string("audio/"), std::string("text/html"), std::string("image/svg+xml"),
                                   std::string("audio/wav\r\nSet-Cookie: a=b"), std::string("audio/wav, text/html"),
                                   std::string("audio/\"x\""), "audio/" + std::string(200, 'x')}) {
        check_that(sound_type(bad).empty(), "not a sound", bad);
    }
}

int main() {
    test_transcription_requests();
    test_transcription_replies();
    test_speech_requests();
    test_cutting();
    test_sound_types();
    if (failures == 0) std::cout << "All audio request tests passed\n";
    return failures == 0 ? 0 : 1;
}
