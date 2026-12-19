# PC and on-device tests for the speech core and the TTS settings. No game, Unity
# or QPM dependencies beyond RapidJSON headers. Run via tests/RunSpeechTests.ps1.
cmake_minimum_required(VERSION 3.22)
project(speech_tests LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(SPEECH_SANITIZE "" CACHE STRING "Sanitizer list passed to -fsanitize, empty for none")
if(SPEECH_SANITIZE)
    add_compile_options(-fsanitize=${SPEECH_SANITIZE} -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${SPEECH_SANITIZE})
    # The vptr check reports false positives with a statically linked C++ runtime.
    if(ANDROID AND SPEECH_SANITIZE MATCHES "undefined")
        add_compile_options(-fno-sanitize=vptr)
        add_link_options(-fno-sanitize=vptr)
    endif()
endif()

set(PROJECT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
add_subdirectory("${PROJECT_ROOT}/tts/core" core)

add_executable(core_tests
    core_tests.cpp
    test_text.cpp
    test_policy.cpp
    test_queue.cpp
    test_output.cpp
    test_service.cpp
    test_load_monitor.cpp
    test_panel_icons.cpp
    test_settings_data.cpp)
target_link_libraries(core_tests PRIVATE bstts_core)
# Speech/SettingsData.hpp is the game-side file under test.
target_include_directories(core_tests PRIVATE "${PROJECT_ROOT}/include")
target_include_directories(core_tests SYSTEM PRIVATE
    "${PROJECT_ROOT}/bs-1.40.8/extern/includes/beatsaber-hook/shared/rapidjson/include")
target_compile_options(core_tests PRIVATE -Wall -Wextra)
if(ANDROID)
    # A static libc++ keeps the pushed test binary self-contained.
    target_link_options(core_tests PRIVATE -static-libstdc++)
endif()
