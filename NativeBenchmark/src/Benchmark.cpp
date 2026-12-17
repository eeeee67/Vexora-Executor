#include "Benchmark.hpp"

#include <stdexcept>

namespace nativebenchmark {

Benchmark::Benchmark(Logger& logger) : logger_(logger) {}

Benchmark::Result Benchmark::Run(int iterations, int workers) {
    Result result;
    result.iterations = iterations;
    try {
        if (iterations <= 0) throw std::invalid_argument("Iterations must be positive.");

        auto start = std::chrono::steady_clock::now();
        TaskQueue queue(workers); // RAII: workers are joined on scope exit (graceful shutdown)

        for (int i = 0; i < iterations; ++i) {
            int index = i;
            queue.Enqueue([index]() {
                // Small computation to simulate work.
                long sum = 0;
                for (int j = 0; j < 1000; ++j) sum += j + index;
                if (sum == -1) throw std::runtime_error("unexpected overflow"); // never triggered, but exercises error path
            });
        }

        bool completed = queue.WaitForCompletion(10000);
        auto end = std::chrono::steady_clock::now();
        result.totalMs = std::chrono::duration<double, std::milli>(end - start).count();
        result.success = completed && queue.PendingCount() == 0;
        if (!result.success) result.errorMessage = "Task queue did not complete within timeout.";
        logger_.Info("Benchmark finished: " + std::to_string(iterations) + " iterations in " +
                     std::to_string(result.totalMs) + " ms (success=" + (result.success ? "true" : "false") + ")");
    } catch (const std::exception& ex) {
        result.success = false;
        result.errorMessage = ex.what();
        logger_.Error(std::string("Benchmark failed: ") + ex.what());
    }
    return result;
}

} // namespace nativebenchmark