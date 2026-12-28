/**
 * @file log_line.h
 * @brief Writes log lines in one piece
 */

#pragma once

#include <iostream>
#include <mutex>
#include <sstream>
#include <utility>

namespace snapllm {

/// Use it like std::cout or std::cerr. The text is written at the end of the statement, so
/// that lines of requests at the same time do not mix.
class LogLine {
public:
    explicit LogLine(std::ostream& output = std::cout) : output_(output) {}
    LogLine(const LogLine&) = delete;
    LogLine& operator=(const LogLine&) = delete;
    ~LogLine() {
        try {
            const std::string text = text_.str();
            static std::mutex mutex;
            std::lock_guard<std::mutex> lock(mutex);
            // Unlike <<, this does not change the state that all users of the stream share
            output_.write(text.data(), static_cast<std::streamsize>(text.size()));
            output_.flush();
        } catch (...) {  // A lost line must not end the server
        }
    }

    template <typename T>
    LogLine& operator<<(const T& value) {
        text_ << value;
        return *this;
    }
    LogLine& operator<<(std::ostream& (*manipulator)(std::ostream&)) {
        text_ << manipulator;
        return *this;
    }

private:
    std::ostream& output_;
    std::ostringstream text_;
};

}  // namespace snapllm
