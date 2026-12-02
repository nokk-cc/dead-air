cmake_minimum_required(VERSION 3.22)

# macOS: build universal binaries (Apple Silicon + Intel). Ignored elsewhere.
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "")
# Windows: link the C++ runtime statically so the .exe runs on PCs without the VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

project(DeadAir VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---- JUCE -------------------------------------------------------------------
# Fetched automatically. To use a local checkout instead, configure with
#   -DFETCHCONTENT_SOURCE_DIR_JUCE=/path/to/JUCE
include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        9.0.6
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(JUCE)

# ---- The app ----------------------------------------------------------------
juce_add_gui_app(DeadAir
    PRODUCT_NAME "DeadAir"
    COMPANY_NAME "Nokk Music"
    COMPANY_COPYRIGHT "Copyright (c) 2026 Nokk Music"
    BUNDLE_ID    com.nokkmusic.deadair   # reverse-DNS id; ideally matches a domain you own
    VERSION      ${PROJECT_VERSION})

target_sources(DeadAir PRIVATE
    Source/App/Main.cpp
    Source/App/MainComponent.cpp
    Source/App/WaveformView.cpp)

target_compile_definitions(DeadAir PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_ASIO=1                          # Windows: ASIO drivers for audio interfaces (bundled SDK, GPLv3)
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:DeadAir,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:DeadAir,JUCE_VERSION>")

target_link_libraries(DeadAir
    PRIVATE
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# ---- Engine tests (no JUCE needed) ------------------------------------------
enable_testing()
add_executable(edit_tests tests/EditTests.cpp)
target_include_directories(edit_tests PRIVATE Source)
add_test(NAME edit_tests COMMAND edit_tests)

# Real files on disk through the same read / analyse / export code the app uses.
juce_add_console_app(io_test PRODUCT_NAME "io_test")
target_sources(io_test PRIVATE tests/IoTest.cpp)
target_include_directories(io_test PRIVATE Source)
target_compile_definitions(io_test PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(io_test PRIVATE juce::juce_audio_formats PUBLIC juce::juce_recommended_config_flags)
add_test(NAME io_test COMMAND io_test)
