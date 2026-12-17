#pragma once

#include <iostream>
#include <string>

namespace nativebenchmark { namespace tests {

// Simple self-contained assertion helper. Returns false on failure (prints message).
inline bool Assert(bool condition, const std::string& message) {
    if (!condition) {
        std::cout << "  FAIL: " << message << '\n';
        return false;
    }
    return true;
}

int RunLoggerTests();
int RunTaskQueueTests();
int RunBenchmarkTests();

} // namespace tests } // namespace nativebenchmark