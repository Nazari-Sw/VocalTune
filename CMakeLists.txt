cmake_minimum_required(VERSION 3.22)

project(VocalTune VERSION 1.1.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Windows: runtime de C++ estático, así el plugin no necesita instalar
# "Visual C++ Redistributable" en el PC del usuario.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(APPLE)
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "" FORCE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "" FORCE)
endif()

# ---------------------------------------------------------------------------
# JUCE: usa una copia local si existe (carpeta ./JUCE), si no la descarga.
# ---------------------------------------------------------------------------
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/CMakeLists.txt")
    add_subdirectory(JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(
        JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        8.0.4
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

if(MINGW)
    set(VOCALTUNE_VST3_MANIFEST FALSE)
else()
    set(VOCALTUNE_VST3_MANIFEST TRUE)
endif()

juce_add_plugin(VocalTune
    COMPANY_NAME               "Nazari Software"
    COMPANY_WEBSITE            ""
    COMPANY_COPYRIGHT          "Copyright (c) 2026 Nazari Software"
    BUNDLE_ID                  com.nazarisoftware.vocaltune
    PLUGIN_MANUFACTURER_CODE   Nzri
    PLUGIN_CODE                VcTn
    PRODUCT_NAME               "Vocal Tune"
    DESCRIPTION                "Note-based vocal pitch editor by Nazari Software"
    FORMATS                    VST3
    IS_SYNTH                   FALSE
    NEEDS_MIDI_INPUT           FALSE
    NEEDS_MIDI_OUTPUT          FALSE
    IS_MIDI_EFFECT             FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    VST3_CATEGORIES            Fx Pitch Shift
    VST3_AUTO_MANIFEST         ${VOCALTUNE_VST3_MANIFEST}
    COPY_PLUGIN_AFTER_BUILD    FALSE)

juce_add_binary_data(VocalTuneData SOURCES
    Resources/logo.png
    Resources/title_vocaltune.png
    Resources/title_nazari.png)

target_sources(VocalTune PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/NoteEditor.cpp
    Source/Engine/PitchAnalyzer.cpp
    Source/Engine/PsolaRenderer.cpp)

target_compile_definitions(VocalTune PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_USE_FLAC=1
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(VocalTune
    PRIVATE
        VocalTuneData
        juce::juce_audio_utils
        juce::juce_audio_formats
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# Prueba del motor (sin JUCE): cmake --build build --target EngineTest
add_executable(EngineTest EXCLUDE_FROM_ALL
    Tests/EngineTest.cpp
    Source/Engine/PitchAnalyzer.cpp
    Source/Engine/PsolaRenderer.cpp)

# Simulación de host (Linux/CI): cmake --build build --target HostTest
juce_add_console_app(HostTest PRODUCT_NAME "HostTest")
set_target_properties(HostTest PROPERTIES EXCLUDE_FROM_ALL TRUE)
juce_generate_juce_header(HostTest)
target_sources(HostTest PRIVATE
    Tests/HostTest.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/NoteEditor.cpp
    Source/Engine/PitchAnalyzer.cpp
    Source/Engine/PsolaRenderer.cpp)
target_compile_definitions(HostTest PRIVATE
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_USE_FLAC=1
    JucePlugin_Name="Vocal Tune" JucePlugin_VersionString="1.1.1")
target_link_libraries(HostTest PRIVATE
    VocalTuneData
    juce::juce_audio_utils
    juce::juce_audio_formats
    juce::juce_recommended_config_flags)
