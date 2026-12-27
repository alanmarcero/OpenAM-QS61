# OpenAM-QS61 — Hardware-Level QS6.1 64-Voice Synthesizer Emulator (VST3 / AU / LV2 / Standalone)
cmake_minimum_required(VERSION 3.22)

if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
    if(NOT CMAKE_OSX_ARCHITECTURES)
        set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "" FORCE)
    endif()
endif()
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" QS61_VERSION LIMIT_COUNT 1)
string(STRIP "${QS61_VERSION}" QS61_VERSION)

project(OpenAMQS61 VERSION ${QS61_VERSION} LANGUAGES C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options($<$<AND:$<CXX_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:CXX>>:/Zc:lambda>)

include(CTest)
enable_testing()
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/OpenAMSuite.cmake)

# Pure C++17 hardware emulator core (zero JUCE dependency)
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
add_library(qs61_core STATIC
    emu/H8510.cpp
    emu/H8510Periph.cpp
    emu/H8510Disasm.cpp
    emu/SoundFontBank.cpp
    emu/VirtualSoundRom.cpp
    emu/WaveRecipes.cpp
    emu/SgAsic.cpp
    emu/FxAsic.cpp
    emu/Qs61Board.cpp)
target_link_libraries(qs61_core PUBLIC Threads::Threads)
set_target_properties(qs61_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_include_directories(qs61_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(qs61_core PRIVATE /O2 /W3)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(qs61_core PRIVATE /clang:-O3)
    endif()
else()
    target_compile_options(qs61_core PUBLIC -iquote "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_options(qs61_core PRIVATE -O3 -Wall -Wextra)
endif()

# Headless CPU and real-ROM hardware unit tests
option(QS61_BUILD_TESTS "Build H8/510 CPU and QS6.1 hardware tests" ON)
if(QS61_BUILD_TESTS)
    add_executable(test_h8510 tests/test_h8510.cpp)
    target_link_libraries(test_h8510 PRIVATE qs61_core)
    add_test(NAME qs61_cpu_h8510 COMMAND test_h8510)

    add_executable(test_qs61_hw tests/test_qs61_hw.cpp)
    target_link_libraries(test_qs61_hw PRIVATE qs61_core)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/roms/Alesis_QS6.1_v1.01_1C56.bin")
        add_test(NAME qs61_hw_rom_tests COMMAND test_qs61_hw)
    endif()
endif()

option(QS61_BUILD_PLUGIN "Build JUCE VST3 / Standalone plugin" ON)
if(QS61_BUILD_PLUGIN)
    set(QS61_JUCE_DIR "" CACHE PATH "Path to local JUCE 8 checkout (empty: FetchContent from GitHub)")
    if(QS61_JUCE_DIR)
        add_subdirectory(${QS61_JUCE_DIR} juce)
    else()
        include(FetchContent)
        FetchContent_Declare(juce
            GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
            GIT_TAG 8.0.9
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(juce)
    endif()

    set(QS61_FORMATS "" CACHE STRING "Plugin formats (default: VST3 Standalone; AU on macOS; LV2 on Linux)")
    if(QS61_FORMATS)
        set(FORMATS ${QS61_FORMATS})
    else()
        set(FORMATS VST3 Standalone)
        if(APPLE)
            list(APPEND FORMATS AU)
        elseif(UNIX)
            list(APPEND FORMATS LV2)
        endif()
    endif()

    juce_add_binary_data(Qs61PresetData
        HEADER_NAME "Qs61PresetData.h"
        NAMESPACE qs61presets
        SOURCES presets/Alan_M_QS61_Bank_A.syx)
    set_target_properties(Qs61PresetData PROPERTIES POSITION_INDEPENDENT_CODE ON)

    juce_add_plugin(OpenAMQS61
        PRODUCT_NAME "OpenAM-QS61"
        COMPANY_NAME "Alan Marcero"
        BUNDLE_ID "com.alanmarcero.openamqs61"
        PLUGIN_MANUFACTURER_CODE Amrc
        PLUGIN_CODE Qs61
        FORMATS ${FORMATS}
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT TRUE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS FALSE
        COPY_PLUGIN_AFTER_BUILD FALSE
        VST3_CATEGORIES Instrument Synth
        AU_MAIN_TYPE kAudioUnitType_MusicDevice
        LV2URI "https://github.com/alanmarcero/OpenAM-QS61"
        ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.png"
        MICROPHONE_PERMISSION_ENABLED FALSE)

    set(QS61_PLUGIN_SOURCES
        src/PluginProcessor.cpp
        src/PluginEditor.cpp
        src/ui/Qs61Artwork.cpp
        src/ui/Qs61LcdView.cpp
        src/ui/Qs61Panel.cpp)

    target_sources(OpenAMQS61 PRIVATE ${QS61_PLUGIN_SOURCES})
    target_include_directories(OpenAMQS61 PRIVATE src)
    target_compile_definitions(OpenAMQS61 PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_DISPLAY_SPLASH_SCREEN=0
        JUCE_REPORT_APP_USAGE=0)
    target_link_libraries(OpenAMQS61
        PRIVATE
            qs61_core
            Qs61PresetData
            juce::juce_audio_utils
            juce::juce_gui_extra
            $<$<PLATFORM_ID:Linux>:atomic>
        PUBLIC
            juce::juce_recommended_config_flags)
    if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(OpenAMQS61 PUBLIC /O2 /clang:-O3)
        add_library(openamqs61_clang_o3 INTERFACE)
        target_compile_options(openamqs61_clang_o3 INTERFACE /O2 /clang:-O3)
        target_link_libraries(OpenAMQS61 PUBLIC openamqs61_clang_o3)
    endif()

    openam_configure_audio_drivers(OpenAMQS61)
    openam_attach_low_latency_standalone(OpenAMQS61 "${CMAKE_CURRENT_SOURCE_DIR}/src/suite/LowLatencyStandaloneApp.cpp")
    openam_add_clap_target(OpenAMQS61 "com.alanmarcero.openamqs61" instrument synthesizer polyphonic stereo)
    openam_sign_macos_bundles(OpenAMQS61)

    option(QS61_SNAPSHOT "Build headless UI screenshot and VST3 validation tool" ON)
    if(QS61_SNAPSHOT)
        juce_add_console_app(OpenAMQS61Shot PRODUCT_NAME "OpenAMQS61Shot")
        target_sources(OpenAMQS61Shot PRIVATE tools/snapshot.cpp ${QS61_PLUGIN_SOURCES})
        target_include_directories(OpenAMQS61Shot PRIVATE src)
        target_compile_definitions(OpenAMQS61Shot PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_DISPLAY_SPLASH_SCREEN=0
            JUCE_REPORT_APP_USAGE=0
            JUCE_STANDALONE_APPLICATION=1
            JucePlugin_Build_Standalone=0
            JucePlugin_VersionString="${QS61_VERSION}"
            JUCE_PLUGINHOST_VST3=1
            JUCE_MODAL_LOOPS_PERMITTED=1)
        target_link_libraries(OpenAMQS61Shot PRIVATE
            qs61_core
            Qs61PresetData
            juce::juce_audio_utils
            juce::juce_audio_processors
            juce::juce_gui_extra
            $<$<PLATFORM_ID:Linux>:atomic>
            juce::juce_recommended_config_flags)
        add_test(NAME qs61_ui_suite_checks COMMAND OpenAMQS61Shot --verify-ui)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/roms/Alesis_QS6.1_v1.01_1C56.bin")
            add_test(NAME qs61_stuck_notes COMMAND OpenAMQS61Shot --verify-stuck-notes
                "${CMAKE_CURRENT_SOURCE_DIR}/roms/Alesis_QS6.1_v1.01_1C56.bin")
            add_test(NAME qs61_panel_buttons COMMAND OpenAMQS61Shot --verify-buttons
                "${CMAKE_CURRENT_SOURCE_DIR}/roms/Alesis_QS6.1_v1.01_1C56.bin")
        endif()
    endif()
endif()
