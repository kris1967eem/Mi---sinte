cmake_minimum_required(VERSION 3.22)

project(MiSinte VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.6
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

FetchContent_Declare(
    signalsmith-linear
    GIT_REPOSITORY https://github.com/Signalsmith-Audio/linear.git
    GIT_TAG main
    GIT_SHALLOW TRUE
    SOURCE_DIR "${CMAKE_BINARY_DIR}/_deps/signalsmith-inc/signalsmith-linear")
FetchContent_MakeAvailable(signalsmith-linear)

FetchContent_Declare(
    signalsmith-stretch
    GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
    GIT_TAG main
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(signalsmith-stretch)

juce_add_plugin(MiSinte
    COMPANY_NAME "Emilio"
    PRODUCT_NAME "MiSinte"
    PLUGIN_MANUFACTURER_CODE Emil
    PLUGIN_CODE Msn1
    FORMATS VST3 Standalone
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(MiSinte PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginProcessor.h
    Source/FrakmentsCore.h
    Source/PluginEditor.cpp
    Source/PluginEditor.h
    Source/GlobalTuning.h
    Source/ScaleTuningPanel.h
    Source/NoiseTypeButton.h
    Source/SynthEngine.h
    Source/Wavetable.h
    Source/Dsp.h
    Source/EngineParams.h
    Source/ParamIDs.h
    Source/FM/FMAlgorithm.h
    Source/FM/FMOscillator.h
    Source/FM/FMDisplayComponents.h
    Source/Wavetable/WTData.h
    Source/Wavetable/WTLoader.h
    Source/Wavetable/WTLoader.cpp
    Source/Wavetable/WTDefault.h
    Source/Wavetable/WTDefault.cpp
    Source/Wavetable/WTOscillator.h
    Source/Wavetable/WTOscillator.cpp)

target_compile_definitions(MiSinte PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_USE_MP3AUDIOFORMAT=1)

target_link_libraries(MiSinte
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

target_include_directories(MiSinte SYSTEM PRIVATE
    ${signalsmith-stretch_SOURCE_DIR}
    "${CMAKE_BINARY_DIR}/_deps/signalsmith-inc")

add_executable(WavetableTest
    Source/Wavetable/Test/main.cpp
    Source/Wavetable/WTOscillator.cpp
    Source/Wavetable/WTLoader.cpp
    Source/Wavetable/WTDefault.cpp)

target_link_libraries(WavetableTest
    PRIVATE
        juce::juce_audio_formats
        juce::juce_dsp
        juce::juce_core
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

target_include_directories(WavetableTest PRIVATE
    Source/Wavetable)

