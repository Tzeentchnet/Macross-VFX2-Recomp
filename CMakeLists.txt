cmake_minimum_required(VERSION 3.20)
set(PSXRECOMP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/psxrecomp" CACHE PATH
    "Path to psxrecomp")
if(NOT EXISTS "${PSXRECOMP_ROOT}/runtime/runtime.cmake")
    message(FATAL_ERROR
        "PSXRecomp runtime is missing: ${PSXRECOMP_ROOT}/runtime/runtime.cmake\n"
        "This project expects the psxrecomp framework checkout at ${PSXRECOMP_ROOT}.\n"
        "Run: git submodule update --init --recursive\n"
        "If psxrecomp/ is not a submodule, set -DPSXRECOMP_ROOT=<path-to-psxrecomp>.")
endif()

project(MacrossVFX2Recomp LANGUAGES C CXX)

set(PSX_RECOMP_UI ON CACHE BOOL
    "Build the shared recomp-ui Dear ImGui launcher" FORCE)
set(PSX_SETUP_WIZARD ON CACHE BOOL
    "Advertise first-run setup wizard + Generate & rebuild in recomp-ui" FORCE)
set(PSX_ENABLE_VULKAN ON CACHE BOOL
    "Build the Vulkan renderer when the SDK is available" FORCE)

include("${PSXRECOMP_ROOT}/runtime/runtime.cmake")

set(PSX_PRELOADED_MODS "${CMAKE_CURRENT_SOURCE_DIR}/mods/preloaded")
if(NOT IS_DIRECTORY "${PSX_PRELOADED_MODS}")
    set(PSX_PRELOADED_MODS "NONE")
endif()

psxrecomp_add_game_runtime(psx-runtime
    PRELOADED_MODS_DIR "${PSX_PRELOADED_MODS}"
    ENABLE_SETUP_WIZARD
    PGXP
    EXE_NAME "Macross_VF_X2_Recompiled"
    WINDOW_TITLE "Macross VF-X2 Recompiled"
    DEFAULT_GAME_CONFIG_PATH "game.toml"
    MAX_PLAYERS 1
    GEN_MARKER "generated/SLPS_022.37_dispatch.c"
    GEN_FULL_GLOB "generated/SLPS_022.37_full_*.c"
    CODEGEN_SETUP_SOURCES codegen_setup.c
    EXCLUDE_BUILTIN_MODS
        psx.enhancement.cd-speed
        psx.enhancement.fast-loading
)

target_sources(psx-runtime PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/macross_mods.c")

# English localization: the game applies the official NXP1000 xdelta to the
# player's own disc the first time English is turned on (src/
# english_localization.cpp). xz-embedded decodes the patch's LZMA sections.
set(MACROSS_XZ_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/xz-embedded")
add_library(macross_xz STATIC
    "${MACROSS_XZ_DIR}/xz_crc32.c"
    "${MACROSS_XZ_DIR}/xz_dec_stream.c"
    "${MACROSS_XZ_DIR}/xz_dec_lzma2.c")
target_include_directories(macross_xz PUBLIC "${MACROSS_XZ_DIR}")
target_compile_definitions(macross_xz PRIVATE XZ_DEC_DYNALLOC)
target_sources(psx-runtime PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/english_localization.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/english_vcdiff.cpp")
target_link_libraries(psx-runtime PRIVATE macross_xz)
if(WIN32)
    target_link_libraries(psx-runtime PRIVATE winhttp)
endif()

# Stage runtime configs next to the exe for direct build/ launches.
# recomplauncher.json belongs beside the exe in every release folder.
foreach(_PSX_RUNTIME_CONFIG game.toml game_options.toml recomplauncher.json)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_PSX_RUNTIME_CONFIG}")
        add_custom_command(TARGET psx-runtime POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/${_PSX_RUNTIME_CONFIG}"
                "$<TARGET_FILE_DIR:psx-runtime>/${_PSX_RUNTIME_CONFIG}"
            COMMENT "Staging ${_PSX_RUNTIME_CONFIG}"
            VERBATIM)
    endif()
endforeach()
