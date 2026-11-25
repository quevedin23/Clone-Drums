cmake_minimum_required(VERSION 3.22)

# macOS: binario universal Apple Silicon (M1-M5, arm64) + Intel (x86_64). Debe ir ANTES de project().
# En Windows estas variables se ignoran (se compila x64 con Visual Studio).
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "" FORCE)
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "")
set(CMAKE_CXX_STANDARD 17)

project(CloneDrums VERSION 0.1.0)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.6
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

# En GitHub Actions (CI=true) no se copia el plugin a las carpetas del sistema.
if(DEFINED ENV{CI})
    set(CD_COPY_AFTER_BUILD FALSE)
else()
    set(CD_COPY_AFTER_BUILD TRUE)
endif()

juce_add_plugin(CloneDrums
    COMPANY_NAME "CloneDrums"
    IS_SYNTH TRUE                 # aparece como instrumento en Ableton
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    PLUGIN_MANUFACTURER_CODE Cdrm
    PLUGIN_CODE Cdr1
    FORMATS VST3 Standalone
    COPY_PLUGIN_AFTER_BUILD ${CD_COPY_AFTER_BUILD}  # Mac: ~/Library/Audio/Plug-Ins/VST3 | Windows: Common Files/VST3 (requiere admin)
    VST3_CATEGORIES Instrument Drum
    PRODUCT_NAME "Clone Drums")

target_sources(CloneDrums PRIVATE
    Source/DrumAnalyzer.h
    Source/PluginProcessor.h
    Source/PluginProcessor.cpp
    Source/PluginEditor.h
    Source/PluginEditor.cpp)

target_compile_definitions(CloneDrums PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(CloneDrums
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_formats
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)
