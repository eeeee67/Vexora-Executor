#include <iostream>
#include <string>
#include "Logger.hpp"
#include "Benchmark.hpp"

int main(int argc, char** argv) {
    nativebenchmark::Logger logger; // RAII for the optional file stream and mutex guard

    int iterations = 100;
    int workers = 2;
    if (argc >= 2) {
        try { iterations = std::stoi(argv[1]); } catch (...) { /* keep default */ }
    }
    if (argc >= 3) {
        try { workers = std::stoi(argv[2]); } catch (...) { /* keep default */ }
    }

    logger.Info("NativeBenchmark starting: iterations=" + std::to_string(iterations) + ", workers=" + std::to_string(workers));

    nativebenchmark::Benchmark benchmark(logger); // RAII for the queue and logger reference
    auto result = benchmark.Run(iterations, workers);

    if (result.success) {
        std::cout << "SUCCESS: " + std::to_string(result.iterations) + " iterations in " +
                   std::to_string(result.totalMs) + " ms\n";
        return 0;
    } else {
        std::cout << "FAILURE: " << result.errorMessage << '\n';
        return 1;
    }
}