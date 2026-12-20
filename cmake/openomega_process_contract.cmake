cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED OPENOMEGA_EXECUTABLE OR OPENOMEGA_EXECUTABLE STREQUAL "")
    message(FATAL_ERROR "OPENOMEGA_EXECUTABLE is required")
endif()
if(NOT EXISTS "${OPENOMEGA_EXECUTABLE}")
    message(FATAL_ERROR "OPENOMEGA_EXECUTABLE does not name an existing file")
endif()
if(NOT DEFINED OPENOMEGA_NATIVE_PERSISTENCE_FIXTURE_WRITER OR
   OPENOMEGA_NATIVE_PERSISTENCE_FIXTURE_WRITER STREQUAL "")
    message(FATAL_ERROR "OPENOMEGA_NATIVE_PERSISTENCE_FIXTURE_WRITER is required")
endif()
if(NOT IS_ABSOLUTE "${OPENOMEGA_NATIVE_PERSISTENCE_FIXTURE_WRITER}" OR
   NOT EXISTS "${OPENOMEGA_NATIVE_PERSISTENCE_FIXTURE_WRITER}" OR
   IS_DIRECTORY "${OPENOMEGA_NATIVE_PERSISTENCE_FIXTURE_WRITER}")
    message(FATAL_ERROR
        "OPENOMEGA_NATIVE_PERSISTENCE_FIXTURE_WRITER must name an existing absolute file")
endif()

function(normalize_process_output output_variable input_value)
    string(REPLACE "\r\n" "\n" normalized "${input_value}")
    string(REPLACE "\r" "\n" normalized "${normalized}")
    set(${output_variable} "${normalized}" PARENT_SCOPE)
endfunction()

function(run_openomega_case case_name expect_success expected_stdout expected_stderr)
    execute_process(
        COMMAND "${OPENOMEGA_EXECUTABLE}" ${ARGN}
        WORKING_DIRECTORY "${process_working_directory}"
        RESULT_VARIABLE actual_result
        OUTPUT_VARIABLE actual_stdout
        ERROR_VARIABLE actual_stderr
    )

    normalize_process_output(actual_stdout "${actual_stdout}")
    normalize_process_output(actual_stderr "${actual_stderr}")

    foreach(forbidden_fragment IN LISTS openomega_forbidden_diagnostic_fragments)
        string(FIND "${actual_stdout}${actual_stderr}" "${forbidden_fragment}"
            forbidden_position)
        if(NOT forbidden_position EQUAL -1)
            message(FATAL_ERROR
                "${case_name}: process output disclosed a forbidden private-path fragment")
        endif()
    endforeach()

    if(expect_success)
        if(NOT actual_result STREQUAL "0")
            message(FATAL_ERROR
                "${case_name}: expected exit code 0, got '${actual_result}'")
        endif()
    elseif(actual_result STREQUAL "0")
        message(FATAL_ERROR "${case_name}: expected a nonzero exit code, got 0")
    elseif(NOT actual_result MATCHES "^[0-9]+$")
        message(FATAL_ERROR
            "${case_name}: process did not report a numeric exit code: '${actual_result}'")
    endif()

    if(NOT actual_stdout STREQUAL expected_stdout)
        message(FATAL_ERROR
            "${case_name}: stdout mismatch\nexpected=[${expected_stdout}]\n"
            "actual=[${actual_stdout}]")
    endif()
    if(NOT actual_stderr STREQUAL expected_stderr)
        message(FATAL_ERROR
            "${case_name}: stderr mismatch\nexpected=[${expected_stderr}]\n"
            "actual=[${actual_stderr}]")
    endif()
endfunction()

function(run_native_persistence_fixture_writer_case case_name native_save_directory)
    execute_process(
        COMMAND "${OPENOMEGA_NATIVE_PERSISTENCE_FIXTURE_WRITER}"
            "${native_save_directory}"
        WORKING_DIRECTORY "${process_working_directory}"
        RESULT_VARIABLE actual_result
        OUTPUT_VARIABLE actual_stdout
        ERROR_VARIABLE actual_stderr
        TIMEOUT 10
    )

    normalize_process_output(actual_stdout "${actual_stdout}")
    normalize_process_output(actual_stderr "${actual_stderr}")
    foreach(forbidden_fragment IN LISTS openomega_forbidden_diagnostic_fragments)
        string(FIND "${actual_stdout}${actual_stderr}" "${forbidden_fragment}"
            forbidden_position)
        if(NOT forbidden_position EQUAL -1)
            message(FATAL_ERROR
                "${case_name}: fixture-writer output disclosed a forbidden private-path fragment")
        endif()
    endforeach()

    if(NOT actual_result STREQUAL "0")
        message(FATAL_ERROR
            "${case_name}: fixture writer failed with '${actual_result}'\n"
            "stdout=[${actual_stdout}]\nstderr=[${actual_stderr}]")
    endif()
    if(NOT "${actual_stdout}" STREQUAL "${fixture_writer_stdout}")
        message(FATAL_ERROR
            "${case_name}: stdout mismatch\nexpected=[${fixture_writer_stdout}]\n"
            "actual=[${actual_stdout}]")
    endif()
    if(NOT actual_stderr STREQUAL "")
        message(FATAL_ERROR
            "${case_name}: expected empty stderr, got [${actual_stderr}]")
    endif()
endfunction()

function(require_native_save_genesis case_name native_save_directory)
    if(NOT EXISTS "${native_save_directory}" OR
       NOT IS_DIRECTORY "${native_save_directory}" OR
       IS_SYMLINK "${native_save_directory}")
        message(FATAL_ERROR "${case_name}: native-save directory is invalid")
    endif()

    file(GLOB native_save_entries
        LIST_DIRECTORIES TRUE
        RELATIVE "${native_save_directory}"
        "${native_save_directory}/*"
    )
    list(SORT native_save_entries)
    set(expected_native_save_entries
        "openomega-save-a.oodb"
        "openomega-save-b.oodb"
        "openomega-save.lock"
    )
    list(SORT expected_native_save_entries)
    if(NOT native_save_entries STREQUAL expected_native_save_entries)
        message(FATAL_ERROR
            "${case_name}: native-save entries differ\n"
            "expected=[${expected_native_save_entries}]\n"
            "actual=[${native_save_entries}]"
        )
    endif()

    foreach(snapshot IN ITEMS openomega-save-a.oodb openomega-save-b.oodb)
        set(snapshot_path "${native_save_directory}/${snapshot}")
        if(NOT EXISTS "${snapshot_path}" OR IS_DIRECTORY "${snapshot_path}" OR
           IS_SYMLINK "${snapshot_path}")
            message(FATAL_ERROR "${case_name}: ${snapshot} is not a regular file")
        endif()
        file(SIZE "${snapshot_path}" snapshot_size)
        if(NOT snapshot_size EQUAL 64)
            message(FATAL_ERROR
                "${case_name}: ${snapshot} is not a generation-zero snapshot")
        endif()
        file(SHA256 "${snapshot_path}" snapshot_hash)
        if(NOT snapshot_hash STREQUAL
           "5017fce9c2b7f1fe487d6d35ed3ae5af6ac1826460044af0c03af5155d6d11f4")
            message(FATAL_ERROR
                "${case_name}: ${snapshot} bytes do not match format-v1 genesis")
        endif()
    endforeach()

    set(lock_path "${native_save_directory}/openomega-save.lock")
    if(NOT EXISTS "${lock_path}" OR IS_DIRECTORY "${lock_path}" OR
       IS_SYMLINK "${lock_path}")
        message(FATAL_ERROR "${case_name}: native-save lock is not a regular file")
    endif()
    file(SIZE "${lock_path}" lock_size)
    if(NOT lock_size EQUAL 0)
        message(FATAL_ERROR "${case_name}: native-save lock file is not empty")
    endif()
endfunction()

function(directory_manifest root output_variable)
    if(NOT EXISTS "${root}")
        set(${output_variable} "<missing>" PARENT_SCOPE)
        return()
    endif()
    file(GLOB_RECURSE entries
        LIST_DIRECTORIES TRUE
        RELATIVE "${root}"
        "${root}/*"
    )
    list(SORT entries)
    set(manifest "")
    foreach(relative_path IN LISTS entries)
        set(absolute_path "${root}/${relative_path}")
        if(IS_SYMLINK "${absolute_path}")
            string(APPEND manifest "L|${relative_path}\n")
        elseif(IS_DIRECTORY "${absolute_path}")
            string(APPEND manifest "D|${relative_path}\n")
        elseif(EXISTS "${absolute_path}")
            file(SIZE "${absolute_path}" file_size)
            file(SHA256 "${absolute_path}" file_hash)
            string(APPEND manifest
                "F|${relative_path}|${file_size}|${file_hash}\n")
        else()
            string(APPEND manifest "N|${relative_path}\n")
        endif()
    endforeach()
    set(${output_variable} "${manifest}" PARENT_SCOPE)
endfunction()

function(require_same_manifest case_name expected actual)
    if(NOT "${expected}" STREQUAL "${actual}")
        message(FATAL_ERROR
            "${case_name}: filesystem manifest changed\n"
            "before=[${expected}]\nafter=[${actual}]"
        )
    endif()
endfunction()

string(CONCAT openomega_usage
    "usage: openomega [-h|--help]\n"
    "       openomega [--config=PATH] [--input-profile=PATH] [--set=KEY=VALUE ...] "
    "[--frames=N [--capture-run [--replay-capture]]] "
    "[--screenshot-frame=N] [--fixed-capture-step] [--headless] "
    "[--data-root=PATH [--level=CODE]] [--probe-only] "
    "[--opening-movie=PATH | --opening-movie-member=NAME] "
    "[--developer-diagnostics [--start-diagnostic-play] [--diagnostic-summary] [--canonical-level-view | --3d-sandbox [--cooked-package=PATH] [--mp-host[=PORT] | --mp-join=HOST:PORT] [--mp-name=NAME]]]\n"
)
# E-0089's empty-profile startup exercises the bounded front-end model without entering the frame
# loop; stdout remains the established process contract and no profile is implicitly created.
string(CONCAT zero_frame_stdout
    "OpenOmega native persistence: profiles=0\n"
    "OpenOmega native shell: rendered_frames=0\n"
)
string(CONCAT confirmed_zero_frame_stdout
    "OpenOmega native persistence: profiles=1\n"
    "OpenOmega native shell: rendered_frames=0\n"
)
set(fixture_writer_stdout
    "OpenOmega native persistence fixture: profiles=1 active=confirmed\n")
set(empty_data_root "${CMAKE_CURRENT_BINARY_DIR}/openomega-process-contract-empty-data-root")
set(process_working_directory
    "${CMAKE_CURRENT_BINARY_DIR}/openomega-process-contract-working-directory")
set(private_missing_data_root
    "${process_working_directory}/PrivateUser-SecretVault-missing-game-data")
file(REMOVE_RECURSE "${empty_data_root}")
file(MAKE_DIRECTORY "${empty_data_root}")
file(REMOVE_RECURSE "${process_working_directory}")
file(MAKE_DIRECTORY "${process_working_directory}")
file(REMOVE_RECURSE "${private_missing_data_root}")

if("$ENV{OPENOMEGA_TEST_PROFILE_ROOT}" STREQUAL "" OR
   NOT "$ENV{LOCALAPPDATA}" STREQUAL "$ENV{OPENOMEGA_TEST_PROFILE_ROOT}/local-app-data" OR
   NOT "$ENV{XDG_CONFIG_HOME}" STREQUAL "$ENV{OPENOMEGA_TEST_PROFILE_ROOT}/xdg-config-home" OR
   NOT "$ENV{XDG_DATA_HOME}" STREQUAL "$ENV{OPENOMEGA_TEST_PROFILE_ROOT}/xdg-data-home" OR
   NOT "$ENV{HOME}" STREQUAL "$ENV{OPENOMEGA_TEST_PROFILE_ROOT}/home")
    message(FATAL_ERROR "synthetic runtime-profile environment is required")
endif()

# E-0075 consults only the host-family profile root captured by the composition root. A malformed
# neighboring file remains irrelevant unless selected explicitly.
file(WRITE "${process_working_directory}/openomega.cfg"
    "content.level_code = AMBIENT1\n")

if(WIN32)
    set(default_profile_directory "$ENV{LOCALAPPDATA}/OpenOmega")
    set(native_save_directory "$ENV{LOCALAPPDATA}/OpenOmega/native-save")
elseif(APPLE)
    set(default_profile_directory
        "$ENV{HOME}/Library/Application Support/OpenOmega")
    set(native_save_directory
        "$ENV{HOME}/Library/Application Support/OpenOmega/native-save")
else()
    set(default_profile_directory "$ENV{XDG_CONFIG_HOME}/openomega")
    set(native_save_directory "$ENV{XDG_DATA_HOME}/openomega/native-save")
endif()
set(default_profile "${default_profile_directory}/openomega.cfg")
file(REMOVE_RECURSE "${default_profile_directory}")
file(REMOVE_RECURSE "${native_save_directory}")

set(missing_root_config "${process_working_directory}/missing-root.cfg")
file(WRITE "${missing_root_config}" "content.level_code = MINSK\n")
set(empty_root_config "${process_working_directory}/empty-root.cfg")
file(WRITE "${empty_root_config}" "content.data_root =\n")
set(invalid_level_config "${process_working_directory}/invalid-level.cfg")
file(WRITE "${invalid_level_config}"
    "content.data_root = secret-configured-root\n"
    "content.level_code = secret-invalid-level\n")
set(configured_root_config "${process_working_directory}/configured-root.cfg")
file(WRITE "${configured_root_config}" "content.data_root = ${empty_data_root}\n")
set(explicit_empty_config "${process_working_directory}/explicit-empty.cfg")
file(WRITE "${explicit_empty_config}" "")
set(missing_explicit_config
    "${process_working_directory}/PrivateUser-SecretVault-missing-explicit.cfg")
set(synthetic_users_prefix "C:/Users/")
set(synthetic_owner_home "${synthetic_users_prefix}PrivateUser/SecretVault")
set(malformed_private_config
    "${process_working_directory}/PrivateUser-SecretVault-malformed.cfg")
file(WRITE "${malformed_private_config}"
    "PrivateUser.SecretVault = ${synthetic_owner_home}/raw-secret-malformed\n")
set(duplicate_private_config
    "${process_working_directory}/PrivateUser-SecretVault-duplicate.cfg")
file(WRITE "${duplicate_private_config}"
    "privateuser.secretvault = PrivateUser-first-secret\n"
    "privateuser.secretvault = SecretVault-second-secret\n")
set(private_integer_config
    "${process_working_directory}/PrivateUser-SecretVault-integer.cfg")
file(WRITE "${private_integer_config}"
    "jobs.worker_count = ${synthetic_owner_home}/raw-secret-integer\n")
set(private_severity_config
    "${process_working_directory}/PrivateUser-SecretVault-severity.cfg")
file(WRITE "${private_severity_config}"
    "log.minimum_severity = PrivateUser-SecretVault-raw-secret-severity\n")
set(private_unknown_config
    "${process_working_directory}/PrivateUser-SecretVault-unknown.cfg")
file(WRITE "${private_unknown_config}"
    "privateuser.secretvault = PrivateUser-SecretVault-raw-secret-unknown\n")
set(openomega_forbidden_diagnostic_fragments
    "PrivateUser"
    "SecretVault"
    "privateuser"
    "secretvault"
    "raw-secret"
    "C:/Users/"
    "secret-configured-root"
    "secret-invalid-level"
    "synthetic-runtime-profiles"
    "${private_missing_data_root}"
    "${missing_explicit_config}"
    "${default_profile}"
)

# Keep every probe-root precedence case before the first startup that may create native state.
run_openomega_case(probe_failure_precedes_persistence FALSE ""
    "content startup [missing-required-file]: game-data root is missing SYSTEM.CNF\n"
    "--data-root=${empty_data_root}" --probe-only
)
if(EXISTS "${native_save_directory}" OR IS_SYMLINK "${native_save_directory}")
    message(FATAL_ERROR "probe-only failure touched native persistence")
endif()

run_openomega_case(probe_explicit_config_root_reaches_startup FALSE ""
    "content startup [missing-required-file]: game-data root is missing SYSTEM.CNF\n"
    "--config=${configured_root_config}" --probe-only
)
if(EXISTS "${native_save_directory}" OR IS_SYMLINK "${native_save_directory}")
    message(FATAL_ERROR "explicit-config probe touched native persistence")
endif()

file(MAKE_DIRECTORY "${default_profile_directory}")
file(WRITE "${default_profile}" "content.data_root = ${empty_data_root}\n")
run_openomega_case(probe_default_config_root_reaches_startup FALSE ""
    "content startup [missing-required-file]: game-data root is missing SYSTEM.CNF\n"
    --probe-only
)
if(EXISTS "${native_save_directory}" OR IS_SYMLINK "${native_save_directory}")
    message(FATAL_ERROR "default-config probe touched native persistence")
endif()
file(REMOVE "${default_profile}")

run_openomega_case(probe_without_effective_root_fails_late FALSE ""
    "content startup [invalid-options]: content startup requires a data root\n"
    --probe-only
)
if(EXISTS "${native_save_directory}" OR IS_SYMLINK "${native_save_directory}")
    message(FATAL_ERROR "rootless probe touched native persistence")
endif()

run_openomega_case(zero_frames TRUE "${zero_frame_stdout}" "" --frames=0)
require_native_save_genesis("first zero-frame startup" "${native_save_directory}")
directory_manifest("${native_save_directory}" native_save_after_first_startup)
run_openomega_case(zero_frames_reopen TRUE "${zero_frame_stdout}" "" --frames=0)
directory_manifest("${native_save_directory}" native_save_after_reopen)
require_same_manifest("second zero-frame native-save reopen"
    "${native_save_after_first_startup}" "${native_save_after_reopen}")

# E-0109 prepares one generated profile through the same typed persistence owner used by the app.
# The writer receives only a dedicated synthetic native-save path; neither executable may mutate
# the process working tree or the neighboring generated roots.
set(confirmed_profile_root
    "$ENV{OPENOMEGA_TEST_PROFILE_ROOT}/confirmed-active-profile")
file(REMOVE_RECURSE "${confirmed_profile_root}")
file(MAKE_DIRECTORY
    "${confirmed_profile_root}/local-app-data"
    "${confirmed_profile_root}/xdg-config-home"
    "${confirmed_profile_root}/xdg-data-home"
    "${confirmed_profile_root}/synthetic-home"
)
if(WIN32)
    set(confirmed_native_save_directory
        "${confirmed_profile_root}/local-app-data/OpenOmega/native-save")
elseif(APPLE)
    set(confirmed_native_save_directory
        "${confirmed_profile_root}/synthetic-home/Library/Application Support/OpenOmega/native-save")
else()
    set(confirmed_native_save_directory
        "${confirmed_profile_root}/xdg-data-home/openomega/native-save")
endif()
if(EXISTS "${confirmed_native_save_directory}" OR
   IS_SYMLINK "${confirmed_native_save_directory}")
    message(FATAL_ERROR "confirmed-profile native-save precondition is not absent")
endif()

directory_manifest("${process_working_directory}" confirmed_working_tree_before)
directory_manifest("${empty_data_root}" confirmed_empty_data_before)
set(saved_contract_profile_root "$ENV{OPENOMEGA_TEST_PROFILE_ROOT}")
set(saved_contract_local_app_data "$ENV{LOCALAPPDATA}")
set(saved_contract_xdg_config_home "$ENV{XDG_CONFIG_HOME}")
set(saved_contract_xdg_data_home "$ENV{XDG_DATA_HOME}")
set(saved_contract_home "$ENV{HOME}")
set(ENV{OPENOMEGA_TEST_PROFILE_ROOT} "${confirmed_profile_root}")
set(ENV{LOCALAPPDATA} "${confirmed_profile_root}/local-app-data")
set(ENV{XDG_CONFIG_HOME} "${confirmed_profile_root}/xdg-config-home")
set(ENV{XDG_DATA_HOME} "${confirmed_profile_root}/xdg-data-home")
set(ENV{HOME} "${confirmed_profile_root}/synthetic-home")

run_native_persistence_fixture_writer_case(
    confirmed_profile_writer "${confirmed_native_save_directory}")
directory_manifest("${confirmed_native_save_directory}"
    confirmed_native_save_after_writer)
directory_manifest("${confirmed_profile_root}" confirmed_profile_after_writer)
run_openomega_case(confirmed_profile_zero_frames TRUE
    "${confirmed_zero_frame_stdout}" ""
    "--config=${explicit_empty_config}" --frames=0)
directory_manifest("${confirmed_native_save_directory}"
    confirmed_native_save_after_first_open)
directory_manifest("${confirmed_profile_root}" confirmed_profile_after_first_open)
require_same_manifest("confirmed-profile first native-save reopen"
    "${confirmed_native_save_after_writer}"
    "${confirmed_native_save_after_first_open}")
require_same_manifest("confirmed-profile first profile-root reopen"
    "${confirmed_profile_after_writer}" "${confirmed_profile_after_first_open}")
run_openomega_case(confirmed_profile_zero_frames_reopen TRUE
    "${confirmed_zero_frame_stdout}" ""
    "--config=${explicit_empty_config}" --frames=0)
directory_manifest("${confirmed_native_save_directory}"
    confirmed_native_save_after_second_open)
directory_manifest("${confirmed_profile_root}" confirmed_profile_after_second_open)
require_same_manifest("confirmed-profile second native-save reopen"
    "${confirmed_native_save_after_writer}"
    "${confirmed_native_save_after_second_open}")
require_same_manifest("confirmed-profile second profile-root reopen"
    "${confirmed_profile_after_writer}" "${confirmed_profile_after_second_open}")

set(ENV{OPENOMEGA_TEST_PROFILE_ROOT} "${saved_contract_profile_root}")
set(ENV{LOCALAPPDATA} "${saved_contract_local_app_data}")
set(ENV{XDG_CONFIG_HOME} "${saved_contract_xdg_config_home}")
set(ENV{XDG_DATA_HOME} "${saved_contract_xdg_data_home}")
set(ENV{HOME} "${saved_contract_home}")
directory_manifest("${process_working_directory}" confirmed_working_tree_after)
directory_manifest("${empty_data_root}" confirmed_empty_data_after)
require_same_manifest("confirmed-profile process working tree"
    "${confirmed_working_tree_before}" "${confirmed_working_tree_after}")
require_same_manifest("confirmed-profile unrelated empty data root"
    "${confirmed_empty_data_before}" "${confirmed_empty_data_after}")

file(MAKE_DIRECTORY "${default_profile}")
run_openomega_case(nonregular_default_profile FALSE ""
    "runtime configuration default profile: config path is not a regular file\n"
    --frames=0
)
file(REMOVE_RECURSE "${default_profile}")

file(MAKE_DIRECTORY "${default_profile_directory}")
file(WRITE "${default_profile}" "content.data_root = ${empty_data_root}\n")
run_openomega_case(default_root_reaches_startup FALSE ""
    "content startup [missing-required-file]: game-data root is missing SYSTEM.CNF\n"
    --frames=0
)

file(WRITE "${default_profile}" "not a setting\n")
run_openomega_case(malformed_default FALSE ""
    "runtime configuration default profile: config line 1 is missing '='\n"
    --frames=0
)
run_openomega_case(malformed_default_precedes_direct_content FALSE ""
    "runtime configuration default profile: config line 1 is missing '='\n"
    "--data-root=${empty_data_root}" --frames=0
)
run_openomega_case(explicit_config_bypasses_malformed_default TRUE
    "${zero_frame_stdout}" ""
    "--config=${explicit_empty_config}" --frames=0
)
run_openomega_case(explicit_missing_remains_fatal FALSE ""
    "runtime configuration explicit profile: unable to open config file\n"
    "--config=${missing_explicit_config}" --frames=0
)
run_openomega_case(explicit_malformed_key_is_private FALSE ""
    "runtime configuration explicit profile: config line 1: config key contains a byte outside [a-z0-9_.]\n"
    "--config=${malformed_private_config}" --frames=0
)
run_openomega_case(explicit_duplicate_key_is_private FALSE ""
    "runtime configuration explicit profile: config line 2 duplicates an earlier key\n"
    "--config=${duplicate_private_config}" --frames=0
)
run_openomega_case(explicit_integer_value_is_private FALSE ""
    "runtime configuration: jobs.worker_count: config integer value must be a canonical base-10 int64\n"
    "--config=${private_integer_config}" --frames=0
)
run_openomega_case(explicit_unsupported_value_is_private FALSE ""
    "runtime configuration: log.minimum_severity must be one of trace, debug, info, warning, or error\n"
    "--config=${private_severity_config}" --frames=0
)
run_openomega_case(explicit_unknown_key_is_private FALSE ""
    "runtime configuration: unknown runtime setting\n"
    "--config=${private_unknown_config}" --frames=0
)
run_openomega_case(set_malformed_key_is_private FALSE ""
    "--set override: config override: config key contains a byte outside [a-z0-9_.]\n"
    "--config=${explicit_empty_config}"
    "--set=PrivateUser.SecretVault=${synthetic_owner_home}/raw-secret-set"
    --frames=0
)
run_openomega_case(set_integer_value_is_private FALSE ""
    "runtime configuration: jobs.worker_count: config integer value must be a canonical base-10 int64\n"
    "--config=${explicit_empty_config}"
    "--set=jobs.worker_count=${synthetic_owner_home}/raw-secret-set"
    --frames=0
)
run_openomega_case(set_unsupported_value_is_private FALSE ""
    "runtime configuration: log.minimum_severity must be one of trace, debug, info, warning, or error\n"
    "--config=${explicit_empty_config}"
    "--set=log.minimum_severity=PrivateUser-SecretVault-raw-secret-set"
    --frames=0
)
run_openomega_case(set_unknown_key_is_private FALSE ""
    "runtime configuration: unknown runtime setting\n"
    "--config=${explicit_empty_config}"
    "--set=privateuser.secretvault=PrivateUser-SecretVault-raw-secret-set"
    --frames=0
)
run_openomega_case(set_duplicate_key_is_private FALSE ""
    "--set key may be specified only once\n${openomega_usage}"
    "--set=privateuser.secretvault=PrivateUser-first-secret"
    "--set=privateuser.secretvault=SecretVault-second-secret"
)

if(WIN32)
    set(saved_native_data_root "$ENV{LOCALAPPDATA}")
    unset(ENV{LOCALAPPDATA})
elseif(APPLE)
    set(saved_native_data_root "$ENV{HOME}")
    unset(ENV{HOME})
else()
    set(saved_native_data_root "$ENV{XDG_DATA_HOME}")
    set(saved_native_home "$ENV{HOME}")
    unset(ENV{XDG_DATA_HOME})
    unset(ENV{HOME})
endif()
run_openomega_case(native_save_path_unavailable FALSE ""
    "native persistence [path-unavailable]: native persistence default path: no usable absolute platform data root\n"
    "--config=${explicit_empty_config}" --frames=0
)
if(WIN32)
    set(ENV{LOCALAPPDATA} "${saved_native_data_root}")
elseif(APPLE)
    set(ENV{HOME} "${saved_native_data_root}")
else()
    set(ENV{XDG_DATA_HOME} "${saved_native_data_root}")
    set(ENV{HOME} "${saved_native_home}")
endif()
run_openomega_case(help_bypasses_malformed_default TRUE "${openomega_usage}" "" --help)
run_openomega_case(parse_error_bypasses_malformed_default FALSE ""
    "unknown option: --replay-capture\n${openomega_usage}"
    --replay-capture=true
)

# Direct content launch cases below intentionally run with no default profile.
file(REMOVE "${default_profile}")

run_openomega_case(config_missing_root FALSE ""
    "content launch profile [missing-data-root]: content.data_root is required when content.level_code is set\n"
    "--config=${missing_root_config}" --frames=0
)
run_openomega_case(config_empty_root FALSE ""
    "content launch profile [invalid-data-root]: content.data_root must be a non-empty valid path\n"
    "--config=${empty_root_config}" --frames=0
)
run_openomega_case(config_invalid_level FALSE ""
    "content launch profile [invalid-level-code]: content.level_code must name one of the known level codes\n"
    "--config=${invalid_level_config}" --frames=0
)
run_openomega_case(config_invalid_even_with_direct_cli FALSE ""
    "content launch profile [invalid-level-code]: content.level_code must name one of the known level codes\n"
    "--config=${invalid_level_config}" "--data-root=${empty_data_root}" --frames=0
)
run_openomega_case(configured_root_reaches_startup FALSE ""
    "content startup [missing-required-file]: game-data root is missing SYSTEM.CNF\n"
    "--config=${configured_root_config}" --frames=0
)
run_openomega_case(set_supplies_missing_root FALSE ""
    "content startup [missing-required-file]: game-data root is missing SYSTEM.CNF\n"
    "--config=${missing_root_config}" "--set=content.data_root=${empty_data_root}" --frames=0
)
run_openomega_case(missing_system_config FALSE ""
    "content startup [missing-required-file]: game-data root is missing SYSTEM.CNF\n"
    "--data-root=${empty_data_root}"
)
run_openomega_case(missing_private_game_data_root_is_redacted FALSE ""
    "content startup [mount-failed]: unable to mount game-data root\n"
    "--data-root=${private_missing_data_root}" --frames=0
)
run_openomega_case(capture_without_frames FALSE ""
    "--capture-run requires --frames\n${openomega_usage}"
    --capture-run
)
run_openomega_case(replay_without_capture FALSE ""
    "--replay-capture requires --capture-run\n${openomega_usage}"
    --frames=1 --replay-capture
)
run_openomega_case(replay_without_frames FALSE ""
    "--capture-run requires --frames\n${openomega_usage}"
    --replay-capture --capture-run
)
run_openomega_case(capture_zero_frames FALSE ""
    "--capture-run requires --frames in the range 1..65536\n${openomega_usage}"
    --frames=0 --capture-run
)
run_openomega_case(capture_over_limit FALSE ""
    "--capture-run requires --frames in the range 1..65536\n${openomega_usage}"
    --frames=65537 --capture-run
)
run_openomega_case(capture_requires_developer_diagnostics FALSE ""
    "--capture-run requires --developer-diagnostics\n${openomega_usage}"
    --frames=1 --capture-run
)
run_openomega_case(canonical_level_view_requires_developer_diagnostics FALSE ""
    "--canonical-level-view requires --developer-diagnostics\n${openomega_usage}"
    --canonical-level-view
)
run_openomega_case(sandbox_3d_requires_developer_diagnostics FALSE ""
    "--3d-sandbox requires --developer-diagnostics\n${openomega_usage}"
    --3d-sandbox
)
run_openomega_case(sandbox_3d_excludes_canonical_level_view FALSE ""
    "--3d-sandbox cannot be combined with --canonical-level-view\n${openomega_usage}"
    --developer-diagnostics --3d-sandbox --canonical-level-view
)
run_openomega_case(sandbox_3d_excludes_probe_only FALSE ""
    "--probe-only cannot be combined with --3d-sandbox\n${openomega_usage}"
    --developer-diagnostics --3d-sandbox --probe-only
)
run_openomega_case(sandbox_3d_excludes_capture_run FALSE ""
    "--3d-sandbox cannot be combined with --capture-run\n${openomega_usage}"
    --developer-diagnostics --3d-sandbox --capture-run --frames=1
)
run_openomega_case(cooked_package_requires_developer_diagnostics FALSE ""
    "--cooked-package requires --developer-diagnostics\n${openomega_usage}"
    "--cooked-package=${private_missing_data_root}/secret.oocook"
)
run_openomega_case(cooked_package_requires_sandbox_3d FALSE ""
    "--cooked-package requires --3d-sandbox\n${openomega_usage}"
    --developer-diagnostics "--cooked-package=${private_missing_data_root}/secret.oocook"
)
run_openomega_case(cooked_package_excludes_data_root FALSE ""
    "--cooked-package cannot be combined with --data-root\n${openomega_usage}"
    --developer-diagnostics --3d-sandbox "--data-root=${empty_data_root}"
    "--cooked-package=${private_missing_data_root}/secret.oocook"
)

string(CONCAT mp_host_default_zero_frame_stdout
    "OpenOmega native persistence: profiles=0\n"
    "OpenOmega multiplayer sandbox: mode=host port=27960\n"
    "OpenOmega native shell: rendered_frames=0\n"
)
run_openomega_case(mp_host_default_zero_frames TRUE
    "${mp_host_default_zero_frame_stdout}" ""
    "--config=${explicit_empty_config}"
    --developer-diagnostics --3d-sandbox --mp-host --frames=0
)
string(CONCAT mp_host_custom_zero_frame_stdout
    "OpenOmega native persistence: profiles=0\n"
    "OpenOmega multiplayer sandbox: mode=host port=28123\n"
    "OpenOmega native shell: rendered_frames=0\n"
)
run_openomega_case(mp_host_custom_port_zero_frames TRUE
    "${mp_host_custom_zero_frame_stdout}" ""
    "--config=${explicit_empty_config}"
    --developer-diagnostics --3d-sandbox --mp-host=28123 --frames=0
)
string(CONCAT mp_join_zero_frame_stdout
    "OpenOmega native persistence: profiles=0\n"
    "OpenOmega multiplayer sandbox: mode=join host=127.0.0.1 port=28123\n"
    "OpenOmega native shell: rendered_frames=0\n"
)
run_openomega_case(mp_join_zero_frames TRUE
    "${mp_join_zero_frame_stdout}" ""
    "--config=${explicit_empty_config}"
    --developer-diagnostics --3d-sandbox --mp-join=127.0.0.1:28123 --frames=0
)
run_openomega_case(mp_host_requires_developer_diagnostics FALSE ""
    "--mp-host requires --developer-diagnostics\n${openomega_usage}"
    --mp-host
)
run_openomega_case(mp_host_requires_sandbox_3d FALSE ""
    "--mp-host requires --3d-sandbox\n${openomega_usage}"
    --developer-diagnostics --mp-host
)
run_openomega_case(mp_host_rejects_port_zero FALSE ""
    "--mp-host requires a port in the range 1..65535\n${openomega_usage}"
    --developer-diagnostics --3d-sandbox --mp-host=0
)
run_openomega_case(mp_host_rejects_port_65536 FALSE ""
    "--mp-host requires a port in the range 1..65535\n${openomega_usage}"
    --developer-diagnostics --3d-sandbox --mp-host=65536
)
run_openomega_case(mp_host_rejects_u32_wrap_4294967297 FALSE ""
    "--mp-host requires a port in the range 1..65535\n${openomega_usage}"
    --developer-diagnostics --3d-sandbox --mp-host=4294967297
)
run_openomega_case(mp_join_requires_sandbox_3d FALSE ""
    "--mp-join requires --3d-sandbox\n${openomega_usage}"
    --developer-diagnostics --mp-join=127.0.0.1:27960
)
run_openomega_case(mp_join_rejects_bad_ipv4_without_leak FALSE ""
    "--mp-join requires a valid IPv4 HOST:PORT with port in the range 1..65535\n${openomega_usage}"
    --developer-diagnostics --3d-sandbox "--mp-join=PrivateUser.SecretVault:27960"
)
run_openomega_case(mp_host_and_mp_join_mutually_exclusive FALSE ""
    "--mp-host and --mp-join are mutually exclusive\n${openomega_usage}"
    --developer-diagnostics --3d-sandbox --mp-host --mp-join=127.0.0.1:27960
)
string(CONCAT mp_host_named_zero_frame_stdout
    "OpenOmega native persistence: profiles=0\n"
    "OpenOmega multiplayer sandbox: mode=host port=28123 name=Agent_01\n"
    "OpenOmega native shell: rendered_frames=0\n"
)
run_openomega_case(mp_host_with_name_zero_frames TRUE
    "${mp_host_named_zero_frame_stdout}" ""
    "--config=${explicit_empty_config}"
    "--input-profile=${private_missing_data_root}/bindings.cfg"
    --developer-diagnostics --3d-sandbox --mp-host=28123 --mp-name=Agent_01 --frames=0
)
string(CONCAT mp_join_named_zero_frame_stdout
    "OpenOmega native persistence: profiles=0\n"
    "OpenOmega multiplayer sandbox: mode=join host=127.0.0.1 port=28123 name=Bravo-02\n"
    "OpenOmega native shell: rendered_frames=0\n"
)
run_openomega_case(mp_join_with_name_zero_frames TRUE
    "${mp_join_named_zero_frame_stdout}" ""
    "--config=${explicit_empty_config}"
    --developer-diagnostics --3d-sandbox --mp-join=127.0.0.1:28123 --mp-name=Bravo-02 --frames=0
)
run_openomega_case(input_profile_zero_frames_keeps_non_mp_stdout_unchanged TRUE
    "${zero_frame_stdout}" ""
    "--config=${explicit_empty_config}"
    "--input-profile=${private_missing_data_root}/bindings.cfg"
    --frames=0
)
run_openomega_case(mp_name_requires_mp_host_or_join FALSE ""
    "--mp-name requires --mp-host or --mp-join\n${openomega_usage}"
    --developer-diagnostics --3d-sandbox --mp-name=Agent_01
)
run_openomega_case(mp_name_rejects_bad_chars_without_leak FALSE ""
    "--mp-name requires 1..24 characters from [A-Za-z0-9_-]\n${openomega_usage}"
    --developer-diagnostics --3d-sandbox --mp-host "--mp-name=PrivateUser.Secret!"
)
run_openomega_case(input_profile_rejects_empty FALSE ""
    "--input-profile requires a valid path\n${openomega_usage}"
    --input-profile=
)
run_openomega_case(input_profile_excludes_probe_only FALSE ""
    "--probe-only cannot be combined with --input-profile\n${openomega_usage}"
    --probe-only "--input-profile=${private_missing_data_root}/bindings.cfg"
)

# Cross-platform headless crash-recovery sentinel contract on --frames=0.
# Verifies read-only inspection against the platform default runtime config
# directory (LOCALAPPDATA/OpenOmega on Windows, Application Support/OpenOmega
# on macOS, XDG_CONFIG_HOME/openomega on Linux) with zero file mutation and
# zero host-path leakage.
set(crash_recovery_profile_root
    "$ENV{OPENOMEGA_TEST_PROFILE_ROOT}/crash-recovery-sentinel")
file(REMOVE_RECURSE "${crash_recovery_profile_root}")
file(MAKE_DIRECTORY
    "${crash_recovery_profile_root}/local-app-data"
    "${crash_recovery_profile_root}/xdg-config-home"
    "${crash_recovery_profile_root}/xdg-data-home"
    "${crash_recovery_profile_root}/synthetic-home"
)
if(WIN32)
    set(crash_recovery_config_directory
        "${crash_recovery_profile_root}/local-app-data/OpenOmega")
elseif(APPLE)
    set(crash_recovery_config_directory
        "${crash_recovery_profile_root}/synthetic-home/Library/Application Support/OpenOmega")
else()
    set(crash_recovery_config_directory
        "${crash_recovery_profile_root}/xdg-config-home/openomega")
endif()
file(MAKE_DIRECTORY "${crash_recovery_config_directory}")
set(crash_recovery_sentinel_path
    "${crash_recovery_config_directory}/openomega-session.sentinel")
list(APPEND openomega_forbidden_diagnostic_fragments
    "crash-recovery-sentinel"
    "openomega-session.sentinel"
    "${crash_recovery_profile_root}"
    "${crash_recovery_sentinel_path}"
)

directory_manifest("${process_working_directory}" crash_recovery_working_tree_before)
directory_manifest("${empty_data_root}" crash_recovery_empty_data_before)
set(saved_crash_profile_root "$ENV{OPENOMEGA_TEST_PROFILE_ROOT}")
set(saved_crash_local_app_data "$ENV{LOCALAPPDATA}")
set(saved_crash_xdg_config_home "$ENV{XDG_CONFIG_HOME}")
set(saved_crash_xdg_data_home "$ENV{XDG_DATA_HOME}")
set(saved_crash_home "$ENV{HOME}")
set(ENV{OPENOMEGA_TEST_PROFILE_ROOT} "${crash_recovery_profile_root}")
set(ENV{LOCALAPPDATA} "${crash_recovery_profile_root}/local-app-data")
set(ENV{XDG_CONFIG_HOME} "${crash_recovery_profile_root}/xdg-config-home")
set(ENV{XDG_DATA_HOME} "${crash_recovery_profile_root}/xdg-data-home")
set(ENV{HOME} "${crash_recovery_profile_root}/synthetic-home")

file(WRITE "${crash_recovery_sentinel_path}"
    "schema=OOCRASH1\nstate=active\nconsecutive_unclean=2\n")
file(SHA256 "${crash_recovery_sentinel_path}" active_sentinel_hash_before)
string(CONCAT crash_recovery_active_zero_frame_stdout
    "OpenOmega native persistence: profiles=0\n"
    "OpenOmega crash recovery: prior unclean exit detected; "
    "safe mode recommended (prior_unclean_starts=2)\n"
    "OpenOmega native shell: rendered_frames=0\n"
)
run_openomega_case(crash_recovery_active_sentinel_zero_frames TRUE
    "${crash_recovery_active_zero_frame_stdout}" ""
    --frames=0
)
if(NOT EXISTS "${crash_recovery_sentinel_path}" OR
   IS_DIRECTORY "${crash_recovery_sentinel_path}" OR
   IS_SYMLINK "${crash_recovery_sentinel_path}")
    message(FATAL_ERROR
        "crash_recovery_active_sentinel_zero_frames: sentinel file was removed or altered")
endif()
file(SHA256 "${crash_recovery_sentinel_path}" active_sentinel_hash_after)
if(NOT active_sentinel_hash_before STREQUAL active_sentinel_hash_after)
    message(FATAL_ERROR
        "crash_recovery_active_sentinel_zero_frames: --frames=0 modified active sentinel bytes")
endif()

file(WRITE "${crash_recovery_sentinel_path}" "CORRUPT_SENTINEL")
file(SHA256 "${crash_recovery_sentinel_path}" corrupt_sentinel_hash_before)
string(CONCAT crash_recovery_corrupt_zero_frame_stdout
    "OpenOmega native persistence: profiles=0\n"
    "OpenOmega crash recovery: prior unclean exit detected; "
    "safe mode recommended (prior_unclean_starts=1)\n"
    "OpenOmega native shell: rendered_frames=0\n"
)
run_openomega_case(crash_recovery_corrupt_sentinel_zero_frames TRUE
    "${crash_recovery_corrupt_zero_frame_stdout}" ""
    --frames=0
)
if(NOT EXISTS "${crash_recovery_sentinel_path}" OR
   IS_DIRECTORY "${crash_recovery_sentinel_path}" OR
   IS_SYMLINK "${crash_recovery_sentinel_path}")
    message(FATAL_ERROR
        "crash_recovery_corrupt_sentinel_zero_frames: sentinel file was removed or altered")
endif()
file(SHA256 "${crash_recovery_sentinel_path}" corrupt_sentinel_hash_after)
if(NOT corrupt_sentinel_hash_before STREQUAL corrupt_sentinel_hash_after)
    message(FATAL_ERROR
        "crash_recovery_corrupt_sentinel_zero_frames: --frames=0 modified corrupt sentinel bytes")
endif()

set(ENV{OPENOMEGA_TEST_PROFILE_ROOT} "${saved_crash_profile_root}")
set(ENV{LOCALAPPDATA} "${saved_crash_local_app_data}")
set(ENV{XDG_CONFIG_HOME} "${saved_crash_xdg_config_home}")
set(ENV{XDG_DATA_HOME} "${saved_crash_xdg_data_home}")
set(ENV{HOME} "${saved_crash_home}")
directory_manifest("${process_working_directory}" crash_recovery_working_tree_after)
directory_manifest("${empty_data_root}" crash_recovery_empty_data_after)
require_same_manifest("crash-recovery process working tree"
    "${crash_recovery_working_tree_before}" "${crash_recovery_working_tree_after}")
require_same_manifest("crash-recovery unrelated empty data root"
    "${crash_recovery_empty_data_before}" "${crash_recovery_empty_data_after}")

directory_manifest("${native_save_directory}" native_save_after_contract)
require_same_manifest("process contract native-save stability"
    "${native_save_after_first_startup}" "${native_save_after_contract}")
