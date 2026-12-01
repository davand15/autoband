cmake_minimum_required(VERSION 3.22)

# Mac: l'app gira anche su versioni vecchie di macOS (va impostato prima di project())
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "macOS minimo")
endif()
project(AutoBand VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# JUCE viene scaricato automaticamente al primo "cmake" (serve git e internet).
# Dalla 8.0.11 JUCE include anche l'SDK ASIO, quindi su Windows non serve altro.
include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.11
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(JUCE)

set(AUTOBAND_FORMATS Standalone VST3)
if(APPLE)
    list(APPEND AUTOBAND_FORMATS AU)
endif()

juce_add_plugin(AutoBand
    PRODUCT_NAME                  "AutoBand"
    COMPANY_NAME                  "AutoBand"
    PLUGIN_MANUFACTURER_CODE      Abnd
    PLUGIN_CODE                   Abd1
    FORMATS                       ${AUTOBAND_FORMATS}
    IS_SYNTH                      TRUE
    NEEDS_MIDI_INPUT              TRUE
    NEEDS_MIDI_OUTPUT             TRUE
    IS_MIDI_EFFECT                FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS   FALSE
    COPY_PLUGIN_AFTER_BUILD       FALSE
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT    "AutoBand ascolta quello che suoni per adattarsi a te.")

target_sources(AutoBand PRIVATE
    Source/BandEngine.cpp
    Source/Sampler.cpp
    Source/SoundLibrary.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

target_compile_definitions(AutoBand PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_FLAC=1
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

# Driver a bassa latenza: ASIO su Windows (CoreAudio su Mac è sempre attivo)
if(WIN32)
    target_compile_definitions(AutoBand PUBLIC JUCE_ASIO=1)
endif()

if(MSVC)
    target_compile_options(AutoBand PRIVATE /utf-8)
endif()

target_link_libraries(AutoBand
    PRIVATE
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)
