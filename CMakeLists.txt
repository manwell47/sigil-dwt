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
    COMPANY_NAME "Manu Amigo"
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

# -----------------------------------------------------------------------------
# ONNX Runtime (CPU execution provider)
#
# The official ONNX Runtime GitHub release archives that this project used to
# download (v1.17.1 onnxruntime-win/osx/linux...) now return HTTP 404, which
# breaks the CI configure step. nuget.org still publishes the very same CPU
# binaries in `Microsoft.ML.OnnxRuntime`, together with the C/C++ headers and
# the import libraries, so the runtime is fetched from NuGet instead.
#
# Offline builds: pass -DONNXRUNTIME_DIR=<dir> pointing at an extracted SDK with
# the layout of the official `onnxruntime-<platform>-<ver>` archive
# (i.e. <dir>/include + <dir>/lib), and nothing is downloaded.
# -----------------------------------------------------------------------------
include(FetchContent)

set(ONNX_VERSION "1.17.1" CACHE STRING "ONNX Runtime version fetched from nuget.org")

# NuGet runtime identifier for the platform currently being built.
if(WIN32)
    set(ONNX_RID "win-x64")
elseif(APPLE)
    if(CMAKE_OSX_ARCHITECTURES MATCHES "arm64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
        set(ONNX_RID "osx-arm64")
    else()
        set(ONNX_RID "osx-x64")
    endif()
else()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
        set(ONNX_RID "linux-arm64")
    else()
        set(ONNX_RID "linux-x64")
    endif()
endif()

if(ONNXRUNTIME_DIR)
    message(STATUS "Using ONNX Runtime SDK from ONNXRUNTIME_DIR: ${ONNXRUNTIME_DIR}")
    set(ORT_INCLUDE_DIR "${ONNXRUNTIME_DIR}/include")
    set(ORT_NATIVE_DIR  "${ONNXRUNTIME_DIR}/lib")
else()
    set(ONNX_NUGET_URL
        "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/${ONNX_VERSION}/microsoft.ml.onnxruntime.${ONNX_VERSION}.nupkg")
    message(STATUS "Fetching ONNX Runtime ${ONNX_VERSION} (${ONNX_RID}) from nuget.org")
    # CMP0135 NEW: use the archive's own timestamps when extracting, which also
    # silences the policy warning on newer CMake versions. Guarded so that the
    # declared cmake_minimum_required() stays valid on older toolchains.
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    FetchContent_Declare(onnxruntime
        URL "${ONNX_NUGET_URL}"
    )
    FetchContent_MakeAvailable(onnxruntime)
    set(ORT_INCLUDE_DIR "${onnxruntime_SOURCE_DIR}/build/native/include")
    set(ORT_NATIVE_DIR  "${onnxruntime_SOURCE_DIR}/runtimes/${ONNX_RID}/native")
endif()

if(WIN32)
    set(ORT_LINK_LIB "${ORT_NATIVE_DIR}/onnxruntime.lib")
    # Imported at load time, therefore they must sit next to the binary.
    set(ORT_RUNTIME_LIBS
        "${ORT_NATIVE_DIR}/onnxruntime.dll"
        "${ORT_NATIVE_DIR}/onnxruntime_providers_shared.dll")
    set(ORT_RUNTIME_FILENAME "onnxruntime.dll")
elseif(APPLE)
    set(ORT_LINK_LIB "${ORT_NATIVE_DIR}/libonnxruntime.dylib")
    # LC_ID_DYLIB is "@rpath/libonnxruntime.<ver>.dylib", so the deployed copy
    # has to keep that exact file name for the dyld loader to resolve it.
    set(ORT_RUNTIME_LIBS "${ORT_NATIVE_DIR}/libonnxruntime.dylib")
    set(ORT_RUNTIME_FILENAME "libonnxruntime.${ONNX_VERSION}.dylib")
else()
    set(ORT_LINK_LIB "${ORT_NATIVE_DIR}/libonnxruntime.so")
    # Same for the ELF SONAME: "libonnxruntime.so.<ver>".
    set(ORT_RUNTIME_LIBS "${ORT_NATIVE_DIR}/libonnxruntime.so")
    set(ORT_RUNTIME_FILENAME "libonnxruntime.so.${ONNX_VERSION}")
endif()

if(NOT EXISTS "${ORT_LINK_LIB}")
    message(FATAL_ERROR
        "ONNX Runtime library not found at '${ORT_LINK_LIB}'. "
        "Check ONNX_VERSION / ONNX_RID, or set ONNXRUNTIME_DIR to an extracted SDK.")
endif()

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

# ONNX Runtime platform-specific linking (import lib on Windows, shared lib elsewhere)
target_link_libraries(SteganographyPlugin PRIVATE "${ORT_LINK_LIB}")

target_include_directories(SteganographyPlugin
    PRIVATE
        Source
        wavelib/header
        "${ORT_INCLUDE_DIR}"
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
        ${ORT_RUNTIME_LIBS}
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

# -----------------------------------------------------------------------------
# macOS / Linux deployment
#
# Same reasoning as on Windows: the binary is linked against libonnxruntime,
# whose recorded install name / SONAME includes the version number. Copying it
# next to the binary under that exact name plus a loader-relative rpath
# (@loader_path on macOS - $ORIGIN on Linux - both point at the directory of
# the binary itself, which also works when a DAW dlopen()s the plugin) makes
# the artefacts relocatable instead of depending on the build machine.
# -----------------------------------------------------------------------------
if(NOT WIN32)
    if(APPLE)
        set(_ort_rpath "@loader_path")
    else()
        set(_ort_rpath "$ORIGIN")
    endif()

    foreach(_format Standalone VST3)
        if(TARGET SteganographyPlugin_${_format})
            set_property(TARGET SteganographyPlugin_${_format}
                         APPEND PROPERTY BUILD_RPATH "${_ort_rpath}")

            add_custom_command(TARGET SteganographyPlugin_${_format} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        ${ORT_RUNTIME_LIBS}
                        "$<TARGET_FILE_DIR:SteganographyPlugin_${_format}>/${ORT_RUNTIME_FILENAME}"
                COMMENT "Copying ONNX Runtime library next to SteganographyPlugin_${_format}"
                VERBATIM)
        endif()
    endforeach()
endif()

# -----------------------------------------------------------------------------
# Tests: `ctest --test-dir build -C Release --output-on-failure`
# Built from the plugin sources, but without any plugin wrapper or window.
# -----------------------------------------------------------------------------
enable_testing()

juce_add_console_app(SigilTests PRODUCT_NAME "SigilTests")
juce_generate_juce_header(SigilTests)

target_sources(SigilTests PRIVATE Tests/SigilTests.cpp ${SourceFiles})
target_include_directories(SigilTests PRIVATE Source "${ORT_INCLUDE_DIR}")

target_compile_definitions(SigilTests PRIVATE
    JucePlugin_Name="DWT Steganography"
    JucePlugin_IsMidiEffect=0
    JucePlugin_IsSynth=0
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0)

target_link_libraries(SigilTests PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_gui_extra
    BinaryData
    "${ORT_LINK_LIB}")

if(WIN32)
    add_custom_command(TARGET SigilTests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${ORT_RUNTIME_LIBS} $<TARGET_FILE_DIR:SigilTests>
        VERBATIM)
else()
    set_property(TARGET SigilTests APPEND PROPERTY BUILD_RPATH "${_ort_rpath}")
    add_custom_command(TARGET SigilTests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${ORT_RUNTIME_LIBS} "$<TARGET_FILE_DIR:SigilTests>/${ORT_RUNTIME_FILENAME}"
        VERBATIM)
endif()

foreach(_test
        block_sizes oversized_block six_channel_block
        six_channel_file export_twice cancel_keeps_file errors_keep_files no_initial_sweep
        state_round_trip state_corrupt
        dwt_reconstruction transparency
        band_below_nyquist legibility block_invariance envelope_residue without_image
        oscillator_accuracy oscillator_glide)
    add_test(NAME ${_test} COMMAND SigilTests ${_test})
    set_tests_properties(${_test} PROPERTIES TIMEOUT 300)
endforeach()
