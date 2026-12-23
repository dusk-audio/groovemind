# Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
# Third-party components (DAF — ISC; Dear ImGui — MIT; dusk-fizz — BSD-2-Clause;
# Barlow Condensed — OFL) are attributed in THIRD_PARTY_LICENSES.md.
#
# Standalone DAF build for GrooveMind (zero JUCE; shares dusk-fizz with Dusk Studio).
#
#   cmake -B build -GNinja [-DDAF_PATH=/path/to/DAF] [-DDUSK_FIZZ_PATH=/path/to/dusk-fizz]
#   cmake --build build -j8
#   ctest --test-dir build --output-on-failure

cmake_minimum_required(VERSION 3.16)
project(GrooveMind VERSION 0.3.0 LANGUAGES C CXX)

find_package(Threads REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Auto-detect ccache/sccache for fast rebuilds.
find_program(SCCACHE_PROGRAM sccache)
find_program(CCACHE_PROGRAM ccache)
if(SCCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER "${SCCACHE_PROGRAM}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${SCCACHE_PROGRAM}")
elseif(CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif()

# Locate Dusk Audio Framework (sibling checkout ../DAF by default).
set(DAF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../DAF" CACHE PATH "Path to Dusk Audio Framework (dusk-audio/DAF)")
set(DAFWIDGETS_PATH "${DAF_PATH}/widgets")
set(GM_SHARED_DAF_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vendor/shared-daf")

if(NOT EXISTS "${DAF_PATH}/CMakeLists.txt")
    message(FATAL_ERROR
        "DAF not found at ${DAF_PATH} — clone https://github.com/dusk-audio/DAF "
        "(our fork; do not use upstream DISTRHO/DPF) or pass -DDAF_PATH=/path/to/DAF")
endif()
if(NOT EXISTS "${DAFWIDGETS_PATH}/imgui/DearImGui.cpp")
    message(FATAL_ERROR
        "DAF widgets not found at ${DAFWIDGETS_PATH} — ensure DAF_PATH points to "
        "a dusk-audio/DAF checkout containing widgets/")
endif()

if(NOT TARGET daf)
    add_subdirectory("${DAF_PATH}" daf EXCLUDE_FROM_ALL)
endif()

# Locate Dusk Audio's SFZ engine (dusk-fizz, BSD-2-Clause), shared with Dusk Studio.
# When embedded inside Dusk Studio, sfizz::static already exists and is reused directly.
option(GROOVEMIND_ENABLE_DUSK_FIZZ "Link dusk-fizz (sfizz::static) for full SFZ drum sample playback" ON)
set(DUSK_FIZZ_PATH "" CACHE PATH "Path to dusk-fizz (https://github.com/dusk-audio/dusk-fizz)")

set(GROOVEMIND_HAS_DUSK_FIZZ 0)
if(GROOVEMIND_ENABLE_DUSK_FIZZ)
    if(TARGET sfizz::static)
        set(GROOVEMIND_HAS_DUSK_FIZZ 1)
        message(STATUS "GrooveMind: reusing existing sfizz::static target (Dusk Studio integration)")
    else()
        if(NOT DUSK_FIZZ_PATH)
            foreach(_cand
                "${CMAKE_CURRENT_SOURCE_DIR}/../dusk-fizz"
                "${CMAKE_CURRENT_SOURCE_DIR}/../DuskStudio/external/dusk-fizz"
                "${CMAKE_CURRENT_SOURCE_DIR}/external/dusk-fizz")
                if(EXISTS "${_cand}/src/sfizz.h")
                    set(DUSK_FIZZ_PATH "${_cand}")
                    break()
                endif()
            endforeach()
        endif()

        if(DUSK_FIZZ_PATH AND EXISTS "${DUSK_FIZZ_PATH}/src/sfizz.h")
            message(STATUS "GrooveMind: enabling dusk-fizz SFZ engine from ${DUSK_FIZZ_PATH}")
            set(SFIZZ_JACK                OFF CACHE BOOL "" FORCE)
            set(SFIZZ_RENDER              OFF CACHE BOOL "" FORCE)
            set(SFIZZ_BENCHMARKS          OFF CACHE BOOL "" FORCE)
            set(SFIZZ_TESTS               OFF CACHE BOOL "" FORCE)
            set(SFIZZ_DEMOS               OFF CACHE BOOL "" FORCE)
            set(SFIZZ_DEVTOOLS            OFF CACHE BOOL "" FORCE)
            set(SFIZZ_SHARED              OFF CACHE BOOL "" FORCE)
            set(SFIZZ_USE_SNDFILE         OFF CACHE BOOL "" FORCE)
            set(SFIZZ_LV2                 OFF CACHE BOOL "" FORCE)
            set(SFIZZ_VST3                OFF CACHE BOOL "" FORCE)
            set(SFIZZ_VST2                OFF CACHE BOOL "" FORCE)
            set(SFIZZ_AU                  OFF CACHE BOOL "" FORCE)
            set(SFIZZ_GIT_SUBMODULE_CHECK OFF CACHE BOOL "" FORCE)
            set(ENABLE_LTO                OFF CACHE BOOL "" FORCE)
            add_subdirectory("${DUSK_FIZZ_PATH}" dusk-fizz EXCLUDE_FROM_ALL)
            set(GROOVEMIND_HAS_DUSK_FIZZ 1)
        else()
            message(STATUS "GrooveMind: dusk-fizz not found; building with built-in 4xRR acoustic drum synth kit only")
        endif()
    endif()
endif()

# Embed Barlow Condensed font faces into the build tree (OFL 1.1).
function(gm_embed_font symbol ttf out)
    if(NOT EXISTS "${ttf}")
        message(FATAL_ERROR "gm_embed_font(${symbol}): missing font file ${ttf}")
    endif()
    get_filename_component(_font_dir "${out}" DIRECTORY)
    file(MAKE_DIRECTORY "${_font_dir}")
    get_filename_component(_font_name "${ttf}" NAME)

    file(READ "${ttf}" _font_hex HEX)
    file(SIZE "${ttf}" _font_size)
    string(REGEX REPLACE "(..)" "0x\\1," _font_bytes "${_font_hex}")
    string(REGEX REPLACE "(0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,)" "\\1\n  " _font_bytes "${_font_bytes}")

    file(WRITE "${out}.tmp"
"// GENERATED at configure time by gm_embed_font() from ${_font_name}.
// SIL Open Font License 1.1 - see vendor/shared-daf/fonts/BarlowCondensed/OFL.txt.
static const unsigned char ${symbol}[] = {
  ${_font_bytes}
};
static const unsigned int ${symbol}_len = ${_font_size}u;
")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${out}.tmp" "${out}")
    file(REMOVE "${out}.tmp")
endfunction()

set(GM_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
gm_embed_font(kGmFontSemiBold
    "${GM_SHARED_DAF_DIR}/fonts/BarlowCondensed/BarlowCondensed-SemiBold.ttf"
    "${GM_GENERATED_DIR}/GrooveMindFontSemiBold.inc")
gm_embed_font(kGmFontRegular
    "${GM_SHARED_DAF_DIR}/fonts/BarlowCondensed/BarlowCondensed-Regular.ttf"
    "${GM_GENERATED_DIR}/GrooveMindFontRegular.inc")

# Embed the brush recordings (CC0, see assets/brushes/README.md) as 16-bit words, header left out.
function(gm_embed_pcm symbol wav out)
    if(NOT EXISTS "${wav}")
        message(FATAL_ERROR "gm_embed_pcm(${symbol}): missing ${wav}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${wav}")
    if(EXISTS "${out}" AND "${out}" IS_NEWER_THAN "${wav}")
        return()
    endif()
    get_filename_component(_pcm_name "${wav}" NAME)
    file(SIZE "${wav}" _pcm_size)
    math(EXPR _pcm_words "(${_pcm_size} - 44) / 2")
    file(READ "${wav}" _pcm_hex OFFSET 44 HEX)
    string(REGEX REPLACE "(..)(..)" "0x\\2\\1," _pcm_list "${_pcm_hex}")
    file(WRITE "${out}"
"// GENERATED at configure time by gm_embed_pcm() from ${_pcm_name}. CC0 1.0.
static const unsigned short ${symbol}[] = {
${_pcm_list}
};
static constexpr unsigned int ${symbol}_len = ${_pcm_words}u;
")
endfunction()

gm_embed_pcm(kGmBrushPcm
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/brushes/brushes.wav"
    "${GM_GENERATED_DIR}/GrooveMindBrushes.inc")

# Framework-free core library (compiled once, shared by plugin and tests).
add_library(GrooveMindCore STATIC
    core/StyleModel.cpp
    core/RecordedFills.cpp
    core/DrummerModel.cpp
    core/LimbSimulator.cpp
    core/FeelEngine.cpp
    core/GrooveComposer.cpp
    core/SessionDrummer.cpp
    core/SongArranger.cpp
    core/MidiControllerMap.cpp
    core/ExpansionManager.cpp
    core/BrushKit.cpp
    core/SfzDrumSampler.cpp
    core/DrumMixer.cpp
    core/DrummerEngine.cpp
    core/OnsetDetector.cpp
    core/TrackFollower.cpp
)
set_target_properties(GrooveMindCore PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(GrooveMindCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/core"
)
target_include_directories(GrooveMindCore PRIVATE "${GM_GENERATED_DIR}")
target_compile_features(GrooveMindCore PUBLIC cxx_std_17)
target_compile_definitions(GrooveMindCore PUBLIC
    GROOVEMIND_HAS_DUSK_FIZZ=${GROOVEMIND_HAS_DUSK_FIZZ}
)
target_link_libraries(GrooveMindCore PUBLIC Threads::Threads)
if(GROOVEMIND_HAS_DUSK_FIZZ)
    target_link_libraries(GrooveMindCore PUBLIC sfizz::static)
endif()

# DAF plugin target (CLAP, VST3, LV2, JACK standalone, and AU on macOS).
daf_add_plugin(groovemind
    TARGETS clap vst3 lv2 jack au
    MONOLITHIC
    UI_TYPE opengl
    USE_FILE_BROWSER
    FILES_DSP
        daf-plugin/GrooveMindPlugin.cpp
    FILES_UI
        daf-plugin/GrooveMindUI.cpp
        "${DAFWIDGETS_PATH}/imgui/DearImGui.cpp"
)

target_include_directories(groovemind PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/daf-plugin"
    "${CMAKE_CURRENT_SOURCE_DIR}/core"
    "${DAFWIDGETS_PATH}/imgui"
    "${GM_SHARED_DAF_DIR}"
    "${GM_SHARED_DAF_DIR}/dsp"
    "${GM_SHARED_DAF_DIR}/ui"
    "${GM_GENERATED_DIR}"
)

target_link_libraries(groovemind PUBLIC GrooveMindCore)
if(NOT WIN32 AND NOT APPLE)
    target_link_libraries(groovemind PUBLIC ${CMAKE_DL_LIBS})
endif()

# Copy feel reference Resources/ and Expansions/ alongside build binaries.
set(GM_BIN_DIR "${CMAKE_BINARY_DIR}/bin")
file(GLOB _gm_expansions CONFIGURE_DEPENDS LIST_DIRECTORIES true "${CMAKE_CURRENT_SOURCE_DIR}/Expansions/*")
set(_gm_stage_expansions)
foreach(_item IN LISTS _gm_expansions)
    get_filename_component(_name "${_item}" NAME)
    if(IS_DIRECTORY "${_item}")
        list(APPEND _gm_stage_expansions COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_item}" "${GM_BIN_DIR}/Expansions/${_name}")
    else()
        list(APPEND _gm_stage_expansions COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_item}" "${GM_BIN_DIR}/Expansions/${_name}")
    endif()
endforeach()
add_custom_target(groovemind_resources ALL
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${GM_BIN_DIR}/Resources"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/Resources" "${GM_BIN_DIR}/Resources"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${GM_BIN_DIR}/Expansions"
    ${_gm_stage_expansions}
    COMMENT "Staging GrooveMind feel reference resources and Expansions directory"
    VERBATIM
)

# Optional local user install (off in CI / developer builds unless requested).
option(DUSK_DAF_INSTALL_LOCAL "Install built plugins into local user plugin directories" OFF)
if(DUSK_DAF_INSTALL_LOCAL)
    if(UNIX AND NOT APPLE)
        set(_clap_dir "$ENV{HOME}/.clap")
        set(_vst3_dir "$ENV{HOME}/.vst3")
        set(_lv2_dir  "$ENV{HOME}/.lv2")
        set(_res_dir  "$ENV{HOME}/.local/share/Dusk Audio/GrooveMind/Resources")
        add_custom_command(TARGET groovemind_resources POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_res_dir}"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Resources" "${_res_dir}")
        if(TARGET groovemind-clap)
            add_custom_command(TARGET groovemind-clap POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_clap_dir}"
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${GM_BIN_DIR}/groovemind.clap" "${_clap_dir}/groovemind.clap")
        endif()
        if(TARGET groovemind-vst3)
            add_custom_command(TARGET groovemind-vst3 POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_vst3_dir}"
                COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${GM_BIN_DIR}/groovemind.vst3" "${_vst3_dir}/groovemind.vst3")
        endif()
        if(TARGET groovemind-lv2)
            add_custom_command(TARGET groovemind-lv2 POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_lv2_dir}"
                COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${GM_BIN_DIR}/groovemind.lv2" "${_lv2_dir}/groovemind.lv2")
        endif()
    elseif(APPLE)
        set(_clap_dir "$ENV{HOME}/Library/Audio/Plug-Ins/CLAP")
        set(_vst3_dir "$ENV{HOME}/Library/Audio/Plug-Ins/VST3")
        set(_au_dir   "$ENV{HOME}/Library/Audio/Plug-Ins/Components")
        set(_res_dir  "$ENV{HOME}/Library/Application Support/Dusk Audio/GrooveMind/Resources")
        add_custom_command(TARGET groovemind_resources POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_res_dir}"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Resources" "${_res_dir}")
        if(TARGET groovemind-clap)
            add_custom_command(TARGET groovemind-clap POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_clap_dir}"
                COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${GM_BIN_DIR}/groovemind.clap" "${_clap_dir}/groovemind.clap")
        endif()
        if(TARGET groovemind-vst3)
            add_custom_command(TARGET groovemind-vst3 POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_vst3_dir}"
                COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${GM_BIN_DIR}/groovemind.vst3" "${_vst3_dir}/groovemind.vst3")
        endif()
        if(TARGET groovemind-au)
            add_custom_command(TARGET groovemind-au POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${_au_dir}"
                COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${GM_BIN_DIR}/groovemind.component" "${_au_dir}/groovemind.component")
        endif()
    endif()
endif()

# Unit + real-time allocation verification tests (independent of dusk-fizz's BUILD_TESTING=OFF).
option(GROOVEMIND_BUILD_TESTS "Build GrooveMind unit and RT-safety tests" ON)
include(CTest)
if(GROOVEMIND_BUILD_TESTS)
    enable_testing()
    add_executable(GrooveMindCoreTest
        tests/GrooveMindCoreTest.cpp
    )
    target_link_libraries(GrooveMindCoreTest PRIVATE GrooveMindCore Threads::Threads)
    if(NOT WIN32)
        target_link_libraries(GrooveMindCoreTest PRIVATE ${CMAKE_DL_LIBS})
    endif()
    target_include_directories(GrooveMindCoreTest PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/core"
        "${GM_SHARED_DAF_DIR}"
        "${GM_SHARED_DAF_DIR}/dsp"
    )
    if(UNIX AND NOT APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_link_options(GrooveMindCoreTest PRIVATE
            -Wl,--wrap=malloc
            -Wl,--wrap=calloc
            -Wl,--wrap=realloc
        )
        target_compile_definitions(GrooveMindCoreTest PRIVATE GROOVEMIND_WRAP_MALLOC=1)
    endif()
    add_test(NAME GrooveMindCoreTest COMMAND GrooveMindCoreTest)
    set_tests_properties(GrooveMindCoreTest PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_executable(SessionDrummerTest
        tests/SessionDrummerTest.cpp
    )
    target_link_libraries(SessionDrummerTest PRIVATE GrooveMindCore Threads::Threads ${CMAKE_DL_LIBS})
    target_include_directories(SessionDrummerTest PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/core"
        "${GM_SHARED_DAF_DIR}"
        "${GM_SHARED_DAF_DIR}/dsp"
    )
    add_test(NAME SessionDrummerTest COMMAND SessionDrummerTest)

    add_executable(TrackFollowerTest
        tests/TrackFollowerTest.cpp
    )
    target_link_libraries(TrackFollowerTest PRIVATE GrooveMindCore Threads::Threads ${CMAKE_DL_LIBS})
    target_include_directories(TrackFollowerTest PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/core"
        "${GM_SHARED_DAF_DIR}"
        "${GM_SHARED_DAF_DIR}/dsp"
    )
    add_test(NAME TrackFollowerTest COMMAND TrackFollowerTest)

    # docs/CONTENT_POLICY.md: nothing that must stay on this machine may be tracked by git.
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME ContentPolicy COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_content.py")
    endif()

    # Dumps the fills the built-in styles make up, for tools/fill_stats.py; not part of a normal build.
    add_executable(GrooveMindFillDump EXCLUDE_FROM_ALL
        tools/fill_dump.cpp
    )
    target_link_libraries(GrooveMindFillDump PRIVATE GrooveMindCore Threads::Threads ${CMAKE_DL_LIBS})
    target_include_directories(GrooveMindFillDump PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/core"
        "${GM_SHARED_DAF_DIR}"
        "${GM_SHARED_DAF_DIR}/dsp"
    )
endif()
