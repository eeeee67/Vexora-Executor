#pragma once

#include <string>
#include <chrono>
#include "Logger.hpp"
#include "TaskQueue.hpp"

namespace nativebenchmark {

/// Runs a benchmark over N iterations using an async task queue. RAII for the logger and queue.
class Benchmark {
public:
    explicit Benchmark(Logger& logger);
    ~Benchmark() = default;

    struct Result {
        int iterations = 0;
        double totalMs = 0.0;
        bool success = false;
        std::string errorMessage;
    };

    // Runs `iterations` tasks, each doing a small computation. Returns the result.
    Result Run(int iterations, int workers = 2);

private:
    Logger& logger_;
};

} // namespace nativebenchmark