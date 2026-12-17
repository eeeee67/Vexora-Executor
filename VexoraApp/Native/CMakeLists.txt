cmake_minimum_required(VERSION 3.23)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../Directory.Build.props" release_properties)
string(REGEX MATCH "<Version>([0-9]+)\\.([0-9]+)\\.([0-9]+)</Version>" release_match "${release_properties}")
if(NOT release_match)
    message(FATAL_ERROR "Expected a semantic version in Directory.Build.props")
endif()
project(VexoraNative VERSION "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}" LANGUAGES C CXX RC)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Vexora requires Windows x64")
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# Keep the statically linked CRT free of compiler TLS so the DLL can be
# manual-mapped without a loader-allocated TLS slot.
add_compile_options(/Zc:threadSafeInit-)
# RobloxPlayerBeta 0.751's Luau VM layout and field encodings. This tree is
# compiled into VexoraRuntime so scripts can run against the live Roblox Lua
# state while standalone mode still uses the same compiler/interpreter.
file(GLOB_RECURSE VEXORA_LUAU_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/VexoraLuau/Ast/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/VexoraLuau/Bytecode/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/VexoraLuau/Common/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/VexoraLuau/Compiler/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/VexoraLuau/VM/src/*.cpp")
add_library(VexoraLuau STATIC ${VEXORA_LUAU_SOURCES})
target_compile_features(VexoraLuau PUBLIC cxx_std_17)
target_include_directories(VexoraLuau PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/VexoraLuau/Common/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/VexoraLuau/Ast/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/VexoraLuau/VM/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/VexoraLuau/VM/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/VexoraLuau/Bytecode/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/VexoraLuau/Compiler/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/VexoraLuau")
# Manual mapping does not allocate a loader TLS slot. TimeTrace only uses its
# thread_local context when the optional time-tracing debug flag is enabled, so
# compile it with static storage; together with the CRT option above this keeps
# the runtime DLL free of TLS.
target_compile_definitions(VexoraLuau PRIVATE thread_local=static _ALLOW_KEYWORD_MACROS)
target_compile_options(VexoraLuau PRIVATE /bigobj)

add_library(VexoraRuntime SHARED VexoraRuntime.cpp)
target_compile_features(VexoraRuntime PRIVATE cxx_std_17)
target_compile_definitions(VexoraRuntime PRIVATE VEXORA_RUNTIME_EXPORTS
    VEXORA_RUNTIME_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    VEXORA_RUNTIME_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    VEXORA_RUNTIME_VERSION_PATCH=${PROJECT_VERSION_PATCH})
target_link_libraries(VexoraRuntime PRIVATE VexoraLuau)
configure_file(HostVersion.rc.in HostVersion.rc @ONLY)
add_executable(VexoraHost VexoraHost.cpp "${CMAKE_CURRENT_BINARY_DIR}/HostVersion.rc")
target_compile_features(VexoraHost PRIVATE cxx_std_17)
configure_file(InjectorVersion.rc.in InjectorVersion.rc @ONLY)
add_executable(VexoraInjector VexoraInjector.cpp "${CMAKE_CURRENT_BINARY_DIR}/InjectorVersion.rc")
target_compile_features(VexoraInjector PRIVATE cxx_std_17)
install(TARGETS VexoraHost VexoraRuntime VexoraInjector RUNTIME DESTINATION .)
install(FILES VexoraLuau/LICENSE.txt DESTINATION . RENAME Luau-LICENSE.txt)
