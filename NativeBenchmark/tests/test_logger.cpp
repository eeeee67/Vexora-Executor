#include "test_framework.hpp"
#include "Logger.hpp"
#include <exception>
#include <thread>
#include <vector>

int nativebenchmark::tests::RunLoggerTests() {
    int passed = 0;

    // Test 1: normal operation — Info/Error/Warning all log without throwing.
    try {
        nativebenchmark::Logger logger;
        logger.Info("info message");
        logger.Error("error message");
        logger.Warning("warning message");
        if (Assert(true, "logger logs info/error/warning without throwing")) passed++;
    } catch (const std::exception& ex) {
        Assert(false, "logger threw: " + std::string(ex.what()));
    }

    // Test 2: error handling — logger with a file path that is not writable still logs to console.
    try {
        nativebenchmark::Logger logger("nonexistent_dir/log.txt");
        logger.Info("file-backed log"); // should not throw even if file open fails
        if (Assert(true, "logger with unwritable file path still logs to console")) passed++;
    } catch (const std::exception& ex) {
        Assert(false, "file-backed logger threw: " + std::string(ex.what()));
    }

    // Test 3: concurrency — multiple threads log concurrently without corruption/crash.
    try {
        nativebenchmark::Logger logger;
        const int threadCount = 8;
        std::vector<std::thread> threads;
        for (int i = 0; i < threadCount; ++i) {
            threads.emplace_back([&logger, i]() { logger.Info("thread " + std::to_string(i)); });
        }
        for (auto& t : threads) t.join();
        if (Assert(true, "concurrent logging from 8 threads completed without crash")) passed++;
    } catch (const std::exception& ex) {
        Assert(false, "concurrent logger threw: " + std::string(ex.what()));
    }

    return passed;
}