cmake_minimum_required(VERSION 3.21...3.31)

project(oorin_stt
    VERSION 0.1.0
    DESCRIPTION "Oorin live speech-to-text engine"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
endif()
if(NOT CMAKE_LIBRARY_OUTPUT_DIRECTORY)
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
endif()

option(OOORIN_BUILD_TESTS "Build the STT engine tests" ON)
option(OOORIN_WITH_AUDIO_CPP "Build the audio.cpp streaming ASR backend" ON)
option(OOORIN_AUDIO_CPP_DEPLOYMENT "Embed audio.cpp model specs in the runtime" ON)
set(OOORIN_AUDIO_CPP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../audio.cpp"
    CACHE PATH "audio.cpp source checkout")

if(OOORIN_WITH_AUDIO_CPP AND NOT EXISTS "${OOORIN_AUDIO_CPP_DIR}/CMakeLists.txt")
    message(WARNING
        "audio.cpp checkout not found at '${OOORIN_AUDIO_CPP_DIR}'. "
        "Building the engine without the real ASR backend. "
        "Set -DOOORIN_AUDIO_CPP_DIR=<path> or -DOOORIN_WITH_AUDIO_CPP=OFF.")
    set(OOORIN_WITH_AUDIO_CPP OFF)
endif()

find_package(Threads REQUIRED)

include(FetchContent)

FetchContent_Declare(
    nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
)
FetchContent_MakeAvailable(nlohmann_json)

add_library(oorin_stt_core STATIC
    src/types.cpp
    src/log.cpp
    src/protocol.cpp
    src/balloonizer.cpp
    src/json.cpp
    src/config.cpp
    src/socket.cpp
    src/wav.cpp
    src/scripted_asr.cpp
    src/ordered_output.cpp
    src/sink.cpp
    src/engine.cpp
    src/ingest_server.cpp
    src/replay.cpp
)

target_link_libraries(oorin_stt_core PUBLIC
    nlohmann_json::nlohmann_json
    Threads::Threads
)

if(MSVC)
    target_compile_options(oorin_stt_core PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
else()
    target_compile_options(oorin_stt_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(OOORIN_WITH_AUDIO_CPP)
    set(AUDIOCPP_MODEL_SET custom CACHE STRING "audio.cpp model composite" FORCE)
    set(AUDIOCPP_MODELS cohere_asr2 CACHE STRING "audio.cpp models" FORCE)
    if(OOORIN_AUDIO_CPP_DEPLOYMENT)
        set(AUDIOCPP_DEPLOYMENT_BUILD ON CACHE BOOL "Embed audio.cpp model specs")
    endif()
    set(AUDIOCPP_BUILD_C_API OFF CACHE BOOL "Build the audio.cpp C ABI" FORCE)
    set(AUDIOCPP_BUILD_C_API_STATIC OFF CACHE BOOL "Build the audio.cpp static C ABI" FORCE)
    set(AUDIOCPP_BUILD_NATIVE_MODEL_MANAGER OFF CACHE BOOL "" FORCE)
    set(ENGINE_ENABLE_CUDA OFF CACHE BOOL "Build ggml with CUDA")
    set(ENGINE_ENABLE_HIP OFF CACHE BOOL "Build ggml with HIP")
    set(ENGINE_ENABLE_VULKAN OFF CACHE BOOL "Build ggml with Vulkan")
    set(ENGINE_ENABLE_WEBGPU OFF CACHE BOOL "Build ggml with WebGPU")
    set(ENGINE_ENABLE_SYCL OFF CACHE BOOL "Build ggml with SYCL")
    set(ENGINE_ENABLE_METAL OFF CACHE BOOL "Build ggml with Metal")
    set(ENGINE_ENABLE_RKNN OFF CACHE BOOL "Build the Rockchip NPU path")
    set(ENGINE_ENABLE_ANE OFF CACHE BOOL "Build Apple Neural Engine support")
    set(ENGINE_ENABLE_NEON OFF CACHE BOOL "Build the NEON library")

    add_subdirectory("${OOORIN_AUDIO_CPP_DIR}"
                     "${CMAKE_BINARY_DIR}/_audio_cpp"
                     EXCLUDE_FROM_ALL)

    if(MSVC AND MSVC_VERSION LESS 1930)
        message(WARNING
            "MSVC 2019 cannot compile audio.cpp's RMVPE pitch extractor "
            "(C3493). Apply the one-line compatibility patch described in "
            "stt-engine/README.md, or build audio.cpp with MSVC 2022+.")
    endif()

    add_library(oorin_stt_audio_cpp STATIC src/audiocpp/asr_audio_cpp.cpp)
    target_include_directories(oorin_stt_audio_cpp PRIVATE
        "${OOORIN_AUDIO_CPP_DIR}/include"
    )
    target_link_libraries(oorin_stt_audio_cpp PUBLIC
        oorin_stt_core
    PRIVATE
        engine_runtime
        ggml
    )
    target_compile_definitions(oorin_stt_audio_cpp PUBLIC OORIN_HAVE_AUDIO_CPP=1)
    if(MSVC)
        target_compile_options(oorin_stt_audio_cpp PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
    else()
        target_compile_options(oorin_stt_audio_cpp PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

add_executable(oorin-stt-engine src/application/stt_engine_main.cpp)
target_link_libraries(oorin-stt-engine PRIVATE oorin_stt_core)
if(OOORIN_WITH_AUDIO_CPP)
    target_link_libraries(oorin-stt-engine PRIVATE oorin_stt_audio_cpp)
endif()

add_executable(oorin-stt-replay src/application/stt_replay_main.cpp)
target_link_libraries(oorin-stt-replay PRIVATE oorin_stt_core)
if(OOORIN_WITH_AUDIO_CPP)
    target_link_libraries(oorin-stt-replay PRIVATE oorin_stt_audio_cpp)
endif()

if(OOORIN_BUILD_TESTS)
    enable_testing()
    include(FetchContent)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.tar.gz
    )
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    add_executable(oorin_stt_tests
        tests/test_types.cpp
        tests/test_protocol.cpp
        tests/test_wav.cpp
        tests/test_balloonizer.cpp
        tests/test_config.cpp
        tests/test_ordered_output.cpp
        tests/test_sink.cpp
        tests/test_engine.cpp
        tests/test_ingest_server.cpp
        tests/test_replay.cpp
        tests/audiocpp/test_audio_cpp.cpp
    )
    
    target_include_directories(oorin_stt_tests PUBLIC src)

    target_link_libraries(oorin_stt_tests PRIVATE
        oorin_stt_core
        GTest::gtest_main
    )
    if(OOORIN_WITH_AUDIO_CPP)
        target_link_libraries(oorin_stt_tests PRIVATE oorin_stt_audio_cpp)
    endif()
    include(GoogleTest)
    gtest_discover_tests(oorin_stt_tests DISCOVERY_MODE PRE_TEST)
endif()
