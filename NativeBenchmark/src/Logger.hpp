#pragma once

#include <mutex>
#include <string>
#include <fstream>
#include <chrono>

namespace nativebenchmark {

/// Thread-safe logger. RAII for the mutex guard and optional file stream.
class Logger {
public:
    explicit Logger(std::string logFile = "");
    ~Logger();

    void Info(const std::string& message);
    void Error(const std::string& message);
    void Warning(const std::string& message);

private:
    void Log(const std::string& level, const std::string& message);

    std::mutex mutex_;
    std::ofstream file_;
};

} // namespace nativebenchmark