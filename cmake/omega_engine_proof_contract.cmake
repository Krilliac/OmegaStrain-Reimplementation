# M10 Retail-Independent Engine Proof Link-Graph Contract (SDK-8)
#
# Mechanically verifies that omega_engine_proof_sample:
#   1. Links ONLY promoted retail-independent engine targets
#      (omega_assets, omega_simulation, omega_gameplay, omega_persistence,
#       omega_profiles), with ZERO retail/content/core/frontend/runtime/SDL/app
#      targets anywhere in its transitive CMake link graph.
#   2. Includes ZERO forbidden headers in native/tests/engine_proof_sample.cpp.
#   3. Executes cleanly at runtime and prints its verification banner.

cmake_minimum_required(VERSION 3.24)

if(NOT DEFINED OMEGA_PROOF_LINK_GRAPH OR OMEGA_PROOF_LINK_GRAPH STREQUAL "")
    message(FATAL_ERROR "OMEGA_PROOF_LINK_GRAPH must be a non-empty list of linked targets.")
endif()

if(NOT DEFINED OMEGA_PROOF_SOURCE_FILE OR NOT EXISTS "${OMEGA_PROOF_SOURCE_FILE}")
    message(FATAL_ERROR "OMEGA_PROOF_SOURCE_FILE does not exist: '${OMEGA_PROOF_SOURCE_FILE}'")
endif()

if(NOT DEFINED OMEGA_PROOF_EXECUTABLE OR NOT EXISTS "${OMEGA_PROOF_EXECUTABLE}")
    message(FATAL_ERROR "OMEGA_PROOF_EXECUTABLE does not exist: '${OMEGA_PROOF_EXECUTABLE}'")
endif()

set(_required_targets
    omega_assets
    omega_simulation
    omega_gameplay
    omega_persistence
    omega_profiles
)

set(_forbidden_targets
    omega_retail_formats
    omega_content
    omega_core
    omega_frontend
    omega_frontend_presentation
    omega_frontend_text
    omega_frontend_triangle_kernel
    omega_media
    omega_ps2_compat
    omega_runtime
    omega_sdl_backend
    omega_launcher_core
    omega_launcher_host
    openomega
    openomega_launcher
    omega_tool
    SDL3::SDL3
    SDL3::SDL3-static
    SDL3::SDL3-shared
    SDL3
)

foreach(_req IN LISTS _required_targets)
    list(FIND OMEGA_PROOF_LINK_GRAPH "${_req}" _idx)
    if(_idx EQUAL -1)
        message(FATAL_ERROR
            "M10 link-graph contract failed: required engine target '${_req}' missing from link graph: ${OMEGA_PROOF_LINK_GRAPH}")
    endif()
endforeach()

foreach(_forbid IN LISTS _forbidden_targets)
    list(FIND OMEGA_PROOF_LINK_GRAPH "${_forbid}" _idx)
    if(NOT _idx EQUAL -1)
        message(FATAL_ERROR
            "M10 link-graph contract failed: forbidden target '${_forbid}' found in omega_engine_proof_sample link graph: ${OMEGA_PROOF_LINK_GRAPH}")
    endif()
endforeach()

# Also reject any unexpected omega_* target outside the promoted allowlist.
set(_allowed_omega_targets ${_required_targets})
foreach(_entry IN LISTS OMEGA_PROOF_LINK_GRAPH)
    if(_entry MATCHES "^(omega_|openomega)")
        list(FIND _allowed_omega_targets "${_entry}" _allowed_idx)
        if(_allowed_idx EQUAL -1)
            message(FATAL_ERROR
                "M10 link-graph contract failed: non-promoted target '${_entry}' found in omega_engine_proof_sample link graph: ${OMEGA_PROOF_LINK_GRAPH}")
        endif()
    endif()
endforeach()

# Source-level include boundary verification.
file(STRINGS "${OMEGA_PROOF_SOURCE_FILE}" _source_lines)
set(_forbidden_include_pattern
    "omega/(retail|content|core|frontend|frontend_presentation|frontend_text|media|compat|runtime|launcher)/|SDL3/"
)
foreach(_line IN LISTS _source_lines)
    if(_line MATCHES "^[ \t]*#[ \t]*include[ \t]*[\"<]([^\">]+)[\">]")
        set(_inc "${CMAKE_MATCH_1}")
        if(_inc MATCHES "${_forbidden_include_pattern}")
            message(FATAL_ERROR
                "M10 link-graph contract failed: forbidden include '${_inc}' in ${OMEGA_PROOF_SOURCE_FILE}")
        endif()
    endif()
endforeach()

# Execute the built retail-independent sample binary as part of the contract.
execute_process(
    COMMAND "${OMEGA_PROOF_EXECUTABLE}"
    RESULT_VARIABLE _run_rc
    OUTPUT_VARIABLE _run_out
    ERROR_VARIABLE _run_err
)
if(NOT _run_rc EQUAL 0)
    message(FATAL_ERROR
        "M10 engine proof sample failed (exit ${_run_rc}):\nSTDOUT:\n${_run_out}\nSTDERR:\n${_run_err}")
endif()

string(FIND "${_run_out}" "omega_engine_proof_sample: all checks passed" _banner_pos)
if(_banner_pos EQUAL -1)
    message(FATAL_ERROR
        "M10 engine proof sample did not emit expected verification banner:\n${_run_out}")
endif()

message(STATUS
    "omega_engine_proof_link_contract: PASS (verified link graph: ${OMEGA_PROOF_LINK_GRAPH})")
