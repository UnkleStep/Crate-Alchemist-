cmake_minimum_required(VERSION 3.22)
project(CrateAlchemist VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(CA_BUILD_TESTS  "Build the core tests (no JUCE needed)" ON)
option(CA_BUILD_PLUGIN "Build the VST3 plugin (downloads JUCE)" OFF)

# ---------- the matching core: plain C++, no dependencies ----------
add_library(crate_core STATIC
    core/src/TrackReader.cpp
    core/src/Matcher.cpp
    core/src/Render.cpp)
target_include_directories(crate_core PUBLIC core/include)
set_target_properties(crate_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(crate_core PRIVATE /W4 /utf-8)
else()
    target_compile_options(crate_core PRIVATE -Wall -Wextra)
endif()

if(CA_BUILD_TESTS)
    enable_testing()
    add_executable(core_tests tests/core_tests.cpp)
    target_link_libraries(core_tests PRIVATE crate_core)
    add_test(NAME core_tests COMMAND core_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures)
    add_executable(reader_cli tests/reader_cli.cpp)
    target_link_libraries(reader_cli PRIVATE crate_core)
endif()

# ---------- the plugin: JUCE 8, VST3 (+ a standalone app for quick checks) ----------
if(CA_BUILD_PLUGIN)
    include(FetchContent)
    FetchContent_Declare(juce
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        8.0.15
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(juce)

    juce_add_plugin(CrateAlchemistListen
        PRODUCT_NAME "Crate Alchemist Listen"
        COMPANY_NAME "Crate Alchemist"
        BUNDLE_ID "com.cratealchemist.listen"
        PLUGIN_MANUFACTURER_CODE Crtl
        PLUGIN_CODE CaLs
        FORMATS VST3 Standalone
        IS_SYNTH FALSE
        NEEDS_MIDI_INPUT FALSE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS FALSE
        COPY_PLUGIN_AFTER_BUILD FALSE
        VST3_CATEGORIES Fx Analyzer)

    target_sources(CrateAlchemistListen PRIVATE
        plugin/Source/PluginProcessor.cpp
        plugin/Source/PluginEditor.cpp
        plugin/Source/Audition.cpp
        plugin/Source/SampleLibrary.cpp)

    target_compile_definitions(CrateAlchemistListen PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_USE_MP3AUDIOFORMAT=1
        JUCE_USE_FLAC=1)

    target_link_libraries(CrateAlchemistListen
        PRIVATE
            crate_core
            juce::juce_audio_utils
            juce::juce_dsp
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_lto_flags
            juce::juce_recommended_warning_flags)
endif()
