#include "Logger.hpp"

#include <iostream>
#include <iomanip>
#include <sstream>
#include <ctime>

namespace nativebenchmark {

static std::string timestamp() {
    auto now = std::chrono::system_clock::now();
    auto secs = std::chrono::time_point_cast<std::chrono::seconds>(now);
    time_t t = static_cast<time_t>(secs.time_since_epoch().count());
    std::ostringstream out;
    out << std::put_time(std::localtime(&t), "%Y-%m-%d %H:%M:%S");
    return out.str();
}

Logger::Logger(std::string logFile) {
    if (!logFile.empty()) file_.open(logFile, std::ios::app);
}

Logger::~Logger() = default;

void Logger::Info(const std::string& message)   { Log("INFO",    message); }
void Logger::Error(const std::string& message)  { Log("ERROR",   message); }
void Logger::Warning(const std::string& message){ Log("WARNING", message); }

void Logger::Log(const std::string& level, const std::string& message) {
    // RAII: the lock is released automatically when this scope exits.
    std::lock_guard<std::mutex> guard(mutex_);
    auto line = "[" + timestamp() + "] [" + level + "] " + message;
    std::cout << line << '\n';
    if (file_.is_open()) file_ << line << '\n';
}

} // namespace nativebenchmark