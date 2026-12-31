cmake_minimum_required(VERSION 3.21)

# Link the MSVC C/C++ runtime statically. Without this the released binaries
# need the "Microsoft Visual C++ 2015-2022 Redistributable" to be installed on
# the end-user machine, which is the usual reason a plugin works on the
# developer PC (VS installed) and silently fails to load on a clean one.
# NOTE: this must be set before the first project()/enable_language() call, which
# is also why it is not wrapped in `if(MSVC)` (MSVC is undefined at this point);
# the variable is simply ignored by non-MSVC toolchains.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# The only place with the version. To publish a stable release, push the tag "v" + this number.
project(SteganographyPlugin VERSION 2.0.0)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Add JUCE as a submodule
add_subdirectory(JUCE)

# Define the JUCE Plugin
juce_add_plugin(SteganographyPlugin
    COMPANY_NAME "Manu Amigo"
    # macOS allows no spaces here, and by default it has that of the company name
    BUNDLE_ID com.ManuAmigo.SteganographyPlugin
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    # These two codes make up the VST3 ID: changing them breaks saved projects.
    PLUGIN_MANUFACTURER_CODE Stbg
    PLUGIN_CODE Steg
    FORMATS VST3 Standalone
    PRODUCT_NAME "DWT Steganography"
)

juce_generate_juce_header(SteganographyPlugin)

file(GLOB_RECURSE SourceFiles "Source/*.cpp" "Source/*.h")

target_sources(SteganographyPlugin
    PRIVATE
        ${SourceFiles}
)

# Compiler flags removed for cross-platform compatibility. JUCE handles SIMD.

# Suppress VST2 replacement error
target_compile_definitions(SteganographyPlugin PUBLIC JUCE_VST3_CAN_REPLACE_VST2=0)

# Fonts of the UI, with their licence (SIL OFL 1.1), so that it looks the same on every system
juce_add_binary_data(SigilFonts
    HEADER_NAME SigilFonts.h
    NAMESPACE SigilFonts
    SOURCES
        Assets/fonts/IBMPlexSans-Regular.ttf
        Assets/fonts/IBMPlexSans-SemiBold.ttf
        Assets/fonts/IBMPlexMono-Regular.ttf
        Assets/fonts/OFL.txt
)
set_target_properties(SigilFonts PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

target_link_libraries(SteganographyPlugin
    PRIVATE
        SigilFonts
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_gui_extra
)

target_include_directories(SteganographyPlugin
    PRIVATE
        Source
)

# -----------------------------------------------------------------------------
# Tests: `ctest --test-dir build -C Release --output-on-failure`
# Built from the plugin sources, but without any plugin wrapper or window.
# -----------------------------------------------------------------------------
enable_testing()

juce_add_console_app(SigilTests PRODUCT_NAME "SigilTests")
juce_generate_juce_header(SigilTests)

target_sources(SigilTests PRIVATE Tests/SigilTests.cpp ${SourceFiles})
target_include_directories(SigilTests PRIVATE Source)

target_compile_definitions(SigilTests PRIVATE
    SIGIL_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/Tests"
    JucePlugin_Name="DWT Steganography"
    JucePlugin_IsMidiEffect=0
    JucePlugin_IsSynth=0
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0)

target_link_libraries(SigilTests PRIVATE
    SigilFonts
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_gui_extra)

foreach(_test
        block_sizes oversized_block six_channel_block
        six_channel_file export_twice cancel_keeps_file errors_keep_files no_initial_sweep
        state_round_trip state_corrupt
        transparency
        band_below_nyquist legibility block_invariance envelope_residue without_image
        envelope_band envelope_rejection silence_level bad_samples
        spectrogram_view colour_maps drop_files file_tasks preset_selector knob_text editor_size standalone_tools
        detector_finds detector_offset detector_resampled detector_no_false_positives detector_file
        oscillator_accuracy oscillator_glide
        bridge_order edge_mask edge_mask_time)
    add_test(NAME ${_test} COMMAND SigilTests ${_test})
    set_tests_properties(${_test} PROPERTIES TIMEOUT 300)
endforeach()
