# M10 External-Consumer SDK CMake Package & Install Contract (SDK-8)
#
# Mechanically verifies the installed OpenOmegaSDK CMake package contract:
#   1. Installs ONLY the OpenOmegaSDK component (`--component OpenOmegaSDK`)
#      into a clean isolated prefix (works in both Debug and Release on Windows
#      and Linux without touching the default portable runtime package).
#   2. Audits the installed prefix:
#      - Verifies OpenOmegaSDKConfig.cmake, OpenOmegaSDKConfigVersion.cmake,
#        and OpenOmegaSDKTargets.cmake exist.
#      - Scans every installed header under include/: enforces the strict
#        five-subtree allowlist (omega/{asset,simulation,gameplay,persistence,
#        profiles}/*.h), rejects retail/content/archive/vfs/frontend/runtime/
#        media/compat/debug/multiplayer/sdl paths and pop_terrain_index.h, and
#        verifies no installed header includes a forbidden path.
#      - Scans OpenOmegaSDKTargets*.cmake: requires all five OpenOmega::omega_*
#        promoted targets, rejects any forbidden/non-promoted target, and
#        ensures no build-tree or source-tree paths leak into the package.
#   3. Configures, builds, and runs samples/sdk8_external_consumer out-of-tree
#      strictly against -DCMAKE_PREFIX_PATH=${SDK_PREFIX}, verifying exit code
#      0 and the exact verification banner.

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED OMEGA_BUILD_DIR OR NOT IS_DIRECTORY "${OMEGA_BUILD_DIR}")
    message(FATAL_ERROR "OMEGA_BUILD_DIR must name an existing directory: '${OMEGA_BUILD_DIR}'")
endif()
if(NOT DEFINED OMEGA_SOURCE_DIR OR NOT IS_DIRECTORY "${OMEGA_SOURCE_DIR}")
    message(FATAL_ERROR "OMEGA_SOURCE_DIR must name an existing directory: '${OMEGA_SOURCE_DIR}'")
endif()
if(NOT DEFINED OMEGA_CMAKE_GENERATOR OR OMEGA_CMAKE_GENERATOR STREQUAL "")
    message(FATAL_ERROR "OMEGA_CMAKE_GENERATOR is required")
endif()

if(NOT DEFINED OMEGA_CONFIG)
    set(OMEGA_CONFIG "")
endif()
if(NOT DEFINED OMEGA_CMAKE_GENERATOR_PLATFORM)
    set(OMEGA_CMAKE_GENERATOR_PLATFORM "")
endif()
if(NOT DEFINED OMEGA_CXX_COMPILER)
    set(OMEGA_CXX_COMPILER "")
endif()
if(NOT DEFINED OMEGA_CXX_COMPILER_ID)
    set(OMEGA_CXX_COMPILER_ID "")
endif()
if(NOT DEFINED OMEGA_MAKE_PROGRAM)
    set(OMEGA_MAKE_PROGRAM "")
endif()

if(NOT DEFINED OMEGA_IS_MULTI_CONFIG)
    if(OMEGA_CMAKE_GENERATOR MATCHES "^(Visual Studio |Xcode|Ninja Multi-Config)")
        set(OMEGA_IS_MULTI_CONFIG TRUE)
    else()
        set(OMEGA_IS_MULTI_CONFIG FALSE)
    endif()
endif()

set(_config_tag "${OMEGA_CONFIG}")
if(_config_tag STREQUAL "")
    set(_config_tag "default")
endif()

if(NOT DEFINED OMEGA_WORK_DIR OR OMEGA_WORK_DIR STREQUAL "")
    set(OMEGA_WORK_DIR "${OMEGA_BUILD_DIR}/sdk-consumer-contract/${_config_tag}")
endif()

set(SDK_PREFIX "${OMEGA_WORK_DIR}/sdk-prefix")
set(CONSUMER_SOURCE "${OMEGA_SOURCE_DIR}/samples/sdk8_external_consumer")
set(CONSUMER_BUILD "${OMEGA_WORK_DIR}/consumer-build")

if(NOT IS_DIRECTORY "${CONSUMER_SOURCE}")
    message(FATAL_ERROR "External consumer sample directory missing: '${CONSUMER_SOURCE}'")
endif()

# Step 1: Clean work directory and install ONLY the OpenOmegaSDK component.
file(REMOVE_RECURSE "${OMEGA_WORK_DIR}")
file(MAKE_DIRECTORY "${SDK_PREFIX}" "${CONSUMER_BUILD}")

set(_install_command
    "${CMAKE_COMMAND}"
    --install "${OMEGA_BUILD_DIR}"
    --component OpenOmegaSDK
    --prefix "${SDK_PREFIX}"
)
if(NOT OMEGA_CONFIG STREQUAL "")
    list(APPEND _install_command --config "${OMEGA_CONFIG}")
endif()

execute_process(
    COMMAND ${_install_command}
    RESULT_VARIABLE _install_rc
    OUTPUT_VARIABLE _install_out
    ERROR_VARIABLE _install_err
    TIMEOUT 60
)
if(NOT _install_rc EQUAL 0)
    message(FATAL_ERROR
        "OpenOmegaSDK component install failed (exit ${_install_rc}):\n"
        "STDOUT:\n${_install_out}\nSTDERR:\n${_install_err}")
endif()

# Step 2: Mechanically audit the installed SDK prefix.
set(_cmake_pkg_dir "${SDK_PREFIX}/lib/cmake/OpenOmegaSDK")
foreach(_req_pkg_file IN ITEMS
        "${_cmake_pkg_dir}/OpenOmegaSDKConfig.cmake"
        "${_cmake_pkg_dir}/OpenOmegaSDKConfigVersion.cmake"
        "${_cmake_pkg_dir}/OpenOmegaSDKTargets.cmake")
    if(NOT EXISTS "${_req_pkg_file}" OR IS_DIRECTORY "${_req_pkg_file}")
        message(FATAL_ERROR
            "OpenOmegaSDK package contract failed: required file missing: '${_req_pkg_file}'")
    endif()
endforeach()

# Reject any portable-app payload leaking into the SDK prefix.
file(GLOB _prefix_top_entries LIST_DIRECTORIES TRUE RELATIVE "${SDK_PREFIX}" "${SDK_PREFIX}/*")
foreach(_top_entry IN LISTS _prefix_top_entries)
    if(NOT _top_entry MATCHES "^(include|lib|bin)$")
        message(FATAL_ERROR
            "OpenOmegaSDK package contract failed: unexpected top-level install entry '${_top_entry}' in ${SDK_PREFIX}")
    endif()
endforeach()

set(_include_root "${SDK_PREFIX}/include")
if(NOT IS_DIRECTORY "${_include_root}")
    message(FATAL_ERROR "OpenOmegaSDK package contract failed: missing include directory '${_include_root}'")
endif()

file(GLOB_RECURSE _installed_include_files
    LIST_DIRECTORIES FALSE
    RELATIVE "${_include_root}"
    "${_include_root}/*"
)
if(NOT _installed_include_files)
    message(FATAL_ERROR "OpenOmegaSDK package contract failed: no headers installed under '${_include_root}'")
endif()

set(_seen_asset FALSE)
set(_seen_simulation FALSE)
set(_seen_gameplay FALSE)
set(_seen_persistence FALSE)
set(_seen_profiles FALSE)

set(_forbidden_segment_regex
    "(^|/)(retail|content|archive|vfs|frontend|frontend_presentation|frontend_text|runtime|media|compat|debug|multiplayer|multiplayer_net|launcher|sdl|sdl3)(/|$)"
)
set(_forbidden_asset_header_regex
    "(^|/)(cooked_asset_container|interchange_exporters|model_ir_validate|pop_terrain_index|project_scene_source|frontend_ir|level_ir|lpd_envelope_ir|opening_movie_source|par_text_envelope_ir|skas_text_envelope_ir|source_locator)\\.h$"
)
set(_allowed_asset_headers
    "omega/asset/audio_ir.h"
    "omega/asset/decode.h"
    "omega/asset/geometry_ir.h"
    "omega/asset/indexed_image_ir.h"
    "omega/asset/level_content_ir.h"
    "omega/asset/level_material_catalogs_ir.h"
    "omega/asset/level_spatial_ir.h"
    "omega/asset/material_catalog_ir.h"
    "omega/asset/model_ir.h"
    "omega/asset/model_ir_result.h"
    "omega/asset/render_mesh_ir.h"
    "omega/asset/scene_ir.h"
    "omega/asset/spatial_mesh_ir.h"
    "omega/asset/texture_storage_ir.h"
)
set(_forbidden_header_include_regex
    "omega/(retail|content|core|archive|vfs|frontend|frontend_presentation|frontend_text|media|compat|runtime|debug|multiplayer|multiplayer_net|launcher)/|SDL3/|omega/asset/(cooked_asset_container|interchange_exporters|model_ir_validate|pop_terrain_index|project_scene_source|frontend_ir|level_ir|lpd_envelope_ir|opening_movie_source|par_text_envelope_ir|skas_text_envelope_ir|source_locator)\\.h"
)

foreach(_inc_rel IN LISTS _installed_include_files)
    file(TO_CMAKE_PATH "${_inc_rel}" _inc_rel)
    string(TOLOWER "${_inc_rel}" _inc_lower)

    if(_inc_lower MATCHES "${_forbidden_segment_regex}" OR
       _inc_lower MATCHES "${_forbidden_asset_header_regex}" OR
       _inc_lower MATCHES "retail" OR
       _inc_lower MATCHES "sdl")
        message(FATAL_ERROR
            "OpenOmegaSDK package contract failed: forbidden installed header '${_inc_rel}'")
    endif()

    if(NOT _inc_rel MATCHES "^omega/(asset|simulation|gameplay|persistence|profiles)/[^/]+\\.h$")
        message(FATAL_ERROR
            "OpenOmegaSDK package contract failed: header outside promoted five-subtree allowlist: '${_inc_rel}'")
    endif()

    if(_inc_rel MATCHES "^omega/asset/")
        if(NOT _inc_rel IN_LIST _allowed_asset_headers)
            message(FATAL_ERROR
                "OpenOmegaSDK package contract failed: non-promoted or core-backed omega/asset header installed: '${_inc_rel}'")
        endif()
        set(_seen_asset TRUE)
    elseif(_inc_rel MATCHES "^omega/simulation/")
        set(_seen_simulation TRUE)
    elseif(_inc_rel MATCHES "^omega/gameplay/")
        set(_seen_gameplay TRUE)
    elseif(_inc_rel MATCHES "^omega/persistence/")
        set(_seen_persistence TRUE)
    elseif(_inc_rel MATCHES "^omega/profiles/")
        set(_seen_profiles TRUE)
    endif()

    file(STRINGS "${_include_root}/${_inc_rel}" _hdr_lines)
    foreach(_hdr_line IN LISTS _hdr_lines)
        if(_hdr_line MATCHES "^[ \t]*#[ \t]*include[ \t]*[\"<]([^\">]+)[\">]")
            set(_hdr_inc "${CMAKE_MATCH_1}")
            if(_hdr_inc MATCHES "${_forbidden_header_include_regex}")
                message(FATAL_ERROR
                    "OpenOmegaSDK package contract failed: installed header '${_inc_rel}' includes forbidden header '${_hdr_inc}'")
            endif()
            if(_hdr_inc MATCHES "^omega/" AND NOT EXISTS "${_include_root}/${_hdr_inc}")
                message(FATAL_ERROR
                    "OpenOmegaSDK package contract failed: installed header '${_inc_rel}' includes missing header '${_hdr_inc}' outside SDK prefix")
            endif()
        endif()
    endforeach()
endforeach()

if(NOT (_seen_asset AND _seen_simulation AND _seen_gameplay AND _seen_persistence AND _seen_profiles))
    message(FATAL_ERROR
        "OpenOmegaSDK package contract failed: one or more promoted header subtrees are empty "
        "(asset=${_seen_asset}, simulation=${_seen_simulation}, gameplay=${_seen_gameplay}, "
        "persistence=${_seen_persistence}, profiles=${_seen_profiles})")
endif()

# Audit OpenOmegaSDKTargets.cmake (and config-specific export files).
file(READ "${_cmake_pkg_dir}/OpenOmegaSDKTargets.cmake" _targets_content)
set(_required_exported_targets
    "OpenOmega::omega_assets"
    "OpenOmega::omega_simulation"
    "OpenOmega::omega_gameplay"
    "OpenOmega::omega_persistence"
    "OpenOmega::omega_profiles"
)

foreach(_req_target IN LISTS _required_exported_targets)
    string(FIND "${_targets_content}" "${_req_target}" _target_pos)
    if(_target_pos EQUAL -1)
        message(FATAL_ERROR
            "OpenOmegaSDK package contract failed: required exported target '${_req_target}' missing from OpenOmegaSDKTargets.cmake")
    endif()
endforeach()

# Verify the exact set of declared targets in OpenOmegaSDKTargets.cmake matches the 5 promoted targets.
string(REGEX MATCHALL "add_(library|executable)\\(([^ \t\r\n\\)]+)" _declared_target_matches "${_targets_content}")
set(_declared_targets "")
foreach(_match IN LISTS _declared_target_matches)
    string(REGEX REPLACE "^add_(library|executable)\\(" "" _decl_name "${_match}")
    list(APPEND _declared_targets "${_decl_name}")
endforeach()
list(SORT _declared_targets)
set(_expected_declared_targets ${_required_exported_targets})
list(SORT _expected_declared_targets)
if(NOT _declared_targets STREQUAL _expected_declared_targets)
    message(FATAL_ERROR
        "OpenOmegaSDK package contract failed: exported target set mismatch\n"
        "expected=[${_expected_declared_targets}]\n"
        "actual=[${_declared_targets}]")
endif()

set(_forbidden_target_tokens
    "omega_retail_formats"
    "omega_content"
    "omega_core"
    "omega_frontend"
    "omega_frontend_presentation"
    "omega_frontend_text"
    "omega_frontend_triangle_kernel"
    "omega_media"
    "omega_ps2_compat"
    "omega_runtime"
    "omega_multiplayer"
    "omega_multiplayer_net"
    "omega_sdl_backend"
    "omega_app_core"
    "omega_app_host"
    "omega_native_persistence"
    "omega_launcher_core"
    "omega_launcher_host"
    "openomega_launcher"
    "openomega"
    "omega_tool"
    "omega_assetc"
    "omega_mp_node"
    "SDL3"
)

file(GLOB _all_target_cmake_files "${_cmake_pkg_dir}/OpenOmegaSDKTargets*.cmake")
file(TO_CMAKE_PATH "${OMEGA_SOURCE_DIR}" _norm_source_dir)
file(TO_CMAKE_PATH "${OMEGA_BUILD_DIR}" _norm_build_dir)
foreach(_tfile IN LISTS _all_target_cmake_files)
    file(READ "${_tfile}" _tfile_content)
    foreach(_forbid_tok IN LISTS _forbidden_target_tokens)
        string(FIND "${_tfile_content}" "${_forbid_tok}" _forbid_pos)
        if(NOT _forbid_pos EQUAL -1)
            message(FATAL_ERROR
                "OpenOmegaSDK package contract failed: forbidden token '${_forbid_tok}' found in '${_tfile}'")
        endif()
    endforeach()
    string(FIND "${_tfile_content}" "${_norm_source_dir}" _src_leak_pos)
    if(NOT _src_leak_pos EQUAL -1)
        message(FATAL_ERROR
            "OpenOmegaSDK package contract failed: build-host source path leaked into '${_tfile}'")
    endif()
    string(FIND "${_tfile_content}" "${_norm_build_dir}" _bld_leak_pos)
    if(NOT _bld_leak_pos EQUAL -1)
        message(FATAL_ERROR
            "OpenOmegaSDK package contract failed: build-host binary path leaked into '${_tfile}'")
    endif()
endforeach()

# Step 3: Configure, build, and execute samples/sdk8_external_consumer out-of-tree.
set(_configure_args
    -S "${CONSUMER_SOURCE}"
    -B "${CONSUMER_BUILD}"
    -G "${OMEGA_CMAKE_GENERATOR}"
    "-DCMAKE_PREFIX_PATH=${SDK_PREFIX}"
)
if(OMEGA_CMAKE_GENERATOR MATCHES "^Visual Studio ")
    if(NOT OMEGA_CMAKE_GENERATOR_PLATFORM STREQUAL "")
        list(APPEND _configure_args -A "${OMEGA_CMAKE_GENERATOR_PLATFORM}")
    endif()
else()
    if(NOT OMEGA_CXX_COMPILER STREQUAL "")
        list(APPEND _configure_args "-DCMAKE_CXX_COMPILER=${OMEGA_CXX_COMPILER}")
    endif()
    if(NOT OMEGA_MAKE_PROGRAM STREQUAL "" AND EXISTS "${OMEGA_MAKE_PROGRAM}")
        list(APPEND _configure_args "-DCMAKE_MAKE_PROGRAM=${OMEGA_MAKE_PROGRAM}")
    endif()
endif()

if(OMEGA_CXX_COMPILER_ID STREQUAL "MSVC")
    list(APPEND _configure_args "-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded")
endif()

if(OMEGA_IS_MULTI_CONFIG)
    if(OMEGA_CMAKE_GENERATOR STREQUAL "Ninja Multi-Config" AND NOT OMEGA_CONFIG STREQUAL "")
        list(APPEND _configure_args "-DCMAKE_CONFIGURATION_TYPES=${OMEGA_CONFIG}")
    endif()
else()
    if(NOT OMEGA_CONFIG STREQUAL "")
        list(APPEND _configure_args "-DCMAKE_BUILD_TYPE=${OMEGA_CONFIG}")
    endif()
endif()

set(_build_args
    --build "${CONSUMER_BUILD}"
)
if(OMEGA_IS_MULTI_CONFIG AND NOT OMEGA_CONFIG STREQUAL "")
    list(APPEND _build_args --config "${OMEGA_CONFIG}")
endif()

# When running under CTest from a plain Windows shell without vcvars64 active,
# non-IDE MSVC generators (such as Ninja Multi-Config) need the MSVC/Windows
# SDK INCLUDE/LIB/PATH environment initialized from the configured compiler's
# Visual Studio installation.
set(_need_msvc_vcvars FALSE)
if(WIN32 AND OMEGA_CXX_COMPILER_ID STREQUAL "MSVC" AND
   NOT OMEGA_CMAKE_GENERATOR MATCHES "^Visual Studio ")
    if("$ENV{INCLUDE}" STREQUAL "" OR "$ENV{LIB}" STREQUAL "")
        set(_need_msvc_vcvars TRUE)
    endif()
endif()

set(_vcvars_bat "")
if(_need_msvc_vcvars AND NOT OMEGA_CXX_COMPILER STREQUAL "")
    get_filename_component(_probe_dir "${OMEGA_CXX_COMPILER}" DIRECTORY)
    foreach(_depth RANGE 1 10)
        set(_candidate_vcvars "${_probe_dir}/Auxiliary/Build/vcvars64.bat")
        if(EXISTS "${_candidate_vcvars}")
            set(_vcvars_bat "${_candidate_vcvars}")
            break()
        endif()
        get_filename_component(_parent_dir "${_probe_dir}" DIRECTORY)
        if(_parent_dir STREQUAL _probe_dir)
            break()
        endif()
        set(_probe_dir "${_parent_dir}")
    endforeach()
endif()

if(_need_msvc_vcvars AND NOT _vcvars_bat STREQUAL "")
    file(TO_NATIVE_PATH "${_vcvars_bat}" _native_vcvars_bat)
    file(TO_NATIVE_PATH "${CMAKE_COMMAND}" _native_cmake_exe)

    set(_cfg_line "\"${_native_cmake_exe}\"")
    foreach(_arg IN LISTS _configure_args)
        string(APPEND _cfg_line " \"${_arg}\"")
    endforeach()
    set(_bld_line "\"${_native_cmake_exe}\"")
    foreach(_arg IN LISTS _build_args)
        string(APPEND _bld_line " \"${_arg}\"")
    endforeach()

    set(_build_script "${OMEGA_WORK_DIR}/run_consumer_build.cmd")
    file(WRITE "${_build_script}"
        "@echo off\r\n"
        "setlocal\r\n"
        "call \"${_native_vcvars_bat}\" >nul || exit /b 1\r\n"
        "set CC=\r\n"
        "set CXX=\r\n"
        "${_cfg_line} || exit /b 1\r\n"
        "${_bld_line} || exit /b 1\r\n"
    )
    file(TO_NATIVE_PATH "${_build_script}" _native_build_script)
    set(_comspec "$ENV{ComSpec}")
    if(_comspec STREQUAL "")
        set(_comspec "cmd.exe")
    endif()
    execute_process(
        COMMAND "${_comspec}" /d /s /c call "${_native_build_script}"
        RESULT_VARIABLE _consumer_build_rc
        OUTPUT_VARIABLE _consumer_build_out
        ERROR_VARIABLE _consumer_build_err
        TIMEOUT 90
    )
    if(NOT _consumer_build_rc EQUAL 0)
        message(FATAL_ERROR
            "External consumer configure/build failed under vcvars64 (exit ${_consumer_build_rc}):\n"
            "STDOUT:\n${_consumer_build_out}\nSTDERR:\n${_consumer_build_err}")
    endif()
else()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" ${_configure_args}
        RESULT_VARIABLE _cfg_rc
        OUTPUT_VARIABLE _cfg_out
        ERROR_VARIABLE _cfg_err
        TIMEOUT 60
    )
    if(NOT _cfg_rc EQUAL 0)
        message(FATAL_ERROR
            "External consumer configure failed (exit ${_cfg_rc}):\n"
            "STDOUT:\n${_cfg_out}\nSTDERR:\n${_cfg_err}")
    endif()

    execute_process(
        COMMAND "${CMAKE_COMMAND}" ${_build_args}
        RESULT_VARIABLE _bld_rc
        OUTPUT_VARIABLE _bld_out
        ERROR_VARIABLE _bld_err
        TIMEOUT 60
    )
    if(NOT _bld_rc EQUAL 0)
        message(FATAL_ERROR
            "External consumer build failed (exit ${_bld_rc}):\n"
            "STDOUT:\n${_bld_out}\nSTDERR:\n${_bld_err}")
    endif()
endif()

if(WIN32)
    set(_exe_suffix ".exe")
else()
    set(_exe_suffix "")
endif()

set(_consumer_exe "")
if(NOT OMEGA_CONFIG STREQUAL "" AND
   EXISTS "${CONSUMER_BUILD}/${OMEGA_CONFIG}/openomega_sdk8_external_consumer${_exe_suffix}")
    set(_consumer_exe "${CONSUMER_BUILD}/${OMEGA_CONFIG}/openomega_sdk8_external_consumer${_exe_suffix}")
elseif(EXISTS "${CONSUMER_BUILD}/openomega_sdk8_external_consumer${_exe_suffix}")
    set(_consumer_exe "${CONSUMER_BUILD}/openomega_sdk8_external_consumer${_exe_suffix}")
else()
    message(FATAL_ERROR
        "Built external consumer executable not found under '${CONSUMER_BUILD}' "
        "(config='${OMEGA_CONFIG}')")
endif()

execute_process(
    COMMAND "${_consumer_exe}"
    RESULT_VARIABLE _run_rc
    OUTPUT_VARIABLE _run_out
    ERROR_VARIABLE _run_err
    TIMEOUT 30
)
if(NOT _run_rc EQUAL 0)
    message(FATAL_ERROR
        "External consumer executable failed (exit ${_run_rc}):\n"
        "STDOUT:\n${_run_out}\nSTDERR:\n${_run_err}")
endif()

string(FIND "${_run_out}" "openomega_sdk8_external_consumer: all checks passed" _banner_pos)
if(_banner_pos EQUAL -1)
    message(FATAL_ERROR
        "External consumer executable did not emit expected verification banner:\n${_run_out}")
endif()

# Clean up scratch artifacts after all checks pass (preserved on failure for diagnostics).
file(REMOVE_RECURSE "${OMEGA_WORK_DIR}")

list(LENGTH _installed_include_files _installed_header_count)
message(STATUS
    "omega_sdk_external_consumer_contract: PASS "
    "(config=${_config_tag}, headers=${_installed_header_count}, targets=5)")
