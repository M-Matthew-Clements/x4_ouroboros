cmake_minimum_required(VERSION 3.22)
project(x4_ouroboros VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(JUCE
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG 8.0.4
  GIT_SHALLOW TRUE)
FetchContent_Declare(signalsmith-stretch
  GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
  GIT_TAG 88061fd4eda56a2353c5d65c74aa3f4ccf76f9da)
FetchContent_MakeAvailable(JUCE signalsmith-stretch)

juce_add_plugin(x4_ouroboros
  COMPANY_NAME "MClements"
  BUNDLE_ID "com.mclements.x4ouroboros"
  IS_SYNTH TRUE
  NEEDS_MIDI_INPUT TRUE
  NEEDS_MIDI_OUTPUT FALSE
  PLUGIN_MANUFACTURER_CODE Mcle
  PLUGIN_CODE X4ou
  FORMATS Standalone VST3
  PRODUCT_NAME "x4_ouroboros"
  COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(x4_ouroboros PRIVATE
  Source/PluginProcessor.cpp
  Source/PluginEditor.cpp)

target_compile_definitions(x4_ouroboros PUBLIC
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0)

# Speed: AVX2 code generation (Surface Go 2's Core m3 supports it) and link-time optimisation.
option(X4_AVX2 "Compile with /arch:AVX2 on MSVC" ON)
if(MSVC AND X4_AVX2)
  target_compile_options(x4_ouroboros PRIVATE /arch:AVX2)
endif()

target_link_libraries(x4_ouroboros
  PRIVATE
    juce::juce_audio_utils
    juce::juce_audio_formats
    juce::juce_gui_basics
    signalsmith-stretch
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)
