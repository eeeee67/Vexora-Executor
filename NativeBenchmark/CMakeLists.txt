cmake_minimum_required(VERSION 3.23)
project(NativeBenchmark VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "NativeBenchmark requires Windows x64")
endif()

add_executable(nativebenchmark src/main.cpp src/Logger.cpp src/TaskQueue.cpp src/Benchmark.cpp)
target_compile_features(nativebenchmark PRIVATE cxx_std_20)
target_include_directories(nativebenchmark PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(nativebenchmark-tests tests/main.cpp tests/test_logger.cpp tests/test_taskqueue.cpp tests/test_benchmark.cpp src/Logger.cpp src/TaskQueue.cpp src/Benchmark.cpp)
target_compile_features(nativebenchmark-tests PRIVATE cxx_std_20)
target_include_directories(nativebenchmark-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/tests)

enable_testing()
add_test(NAME logger   COMMAND nativebenchmark-tests --logger)
add_test(NAME taskqueue COMMAND nativebenchmark-tests --taskqueue)
add_test(NAME benchmark COMMAND nativebenchmark-tests --benchmark)