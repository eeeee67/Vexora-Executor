#include <iostream>
#include <string>
#include "test_framework.hpp"

int main(int argc, char** argv) {
    std::string group = (argc >= 2) ? argv[1] : "--all";
    int passed = 0, failed = 0;

    auto runGroup = [&](const std::string& name, int (*fn)()) {
        std::cout << "\n=== " << name << " ===\n";
        passed += fn(); // each RunXxxTests returns number of tests that passed
    };

    if (group == "--logger" || group == "--all") {
        std::cout << "\n=== Logger ===\n";
        int p = nativebenchmark::tests::RunLoggerTests();
        passed += p; failed += (3 - p); // 3 logger tests
    }
    if (group == "--taskqueue" || group == "--all") {
        std::cout << "\n=== TaskQueue ===\n";
        int p = nativebenchmark::tests::RunTaskQueueTests();
        passed += p; failed += (4 - p); // 4 taskqueue tests
    }
    if (group == "--benchmark" || group == "--all") {
        std::cout << "\n=== Benchmark ===\n";
        int p = nativebenchmark::tests::RunBenchmarkTests();
        passed += p; failed += (3 - p); // 3 benchmark tests
    }

    std::cout << "\nResults: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}