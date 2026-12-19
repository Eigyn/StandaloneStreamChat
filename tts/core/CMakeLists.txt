# Engine-agnostic speech logic, from BSTTS. Depends only on the C++20 standard library,
# so it can be tested without the game, Unity or a headset (see tests/RunSpeechTests.ps1).
add_library(bstts_core STATIC
    src/load_monitor.cpp
    src/message_policy.cpp
    src/panel_icons.cpp
    src/replay.cpp
    src/speech_output.cpp
    src/speech_queue.cpp
    src/speech_service.cpp
    src/text_normalizer.cpp)
target_include_directories(bstts_core PUBLIC include)
target_compile_features(bstts_core PUBLIC cxx_std_20)
target_compile_options(bstts_core PRIVATE -Wall -Wextra -Wshadow -fPIC -ffunction-sections -fdata-sections)
