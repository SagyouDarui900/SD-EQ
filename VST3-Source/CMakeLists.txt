cmake_minimum_required(VERSION 3.22)
project(SD_EQ VERSION 1.2.2)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Expects JUCE 8 in ./JUCE or system-installed
add_subdirectory(JUCE)

# Copying to the system VST3 folder needs write access there; CI and
# packaging builds turn this off and take the artefact from the build tree.
option(SD_EQ_COPY_PLUGIN_AFTER_BUILD "Copy the VST3 to the system VST3 folder after building" ON)

juce_add_plugin(SD_EQ
    VERSION 1.2.2
    COMPANY_NAME "SD-Audio"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD ${SD_EQ_COPY_PLUGIN_AFTER_BUILD}
    PLUGIN_MANUFACTURER_CODE SgDr # SD-Audio series code (was SDsr; changed 2026-12-22, see README)
    PLUGIN_CODE SDeq
    FORMATS VST3
    PRODUCT_NAME "SD-EQ"
)

target_sources(SD_EQ PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)

juce_add_binary_data(SD_EQ_Assets SOURCES
    Resources/Fonts/Audiowide-Regular.ttf
    Resources/Fonts/ShareTechMono-Regular.ttf
)

target_compile_definitions(SD_EQ PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
)

target_link_libraries(SD_EQ PRIVATE
    SD_EQ_Assets
    juce::juce_audio_utils
    juce::juce_dsp
PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

# DSP unit tests (SVFEQEngine only; no JUCE GUI). Build with
# -DSD_EQ_BUILD_TESTS=ON and run via ctest.
option(SD_EQ_BUILD_TESTS "Build SD-EQ DSP unit tests" OFF)
if(SD_EQ_BUILD_TESTS)
    enable_testing()
    add_executable(SD_EQ_DspTest Tests/SVFEQEngineTest.cpp)
    target_compile_definitions(SD_EQ_DspTest PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
    target_link_libraries(SD_EQ_DspTest PRIVATE
        juce::juce_audio_basics
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
    add_test(NAME SD_EQ_DspTest COMMAND SD_EQ_DspTest)

    # Processor-level tests (latency, bypass crossfade, Character steady
    # state). Built headless: SD_EQ_HEADLESS_TEST keeps the editor out.
    add_executable(SD_EQ_ProcessorTest Tests/ProcessorTest.cpp Source/PluginProcessor.cpp)
    target_compile_definitions(SD_EQ_ProcessorTest PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 SD_EQ_HEADLESS_TEST=1)
    target_link_libraries(SD_EQ_ProcessorTest PRIVATE
        juce::juce_audio_processors
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
    add_test(NAME SD_EQ_ProcessorTest COMMAND SD_EQ_ProcessorTest)
    # The ProcessorTest asserts on wall-clock CPU time, which flakes
    # under a sanitizer: the ASan/UBSan CI job excludes it with
    # `ctest -LE perf`.
    set_tests_properties(SD_EQ_ProcessorTest PROPERTIES LABELS perf)
endif()
