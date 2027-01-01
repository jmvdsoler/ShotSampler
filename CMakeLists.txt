cmake_minimum_required(VERSION 3.22)

project(ShotSampler VERSION 1.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (MSVC)
    add_compile_options(/utf-8 /MP)
endif()

if (NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/JUCE/CMakeLists.txt")
    message(FATAL_ERROR "JUCE not found in external/JUCE. Download JUCE 8.0.15 into external/JUCE first.")
endif()

add_subdirectory(external/JUCE)

# =================================================================================================
# WavPack decoder (libwavpack 5.9.0, BSD-3-Clause) - decodes FL Studio's .wv packs
# =================================================================================================
add_library(wavpack_dec STATIC
    external/wavpack/src/common_utils.c
    external/wavpack/src/decorr_utils.c
    external/wavpack/src/entropy_utils.c
    external/wavpack/src/extra1.c
    external/wavpack/src/extra2.c
    external/wavpack/src/open_utils.c
    external/wavpack/src/open_filename.c
    external/wavpack/src/open_legacy.c
    external/wavpack/src/open_raw.c
    external/wavpack/src/pack.c
    external/wavpack/src/pack_dns.c
    external/wavpack/src/pack_floats.c
    external/wavpack/src/pack_utils.c
    external/wavpack/src/read_words.c
    external/wavpack/src/tags.c
    external/wavpack/src/tag_utils.c
    external/wavpack/src/unpack.c
    external/wavpack/src/unpack_floats.c
    external/wavpack/src/unpack_seek.c
    external/wavpack/src/unpack_utils.c
    external/wavpack/src/write_words.c
    external/wavpack/src/unpack3.c
    external/wavpack/src/unpack3_open.c
    external/wavpack/src/unpack3_seek.c
)

target_include_directories(wavpack_dec PUBLIC external/wavpack/include)
target_compile_definitions(wavpack_dec PRIVATE _CRT_SECURE_NO_WARNINGS ENABLE_LEGACY)

if (MSVC)
    target_compile_options(wavpack_dec PRIVATE /w)
endif()

# =================================================================================================
# Core DSP library (shared by the plugin and the offline tests)
# =================================================================================================
add_library(ShotSamplerCore STATIC
    Source/dsp/Engine.cpp
    Source/dsp/SampleLoader.cpp
)

target_link_libraries(ShotSamplerCore PRIVATE wavpack_dec)

target_include_directories(ShotSamplerCore PUBLIC Source)

target_link_libraries(ShotSamplerCore
    PUBLIC
        juce::juce_audio_basics
        juce::juce_audio_formats
        juce::juce_core
    PRIVATE
        juce::juce_recommended_config_flags
)

target_compile_definitions(ShotSamplerCore PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_MODAL_LOOPS_PERMITTED=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_REPORT_APP_USAGE=0
)

# =================================================================================================
# VST3 instrument
# =================================================================================================
juce_add_plugin(ShotSampler
    COMPANY_NAME "ShotSampler"
    PRODUCT_NAME "ShotSampler"
    PLUGIN_MANUFACTURER_CODE Shss
    PLUGIN_CODE Shsm
    FORMATS VST3 Standalone
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES "Instrument" "Sampler"
    DESCRIPTION "Sample layer instrument with choke fade, double-hit window, gate and pitch/time stretch"
)

target_sources(ShotSampler PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/ui/Widgets.cpp
    Source/ui/WaveformView.cpp
    Source/ui/SampleListPanel.cpp
)

target_link_libraries(ShotSampler
    PRIVATE
        ShotSamplerCore
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_gui_basics
        juce::juce_gui_extra
        juce::juce_recommended_config_flags
)

target_compile_definitions(ShotSampler PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_MODAL_LOOPS_PERMITTED=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_REPORT_APP_USAGE=0
)

# =================================================================================================
# Offline tests
# =================================================================================================
enable_testing()

juce_add_console_app(ShotSamplerTests PRODUCT_NAME "ShotSamplerTests")

target_sources(ShotSamplerTests PRIVATE Tests/EngineTests.cpp)

target_link_libraries(ShotSamplerTests
    PRIVATE
        ShotSamplerCore
        juce::juce_audio_formats
        juce::juce_core
        juce::juce_recommended_config_flags
)

target_compile_definitions(ShotSamplerTests PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)

add_test(NAME EngineTests COMMAND ShotSamplerTests)

# =================================================================================================
# Stretch quality bench (development tool: prints artifact metrics for the Stretch mode)
# =================================================================================================
juce_add_console_app(ShotSamplerQuality PRODUCT_NAME "ShotSamplerQuality")

target_sources(ShotSamplerQuality PRIVATE Tools/StretchQuality.cpp)

target_link_libraries(ShotSamplerQuality
    PRIVATE
        ShotSamplerCore
        juce::juce_core
        juce::juce_recommended_config_flags
)

target_compile_definitions(ShotSamplerQuality PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)
