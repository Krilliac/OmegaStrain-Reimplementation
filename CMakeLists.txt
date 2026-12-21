cmake_minimum_required(VERSION 3.28)

if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()

project(OmegaStrainReimplementation VERSION 0.1.0 LANGUAGES CXX)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/OmegaSccache.cmake")
omega_enable_sccache_worktree_partition(
    OMEGA_SCCACHE_PARTITION_COMPILE_DEFINITION)
if(OMEGA_SCCACHE_PARTITION_COMPILE_DEFINITION)
    # Keep the unused partition macro on every object edge.  Changing only a
    # Ninja launcher rule does not reliably invalidate preexisting objects.
    add_compile_definitions(
        "${OMEGA_SCCACHE_PARTITION_COMPILE_DEFINITION}")
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY
    "MultiThreaded$<$<CONFIG:Debug>:Debug>$<$<NOT:$<CONFIG:Release>>:DLL>"
)
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    file(TO_NATIVE_PATH "${CMAKE_BINARY_DIR}" OMEGA_NATIVE_BINARY_DIRECTORY)
    file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}" OMEGA_NATIVE_SOURCE_DIRECTORY)
    add_compile_options(
        "$<$<CONFIG:Release>:/experimental:deterministic>"
        "$<$<CONFIG:Release>:/pathmap:${OMEGA_NATIVE_BINARY_DIRECTORY}=.build>"
        "$<$<CONFIG:Release>:/pathmap:${OMEGA_NATIVE_SOURCE_DIRECTORY}=.>"
    )
endif()

find_package(Threads REQUIRED)

if(CMAKE_SIZEOF_VOID_P LESS 8)
    message(FATAL_ERROR "OpenOmega requires a 64-bit host target (x86-64 is primary; portable core may support ARM64).")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT Embedded)

option(OMEGA_BUILD_RUNTIME "Build the OpenOmega native host shell" ON)
option(OMEGA_RUN_GPU_SMOKE_TEST
    "Register the hardware/display-dependent SDL GPU smoke tests with CTest"
    OFF
)

add_library(omega_core STATIC
    native/src/archive/hog_archive.cpp
    native/src/asset/cooked_asset_container.cpp
    native/src/asset/interchange_exporters.cpp
    native/src/asset/model_ir_validate.cpp
    native/src/asset/pop_terrain_index.cpp
    native/src/asset/project_scene_source.cpp
    native/src/vfs/virtual_file_system.cpp
)

target_include_directories(omega_core
    PUBLIC
        native/include
)

target_compile_features(omega_core PUBLIC cxx_std_23)

add_library(omega_persistence STATIC
    native/src/persistence/native_save_path.cpp
    native/src/persistence/pc_save_slot_store.cpp
    native/src/persistence/save_database.cpp
)
target_include_directories(omega_persistence
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/native/include>
        $<INSTALL_INTERFACE:include>
)
target_compile_features(omega_persistence PUBLIC cxx_std_23)
add_library(OpenOmega::omega_persistence ALIAS omega_persistence)

add_library(omega_profiles STATIC
    native/src/profiles/campaign_progress.cpp
    native/src/profiles/character_catalog.cpp
    native/src/profiles/profile_catalog.cpp
)
target_include_directories(omega_profiles
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/native/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(omega_profiles PUBLIC omega_persistence)
target_compile_features(omega_profiles PUBLIC cxx_std_23)
add_library(OpenOmega::omega_profiles ALIAS omega_profiles)

add_library(omega_ps2_compat STATIC
    native/src/compat/ps2_memory_card_export.cpp
    native/src/compat/ps2_memory_card_filesystem.cpp
    native/src/compat/ps2_memory_card_image.cpp
)
target_include_directories(omega_ps2_compat PUBLIC native/include)
target_compile_features(omega_ps2_compat PUBLIC cxx_std_23)

add_library(omega_assets INTERFACE)
target_include_directories(omega_assets
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/native/include>
        $<INSTALL_INTERFACE:include>
)
target_compile_features(omega_assets INTERFACE cxx_std_23)
add_library(OpenOmega::omega_assets ALIAS omega_assets)

add_library(omega_frontend STATIC
    native/src/frontend/compositor_math.cpp
)
target_include_directories(omega_frontend PUBLIC native/include)
target_link_libraries(omega_frontend PUBLIC omega_assets)
target_compile_features(omega_frontend PUBLIC cxx_std_23)

add_library(omega_media STATIC
    native/src/media/media_foundation_h262_decoder.cpp
    native/src/media/mpeg_program_stream_descriptor.cpp
    native/src/media/mpeg_video_elementary_stream.cpp
    native/src/media/nv12_to_rgba8.cpp
    native/src/media/pss_pcm_audio_stream.cpp
)
target_include_directories(omega_media PUBLIC native/include)
target_link_libraries(omega_media PUBLIC omega_assets)
target_compile_features(omega_media PUBLIC cxx_std_23)
if(WIN32)
    target_link_libraries(omega_media PRIVATE mfplat mfuuid ole32)
endif()

add_library(omega_simulation STATIC
    native/src/simulation/entity_registry.cpp
    native/src/simulation/simulation_world.cpp
)
target_include_directories(omega_simulation
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/native/include>
        $<INSTALL_INTERFACE:include>
)
target_compile_features(omega_simulation PUBLIC cxx_std_23)
add_library(OpenOmega::omega_simulation ALIAS omega_simulation)

add_library(omega_multiplayer STATIC
    native/src/multiplayer/mp_coop_events.cpp
    native/src/multiplayer/mp_lobby_controller.cpp
    native/src/multiplayer/mp_protocol.cpp
    native/src/multiplayer/mp_sandbox_sync.cpp
    native/src/multiplayer/mp_session.cpp
)
target_include_directories(omega_multiplayer PUBLIC native/include)
target_compile_features(omega_multiplayer PUBLIC cxx_std_23)
if(MSVC)
    target_compile_options(omega_multiplayer PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_multiplayer PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
    )
endif()

add_library(omega_multiplayer_net STATIC
    native/src/multiplayer_net/mp_session_runner.cpp
    native/src/multiplayer_net/mp_udp_transport.cpp
)
target_include_directories(omega_multiplayer_net PUBLIC native/include)
target_link_libraries(omega_multiplayer_net PUBLIC omega_multiplayer)
if(WIN32)
    target_link_libraries(omega_multiplayer_net PRIVATE ws2_32)
endif()
target_compile_features(omega_multiplayer_net PUBLIC cxx_std_23)
if(MSVC)
    target_compile_options(omega_multiplayer_net PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_multiplayer_net PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
    )
endif()

add_library(omega_gameplay STATIC
    native/src/gameplay/character_controller.cpp
    native/src/gameplay/combat.cpp
    native/src/gameplay/debug_locomotion.cpp
    native/src/gameplay/diagnostic_mission_lifecycle.cpp
    native/src/gameplay/diagnostic_proximity_trigger.cpp
    native/src/gameplay/diagnostic_target_fire.cpp
    native/src/gameplay/inventory_loadout.cpp
    native/src/gameplay/mission_graph.cpp
    native/src/gameplay/mission_trigger.cpp
    native/src/gameplay/npc_ai.cpp
    native/src/gameplay/objective_tracker.cpp
    native/src/gameplay/spatial_bvh.cpp
    native/src/gameplay/stealth_cover.cpp
)
target_include_directories(omega_gameplay
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/native/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(omega_gameplay PUBLIC omega_simulation omega_assets)
target_compile_features(omega_gameplay PUBLIC cxx_std_23)
add_library(OpenOmega::omega_gameplay ALIAS omega_gameplay)

add_library(omega_retail_formats STATIC
    native/src/retail/bnk_sound_bank_decoder.cpp
    native/src/retail/col_spatial_mesh_decoder.cpp
    native/src/retail/container_descriptors.cpp
    native/src/retail/fnt_envelope_descriptor.cpp
    native/src/retail/frontend_document_decoder.cpp
    native/src/retail/frontend_tdx_decoder.cpp
    native/src/retail/fnt_v3_decoder.cpp
    native/src/retail/gui_envelope_descriptor.cpp
    native/src/retail/gun_rig_decoder.cpp
    native/src/retail/ie_envelope_descriptor.cpp
    native/src/retail/lpd_envelope_decoder.cpp
    native/src/retail/par_text_envelope_decoder.cpp
    native/src/retail/pop_game_objects_decoder.cpp
    native/src/retail/pop_level_manifest_decoder.cpp
    native/src/retail/pop_post_terrain_hypothesis_descriptor.cpp
    native/src/retail/retail_string_table_decoder.cpp
    native/src/retail/ska_container_descriptor.cpp
    native/src/retail/skas_text_envelope_decoder.cpp
    native/src/retail/skel_animation_decoder.cpp
    native/src/retail/skm_container_descriptor.cpp
    native/src/retail/skm_visual_mesh_decoder.cpp
    native/src/retail/skl_container_descriptor.cpp
    native/src/retail/so_module_descriptor.cpp
    native/src/retail/sub_script_decoder.cpp
    native/src/retail/tbl_envelope_descriptor.cpp
    native/src/retail/tdx_texture_storage_decoder.cpp
    native/src/retail/vag_adpcm_decoder.cpp
    native/src/retail/vpk_wrapper_envelope_decoder.cpp
    native/src/retail/vum_layout_internal.cpp
    native/src/retail/vum_material_catalog_decoder.cpp
    native/src/retail/vum_render_payload_descriptor.cpp
    native/src/retail/vum_visual_geometry_decoder.cpp
)
target_include_directories(omega_retail_formats PUBLIC native/include)
target_link_libraries(omega_retail_formats PUBLIC omega_assets omega_core)
target_compile_features(omega_retail_formats PUBLIC cxx_std_23)

add_library(omega_frontend_text STATIC
    native/src/frontend_text/text_layout.cpp
)
target_include_directories(omega_frontend_text PUBLIC native/include)
target_link_libraries(omega_frontend_text PUBLIC omega_retail_formats)
target_compile_features(omega_frontend_text PUBLIC cxx_std_23)

add_library(omega_frontend_triangle_kernel STATIC
    native/src/frontend_presentation/screen_space_triangle_kernel.cpp
)
target_include_directories(omega_frontend_triangle_kernel PUBLIC native/include)
target_compile_features(omega_frontend_triangle_kernel PUBLIC cxx_std_23)

add_library(omega_content STATIC
    native/src/content/agent_appearance.cpp
    native/src/content/asset_importer.cpp
    native/src/content/asset_reconnaissance.cpp
    native/src/content/game_data_service.cpp
    native/src/content/level_render_bridge.cpp
    native/src/content/level_texture_store.cpp
    native/src/content/model_member_source.cpp
    native/src/content/retail_level_table.cpp
)
target_include_directories(omega_content PUBLIC native/include)
target_link_libraries(omega_content PUBLIC omega_assets PRIVATE omega_core omega_retail_formats)
target_compile_features(omega_content PUBLIC cxx_std_23)

add_library(omega_frontend_presentation STATIC
    native/src/frontend_presentation/ps2_to_pc_text_adapter.cpp
    native/src/frontend_presentation/retail_frontend_cpu_raster.cpp
    native/src/frontend_presentation/retail_presentation_requirements.cpp
    native/src/frontend_presentation/retail_root_visual_layer.cpp
    native/src/frontend_presentation/retail_front_end_frame.cpp
    native/src/frontend_presentation/retail_frontend_timeline.cpp
    native/src/frontend_presentation/retail_frontend_texture_sampler.cpp
    native/src/frontend_presentation/retail_mission_ring.cpp
    native/src/frontend_presentation/retail_title_compositor.cpp
)
target_include_directories(omega_frontend_presentation PUBLIC native/include)
target_link_libraries(omega_frontend_presentation
    PUBLIC omega_assets omega_frontend
    PRIVATE omega_content omega_frontend_triangle_kernel omega_frontend_text
)
target_compile_features(omega_frontend_presentation PUBLIC cxx_std_23)

add_library(omega_runtime STATIC
    native/src/runtime/animated_actor_mesh.cpp
    native/src/runtime/animation_clip.cpp
    native/src/runtime/asset_service.cpp
    native/src/runtime/audio_mix_stream.cpp
    native/src/runtime/audio_mixer.cpp
    native/src/runtime/cooked_sandbox_loader.cpp
    native/src/runtime/canonical_level_render_pages.cpp
    native/src/runtime/canonical_level_scene.cpp
    native/src/runtime/canonical_level_scene_materials.cpp
    native/src/runtime/canonical_level_view_camera.cpp
    native/src/runtime/canonical_level_viewer.cpp
    native/src/runtime/diagnostic_actor_scene.cpp
    native/src/runtime/level_texture_topology_preview.cpp
    native/src/runtime/config_service.cpp
    native/src/runtime/content_startup.cpp
    native/src/runtime/content_startup_diagnostic.cpp
    native/src/runtime/checkpoint_format.cpp
    native/src/runtime/cooked_asset_cache.cpp
    native/src/runtime/crash_recovery_sentinel.cpp
    native/src/runtime/frame_scheduler.cpp
    native/src/runtime/frame_time_tracker.cpp
    native/src/runtime/front_end_presentation_gate.cpp
    native/src/runtime/input_trace.cpp
    native/src/runtime/input_bindings.cpp
    native/src/runtime/input_tracker.cpp
    native/src/runtime/job_service.cpp
    native/src/runtime/launch_options.cpp
    native/src/runtime/log_service.cpp
    native/src/runtime/model_pose_evaluation.cpp
    native/src/runtime/packed24_transfer_debug_image.cpp
    native/src/runtime/render_draw_list.cpp
    native/src/runtime/render_mesh_draw_list.cpp
    native/src/runtime/render_mesh_pool.cpp
    native/src/runtime/render_texture_pool.cpp
    native/src/runtime/runtime_config_discovery.cpp
    native/src/runtime/run_capture_replay.cpp
    native/src/runtime/run_capture_session.cpp
    native/src/runtime/scheduler_elapsed_trace.cpp
    native/src/runtime/scene_structure_snapshot.cpp
    native/src/runtime/scene_transform.cpp
    native/src/runtime/free_fly_camera.cpp
    native/src/runtime/spatial_diagnostic_scene.cpp
    native/src/runtime/spatial_debug_image.cpp
    native/src/runtime/tactical_menu_image.cpp
    native/src/runtime/tdx_indexed4_candidate_debug_image.cpp
    native/src/runtime/tdx_indexed8_candidate_debug_image.cpp
    native/src/runtime/texture_storage_topology_debug_image.cpp
    native/src/runtime/runtime_settings.cpp
)
target_include_directories(omega_runtime PUBLIC native/include)
target_link_libraries(omega_runtime
    PUBLIC
        omega_assets
        omega_content
    PRIVATE
        Threads::Threads
)
target_compile_features(omega_runtime PUBLIC cxx_std_23)

if(MSVC)
    target_compile_options(omega_media PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_media PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
        -Wno-missing-field-initializers
    )
endif()

if(MSVC)
    target_compile_options(omega_core PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_core PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
endif()

if(MSVC)
    target_compile_options(omega_persistence PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_persistence PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
        -Wno-missing-field-initializers
    )
endif()

if(MSVC)
    target_compile_options(omega_profiles PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
    target_compile_options(omega_ps2_compat PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_profiles PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
        -Wno-missing-field-initializers
    )
    target_compile_options(omega_ps2_compat PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
        -Wno-missing-field-initializers
    )
endif()

if(MSVC)
    target_compile_options(omega_simulation PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_simulation PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
endif()

if(MSVC)
    target_compile_options(omega_gameplay PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_gameplay PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
endif()

if(MSVC)
    target_compile_options(omega_runtime PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_runtime PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
endif()

if(MSVC)
    target_compile_options(omega_content PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_content PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
endif()

if(MSVC)
    target_compile_options(omega_retail_formats PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_retail_formats PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
endif()

add_library(omega_app_core STATIC
    native/apps/openomega/briefing_controls_panel.cpp
    native/apps/openomega/front_end.cpp
    native/apps/openomega/run_capture.cpp
    native/apps/openomega/run_replay_session.cpp
)
target_include_directories(omega_app_core PUBLIC native/apps/openomega)
target_link_libraries(omega_app_core
    PUBLIC
        omega_profiles
        omega_runtime
        omega_simulation
        omega_gameplay
        omega_multiplayer_net
)
target_compile_features(omega_app_core PUBLIC cxx_std_23)
if(MSVC)
    target_compile_options(omega_app_core PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_app_core PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
        -Wno-missing-field-initializers
    )
endif()

add_executable(omega_tool
    native/apps/omega_tool/asset_commands.cpp
    native/apps/omega_tool/asset_recon_commands.cpp
    native/apps/omega_tool/compat_diff_commands.cpp
    native/apps/omega_tool/front_end_screen_survey_commands.cpp
    native/apps/omega_tool/front_end_screen_survey_report.cpp
    native/apps/omega_tool/frontend_envelope_commands.cpp
    native/apps/omega_tool/level_texture_commands.cpp
    native/apps/omega_tool/main.cpp
    native/apps/omega_tool/pop_post_terrain_commands.cpp
    native/apps/omega_tool/pop_commands.cpp
)
target_link_libraries(omega_tool PRIVATE
    omega_core
    omega_ps2_compat
    omega_retail_formats
    omega_content
    omega_runtime
    Threads::Threads
)

if(MSVC)
    target_compile_options(omega_tool PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
else()
    target_compile_options(omega_tool PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
endif()

add_executable(omega_assetc
    native/apps/omega_assetc/assetc_commands.cpp
    native/apps/omega_assetc/main.cpp
)
target_link_libraries(omega_assetc PRIVATE
    omega_content
    omega_core
)
target_compile_features(omega_assetc PRIVATE cxx_std_23)
if(MSVC)
    target_compile_options(omega_assetc PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
else()
    target_compile_options(omega_assetc PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
endif()

add_executable(omega_mp_node
    native/apps/omega_mp_node/mp_node_cli.cpp
    native/apps/omega_mp_node/main.cpp
)
target_link_libraries(omega_mp_node PRIVATE
    omega_multiplayer_net
    omega_multiplayer
)
target_compile_features(omega_mp_node PRIVATE cxx_std_23)
if(MSVC)
    target_compile_options(omega_mp_node PRIVATE
        /W4
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
    )
else()
    target_compile_options(omega_mp_node PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
    )
endif()

if(OMEGA_BUILD_RUNTIME)
    if(WIN32 AND MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        if(NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
            message(FATAL_ERROR
                "OpenOmega Windows portable packaging requires the MSVC x64 target architecture"
            )
        endif()

        set(OMEGA_WINDOWS_PORTABLE_PACKAGE_ENABLED ON)
        set(OMEGA_WINDOWS_PORTABLE_PACKAGE_ROOT
            "OpenOmega-${PROJECT_VERSION}-windows-x86_64"
        )

        # This must remain the first install rule. Unsupported configurations fail before
        # FetchContent subdirectories or project payloads can mutate the install prefix.
        install(CODE [=[
            if(NOT CMAKE_INSTALL_CONFIG_NAME STREQUAL "Release")
                message(FATAL_ERROR
                    "OpenOmega Windows portable installation requires Release configuration"
                )
            endif()
        ]=])
    endif()

    include(FetchContent)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3
        GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
        GIT_TAG 8e37db5e797b6167f3a00d697d816a684bd259c7
        GIT_SHALLOW TRUE
        GIT_PROGRESS TRUE
    )
    FetchContent_MakeAvailable(SDL3)

    add_library(omega_sdl_backend STATIC
        native/apps/openomega/sdl_audio_service.cpp
        native/apps/openomega/sdl_gpu_host.cpp
        native/apps/openomega/sdl_input_service.cpp
        native/apps/openomega/sdl_platform_service.cpp
        native/apps/openomega/startup_failure_dialog.cpp
    )
    target_include_directories(omega_sdl_backend
        PUBLIC native/apps/openomega
        # The pinned SDL source includes portable compiled forms of its permissively licensed
        # testgpu position/color shader. OpenOmega consumes those build-time headers directly so
        # the executable needs no runtime shader compiler or external shader files.
        PRIVATE "${SDL3_SOURCE_DIR}/test"
    )
    target_link_libraries(omega_sdl_backend
        PUBLIC
            SDL3::SDL3
        PRIVATE
            omega_runtime
    )
    target_compile_features(omega_sdl_backend PUBLIC cxx_std_23)
    if(MSVC)
        target_compile_options(omega_sdl_backend PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_sdl_backend PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()

    add_library(omega_native_persistence STATIC
        native/apps/openomega/native_persistence.cpp
    )
    target_include_directories(omega_native_persistence PUBLIC native/apps/openomega)
    target_link_libraries(omega_native_persistence PUBLIC omega_profiles)
    target_compile_features(omega_native_persistence PUBLIC cxx_std_23)
    if(MSVC)
        target_compile_options(omega_native_persistence PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_native_persistence PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()

    add_library(omega_app_host STATIC
        native/apps/openomega/inspection_bookmark.cpp
        native/apps/openomega/opening_movie_safety.cpp
        native/apps/openomega/opening_movie_player.cpp
        native/apps/openomega/omega_app.cpp
        native/apps/openomega/sandbox_checkpoint_codec.cpp
        native/apps/openomega/sandbox_checkpoint_scene.cpp
        native/apps/openomega/sandbox_checkpoint_store.cpp
        native/apps/openomega/screenshot_capture.cpp
    )
    target_include_directories(omega_app_host PUBLIC native/apps/openomega)
    target_link_libraries(omega_app_host
        PUBLIC
            omega_app_core
            omega_media
            omega_native_persistence
            omega_runtime
            omega_simulation
            omega_sdl_backend
            omega_frontend_presentation
    )
    target_compile_features(omega_app_host PUBLIC cxx_std_23)
    if(MSVC)
        target_compile_options(omega_app_host PRIVATE
            /W4
            /WX
            /bigobj
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_app_host PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()

    add_executable(openomega
        native/apps/openomega/main.cpp
    )
    target_link_libraries(openomega PRIVATE omega_app_host)
    target_compile_definitions(openomega PRIVATE
        $<$<CONFIG:Debug>:OMEGA_GPU_DEBUG=1>
    )
    if(MSVC)
        target_compile_options(openomega PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(openomega PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()

    if(WIN32 AND MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        add_library(omega_launcher_core STATIC
            native/apps/openomega_launcher/launcher_config.cpp
        )
        target_include_directories(omega_launcher_core
            PUBLIC native/apps/openomega_launcher
        )
        target_link_libraries(omega_launcher_core PUBLIC omega_runtime)
        target_compile_features(omega_launcher_core PUBLIC cxx_std_23)
        target_compile_options(omega_launcher_core PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
        target_compile_definitions(omega_launcher_core PRIVATE
            NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)

        add_library(omega_launcher_host STATIC
            native/apps/openomega_launcher/launcher_window.cpp
        )
        target_include_directories(omega_launcher_host
            PUBLIC native/apps/openomega_launcher
        )
        target_link_libraries(omega_launcher_host
            PUBLIC omega_launcher_core
            PRIVATE
                omega_content
                d2d1
                dwrite
                ole32
                shell32
                uuid
        )
        target_compile_features(omega_launcher_host PUBLIC cxx_std_23)
        target_compile_options(omega_launcher_host PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
        target_compile_definitions(omega_launcher_host PRIVATE
            NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)

        add_executable(openomega_launcher WIN32
            native/apps/openomega_launcher/main.cpp
        )
        target_link_libraries(openomega_launcher PRIVATE omega_launcher_host)
        target_compile_features(openomega_launcher PRIVATE cxx_std_23)
        target_compile_options(openomega_launcher PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
        target_compile_definitions(openomega_launcher PRIVATE
            NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
        add_dependencies(openomega_launcher openomega)
    endif()

    if(OMEGA_WINDOWS_PORTABLE_PACKAGE_ENABLED)
        install(TARGETS openomega openomega_launcher
            RUNTIME DESTINATION "${OMEGA_WINDOWS_PORTABLE_PACKAGE_ROOT}"
        )
        install(FILES
            "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/launch-openomega.cmd"
            "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/README-WINDOWS.md"
            "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
            "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE"
            "${CMAKE_CURRENT_SOURCE_DIR}/TRADEMARKS.md"
            "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
            DESTINATION "${OMEGA_WINDOWS_PORTABLE_PACKAGE_ROOT}"
        )
        install(FILES
            "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES/SDL3.txt"
            DESTINATION "${OMEGA_WINDOWS_PORTABLE_PACKAGE_ROOT}/LICENSES"
        )
    endif()
endif()

# M10 External-Consumer SDK CMake Package & Install Contract (SDK-8).
# Every SDK install rule carries COMPONENT OpenOmegaSDK EXCLUDE_FROM_ALL so
# default `cmake --install` and CPack Windows portable packaging never include
# SDK libraries, headers, or CMake config files and keep the Release-only guard.
include(CMakePackageConfigHelpers)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/OpenOmegaSDKConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/sdk-cmake/OpenOmegaSDKConfig.cmake"
    INSTALL_DESTINATION lib/cmake/OpenOmegaSDK
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/sdk-cmake/OpenOmegaSDKConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion
)

install(
    TARGETS
        omega_assets
        omega_simulation
        omega_gameplay
        omega_persistence
        omega_profiles
    EXPORT OpenOmegaSDKTargets
    ARCHIVE
        DESTINATION lib
        COMPONENT OpenOmegaSDK
        EXCLUDE_FROM_ALL
    LIBRARY
        DESTINATION lib
        COMPONENT OpenOmegaSDK
        EXCLUDE_FROM_ALL
    RUNTIME
        DESTINATION bin
        COMPONENT OpenOmegaSDK
        EXCLUDE_FROM_ALL
)
install(
    EXPORT OpenOmegaSDKTargets
    FILE OpenOmegaSDKTargets.cmake
    NAMESPACE OpenOmega::
    DESTINATION lib/cmake/OpenOmegaSDK
    COMPONENT OpenOmegaSDK
    EXCLUDE_FROM_ALL
)
install(
    FILES
        "${CMAKE_CURRENT_BINARY_DIR}/sdk-cmake/OpenOmegaSDKConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/sdk-cmake/OpenOmegaSDKConfigVersion.cmake"
    DESTINATION lib/cmake/OpenOmegaSDK
    COMPONENT OpenOmegaSDK
    EXCLUDE_FROM_ALL
)
# Install only the five promoted header subtrees. For omega/asset, install an
# explicit allowlist of pure header-only promoted semantic IR headers so neither
# omega_core-backed declarations (cooked_asset_container.h, interchange_exporters.h,
# model_ir_validate.h, pop_terrain_index.h, project_scene_source.h) nor
# retail-envelope/source-locator headers leak into the standalone SDK prefix.
install(
    FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/audio_ir.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/decode.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/geometry_ir.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/indexed_image_ir.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/level_content_ir.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/level_material_catalogs_ir.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/level_spatial_ir.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/material_catalog_ir.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/model_ir.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/model_ir_result.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/render_mesh_ir.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/scene_ir.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/spatial_mesh_ir.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/asset/texture_storage_ir.h"
    DESTINATION include/omega/asset
    COMPONENT OpenOmegaSDK
    EXCLUDE_FROM_ALL
)
foreach(_omega_sdk_header_subdir IN ITEMS simulation gameplay persistence profiles)
    install(
        DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/native/include/omega/${_omega_sdk_header_subdir}/"
        DESTINATION "include/omega/${_omega_sdk_header_subdir}"
        COMPONENT OpenOmegaSDK
        EXCLUDE_FROM_ALL
        FILES_MATCHING
        PATTERN "*.h"
    )
endforeach()

# Keep the hook opt-in at the target and configuration boundary.  The header
# repeats these guards defensively, so Release, clang-cl, and non-Windows builds
# all preprocess every call site to a literal no-op.
set(OMEGA_SUBSYSTEM_ENTRY_BREAK_TARGETS
    omega_core
    omega_persistence
    omega_profiles
    omega_ps2_compat
    omega_frontend
    omega_media
    omega_simulation
    omega_gameplay
    omega_retail_formats
    omega_content
    omega_runtime
    omega_launcher_core
    omega_launcher_host
    omega_app_core
    omega_native_persistence
    omega_app_host
    omega_sdl_backend
)
if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    foreach(target_name IN LISTS OMEGA_SUBSYSTEM_ENTRY_BREAK_TARGETS)
        if(TARGET "${target_name}")
            target_compile_definitions("${target_name}" PRIVATE
                $<$<CONFIG:Debug>:OPENOMEGA_ENABLE_SUBSYSTEM_ENTRY_BREAK=1>
            )
        endif()
    endforeach()
endif()

include(CTest)
if(OMEGA_RUN_GPU_SMOKE_TEST AND NOT BUILD_TESTING)
    message(FATAL_ERROR "OMEGA_RUN_GPU_SMOKE_TEST requires BUILD_TESTING=ON")
endif()
if(OMEGA_RUN_GPU_SMOKE_TEST AND NOT TARGET omega_sdl_backend)
    message(FATAL_ERROR "OMEGA_RUN_GPU_SMOKE_TEST requires OMEGA_BUILD_RUNTIME=ON and SDL GPU support")
endif()

if(BUILD_TESTING)
    add_test(NAME omega_sccache_worktree_partition_contract
        COMMAND "${CMAKE_COMMAND}"
            "-DOMEGA_SCCACHE_CONTRACT_GENERATOR=${CMAKE_GENERATOR}"
            "-DOMEGA_SCCACHE_CONTRACT_BUILD_DIRECTORY=${CMAKE_BINARY_DIR}"
            "-DOMEGA_SCCACHE_CONTRACT_EXPECTED_COMPILE_DEFINITION=${OMEGA_SCCACHE_PARTITION_COMPILE_DEFINITION}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/omega_sccache_worktree_partition_contract.cmake"
    )
    set_tests_properties(omega_sccache_worktree_partition_contract PROPERTIES
        TIMEOUT 10
    )

    function(set_openomega_synthetic_profile_environment test_name)
        set(profile_root
            "${CMAKE_CURRENT_BINARY_DIR}/synthetic-runtime-profiles/${test_name}")
        file(REMOVE_RECURSE "${profile_root}")
        file(MAKE_DIRECTORY
            "${profile_root}/local-app-data"
            "${profile_root}/xdg-config-home"
            "${profile_root}/xdg-data-home"
            "${profile_root}/home"
        )
        set_property(TEST "${test_name}" APPEND PROPERTY ENVIRONMENT
            "OPENOMEGA_TEST_PROFILE_ROOT=${profile_root}"
            "LOCALAPPDATA=${profile_root}/local-app-data"
            "XDG_CONFIG_HOME=${profile_root}/xdg-config-home"
            "XDG_DATA_HOME=${profile_root}/xdg-data-home"
            "HOME=${profile_root}/home"
            "OPENOMEGA_DISABLE_STARTUP_DIALOG=1"
            "OPENOMEGA_HEADLESS=1"
        )
    endfunction()

    add_executable(omega_tactical_menu_image_tests
        native/tests/tactical_menu_image_tests.cpp
    )
    target_include_directories(omega_tactical_menu_image_tests PRIVATE
        native/apps/openomega
    )
    target_link_libraries(omega_tactical_menu_image_tests PRIVATE omega_app_core)
    if(MSVC)
        target_compile_options(omega_tactical_menu_image_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_tactical_menu_image_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_tactical_menu_image_tests
        COMMAND omega_tactical_menu_image_tests)
    set_tests_properties(omega_tactical_menu_image_tests PROPERTIES TIMEOUT 120)

    add_executable(omega_simulation_entry_break_host
        native/tests/debug_subsystem_entry_break_simulation_host.cpp
    )
    target_link_libraries(omega_simulation_entry_break_host PRIVATE
        omega_simulation
    )
    if(MSVC)
        target_compile_options(omega_simulation_entry_break_host PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_simulation_entry_break_host PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_simulation_entry_break_host
        COMMAND omega_simulation_entry_break_host
    )
    set_tests_properties(omega_simulation_entry_break_host PROPERTIES
        TIMEOUT 5
    )

    if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        add_executable(omega_subsystem_entry_break_contract_tests
            native/tests/subsystem_entry_break_contract_tests.cpp
        )
        target_include_directories(omega_subsystem_entry_break_contract_tests PRIVATE
            native/include
        )
        target_compile_definitions(omega_subsystem_entry_break_contract_tests PRIVATE
            $<$<CONFIG:Debug>:OPENOMEGA_ENABLE_SUBSYSTEM_ENTRY_BREAK=1>
        )
        target_compile_options(omega_subsystem_entry_break_contract_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )

        set(OMEGA_SUBSYSTEM_ENTRY_BREAK_CONTRACT_SCENARIOS
            exact
            case
            suffix
            whitespace
            non_ascii
            maximum
            too_long
            empty
            absent
        )
        foreach(scenario IN LISTS OMEGA_SUBSYSTEM_ENTRY_BREAK_CONTRACT_SCENARIOS)
            set(test_name "omega_subsystem_entry_break_contract_${scenario}")
            add_test(NAME "${test_name}"
                COMMAND omega_subsystem_entry_break_contract_tests "${scenario}"
            )
            set_tests_properties("${test_name}" PROPERTIES
                CONFIGURATIONS Debug
                TIMEOUT 5
            )
        endforeach()
    endif()

    # Independent C++ construction of the public producer wire vector. The Python
    # parser consumes the same checked-in ASCII-hex fixture, preventing its test
    # builder and the fixed-width producer contract from drifting together.
    add_executable(omega_scene_fragment_wire_contract_tests
        native/tests/scene_fragment_wire_contract_tests.cpp
    )
    if(MSVC)
        target_compile_options(omega_scene_fragment_wire_contract_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_scene_fragment_wire_contract_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
        )
    endif()
    add_test(NAME omega_scene_fragment_wire_contract_tests
        COMMAND omega_scene_fragment_wire_contract_tests
            "${CMAKE_CURRENT_SOURCE_DIR}/analysis/fixtures/scene_fragment_v1/synthetic-producer.hex"
    )
    set_tests_properties(omega_scene_fragment_wire_contract_tests PROPERTIES TIMEOUT 10)

    # Header-only project multiplayer menu state and reducer. The test links no
    # shipping target and uses only synthetic inputs.
    add_executable(omega_mp_menu_tests
        native/tests/mp_menu_tests.cpp
    )
    target_include_directories(omega_mp_menu_tests PRIVATE
        native/include
    )
    if(MSVC)
        target_compile_options(omega_mp_menu_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_mp_menu_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
        )
    endif()
    add_test(NAME omega_mp_menu_tests COMMAND omega_mp_menu_tests)
    set_tests_properties(omega_mp_menu_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_pc_mp_lobby_view_tests
        native/tests/pc_mp_lobby_view_tests.cpp
    )
    target_include_directories(omega_pc_mp_lobby_view_tests PRIVATE
        native/apps/openomega
    )
    target_link_libraries(omega_pc_mp_lobby_view_tests PRIVATE
        omega_multiplayer
    )
    target_compile_features(omega_pc_mp_lobby_view_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_pc_mp_lobby_view_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_pc_mp_lobby_view_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_pc_mp_lobby_view_tests COMMAND omega_pc_mp_lobby_view_tests)
    set_tests_properties(omega_pc_mp_lobby_view_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_mp_protocol_session_tests
        native/tests/mp_protocol_session_tests.cpp
    )
    target_link_libraries(omega_mp_protocol_session_tests PRIVATE omega_multiplayer)
    if(MSVC)
        target_compile_options(omega_mp_protocol_session_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_mp_protocol_session_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
        )
    endif()
    add_test(NAME omega_mp_protocol_session_tests COMMAND omega_mp_protocol_session_tests)
    set_tests_properties(omega_mp_protocol_session_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_mp_lobby_controller_tests
        native/tests/mp_lobby_controller_tests.cpp
    )
    target_link_libraries(omega_mp_lobby_controller_tests PRIVATE omega_multiplayer)
    if(MSVC)
        target_compile_options(omega_mp_lobby_controller_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_mp_lobby_controller_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
        )
    endif()
    add_test(NAME omega_mp_lobby_controller_tests COMMAND omega_mp_lobby_controller_tests)
    set_tests_properties(omega_mp_lobby_controller_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_mp_udp_transport_tests
        native/tests/mp_udp_transport_tests.cpp
    )
    target_link_libraries(omega_mp_udp_transport_tests PRIVATE omega_multiplayer_net)
    if(WIN32)
        target_link_libraries(omega_mp_udp_transport_tests PRIVATE ws2_32)
    endif()
    if(MSVC)
        target_compile_options(omega_mp_udp_transport_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_mp_udp_transport_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
        )
    endif()
    add_test(NAME omega_mp_udp_transport_tests COMMAND omega_mp_udp_transport_tests)
    set_tests_properties(omega_mp_udp_transport_tests PROPERTIES TIMEOUT 15)

    add_executable(omega_mp_sandbox_sync_tests
        native/tests/mp_sandbox_sync_tests.cpp
    )
    target_link_libraries(omega_mp_sandbox_sync_tests PRIVATE omega_multiplayer)
    if(MSVC)
        target_compile_options(omega_mp_sandbox_sync_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_mp_sandbox_sync_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
        )
    endif()
    add_test(NAME omega_mp_sandbox_sync_tests COMMAND omega_mp_sandbox_sync_tests)
    set_tests_properties(omega_mp_sandbox_sync_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_mp_coop_events_tests
        native/tests/mp_coop_events_tests.cpp
    )
    target_link_libraries(omega_mp_coop_events_tests PRIVATE omega_multiplayer)
    if(MSVC)
        target_compile_options(omega_mp_coop_events_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_mp_coop_events_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
        )
    endif()
    add_test(NAME omega_mp_coop_events_tests COMMAND omega_mp_coop_events_tests)
    set_tests_properties(omega_mp_coop_events_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_mp_discovery_tests
        native/tests/mp_discovery_tests.cpp
    )
    target_link_libraries(omega_mp_discovery_tests PRIVATE omega_multiplayer)
    if(MSVC)
        target_compile_options(omega_mp_discovery_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_mp_discovery_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
        )
    endif()
    add_test(NAME omega_mp_discovery_tests COMMAND omega_mp_discovery_tests)
    set_tests_properties(omega_mp_discovery_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_mp_session_runner_tests
        native/tests/mp_session_runner_tests.cpp
    )
    target_link_libraries(omega_mp_session_runner_tests PRIVATE omega_multiplayer_net)
    if(WIN32)
        target_link_libraries(omega_mp_session_runner_tests PRIVATE ws2_32)
    endif()
    if(MSVC)
        target_compile_options(omega_mp_session_runner_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_mp_session_runner_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
        )
    endif()
    add_test(NAME omega_mp_session_runner_tests COMMAND omega_mp_session_runner_tests)
    set_tests_properties(omega_mp_session_runner_tests PROPERTIES TIMEOUT 15)

    # Independent, test-only C++ construction of the generated front-end phase
    # wire vector. It deliberately links no shipping OpenOmega target.
    add_executable(omega_frontend_phase_wire_contract_tests
        native/tests/frontend_phase_wire_contract_tests.cpp
    )
    if(MSVC)
        target_compile_options(omega_frontend_phase_wire_contract_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_frontend_phase_wire_contract_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
        )
    endif()
    add_test(NAME omega_frontend_phase_wire_contract_tests
        COMMAND omega_frontend_phase_wire_contract_tests
            "${CMAKE_CURRENT_SOURCE_DIR}/analysis/fixtures/frontend_phase_v2/synthetic-producer.hex"
            "${CMAKE_CURRENT_SOURCE_DIR}/analysis/fixtures/frontend_phase_v2/synthetic-contract.txt"
    )
    set_tests_properties(omega_frontend_phase_wire_contract_tests PROPERTIES TIMEOUT 10)

    if(WIN32)
        unset(OMEGA_LAUNCH_TEST_POWERSHELL CACHE)
        unset(OMEGA_LAUNCH_TEST_POWERSHELL)
        find_program(OMEGA_LAUNCH_TEST_POWERSHELL
            NAMES powershell.exe pwsh.exe
            REQUIRED
            NO_CACHE
        )
        if(NOT IS_ABSOLUTE "${OMEGA_LAUNCH_TEST_POWERSHELL}" OR
           NOT EXISTS "${OMEGA_LAUNCH_TEST_POWERSHELL}")
            message(FATAL_ERROR
                "OpenOmega launcher tests require an absolute existing PowerShell host"
            )
        endif()

        add_executable(omega_windows_argv_capture
            native/tests/windows_argv_capture.cpp
        )
        target_compile_features(omega_windows_argv_capture PRIVATE cxx_std_23)
        if(MSVC)
            target_compile_options(omega_windows_argv_capture PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_windows_argv_capture PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
            )
            if(MINGW)
                target_link_options(omega_windows_argv_capture PRIVATE -municode)
            endif()
        endif()

        add_test(NAME omega_launch_quoting_tests
            COMMAND "${OMEGA_LAUNCH_TEST_POWERSHELL}"
                -NoProfile
                -NonInteractive
                -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/tests/test-launch-omega-quoting.ps1"
                -ArgvCaptureExecutable "$<TARGET_FILE:omega_windows_argv_capture>"
        )
        set_tests_properties(omega_launch_quoting_tests PROPERTIES
            LABELS "integration;windows"
            RUN_SERIAL TRUE
            TIMEOUT 60
        )
    endif()

    add_executable(omega_boot_sequence_tests
        native/tests/boot_sequence_tests.cpp
    )
    target_include_directories(omega_boot_sequence_tests PRIVATE native/apps/openomega)
    if(MSVC)
        target_compile_options(omega_boot_sequence_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_boot_sequence_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_boot_sequence_tests COMMAND omega_boot_sequence_tests)
    set_tests_properties(omega_boot_sequence_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_opening_movie_audio_clock_tests
        native/tests/opening_movie_audio_clock_tests.cpp
    )
    target_include_directories(omega_opening_movie_audio_clock_tests PRIVATE
        native/apps/openomega
    )
    if(MSVC)
        target_compile_options(omega_opening_movie_audio_clock_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_opening_movie_audio_clock_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_opening_movie_audio_clock_tests
        COMMAND omega_opening_movie_audio_clock_tests)
    set_tests_properties(omega_opening_movie_audio_clock_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_opening_movie_audio_fault_tests
        native/tests/opening_movie_audio_fault_tests.cpp
    )
    target_include_directories(omega_opening_movie_audio_fault_tests PRIVATE
        native/apps/openomega
    )
    if(MSVC)
        target_compile_options(omega_opening_movie_audio_fault_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_opening_movie_audio_fault_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_opening_movie_audio_fault_tests
        COMMAND omega_opening_movie_audio_fault_tests)
    set_tests_properties(omega_opening_movie_audio_fault_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_sdl_gpu_exception_boundary_tests
        native/tests/sdl_gpu_exception_boundary_tests.cpp
    )
    target_include_directories(omega_sdl_gpu_exception_boundary_tests PRIVATE
        native/apps/openomega
    )
    if(MSVC)
        target_compile_options(omega_sdl_gpu_exception_boundary_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_sdl_gpu_exception_boundary_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_sdl_gpu_exception_boundary_tests
        COMMAND omega_sdl_gpu_exception_boundary_tests)
    set_tests_properties(omega_sdl_gpu_exception_boundary_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_opening_movie_player_error_mapping_tests
        native/tests/opening_movie_player_error_mapping_tests.cpp
    )
    target_include_directories(omega_opening_movie_player_error_mapping_tests PRIVATE
        native/apps/openomega
        native/include
    )
    if(MSVC)
        target_compile_options(omega_opening_movie_player_error_mapping_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_opening_movie_player_error_mapping_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_opening_movie_player_error_mapping_tests
        COMMAND omega_opening_movie_player_error_mapping_tests)
    set_tests_properties(omega_opening_movie_player_error_mapping_tests PROPERTIES
        TIMEOUT 5)

    if(TARGET omega_app_host)
        add_executable(omega_opening_movie_player_boundary_tests
            native/tests/opening_movie_player_boundary_tests.cpp
        )
        target_link_libraries(omega_opening_movie_player_boundary_tests PRIVATE omega_app_host)
        if(MSVC)
            target_compile_options(omega_opening_movie_player_boundary_tests PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_opening_movie_player_boundary_tests PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()
        add_test(NAME omega_opening_movie_player_boundary_tests
            COMMAND omega_opening_movie_player_boundary_tests)
        set_tests_properties(omega_opening_movie_player_boundary_tests PROPERTIES TIMEOUT 10)
    endif()

    add_executable(omega_save_database_tests
        native/tests/save_database_tests.cpp
    )
    target_link_libraries(omega_save_database_tests PRIVATE omega_persistence)
    if(MSVC)
        target_compile_options(omega_save_database_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_save_database_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_save_database_tests COMMAND omega_save_database_tests)
    set_tests_properties(omega_save_database_tests PROPERTIES
        TIMEOUT 10
        RESOURCE_LOCK fs_persistence
    )

    add_executable(omega_native_save_path_tests
        native/tests/native_save_path_tests.cpp
    )
    target_link_libraries(omega_native_save_path_tests PRIVATE omega_persistence)
    if(MSVC)
        target_compile_options(omega_native_save_path_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_native_save_path_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_native_save_path_tests COMMAND omega_native_save_path_tests)
    set_tests_properties(omega_native_save_path_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_vag_adpcm_decoder_tests
        native/tests/vag_adpcm_decoder_tests.cpp
    )
    target_link_libraries(omega_vag_adpcm_decoder_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_vag_adpcm_decoder_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_vag_adpcm_decoder_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_vag_adpcm_decoder_tests COMMAND omega_vag_adpcm_decoder_tests)
    set_tests_properties(omega_vag_adpcm_decoder_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_skas_text_envelope_decoder_tests
        native/tests/skas_text_envelope_decoder_tests.cpp
    )
    target_link_libraries(omega_skas_text_envelope_decoder_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_skas_text_envelope_decoder_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_skas_text_envelope_decoder_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_skas_text_envelope_decoder_tests
        COMMAND omega_skas_text_envelope_decoder_tests)
    set_tests_properties(omega_skas_text_envelope_decoder_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_vpk_wrapper_envelope_decoder_tests
        native/tests/vpk_wrapper_envelope_decoder_tests.cpp
    )
    target_link_libraries(omega_vpk_wrapper_envelope_decoder_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_vpk_wrapper_envelope_decoder_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_vpk_wrapper_envelope_decoder_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_vpk_wrapper_envelope_decoder_tests
        COMMAND omega_vpk_wrapper_envelope_decoder_tests)
    set_tests_properties(omega_vpk_wrapper_envelope_decoder_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_fnt_envelope_descriptor_tests
        native/tests/fnt_envelope_descriptor_tests.cpp
    )
    target_link_libraries(omega_fnt_envelope_descriptor_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_fnt_envelope_descriptor_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_fnt_envelope_descriptor_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_fnt_envelope_descriptor_tests
        COMMAND omega_fnt_envelope_descriptor_tests)
    set_tests_properties(omega_fnt_envelope_descriptor_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_fnt_v3_decoder_tests
        native/tests/fnt_v3_decoder_tests.cpp
    )
    target_link_libraries(omega_fnt_v3_decoder_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_fnt_v3_decoder_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_fnt_v3_decoder_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_fnt_v3_decoder_tests COMMAND omega_fnt_v3_decoder_tests)
    set_tests_properties(omega_fnt_v3_decoder_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_frontend_text_layout_tests
        native/tests/frontend_text_layout_tests.cpp
    )
    target_link_libraries(omega_frontend_text_layout_tests PRIVATE omega_frontend_text)
    if(MSVC)
        target_compile_options(omega_frontend_text_layout_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_frontend_text_layout_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_frontend_text_layout_tests
        COMMAND omega_frontend_text_layout_tests)
    set_tests_properties(omega_frontend_text_layout_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_retail_string_table_decoder_tests
        native/tests/retail_string_table_decoder_tests.cpp
    )
    target_link_libraries(omega_retail_string_table_decoder_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_retail_string_table_decoder_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_retail_string_table_decoder_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_retail_string_table_decoder_tests
        COMMAND omega_retail_string_table_decoder_tests)
    set_tests_properties(omega_retail_string_table_decoder_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_gui_envelope_descriptor_tests
        native/tests/gui_envelope_descriptor_tests.cpp
    )
    target_link_libraries(omega_gui_envelope_descriptor_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_gui_envelope_descriptor_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_gui_envelope_descriptor_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_gui_envelope_descriptor_tests
        COMMAND omega_gui_envelope_descriptor_tests)
    set_tests_properties(omega_gui_envelope_descriptor_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_ie_envelope_descriptor_tests
        native/tests/ie_envelope_descriptor_tests.cpp
    )
    target_link_libraries(omega_ie_envelope_descriptor_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_ie_envelope_descriptor_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_ie_envelope_descriptor_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_ie_envelope_descriptor_tests
        COMMAND omega_ie_envelope_descriptor_tests)
    set_tests_properties(omega_ie_envelope_descriptor_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_frontend_document_decoder_tests
        native/tests/frontend_document_decoder_tests.cpp
    )
    target_link_libraries(omega_frontend_document_decoder_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_frontend_document_decoder_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_frontend_document_decoder_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_frontend_document_decoder_tests
        COMMAND omega_frontend_document_decoder_tests)
    set_tests_properties(omega_frontend_document_decoder_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_frontend_compositor_math_tests
        native/tests/frontend_compositor_math_tests.cpp
    )
    target_link_libraries(omega_frontend_compositor_math_tests PRIVATE omega_frontend)
    if(MSVC)
        target_compile_options(omega_frontend_compositor_math_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_frontend_compositor_math_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_frontend_compositor_math_tests
        COMMAND omega_frontend_compositor_math_tests)
    set_tests_properties(omega_frontend_compositor_math_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_tbl_envelope_descriptor_tests
        native/tests/tbl_envelope_descriptor_tests.cpp
    )
    target_link_libraries(omega_tbl_envelope_descriptor_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_tbl_envelope_descriptor_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_tbl_envelope_descriptor_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_tbl_envelope_descriptor_tests
        COMMAND omega_tbl_envelope_descriptor_tests)
    set_tests_properties(omega_tbl_envelope_descriptor_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_animated_actor_mesh_tests
        native/tests/animated_actor_mesh_tests.cpp
    )
    target_link_libraries(omega_animated_actor_mesh_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_animated_actor_mesh_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_animated_actor_mesh_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_animated_actor_mesh_tests
        COMMAND omega_animated_actor_mesh_tests)
    set_tests_properties(omega_animated_actor_mesh_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_animation_clip_tests
        native/tests/animation_clip_tests.cpp
    )
    target_link_libraries(omega_animation_clip_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_animation_clip_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_animation_clip_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_animation_clip_tests
        COMMAND omega_animation_clip_tests)
    set_tests_properties(omega_animation_clip_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_spatial_bvh_tests
        native/tests/spatial_bvh_tests.cpp
    )
    target_link_libraries(omega_spatial_bvh_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_spatial_bvh_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_spatial_bvh_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_spatial_bvh_tests
        COMMAND omega_spatial_bvh_tests)
    set_tests_properties(omega_spatial_bvh_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_mounted_start_tests native/tests/mounted_start_tests.cpp)
    target_include_directories(omega_mounted_start_tests PRIVATE native/apps/openomega)
    target_link_libraries(omega_mounted_start_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_mounted_start_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_mounted_start_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_mounted_start_tests COMMAND omega_mounted_start_tests)
    set_tests_properties(omega_mounted_start_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_mounted_camera_tests native/tests/mounted_camera_tests.cpp)
    target_include_directories(omega_mounted_camera_tests PRIVATE native/apps/openomega)
    target_link_libraries(omega_mounted_camera_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_mounted_camera_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_mounted_camera_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_mounted_camera_tests COMMAND omega_mounted_camera_tests)
    set_tests_properties(omega_mounted_camera_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_stealth_cover_tests
        native/tests/stealth_cover_tests.cpp
    )
    target_link_libraries(omega_stealth_cover_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_stealth_cover_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_stealth_cover_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_stealth_cover_tests
        COMMAND omega_stealth_cover_tests)
    set_tests_properties(omega_stealth_cover_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_mission_graph_tests
        native/tests/mission_graph_tests.cpp
    )
    target_link_libraries(omega_mission_graph_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_mission_graph_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_mission_graph_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_mission_graph_tests
        COMMAND omega_mission_graph_tests)
    set_tests_properties(omega_mission_graph_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_interchange_exporters_tests
        native/tests/interchange_exporters_tests.cpp
    )
    target_link_libraries(omega_interchange_exporters_tests PRIVATE omega_core)
    if(MSVC)
        target_compile_options(omega_interchange_exporters_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_interchange_exporters_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_interchange_exporters_tests
        COMMAND omega_interchange_exporters_tests)
    set_tests_properties(omega_interchange_exporters_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_input_bindings_tests
        native/tests/input_bindings_tests.cpp
    )
    target_link_libraries(omega_input_bindings_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_input_bindings_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_input_bindings_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_input_bindings_tests
        COMMAND omega_input_bindings_tests)
    set_tests_properties(omega_input_bindings_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_frame_time_tracker_tests
        native/tests/frame_time_tracker_tests.cpp
    )
    target_link_libraries(omega_frame_time_tracker_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_frame_time_tracker_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_frame_time_tracker_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_frame_time_tracker_tests
        COMMAND omega_frame_time_tracker_tests)
    set_tests_properties(omega_frame_time_tracker_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_crash_recovery_sentinel_tests
        native/tests/crash_recovery_sentinel_tests.cpp
    )
    target_link_libraries(omega_crash_recovery_sentinel_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_crash_recovery_sentinel_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_crash_recovery_sentinel_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_crash_recovery_sentinel_tests
        COMMAND omega_crash_recovery_sentinel_tests)
    set_tests_properties(omega_crash_recovery_sentinel_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_asset_importer_tests
        native/tests/asset_importer_tests.cpp
    )
    target_link_libraries(omega_asset_importer_tests PRIVATE omega_content)
    if(MSVC)
        target_compile_options(omega_asset_importer_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_asset_importer_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_asset_importer_tests
        COMMAND omega_asset_importer_tests)
    set_tests_properties(omega_asset_importer_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_asset_recon_tests
        native/tests/asset_recon_tests.cpp
    )
    target_link_libraries(omega_asset_recon_tests PRIVATE omega_content)
    if(MSVC)
        target_compile_options(omega_asset_recon_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_asset_recon_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_asset_recon_tests
        COMMAND omega_asset_recon_tests)
    set_tests_properties(omega_asset_recon_tests PROPERTIES TIMEOUT 15)

    add_executable(omega_audio_mixer_tests
        native/tests/audio_mixer_tests.cpp
    )
    target_link_libraries(omega_audio_mixer_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_audio_mixer_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_audio_mixer_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_audio_mixer_tests
        COMMAND omega_audio_mixer_tests)
    set_tests_properties(omega_audio_mixer_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_audio_mix_stream_tests
        native/tests/audio_mix_stream_tests.cpp
    )
    target_link_libraries(omega_audio_mix_stream_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_audio_mix_stream_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_audio_mix_stream_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_audio_mix_stream_tests
        COMMAND omega_audio_mix_stream_tests)
    set_tests_properties(omega_audio_mix_stream_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_cooked_asset_cache_tests
        native/tests/cooked_asset_cache_tests.cpp
    )
    target_link_libraries(omega_cooked_asset_cache_tests PRIVATE omega_runtime omega_core)
    if(MSVC)
        target_compile_options(omega_cooked_asset_cache_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_cooked_asset_cache_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_cooked_asset_cache_tests
        COMMAND omega_cooked_asset_cache_tests)
    set_tests_properties(omega_cooked_asset_cache_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_level_render_bridge_tests
        native/tests/level_render_bridge_tests.cpp
    )
    target_link_libraries(omega_level_render_bridge_tests PRIVATE omega_content)
    if(MSVC)
        target_compile_options(omega_level_render_bridge_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_level_render_bridge_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_level_render_bridge_tests
        COMMAND omega_level_render_bridge_tests)
    set_tests_properties(omega_level_render_bridge_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_mpeg_program_stream_descriptor_tests
        native/tests/mpeg_program_stream_descriptor_tests.cpp
    )
    target_link_libraries(omega_mpeg_program_stream_descriptor_tests PRIVATE omega_media)
    if(MSVC)
        target_compile_options(omega_mpeg_program_stream_descriptor_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_mpeg_program_stream_descriptor_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_mpeg_program_stream_descriptor_tests
        COMMAND omega_mpeg_program_stream_descriptor_tests)
    set_tests_properties(omega_mpeg_program_stream_descriptor_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_mpeg_video_elementary_stream_tests
        native/tests/mpeg_video_elementary_stream_tests.cpp
    )
    target_link_libraries(omega_mpeg_video_elementary_stream_tests PRIVATE omega_media)
    if(MSVC)
        target_compile_options(omega_mpeg_video_elementary_stream_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_mpeg_video_elementary_stream_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_mpeg_video_elementary_stream_tests
        COMMAND omega_mpeg_video_elementary_stream_tests)
    set_tests_properties(omega_mpeg_video_elementary_stream_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_nv12_to_rgba8_tests
        native/tests/nv12_to_rgba8_tests.cpp
    )
    target_link_libraries(omega_nv12_to_rgba8_tests PRIVATE omega_media)
    if(MSVC)
        target_compile_options(omega_nv12_to_rgba8_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_nv12_to_rgba8_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_nv12_to_rgba8_tests
        COMMAND omega_nv12_to_rgba8_tests)
    set_tests_properties(omega_nv12_to_rgba8_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_media_foundation_h262_decoder_tests
        native/tests/media_foundation_h262_decoder_tests.cpp
    )
    target_link_libraries(omega_media_foundation_h262_decoder_tests PRIVATE omega_media)
    if(MSVC)
        target_compile_options(omega_media_foundation_h262_decoder_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_media_foundation_h262_decoder_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_media_foundation_h262_decoder_tests
        COMMAND omega_media_foundation_h262_decoder_tests)
    set_tests_properties(omega_media_foundation_h262_decoder_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_pss_pcm_audio_stream_tests
        native/tests/pss_pcm_audio_stream_tests.cpp
    )
    target_link_libraries(omega_pss_pcm_audio_stream_tests PRIVATE omega_media)
    if(MSVC)
        target_compile_options(omega_pss_pcm_audio_stream_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_pss_pcm_audio_stream_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_pss_pcm_audio_stream_tests
        COMMAND omega_pss_pcm_audio_stream_tests)
    set_tests_properties(omega_pss_pcm_audio_stream_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_ps2_memory_card_image_tests
        native/tests/ps2_memory_card_image_tests.cpp
    )
    target_link_libraries(omega_ps2_memory_card_image_tests PRIVATE omega_ps2_compat)
    if(MSVC)
        target_compile_options(omega_ps2_memory_card_image_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_ps2_memory_card_image_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_ps2_memory_card_image_tests
        COMMAND omega_ps2_memory_card_image_tests)
    set_tests_properties(omega_ps2_memory_card_image_tests PROPERTIES TIMEOUT 15)

    add_executable(omega_ps2_memory_card_filesystem_tests
        native/tests/ps2_memory_card_filesystem_tests.cpp
    )
    target_link_libraries(omega_ps2_memory_card_filesystem_tests PRIVATE omega_ps2_compat)
    if(MSVC)
        target_compile_options(omega_ps2_memory_card_filesystem_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_ps2_memory_card_filesystem_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_ps2_memory_card_filesystem_tests
        COMMAND omega_ps2_memory_card_filesystem_tests)
    set_tests_properties(omega_ps2_memory_card_filesystem_tests PROPERTIES TIMEOUT 20)

    add_executable(omega_ps2_memory_card_export_tests
        native/tests/ps2_memory_card_export_tests.cpp
    )
    target_link_libraries(omega_ps2_memory_card_export_tests PRIVATE omega_ps2_compat)
    if(MSVC)
        target_compile_options(omega_ps2_memory_card_export_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_ps2_memory_card_export_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_ps2_memory_card_export_tests
        COMMAND omega_ps2_memory_card_export_tests)
    set_tests_properties(omega_ps2_memory_card_export_tests PROPERTIES TIMEOUT 30)

    add_executable(omega_profile_catalog_tests
        native/tests/profile_catalog_tests.cpp
    )
    target_link_libraries(omega_profile_catalog_tests PRIVATE omega_profiles)
    if(MSVC)
        target_compile_options(omega_profile_catalog_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_profile_catalog_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_profile_catalog_tests COMMAND omega_profile_catalog_tests)
    # The 65-profile durability fixture performs synchronous write-through and
    # directory flushes whose Windows Debug latency varies substantially on hosted runners.
    set_tests_properties(omega_profile_catalog_tests PROPERTIES
        TIMEOUT 30
        RESOURCE_LOCK fs_persistence
    )

    add_executable(omega_character_catalog_tests
        native/tests/character_catalog_tests.cpp
    )
    target_link_libraries(omega_character_catalog_tests PRIVATE omega_profiles)
    if(MSVC)
        target_compile_options(omega_character_catalog_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_character_catalog_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_character_catalog_tests
        COMMAND omega_character_catalog_tests)
    set_tests_properties(omega_character_catalog_tests PROPERTIES
        TIMEOUT 30
        RESOURCE_LOCK fs_persistence
    )

    add_executable(omega_par_text_envelope_tests
        native/tests/par_text_envelope_decoder_tests.cpp
    )
    target_link_libraries(omega_par_text_envelope_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_par_text_envelope_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_par_text_envelope_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_par_text_envelope_tests COMMAND omega_par_text_envelope_tests)
    set_tests_properties(omega_par_text_envelope_tests PROPERTIES TIMEOUT 5)

    if(TARGET omega_native_persistence)
        add_executable(omega_native_persistence_fixture_writer
            native/tests/native_persistence_fixture_writer.cpp
        )
        target_link_libraries(omega_native_persistence_fixture_writer
            PRIVATE omega_native_persistence)
        if(MSVC)
            target_compile_options(omega_native_persistence_fixture_writer PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_native_persistence_fixture_writer PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()

        add_executable(omega_native_persistence_tests
            native/tests/native_persistence_tests.cpp
        )
        target_link_libraries(omega_native_persistence_tests
            PRIVATE omega_native_persistence)
        if(MSVC)
            target_compile_options(omega_native_persistence_tests PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_native_persistence_tests PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()
        add_test(NAME omega_native_persistence_tests
            COMMAND omega_native_persistence_tests)
        # The generated rollback/reopen matrix performs many intentionally durable
        # snapshot publications; hosted Windows write-through latency can transiently
        # exceed 30 seconds.
        set_tests_properties(omega_native_persistence_tests PROPERTIES
            TIMEOUT 60
            RESOURCE_LOCK fs_persistence
        )

        add_executable(omega_inspection_bookmark_tests native/tests/inspection_bookmark_tests.cpp)
        target_link_libraries(omega_inspection_bookmark_tests PRIVATE omega_app_host)
        if(MSVC)
            target_compile_options(omega_inspection_bookmark_tests PRIVATE
                /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
        else()
            target_compile_options(omega_inspection_bookmark_tests PRIVATE
                -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
        endif()
        add_test(NAME omega_inspection_bookmark_tests COMMAND omega_inspection_bookmark_tests)
        set_tests_properties(omega_inspection_bookmark_tests PROPERTIES
            TIMEOUT 30
            RESOURCE_LOCK fs_persistence
        )

        add_executable(omega_native_character_session_tests
            native/tests/native_character_session_tests.cpp
        )
        target_link_libraries(omega_native_character_session_tests
            PRIVATE omega_native_persistence omega_profiles)
        if(MSVC)
            target_compile_options(omega_native_character_session_tests PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_native_character_session_tests PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()
        add_test(NAME omega_native_character_session_tests
            COMMAND omega_native_character_session_tests)
        set_tests_properties(omega_native_character_session_tests PROPERTIES
            TIMEOUT 30
            RESOURCE_LOCK fs_persistence
        )
    endif()

    if(TARGET openomega)
        add_test(NAME openomega_process_contract
            COMMAND "${CMAKE_COMMAND}"
                "-DOPENOMEGA_EXECUTABLE=$<TARGET_FILE:openomega>"
                "-DOPENOMEGA_NATIVE_PERSISTENCE_FIXTURE_WRITER=$<TARGET_FILE:omega_native_persistence_fixture_writer>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/openomega_process_contract.cmake"
        )
        set_tests_properties(openomega_process_contract PROPERTIES
            TIMEOUT 20
            RUN_SERIAL TRUE
            LABELS "integration"
        )
        set_openomega_synthetic_profile_environment(openomega_process_contract)
    endif()

    add_executable(omega_pop_post_terrain_commands_tests
        native/tests/pop_post_terrain_commands_tests.cpp
        native/apps/omega_tool/pop_post_terrain_commands.cpp
    )
    target_include_directories(omega_pop_post_terrain_commands_tests PRIVATE
        native/apps/omega_tool
    )
    target_link_libraries(omega_pop_post_terrain_commands_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_pop_post_terrain_commands_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_pop_post_terrain_commands_tests PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_pop_post_terrain_commands_tests COMMAND omega_pop_post_terrain_commands_tests)
    set_tests_properties(omega_pop_post_terrain_commands_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_frontend_envelope_commands_tests
        native/tests/frontend_envelope_commands_tests.cpp
        native/apps/omega_tool/frontend_envelope_commands.cpp
    )
    target_include_directories(omega_frontend_envelope_commands_tests PRIVATE
        native/apps/omega_tool
    )
    target_link_libraries(omega_frontend_envelope_commands_tests PRIVATE
        omega_core
        omega_retail_formats
    )
    if(MSVC)
        target_compile_options(omega_frontend_envelope_commands_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_frontend_envelope_commands_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_frontend_envelope_commands_tests
        COMMAND omega_frontend_envelope_commands_tests)
    set_tests_properties(omega_frontend_envelope_commands_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_level_texture_commands_tests
        native/tests/level_texture_commands_tests.cpp
        native/apps/omega_tool/level_texture_commands.cpp
    )
    target_include_directories(omega_level_texture_commands_tests PRIVATE
        native/apps/omega_tool
    )
    target_link_libraries(omega_level_texture_commands_tests PRIVATE
        omega_runtime
        omega_content
        Threads::Threads
    )
    if(MSVC)
        target_compile_options(omega_level_texture_commands_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_level_texture_commands_tests PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_level_texture_commands_tests COMMAND omega_level_texture_commands_tests)
    set_tests_properties(omega_level_texture_commands_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_level_texture_store_tests
        native/tests/level_texture_store_tests.cpp
    )
    target_link_libraries(omega_level_texture_store_tests PRIVATE
        omega_content
        omega_retail_formats
        Threads::Threads
    )
    if(MSVC)
        target_compile_options(omega_level_texture_store_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_level_texture_store_tests PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_level_texture_store_tests COMMAND omega_level_texture_store_tests)
    set_tests_properties(omega_level_texture_store_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_asset_service_tests
        native/tests/asset_service_tests.cpp
    )
    target_link_libraries(omega_asset_service_tests PRIVATE
        omega_runtime
        omega_content
        omega_retail_formats
        Threads::Threads
    )
    if(MSVC)
        target_compile_options(omega_asset_service_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_asset_service_tests PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_asset_service_tests COMMAND omega_asset_service_tests)
    set_tests_properties(omega_asset_service_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_input_trace_tests
        native/tests/input_trace_tests.cpp
    )
    target_link_libraries(omega_input_trace_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_input_trace_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_input_trace_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_input_trace_tests COMMAND omega_input_trace_tests)
    set_tests_properties(omega_input_trace_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_scheduler_elapsed_trace_tests
        native/tests/scheduler_elapsed_trace_tests.cpp
    )
    target_link_libraries(omega_scheduler_elapsed_trace_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_scheduler_elapsed_trace_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_scheduler_elapsed_trace_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_scheduler_elapsed_trace_tests COMMAND omega_scheduler_elapsed_trace_tests)
    set_tests_properties(omega_scheduler_elapsed_trace_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_run_capture_session_tests
        native/tests/run_capture_session_tests.cpp
    )
    target_link_libraries(omega_run_capture_session_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_run_capture_session_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_run_capture_session_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_run_capture_session_tests COMMAND omega_run_capture_session_tests)
    set_tests_properties(omega_run_capture_session_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_run_capture_replay_tests
        native/tests/run_capture_replay_tests.cpp
    )
    target_link_libraries(omega_run_capture_replay_tests PRIVATE
        omega_runtime
        omega_simulation
    )
    if(MSVC)
        target_compile_options(omega_run_capture_replay_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_run_capture_replay_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_run_capture_replay_tests COMMAND omega_run_capture_replay_tests)
    set_tests_properties(omega_run_capture_replay_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_run_capture_tests
        native/tests/run_capture_tests.cpp
    )
    target_link_libraries(omega_run_capture_tests PRIVATE omega_app_core)
    if(MSVC)
        target_compile_options(omega_run_capture_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_run_capture_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_run_capture_tests COMMAND omega_run_capture_tests)
    set_tests_properties(omega_run_capture_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_run_replay_session_tests
        native/tests/run_replay_session_tests.cpp
    )
    target_link_libraries(omega_run_replay_session_tests PRIVATE omega_app_core)
    if(MSVC)
        target_compile_options(omega_run_replay_session_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_run_replay_session_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_run_replay_session_tests COMMAND omega_run_replay_session_tests)
    set_tests_properties(omega_run_replay_session_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_gameplay_tests
        native/tests/debug_locomotion_tests.cpp
    )
    target_link_libraries(omega_gameplay_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_gameplay_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_gameplay_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_gameplay_tests COMMAND omega_gameplay_tests)
    set_tests_properties(omega_gameplay_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_retail_level_table_tests
        native/tests/retail_level_table_tests.cpp
    )
    target_link_libraries(omega_retail_level_table_tests PRIVATE omega_content)
    if(MSVC)
        target_compile_options(omega_retail_level_table_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_retail_level_table_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_retail_level_table_tests COMMAND omega_retail_level_table_tests)
    set_tests_properties(omega_retail_level_table_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_diagnostic_proximity_trigger_tests
        native/tests/diagnostic_proximity_trigger_tests.cpp
    )
    target_link_libraries(omega_diagnostic_proximity_trigger_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_diagnostic_proximity_trigger_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_diagnostic_proximity_trigger_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_diagnostic_proximity_trigger_tests
        COMMAND omega_diagnostic_proximity_trigger_tests)
    set_tests_properties(omega_diagnostic_proximity_trigger_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_diagnostic_target_fire_tests
        native/tests/diagnostic_target_fire_tests.cpp
    )
    target_link_libraries(omega_diagnostic_target_fire_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_diagnostic_target_fire_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_diagnostic_target_fire_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_diagnostic_target_fire_tests
        COMMAND omega_diagnostic_target_fire_tests)
    set_tests_properties(omega_diagnostic_target_fire_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_character_controller_tests
        native/tests/character_controller_tests.cpp
    )
    target_link_libraries(omega_character_controller_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_character_controller_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_character_controller_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_character_controller_tests COMMAND omega_character_controller_tests)
    set_tests_properties(omega_character_controller_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_objective_tracker_tests
        native/tests/objective_tracker_tests.cpp
    )
    target_link_libraries(omega_objective_tracker_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_objective_tracker_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_objective_tracker_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_objective_tracker_tests COMMAND omega_objective_tracker_tests)
    set_tests_properties(omega_objective_tracker_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_mission_trigger_tests
        native/tests/mission_trigger_tests.cpp
    )
    target_link_libraries(omega_mission_trigger_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_mission_trigger_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_mission_trigger_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_mission_trigger_tests COMMAND omega_mission_trigger_tests)
    set_tests_properties(omega_mission_trigger_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_npc_ai_tests
        native/tests/npc_ai_tests.cpp
    )
    target_link_libraries(omega_npc_ai_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_npc_ai_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_npc_ai_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_npc_ai_tests COMMAND omega_npc_ai_tests)
    set_tests_properties(omega_npc_ai_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_combat_tests
        native/tests/combat_tests.cpp
    )
    target_link_libraries(omega_combat_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_combat_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_combat_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_combat_tests COMMAND omega_combat_tests)
    set_tests_properties(omega_combat_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_inventory_loadout_tests
        native/tests/inventory_loadout_tests.cpp
    )
    target_link_libraries(omega_inventory_loadout_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_inventory_loadout_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_inventory_loadout_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_inventory_loadout_tests COMMAND omega_inventory_loadout_tests)
    set_tests_properties(omega_inventory_loadout_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_campaign_progress_tests
        native/tests/campaign_progress_tests.cpp
    )
    target_link_libraries(omega_campaign_progress_tests PRIVATE omega_profiles)
    if(MSVC)
        target_compile_options(omega_campaign_progress_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_campaign_progress_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_campaign_progress_tests COMMAND omega_campaign_progress_tests)
    set_tests_properties(omega_campaign_progress_tests PROPERTIES
        TIMEOUT 30
        RESOURCE_LOCK fs_persistence
    )

    add_executable(omega_pc_save_slot_store_tests
        native/tests/pc_save_slot_store_tests.cpp
    )
    target_link_libraries(omega_pc_save_slot_store_tests PRIVATE
        omega_persistence
        omega_ps2_compat
    )
    target_compile_features(omega_pc_save_slot_store_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_pc_save_slot_store_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_pc_save_slot_store_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_pc_save_slot_store_tests COMMAND omega_pc_save_slot_store_tests)
    set_tests_properties(omega_pc_save_slot_store_tests PROPERTIES
        TIMEOUT 30
        RESOURCE_LOCK fs_persistence
    )

    add_executable(omega_tactical_gameplay_session_tests
        native/tests/tactical_gameplay_session_tests.cpp
    )
    target_include_directories(omega_tactical_gameplay_session_tests PRIVATE
        native/apps/openomega
    )
    target_link_libraries(omega_tactical_gameplay_session_tests PRIVATE
        omega_gameplay
        omega_profiles
        omega_persistence
    )
    target_compile_features(omega_tactical_gameplay_session_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_tactical_gameplay_session_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_tactical_gameplay_session_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_tactical_gameplay_session_tests
        COMMAND omega_tactical_gameplay_session_tests)
    set_tests_properties(omega_tactical_gameplay_session_tests PROPERTIES
        TIMEOUT 30
        RESOURCE_LOCK fs_persistence
    )

    add_executable(omega_mission_checkpoint_golden_tests
        native/tests/mission_checkpoint_golden_tests.cpp
    )
    target_include_directories(omega_mission_checkpoint_golden_tests PRIVATE
        native/apps/openomega
    )
    target_link_libraries(omega_mission_checkpoint_golden_tests PRIVATE
        omega_gameplay
        omega_profiles
        omega_persistence
    )
    target_compile_features(omega_mission_checkpoint_golden_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_mission_checkpoint_golden_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_mission_checkpoint_golden_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_mission_checkpoint_golden_tests
        COMMAND omega_mission_checkpoint_golden_tests)
    set_tests_properties(omega_mission_checkpoint_golden_tests PROPERTIES
        TIMEOUT 30
        RESOURCE_LOCK fs_persistence
    )

    add_executable(omega_subtitle_queue_tests
        native/tests/subtitle_queue_tests.cpp
    )
    target_include_directories(omega_subtitle_queue_tests PRIVATE
        native/include
    )
    target_compile_features(omega_subtitle_queue_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_subtitle_queue_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_subtitle_queue_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_subtitle_queue_tests
        COMMAND omega_subtitle_queue_tests)
    set_tests_properties(omega_subtitle_queue_tests PROPERTIES
        TIMEOUT 15
    )

    add_executable(omega_asset_metadata_verify_tree_tests
        native/tests/asset_metadata_verify_tree_tests.cpp
        native/apps/omega_tool/asset_commands.cpp
    )
    target_include_directories(omega_asset_metadata_verify_tree_tests PRIVATE
        native/apps/omega_tool
    )
    target_link_libraries(omega_asset_metadata_verify_tree_tests PRIVATE
        omega_core
        omega_retail_formats
    )
    target_compile_features(omega_asset_metadata_verify_tree_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_asset_metadata_verify_tree_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_asset_metadata_verify_tree_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_asset_metadata_verify_tree_tests
        COMMAND omega_asset_metadata_verify_tree_tests)
    set_tests_properties(omega_asset_metadata_verify_tree_tests PROPERTIES
        TIMEOUT 30
    )

    add_executable(omega_tool_compat_diff_tests
        native/tests/omega_tool_compat_diff_tests.cpp
        native/apps/omega_tool/compat_diff_commands.cpp
    )
    target_include_directories(omega_tool_compat_diff_tests PRIVATE
        native/apps/omega_tool
    )
    target_link_libraries(omega_tool_compat_diff_tests PRIVATE
        omega_core
        omega_ps2_compat
    )
    target_compile_features(omega_tool_compat_diff_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_tool_compat_diff_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_tool_compat_diff_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_tool_compat_diff_tests
        COMMAND omega_tool_compat_diff_tests)
    set_tests_properties(omega_tool_compat_diff_tests PROPERTIES
        TIMEOUT 30
    )

    add_executable(omega_engine_proof_sample
        native/tests/engine_proof_sample.cpp
    )
    target_link_libraries(omega_engine_proof_sample PRIVATE
        omega_assets
        omega_simulation
        omega_gameplay
        omega_persistence
        omega_profiles
    )
    if(MSVC)
        target_compile_options(omega_engine_proof_sample PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_engine_proof_sample PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_engine_proof_sample COMMAND omega_engine_proof_sample)
    set_tests_properties(omega_engine_proof_sample PROPERTIES
        TIMEOUT 30
        RESOURCE_LOCK fs_persistence
    )

    # Walk direct + transitive CMake link libraries for omega_engine_proof_sample
    # so omega_engine_proof_link_contract verifies retail independence mechanically.
    set(_omega_proof_queue omega_engine_proof_sample)
    set(_omega_proof_visited)
    set(_omega_proof_link_graph)
    while(_omega_proof_queue)
        list(POP_FRONT _omega_proof_queue _cur)
        list(FIND _omega_proof_visited "${_cur}" _seen_idx)
        if(NOT _seen_idx EQUAL -1)
            continue()
        endif()
        list(APPEND _omega_proof_visited "${_cur}")
        if(TARGET "${_cur}")
            get_target_property(_cur_type "${_cur}" TYPE)
            if(NOT _cur_type STREQUAL "INTERFACE_LIBRARY")
                get_target_property(_direct_libs "${_cur}" LINK_LIBRARIES)
                if(_direct_libs)
                    foreach(_lib IN LISTS _direct_libs)
                        list(APPEND _omega_proof_link_graph "${_lib}")
                        if(TARGET "${_lib}")
                            list(APPEND _omega_proof_queue "${_lib}")
                        endif()
                    endforeach()
                endif()
            endif()
            get_target_property(_iface_libs "${_cur}" INTERFACE_LINK_LIBRARIES)
            if(_iface_libs)
                foreach(_lib IN LISTS _iface_libs)
                    list(APPEND _omega_proof_link_graph "${_lib}")
                    if(TARGET "${_lib}")
                        list(APPEND _omega_proof_queue "${_lib}")
                    endif()
                endforeach()
            endif()
        endif()
    endwhile()
    list(REMOVE_DUPLICATES _omega_proof_link_graph)
    string(JOIN ";" _omega_proof_link_graph_arg ${_omega_proof_link_graph})

    add_test(NAME omega_engine_proof_link_contract
        COMMAND "${CMAKE_COMMAND}"
            "-DOMEGA_PROOF_LINK_GRAPH=${_omega_proof_link_graph_arg}"
            "-DOMEGA_PROOF_SOURCE_FILE=${CMAKE_CURRENT_SOURCE_DIR}/native/tests/engine_proof_sample.cpp"
            "-DOMEGA_PROOF_EXECUTABLE=$<TARGET_FILE:omega_engine_proof_sample>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/omega_engine_proof_contract.cmake"
    )
    set_tests_properties(omega_engine_proof_link_contract PROPERTIES
        TIMEOUT 30
        RESOURCE_LOCK fs_persistence
        LABELS "integration"
    )

    get_property(_omega_sdk_is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    add_test(NAME omega_sdk_external_consumer_contract
        COMMAND "${CMAKE_COMMAND}"
            "-DOMEGA_BUILD_DIR=${CMAKE_BINARY_DIR}"
            "-DOMEGA_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
            "-DOMEGA_CONFIG=$<CONFIG>"
            "-DOMEGA_CMAKE_GENERATOR=${CMAKE_GENERATOR}"
            "-DOMEGA_CMAKE_GENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
            "-DOMEGA_IS_MULTI_CONFIG=$<BOOL:${_omega_sdk_is_multi_config}>"
            "-DOMEGA_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DOMEGA_CXX_COMPILER_ID=${CMAKE_CXX_COMPILER_ID}"
            "-DOMEGA_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/omega_sdk_external_consumer_contract.cmake"
    )
    set_tests_properties(omega_sdk_external_consumer_contract PROPERTIES
        TIMEOUT 120
        LABELS "integration"
    )

    add_executable(omega_diagnostic_mission_lifecycle_tests
        native/tests/diagnostic_mission_lifecycle_tests.cpp
    )
    target_link_libraries(omega_diagnostic_mission_lifecycle_tests PRIVATE omega_gameplay)
    if(MSVC)
        target_compile_options(omega_diagnostic_mission_lifecycle_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_diagnostic_mission_lifecycle_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_diagnostic_mission_lifecycle_tests
        COMMAND omega_diagnostic_mission_lifecycle_tests)
    set_tests_properties(omega_diagnostic_mission_lifecycle_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_front_end_tests
        native/tests/front_end_tests.cpp
    )
    target_link_libraries(omega_front_end_tests PRIVATE omega_app_core)
    if(MSVC)
        target_compile_options(omega_front_end_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_front_end_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_front_end_tests COMMAND omega_front_end_tests)
    set_tests_properties(omega_front_end_tests PROPERTIES TIMEOUT 15)

    add_executable(omega_briefing_controls_panel_tests
        native/tests/briefing_controls_panel_tests.cpp
    )
    target_link_libraries(omega_briefing_controls_panel_tests PRIVATE omega_app_core)
    if(MSVC)
        target_compile_options(omega_briefing_controls_panel_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_briefing_controls_panel_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_briefing_controls_panel_tests
        COMMAND omega_briefing_controls_panel_tests)
    set_tests_properties(omega_briefing_controls_panel_tests PROPERTIES
        TIMEOUT 10
        RESOURCE_LOCK fs_persistence
    )

    add_executable(omega_front_end_presentation_gate_tests
        native/tests/front_end_presentation_gate_tests.cpp
    )
    target_link_libraries(omega_front_end_presentation_gate_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_front_end_presentation_gate_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_front_end_presentation_gate_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_front_end_presentation_gate_tests
        COMMAND omega_front_end_presentation_gate_tests)
    set_tests_properties(omega_front_end_presentation_gate_tests
        PROPERTIES TIMEOUT 5)

    add_executable(omega_character_front_end_flow_tests
        native/tests/character_front_end_flow_tests.cpp
    )
    target_link_libraries(omega_character_front_end_flow_tests
        PRIVATE omega_app_core)
    if(MSVC)
        target_compile_options(omega_character_front_end_flow_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_character_front_end_flow_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_character_front_end_flow_tests
        COMMAND omega_character_front_end_flow_tests)
    set_tests_properties(omega_character_front_end_flow_tests
        PROPERTIES TIMEOUT 5)

    add_executable(omega_diagnostic_actor_marker_tests
        native/tests/diagnostic_actor_marker_tests.cpp
    )
    target_link_libraries(omega_diagnostic_actor_marker_tests PRIVATE omega_app_core)
    if(MSVC)
        target_compile_options(omega_diagnostic_actor_marker_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_diagnostic_actor_marker_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_diagnostic_actor_marker_tests
        COMMAND omega_diagnostic_actor_marker_tests)
    set_tests_properties(omega_diagnostic_actor_marker_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_render_texture_pool_tests
        native/tests/render_texture_pool_tests.cpp
    )
    target_link_libraries(omega_render_texture_pool_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_render_texture_pool_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_render_texture_pool_tests PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_render_texture_pool_tests COMMAND omega_render_texture_pool_tests)
    set_tests_properties(omega_render_texture_pool_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_render_mesh_pool_tests
        native/tests/render_mesh_pool_tests.cpp
    )
    target_link_libraries(omega_render_mesh_pool_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_render_mesh_pool_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_render_mesh_pool_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_render_mesh_pool_tests COMMAND omega_render_mesh_pool_tests)
    set_tests_properties(omega_render_mesh_pool_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_render_mesh_draw_list_tests
        native/tests/render_mesh_draw_list_tests.cpp
    )
    target_link_libraries(omega_render_mesh_draw_list_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_render_mesh_draw_list_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_render_mesh_draw_list_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_render_mesh_draw_list_tests COMMAND omega_render_mesh_draw_list_tests)
    set_tests_properties(omega_render_mesh_draw_list_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_render_draw_list_tests
        native/tests/render_draw_list_tests.cpp
    )
    target_link_libraries(omega_render_draw_list_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_render_draw_list_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_render_draw_list_tests PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_render_draw_list_tests COMMAND omega_render_draw_list_tests)
    set_tests_properties(omega_render_draw_list_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_scene_transform_tests
        native/tests/scene_transform_tests.cpp
    )
    target_link_libraries(omega_scene_transform_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_scene_transform_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_scene_transform_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_scene_transform_tests COMMAND omega_scene_transform_tests)
    set_tests_properties(omega_scene_transform_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_free_fly_camera_tests
        native/tests/free_fly_camera_tests.cpp
    )
    target_link_libraries(omega_free_fly_camera_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_free_fly_camera_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_free_fly_camera_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_free_fly_camera_tests COMMAND omega_free_fly_camera_tests)
    set_tests_properties(omega_free_fly_camera_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_diagnostic_actor_scene_tests
        native/tests/diagnostic_actor_scene_tests.cpp
    )
    target_link_libraries(omega_diagnostic_actor_scene_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_diagnostic_actor_scene_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_diagnostic_actor_scene_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_diagnostic_actor_scene_tests
        COMMAND omega_diagnostic_actor_scene_tests)
    set_tests_properties(omega_diagnostic_actor_scene_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_canonical_level_scene_tests
        native/tests/canonical_level_scene_tests.cpp
    )
    target_link_libraries(omega_canonical_level_scene_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_canonical_level_scene_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_canonical_level_scene_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_canonical_level_scene_tests
        COMMAND omega_canonical_level_scene_tests)
    set_tests_properties(omega_canonical_level_scene_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_canonical_level_render_pages_tests
        native/tests/canonical_level_render_pages_tests.cpp
    )
    target_link_libraries(omega_canonical_level_render_pages_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_canonical_level_render_pages_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_canonical_level_render_pages_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_canonical_level_render_pages_tests
        COMMAND omega_canonical_level_render_pages_tests)
    set_tests_properties(omega_canonical_level_render_pages_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_canonical_level_scene_materials_tests
        native/tests/canonical_level_scene_materials_tests.cpp
    )
    target_link_libraries(omega_canonical_level_scene_materials_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_canonical_level_scene_materials_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_canonical_level_scene_materials_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_canonical_level_scene_materials_tests
        COMMAND omega_canonical_level_scene_materials_tests)
    set_tests_properties(omega_canonical_level_scene_materials_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_canonical_level_view_camera_tests
        native/tests/canonical_level_view_camera_tests.cpp
    )
    target_link_libraries(omega_canonical_level_view_camera_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_canonical_level_view_camera_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_canonical_level_view_camera_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_canonical_level_view_camera_tests
        COMMAND omega_canonical_level_view_camera_tests)
    set_tests_properties(omega_canonical_level_view_camera_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_canonical_level_viewer_tests
        native/tests/canonical_level_viewer_tests.cpp
    )
    target_link_libraries(omega_canonical_level_viewer_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_canonical_level_viewer_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_canonical_level_viewer_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_canonical_level_viewer_tests
        COMMAND omega_canonical_level_viewer_tests)
    set_tests_properties(omega_canonical_level_viewer_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_scene_structure_snapshot_tests
        native/tests/scene_structure_snapshot_tests.cpp
    )
    target_link_libraries(omega_scene_structure_snapshot_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_scene_structure_snapshot_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_scene_structure_snapshot_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_scene_structure_snapshot_tests
        COMMAND omega_scene_structure_snapshot_tests)
    set_tests_properties(omega_scene_structure_snapshot_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_spatial_diagnostic_scene_tests
        native/tests/spatial_diagnostic_scene_tests.cpp
    )
    target_link_libraries(omega_spatial_diagnostic_scene_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_spatial_diagnostic_scene_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_spatial_diagnostic_scene_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_spatial_diagnostic_scene_tests
        COMMAND omega_spatial_diagnostic_scene_tests)
    set_tests_properties(omega_spatial_diagnostic_scene_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_texture_storage_topology_debug_image_tests
        native/tests/texture_storage_topology_debug_image_tests.cpp
    )
    target_link_libraries(omega_texture_storage_topology_debug_image_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_texture_storage_topology_debug_image_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_texture_storage_topology_debug_image_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_texture_storage_topology_debug_image_tests
        COMMAND omega_texture_storage_topology_debug_image_tests)
    set_tests_properties(omega_texture_storage_topology_debug_image_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_packed24_transfer_debug_image_tests
        native/tests/packed24_transfer_debug_image_tests.cpp
    )
    target_link_libraries(omega_packed24_transfer_debug_image_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_packed24_transfer_debug_image_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_packed24_transfer_debug_image_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_packed24_transfer_debug_image_tests
        COMMAND omega_packed24_transfer_debug_image_tests)
    set_tests_properties(omega_packed24_transfer_debug_image_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_tdx_indexed4_candidate_debug_image_tests
        native/tests/tdx_indexed4_candidate_debug_image_tests.cpp
    )
    target_link_libraries(omega_tdx_indexed4_candidate_debug_image_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_tdx_indexed4_candidate_debug_image_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_tdx_indexed4_candidate_debug_image_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_tdx_indexed4_candidate_debug_image_tests
        COMMAND omega_tdx_indexed4_candidate_debug_image_tests)
    set_tests_properties(omega_tdx_indexed4_candidate_debug_image_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_tdx_indexed8_candidate_debug_image_tests
        native/tests/tdx_indexed8_candidate_debug_image_tests.cpp
    )
    target_link_libraries(omega_tdx_indexed8_candidate_debug_image_tests PRIVATE omega_runtime)
    if(MSVC)
        target_compile_options(omega_tdx_indexed8_candidate_debug_image_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_tdx_indexed8_candidate_debug_image_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_tdx_indexed8_candidate_debug_image_tests
        COMMAND omega_tdx_indexed8_candidate_debug_image_tests)
    set_tests_properties(omega_tdx_indexed8_candidate_debug_image_tests PROPERTIES TIMEOUT 5)

    if(TARGET omega_sdl_backend)
        add_executable(omega_opening_movie_safety_tests
            native/apps/openomega/opening_movie_safety.cpp
            native/tests/opening_movie_safety_tests.cpp
        )
        target_include_directories(omega_opening_movie_safety_tests PRIVATE
            native/apps/openomega
        )
        target_link_libraries(omega_opening_movie_safety_tests PRIVATE omega_media)
        if(MSVC)
            target_compile_options(omega_opening_movie_safety_tests PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_opening_movie_safety_tests PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()
        add_test(NAME omega_opening_movie_safety_tests
            COMMAND omega_opening_movie_safety_tests)
        set_tests_properties(omega_opening_movie_safety_tests PROPERTIES TIMEOUT 5)

        add_executable(omega_startup_failure_dialog_tests
            native/tests/startup_failure_dialog_tests.cpp
        )
        target_link_libraries(omega_startup_failure_dialog_tests
            PRIVATE
                omega_runtime
                omega_sdl_backend
        )
        if(MSVC)
            target_compile_options(omega_startup_failure_dialog_tests PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_startup_failure_dialog_tests PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()
        add_test(NAME omega_startup_failure_dialog_tests
            COMMAND omega_startup_failure_dialog_tests)
        set_tests_properties(omega_startup_failure_dialog_tests PROPERTIES TIMEOUT 5)

        add_executable(omega_sdl_gpu_texture_smoke
            native/tests/sdl_gpu_texture_smoke.cpp
        )
        target_link_libraries(omega_sdl_gpu_texture_smoke
            PRIVATE
                omega_sdl_backend
                omega_runtime
        )
        if(MSVC)
            target_compile_options(omega_sdl_gpu_texture_smoke PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_sdl_gpu_texture_smoke PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()
        if(OMEGA_RUN_GPU_SMOKE_TEST)
            add_test(NAME omega_sdl_gpu_texture_smoke COMMAND omega_sdl_gpu_texture_smoke)
            set_tests_properties(omega_sdl_gpu_texture_smoke PROPERTIES
                ENVIRONMENT "OPENOMEGA_HEADLESS=1"
                TIMEOUT 15
                RUN_SERIAL TRUE
                LABELS "gpu;integration"
            )
        endif()

        add_executable(omega_sdl_gpu_mesh_smoke
            native/tests/sdl_gpu_mesh_smoke.cpp
        )
        target_link_libraries(omega_sdl_gpu_mesh_smoke
            PRIVATE
                omega_sdl_backend
                omega_runtime
        )
        if(MSVC)
            target_compile_options(omega_sdl_gpu_mesh_smoke PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_sdl_gpu_mesh_smoke PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()
        if(OMEGA_RUN_GPU_SMOKE_TEST)
            add_test(NAME omega_sdl_gpu_mesh_smoke COMMAND omega_sdl_gpu_mesh_smoke)
            set_tests_properties(omega_sdl_gpu_mesh_smoke PROPERTIES
                ENVIRONMENT "OPENOMEGA_HEADLESS=1"
                TIMEOUT 15
                RUN_SERIAL TRUE
                LABELS "gpu;integration"
            )
        endif()

        add_executable(omega_app_capture_smoke
            native/tests/omega_app_capture_smoke.cpp
        )
        target_link_libraries(omega_app_capture_smoke PRIVATE omega_app_host)
        if(MSVC)
            target_compile_options(omega_app_capture_smoke PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_app_capture_smoke PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()

        add_executable(omega_canonical_level_viewer_app_tests
            native/tests/omega_canonical_level_viewer_app_tests.cpp
        )
        target_link_libraries(omega_canonical_level_viewer_app_tests PRIVATE omega_app_host)
        if(MSVC)
            target_compile_options(omega_canonical_level_viewer_app_tests PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_canonical_level_viewer_app_tests PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()

        add_executable(omega_sandbox_checkpoint_tests native/tests/sandbox_checkpoint_tests.cpp)
        target_link_libraries(omega_sandbox_checkpoint_tests PRIVATE omega_app_host)
        if(MSVC)
            target_compile_options(omega_sandbox_checkpoint_tests PRIVATE
                /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
        else()
            target_compile_options(omega_sandbox_checkpoint_tests PRIVATE
                -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
        endif()
        add_test(NAME omega_sandbox_checkpoint_tests COMMAND omega_sandbox_checkpoint_tests)
        set_tests_properties(omega_sandbox_checkpoint_tests PROPERTIES
            TIMEOUT 15
            RESOURCE_LOCK fs_persistence
        )

        add_executable(omega_3d_sandbox_app_tests
            native/tests/omega_3d_sandbox_app_tests.cpp
        )
        target_link_libraries(omega_3d_sandbox_app_tests PRIVATE omega_app_host)
        if(MSVC)
            target_compile_options(omega_3d_sandbox_app_tests PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_3d_sandbox_app_tests PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()

        add_executable(omega_textured_level_scene_tests
            native/tests/omega_textured_level_scene_tests.cpp
        )
        target_link_libraries(omega_textured_level_scene_tests PRIVATE omega_app_host)
        if(MSVC)
            target_compile_options(omega_textured_level_scene_tests PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_textured_level_scene_tests PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()

        add_executable(omega_mp_lobby_app_tests
            native/tests/omega_mp_lobby_app_tests.cpp
        )
        target_link_libraries(omega_mp_lobby_app_tests PRIVATE omega_app_host)
        if(MSVC)
            target_compile_options(omega_mp_lobby_app_tests PRIVATE
                /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
        else()
            target_compile_options(omega_mp_lobby_app_tests PRIVATE
                -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
        endif()

        add_executable(omega_app_opening_movie_smoke
            native/tests/omega_app_opening_movie_smoke.cpp
        )
        target_link_libraries(omega_app_opening_movie_smoke PRIVATE omega_app_host)
        if(MSVC)
            target_compile_options(omega_app_opening_movie_smoke PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_app_opening_movie_smoke PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()

        add_executable(omega_app_retail_presentation_smoke
            native/tests/omega_app_retail_presentation_smoke.cpp
        )
        target_link_libraries(omega_app_retail_presentation_smoke PRIVATE omega_app_host)
        if(MSVC)
            target_compile_options(omega_app_retail_presentation_smoke PRIVATE
                /W4
                /WX
                /permissive-
                /Zc:__cplusplus
                /Zc:preprocessor
                /utf-8
            )
        else()
            target_compile_options(omega_app_retail_presentation_smoke PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror
                -Wno-missing-field-initializers
            )
        endif()

        if(OMEGA_RUN_GPU_SMOKE_TEST)
            add_test(NAME omega_app_opening_movie_smoke
                COMMAND omega_app_opening_movie_smoke)
            set_tests_properties(omega_app_opening_movie_smoke PROPERTIES
                ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;OPENOMEGA_HEADLESS=1"
                TIMEOUT 30
                RUN_SERIAL TRUE
                LABELS "gpu;integration;opening-movie"
            )

            add_test(NAME omega_app_retail_presentation_smoke
                COMMAND omega_app_retail_presentation_smoke --preview)
            add_test(NAME omega_app_preview_options_smoke
                COMMAND omega_app_retail_presentation_smoke --options)
            set_tests_properties(omega_app_retail_presentation_smoke
                omega_app_preview_options_smoke PROPERTIES
                ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;OPENOMEGA_HEADLESS=1"
                TIMEOUT 45
                RUN_SERIAL TRUE
                LABELS "gpu;integration;opening-movie;retail-boundary"
            )

            add_test(NAME omega_app_capture_smoke COMMAND omega_app_capture_smoke)
            set_tests_properties(omega_app_capture_smoke PROPERTIES
                ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;OPENOMEGA_HEADLESS=1"
                TIMEOUT 60
                RUN_SERIAL TRUE
                LABELS "gpu;integration"
            )

            add_test(NAME omega_canonical_level_viewer_app_tests
                COMMAND omega_canonical_level_viewer_app_tests)
            set_tests_properties(omega_canonical_level_viewer_app_tests PROPERTIES
                ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;OPENOMEGA_HEADLESS=1"
                TIMEOUT 20
                RUN_SERIAL TRUE
                LABELS "gpu;integration"
            )

            add_test(NAME omega_3d_sandbox_app_tests
                COMMAND omega_3d_sandbox_app_tests --standard)
            add_test(NAME omega_3d_sandbox_app_tests_material_limits
                COMMAND omega_3d_sandbox_app_tests --material-limits)
            set_tests_properties(omega_3d_sandbox_app_tests
                omega_3d_sandbox_app_tests_material_limits PROPERTIES
                ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;OPENOMEGA_HEADLESS=1"
                TIMEOUT 180
                RUN_SERIAL TRUE
                LABELS "gpu;integration"
            )

            add_test(NAME omega_textured_level_scene_tests
                COMMAND omega_textured_level_scene_tests)
            set_tests_properties(omega_textured_level_scene_tests PROPERTIES
                ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;OPENOMEGA_HEADLESS=1"
                TIMEOUT 180
                RUN_SERIAL TRUE
                LABELS "gpu;integration"
            )

            add_test(NAME omega_mp_lobby_app_tests
                COMMAND omega_mp_lobby_app_tests)
            set_tests_properties(omega_mp_lobby_app_tests PROPERTIES
                ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;OPENOMEGA_HEADLESS=1"
                TIMEOUT 60
                RUN_SERIAL TRUE
                LABELS "gpu;integration"
            )

            add_test(NAME openomega_capture_cli_smoke
                COMMAND "${CMAKE_COMMAND}"
                    "-DOPENOMEGA_EXECUTABLE=$<TARGET_FILE:openomega>"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/openomega_capture_cli_smoke.cmake"
            )
            set_tests_properties(openomega_capture_cli_smoke PROPERTIES
                ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
                TIMEOUT 20
                RUN_SERIAL TRUE
                LABELS "gpu;integration"
            )
            set_openomega_synthetic_profile_environment(openomega_capture_cli_smoke)

            add_test(NAME openomega_capture_replay_cli_smoke
                COMMAND "${CMAKE_COMMAND}"
                    "-DOPENOMEGA_EXECUTABLE=$<TARGET_FILE:openomega>"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/openomega_capture_replay_cli_smoke.cmake"
            )
            set_tests_properties(openomega_capture_replay_cli_smoke PROPERTIES
                ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
                TIMEOUT 20
                RUN_SERIAL TRUE
                LABELS "gpu;integration"
            )
            set_openomega_synthetic_profile_environment(openomega_capture_replay_cli_smoke)
        endif()

        add_executable(omega_sdl_audio_tests
            native/tests/sdl_audio_service_tests.cpp
        )
        target_link_libraries(omega_sdl_audio_tests PRIVATE omega_sdl_backend Threads::Threads)
        if(MSVC)
            target_compile_options(omega_sdl_audio_tests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
        else()
            target_compile_options(omega_sdl_audio_tests PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
        endif()
        add_test(NAME omega_sdl_audio_tests COMMAND omega_sdl_audio_tests)
        set_tests_properties(omega_sdl_audio_tests PROPERTIES
            ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
            TIMEOUT 15
            RUN_SERIAL TRUE
        )

        add_executable(omega_sdl_audio_mix_stream_tests
            native/tests/sdl_audio_mix_stream_tests.cpp
        )
        target_link_libraries(omega_sdl_audio_mix_stream_tests PRIVATE
            omega_sdl_backend
            omega_runtime
            Threads::Threads
        )
        if(MSVC)
            target_compile_options(omega_sdl_audio_mix_stream_tests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
        else()
            target_compile_options(omega_sdl_audio_mix_stream_tests PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
        endif()
        add_test(NAME omega_sdl_audio_mix_stream_tests COMMAND omega_sdl_audio_mix_stream_tests)
        set_tests_properties(omega_sdl_audio_mix_stream_tests PROPERTIES
            ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
            TIMEOUT 15
            RUN_SERIAL TRUE
        )

        add_executable(omega_sdl_input_tests
            native/tests/sdl_input_service_tests.cpp
        )
        target_link_libraries(omega_sdl_input_tests
            PRIVATE
                omega_sdl_backend
                omega_runtime
                Threads::Threads
        )
        if(MSVC)
            target_compile_options(omega_sdl_input_tests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
        else()
            target_compile_options(omega_sdl_input_tests PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
        endif()
        add_test(NAME omega_sdl_input_tests COMMAND omega_sdl_input_tests)
        set_tests_properties(omega_sdl_input_tests PROPERTIES
            TIMEOUT 15
            RUN_SERIAL TRUE
        )

        add_executable(omega_screenshot_capture_tests
            native/tests/screenshot_capture_tests.cpp
        )
        target_link_libraries(omega_screenshot_capture_tests
            PRIVATE omega_app_host)
        if(MSVC)
            target_compile_options(omega_screenshot_capture_tests PRIVATE
                /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
        else()
            target_compile_options(omega_screenshot_capture_tests PRIVATE
                -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
        endif()
        add_test(NAME omega_screenshot_capture_tests
            COMMAND omega_screenshot_capture_tests)
        set_tests_properties(omega_screenshot_capture_tests PROPERTIES TIMEOUT 15)
    endif()

    if(TARGET omega_launcher_core)
        add_executable(omega_launcher_config_tests
            native/tests/launcher_config_tests.cpp
        )
        target_link_libraries(omega_launcher_config_tests PRIVATE omega_launcher_core)
        target_compile_features(omega_launcher_config_tests PRIVATE cxx_std_23)
        target_compile_options(omega_launcher_config_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
        target_compile_definitions(omega_launcher_config_tests PRIVATE
            NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
        add_test(NAME omega_launcher_config_tests COMMAND omega_launcher_config_tests)
        set_tests_properties(omega_launcher_config_tests PROPERTIES TIMEOUT 10)
    endif()

    add_executable(omega_core_tests
        native/tests/col_spatial_mesh_decoder_tests.cpp
        native/tests/component_store_tests.cpp
        native/tests/config_service_tests.cpp
        native/tests/container_descriptor_tests.cpp
        native/tests/entity_registry_tests.cpp
        native/tests/frame_scheduler_tests.cpp
        native/tests/game_data_service_tests.cpp
        native/apps/omega_tool/pop_commands.cpp
        native/tests/hog_archive_tests.cpp
        native/tests/input_tracker_tests.cpp
        native/tests/job_service_tests.cpp
        native/tests/launch_options_tests.cpp
        native/tests/log_service_tests.cpp
        native/tests/model_ir_validate_tests.cpp
        native/tests/model_member_source_tests.cpp
        native/tests/model_pose_evaluation_tests.cpp
        native/tests/spatial_debug_image_tests.cpp
        native/tests/pop_level_manifest_decoder_tests.cpp
        native/tests/pop_post_terrain_hypothesis_descriptor_tests.cpp
        native/tests/pop_terrain_index_tests.cpp
        native/tests/runtime_config_discovery_tests.cpp
        native/tests/runtime_settings_tests.cpp
        native/tests/simulation_world_tests.cpp
        native/tests/ska_container_descriptor_tests.cpp
        native/tests/skm_container_descriptor_tests.cpp
        native/tests/skl_container_descriptor_tests.cpp
        native/tests/tdx_texture_storage_decoder_tests.cpp
        native/tests/virtual_file_system_tests.cpp
        native/tests/vum_material_catalog_decoder_tests.cpp
        native/tests/vum_render_payload_descriptor_tests.cpp
    )
    target_link_libraries(omega_core_tests PRIVATE
        omega_core
        omega_retail_formats
        omega_content
        omega_runtime
        omega_simulation
    )
    target_include_directories(omega_core_tests PRIVATE native/apps/omega_tool)
    if(MSVC)
        target_compile_options(omega_core_tests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_core_tests PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_core_tests COMMAND omega_core_tests)
    set_tests_properties(omega_core_tests PROPERTIES
        TIMEOUT 90
        RESOURCE_LOCK fs_persistence
    )

    add_executable(omega_model_stream_reader_tests native/tests/model_stream_reader_tests.cpp)
    target_include_directories(omega_model_stream_reader_tests PRIVATE native/src/content)
    if(MSVC)
        target_compile_options(omega_model_stream_reader_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_model_stream_reader_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME omega_model_stream_reader_tests COMMAND omega_model_stream_reader_tests)
    set_tests_properties(omega_model_stream_reader_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_cooked_asset_container_tests
        native/tests/cooked_asset_container_tests.cpp
    )
    target_link_libraries(omega_cooked_asset_container_tests PRIVATE omega_core)
    if(MSVC)
        target_compile_options(omega_cooked_asset_container_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_cooked_asset_container_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_cooked_asset_container_tests
        COMMAND omega_cooked_asset_container_tests
    )
    set_tests_properties(omega_cooked_asset_container_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_project_scene_source_tests
        native/tests/project_scene_source_tests.cpp
    )
    target_link_libraries(omega_project_scene_source_tests PRIVATE omega_core)
    if(MSVC)
        target_compile_options(omega_project_scene_source_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_project_scene_source_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_project_scene_source_tests
        COMMAND omega_project_scene_source_tests
    )
    set_tests_properties(omega_project_scene_source_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_frontend_tdx_decoder_tests
        native/tests/frontend_tdx_decoder_tests.cpp
    )
    target_link_libraries(omega_frontend_tdx_decoder_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_frontend_tdx_decoder_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_frontend_tdx_decoder_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_frontend_tdx_decoder_tests COMMAND omega_frontend_tdx_decoder_tests)
    set_tests_properties(omega_frontend_tdx_decoder_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_vum_visual_geometry_decoder_tests
        native/tests/vum_visual_geometry_decoder_tests.cpp
    )
    target_link_libraries(omega_vum_visual_geometry_decoder_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_vum_visual_geometry_decoder_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_vum_visual_geometry_decoder_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_vum_visual_geometry_decoder_tests COMMAND omega_vum_visual_geometry_decoder_tests)
    set_tests_properties(omega_vum_visual_geometry_decoder_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_pop_game_objects_decoder_tests
        native/tests/pop_game_objects_decoder_tests.cpp
    )
    target_link_libraries(omega_pop_game_objects_decoder_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_pop_game_objects_decoder_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_pop_game_objects_decoder_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_pop_game_objects_decoder_tests COMMAND omega_pop_game_objects_decoder_tests)
    set_tests_properties(omega_pop_game_objects_decoder_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_front_end_screen_bundle_tests
        native/tests/front_end_screen_bundle_tests.cpp
    )
    target_link_libraries(omega_front_end_screen_bundle_tests PRIVATE
        omega_content
        omega_frontend_presentation
    )
    target_compile_features(omega_front_end_screen_bundle_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_front_end_screen_bundle_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_front_end_screen_bundle_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_front_end_screen_bundle_tests
        COMMAND omega_front_end_screen_bundle_tests)
    set_tests_properties(omega_front_end_screen_bundle_tests PROPERTIES TIMEOUT 20)

    # Opt-in private-data parity (skips unless OPENOMEGA_PRIVATE_RETAIL_DATA is set).
    add_executable(level_audio_index_disc_tests
        native/tests/level_audio_index_disc_tests.cpp
    )
    target_link_libraries(level_audio_index_disc_tests PRIVATE omega_content)
    target_compile_features(level_audio_index_disc_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(level_audio_index_disc_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(level_audio_index_disc_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME level_audio_index_disc_tests COMMAND level_audio_index_disc_tests)
    # Opt-in: without OPENOMEGA_PRIVATE_RETAIL_DATA the test exits 77, which CTest
    # reports as "Not Run" instead of a pass.
    set_tests_properties(level_audio_index_disc_tests PROPERTIES
        TIMEOUT 600 LABELS "private" SKIP_RETURN_CODE 77)

    add_executable(model_structure_disc_tests
        native/tests/model_structure_disc_tests.cpp
    )
    target_link_libraries(model_structure_disc_tests PRIVATE
        omega_content
        omega_core
        omega_retail_formats
    )
    target_compile_features(model_structure_disc_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(model_structure_disc_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(model_structure_disc_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME model_structure_disc_tests COMMAND model_structure_disc_tests)
    set_tests_properties(model_structure_disc_tests PROPERTIES
        TIMEOUT 900 LABELS "private" SKIP_RETURN_CODE 77)

    add_executable(omega_skm_ska_skel_decoder_tests
        native/tests/skm_ska_skel_decoder_tests.cpp
    )
    target_link_libraries(omega_skm_ska_skel_decoder_tests PRIVATE
        omega_retail_formats
        omega_core
    )
    target_compile_features(omega_skm_ska_skel_decoder_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_skm_ska_skel_decoder_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_skm_ska_skel_decoder_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_skm_ska_skel_decoder_tests
        COMMAND omega_skm_ska_skel_decoder_tests)
    set_tests_properties(omega_skm_ska_skel_decoder_tests PROPERTIES
        TIMEOUT 30)

    add_executable(model_decode_disc_tests
        native/tests/model_decode_disc_tests.cpp
    )
    target_link_libraries(model_decode_disc_tests PRIVATE
        omega_content
        omega_core
        omega_retail_formats
    )
    target_compile_features(model_decode_disc_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(model_decode_disc_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(model_decode_disc_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME model_decode_disc_tests COMMAND model_decode_disc_tests)
    set_tests_properties(model_decode_disc_tests PROPERTIES
        TIMEOUT 900 LABELS "private" SKIP_RETURN_CODE 77)

    add_executable(omega_gun_sub_decoder_tests
        native/tests/gun_sub_decoder_tests.cpp
    )
    target_link_libraries(omega_gun_sub_decoder_tests PRIVATE
        omega_content
        omega_core
        omega_retail_formats
    )
    target_compile_features(omega_gun_sub_decoder_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_gun_sub_decoder_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_gun_sub_decoder_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_gun_sub_decoder_tests
        COMMAND omega_gun_sub_decoder_tests)
    set_tests_properties(omega_gun_sub_decoder_tests PROPERTIES
        TIMEOUT 30)

    add_executable(gun_sub_disc_tests
        native/tests/gun_sub_disc_tests.cpp
    )
    target_link_libraries(gun_sub_disc_tests PRIVATE
        omega_content
        omega_core
        omega_retail_formats
    )
    target_compile_features(gun_sub_disc_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(gun_sub_disc_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(gun_sub_disc_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME gun_sub_disc_tests COMMAND gun_sub_disc_tests)
    set_tests_properties(gun_sub_disc_tests PROPERTIES
        TIMEOUT 900 LABELS "private" SKIP_RETURN_CODE 77)

    add_executable(omega_bnk_sound_bank_decoder_tests
        native/tests/bnk_sound_bank_decoder_tests.cpp
    )
    target_link_libraries(omega_bnk_sound_bank_decoder_tests PRIVATE
        omega_retail_formats
        omega_core
    )
    target_compile_features(omega_bnk_sound_bank_decoder_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_bnk_sound_bank_decoder_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(omega_bnk_sound_bank_decoder_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME omega_bnk_sound_bank_decoder_tests
        COMMAND omega_bnk_sound_bank_decoder_tests)
    set_tests_properties(omega_bnk_sound_bank_decoder_tests PROPERTIES
        TIMEOUT 30)

    add_executable(bnk_sound_bank_disc_tests
        native/tests/bnk_sound_bank_disc_tests.cpp
    )
    target_link_libraries(bnk_sound_bank_disc_tests PRIVATE
        omega_content
        omega_core
        omega_retail_formats
    )
    target_compile_features(bnk_sound_bank_disc_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(bnk_sound_bank_disc_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(bnk_sound_bank_disc_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME bnk_sound_bank_disc_tests COMMAND bnk_sound_bank_disc_tests)
    set_tests_properties(bnk_sound_bank_disc_tests PROPERTIES
        TIMEOUT 900 LABELS "private" SKIP_RETURN_CODE 77)

    add_executable(actor_bundle_disc_tests
        native/tests/actor_bundle_disc_tests.cpp
    )
    target_link_libraries(actor_bundle_disc_tests PRIVATE
        omega_content
        omega_core
        omega_retail_formats
    )
    target_compile_features(actor_bundle_disc_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(actor_bundle_disc_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(actor_bundle_disc_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME actor_bundle_disc_tests COMMAND actor_bundle_disc_tests)
    set_tests_properties(actor_bundle_disc_tests PROPERTIES
        TIMEOUT 900 LABELS "private" SKIP_RETURN_CODE 77)

    add_executable(pop_objects_disc_tests
        native/tests/pop_objects_disc_tests.cpp
    )
    target_link_libraries(pop_objects_disc_tests PRIVATE
        omega_content
        omega_core
        omega_retail_formats
    )
    target_compile_features(pop_objects_disc_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(pop_objects_disc_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(pop_objects_disc_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME pop_objects_disc_tests COMMAND pop_objects_disc_tests)
    set_tests_properties(pop_objects_disc_tests PROPERTIES
        TIMEOUT 300 LABELS "private" SKIP_RETURN_CODE 77)

    add_executable(mission_checkpoint_disc_tests
        native/tests/mission_checkpoint_disc_tests.cpp
    )
    target_include_directories(mission_checkpoint_disc_tests PRIVATE
        native/apps/openomega
    )
    target_link_libraries(mission_checkpoint_disc_tests PRIVATE
        omega_content
        omega_core
        omega_frontend_presentation
        omega_gameplay
        omega_profiles
        omega_persistence
        omega_retail_formats
    )
    target_compile_features(mission_checkpoint_disc_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(mission_checkpoint_disc_tests PRIVATE
            /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8)
    else()
        target_compile_options(mission_checkpoint_disc_tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME mission_checkpoint_disc_tests COMMAND mission_checkpoint_disc_tests)
    set_tests_properties(mission_checkpoint_disc_tests PROPERTIES
        TIMEOUT 300 LABELS "private" SKIP_RETURN_CODE 77)

    add_executable(omega_front_end_screen_survey_tests
        native/apps/omega_tool/front_end_screen_survey_report.cpp
        native/tests/front_end_screen_survey_tests.cpp
    )
    target_include_directories(omega_front_end_screen_survey_tests PRIVATE
        native/apps/omega_tool
    )
    target_link_libraries(omega_front_end_screen_survey_tests PRIVATE
        omega_content
    )
    target_compile_features(omega_front_end_screen_survey_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_front_end_screen_survey_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_front_end_screen_survey_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_front_end_screen_survey_tests
        COMMAND omega_front_end_screen_survey_tests)
    set_tests_properties(omega_front_end_screen_survey_tests PROPERTIES TIMEOUT 20)

    add_test(NAME omega_tool_front_end_screen_survey_process
        COMMAND "${CMAKE_COMMAND}"
            "-DOMEGA_TOOL_EXECUTABLE=$<TARGET_FILE:omega_tool>"
            "-DOMEGA_SURVEY_PRIVATE_ROOT=${CMAKE_CURRENT_BINARY_DIR}/owner-private-sentinel-front-end-screen-survey-root"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/omega_tool_front_end_screen_survey_process.cmake"
    )
    set_tests_properties(omega_tool_front_end_screen_survey_process PROPERTIES
        TIMEOUT 5
        LABELS "integration"
    )

    add_test(NAME omega_tool_asset_recon_process_contract
        COMMAND "${CMAKE_COMMAND}"
            "-DOMEGA_TOOL_EXECUTABLE=$<TARGET_FILE:omega_tool>"
            "-DOMEGA_TEST_WORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/omega-tool-asset-recon-process-contract"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/omega_tool_asset_recon_process_contract.cmake"
    )
    set_tests_properties(omega_tool_asset_recon_process_contract PROPERTIES
        TIMEOUT 60
        LABELS "integration"
    )

    add_test(NAME omega_assetc_process_contract
        COMMAND "${CMAKE_COMMAND}"
            "-DOMEGA_ASSETC_EXECUTABLE=$<TARGET_FILE:omega_assetc>"
            "-DOMEGA_TEST_WORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/omega-assetc-process-contract"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/omega_assetc_process_contract.cmake"
    )
    set_tests_properties(omega_assetc_process_contract PROPERTIES
        TIMEOUT 45
        LABELS "integration"
    )

    if(OMEGA_RUN_GPU_SMOKE_TEST)
        add_test(NAME omega_sdk6_cook_and_boot_contract
            COMMAND "${CMAKE_COMMAND}"
                "-DOMEGA_ASSETC_EXECUTABLE=$<TARGET_FILE:omega_assetc>"
                "-DOMEGA_TRAINING_SCENE=${CMAKE_CURRENT_SOURCE_DIR}/samples/sdk6/training_courtyard.ooscene"
                "-DOMEGA_DOCKYARD_SCENE=${CMAKE_CURRENT_SOURCE_DIR}/samples/sdk6/dockyard_infiltration.ooscene"
                "-DOMEGA_TEST_WORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/omega-sdk6-cook-and-boot-contract"
                "-DOMEGA_BOOT_OPENOMEGA=ON"
                "-DOPENOMEGA_EXECUTABLE=$<TARGET_FILE:openomega>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/omega_sdk6_cook_and_boot_contract.cmake"
        )
    else()
        add_test(NAME omega_sdk6_cook_and_boot_contract
            COMMAND "${CMAKE_COMMAND}"
                "-DOMEGA_ASSETC_EXECUTABLE=$<TARGET_FILE:omega_assetc>"
                "-DOMEGA_TRAINING_SCENE=${CMAKE_CURRENT_SOURCE_DIR}/samples/sdk6/training_courtyard.ooscene"
                "-DOMEGA_DOCKYARD_SCENE=${CMAKE_CURRENT_SOURCE_DIR}/samples/sdk6/dockyard_infiltration.ooscene"
                "-DOMEGA_TEST_WORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/omega-sdk6-cook-and-boot-contract"
                "-DOMEGA_BOOT_OPENOMEGA=OFF"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/omega_sdk6_cook_and_boot_contract.cmake"
        )
    endif()
    set_tests_properties(omega_sdk6_cook_and_boot_contract PROPERTIES
        TIMEOUT 30
        LABELS "integration"
        RUN_SERIAL TRUE
    )

    add_test(NAME omega_mp_node_process_contract
        COMMAND "${CMAKE_COMMAND}"
            "-DOMEGA_MP_NODE_EXECUTABLE=$<TARGET_FILE:omega_mp_node>"
            "-DOMEGA_TEST_WORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/omega-mp-node-process-contract"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/omega_mp_node_process_contract.cmake"
    )
    set_tests_properties(omega_mp_node_process_contract PROPERTIES
        TIMEOUT 20
        LABELS "integration"
    )

    add_executable(omega_frontend_presentation_tests
        native/tests/frontend_presentation_tests.cpp
    )
    target_link_libraries(omega_frontend_presentation_tests PRIVATE
        omega_frontend_presentation
        omega_content
    )
    target_compile_features(omega_frontend_presentation_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_frontend_presentation_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_frontend_presentation_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_frontend_presentation_tests
        COMMAND omega_frontend_presentation_tests)
    set_tests_properties(omega_frontend_presentation_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_retail_front_end_frame_tests
        native/tests/retail_front_end_frame_tests.cpp
    )
    target_link_libraries(omega_retail_front_end_frame_tests PRIVATE
        omega_frontend_presentation
        omega_content
    )
    target_compile_features(omega_retail_front_end_frame_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_retail_front_end_frame_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_retail_front_end_frame_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    # Each group rasterizes full frames. Bound the groups separately so a
    # Debug build can run every pixel comparison with the same timeout.
    add_test(NAME omega_retail_front_end_frame_tests
        COMMAND omega_retail_front_end_frame_tests --frames)
    add_test(NAME omega_retail_front_end_backdrop_tests
        COMMAND omega_retail_front_end_frame_tests --backdrops)
    add_test(NAME omega_retail_front_end_pc_label_tests
        COMMAND omega_retail_front_end_frame_tests --pc-labels)
    set_tests_properties(omega_retail_front_end_frame_tests
        omega_retail_front_end_backdrop_tests omega_retail_front_end_pc_label_tests
        PROPERTIES TIMEOUT 30)

    add_executable(omega_ps2_to_pc_text_adapter_tests
        native/tests/ps2_to_pc_text_adapter_tests.cpp
    )
    target_link_libraries(omega_ps2_to_pc_text_adapter_tests PRIVATE
        omega_frontend_presentation
    )
    target_compile_features(omega_ps2_to_pc_text_adapter_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_ps2_to_pc_text_adapter_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_ps2_to_pc_text_adapter_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_ps2_to_pc_text_adapter_tests COMMAND omega_ps2_to_pc_text_adapter_tests)
    set_tests_properties(omega_ps2_to_pc_text_adapter_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_retail_presentation_requirements_tests
        native/tests/retail_presentation_requirements_tests.cpp
    )
    target_link_libraries(omega_retail_presentation_requirements_tests PRIVATE
        omega_frontend_presentation
        omega_content
    )
    target_compile_features(omega_retail_presentation_requirements_tests
        PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_retail_presentation_requirements_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_retail_presentation_requirements_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_retail_presentation_requirements_tests
        COMMAND omega_retail_presentation_requirements_tests)
    set_tests_properties(omega_retail_presentation_requirements_tests
        PROPERTIES TIMEOUT 10)

    add_executable(omega_frontend_timeline_tests
        native/tests/frontend_timeline_tests.cpp
    )
    target_link_libraries(omega_frontend_timeline_tests PRIVATE
        omega_frontend_presentation
    )
    target_compile_features(omega_frontend_timeline_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_frontend_timeline_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_frontend_timeline_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_frontend_timeline_tests
        COMMAND omega_frontend_timeline_tests)
    set_tests_properties(omega_frontend_timeline_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_frontend_texture_sampler_tests
        native/tests/frontend_texture_sampler_tests.cpp
    )
    target_link_libraries(omega_frontend_texture_sampler_tests PRIVATE
        omega_frontend_presentation
        omega_content
    )
    target_compile_features(omega_frontend_texture_sampler_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_frontend_texture_sampler_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_frontend_texture_sampler_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_frontend_texture_sampler_tests
        COMMAND omega_frontend_texture_sampler_tests)
    set_tests_properties(omega_frontend_texture_sampler_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_frontend_triangle_kernel_tests
        native/tests/screen_space_triangle_kernel_tests.cpp
    )
    target_link_libraries(omega_frontend_triangle_kernel_tests PRIVATE
        omega_frontend_triangle_kernel
    )
    target_compile_features(omega_frontend_triangle_kernel_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_frontend_triangle_kernel_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_frontend_triangle_kernel_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_frontend_triangle_kernel_tests
        COMMAND omega_frontend_triangle_kernel_tests)
    set_tests_properties(omega_frontend_triangle_kernel_tests PROPERTIES TIMEOUT 10)

    add_executable(omega_frontend_cpu_raster_tests
        native/tests/frontend_cpu_raster_tests.cpp
    )
    target_link_libraries(omega_frontend_cpu_raster_tests PRIVATE
        omega_frontend_presentation
        omega_content
    )
    target_compile_features(omega_frontend_cpu_raster_tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(omega_frontend_cpu_raster_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_frontend_cpu_raster_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_frontend_cpu_raster_tests
        COMMAND omega_frontend_cpu_raster_tests)
    set_tests_properties(omega_frontend_cpu_raster_tests PROPERTIES TIMEOUT 20)

    add_executable(omega_lpd_envelope_decoder_tests
        native/tests/lpd_envelope_decoder_tests.cpp
    )
    target_link_libraries(omega_lpd_envelope_decoder_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_lpd_envelope_decoder_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_lpd_envelope_decoder_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_lpd_envelope_decoder_tests COMMAND omega_lpd_envelope_decoder_tests)
    set_tests_properties(omega_lpd_envelope_decoder_tests PROPERTIES TIMEOUT 5)

    add_executable(omega_so_module_descriptor_tests
        native/tests/so_module_descriptor_tests.cpp
    )
    target_link_libraries(omega_so_module_descriptor_tests PRIVATE omega_retail_formats)
    if(MSVC)
        target_compile_options(omega_so_module_descriptor_tests PRIVATE
            /W4
            /WX
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /utf-8
        )
    else()
        target_compile_options(omega_so_module_descriptor_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wno-missing-field-initializers
        )
    endif()
    add_test(NAME omega_so_module_descriptor_tests COMMAND omega_so_module_descriptor_tests)
    set_tests_properties(omega_so_module_descriptor_tests PROPERTIES TIMEOUT 5)

    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    add_test(NAME omega_tool_rejects_empty_hog_tree
        COMMAND omega_tool hog-verify-tree "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    add_test(NAME omega_tool_rejects_empty_nested_hog_tree
        COMMAND omega_tool hog-verify-nested-tree "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    add_test(NAME omega_tool_rejects_empty_pop_tree
        COMMAND omega_tool pop-verify-tree "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    add_test(NAME omega_tool_corpus_bounds_process_contract
        COMMAND "${CMAKE_COMMAND}"
            "-DOMEGA_TOOL_EXECUTABLE=$<TARGET_FILE:omega_tool>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/omega_tool_corpus_bounds_process_contract.cmake")
    add_test(NAME omega_tool_rejects_empty_pop_post_terrain_hypotheses_tree
        COMMAND omega_tool pop-post-terrain-hypotheses-verify-tree
            "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    add_test(NAME omega_tool_rejects_empty_level_manifest_tree
        COMMAND omega_tool level-manifest-verify-tree "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    add_test(NAME omega_tool_rejects_empty_level_spatial_tree
        COMMAND omega_tool level-spatial-verify-tree "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    add_test(NAME omega_tool_rejects_empty_level_material_catalogs_tree
        COMMAND omega_tool level-material-catalogs-verify-tree
            "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    add_test(NAME omega_tool_rejects_empty_level_texture_store_tree
        COMMAND omega_tool level-texture-store-verify-tree
            "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    add_test(NAME omega_tool_rejects_empty_asset_service_tree
        COMMAND omega_tool asset-service-verify-tree
            "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    add_test(NAME omega_tool_empty_level_material_catalogs_signature
        COMMAND omega_tool level-material-catalogs-verify-tree
            "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    add_test(NAME omega_tool_rejects_empty_asset_metadata_tree
        COMMAND omega_tool asset-metadata-verify-tree "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    add_test(NAME omega_tool_rejects_empty_frontend_envelope_coverage_tree
        COMMAND omega_tool frontend-envelope-coverage-verify-tree
            "${CMAKE_CURRENT_BINARY_DIR}/empty-corpus")
    set_tests_properties(
        omega_tool_rejects_empty_hog_tree
        omega_tool_rejects_empty_nested_hog_tree
        omega_tool_rejects_empty_pop_tree
        omega_tool_rejects_empty_pop_post_terrain_hypotheses_tree
        omega_tool_rejects_empty_level_manifest_tree
        omega_tool_rejects_empty_level_spatial_tree
        omega_tool_rejects_empty_level_material_catalogs_tree
        omega_tool_rejects_empty_level_texture_store_tree
        omega_tool_rejects_empty_asset_service_tree
        omega_tool_rejects_empty_asset_metadata_tree
        omega_tool_rejects_empty_frontend_envelope_coverage_tree
        PROPERTIES
            WILL_FAIL TRUE
            TIMEOUT 10
    )
    set_tests_properties(omega_tool_corpus_bounds_process_contract PROPERTIES TIMEOUT 30)
    set_tests_properties(
        omega_tool_empty_level_material_catalogs_signature
        PROPERTIES
            PASS_REGULAR_EXPRESSION "\"catalogs\":0"
            TIMEOUT 10
    )
endif()

if(OMEGA_WINDOWS_PORTABLE_PACKAGE_ENABLED)
    if(NOT IS_ABSOLUTE "${CMAKE_LINKER}" OR NOT EXISTS "${CMAKE_LINKER}")
        message(FATAL_ERROR
            "OpenOmega Windows portable packaging requires an absolute existing MSVC linker"
        )
    endif()
    get_filename_component(OMEGA_MSVC_TOOL_DIRECTORY "${CMAKE_LINKER}" DIRECTORY)
    unset(OMEGA_WINDOWS_DEPENDENCY_DUMP_TOOL CACHE)
    unset(OMEGA_WINDOWS_DEPENDENCY_DUMP_TOOL)
    find_program(OMEGA_WINDOWS_DEPENDENCY_DUMP_TOOL
        NAMES dumpbin.exe
        PATHS "${OMEGA_MSVC_TOOL_DIRECTORY}"
        NO_DEFAULT_PATH
        NO_CACHE
    )
    if(OMEGA_WINDOWS_DEPENDENCY_DUMP_TOOL)
        set(OMEGA_WINDOWS_DEPENDENCY_DUMP_MODE "DUMPBIN")
    else()
        set(OMEGA_WINDOWS_DEPENDENCY_DUMP_TOOL "${CMAKE_LINKER}")
        set(OMEGA_WINDOWS_DEPENDENCY_DUMP_MODE "LINKER")
    endif()
    if(NOT IS_ABSOLUTE "${OMEGA_WINDOWS_DEPENDENCY_DUMP_TOOL}" OR
       NOT EXISTS "${OMEGA_WINDOWS_DEPENDENCY_DUMP_TOOL}")
        message(FATAL_ERROR
            "OpenOmega Windows portable packaging requires an absolute PE dependency dump tool"
        )
    endif()
    unset(OMEGA_WINDOWS_POWERSHELL CACHE)
    unset(OMEGA_WINDOWS_POWERSHELL)
    find_program(OMEGA_WINDOWS_POWERSHELL
        NAMES pwsh.exe powershell.exe
        REQUIRED
        NO_CACHE
    )
    if(NOT IS_ABSOLUTE "${OMEGA_WINDOWS_POWERSHELL}" OR
       NOT EXISTS "${OMEGA_WINDOWS_POWERSHELL}")
        message(FATAL_ERROR
            "OpenOmega Windows portable packaging requires an absolute PowerShell host"
        )
    endif()
    if(NOT IS_ABSOLUTE "$ENV{ComSpec}" OR NOT EXISTS "$ENV{ComSpec}")
        message(FATAL_ERROR
            "OpenOmega Windows portable packaging requires an absolute Windows command processor"
        )
    endif()

    if(BUILD_TESTING)
        add_test(NAME openomega_windows_portable_package_contract
            COMMAND "${CMAKE_COMMAND}"
                "-DOPENOMEGA_PACKAGE_CONTRACT_MODE=DRIVER"
                "-DOPENOMEGA_CPACK_COMMAND=${CMAKE_CPACK_COMMAND}"
                "-DOPENOMEGA_CPACK_CONFIG=${CMAKE_BINARY_DIR}/CPackConfig.cmake"
                "-DOPENOMEGA_BUILD_DIRECTORY=${CMAKE_BINARY_DIR}"
                "-DOPENOMEGA_SOURCE_DIRECTORY=${CMAKE_SOURCE_DIR}"
                "-DOPENOMEGA_PACKAGE_DIRECTORY=${CMAKE_BINARY_DIR}/package"
                "-DOPENOMEGA_PACKAGE_STAGE_DIRECTORY=${CMAKE_BINARY_DIR}/package-contract/stage"
                "-DOPENOMEGA_PACKAGE_EXTRACT_DIRECTORY=${CMAKE_BINARY_DIR}/package-contract/extract"
                "-DOPENOMEGA_PACKAGE_UNRELATED_DIRECTORY=${CMAKE_BINARY_DIR}/package-contract/unrelated"
                "-DOPENOMEGA_PACKAGE_PROFILE_DIRECTORY=${CMAKE_BINARY_DIR}/package-contract/profile"
                "-DOPENOMEGA_PACKAGE_CONFIRMED_PROFILE_DIRECTORY=${CMAKE_BINARY_DIR}/package-contract/confirmed-profile"
                "-DOPENOMEGA_NATIVE_PERSISTENCE_FIXTURE_WRITER=$<TARGET_FILE:omega_native_persistence_fixture_writer>"
                "-DOPENOMEGA_PACKAGE_BASENAME=${OMEGA_WINDOWS_PORTABLE_PACKAGE_ROOT}"
                "-DOPENOMEGA_CONFIGURED_ARCHITECTURE=${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}"
                "-DOPENOMEGA_DUMP_TOOL=${OMEGA_WINDOWS_DEPENDENCY_DUMP_TOOL}"
                "-DOPENOMEGA_DUMP_TOOL_MODE=${OMEGA_WINDOWS_DEPENDENCY_DUMP_MODE}"
                "-DOPENOMEGA_COMSPEC=$ENV{ComSpec}"
                "-DOPENOMEGA_POWERSHELL=${OMEGA_WINDOWS_POWERSHELL}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/openomega_windows_package_contract.cmake"
            CONFIGURATIONS Release
        )
        set_tests_properties(openomega_windows_portable_package_contract PROPERTIES
            LABELS "integration;package"
            RUN_SERIAL TRUE
            # The package driver has a 600-second weighted sequential subprocess maximum,
            # including the three P-13 isolated accessibility and input-profile cases.
            # 630 seconds preserves 30 seconds of headroom for bounded file checks while
            # remaining well below the 30-minute Windows package-job watchdog.
            TIMEOUT 630
        )
    endif()

    set(CPACK_GENERATOR "ZIP")
    set(CPACK_PACKAGE_NAME "OpenOmega")
    set(CPACK_PACKAGE_VENDOR "OpenOmega clean-room project")
    set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
    set(CPACK_PACKAGE_FILE_NAME "${OMEGA_WINDOWS_PORTABLE_PACKAGE_ROOT}")
    set(CPACK_PACKAGE_CHECKSUM "SHA256")
    set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
    set(CPACK_PACKAGE_DIRECTORY "${CMAKE_BINARY_DIR}/package")
    set(CPACK_PROJECT_CONFIG_FILE
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/openomega_windows_package_contract.cmake"
    )
    set(CPACK_OPENOMEGA_PROJECT_CONFIG_MODE ON)
    include(CPack)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/OmegaVisualStudio.cmake")
omega_configure_product_outputs()
omega_configure_visual_studio()
