cmake_minimum_required(VERSION 3.21)

# Link the MSVC C/C++ runtime statically. Without this the released binaries
# need the "Microsoft Visual C++ 2015-2022 Redistributable" to be installed on
# the end-user machine, which is the usual reason a plugin works on the
# developer PC (VS installed) and silently fails to load on a clean one.
# NOTE: this must be set before the first project()/enable_language() call, which
# is also why it is not wrapped in `if(MSVC)` (MSVC is undefined at this point);
# the variable is simply ignored by non-MSVC toolchains.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

project(SteganographyPlugin VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Add JUCE as a submodule
add_subdirectory(JUCE)

# Define the JUCE Plugin
juce_add_plugin(SteganographyPlugin
    COMPANY_NAME "Steinberg/Antigravity"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Stbg
    PLUGIN_CODE Steg
    FORMATS VST3 Standalone
    PRODUCT_NAME "DWT Steganography"
)

juce_generate_juce_header(SteganographyPlugin)

# Include ONNX Runtime using FetchContent
include(FetchContent)

if(WIN32)
    set(ONNX_URL "https://github.com/microsoft/onnxruntime/releases/download/v1.17.1/onnxruntime-win-x64-1.17.1.zip")
elseif(APPLE)
    set(ONNX_URL "https://github.com/microsoft/onnxruntime/releases/download/v1.17.1/onnxruntime-osx-universal2-1.17.1.tgz")
elseif(UNIX AND NOT APPLE)
    set(ONNX_URL "https://github.com/microsoft/onnxruntime/releases/download/v1.17.1/onnxruntime-linux-x64-1.17.1.tgz")
endif()

FetchContent_Declare(
    onnxruntime
    URL ${ONNX_URL}
)
FetchContent_MakeAvailable(onnxruntime)

# We will include wavelib source directly since it's C code
# Let's add the subdirectories for our own source code
file(GLOB_RECURSE SourceFiles "Source/*.cpp" "Source/*.h" "Source/*.c")
# Add wavelib sources directly to our target to allow LTO
file(GLOB_RECURSE WavelibFiles "wavelib/src/*.c" "wavelib/header/*.h")

target_sources(SteganographyPlugin
    PRIVATE
        ${SourceFiles}
        ${WavelibFiles}
)

# Compiler flags removed for cross-platform compatibility. JUCE handles SIMD.

# Suppress VST2 replacement error
target_compile_definitions(SteganographyPlugin PUBLIC JUCE_VST3_CAN_REPLACE_VST2=0)

# Link JUCE and ONNX Runtime
target_link_libraries(SteganographyPlugin
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_gui_extra
)

# ONNX Runtime platform-specific linking
if(WIN32)
    target_link_libraries(SteganographyPlugin PRIVATE ${onnxruntime_SOURCE_DIR}/lib/onnxruntime.lib)
elseif(APPLE)
    target_link_libraries(SteganographyPlugin PRIVATE ${onnxruntime_SOURCE_DIR}/lib/libonnxruntime.dylib)
elseif(UNIX AND NOT APPLE)
    target_link_libraries(SteganographyPlugin PRIVATE ${onnxruntime_SOURCE_DIR}/lib/libonnxruntime.so)
endif()

target_include_directories(SteganographyPlugin
    PRIVATE
        Source
        wavelib/header
        ${onnxruntime_SOURCE_DIR}/include
)

# Add juce_add_binary_data later when we have the onnx model
juce_add_binary_data(BinaryData SOURCES "Assets/model.onnx")
target_link_libraries(SteganographyPlugin PRIVATE BinaryData)

# -----------------------------------------------------------------------------
# Windows deployment
#
# The Windows builds import `onnxruntime.dll` (plus the msvcp140/vcruntime140
# family that OnnxRuntime itself links against). If those files are not next to
# the binary, Windows refuses to load the module *before any code runs*:
# the standalone app exits silently and DAWs just report "failed to load".
#
# Here we copy the required DLLs next to both the Standalone .exe and the
# .vst3 bundle (Contents/<arch>-win) so the produced artefacts are self-contained.
# -----------------------------------------------------------------------------
if(WIN32)
    # Locate the app-local VC++ runtime DLLs that ship with the MSVC redist.
    # VCToolsRedistDir is only exported inside a VS developer prompt, so the
    # standard Visual Studio / Build Tools install locations are probed too.
    set(MSVC_CRT_DLLS "")
    set(_msvc_crt_dir "")
    set(_redist_roots "")

    if(DEFINED ENV{VCToolsRedistDir})
        file(TO_CMAKE_PATH "$ENV{VCToolsRedistDir}" _vctools)
        list(APPEND _redist_roots "${_vctools}")
    endif()

    # Probe the standard VS / Build Tools locations. The layout is
    # "<VisualStudio>/<year>/<edition>/VC/Redist/MSVC/<version>/x64/...".
    foreach(_vs_base "$ENV{ProgramFiles}" "$ENV{ProgramW6432}"
                     "C:/Program Files" "C:/Program Files (x86)")
        if(_vs_base)
            file(TO_CMAKE_PATH "${_vs_base}" _vs_base_fixed)
            file(GLOB _found_redist
                 "${_vs_base_fixed}/Microsoft Visual Studio/*/*/VC/Redist/MSVC"
                 "${_vs_base_fixed}/Microsoft Visual Studio/*/VC/Redist/MSVC")
            list(APPEND _redist_roots ${_found_redist})
        endif()
    endforeach()

    foreach(_root ${_redist_roots})
        if(NOT _msvc_crt_dir)
            # The env var points at the version folder, the globs at the MSVC root.
            file(GLOB _direct_crt "${_root}/x64/Microsoft.VC*.CRT")
            if(NOT _direct_crt)
                file(GLOB _versioned_crt "${_root}/*/x64/Microsoft.VC*.CRT")
                if(_versioned_crt)
                    list(SORT _versioned_crt)
                    list(GET _versioned_crt -1 _direct_crt)
                endif()
            endif()
            if(_direct_crt)
                list(GET _direct_crt 0 _msvc_crt_dir)
            endif()
        endif()
    endforeach()

    if(_msvc_crt_dir AND EXISTS "${_msvc_crt_dir}")
        file(GLOB MSVC_CRT_DLLS "${_msvc_crt_dir}/*.dll")
        message(STATUS "Bundling VC++ runtime DLLs from: ${_msvc_crt_dir}")
    else()
        message(WARNING
            "Could not locate the MSVC redistributable DLLs. The package will only "
            "work on machines with the VC++ 2015-2022 Redistributable installed. "
            "Run CMake from a 'x64 Native Tools Command Prompt' to bundle them.")
    endif()

    set(PLUGIN_RUNTIME_DLLS
        "${onnxruntime_SOURCE_DIR}/lib/onnxruntime.dll"
        "${onnxruntime_SOURCE_DIR}/lib/onnxruntime_providers_shared.dll"
        ${MSVC_CRT_DLLS})

    # $<TARGET_FILE_DIR:...> resolves to the folder that holds the binary:
    #   Standalone -> .../Release/Standalone
    #   VST3       -> .../Release/VST3/DWT Steganography.vst3/Contents/x86_64-win
    foreach(_format Standalone VST3)
        if(TARGET SteganographyPlugin_${_format})
            add_custom_command(TARGET SteganographyPlugin_${_format} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        ${PLUGIN_RUNTIME_DLLS}
                        $<TARGET_FILE_DIR:SteganographyPlugin_${_format}>
                COMMENT "Copying runtime DLLs next to SteganographyPlugin_${_format}"
                VERBATIM)
        endif()
    endforeach()
endif()
