#include "test_framework.hpp"
#include "Logger.hpp"
#include "Benchmark.hpp"

int nativebenchmark::tests::RunBenchmarkTests() {
    int passed = 0;

    // Test 1: normal operation — benchmark runs and reports success with positive timing.
    try {
        nativebenchmark::Logger logger;
        nativebenchmark::Benchmark benchmark(logger);
        auto result = benchmark.Run(50, 2);
        if (Assert(result.success && result.iterations == 50 && result.totalMs >= 0.0, "normal benchmark succeeds with positive timing")) passed++;
    } catch (const std::exception& ex) {
        Assert(false, "normal benchmark threw: " + std::string(ex.what()));
    }

    // Test 2: error handling — invalid iterations (<=0) produce a graceful failure with an error message.
    try {
        nativebenchmark::Logger logger;
        nativebenchmark::Benchmark benchmark(logger);
        auto result = benchmark.Run(0, 2);
        if (Assert(!result.success && !result.errorMessage.empty(), "invalid iterations produce graceful failure with error message")) passed++;
    } catch (const std::exception& ex) {
        Assert(false, "error-handling benchmark threw: " + std::string(ex.what()));
    }

    // Test 3: concurrency — multiple workers process many iterations and all complete.
    try {
        nativebenchmark::Logger logger;
        nativebenchmark::Benchmark benchmark(logger);
        auto result = benchmark.Run(200, 4);
        if (Assert(result.success && result.iterations == 200, "concurrent benchmark completes all iterations")) passed++;
    } catch (const std::exception& ex) {
        Assert(false, "concurrency benchmark threw: " + std::string(ex.what()));
    }

    return passed;
}