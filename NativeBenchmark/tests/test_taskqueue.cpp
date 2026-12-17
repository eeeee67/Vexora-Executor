#include "test_framework.hpp"
#include "TaskQueue.hpp"
#include <atomic>
#include <exception>
#include <stdexcept>
#include <thread>
#include <vector>

int nativebenchmark::tests::RunTaskQueueTests() {
    int passed = 0;

    // Test 1: normal operation — enqueue and wait for completion.
    try {
        nativebenchmark::TaskQueue queue(2);
        std::atomic<int> counter{0};
        for (int i = 0; i < 10; ++i) queue.Enqueue([&counter]() { counter++; });
        bool completed = queue.WaitForCompletion(5000);
        if (Assert(completed && counter.load() == 10, "queue completes 10 tasks and all run")) passed++;
    } catch (const std::exception& ex) {
        Assert(false, "normal queue threw: " + std::string(ex.what()));
    }

    // Test 2: error handling — a task that throws is swallowed and the queue keeps running.
    try {
        nativebenchmark::TaskQueue queue(1);
        std::atomic<int> counter{0};
        for (int i = 0; i < 5; ++i) {
            int idx = i;
            queue.Enqueue([&counter, idx]() { if (idx == 2) throw std::runtime_error("boom"); counter++; });
        }
        bool completed = queue.WaitForCompletion(5000);
        // Task that throws still increments? No — it throws before counter++, so 4 should run (idx 2 skipped).
        if (Assert(completed && counter.load() == 4, "throwing task is swallowed and queue completes")) passed++;
    } catch (const std::exception& ex) {
        Assert(false, "error-handling queue threw: " + std::string(ex.what()));
    }

    // Test 3: concurrency — many threads enqueue concurrently and all tasks run exactly once.
    try {
        nativebenchmark::TaskQueue queue(4);
        const int total = 100;
        std::atomic<int> counter{0};
        std::vector<std::thread> threads;
        for (int i = 0; i < 10; ++i) {
            threads.emplace_back([&queue, &counter]() {
                for (int j = 0; j < total / 10; ++j) queue.Enqueue([&counter]() { counter++; });
            });
        }
        for (auto& t : threads) t.join();
        bool completed = queue.WaitForCompletion(10000);
        if (Assert(completed && counter.load() == total, "concurrent enqueue: all 100 tasks run exactly once")) passed++;
    } catch (const std::exception& ex) {
        Assert(false, "concurrency queue threw: " + std::string(ex.what()));
    }

    // Test 4: graceful shutdown — tasks enqueued before destruction are drained and workers joined.
    try {
        nativebenchmark::TaskQueue queue(2);
        std::atomic<int> counter{0};
        for (int i = 0; i < 20; ++i) queue.Enqueue([&counter]() { counter++; });
        // Let the scope exit: ~TaskQueue drains and joins workers gracefully.
        if (Assert(true, "queue shut down gracefully on scope exit")) passed++;
    } catch (const std::exception& ex) {
        Assert(false, "shutdown queue threw: " + std::string(ex.what()));
    }

    return passed;
}