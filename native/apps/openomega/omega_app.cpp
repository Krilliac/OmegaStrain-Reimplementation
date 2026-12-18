#include "omega_app.h"
#include "diagnostic_actor_marker.h"
#include "inspection_bookmark.h"
#include "level_details_view.h"
#include "mounted_ground.h"
#include "mounted_start.h"
#include "mounted_cutout.h"
#include "opening_movie_player.h"
#include "opening_movie_safety.h"
#include "pc_controls_view.h"
#include "run_replay_session.h"
#include "sandbox_start_view.h"
#include "screenshot_capture.h"

#include "omega/content/level_render_bridge.h"
#include "omega/content/retail_level_table.h"
#include "omega/gameplay/debug_locomotion.h"
#include "omega/debug/subsystem_entry_break.h"
#include "omega/frontend_presentation/retail_front_end_frame.h"
#include "omega/retail/pop_game_objects_decoder.h"
#include "omega/runtime/diagnostic_actor_scene.h"
#include "omega/runtime/level_texture_topology_preview.h"
#include "omega/runtime/runtime_config_discovery.h"
#include "omega/runtime/scene_transform.h"
#include "omega/runtime/spatial_diagnostic_scene.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <limits>
#include <memory>
#include <new>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace omega::app
{
namespace
{
struct PanelPoint { double x, y; };

// Invert the same half-open, aspect-preserving blit used for publication.
// Drawable pixel extents also cover high-DPI and resized windows.
[[nodiscard]] std::optional<PanelPoint> MapPanelPointer(
    const PreviewPointerSample& pointer, const std::uint32_t width,
    const std::uint32_t height) noexcept
{
    const auto plan = runtime::PlanTextureBlit(
        {0U, 0U, width, height},
        {0U, 0U, runtime::kNormalizedRenderExtent, runtime::kNormalizedRenderExtent},
        runtime::RenderTextureFitMode::Contain, pointer.width_pixels, pointer.height_pixels);
    if (!plan)
        return std::nullopt;
    const auto& area = plan->destination;
    const double x = static_cast<double>(pointer.position.x) *
        pointer.width_pixels / runtime::kNormalizedInputExtent;
    const double y = static_cast<double>(pointer.position.y) *
        pointer.height_pixels / runtime::kNormalizedInputExtent;
    if (x < area.left || x >= area.right || y < area.top || y >= area.bottom)
        return std::nullopt;
    return PanelPoint{(x - area.left) * width / (area.right - area.left),
        (y - area.top) * height / (area.bottom - area.top)};
}

// Fixed, identity-free warnings for explicit decoded-preview actions. They echo
// no owner path, member, widget, requested spelling, or decoder detail.
constexpr std::string_view kRetailScreenChangeFailedWarning =
    "retail front-end screen change failed; keeping the current screen";
constexpr std::string_view kRetailStartScreenOverrideUnavailableWarning =
    "retail front-end start-screen override unavailable; composing the Title";
// Refill when the 4,096-frame ring has at least this much space. The queued lead therefore stays
// between roughly 53 and 85 ms at 48 kHz during steady playback.
constexpr std::uint64_t kOpeningMovieAudioRefillFrames = 1'536U;
static_assert(kOpeningMovieAudioRefillFrames <=
              SdlAudioService::kOpeningMovieQueueCapacityFrames);
static_assert(kOpeningMovieAudioClockRateHz ==
              static_cast<std::uint64_t>(SdlAudioService::kSampleRate));
constexpr profiles::ProfileId kFirstProfileId = profiles::ProfileId::FromBytes(
    std::array<std::uint8_t, 16U>{0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                   0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U});
constexpr profiles::CharacterId kFirstCharacterId =
    profiles::CharacterId::FromBytes(
        std::array<std::uint8_t, 16U>{0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                      0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U});
constexpr std::array<std::byte, 4U> kDiagnosticActorMarkerRgba8{
    std::byte{255U}, std::byte{64U}, std::byte{224U}, std::byte{255U}};
constexpr runtime::RenderMeshColorRgba8 kDiagnosticActorMeshColor{
    .red = 255U,
    .green = 64U,
    .blue = 224U,
    .alpha = 255U,
};
constexpr runtime::RenderMeshColorRgba8 kSandboxFloorMeshColor{
    .red = 72U,
    .green = 112U,
    .blue = 148U,
    .alpha = 255U,
};
constexpr runtime::RenderMeshColorRgba8 kSandboxCoverMeshColor{
    .red = 124U,
    .green = 136U,
    .blue = 152U,
    .alpha = 255U,
};
constexpr runtime::RenderMeshColorRgba8 kSandboxLevelMeshColor{
    .red = 112U,
    .green = 204U,
    .blue = 240U,
    .alpha = 255U,
};
constexpr runtime::RenderMeshColorRgba8 kSandboxPlayerMeshColor{
    .red = 64U,
    .green = 232U,
    .blue = 255U,
    .alpha = 255U,
};
constexpr runtime::RenderMeshColorRgba8 kSandboxNpcPatrolColor{
    .red = 240U,
    .green = 184U,
    .blue = 48U,
    .alpha = 255U,
};
constexpr runtime::RenderMeshColorRgba8 kSandboxNpcAlertedColor{
    .red = 244U,
    .green = 64U,
    .blue = 48U,
    .alpha = 255U,
};
constexpr runtime::RenderMeshColorRgba8 kSandboxNpcNeutralizedColor{
    .red = 96U,
    .green = 96U,
    .blue = 108U,
    .alpha = 255U,
};
constexpr runtime::RenderMeshColorRgba8 kSandboxTriggerMeshColor{
    .red = 56U,
    .green = 232U,
    .blue = 128U,
    .alpha = 255U,
};
constexpr runtime::RenderMeshColorRgba8 kSandboxProjectileMeshColor{
    .red = 255U,
    .green = 192U,
    .blue = 48U,
    .alpha = 255U,
};
constexpr runtime::RenderMeshColorRgba8 kSandboxTracerHitColor{
    .red = 255U,
    .green = 212U,
    .blue = 72U,
    .alpha = 255U,
};
constexpr runtime::RenderMeshColorRgba8 kSandboxTracerMissColor{
    .red = 196U,
    .green = 244U,
    .blue = 255U,
    .alpha = 255U,
};
constexpr runtime::RenderMeshColorRgba8 kSandboxRemotePeerMeshColor{
    .red = 48U,
    .green = 224U,
    .blue = 128U,
    .alpha = 255U,
};

// Subtle tactical dark-navy atmospheric clear color (~(0.04, 0.06, 0.10, 1.0))
// for developer 3D modes (--3d-sandbox and --canonical-level-view).
constexpr runtime::RenderClearColorRgba8 kTactical3DClearColor{
    .red = 10U,
    .green = 15U,
    .blue = 26U,
    .alpha = 255U,
};

// Project-authored developer diagnostic mission DAG for --3d-sandbox. Asserts no
// retail objective schema, placement, or script-host semantics.
constexpr std::uint32_t kSandboxReachZoneObjectiveId = 1U;
constexpr std::uint32_t kSandboxEliminateGroupObjectiveId = 2U;
constexpr std::uint32_t kSandboxOptionalBonusObjectiveId = 3U;
constexpr std::uint32_t kSandboxPrimaryZoneId = 1U;
constexpr std::uint32_t kSandboxEnemyGroupId = 1U;
constexpr std::uint32_t kSandboxBonusId = 100U;
constexpr std::uint32_t kSandboxNeutralizeBonusId = 101U;
constexpr std::uint32_t kSandboxMissionTotalPhases = 2U;
constexpr std::uint32_t kSandboxMissionRequiredCount = 2U;

[[nodiscard]] gameplay::MissionGraphDefinition BuildSandboxMissionGraphDefinition() noexcept
{
    gameplay::MissionGraphDefinition def{};
    static_cast<void>(def.AddNode(gameplay::MissionObjectiveNode{
        .id = kSandboxReachZoneObjectiveId,
        .kind = gameplay::MissionObjectiveKind::ReachZone,
        .target_id = kSandboxPrimaryZoneId,
        .prerequisite_ids = {},
        .prerequisite_count = 0U,
        .required = true,
        .time_limit_seconds = 0.0F,
        .checkpoint_bit = std::uint8_t{0U},
    }));
    static_cast<void>(def.AddNode(gameplay::MissionObjectiveNode{
        .id = kSandboxEliminateGroupObjectiveId,
        .kind = gameplay::MissionObjectiveKind::EliminateGroup,
        .target_id = kSandboxEnemyGroupId,
        .prerequisite_ids = {kSandboxReachZoneObjectiveId, 0U, 0U, 0U},
        .prerequisite_count = 1U,
        .required = true,
        .time_limit_seconds = 0.0F,
        .checkpoint_bit = std::uint8_t{1U},
    }));
    static_cast<void>(def.AddNode(gameplay::MissionObjectiveNode{
        .id = kSandboxOptionalBonusObjectiveId,
        .kind = gameplay::MissionObjectiveKind::OptionalBonus,
        .target_id = kSandboxBonusId,
        .prerequisite_ids = {},
        .prerequisite_count = 0U,
        .required = false,
        .time_limit_seconds = 0.0F,
        .checkpoint_bit = std::uint8_t{2U},
    }));
    return def;
}

[[nodiscard]] std::uint32_t SandboxMissionDisplayPhase(
    const gameplay::MissionGraphRuntime& graph,
    const std::uint32_t total_phases,
    const std::array<std::uint32_t, gameplay::kMaxMissionObjectives>& node_phases,
    const std::array<bool, gameplay::kMaxMissionObjectives>& node_required) noexcept
{
    const std::uint32_t safe_total = std::max<std::uint32_t>(1U, total_phases);
    if (graph.Outcome() == gameplay::MissionOutcome::Succeeded)
        return safe_total;
    const std::uint32_t active_mask = graph.ActiveMask();
    const std::size_t count = std::min(graph.NodeCount(), gameplay::kMaxMissionObjectives);
    std::uint32_t best_phase = 0U;
    for (std::size_t i = 0U; i < count; ++i)
    {
        if (node_required[i] && ((active_mask & (std::uint32_t{1U} << i)) != 0U))
            best_phase = std::max(best_phase, node_phases[i]);
    }
    if (best_phase == 0U)
    {
        best_phase = static_cast<std::uint32_t>(graph.CompletedRequiredCount()) + 1U;
    }
    return std::clamp<std::uint32_t>(best_phase, 1U, safe_total);
}

constexpr float kSandboxCoverSnapMaxDistance = 5.0F;

void AppendCoverBoxSegments(
    std::vector<gameplay::CoverSegment>& out,
    std::uint32_t& next_segment_id,
    const asset::Float3IR& min_p,
    const asset::Float3IR& max_p,
    const gameplay::CoverHeight height)
{
    if (!std::isfinite(min_p.x) || !std::isfinite(min_p.y) || !std::isfinite(min_p.z) ||
        !std::isfinite(max_p.x) || !std::isfinite(max_p.y) || !std::isfinite(max_p.z) ||
        !(max_p.x > min_p.x) || !(max_p.y > min_p.y))
    {
        return;
    }
    const float base_z = min_p.z;
    // South (-Y), North (+Y), West (-X), East (+X) horizontal faces at base_z.
    out.push_back(gameplay::CoverSegment{
        .id = next_segment_id++,
        .start = {.x = min_p.x, .y = min_p.y, .z = base_z},
        .end = {.x = max_p.x, .y = min_p.y, .z = base_z},
        .outward_normal = {.x = 0.0F, .y = -1.0F, .z = 0.0F},
        .height = height,
    });
    out.push_back(gameplay::CoverSegment{
        .id = next_segment_id++,
        .start = {.x = min_p.x, .y = max_p.y, .z = base_z},
        .end = {.x = max_p.x, .y = max_p.y, .z = base_z},
        .outward_normal = {.x = 0.0F, .y = 1.0F, .z = 0.0F},
        .height = height,
    });
    out.push_back(gameplay::CoverSegment{
        .id = next_segment_id++,
        .start = {.x = min_p.x, .y = min_p.y, .z = base_z},
        .end = {.x = min_p.x, .y = max_p.y, .z = base_z},
        .outward_normal = {.x = -1.0F, .y = 0.0F, .z = 0.0F},
        .height = height,
    });
    out.push_back(gameplay::CoverSegment{
        .id = next_segment_id++,
        .start = {.x = max_p.x, .y = min_p.y, .z = base_z},
        .end = {.x = max_p.x, .y = max_p.y, .z = base_z},
        .outward_normal = {.x = 1.0F, .y = 0.0F, .z = 0.0F},
        .height = height,
    });
}

[[nodiscard]] asset::Float3IR SnapSandboxPositionToWalkableFloor(
    const gameplay::SpatialBvh& bvh,
    const asset::Float3IR& raw_pos,
    const float actor_radius) noexcept
{
    if (!bvh.empty() && std::isfinite(raw_pos.x) && std::isfinite(raw_pos.y) &&
        std::isfinite(raw_pos.z))
    {
        const asset::Float3IR ray_origin{
            .x = raw_pos.x,
            .y = raw_pos.y,
            .z = raw_pos.z + 2.0F,
        };
        const asset::Float3IR ray_down{.x = 0.0F, .y = 0.0F, .z = -1.0F};
        if (const auto hit = bvh.Raycast(ray_origin, ray_down, 16.0F))
        {
            if (hit->normal.z > 0.5F && std::isfinite(hit->distance))
            {
                const float floor_z = ray_origin.z - hit->distance;
                return asset::Float3IR{
                    .x = raw_pos.x,
                    .y = raw_pos.y,
                    .z = floor_z + actor_radius + 0.05F,
                };
            }
        }
    }
    return asset::Float3IR{
        .x = raw_pos.x,
        .y = raw_pos.y,
        .z = raw_pos.z + actor_radius + 0.05F,
    };
}

[[nodiscard]] std::optional<gameplay::MissionGraphRuntime>
BuildSandboxMissionGraphFromManifest(
    const asset::CookedSceneManifestIR& manifest,
    std::uint32_t& out_total_phases,
    std::array<std::uint32_t, gameplay::kMaxMissionObjectives>& out_phases,
    std::array<bool, gameplay::kMaxMissionObjectives>& out_required,
    std::array<std::uint32_t, gameplay::kMaxMissionObjectives>& out_trigger_zone_ids,
    std::uint32_t& out_optional_id,
    gameplay::MissionGraphDefinition& out_definition) noexcept
{
    if (manifest.objectives.empty() ||
        manifest.objectives.size() > gameplay::kMaxMissionObjectives)
    {
        return std::nullopt;
    }

    gameplay::MissionGraphDefinition def{};
    out_phases.fill(1U);
    out_required.fill(false);
    out_trigger_zone_ids.fill(0U);
    std::uint32_t max_phase = 1U;
    std::uint32_t optional_id = 0U;
    std::uint32_t next_trigger_target_id = 1U;
    const std::uint32_t trigger_cap = manifest.triggers.empty()
        ? 1U
        : static_cast<std::uint32_t>(
              std::min<std::size_t>(manifest.triggers.size(), 8U));

    for (std::size_t i = 0U; i < manifest.objectives.size(); ++i)
    {
        const asset::CookedSceneObjectiveIR& obj = manifest.objectives[i];
        const std::uint32_t numeric_id = static_cast<std::uint32_t>(i + 1U);
        gameplay::MissionObjectiveNode node{};
        node.id = numeric_id;
        node.required = obj.required;
        node.time_limit_seconds =
            (std::isfinite(obj.time_limit_seconds) && obj.time_limit_seconds > 0.0F)
                ? obj.time_limit_seconds
                : 0.0F;
        node.checkpoint_bit = static_cast<std::uint8_t>(i);

        switch (obj.kind)
        {
        case asset::CookedObjectiveKind::Reach:
            node.kind = obj.required ? gameplay::MissionObjectiveKind::ReachZone
                                     : gameplay::MissionObjectiveKind::OptionalBonus;
            node.target_id = std::min(next_trigger_target_id++, trigger_cap);
            out_trigger_zone_ids[i] = node.target_id;
            break;
        case asset::CookedObjectiveKind::Interact:
            node.kind = obj.required ? gameplay::MissionObjectiveKind::Interact
                                     : gameplay::MissionObjectiveKind::OptionalBonus;
            node.target_id = std::min(next_trigger_target_id++, trigger_cap);
            out_trigger_zone_ids[i] = node.target_id;
            break;
        case asset::CookedObjectiveKind::Neutralize:
            node.kind = obj.required ? gameplay::MissionObjectiveKind::EliminateGroup
                                     : gameplay::MissionObjectiveKind::OptionalBonus;
            node.target_id = obj.required ? kSandboxEnemyGroupId
                                          : kSandboxNeutralizeBonusId;
            break;
        case asset::CookedObjectiveKind::Survive:
            node.kind = gameplay::MissionObjectiveKind::SurviveTimer;
            node.target_id = numeric_id;
            if (!(node.time_limit_seconds > 0.0F))
                node.time_limit_seconds = 5.0F;
            break;
        }

        if (!obj.prerequisite_id.empty())
        {
            std::uint32_t prereq_numeric = 0U;
            for (std::size_t k = 0U; k < manifest.objectives.size(); ++k)
            {
                if (manifest.objectives[k].id == obj.prerequisite_id)
                {
                    prereq_numeric = static_cast<std::uint32_t>(k + 1U);
                    break;
                }
            }
            if (prereq_numeric == 0U)
                return std::nullopt;
            node.prerequisite_ids[0U] = prereq_numeric;
            node.prerequisite_count = 1U;
        }

        if (!def.AddNode(node))
            return std::nullopt;

        const std::uint32_t obj_phase = std::max<std::uint32_t>(1U, obj.phase);
        out_phases[i] = obj_phase;
        out_required[i] = obj.required;
        max_phase = std::max(max_phase, obj_phase);
        if (!obj.required && optional_id == 0U)
            optional_id = numeric_id;
    }

    auto created = gameplay::MissionGraphRuntime::Create(def);
    if (!created)
        return std::nullopt;
    out_total_phases = max_phase;
    out_optional_id = optional_id;
    out_definition = def;
    return std::move(*created);
}

[[nodiscard]] bool CompleteActiveMissionGraphNode(
    gameplay::MissionGraphRuntime& graph,
    const gameplay::MissionGraphDefinition& def,
    const std::size_t index,
    const std::uint32_t shared_mask) noexcept
{
    const std::size_t count = std::min(graph.NodeCount(), def.node_count);
    if (index >= count || count > gameplay::kMaxMissionObjectives)
        return false;
    const gameplay::MissionObjectiveNode& node = def.nodes[index];
    if (graph.StateOf(node.id) != gameplay::MissionObjectiveState::Active)
        return false;

    const auto has_other_active_same_target = [&]() noexcept -> bool {
        for (std::size_t j = 0U; j < count; ++j)
        {
            if (j == index)
                continue;
            const gameplay::MissionObjectiveNode& other = def.nodes[j];
            if (other.kind != node.kind || other.target_id != node.target_id)
                continue;
            if (graph.StateOf(other.id) != gameplay::MissionObjectiveState::Active)
                continue;
            const std::uint8_t other_bit =
                other.checkpoint_bit.value_or(static_cast<std::uint8_t>(j));
            if (other_bit >= 32U ||
                (shared_mask & (std::uint32_t{1U} << other_bit)) == 0U)
            {
                return true;
            }
        }
        return false;
    };

    if (node.kind != gameplay::MissionObjectiveKind::SurviveTimer &&
        !has_other_active_same_target())
    {
        std::size_t completed = 0U;
        switch (node.kind)
        {
        case gameplay::MissionObjectiveKind::ReachZone:
            completed = graph.NotifyZoneReached(node.target_id);
            break;
        case gameplay::MissionObjectiveKind::EliminateGroup:
            completed = graph.NotifyGroupEliminated(node.target_id);
            break;
        case gameplay::MissionObjectiveKind::Interact:
            completed = graph.NotifyInteracted(node.target_id);
            break;
        case gameplay::MissionObjectiveKind::OptionalBonus:
            completed = graph.NotifyOptionalBonusCompleted(node.target_id);
            break;
        case gameplay::MissionObjectiveKind::SurviveTimer:
            break;
        }
        if (completed > 0U)
            return true;
    }

    if (graph.Outcome() != gameplay::MissionOutcome::InProgress)
        return false;
    gameplay::MissionCheckpointSnapshot snap = graph.CaptureCheckpoint();
    const std::uint32_t node_bit =
        std::uint32_t{1U} << static_cast<std::uint32_t>(index);
    if ((snap.active_mask & node_bit) == 0U)
        return false;
    snap.active_mask &= ~node_bit;
    snap.completed_mask |= node_bit;
    if (node.checkpoint_bit.has_value() && *node.checkpoint_bit < 32U)
    {
        snap.checkpoint_mask |=
            std::uint32_t{1U} << static_cast<std::uint32_t>(*node.checkpoint_bit);
    }

    std::array<std::uint32_t, gameplay::kMaxMissionObjectives> prereq_masks{};
    std::array<std::uint32_t, gameplay::kMaxMissionObjectives> topo_depths{};
    std::uint32_t required_mask = 0U;
    for (std::size_t i = 0U; i < count; ++i)
    {
        if (def.nodes[i].required)
            required_mask |= (std::uint32_t{1U} << static_cast<std::uint32_t>(i));
        for (std::uint8_t p = 0U; p < def.nodes[i].prerequisite_count; ++p)
        {
            const std::uint32_t pid = def.nodes[i].prerequisite_ids[p];
            for (std::size_t k = 0U; k < count; ++k)
            {
                if (def.nodes[k].id == pid)
                {
                    prereq_masks[i] |=
                        (std::uint32_t{1U} << static_cast<std::uint32_t>(k));
                    break;
                }
            }
        }
    }
    for (std::size_t pass = 0U; pass < count; ++pass)
    {
        for (std::size_t i = 0U; i < count; ++i)
        {
            for (std::size_t k = 0U; k < count; ++k)
            {
                if ((prereq_masks[i] &
                        (std::uint32_t{1U} << static_cast<std::uint32_t>(k))) != 0U)
                {
                    topo_depths[i] = std::max(topo_depths[i], topo_depths[k] + 1U);
                }
            }
        }
    }

    for (std::size_t i = 0U; i < count; ++i)
    {
        const std::uint32_t bit =
            std::uint32_t{1U} << static_cast<std::uint32_t>(i);
        if ((snap.active_mask & bit) != 0U || (snap.completed_mask & bit) != 0U ||
            (snap.failed_mask & bit) != 0U)
        {
            continue;
        }
        if ((snap.completed_mask & prereq_masks[i]) == prereq_masks[i])
        {
            snap.active_mask |= bit;
            snap.node_elapsed_seconds[i] = 0.0;
        }
    }

    std::uint32_t phase = 0U;
    for (std::size_t i = 0U; i < count; ++i)
    {
        if ((snap.completed_mask &
                (std::uint32_t{1U} << static_cast<std::uint32_t>(i))) != 0U)
        {
            phase = std::max(phase, topo_depths[i] + 1U);
        }
    }
    snap.active_phase = phase;
    if ((snap.completed_mask & required_mask) == required_mask)
    {
        snap.outcome = gameplay::MissionOutcome::Succeeded;
        snap.failure_reason = gameplay::MissionFailureReason::None;
    }
    return graph.RestoreCheckpoint(snap).has_value();
}

[[nodiscard]] std::optional<std::filesystem::path> CaptureDefaultRuntimeConfigPath() noexcept
{
    try
    {
        runtime::RuntimeConfigSearchRoots roots;
        const runtime::RuntimeConfigPlatform platform =
            runtime::HostRuntimeConfigPlatform();
#if defined(_WIN32)
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
        const wchar_t* const local_app_data = _wgetenv(L"LOCALAPPDATA");
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
        if (local_app_data != nullptr && local_app_data[0] != L'\0')
            roots.local_app_data = std::filesystem::path(local_app_data);
#elif defined(__APPLE__)
        const char* const home = std::getenv("HOME");
        if (home != nullptr && home[0] != '\0')
            roots.home = std::filesystem::path(home);
#else
        const char* const xdg = std::getenv("XDG_CONFIG_HOME");
        if (xdg != nullptr && xdg[0] != '\0')
            roots.xdg_config_home = std::filesystem::path(xdg);
        const char* const home = std::getenv("HOME");
        if (home != nullptr && home[0] != '\0')
            roots.home = std::filesystem::path(home);
#endif
        const auto cfg_path = runtime::ResolveDefaultRuntimeConfigPath(platform, roots);
        if (!cfg_path || cfg_path->empty())
            return std::nullopt;
        return *cfg_path;
    }
    catch (...)
    {
        return std::nullopt;
    }
}

[[nodiscard]] std::optional<std::filesystem::path> CaptureDefaultInputProfilePath() noexcept
{
    try
    {
        const auto cfg_path = CaptureDefaultRuntimeConfigPath();
        if (!cfg_path || !cfg_path->has_parent_path())
            return std::nullopt;
        return cfg_path->parent_path() / "input_bindings.cfg";
    }
    catch (...)
    {
        return std::nullopt;
    }
}
constexpr double kSandboxTwoPi = 6.28318530717958647692;
constexpr float kSandboxFreeFlyPitchLimit = 1.55F;

[[nodiscard]] float SanitizeFiniteOrZero(const float value) noexcept
{
    return std::isfinite(value) ? value : 0.0F;
}

[[nodiscard]] float WrapSandboxRadians(const float angle) noexcept
{
    if (!std::isfinite(angle))
        return 0.0F;
    return static_cast<float>(
        std::remainder(static_cast<double>(angle), kSandboxTwoPi));
}

[[nodiscard]] asset::Matrix4x4IR MakeSandboxTranslationScale(
    const asset::Float3IR& position, const float sx, const float sy,
    const float sz) noexcept
{
    return asset::Matrix4x4IR{
        .row_major = {
            sx, 0.0F, 0.0F, position.x,
            0.0F, sy, 0.0F, position.y,
            0.0F, 0.0F, sz, position.z,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
}

// The diagnostic rig reaches and aims along local -Y. Rotate both horizontal
// axes so -Y follows (sin(yaw), cos(yaw), 0) without mirroring the skeleton.
[[nodiscard]] asset::Matrix4x4IR MakeSandboxYawScaleTransform(
    const asset::Float3IR& position, const float yaw_radians,
    const float scale_xy, const float scale_z) noexcept
{
    const float yaw = SanitizeFiniteOrZero(yaw_radians);
    const float c = std::cos(yaw);
    const float s = std::sin(yaw);
    return asset::Matrix4x4IR{
        .row_major = {
            -c * scale_xy, -s * scale_xy, 0.0F, position.x,
            s * scale_xy, -c * scale_xy, 0.0F, position.y,
            0.0F, 0.0F, scale_z, position.z,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
}

[[nodiscard]] float ResolveSandboxTriggerVisualPadZ(
    const gameplay::SpatialBvh& bvh,
    const asset::Float3IR& trigger_position,
    const float player_radius) noexcept
{
    constexpr float kPadCenterAboveFloor = 0.09F; // 0.08F half-height + 0.01F clearance
    const float fallback_z =
        SanitizeFiniteOrZero(trigger_position.z) -
        SanitizeFiniteOrZero(player_radius) + kPadCenterAboveFloor;
    if (bvh.empty() || !std::isfinite(trigger_position.x) ||
        !std::isfinite(trigger_position.y) || !std::isfinite(trigger_position.z))
    {
        return fallback_z;
    }
    const asset::Float3IR ray_origin{
        .x = trigger_position.x,
        .y = trigger_position.y,
        .z = trigger_position.z + 1.0F,
    };
    if (!std::isfinite(ray_origin.z))
        return fallback_z;
    const auto hit = bvh.Raycast(
        ray_origin, asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = -1.0F}, 8.0F);
    if (hit && std::isfinite(hit->distance) && hit->distance >= 0.0F)
    {
        const float hit_z = ray_origin.z - hit->distance;
        if (std::isfinite(hit_z))
            return std::min(trigger_position.z, hit_z + kPadCenterAboveFloor);
    }
    return fallback_z;
}

[[nodiscard]] asset::Matrix4x4IR MakeSandboxTriggerPadTransform(
    const asset::Float3IR& trigger_position,
    const float visual_floor_z,
    const float trigger_radius) noexcept
{
    const asset::Float3IR pad_position{
        .x = trigger_position.x,
        .y = trigger_position.y,
        .z = std::isfinite(visual_floor_z) ? visual_floor_z : trigger_position.z,
    };
    const float xy_scale = SanitizeFiniteOrZero(trigger_radius) * 0.5F;
    return MakeSandboxTranslationScale(pad_position, xy_scale, xy_scale, 1.0F);
}

// Orients and stretches the unit-centered sandbox projectile box ([-0.45, 0.45]^3)
// into a thin tracer beam spanning from `start` to `end` in world space.
[[nodiscard]] std::optional<asset::Matrix4x4IR> MakeSandboxTracerTransform(
    const asset::Float3IR& start, const asset::Float3IR& end) noexcept
{
    if (!std::isfinite(start.x) || !std::isfinite(start.y) || !std::isfinite(start.z) ||
        !std::isfinite(end.x) || !std::isfinite(end.y) || !std::isfinite(end.z))
    {
        return std::nullopt;
    }
    const double dx = static_cast<double>(end.x) - static_cast<double>(start.x);
    const double dy = static_cast<double>(end.y) - static_cast<double>(start.y);
    const double dz = static_cast<double>(end.z) - static_cast<double>(start.z);
    const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!std::isfinite(len) || !(len > 1e-3))
        return std::nullopt;

    const double ux = dx / len;
    const double uy = dy / len;
    const double uz = dz / len;

    // Pick a non-collinear reference axis to construct an orthonormal basis (u, v, w).
    const bool use_z_ref = std::fabs(uz) < 0.9;
    const double rx = use_z_ref ? 0.0 : 1.0;
    const double ry = 0.0;
    const double rz = use_z_ref ? 1.0 : 0.0;

    double vx = ry * uz - rz * uy;
    double vy = rz * ux - rx * uz;
    double vz = rx * uy - ry * ux;
    const double vlen = std::sqrt(vx * vx + vy * vy + vz * vz);
    if (!std::isfinite(vlen) || !(vlen > 1e-6))
        return std::nullopt;
    vx /= vlen;
    vy /= vlen;
    vz /= vlen;

    const double wx = uy * vz - uz * vy;
    const double wy = uz * vx - ux * vz;
    const double wz = ux * vy - uy * vx;

    // Projectile box half-extent is 0.45F -> scale_u = (len * 0.5) / 0.45 = len / 0.90.
    const double scale_u = len / 0.90;
    constexpr double kScalePerp = 0.075 / 0.45;
    const float mx = static_cast<float>(
        0.5 * (static_cast<double>(start.x) + static_cast<double>(end.x)));
    const float my = static_cast<float>(
        0.5 * (static_cast<double>(start.y) + static_cast<double>(end.y)));
    const float mz = static_cast<float>(
        0.5 * (static_cast<double>(start.z) + static_cast<double>(end.z)));

    const asset::Matrix4x4IR xform{
        .row_major = {
            static_cast<float>(ux * scale_u), static_cast<float>(vx * kScalePerp),
            static_cast<float>(wx * kScalePerp), mx,
            static_cast<float>(uy * scale_u), static_cast<float>(vy * kScalePerp),
            static_cast<float>(wy * kScalePerp), my,
            static_cast<float>(uz * scale_u), static_cast<float>(vz * kScalePerp),
            static_cast<float>(wz * kScalePerp), mz,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    for (const float elem : xform.row_major)
    {
        if (!std::isfinite(elem))
            return std::nullopt;
    }
    return xform;
}

[[nodiscard]] bool AsciiEqualIgnoreCase(
    const std::string_view a, const std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0U; i < a.size(); ++i)
    {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z')
            ca = static_cast<unsigned char>(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z')
            cb = static_cast<unsigned char>(cb + ('a' - 'A'));
        if (ca != cb)
            return false;
    }
    return true;
}

constexpr float kSandboxHumanoidScale = 2.2F;
constexpr std::size_t kSandboxSkinnedSampleVertexIndex = 200U;

[[nodiscard]] asset::RenderMeshIR BuildSandboxBoxMesh(
    const float min_x, const float max_x, const float min_y, const float max_y,
    const float min_z, const float max_z)
{
    return asset::RenderMeshIR{
        .positions = {
            {.x = min_x, .y = min_y, .z = min_z},
            {.x = max_x, .y = min_y, .z = min_z},
            {.x = max_x, .y = max_y, .z = min_z},
            {.x = min_x, .y = max_y, .z = min_z},
            {.x = min_x, .y = min_y, .z = max_z},
            {.x = max_x, .y = min_y, .z = max_z},
            {.x = max_x, .y = max_y, .z = max_z},
            {.x = min_x, .y = max_y, .z = max_z},
        },
        .triangle_indices = {
            // Bottom (-Z)
            0U, 2U, 1U, 0U, 3U, 2U,
            // Top (+Z)
            4U, 5U, 6U, 4U, 6U, 7U,
            // Front (-Y)
            0U, 1U, 5U, 0U, 5U, 4U,
            // Back (+Y)
            2U, 3U, 7U, 2U, 7U, 6U,
            // Left (-X)
            0U, 4U, 7U, 0U, 7U, 3U,
            // Right (+X)
            1U, 2U, 6U, 1U, 6U, 5U,
        },
    };
}

void AppendBoxCollisionTriangles(
    std::vector<gameplay::CollisionTriangle>& out,
    const float min_x, const float max_x, const float min_y, const float max_y,
    const float min_z, const float max_z)
{
    const asset::RenderMeshIR box =
        BuildSandboxBoxMesh(min_x, max_x, min_y, max_y, min_z, max_z);
    for (std::size_t i = 0U; i + 2U < box.triangle_indices.size(); i += 3U)
    {
        out.push_back(gameplay::CollisionTriangle{
            .a = box.positions[box.triangle_indices[i]],
            .b = box.positions[box.triangle_indices[i + 1U]],
            .c = box.positions[box.triangle_indices[i + 2U]],
        });
    }
}

[[nodiscard]] bool IsFinitePoint(const asset::Float3IR& p) noexcept
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

void QuerySandboxNearbyTriangles(
    const gameplay::SpatialBvh& bvh, const asset::Float3IR& center,
    const float radius, std::vector<std::uint32_t>& index_scratch,
    std::vector<gameplay::CollisionTriangle>& out_triangles)
{
    out_triangles.clear();
    if (bvh.empty() || !IsFinitePoint(center))
        return;
    const float safe_radius =
        (std::isfinite(radius) && radius > 0.0F)
            ? std::clamp(radius, 0.5F, 256.0F)
            : 8.0F;
    const asset::Float3IR min_pt{
        .x = center.x - safe_radius,
        .y = center.y - safe_radius,
        .z = center.z - safe_radius,
    };
    const asset::Float3IR max_pt{
        .x = center.x + safe_radius,
        .y = center.y + safe_radius,
        .z = center.z + safe_radius,
    };
    if (!IsFinitePoint(min_pt) || !IsFinitePoint(max_pt))
        return;
    bvh.QueryAabb(min_pt, max_pt, index_scratch);
    const std::span<const gameplay::CollisionTriangle> tris = bvh.triangles();
    out_triangles.reserve(index_scratch.size());
    for (const std::uint32_t idx : index_scratch)
    {
        if (idx < tris.size())
            out_triangles.push_back(tris[idx]);
    }
}

void QuerySandboxRayOccluders(
    const gameplay::SpatialBvh& bvh, const asset::Float3IR& origin,
    const asset::Float3IR& direction, const float max_distance,
    std::vector<std::uint32_t>& index_scratch,
    std::vector<gameplay::CollisionTriangle>& out_triangles)
{
    out_triangles.clear();
    if (bvh.empty() || !IsFinitePoint(origin) || !IsFinitePoint(direction) ||
        !std::isfinite(max_distance) || !(max_distance > 0.0F))
    {
        return;
    }
    const double len = std::sqrt(
        static_cast<double>(direction.x) * static_cast<double>(direction.x) +
        static_cast<double>(direction.y) * static_cast<double>(direction.y) +
        static_cast<double>(direction.z) * static_cast<double>(direction.z));
    if (!std::isfinite(len) || !(len > 1e-8))
        return;
    const float clamped_dist = std::min(max_distance, 512.0F);
    const asset::Float3IR end{
        .x = origin.x + static_cast<float>(static_cast<double>(direction.x) / len) * clamped_dist,
        .y = origin.y + static_cast<float>(static_cast<double>(direction.y) / len) * clamped_dist,
        .z = origin.z + static_cast<float>(static_cast<double>(direction.z) / len) * clamped_dist,
    };
    if (!IsFinitePoint(end))
        return;
    constexpr float kPad = 0.5F;
    const asset::Float3IR min_pt{
        .x = std::min(origin.x, end.x) - kPad,
        .y = std::min(origin.y, end.y) - kPad,
        .z = std::min(origin.z, end.z) - kPad,
    };
    const asset::Float3IR max_pt{
        .x = std::max(origin.x, end.x) + kPad,
        .y = std::max(origin.y, end.y) + kPad,
        .z = std::max(origin.z, end.z) + kPad,
    };
    if (!IsFinitePoint(min_pt) || !IsFinitePoint(max_pt))
        return;
    bvh.QueryAabb(min_pt, max_pt, index_scratch);
    const std::span<const gameplay::CollisionTriangle> tris = bvh.triangles();
    out_triangles.reserve(index_scratch.size());
    for (const std::uint32_t idx : index_scratch)
    {
        if (idx < tris.size())
            out_triangles.push_back(tris[idx]);
    }
}

[[nodiscard]] std::optional<asset::Float3IR> ComputeWalkableLoadedSpawn(
    const gameplay::SpatialBvh& bvh, const float radius) noexcept
{
    const std::span<const gameplay::CollisionTriangle> triangles = bvh.triangles();
    bool has_bounds = false;
    asset::Float3IR min_pt{};
    asset::Float3IR max_pt{};
    for (const gameplay::CollisionTriangle& tri : triangles)
    {
        if (!IsFinitePoint(tri.a) || !IsFinitePoint(tri.b) || !IsFinitePoint(tri.c))
            continue;
        for (const asset::Float3IR& v : {tri.a, tri.b, tri.c})
        {
            if (!has_bounds)
            {
                min_pt = v;
                max_pt = v;
                has_bounds = true;
            }
            else
            {
                min_pt.x = std::min(min_pt.x, v.x);
                min_pt.y = std::min(min_pt.y, v.y);
                min_pt.z = std::min(min_pt.z, v.z);
                max_pt.x = std::max(max_pt.x, v.x);
                max_pt.y = std::max(max_pt.y, v.y);
                max_pt.z = std::max(max_pt.z, v.z);
            }
        }
    }
    if (!has_bounds)
        return std::nullopt;

    const asset::Float3IR center{
        .x = 0.5F * (min_pt.x + max_pt.x),
        .y = 0.5F * (min_pt.y + max_pt.y),
        .z = 0.5F * (min_pt.z + max_pt.z),
    };
    if (!IsFinitePoint(center))
        return std::nullopt;

    const float headroom = std::max(radius * 2.5F, 1.0F);
    auto has_clear_headroom = [&](const float px, const float py, const float floor_z) -> bool {
        const asset::Float3IR origin{.x = px, .y = py, .z = floor_z + 0.1F};
        const auto ceiling = bvh.Raycast(
            origin, asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F}, headroom);
        return !ceiling.has_value();
    };

    // 1. Raycast downward near level center (plus a bounded ring of offsets) to find
    //    a clean upward-facing floor with clear headroom above it.
    const float extent_x = std::max(0.0F, max_pt.x - min_pt.x);
    const float extent_y = std::max(0.0F, max_pt.y - min_pt.y);
    const float top_origin_z = max_pt.z + radius * 4.0F + 2.0F;
    const float top_ray_dist = (max_pt.z - min_pt.z) + radius * 8.0F + 4.0F;
    constexpr std::array<std::pair<float, float>, 9U> kCenterProbeFractions{{
        {0.0F, 0.0F},
        {0.15F, 0.0F},
        {-0.15F, 0.0F},
        {0.0F, 0.15F},
        {0.0F, -0.15F},
        {0.25F, 0.25F},
        {-0.25F, 0.25F},
        {0.25F, -0.25F},
        {-0.25F, -0.25F},
    }};
    if (std::isfinite(top_origin_z) && std::isfinite(top_ray_dist) && top_ray_dist > 0.0F)
    {
        for (const auto& [fx, fy] : kCenterProbeFractions)
        {
            const float px = center.x + extent_x * fx;
            const float py = center.y + extent_y * fy;
            const auto hit = bvh.Raycast(
                asset::Float3IR{.x = px, .y = py, .z = top_origin_z},
                asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = -1.0F},
                top_ray_dist);
            if (!hit || hit->normal.z < 0.5F)
                continue;
            const float floor_z = top_origin_z - hit->distance;
            if (!std::isfinite(floor_z) || !has_clear_headroom(px, py, floor_z))
                continue;
            const asset::Float3IR candidate{
                .x = px, .y = py, .z = floor_z + radius + 0.05F};
            if (IsFinitePoint(candidate))
                return candidate;
        }
    }

    // 2. Interior/roofed level fallback: pick the closest upward-facing walkable
    //    triangle centroid to level center, preferring one with verified BVH headroom.
    bool found_with_headroom = false;
    float best_headroom_dist2 = std::numeric_limits<float>::infinity();
    asset::Float3IR best_headroom_spawn{};

    bool found_walkable = false;
    float best_dist2 = std::numeric_limits<float>::infinity();
    asset::Float3IR best_spawn{};
    for (const gameplay::CollisionTriangle& tri : triangles)
    {
        if (!IsFinitePoint(tri.a) || !IsFinitePoint(tri.b) || !IsFinitePoint(tri.c))
            continue;
        const double abx = static_cast<double>(tri.b.x) - static_cast<double>(tri.a.x);
        const double aby = static_cast<double>(tri.b.y) - static_cast<double>(tri.a.y);
        const double abz = static_cast<double>(tri.b.z) - static_cast<double>(tri.a.z);
        const double acx = static_cast<double>(tri.c.x) - static_cast<double>(tri.a.x);
        const double acy = static_cast<double>(tri.c.y) - static_cast<double>(tri.a.y);
        const double acz = static_cast<double>(tri.c.z) - static_cast<double>(tri.a.z);
        const double nx = aby * acz - abz * acy;
        const double ny = abz * acx - abx * acz;
        const double nz = abx * acy - aby * acx;
        const double len2 = nx * nx + ny * ny + nz * nz;
        if (!(len2 > 1e-12) || !std::isfinite(len2))
            continue;
        const double abs_nz = std::fabs(nz) / std::sqrt(len2);
        if (abs_nz < 0.5)
            continue;
        const asset::Float3IR centroid{
            .x = (tri.a.x + tri.b.x + tri.c.x) / 3.0F,
            .y = (tri.a.y + tri.b.y + tri.c.y) / 3.0F,
            .z = (tri.a.z + tri.b.z + tri.c.z) / 3.0F,
        };
        if (!IsFinitePoint(centroid))
            continue;
        const float dx = centroid.x - center.x;
        const float dy = centroid.y - center.y;
        const float dist2 = dx * dx + dy * dy;
        if (!std::isfinite(dist2))
            continue;
        const asset::Float3IR candidate{
            .x = centroid.x,
            .y = centroid.y,
            .z = centroid.z + radius + 0.05F,
        };
        if (!IsFinitePoint(candidate))
            continue;
        if (dist2 < best_dist2)
        {
            best_dist2 = dist2;
            best_spawn = candidate;
            found_walkable = true;
        }
        if (dist2 < best_headroom_dist2 &&
            has_clear_headroom(centroid.x, centroid.y, centroid.z))
        {
            best_headroom_dist2 = dist2;
            best_headroom_spawn = candidate;
            found_with_headroom = true;
        }
    }
    if (found_with_headroom && IsFinitePoint(best_headroom_spawn))
        return best_headroom_spawn;
    if (found_walkable && IsFinitePoint(best_spawn))
        return best_spawn;

    const asset::Float3IR fallback{
        .x = center.x,
        .y = center.y,
        .z = max_pt.z + radius + 0.25F,
    };
    return IsFinitePoint(fallback) ? std::optional<asset::Float3IR>{fallback}
                                   : std::nullopt;
}

[[nodiscard]] std::optional<asset::Float3IR> SnapPopEntityToWalkableFloor(
    const gameplay::SpatialBvh& bvh,
    const asset::Float3IR& level_min,
    const asset::Float3IR& level_max,
    const asset::Float3IR& raw_pos,
    const float actor_radius) noexcept
{
    if (bvh.empty() || !IsFinitePoint(raw_pos) ||
        !IsFinitePoint(level_min) || !IsFinitePoint(level_max))
    {
        return std::nullopt;
    }
    constexpr float kAabbPad = 8.0F;
    if (raw_pos.x < level_min.x - kAabbPad || raw_pos.x > level_max.x + kAabbPad ||
        raw_pos.y < level_min.y - kAabbPad || raw_pos.y > level_max.y + kAabbPad ||
        raw_pos.z < level_min.z - kAabbPad || raw_pos.z > level_max.z + kAabbPad)
    {
        return std::nullopt;
    }
    const asset::Float3IR ray_down{.x = 0.0F, .y = 0.0F, .z = -1.0F};
    auto try_cast = [&](const float z_offset, const float max_dist) noexcept
        -> std::optional<asset::Float3IR> {
        const asset::Float3IR origin{
            .x = raw_pos.x,
            .y = raw_pos.y,
            .z = raw_pos.z + z_offset,
        };
        if (!IsFinitePoint(origin))
            return std::nullopt;
        if (const auto hit = bvh.Raycast(origin, ray_down, max_dist))
        {
            if (hit->normal.z > 0.5F && std::isfinite(hit->distance))
            {
                const float floor_z = origin.z - hit->distance;
                const asset::Float3IR snapped{
                    .x = raw_pos.x,
                    .y = raw_pos.y,
                    .z = floor_z + actor_radius + 0.05F,
                };
                if (IsFinitePoint(snapped))
                    return snapped;
            }
        }
        return std::nullopt;
    };
    if (const auto tight_hit = try_cast(2.0F, 16.0F))
        return tight_hit;
    return try_cast(6.0F, 32.0F);
}

constexpr float kSandboxFollowElevMin = 0.08F;
constexpr float kSandboxFollowElevMax = 1.25F;
constexpr float kSandboxMouseLookRadiansPerPixel = 0.0035F;

[[nodiscard]] std::pair<float, float> SandboxFollowPitchOffsetBounds(
    const float follow_distance, const float follow_height) noexcept
{
    const float safe_dist =
        (std::isfinite(follow_distance) && follow_distance > 1e-3F) ? follow_distance : 16.0F;
    const float safe_height =
        std::isfinite(follow_height) ? follow_height : 8.0F;
    const float base_elev = std::atan2(safe_height, safe_dist);
    return {
        base_elev - kSandboxFollowElevMax,
        base_elev - kSandboxFollowElevMin,
    };
}

[[nodiscard]] asset::Float3IR SandboxPlayerForward(const float player_yaw) noexcept
{
    const float yaw = SanitizeFiniteOrZero(player_yaw);
    return asset::Float3IR{
        .x = std::sin(yaw),
        .y = std::cos(yaw),
        .z = 0.0F,
    };
}

// Left-handed Z-up screen-right vector matching LookAtViewMatrix(..., {0, 0, 1}):
// Cross({0, 0, 1}, SandboxPlayerForward(yaw)) = (-cos(yaw), sin(yaw), 0).
[[nodiscard]] asset::Float3IR SandboxFollowRight(const float player_yaw) noexcept
{
    const float yaw = SanitizeFiniteOrZero(player_yaw);
    return asset::Float3IR{
        .x = -std::cos(yaw),
        .y = std::sin(yaw),
        .z = 0.0F,
    };
}

[[nodiscard]] asset::Float3IR SandboxFollowEye(
    const asset::Float3IR& player_pos, const float player_yaw,
    const float follow_distance, const float follow_height,
    const float follow_pitch_offset = 0.0F,
    const float lateral_offset = 0.0F) noexcept
{
    const asset::Float3IR forward = SandboxPlayerForward(player_yaw);
    const float pitch_offset = SanitizeFiniteOrZero(follow_pitch_offset);
    const float safe_lateral = SanitizeFiniteOrZero(lateral_offset);
    asset::Float3IR eye{};
    if (std::fabs(pitch_offset) <= 1e-6F)
    {
        eye = asset::Float3IR{
            .x = player_pos.x - forward.x * follow_distance,
            .y = player_pos.y - forward.y * follow_distance,
            .z = player_pos.z + follow_height,
        };
    }
    else
    {
        const float orbit_radius = std::hypot(follow_distance, follow_height);
        const float base_elev = std::atan2(follow_height, follow_distance);
        const float elev = std::clamp(
            base_elev - pitch_offset, kSandboxFollowElevMin, kSandboxFollowElevMax);
        const float horiz = orbit_radius * std::cos(elev);
        const float vert = orbit_radius * std::sin(elev);
        eye = asset::Float3IR{
            .x = player_pos.x - forward.x * horiz,
            .y = player_pos.y - forward.y * horiz,
            .z = player_pos.z + vert,
        };
    }
    if (safe_lateral != 0.0F)
    {
        const asset::Float3IR right = SandboxFollowRight(player_yaw);
        eye.x += right.x * safe_lateral;
        eye.y += right.y * safe_lateral;
    }
    return eye;
}

[[nodiscard]] asset::Float3IR SandboxFollowTarget(
    const asset::Float3IR& player_pos, const float player_radius) noexcept
{
    return asset::Float3IR{
        .x = player_pos.x,
        .y = player_pos.y,
        .z = player_pos.z + player_radius * 0.5F,
    };
}

[[nodiscard]] asset::Float3IR SandboxFreeFlyForward(
    const runtime::FreeFlyPose& pose) noexcept
{
    if (!runtime::IsFinitePose(pose))
        return asset::Float3IR{.x = 0.0F, .y = 1.0F, .z = 0.0F};
    const float cos_pitch = std::cos(pose.pitch);
    // Z-up left-handed convention matching LookAtViewMatrix(..., {0, 0, 1}):
    // yaw=0, pitch=0 faces world +Y; +yaw turns toward screen-right (-X at yaw=0);
    // +pitch tilts toward world +Z.
    return asset::Float3IR{
        .x = -std::sin(pose.yaw) * cos_pitch,
        .y = std::cos(pose.yaw) * cos_pitch,
        .z = std::sin(pose.pitch),
    };
}

[[nodiscard]] asset::Float3IR SandboxFreeFlyRight(
    const runtime::FreeFlyPose& pose) noexcept
{
    if (!runtime::IsFinitePose(pose))
        return asset::Float3IR{.x = -1.0F, .y = 0.0F, .z = 0.0F};
    // Normalized Cross({0, 0, 1}, SandboxFreeFlyForward(pose)) in the XY horizon plane.
    return asset::Float3IR{
        .x = -std::cos(pose.yaw),
        .y = -std::sin(pose.yaw),
        .z = 0.0F,
    };
}

[[nodiscard]] runtime::FreeFlyPose SeedFreeFlyPoseFromLookAt(
    const asset::Float3IR& eye, const asset::Float3IR& target) noexcept
{
    runtime::FreeFlyPose pose{.position = eye};
    const float dx = target.x - eye.x;
    const float dy = target.y - eye.y;
    const float dz = target.z - eye.z;
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len > 1e-6F && std::isfinite(len))
    {
        pose.yaw = WrapSandboxRadians(std::atan2(-dx, dy));
        const float sin_pitch = std::clamp(dz / len, -1.0F, 1.0F);
        pose.pitch = std::clamp(
            std::asin(sin_pitch), -kSandboxFreeFlyPitchLimit, kSandboxFreeFlyPitchLimit);
    }
    return runtime::IsFinitePose(pose) ? pose : runtime::FreeFlyPose{};
}

[[nodiscard]] runtime::FreeFlyPose AdvanceSandboxFreeFly(
    const runtime::FreeFlyPose pose, const runtime::FreeFlyInput& input,
    const float move_speed) noexcept
{
    if (!runtime::IsFinitePose(pose))
        return pose;

    runtime::FreeFlyPose next = pose;
    if (std::isfinite(input.yaw_delta))
        next.yaw += input.yaw_delta;
    if (std::isfinite(input.pitch_delta))
        next.pitch += input.pitch_delta;
    if (!std::isfinite(next.yaw) || !std::isfinite(next.pitch))
        return pose;
    next.yaw = WrapSandboxRadians(next.yaw);
    next.pitch = std::clamp(
        next.pitch, -kSandboxFreeFlyPitchLimit, kSandboxFreeFlyPitchLimit);

    const asset::Float3IR forward = SandboxFreeFlyForward(next);
    const asset::Float3IR right = SandboxFreeFlyRight(next);
    const float f = SanitizeFiniteOrZero(input.forward);
    const float s = SanitizeFiniteOrZero(input.strafe);
    const float v = SanitizeFiniteOrZero(input.vertical);
    const float speed = SanitizeFiniteOrZero(move_speed);

    next.position.x += (forward.x * f + right.x * s) * speed;
    next.position.y += (forward.y * f + right.y * s) * speed;
    next.position.z += (forward.z * f + v) * speed;
    if (!runtime::IsFinitePose(next))
        return pose;
    return next;
}

[[nodiscard]] std::optional<asset::Matrix4x4IR> SandboxFreeFlyViewMatrix(
    const runtime::FreeFlyPose& pose) noexcept
{
    if (!runtime::IsFinitePose(pose))
        return std::nullopt;
    const asset::Float3IR forward = SandboxFreeFlyForward(pose);
    const asset::Float3IR target{
        .x = pose.position.x + forward.x,
        .y = pose.position.y + forward.y,
        .z = pose.position.z + forward.z,
    };
    return runtime::LookAtViewMatrix(
        pose.position, target, asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F});
}

constexpr std::uint32_t kSandboxCheckerTextureSize = 16U;

[[nodiscard]] std::array<std::byte,
    kSandboxCheckerTextureSize * kSandboxCheckerTextureSize * 4U>
BuildSandboxCheckerTexturePixels() noexcept
{
    std::array<std::byte,
        kSandboxCheckerTextureSize * kSandboxCheckerTextureSize * 4U>
        pixels{};
    for (std::uint32_t y = 0U; y < kSandboxCheckerTextureSize; ++y)
    {
        for (std::uint32_t x = 0U; x < kSandboxCheckerTextureSize; ++x)
        {
            const bool light = (((x / 4U) + (y / 4U)) & 1U) == 0U;
            const std::size_t idx =
                (static_cast<std::size_t>(y) * kSandboxCheckerTextureSize + x) * 4U;
            pixels[idx + 0U] = light ? std::byte{196U} : std::byte{56U};
            pixels[idx + 1U] = light ? std::byte{214U} : std::byte{84U};
            pixels[idx + 2U] = light ? std::byte{232U} : std::byte{112U};
            pixels[idx + 3U] = std::byte{255U};
        }
    }
    return pixels;
}

[[nodiscard]] std::array<std::byte,
    kSandboxCheckerTextureSize * kSandboxCheckerTextureSize * 4U>
BuildCanonicalViewerSurfaceTexturePixels() noexcept
{
    std::array<std::byte,
        kSandboxCheckerTextureSize * kSandboxCheckerTextureSize * 4U>
        pixels{};
    for (std::uint32_t y = 0U; y < kSandboxCheckerTextureSize; ++y)
    {
        for (std::uint32_t x = 0U; x < kSandboxCheckerTextureSize; ++x)
        {
            const bool light = (((x / 4U) + (y / 4U)) & 1U) == 0U;
            const std::size_t idx =
                (static_cast<std::size_t>(y) * kSandboxCheckerTextureSize + x) * 4U;
            pixels[idx + 0U] = light ? std::byte{212U} : std::byte{148U};
            pixels[idx + 1U] = light ? std::byte{220U} : std::byte{160U};
            pixels[idx + 2U] = light ? std::byte{228U} : std::byte{174U};
            pixels[idx + 3U] = std::byte{255U};
        }
    }
    return pixels;
}

constexpr std::uint32_t kSandboxHudTextureWidth = 448U;
constexpr std::uint32_t kSandboxHudBarHeight = 16U;
// Rows 0..15 hold the 448x16 2D HUD strip (cropped cleanly via exact Q16
// source.bottom = kNormalizedRenderExtent / 4 = 16384);
// rows 16..31 hold actor Lambertian bands 0..3 (Player cyan, NPC patrol amber,
// NPC alerted crimson, NPC neutralized slate);
// rows 32..47 hold band 4 (remote emerald), 5 (legs), 6 (forearms), 7 (head);
// rows 48..63 guard
// bottom sampling with dark fill — zero extra GPU texture slots!
constexpr std::uint32_t kSandboxHudAtlasHeight = 64U;
constexpr std::uint32_t kSandboxActorPaletteCols = 4U;
constexpr std::uint32_t kSandboxActorPaletteBands = 8U;
constexpr std::uint32_t kSandboxActorBandWidth =
    kSandboxHudTextureWidth / kSandboxActorPaletteCols; // 112 px per band
constexpr std::uint32_t kSandboxActorBandMargin = 4U;
constexpr auto kUnmappedTexture = std::numeric_limits<std::uint16_t>::max();
// Keep vertex lighting without borrowing an unrelated albedo or a GPU slot.
constexpr std::array<float, 2U> kNeutralMaterialUv{0.5F, 56.0F / kSandboxHudAtlasHeight};
constexpr std::uint32_t kCanonicalViewerHudTextureHeight = 16U;

[[nodiscard]] std::array<std::uint8_t, 7U> SandboxHudGlyph5x7(const char ch) noexcept
{
    switch (ch)
    {
    case '0': return {0x0EU, 0x11U, 0x13U, 0x15U, 0x19U, 0x11U, 0x0EU};
    case '1': return {0x04U, 0x0CU, 0x04U, 0x04U, 0x04U, 0x04U, 0x0EU};
    case '2': return {0x0EU, 0x11U, 0x01U, 0x02U, 0x04U, 0x08U, 0x1FU};
    case '3': return {0x1FU, 0x02U, 0x04U, 0x02U, 0x01U, 0x11U, 0x0EU};
    case '4': return {0x02U, 0x06U, 0x0AU, 0x12U, 0x1FU, 0x02U, 0x02U};
    case '5': return {0x1FU, 0x10U, 0x1EU, 0x01U, 0x01U, 0x11U, 0x0EU};
    case '6': return {0x06U, 0x08U, 0x10U, 0x1EU, 0x11U, 0x11U, 0x0EU};
    case '7': return {0x1FU, 0x01U, 0x02U, 0x04U, 0x08U, 0x08U, 0x08U};
    case '8': return {0x0EU, 0x11U, 0x11U, 0x0EU, 0x11U, 0x11U, 0x0EU};
    case '9': return {0x0EU, 0x11U, 0x11U, 0x0FU, 0x01U, 0x02U, 0x0CU};
    case 'A': return {0x0EU, 0x11U, 0x11U, 0x1FU, 0x11U, 0x11U, 0x11U};
    case 'B': return {0x1EU, 0x11U, 0x11U, 0x1EU, 0x11U, 0x11U, 0x1EU};
    case 'C': return {0x0EU, 0x11U, 0x10U, 0x10U, 0x10U, 0x11U, 0x0EU};
    case 'D': return {0x1CU, 0x12U, 0x11U, 0x11U, 0x11U, 0x12U, 0x1CU};
    case 'E': return {0x1FU, 0x10U, 0x10U, 0x1EU, 0x10U, 0x10U, 0x1FU};
    case 'F': return {0x1FU, 0x10U, 0x10U, 0x1EU, 0x10U, 0x10U, 0x10U};
    case 'G': return {0x0EU, 0x11U, 0x10U, 0x17U, 0x11U, 0x11U, 0x0FU};
    case 'H': return {0x11U, 0x11U, 0x11U, 0x1FU, 0x11U, 0x11U, 0x11U};
    case 'I': return {0x0EU, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x0EU};
    case 'J': return {0x07U, 0x02U, 0x02U, 0x02U, 0x02U, 0x12U, 0x0CU};
    case 'K': return {0x11U, 0x12U, 0x14U, 0x18U, 0x14U, 0x12U, 0x11U};
    case 'L': return {0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x1FU};
    case 'M': return {0x11U, 0x1BU, 0x15U, 0x15U, 0x11U, 0x11U, 0x11U};
    case 'N': return {0x11U, 0x19U, 0x15U, 0x13U, 0x11U, 0x11U, 0x11U};
    case 'O': return {0x0EU, 0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x0EU};
    case 'P': return {0x1EU, 0x11U, 0x11U, 0x1EU, 0x10U, 0x10U, 0x10U};
    case 'Q': return {0x0EU, 0x11U, 0x11U, 0x11U, 0x15U, 0x12U, 0x0DU};
    case 'R': return {0x1EU, 0x11U, 0x11U, 0x1EU, 0x14U, 0x12U, 0x11U};
    case 'S': return {0x0FU, 0x10U, 0x10U, 0x0EU, 0x01U, 0x01U, 0x1EU};
    case 'T': return {0x1FU, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U};
    case 'U': return {0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x0EU};
    case 'V': return {0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x0AU, 0x04U};
    case 'W': return {0x11U, 0x11U, 0x11U, 0x15U, 0x15U, 0x1BU, 0x11U};
    case 'X': return {0x11U, 0x11U, 0x0AU, 0x04U, 0x0AU, 0x11U, 0x11U};
    case 'Y': return {0x11U, 0x11U, 0x0AU, 0x04U, 0x04U, 0x04U, 0x04U};
    case 'Z': return {0x1FU, 0x01U, 0x02U, 0x04U, 0x08U, 0x10U, 0x1FU};
    case '/': return {0x01U, 0x01U, 0x02U, 0x04U, 0x08U, 0x10U, 0x10U};
    case ':': return {0x00U, 0x04U, 0x04U, 0x00U, 0x04U, 0x04U, 0x00U};
    case '-': return {0x00U, 0x00U, 0x00U, 0x1FU, 0x00U, 0x00U, 0x00U};
    case '.': return {0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x0CU, 0x0CU};
    case '|': return {0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U};
    case '[': return {0x0EU, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x0EU};
    case ']': return {0x0EU, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x0EU};
    case '=': return {0x00U, 0x00U, 0x1FU, 0x00U, 0x1FU, 0x00U, 0x00U};
    default:  return {0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    }
}

void RasterizeSandboxHudRgba8(
    const std::string_view text, std::vector<std::byte>& pixels, const bool show_controls,
    const bool show_inspector, const bool show_checkpoint_shortcut = false,
    const bool high_contrast = false) noexcept
{
    constexpr std::size_t kExpectedBytes =
        static_cast<std::size_t>(kSandboxHudTextureWidth) *
        static_cast<std::size_t>(kSandboxHudAtlasHeight) * 4U;
    if (pixels.size() != kExpectedBytes)
        return;

    const std::byte bg_r = high_contrast ? std::byte{0U} : std::byte{14U};
    const std::byte bg_g = high_contrast ? std::byte{0U} : std::byte{22U};
    const std::byte bg_b = high_contrast ? std::byte{0U} : std::byte{34U};
    const std::byte bg_a = high_contrast ? std::byte{255U} : std::byte{232U};
    const std::byte acc_r = high_contrast ? std::byte{255U} : std::byte{64U};
    const std::byte acc_g = high_contrast ? std::byte{255U} : std::byte{180U};
    const std::byte acc_b = high_contrast ? std::byte{0U} : std::byte{224U};
    for (std::uint32_t y = 0U; y < kSandboxHudBarHeight; ++y)
    {
        const bool accent_row = (y + 1U == kSandboxHudBarHeight);
        for (std::uint32_t x = 0U; x < kSandboxHudTextureWidth; ++x)
        {
            const std::size_t idx =
                (static_cast<std::size_t>(y) * kSandboxHudTextureWidth + x) * 4U;
            pixels[idx + 0U] = accent_row ? acc_r : bg_r;
            pixels[idx + 1U] = accent_row ? acc_g : bg_g;
            pixels[idx + 2U] = accent_row ? acc_b : bg_b;
            pixels[idx + 3U] = accent_row ? std::byte{255U} : bg_a;
        }
    }

    constexpr std::uint32_t kStartX = 4U;
    constexpr std::uint32_t kStartY = 4U;
    constexpr std::uint32_t kAdvanceX = 6U;
    // Fit the longer controller hint even beside an eight-letter level.
    // Keep the same glyph width and leave keyboard-only captures unchanged.
    const std::uint32_t space_advance = show_checkpoint_shortcut ? 2U : (show_inspector ? 3U : 4U);
    std::uint32_t cursor_x = kStartX;
    using Ink = std::array<std::uint8_t, 3U>;
    const Ink kLabel = high_contrast ? Ink{255U, 255U, 255U} : Ink{142U, 185U, 205U};
    const Ink kValue = high_contrast ? Ink{255U, 255U, 255U} : Ink{241U, 250U, 255U};
    const Ink kAccent = high_contrast ? Ink{255U, 255U, 0U} : Ink{115U, 232U, 243U};
    const Ink kWarning = high_contrast ? Ink{255U, 255U, 0U} : Ink{255U, 200U, 113U};
    Ink ink = kValue;
    for (std::size_t i = 0U; i < text.size(); ++i)
    {
        const char ch = text[i];
        if (ch == ' ')
        {
            if (cursor_x + space_advance > kSandboxHudTextureWidth)
                break;
            cursor_x += space_advance;
            continue;
        }
        if (cursor_x + 5U > kSandboxHudTextureWidth)
            break;
        if (i == 0U || text[i - 1U] == ' ')
        {
            const auto word = text.substr(i, text.find(' ', i) - i);
            if (word == "ALERT" || word == "CHASE" || word == "TEST" || word == "AIM" ||
                word.starts_with("SFX:"))
                ink = kWarning;
            else if (word == "F11" || word == "CLEAN" || word == "CHK" ||
                word == "SOUTH" || word == "WEST" || word == "EAST" ||
                (i == 0U && text.find('|') != std::string_view::npos) ||
                (i >= 4U && text.substr(i - 4U, 4U) == "LVL "))
                ink = kAccent;
            else if (word == "AMMO" || word == "SLOT" || word == "CAM" || word == "OBJ" ||
                word == "PH" || word == "HP" || word == "NPC" || word == "LVL" ||
                word == "CELLS" || word == "TEX" || word == "|")
                ink = kLabel;
            else
                ink = kValue;
        }
        const auto rows = SandboxHudGlyph5x7(ch);
        for (std::uint32_t gy = 0U; gy < 7U; ++gy)
        {
            const std::uint8_t bits = rows[gy];
            const std::uint32_t py = kStartY + gy;
            if (py >= kSandboxHudBarHeight)
                continue;
            for (std::uint32_t gx = 0U; gx < 5U; ++gx)
            {
                if ((bits & (1U << (4U - gx))) == 0U)
                    continue;
                const std::uint32_t px = cursor_x + gx;
                const std::size_t idx =
                    (static_cast<std::size_t>(py) * kSandboxHudTextureWidth + px) * 4U;
                pixels[idx + 0U] = static_cast<std::byte>(ink[0]);
                pixels[idx + 1U] = static_cast<std::byte>(ink[1]);
                pixels[idx + 2U] = static_cast<std::byte>(ink[2]);
                pixels[idx + 3U] = std::byte{255U};
            }
        }
        cursor_x += kAdvanceX;
    }

    // Leave the status text intact, including long level names. Use only
    // unused pixels at the right edge of the existing single-blit HUD.
    auto draw_key = [&](const std::string_view hint, const std::uint32_t left) {
        const auto width = 6U * static_cast<std::uint32_t>(hint.size() + 1U);
        if (cursor_x + 2U > left || left + width > kSandboxHudTextureWidth)
            return;
        for (std::uint32_t y = 0U; y < 11U; ++y)
        {
            for (std::uint32_t x = 0U; x < width; ++x)
            {
                bool glyph_pixel = false;
                if (x >= 3U && x < width - 3U && y >= 2U && y < 9U)
                {
                    const auto column = (x - 3U) % 6U;
                    const auto glyph = SandboxHudGlyph5x7(hint[(x - 3U) / 6U]);
                    glyph_pixel = column < 5U && (glyph[y - 2U] & (1U << (4U - column))) != 0U;
                }
                const auto idx = ((y + 2U) * kSandboxHudTextureWidth + left + x) * 4U;
                pixels[idx] = glyph_pixel
                    ? (high_contrast ? std::byte{0U} : std::byte{14U})
                    : (high_contrast ? std::byte{255U} : std::byte{120U});
                pixels[idx + 1U] = glyph_pixel
                    ? (high_contrast ? std::byte{0U} : std::byte{22U})
                    : (high_contrast ? std::byte{255U} : std::byte{217U});
                pixels[idx + 2U] = glyph_pixel
                    ? (high_contrast ? std::byte{0U} : std::byte{34U})
                    : (high_contrast ? std::byte{0U} : std::byte{242U});
                pixels[idx + 3U] = std::byte{255U};
            }
        }
    };
    if (show_checkpoint_shortcut)
    {
        if (cursor_x + 2U <= kSandboxHudTextureWidth - 56U)
            draw_key("R3 SAVES", kSandboxHudTextureWidth - 56U);
        else
            draw_key("R3", kSandboxHudTextureWidth - 20U);
    }
    else
    {
        if (show_controls)
            draw_key("F2", kSandboxHudTextureWidth - 20U);
        if (show_inspector)
            draw_key("F11", kSandboxHudTextureWidth - 46U);
    }

    // Rows 16..47: directional Lambertian albedo ramps (0.55 + 0.45 * t):
    //   row 0 (y=16..31): band 0 = Player cyan, band 1 = NPC patrol amber,
    //                     band 2 = NPC alerted crimson, band 3 = NPC neutralized slate.
    //   row 1 (y=32..47): remote emerald, dark legs, slate forearms, pale head.
    //   rows 48..63: dark guard fill with one isolated neutral swatch.
    for (std::uint32_t y = kSandboxHudBarHeight; y < kSandboxHudAtlasHeight; ++y)
    {
        for (std::uint32_t x = 0U; x < kSandboxHudTextureWidth; ++x)
        {
            const std::size_t idx =
                (static_cast<std::size_t>(y) * kSandboxHudTextureWidth + x) * 4U;
            const bool neutral = y >= 52U && y < 60U &&
                x >= kSandboxHudTextureWidth / 2U - 4U && x < kSandboxHudTextureWidth / 2U + 4U;
            pixels[idx + 0U] = neutral ? std::byte{144U} : std::byte{10U};
            pixels[idx + 1U] = neutral ? std::byte{144U} : std::byte{15U};
            pixels[idx + 2U] = neutral ? std::byte{144U} : std::byte{26U};
            pixels[idx + 3U] = std::byte{255U};
        }
    }
    constexpr std::array<runtime::RenderMeshColorRgba8, kSandboxActorPaletteBands>
        kActorBandBaseColors{{
            kSandboxPlayerMeshColor,
            kSandboxNpcPatrolColor,
            kSandboxNpcAlertedColor,
            kSandboxNpcNeutralizedColor,
            kSandboxRemotePeerMeshColor,
            runtime::RenderMeshColorRgba8{.red = 49U, .green = 65U, .blue = 84U, .alpha = 255U},
            runtime::RenderMeshColorRgba8{.red = 107U, .green = 130U, .blue = 148U, .alpha = 255U},
            runtime::RenderMeshColorRgba8{.red = 211U, .green = 222U, .blue = 223U, .alpha = 255U},
        }};
    constexpr double kRampSpan = static_cast<double>(
        kSandboxActorBandWidth - 2U * kSandboxActorBandMargin - 1U);
    for (std::uint32_t band = 0U; band < kSandboxActorPaletteBands; ++band)
    {
        const runtime::RenderMeshColorRgba8 base = kActorBandBaseColors[band];
        const std::uint32_t band_row = band / kSandboxActorPaletteCols;
        const std::uint32_t band_col = band % kSandboxActorPaletteCols;
        const std::uint32_t y0 =
            kSandboxHudBarHeight + band_row * kSandboxHudBarHeight;
        const std::uint32_t x0 = band_col * kSandboxActorBandWidth;
        for (std::uint32_t dy = 0U; dy < kSandboxHudBarHeight; ++dy)
        {
            const std::uint32_t y = y0 + dy;
            for (std::uint32_t lx = 0U; lx < kSandboxActorBandWidth; ++lx)
            {
                const std::uint32_t clamped_lx = std::clamp(
                    lx, kSandboxActorBandMargin,
                    kSandboxActorBandWidth - kSandboxActorBandMargin - 1U);
                const double t = static_cast<double>(clamped_lx - kSandboxActorBandMargin) /
                                 kRampSpan;
                const double shade = 0.55 + 0.45 * std::clamp(t, 0.0, 1.0);
                const auto scale_channel = [shade](const std::uint8_t ch) noexcept -> std::byte {
                    const double scaled =
                        std::clamp(static_cast<double>(ch) * shade + 0.5, 0.0, 255.0);
                    return static_cast<std::byte>(static_cast<std::uint8_t>(scaled));
                };
                const std::size_t idx =
                    (static_cast<std::size_t>(y) * kSandboxHudTextureWidth + (x0 + lx)) * 4U;
                pixels[idx + 0U] = scale_channel(base.red);
                pixels[idx + 1U] = scale_channel(base.green);
                pixels[idx + 2U] = scale_channel(base.blue);
                pixels[idx + 3U] = std::byte{255U};
            }
        }
    }
}

void RasterizeCaptionStripRgba8(
    const std::string_view text, const runtime::SubtitlePriority priority,
    const bool high_contrast, std::vector<std::byte>& pixels) noexcept
{
    constexpr std::size_t kExpectedBytes =
        static_cast<std::size_t>(kSandboxHudTextureWidth) *
        static_cast<std::size_t>(kSandboxHudBarHeight) * 4U;
    if (pixels.size() != kExpectedBytes)
        return;

    const bool urgent = priority == runtime::SubtitlePriority::Alert ||
                        priority == runtime::SubtitlePriority::Objective;
    const std::byte bg_r = high_contrast ? std::byte{0U} : std::byte{12U};
    const std::byte bg_g = high_contrast ? std::byte{0U} : std::byte{18U};
    const std::byte bg_b = high_contrast ? std::byte{0U} : std::byte{28U};
    const std::byte bg_a = high_contrast ? std::byte{255U} : std::byte{236U};
    const std::byte acc_r = high_contrast
        ? std::byte{255U}
        : (urgent ? std::byte{255U} : std::byte{64U});
    const std::byte acc_g = high_contrast
        ? std::byte{255U}
        : (urgent ? std::byte{200U} : std::byte{180U});
    const std::byte acc_b = high_contrast
        ? std::byte{0U}
        : (urgent ? std::byte{113U} : std::byte{224U});

    for (std::uint32_t y = 0U; y < kSandboxHudBarHeight; ++y)
    {
        const bool accent_row = (y == 0U);
        for (std::uint32_t x = 0U; x < kSandboxHudTextureWidth; ++x)
        {
            const std::size_t idx =
                (static_cast<std::size_t>(y) * kSandboxHudTextureWidth + x) * 4U;
            pixels[idx + 0U] = accent_row ? acc_r : bg_r;
            pixels[idx + 1U] = accent_row ? acc_g : bg_g;
            pixels[idx + 2U] = accent_row ? acc_b : bg_b;
            pixels[idx + 3U] = accent_row ? std::byte{255U} : bg_a;
        }
    }

    constexpr std::uint32_t kAdvanceX = 6U;
    constexpr std::uint32_t kStartY = 5U;
    const std::size_t max_chars =
        static_cast<std::size_t>((kSandboxHudTextureWidth - 8U) / kAdvanceX);
    const std::string_view clipped = text.substr(0U, max_chars);
    const std::uint32_t text_width =
        static_cast<std::uint32_t>(clipped.size()) * kAdvanceX;
    std::uint32_t cursor_x = text_width < kSandboxHudTextureWidth
        ? (kSandboxHudTextureWidth - text_width) / 2U
        : 4U;

    const std::byte ink_r = high_contrast
        ? std::byte{255U}
        : (urgent ? std::byte{255U} : std::byte{241U});
    const std::byte ink_g = high_contrast
        ? std::byte{255U}
        : (urgent ? std::byte{216U} : std::byte{250U});
    const std::byte ink_b = high_contrast
        ? (urgent ? std::byte{0U} : std::byte{255U})
        : (urgent ? std::byte{128U} : std::byte{255U});

    for (char ch : clipped)
    {
        if (ch >= 'a' && ch <= 'z')
            ch = static_cast<char>(ch - ('a' - 'A'));
        if (ch != ' ')
        {
            const auto rows = SandboxHudGlyph5x7(ch);
            for (std::uint32_t gy = 0U; gy < 7U; ++gy)
            {
                const std::uint8_t bits = rows[gy];
                const std::uint32_t py = kStartY + gy;
                if (py >= kSandboxHudBarHeight)
                    continue;
                for (std::uint32_t gx = 0U; gx < 5U; ++gx)
                {
                    if ((bits & (1U << (4U - gx))) == 0U)
                        continue;
                    const std::uint32_t px = cursor_x + gx;
                    if (px >= kSandboxHudTextureWidth)
                        continue;
                    const std::size_t idx =
                        (static_cast<std::size_t>(py) * kSandboxHudTextureWidth + px) * 4U;
                    pixels[idx + 0U] = ink_r;
                    pixels[idx + 1U] = ink_g;
                    pixels[idx + 2U] = ink_b;
                    pixels[idx + 3U] = std::byte{255U};
                }
            }
        }
        cursor_x += kAdvanceX;
    }
}

void RasterizeCanonicalViewerHudBannerRgba8(
    const std::string_view text, const std::uint32_t width,
    const std::uint32_t height, std::vector<std::byte>& pixels) noexcept
{
    const std::size_t expected_bytes =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U;
    if (pixels.size() != expected_bytes)
        return;
    for (std::uint32_t y = 0U; y < height; ++y)
    {
        const bool top_row = (y == 0U);
        const bool accent_row = (y + 1U == height);
        const std::byte r = top_row ? std::byte{42U}
                                    : (accent_row ? std::byte{64U} : std::byte{16U});
        const std::byte g = top_row ? std::byte{64U}
                                    : (accent_row ? std::byte{180U} : std::byte{22U});
        const std::byte b = top_row ? std::byte{88U}
                                    : (accent_row ? std::byte{220U} : std::byte{32U});
        const std::byte a =
            (top_row || accent_row) ? std::byte{255U} : std::byte{224U};
        for (std::uint32_t x = 0U; x < width; ++x)
        {
            const std::size_t idx =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                    static_cast<std::size_t>(x)) *
                4U;
            pixels[idx + 0U] = r;
            pixels[idx + 1U] = g;
            pixels[idx + 2U] = b;
            pixels[idx + 3U] = a;
        }
    }

    constexpr std::uint32_t kStartX = 4U;
    const std::uint32_t start_y = (height > 7U) ? ((height - 7U) / 2U) : 1U;
    std::uint32_t cursor_x = kStartX;
    for (const char ch : text)
    {
        if (ch == ' ')
        {
            if (cursor_x + 4U > width)
                break;
            cursor_x += 4U;
            continue;
        }
        if (cursor_x + 5U > width)
            break;
        const auto rows = SandboxHudGlyph5x7(ch);
        for (std::uint32_t gy = 0U; gy < 7U; ++gy)
        {
            const std::uint8_t bits = rows[gy];
            const std::uint32_t py = start_y + gy;
            if (py >= height)
                continue;
            for (std::uint32_t gx = 0U; gx < 5U; ++gx)
            {
                if ((bits & static_cast<std::uint8_t>(1U << (4U - gx))) == 0U)
                    continue;
                const std::uint32_t px = cursor_x + gx;
                const std::size_t idx =
                    (static_cast<std::size_t>(py) * static_cast<std::size_t>(width) +
                        static_cast<std::size_t>(px)) *
                    4U;
                pixels[idx + 0U] = std::byte{236U};
                pixels[idx + 1U] = std::byte{246U};
                pixels[idx + 2U] = std::byte{255U};
                pixels[idx + 3U] = std::byte{255U};
            }
        }
        cursor_x += 6U;
    }
}

struct ShadedHumanoidGeometry
{
    std::vector<asset::Float3IR> positions;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::uint32_t> indices;
};

// Unindexes a SkinnedMeshFrame per triangle and maps each triangle's face-normal
// directional Lambertian term `clamp(dot(face_normal, sun_dir), 0, 1)` into the
// corresponding actor palette band (0.55 + 0.45 * ndotl) inside the HUD/actor atlas.
[[nodiscard]] std::expected<ShadedHumanoidGeometry, std::string>
BuildShadedHumanoidGeometry(
    const runtime::SkinnedMeshFrame& frame, const std::uint32_t palette_band,
    const runtime::DiagnosticActorAsset& actor)
{
    if (frame.positions.empty() || frame.indices.size() < 3U ||
        (frame.indices.size() % 3U) != 0U)
    {
        return std::unexpected(
            std::string{"3D sandbox shaded humanoid frame is empty or misaligned"});
    }
    const std::uint32_t clamped_band = std::min(palette_band, 4U);
    // Resolve material groups from the authored skeleton and weights. This
    // mapping follows evaluated vertex identities through every animation and
    // never infers a body part from vertex order or its current position.
    constexpr std::array<std::string_view, 11U> joint_names{
        "pelvis", "torso", "head", "arm_l", "forearm_l", "arm_r",
        "forearm_r", "thigh_l", "shin_l", "thigh_r", "shin_r"};
    const std::array<std::uint32_t, 11U> material_bands{
        5U, clamped_band, 7U, clamped_band, 6U, clamped_band,
        6U, 5U, 5U, 5U, 5U};
    std::array<std::uint32_t, 11U> joint_bands{};
    bool grouped = actor.model.skeleton && actor.model.skin_influences &&
        actor.model.skeleton->joints.size() == joint_names.size() &&
        actor.model.skin_influences->size() == frame.positions.size() &&
        actor.model.mesh.positions.size() == frame.positions.size() &&
        actor.model.mesh.triangle_indices == frame.indices;
    if (grouped)
    {
        std::array<bool, 11U> seen{};
        for (std::size_t j = 0U; j < joint_bands.size(); ++j)
        {
            const auto found = std::find(joint_names.begin(), joint_names.end(),
                actor.model.skeleton->joints[j].name);
            if (found == joint_names.end()) { grouped = false; break; }
            const auto index = static_cast<std::size_t>(found - joint_names.begin());
            if (seen[index]) { grouped = false; break; }
            seen[index] = true;
            joint_bands[j] = material_bands[index];
        }
        if (grouped)
        {
            for (const auto& influence : *actor.model.skin_influences)
            {
                float sum = 0.0F;
                if (influence.used_influences == 0U ||
                    influence.used_influences > influence.weights.size())
                { grouped = false; break; }
                for (std::size_t j = 0U; j < influence.used_influences; ++j)
                {
                    if (influence.joint_indices[j] >= joint_bands.size() ||
                        !std::isfinite(influence.weights[j]) || influence.weights[j] < 0.0F)
                    { grouped = false; break; }
                    sum += influence.weights[j];
                }
                if (!grouped || !std::isfinite(sum) || std::fabs(sum - 1.0F) > 0.001F)
                { grouped = false; break; }
            }
        }
    }
    constexpr double kSunLen = 1.0295630140987000; // sqrt(0.4^2 + 0.9^2 + 0.3^2)
    constexpr double kSunX = 0.4 / kSunLen;
    constexpr double kSunY = 0.9 / kSunLen;
    constexpr double kSunZ = 0.3 / kSunLen;
    constexpr float kRampSpanPx = static_cast<float>(
        kSandboxActorBandWidth - 2U * kSandboxActorBandMargin - 1U);

    try
    {
        ShadedHumanoidGeometry out;
        out.positions.reserve(frame.indices.size());
        out.uvs.reserve(frame.indices.size());
        out.indices.reserve(frame.indices.size());
        for (std::size_t i = 0U; i < frame.indices.size(); i += 3U)
        {
            const std::uint32_t i0 = frame.indices[i + 0U];
            const std::uint32_t i1 = frame.indices[i + 1U];
            const std::uint32_t i2 = frame.indices[i + 2U];
            if (i0 >= frame.positions.size() || i1 >= frame.positions.size() ||
                i2 >= frame.positions.size())
            {
                return std::unexpected(
                    std::string{"3D sandbox shaded humanoid triangle index out of range"});
            }
            const asset::Float3IR& p0 = frame.positions[i0];
            const asset::Float3IR& p1 = frame.positions[i1];
            const asset::Float3IR& p2 = frame.positions[i2];
            const double e1x = static_cast<double>(p1.x) - static_cast<double>(p0.x);
            const double e1y = static_cast<double>(p1.y) - static_cast<double>(p0.y);
            const double e1z = static_cast<double>(p1.z) - static_cast<double>(p0.z);
            const double e2x = static_cast<double>(p2.x) - static_cast<double>(p0.x);
            const double e2y = static_cast<double>(p2.y) - static_cast<double>(p0.y);
            const double e2z = static_cast<double>(p2.z) - static_cast<double>(p0.z);
            const double nx = e1y * e2z - e1z * e2y;
            const double ny = e1z * e2x - e1x * e2z;
            const double nz = e1x * e2y - e1y * e2x;
            const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
            double ndotl = kSunZ; // +Z fallback on degenerate triangle
            if (std::isfinite(len) && len > 1e-12)
            {
                ndotl = (nx * kSunX + ny * kSunY + nz * kSunZ) / len;
            }
            const float t = std::isfinite(ndotl)
                ? static_cast<float>(std::clamp(ndotl, 0.0, 1.0))
                : 0.5F;
            std::uint32_t band = clamped_band;
            if (grouped)
            {
                std::array<float, kSandboxActorPaletteBands> material_weights{};
                for (const auto vertex : {i0, i1, i2})
                {
                    const auto& influence = (*actor.model.skin_influences)[vertex];
                    for (std::size_t j = 0U; j < influence.used_influences; ++j)
                        material_weights[joint_bands[influence.joint_indices[j]]] +=
                            influence.weights[j];
                }
                band = static_cast<std::uint32_t>(std::max_element(
                    material_weights.begin(), material_weights.end()) - material_weights.begin());
            }
            const std::uint32_t band_row = band / kSandboxActorPaletteCols;
            const std::uint32_t band_col = band % kSandboxActorPaletteCols;
            const float band_start_px = static_cast<float>(
                band_col * kSandboxActorBandWidth + kSandboxActorBandMargin);
            const float band_center_v =
                (static_cast<float>(kSandboxHudBarHeight + band_row * kSandboxHudBarHeight) +
                    0.5F * static_cast<float>(kSandboxHudBarHeight)) /
                static_cast<float>(kSandboxHudAtlasHeight);
            const float u =
                (band_start_px + t * kRampSpanPx + 0.5F) /
                static_cast<float>(kSandboxHudTextureWidth);
            const std::array<float, 2> uv{u, band_center_v};
            const std::uint32_t base = static_cast<std::uint32_t>(out.positions.size());
            out.positions.push_back(p0);
            out.positions.push_back(p1);
            out.positions.push_back(p2);
            out.uvs.push_back(uv);
            out.uvs.push_back(uv);
            out.uvs.push_back(uv);
            out.indices.push_back(base + 0U);
            out.indices.push_back(base + 1U);
            out.indices.push_back(base + 2U);
        }
        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"3D sandbox shaded humanoid allocation failed"});
    }
}

[[nodiscard]] std::string_view SandboxNpcHudLabel(const gameplay::NpcState state) noexcept
{
    switch (state)
    {
    case gameplay::NpcState::Patrol:
        return "PATROL";
    case gameplay::NpcState::Alerted:
        return "ALERT";
    case gameplay::NpcState::Chasing:
        return "CHASE";
    case gameplay::NpcState::Searching:
        return "SEARCH";
    }
    return "PATROL";
}

[[nodiscard]] std::string_view SandboxStanceHudBadge(
    const bool grounded, const bool crouching, const bool sprinting) noexcept
{
    if (!grounded)
        return " AIR";
    if (crouching)
        return " CRH";
    if (sprinting)
        return " RUN";
    return {};
}

[[nodiscard]] std::string FormatSandboxHudLine(
    const std::uint16_t mag, const std::uint16_t reserve,
    const gameplay::LoadoutSlot slot, const Sandbox3DCameraMode camera_mode,
    const std::size_t obj_done, const std::size_t obj_total,
    const std::uint32_t phase, const std::uint32_t total_phases,
    const float player_hp, const std::string_view npc_label,
    const bool checkpoint_saved, const bool mp_active = false,
    const bool mp_is_host = false, const std::size_t mp_peer_count = 0U,
    const bool in_cover = false,
    const std::string_view active_level_code = {},
    const std::string_view stance_badge = {},
    const bool mouse_look_captured = false,
    const bool player_aiming = false)
{
    int slot_num = 1;
    switch (slot)
    {
    case gameplay::LoadoutSlot::Primary:
        slot_num = 1;
        break;
    case gameplay::LoadoutSlot::Sidearm:
        slot_num = 2;
        break;
    case gameplay::LoadoutSlot::Gadget:
        slot_num = 3;
        break;
    case gameplay::LoadoutSlot::Consumable:
        slot_num = 4;
        break;
    }

    std::string_view cam_label = "FOLLOW";
    switch (camera_mode)
    {
    case Sandbox3DCameraMode::ThirdPersonFollow:
        cam_label = "FOLLOW";
        break;
    case Sandbox3DCameraMode::FreeFly:
        cam_label = "FREE";
        break;
    }

    const double hp_double =
        std::isfinite(player_hp) ? std::clamp(static_cast<double>(player_hp), 0.0, 999.0) : 0.0;
    const int hp_int = static_cast<int>(hp_double + 0.5);

    std::string line;
    line.reserve(80U);
    line += "AMMO ";
    line += std::to_string(mag);
    line += '/';
    line += std::to_string(reserve);
    line += " SLOT ";
    line += std::to_string(slot_num);
    line += " CAM ";
    line += cam_label;
    line += " OBJ ";
    line += std::to_string(obj_done);
    line += '/';
    line += std::to_string(obj_total);
    line += " PH ";
    line += std::to_string(phase);
    line += '/';
    line += std::to_string(total_phases);
    line += " HP ";
    line += std::to_string(hp_int);
    line += " NPC ";
    line += npc_label;
    if (in_cover)
        line += " CVR";
    if (checkpoint_saved)
        line += " CHK";
    if (mp_active)
    {
        line += mp_is_host ? " MP H:" : " MP C:";
        line += std::to_string(mp_peer_count);
    }

    constexpr std::size_t kMaximumHudLineChars = 73U;
    auto append_if_fits = [&](const std::string_view suffix) {
        if (!suffix.empty() &&
            line.size() <= kMaximumHudLineChars &&
            suffix.size() <= kMaximumHudLineChars - line.size())
        {
            line += suffix;
        }
    };
    if (!active_level_code.empty() &&
        line.size() + 5U <= kMaximumHudLineChars &&
        active_level_code.size() <= kMaximumHudLineChars - (line.size() + 5U))
    {
        line += " LVL ";
        for (char ch : active_level_code)
        {
            if (ch >= 'a' && ch <= 'z')
                ch = static_cast<char>(ch - ('a' - 'A'));
            line.push_back(ch);
        }
    }
    append_if_fits(stance_badge);
    if (player_aiming)
        append_if_fits(" AIM");
    if (mouse_look_captured)
        append_if_fits(" MLK");
    return line;
}

[[nodiscard]] std::string FormatSandboxTelemetryHudLine(
    const std::string_view telemetry_summary,
    const std::size_t obj_done, const std::size_t obj_total,
    const float player_hp, const bool checkpoint_saved,
    const bool mp_active = false, const bool mp_is_host = false,
    const std::size_t mp_peer_count = 0U, const bool in_cover = false)
{
    const double hp_double =
        std::isfinite(player_hp) ? std::clamp(static_cast<double>(player_hp), 0.0, 999.0) : 0.0;
    const int hp_int = static_cast<int>(hp_double + 0.5);

    std::string line;
    line.reserve(80U);
    line += "F3 ";
    line += telemetry_summary;
    line += " OBJ ";
    line += std::to_string(obj_done);
    line += '/';
    line += std::to_string(obj_total);
    line += " HP ";
    line += std::to_string(hp_int);
    if (in_cover)
        line += " CVR";
    if (checkpoint_saved)
        line += " CHK";
    if (mp_active)
    {
        line += mp_is_host ? " MP H:" : " MP C:";
        line += std::to_string(mp_peer_count);
    }
    return line;
}

[[nodiscard]] asset::MonoPcm16IR BuildSandboxProceduralAudioClip(
    const std::uint32_t sample_rate_hz, const std::size_t sample_count,
    const float frequency_hz, const float amplitude)
{
    asset::MonoPcm16IR clip;
    clip.sample_rate_hz = sample_rate_hz;
    clip.samples.resize(sample_count);
    const double rate = static_cast<double>(sample_rate_hz);
    for (std::size_t i = 0U; i < sample_count; ++i)
    {
        const double t = static_cast<double>(i) / rate;
        const double env =
            1.0 - (static_cast<double>(i) / static_cast<double>(sample_count));
        const double s =
            std::sin(kSandboxTwoPi * static_cast<double>(frequency_hz) * t) *
            env * static_cast<double>(amplitude);
        const double clamped = std::clamp(s, -32767.0, 32767.0);
        clip.samples[i] = static_cast<std::int16_t>(clamped);
    }
    return clip;
}

[[nodiscard]] constexpr std::size_t SandboxGunshotSampleCount(
    const std::uint32_t sample_rate_hz) noexcept
{
    return static_cast<std::size_t>(
        (static_cast<std::uint64_t>(sample_rate_hz) * 3ULL) / 20ULL);
}

[[nodiscard]] constexpr std::size_t SandboxObjectiveChimeSampleCount(
    const std::uint32_t sample_rate_hz) noexcept
{
    return static_cast<std::size_t>(
        (static_cast<std::uint64_t>(sample_rate_hz) * 9ULL) / 50ULL);
}

[[nodiscard]] constexpr std::size_t SandboxDetonationSampleCount(
    const std::uint32_t sample_rate_hz) noexcept
{
    return static_cast<std::size_t>(
        (static_cast<std::uint64_t>(sample_rate_hz) * 6ULL) / 25ULL);
}

static_assert(SandboxGunshotSampleCount(48000U) == 7200U);
static_assert(SandboxObjectiveChimeSampleCount(48000U) == 8640U);
static_assert(SandboxDetonationSampleCount(48000U) == 11520U);

[[nodiscard]] constexpr std::size_t SandboxJumpCueSampleCount(
    const std::uint32_t sample_rate_hz) noexcept
{
    return static_cast<std::size_t>(
        (static_cast<std::uint64_t>(sample_rate_hz) * 9ULL) / 100ULL);
}

[[nodiscard]] constexpr std::size_t SandboxLandCueSampleCount(
    const std::uint32_t sample_rate_hz) noexcept
{
    return static_cast<std::size_t>(
        (static_cast<std::uint64_t>(sample_rate_hz) * 11ULL) / 100ULL);
}

[[nodiscard]] constexpr std::size_t SandboxFootstepCueSampleCount(
    const std::uint32_t sample_rate_hz) noexcept
{
    return static_cast<std::size_t>(
        (static_cast<std::uint64_t>(sample_rate_hz) * 3ULL) / 50ULL);
}

[[nodiscard]] constexpr std::size_t SandboxHitConfirmCueSampleCount(
    const std::uint32_t sample_rate_hz) noexcept
{
    return static_cast<std::size_t>(
        (static_cast<std::uint64_t>(sample_rate_hz) * 9ULL) / 200ULL);
}

static_assert(SandboxJumpCueSampleCount(48000U) == 4320U);
static_assert(SandboxLandCueSampleCount(48000U) == 5280U);
static_assert(SandboxFootstepCueSampleCount(48000U) == 2880U);
static_assert(SandboxHitConfirmCueSampleCount(48000U) == 2160U);

[[nodiscard]] asset::MonoPcm16IR BuildSandboxGunshotAudioClip(
    const std::uint32_t sample_rate_hz)
{
    asset::MonoPcm16IR clip;
    clip.sample_rate_hz = sample_rate_hz;
    const std::size_t sample_count = SandboxGunshotSampleCount(sample_rate_hz);
    if (sample_rate_hz == 0U || sample_count == 0U)
        return clip;
    clip.samples.resize(sample_count);
    const double rate = static_cast<double>(sample_rate_hz);
    const std::size_t fade_samples = std::max<std::size_t>(1U, sample_count / 15U);
    std::uint32_t rng = 0x9E3779B9U;
    for (std::size_t i = 0U; i < sample_count; ++i)
    {
        rng ^= rng << 13U;
        rng ^= rng >> 17U;
        rng ^= rng << 5U;
        const double noise =
            (static_cast<double>(rng) / 2147483647.5) - 1.0;
        const double t = static_cast<double>(i) / rate;
        const double crack = noise * std::exp(-t * 34.0) * 20000.0;
        const double punch_freq = 135.0 - (90.0 * t / 0.15);
        const double punch =
            std::sin(kSandboxTwoPi * punch_freq * t) * std::exp(-t * 22.0) * 14000.0;
        const double tail_fade =
            (i + fade_samples > sample_count)
                ? (static_cast<double>(sample_count - i) /
                   static_cast<double>(fade_samples))
                : 1.0;
        const double clamped =
            std::clamp((crack + punch) * tail_fade, -28000.0, 28000.0);
        clip.samples[i] = static_cast<std::int16_t>(clamped);
    }
    return clip;
}

[[nodiscard]] asset::MonoPcm16IR BuildSandboxObjectiveChimeClip(
    const std::uint32_t sample_rate_hz)
{
    asset::MonoPcm16IR clip;
    clip.sample_rate_hz = sample_rate_hz;
    const std::size_t sample_count = SandboxObjectiveChimeSampleCount(sample_rate_hz);
    if (sample_rate_hz == 0U || sample_count == 0U)
        return clip;
    clip.samples.resize(sample_count);
    const double rate = static_cast<double>(sample_rate_hz);
    const std::size_t half = std::max<std::size_t>(1U, sample_count / 2U);
    for (std::size_t i = 0U; i < sample_count; ++i)
    {
        const bool second_half = (i >= half);
        const std::size_t seg_i = second_half ? (i - half) : i;
        const std::size_t seg_len = second_half ? (sample_count - half) : half;
        const double freq_hz = second_half ? 880.0 : 660.0;
        const double seg_t = static_cast<double>(seg_i) / rate;
        const double seg_frac =
            static_cast<double>(seg_i) /
            static_cast<double>(std::max<std::size_t>(1U, seg_len));
        const double attack = seg_frac < 0.06 ? (seg_frac / 0.06) : 1.0;
        const double release =
            seg_frac > 0.85 ? ((1.0 - seg_frac) / 0.15) : 1.0;
        const double env = attack * release * std::exp(-seg_t * 14.0);
        const double tone =
            std::sin(kSandboxTwoPi * freq_hz * seg_t) +
            0.2 * std::sin(kSandboxTwoPi * (freq_hz * 2.0) * seg_t);
        const double clamped = std::clamp(tone * env * 13000.0, -28000.0, 28000.0);
        clip.samples[i] = static_cast<std::int16_t>(clamped);
    }
    return clip;
}

[[nodiscard]] asset::MonoPcm16IR BuildSandboxDetonationAudioClip(
    const std::uint32_t sample_rate_hz)
{
    asset::MonoPcm16IR clip;
    clip.sample_rate_hz = sample_rate_hz;
    const std::size_t sample_count = SandboxDetonationSampleCount(sample_rate_hz);
    if (sample_rate_hz == 0U || sample_count == 0U)
        return clip;
    clip.samples.resize(sample_count);
    const double rate = static_cast<double>(sample_rate_hz);
    const std::size_t fade_samples = std::max<std::size_t>(1U, sample_count / 12U);
    std::uint32_t rng = 0x6A09E667U;
    double lp_noise = 0.0;
    for (std::size_t i = 0U; i < sample_count; ++i)
    {
        rng ^= rng << 13U;
        rng ^= rng >> 17U;
        rng ^= rng << 5U;
        const double white =
            (static_cast<double>(rng) / 2147483647.5) - 1.0;
        lp_noise += 0.08 * (white - lp_noise);
        const double t = static_cast<double>(i) / rate;
        const double rumble = lp_noise * std::exp(-t * 10.0) * 26000.0;
        const double thump =
            std::sin(kSandboxTwoPi * 65.0 * t) * std::exp(-t * 12.0) * 16000.0;
        const double tail_fade =
            (i + fade_samples > sample_count)
                ? (static_cast<double>(sample_count - i) /
                   static_cast<double>(fade_samples))
                : 1.0;
        const double clamped =
            std::clamp((rumble + thump) * tail_fade, -28000.0, 28000.0);
        clip.samples[i] = static_cast<std::int16_t>(clamped);
    }
    return clip;
}

[[nodiscard]] asset::MonoPcm16IR BuildSandboxJumpAudioClip(
    const std::uint32_t sample_rate_hz)
{
    asset::MonoPcm16IR clip;
    clip.sample_rate_hz = sample_rate_hz;
    const std::size_t sample_count = SandboxJumpCueSampleCount(sample_rate_hz);
    if (sample_rate_hz == 0U || sample_count == 0U)
        return clip;
    clip.samples.resize(sample_count);
    const double rate = static_cast<double>(sample_rate_hz);
    const double duration = static_cast<double>(sample_count) / rate;
    const std::size_t fade_samples = std::max<std::size_t>(1U, sample_count / 10U);
    std::uint32_t rng = 0xB5297A4DU;
    double phase = 0.0;
    double lp_fast = 0.0;
    double lp_slow = 0.0;
    for (std::size_t i = 0U; i < sample_count; ++i)
    {
        rng ^= rng << 13U;
        rng ^= rng >> 17U;
        rng ^= rng << 5U;
        const double white = (static_cast<double>(rng) / 2147483647.5) - 1.0;
        lp_fast += 0.22 * (white - lp_fast);
        lp_slow += 0.04 * (white - lp_slow);
        const double band_whoosh = lp_fast - lp_slow;
        const double t = static_cast<double>(i) / rate;
        const double progress = (duration > 0.0) ? std::clamp(t / duration, 0.0, 1.0) : 1.0;
        const double attack = std::min(1.0, t / 0.004);
        const double freq_hz = 110.0 + 150.0 * progress;
        phase += (kSandboxTwoPi * freq_hz) / rate;
        const double thump = std::sin(phase) * attack * std::exp(-t * 28.0) * 18500.0;
        const double whoosh = band_whoosh * attack * std::exp(-t * 24.0) * 9500.0;
        const double tail_fade =
            (i + fade_samples > sample_count)
                ? (static_cast<double>(sample_count - i) /
                   static_cast<double>(fade_samples))
                : 1.0;
        const double clamped =
            std::clamp((thump + whoosh) * tail_fade, -28000.0, 28000.0);
        clip.samples[i] = static_cast<std::int16_t>(clamped);
    }
    return clip;
}

[[nodiscard]] asset::MonoPcm16IR BuildSandboxLandAudioClip(
    const std::uint32_t sample_rate_hz)
{
    asset::MonoPcm16IR clip;
    clip.sample_rate_hz = sample_rate_hz;
    const std::size_t sample_count = SandboxLandCueSampleCount(sample_rate_hz);
    if (sample_rate_hz == 0U || sample_count == 0U)
        return clip;
    clip.samples.resize(sample_count);
    const double rate = static_cast<double>(sample_rate_hz);
    const double duration = static_cast<double>(sample_count) / rate;
    const std::size_t fade_samples = std::max<std::size_t>(1U, sample_count / 10U);
    std::uint32_t rng = 0x517CC1B7U;
    double phase = 0.0;
    double lp_crunch = 0.0;
    for (std::size_t i = 0U; i < sample_count; ++i)
    {
        rng ^= rng << 13U;
        rng ^= rng >> 17U;
        rng ^= rng << 5U;
        const double white = (static_cast<double>(rng) / 2147483647.5) - 1.0;
        lp_crunch += 0.16 * (white - lp_crunch);
        const double t = static_cast<double>(i) / rate;
        const double progress = (duration > 0.0) ? std::clamp(t / duration, 0.0, 1.0) : 1.0;
        const double attack = std::min(1.0, t / 0.002);
        const double freq_hz = 90.0 - 48.0 * progress;
        phase += (kSandboxTwoPi * freq_hz) / rate;
        const double thud = std::sin(phase) * attack * std::exp(-t * 24.0) * 22000.0;
        const double crunch = lp_crunch * attack * std::exp(-t * 58.0) * 14000.0;
        const double tail_fade =
            (i + fade_samples > sample_count)
                ? (static_cast<double>(sample_count - i) /
                   static_cast<double>(fade_samples))
                : 1.0;
        const double clamped =
            std::clamp((thud + crunch) * tail_fade, -28000.0, 28000.0);
        clip.samples[i] = static_cast<std::int16_t>(clamped);
    }
    return clip;
}

[[nodiscard]] asset::MonoPcm16IR BuildSandboxFootstepAudioClip(
    const std::uint32_t sample_rate_hz)
{
    asset::MonoPcm16IR clip;
    clip.sample_rate_hz = sample_rate_hz;
    const std::size_t sample_count = SandboxFootstepCueSampleCount(sample_rate_hz);
    if (sample_rate_hz == 0U || sample_count == 0U)
        return clip;
    clip.samples.resize(sample_count);
    const double rate = static_cast<double>(sample_rate_hz);
    const double duration = static_cast<double>(sample_count) / rate;
    const std::size_t fade_samples = std::max<std::size_t>(1U, sample_count / 8U);
    std::uint32_t rng = 0x27D4EB2DU;
    double phase = 0.0;
    double lp_fast = 0.0;
    double lp_slow = 0.0;
    for (std::size_t i = 0U; i < sample_count; ++i)
    {
        rng ^= rng << 13U;
        rng ^= rng >> 17U;
        rng ^= rng << 5U;
        const double white = (static_cast<double>(rng) / 2147483647.5) - 1.0;
        lp_fast += 0.25 * (white - lp_fast);
        lp_slow += 0.06 * (white - lp_slow);
        const double scuff = lp_fast - lp_slow;
        const double t = static_cast<double>(i) / rate;
        const double progress = (duration > 0.0) ? std::clamp(t / duration, 0.0, 1.0) : 1.0;
        const double attack = std::min(1.0, t / 0.002);
        const double freq_hz = 185.0 - 70.0 * progress;
        phase += (kSandboxTwoPi * freq_hz) / rate;
        const double tap = std::sin(phase) * attack * std::exp(-t * 52.0) * 14500.0;
        const double grit = scuff * attack * std::exp(-t * 64.0) * 11000.0;
        const double tail_fade =
            (i + fade_samples > sample_count)
                ? (static_cast<double>(sample_count - i) /
                   static_cast<double>(fade_samples))
                : 1.0;
        const double clamped =
            std::clamp((tap + grit) * tail_fade, -24000.0, 24000.0);
        clip.samples[i] = static_cast<std::int16_t>(clamped);
    }
    return clip;
}

[[nodiscard]] asset::MonoPcm16IR BuildSandboxHitConfirmAudioClip(
    const std::uint32_t sample_rate_hz)
{
    asset::MonoPcm16IR clip;
    clip.sample_rate_hz = sample_rate_hz;
    const std::size_t sample_count = SandboxHitConfirmCueSampleCount(sample_rate_hz);
    if (sample_rate_hz == 0U || sample_count == 0U)
        return clip;
    clip.samples.resize(sample_count);
    const double rate = static_cast<double>(sample_rate_hz);
    const std::size_t fade_samples = std::max<std::size_t>(1U, sample_count / 10U);
    for (std::size_t i = 0U; i < sample_count; ++i)
    {
        const double t = static_cast<double>(i) / rate;
        const double attack = std::min(1.0, t / 0.0015);
        const double env = attack * std::exp(-t * 58.0);
        const double ping =
            (std::sin(kSandboxTwoPi * 2400.0 * t) * 0.65 +
             std::sin(kSandboxTwoPi * 3600.0 * t) * 0.35) *
            env * 20000.0;
        const double tail_fade =
            (i + fade_samples > sample_count)
                ? (static_cast<double>(sample_count - i) /
                   static_cast<double>(fade_samples))
                : 1.0;
        const double clamped =
            std::clamp(ping * tail_fade, -28000.0, 28000.0);
        clip.samples[i] = static_cast<std::int16_t>(clamped);
    }
    return clip;
}

[[nodiscard]] std::optional<std::uint16_t> TranslateNeutralMouseToSdlButton(
    const runtime::NeutralMouseButton button) noexcept
{
    switch (button)
    {
    case runtime::NeutralMouseButton::None:
        return std::nullopt;
    case runtime::NeutralMouseButton::Left:
        return static_cast<std::uint16_t>(SDL_BUTTON_LEFT);
    case runtime::NeutralMouseButton::Right:
        return static_cast<std::uint16_t>(SDL_BUTTON_RIGHT);
    case runtime::NeutralMouseButton::Middle:
        return static_cast<std::uint16_t>(SDL_BUTTON_MIDDLE);
    case runtime::NeutralMouseButton::X1:
        return static_cast<std::uint16_t>(SDL_BUTTON_X1);
    case runtime::NeutralMouseButton::X2:
        return static_cast<std::uint16_t>(SDL_BUTTON_X2);
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::uint16_t> TranslateNeutralGamepadToSdlButton(
    const runtime::NeutralGamepadButton button) noexcept
{
    switch (button)
    {
    case runtime::NeutralGamepadButton::None:
        return std::nullopt;
    case runtime::NeutralGamepadButton::South:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_SOUTH);
    case runtime::NeutralGamepadButton::East:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_EAST);
    case runtime::NeutralGamepadButton::West:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_WEST);
    case runtime::NeutralGamepadButton::North:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_NORTH);
    case runtime::NeutralGamepadButton::LeftShoulder:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    case runtime::NeutralGamepadButton::RightShoulder:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    case runtime::NeutralGamepadButton::LeftTrigger:
        return SdlInputService::kLeftTriggerCode;
    case runtime::NeutralGamepadButton::RightTrigger:
        return SdlInputService::kRightTriggerCode;
    case runtime::NeutralGamepadButton::Back:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_BACK);
    case runtime::NeutralGamepadButton::Start:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_START);
    case runtime::NeutralGamepadButton::DpadUp:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_UP);
    case runtime::NeutralGamepadButton::DpadDown:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    case runtime::NeutralGamepadButton::DpadLeft:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    case runtime::NeutralGamepadButton::DpadRight:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    case runtime::NeutralGamepadButton::LeftStick:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_LEFT_STICK);
    case runtime::NeutralGamepadButton::RightStick:
        return static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<runtime::InputBinding> TranslateNeutralBinding(
    const runtime::NeutralControlBinding& binding,
    const std::uint32_t action) noexcept
{
    if (!binding.IsBound())
        return std::nullopt;
    switch (binding.device)
    {
    case runtime::NeutralControlDevice::Unbound:
        return std::nullopt;
    case runtime::NeutralControlDevice::Keyboard:
        if (const auto code = SdlInputService::KeyboardScancode(
                static_cast<runtime::NeutralKeyCode>(binding.code)))
        {
            return runtime::InputBinding{
                .device = runtime::InputDevice::Keyboard,
                .code = *code,
                .action = action,
            };
        }
        return std::nullopt;
    case runtime::NeutralControlDevice::MouseButton:
        if (const auto code = TranslateNeutralMouseToSdlButton(
                static_cast<runtime::NeutralMouseButton>(binding.code)))
        {
            return runtime::InputBinding{
                .device = runtime::InputDevice::MouseButton,
                .code = *code,
                .action = action,
            };
        }
        return std::nullopt;
    case runtime::NeutralControlDevice::GamepadButton:
        if (const auto code = TranslateNeutralGamepadToSdlButton(
                static_cast<runtime::NeutralGamepadButton>(binding.code)))
        {
            return runtime::InputBinding{
                .device = runtime::InputDevice::GamepadButton,
                .code = *code,
                .action = action,
            };
        }
        return std::nullopt;
    }
    return std::nullopt;
}

class SandboxTextureRollbackGuard final
{
public:
    SandboxTextureRollbackGuard(
        SdlGpuHost& host, runtime::RenderTextureHandle& texture) noexcept
        : host_(&host), texture_(&texture)
    {
    }

    ~SandboxTextureRollbackGuard() noexcept
    {
        if (!active_ || host_ == nullptr || texture_ == nullptr ||
            !texture_->valid())
        {
            return;
        }
        const runtime::RenderTextureHandle handle = *texture_;
        *texture_ = {};
        try
        {
            static_cast<void>(host_->ReleaseTexture(handle));
        }
        catch (...)
        {
        }
    }

    void Dismiss() noexcept { active_ = false; }

private:
    SdlGpuHost* host_ = nullptr;
    runtime::RenderTextureHandle* texture_ = nullptr;
    bool active_ = true;
};

// [game/main thread] Common admission for startup playback and a local
// selection. Stage a complete draw list before handing the texture to the
// caller. In particular, a rejected selection never replaces a live page.
[[nodiscard]] bool PrepareMoviePresentation(
    SdlGpuHost& host, runtime::LogService& log, const OpeningMoviePlayback& candidate,
    runtime::RenderTextureHandle& texture, runtime::RenderDrawList& draw_list,
    BootSequenceState& boot)
{
    const std::uint32_t width = candidate.width();
    const std::uint32_t height = candidate.height();
    const auto duration = candidate.safety_duration_ticks();
    if (width == 0U || height == 0U || width > media::kMaximumNv12FrameWidth ||
        height > media::kMaximumNv12FrameHeight || duration == 0U ||
        duration > kOpeningMovieMaximumSafetyTicks)
    {
        log.Warning("opening_movie", "opening movie presentation rejected invalid metadata");
        return false;
    }
    static_assert(media::kMaximumNv12Rgba8OutputBytes <= std::numeric_limits<std::size_t>::max());
    std::vector<std::byte> black(static_cast<std::size_t>(width) * height * 4U);
    for (std::size_t alpha = 3U; alpha < black.size(); alpha += 4U)
        black[alpha] = std::byte{255};

    auto uploaded = host.UploadRgba8Texture(runtime::Rgba8TextureUploadView{
        .width = width, .height = height, .pixels = black});
    if (!uploaded)
    {
        log.Warning("opening_movie", "opening movie presentation texture upload failed");
        return false;
    }
    SandboxTextureRollbackGuard rollback(host, *uploaded);
    constexpr auto edge = runtime::kNormalizedRenderExtent;
    const std::array commands{runtime::RenderTextureBlitCommand{
        .texture = *uploaded,
        .source = {0U, 0U, edge, edge},
        .destination = {0U, 0U, edge, edge},
        .fit_mode = runtime::RenderTextureFitMode::Contain,
        .filter_mode = runtime::RenderTextureFilterMode::Linear,
    }};
    auto created = runtime::RenderDrawList::Create(commands);
    if (!created)
    {
        log.Warning("opening_movie", "opening movie presentation draw-list creation failed");
        return false;
    }

    log.Info("opening_movie", "opening movie presentation is ready");
    draw_list = std::move(*created);
    texture = *uploaded;
    boot = InitialBootSequenceState(BootSequenceConfig{
        .duration_ticks = duration, .source_available = true});
    rollback.Dismiss();
    return true;
}

class SandboxExtraTexturesRollbackGuard final
{
public:
    SandboxExtraTexturesRollbackGuard(
        SdlGpuHost& host,
        std::span<runtime::RenderTextureHandle> textures,
        std::size_t& count) noexcept
        : host_(&host), textures_(textures), count_(&count)
    {
    }

    SandboxExtraTexturesRollbackGuard(const SandboxExtraTexturesRollbackGuard&) = delete;
    SandboxExtraTexturesRollbackGuard& operator=(const SandboxExtraTexturesRollbackGuard&) = delete;
    SandboxExtraTexturesRollbackGuard(SandboxExtraTexturesRollbackGuard&&) = delete;
    SandboxExtraTexturesRollbackGuard& operator=(SandboxExtraTexturesRollbackGuard&&) = delete;

    ~SandboxExtraTexturesRollbackGuard() noexcept
    {
        if (!active_ || host_ == nullptr || count_ == nullptr)
            return;
        while (*count_ != 0U)
        {
            --*count_;
            if (*count_ >= textures_.size())
                continue;
            const runtime::RenderTextureHandle handle = textures_[*count_];
            textures_[*count_] = {};
            if (!handle.valid())
                continue;
            try
            {
                static_cast<void>(host_->ReleaseTexture(handle));
            }
            catch (...)
            {
            }
        }
    }

    void Dismiss() noexcept { active_ = false; }

private:
    SdlGpuHost* host_ = nullptr;
    std::span<runtime::RenderTextureHandle> textures_;
    std::size_t* count_ = nullptr;
    bool active_ = true;
};

// [game/main thread; no I/O] Plans the same command-before-state publication
// contract used by interactive front-end reductions. No profile or character
// identity participates in this explicit project diagnostic request.
[[nodiscard]] constexpr FrontEndReduction PlanProjectDiagnosticLaunch(
    const FrontEndState current, const FrontEndCapabilities capabilities) noexcept
{
    if (current != InitialFrontEndState() ||
        !FrontEndAllowsDiagnosticPlay(capabilities, false, false))
    {
        return FrontEndReduction{.state = current};
    }

    FrontEndState projected = current;
    projected.mode = FrontEndMode::DiagnosticPlay;
    return FrontEndReduction{
        .state = projected,
        .command = FrontEndCommand{
            .type = FrontEndCommandType::StartDiagnosticCampaign,
        },
    };
}

class DiagnosticSceneRollbackGuard final
{
public:
    DiagnosticSceneRollbackGuard(SdlGpuHost& host,
        std::array<runtime::RenderMeshHandle,
            runtime::kMaximumRenderMeshDrawsPerFrame>& handles,
        std::size_t& count) noexcept
        : host_(&host), handles_(&handles), count_(&count)
    {
    }

    ~DiagnosticSceneRollbackGuard() noexcept
    {
        if (!active_)
            return;
        while (*count_ != 0U)
        {
            --*count_;
            const runtime::RenderMeshHandle handle = (*handles_)[*count_];
            (*handles_)[*count_] = {};
            try
            {
                static_cast<void>(host_->ReleaseRenderMesh(handle));
            }
            catch (...)
            {
                // The local host remains authoritative and retries any surviving backend resource
                // when startup unwinds.
            }
        }
    }

    void Dismiss() noexcept { active_ = false; }

private:
    SdlGpuHost* host_ = nullptr;
    std::array<runtime::RenderMeshHandle,
        runtime::kMaximumRenderMeshDrawsPerFrame>* handles_ = nullptr;
    std::size_t* count_ = nullptr;
    bool active_ = true;
};

// Keep optional lower levels with their own base through texture ranking.
// No input pointers survive the mounted load.
struct SandboxSurface final
{
    content::OwnedRgba8Texture base;
    std::vector<content::OwnedRgba8Texture> lower;
    bool blank_layer = false;
};

[[nodiscard]] std::optional<SandboxSurface> TryExpandTextureForSandbox(
    const asset::TextureStorageIR& storage, bool mounted_material = false)
{
    constexpr content::DiagnosticProjectionPolicy kSandboxTexturePolicy{
        .block_index = 0U,
        .plane_index = 0U,
        .packed24_rgb_order = content::DiagnosticRgbOrder::Rgb,
        .indexed_channel_order = content::DiagnosticChannelOrder::Rgba,
        .indexed_alpha_scale = content::DiagnosticAlphaScale::Ps2GsDoubleClamped,
        .indexed8_palette_order = content::DiagnosticPaletteOrder::Ps2Csm1BlockSwap,
        .indexed4_nibble_order = content::DiagnosticNibbleOrder::LowNibbleFirst,
        .packed32_channel_order = content::DiagnosticChannelOrder::Rgba,
        .packed32_alpha_scale = content::DiagnosticAlphaScale::Ps2GsDoubleClamped,
        .indexed_packed32_swizzle = content::DiagnosticSwizzleOrder::Ps2GsPsmct32,
    };
    content::LevelRenderBridgeLimits limits{};
    limits.max_texture_pixels = 512ULL * 512ULL;
    limits.max_output_bytes = 4ULL * 1024ULL * 1024ULL;
    auto expanded = content::ExpandTextureStorageToRgba8(
        storage, kSandboxTexturePolicy, limits);
    if (!expanded || expanded->width == 0U || expanded->height == 0U ||
        expanded->rgba8_pixels.empty())
    {
        return std::nullopt;
    }
    SandboxSurface surface{.base = std::move(*expanded), .lower = {}};
    if (mounted_material)
        surface.lower = content::ExpandDiagnosticMipLevels(
            storage, kSandboxTexturePolicy, surface.base, limits);

    // Recover color from images with unusable alpha, but do not turn a
    // completely empty mounted layer into a solid black depth writer.
    const auto visible = [](const content::OwnedRgba8Texture& image) {
        for (std::size_t a = 3U; a < image.rgba8_pixels.size(); a += 4U)
            if (image.rgba8_pixels[a] >= 64U)
                return true;
        return false;
    };
    if (!visible(surface.base))
    {
        const auto blank = [](const content::OwnedRgba8Texture& image) {
            return std::all_of(image.rgba8_pixels.begin(), image.rgba8_pixels.end(),
                [](std::uint8_t channel) { return channel == 0U; });
        };
        if (mounted_material && blank(surface.base) &&
            std::all_of(surface.lower.begin(), surface.lower.end(), blank))
        {
            surface.blank_layer = true;
            return surface;
        }
        const auto opaque = [](content::OwnedRgba8Texture& image) {
            for (std::size_t a = 3U; a < image.rgba8_pixels.size(); a += 4U)
                image.rgba8_pixels[a] = 255U;
        };
        opaque(surface.base);
        for (auto& level : surface.lower)
            opaque(level);
    }
    else
    {
        surface.lower.erase(std::find_if_not(surface.lower.begin(), surface.lower.end(), visible),
            surface.lower.end());
        if (mounted_material)
        {
            PadMountedCutoutEdges(surface.base.width, surface.base.height, surface.base.rgba8_pixels);
            for (auto& level : surface.lower)
                PadMountedCutoutEdges(level.width, level.height, level.rgba8_pixels);
        }
    }
    return surface;
}

[[nodiscard]] bool IsUniformFlatRgba8Texture(
    const content::OwnedRgba8Texture& tex) noexcept
{
    if (tex.rgba8_pixels.size() < 8U)
        return true;
    const std::uint8_t r0 = tex.rgba8_pixels[0U];
    const std::uint8_t g0 = tex.rgba8_pixels[1U];
    const std::uint8_t b0 = tex.rgba8_pixels[2U];
    const std::size_t pixel_count = tex.rgba8_pixels.size() / 4U;
    const std::size_t step = std::max<std::size_t>(1U, pixel_count / 64U);
    for (std::size_t p = 1U; p < pixel_count; p += step)
    {
        const std::size_t off = p * 4U;
        if (tex.rgba8_pixels[off + 0U] != r0 ||
            tex.rgba8_pixels[off + 1U] != g0 ||
            tex.rgba8_pixels[off + 2U] != b0)
        {
            return false;
        }
    }
    const std::size_t last_off = (pixel_count - 1U) * 4U;
    return tex.rgba8_pixels[last_off + 0U] == r0 &&
           tex.rgba8_pixels[last_off + 1U] == g0 &&
           tex.rgba8_pixels[last_off + 2U] == b0;
}

// Hardware-calibrated PS2 GS MODULATE (TEX0.TFX=0) per-vertex lighting pass-through.
// Preserves exact linear [0..255/128] (~1.992x) vertex lighting measured from
// PCSX2 GS dumps without adding artificial diagnostic ambient floors or gamma lift.
[[nodiscard]] asset::Float3IR LiftDiagnosticVertexLightingColor(
    const asset::Float3IR& raw) noexcept
{
    constexpr float kPs2GsMaxOverbright = 255.0F / 128.0F;
    const auto clamp_gs = [](const float v) noexcept -> float {
        if (!std::isfinite(v))
            return 1.0F;
        return std::clamp(v, 0.0F, kPs2GsMaxOverbright);
    };
    return asset::Float3IR{
        .x = clamp_gs(raw.x),
        .y = clamp_gs(raw.y),
        .z = clamp_gs(raw.z),
    };
}

[[nodiscard]] runtime::RenderSceneAtmosphere BuildPopRenderAtmosphere(
    const retail::PopGameObjectsIR* const pop,
    const bool is_mounted_textured_level) noexcept
{
    runtime::RenderSceneAtmosphere atm{};
    if (is_mounted_textured_level)
        atm.alpha_cutout_threshold = 0.50F;
    if (pop == nullptr)
        return atm;

    for (const retail::PopEnvironmentParams& env : pop->environments)
    {
        if (std::isfinite(env.fog_rgb.x) && std::isfinite(env.fog_rgb.y) &&
            std::isfinite(env.fog_rgb.z) && std::isfinite(env.fog_near) &&
            std::isfinite(env.fog_far) && env.fog_near >= 0.0F &&
            env.fog_far > env.fog_near)
        {
            atm.fog_color = {
                .x = std::clamp(env.fog_rgb.x, 0.0F, 1.0F),
                .y = std::clamp(env.fog_rgb.y, 0.0F, 1.0F),
                .z = std::clamp(env.fog_rgb.z, 0.0F, 1.0F),
            };
            atm.fog_near = env.fog_near;
            atm.fog_far = env.fog_far;
            atm.fog_max_strength = 0.65F;
            break;
        }
    }
    for (const retail::PopDirectionalLight& dir : pop->directional_lights)
    {
        if (!std::isfinite(dir.direction.x) || !std::isfinite(dir.direction.y) ||
            !std::isfinite(dir.direction.z))
        {
            continue;
        }
        const float len_sq =
            dir.direction.x * dir.direction.x +
            dir.direction.y * dir.direction.y +
            dir.direction.z * dir.direction.z;
        if (std::isfinite(len_sq) && len_sq > 1.0e-12F)
        {
            const float inv_len = 1.0F / std::sqrt(len_sq);
            atm.key_light_direction = {
                .x = dir.direction.x * inv_len,
                .y = dir.direction.y * inv_len,
                .z = dir.direction.z * inv_len,
            };
            break;
        }
    }
    return atm;
}

void CopyBoundedPopCameras(const retail::PopGameObjectsIR& pop,
    std::vector<retail::PopCameraPlacement>& out) noexcept
{
    constexpr std::size_t kMaxRetainedPopCameras = 16U;
    out.clear();
    const std::size_t count = std::min(pop.cameras.size(), kMaxRetainedPopCameras);
    if (count == 0U)
        return;
    try
    {
        out.reserve(count);
        for (std::size_t i = 0U; i < count; ++i)
            out.push_back(pop.cameras[i]);
    }
    catch (const std::bad_alloc&)
    {
        out.clear();
    }
}

void CopyBoundedPopPointLights(const retail::PopGameObjectsIR& pop,
    std::vector<retail::PopPointLight>& out) noexcept
{
    constexpr std::size_t kMaxRetainedPopPointLights = 256U;
    out.clear();
    if (pop.point_lights.empty())
        return;
    try
    {
        out.reserve(std::min(pop.point_lights.size(), kMaxRetainedPopPointLights));
        for (const retail::PopPointLight& pl : pop.point_lights)
        {
            if (out.size() >= kMaxRetainedPopPointLights)
                break;
            if (!std::isfinite(pl.position.x) || !std::isfinite(pl.position.y) ||
                !std::isfinite(pl.position.z) || !std::isfinite(pl.color_rgb.x) ||
                !std::isfinite(pl.color_rgb.y) || !std::isfinite(pl.color_rgb.z) ||
                !std::isfinite(pl.inner_radius) || !std::isfinite(pl.outer_radius) ||
                !(pl.outer_radius > 0.0F) || pl.inner_radius < 0.0F ||
                pl.color_rgb.x < 0.0F || pl.color_rgb.y < 0.0F || pl.color_rgb.z < 0.0F)
            {
                continue;
            }
            out.push_back(pl);
        }
    }
    catch (const std::bad_alloc&)
    {
        out.clear();
    }
}

void PopulateNearestPopPointLights(runtime::RenderSceneAtmosphere& atmosphere,
    const std::span<const retail::PopPointLight> lights,
    const asset::Float3IR& focus) noexcept
{
    atmosphere.point_lights = {};
    atmosphere.point_light_count = 0U;
    if (lights.empty() || !std::isfinite(focus.x) || !std::isfinite(focus.y) ||
        !std::isfinite(focus.z))
    {
        return;
    }

    std::array<double, runtime::kMaxRenderScenePointLights> best_dist_sq{};
    std::array<std::size_t, runtime::kMaxRenderScenePointLights> best_indices{};
    std::size_t selected = 0U;

    for (std::size_t i = 0U; i < lights.size(); ++i)
    {
        const retail::PopPointLight& pl = lights[i];
        if (!std::isfinite(pl.position.x) || !std::isfinite(pl.position.y) ||
            !std::isfinite(pl.position.z) || !std::isfinite(pl.color_rgb.x) ||
            !std::isfinite(pl.color_rgb.y) || !std::isfinite(pl.color_rgb.z) ||
            !std::isfinite(pl.inner_radius) || !std::isfinite(pl.outer_radius) ||
            !(pl.outer_radius > 0.0F))
        {
            continue;
        }
        const double dx = static_cast<double>(pl.position.x) - static_cast<double>(focus.x);
        const double dy = static_cast<double>(pl.position.y) - static_cast<double>(focus.y);
        const double dz = static_cast<double>(pl.position.z) - static_cast<double>(focus.z);
        const double dist_sq = dx * dx + dy * dy + dz * dz;
        if (!std::isfinite(dist_sq))
            continue;

        // Strict '<' preserves deterministic ascending-index tie-breaking.
        std::size_t insert_at = selected;
        while (insert_at > 0U && dist_sq < best_dist_sq[insert_at - 1U])
            --insert_at;
        if (insert_at >= runtime::kMaxRenderScenePointLights)
            continue;
        const std::size_t new_count =
            std::min(selected + 1U, runtime::kMaxRenderScenePointLights);
        for (std::size_t move = new_count - 1U; move > insert_at; --move)
        {
            best_dist_sq[move] = best_dist_sq[move - 1U];
            best_indices[move] = best_indices[move - 1U];
        }
        best_dist_sq[insert_at] = dist_sq;
        best_indices[insert_at] = i;
        selected = new_count;
    }

    for (std::size_t s = 0U; s < selected; ++s)
    {
        const retail::PopPointLight& pl = lights[best_indices[s]];
        const float outer = pl.outer_radius;
        const float inner = std::clamp(pl.inner_radius, 0.0F, outer);
        atmosphere.point_lights[s] = runtime::RenderScenePointLight{
            .position = pl.position,
            .inner_radius = inner,
            .color_rgb = {
                .x = std::clamp(pl.color_rgb.x, 0.0F, 4.0F),
                .y = std::clamp(pl.color_rgb.y, 0.0F, 4.0F),
                .z = std::clamp(pl.color_rgb.z, 0.0F, 4.0F),
            },
            .outer_radius = outer,
        };
    }
    atmosphere.point_light_count = static_cast<std::uint32_t>(selected);
}

[[nodiscard]] std::optional<asset::SceneCameraIR> BuildPopCameraPreset(
    const retail::PopCameraPlacement& cam, const LevelSceneBounds& bounds) noexcept
{
    constexpr float kMaxCamCoord = 1.0e5F;
    const auto valid_coord = [](const float v) noexcept {
        return std::isfinite(v) && std::fabs(v) <= kMaxCamCoord;
    };
    if (!valid_coord(cam.params[0U]) || !valid_coord(cam.params[1U]) ||
        !valid_coord(cam.params[2U]))
    {
        return std::nullopt;
    }
    const asset::Float3IR eye{
        .x = cam.params[0U],
        .y = cam.params[1U],
        .z = cam.params[2U],
    };

    asset::Float3IR bounds_center{};
    double scene_radius = 50.0;
    if (bounds.valid &&
        std::isfinite(bounds.min.x) && std::isfinite(bounds.min.y) && std::isfinite(bounds.min.z) &&
        std::isfinite(bounds.max.x) && std::isfinite(bounds.max.y) && std::isfinite(bounds.max.z))
    {
        bounds_center = {
            .x = 0.5F * (bounds.min.x + bounds.max.x),
            .y = 0.5F * (bounds.min.y + bounds.max.y),
            .z = 0.5F * (bounds.min.z + bounds.max.z),
        };
        const double ex = static_cast<double>(bounds.max.x) - static_cast<double>(bounds.min.x);
        const double ey = static_cast<double>(bounds.max.y) - static_cast<double>(bounds.min.y);
        const double ez = static_cast<double>(bounds.max.z) - static_cast<double>(bounds.min.z);
        const double r = 0.5 * std::sqrt(ex * ex + ey * ey + ez * ez);
        if (std::isfinite(r) && r > 1.0)
            scene_radius = r;
    }

    const auto dist_sq_between = [](const asset::Float3IR& a, const asset::Float3IR& b) noexcept {
        const double dx = static_cast<double>(a.x) - static_cast<double>(b.x);
        const double dy = static_cast<double>(a.y) - static_cast<double>(b.y);
        const double dz = static_cast<double>(a.z) - static_cast<double>(b.z);
        return dx * dx + dy * dy + dz * dz;
    };

    asset::Float3IR target{
        .x = eye.x,
        .y = eye.y + 10.0F,
        .z = eye.z,
    };
    const auto is_unit_vec3 = [&](const std::size_t base) noexcept {
        if (!valid_coord(cam.params[base]) || !valid_coord(cam.params[base + 1U]) ||
            !valid_coord(cam.params[base + 2U]))
        {
            return false;
        }
        const double len_sq =
            static_cast<double>(cam.params[base]) * cam.params[base] +
            static_cast<double>(cam.params[base + 1U]) * cam.params[base + 1U] +
            static_cast<double>(cam.params[base + 2U]) * cam.params[base + 2U];
        return std::isfinite(len_sq) && len_sq >= 0.81 && len_sq <= 1.21;
    };
    if (is_unit_vec3(3U) && is_unit_vec3(6U) && is_unit_vec3(9U))
    {
        // Real POP CAM: records store a 3x3 orthonormal basis in params[3..11].
        target = {
            .x = eye.x + cam.params[6U] * 10.0F,
            .y = eye.y + cam.params[7U] * 10.0F,
            .z = eye.z + cam.params[8U] * 10.0F,
        };
    }
    else if (valid_coord(cam.params[3U]) && valid_coord(cam.params[4U]) &&
             valid_coord(cam.params[5U]))
    {
        const asset::Float3IR candidate{
            .x = cam.params[3U],
            .y = cam.params[4U],
            .z = cam.params[5U],
        };
        if (dist_sq_between(eye, candidate) > 0.0625)
            target = candidate;
        else if (bounds.valid && dist_sq_between(eye, bounds_center) > 0.0625)
            target = bounds_center;
    }
    else if (bounds.valid && dist_sq_between(eye, bounds_center) > 0.0625)
    {
        target = bounds_center;
    }

    const double fx = static_cast<double>(target.x) - static_cast<double>(eye.x);
    const double fy = static_cast<double>(target.y) - static_cast<double>(eye.y);
    const double fz = static_cast<double>(target.z) - static_cast<double>(eye.z);
    const double flen = std::sqrt(fx * fx + fy * fy + fz * fz);
    if (!std::isfinite(flen) || flen <= 1.0e-4)
        return std::nullopt;
    const double abs_fz_unit = std::fabs(fz / flen);
    const asset::Float3IR up = (abs_fz_unit > 0.98)
        ? asset::Float3IR{.x = 0.0F, .y = 1.0F, .z = 0.0F}
        : asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F};

    const double dist_to_center = bounds.valid
        ? std::sqrt(dist_sq_between(eye, bounds_center))
        : flen;
    const float near_plane = 0.25F;
    const float far_plane = std::clamp(
        static_cast<float>(std::max(500.0, 4.0 * scene_radius + dist_to_center)),
        500.0F, 20000.0F);
    const auto view = runtime::LookAtViewMatrix(eye, target, up);
    const auto projection = runtime::PerspectiveProjection(
        kLevelSceneVerticalFov, kLevelSceneAspectRatio, near_plane, far_plane);
    if (!view || !projection)
        return std::nullopt;
    const asset::SceneCameraIR camera{.world_to_view = *view, .view_to_clip = *projection};
    if (!runtime::ComposeObjectToClip(camera, asset::kIdentityMatrix4x4IR))
        return std::nullopt;
    return camera;
}

[[nodiscard]] constexpr runtime::RenderMeshBlendMode MapVumBlendHint(
    const retail::VumBlendHint hint) noexcept
{
    switch (hint)
    {
        case retail::VumBlendHint::AlphaBlend:
            return runtime::RenderMeshBlendMode::AlphaBlend;
        case retail::VumBlendHint::Additive:
            return runtime::RenderMeshBlendMode::Additive;
        case retail::VumBlendHint::Subtractive:
            return runtime::RenderMeshBlendMode::Subtractive;
        case retail::VumBlendHint::OpaqueCutout:
        default:
            return runtime::RenderMeshBlendMode::OpaqueCutout;
    }
}

[[nodiscard]] constexpr std::size_t BlendModePassOrder(
    const runtime::RenderMeshBlendMode mode) noexcept
{
    switch (mode)
    {
        case runtime::RenderMeshBlendMode::OpaqueCutout:
            return 0U;
        case runtime::RenderMeshBlendMode::AlphaBlend:
            return 1U;
        case runtime::RenderMeshBlendMode::Additive:
            return 2U;
        case runtime::RenderMeshBlendMode::Subtractive:
            return 3U;
        default:
            return 0U;
    }
}

[[nodiscard]] std::optional<runtime::RenderClearColorRgba8> BuildPopSceneClearColor(
    const retail::PopGameObjectsIR* const pop) noexcept
{
    if (pop == nullptr || pop->skies.empty() || pop->environments.empty())
        return std::nullopt;
    const retail::PopEnvironmentParams* valid_env = nullptr;
    for (const retail::PopEnvironmentParams& env : pop->environments)
    {
        if (std::isfinite(env.fog_rgb.x) && std::isfinite(env.fog_rgb.y) &&
            std::isfinite(env.fog_rgb.z))
        {
            valid_env = &env;
            break;
        }
    }
    if (valid_env == nullptr)
        return std::nullopt;
    const float raw_p0 = pop->skies.front().param0;
    const float sky_gain = (std::isfinite(raw_p0) && raw_p0 > 0.0F)
        ? std::clamp(0.65F + 0.01F * std::min(raw_p0, 50.0F), 0.65F, 1.15F)
        : 0.85F;
    const auto blend_channel = [&](const std::uint8_t base_u8,
                                   const float fog_c) noexcept -> std::uint8_t {
        const float base = static_cast<float>(base_u8) / 255.0F;
        const float tinted = std::clamp(std::clamp(fog_c, 0.0F, 1.0F) * sky_gain, 0.0F, 1.0F);
        const float out = std::clamp(0.35F * base + 0.65F * tinted, 0.0F, 1.0F);
        return static_cast<std::uint8_t>(std::lround(out * 255.0F));
    };
    return runtime::RenderClearColorRgba8{
        .red = blend_channel(kTactical3DClearColor.red, valid_env->fog_rgb.x),
        .green = blend_channel(kTactical3DClearColor.green, valid_env->fog_rgb.y),
        .blue = blend_channel(kTactical3DClearColor.blue, valid_env->fog_rgb.z),
        .alpha = 255U,
    };
}

[[nodiscard]] std::string NormalizeActorModelStem(const std::string_view raw)
{
    std::string_view view = raw;
    const std::size_t slash = view.find_last_of("/\\");
    if (slash != std::string_view::npos)
        view.remove_prefix(slash + 1U);
    const std::size_t dot = view.find_last_of('.');
    if (dot != std::string_view::npos && dot > 0U)
        view = view.substr(0U, dot);
    std::string stem;
    stem.reserve(view.size());
    for (const char ch : view)
    {
        if (ch >= 'a' && ch <= 'z')
            stem.push_back(static_cast<char>(ch - ('a' - 'A')));
        else if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
                 ch == '_' || ch == '-')
        {
            stem.push_back(ch);
        }
    }
    return stem;
}

[[nodiscard]] bool ContainsAsciiInsensitive(
    const std::string_view haystack, const std::string_view needle) noexcept
{
    if (needle.empty() || haystack.size() < needle.size())
        return false;
    const auto to_lower = [](const char c) noexcept -> char {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
    };
    for (std::size_t i = 0U; i + needle.size() <= haystack.size(); ++i)
    {
        bool match = true;
        for (std::size_t j = 0U; j < needle.size(); ++j)
        {
            if (to_lower(haystack[i + j]) != to_lower(needle[j]))
            {
                match = false;
                break;
            }
        }
        if (match)
            return true;
    }
    return false;
}

[[nodiscard]] std::size_t SelectIsoActorClipIndex(
    const std::vector<asset::CookedAnimationClipIR>& clips,
    const bool moving, const bool crouching, const bool aiming_or_firing) noexcept
{
    if (clips.size() <= 1U)
        return 0U;
    const auto find_matching = [&](const std::span<const std::string_view> keywords)
        -> std::optional<std::size_t> {
        for (std::size_t i = 0U; i < clips.size(); ++i)
        {
            for (const std::string_view kw : keywords)
            {
                if (ContainsAsciiInsensitive(clips[i].clip_name, kw))
                    return i;
            }
        }
        return std::nullopt;
    };
    std::size_t state_bucket = 0U;
    if (aiming_or_firing)
    {
        state_bucket = 3U;
        constexpr std::array<std::string_view, 3U> kAimKeys{"aim", "fire", "shoot"};
        if (const auto found = find_matching(kAimKeys))
            return *found;
    }
    else if (crouching)
    {
        state_bucket = 2U;
        constexpr std::array<std::string_view, 3U> kCrouchKeys{"crouch", "duck", "kneel"};
        if (const auto found = find_matching(kCrouchKeys))
            return *found;
    }
    else if (moving)
    {
        state_bucket = 1U;
        constexpr std::array<std::string_view, 4U> kMoveKeys{"walk", "run", "move", "jog"};
        if (const auto found = find_matching(kMoveKeys))
            return *found;
    }
    else
    {
        state_bucket = 0U;
        constexpr std::array<std::string_view, 3U> kIdleKeys{"idle", "stand", "wait"};
        if (const auto found = find_matching(kIdleKeys))
            return *found;
    }
    return state_bucket % clips.size();
}

struct EvaluatedIsoActorMesh
{
    std::vector<asset::Float3IR> positions;
    std::vector<std::array<float, 2U>> uvs;
    std::vector<std::uint32_t> indices;
};

[[nodiscard]] asset::Matrix4x4IR MultiplyMat4(
    const asset::Matrix4x4IR& a, const asset::Matrix4x4IR& b) noexcept
{
    asset::Matrix4x4IR out{};
    for (std::size_t r = 0U; r < 4U; ++r)
    {
        for (std::size_t c = 0U; c < 4U; ++c)
        {
            float sum = 0.0F;
            for (std::size_t k = 0U; k < 4U; ++k)
                sum += a.row_major[r * 4U + k] * b.row_major[k * 4U + c];
            out.row_major[r * 4U + c] = sum;
        }
    }
    return out;
}

[[nodiscard]] asset::Float3IR TransformPointMat4(
    const asset::Matrix4x4IR& m, const asset::Float3IR& p) noexcept
{
    return asset::Float3IR{
        .x = m.row_major[0U] * p.x + m.row_major[1U] * p.y + m.row_major[2U] * p.z +
             m.row_major[3U],
        .y = m.row_major[4U] * p.x + m.row_major[5U] * p.y + m.row_major[6U] * p.z +
             m.row_major[7U],
        .z = m.row_major[8U] * p.x + m.row_major[9U] * p.y + m.row_major[10U] * p.z +
             m.row_major[11U],
    };
}

[[nodiscard]] asset::Matrix4x4IR InvertAffineMat4OrIdentity(
    const asset::Matrix4x4IR& m) noexcept
{
    const double a00 = m.row_major[0U];
    const double a01 = m.row_major[1U];
    const double a02 = m.row_major[2U];
    const double a10 = m.row_major[4U];
    const double a11 = m.row_major[5U];
    const double a12 = m.row_major[6U];
    const double a20 = m.row_major[8U];
    const double a21 = m.row_major[9U];
    const double a22 = m.row_major[10U];

    const double c00 = a11 * a22 - a12 * a21;
    const double c01 = a12 * a20 - a10 * a22;
    const double c02 = a10 * a21 - a11 * a20;
    const double det = a00 * c00 + a01 * c01 + a02 * c02;
    if (!std::isfinite(det) || std::fabs(det) < 1.0e-8)
        return asset::kIdentityMatrix4x4IR;

    const double inv_det = 1.0 / det;
    const double i00 = c00 * inv_det;
    const double i01 = (a02 * a21 - a01 * a22) * inv_det;
    const double i02 = (a01 * a12 - a02 * a11) * inv_det;
    const double i10 = c01 * inv_det;
    const double i11 = (a00 * a22 - a02 * a20) * inv_det;
    const double i12 = (a02 * a10 - a00 * a12) * inv_det;
    const double i20 = c02 * inv_det;
    const double i21 = (a01 * a20 - a00 * a21) * inv_det;
    const double i22 = (a00 * a11 - a01 * a10) * inv_det;

    const double tx = m.row_major[3U];
    const double ty = m.row_major[7U];
    const double tz = m.row_major[11U];
    const double itx = -(i00 * tx + i01 * ty + i02 * tz);
    const double ity = -(i10 * tx + i11 * ty + i12 * tz);
    const double itz = -(i20 * tx + i21 * ty + i22 * tz);
    if (!std::isfinite(itx) || !std::isfinite(ity) || !std::isfinite(itz))
        return asset::kIdentityMatrix4x4IR;

    return asset::Matrix4x4IR{
        .row_major = {
            static_cast<float>(i00), static_cast<float>(i01), static_cast<float>(i02),
            static_cast<float>(itx),
            static_cast<float>(i10), static_cast<float>(i11), static_cast<float>(i12),
            static_cast<float>(ity),
            static_cast<float>(i20), static_cast<float>(i21), static_cast<float>(i22),
            static_cast<float>(itz),
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
}

[[nodiscard]] asset::Matrix4x4IR ComposeTrsMat4(
    const std::array<float, 3U>& t, const std::array<float, 4U>& q_xyzw,
    const std::array<float, 3U>& s) noexcept
{
    double qx = std::isfinite(q_xyzw[0U]) ? q_xyzw[0U] : 0.0;
    double qy = std::isfinite(q_xyzw[1U]) ? q_xyzw[1U] : 0.0;
    double qz = std::isfinite(q_xyzw[2U]) ? q_xyzw[2U] : 0.0;
    double qw = std::isfinite(q_xyzw[3U]) ? q_xyzw[3U] : 1.0;
    const double qlen = std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
    if (qlen > 1.0e-6)
    {
        qx /= qlen;
        qy /= qlen;
        qz /= qlen;
        qw /= qlen;
    }
    else
    {
        qx = 0.0;
        qy = 0.0;
        qz = 0.0;
        qw = 1.0;
    }

    const double xx = qx * qx;
    const double yy = qy * qy;
    const double zz = qz * qz;
    const double xy = qx * qy;
    const double xz = qx * qz;
    const double yz = qy * qz;
    const double wx = qw * qx;
    const double wy = qw * qy;
    const double wz = qw * qz;

    const double sx = std::isfinite(s[0U]) ? std::clamp<double>(s[0U], 0.05, 20.0) : 1.0;
    const double sy = std::isfinite(s[1U]) ? std::clamp<double>(s[1U], 0.05, 20.0) : 1.0;
    const double sz = std::isfinite(s[2U]) ? std::clamp<double>(s[2U], 0.05, 20.0) : 1.0;

    return asset::Matrix4x4IR{
        .row_major = {
            static_cast<float>((1.0 - 2.0 * (yy + zz)) * sx),
            static_cast<float>((2.0 * (xy - wz)) * sy),
            static_cast<float>((2.0 * (xz + wy)) * sz),
            std::isfinite(t[0U]) ? t[0U] : 0.0F,
            static_cast<float>((2.0 * (xy + wz)) * sx),
            static_cast<float>((1.0 - 2.0 * (xx + zz)) * sy),
            static_cast<float>((2.0 * (yz - wx)) * sz),
            std::isfinite(t[1U]) ? t[1U] : 0.0F,
            static_cast<float>((2.0 * (xz - wy)) * sx),
            static_cast<float>((2.0 * (yz + wx)) * sy),
            static_cast<float>((1.0 - 2.0 * (xx + yy)) * sz),
            std::isfinite(t[2U]) ? t[2U] : 0.0F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
}

// Bounded CPU linear-blend skinning helper for live ISO .SKM + .SKEL + .SKA actors.
// Normalizes the evaluated mesh to upright target_height (~1.8m) seated flush at z=0
// using bind-pose bounds so limbs animate smoothly without vertical jitter.
[[nodiscard]] std::optional<EvaluatedIsoActorMesh> EvaluateIsoSkinnedActorMesh(
    const asset::ModelIR& model, const asset::CookedAnimationClipIR* const clip,
    const float time_seconds, const float target_height = 1.8F) noexcept
{
    constexpr std::size_t kMaxActorVertices = 65536U;
    if (model.mesh.positions.empty() || model.mesh.positions.size() > kMaxActorVertices ||
        model.mesh.triangle_indices.empty() || (model.mesh.triangle_indices.size() % 3U) != 0U ||
        !std::isfinite(target_height) || !(target_height > 0.0F))
    {
        return std::nullopt;
    }

    try
    {
        const std::size_t vert_count = model.mesh.positions.size();
        // Validate vertex indices and compute bind-pose AABB for stable normalization.
        for (const std::uint32_t idx : model.mesh.triangle_indices)
        {
            if (static_cast<std::size_t>(idx) >= vert_count)
                return std::nullopt;
        }
        float min_x = std::numeric_limits<float>::infinity();
        float min_y = std::numeric_limits<float>::infinity();
        float min_z = std::numeric_limits<float>::infinity();
        float max_x = -std::numeric_limits<float>::infinity();
        float max_y = -std::numeric_limits<float>::infinity();
        float max_z = -std::numeric_limits<float>::infinity();
        for (const asset::Float3IR& p : model.mesh.positions)
        {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                return std::nullopt;
            min_x = std::min(min_x, p.x);
            min_y = std::min(min_y, p.y);
            min_z = std::min(min_z, p.z);
            max_x = std::max(max_x, p.x);
            max_y = std::max(max_y, p.y);
            max_z = std::max(max_z, p.z);
        }

        EvaluatedIsoActorMesh out{};
        out.positions = model.mesh.positions;

        if (model.skeleton.has_value() && !model.skeleton->joints.empty() &&
            model.skin_influences.has_value() &&
            model.skin_influences->size() == vert_count)
        {
            const std::size_t joint_count = std::min<std::size_t>(
                model.skeleton->joints.size(), asset::kMaximumSkeletonJoints);
            std::vector<asset::Matrix4x4IR> bind_global(joint_count, asset::kIdentityMatrix4x4IR);
            std::vector<asset::Matrix4x4IR> inv_bind_global(
                joint_count, asset::kIdentityMatrix4x4IR);
            std::vector<asset::Matrix4x4IR> anim_local(joint_count, asset::kIdentityMatrix4x4IR);
            std::vector<asset::Matrix4x4IR> anim_global(joint_count, asset::kIdentityMatrix4x4IR);
            std::vector<asset::Matrix4x4IR> skin_palette(joint_count, asset::kIdentityMatrix4x4IR);

            for (std::size_t j = 0U; j < joint_count; ++j)
            {
                const asset::JointIR& joint = model.skeleton->joints[j];
                anim_local[j] = joint.local_bind_transform;
                if (joint.parent_index.has_value() && *joint.parent_index < j)
                    bind_global[j] = MultiplyMat4(bind_global[*joint.parent_index],
                        joint.local_bind_transform);
                else
                    bind_global[j] = joint.local_bind_transform;
                inv_bind_global[j] = InvertAffineMat4OrIdentity(bind_global[j]);
            }

            if (clip != nullptr && !clip->tracks.empty())
            {
                float sample_t = 0.0F;
                if (std::isfinite(time_seconds) && std::isfinite(clip->duration_seconds) &&
                    clip->duration_seconds > 1.0e-4F)
                {
                    sample_t = std::fmod(std::max(0.0F, time_seconds), clip->duration_seconds);
                }
                for (const asset::CookedAnimationTrackIR& track : clip->tracks)
                {
                    if (track.joint_index >= joint_count || track.keyframes.empty())
                        continue;
                    const auto& kfs = track.keyframes;
                    std::size_t i0 = 0U;
                    std::size_t i1 = 0U;
                    float alpha = 0.0F;
                    if (kfs.size() > 1U)
                    {
                        if (sample_t <= kfs.front().time_seconds)
                        {
                            i0 = 0U;
                            i1 = 0U;
                        }
                        else if (sample_t >= kfs.back().time_seconds)
                        {
                            i0 = kfs.size() - 1U;
                            i1 = i0;
                        }
                        else
                        {
                            for (std::size_t k = 0U; k + 1U < kfs.size(); ++k)
                            {
                                if (sample_t >= kfs[k].time_seconds &&
                                    sample_t <= kfs[k + 1U].time_seconds)
                                {
                                    i0 = k;
                                    i1 = k + 1U;
                                    const float span =
                                        kfs[i1].time_seconds - kfs[i0].time_seconds;
                                    alpha = (span > 1.0e-5F)
                                        ? std::clamp((sample_t - kfs[i0].time_seconds) / span,
                                              0.0F, 1.0F)
                                        : 0.0F;
                                    break;
                                }
                            }
                        }
                    }

                    const asset::CookedAnimationKeyframeIR& kf0 = kfs[i0];
                    const asset::CookedAnimationKeyframeIR& kf1 = kfs[i1];
                    std::array<float, 3U> trans{
                        kf0.translation[0U] + (kf1.translation[0U] - kf0.translation[0U]) * alpha,
                        kf0.translation[1U] + (kf1.translation[1U] - kf0.translation[1U]) * alpha,
                        kf0.translation[2U] + (kf1.translation[2U] - kf0.translation[2U]) * alpha,
                    };
                    // Preserve bind-pose bone offset on non-root bones when clip track omits translation.
                    const asset::Matrix4x4IR& bind_local =
                        model.skeleton->joints[track.joint_index].local_bind_transform;
                    if (track.joint_index > 0U &&
                        std::fabs(trans[0U]) < 1.0e-6F &&
                        std::fabs(trans[1U]) < 1.0e-6F &&
                        std::fabs(trans[2U]) < 1.0e-6F)
                    {
                        trans = {
                            bind_local.row_major[3U],
                            bind_local.row_major[7U],
                            bind_local.row_major[11U],
                        };
                    }
                    std::array<float, 4U> q1 = kf1.rotation_xyzw;
                    const float qdot =
                        kf0.rotation_xyzw[0U] * q1[0U] + kf0.rotation_xyzw[1U] * q1[1U] +
                        kf0.rotation_xyzw[2U] * q1[2U] + kf0.rotation_xyzw[3U] * q1[3U];
                    if (qdot < 0.0F)
                    {
                        for (float& c : q1)
                            c = -c;
                    }
                    const std::array<float, 4U> rot{
                        kf0.rotation_xyzw[0U] + (q1[0U] - kf0.rotation_xyzw[0U]) * alpha,
                        kf0.rotation_xyzw[1U] + (q1[1U] - kf0.rotation_xyzw[1U]) * alpha,
                        kf0.rotation_xyzw[2U] + (q1[2U] - kf0.rotation_xyzw[2U]) * alpha,
                        kf0.rotation_xyzw[3U] + (q1[3U] - kf0.rotation_xyzw[3U]) * alpha,
                    };
                    const std::array<float, 3U> scl{
                        kf0.scale[0U] + (kf1.scale[0U] - kf0.scale[0U]) * alpha,
                        kf0.scale[1U] + (kf1.scale[1U] - kf0.scale[1U]) * alpha,
                        kf0.scale[2U] + (kf1.scale[2U] - kf0.scale[2U]) * alpha,
                    };
                    anim_local[track.joint_index] = ComposeTrsMat4(trans, rot, scl);
                }
            }

            for (std::size_t j = 0U; j < joint_count; ++j)
            {
                const asset::JointIR& joint = model.skeleton->joints[j];
                if (joint.parent_index.has_value() && *joint.parent_index < j)
                    anim_global[j] = MultiplyMat4(anim_global[*joint.parent_index], anim_local[j]);
                else
                    anim_global[j] = anim_local[j];
                skin_palette[j] = MultiplyMat4(anim_global[j], inv_bind_global[j]);
            }

            for (std::size_t v = 0U; v < vert_count; ++v)
            {
                const asset::SkinInfluenceIR& inf = (*model.skin_influences)[v];
                const std::size_t used = std::min<std::size_t>(
                    inf.used_influences, asset::kMaximumSkinInfluencesPerVertex);
                if (used == 0U)
                    continue;
                double bx = 0.0;
                double by = 0.0;
                double bz = 0.0;
                double wsum = 0.0;
                for (std::size_t k = 0U; k < used; ++k)
                {
                    const float w = inf.weights[k];
                    const std::uint32_t j = inf.joint_indices[k];
                    if (!std::isfinite(w) || !(w > 0.0F) || j >= joint_count)
                        continue;
                    const asset::Float3IR tp =
                        TransformPointMat4(skin_palette[j], model.mesh.positions[v]);
                    if (!std::isfinite(tp.x) || !std::isfinite(tp.y) || !std::isfinite(tp.z))
                        continue;
                    bx += static_cast<double>(tp.x) * w;
                    by += static_cast<double>(tp.y) * w;
                    bz += static_cast<double>(tp.z) * w;
                    wsum += w;
                }
                if (wsum > 1.0e-5)
                {
                    const float rx = static_cast<float>(bx / wsum);
                    const float ry = static_cast<float>(by / wsum);
                    const float rz = static_cast<float>(bz / wsum);
                    if (std::isfinite(rx) && std::isfinite(ry) && std::isfinite(rz))
                        out.positions[v] = {.x = rx, .y = ry, .z = rz};
                }
            }
        }

        const float cx = 0.5F * (min_x + max_x);
        const float cy = 0.5F * (min_y + max_y);
        const float extent_x = max_x - min_x;
        const float extent_y = max_y - min_y;
        const float extent_z = max_z - min_z;
        const float max_extent = std::max({extent_x, extent_y, extent_z});
        const float norm_scale = (max_extent > 1.0e-4F) ? (target_height / max_extent) : 1.0F;
        for (asset::Float3IR& p : out.positions)
        {
            p.x = (p.x - cx) * norm_scale;
            p.y = (p.y - cy) * norm_scale;
            p.z = (p.z - min_z) * norm_scale;
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                return std::nullopt;
        }

        out.uvs.reserve(vert_count);
        for (const asset::Float3IR& p : out.positions)
        {
            out.uvs.push_back(std::array<float, 2U>{
                std::clamp(0.5F + p.x * 0.5F, 0.0F, 1.0F),
                std::clamp(1.0F - (p.z / target_height), 0.0F, 1.0F),
            });
        }
        out.indices = model.mesh.triangle_indices;
        return out;
    }
    catch (...)
    {
        return std::nullopt;
    }
}

// Update the presentation's owned list directly. Constructing a temporary
// fixed-capacity list and its expected return can exhaust a Debug thread stack.
[[nodiscard]] std::expected<void, std::string> AssignValidatedRenderMeshDrawList(
    runtime::RenderMeshDrawList& target,
    const std::span<const runtime::RenderMeshDrawCommand> commands,
    const std::string_view error_prefix)
{
    const auto created = target.Assign(commands);
    if (!created)
    {
        return std::unexpected(
            std::string(error_prefix) +
            std::string(runtime::RenderMeshDrawListErrorCodeName(
                created.error().code)));
    }
    return {};
}

[[nodiscard]] std::optional<asset::Float3IR> TransformPointByRowMajorMatrix(
    const asset::Matrix4x4IR& m, const asset::Float3IR& p) noexcept
{
    const auto& a = m.row_major;
    const double x = static_cast<double>(p.x);
    const double y = static_cast<double>(p.y);
    const double z = static_cast<double>(p.z);
    const double ox = static_cast<double>(a[0U]) * x + static_cast<double>(a[1U]) * y +
                      static_cast<double>(a[2U]) * z + static_cast<double>(a[3U]);
    const double oy = static_cast<double>(a[4U]) * x + static_cast<double>(a[5U]) * y +
                      static_cast<double>(a[6U]) * z + static_cast<double>(a[7U]);
    const double oz = static_cast<double>(a[8U]) * x + static_cast<double>(a[9U]) * y +
                      static_cast<double>(a[10U]) * z + static_cast<double>(a[11U]);
    const double ow = static_cast<double>(a[12U]) * x + static_cast<double>(a[13U]) * y +
                      static_cast<double>(a[14U]) * z + static_cast<double>(a[15U]);
    if (!std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(oz) ||
        !std::isfinite(ow) || std::fabs(ow) <= 1e-12)
    {
        return std::nullopt;
    }
    const double inv_w = 1.0 / ow;
    const asset::Float3IR out{
        .x = static_cast<float>(ox * inv_w),
        .y = static_cast<float>(oy * inv_w),
        .z = static_cast<float>(oz * inv_w),
    };
    if (!IsFinitePoint(out))
        return std::nullopt;
    return out;
}

[[nodiscard]] std::string_view ExtractLevelCodeFromDataHogPath(
    const std::string_view game_path) noexcept
{
    constexpr std::string_view kPrefix = "GAMEDATA/";
    if (game_path.size() <= kPrefix.size())
        return {};
    for (std::size_t i = 0U; i < kPrefix.size(); ++i)
    {
        char ch = game_path[i];
        if (ch >= 'a' && ch <= 'z')
            ch = static_cast<char>(ch - ('a' - 'A'));
        if (ch != kPrefix[i])
            return {};
    }
    const std::string_view rest = game_path.substr(kPrefix.size());
    const std::size_t slash = rest.find('/');
    if (slash == std::string_view::npos || slash == 0U)
        return {};
    return rest.substr(0U, slash);
}

constexpr std::size_t kMaximumSandboxAvailableLevels = 128U;

[[nodiscard]] std::vector<std::string> CollectAvailableSandboxLevelCodes(
    const content::GameDataService& game_data)
{
    std::vector<std::string> codes;
    auto listed = game_data.ListAvailableLevels();
    if (!listed)
        return codes;
    codes.reserve(std::min(listed->size(), kMaximumSandboxAvailableLevels));
    for (const content::AvailableLevelInfo& info : *listed)
    {
        if (info.is_complete() && !info.level_code.empty())
            codes.push_back(info.level_code);
    }
    std::sort(codes.begin(), codes.end());
    codes.erase(std::unique(codes.begin(), codes.end()), codes.end());
    if (codes.size() > kMaximumSandboxAvailableLevels)
        codes.resize(kMaximumSandboxAvailableLevels);
    return codes;
}

[[nodiscard]] std::uint32_t FindSandboxLevelCodeIndex(
    const std::vector<std::string>& available_codes,
    const std::string_view active_code) noexcept
{
    for (std::size_t i = 0U; i < available_codes.size(); ++i)
    {
        if (available_codes[i] == active_code)
            return static_cast<std::uint32_t>(i);
    }
    return 0U;
}
} // namespace

std::expected<std::unique_ptr<OmegaApp::DiagnosticScenePresentation>, std::string>
OmegaApp::BuildDiagnosticScenePresentation(
    SdlGpuHost& host, const asset::SceneIR& scene,
    const runtime::RenderMeshRasterMode raster_mode,
    const bool box_project_uvs,
    const runtime::RenderTextureHandle surface_texture)
{
    static_assert(sizeof(std::unique_ptr<DiagnosticScenePresentation>) <
                  sizeof(DiagnosticScenePresentation));
    if (raster_mode != runtime::RenderMeshRasterMode::Fill &&
        raster_mode != runtime::RenderMeshRasterMode::Wireframe)
    {
        return std::unexpected(
            std::string{"diagnostic scene raster mode is invalid"});
    }
    if (scene.render_meshes.empty() != scene.mesh_instances.empty())
    {
        return std::unexpected(
            std::string{"diagnostic scene mesh and instance ownership is inconsistent"});
    }
    constexpr std::size_t maximum_environment_meshes =
        runtime::kMaximumRenderMeshDrawsPerFrame - 1U;
    if (scene.render_meshes.size() > maximum_environment_meshes ||
        scene.mesh_instances.size() > maximum_environment_meshes)
    {
        return std::unexpected(
            std::string{"diagnostic scene exceeds renderer command capacity"});
    }

    std::vector<asset::Matrix4x4IR> object_to_clip;
    try
    {
        object_to_clip.resize(scene.mesh_instances.size());
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"diagnostic scene transform scratch allocation failed"});
    }
    for (std::size_t instance_index = 0U;
         instance_index < scene.mesh_instances.size(); ++instance_index)
    {
        const asset::SceneMeshInstanceIR& instance =
            scene.mesh_instances[instance_index];
        if (instance.render_mesh_index >= scene.render_meshes.size())
        {
            return std::unexpected(
                std::string{"diagnostic scene instance references an unavailable mesh"});
        }
        auto composed = runtime::ComposeObjectToClip(
            scene.camera, instance.local_to_world);
        if (!composed)
        {
            return std::unexpected(
                std::string{"diagnostic scene transform is non-finite"});
        }
        object_to_clip[instance_index] = *composed;
    }

    std::unique_ptr<DiagnosticScenePresentation> presentation{
        new (std::nothrow) DiagnosticScenePresentation{}};
    if (!presentation)
    {
        return std::unexpected(
            std::string{"diagnostic scene presentation allocation failed"});
    }
    if (scene.render_meshes.empty())
    {
        return std::expected<std::unique_ptr<DiagnosticScenePresentation>, std::string>{
            std::in_place, std::move(presentation)};
    }

    auto actor_mesh = runtime::BuildProjectDiagnosticActorMesh();
    if (!actor_mesh)
    {
        return std::unexpected("diagnostic actor mesh creation failed: " +
                               std::string(actor_mesh.error()));
    }
    const auto actor_object_to_clip = runtime::ComposeObjectToClip(
        scene.camera,
        PlanProjectDiagnosticActorMeshTransform(simulation::Position3{}));
    if (!actor_object_to_clip)
    {
        return std::unexpected(
            std::string{"diagnostic scene transform is non-finite"});
    }
    presentation->camera = scene.camera;

    DiagnosticSceneRollbackGuard rollback(
        host, presentation->mesh_handles, presentation->mesh_count);
    for (const asset::RenderMeshIR& mesh : scene.render_meshes)
    {
        std::expected<runtime::RenderMeshHandle, std::string> uploaded =
            std::unexpected(std::string{"diagnostic scene mesh upload uninitialized"});
        if (box_project_uvs)
        {
            auto projected = runtime::BuildBoxProjectedMeshGeometry(
                mesh.positions, mesh.triangle_indices, 0.125F);
            if (!projected)
            {
                return std::unexpected(
                    "diagnostic scene box-projected mesh failed: " + projected.error());
            }
            uploaded = host.UploadRenderMesh(runtime::RenderMeshUploadView{
                .positions = projected->positions,
                .triangle_indices = projected->triangle_indices,
                .uvs = projected->uvs,
            });
        }
        else
        {
            uploaded = host.UploadRenderMesh(mesh);
        }
        if (!uploaded)
        {
            return std::unexpected(
                "diagnostic scene mesh upload failed: " + uploaded.error());
        }
        presentation->mesh_handles[presentation->mesh_count++] = *uploaded;
    }

    const bool use_shaded_surface =
        box_project_uvs && surface_texture.valid() &&
        raster_mode == runtime::RenderMeshRasterMode::Fill;
    try
    {
        presentation->draw_command_scratch.resize(scene.mesh_instances.size() + 1U);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"diagnostic scene draw-command scratch allocation failed"});
    }
    auto& commands = presentation->draw_command_scratch;
    for (std::size_t instance_index = 0U;
         instance_index < scene.mesh_instances.size(); ++instance_index)
    {
        const asset::SceneMeshInstanceIR& instance =
            scene.mesh_instances[instance_index];
        commands[instance_index] = runtime::RenderMeshDrawCommand{
            .mesh = presentation->mesh_handles[instance.render_mesh_index],
            .object_to_clip = object_to_clip[instance_index],
            .color = use_shaded_surface
                ? runtime::RenderMeshColorRgba8{
                      .red = 232U,
                      .green = 240U,
                      .blue = 248U,
                      .alpha = 255U,
                  }
                : runtime::RenderMeshColorRgba8{
                      .red = 112U,
                      .green = 220U,
                      .blue = 255U,
                      .alpha = 255U,
                  },
            .raster_mode = raster_mode,
            .texture = use_shaded_surface ? surface_texture
                                          : runtime::RenderTextureHandle{},
        };
    }
    auto created_environment_draw_list = AssignValidatedRenderMeshDrawList(
        presentation->environment_draw_list,
        std::span<const runtime::RenderMeshDrawCommand>{
            commands.data(), scene.mesh_instances.size()},
        "diagnostic scene draw-list creation failed: ");
    if (!created_environment_draw_list)
    {
        return std::unexpected(std::move(created_environment_draw_list.error()));
    }
    presentation->environment_command_count = scene.mesh_instances.size();

    auto uploaded_actor = host.UploadRenderMesh(*actor_mesh);
    if (!uploaded_actor)
    {
        return std::unexpected(
            "diagnostic actor mesh upload failed: " + uploaded_actor.error());
    }
    presentation->actor_mesh_handle = *uploaded_actor;
    presentation->mesh_handles[presentation->mesh_count++] = *uploaded_actor;
    commands[scene.mesh_instances.size()] = runtime::RenderMeshDrawCommand{
        .mesh = presentation->actor_mesh_handle,
        .object_to_clip = *actor_object_to_clip,
        .color = kDiagnosticActorMeshColor,
        .raster_mode = runtime::RenderMeshRasterMode::Fill,
    };
    auto created_draw_list = AssignValidatedRenderMeshDrawList(
        presentation->draw_list,
        std::span<const runtime::RenderMeshDrawCommand>{
            commands.data(), scene.mesh_instances.size() + 1U},
        "diagnostic scene draw-list creation failed: ");
    if (!created_draw_list)
    {
        return std::unexpected(std::move(created_draw_list.error()));
    }
    rollback.Dismiss();
    return std::expected<std::unique_ptr<DiagnosticScenePresentation>, std::string>{
        std::in_place, std::move(presentation)};
}

std::expected<OmegaApp::SandboxBoxProjectedMesh, std::string>
OmegaApp::BuildSandboxBoxProjectedMesh(
    const std::span<const asset::Float3IR> positions,
    const std::span<const std::uint32_t> triangle_indices,
    const float uv_scale)
{
    if (positions.empty() || triangle_indices.size() < 3U ||
        (triangle_indices.size() % 3U) != 0U)
    {
        return std::unexpected(
            std::string{"3D sandbox box-projected mesh input is empty or misaligned"});
    }
    if (!std::isfinite(uv_scale) || !(uv_scale > 0.0F))
    {
        return std::unexpected(
            std::string{"3D sandbox box-projected UV scale must be finite and positive"});
    }
    constexpr std::size_t kMaxUnindexedVertices =
        static_cast<std::size_t>(runtime::RenderMeshPoolConfig{}.maximum_resident_positions);
    if (triangle_indices.size() > kMaxUnindexedVertices)
    {
        return std::unexpected(
            std::string{"3D sandbox box-projected mesh exceeds vertex budget"});
    }

    try
    {
        SandboxBoxProjectedMesh out;
        out.positions.reserve(triangle_indices.size());
        out.uvs.reserve(triangle_indices.size());
        out.triangle_indices.reserve(triangle_indices.size());

        for (std::size_t i = 0U; i < triangle_indices.size(); i += 3U)
        {
            const std::uint32_t i0 = triangle_indices[i + 0U];
            const std::uint32_t i1 = triangle_indices[i + 1U];
            const std::uint32_t i2 = triangle_indices[i + 2U];
            if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size())
            {
                return std::unexpected(
                    std::string{"3D sandbox box-projected mesh index out of range"});
            }
            const asset::Float3IR& p0 = positions[i0];
            const asset::Float3IR& p1 = positions[i1];
            const asset::Float3IR& p2 = positions[i2];
            if (!IsFinitePoint(p0) || !IsFinitePoint(p1) || !IsFinitePoint(p2))
            {
                return std::unexpected(
                    std::string{"3D sandbox box-projected mesh vertex is non-finite"});
            }

            const double e1x = static_cast<double>(p1.x) - static_cast<double>(p0.x);
            const double e1y = static_cast<double>(p1.y) - static_cast<double>(p0.y);
            const double e1z = static_cast<double>(p1.z) - static_cast<double>(p0.z);
            const double e2x = static_cast<double>(p2.x) - static_cast<double>(p0.x);
            const double e2y = static_cast<double>(p2.y) - static_cast<double>(p0.y);
            const double e2z = static_cast<double>(p2.z) - static_cast<double>(p0.z);
            const double nx = e1y * e2z - e1z * e2y;
            const double ny = e1z * e2x - e1x * e2z;
            const double nz = e1x * e2y - e1y * e2x;
            const double ax = std::fabs(nx);
            const double ay = std::fabs(ny);
            const double az = std::fabs(nz);

            // Project each triangle along the two non-dominant axes of its face normal:
            // |nx| -> (y, z), |ny| -> (x, z), |nz| (or degenerate fallback) -> (x, y).
            const int axis =
                (std::isfinite(ax) && std::isfinite(ay) && std::isfinite(az))
                    ? ((ax >= ay && ax >= az && ax > 1e-12)
                            ? 0
                            : ((ay >= ax && ay >= az && ay > 1e-12) ? 1 : 2))
                    : 2;

            const auto project = [axis, uv_scale](const asset::Float3IR& p) -> std::array<float, 2> {
                float u = 0.0F;
                float v = 0.0F;
                if (axis == 0)
                {
                    u = p.y * uv_scale;
                    v = p.z * uv_scale;
                }
                else if (axis == 1)
                {
                    u = p.x * uv_scale;
                    v = p.z * uv_scale;
                }
                else
                {
                    u = p.x * uv_scale;
                    v = p.y * uv_scale;
                }
                return std::array<float, 2>{
                    std::isfinite(u) ? u : 0.0F,
                    std::isfinite(v) ? v : 0.0F,
                };
            };

            const std::uint32_t base = static_cast<std::uint32_t>(out.positions.size());
            out.positions.push_back(p0);
            out.positions.push_back(p1);
            out.positions.push_back(p2);
            out.uvs.push_back(project(p0));
            out.uvs.push_back(project(p1));
            out.uvs.push_back(project(p2));
            out.triangle_indices.push_back(base + 0U);
            out.triangle_indices.push_back(base + 1U);
            out.triangle_indices.push_back(base + 2U);
        }
        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"3D sandbox box-projected mesh allocation failed"});
    }
}

namespace
{
// Outlined so the Debug frames of the deep scene-build chain carry none of this.
// Directory-only listing of one level's clips for the offline inspector. Failure
// leaves `dest` empty and sets `failed`; a capped listing sets `truncated`.
void IndexLevelAudioForInspector(const content::GameDataService& game_data,
    const std::string_view level_code, std::optional<content::LevelAudioIndex>& dest,
    bool& truncated, bool& failed)
{
    auto index = game_data.IndexLevelAudio(level_code);
    if (!index)
    {
        failed = true;
        return;
    }
    truncated |= index->truncated();
    dest.emplace(std::move(*index));
}

// Copies the references into the scene and sizes the preview list. A copy failure
// leaves the page empty rather than refusing to open the level.
void AdoptLevelAudioIndex(std::optional<content::LevelAudioIndex>& dest,
    LevelAudioPreview& preview, const std::optional<content::LevelAudioIndex>& source) noexcept
{
    try
    {
        dest = source;
        preview.SetCount(dest ? dest->size() : 0U);
    }
    catch (const std::bad_alloc&)
    {
        dest.reset();
        preview.SetCount(0U);
    }
}

// Releases every texture still listed in `handles` unless dismissed. Ownership moves out by
// clearing the vector, so a guard that outlives the transfer releases nothing.
class LevelTextureRollbackGuard final
{
public:
    LevelTextureRollbackGuard(
        SdlGpuHost& host, std::vector<runtime::RenderTextureHandle>& handles) noexcept
        : host_(&host), handles_(&handles)
    {
    }
    LevelTextureRollbackGuard(const LevelTextureRollbackGuard&) = delete;
    LevelTextureRollbackGuard& operator=(const LevelTextureRollbackGuard&) = delete;

    ~LevelTextureRollbackGuard() noexcept
    {
        if (!active_)
            return;
        while (!handles_->empty())
        {
            const runtime::RenderTextureHandle handle = handles_->back();
            handles_->pop_back();
            try
            {
                static_cast<void>(host_->ReleaseTexture(handle));
            }
            catch (...)
            {
                // The host stays authoritative and retries any surviving backend resource.
            }
        }
    }

    void Dismiss() noexcept { active_ = false; }

private:
    SdlGpuHost* host_ = nullptr;
    std::vector<runtime::RenderTextureHandle>* handles_ = nullptr;
    bool active_ = true;
};

// Counters for one ordered texture upload. `error` is set when the upload stopped before
// `limit`; the surface that failed is then `handles.size()`.
struct LevelTextureUpload
{
    std::uint32_t mip_textures = 0U;
    std::uint32_t mip_levels = 0U;
    std::uint32_t mip_omitted = 0U;
    std::uint64_t mip_logical_bytes = 0U;
    std::optional<std::string> error;
};

// The one level-texture upload shared by the 3D sandbox and the plain mounted-level scene.
// Uploads surfaces [0, limit) in order, appending one handle per success (slot == surface
// ordinal), and stops at the first rejected base. Lower levels never crowd out a later base:
// each surface may only use the bytes left after reserving every remaining base. A backend that
// rejects the larger allocation keeps the base drawable. Reserves before the first upload, so
// a bad_alloc leaves `handles` empty; any later throw leaves the guarded handles listed.
[[nodiscard]] LevelTextureUpload UploadLevelTextures(SdlGpuHost& host,
    const std::vector<SandboxSurface>& surfaces, const std::size_t limit,
    std::vector<runtime::RenderTextureHandle>& handles)
{
    LevelTextureUpload stats;
    handles.reserve(limit);
    auto spare_bytes = host.AvailableTextureBytes();
    for (std::size_t i = 0U; i < limit; ++i)
    {
        const auto& surface = surfaces[i];
        spare_bytes -= std::min<std::uint64_t>(spare_bytes, surface.base.rgba8_pixels.size());
        stats.mip_omitted += static_cast<std::uint32_t>(surface.lower.size());
    }
    for (std::size_t i = 0U; i < limit; ++i)
    {
        const auto& surface = surfaces[i];
        const auto& base = surface.base;
        std::array<runtime::Rgba8TextureMipView, runtime::kMaximumRenderTextureMipCount - 1U>
            lower{};
        std::size_t count = 0U;
        std::uint64_t bytes = 0U;
        for (const auto& image : surface.lower)
        {
            if (count == lower.size() || image.rgba8_pixels.size() > spare_bytes - bytes)
                break;
            lower[count++] = {image.width, image.height,
                std::as_bytes(std::span(image.rgba8_pixels))};
            bytes += image.rgba8_pixels.size();
        }
        runtime::Rgba8TextureUploadView upload{
            .width = base.width,
            .height = base.height,
            .pixels = std::as_bytes(std::span(base.rgba8_pixels)),
            .lower_levels = std::span(lower).first(count),
        };
        auto uploaded = host.UploadRgba8Texture(upload);
        if (!uploaded && count != 0U)
        {
            // A backend can reject the larger allocation. The failed reservation has rolled
            // back, so keep the base drawable.
            upload.lower_levels = {};
            uploaded = host.UploadRgba8Texture(upload);
            count = 0U;
            bytes = 0U;
        }
        if (!uploaded)
        {
            stats.error = std::move(uploaded.error());
            break;
        }
        handles.push_back(*uploaded);
        if (count != 0U)
        {
            spare_bytes -= bytes;
            ++stats.mip_textures;
            stats.mip_levels += static_cast<std::uint32_t>(count);
            stats.mip_logical_bytes += bytes;
            stats.mip_omitted -= static_cast<std::uint32_t>(count);
        }
    }
    return stats;
}
} // namespace

struct OmegaApp::LoadedLevelSandboxAssets
{
    struct BatchedVisualMesh
    {
        std::vector<asset::Float3IR> positions;
        std::vector<std::array<float, 2>> uvs;
        std::vector<asset::Float3IR> vertex_colors;
        std::vector<std::uint32_t> indices;
        std::uint16_t texture_slot = 0U;
        std::uint32_t source_mesh_count = 0U;
        runtime::RenderMeshBlendMode blend_mode = runtime::RenderMeshBlendMode::OpaqueCutout;
        bool fog_enabled = true;
    };

    std::vector<SandboxSurface> environment_textures;
    std::vector<asset::MonoPcm16IR> audio_clips;
    // Offline inspector only: directory-only references to every clip of the mounted level.
    // Independent of the eager gameplay search above. Never decoded here.
    std::optional<content::LevelAudioIndex> audio_index;
    std::uint32_t mounted_audio_examined = 0U;
    std::uint32_t mounted_audio_decoded = 0U;
    std::uint32_t mounted_audio_eligible = 0U;
    bool mounted_audio_truncated = false;
    bool mounted_audio_read_failed = false;
    std::vector<BatchedVisualMesh> vum_render_batches;
    bool vum_has_vertex_lighting = false;
    std::uint32_t vum_matched_texture_count = 0U;
    std::uint32_t requested_texture_count = 0U;
    std::uint32_t vum_matched_mesh_count = 0U;
    std::uint32_t vum_rendered_cell_count = 0U;
    // Source manifest ordinals of cells that contributed to the published
    // visual batches. Identity survives regrouping meshes by texture.
    std::vector<std::uint8_t> vum_rendered_source_cells;
    std::uint32_t provisional_visual_mesh_count = 0U;
    std::uint32_t provisional_visual_decoded_cells = 0U;
    std::uint32_t provisional_visual_total_cells = 0U;
    std::uint32_t provisional_pop_npc_spawn_count = 0U;
    std::uint32_t provisional_pop_nav_node_count = 0U;
    std::vector<retail::PopNpcSpawn> provisional_pop_npc_spawns;
    std::vector<retail::PopNavNode> provisional_pop_nav_nodes;
    bool has_pop_atmosphere = false;
    runtime::RenderSceneAtmosphere pop_atmosphere{};
    std::optional<runtime::RenderClearColorRgba8> pop_clear_color{};
    std::vector<retail::PopCameraPlacement> pop_cameras;
    std::vector<retail::PopPointLight> pop_point_lights;
    std::optional<content::LoadedSkinnedActorBundle> iso_actor_bundle;
    std::string active_level_code;
};

std::unique_ptr<OmegaApp::LoadedLevelSandboxAssets>
OmegaApp::BuildLoadedLevelSandboxAssetsFromParts(
    const content::GameDataService* const game_data,
    const asset::LevelManifestIR* const manifest,
    const content::LevelTextureStore* const tex_store_arg,
    const runtime::CookedSandboxScene* const cooked_scene,
    runtime::LogService* const log,
    const asset::CookedAssetPackage* const cooked_package,
    const asset::LevelContentIR* const level_content, const bool preview_audio,
    const bool visual_only)
{
    try
    {
        std::unique_ptr<LoadedLevelSandboxAssets> result{
            new (std::nothrow) LoadedLevelSandboxAssets{}};
        if (!result)
            return nullptr;

        // Case A: Live GameDataService level content (mounted ISO9660 or directory).
        if (cooked_scene == nullptr && game_data != nullptr && manifest != nullptr)
        {
            const std::string_view level_code = ExtractLevelCodeFromDataHogPath(
                manifest->data_hog_source.game_path);
            if (!level_code.empty())
            {
                result->active_level_code.assign(level_code);
                if (visual_only)
                {
                    // The textured level scene needs neither audio cues nor spawns.
                }
                else if (auto audio = game_data->LoadLevelAudioCues(level_code))
                {
                    result->mounted_audio_examined = audio->examined;
                    result->mounted_audio_decoded = audio->decoded;
                    result->mounted_audio_eligible = audio->eligible;
                    result->mounted_audio_truncated = audio->truncated;
                    result->mounted_audio_read_failed = audio->read_failed;
                    result->audio_clips.reserve(audio->clips.size());
                    for (asset::MonoPcm16IR& clip : audio->clips)
                    {
                        if (!clip.samples.empty())
                            result->audio_clips.push_back(std::move(clip));
                    }
                }
                else
                {
                    result->mounted_audio_read_failed = true;
                }
                if (preview_audio)
                {
                    // Listing the clips is independent of the eager gameplay search: it
                    // reaches clips beyond that window and survives its decode failures.
                    IndexLevelAudioForInspector(*game_data, level_code, result->audio_index,
                        result->mounted_audio_truncated, result->mounted_audio_read_failed);
                }
                if (!visual_only)
                {
                    if (auto pop = game_data->LoadLevelGameObjects(level_code))
                    {
                        result->provisional_pop_npc_spawn_count =
                            static_cast<std::uint32_t>(pop->npc_spawns.size());
                        result->provisional_pop_nav_node_count =
                            static_cast<std::uint32_t>(pop->nav_nodes.size());
                        constexpr std::size_t kMaxRetainedPopNpcSpawns = 128U;
                        constexpr std::size_t kMaxRetainedPopNavNodes = 2048U;
                        const std::size_t retain_npcs = std::min(
                            pop->npc_spawns.size(), kMaxRetainedPopNpcSpawns);
                        result->provisional_pop_npc_spawns.reserve(retain_npcs);
                        for (std::size_t i = 0U; i < retain_npcs; ++i)
                        {
                            result->provisional_pop_npc_spawns.push_back(
                                std::move(pop->npc_spawns[i]));
                        }
                        const std::size_t retain_navs = std::min(
                            pop->nav_nodes.size(), kMaxRetainedPopNavNodes);
                        result->provisional_pop_nav_nodes.reserve(retain_navs);
                        for (std::size_t i = 0U; i < retain_navs; ++i)
                        {
                            result->provisional_pop_nav_nodes.push_back(
                                std::move(pop->nav_nodes[i]));
                        }
                        result->has_pop_atmosphere = true;
                        result->pop_atmosphere = BuildPopRenderAtmosphere(&*pop, false);
                        result->pop_clear_color = BuildPopSceneClearColor(&*pop);
                        CopyBoundedPopCameras(*pop, result->pop_cameras);
                        CopyBoundedPopPointLights(*pop, result->pop_point_lights);
                    }
                    if (auto actor_bundle = game_data->LoadSkinnedActorBundle(level_code))
                    {
                        if (!actor_bundle->model.mesh.positions.empty() &&
                            !actor_bundle->model.mesh.triangle_indices.empty())
                        {
                            result->iso_actor_bundle = std::move(*actor_bundle);
                        }
                    }
                }
            }

            std::uint32_t visual_empty_cells = 0U;
            std::uint32_t visual_unsupported_cells = 0U;
            std::uint32_t visual_malformed_cells = 0U;
            std::uint64_t visual_limit_skipped_cells = 0U;
            std::uint32_t visual_rejected_cells = 0U;
            if (auto diag = game_data->LoadLevelVisualGeometryDiagnostic(*manifest))
            {
                result->provisional_visual_decoded_cells = diag->decoded_cells;
                result->provisional_visual_total_cells = diag->total_manifest_cells;
                visual_unsupported_cells = diag->unsupported_variant_cells;
                visual_malformed_cells = diag->malformed_cells;
                visual_limit_skipped_cells = diag->limit_skipped_cells;

                const auto* const catalogs =
                    level_content != nullptr
                        ? &level_content->material_catalogs.terrain_cells
                        : nullptr;
                const auto* const tex_store =
                    (tex_store_arg != nullptr && tex_store_arg->size() > 0U)
                        ? tex_store_arg
                        : nullptr;
                const std::optional<content::LevelTextureNameCandidatePolicy> lookup_policy =
                    tex_store != nullptr
                        ? std::optional<content::LevelTextureNameCandidatePolicy>{
                              content::LevelTextureNameCandidatePolicy::
                                  NormalizedExactThenOneTerminalExtensionElision}
                        : std::nullopt;

                content::LevelRenderBridgeLimits remaining_limits =
                    content::kLevelRenderBridgeHardLimits;
                std::uint32_t empty_cells = 0U;
                std::uint32_t rejected_cells = 0U;
                std::uint32_t bridge_limit_skipped_cells = 0U;
                std::uint64_t validated_meshes = 0U;
                std::uint64_t matched_mesh_count = 0U;
                std::unordered_map<std::size_t, std::uint64_t> tex_triangle_weights;
                std::vector<content::OwnedTexturedMeshGeometry> collected_vum_meshes;
                std::vector<std::uint32_t> collected_source_cells;

                for (std::size_t i = 0U; i < diag->geometry.terrain_cells.size(); ++i)
                {
                    const retail::VumVisualGeometryIR& cell =
                        diag->geometry.terrain_cells[i];
                    if (cell.meshes.empty())
                    {
                        ++empty_cells;
                        continue;
                    }
                    if (remaining_limits.max_meshes == 0U ||
                        remaining_limits.max_vertices == 0U ||
                        remaining_limits.max_indices == 0U ||
                        remaining_limits.max_output_bytes == 0U)
                    {
                        ++bridge_limit_skipped_cells;
                        continue;
                    }
                    if (i >= diag->decoded_cell_indices.size() ||
                        diag->decoded_cell_indices[i] >= manifest->terrain_cells.size())
                    {
                        ++rejected_cells;
                        continue;
                    }
                    const std::size_t manifest_cell_idx = diag->decoded_cell_indices[i];
                    const asset::MaterialCatalogIR* const cell_catalog =
                        (catalogs != nullptr && manifest_cell_idx < catalogs->size())
                            ? &(*catalogs)[manifest_cell_idx]
                            : nullptr;
                    auto built = content::BuildLevelRenderMeshes(
                        cell, cell_catalog, tex_store, lookup_policy, remaining_limits);
                    if (!built)
                    {
                        if (built.error().code ==
                            content::LevelRenderBridgeErrorCode::LimitExceeded)
                        {
                            ++bridge_limit_skipped_cells;
                        }
                        else
                        {
                            ++rejected_cells;
                        }
                        continue;
                    }

                    const std::uint64_t meshes_used =
                        static_cast<std::uint64_t>(built->size());
                    std::uint64_t verts_used = 0U;
                    std::uint64_t indices_used = 0U;
                    std::uint64_t bytes_used = 0U;
                    for (content::OwnedTexturedMeshGeometry& mesh : *built)
                    {
                        const std::uint64_t v_count =
                            static_cast<std::uint64_t>(mesh.positions.size());
                        const std::uint64_t i_count =
                            static_cast<std::uint64_t>(mesh.indices.size());
                        verts_used += v_count;
                        indices_used += i_count;
                        bytes_used +=
                            static_cast<std::uint64_t>(
                                sizeof(content::OwnedTexturedMeshGeometry)) +
                            v_count * static_cast<std::uint64_t>(sizeof(asset::Float3IR)) +
                            static_cast<std::uint64_t>(mesh.uvs.size()) *
                                static_cast<std::uint64_t>(sizeof(std::array<float, 2>)) +
                            static_cast<std::uint64_t>(mesh.colors.size()) *
                                static_cast<std::uint64_t>(sizeof(asset::Float3IR)) +
                            i_count * static_cast<std::uint64_t>(sizeof(std::uint32_t)) +
                            static_cast<std::uint64_t>(mesh.material_name.size());
                        if (mesh.texture_index.has_value())
                        {
                            ++matched_mesh_count;
                            const std::uint64_t tri_weight =
                                std::max<std::uint64_t>(1ULL, i_count / 3ULL);
                            tex_triangle_weights[*mesh.texture_index] += tri_weight;
                        }
                        collected_vum_meshes.push_back(std::move(mesh));
                        collected_source_cells.push_back(diag->decoded_cell_indices[i]);
                    }
                    validated_meshes += meshes_used;
                    const auto deduct_sat = [](std::uint64_t& limit,
                                               const std::uint64_t used) noexcept {
                        limit = used >= limit ? 0ULL : (limit - used);
                    };
                    deduct_sat(remaining_limits.max_meshes, meshes_used);
                    deduct_sat(remaining_limits.max_vertices, verts_used);
                    deduct_sat(remaining_limits.max_indices, indices_used);
                    deduct_sat(remaining_limits.max_output_bytes, bytes_used);
                }

                result->provisional_visual_mesh_count = static_cast<std::uint32_t>(
                    std::min<std::uint64_t>(
                        validated_meshes, std::numeric_limits<std::uint32_t>::max()));
                visual_empty_cells = empty_cells;
                visual_rejected_cells = rejected_cells;
                visual_limit_skipped_cells += bridge_limit_skipped_cells;

                // Multiple decoded visual cells can include unresolved materials.
                // Keep their geometry when there is at least one real match.
                const bool activate_vum_rendering =
                    tex_store != nullptr && !collected_vum_meshes.empty() &&
                    (tex_triangle_weights.size() >= 2U ||
                     (tex_triangle_weights.size() >= 1U &&
                      diag->decoded_cells >= 2U &&
                      collected_vum_meshes.size() >= 2U));
                if (activate_vum_rendering)
                {
                    struct RankedTextureEntry
                    {
                        std::size_t store_index = 0U;
                        std::uint64_t triangle_weight = 0ULL;
                    };
                    struct SmallMatchedTexture
                    {
                        std::size_t store_index = 0U;
                        SandboxSurface texture;
                    };

                    std::vector<RankedTextureEntry> ranked_textures;
                    ranked_textures.reserve(tex_triangle_weights.size());
                    for (const auto& [store_idx, weight] : tex_triangle_weights)
                    {
                        ranked_textures.push_back(RankedTextureEntry{
                            .store_index = store_idx,
                            .triangle_weight = weight,
                        });
                    }
                    std::sort(ranked_textures.begin(), ranked_textures.end(),
                        [](const RankedTextureEntry& a,
                           const RankedTextureEntry& b) noexcept {
                            if (a.triangle_weight != b.triangle_weight)
                                return a.triangle_weight > b.triangle_weight;
                            return a.store_index < b.store_index;
                        });

                    std::vector<SandboxSurface> matched_textures;
                    std::unordered_map<std::size_t, std::uint16_t> store_to_slot;
                    std::vector<SmallMatchedTexture> small_matched;
                    matched_textures.reserve(std::min<std::size_t>(
                        ranked_textures.size(),
                        Sandbox3DState::kMaximumSandboxLevelTextures));

                    for (const RankedTextureEntry& entry : ranked_textures)
                    {
                        if (matched_textures.size() >=
                            Sandbox3DState::kMaximumSandboxLevelTextures)
                        {
                            break;
                        }
                        auto handle = tex_store->HandleAt(entry.store_index);
                        if (!handle)
                            continue;
                        auto loaded = tex_store->Load(*game_data, *handle);
                        if (!loaded)
                            continue;
                        auto expanded = TryExpandTextureForSandbox(loaded->storage, true);
                        if (!expanded)
                            continue;
                        if (expanded->base.width >= 32U && expanded->base.height >= 32U)
                        {
                            const auto slot =
                                static_cast<std::uint16_t>(matched_textures.size());
                            store_to_slot.emplace(entry.store_index, slot);
                            matched_textures.push_back(std::move(*expanded));
                        }
                        else if (small_matched.size() <
                                 Sandbox3DState::kMaximumSandboxLevelTextures)
                        {
                            small_matched.push_back(SmallMatchedTexture{
                                .store_index = entry.store_index,
                                .texture = std::move(*expanded),
                            });
                        }
                    }
                    for (SmallMatchedTexture& small_entry : small_matched)
                    {
                        if (matched_textures.size() >=
                            Sandbox3DState::kMaximumSandboxLevelTextures)
                        {
                            break;
                        }
                        const auto slot =
                            static_cast<std::uint16_t>(matched_textures.size());
                        store_to_slot.emplace(small_entry.store_index, slot);
                        matched_textures.push_back(std::move(small_entry.texture));
                    }

                    if (!matched_textures.empty())
                    {
                        const std::size_t slot_count = matched_textures.size();
                        constexpr std::size_t kBlendPassCount = 4U;
                        constexpr std::size_t kFogFlagCount = 2U;
                        const std::size_t stride = slot_count + 1U;
                        // Split buckets by (blend_pass, fog_flag, texture_slot) ordered
                        // OpaqueCutout -> AlphaBlend -> Additive -> Subtractive so opaque
                        // depth writes precede translucent/additive/subtractive passes while
                        // preserving per-batch PRIM.FGE fog control. Cascades cleanly to
                        // (blend_pass, texture_slot) or texture_slot-only if > 768 buckets.
                        std::vector<std::vector<const content::OwnedTexturedMeshGeometry*>>
                            full_buckets(kBlendPassCount * kFogFlagCount * stride);
                        std::vector<std::uint8_t> published_source_cells(
                            manifest->terrain_cells.size(), std::uint8_t{0U});
                        for (std::size_t mesh_index = 0U;
                             mesh_index < collected_vum_meshes.size(); ++mesh_index)
                        {
                            const auto& mesh = collected_vum_meshes[mesh_index];
                            if (mesh.positions.empty() || mesh.indices.empty() ||
                                mesh.positions.size() != mesh.uvs.size() ||
                                (mesh.indices.size() % 3U) != 0U)
                            {
                                continue;
                            }
                            std::size_t slot = slot_count;
                            if (mesh.texture_index.has_value())
                            {
                                const auto it = store_to_slot.find(*mesh.texture_index);
                                if (it != store_to_slot.end())
                                    slot = it->second;
                            }
                            const std::size_t pass_idx =
                                BlendModePassOrder(MapVumBlendHint(mesh.blend_hint));
                            const std::size_t fog_idx = mesh.gs_fog_enabled ? 1U : 0U;
                            full_buckets[(pass_idx * kFogFlagCount + fog_idx) * stride + slot]
                                .push_back(&mesh);
                            published_source_cells[collected_source_cells[mesh_index]] = 1U;
                        }

                        auto count_non_empty = [](const auto& vec) noexcept -> std::size_t {
                            std::size_t n = 0U;
                            for (const auto& b : vec)
                                if (!b.empty())
                                    ++n;
                            return n;
                        };

                        enum class BucketScheme : std::uint8_t
                        {
                            BlendAndFog = 0U,
                            BlendOnly = 1U,
                            SlotOnly = 2U,
                        };
                        BucketScheme scheme = BucketScheme::BlendAndFog;
                        std::size_t non_empty_buckets = count_non_empty(full_buckets);
                        std::vector<std::vector<const content::OwnedTexturedMeshGeometry*>>
                            reduced_buckets;
                        if (non_empty_buckets > Sandbox3DState::kMaximumSandboxEnvironmentMeshes)
                        {
                            scheme = BucketScheme::BlendOnly;
                            reduced_buckets.resize(kBlendPassCount * stride);
                            for (std::size_t p = 0U; p < kBlendPassCount; ++p)
                            {
                                for (std::size_t f = 0U; f < kFogFlagCount; ++f)
                                {
                                    for (std::size_t s = 0U; s < stride; ++s)
                                    {
                                        auto& src =
                                            full_buckets[(p * kFogFlagCount + f) * stride + s];
                                        auto& dst = reduced_buckets[p * stride + s];
                                        dst.insert(dst.end(), src.begin(), src.end());
                                    }
                                }
                            }
                            non_empty_buckets = count_non_empty(reduced_buckets);
                            if (non_empty_buckets >
                                Sandbox3DState::kMaximumSandboxEnvironmentMeshes)
                            {
                                scheme = BucketScheme::SlotOnly;
                                std::vector<std::vector<const content::OwnedTexturedMeshGeometry*>>
                                    slot_buckets(stride);
                                for (std::size_t p = 0U; p < kBlendPassCount; ++p)
                                {
                                    for (std::size_t s = 0U; s < stride; ++s)
                                    {
                                        auto& src = reduced_buckets[p * stride + s];
                                        slot_buckets[s].insert(
                                            slot_buckets[s].end(), src.begin(), src.end());
                                    }
                                }
                                reduced_buckets = std::move(slot_buckets);
                                non_empty_buckets = count_non_empty(reduced_buckets);
                            }
                        }
                        const auto& buckets =
                            (scheme == BucketScheme::BlendAndFog) ? full_buckets : reduced_buckets;

                        constexpr std::size_t kMaxIndicesPerBatch = 250'000U;
                        constexpr runtime::RenderMeshPoolConfig kDefaultMeshPool{};
                        const std::size_t hard_max_positions = static_cast<std::size_t>(
                            std::min<std::uint64_t>(
                                std::min<std::uint64_t>(
                                    kDefaultMeshPool.maximum_resident_positions,
                                    std::numeric_limits<std::uint32_t>::max()),
                                std::numeric_limits<std::size_t>::max()));
                        const std::size_t hard_max_indices = static_cast<std::size_t>(
                            std::min<std::uint64_t>(
                                kDefaultMeshPool.maximum_resident_triangle_indices,
                                std::numeric_limits<std::size_t>::max()));

                        std::size_t extra_split_budget =
                            non_empty_buckets <=
                                    Sandbox3DState::kMaximumSandboxEnvironmentMeshes
                                ? (Sandbox3DState::kMaximumSandboxEnvironmentMeshes -
                                   non_empty_buckets)
                                : 0U;

                        std::vector<LoadedLevelSandboxAssets::BatchedVisualMesh> batches;
                        batches.reserve(std::min<std::size_t>(
                            Sandbox3DState::kMaximumSandboxEnvironmentMeshes,
                            non_empty_buckets));
                        bool batching_ok =
                            non_empty_buckets > 0U &&
                            non_empty_buckets <=
                                Sandbox3DState::kMaximumSandboxEnvironmentMeshes;
                        bool any_vertex_colors = false;

                        constexpr std::array<runtime::RenderMeshBlendMode, kBlendPassCount>
                            kPassBlendModes{
                                runtime::RenderMeshBlendMode::OpaqueCutout,
                                runtime::RenderMeshBlendMode::AlphaBlend,
                                runtime::RenderMeshBlendMode::Additive,
                                runtime::RenderMeshBlendMode::Subtractive,
                            };

                        for (std::size_t b = 0U; b < buckets.size() && batching_ok; ++b)
                        {
                            if (buckets[b].empty())
                                continue;
                            const std::size_t s = b % stride;
                            runtime::RenderMeshBlendMode bucket_blend_mode =
                                runtime::RenderMeshBlendMode::OpaqueCutout;
                            bool bucket_fog_enabled = true;
                            if (scheme == BucketScheme::BlendAndFog)
                            {
                                const std::size_t pf = b / stride;
                                bucket_blend_mode = kPassBlendModes[pf / kFogFlagCount];
                                bucket_fog_enabled = (pf % kFogFlagCount) != 0U;
                            }
                            else if (scheme == BucketScheme::BlendOnly)
                            {
                                bucket_blend_mode = kPassBlendModes[b / stride];
                                bucket_fog_enabled = false;
                                for (const content::OwnedTexturedMeshGeometry* const mp :
                                     buckets[b])
                                {
                                    if (mp->gs_fog_enabled)
                                    {
                                        bucket_fog_enabled = true;
                                        break;
                                    }
                                }
                            }
                            LoadedLevelSandboxAssets::BatchedVisualMesh current{};
                            const auto texture_slot = s == slot_count ? kUnmappedTexture :
                                static_cast<std::uint16_t>(s);
                            current.texture_slot = texture_slot;
                            current.blend_mode = bucket_blend_mode;
                            current.fog_enabled = bucket_fog_enabled;
                            bool batch_has_colors = false;

                            for (const content::OwnedTexturedMeshGeometry* const mesh_ptr :
                                 buckets[b])
                            {
                                const content::OwnedTexturedMeshGeometry& mesh = *mesh_ptr;
                                const std::size_t mp = mesh.positions.size();
                                const std::size_t mi = mesh.indices.size();
                                if (mp > hard_max_positions || mi > hard_max_indices)
                                {
                                    batching_ok = false;
                                    break;
                                }

                                const bool exceeds_soft_idx =
                                    !current.indices.empty() &&
                                    (mi > kMaxIndicesPerBatch ||
                                     current.indices.size() > kMaxIndicesPerBatch - mi);
                                const bool exceeds_hard_pos =
                                    !current.positions.empty() &&
                                    current.positions.size() > hard_max_positions - mp;
                                const bool exceeds_hard_idx =
                                    !current.indices.empty() &&
                                    current.indices.size() > hard_max_indices - mi;

                                if (exceeds_soft_idx || exceeds_hard_pos || exceeds_hard_idx)
                                {
                                    if (extra_split_budget > 0U)
                                    {
                                        if (!batch_has_colors)
                                            current.vertex_colors.clear();
                                        batches.push_back(std::move(current));
                                        --extra_split_budget;
                                        current = LoadedLevelSandboxAssets::BatchedVisualMesh{};
                                        current.texture_slot = texture_slot;
                                        current.blend_mode = bucket_blend_mode;
                                        current.fog_enabled = bucket_fog_enabled;
                                        batch_has_colors = false;
                                    }
                                    else if (exceeds_hard_pos || exceeds_hard_idx)
                                    {
                                        batching_ok = false;
                                        break;
                                    }
                                }

                                const auto vertex_offset =
                                    static_cast<std::uint32_t>(current.positions.size());
                                ++current.source_mesh_count;
                                current.positions.insert(current.positions.end(),
                                    mesh.positions.begin(), mesh.positions.end());
                                current.uvs.insert(current.uvs.end(),
                                    mesh.uvs.begin(), mesh.uvs.end());
                                current.vertex_colors.reserve(current.vertex_colors.size() + mp);
                                if (mesh.colors.size() == mp)
                                {
                                    any_vertex_colors = true;
                                    batch_has_colors = true;
                                    for (const asset::Float3IR& raw_color : mesh.colors)
                                    {
                                        current.vertex_colors.push_back(
                                            LiftDiagnosticVertexLightingColor(raw_color));
                                    }
                                }
                                else
                                {
                                    current.vertex_colors.insert(current.vertex_colors.end(), mp,
                                        asset::Float3IR{.x = 1.0F, .y = 1.0F, .z = 1.0F});
                                }
                                current.indices.reserve(current.indices.size() + mi);
                                for (const std::uint32_t local_idx : mesh.indices)
                                {
                                    if (static_cast<std::size_t>(local_idx) >= mp)
                                    {
                                        batching_ok = false;
                                        break;
                                    }
                                    current.indices.push_back(vertex_offset + local_idx);
                                }
                                if (!batching_ok)
                                    break;
                            }

                            if (batching_ok &&
                                !current.positions.empty() && !current.indices.empty())
                            {
                                if (!batch_has_colors)
                                    current.vertex_colors.clear();
                                batches.push_back(std::move(current));
                            }
                        }

                        if (batching_ok && !batches.empty() &&
                            batches.size() <=
                                Sandbox3DState::kMaximumSandboxEnvironmentMeshes)
                        {
                            result->environment_textures = std::move(matched_textures);
                            result->vum_render_batches = std::move(batches);
                            result->vum_rendered_cell_count = static_cast<std::uint32_t>(
                                std::count(published_source_cells.begin(),
                                    published_source_cells.end(), std::uint8_t{1U}));
                            result->vum_rendered_source_cells = std::move(published_source_cells);
                            result->vum_has_vertex_lighting = any_vertex_colors;
                            result->vum_matched_texture_count =
                                static_cast<std::uint32_t>(
                                    result->environment_textures.size());
                            result->requested_texture_count =
                                static_cast<std::uint32_t>(tex_triangle_weights.size());
                            result->vum_matched_mesh_count = static_cast<std::uint32_t>(
                                std::min<std::uint64_t>(
                                    matched_mesh_count,
                                    std::numeric_limits<std::uint32_t>::max()));
                        }
                    }
                }
            }

            // Fallback texture selection when VUM material-matched textures are not active:
            // prefer >= 32x32 non-uniform architectural textures, then fill any remaining
            // slots from smaller or flat textures so synthetic fixtures work identically.
            if (result->environment_textures.empty() &&
                tex_store_arg != nullptr &&
                tex_store_arg->size() > 0U)
            {
                const std::size_t max_probe =
                    std::min<std::size_t>(tex_store_arg->size(), 128U);
                std::vector<SandboxSurface> preferred_textures;
                std::vector<SandboxSurface> fallback_textures;
                preferred_textures.reserve(std::min<std::size_t>(
                    max_probe, Sandbox3DState::kMaximumSandboxLevelTextures));
                for (std::size_t i = 0U;
                     i < max_probe &&
                     preferred_textures.size() <
                         Sandbox3DState::kMaximumSandboxLevelTextures;
                     ++i)
                {
                    auto handle = tex_store_arg->HandleAt(i);
                    if (!handle)
                        continue;
                    auto loaded = tex_store_arg->Load(*game_data, *handle);
                    if (!loaded)
                        continue;
                    if (auto expanded = TryExpandTextureForSandbox(loaded->storage))
                    {
                        if (expanded->base.width >= 32U && expanded->base.height >= 32U &&
                            !IsUniformFlatRgba8Texture(expanded->base))
                        {
                            preferred_textures.push_back(std::move(*expanded));
                        }
                        else if (fallback_textures.size() <
                                 Sandbox3DState::kMaximumSandboxLevelTextures)
                        {
                            fallback_textures.push_back(std::move(*expanded));
                        }
                    }
                }
                result->environment_textures = std::move(preferred_textures);
                for (SandboxSurface& fallback_tex : fallback_textures)
                {
                    if (result->environment_textures.size() >=
                        Sandbox3DState::kMaximumSandboxLevelTextures)
                    {
                        break;
                    }
                    result->environment_textures.push_back(std::move(fallback_tex));
                }
            }

            if (log != nullptr &&
                (!result->environment_textures.empty() ||
                 !result->audio_clips.empty() ||
                 result->provisional_visual_mesh_count > 0U ||
                 result->provisional_visual_total_cells > 0U ||
                 result->provisional_pop_npc_spawn_count > 0U ||
                 result->provisional_pop_nav_node_count > 0U))
            {
                log->Info("sandbox_3d",
                    "loaded live level sandbox assets: textures=" +
                        std::to_string(result->environment_textures.size()) +
                        " primary_texture=" +
                        (!result->environment_textures.empty()
                             ? (std::to_string(result->environment_textures.front().base.width) + "x" +
                                std::to_string(result->environment_textures.front().base.height))
                             : std::string("none")) +
                        " audio_clips=" + std::to_string(result->audio_clips.size()) +
                        " provisional_vum_meshes=" +
                        std::to_string(result->provisional_visual_mesh_count) +
                        " (" + std::to_string(result->provisional_visual_decoded_cells) +
                        "/" + std::to_string(result->provisional_visual_total_cells) +
                        " cells, empty=" + std::to_string(visual_empty_cells) +
                        ", unsupported=" + std::to_string(visual_unsupported_cells) +
                        ", malformed=" + std::to_string(visual_malformed_cells) +
                        ", limit_skipped=" + std::to_string(visual_limit_skipped_cells) +
                        ", rejected=" + std::to_string(visual_rejected_cells) + ")" +
                        " vum_render_batches=" +
                        std::to_string(result->vum_render_batches.size()) +
                        " vum_matched_textures=" +
                        std::to_string(result->vum_matched_texture_count) +
                        " vum_matched_meshes=" +
                        std::to_string(result->vum_matched_mesh_count) +
                        " vum_vertex_lit=" +
                        (result->vum_has_vertex_lighting ? "yes" : "no") +
                        " provisional_pop_npcs=" +
                        std::to_string(result->provisional_pop_npc_spawn_count) +
                        " provisional_pop_nav_nodes=" +
                        std::to_string(result->provisional_pop_nav_node_count));
            }
            return result;
        }

        // Case B: Cooked level package (OOCOOK01 staged_package or reload package).
        const asset::CookedAssetPackage* const effective_package =
            cooked_package != nullptr
                ? cooked_package
                : ((cooked_scene != nullptr && cooked_scene->staged_package.has_value())
                       ? &*cooked_scene->staged_package
                       : nullptr);
        if (cooked_scene != nullptr && effective_package != nullptr)
        {
            // Keep cooked-package texture residency at <= 28 so transactional F5
            // hot-reload (2 * (1 HUD + 28 level) = 58 slots) never overflows the
            // default 64-slot RenderTexturePoolConfig before the prior scene releases.
            constexpr std::size_t kMaximumCookedPackageLevelTextures = 28U;
            std::size_t texture_chunks_probed = 0U;
            for (const asset::CookedAssetChunk& chunk : effective_package->chunks)
            {
                if (asset::CookedChunkKindOf(chunk.payload) !=
                    asset::CookedChunkKind::TextureStorage)
                {
                    continue;
                }
                if (texture_chunks_probed >= 64U ||
                    result->environment_textures.size() >= kMaximumCookedPackageLevelTextures)
                {
                    break;
                }
                ++texture_chunks_probed;
                if (const auto* const storage =
                        std::get_if<asset::TextureStorageIR>(&chunk.payload))
                {
                    if (auto expanded = TryExpandTextureForSandbox(*storage))
                    {
                        result->environment_textures.push_back(std::move(*expanded));
                    }
                }
            }
            if (log != nullptr && !result->environment_textures.empty())
            {
                const content::OwnedRgba8Texture& primary =
                    result->environment_textures.front().base;
                log->Info("sandbox_3d",
                    "loaded cooked package environment textures: count=" +
                        std::to_string(result->environment_textures.size()) +
                        " primary=" + std::to_string(primary.width) + "x" +
                        std::to_string(primary.height));
            }
        }
        return result;
    }
    catch (const std::bad_alloc&)
    {
        return nullptr;
    }
}

std::unique_ptr<OmegaApp::LoadedLevelSandboxAssets>
OmegaApp::BuildLoadedLevelSandboxAssets(
    const runtime::ContentStartupState* const content,
    const runtime::CookedSandboxScene* const cooked_scene,
    runtime::LogService* const log,
    const asset::CookedAssetPackage* const cooked_package, const bool preview_audio)
{
    const content::GameDataService* const game_data =
        (content != nullptr && content->game_data.has_value())
            ? &*content->game_data
            : nullptr;
    const asset::LevelManifestIR* const manifest =
        (content != nullptr && content->level_manifest.has_value())
            ? &*content->level_manifest
            : nullptr;
    const content::LevelTextureStore* const tex_store =
        (content != nullptr && content->level_texture_store.has_value())
            ? &*content->level_texture_store
            : nullptr;
    const asset::LevelContentIR* const level_content =
        (content != nullptr && content->level_content.has_value())
            ? &*content->level_content
            : nullptr;
    return BuildLoadedLevelSandboxAssetsFromParts(
        game_data, manifest, tex_store, cooked_scene, log, cooked_package, level_content, preview_audio);
}

std::expected<std::unique_ptr<OmegaApp::DiagnosticScenePresentation>, std::string>
OmegaApp::BuildTexturedLevelScenePresentation(
    SdlGpuHost& host, const LoadedLevelSandboxAssets& assets, runtime::LogService* const log)
{
    if (assets.vum_render_batches.empty() || assets.environment_textures.empty())
    {
        return std::expected<std::unique_ptr<DiagnosticScenePresentation>, std::string>{
            std::in_place, nullptr};
    }
    if (assets.vum_render_batches.size() > runtime::kMaximumRenderMeshDrawsPerFrame)
    {
        return std::unexpected(
            std::string{"textured level scene exceeds renderer command capacity"});
    }

    // Validate every batch and compute finite world bounds before touching GPU state.
    LevelSceneBounds bounds;
    for (const LoadedLevelSandboxAssets::BatchedVisualMesh& batch : assets.vum_render_batches)
    {
        if (batch.positions.empty() || batch.indices.empty() ||
            batch.uvs.size() != batch.positions.size() ||
            (!batch.vertex_colors.empty() &&
                batch.vertex_colors.size() != batch.positions.size()))
        {
            return std::unexpected(
                std::string{"textured level scene batch geometry is invalid"});
        }
        if (!bounds.Include(batch.positions))
        {
            return std::unexpected(
                std::string{"textured level scene batch contains non-finite vertex"});
        }
    }
    const auto camera = FrameLevelSceneCamera(bounds);
    if (!camera)
    {
        return std::unexpected(
            std::string{"textured level scene camera framing failed"});
    }
    const auto object_to_clip = runtime::ComposeObjectToClip(
        *camera, asset::kIdentityMatrix4x4IR);
    if (!object_to_clip)
    {
        return std::unexpected(
            std::string{"textured level scene transform is non-finite"});
    }

    std::unique_ptr<DiagnosticScenePresentation> presentation{
        new (std::nothrow) DiagnosticScenePresentation{}};
    if (!presentation)
    {
        return std::unexpected(
            std::string{"textured level scene presentation allocation failed"});
    }
    presentation->camera = *camera;
    presentation->level_scene_bounds = bounds;
    presentation->level_scene_last_locomotion = {};

    DiagnosticSceneRollbackGuard mesh_rollback(
        host, presentation->mesh_handles, presentation->mesh_count);
    LevelTextureRollbackGuard texture_rollback(
        host, presentation->level_texture_handles);

    const std::size_t texture_limit = std::min<std::size_t>(
        assets.environment_textures.size(), Sandbox3DState::kMaximumSandboxLevelTextures);
    LevelTextureUpload tex_upload;
    try
    {
        tex_upload = UploadLevelTextures(
            host, assets.environment_textures, texture_limit,
            presentation->level_texture_handles);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"textured level scene texture table allocation failed"});
    }
    if (tex_upload.error || presentation->level_texture_handles.empty())
    {
        return std::unexpected("textured level scene texture upload failed: " +
            (tex_upload.error ? *tex_upload.error : std::string{"no textures uploaded"}));
    }

    const std::size_t uploaded_tex_count = presentation->level_texture_handles.size();
    try
    {
        presentation->draw_command_scratch.reserve(assets.vum_render_batches.size());
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"textured level scene draw-command scratch allocation failed"});
    }

    std::uint32_t textured_draws = 0U;
    std::uint32_t fallback_batches = 0U;
    std::uint32_t blended_batches = 0U;
    std::uint32_t fog_disabled_batches = 0U;
    for (const LoadedLevelSandboxAssets::BatchedVisualMesh& batch : assets.vum_render_batches)
    {
        const bool mapped = batch.texture_slot < uploaded_tex_count;
        const auto lighting = mapped && !batch.vertex_colors.empty()
            ? TexturedMeshLighting::VertexOnly
            : TexturedMeshLighting::Directional;
        auto uploaded = host.UploadRenderMesh(runtime::RenderMeshUploadView{
            .positions = batch.positions,
            .triangle_indices = batch.indices,
            .uvs = mapped ? std::span<const std::array<float, 2>>{batch.uvs}
                          : std::span<const std::array<float, 2>>{},
            .vertex_colors = batch.vertex_colors,
        }, lighting);
        if (!uploaded)
        {
            return std::unexpected(
                "textured level scene mesh upload failed: " + uploaded.error());
        }
        presentation->mesh_handles[presentation->mesh_count++] = *uploaded;
        if (mapped)
            ++textured_draws;
        else
            ++fallback_batches;
        if (batch.blend_mode != runtime::RenderMeshBlendMode::OpaqueCutout)
            ++blended_batches;
        if (!batch.fog_enabled)
            ++fog_disabled_batches;
        presentation->draw_command_scratch.push_back(runtime::RenderMeshDrawCommand{
            .mesh = *uploaded,
            .object_to_clip = *object_to_clip,
            .color = kSandboxLevelMeshColor,
            .raster_mode = runtime::RenderMeshRasterMode::Fill,
            .texture = mapped ? presentation->level_texture_handles[batch.texture_slot]
                              : runtime::RenderTextureHandle{},
            .blend_mode = batch.blend_mode,
            .fog_enabled = batch.fog_enabled,
        });
    }
    if (textured_draws == 0U)
    {
        return std::unexpected(
            std::string{"textured level scene produced no textured draws"});
    }

    auto created_env = AssignValidatedRenderMeshDrawList(
        presentation->environment_draw_list, presentation->draw_command_scratch,
        "textured level scene draw-list creation failed: ");
    if (!created_env)
        return std::unexpected(std::move(created_env.error()));
    auto created_draw = AssignValidatedRenderMeshDrawList(
        presentation->draw_list, presentation->draw_command_scratch,
        "textured level scene draw-list creation failed: ");
    if (!created_draw)
        return std::unexpected(std::move(created_draw.error()));

    presentation->environment_command_count = presentation->draw_command_scratch.size();
    presentation->textured_level_scene = true;
    presentation->textured_draw_count = textured_draws;
    presentation->level_mip_texture_count = tex_upload.mip_textures;
    presentation->level_fallback_batch_count = fallback_batches;
    presentation->vum_blended_batch_count = blended_batches;
    presentation->vum_fog_disabled_batch_count = fog_disabled_batches;
    presentation->scene_atmosphere.alpha_cutout_threshold = 0.50F;
    presentation->overlay_draw_list = {};

    if (log != nullptr)
    {
        log->Info("level_scene",
            "mounted textured level scene ready: level=" +
                (assets.active_level_code.empty() ? std::string{"unknown"}
                                                  : assets.active_level_code) +
                " textures=" + std::to_string(uploaded_tex_count) +
                " mip_textures=" + std::to_string(tex_upload.mip_textures) +
                " draws=" + std::to_string(presentation->environment_command_count) +
                " textured_draws=" + std::to_string(textured_draws) +
                " fallback_batches=" + std::to_string(fallback_batches));
    }

    texture_rollback.Dismiss();
    mesh_rollback.Dismiss();
    return std::expected<std::unique_ptr<DiagnosticScenePresentation>, std::string>{
        std::in_place, std::move(presentation)};
}

std::expected<std::unique_ptr<OmegaApp::DiagnosticScenePresentation>, std::string>
OmegaApp::BuildCookedNonSandboxPresentation(
    SdlGpuHost& host, const runtime::CookedSandboxScene& cooked_scene,
    const LoadedLevelSandboxAssets* const loaded_assets, runtime::LogService* const log)
{
    if (cooked_scene.spatial.terrain_cells.empty())
    {
        return std::unexpected(
            std::string{"non-sandbox cooked package contains no renderable spatial meshes"});
    }
    auto cooked_assets = std::make_unique<LoadedLevelSandboxAssets>();
    cooked_assets->active_level_code = "COOKED";
    try
    {
        if (loaded_assets != nullptr && !loaded_assets->environment_textures.empty())
        {
            cooked_assets->environment_textures = loaded_assets->environment_textures;
        }
        else
        {
            const auto checker = BuildSandboxCheckerTexturePixels();
            SandboxSurface surface{};
            surface.base.width = kSandboxCheckerTextureSize;
            surface.base.height = kSandboxCheckerTextureSize;
            surface.base.rgba8_pixels.resize(checker.size());
            for (std::size_t i = 0U; i < checker.size(); ++i)
                surface.base.rgba8_pixels[i] = static_cast<std::uint8_t>(checker[i]);
            cooked_assets->environment_textures.push_back(std::move(surface));
        }

        const std::size_t texture_count = cooked_assets->environment_textures.size();
        const std::size_t cell_limit = std::min<std::size_t>(
            cooked_scene.spatial.terrain_cells.size(),
            runtime::kMaximumRenderMeshDrawsPerFrame);
        for (std::size_t cell_idx = 0U; cell_idx < cell_limit; ++cell_idx)
        {
            const asset::SpatialMeshIR& cell = cooked_scene.spatial.terrain_cells[cell_idx];
            if (cell.vertices.empty() || cell.triangles.empty())
                continue;
            std::vector<std::uint32_t> tri_indices;
            tri_indices.reserve(cell.triangles.size() * 3U);
            const std::size_t vcount = cell.vertices.size();
            for (const asset::SpatialTriangleIR& tri : cell.triangles)
            {
                const std::uint32_t i0 = tri.vertex_indices[0U];
                const std::uint32_t i1 = tri.vertex_indices[1U];
                const std::uint32_t i2 = tri.vertex_indices[2U];
                if (i0 >= vcount || i1 >= vcount || i2 >= vcount ||
                    i0 == i1 || i1 == i2 || i2 == i0)
                {
                    continue;
                }
                tri_indices.push_back(i0);
                tri_indices.push_back(i1);
                tri_indices.push_back(i2);
            }
            if (tri_indices.empty())
                continue;
            auto projected = BuildSandboxBoxProjectedMesh(cell.vertices, tri_indices);
            if (!projected || projected->positions.empty() || projected->triangle_indices.empty())
                continue;
            LoadedLevelSandboxAssets::BatchedVisualMesh batch{};
            batch.positions = std::move(projected->positions);
            batch.uvs = std::move(projected->uvs);
            batch.indices = std::move(projected->triangle_indices);
            batch.texture_slot = static_cast<std::uint16_t>(
                cooked_assets->vum_render_batches.size() % texture_count);
            batch.source_mesh_count = 1U;
            cooked_assets->vum_render_batches.push_back(std::move(batch));
        }
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"non-sandbox cooked package presentation allocation failed"});
    }
    if (cooked_assets->vum_render_batches.empty())
    {
        return std::unexpected(
            std::string{"non-sandbox cooked package produced no valid mesh batches"});
    }
    auto built = BuildTexturedLevelScenePresentation(host, *cooked_assets, log);
    if (!built || *built == nullptr)
    {
        return std::unexpected(
            "non-sandbox cooked package presentation failed: " +
            (built ? std::string{"empty presentation"} : built.error()));
    }
    // Cooked packages use clean diagnostic default atmosphere rather than retail .POP ENV/cutout.
    (*built)->scene_atmosphere = runtime::RenderSceneAtmosphere{};
    return built;
}

float OmegaApp::EffectiveSandboxFollowDistance(
    const Sandbox3DState& sb) noexcept
{
    const float sprint_offset = SanitizeFiniteOrZero(sb.camera_sprint_distance_offset);
    const float aim_blend =
        std::clamp(SanitizeFiniteOrZero(sb.camera_aim_blend), 0.0F, 1.0F);
    if (sprint_offset == 0.0F && aim_blend == 0.0F)
        return sb.follow_distance;
    return std::max(4.0F, sb.follow_distance + sprint_offset - 4.5F * aim_blend);
}

float OmegaApp::EffectiveSandboxFollowHeight(
    const Sandbox3DState& sb) noexcept
{
    const float stance_offset = SanitizeFiniteOrZero(sb.camera_stance_height_offset);
    const float air_offset = SanitizeFiniteOrZero(sb.camera_air_height_offset);
    const float aim_blend =
        std::clamp(SanitizeFiniteOrZero(sb.camera_aim_blend), 0.0F, 1.0F);
    if (stance_offset == 0.0F && air_offset == 0.0F && aim_blend == 0.0F)
        return sb.follow_height;
    return sb.follow_height + stance_offset + air_offset - 0.8F * aim_blend;
}

float OmegaApp::EffectiveSandboxFollowLateralOffset(
    const Sandbox3DState& sb) noexcept
{
    const float aim_blend =
        std::clamp(SanitizeFiniteOrZero(sb.camera_aim_blend), 0.0F, 1.0F);
    return (aim_blend == 0.0F) ? 0.0F : (1.65F * aim_blend);
}

OmegaApp::SandboxFollowCameraRig OmegaApp::ComputeClippedSandboxFollowRig(
    const Sandbox3DState& sb, const std::optional<float> start_yaw) noexcept
{
    const asset::Float3IR& player_pos = sb.player_state.position;
    const float player_yaw = start_yaw.value_or(sb.player_yaw);
    const float player_radius = sb.player_params.radius;
    const float follow_distance = EffectiveSandboxFollowDistance(sb);
    const float follow_height = EffectiveSandboxFollowHeight(sb);
    const float lateral_offset = EffectiveSandboxFollowLateralOffset(sb);
    const float stance_offset = SanitizeFiniteOrZero(sb.camera_stance_height_offset);

    asset::Float3IR base_target = SandboxFollowTarget(player_pos, player_radius);
    if (stance_offset != 0.0F)
        base_target.z += stance_offset * 0.7F;

    // When aiming laterally over the right shoulder, probe from the player's
    // center along screen-right first so a right-hand wall scales the shoulder
    // offset down cleanly before casting the backward clip ray from the shifted
    // shoulder target -> desired_eye (keeping eye -> target parallel to player
    // forward with zero yaw whip even when backed against cover or a wall).
    float effective_lateral = 0.0F;
    bool shoulder_clipped = false;
    asset::Float3IR right = SandboxFollowRight(player_yaw);
    right.x *= sb.ViewRightSign();
    right.y *= sb.ViewRightSign();
    if (lateral_offset > 1e-4F)
    {
        effective_lateral = lateral_offset;
        if (!sb.collision_bvh.empty() && IsFinitePoint(base_target))
        {
            constexpr float kShoulderMargin = 0.35F;
            const float probe_dist = lateral_offset + kShoulderMargin;
            auto probe_shoulder = [&](const asset::Float3IR& origin) noexcept {
                if (!IsFinitePoint(origin))
                    return;
                if (const auto hit =
                        sb.collision_bvh.Raycast(origin, right, probe_dist))
                {
                    if (std::isfinite(hit->distance) && hit->distance >= 0.0F)
                    {
                        const float clamped = std::clamp(
                            hit->distance - kShoulderMargin, 0.0F, lateral_offset);
                        if (clamped < effective_lateral)
                        {
                            effective_lateral = clamped;
                            shoulder_clipped = true;
                        }
                    }
                }
            };
            probe_shoulder(base_target);
            const asset::Float3IR torso_base{
                .x = player_pos.x,
                .y = player_pos.y,
                .z = (player_pos.z - player_radius) + 1.4F,
            };
            probe_shoulder(torso_base);
        }
    }

    asset::Float3IR target = base_target;
    if (effective_lateral != 0.0F)
    {
        target.x += right.x * effective_lateral;
        target.y += right.y * effective_lateral;
    }

    const asset::Float3IR desired_eye = SandboxFollowEye(
        player_pos, player_yaw, follow_distance, follow_height,
        sb.follow_pitch_offset, effective_lateral * sb.ViewRightSign());
    SandboxFollowCameraRig rig{
        .eye = desired_eye,
        .target = target,
        .clipped = shoulder_clipped,
    };
    if (sb.collision_bvh.empty() || !IsFinitePoint(target) || !IsFinitePoint(desired_eye))
        return rig;

    const double dx = static_cast<double>(desired_eye.x) - static_cast<double>(target.x);
    const double dy = static_cast<double>(desired_eye.y) - static_cast<double>(target.y);
    const double dz = static_cast<double>(desired_eye.z) - static_cast<double>(target.z);
    const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!std::isfinite(dist) || !(dist > 1e-4))
        return rig;

    const asset::Float3IR ray_dir{
        .x = static_cast<float>(dx / dist),
        .y = static_cast<float>(dy / dist),
        .z = static_cast<float>(dz / dist),
    };

    // Cast both shifted target -> desired_eye and shifted torso -> desired_eye
    // against the BVH so elevated follow cameras do not skim over lower
    // perimeter walls while preserving exact player-forward camera yaw.
    double best_frac = 2.0;
    auto probe_ray = [&](const asset::Float3IR& origin) noexcept {
        if (!IsFinitePoint(origin))
            return;
        const double ox = static_cast<double>(desired_eye.x) - static_cast<double>(origin.x);
        const double oy = static_cast<double>(desired_eye.y) - static_cast<double>(origin.y);
        const double oz = static_cast<double>(desired_eye.z) - static_cast<double>(origin.z);
        const double odist = std::sqrt(ox * ox + oy * oy + oz * oz);
        if (!std::isfinite(odist) || !(odist > 1e-4))
            return;
        const asset::Float3IR odir{
            .x = static_cast<float>(ox / odist),
            .y = static_cast<float>(oy / odist),
            .z = static_cast<float>(oz / odist),
        };
        const auto hit = sb.collision_bvh.Raycast(origin, odir, static_cast<float>(odist));
        if (hit && std::isfinite(hit->distance) && hit->distance >= 0.0F &&
            hit->distance < static_cast<float>(odist))
        {
            const double frac = static_cast<double>(hit->distance) / odist;
            if (std::isfinite(frac) && frac < best_frac)
                best_frac = frac;
        }
    };

    probe_ray(target);
    const asset::Float3IR torso_origin{
        .x = (effective_lateral != 0.0F)
            ? (player_pos.x + right.x * effective_lateral)
            : player_pos.x,
        .y = (effective_lateral != 0.0F)
            ? (player_pos.y + right.y * effective_lateral)
            : player_pos.y,
        .z = (player_pos.z - player_radius) + 1.4F,
    };
    probe_ray(torso_origin);

    if (best_frac < 1.0)
    {
        const float hit_dist = static_cast<float>(best_frac * dist);
        const float safe_margin = std::min(0.75F, hit_dist * 0.5F);
        const float pulled_dist =
            (hit_dist > 1e-4F) ? std::max(0.0F, hit_dist - safe_margin) : 1e-3F;
        rig.clipped = true;
        rig.eye = asset::Float3IR{
            .x = target.x + ray_dir.x * pulled_dist,
            .y = target.y + ray_dir.y * pulled_dist,
            .z = target.z + ray_dir.z * pulled_dist,
        };
    }
    if (const auto closer = sb.camera_geometry.ShortenArm(target, player_pos, rig.eye))
    {
        rig.eye = *closer;
        rig.clipped = true;
    }
    return rig;
}

void OmegaApp::SettleSandboxPlayer(Sandbox3DState& sandbox,
    const asset::Float3IR& spawn_origin, const float settle_dt, std::size_t* const trial_budget)
{
    const float radius = sandbox.player_params.radius;
    const auto& bvh = sandbox.collision_bvh;
    const auto settle = [&](const asset::Float3IR& origin) {
        sandbox.player_state = gameplay::CharacterState{
            .position = origin,
            .velocity = {},
            .grounded = false,
        };
        for (int i = 0; i < 20; ++i)
        {
            QuerySandboxNearbyTriangles(bvh, sandbox.player_state.position, radius + 4.0F,
                sandbox.bvh_query_scratch, sandbox.player_nearby_scratch);
            if (trial_budget)
            {
                const auto cost = sandbox.player_nearby_scratch.size();
                if (cost > *trial_budget)
                {
                    *trial_budget = 0U;
                    sandbox.player_state.grounded = false;
                    return;
                }
                *trial_budget -= cost;
            }
            sandbox.player_state = gameplay::StepCharacter(sandbox.player_state,
                gameplay::CharacterInput{}, sandbox.player_params,
                sandbox.player_nearby_scratch, settle_dt);
        }
    };
    settle(spawn_origin);
    if (trial_budget)
        return;

    // Preserve ordinary wall clipping. Retry only if the vertical field of
    // view at the target is too small to fit a player diameter.
    const auto camera_clearance = [&]() {
        const auto rig = ComputeClippedSandboxFollowRig(sandbox);
        return std::hypot(rig.target.x - rig.eye.x, rig.target.y - rig.eye.y,
            rig.target.z - rig.eye.z);
    };
    if (!sandbox.uses_loaded_level_geometry || sandbox.uses_cooked_package_geometry ||
        camera_clearance() * std::tan(0.5F * sandbox.fov_radians) >= radius)
        return;

    const auto original = sandbox.player_state;
    auto best = original;
    int best_coverage = -1;
    constexpr asset::Float3IR down{0.0F, 0.0F, -1.0F};
    const auto supported = [&](const asset::Float3IR& center, const float dx, const float dy) {
        const auto hit = bvh.Raycast({center.x + dx * radius, center.y + dy * radius,
            center.z + radius}, down, 3.0F * radius);
        return hit && hit->normal.z >= sandbox.player_params.walkable_normal_dot;
    };

    // Prefer nearby points with floor to either side and along the starting
    // heading (+Y). A single downward ray also accepts narrow ledges.
    constexpr std::array<std::pair<float, float>, 8U> offsets{{
        {0.0F, 1.0F}, {1.0F, 0.0F}, {-1.0F, 0.0F}, {0.0F, -1.0F},
        {1.0F, 1.0F}, {-1.0F, 1.0F}, {1.0F, -1.0F}, {-1.0F, -1.0F},
    }};
    // A top-down probe can stop on a roof. Also sample just below the
    // original floor, with the same support, headroom and camera checks.
    constexpr std::array<std::pair<float, float>, 8U> probes{{
        {1.0F, 2.0F}, {1.0F, -2.0F}, {2.0F, 2.0F}, {2.0F, -2.0F},
        {4.0F, 2.0F}, {4.0F, -2.0F}, {8.0F, 2.0F}, {8.0F, -2.0F},
    }};
    for (const auto& [ring, height] : probes)
    {
        for (const auto& [dx, dy] : offsets)
        {
            asset::Float3IR probe{
                .x = original.position.x + dx * ring * sandbox.follow_distance,
                .y = original.position.y + dy * ring * sandbox.follow_distance,
                .z = original.position.z + height * radius,
            };
            const auto floor = bvh.Raycast(probe, down, 4.0F * sandbox.follow_distance);
            if (!floor || floor->normal.z < sandbox.player_params.walkable_normal_dot)
                continue;
            probe.z += 0.05F - floor->distance;
            if (!IsFinitePoint(probe) || bvh.Raycast(probe, {0.0F, 0.0F, 1.0F}, 2.5F * radius))
                continue;
            probe.z += radius;
            if (!supported(probe, -2.0F, 0.0F) || !supported(probe, 2.0F, 0.0F) ||
                !supported(probe, 0.0F, -2.0F) || !supported(probe, 0.0F, 4.0F))
                continue;
            // Prefer a point visible from the original, but an automatically
            // selected origin may itself be enclosed. In each group prefer
            // terrain or structures in view. Ties retain the closest ring.
            const asset::Float3IR travel{probe.x - original.position.x,
                probe.y - original.position.y, probe.z - original.position.z};
            const float distance = std::hypot(travel.x, travel.y, travel.z);
            if (bvh.Raycast(probe, SandboxPlayerForward(sandbox.player_yaw), 4.0F * radius))
                continue;
            constexpr std::array<float, 5> directions{-0.8F, -0.4F, 0.0F, 0.4F, 0.8F};
            constexpr std::array<float, 3> slopes{-0.12F, 0.0F, 0.2F};
            constexpr int samples = static_cast<int>(directions.size() * slopes.size());
            constexpr int visible_bonus = samples + 1;
            int coverage = bvh.Raycast(original.position, travel, distance) ? 0 : visible_bonus;
            for (const float x : directions)
            {
                for (const float z : slopes)
                    if (bvh.Raycast(probe, {x, 1.0F, z}, 8.0F * sandbox.follow_distance))
                        ++coverage;
            }
            if (coverage <= best_coverage)
                continue;
            settle(probe);
            if (!sandbox.player_state.grounded ||
                !(camera_clearance() >= sandbox.follow_distance * 0.5F))
                continue;
            best = sandbox.player_state;
            best_coverage = coverage;
            if (coverage == visible_bonus + samples)
                return;
        }
    }
    sandbox.player_state = best;
}

std::expected<std::unique_ptr<OmegaApp::DiagnosticScenePresentation>, std::string>
OmegaApp::BuildSandbox3DScenePresentation(
    SdlGpuHost& host, const asset::LevelSpatialIR* const spatial,
    const runtime::CookedSandboxScene* const cooked_scene,
    runtime::LogService* const log,
    const LoadedLevelSandboxAssets* const loaded_assets, const bool offline,
    const runtime::AccessibilitySettings accessibility)
{
    std::unique_ptr<DiagnosticScenePresentation> presentation{
        new (std::nothrow) DiagnosticScenePresentation{}};
    if (!presentation)
    {
        return std::unexpected(
            std::string{"3D sandbox presentation allocation failed"});
    }
    Sandbox3DState& sandbox = presentation->sandbox.emplace();
    sandbox.environment_fog_enabled.fill(true);
    if (loaded_assets != nullptr)
    {
        sandbox.provisional_visual_mesh_count =
            loaded_assets->provisional_visual_mesh_count;
        sandbox.provisional_visual_decoded_cells =
            loaded_assets->provisional_visual_decoded_cells;
        sandbox.provisional_visual_total_cells =
            loaded_assets->provisional_visual_total_cells;
        sandbox.provisional_pop_npc_spawn_count =
            loaded_assets->provisional_pop_npc_spawn_count;
        sandbox.provisional_pop_nav_node_count =
            loaded_assets->provisional_pop_nav_node_count;
        sandbox.active_level_code = loaded_assets->active_level_code;
    }
    sandbox.player_params = gameplay::CharacterControllerParams{
        .radius = 2.0F,
        .up = {.x = 0.0F, .y = 0.0F, .z = 1.0F},
        .gravity = 30.0F,
        .move_speed = 24.0F,
        .walkable_normal_dot = 0.5F,
        .resolve_iterations = 4U,
        .jump_speed = 16.0F,
    };
    try
    {
        sandbox.draw_command_scratch.reserve(runtime::kMaximumRenderMeshDrawsPerFrame);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"3D sandbox draw-command scratch allocation failed"});
    }
    sandbox.player_health = gameplay::HealthState{.hitpoints = 100.0F, .alive = true};
    sandbox.player_weapon_params = gameplay::WeaponParams{
        .damage = 12.0F,
        .aim_up_seconds = 0.0F,
        .cooldown_seconds = 0.25F,
    };

    // Initialize bounded project-authored InventoryLoadout (Primary + Sidearm).
    {
        constexpr gameplay::InventoryItemSpec kPrimarySpec{
            .item_id = 101U,
            .slot = gameplay::LoadoutSlot::Primary,
            .magazine_capacity = 6U,
            .max_reserve_ammo = 24U,
            .max_uses = 0U,
            .base_damage = 12.0F,
        };
        constexpr gameplay::InventoryItemSpec kSidearmSpec{
            .item_id = 102U,
            .slot = gameplay::LoadoutSlot::Sidearm,
            .magazine_capacity = 4U,
            .max_reserve_ammo = 16U,
            .max_uses = 0U,
            .base_damage = 8.0F,
        };
        auto with_primary = gameplay::PickupItem(
            gameplay::InventoryLoadout{},
            gameplay::InventoryItem{
                .spec = kPrimarySpec,
                .magazine_ammo = 6U,
                .reserve_ammo = 18U,
                .uses_remaining = 0U,
            });
        if (!with_primary)
        {
            return std::unexpected(
                std::string{"3D sandbox primary loadout initialization failed"});
        }
        auto with_sidearm = gameplay::PickupItem(
            *with_primary,
            gameplay::InventoryItem{
                .spec = kSidearmSpec,
                .magazine_ammo = 4U,
                .reserve_ammo = 12U,
                .uses_remaining = 0U,
            });
        if (!with_sidearm)
        {
            return std::unexpected(
                std::string{"3D sandbox sidearm loadout initialization failed"});
        }
        auto equipped_sidearm = gameplay::EquipItem(*with_sidearm, 102U);
        if (!equipped_sidearm)
        {
            return std::unexpected(
                std::string{"3D sandbox sidearm equip failed"});
        }
        auto equipped_primary = gameplay::EquipItem(*equipped_sidearm, 101U);
        if (!equipped_primary)
        {
            return std::unexpected(
                std::string{"3D sandbox primary equip failed"});
        }
        sandbox.loadout = *equipped_primary;
    }

    // Bind project-owned default logical InputBindingProfile.
    sandbox.input_profile = runtime::DefaultInputBindingProfile();
    sandbox.input_profile_conflict_free =
        runtime::DetectConflicts(sandbox.input_profile).empty();

    // Initialize both the bounded diagnostic AudioMixer and the lock-free SPSC
    // AudioMixStream together so fixed procedural cues, shared sample budgets,
    // and atomic dual-bank commits never leak clip slots/samples or diverge.
    {
        constexpr std::size_t kProceduralObjectiveSamples =
            SandboxObjectiveChimeSampleCount(48000U);
        constexpr std::size_t kProceduralReloadSamples = 3200U;
        constexpr std::size_t kProceduralThrowSamples = 2800U;

        auto created_mixer = runtime::AudioMixer::Create(runtime::AudioMixerConfig{
            .output_sample_rate_hz = 48000U,
            .max_clips = 16U,
            .max_voices = 16U,
            .max_total_samples = 1'000'000ULL,
        });
        if (!created_mixer)
        {
            return std::unexpected(
                std::string{"3D sandbox audio mixer initialization failed"});
        }
        sandbox.audio_mixer.emplace(std::move(*created_mixer));

        // The first two mounted sounds also serve the diagnostic cue slots. Inspector
        // previews add no handle storage up front: a selection decodes into ONE scratch
        // slot on demand. Neither the sample budget nor the voice count increases.
        static_assert(LevelAudioPreview::kCapacity == content::kHardMaximumLevelAudioClips);
        auto created_stream = runtime::AudioMixStream::Create(runtime::AudioMixerConfig{
            .output_sample_rate_hz = static_cast<std::uint32_t>(SdlAudioService::kSampleRate),
            .max_clips = 16U,
            .max_voices = 16U,
            .max_total_samples = 1'000'000ULL,
        });
        if (!created_stream)
        {
            return std::unexpected(
                std::string{"3D sandbox real-time audio mix stream initialization failed"});
        }
        sandbox.realtime_audio_stream = std::move(*created_stream);

        // Load fixed real-time procedural cues upfront so their sample cost is
        // already reflected in the shared remaining sample budget.
        auto rt_reload = sandbox.realtime_audio_stream->LoadClip(
            BuildSandboxProceduralAudioClip(48000U, kProceduralReloadSamples, 520.0F, 10000.0F));
        auto rt_throw = sandbox.realtime_audio_stream->LoadClip(
            BuildSandboxProceduralAudioClip(48000U, kProceduralThrowSamples, 320.0F, 10000.0F));
        auto rt_detonate = sandbox.realtime_audio_stream->LoadClip(
            BuildSandboxDetonationAudioClip(48000U));
        if (!rt_reload || !rt_throw || !rt_detonate)
        {
            return std::unexpected(
                std::string{"3D sandbox real-time procedural audio cue load failed"});
        }
        sandbox.rt_reload_cue_clip = *rt_reload;
        sandbox.rt_throw_cue_clip = *rt_throw;
        sandbox.rt_detonate_cue_clip = *rt_detonate;

        // Load fixed procedural locomotion cues (jump, land, footstep) into BOTH
        // the diagnostic AudioMixer and live AudioMixStream upfront so their
        // sample cost is reflected in the shared remaining sample budget.
        auto load_mandatory_dual_cue =
            [&](const asset::MonoPcm16IR& clip,
                runtime::AudioClipHandle& out_mixer,
                runtime::AudioClipHandle& out_rt) -> bool {
            auto loaded_mixer = sandbox.audio_mixer->LoadClip(clip);
            if (!loaded_mixer)
                return false;
            auto loaded_rt = sandbox.realtime_audio_stream->LoadClip(clip);
            if (!loaded_rt)
            {
                (void)sandbox.audio_mixer->UnloadClip(*loaded_mixer);
                return false;
            }
            out_mixer = *loaded_mixer;
            out_rt = *loaded_rt;
            return true;
        };
        if (!load_mandatory_dual_cue(BuildSandboxJumpAudioClip(48000U),
                sandbox.jump_cue_clip, sandbox.rt_jump_cue_clip) ||
            !load_mandatory_dual_cue(BuildSandboxLandAudioClip(48000U),
                sandbox.land_cue_clip, sandbox.rt_land_cue_clip) ||
            !load_mandatory_dual_cue(BuildSandboxFootstepAudioClip(48000U),
                sandbox.footstep_cue_clip, sandbox.rt_footstep_cue_clip) ||
            !load_mandatory_dual_cue(BuildSandboxHitConfirmAudioClip(48000U),
                sandbox.hit_cue_clip, sandbox.rt_hit_cue_clip))
        {
            return std::unexpected(
                std::string{"3D sandbox procedural audio cue load failed"});
        }

        auto try_load_into_both =
            [&](const asset::MonoPcm16IR& clip,
                const std::uint64_t fallback_reserve)
                -> std::optional<std::pair<runtime::AudioClipHandle, runtime::AudioClipHandle>> {
            const std::uint64_t mixer_used = sandbox.audio_mixer->TotalLoadedSamples();
            const std::uint64_t mixer_max = sandbox.audio_mixer->config().max_total_samples;
            const std::uint64_t mixer_remaining =
                mixer_used <= mixer_max ? (mixer_max - mixer_used) : 0ULL;

            const std::uint64_t rt_used = sandbox.realtime_audio_stream->TotalLoadedSamples();
            const std::uint64_t rt_max =
                sandbox.realtime_audio_stream->config().max_total_samples;
            const std::uint64_t rt_remaining =
                rt_used <= rt_max ? (rt_max - rt_used) : 0ULL;

            const std::uint64_t shared_remaining = std::min(mixer_remaining, rt_remaining);
            const auto clip_samples = static_cast<std::uint64_t>(clip.samples.size());
            if (clip_samples == 0ULL ||
                fallback_reserve > shared_remaining ||
                clip_samples > shared_remaining - fallback_reserve)
            {
                return std::nullopt;
            }

            auto loaded_mixer = sandbox.audio_mixer->LoadClip(clip);
            if (!loaded_mixer)
                return std::nullopt;
            auto loaded_rt = sandbox.realtime_audio_stream->LoadClip(clip);
            if (!loaded_rt)
            {
                (void)sandbox.audio_mixer->UnloadClip(*loaded_mixer);
                return std::nullopt;
            }
            return std::pair<runtime::AudioClipHandle, runtime::AudioClipHandle>{
                *loaded_mixer, *loaded_rt};
        };

        // Offline inspector list: references only, no PCM.
        if (offline && cooked_scene == nullptr && loaded_assets != nullptr &&
            loaded_assets->audio_index.has_value())
            AdoptLevelAudioIndex(sandbox.audio_index, sandbox.audio_preview,
                loaded_assets->audio_index);

        if (cooked_scene != nullptr && !cooked_scene->audio_clips.empty())
        {
            const asset::MonoPcm16IR& cooked_fire = cooked_scene->audio_clips.front();
            if (auto loaded_cooked = try_load_into_both(
                    cooked_fire, static_cast<std::uint64_t>(kProceduralObjectiveSamples)))
            {
                sandbox.fire_cue_clip = loaded_cooked->first;
                sandbox.rt_fire_cue_clip = loaded_cooked->second;
                sandbox.uses_cooked_audio_clip = true;
            }
            else if (log != nullptr)
            {
                log->Info("sandbox_3d",
                    "cooked audio clip exceeded mixer budget; using procedural fire cue");
            }
        }
        else if (cooked_scene == nullptr && loaded_assets != nullptr &&
                 !loaded_assets->audio_clips.empty())
        {
            std::size_t skipped_long_clips = 0U;
            std::size_t skipped_budget_clips = 0U;
            for (const asset::MonoPcm16IR& clip : loaded_assets->audio_clips)
            {
                if (!content::IsShortLevelAudioCue(clip))
                {
                    ++skipped_long_clips;
                    continue;
                }
                if (sandbox.fire_cue_clip.IsNull())
                {
                    if (auto loaded = try_load_into_both(
                            clip, static_cast<std::uint64_t>(kProceduralObjectiveSamples)))
                    {
                        sandbox.fire_cue_clip = loaded->first;
                        sandbox.rt_fire_cue_clip = loaded->second;
                        sandbox.uses_loaded_level_audio = true;
                        ++sandbox.loaded_level_audio_clip_count;
                    }
                    else
                    {
                        ++skipped_budget_clips;
                    }
                }
                else if (sandbox.objective_cue_clip.IsNull())
                {
                    if (auto loaded = try_load_into_both(clip, 0ULL))
                    {
                        sandbox.objective_cue_clip = loaded->first;
                        sandbox.rt_objective_cue_clip = loaded->second;
                        sandbox.uses_loaded_level_audio = true;
                        ++sandbox.loaded_level_audio_clip_count;
                    }
                    else
                    {
                        ++skipped_budget_clips;
                    }
                }
            }
            if (!sandbox.uses_loaded_level_audio && log != nullptr)
            {
                if (skipped_long_clips > 0U && skipped_budget_clips == 0U)
                {
                    log->Info("sandbox_3d",
                        "skipped " + std::to_string(skipped_long_clips) +
                            " raw-ISO audio clip(s) exceeding 0.45s short-cue limit; using procedural SFX cues");
                }
                else if (skipped_long_clips > 0U && skipped_budget_clips > 0U)
                {
                    log->Info("sandbox_3d",
                        "skipped " + std::to_string(skipped_long_clips) +
                            " raw-ISO audio clip(s) exceeding 0.45s short-cue limit and " +
                            std::to_string(skipped_budget_clips) +
                            " clip(s) exceeding mixer budget; using procedural SFX cues");
                }
                else
                {
                    log->Info("sandbox_3d",
                        "loaded level audio clip exceeded mixer budget; using procedural cues");
                }
            }
        }

        // Load procedural fallbacks for any cue not populated above. Reserved
        // headroom guarantees these never starve or fail due to oversized inputs.
        if (sandbox.objective_cue_clip.IsNull())
        {
            const asset::MonoPcm16IR proc_objective = BuildSandboxObjectiveChimeClip(48000U);
            auto loaded_objective = sandbox.audio_mixer->LoadClip(proc_objective);
            if (!loaded_objective)
            {
                return std::unexpected(
                    std::string{"3D sandbox objective cue audio clip load failed"});
            }
            auto rt_objective = sandbox.realtime_audio_stream->LoadClip(proc_objective);
            if (!rt_objective)
            {
                (void)sandbox.audio_mixer->UnloadClip(*loaded_objective);
                return std::unexpected(
                    std::string{"3D sandbox real-time objective cue audio clip load failed"});
            }
            sandbox.objective_cue_clip = *loaded_objective;
            sandbox.rt_objective_cue_clip = *rt_objective;
        }
        if (sandbox.fire_cue_clip.IsNull())
        {
            const asset::MonoPcm16IR proc_fire = BuildSandboxGunshotAudioClip(48000U);
            auto loaded_fire = sandbox.audio_mixer->LoadClip(proc_fire);
            if (!loaded_fire)
            {
                return std::unexpected(
                    std::string{"3D sandbox fire cue audio clip load failed"});
            }
            auto rt_fire = sandbox.realtime_audio_stream->LoadClip(proc_fire);
            if (!rt_fire)
            {
                (void)sandbox.audio_mixer->UnloadClip(*loaded_fire);
                return std::unexpected(
                    std::string{"3D sandbox real-time fire cue audio clip load failed"});
            }
            sandbox.fire_cue_clip = *loaded_fire;
            sandbox.rt_fire_cue_clip = *rt_fire;
        }
    }

    if (cooked_scene == nullptr && loaded_assets != nullptr &&
        !loaded_assets->active_level_code.empty())
    {
        sandbox.mounted_audio_examined = loaded_assets->mounted_audio_examined;
        sandbox.mounted_audio_decoded = loaded_assets->mounted_audio_decoded;
        sandbox.mounted_audio_eligible = loaded_assets->mounted_audio_eligible;
        sandbox.mounted_audio_truncated = loaded_assets->mounted_audio_truncated;
        sandbox.mounted_audio_read_failed = loaded_assets->mounted_audio_read_failed;
        if (log != nullptr)
        {
            log->Info("sandbox_3d",
                "level audio coverage: examined=" + std::to_string(sandbox.mounted_audio_examined) +
                    " eligible=" + std::to_string(sandbox.mounted_audio_eligible) +
                    " bound=" + std::to_string(sandbox.loaded_level_audio_clip_count) +
                    " truncated=" + (sandbox.mounted_audio_truncated ? "yes" : "no") +
                    " read_failed=" + (sandbox.mounted_audio_read_failed ? "yes" : "no"));
        }
    }

    DiagnosticSceneRollbackGuard rollback(
        host, presentation->mesh_handles, presentation->mesh_count);
    SandboxTextureRollbackGuard hud_texture_rollback(
        host, sandbox.hud_texture_handle);
    SandboxTextureRollbackGuard texture_rollback(
        host, sandbox.environment_texture_handle);
    SandboxExtraTexturesRollbackGuard extra_textures_rollback(
        host, sandbox.extra_environment_texture_handles,
        sandbox.extra_environment_texture_count);

    // Upload the mandatory compact project-authored 2D HUD + 4-band actor
    // Lambertian palette atlas (448x64 RGBA8) FIRST so its GPU texture slot and
    // logical byte budget are reserved before optional primary/extra level
    // textures are uploaded. Initial HUD text and actor palette rows are
    // rasterized and pushed in-place via UpdateRgba8Texture once state is ready.
    try
    {
        sandbox.hud_pixels.assign(
            static_cast<std::size_t>(kSandboxHudTextureWidth) *
                static_cast<std::size_t>(kSandboxHudAtlasHeight) * 4U,
            std::byte{0U});
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            std::string{"3D sandbox HUD backing allocation failed"});
    }
    auto uploaded_hud = host.UploadRgba8Texture(runtime::Rgba8TextureUploadView{
        .width = kSandboxHudTextureWidth,
        .height = kSandboxHudAtlasHeight,
        .pixels = sandbox.hud_pixels,
    });
    if (!uploaded_hud)
    {
        return std::unexpected(
            "3D sandbox HUD texture upload failed: " + uploaded_hud.error());
    }
    sandbox.hud_texture_handle = *uploaded_hud;

    // Upload expanded level/cooked RGBA8 texture(s) when available (failing soft to
    // the 16x16 procedural checker if the primary texture upload fails, and failing
    // soft on optional extra textures), otherwise upload the bounded 16x16
    // RGBA8 project-authored dev-checker albedo texture once for textured UV 3D
    // environment rendering (fail-soft to flat if DXIL unavailable).
    {
        if (loaded_assets != nullptr && !loaded_assets->environment_textures.empty())
        {
            const auto& surfaces = loaded_assets->environment_textures;
            const std::size_t limit = std::min<std::size_t>(
                surfaces.size(), Sandbox3DState::kMaximumSandboxLevelTextures);
            std::vector<runtime::RenderTextureHandle> uploaded_handles;
            LevelTextureRollbackGuard upload_guard(host, uploaded_handles);
            try
            {
                const LevelTextureUpload upload =
                    UploadLevelTextures(host, surfaces, limit, uploaded_handles);
                if (!uploaded_handles.empty())
                {
                    sandbox.environment_texture_handle = uploaded_handles.front();
                    sandbox.uses_loaded_level_texture = true;
                    sandbox.loaded_level_texture_width = surfaces.front().base.width;
                    sandbox.loaded_level_texture_height = surfaces.front().base.height;
                    for (std::size_t i = 1U; i < uploaded_handles.size(); ++i)
                    {
                        sandbox.extra_environment_texture_handles
                            [sandbox.extra_environment_texture_count++] = uploaded_handles[i];
                    }
                    sandbox.loaded_level_texture_count =
                        static_cast<std::uint32_t>(uploaded_handles.size());
                }
                upload_guard.Dismiss();
                sandbox.mip_texture_count = upload.mip_textures;
                sandbox.mip_level_count = upload.mip_levels;
                sandbox.mip_logical_bytes = upload.mip_logical_bytes;
                sandbox.mip_omitted_count = upload.mip_omitted;
                if (upload.error && log != nullptr)
                {
                    log->Info("sandbox_3d", uploaded_handles.empty()
                        ? "loaded level texture upload fell back to procedural checker: " +
                            *upload.error
                        : "extra loaded level texture upload stopped at slot " +
                            std::to_string(uploaded_handles.size()) + ": " + *upload.error);
                }
            }
            catch (const std::bad_alloc&)
            {
                // upload_guard releases any partial uploads; fall back to procedural checker.
            }
        }
        if (!sandbox.environment_texture_handle.valid())
        {
            const auto checker_pixels = BuildSandboxCheckerTexturePixels();
            auto uploaded_checker = host.UploadRgba8Texture(runtime::Rgba8TextureUploadView{
                .width = kSandboxCheckerTextureSize,
                .height = kSandboxCheckerTextureSize,
                .pixels = checker_pixels,
            });
            if (!uploaded_checker)
            {
                return std::unexpected(
                    "3D sandbox environment texture upload failed: " +
                    uploaded_checker.error());
            }
            sandbox.environment_texture_handle = *uploaded_checker;
            sandbox.uses_loaded_level_texture = false;
            sandbox.loaded_level_texture_width = 0U;
            sandbox.loaded_level_texture_height = 0U;
            sandbox.loaded_level_texture_count = 0U;
        }
    }

    constexpr std::size_t kMaximumSandboxEnvironmentMeshes =
        Sandbox3DState::kMaximumSandboxEnvironmentMeshes;
    constexpr asset::Matrix4x4IR kIdentityMatrix{
        .row_major = {
            1.0F, 0.0F, 0.0F, 0.0F,
            0.0F, 1.0F, 0.0F, 0.0F,
            0.0F, 0.0F, 1.0F, 0.0F,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };

    const asset::LevelSpatialIR* const effective_spatial =
        cooked_scene != nullptr ? &cooked_scene->spatial : spatial;
    asset::Float3IR spawn_origin{.x = 0.0F, .y = 0.0F, .z = sandbox.player_params.radius};
    bool loaded_geometry_ready = false;
    if (effective_spatial != nullptr && !effective_spatial->terrain_cells.empty())
    {
        auto canonical_scene = runtime::BuildCanonicalLevelScene(*effective_spatial);
        std::vector<gameplay::CollisionTriangle> level_collision =
            gameplay::BuildLevelCollisionTriangles(*effective_spatial);
        auto built_level_bvh = gameplay::BuildSpatialBvh(level_collision);
        const std::optional<asset::Float3IR> loaded_spawn =
            (built_level_bvh && !built_level_bvh->empty())
                ? ComputeWalkableLoadedSpawn(*built_level_bvh, sandbox.player_params.radius)
                : std::nullopt;
        if (canonical_scene && !canonical_scene->cells.empty() &&
            !level_collision.empty() && built_level_bvh && loaded_spawn)
        {
            std::vector<const runtime::CanonicalLevelSceneCell*> non_empty_cells;
            try
            {
                non_empty_cells.reserve(canonical_scene->cells.size());
            }
            catch (const std::bad_alloc&)
            {
                return std::unexpected(
                    std::string{"3D sandbox level cell list allocation failed"});
            }
            for (const runtime::CanonicalLevelSceneCell& cell : canonical_scene->cells)
            {
                if (!cell.render_mesh.positions.empty() &&
                    !cell.render_mesh.triangle_indices.empty())
                {
                    non_empty_cells.push_back(&cell);
                }
            }
            sandbox.loaded_level_cell_count =
                static_cast<std::uint32_t>(non_empty_cells.size());
            const std::size_t total_tex_count =
                sandbox.uses_loaded_level_texture
                    ? static_cast<std::size_t>(sandbox.loaded_level_texture_count)
                    : std::size_t{0U};

            bool uploaded_vum_world = false;
            if (loaded_assets != nullptr &&
                !loaded_assets->vum_render_batches.empty() &&
                sandbox.uses_loaded_level_texture &&
                total_tex_count > 0U &&
                loaded_assets->vum_render_batches.size() <=
                    kMaximumSandboxEnvironmentMeshes)
            {
                const std::size_t mesh_count_before = presentation->mesh_count;
                const std::size_t env_count_before = sandbox.environment_mesh_count;
                bool all_vum_uploaded = true;
                std::uint32_t fallback_meshes = 0U;
                std::vector<std::array<float, 2U>> neutral_uvs;
                for (const LoadedLevelSandboxAssets::BatchedVisualMesh& batch :
                     loaded_assets->vum_render_batches)
                {
                    if (batch.positions.empty() || batch.indices.empty() ||
                        batch.uvs.size() != batch.positions.size() ||
                        (!batch.vertex_colors.empty() &&
                         batch.vertex_colors.size() != batch.positions.size()))
                    {
                        all_vum_uploaded = false;
                        break;
                    }
                    const bool missing = batch.texture_slot >= total_tex_count;
                    if (missing)
                    {
                        try
                        {
                            neutral_uvs.assign(batch.positions.size(), kNeutralMaterialUv);
                        }
                        catch (const std::bad_alloc&)
                        {
                            all_vum_uploaded = false;
                            break;
                        }
                        fallback_meshes += batch.source_mesh_count;
                    }
                    // The mounted tint already describes the scene's light
                    // variation. Avoid applying the diagnostic key a second
                    // time. Keep ordinary lighting for the neutral fallback.
                    const auto lighting = !missing && !batch.vertex_colors.empty()
                        ? TexturedMeshLighting::VertexOnly : TexturedMeshLighting::Directional;
                    auto uploaded = host.UploadRenderMesh(runtime::RenderMeshUploadView{
                        .positions = batch.positions,
                        .triangle_indices = batch.indices,
                        .uvs = missing ? neutral_uvs : batch.uvs,
                        .vertex_colors = batch.vertex_colors,
                    }, lighting);
                    if (!uploaded)
                    {
                        if (log != nullptr)
                        {
                            log->Info("sandbox_3d",
                                "VUM visual batch upload fell back to COL geometry: " +
                                    uploaded.error());
                        }
                        all_vum_uploaded = false;
                        break;
                    }
                    const std::size_t slot = sandbox.environment_mesh_count;
                    presentation->mesh_handles[presentation->mesh_count++] = *uploaded;
                    sandbox.environment_mesh_handles[slot] = *uploaded;
                    sandbox.environment_local_to_world[slot] = kIdentityMatrix;
                    sandbox.environment_colors[slot] = kSandboxLevelMeshColor;
                    sandbox.environment_texture_indices[slot] =
                        missing ? kUnmappedTexture : batch.texture_slot;
                    sandbox.environment_blend_modes[slot] = batch.blend_mode;
                    sandbox.environment_fog_enabled[slot] = batch.fog_enabled;
                    ++sandbox.environment_mesh_count;
                }
                if (all_vum_uploaded &&
                    sandbox.environment_mesh_count > env_count_before)
                {
                    sandbox.uses_provisional_vum_visual_meshes = true;
                    sandbox.requested_texture_count = loaded_assets->requested_texture_count;
                    sandbox.fallback_visual_mesh_count = fallback_meshes;
                    sandbox.uses_vum_vertex_lighting = loaded_assets->vum_has_vertex_lighting;
                    sandbox.loaded_level_rendered_cell_count =
                        loaded_assets->vum_rendered_cell_count;
                    sandbox.loaded_level_shared_cell_count = static_cast<std::uint32_t>(
                        std::count_if(non_empty_cells.begin(), non_empty_cells.end(),
                            [&](const runtime::CanonicalLevelSceneCell* cell) {
                                const std::size_t ordinal = cell->source_cell_ordinal.value;
                                return ordinal < loaded_assets->vum_rendered_source_cells.size() &&
                                    loaded_assets->vum_rendered_source_cells[ordinal] != 0U;
                            }));
                    uploaded_vum_world = true;
                }
                else
                {
                    while (presentation->mesh_count > mesh_count_before)
                    {
                        --presentation->mesh_count;
                        const runtime::RenderMeshHandle partial =
                            presentation->mesh_handles[presentation->mesh_count];
                        presentation->mesh_handles[presentation->mesh_count] = {};
                        if (partial.valid())
                        {
                            try
                            {
                                static_cast<void>(host.ReleaseRenderMesh(partial));
                            }
                            catch (...)
                            {
                            }
                        }
                    }
                    while (sandbox.environment_mesh_count > env_count_before)
                    {
                        --sandbox.environment_mesh_count;
                        sandbox.environment_mesh_handles[sandbox.environment_mesh_count] = {};
                        sandbox.environment_local_to_world[sandbox.environment_mesh_count] = {};
                        sandbox.environment_colors[sandbox.environment_mesh_count] = {};
                        sandbox.environment_texture_indices[sandbox.environment_mesh_count] = 0U;
                    }
                    sandbox.uses_provisional_vum_visual_meshes = false;
                    sandbox.uses_vum_vertex_lighting = false;
                }
            }

            constexpr std::size_t kColDirectUploadCellThreshold = 40U;
            if (!uploaded_vum_world &&
                non_empty_cells.size() <= kColDirectUploadCellThreshold)
            {
                for (const runtime::CanonicalLevelSceneCell* const cell_ptr : non_empty_cells)
                {
                    const runtime::CanonicalLevelSceneCell& cell = *cell_ptr;
                    auto projected = BuildSandboxBoxProjectedMesh(
                        cell.render_mesh.positions, cell.render_mesh.triangle_indices);
                    if (!projected)
                    {
                        return std::unexpected(std::move(projected.error()));
                    }
                    auto uploaded = host.UploadRenderMesh(runtime::RenderMeshUploadView{
                        .positions = projected->positions,
                        .triangle_indices = projected->triangle_indices,
                        .uvs = projected->uvs,
                    });
                    if (!uploaded)
                    {
                        return std::unexpected(
                            "3D sandbox level mesh upload failed: " + uploaded.error());
                    }
                    const std::size_t slot = sandbox.environment_mesh_count;
                    presentation->mesh_handles[presentation->mesh_count++] = *uploaded;
                    sandbox.environment_mesh_handles[slot] = *uploaded;
                    sandbox.environment_local_to_world[slot] = cell.local_to_world;
                    sandbox.environment_colors[slot] = kSandboxLevelMeshColor;
                    sandbox.environment_texture_indices[slot] =
                        total_tex_count > 0U
                            ? static_cast<std::uint16_t>(slot % total_tex_count)
                            : std::uint16_t{0U};
                    ++sandbox.environment_mesh_count;
                    ++sandbox.loaded_level_rendered_cell_count;
                }
            }
            else if (!uploaded_vum_world)
            {
                // World-space static mesh batching so large multi-cell levels
                // upload and render every non-empty cell within the fixed GPU draw cap.
                constexpr std::size_t kMaxIndicesPerBatch = 250'000U;
                const std::size_t target_batches = std::min<std::size_t>(
                    kMaximumSandboxEnvironmentMeshes,
                    std::max<std::size_t>(
                        8U, total_tex_count > 1U ? total_tex_count * 2U : 16U));
                const std::size_t total_cells = non_empty_cells.size();

                std::vector<asset::Float3IR> merged_positions;
                std::vector<std::uint32_t> merged_indices;

                auto flush_batch = [&](const std::uint32_t batch_cell_count)
                    -> std::expected<void, std::string> {
                    if (merged_positions.empty() || merged_indices.empty())
                        return {};
                    if (sandbox.environment_mesh_count >= kMaximumSandboxEnvironmentMeshes)
                    {
                        return std::unexpected(std::string{
                            "3D sandbox batched level exceeded maximum environment mesh slots"});
                    }
                    auto projected = BuildSandboxBoxProjectedMesh(
                        merged_positions, merged_indices);
                    if (!projected)
                    {
                        return std::unexpected(std::move(projected.error()));
                    }
                    auto uploaded = host.UploadRenderMesh(runtime::RenderMeshUploadView{
                        .positions = projected->positions,
                        .triangle_indices = projected->triangle_indices,
                        .uvs = projected->uvs,
                    });
                    if (!uploaded)
                    {
                        return std::unexpected(
                            "3D sandbox batched level mesh upload failed: " +
                            uploaded.error());
                    }
                    const std::size_t slot = sandbox.environment_mesh_count;
                    presentation->mesh_handles[presentation->mesh_count++] = *uploaded;
                    sandbox.environment_mesh_handles[slot] = *uploaded;
                    sandbox.environment_local_to_world[slot] = kIdentityMatrix;
                    sandbox.environment_colors[slot] = kSandboxLevelMeshColor;
                    sandbox.environment_texture_indices[slot] =
                        total_tex_count > 0U
                            ? static_cast<std::uint16_t>(slot % total_tex_count)
                            : std::uint16_t{0U};
                    ++sandbox.environment_mesh_count;
                    sandbox.loaded_level_rendered_cell_count += batch_cell_count;
                    merged_positions.clear();
                    merged_indices.clear();
                    return {};
                };

                try
                {
                    constexpr std::size_t kMaxU32 = static_cast<std::size_t>(
                        std::numeric_limits<std::uint32_t>::max());
                    for (std::size_t b = 0U; b < target_batches; ++b)
                    {
                        const std::size_t begin = (b * total_cells) / target_batches;
                        const std::size_t end = ((b + 1U) * total_cells) / target_batches;
                        if (begin >= end)
                            continue;

                        merged_positions.clear();
                        merged_indices.clear();
                        std::size_t reserve_positions = 0U;
                        std::size_t reserve_indices = 0U;
                        for (std::size_t idx = begin; idx < end; ++idx)
                        {
                            const runtime::CanonicalLevelSceneCell& cell =
                                *non_empty_cells[idx];
                            const std::size_t cp = cell.render_mesh.positions.size();
                            const std::size_t ci = cell.render_mesh.triangle_indices.size();
                            reserve_positions =
                                cp >= kMaxIndicesPerBatch - reserve_positions
                                    ? kMaxIndicesPerBatch
                                    : (reserve_positions + cp);
                            reserve_indices =
                                ci >= kMaxIndicesPerBatch - reserve_indices
                                    ? kMaxIndicesPerBatch
                                    : (reserve_indices + ci);
                        }
                        merged_positions.reserve(reserve_positions);
                        merged_indices.reserve(reserve_indices);
                        std::uint32_t batch_cell_count = 0U;

                        for (std::size_t idx = begin; idx < end; ++idx)
                        {
                            const runtime::CanonicalLevelSceneCell& cell =
                                *non_empty_cells[idx];
                            const std::size_t cell_indices =
                                cell.render_mesh.triangle_indices.size();
                            const std::size_t cell_positions =
                                cell.render_mesh.positions.size();

                            if ((cell_indices % 3U) != 0U)
                            {
                                return std::unexpected(std::string{
                                    "3D sandbox batched level triangle index count is not a multiple of 3"});
                            }
                            if (static_cast<std::uint64_t>(cell_positions) >
                                std::numeric_limits<std::uint32_t>::max())
                            {
                                return std::unexpected(std::string{
                                    "3D sandbox batched level vertex count overflow"});
                            }

                            const bool exceeds_index_cap =
                                !merged_indices.empty() &&
                                (cell_indices > kMaxIndicesPerBatch ||
                                 merged_indices.size() >
                                     kMaxIndicesPerBatch - cell_indices);
                            const bool exceeds_vertex_offset =
                                !merged_positions.empty() &&
                                merged_positions.size() > kMaxU32 - cell_positions;
                            if (exceeds_index_cap || exceeds_vertex_offset)
                            {
                                const std::size_t remaining_partitions =
                                    target_batches - 1U - b;
                                if (sandbox.environment_mesh_count + 2U +
                                        remaining_partitions <=
                                    kMaximumSandboxEnvironmentMeshes)
                                {
                                    auto flushed = flush_batch(batch_cell_count);
                                    if (!flushed)
                                        return std::unexpected(std::move(flushed.error()));
                                    batch_cell_count = 0U;
                                }
                                else if (exceeds_vertex_offset)
                                {
                                    return std::unexpected(std::string{
                                        "3D sandbox batched level vertex count overflow"});
                                }
                            }

                            const std::uint32_t vertex_offset =
                                static_cast<std::uint32_t>(merged_positions.size());
                            for (const asset::Float3IR& local_pos :
                                 cell.render_mesh.positions)
                            {
                                const auto world_pos = TransformPointByRowMajorMatrix(
                                    cell.local_to_world, local_pos);
                                if (!world_pos)
                                {
                                    return std::unexpected(std::string{
                                        "3D sandbox batched level vertex transform is non-finite"});
                                }
                                merged_positions.push_back(*world_pos);
                            }
                            for (const std::uint32_t local_idx :
                                 cell.render_mesh.triangle_indices)
                            {
                                if (local_idx >= cell_positions)
                                {
                                    return std::unexpected(std::string{
                                        "3D sandbox batched level triangle index out of range"});
                                }
                                merged_indices.push_back(vertex_offset + local_idx);
                            }
                            ++batch_cell_count;
                        }

                        auto flushed = flush_batch(batch_cell_count);
                        if (!flushed)
                            return std::unexpected(std::move(flushed.error()));
                    }
                }
                catch (const std::bad_alloc&)
                {
                    return std::unexpected(
                        std::string{"3D sandbox batched level allocation failed"});
                }
            }
            if (sandbox.environment_mesh_count > 0U)
            {
                if (!uploaded_vum_world)
                    sandbox.loaded_level_shared_cell_count = sandbox.loaded_level_rendered_cell_count;
                sandbox.collision_triangles = std::move(level_collision);
                sandbox.collision_bvh = std::move(*built_level_bvh);
                sandbox.uses_loaded_level_geometry = true;
                sandbox.uses_cooked_package_geometry = (cooked_scene != nullptr);
                spawn_origin = *loaded_spawn;
                loaded_geometry_ready = true;
            }
        }
        else if (log != nullptr && cooked_scene == nullptr)
        {
            log->Info("sandbox_3d",
                "loaded level spatial had no walkable canonical cells; using synthetic project sandbox arena");
        }
    }

    if (!loaded_geometry_ready && cooked_scene != nullptr)
    {
        return std::unexpected(std::string{
            "3D sandbox cooked package produced no renderable geometry"});
    }

    if (!loaded_geometry_ready)
    {
        // Synthetic project-authored walkable sandbox arena: flat floor slab with
        // top surface at z = 0 and a side cover block for occlusion/wall-slide tests.
        const asset::RenderMeshIR floor_mesh =
            BuildSandboxBoxMesh(-48.0F, 48.0F, -48.0F, 48.0F, -1.0F, 0.0F);
        auto projected_floor = BuildSandboxBoxProjectedMesh(
            floor_mesh.positions, floor_mesh.triangle_indices);
        if (!projected_floor)
        {
            return std::unexpected(std::move(projected_floor.error()));
        }
        auto uploaded_floor = host.UploadRenderMesh(runtime::RenderMeshUploadView{
            .positions = projected_floor->positions,
            .triangle_indices = projected_floor->triangle_indices,
            .uvs = projected_floor->uvs,
        });
        if (!uploaded_floor)
        {
            return std::unexpected(
                "3D sandbox floor mesh upload failed: " + uploaded_floor.error());
        }
        presentation->mesh_handles[presentation->mesh_count++] = *uploaded_floor;
        sandbox.environment_mesh_handles[sandbox.environment_mesh_count] = *uploaded_floor;
        sandbox.environment_local_to_world[sandbox.environment_mesh_count] = kIdentityMatrix;
        sandbox.environment_colors[sandbox.environment_mesh_count] = kSandboxFloorMeshColor;
        sandbox.environment_texture_indices[sandbox.environment_mesh_count] = 0U;
        ++sandbox.environment_mesh_count;

        const asset::RenderMeshIR cover_mesh =
            BuildSandboxBoxMesh(-22.0F, -14.0F, 8.0F, 12.0F, 0.0F, 12.0F);
        auto projected_cover = BuildSandboxBoxProjectedMesh(
            cover_mesh.positions, cover_mesh.triangle_indices);
        if (!projected_cover)
        {
            return std::unexpected(std::move(projected_cover.error()));
        }
        auto uploaded_cover = host.UploadRenderMesh(runtime::RenderMeshUploadView{
            .positions = projected_cover->positions,
            .triangle_indices = projected_cover->triangle_indices,
            .uvs = projected_cover->uvs,
        });
        if (!uploaded_cover)
        {
            return std::unexpected(
                "3D sandbox cover mesh upload failed: " + uploaded_cover.error());
        }
        presentation->mesh_handles[presentation->mesh_count++] = *uploaded_cover;
        sandbox.environment_mesh_handles[sandbox.environment_mesh_count] = *uploaded_cover;
        sandbox.environment_local_to_world[sandbox.environment_mesh_count] = kIdentityMatrix;
        sandbox.environment_colors[sandbox.environment_mesh_count] = kSandboxCoverMeshColor;
        sandbox.environment_texture_indices[sandbox.environment_mesh_count] = 0U;
        ++sandbox.environment_mesh_count;

        sandbox.collision_triangles.reserve(14U);
        // Top walkable floor surface at z = 0.
        sandbox.collision_triangles.push_back(gameplay::CollisionTriangle{
            .a = {.x = -48.0F, .y = -48.0F, .z = 0.0F},
            .b = {.x = 48.0F, .y = -48.0F, .z = 0.0F},
            .c = {.x = 48.0F, .y = 48.0F, .z = 0.0F},
        });
        sandbox.collision_triangles.push_back(gameplay::CollisionTriangle{
            .a = {.x = -48.0F, .y = -48.0F, .z = 0.0F},
            .b = {.x = 48.0F, .y = 48.0F, .z = 0.0F},
            .c = {.x = -48.0F, .y = 48.0F, .z = 0.0F},
        });
        AppendBoxCollisionTriangles(
            sandbox.collision_triangles, -22.0F, -14.0F, 8.0F, 12.0F, 0.0F, 12.0F);
        auto built_arena_bvh = gameplay::BuildSpatialBvh(sandbox.collision_triangles);
        if (!built_arena_bvh)
        {
            return std::unexpected(
                "3D sandbox spatial BVH build failed: " + built_arena_bvh.error().message);
        }
        sandbox.collision_bvh = std::move(*built_arena_bvh);
        std::uint32_t synth_cover_id = 1U;
        AppendCoverBoxSegments(sandbox.cover_segments, synth_cover_id,
            asset::Float3IR{.x = -22.0F, .y = 8.0F, .z = 0.0F},
            asset::Float3IR{.x = -14.0F, .y = 12.0F, .z = 12.0F},
            gameplay::CoverHeight::HighCover);
    }

    // Consume optional CookedSceneManifestIR (spawn, tactical covers, objectives,
    // triggers, and multi-NPC patrol routes) when present on a cooked package.
    const asset::CookedSceneManifestIR* const scene_manifest =
        (cooked_scene != nullptr && cooked_scene->scene_manifest.has_value())
            ? &*cooked_scene->scene_manifest
            : nullptr;
    if (scene_manifest != nullptr)
    {
        sandbox.uses_scene_manifest = true;
        if (scene_manifest->has_spawn && IsFinitePoint(scene_manifest->spawn))
        {
            spawn_origin = SnapSandboxPositionToWalkableFloor(
                sandbox.collision_bvh, scene_manifest->spawn,
                sandbox.player_params.radius);
        }
        std::uint32_t next_cover_id = 1U;
        sandbox.cover_segments.reserve(scene_manifest->covers.size() * 4U);
        for (const asset::CookedSceneCoverIR& cover : scene_manifest->covers)
        {
            const gameplay::CoverHeight h =
                cover.height == asset::CookedCoverHeight::High
                    ? gameplay::CoverHeight::HighCover
                    : gameplay::CoverHeight::LowCover;
            AppendCoverBoxSegments(sandbox.cover_segments, next_cover_id,
                cover.minimum, cover.maximum, h);
        }
    }
    sandbox.floor_cover_scratch.reserve(sandbox.cover_segments.size());

    // Build the rigged 11-joint project-authored diagnostic humanoid + procedural
    // idle/walk/crouch/aim clips and upload skinned actor meshes for player and NPC
    // (plus trigger & projectile markers).
    auto built_actor = runtime::BuildDiagnosticHumanoidActor();
    if (!built_actor || !built_actor->model.skeleton.has_value())
    {
        return std::unexpected(
            std::string{"3D sandbox diagnostic humanoid actor creation failed"});
    }
    auto built_idle = runtime::BuildDiagnosticIdleClip(*built_actor->model.skeleton);
    auto built_walk = runtime::BuildDiagnosticWalkClip(*built_actor->model.skeleton);
    auto built_crouch = runtime::BuildDiagnosticCrouchClip(*built_actor->model.skeleton);
    auto built_aim = runtime::BuildDiagnosticAimClip(*built_actor->model.skeleton);
    if (!built_idle || !built_walk || !built_crouch || !built_aim)
    {
        return std::unexpected(
            std::string{"3D sandbox diagnostic humanoid clip creation failed"});
    }
    auto initial_skin = runtime::EvaluateTacticalActorMesh(
        *built_actor, *built_idle, *built_walk, *built_crouch, *built_aim,
        0.0F, 0.0F, 0.0F, 0.0F);
    if (!initial_skin || initial_skin->positions.empty() || initial_skin->indices.empty())
    {
        return std::unexpected(
            std::string{"3D sandbox initial humanoid skinning evaluation failed"});
    }
    sandbox.humanoid_actor = std::move(*built_actor);
    sandbox.humanoid_idle_clip = std::move(*built_idle);
    sandbox.humanoid_walk_clip = std::move(*built_walk);
    sandbox.humanoid_crouch_clip = std::move(*built_crouch);
    sandbox.humanoid_aim_clip = std::move(*built_aim);
    sandbox.skinned_actors_active = true;
    sandbox.player_skinned_sample_vertex = initial_skin->positions[std::min(
        kSandboxSkinnedSampleVertexIndex, initial_skin->positions.size() - 1U)];

    auto shaded_player = BuildShadedHumanoidGeometry(*initial_skin, 0U, sandbox.humanoid_actor);
    auto shaded_npc = BuildShadedHumanoidGeometry(*initial_skin, 1U, sandbox.humanoid_actor);
    if (!shaded_player || !shaded_npc)
    {
        return std::unexpected(
            std::string{"3D sandbox shaded humanoid geometry build failed"});
    }

    // Prefer live ISO .SKM/.SKEL/.SKA actor bundle when available on mounted disc;
    // fail-soft cleanly to the procedural 11-joint humanoid proxy on synthetic scenes.
    std::optional<EvaluatedIsoActorMesh> iso_initial_mesh;
    if (loaded_assets != nullptr && loaded_assets->iso_actor_bundle.has_value())
    {
        const std::size_t init_clip_idx = SelectIsoActorClipIndex(
            loaded_assets->iso_actor_bundle->clips, false, false, false);
        const asset::CookedAnimationClipIR* first_clip =
            !loaded_assets->iso_actor_bundle->clips.empty()
                ? &loaded_assets->iso_actor_bundle->clips[init_clip_idx]
                : nullptr;
        iso_initial_mesh = EvaluateIsoSkinnedActorMesh(
            loaded_assets->iso_actor_bundle->model, first_clip, 0.0F,
            1.8F / kSandboxHumanoidScale);
    }

    auto uploaded_player = iso_initial_mesh.has_value()
        ? host.UploadRenderMesh(runtime::RenderMeshUploadView{
              .positions = iso_initial_mesh->positions,
              .triangle_indices = iso_initial_mesh->indices,
              .uvs = iso_initial_mesh->uvs,
          })
        : host.UploadRenderMesh(runtime::RenderMeshUploadView{
              .positions = shaded_player->positions,
              .triangle_indices = shaded_player->indices,
              .uvs = shaded_player->uvs,
          });
    if (!uploaded_player && iso_initial_mesh.has_value())
    {
        iso_initial_mesh.reset();
        uploaded_player = host.UploadRenderMesh(runtime::RenderMeshUploadView{
            .positions = shaded_player->positions,
            .triangle_indices = shaded_player->indices,
            .uvs = shaded_player->uvs,
        });
    }
    if (!uploaded_player)
    {
        return std::unexpected(
            "3D sandbox player mesh upload failed: " + uploaded_player.error());
    }
    sandbox.player_mesh_slot_index = presentation->mesh_count;
    presentation->mesh_handles[presentation->mesh_count++] = *uploaded_player;
    presentation->actor_mesh_handle = *uploaded_player;
    sandbox.player_mesh_handle = *uploaded_player;

    auto uploaded_npc = iso_initial_mesh.has_value()
        ? host.UploadRenderMesh(runtime::RenderMeshUploadView{
              .positions = iso_initial_mesh->positions,
              .triangle_indices = iso_initial_mesh->indices,
              .uvs = iso_initial_mesh->uvs,
          })
        : host.UploadRenderMesh(runtime::RenderMeshUploadView{
              .positions = shaded_npc->positions,
              .triangle_indices = shaded_npc->indices,
              .uvs = shaded_npc->uvs,
          });
    if (!uploaded_npc && iso_initial_mesh.has_value())
    {
        iso_initial_mesh.reset();
        uploaded_npc = host.UploadRenderMesh(runtime::RenderMeshUploadView{
            .positions = shaded_npc->positions,
            .triangle_indices = shaded_npc->indices,
            .uvs = shaded_npc->uvs,
        });
    }
    if (!uploaded_npc)
    {
        return std::unexpected(
            "3D sandbox NPC mesh upload failed: " + uploaded_npc.error());
    }
    sandbox.npc_mesh_slot_index = presentation->mesh_count;
    presentation->mesh_handles[presentation->mesh_count++] = *uploaded_npc;
    sandbox.npc_mesh_handle = *uploaded_npc;

    SandboxTextureRollbackGuard iso_actor_texture_rollback(
        host, sandbox.iso_actor_texture_handle);
    if (iso_initial_mesh.has_value() && loaded_assets != nullptr &&
        loaded_assets->iso_actor_bundle.has_value())
    {
        try
        {
            sandbox.iso_actor_bundle = loaded_assets->iso_actor_bundle;
        }
        catch (const std::bad_alloc&)
        {
            sandbox.iso_actor_bundle.reset();
        }
        if (sandbox.iso_actor_bundle.has_value() &&
            sandbox.iso_actor_bundle->texture.has_value())
        {
            const auto& tex = *sandbox.iso_actor_bundle->texture;
            if (tex.width > 0U && tex.height > 0U && !tex.rgba8_pixels.empty())
            {
                if (auto up_tex = host.UploadRgba8Texture(runtime::Rgba8TextureUploadView{
                        .width = tex.width,
                        .height = tex.height,
                        .pixels = std::as_bytes(
                            std::span<const std::uint8_t>{tex.rgba8_pixels}),
                    }))
                {
                    sandbox.iso_actor_texture_handle = *up_tex;
                }
            }
        }
    }

    auto uploaded_trigger = host.UploadRenderMesh(
        BuildSandboxBoxMesh(-0.9F, 0.9F, -0.9F, 0.9F, -0.08F, 0.08F));
    if (!uploaded_trigger)
    {
        return std::unexpected(
            "3D sandbox trigger mesh upload failed: " + uploaded_trigger.error());
    }
    presentation->mesh_handles[presentation->mesh_count++] = *uploaded_trigger;
    sandbox.trigger_mesh_handle = *uploaded_trigger;

    auto uploaded_projectile = host.UploadRenderMesh(
        BuildSandboxBoxMesh(-0.45F, 0.45F, -0.45F, 0.45F, -0.45F, 0.45F));
    if (!uploaded_projectile)
    {
        return std::unexpected(
            "3D sandbox projectile mesh upload failed: " + uploaded_projectile.error());
    }
    presentation->mesh_handles[presentation->mesh_count++] = *uploaded_projectile;
    sandbox.projectile_mesh_handle = *uploaded_projectile;

    constexpr float kSettleDt = 1.0F / 60.0F;
    SettleSandboxPlayer(sandbox, spawn_origin, kSettleDt);
    // These initialization-only probes borrow the same controller, collision
    // broad phase and shallow-slope correction as play. Only the copied
    // character moves. No clock, objective, patrol or cue advances.
    std::size_t long_walk_budget = 1U << 20U;
    bool needs_lower_start = false;
    const auto can_walk = [&](const float yaw, const bool extended = false,
                              const bool new_position = false) {
        if (!loaded_assets || loaded_assets->provisional_pop_nav_nodes.empty())
            return true;
        const auto& params = sandbox.player_params;
        const auto forward = SandboxPlayerForward(yaw);
        const gameplay::CharacterInput move{.move = forward};
        const auto advance = [&](gameplay::CharacterState& trial) {
            if (extended && long_walk_budget == 0U)
                return false;
            QuerySandboxNearbyTriangles(sandbox.collision_bvh, trial.position,
                params.radius + params.move_speed * kSettleDt + 2.0F,
                sandbox.bvh_query_scratch, sandbox.player_nearby_scratch);
            if (extended)
            {
                // Bound the extra collision work across every direction.
                const auto cost = sandbox.player_nearby_scratch.size();
                if (cost > long_walk_budget)
                {
                    long_walk_budget = 0U;
                    return false;
                }
                long_walk_budget -= cost;
            }
            const auto stepped = gameplay::StepCharacter(trial, move, params,
                sandbox.player_nearby_scratch, kSettleDt);
            trial = KeepMountedGroundContact(sandbox.collision_bvh, trial, stepped,
                move, params, sandbox.player_nearby_scratch);
            return true;
        };
        if (extended)
            return HasSupportedStartWalk(sandbox.player_state, forward,
                params.move_speed * kSettleDt, advance, new_position || yaw != sandbox.player_yaw);

        // Preserve the short-probe policy for the original start selector.
        auto trial = sandbox.player_state;
        for (int step = 0; step < 15; ++step)
            if (!advance(trial))
                return false;
        const auto& start = sandbox.player_state.position;
        const float progress = (trial.position.x - start.x) * forward.x +
            (trial.position.y - start.y) * forward.y;
        if (!(progress >= 0.9F * params.move_speed * 15.0F * kSettleDt))
            return false;
        if (trial.grounded)
            return true;
        const auto floor = sandbox.collision_bvh.Raycast(trial.position,
            {0.0F, 0.0F, -1.0F}, params.radius * 1.25F);
        return floor && floor->normal.z >= params.walkable_normal_dot;
    };
    if (loaded_assets && sandbox.HasMountedGeometry() &&
        sandbox.uses_provisional_vum_visual_meshes && !sandbox.uses_scene_manifest)
    {
        const auto previous = sandbox.player_state;
        const float radius = sandbox.player_params.radius;
        if (const auto alternative = FindSupportedMountedStart(sandbox.collision_bvh,
                previous.position, loaded_assets->provisional_pop_nav_nodes,
                loaded_assets->provisional_pop_npc_spawns, radius,
                sandbox.player_params.walkable_normal_dot))
        {
            SettleSandboxPlayer(sandbox, *alternative, kSettleDt);
            const auto& settled = sandbox.player_state.position;
            const auto rig = ComputeClippedSandboxFollowRig(sandbox);
            const auto distance = [](const asset::Float3IR& a, const asset::Float3IR& b) {
                return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
            };
            // Character collision and the live camera have the final say.
            if (!sandbox.player_state.grounded || !IsFinitePoint(settled) ||
                distance(settled, *alternative) > radius ||
                !(distance(rig.eye, rig.target) >= sandbox.follow_distance * 0.5F))
                sandbox.player_state = previous;
        }
        // The initial line-of-sight check uses the upload batches directly.
        // A blank layer cannot block the view. Missing slots still draw the
        // opaque fallback, so retain those in the check.
        auto visible_batches = loaded_assets->vum_render_batches |
            std::views::filter([&](const auto& batch) {
                return batch.texture_slot >= sandbox.loaded_level_texture_count ||
                    !loaded_assets->environment_textures[batch.texture_slot].blank_layer;
            });
        sandbox.player_yaw = ChooseSandboxStartYaw(sandbox.player_yaw,
            sandbox.player_state.position, sandbox.follow_distance * 0.5F,
            std::ranges::subrange(visible_batches),
            [&](const float yaw) { return ComputeClippedSandboxFollowRig(sandbox, yaw); },
            can_walk);
    }

    const auto clear_arm = [&](const float yaw) {
        const auto rig = ComputeClippedSandboxFollowRig(sandbox, yaw);
        if (sandbox.camera_geometry.Distance(rig.target, rig.eye) ||
            sandbox.camera_geometry.Distance(sandbox.player_state.position, rig.eye))
            return 0.0F;
        return std::hypot(rig.eye.x - rig.target.x, rig.eye.y - rig.target.y,
            rig.eye.z - rig.target.z);
    };

    // Build the follow camera from successfully published visual batches.
    if (loaded_assets && sandbox.HasMountedGeometry() && sandbox.uses_provisional_vum_visual_meshes)
    {
        sandbox.camera_geometry = MountedCameraGeometry::Build(loaded_assets->vum_render_batches,
            loaded_assets->environment_textures, sandbox.loaded_level_texture_count);
        if (sandbox.camera_geometry.empty() && log != nullptr)
            log->Warning("sandbox_3d", "visual camera probes unavailable, using collision geometry");
        if (!sandbox.uses_scene_manifest && !loaded_assets->provisional_pop_nav_nodes.empty() &&
            !sandbox.camera_geometry.empty())
        {
            // Preserve the short-probe result if it already has a continuous
            // two-second path. Use the final clipped rig and opaque visual
            // faces for replacement views, including partially masked foliage.
            bool found = false;
            sandbox.player_yaw = ChooseSupportedWalkYaw(sandbox.player_yaw,
                sandbox.follow_distance * 0.5F, sandbox.player_params.radius * 2.5F,
                [&](const float yaw) {
                    const bool viable = can_walk(yaw, true);
                    found = found || viable;
                    return viable;
                }, clear_arm);
            needs_lower_start = offline && !found && cooked_scene == nullptr &&
                scene_manifest == nullptr && long_walk_budget > 0U;
        }
    }

    // Initialize project-authored multi-phase MissionGraphRuntime DAG from the
    // cooked scene manifest when objectives are authored, falling back cleanly
    // to the default 3-node project DAG otherwise.
    {
        std::optional<gameplay::MissionGraphRuntime> manifest_graph;
        if (scene_manifest != nullptr && !scene_manifest->objectives.empty())
        {
            manifest_graph = BuildSandboxMissionGraphFromManifest(
                *scene_manifest, sandbox.mission_total_phases,
                sandbox.mission_node_phases, sandbox.mission_node_required,
                sandbox.mission_node_trigger_zone_ids,
                sandbox.mission_optional_node_id,
                sandbox.mission_graph_definition);
        }
        if (manifest_graph)
        {
            sandbox.uses_manifest_objectives = true;
            sandbox.mission_graph.emplace(std::move(*manifest_graph));
        }
        else
        {
            const gameplay::MissionGraphDefinition default_def =
                BuildSandboxMissionGraphDefinition();
            auto created_graph =
                gameplay::MissionGraphRuntime::Create(default_def);
            if (!created_graph)
            {
                return std::unexpected(
                    std::string{"3D sandbox mission graph initialization failed"});
            }
            sandbox.mission_graph.emplace(std::move(*created_graph));
            sandbox.mission_graph_definition = default_def;
            sandbox.mission_total_phases = kSandboxMissionTotalPhases;
            sandbox.mission_node_phases.fill(1U);
            sandbox.mission_node_phases[0U] = 1U;
            sandbox.mission_node_phases[1U] = 2U;
            sandbox.mission_node_phases[2U] = 1U;
            sandbox.mission_node_required.fill(false);
            sandbox.mission_node_required[0U] = true;
            sandbox.mission_node_required[1U] = true;
            sandbox.mission_node_trigger_zone_ids.fill(0U);
            sandbox.mission_node_trigger_zone_ids[0U] = kSandboxPrimaryZoneId;
            sandbox.mission_optional_node_id = kSandboxOptionalBonusObjectiveId;
        }
    }

    // Populate world-space trigger zones from manifest (or default ahead of spawn).
    const asset::Float3IR settled_spawn = sandbox.player_state.position;
    if (scene_manifest != nullptr && !scene_manifest->triggers.empty())
    {
        const std::size_t count = std::min(
            scene_manifest->triggers.size(), Sandbox3DState::kMaximumSandboxTriggers);
        std::uint32_t valid_triggers = 0U;
        for (std::size_t t = 0U; t < count; ++t)
        {
            const asset::CookedSceneTriggerIR& src = scene_manifest->triggers[t];
            if (!IsFinitePoint(src.position))
                continue;
            sandbox.triggers[valid_triggers++] = Sandbox3DState::ZoneTrigger{
                .zone_id = static_cast<std::uint32_t>(t + 1U),
                .position = src.position,
                .radius = std::max(0.5F, SanitizeFiniteOrZero(src.radius)),
                .fired = false,
                .visual_floor_z = ResolveSandboxTriggerVisualPadZ(
                    sandbox.collision_bvh, src.position, sandbox.player_params.radius),
            };
        }
        sandbox.trigger_count = valid_triggers;
    }
    else
    {
        const asset::Float3IR default_trigger_pos{
            .x = settled_spawn.x,
            .y = settled_spawn.y + 10.0F,
            .z = settled_spawn.z,
        };
        sandbox.triggers[0U] = Sandbox3DState::ZoneTrigger{
            .zone_id = kSandboxPrimaryZoneId,
            .position = default_trigger_pos,
            .radius = 4.0F,
            .fired = false,
            .visual_floor_z = ResolveSandboxTriggerVisualPadZ(
                sandbox.collision_bvh, default_trigger_pos,
                sandbox.player_params.radius),
        };
        sandbox.trigger_count = 1U;
    }

    // Populate patrolling/engaging diagnostic NPCs from manifest patrols (up to
    // kMaximumSandboxNpcs) or default single patrol ahead of spawn (+Y).
    auto init_npc_common = [&](Sandbox3DNpcRuntime& npc,
                               const asset::Float3IR& raw_origin,
                               const float move_speed) {
        npc.character = gameplay::CharacterState{
            .position = raw_origin,
            .velocity = {},
            .grounded = false,
        };
        for (int settle = 0; settle < 20; ++settle)
        {
            QuerySandboxNearbyTriangles(sandbox.collision_bvh,
                npc.character.position, sandbox.player_params.radius + 4.0F,
                sandbox.bvh_query_scratch, sandbox.npc_nearby_scratch);
            npc.character = gameplay::StepCharacter(npc.character,
                gameplay::CharacterInput{}, sandbox.player_params,
                sandbox.npc_nearby_scratch, kSettleDt);
        }
        npc.facing = {.x = 0.0F, .y = -1.0F, .z = 0.0F};
        npc.vision = gameplay::NpcVisionParams{
            .range = 20.0F,
            .cos_half_angle = 0.5F,
            .eye_height = 2.0F,
            .up = {.x = 0.0F, .y = 0.0F, .z = 1.0F},
        };
        npc.awareness_params = gameplay::NpcAwarenessParams{
            .alerted_seconds = 0.25F,
            .lose_sight_seconds = 2.0F,
            .search_seconds = 4.0F,
        };
        npc.weapon_params = gameplay::WeaponParams{
            .damage = 8.0F,
            .aim_up_seconds = 0.4F,
            .cooldown_seconds = 0.5F,
        };
        npc.health = gameplay::HealthState{.hitpoints = 24.0F, .alive = true};
        npc.move_speed =
            (std::isfinite(move_speed) && move_speed > 0.0F) ? move_speed : 10.0F;
        npc.current_waypoint = 0U;
    };

    if (scene_manifest != nullptr && !scene_manifest->patrols.empty())
    {
        const std::size_t npc_cap = std::min(
            scene_manifest->patrols.size(), Sandbox3DState::kMaximumSandboxNpcs);
        std::uint32_t spawned = 0U;
        for (std::size_t p = 0U; p < npc_cap; ++p)
        {
            const asset::CookedScenePatrolIR& patrol = scene_manifest->patrols[p];
            if (patrol.waypoints.empty())
                continue;
            decltype(Sandbox3DNpcRuntime::patrol_waypoints) finite_waypoints{};
            std::size_t finite_wp_count = 0U;
            for (std::size_t w = 0U;
                 w < patrol.waypoints.size() && finite_wp_count < finite_waypoints.size(); ++w)
            {
                if (IsFinitePoint(patrol.waypoints[w]))
                    finite_waypoints[finite_wp_count++] = patrol.waypoints[w];
            }
            if (finite_wp_count == 0U)
                continue;
            Sandbox3DNpcRuntime& npc = sandbox.npcs[spawned];
            const asset::Float3IR snapped_start = SnapSandboxPositionToWalkableFloor(
                sandbox.collision_bvh, finite_waypoints[0U],
                sandbox.player_params.radius);
            init_npc_common(npc, snapped_start, patrol.speed);
            for (std::size_t w = 0U; w < finite_wp_count; ++w)
            {
                npc.patrol_waypoints[w] = asset::Float3IR{
                    .x = finite_waypoints[w].x,
                    .y = finite_waypoints[w].y,
                    .z = npc.character.position.z,
                };
            }
            npc.patrol_waypoint_count = static_cast<std::uint32_t>(finite_wp_count);
            ++spawned;
        }
        sandbox.npc_count = spawned;
    }
    else if (loaded_assets != nullptr &&
             !loaded_assets->provisional_pop_npc_spawns.empty() &&
             !sandbox.collision_bvh.empty())
    {
        // Provisional clean-room POP multi-NPC placement and nav patrol routing:
        // prioritize nearest walkable POP spawns to the player, snap strictly onto
        // .COL BVH floors, deduplicate overlaps, and assemble bounded patrol loops
        // from explicit NOD: links with an unobstructed proximity fallback.
        bool has_level_bounds = false;
        asset::Float3IR level_min{};
        asset::Float3IR level_max{};
        for (const gameplay::CollisionTriangle& tri : sandbox.collision_bvh.triangles())
        {
            if (!IsFinitePoint(tri.a) || !IsFinitePoint(tri.b) || !IsFinitePoint(tri.c))
                continue;
            for (const asset::Float3IR& v : {tri.a, tri.b, tri.c})
            {
                if (!has_level_bounds)
                {
                    level_min = v;
                    level_max = v;
                    has_level_bounds = true;
                }
                else
                {
                    level_min.x = std::min(level_min.x, v.x);
                    level_min.y = std::min(level_min.y, v.y);
                    level_min.z = std::min(level_min.z, v.z);
                    level_max.x = std::max(level_max.x, v.x);
                    level_max.y = std::max(level_max.y, v.y);
                    level_max.z = std::max(level_max.z, v.z);
                }
            }
        }
        if (has_level_bounds)
        {
            try
            {
                struct PopSpawnCandidate
                {
                    const retail::PopNpcSpawn* spawn = nullptr;
                    double dist2 = 0.0;
                };
                constexpr float kPopAabbPad = 8.0F;
                std::vector<PopSpawnCandidate> pop_candidates;
                pop_candidates.reserve(loaded_assets->provisional_pop_npc_spawns.size());
                for (const retail::PopNpcSpawn& sp :
                     loaded_assets->provisional_pop_npc_spawns)
                {
                    const asset::Float3IR& p = sp.position;
                    if (!IsFinitePoint(p))
                        continue;
                    if (p.x < level_min.x - kPopAabbPad || p.x > level_max.x + kPopAabbPad ||
                        p.y < level_min.y - kPopAabbPad || p.y > level_max.y + kPopAabbPad ||
                        p.z < level_min.z - kPopAabbPad || p.z > level_max.z + kPopAabbPad)
                    {
                        continue;
                    }
                    const double dx =
                        static_cast<double>(p.x) - static_cast<double>(settled_spawn.x);
                    const double dy =
                        static_cast<double>(p.y) - static_cast<double>(settled_spawn.y);
                    const double dz =
                        static_cast<double>(p.z) - static_cast<double>(settled_spawn.z);
                    const double d2 = dx * dx + dy * dy + dz * dz;
                    if (!std::isfinite(d2))
                        continue;
                    pop_candidates.push_back(PopSpawnCandidate{.spawn = &sp, .dist2 = d2});
                }
                std::sort(pop_candidates.begin(), pop_candidates.end(),
                    [](const PopSpawnCandidate& a, const PopSpawnCandidate& b) noexcept {
                        if (a.dist2 != b.dist2)
                            return a.dist2 < b.dist2;
                        return a.spawn->id < b.spawn->id;
                    });

                struct ResolvedPopNavNode
                {
                    bool valid = false;
                    asset::Float3IR snapped_pos{};
                };
                std::vector<ResolvedPopNavNode> resolved_navs(
                    loaded_assets->provisional_pop_nav_nodes.size());
                for (std::size_t n = 0U;
                     n < loaded_assets->provisional_pop_nav_nodes.size(); ++n)
                {
                    const retail::PopNavNode& node =
                        loaded_assets->provisional_pop_nav_nodes[n];
                    if (const auto snapped_nav = SnapPopEntityToWalkableFloor(
                            sandbox.collision_bvh, level_min, level_max, node.position,
                            sandbox.player_params.radius))
                    {
                        resolved_navs[n].valid = true;
                        resolved_navs[n].snapped_pos = *snapped_nav;
                    }
                }

                auto has_unobstructed_patrol_los =
                    [&](const asset::Float3IR& a, const asset::Float3IR& b) noexcept -> bool {
                    if (!IsFinitePoint(a) || !IsFinitePoint(b))
                        return false;
                    const asset::Float3IR pa{
                        .x = a.x,
                        .y = a.y,
                        .z = (a.z - sandbox.player_params.radius) + 1.0F,
                    };
                    const asset::Float3IR pb{
                        .x = b.x,
                        .y = b.y,
                        .z = (b.z - sandbox.player_params.radius) + 1.0F,
                    };
                    if (!IsFinitePoint(pa) || !IsFinitePoint(pb))
                        return false;
                    const double dx = static_cast<double>(pb.x) - static_cast<double>(pa.x);
                    const double dy = static_cast<double>(pb.y) - static_cast<double>(pa.y);
                    const double dz = static_cast<double>(pb.z) - static_cast<double>(pa.z);
                    const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (!std::isfinite(dist))
                        return false;
                    if (!(dist > 1e-4))
                        return true;
                    const float fdist = static_cast<float>(dist);
                    if (!std::isfinite(fdist))
                        return false;
                    const asset::Float3IR dir{
                        .x = static_cast<float>(dx / dist),
                        .y = static_cast<float>(dy / dist),
                        .z = static_cast<float>(dz / dist),
                    };
                    if (!IsFinitePoint(dir))
                        return false;
                    const float cast_dist = std::max(0.0F, fdist - 0.1F);
                    return !sandbox.collision_bvh.Raycast(pa, dir, cast_dist).has_value();
                };

                std::uint32_t spawned_pop = 0U;
                std::uint32_t total_pop_waypoints = 0U;
                std::vector<std::uint8_t> nav_visited(resolved_navs.size(), 0U);
                for (const PopSpawnCandidate& cand : pop_candidates)
                {
                    if (spawned_pop >= Sandbox3DState::kMaximumSandboxNpcs)
                        break;
                    const asset::Float3IR& raw = cand.spawn->position;
                    const double pdx =
                        static_cast<double>(raw.x) - static_cast<double>(settled_spawn.x);
                    const double pdy =
                        static_cast<double>(raw.y) - static_cast<double>(settled_spawn.y);
                    if (!std::isfinite(pdx) || !std::isfinite(pdy) ||
                        (pdx * pdx + pdy * pdy) < 25.0)
                    {
                        continue;
                    }
                    const auto snapped = SnapPopEntityToWalkableFloor(
                        sandbox.collision_bvh, level_min, level_max, raw,
                        sandbox.player_params.radius);
                    if (!snapped)
                        continue;

                    bool overlaps_existing = false;
                    for (std::uint32_t existing = 0U; existing < spawned_pop; ++existing)
                    {
                        const asset::Float3IR& ep =
                            sandbox.npcs[existing].character.position;
                        const double edx =
                            static_cast<double>(snapped->x) - static_cast<double>(ep.x);
                        const double edy =
                            static_cast<double>(snapped->y) - static_cast<double>(ep.y);
                        const double edz =
                            static_cast<double>(snapped->z) - static_cast<double>(ep.z);
                        if (edx * edx + edy * edy + edz * edz < 4.0)
                        {
                            overlaps_existing = true;
                            break;
                        }
                    }
                    if (overlaps_existing)
                        continue;

                    Sandbox3DNpcRuntime& npc = sandbox.npcs[spawned_pop];
                    init_npc_common(npc, *snapped, 10.0F);
                    const asset::Float3IR settled_npc = npc.character.position;

                    constexpr std::uint32_t kMaxPopPatrolWaypoints = 6U;
                    npc.patrol_waypoints[0U] = settled_npc;
                    std::uint32_t wp_count = 1U;
                    bool followed_explicit_link = false;

                    if (!resolved_navs.empty())
                    {
                        std::fill(nav_visited.begin(), nav_visited.end(), std::uint8_t{0U});
                        auto is_far_enough_from_existing_wps =
                            [&](const asset::Float3IR& candidate_wp) noexcept -> bool {
                            for (std::uint32_t w = 0U; w < wp_count; ++w)
                            {
                                const double wdx =
                                    static_cast<double>(candidate_wp.x) -
                                    static_cast<double>(npc.patrol_waypoints[w].x);
                                const double wdy =
                                    static_cast<double>(candidate_wp.y) -
                                    static_cast<double>(npc.patrol_waypoints[w].y);
                                if (wdx * wdx + wdy * wdy < 4.0)
                                    return false;
                            }
                            return true;
                        };

                        std::optional<std::size_t> start_nav;
                        double best_nav_dist2 = 28.0 * 28.0;
                        for (std::size_t n = 0U; n < resolved_navs.size(); ++n)
                        {
                            if (!resolved_navs[n].valid)
                                continue;
                            const asset::Float3IR& np = resolved_navs[n].snapped_pos;
                            if (std::fabs(np.z - settled_npc.z) > 6.0F)
                                continue;
                            const double ndx =
                                static_cast<double>(np.x) - static_cast<double>(settled_npc.x);
                            const double ndy =
                                static_cast<double>(np.y) - static_cast<double>(settled_npc.y);
                            const double d2 = ndx * ndx + ndy * ndy;
                            if (d2 <= best_nav_dist2 &&
                                has_unobstructed_patrol_los(settled_npc, np))
                            {
                                best_nav_dist2 = d2;
                                start_nav = n;
                            }
                        }

                        if (start_nav.has_value())
                        {
                            std::size_t current_nav = *start_nav;
                            nav_visited[current_nav] = 1U;
                            if (is_far_enough_from_existing_wps(
                                    resolved_navs[current_nav].snapped_pos))
                            {
                                npc.patrol_waypoints[wp_count++] =
                                    resolved_navs[current_nav].snapped_pos;
                            }

                            while (wp_count < kMaxPopPatrolWaypoints)
                            {
                                const auto& links =
                                    loaded_assets->provisional_pop_nav_nodes[current_nav].links;
                                const asset::Float3IR& prev_wp =
                                    npc.patrol_waypoints[wp_count - 1U];
                                std::optional<std::size_t> next_nav;
                                for (const retail::PopNavLink& link : links)
                                {
                                    const std::size_t nbr =
                                        static_cast<std::size_t>(link.neighbor);
                                    if (nbr >= resolved_navs.size() ||
                                        nav_visited[nbr] != 0U ||
                                        !resolved_navs[nbr].valid)
                                    {
                                        continue;
                                    }
                                    const asset::Float3IR& nbr_pos =
                                        resolved_navs[nbr].snapped_pos;
                                    if (std::fabs(nbr_pos.z - prev_wp.z) > 6.0F)
                                        continue;
                                    if (!is_far_enough_from_existing_wps(nbr_pos))
                                        continue;
                                    if (!has_unobstructed_patrol_los(prev_wp, nbr_pos))
                                        continue;
                                    next_nav = nbr;
                                    break;
                                }
                                if (!next_nav.has_value())
                                    break;
                                current_nav = *next_nav;
                                nav_visited[current_nav] = 1U;
                                npc.patrol_waypoints[wp_count++] =
                                    resolved_navs[current_nav].snapped_pos;
                                followed_explicit_link = true;
                            }
                        }

                        if (wp_count < 2U ||
                            (!followed_explicit_link && wp_count < 3U))
                        {
                            const std::uint32_t greedy_target = std::min<std::uint32_t>(
                                kMaxPopPatrolWaypoints, wp_count + 4U);
                            while (wp_count < greedy_target)
                            {
                                const asset::Float3IR& prev_wp =
                                    npc.patrol_waypoints[wp_count - 1U];
                                std::optional<std::size_t> best_next;
                                double best_d2 = 28.0 * 28.0;
                                for (std::size_t n = 0U; n < resolved_navs.size(); ++n)
                                {
                                    if (nav_visited[n] != 0U || !resolved_navs[n].valid)
                                        continue;
                                    const asset::Float3IR& np = resolved_navs[n].snapped_pos;
                                    if (std::fabs(np.z - prev_wp.z) > 4.0F)
                                        continue;
                                    const double ndx =
                                        static_cast<double>(np.x) - static_cast<double>(prev_wp.x);
                                    const double ndy =
                                        static_cast<double>(np.y) - static_cast<double>(prev_wp.y);
                                    const double d2 = ndx * ndx + ndy * ndy;
                                    if (!std::isfinite(d2) || d2 < 9.0 || d2 > best_d2)
                                        continue;
                                    if (!is_far_enough_from_existing_wps(np))
                                        continue;
                                    if (!has_unobstructed_patrol_los(prev_wp, np))
                                        continue;
                                    best_d2 = d2;
                                    best_next = n;
                                }
                                if (!best_next.has_value())
                                    break;
                                nav_visited[*best_next] = 1U;
                                npc.patrol_waypoints[wp_count++] =
                                    resolved_navs[*best_next].snapped_pos;
                            }
                        }
                    }

                    npc.patrol_waypoint_count = wp_count;
                    npc.current_waypoint = (wp_count > 1U) ? 1U : 0U;
                    total_pop_waypoints += wp_count;
                    ++spawned_pop;
                }
                sandbox.npc_count = spawned_pop;
                sandbox.active_pop_npc_count = spawned_pop;
                sandbox.active_pop_patrol_waypoint_count = total_pop_waypoints;
            }
            catch (const std::bad_alloc&)
            {
                sandbox.npc_count = 0U;
                sandbox.active_pop_npc_count = 0U;
                sandbox.active_pop_patrol_waypoint_count = 0U;
            }
        }
    }
    if (sandbox.npc_count == 0U)
    {
        Sandbox3DNpcRuntime& npc = sandbox.npcs[0U];
        const asset::Float3IR npc_origin{
            .x = settled_spawn.x,
            .y = settled_spawn.y + 26.0F,
            .z = settled_spawn.z,
        };
        init_npc_common(npc, npc_origin, 10.0F);
        npc.patrol_waypoints[0U] = npc.character.position;
        npc.patrol_waypoints[1U] = asset::Float3IR{
            .x = npc.character.position.x,
            .y = npc.character.position.y - 4.0F,
            .z = npc.character.position.z,
        };
        npc.patrol_waypoint_count = 2U;
        sandbox.npc_count = 1U;
    }

    // Bind the original start after patrol placement. A change of floor
    // must preserve that exact layout for earlier PC saves.
    if (sandbox.HasMountedGeometry() && sandbox.mission_graph)
    {
        if (const auto index = content::FindRetailLevelIndex(sandbox.active_level_code))
        {
            const auto scene_id = [&] {
                const auto initial = SnapshotCheckpoint(sandbox);
                return ComputeSandboxSceneId({
                    .level = content::RetailLevelCodeAt(*index),
                    .initial = initial,
                    .player_params = sandbox.player_params,
                    .player_weapon_params = sandbox.player_weapon_params,
                    .collision = sandbox.collision_triangles,
                    .cover = sandbox.cover_segments,
                    .uses_scene_manifest = sandbox.uses_scene_manifest,
                    .uses_manifest_objectives = sandbox.uses_manifest_objectives,
                    .visual = sandbox.uses_provisional_vum_visual_meshes,
                });
            };
            sandbox.checkpoint_scene = scene_id();
            if (needs_lower_start && loaded_assets && sandbox.checkpoint_scene &&
                sandbox.trigger_count == 1U && !sandbox.uses_manifest_objectives)
            {
                const auto previous = sandbox.player_state;
                const float radius = sandbox.player_params.radius;
                // Keep the default +Y marker on the tested path. No patrols,
                // mission state or camera settings advance during these trials.
                const auto try_floor = [&](const asset::Float3IR& center) {
                    if (long_walk_budget == 0U)
                        return false;
                    SettleSandboxPlayer(sandbox, center, kSettleDt, &long_walk_budget);
                    const auto& pos = sandbox.player_state.position;
                    if (!sandbox.player_state.grounded || !IsFinitePoint(pos) ||
                        mounted_start_detail::Distance(pos, center) > radius)
                        return false;
                    for (std::size_t i = 0U; i < sandbox.npc_count; ++i)
                        if (mounted_start_detail::Distance(pos, sandbox.npcs[i].character.position) <
                            6.0 * radius)
                            return false;
                    return clear_arm(0.0F) >= sandbox.follow_distance * 0.5F &&
                        can_walk(0.0F, true, true);
                };
                const bool accepted = TryLowerMountedStart(sandbox.collision_bvh, settled_spawn,
                    loaded_assets->provisional_pop_nav_nodes, loaded_assets->provisional_pop_npc_spawns,
                    radius, sandbox.player_params.walkable_normal_dot, try_floor);
                if (accepted)
                {
                    auto& marker = sandbox.triggers[0];
                    const SandboxStartLayout original{*sandbox.checkpoint_scene, marker};
                    const auto& pos = sandbox.player_state.position;
                    marker.position = {pos.x, pos.y + 10.0F, pos.z};
                    marker.visual_floor_z = ResolveSandboxTriggerVisualPadZ(
                        sandbox.collision_bvh, marker.position, radius);
                    if (const auto lower = scene_id(); lower && *lower != original.scene)
                    {
                        sandbox.alternate_start = original;
                        sandbox.checkpoint_scene = lower;
                        sandbox.player_yaw = 0.0F;
                    }
                    else
                        marker = original.marker;
                }
                if (!sandbox.alternate_start)
                    sandbox.player_state = previous;
            }
        }
    }

    const SandboxFollowCameraRig follow_rig = ComputeClippedSandboxFollowRig(sandbox);
    const asset::Float3IR follow_eye = follow_rig.eye;
    const asset::Float3IR follow_target = follow_rig.target;
    sandbox.active_camera_eye = follow_eye;
    sandbox.follow_camera_clipped = follow_rig.clipped;
    sandbox.free_fly_pose = SeedFreeFlyPoseFromLookAt(follow_eye, follow_target);

    // Rasterize initial HUD text + 4-band actor Lambertian palette rows into
    // sandbox.hud_pixels and push into the already-uploaded mandatory HUD
    // texture via UpdateRgba8Texture (later frames update it in-place when HUD
    // text changes).
    const std::optional<gameplay::InventoryItem> initial_item =
        gameplay::GetActiveItem(sandbox.loadout);
    const std::size_t initial_required = sandbox.mission_graph
        ? sandbox.mission_graph->TotalRequiredCount()
        : std::size_t{kSandboxMissionRequiredCount};
    sandbox.hud_last_text = FormatSandboxHudLine(
        initial_item ? initial_item->magazine_ammo : std::uint16_t{0U},
        initial_item ? initial_item->reserve_ammo : std::uint16_t{0U},
        sandbox.loadout.active_slot, sandbox.camera_mode, 0U,
        initial_required, 1U, sandbox.mission_total_phases,
        sandbox.player_health.hitpoints,
        SandboxNpcHudLabel(sandbox.npcs[0U].awareness.state), false,
        false, false, 0U, false, sandbox.active_level_code,
        SandboxStanceHudBadge(sandbox.player_state.grounded,
            sandbox.player_crouching, sandbox.player_sprinting),
        sandbox.mouse_look_captured, sandbox.player_aiming);
    RasterizeSandboxHudRgba8(sandbox.hud_last_text, sandbox.hud_pixels, true,
        sandbox.HasMountedGeometry(), false, accessibility.high_contrast_hud);
    auto updated_hud = host.UpdateRgba8Texture(
        sandbox.hud_texture_handle,
        runtime::Rgba8TextureUploadView{
            .width = kSandboxHudTextureWidth,
            .height = kSandboxHudAtlasHeight,
            .pixels = sandbox.hud_pixels,
        });
    if (!updated_hud)
    {
        return std::unexpected(
            "3D sandbox HUD texture update failed: " + updated_hud.error());
    }
    const std::array hud_commands{
        runtime::RenderTextureBlitCommand{
            .texture = sandbox.hud_texture_handle,
            .source = {
                .left = 0U,
                .top = 0U,
                .right = runtime::kNormalizedRenderExtent,
                .bottom = runtime::kNormalizedRenderExtent / 4U,
            },
            .destination = ScaleAccessibilityHudRect(
                runtime::RenderTargetRectQ16{
                    .left = 0U,
                    .top = 0U,
                    .right = runtime::kNormalizedRenderExtent,
                    .bottom = 3584U,
                },
                accessibility.ui_scale_percent),
            .fit_mode = runtime::RenderTextureFitMode::Stretch,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        },
    };
    auto created_hud_draw_list = runtime::RenderDrawList::Create(hud_commands);
    if (!created_hud_draw_list)
    {
        return std::unexpected(
            std::string{"3D sandbox HUD draw-list creation failed"});
    }
    sandbox.hud_draw_list = std::move(*created_hud_draw_list);

    // Build initial camera and draw list atomically before committing.
    const auto view_to_clip = runtime::PerspectiveProjection(
        sandbox.fov_radians, sandbox.aspect_ratio, sandbox.near_plane,
        sandbox.camera_geometry.FarPlane(follow_eye, sandbox.far_plane));
    const auto world_to_view = runtime::LookAtViewMatrix(
        follow_eye, follow_target, asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F});
    if (!view_to_clip || !world_to_view)
    {
        return std::unexpected(
            std::string{"3D sandbox initial camera projection is invalid"});
    }
    const asset::SceneCameraIR initial_camera{
        .world_to_view = sandbox.OrientView(*world_to_view),
        .view_to_clip = *view_to_clip,
    };

    auto& commands = sandbox.draw_command_scratch;
    commands.clear();
    for (std::size_t i = 0U; i < sandbox.environment_mesh_count; ++i)
    {
        const auto composed = runtime::ComposeObjectToClip(
            initial_camera, sandbox.environment_local_to_world[i]);
        if (!composed)
        {
            return std::unexpected(
                std::string{"3D sandbox environment transform is non-finite"});
        }
        const std::uint16_t tex_idx = sandbox.environment_texture_indices[i];
        const runtime::RenderTextureHandle draw_tex = tex_idx == kUnmappedTexture
            ? sandbox.hud_texture_handle :
            (tex_idx > 0U &&
             static_cast<std::size_t>(tex_idx - 1U) <
                 sandbox.extra_environment_texture_count &&
             sandbox.extra_environment_texture_handles[static_cast<std::size_t>(tex_idx - 1U)]
                 .valid())
                ? sandbox.extra_environment_texture_handles[static_cast<std::size_t>(tex_idx - 1U)]
                : sandbox.environment_texture_handle;
        commands.push_back(runtime::RenderMeshDrawCommand{
            .mesh = sandbox.environment_mesh_handles[i],
            .object_to_clip = *composed,
            .color = sandbox.environment_colors[i],
            .raster_mode = runtime::RenderMeshRasterMode::Fill,
            .texture = draw_tex,
            .blend_mode = sandbox.environment_blend_modes[i],
            .fog_enabled = sandbox.environment_fog_enabled[i],
        });
    }
    const runtime::RenderTextureHandle initial_actor_tex =
        sandbox.iso_actor_texture_handle.valid()
            ? sandbox.iso_actor_texture_handle
            : sandbox.hud_texture_handle;
    const asset::Float3IR player_feet{
        .x = sandbox.player_state.position.x,
        .y = sandbox.player_state.position.y,
        .z = sandbox.player_state.position.z - sandbox.player_params.radius,
    };
    const auto player_clip = runtime::ComposeObjectToClip(initial_camera,
        MakeSandboxYawScaleTransform(
            player_feet, sandbox.player_yaw, kSandboxHumanoidScale, kSandboxHumanoidScale));
    if (!player_clip)
    {
        return std::unexpected(
            std::string{"3D sandbox player transform is non-finite"});
    }
    commands.push_back(runtime::RenderMeshDrawCommand{
        .mesh = sandbox.player_mesh_handle,
        .object_to_clip = *player_clip,
        .color = kSandboxPlayerMeshColor,
        .raster_mode = runtime::RenderMeshRasterMode::Fill,
        .texture = initial_actor_tex,
    });
    for (std::uint32_t i = 0U; i < sandbox.npc_count; ++i)
    {
        const asset::Float3IR npc_feet{
            .x = sandbox.npcs[i].character.position.x,
            .y = sandbox.npcs[i].character.position.y,
            .z = sandbox.npcs[i].character.position.z - sandbox.player_params.radius,
        };
        const float npc_yaw = std::atan2(
            sandbox.npcs[i].facing.x, sandbox.npcs[i].facing.y);
        const auto npc_clip = runtime::ComposeObjectToClip(initial_camera,
            MakeSandboxYawScaleTransform(
                npc_feet, npc_yaw, kSandboxHumanoidScale, kSandboxHumanoidScale));
        if (!npc_clip)
        {
            return std::unexpected(
                std::string{"3D sandbox NPC transform is non-finite"});
        }
        commands.push_back(runtime::RenderMeshDrawCommand{
            .mesh = sandbox.npc_mesh_handle,
            .object_to_clip = *npc_clip,
            .color = kSandboxNpcPatrolColor,
            .raster_mode = runtime::RenderMeshRasterMode::Fill,
            .texture = initial_actor_tex,
        });
    }
    for (std::uint32_t i = 0U; i < sandbox.trigger_count; ++i)
    {
        const auto trigger_clip = runtime::ComposeObjectToClip(initial_camera,
            MakeSandboxTriggerPadTransform(
                sandbox.triggers[i].position,
                sandbox.triggers[i].visual_floor_z,
                sandbox.triggers[i].radius));
        if (!trigger_clip)
        {
            return std::unexpected(
                std::string{"3D sandbox trigger transform is non-finite"});
        }
        commands.push_back(runtime::RenderMeshDrawCommand{
            .mesh = sandbox.trigger_mesh_handle,
            .object_to_clip = *trigger_clip,
            .color = kSandboxTriggerMeshColor,
            .raster_mode = runtime::RenderMeshRasterMode::Fill,
        });
    }

    auto created_draw_list = AssignValidatedRenderMeshDrawList(
        presentation->draw_list, commands,
        "3D sandbox draw-list creation failed: ");
    if (!created_draw_list)
    {
        return std::unexpected(std::move(created_draw_list.error()));
    }

    presentation->camera = initial_camera;
    presentation->environment_command_count = sandbox.environment_mesh_count;
    presentation->overlay_draw_list = sandbox.hud_draw_list;
    extra_textures_rollback.Dismiss();
    texture_rollback.Dismiss();
    iso_actor_texture_rollback.Dismiss();
    hud_texture_rollback.Dismiss();
    rollback.Dismiss();

    if (log != nullptr)
    {
        log->Info("sandbox_3d",
            "project-authored 3D sandbox ready: env_meshes=" +
                std::to_string(sandbox.environment_mesh_count) +
                " cells=" + std::to_string(sandbox.loaded_level_shared_cell_count) +
                "/" + std::to_string(sandbox.loaded_level_cell_count) +
                " collision_tris=" + std::to_string(sandbox.collision_triangles.size()) +
                " bvh_nodes=" + std::to_string(sandbox.collision_bvh.node_count()) +
                " npcs=" + std::to_string(sandbox.npc_count) +
                " active_pop_npcs=" + std::to_string(sandbox.active_pop_npc_count) +
                " pop_patrol_waypoints=" +
                std::to_string(sandbox.active_pop_patrol_waypoint_count) +
                " triggers=" + std::to_string(sandbox.trigger_count) +
                " textured=" + (sandbox.environment_texture_handle.valid() ? "yes" : "no") +
                " textures=" + std::to_string(sandbox.loaded_level_texture_count) +
                " vum_vertex_lit=" + (sandbox.uses_vum_vertex_lighting ? "yes" : "no") +
                " hud=" + (sandbox.hud_texture_handle.valid() ? "yes" : "no") +
                " source=" +
                (sandbox.uses_cooked_package_geometry
                        ? "cooked-package"
                        : (sandbox.uses_loaded_level_geometry ? "loaded-level"
                                                              : "synthetic-arena")));
        if (sandbox.uses_provisional_vum_visual_meshes && sandbox.HasMountedGeometry())
        {
            log->Info("sandbox_3d", "level material coverage: requested=" +
                std::to_string(sandbox.requested_texture_count) +
                " resident=" + std::to_string(sandbox.loaded_level_texture_count) +
                " meshes=" + std::to_string(sandbox.provisional_visual_mesh_count) +
                " fallback=" + std::to_string(sandbox.fallback_visual_mesh_count));
            log->Info("sandbox_3d", "level mip coverage: textures=" +
                std::to_string(sandbox.mip_texture_count) +
                " levels=" + std::to_string(sandbox.mip_level_count) +
                " bytes=" + std::to_string(sandbox.mip_logical_bytes) +
                " omitted=" + std::to_string(sandbox.mip_omitted_count));
        }
        if (sandbox.uses_loaded_level_geometry)
        {
            log->Info("sandbox_3d", std::string{"level cell coverage: renderer="} +
                (sandbox.uses_provisional_vum_visual_meshes ? "visual" : "spatial") +
                " drawn=" + std::to_string(sandbox.loaded_level_rendered_cell_count) +
                " shared=" + std::to_string(sandbox.loaded_level_shared_cell_count));
        }
    }
    if (loaded_assets != nullptr)
    {
        if (loaded_assets->has_pop_atmosphere)
            presentation->scene_atmosphere = loaded_assets->pop_atmosphere;
        if (loaded_assets->pop_clear_color.has_value())
            presentation->scene_clear_color = loaded_assets->pop_clear_color;
        if (sandbox.uses_provisional_vum_visual_meshes)
            presentation->scene_atmosphere.alpha_cutout_threshold = 0.50F;
        if (!loaded_assets->pop_cameras.empty())
        {
            try
            {
                presentation->pop_cameras = loaded_assets->pop_cameras;
            }
            catch (const std::bad_alloc&)
            {
                presentation->pop_cameras.clear();
            }
        }
        if (!loaded_assets->pop_point_lights.empty())
        {
            try
            {
                presentation->pop_point_lights = loaded_assets->pop_point_lights;
            }
            catch (const std::bad_alloc&)
            {
                presentation->pop_point_lights.clear();
            }
        }
    }
    return std::expected<std::unique_ptr<DiagnosticScenePresentation>, std::string>{
        std::in_place, std::move(presentation)};
}

std::expected<OmegaApp, std::string> OmegaApp::Create(runtime::ConfigStore config,
    const runtime::RuntimeSettings& settings, runtime::ContentStartupState content,
    NativePersistence native_persistence, const bool debug_device,
    const runtime::FrontEndPresentationMode presentation_mode,
    std::optional<std::filesystem::path> opening_movie_path,
    const bool canonical_level_view, const bool sandbox_3d,
    std::optional<runtime::CookedSandboxScene> cooked_sandbox_scene,
    std::optional<std::filesystem::path> cooked_sandbox_path,
    const std::optional<std::uint16_t> mp_host_port,
    const std::optional<runtime::LaunchMpJoinTarget> mp_join_target,
    std::optional<std::filesystem::path> input_profile_path,
    std::optional<std::string> mp_player_name)
{
    OMEGA_DEBUG_BREAK_SUBSYSTEM_ENTRY("omega_app_host");
    return CreateWithTextureConfig(std::move(config), settings, std::move(content),
        std::make_unique<NativePersistence>(std::move(native_persistence)),
        debug_device, {}, std::move(opening_movie_path), presentation_mode,
        canonical_level_view, std::nullopt, sandbox_3d,
        std::move(cooked_sandbox_scene), std::move(cooked_sandbox_path),
        mp_host_port, mp_join_target, std::move(input_profile_path),
        std::move(mp_player_name));
}

std::expected<OmegaApp, std::string> OmegaApp::Create(runtime::ConfigStore config,
    const runtime::RuntimeSettings& settings, runtime::ContentStartupState content,
    NativePersistence native_persistence, const bool debug_device,
    const runtime::FrontEndPresentationMode presentation_mode,
    asset::OpeningMovieSource opening_movie_source,
    const bool canonical_level_view, const bool sandbox_3d,
    std::optional<runtime::CookedSandboxScene> cooked_sandbox_scene,
    std::optional<std::filesystem::path> cooked_sandbox_path,
    const std::optional<std::uint16_t> mp_host_port,
    const std::optional<runtime::LaunchMpJoinTarget> mp_join_target,
    std::optional<std::filesystem::path> input_profile_path,
    std::optional<std::string> mp_player_name)
{
    return CreateWithTextureConfigAndOpeningMoviePlayback(std::move(config), settings,
        std::move(content),
        std::make_unique<NativePersistence>(std::move(native_persistence)), debug_device, {},
        std::nullopt,
        std::optional<asset::OpeningMovieSource>{std::move(opening_movie_source)}, nullptr,
        presentation_mode, canonical_level_view, std::nullopt, sandbox_3d,
        std::move(cooked_sandbox_scene), std::move(cooked_sandbox_path),
        mp_host_port, mp_join_target, std::move(input_profile_path),
        std::move(mp_player_name));
}

std::expected<OmegaApp, std::string> OmegaApp::CreateWithTextureConfig(
    runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
    runtime::ContentStartupState content,
    std::unique_ptr<NativePersistence> native_persistence, const bool debug_device,
    const runtime::RenderTexturePoolConfig texture_config,
    std::optional<std::filesystem::path> opening_movie_path,
    const runtime::FrontEndPresentationMode presentation_mode,
    const bool canonical_level_view,
    const std::optional<runtime::RenderMeshPoolConfig> mesh_config,
    const bool sandbox_3d,
    std::optional<runtime::CookedSandboxScene> cooked_sandbox_scene,
    std::optional<std::filesystem::path> cooked_sandbox_path,
    const std::optional<std::uint16_t> mp_host_port,
    const std::optional<runtime::LaunchMpJoinTarget> mp_join_target,
    std::optional<std::filesystem::path> input_profile_path,
    std::optional<std::string> mp_player_name)
{
    return CreateWithTextureConfigAndOpeningMoviePlayback(std::move(config),
        settings, std::move(content), std::move(native_persistence), debug_device,
        texture_config, std::move(opening_movie_path), std::nullopt, nullptr,
        presentation_mode, canonical_level_view, mesh_config, sandbox_3d,
        std::move(cooked_sandbox_scene), std::move(cooked_sandbox_path),
        mp_host_port, mp_join_target, std::move(input_profile_path),
        std::move(mp_player_name));
}

std::expected<OmegaApp, std::string>
OmegaApp::CreateWithTextureConfigAndOpeningMoviePlayback(
    runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
    runtime::ContentStartupState content,
    std::unique_ptr<NativePersistence> native_persistence, const bool debug_device,
    const runtime::RenderTexturePoolConfig texture_config,
    std::optional<std::filesystem::path> opening_movie_path,
    std::optional<asset::OpeningMovieSource> opening_movie_source,
    std::unique_ptr<OpeningMoviePlayback> opening_movie_playback,
    const runtime::FrontEndPresentationMode presentation_mode,
    const bool canonical_level_view,
    const std::optional<runtime::RenderMeshPoolConfig> mesh_config,
    const bool sandbox_3d,
    std::optional<runtime::CookedSandboxScene> cooked_sandbox_scene,
    std::optional<std::filesystem::path> cooked_sandbox_path,
    const std::optional<std::uint16_t> mp_host_port,
    const std::optional<runtime::LaunchMpJoinTarget> mp_join_target,
    std::optional<std::filesystem::path> input_profile_path,
    std::optional<std::string> mp_player_name)
{
    if (presentation_mode != runtime::FrontEndPresentationMode::RetailRequired &&
        presentation_mode !=
            runtime::FrontEndPresentationMode::DeveloperDiagnostics)
    {
        return std::unexpected(
            std::string{"front-end presentation mode is invalid"});
    }
    if (canonical_level_view &&
        presentation_mode !=
            runtime::FrontEndPresentationMode::DeveloperDiagnostics)
    {
        return std::unexpected(
            std::string{"canonical level viewer requires developer diagnostics"});
    }
    if (sandbox_3d &&
        presentation_mode !=
            runtime::FrontEndPresentationMode::DeveloperDiagnostics)
    {
        return std::unexpected(
            std::string{"3D sandbox requires developer diagnostics"});
    }
    if (sandbox_3d && canonical_level_view)
    {
        return std::unexpected(
            std::string{"3D sandbox cannot be combined with canonical level viewer"});
    }
    if ((cooked_sandbox_scene || cooked_sandbox_path) &&
        presentation_mode !=
            runtime::FrontEndPresentationMode::DeveloperDiagnostics)
    {
        return std::unexpected(
            std::string{"cooked package boot requires developer diagnostics"});
    }
    if ((cooked_sandbox_scene || cooked_sandbox_path) && canonical_level_view)
    {
        return std::unexpected(
            std::string{"cooked package cannot be combined with canonical level viewer"});
    }
    if ((mp_host_port.has_value() || mp_join_target.has_value() ||
            mp_player_name.has_value()) &&
        !sandbox_3d)
    {
        return std::unexpected(
            std::string{"multiplayer sandbox options require 3D sandbox"});
    }
    if (mp_host_port.has_value() && mp_join_target.has_value())
    {
        return std::unexpected(
            std::string{"multiplayer sandbox cannot combine host and join modes"});
    }
    if (cooked_sandbox_scene &&
        (content.game_data || content.level_content ||
            content.level_manifest || content.level_texture_store))
    {
        return std::unexpected(
            std::string{"cooked sandbox scene cannot be combined with retail content"});
    }

    const unsigned source_selection_count = static_cast<unsigned>(opening_movie_path.has_value()) +
        static_cast<unsigned>(opening_movie_source.has_value()) +
        static_cast<unsigned>(opening_movie_playback != nullptr);
    if (source_selection_count > 1U)
    {
        return std::unexpected(
            std::string{"opening movie source selection is ambiguous"});
    }

    const auto classified_content = runtime::ClassifyContentStartupState(content);
    if (!classified_content)
    {
        return std::unexpected(
            std::string("content startup state: inconsistent-ownership"));
    }
    const runtime::ContentStartupStage content_stage = *classified_content;

    FrontEndStartupModel front_end_startup_model{};
    if (native_persistence != nullptr)
    {
        const auto projected = MakeFrontEndStartupModel(native_persistence->startup_profiles());
        if (!projected)
        {
            return std::unexpected("front-end startup model: " +
                                   std::string(FrontEndModelErrorMessage(projected.error())));
        }
        front_end_startup_model = *projected;
    }

    auto config_owner = std::make_unique<runtime::ConfigStore>(std::move(config));
    auto content_owner = std::make_unique<runtime::ContentStartupState>(std::move(content));
    auto stderr_sink = std::make_unique<runtime::StderrLogSink>();

    auto created_ring = runtime::RingLogSink::Create(settings.log_ring_capacity);
    if (!created_ring)
        return std::unexpected("log ring: " + created_ring.error());
    auto ring_sink = std::move(*created_ring);

    auto created_log = runtime::LogService::Create(runtime::LogServiceConfig{
        .minimum_severity = settings.minimum_log_severity,
        .max_category_bytes = 32U,
        .max_message_bytes = 512U,
        .sinks = {stderr_sink.get(), ring_sink.get()},
    });
    if (!created_log)
        return std::unexpected("logging service: " + created_log.error());
    auto log = std::make_unique<runtime::LogService>(std::move(*created_log));
    if (presentation_mode ==
        runtime::FrontEndPresentationMode::DeveloperDiagnostics)
    {
        log->Warning("presentation",
            "DEVELOPER DIAGNOSTICS enabled; presentation and gameplay are project-authored");
    }
    else
    {
        log->Info("presentation",
            "retail-derived post-launch presentation is required");
    }

    if (canonical_level_view && !content_owner->level_content)
    {
        const std::string error =
            "canonical level viewer requires loaded level content";
        log->Error("startup", error);
        return std::unexpected(error);
    }
    // Level-derived scene construction (canonical viewer pages, 3D developer
    // sandbox, or spatial diagnostic scene) lives in AdoptLevelContent, called
    // once after OmegaApp is composed below.

    auto created_jobs = runtime::JobService::Create(settings.jobs);
    if (!created_jobs)
    {
        log->Error("startup", "job service: " + created_jobs.error());
        return std::unexpected("job service: " + created_jobs.error());
    }
    auto jobs = std::make_unique<runtime::JobService>(std::move(*created_jobs));

    std::unique_ptr<runtime::AssetService> assets;
    if (content_owner->level_texture_store)
    {
        if (!content_owner->game_data)
        {
            constexpr std::string_view error =
                "asset service requires an available game-data service";
            log->Error("startup", error);
            return std::unexpected(std::string(error));
        }

        auto created_assets = runtime::AssetService::Create(
            *jobs, *content_owner->game_data, *content_owner->level_texture_store);
        if (!created_assets)
        {
            const std::string error = "asset service: " + std::string(
                runtime::AssetServiceErrorCodeName(created_assets.error().code));
            log->Error("startup", error);
            return std::unexpected(error);
        }
        assets = std::move(*created_assets);
    }

    auto created_scheduler = runtime::FrameScheduler::Create(settings.frame);
    if (!created_scheduler)
    {
        log->Error("startup", "frame scheduler: " + created_scheduler.error());
        return std::unexpected("frame scheduler: " + created_scheduler.error());
    }
    auto frame_scheduler =
        std::make_unique<runtime::FrameScheduler>(std::move(*created_scheduler));

    constexpr std::array bindings{
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_ESCAPE),
            .action = kFrontEndCancelAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_F10),
            .action = kQuitAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::GamepadButton,
            .code = static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_BACK),
            .action = kQuitAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_BACKSPACE),
            .action = kFrontEndCancelAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::MouseButton,
            .code = static_cast<std::uint16_t>(SDL_BUTTON_RIGHT),
            .action = kDebugTargetAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::GamepadButton,
            .code = static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_EAST),
            .action = kFrontEndCancelAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_F1),
            .action = kFrontEndPrimaryAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_RETURN),
            .action = kFrontEndPrimaryAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_KP_ENTER),
            .action = kFrontEndPrimaryAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_SPACE),
            .action = kDebugFireAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::MouseButton,
            .code = static_cast<std::uint16_t>(SDL_BUTTON_LEFT),
            .action = kDebugFireAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_T),
            .action = kDebugTargetAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::GamepadButton,
            .code = static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_START),
            .action = kFrontEndPrimaryAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::GamepadButton,
            .code = static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_SOUTH),
            .action = kFrontEndPrimaryAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_W),
            .action = kDebugMoveForwardAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_UP),
            .action = kDebugMoveForwardAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::GamepadButton,
            .code = static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_UP),
            .action = kDebugMoveForwardAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_S),
            .action = kDebugMoveBackwardAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_DOWN),
            .action = kDebugMoveBackwardAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::GamepadButton,
            .code = static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_DOWN),
            .action = kDebugMoveBackwardAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_A),
            .action = kDebugMoveLeftAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_LEFT),
            .action = kDebugMoveLeftAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::GamepadButton,
            .code = static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_LEFT),
            .action = kDebugMoveLeftAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_D),
            .action = kDebugMoveRightAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::Keyboard,
            .code = static_cast<std::uint16_t>(SDL_SCANCODE_RIGHT),
            .action = kDebugMoveRightAction,
        },
        runtime::InputBinding{
            .device = runtime::InputDevice::GamepadButton,
            .code = static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_DPAD_RIGHT),
            .action = kDebugMoveRightAction,
        },
    };
    auto binding_table = [&]() {
        if (canonical_level_view)
        {
            constexpr std::array canonical_viewer_bindings{
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_LEFTBRACKET),
                    .action = kCanonicalViewerPreviousPageAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_PAGEUP),
                    .action = kCanonicalViewerPreviousPageAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_RIGHTBRACKET),
                    .action = kCanonicalViewerNextPageAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_PAGEDOWN),
                    .action = kCanonicalViewerNextPageAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_Q),
                    .action = kCanonicalViewerYawLeftAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_E),
                    .action = kCanonicalViewerYawRightAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_R),
                    .action = kCanonicalViewerPitchUpAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_F),
                    .action = kCanonicalViewerPitchDownAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_EQUALS),
                    .action = kCanonicalViewerZoomInAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_MINUS),
                    .action = kCanonicalViewerZoomOutAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_V),
                    .action = kCanonicalViewerToggleRasterModeAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_0),
                    .action = kCanonicalViewerResetCameraAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_F3),
                    .action = kToggleTelemetryHudAction,
                },
            };
            std::array<runtime::InputBinding,
                bindings.size() + canonical_viewer_bindings.size()>
                combined_bindings{};
            std::size_t write_index = 0U;
            for (const runtime::InputBinding& binding : bindings)
                combined_bindings[write_index++] = binding;
            for (const runtime::InputBinding& binding : canonical_viewer_bindings)
                combined_bindings[write_index++] = binding;
            return runtime::InputBindingTable::FromBindings(combined_bindings);
        }
        if (sandbox_3d)
        {
            std::vector<runtime::InputBinding> combined_bindings(
                bindings.begin(), bindings.end());
            // In --3d-sandbox, Spacebar is dedicated to grounded jumping (never
            // firing), while Left Mouse Button and F remain weapon fire controls.
            std::erase_if(combined_bindings,
                [](const runtime::InputBinding& binding) noexcept {
                    return binding.device == runtime::InputDevice::Keyboard &&
                           binding.code ==
                               static_cast<std::uint16_t>(SDL_SCANCODE_SPACE) &&
                           binding.action == kDebugFireAction;
                });
            const auto append_unique = [&combined_bindings](
                                           const runtime::InputBinding& candidate) {
                for (const runtime::InputBinding& existing : combined_bindings)
                {
                    if (existing.device == candidate.device &&
                        existing.code == candidate.code)
                    {
                        return;
                    }
                }
                combined_bindings.push_back(candidate);
            };

            // Apply project-owned DefaultInputBindingProfile logical mappings
            // (e.g., Tab / Gamepad North -> ToggleCamera) without breaking
            // base menu/navigation/capture bindings.
            const runtime::InputBindingProfile profile =
                runtime::DefaultInputBindingProfile();
            constexpr std::array<std::pair<runtime::LogicalInputAction, std::uint32_t>, 16U>
                kSandboxProfileActions{{
                    {runtime::LogicalInputAction::MoveForward, kDebugMoveForwardAction},
                    {runtime::LogicalInputAction::MoveBack, kDebugMoveBackwardAction},
                    {runtime::LogicalInputAction::MoveLeft, kDebugMoveLeftAction},
                    {runtime::LogicalInputAction::MoveRight, kDebugMoveRightAction},
                    {runtime::LogicalInputAction::PrimaryFire, kDebugFireAction},
                    {runtime::LogicalInputAction::SecondaryTarget, kDebugTargetAction},
                    {runtime::LogicalInputAction::ToggleCamera, kSandboxToggleCameraAction},
                    {runtime::LogicalInputAction::Jump, kSandboxJumpAction},
                    {runtime::LogicalInputAction::Sprint, kSandboxSprintAction},
                    {runtime::LogicalInputAction::Crouch, kSandboxCrouchAction},
                    {runtime::LogicalInputAction::Reload, kSandboxReloadAction},
                    {runtime::LogicalInputAction::ToggleCover, kSandboxToggleCoverAction},
                    {runtime::LogicalInputAction::ThrowProjectile, kSandboxThrowProjectileAction},
                    {runtime::LogicalInputAction::ToggleMouseLook, kSandboxMouseLookToggleAction},
                    {runtime::LogicalInputAction::SelectPrimary, kSandboxSelectPrimaryAction},
                    {runtime::LogicalInputAction::SelectSidearm, kSandboxSelectSidearmAction},
                }};
            for (const auto& [logical_action, app_action] : kSandboxProfileActions)
            {
                const runtime::ActionBindingPair& pair =
                    profile.actions[static_cast<std::size_t>(logical_action)];
                if (const auto primary =
                        TranslateNeutralBinding(pair.primary, app_action))
                {
                    append_unique(*primary);
                }
                if (const auto secondary =
                        TranslateNeutralBinding(pair.secondary, app_action))
                {
                    append_unique(*secondary);
                }
            }

            constexpr std::array sandbox_3d_bindings{
                runtime::InputBinding{
                    .device = runtime::InputDevice::GamepadButton,
                    .code = static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_LEFT_STICK),
                    .action = kSandboxCycleViewAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::GamepadButton,
                    .code = static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER),
                    .action = kSandboxPadPreviousLevelAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::GamepadButton,
                    .code = static_cast<std::uint16_t>(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER),
                    .action = kSandboxPadNextLevelAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_V),
                    .action = kSandboxAimAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_E),
                    .action = kSandboxCameraUpAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_Q),
                    .action = kSandboxCameraDownAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_J),
                    .action = kSandboxYawLeftAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_L),
                    .action = kSandboxYawRightAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_I),
                    .action = kSandboxPitchUpAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_K),
                    .action = kSandboxPitchDownAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_F5),
                    .action = kSandboxReloadCookedPackageAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_F6),
                    .action = kSandboxCaptureCheckpointAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_F7),
                    .action = kSandboxRestoreCheckpointAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_F),
                    .action = kDebugFireAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_F3),
                    .action = kToggleTelemetryHudAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_F8),
                    .action = kSandboxNextLevelAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_F11),
                    .action = kSandboxCycleViewAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_F9),
                    .action = kSandboxPrevLevelAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_LEFTBRACKET),
                    .action = kSandboxBriefingPrevAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_RIGHTBRACKET),
                    .action = kSandboxBriefingNextAction,
                },
                runtime::InputBinding{
                    .device = runtime::InputDevice::Keyboard,
                    .code = static_cast<std::uint16_t>(SDL_SCANCODE_F4),
                    .action = kSandboxBriefingDeployAction,
                },
            };
            for (const runtime::InputBinding& binding : sandbox_3d_bindings)
                append_unique(binding);
            return runtime::InputBindingTable::FromBindings(combined_bindings);
        }
        return runtime::InputBindingTable::FromBindings(bindings);
    }();
    if (!binding_table)
    {
        log->Error("startup", "input bindings: " + binding_table.error());
        return std::unexpected("input bindings: " + binding_table.error());
    }
    auto created_input = runtime::InputTracker::Create(
        std::move(*binding_table), settings.max_input_events_per_frame);
    if (!created_input)
    {
        log->Error("startup", "input tracker: " + created_input.error());
        return std::unexpected("input tracker: " + created_input.error());
    }
    auto input = std::make_unique<runtime::InputTracker>(std::move(*created_input));

    auto created_simulation = simulation::SimulationWorld::Create(
        {.fixed_step = settings.frame.simulation_step});
    if (!created_simulation)
    {
        log->Error("startup", "simulation world: " + created_simulation.error());
        return std::unexpected("simulation world: " + created_simulation.error());
    }
    auto simulation =
        std::make_unique<simulation::SimulationWorld>(std::move(*created_simulation));
    auto created_debug_locomotion_entity =
        simulation->CreatePositionedEntity(simulation::Position3{});
    if (!created_debug_locomotion_entity)
    {
        constexpr std::string_view error =
            "debug locomotion positioned entity creation failed";
        log->Error("startup", error);
        return std::unexpected(std::string(error));
    }
    const simulation::EntityId debug_locomotion_entity =
        *created_debug_locomotion_entity;

    runtime::DebugImage no_level_diagnostic_image;
    if (!content_owner->debug_image)
        no_level_diagnostic_image = BuildProjectFrontEndDiagnosticPlayImage();
    const runtime::DebugImage &diagnostic_image =
        content_owner->debug_image ? *content_owner->debug_image : no_level_diagnostic_image;
    const runtime::DebugImage diagnostic_actor_marker_image{
        .width = 1U,
        .height = 1U,
        .rgba8_pixels = std::vector<std::byte>(
            kDiagnosticActorMarkerRgba8.begin(), kDiagnosticActorMarkerRgba8.end()),
    };

    runtime::DebugImage asset_topology_image;
    std::optional<runtime::DebugImage> asset_transfer_image;
    if (content_stage == runtime::ContentStartupStage::LevelContent)
    {
        auto built_asset_preview = runtime::BuildFirstLevelTextureDiagnosticPreview(
            *assets, *content_owner->level_texture_store);
        if (!built_asset_preview)
        {
            const std::string error(built_asset_preview.error().message);
            log->Error("startup", error);
            return std::unexpected(error);
        }
        asset_topology_image = std::move(built_asset_preview->topology_image);
        asset_transfer_image =
            std::move(built_asset_preview->packed24_transfer_image);
        if (built_asset_preview->packed24_transfer_error_code)
        {
            const auto rejection =
                *built_asset_preview->packed24_transfer_error_code;
            log->Info("startup", "packed-24 transfer diagnostic unavailable: " +
                                     std::string(
                                         runtime::Packed24TransferDebugImageErrorCodeName(
                                             rejection)));
        }
    }
    else
    {
        auto built_asset_topology = BuildProjectFrontEndAssetTopologyImage();
        if (!built_asset_topology)
        {
            const std::string error = "project diagnostic asset topology image: " +
                                      std::string(
                                          runtime::TextureStorageTopologyDebugImageErrorCodeName(
                                              built_asset_topology.error().code));
            log->Error("startup", error);
            return std::unexpected(error);
        }
        asset_topology_image = std::move(*built_asset_topology);
    }

    auto created_platform = SdlPlatformService::Create();
    if (!created_platform)
    {
        log->Error("startup", "SDL platform service: " + created_platform.error());
        return std::unexpected("SDL platform service: " + created_platform.error());
    }
    auto platform = std::make_unique<SdlPlatformService>(std::move(*created_platform));

    auto created_sdl_input =
        SdlInputService::Create(*platform, settings.gamepad_enabled);
    if (!created_sdl_input)
    {
        log->Error("startup", "SDL input service: " + created_sdl_input.error());
        return std::unexpected("SDL input service: " + created_sdl_input.error());
    }
    auto sdl_input = std::make_unique<SdlInputService>(std::move(*created_sdl_input));

    // Auto-load optional custom input_bindings.cfg (explicit path or platform-local
    // config directory) into SdlInputService, failing soft to defaults if absent/invalid.
    bool input_profile_loaded_from_file = false;
    std::optional<std::filesystem::path> resolved_input_profile_path;
    {
        const bool explicit_profile = input_profile_path.has_value();
        std::optional<std::filesystem::path> candidate_profile_path =
            explicit_profile ? input_profile_path : CaptureDefaultInputProfilePath();
        if (candidate_profile_path)
        {
            resolved_input_profile_path = *candidate_profile_path;
            bool should_load = explicit_profile;
            if (!explicit_profile)
            {
                std::error_code exists_ec;
                should_load =
                    std::filesystem::exists(*candidate_profile_path, exists_ec) &&
                    !exists_ec;
            }
            if (should_load)
            {
                auto loaded_profile =
                    runtime::LoadInputBindingProfileFromFile(*candidate_profile_path);
                if (loaded_profile && sdl_input->SetBindingProfile(*loaded_profile) &&
                    sdl_input->SetInputTuning(loaded_profile->tuning))
                {
                    input_profile_loaded_from_file = true;
                    log->Info("input_bindings",
                        "loaded custom input binding profile into SdlInputService");
                }
                else if (explicit_profile)
                {
                    const std::string_view reason = loaded_profile
                        ? std::string_view{"profile-rejected"}
                        : runtime::InputBindingErrorCodeName(
                              loaded_profile.error().code);
                    log->Warning("input_bindings",
                        "custom input binding profile unavailable [" +
                            std::string(reason) + "]; using default bindings");
                }
            }
        }
    }

    auto created_audio = SdlAudioService::Create(*platform);
    if (!created_audio)
    {
        log->Error("startup", "SDL audio service: " + created_audio.error());
        return std::unexpected("SDL audio service: " + created_audio.error());
    }
    auto audio = std::make_unique<SdlAudioService>(std::move(*created_audio));

    const SdlGpuWindowIdentity window_identity =
        presentation_mode ==
                runtime::FrontEndPresentationMode::DeveloperDiagnostics
            ? SdlGpuWindowIdentity::DeveloperDiagnostics
            : SdlGpuWindowIdentity::NativeRuntime;
    const bool widen_for_mounted_textured_level =
        presentation_mode == runtime::FrontEndPresentationMode::DeveloperDiagnostics &&
        !sandbox_3d && !canonical_level_view &&
        content_owner->level_content.has_value() &&
        content_owner->level_manifest.has_value() &&
        !content_owner->level_manifest->terrain_cells.empty();
    const runtime::RenderMeshPoolConfig effective_mesh_config = [&]() {
        if (mesh_config)
            return *mesh_config;
        runtime::RenderMeshPoolConfig defaults{};
        if (canonical_level_view || sandbox_3d || widen_for_mounted_textured_level)
        {
            // Keep room for both the resident page/scene and the candidate
            // page/reload before the prior generation is released.
            defaults.slot_capacity = 2U * runtime::kMaximumRenderMeshDrawsPerFrame;
        }
        return defaults;
    }();
    const runtime::RenderTexturePoolConfig effective_texture_config = [&]() {
        constexpr runtime::RenderTexturePoolConfig kDefaultTextureConfig{};
        if ((sandbox_3d || widen_for_mounted_textured_level) &&
            texture_config.slot_capacity == kDefaultTextureConfig.slot_capacity &&
            texture_config.maximum_resident_logical_bytes ==
                kDefaultTextureConfig.maximum_resident_logical_bytes)
        {
            runtime::RenderTexturePoolConfig widened = texture_config;
            // Keep the live and replacement generations resident together.
            // A larger table does not change the shared byte budget.
            widened.slot_capacity = 2U * runtime::kMaximumRenderMeshDrawsPerFrame;
            widened.maximum_resident_logical_bytes = 256ULL * 1024ULL * 1024ULL;
            return widened;
        }
        return texture_config;
    }();
    auto created_host = SdlGpuHost::Create(*platform, debug_device,
        effective_texture_config, effective_mesh_config, window_identity);
    if (!created_host)
    {
        log->Error("startup", "SDL/GPU host: " + created_host.error());
        return std::unexpected(created_host.error());
    }
    auto host = std::make_unique<SdlGpuHost>(std::move(*created_host));
    // Adopt an injected test source immediately after the host exists so every later startup
    // failure destroys playback before the GPU and process-global SDL owners.
    std::unique_ptr<OpeningMoviePlayback> opening_movie_candidate =
        std::move(opening_movie_playback);

    constexpr runtime::RenderSourceRectQ16 full_source{
        .left = 0U,
        .top = 0U,
        .right = runtime::kNormalizedRenderExtent,
        .bottom = runtime::kNormalizedRenderExtent,
    };
    constexpr runtime::RenderTargetRectQ16 full_target{
        .left = 0U,
        .top = 0U,
        .right = runtime::kNormalizedRenderExtent,
        .bottom = runtime::kNormalizedRenderExtent,
    };
    constexpr runtime::RenderTargetRectQ16 menu_target{
        .left = 2048U,
        .top = 2048U,
        .right = 26624U,
        .bottom = 15872U,
    };
    // Project-authored diagnostic split only. It assigns no retail layout or
    // texture semantics.
    constexpr runtime::RenderTargetRectQ16 asset_topology_split_target{
        .left = 2048U,
        .top = 2048U,
        .right = 13824U,
        .bottom = 15872U,
    };
    constexpr runtime::RenderTargetRectQ16 asset_transfer_target{
        .left = 14848U,
        .top = 2048U,
        .right = 26624U,
        .bottom = 15872U,
    };
    // Only the solid swatch at x = [36,44) is suitable for stretching
    // into a cursor. The rest of this band carries the menu heading.
    constexpr runtime::RenderSourceRectQ16 menu_selection_source{
        .left = 18432U,
        .top = 9103U,
        .right = 22528U,
        .bottom = 14563U,
    };
    // Project-owned solid cyan sample from the already-uploaded Profiles card
    // border. Startup draw lists stretch it into the three cursor markers.
    constexpr runtime::RenderSourceRectQ16 profile_selection_source{
        .left = 0U,
        .top = 0U,
        .right = 512U,
        .bottom = 512U,
    };
    constexpr std::array menu_selection_targets{
        runtime::RenderTargetRectQ16{
            .left = 3584U,
            .top = 7424U,
            .right = 4352U,
            .bottom = 8960U,
        },
        runtime::RenderTargetRectQ16{
            .left = 3584U,
            .top = 9344U,
            .right = 4352U,
            .bottom = 10880U,
        },
        runtime::RenderTargetRectQ16{
            .left = 3584U,
            .top = 11264U,
            .right = 4352U,
            .bottom = 12800U,
        },
        runtime::RenderTargetRectQ16{
            .left = 3584U,
            .top = 13184U,
            .right = 4352U,
            .bottom = 14720U,
        },
    };
    static_assert(menu_selection_targets.size() == kFrontEndMainRowCount);
    static_assert(kFrontEndVisibleProfiles <= kFrontEndMainRowCount);
    // Project-owned active-row cue. It reuses each profile row's vertical band
    // and sits just outside the card's row panel, opposite the selection cursor,
    // so the two cues never overlap. It assigns no retail layout meaning.
    constexpr std::array profile_active_targets{
        runtime::RenderTargetRectQ16{
            .left = 25'280U,
            .top = 7'424U,
            .right = 26'048U,
            .bottom = 8'960U,
        },
        runtime::RenderTargetRectQ16{
            .left = 25'280U,
            .top = 9'344U,
            .right = 26'048U,
            .bottom = 10'880U,
        },
        runtime::RenderTargetRectQ16{
            .left = 25'280U,
            .top = 11'264U,
            .right = 26'048U,
            .bottom = 12'800U,
        },
    };
    static_assert(profile_active_targets.size() == kFrontEndVisibleProfiles);

    runtime::RenderTextureHandle diagnostic_texture;
    runtime::RenderTextureHandle diagnostic_actor_marker_texture;
    runtime::RenderDrawList diagnostic_actor_draw_list;
    runtime::RenderDrawList diagnostic_scene_overlay_draw_list;
    std::unique_ptr<DiagnosticScenePresentation> diagnostic_scene_presentation;
    FrontEndPresentation front_end_presentation;
    std::optional<FrontEndPresentation> first_profile_presentation;
    runtime::RenderTextureHandle diagnostic_controls_texture;
    runtime::RenderTextureHandle diagnostic_asset_topology_texture;
    runtime::RenderTextureHandle diagnostic_asset_transfer_texture;
    constexpr std::size_t kDiagnosticBaseCommandCapacity = 1U;
    constexpr std::size_t kDiagnosticMaximumOverlayCommandCapacity = 3U;
    constexpr std::size_t kDiagnosticCommandCapacity =
        kDiagnosticBaseCommandCapacity + kDiagnosticMaximumOverlayCommandCapacity;
    static_assert(kDiagnosticCommandCapacity <=
                  runtime::kMaximumRenderTextureBlitsPerFrame);
    std::array<runtime::RenderTextureBlitCommand, kDiagnosticCommandCapacity>
        diagnostic_commands{};
    std::size_t diagnostic_command_count = 0U;
    auto uploaded = host->UploadRgba8Texture(runtime::Rgba8TextureUploadView{
        .width = diagnostic_image.width,
        .height = diagnostic_image.height,
        .pixels = diagnostic_image.pixels(),
    });
    if (!uploaded)
    {
        const std::string error =
            "SDL/GPU diagnostic texture upload: " + uploaded.error();
        log->Error("startup", error);
        return std::unexpected(error);
    }

    diagnostic_texture = *uploaded;
    diagnostic_commands[diagnostic_command_count++] =
        runtime::RenderTextureBlitCommand{
            .texture = diagnostic_texture,
            .source = full_source,
            .destination = full_target,
            .fit_mode = runtime::RenderTextureFitMode::Contain,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        };

    auto created_hidden_draw_list = runtime::RenderDrawList::Create(
        std::span<const runtime::RenderTextureBlitCommand>{
            diagnostic_commands.data(), diagnostic_command_count});
    if (!created_hidden_draw_list)
    {
        constexpr std::string_view error =
            "SDL/GPU diagnostic hidden draw-list creation failed";
        log->Error("startup", error);
        return std::unexpected(std::string(error));
    }
    auto diagnostic_hidden_draw_list = std::move(*created_hidden_draw_list);
    const std::size_t diagnostic_base_command_count = diagnostic_command_count;

    const auto build_front_end_presentation =
        [&](const FrontEndStartupModel& model,
            const FrontEndCapabilities capabilities)
        -> std::expected<FrontEndPresentation, std::string>
    {
        static_assert(
            std::is_nothrow_move_constructible_v<FrontEndPresentation>);
        static_assert(std::is_nothrow_move_assignable_v<FrontEndPresentation>);
        static_assert(sizeof(std::unique_ptr<ProfileActiveDrawListMatrix>) <
                      sizeof(ProfileActiveDrawListMatrix));
        FrontEndPresentation presentation;
        presentation.profile_active_draw_lists.reset(
            new (std::nothrow) ProfileActiveDrawListMatrix{});
        if (!presentation.profile_active_draw_lists)
        {
            return std::unexpected(std::string{
                "SDL/GPU front-end active profile draw-list allocation failed"});
        }
        ProfileActiveDrawListMatrix& profile_active_draw_lists =
            *presentation.profile_active_draw_lists;
        const runtime::DebugImage menu_image =
            BuildProjectFrontEndMainImage(content_stage, model.total_profiles);
        auto uploaded_menu = host->UploadRgba8Texture(runtime::Rgba8TextureUploadView{
            .width = menu_image.width,
            .height = menu_image.height,
            .pixels = menu_image.pixels(),
        });
        if (!uploaded_menu)
        {
            return std::unexpected(
                "SDL/GPU front-end main texture upload: " + uploaded_menu.error());
        }
        presentation.main_texture = *uploaded_menu;
        diagnostic_commands[diagnostic_base_command_count] =
            runtime::RenderTextureBlitCommand{
                .texture = presentation.main_texture,
                .source = full_source,
                .destination = menu_target,
                .fit_mode = runtime::RenderTextureFitMode::Stretch,
                .filter_mode = runtime::RenderTextureFilterMode::Nearest,
            };

        for (std::size_t row = 0U; row < menu_selection_targets.size(); ++row)
        {
            diagnostic_commands[diagnostic_base_command_count + 1U] =
                runtime::RenderTextureBlitCommand{
                    .texture = presentation.main_texture,
                    .source = menu_selection_source,
                    .destination = menu_selection_targets[row],
                    .fit_mode = runtime::RenderTextureFitMode::Stretch,
                    .filter_mode = runtime::RenderTextureFilterMode::Nearest,
                };
            auto created_draw_list = runtime::RenderDrawList::Create(
                std::span<const runtime::RenderTextureBlitCommand>{
                    diagnostic_commands.data(), diagnostic_base_command_count + 2U});
            if (!created_draw_list)
            {
                return std::unexpected(
                    std::string{"SDL/GPU front-end main draw-list creation failed"});
            }
            presentation.main_draw_lists[row] = std::move(*created_draw_list);
        }

        const runtime::DebugImage profiles_image =
            BuildProjectFrontEndProfilesImage(model, capabilities);
        auto uploaded_profiles = host->UploadRgba8Texture(runtime::Rgba8TextureUploadView{
            .width = profiles_image.width,
            .height = profiles_image.height,
            .pixels = profiles_image.pixels(),
        });
        if (!uploaded_profiles)
        {
            return std::unexpected(
                "SDL/GPU front-end profiles texture upload: " + uploaded_profiles.error());
        }
        presentation.profiles_texture = *uploaded_profiles;
        diagnostic_commands[diagnostic_base_command_count] =
            runtime::RenderTextureBlitCommand{
                .texture = presentation.profiles_texture,
                .source = full_source,
                .destination = menu_target,
                .fit_mode = runtime::RenderTextureFitMode::Stretch,
                .filter_mode = runtime::RenderTextureFilterMode::Nearest,
            };
        auto created_profiles_draw_list = runtime::RenderDrawList::Create(
            std::span<const runtime::RenderTextureBlitCommand>{
                diagnostic_commands.data(), diagnostic_base_command_count + 1U});
        if (!created_profiles_draw_list)
        {
            return std::unexpected(
                std::string{"SDL/GPU front-end profiles draw-list creation failed"});
        }
        presentation.profiles_draw_list = std::move(*created_profiles_draw_list);

        for (std::size_t slot = 0U;
             slot < presentation.profile_selection_draw_lists.size(); ++slot)
        {
            diagnostic_commands[diagnostic_base_command_count + 1U] =
                runtime::RenderTextureBlitCommand{
                    .texture = presentation.profiles_texture,
                    .source = profile_selection_source,
                    .destination = menu_selection_targets[slot],
                    .fit_mode = runtime::RenderTextureFitMode::Stretch,
                    .filter_mode = runtime::RenderTextureFilterMode::Nearest,
                };
            auto created_draw_list = runtime::RenderDrawList::Create(
                std::span<const runtime::RenderTextureBlitCommand>{
                    diagnostic_commands.data(), diagnostic_base_command_count + 2U});
            if (!created_draw_list)
            {
                return std::unexpected(std::string{
                    "SDL/GPU front-end profile selection draw-list creation failed"});
            }
            presentation.profile_selection_draw_lists[slot] =
                std::move(*created_draw_list);

            for (std::size_t active_slot = 0U;
                 active_slot < profile_active_draw_lists[slot].size();
                 ++active_slot)
            {
                diagnostic_commands[diagnostic_base_command_count + 2U] =
                    runtime::RenderTextureBlitCommand{
                        .texture = presentation.profiles_texture,
                        .source = profile_selection_source,
                        .destination = profile_active_targets[active_slot],
                        .fit_mode = runtime::RenderTextureFitMode::Stretch,
                        .filter_mode = runtime::RenderTextureFilterMode::Nearest,
                    };
                auto created_active_draw_list = runtime::RenderDrawList::Create(
                    std::span<const runtime::RenderTextureBlitCommand>{
                        diagnostic_commands.data(),
                        diagnostic_base_command_count + 3U});
                if (!created_active_draw_list)
                {
                    return std::unexpected(std::string{
                        "SDL/GPU front-end active profile draw-list creation failed"});
                }
                profile_active_draw_lists[slot][active_slot] =
                    std::move(*created_active_draw_list);
            }
        }
        return std::expected<FrontEndPresentation, std::string>{
            std::in_place, std::move(presentation)};
    };

    const bool can_create_first_profile = native_persistence != nullptr &&
        front_end_startup_model.total_profiles == 0U;
    auto created_front_end_presentation = build_front_end_presentation(
        front_end_startup_model,
        FrontEndCapabilities{.can_create_first_profile = can_create_first_profile});
    if (!created_front_end_presentation)
    {
        log->Error("startup", created_front_end_presentation.error());
        return std::unexpected(std::move(created_front_end_presentation.error()));
    }
    front_end_presentation = std::move(*created_front_end_presentation);

    if (can_create_first_profile)
    {
        const std::array preview_profiles{
            profiles::ProfileSummary{
                .id = kFirstProfileId,
                .metadata = profiles::ProfileMetadata{
                    .display_name = std::string{kFrontEndFirstProfileDisplayName},
                    .created_unix_milliseconds = 0U,
                    .modified_unix_milliseconds = 0U,
                },
                .metadata_revision = 1U,
            },
        };
        const auto preview_model = MakeFrontEndStartupModel(preview_profiles);
        if (!preview_model)
        {
            constexpr std::string_view error =
                "front-end first-profile preview model creation failed";
            log->Error("startup", error);
            return std::unexpected(std::string{error});
        }
        auto created_first_profile_presentation =
            build_front_end_presentation(*preview_model, {});
        if (!created_first_profile_presentation)
        {
            log->Error("startup", created_first_profile_presentation.error());
            return std::unexpected(
                std::move(created_first_profile_presentation.error()));
        }
        first_profile_presentation =
            std::move(*created_first_profile_presentation);
    }

    const runtime::DebugImage controls_image = BuildProjectFrontEndControlsImage();
    auto uploaded_controls = host->UploadRgba8Texture(runtime::Rgba8TextureUploadView{
        .width = controls_image.width,
        .height = controls_image.height,
        .pixels = controls_image.pixels(),
    });
    if (!uploaded_controls)
    {
        const std::string error =
            "SDL/GPU diagnostic controls texture upload: " + uploaded_controls.error();
        log->Error("startup", error);
        return std::unexpected(error);
    }
    diagnostic_controls_texture = *uploaded_controls;
    diagnostic_commands[diagnostic_base_command_count] =
        runtime::RenderTextureBlitCommand{
            .texture = diagnostic_controls_texture,
            .source = full_source,
            .destination = menu_target,
            .fit_mode = runtime::RenderTextureFitMode::Stretch,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        };
    auto created_controls_draw_list = runtime::RenderDrawList::Create(
        std::span<const runtime::RenderTextureBlitCommand>{
            diagnostic_commands.data(), diagnostic_base_command_count + 1U});
    if (!created_controls_draw_list)
    {
        constexpr std::string_view error =
            "SDL/GPU diagnostic controls draw-list creation failed";
        log->Error("startup", error);
        return std::unexpected(std::string(error));
    }
    auto diagnostic_controls_draw_list = std::move(*created_controls_draw_list);

    auto uploaded_asset_topology = host->UploadRgba8Texture(
        runtime::Rgba8TextureUploadView{
            .width = asset_topology_image.width,
            .height = asset_topology_image.height,
            .pixels = asset_topology_image.pixels(),
        });
    if (!uploaded_asset_topology)
    {
        const std::string error =
            "SDL/GPU diagnostic asset topology texture upload: " +
            uploaded_asset_topology.error();
        log->Error("startup", error);
        return std::unexpected(error);
    }
    diagnostic_asset_topology_texture = *uploaded_asset_topology;

    auto uploaded_actor_marker = host->UploadRgba8Texture(
        runtime::Rgba8TextureUploadView{
            .width = diagnostic_actor_marker_image.width,
            .height = diagnostic_actor_marker_image.height,
            .pixels = diagnostic_actor_marker_image.pixels(),
        });
    if (!uploaded_actor_marker)
    {
        const std::string error =
            "SDL/GPU diagnostic actor marker texture upload: " +
            uploaded_actor_marker.error();
        log->Error("startup", error);
        return std::unexpected(error);
    }
    diagnostic_actor_marker_texture = *uploaded_actor_marker;
    if (diagnostic_hidden_draw_list.size() != 1U)
    {
        constexpr std::string_view error =
            "SDL/GPU diagnostic actor draw-list creation failed";
        log->Error("startup", error);
        return std::unexpected(std::string(error));
    }
    constexpr auto diagnostic_objective_destination =
        PlanProjectDiagnosticObjectiveMarkerDestination(
            gameplay::DiagnosticProximityTriggerState{});
    static_assert(diagnostic_objective_destination.has_value());
    const std::array diagnostic_actor_commands{
        diagnostic_hidden_draw_list.commands().front(),
        runtime::RenderTextureBlitCommand{
            .texture = diagnostic_actor_marker_texture,
            .source = full_source,
            .destination = PlanProjectDiagnosticActorMarkerDestination(
                simulation::Position3{}),
            .fit_mode = runtime::RenderTextureFitMode::Stretch,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        },
        runtime::RenderTextureBlitCommand{
            .texture = diagnostic_actor_marker_texture,
            .source = full_source,
            .destination = *diagnostic_objective_destination,
            .fit_mode = runtime::RenderTextureFitMode::Stretch,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        },
    };
    auto created_actor_draw_list = runtime::RenderDrawList::Create(
        diagnostic_actor_commands);
    if (!created_actor_draw_list)
    {
        constexpr std::string_view error =
            "SDL/GPU diagnostic actor draw-list creation failed";
        log->Error("startup", error);
        return std::unexpected(std::string(error));
    }
    diagnostic_actor_draw_list = std::move(*created_actor_draw_list);
    auto created_scene_overlay_draw_list = runtime::RenderDrawList::Create(
        std::span<const runtime::RenderTextureBlitCommand>{
            diagnostic_actor_commands.data() + 2U, 1U});
    if (!created_scene_overlay_draw_list)
    {
        constexpr std::string_view error =
            "SDL/GPU diagnostic scene overlay draw-list creation failed";
        log->Error("startup", error);
        return std::unexpected(std::string(error));
    }
    diagnostic_scene_overlay_draw_list =
        std::move(*created_scene_overlay_draw_list);

    diagnostic_commands[diagnostic_base_command_count] =
        runtime::RenderTextureBlitCommand{
            .texture = diagnostic_asset_topology_texture,
            .source = full_source,
            .destination = asset_transfer_image
                ? asset_topology_split_target
                : menu_target,
            .fit_mode = runtime::RenderTextureFitMode::Contain,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        };
    std::size_t diagnostic_asset_topology_command_count =
        diagnostic_base_command_count + 1U;
    if (asset_transfer_image)
    {
        auto uploaded_asset_transfer = host->UploadRgba8Texture(
            runtime::Rgba8TextureUploadView{
                .width = asset_transfer_image->width,
                .height = asset_transfer_image->height,
                .pixels = asset_transfer_image->pixels(),
            });
        if (!uploaded_asset_transfer)
        {
            log->Info("startup",
                "packed-24 transfer diagnostic unavailable: upload-failed");
        }
        else
        {
            diagnostic_asset_transfer_texture = *uploaded_asset_transfer;
            diagnostic_commands[diagnostic_asset_topology_command_count++] =
                runtime::RenderTextureBlitCommand{
                    .texture = diagnostic_asset_transfer_texture,
                    .source = full_source,
                    .destination = asset_transfer_target,
                    .fit_mode = runtime::RenderTextureFitMode::Contain,
                    .filter_mode = runtime::RenderTextureFilterMode::Nearest,
                };
        }
    }
    diagnostic_commands[diagnostic_base_command_count].destination =
        diagnostic_asset_transfer_texture.valid() ? asset_topology_split_target : menu_target;
    auto created_asset_topology_draw_list = runtime::RenderDrawList::Create(
        std::span<const runtime::RenderTextureBlitCommand>{
            diagnostic_commands.data(), diagnostic_asset_topology_command_count});
    if (!created_asset_topology_draw_list)
    {
        constexpr std::string_view error =
            "SDL/GPU diagnostic asset topology draw-list creation failed";
        log->Error("startup", error);
        return std::unexpected(std::string(error));
    }
    auto diagnostic_asset_topology_draw_list =
        std::move(*created_asset_topology_draw_list);

    std::unique_ptr<OpeningMoviePlayback> opening_movie_player;
    runtime::RenderTextureHandle opening_movie_texture;
    runtime::RenderDrawList opening_movie_draw_list;
    BootSequenceState boot_sequence_state{};
    if (opening_movie_path || opening_movie_source)
    {
        auto created_opening_movie = opening_movie_path
            ? OpeningMoviePlayer::Create(*opening_movie_path)
            : OpeningMoviePlayer::Create(std::move(*opening_movie_source));
        if (!created_opening_movie)
        {
            log->Warning("opening_movie",
                OpeningMoviePlayerErrorMessage(created_opening_movie.error().code));
        }
        else
        {
            opening_movie_candidate =
                std::make_unique<OpeningMoviePlayer>(std::move(*created_opening_movie));
        }
    }
    if (opening_movie_candidate && PrepareMoviePresentation(*host, *log, *opening_movie_candidate,
            opening_movie_texture, opening_movie_draw_list, boot_sequence_state))
        opening_movie_player = std::move(opening_movie_candidate);

    auto opening_movie_audio_scratch =
        std::make_unique<OpeningMovieAudioScratch>();
    auto telemetry_and_panel_state =
        std::make_unique<AppTelemetryAndPanelState>();
    static_cast<void>(
        telemetry_and_panel_state->controls_editor.LoadFromProfile(
            sdl_input->BindingProfile()));
    telemetry_and_panel_state->resolved_input_profile_path =
        std::move(resolved_input_profile_path);
    telemetry_and_panel_state->resolved_runtime_config_path =
        CaptureDefaultRuntimeConfigPath();

    OmegaApp app(std::move(native_persistence), std::move(config_owner), nullptr,
        std::move(stderr_sink), std::move(ring_sink), std::move(log), std::move(jobs),
        std::move(assets), std::move(frame_scheduler), std::move(input),
        std::move(simulation), debug_locomotion_entity, std::move(platform),
        std::move(sdl_input), std::move(audio), std::move(host),
        std::move(opening_movie_player), opening_movie_texture,
        std::move(opening_movie_draw_list), boot_sequence_state, diagnostic_texture,
        diagnostic_actor_marker_texture, std::move(diagnostic_actor_draw_list),
        nullptr, std::move(front_end_presentation),
        std::move(first_profile_presentation), diagnostic_controls_texture,
        diagnostic_asset_topology_texture, diagnostic_asset_transfer_texture,
        std::move(diagnostic_hidden_draw_list),
        std::move(diagnostic_controls_draw_list),
        std::move(diagnostic_asset_topology_draw_list), content_stage,
        front_end_startup_model, presentation_mode, canonical_level_view,
        std::nullopt, sandbox_3d, std::move(cooked_sandbox_path),
        mp_host_port, mp_join_target, input_profile_loaded_from_file,
        std::move(mp_player_name), std::move(opening_movie_audio_scratch),
        std::move(telemetry_and_panel_state));
    app.accessibility_settings_ = settings.accessibility;

    auto adopted = app.AdoptLevelContent(
        std::move(content_owner), std::move(diagnostic_scene_overlay_draw_list),
        std::move(cooked_sandbox_scene));
    if (!adopted)
    {
        return std::unexpected(std::move(adopted.error()));
    }

    app.log_->Info("startup", "runtime services ready with " +
                                  std::to_string(app.jobs_->worker_count()) + " workers and " +
                                  std::string(app.audio_->driver_name()) + " audio");

    return app;
}

OmegaApp::OmegaApp(
    std::unique_ptr<NativePersistence> native_persistence, std::unique_ptr<runtime::ConfigStore> config,
    std::unique_ptr<runtime::ContentStartupState> content, std::unique_ptr<runtime::StderrLogSink> stderr_sink,
    std::unique_ptr<runtime::RingLogSink> ring_sink, std::unique_ptr<runtime::LogService> log,
    std::unique_ptr<runtime::JobService> jobs, std::unique_ptr<runtime::AssetService> assets,
    std::unique_ptr<runtime::FrameScheduler> frame_scheduler, std::unique_ptr<runtime::InputTracker> input,
    std::unique_ptr<simulation::SimulationWorld> simulation, const simulation::EntityId debug_locomotion_entity,
    std::unique_ptr<SdlPlatformService> platform, std::unique_ptr<SdlInputService> sdl_input,
    std::unique_ptr<SdlAudioService> audio, std::unique_ptr<SdlGpuHost> host,
    std::unique_ptr<OpeningMoviePlayback> opening_movie_player,
    const runtime::RenderTextureHandle opening_movie_texture,
    runtime::RenderDrawList opening_movie_draw_list,
    const BootSequenceState boot_sequence_state,
    const runtime::RenderTextureHandle diagnostic_texture,
    const runtime::RenderTextureHandle diagnostic_actor_marker_texture,
    runtime::RenderDrawList diagnostic_actor_draw_list,
    std::unique_ptr<DiagnosticScenePresentation> diagnostic_scene_presentation,
    FrontEndPresentation front_end_presentation,
    std::optional<FrontEndPresentation> first_profile_presentation,
    const runtime::RenderTextureHandle diagnostic_controls_texture,
    const runtime::RenderTextureHandle diagnostic_asset_topology_texture,
    const runtime::RenderTextureHandle diagnostic_asset_transfer_texture,
    runtime::RenderDrawList diagnostic_hidden_draw_list,
    runtime::RenderDrawList diagnostic_controls_draw_list,
    runtime::RenderDrawList diagnostic_asset_topology_draw_list, const runtime::ContentStartupStage content_stage,
    const FrontEndStartupModel front_end_startup_model,
    const runtime::FrontEndPresentationMode presentation_mode,
    const bool canonical_level_viewer_enabled,
    std::optional<runtime::CanonicalLevelViewerModel>
        canonical_level_viewer_model,
    const bool sandbox_3d_enabled,
    std::optional<std::filesystem::path> cooked_sandbox_path,
    const std::optional<std::uint16_t> mp_host_port,
    const std::optional<runtime::LaunchMpJoinTarget> mp_join_target,
    const bool input_profile_loaded_from_file,
    std::optional<std::string> mp_player_name,
    std::unique_ptr<OpeningMovieAudioScratch> opening_movie_audio_scratch,
    std::unique_ptr<AppTelemetryAndPanelState> telemetry_and_panel_state) noexcept
    : native_persistence_(std::move(native_persistence)), config_(std::move(config)), content_(std::move(content)),
      stderr_sink_(std::move(stderr_sink)), ring_sink_(std::move(ring_sink)), log_(std::move(log)),
      jobs_(std::move(jobs)), assets_(std::move(assets)), frame_scheduler_(std::move(frame_scheduler)),
      input_(std::move(input)), simulation_(std::move(simulation)), debug_locomotion_entity_(debug_locomotion_entity),
      platform_(std::move(platform)), sdl_input_(std::move(sdl_input)), audio_(std::move(audio)),
      host_(std::move(host)), opening_movie_player_(std::move(opening_movie_player)),
      opening_movie_texture_(opening_movie_texture),
      opening_movie_draw_list_(std::move(opening_movie_draw_list)),
      boot_sequence_state_(boot_sequence_state),
      opening_movie_audio_scratch_(std::move(opening_movie_audio_scratch)),
      diagnostic_texture_(diagnostic_texture),
      diagnostic_actor_marker_texture_(diagnostic_actor_marker_texture),
      diagnostic_actor_draw_list_(std::move(diagnostic_actor_draw_list)),
      diagnostic_scene_presentation_(std::move(diagnostic_scene_presentation)),
      front_end_presentation_(std::move(front_end_presentation)),
      first_profile_presentation_(std::move(first_profile_presentation)),
      diagnostic_controls_texture_(diagnostic_controls_texture),
      diagnostic_asset_topology_texture_(diagnostic_asset_topology_texture),
      diagnostic_asset_transfer_texture_(diagnostic_asset_transfer_texture),
      diagnostic_hidden_draw_list_(std::move(diagnostic_hidden_draw_list)),
      diagnostic_controls_draw_list_(std::move(diagnostic_controls_draw_list)),
      diagnostic_asset_topology_draw_list_(std::move(diagnostic_asset_topology_draw_list)),
      content_stage_(content_stage), presentation_mode_(presentation_mode),
      front_end_startup_model_(front_end_startup_model),
      front_end_state_(PlanProjectFrontEndStartupState(
          front_end_startup_model_.total_profiles,
          front_end_startup_model_.visible_profiles,
          FrontEndCapabilities{
              .can_create_first_profile = first_profile_presentation_.has_value(),
          })),
      can_create_first_profile_(first_profile_presentation_.has_value()),
      can_create_first_character_(false),
      // native_persistence_ is the first declared member, so it is already
      // initialized here. ConfirmActiveProfile is the only way to publish
      // active_profile_id_, so a composition without persistence has no
      // authorization source and must not be gated against one.
      requires_active_profile_for_diagnostic_play_(native_persistence_ != nullptr),
      requires_active_character_for_diagnostic_play_(
          native_persistence_ != nullptr),
      canonical_level_viewer_enabled_(canonical_level_viewer_enabled),
      canonical_level_viewer_model_(std::move(canonical_level_viewer_model)),
      sandbox_3d_enabled_(sandbox_3d_enabled),
      cooked_sandbox_path_(std::move(cooked_sandbox_path)),
      mp_host_port_(mp_host_port),
      mp_join_target_(mp_join_target),
      mp_player_name_(std::move(mp_player_name)),
      input_profile_loaded_from_file_(input_profile_loaded_from_file),
      telemetry_and_panel_state_(std::move(telemetry_and_panel_state))
{
    static_assert(sizeof(OpeningMovieAudioScratchBuffer) ==
                  sizeof(std::unique_ptr<OpeningMovieAudioScratch>));
    static_assert(std::is_nothrow_move_constructible_v<OpeningMovieAudioScratchBuffer>);
    static_assert(std::is_nothrow_move_constructible_v<
        std::unique_ptr<AppTelemetryAndPanelState>>);
}

OmegaApp::~OmegaApp() noexcept
{
    const bool opening_movie_audio_contained = ContainOpeningMovieAudio();
    if (!opening_movie_audio_contained && log_ != nullptr)
    {
        try
        {
            log_->Warning("shutdown",
                "opening movie audio containment failed; final SDL audio cleanup will continue");
        }
        catch (...)
        {
            // Destruction remains noexcept even if bounded shutdown logging
            // cannot allocate.
        }
    }
    opening_movie_draw_list_ = {};
    opening_movie_player_.reset();
    retail_front_end_draw_list_ = {};
    retail_front_end_ready_ = false;
    diagnostic_asset_topology_draw_list_ = {};
    diagnostic_controls_draw_list_ = {};
    diagnostic_actor_draw_list_ = {};
    ReleaseDiagnosticScenePresentation();
    ReleaseCharacterPresentation(first_character_presentation_);
    ReleaseCharacterPresentation(character_presentation_);
    const auto clear_front_end_draw_lists = [](FrontEndPresentation& presentation) noexcept
    {
        if (presentation.profile_active_draw_lists)
        {
            for (auto& active_draw_lists :
                 *presentation.profile_active_draw_lists)
            {
                for (runtime::RenderDrawList& draw_list : active_draw_lists)
                    draw_list = {};
            }
        }
        for (runtime::RenderDrawList& draw_list :
             presentation.profile_selection_draw_lists)
            draw_list = {};
        presentation.profiles_draw_list = {};
        for (runtime::RenderDrawList& draw_list : presentation.main_draw_lists)
            draw_list = {};
    };
    if (first_profile_presentation_)
        clear_front_end_draw_lists(*first_profile_presentation_);
    clear_front_end_draw_lists(front_end_presentation_);
    diagnostic_hidden_draw_list_ = {};

    const auto release_texture = [this](const runtime::RenderTextureHandle texture,
                                     const std::string_view failure_message) noexcept
    {
        if (host_ == nullptr || !texture.valid())
            return;

        bool release_failed = false;
        try
        {
            release_failed = !host_->ReleaseTexture(texture);
        }
        catch (...)
        {
            // The host remains the authoritative owner and releases all surviving
            // resources.
            release_failed = true;
        }

        if (release_failed && log_ != nullptr)
        {
            try
            {
                log_->Warning("shutdown", failure_message);
            }
            catch (...)
            {
                // Destruction remains noexcept even if bounded shutdown logging
                // cannot allocate.
            }
        }
    };

    release_texture(opening_movie_texture_, "opening movie texture release failed; SDL/GPU host cleanup will retry");
    release_texture(retail_front_end_texture_, "retail front-end texture release failed; SDL/GPU host cleanup will retry");
    release_texture(diagnostic_asset_transfer_texture_, "diagnostic asset transfer texture release failed; SDL/GPU "
                                                        "host cleanup will retry");
    release_texture(diagnostic_asset_topology_texture_, "diagnostic asset topology texture release failed; SDL/GPU "
                                                        "host cleanup will retry");
    release_texture(diagnostic_controls_texture_, "diagnostic controls texture release failed; SDL/GPU host "
                                                  "cleanup will retry");
    if (first_profile_presentation_)
    {
        release_texture(first_profile_presentation_->profiles_texture,
            "inactive front-end profiles texture release failed; SDL/GPU host cleanup will retry");
        release_texture(first_profile_presentation_->main_texture,
            "inactive front-end main texture release failed; SDL/GPU host cleanup will retry");
    }
    release_texture(front_end_presentation_.profiles_texture,
        "front-end profiles texture release failed; SDL/GPU host cleanup will retry");
    release_texture(front_end_presentation_.main_texture,
        "front-end main texture release failed; SDL/GPU host cleanup will retry");
    release_texture(diagnostic_actor_marker_texture_,
        "diagnostic actor marker texture release failed; SDL/GPU host cleanup will retry");
    release_texture(diagnostic_texture_, "diagnostic texture release failed; SDL/GPU host cleanup will retry");
    opening_movie_texture_ = {};
    retail_front_end_texture_ = {};
    retail_front_end_texture_valid_ = false;
    diagnostic_asset_topology_texture_ = {};
    diagnostic_asset_transfer_texture_ = {};
    diagnostic_controls_texture_ = {};
    if (first_profile_presentation_)
    {
        first_profile_presentation_->profiles_texture = {};
        first_profile_presentation_->main_texture = {};
    }
    front_end_presentation_.profiles_texture = {};
    front_end_presentation_.main_texture = {};
    diagnostic_actor_marker_texture_ = {};
    diagnostic_texture_ = {};
}

void OmegaApp::ReleaseDiagnosticScenePresentation() noexcept
{
    ClosePcControls();
    CloseMpLobby(true);
    ReleaseCaptionStrip();
    if (telemetry_and_panel_state_ != nullptr)
        telemetry_and_panel_state_->subtitle_queue.Clear();
    ReleaseDiagnosticScenePresentation(diagnostic_scene_presentation_);
    if (host_ != nullptr && host_->RelativeMouseMode())
        host_->SetRelativeMouseMode(false);
    ReleaseCanonicalLevelViewerTextures();
}

void OmegaApp::ReleaseCanonicalLevelViewerTextures() noexcept
{
    canonical_viewer_hud_draw_list_ = {};
    auto release_viewer_texture = [&](runtime::RenderTextureHandle& handle,
                                      const std::string_view label) noexcept {
        const runtime::RenderTextureHandle released = handle;
        handle = {};
        if (host_ == nullptr || !released.valid())
            return;
        bool release_failed = false;
        try
        {
            release_failed = !host_->ReleaseTexture(released);
        }
        catch (...)
        {
            release_failed = true;
        }
        if (release_failed && log_ != nullptr)
        {
            try
            {
                log_->Warning("shutdown",
                    std::string(label) +
                        " release failed; SDL/GPU host cleanup will retry");
            }
            catch (...)
            {
            }
        }
    };
    release_viewer_texture(
        canonical_viewer_hud_texture_, "canonical level viewer HUD texture");
    release_viewer_texture(
        canonical_viewer_surface_texture_, "canonical level viewer surface texture");
}

void OmegaApp::RefreshCanonicalLevelViewerHud() noexcept
{
    if (!canonical_level_viewer_active() || host_ == nullptr ||
        !canonical_viewer_hud_texture_.valid())
    {
        return;
    }
    try
    {
        const bool telemetry_enabled =
            telemetry_and_panel_state_ != nullptr &&
            telemetry_and_panel_state_->telemetry_hud_enabled;
        if (telemetry_enabled)
        {
            const runtime::CanonicalLevelViewerAccounting accounting =
                runtime::DescribeCanonicalLevelViewer(*canonical_level_viewer_model_);
            const std::uint64_t display_page =
                accounting.page_count == 0U ? 0U : (accounting.active_page_index + 1U);
            std::string banner;
            banner.reserve(72U);
            banner += "F3 P";
            banner += std::to_string(display_page);
            banner += '/';
            banner += std::to_string(accounting.page_count);
            banner += " M";
            banner += std::to_string(accounting.active_page_mesh_count);
            banner += ' ';
            banner += telemetry_and_panel_state_->frame_time_tracker.FormatHudSummary();
            if (banner == telemetry_and_panel_state_->canonical_viewer_hud_last_text)
                return;

            constexpr std::size_t kExpectedBytes =
                static_cast<std::size_t>(kSandboxHudTextureWidth) *
                static_cast<std::size_t>(kCanonicalViewerHudTextureHeight) * 4U;
            auto& pixels = telemetry_and_panel_state_->canonical_viewer_hud_pixels;
            if (pixels.size() != kExpectedBytes)
                pixels.resize(kExpectedBytes);
            RasterizeCanonicalViewerHudBannerRgba8(
                banner, kSandboxHudTextureWidth,
                kCanonicalViewerHudTextureHeight, pixels);
            auto updated = host_->UpdateRgba8Texture(
                canonical_viewer_hud_texture_,
                runtime::Rgba8TextureUploadView{
                    .width = kSandboxHudTextureWidth,
                    .height = kCanonicalViewerHudTextureHeight,
                    .pixels = pixels,
                });
            if (updated)
            {
                telemetry_and_panel_state_->canonical_viewer_hud_last_text =
                    std::move(banner);
                ++canonical_viewer_hud_update_count_;
            }
            return;
        }

        auto rendered_hud = runtime::RenderCanonicalLevelViewerHudRgba8(
            *canonical_level_viewer_model_, kSandboxHudTextureWidth,
            kCanonicalViewerHudTextureHeight);
        if (!rendered_hud)
            return;
        const std::span<const std::byte> pixel_bytes =
            std::as_bytes(std::span<const std::uint8_t>{rendered_hud->rgba8});
        auto updated = host_->UpdateRgba8Texture(
            canonical_viewer_hud_texture_,
            runtime::Rgba8TextureUploadView{
                .width = rendered_hud->width,
                .height = rendered_hud->height,
                .pixels = pixel_bytes,
            });
        if (updated)
        {
            if (telemetry_and_panel_state_ != nullptr)
                telemetry_and_panel_state_->canonical_viewer_hud_last_text.clear();
            ++canonical_viewer_hud_update_count_;
        }
    }
    catch (...)
    {
        // Fail-soft: never abort viewer interaction if HUD texture refresh fails.
    }
}

void OmegaApp::ReleaseDiagnosticScenePresentation(
    std::unique_ptr<DiagnosticScenePresentation>& presentation) noexcept
{
    if (!presentation)
        return;

    ReleaseCaptionStrip();
    static const runtime::RenderMeshDrawList kEmptyMeshDrawList{};
    presentation->draw_list = kEmptyMeshDrawList;
    presentation->environment_draw_list = kEmptyMeshDrawList;
    presentation->staged_draw_list_scratch = kEmptyMeshDrawList;
    presentation->overlay_draw_list = {};
    if (presentation->sandbox)
    {
        if (presentation->sandbox->mouse_look_captured)
        {
            presentation->sandbox->mouse_look_captured = false;
            if (host_ != nullptr && host_->RelativeMouseMode())
                host_->SetRelativeMouseMode(false);
        }
        if (presentation->sandbox->mp_session)
        {
            if (presentation->sandbox->mp_session->IsRunning())
            {
                presentation->sandbox->mp_session->Stop(
                    presentation->sandbox->mp_session->current_time_ms());
            }
            presentation->sandbox->mp_session.reset();
        }
        presentation->sandbox->mp_remote_peer_count = 0U;
        presentation->sandbox->mp_host_mode = false;
        presentation->sandbox->mp_client_mode = false;
        presentation->sandbox->mp_bound_port = 0U;
        auto release_sandbox_mesh = [&](runtime::RenderMeshHandle& handle) noexcept {
            const runtime::RenderMeshHandle released = handle;
            handle = {};
            if (host_ == nullptr || !released.valid())
                return;
            try
            {
                static_cast<void>(host_->ReleaseRenderMesh(released));
            }
            catch (...)
            {
            }
        };
        release_sandbox_mesh(presentation->sandbox->npc_alert_mesh_handle);
        release_sandbox_mesh(presentation->sandbox->npc_neutralized_mesh_handle);
        for (runtime::RenderMeshHandle& peer_handle :
             presentation->sandbox->mp_remote_peer_mesh_handles)
        {
            release_sandbox_mesh(peer_handle);
        }
        presentation->sandbox->mp_remote_peer_skin_cache = {};
        if (presentation->sandbox->realtime_audio_attached)
        {
            if (audio_ != nullptr && !audio_->DetachRealtimeMixStream() &&
                log_ != nullptr)
            {
                try
                {
                    log_->Warning("shutdown",
                        "3D sandbox real-time audio mix stream detach failed during teardown");
                }
                catch (...)
                {
                }
            }
            presentation->sandbox->realtime_audio_attached = false;
        }
        if (presentation->sandbox->audio_mixer)
            presentation->sandbox->audio_mixer->StopAll();
        presentation->sandbox->hud_draw_list = {};
        auto release_sandbox_texture = [&](runtime::RenderTextureHandle& handle,
                                           const std::string_view label) noexcept {
            const runtime::RenderTextureHandle released = handle;
            handle = {};
            if (host_ == nullptr || !released.valid())
                return;
            bool release_failed = false;
            try
            {
                release_failed = !host_->ReleaseTexture(released);
            }
            catch (...)
            {
                release_failed = true;
            }
            if (release_failed && log_ != nullptr)
            {
                try
                {
                    log_->Warning("shutdown",
                        std::string(label) +
                            " release failed; SDL/GPU host cleanup will retry");
                }
                catch (...)
                {
                }
            }
        };
        presentation->sandbox->details_draw_list = {};
        release_sandbox_texture(presentation->sandbox->details_texture,
            "mounted level details");
        release_sandbox_texture(presentation->sandbox->iso_actor_texture_handle,
            "3D sandbox ISO actor texture");
        release_sandbox_texture(presentation->sandbox->hud_texture_handle,
            "3D sandbox HUD texture");
        while (presentation->sandbox->extra_environment_texture_count != 0U)
        {
            --presentation->sandbox->extra_environment_texture_count;
            if (presentation->sandbox->extra_environment_texture_count <
                presentation->sandbox->extra_environment_texture_handles.size())
            {
                release_sandbox_texture(
                    presentation->sandbox->extra_environment_texture_handles
                        [presentation->sandbox->extra_environment_texture_count],
                    "3D sandbox extra environment texture");
            }
        }
        release_sandbox_texture(presentation->sandbox->environment_texture_handle,
            "3D sandbox environment texture");
    }
    presentation->sandbox.reset();
    if (presentation->tactical_runtime)
    {
        if (presentation->tactical_runtime->mp_session)
        {
            if (presentation->tactical_runtime->mp_session->IsRunning())
            {
                presentation->tactical_runtime->mp_session->Stop(
                    presentation->tactical_runtime->mp_session->current_time_ms());
            }
            presentation->tactical_runtime->mp_session.reset();
        }
        presentation->tactical_runtime->mp_remote_peer_count = 0U;
        presentation->tactical_runtime->mp_is_host = false;
        presentation->tactical_runtime->mp_bound_port = 0U;
        if (presentation->tactical_runtime->audio_attached)
        {
            if (audio_ != nullptr && !audio_->DetachRealtimeMixStream() &&
                log_ != nullptr)
            {
                try
                {
                    log_->Warning("shutdown",
                        "non-sandbox real-time audio mix stream detach failed during teardown");
                }
                catch (...)
                {
                }
            }
            presentation->tactical_runtime->audio_attached = false;
        }
        presentation->tactical_runtime->audio_stream.reset();
        if (host_ != nullptr)
        {
            if (presentation->tactical_runtime->iso_actor_mesh_handle.valid())
            {
                const runtime::RenderMeshHandle h =
                    presentation->tactical_runtime->iso_actor_mesh_handle;
                presentation->tactical_runtime->iso_actor_mesh_handle = {};
                static_cast<void>(host_->ReleaseRenderMesh(h));
            }
            if (presentation->tactical_runtime->iso_actor_texture_handle.valid())
            {
                const runtime::RenderTextureHandle th =
                    presentation->tactical_runtime->iso_actor_texture_handle;
                presentation->tactical_runtime->iso_actor_texture_handle = {};
                static_cast<void>(host_->ReleaseTexture(th));
            }
            for (auto& variant : presentation->tactical_runtime->npc_actor_variants)
            {
                if (variant.mesh_handle.valid())
                {
                    const runtime::RenderMeshHandle vh = variant.mesh_handle;
                    variant.mesh_handle = {};
                    static_cast<void>(host_->ReleaseRenderMesh(vh));
                }
                if (variant.texture_handle.valid())
                {
                    const runtime::RenderTextureHandle vth = variant.texture_handle;
                    variant.texture_handle = {};
                    static_cast<void>(host_->ReleaseTexture(vth));
                }
            }
        }
        presentation->tactical_runtime.reset();
    }
    while (!presentation->level_texture_handles.empty())
    {
        const runtime::RenderTextureHandle handle = presentation->level_texture_handles.back();
        presentation->level_texture_handles.pop_back();
        if (host_ == nullptr || !handle.valid())
            continue;
        bool release_failed = false;
        try
        {
            release_failed = !host_->ReleaseTexture(handle);
        }
        catch (...)
        {
            release_failed = true;
        }
        if (release_failed && log_ != nullptr)
        {
            try
            {
                log_->Warning("shutdown",
                    "mounted level texture release failed; SDL/GPU host cleanup will retry");
            }
            catch (...)
            {
            }
        }
    }
    presentation->textured_level_scene = false;
    presentation->level_scene_bounds = {};
    presentation->level_scene_last_locomotion = {};
    presentation->textured_draw_count = 0U;
    presentation->level_mip_texture_count = 0U;
    presentation->level_fallback_batch_count = 0U;
    presentation->environment_command_count = 0U;
    presentation->actor_mesh_handle = {};
    presentation->camera = {};
    while (presentation->mesh_count != 0U)
    {
        --presentation->mesh_count;
        const runtime::RenderMeshHandle handle =
            presentation->mesh_handles[presentation->mesh_count];
        presentation->mesh_handles[presentation->mesh_count] = {};
        if (host_ == nullptr || !handle.valid())
            continue;

        bool release_failed = false;
        try
        {
            release_failed = !host_->ReleaseRenderMesh(handle);
        }
        catch (...)
        {
            release_failed = true;
        }
        if (release_failed && log_ != nullptr)
        {
            try
            {
                log_->Warning("shutdown",
                    "diagnostic scene mesh release failed; SDL/GPU host cleanup will retry");
            }
            catch (...)
            {
            }
        }
    }
    presentation.reset();
}

std::expected<void, std::string> OmegaApp::AdoptLevelContent(
    std::unique_ptr<runtime::ContentStartupState> content,
    runtime::RenderDrawList scene_overlay_draw_list,
    std::optional<runtime::CookedSandboxScene> cooked_sandbox_scene)
{
    if (content == nullptr)
    {
        return std::unexpected(
            std::string{"level content adoption requires owned content"});
    }
    const bool initial_adoption = (content_ == nullptr);
    if (initial_adoption)
    {
        // Take ownership immediately on initial startup adoption so content_
        // ALWAYS outlives assets_ (whose references point into *content_) even
        // if a subsequent presentation step fails and OmegaApp unwinds.
        content_ = std::move(content);
    }

    const runtime::ContentStartupState& candidate_content =
        initial_adoption ? *content_ : *content;
    if (host_ == nullptr || log_ == nullptr)
    {
        return std::unexpected(std::string{
            "level content adoption requires the live GPU host and logging service"});
    }
    const auto classified = runtime::ClassifyContentStartupState(candidate_content);
    if (!classified)
    {
        return std::unexpected(
            std::string("content startup state: inconsistent-ownership"));
    }
    if (canonical_level_viewer_enabled_ && !candidate_content.level_content)
    {
        const std::string error =
            "canonical level viewer requires loaded level content";
        log_->Error("startup", error);
        return std::unexpected(error);
    }
    if (cooked_sandbox_scene &&
        (candidate_content.game_data || candidate_content.level_content ||
            candidate_content.level_manifest ||
            candidate_content.level_texture_store))
    {
        return std::unexpected(
            std::string{"cooked sandbox scene cannot be combined with retail content"});
    }

    // Build replacement AssetService and CPU-side scene/viewer models BEFORE
    // releasing or mutating prior live state, so any pre-GPU failure on
    // re-adoption leaves content_, content_stage_, assets_, and the active
    // presentation untouched and mutually consistent.
    const bool replacing_content = !initial_adoption && content_.get() != content.get();
    std::unique_ptr<runtime::AssetService> next_assets;
    if (replacing_content && candidate_content.level_texture_store)
    {
        if (!candidate_content.game_data || jobs_ == nullptr)
        {
            constexpr std::string_view error =
                "asset service requires an available game-data service";
            log_->Error("startup", error);
            return std::unexpected(std::string(error));
        }
        auto created_assets = runtime::AssetService::Create(
            *jobs_, *candidate_content.game_data,
            *candidate_content.level_texture_store);
        if (!created_assets)
        {
            const std::string error = "asset service: " + std::string(
                runtime::AssetServiceErrorCodeName(created_assets.error().code));
            log_->Error("startup", error);
            return std::unexpected(error);
        }
        next_assets = std::move(*created_assets);
    }

    asset::SceneIR diagnostic_scene;
    std::optional<runtime::CanonicalLevelViewerModel> next_canonical_viewer;
    if (!sandbox_3d_enabled_ && candidate_content.level_content)
    {
        if (canonical_level_viewer_enabled_)
        {
            auto built_viewer = runtime::BuildCanonicalLevelViewerModel(
                candidate_content.level_content->spatial);
            if (!built_viewer)
            {
                const std::string error =
                    "canonical level viewer: " + built_viewer.error();
                log_->Error("startup", error);
                return std::unexpected(error);
            }
            auto built_page_scene =
                runtime::BuildActiveCanonicalLevelViewerPageScene(*built_viewer);
            if (!built_page_scene)
            {
                const std::string error =
                    "canonical level viewer page: " + built_page_scene.error();
                log_->Error("startup", error);
                return std::unexpected(error);
            }
            diagnostic_scene = std::move(*built_page_scene);
            next_canonical_viewer.emplace(std::move(*built_viewer));
        }
        else
        {
            auto built_scene = runtime::BuildGlobalSpatialDiagnosticScene(
                candidate_content.level_content->spatial);
            if (!built_scene)
            {
                const std::string error =
                    "spatial diagnostic scene: " + built_scene.error();
                log_->Error("startup", error);
                return std::unexpected(error);
            }
            diagnostic_scene = std::move(*built_scene);
        }
    }

    // Release prior level presentation through the existing release path before
    // uploading any new generation, so no GPU handle is ever leaked or owned twice.
    ReleaseDiagnosticScenePresentation();
    canonical_level_viewer_model_.reset();
    diagnostic_proximity_trigger_state_ = {};
    diagnostic_target_fire_state_ = {};
    diagnostic_mission_lifecycle_state_ = {};

    // Commit assets_, content_, and content_stage_ atomically together.
    if (replacing_content)
    {
        if (jobs_ != nullptr)
            jobs_->WaitForIdle();
        assets_.reset();
        content_ = std::move(content);
        assets_ = std::move(next_assets);
    }
    content_stage_ = *classified;

    if (sandbox_3d_enabled_)
    {
        const asset::LevelSpatialIR* const spatial =
            content_->level_content ? &content_->level_content->spatial : nullptr;
        const runtime::CookedSandboxScene* const cooked_ptr =
            cooked_sandbox_scene ? &*cooked_sandbox_scene : nullptr;
        auto loaded_assets = BuildLoadedLevelSandboxAssets(
            content_.get(), cooked_ptr, log_.get(), nullptr, !mp_host_port_ && !mp_join_target_);
        auto created_sandbox = BuildSandbox3DScenePresentation(
            *host_, spatial, cooked_ptr, log_.get(), loaded_assets.get(),
            !mp_host_port_ && !mp_join_target_, accessibility_settings_);
        if (!created_sandbox)
        {
            log_->Error("startup", created_sandbox.error());
            return std::unexpected(std::move(created_sandbox.error()));
        }
        if (cooked_ptr != nullptr &&
            cooked_sandbox_scene->staged_package.has_value())
        {
            if (!cooked_asset_cache_)
            {
                if (auto created_cache = runtime::CookedAssetCache::Create())
                    cooked_asset_cache_.emplace(std::move(*created_cache));
            }
            if (cooked_asset_cache_)
            {
                auto published = cooked_asset_cache_->PublishPackage(
                    std::move(*cooked_sandbox_scene->staged_package));
                if (published)
                {
                    (*created_sandbox)->sandbox->cooked_cache_generation = *published;
                    ApplyCookedSandboxAnimationClips(*(*created_sandbox)->sandbox);
                }
                else
                {
                    ReleaseDiagnosticScenePresentation(*created_sandbox);
                    const std::string error =
                        "3D sandbox initial cooked package cache publish [" +
                        std::string(runtime::CookedCacheErrorCodeName(
                            published.error().code)) +
                        "]: " + std::string(published.error().message);
                    log_->Error("startup", error);
                    return std::unexpected(error);
                }
            }
        }
        diagnostic_scene_presentation_ = std::move(*created_sandbox);
        bool level_hud_needs_refresh = false;
        if (diagnostic_scene_presentation_->sandbox && content_->game_data.has_value())
        {
            Sandbox3DState& sb = *diagnostic_scene_presentation_->sandbox;
            try
            {
                sb.available_level_codes =
                    CollectAvailableSandboxLevelCodes(*content_->game_data);
            }
            catch (const std::bad_alloc&)
            {
                sb.available_level_codes.clear();
            }
            if (content_->level_manifest.has_value())
            {
                const std::string_view code = ExtractLevelCodeFromDataHogPath(
                    content_->level_manifest->data_hog_source.game_path);
                if (!code.empty() && sb.active_level_code != code)
                {
                    sb.active_level_code.assign(code);
                    level_hud_needs_refresh = true;
                }
            }
            sb.active_level_index = FindSandboxLevelCodeIndex(
                sb.available_level_codes, sb.active_level_code);
            sb.level_switch_count = 0U;
            SyncBriefingRoomToMountedLevels(
                sb.available_level_codes, sb.active_level_code);
        }
        if (sdl_input_ != nullptr && diagnostic_scene_presentation_->sandbox)
        {
            diagnostic_scene_presentation_->sandbox->input_profile =
                sdl_input_->BindingProfile();
            diagnostic_scene_presentation_->sandbox->input_profile_conflict_free =
                runtime::DetectConflicts(
                    diagnostic_scene_presentation_->sandbox->input_profile)
                    .empty();
        }
        AttachSandbox3DRealtimeAudio();
        StartSandbox3DMultiplayerSession();
        if (level_hud_needs_refresh ||
            (diagnostic_scene_presentation_->sandbox->mp_session &&
                diagnostic_scene_presentation_->sandbox->mp_session->IsRunning()) ||
            diagnostic_scene_presentation_->sandbox->player_skin_dirty ||
            diagnostic_scene_presentation_->sandbox->npc_skin_dirty)
        {
            static_cast<void>(RefreshSandbox3DDrawList());
        }
        // 3D sandbox uses its own project-authored 2D HUD strip (overlay_draw_list),
        // never the legacy 2D DiagnosticPlay magenta actor marker overlay.
        return {};
    }

    if (!sandbox_3d_enabled_ && !canonical_level_viewer_enabled_ &&
        cooked_sandbox_scene.has_value())
    {
        const runtime::CookedSandboxScene& cooked = *cooked_sandbox_scene;
        auto loaded_assets = BuildLoadedLevelSandboxAssets(
            nullptr, &cooked, log_.get(), nullptr, false);
        auto created_cooked = BuildCookedNonSandboxPresentation(
            *host_, cooked, loaded_assets.get(), log_.get());
        if (!created_cooked)
        {
            log_->Error("startup", created_cooked.error());
            return std::unexpected(std::move(created_cooked.error()));
        }
        InitializeCookedNonSandboxTacticalRuntime(**created_cooked, cooked);
        if ((*created_cooked)->tactical_runtime == nullptr)
        {
            ReleaseDiagnosticScenePresentation(*created_cooked);
            const std::string error =
                "non-sandbox cooked package tactical runtime initialization failed";
            log_->Error("startup", error);
            return std::unexpected(error);
        }
        if (cooked_sandbox_scene->staged_package.has_value())
        {
            if (!cooked_asset_cache_)
            {
                if (auto created_cache = runtime::CookedAssetCache::Create())
                    cooked_asset_cache_.emplace(std::move(*created_cache));
            }
            if (cooked_asset_cache_)
            {
                auto published = cooked_asset_cache_->PublishPackage(
                    std::move(*cooked_sandbox_scene->staged_package));
                if (!published)
                {
                    ReleaseDiagnosticScenePresentation(*created_cooked);
                    const std::string error =
                        "non-sandbox initial cooked package cache publish [" +
                        std::string(runtime::CookedCacheErrorCodeName(
                            published.error().code)) +
                        "]: " + std::string(published.error().message);
                    log_->Error("startup", error);
                    return std::unexpected(error);
                }
                (*created_cooked)->tactical_runtime->cooked_cache_generation = *published;
            }
        }
        diagnostic_scene_presentation_ = std::move(*created_cooked);
        AttachNonSandboxRealtimeAudio();
        UpgradeInputBindingsForTexturedLevelScene();
        return {};
    }

    if (content_ && content_->game_data.has_value())
    {
        try
        {
            const std::vector<std::string> mounted_codes =
                CollectAvailableSandboxLevelCodes(*content_->game_data);
            std::string_view active_code{};
            if (content_->level_manifest.has_value())
            {
                active_code = ExtractLevelCodeFromDataHogPath(
                    content_->level_manifest->data_hog_source.game_path);
            }
            SyncBriefingRoomToMountedLevels(mounted_codes, active_code);
        }
        catch (const std::bad_alloc&)
        {
        }
    }

    if (!content_->level_content)
        return {};

    if (!canonical_level_viewer_enabled_ && TryAdoptTexturedLevelScene())
        return {};

    if (next_canonical_viewer)
    {
        const runtime::CanonicalLevelViewerAccounting accounting =
            runtime::DescribeCanonicalLevelViewer(*next_canonical_viewer);
        log_->Info("startup",
            "canonical level viewer ready: total_cells=" +
                std::to_string(accounting.total_source_cells) +
                " renderable_cells=" +
                std::to_string(accounting.renderable_cells) +
                " non_renderable_cells=" +
                std::to_string(accounting.non_renderable_cells) +
                " pages=" + std::to_string(accounting.page_count) +
                " active_page=" +
                std::to_string(accounting.active_page_index) +
                " active_meshes=" +
                std::to_string(accounting.active_page_mesh_count) +
                " framed_positions=" +
                std::to_string(accounting.framed_positions) +
                " source_axes=" +
                std::to_string(accounting.source_axes[0]) + "," +
                std::to_string(accounting.source_axes[1]) + "," +
                std::to_string(accounting.source_axes[2]));
    }

    const runtime::RenderMeshRasterMode initial_raster_mode =
        next_canonical_viewer
            ? next_canonical_viewer->camera_control.raster_mode
            : runtime::RenderMeshRasterMode::Fill;

    runtime::RenderTextureHandle viewer_surface_texture{};
    runtime::RenderTextureHandle viewer_hud_texture{};
    runtime::RenderDrawList viewer_hud_draw_list{};
    SandboxTextureRollbackGuard viewer_surface_rollback(
        *host_, viewer_surface_texture);
    SandboxTextureRollbackGuard viewer_hud_rollback(
        *host_, viewer_hud_texture);
    if (next_canonical_viewer)
    {
        const auto surface_pixels = BuildCanonicalViewerSurfaceTexturePixels();
        auto uploaded_surface = host_->UploadRgba8Texture(runtime::Rgba8TextureUploadView{
            .width = kSandboxCheckerTextureSize,
            .height = kSandboxCheckerTextureSize,
            .pixels = surface_pixels,
        });
        if (!uploaded_surface)
        {
            const std::string error =
                "canonical level viewer surface texture upload failed: " +
                uploaded_surface.error();
            log_->Error("startup", error);
            return std::unexpected(error);
        }
        viewer_surface_texture = *uploaded_surface;

        auto rendered_hud = runtime::RenderCanonicalLevelViewerHudRgba8(
            *next_canonical_viewer, kSandboxHudTextureWidth,
            kCanonicalViewerHudTextureHeight);
        if (!rendered_hud)
        {
            const std::string error =
                "canonical level viewer HUD render failed: " + rendered_hud.error();
            log_->Error("startup", error);
            return std::unexpected(error);
        }
        const std::span<const std::byte> hud_bytes =
            std::as_bytes(std::span<const std::uint8_t>{rendered_hud->rgba8});
        auto uploaded_hud = host_->UploadRgba8Texture(runtime::Rgba8TextureUploadView{
            .width = rendered_hud->width,
            .height = rendered_hud->height,
            .pixels = hud_bytes,
        });
        if (!uploaded_hud)
        {
            const std::string error =
                "canonical level viewer HUD texture upload failed: " +
                uploaded_hud.error();
            log_->Error("startup", error);
            return std::unexpected(error);
        }
        viewer_hud_texture = *uploaded_hud;

        const std::array viewer_hud_commands{
            runtime::RenderTextureBlitCommand{
                .texture = viewer_hud_texture,
                .source = {
                    .left = 0U,
                    .top = 0U,
                    .right = runtime::kNormalizedRenderExtent,
                    .bottom = runtime::kNormalizedRenderExtent,
                },
                .destination = ScaleAccessibilityHudRect(
                    runtime::RenderTargetRectQ16{
                        .left = 0U,
                        .top = 0U,
                        .right = runtime::kNormalizedRenderExtent,
                        .bottom = 3584U,
                    },
                    accessibility_settings_.ui_scale_percent),
                .fit_mode = runtime::RenderTextureFitMode::Stretch,
                .filter_mode = runtime::RenderTextureFilterMode::Nearest,
            },
        };
        auto created_hud_list = runtime::RenderDrawList::Create(viewer_hud_commands);
        if (!created_hud_list)
        {
            constexpr std::string_view error =
                "canonical level viewer HUD draw-list creation failed";
            log_->Error("startup", error);
            return std::unexpected(std::string(error));
        }
        viewer_hud_draw_list = std::move(*created_hud_list);
    }

    auto created_scene_presentation = BuildDiagnosticScenePresentation(
        *host_, diagnostic_scene, initial_raster_mode,
        next_canonical_viewer.has_value(), viewer_surface_texture);
    if (!created_scene_presentation)
    {
        log_->Error("startup", created_scene_presentation.error());
        return std::unexpected(std::move(created_scene_presentation.error()));
    }
    viewer_hud_rollback.Dismiss();
    viewer_surface_rollback.Dismiss();
    diagnostic_scene_presentation_ = std::move(*created_scene_presentation);
    if (next_canonical_viewer)
    {
        canonical_viewer_surface_texture_ = viewer_surface_texture;
        canonical_viewer_hud_texture_ = viewer_hud_texture;
        canonical_viewer_hud_draw_list_ = std::move(viewer_hud_draw_list);
        canonical_viewer_hud_update_count_ = 0U;
        if (telemetry_and_panel_state_ != nullptr)
        {
            telemetry_and_panel_state_->canonical_viewer_hud_last_text.clear();
            constexpr std::size_t kCanonicalHudBytes =
                static_cast<std::size_t>(kSandboxHudTextureWidth) *
                static_cast<std::size_t>(kCanonicalViewerHudTextureHeight) * 4U;
            if (telemetry_and_panel_state_->canonical_viewer_hud_pixels.size() !=
                kCanonicalHudBytes)
            {
                telemetry_and_panel_state_->canonical_viewer_hud_pixels.assign(
                    kCanonicalHudBytes, std::byte{0U});
            }
        }
        diagnostic_scene_presentation_->overlay_draw_list =
            canonical_viewer_hud_draw_list_;
        if (!next_canonical_viewer->render_pages.pages.empty())
        {
            const auto vis = runtime::EvaluatePageFrustumVisibility(
                *next_canonical_viewer,
                next_canonical_viewer->render_pages.pages
                    [next_canonical_viewer->active_page_index]);
            if (vis)
            {
                log_->Info("canonical_viewer",
                    "initial page frustum visibility: visible=" +
                        std::to_string(vis->possibly_visible_meshes) +
                        " culled=" + std::to_string(vis->culled_meshes) +
                        " total=" + std::to_string(vis->total_page_meshes));
            }
        }
    }
    else
    {
        diagnostic_scene_presentation_->overlay_draw_list =
            std::move(scene_overlay_draw_list);
    }
    canonical_level_viewer_model_ = std::move(next_canonical_viewer);
    return {};
}

std::expected<OmegaApp::CharacterPresentation, std::string>
OmegaApp::BuildCharacterPresentation(
    const FrontEndCharacterStartupModel& model,
    const FrontEndCapabilities capabilities)
{
    if (host_ == nullptr || !diagnostic_texture_.valid())
    {
        return std::unexpected(
            std::string{"character presentation requires the live GPU host"});
    }

    constexpr runtime::RenderSourceRectQ16 full_source{
        .left = 0U,
        .top = 0U,
        .right = runtime::kNormalizedRenderExtent,
        .bottom = runtime::kNormalizedRenderExtent,
    };
    constexpr runtime::RenderTargetRectQ16 full_target{
        .left = 0U,
        .top = 0U,
        .right = runtime::kNormalizedRenderExtent,
        .bottom = runtime::kNormalizedRenderExtent,
    };
    constexpr runtime::RenderTargetRectQ16 menu_target{
        .left = 2048U,
        .top = 2048U,
        .right = 26624U,
        .bottom = 15872U,
    };
    constexpr runtime::RenderSourceRectQ16 selection_source{
        .left = 0U,
        .top = 0U,
        .right = 512U,
        .bottom = 512U,
    };
    constexpr std::array selection_targets{
        runtime::RenderTargetRectQ16{
            .left = 3584U,
            .top = 7424U,
            .right = 4352U,
            .bottom = 8960U,
        },
        runtime::RenderTargetRectQ16{
            .left = 3584U,
            .top = 9344U,
            .right = 4352U,
            .bottom = 10880U,
        },
        runtime::RenderTargetRectQ16{
            .left = 3584U,
            .top = 11264U,
            .right = 4352U,
            .bottom = 12800U,
        },
    };
    static_assert(selection_targets.size() == kFrontEndVisibleCharacters);

    const runtime::DebugImage image =
        BuildProjectFrontEndCharactersImage(model, capabilities);
    auto uploaded = host_->UploadRgba8Texture(runtime::Rgba8TextureUploadView{
        .width = image.width,
        .height = image.height,
        .pixels = image.pixels(),
    });
    if (!uploaded)
    {
        return std::unexpected(
            "SDL/GPU front-end characters texture upload: " +
            uploaded.error());
    }

    CharacterPresentation presentation;
    presentation.texture = *uploaded;
    std::array<runtime::RenderTextureBlitCommand, 3U> commands{
        runtime::RenderTextureBlitCommand{
            .texture = diagnostic_texture_,
            .source = full_source,
            .destination = full_target,
            .fit_mode = runtime::RenderTextureFitMode::Contain,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        },
        runtime::RenderTextureBlitCommand{
            .texture = presentation.texture,
            .source = full_source,
            .destination = menu_target,
            .fit_mode = runtime::RenderTextureFitMode::Stretch,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        },
        {},
    };

    const auto fail_after_upload = [&](std::string message)
        -> std::expected<CharacterPresentation, std::string>
    {
        static_cast<void>(host_->ReleaseTexture(presentation.texture));
        presentation.texture = {};
        return std::unexpected(std::move(message));
    };

    auto base = runtime::RenderDrawList::Create(
        std::span<const runtime::RenderTextureBlitCommand>{commands.data(), 2U});
    if (!base)
    {
        return fail_after_upload(
            "SDL/GPU front-end characters draw-list creation failed");
    }
    presentation.draw_list = std::move(*base);

    for (std::size_t slot = 0U; slot < selection_targets.size(); ++slot)
    {
        commands[2U] = runtime::RenderTextureBlitCommand{
            .texture = presentation.texture,
            .source = selection_source,
            .destination = selection_targets[slot],
            .fit_mode = runtime::RenderTextureFitMode::Stretch,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        };
        auto selected = runtime::RenderDrawList::Create(commands);
        if (!selected)
        {
            return fail_after_upload(
                "SDL/GPU front-end character selection draw-list creation failed");
        }
        presentation.selection_draw_lists[slot] = std::move(*selected);
    }
    return presentation;
}

void OmegaApp::ReleaseCharacterPresentation(
    std::optional<CharacterPresentation>& presentation) noexcept
{
    if (!presentation)
        return;
    for (runtime::RenderDrawList& draw_list :
         presentation->selection_draw_lists)
    {
        draw_list = {};
    }
    presentation->draw_list = {};
    const runtime::RenderTextureHandle texture = presentation->texture;
    presentation->texture = {};
    presentation.reset();
    if (host_ == nullptr || !texture.valid())
        return;

    bool release_failed = false;
    try
    {
        release_failed = !host_->ReleaseTexture(texture);
    }
    catch (...)
    {
        release_failed = true;
    }
    if (release_failed && log_ != nullptr)
    {
        try
        {
            log_->Warning("front-end",
                "character texture release failed; GPU host cleanup will retry");
        }
        catch (...)
        {
        }
    }
}

bool OmegaApp::ContainOpeningMovieAudio() noexcept
{
    std::fill(opening_movie_audio_scratch_.begin(), opening_movie_audio_scratch_.end(),
        std::int16_t{0});
    opening_movie_audio_clock_ = {};
    return audio_ == nullptr || audio_->DiscardOpeningMovieAudio();
}

OpeningMovieAudioFaultCounters OmegaApp::OpeningMovieAudioFaultCountersOf(
    const AudioServiceSnapshot& snapshot) noexcept
{
    return OpeningMovieAudioFaultCounters{
        .callback_failures = snapshot.callback_failures,
        .opening_movie_control_failures = snapshot.opening_movie_control_failures,
        .opening_movie_underrun_frames = snapshot.opening_movie_underrun_frames,
        .opening_movie_queue_rejections = snapshot.opening_movie_queue_rejections,
    };
}

void OmegaApp::ReleaseOpeningMovieForFrontEnd()
{
    opening_movie_skip_armed_ = false;
    if (IsBootSequenceActive(boot_sequence_state_))
    {
        boot_sequence_state_ = BootSequenceState{
            .phase = BootSequencePhase::Failed,
            .position_ticks = boot_sequence_state_.position_ticks,
            .duration_ticks = boot_sequence_state_.duration_ticks,
        };
    }

    opening_movie_player_.reset();
    opening_movie_draw_list_ = {};
    if (!opening_movie_texture_.valid())
        return;

    auto released = host_->ReleaseTexture(opening_movie_texture_);
    if (!released)
    {
        log_->Warning("opening_movie",
            "opening movie texture release failed; host cleanup will retry");
        return;
    }
    opening_movie_texture_ = {};
}

bool OmegaApp::FinishOpeningMovieFrontEndTransition(
    AudioServiceSnapshot& audio_fault_baseline, const BootSequenceCompletionCause completion)
{
    const bool contained = ContainOpeningMovieAudio();
    if (audio_ != nullptr)
        audio_fault_baseline = audio_->Snapshot();
    ReleaseOpeningMovieForFrontEnd();
    if (telemetry_and_panel_state_ && telemetry_and_panel_state_->pc_controls &&
        telemetry_and_panel_state_->pc_controls->movies)
    {
        auto& browser = *telemetry_and_panel_state_->pc_controls->movies;
        browser.status = completion == BootSequenceCompletionCause::SourceCompleted
            ? "PLAYBACK FINISHED"
            : boot_sequence_state_.phase == BootSequencePhase::Skipped
                ? "PLAYBACK SKIPPED" : "PLAYBACK INTERRUPTED";
        sdl_input_->RequestControlReset();
        if (!RefreshPcControls())
            ClosePcControls();
    }
    return contained;
}

OmegaApp::OmegaApp(OmegaApp&&) noexcept = default;

std::expected<RunResult, std::string> OmegaApp::Run(
    const int frame_limit, const int screenshot_frame,
    const OmegaAppStartMode start_mode, const bool fixed_capture_step)
{
    if (fixed_capture_step &&
        (frame_limit <= 0 || screenshot_frame <= 0 || screenshot_frame > frame_limit ||
            start_mode != OmegaAppStartMode::ProjectDiagnosticPlay || !sandbox_3d_active() ||
            presentation_mode_ != runtime::FrontEndPresentationMode::DeveloperDiagnostics ||
            mp_host_port_ || mp_join_target_ || IsBootSequenceActive(boot_sequence_state_)))
    {
        return std::unexpected(std::string{
            "fixed capture requires a finite offline 3D diagnostic screenshot run"});
    }
    auto first_elapsed_override =
        std::exchange(next_run_elapsed_override_for_testing_, std::nullopt);
    RunLoopResult loop = RunLoop(
        frame_limit, nullptr, std::move(first_elapsed_override), screenshot_frame,
        start_mode, fixed_capture_step);
    if (loop.operational_error)
        return std::unexpected(std::move(*loop.operational_error));
    return loop.result;
}

std::expected<RunCaptureOutcome, std::string> OmegaApp::RunWithCapture(
    const int frame_limit)
{
    auto first_elapsed_override =
        std::exchange(next_run_elapsed_override_for_testing_, std::nullopt);
    if (canonical_level_viewer_enabled_)
    {
        return std::unexpected(
            std::string{"canonical level viewer cannot be combined with run capture"});
    }
    if (sandbox_3d_enabled_)
    {
        return std::unexpected(
            std::string{"3D sandbox cannot be combined with run capture"});
    }
    const auto planned = detail::PlanFiniteRunCapture(
        frame_limit, input_->next_frame_index());
    if (!planned)
    {
        return std::unexpected(std::string(
            detail::FiniteRunCapturePlanErrorMessage(planned.error())));
    }

    auto created = runtime::RunCaptureSession::Create(
        planned->session, input_->bindings().actions());
    if (!created)
        return std::unexpected(detail::FormatRunCaptureSessionError(created.error()));

    runtime::RunCaptureSession capture_session = std::move(*created);
    const runtime::FrameSchedulerState scheduler_state_before =
        frame_scheduler_->Snapshot();

    if (planned->requested_frames == 0U)
    {
        auto finished = std::move(capture_session).Finish();
        const runtime::FrameSchedulerState scheduler_state_after =
            frame_scheduler_->Snapshot();
        if (!finished)
        {
            return RunCaptureOutcome(planned->requested_frames, RunResult{},
                RunCaptureCompletion::CaptureFailure, scheduler_state_before,
                scheduler_state_after,
                detail::FormatRunCaptureSessionError(finished.error()), std::nullopt);
        }
        return RunCaptureOutcome(planned->requested_frames, RunResult{},
            RunCaptureCompletion::FrameLimitReached, scheduler_state_before,
            scheduler_state_after, std::nullopt,
            std::optional<runtime::RunCaptureTracePair>{
                std::in_place, std::move(*finished)});
    }

    RunLoopResult loop = RunLoop(
        frame_limit, &capture_session, std::move(first_elapsed_override), -1,
        OmegaAppStartMode::CurrentFrontEnd);
    const runtime::FrameSchedulerState scheduler_state_after =
        frame_scheduler_->Snapshot();

    if (loop.capture_error)
    {
        std::optional<std::string> failure{
            std::in_place,
            detail::FormatRunCaptureSessionError(*loop.capture_error)};
        auto finished = std::move(capture_session).Finish();
        if (!finished)
        {
            return RunCaptureOutcome(planned->requested_frames, loop.result,
                RunCaptureCompletion::CaptureFailure, scheduler_state_before,
                scheduler_state_after, std::move(failure), std::nullopt);
        }
        return RunCaptureOutcome(planned->requested_frames, loop.result,
            RunCaptureCompletion::CaptureFailure, scheduler_state_before,
            scheduler_state_after, std::move(failure),
            std::optional<runtime::RunCaptureTracePair>{
                std::in_place, std::move(*finished)});
    }

    auto finished = std::move(capture_session).Finish();
    if (!finished)
    {
        return RunCaptureOutcome(planned->requested_frames, loop.result,
            RunCaptureCompletion::CaptureFailure, scheduler_state_before,
            scheduler_state_after,
            detail::FormatRunCaptureSessionError(finished.error()), std::nullopt);
    }

    RunCaptureCompletion completion = RunCaptureCompletion::FrameLimitReached;
    if (loop.operational_error)
        completion = RunCaptureCompletion::OperationalFailure;
    else if (loop.result.quit_requested)
        completion = RunCaptureCompletion::QuitRequested;

    return RunCaptureOutcome(planned->requested_frames, loop.result, completion,
        scheduler_state_before, scheduler_state_after,
        std::move(loop.operational_error),
        std::optional<runtime::RunCaptureTracePair>{
            std::in_place, std::move(*finished)});
}

std::expected<void, std::string> OmegaApp::PrepareRunStart(
    const OmegaAppStartMode start_mode)
{
    if (start_mode == OmegaAppStartMode::CurrentFrontEnd)
        return {};
    if (start_mode != OmegaAppStartMode::ProjectDiagnosticPlay)
    {
        return std::unexpected(
            std::string{"diagnostic play launch failed: invalid-start-mode"});
    }
    if (presentation_mode_ !=
        runtime::FrontEndPresentationMode::DeveloperDiagnostics)
    {
        return std::unexpected(std::string{
            "diagnostic play launch failed: developer-diagnostics-required"});
    }
    if (diagnostic_scene_presentation_ == nullptr ||
        diagnostic_scene_presentation_->draw_list.empty() ||
        (!diagnostic_scene_presentation_->textured_level_scene &&
         !diagnostic_scene_presentation_->actor_mesh_handle.valid()))
    {
        return std::unexpected(std::string{
            "diagnostic play launch failed: project-scene-unavailable"});
    }
    if (project_diagnostic_launch_consumed_)
    {
        return std::unexpected(std::string{
            "diagnostic play launch failed: already-consumed"});
    }
    if (front_end_state_ != InitialFrontEndState())
    {
        return std::unexpected(std::string{
            "diagnostic play launch failed: initial-state-required"});
    }

    FrontEndCapabilities launch_capabilities = CurrentFrontEndCapabilities();
    launch_capabilities.can_start_diagnostic_campaign = true;
    launch_capabilities.requires_active_profile_for_diagnostic_play = false;
    launch_capabilities.supports_character_selection = false;
    launch_capabilities.requires_active_character_for_diagnostic_play = false;
    const FrontEndReduction planned = PlanProjectDiagnosticLaunch(
        front_end_state_, launch_capabilities);
    if (planned.command.type != FrontEndCommandType::StartDiagnosticCampaign ||
        planned.state.mode != FrontEndMode::DiagnosticPlay)
    {
        return std::unexpected(std::string{
            "diagnostic play launch failed: preparation-rejected"});
    }

    auto applied = ApplyFrontEndCommand(planned.command,
        FrontEndCommandPreparation::ProjectDiagnosticLaunch);
    if (!applied)
    {
        return std::unexpected(std::string{
            "diagnostic play launch failed: mission-preparation-failed"});
    }

    // These scalar publications cannot fail. The projected state becomes
    // observable only after its typed mission preparation has succeeded.
    project_diagnostic_launch_consumed_ = true;
    project_diagnostic_play_active_ = true;
    front_end_state_ = planned.state;
    return {};
}

void OmegaApp::ConsumeProjectDiagnosticLaunchIfInactive() noexcept
{
    if (project_diagnostic_play_active_ &&
        front_end_state_.mode != FrontEndMode::DiagnosticPlay)
    {
        project_diagnostic_play_active_ = false;
    }
}

OmegaApp::RunLoopResult OmegaApp::RunLoop(
    const int frame_limit, runtime::RunCaptureSession* const capture_session,
    std::optional<std::chrono::nanoseconds> first_elapsed_override,
    const int screenshot_frame, const OmegaAppStartMode start_mode, const bool fixed_capture_step)
{
    using Clock = std::chrono::steady_clock;

    log_->Info("runtime", "entering native host loop");
    auto prepared_start = PrepareRunStart(start_mode);
    if (!prepared_start)
    {
        log_->Error("runtime", prepared_start.error());
        return RunLoopResult{
            .result = {},
            .operational_error = std::move(prepared_start.error()),
            .capture_error = std::nullopt,
        };
    }
    LoadRetailFrontEndBundleIfEnabled();
    RunResult result;
    bool running = true;
    auto previous_frame = Clock::now();
    AudioServiceSnapshot audio_fault_baseline = audio_->Snapshot();
    float pending_sandbox_mouse_dx = 0.0F;
    float pending_sandbox_mouse_dy = 0.0F;
    struct RelativeMouseReleaseGuard final
    {
        SdlGpuHost* host = nullptr;
        explicit RelativeMouseReleaseGuard(SdlGpuHost* const target_host) noexcept
            : host(target_host)
        {
        }
        RelativeMouseReleaseGuard(const RelativeMouseReleaseGuard&) = delete;
        RelativeMouseReleaseGuard& operator=(const RelativeMouseReleaseGuard&) = delete;
        ~RelativeMouseReleaseGuard() noexcept
        {
            if (host != nullptr && host->RelativeMouseMode())
                host->SetRelativeMouseMode(false);
        }
    } relative_mouse_release_guard(host_.get());
    const auto front_end_gate_failure = [this]() -> std::optional<std::string>
    {
        const auto authorized = AuthorizeCurrentFrontEndPresentation();
        if (authorized)
            return std::nullopt;
        return "front-end presentation [" +
               std::string(runtime::FrontEndPresentationGateErrorCodeName(
                   authorized.error().code)) +
               "]: " + std::string(authorized.error().message);
    };
    while (running && (frame_limit < 0 || result.rendered_frames < frame_limit))
    {
        const auto next_rendered_frame_count =
            detail::CheckedNextRenderedFrameCount(result.rendered_frames);
        if (!next_rendered_frame_count)
        {
            (void)ContainOpeningMovieAudio();
            jobs_->WaitForIdle();
            constexpr std::string_view error =
                "run-local rendered frame counter exhausted";
            log_->Error("render", error);
            return RunLoopResult{
                .result = result,
                .operational_error = std::string(error),
                .capture_error = std::nullopt,
            };
        }

        const bool movie_was_active = IsBootSequenceActive(boot_sequence_state_);
        const bool local_controls = !fixed_capture_step && capture_session == nullptr &&
            !movie_was_active && !mp_host_port_ && !mp_join_target_ &&
            telemetry_and_panel_state_ != nullptr;
        const bool editor_available = local_controls && sandbox_3d_active() &&
            front_end_state_.mode == FrontEndMode::DiagnosticPlay && !RetailPreviewActive();
        const bool controls_editor_available = editor_available ||
            (local_controls && textured_level_scene_active() &&
                front_end_state_.mode == FrontEndMode::DiagnosticPlay && !RetailPreviewActive());
        // The title opens the PC panel through Options. Until then keep
        // the menu's own pointer sampling and leave the F2 shortcut off.
        const bool title_controls = local_controls && RetailPreviewActive() &&
            retail_nav_.screen == content::FrontEndScreenKey::Title;
        const bool title_panel_open = title_controls &&
            telemetry_and_panel_state_->pc_controls != nullptr;
        const bool lobby_panel_open = local_controls &&
            telemetry_and_panel_state_->pc_mp_lobby != nullptr;
        ControlsInputMode controls_mode = ControlsInputMode::Disabled;
        if (lobby_panel_open)
        {
            const auto& lobby_panel = *telemetry_and_panel_state_->pc_mp_lobby;
            controls_mode = (!lobby_panel.runner && lobby_panel.menu.editing)
                ? ControlsInputMode::LobbyTextEdit
                : ControlsInputMode::LobbyMenu;
        }
        else if (controls_editor_available || title_panel_open)
        {
            const auto& panel = telemetry_and_panel_state_->pc_controls;
            controls_mode = !panel ? ControlsInputMode::Gameplay
                : panel->movies ? ControlsInputMode::MovieBrowser
                : panel->capturing ? ControlsInputMode::Capturing : ControlsInputMode::Browsing;
        }
        else if (!movie_was_active)
        {
            ClosePcControls();
            if (!local_controls)
                CloseMpLobby(true);
        }
        // Capture files store logical edges, not the event's drawable size or
        // mouse-down position. Keep capture/replay on the shared edge path.
        const bool pointer_preview = capture_session == nullptr && !fixed_capture_step &&
            !movie_was_active && RetailPreviewActive();
        const bool browser_input = editor_available &&
            controls_mode == ControlsInputMode::Gameplay &&
            diagnostic_scene_presentation_->sandbox->level_browser_open;
        const bool details_input = editor_available && !browser_input &&
            controls_mode == ControlsInputMode::Gameplay &&
            diagnostic_scene_presentation_->sandbox->level_details_open &&
            diagnostic_scene_presentation_->sandbox->view_mode == Sandbox3DViewMode::LevelInfo;
        // Only the offline player can open this prompt. Inspection owns its
        // camera bookmarks and must never treat them as gameplay saves.
        const bool checkpoint_available = editor_available && native_persistence_ &&
            controls_mode == ControlsInputMode::Gameplay && !browser_input &&
            diagnostic_scene_presentation_->sandbox->view_mode == Sandbox3DViewMode::Diagnostics &&
            diagnostic_scene_presentation_->sandbox->HasMountedGeometry();
        if (checkpoint_available && diagnostic_scene_presentation_->sandbox->checkpoint_prompt_open)
            controls_mode = ControlsInputMode::Checkpoint;
        const auto pump_mode = title_panel_open && controls_mode == ControlsInputMode::Browsing &&
                telemetry_and_panel_state_->pc_controls->movies_available
            ? ControlsInputMode::TitleBrowsing : controls_mode;
        InputPumpResult events = sdl_input_->PumpEvents(
            *input_, *log_, pump_mode, pointer_preview, browser_input || details_input, checkpoint_available);
        if (!events.quit_requested)
        {
            if (events.lobby_command == LobbyCommand::TogglePanel)
            {
                if (lobby_panel_open)
                    CloseMpLobby(true);
                else if (controls_editor_available)
                    static_cast<void>(OpenMpLobby());
            }
            else if (lobby_panel_open &&
                     (events.lobby_command != LobbyCommand::None ||
                         events.lobby_text_char != '\0' || events.controls_pointer ||
                         events.window_focus_lost))
            {
                HandlePcMpLobby(events);
            }
            else if (!lobby_panel_open && (controls_editor_available || title_panel_open) &&
                     (events.controls_command != ControlsCommand::None ||
                         events.controls_pointer || (events.window_focus_lost &&
                             (controls_mode == ControlsInputMode::Browsing ||
                              controls_mode == ControlsInputMode::MovieBrowser))))
            {
                HandlePcControls(events);
            }
        }
        // Keep play paused through the commit/cancel frame. In particular,
        // a face button must not move the newly restored player.
        const bool checkpoint_modal = controls_mode == ControlsInputMode::Checkpoint ||
            events.checkpoint_command == CheckpointCommand::Open;
        const bool lobby_modal =
            (telemetry_and_panel_state_ != nullptr &&
                telemetry_and_panel_state_->pc_mp_lobby != nullptr) ||
            controls_mode == ControlsInputMode::LobbyMenu ||
            controls_mode == ControlsInputMode::LobbyTextEdit ||
            events.lobby_command == LobbyCommand::TogglePanel;
        const bool controls_modal = checkpoint_modal || lobby_modal ||
            controls_mode == ControlsInputMode::Browsing ||
            controls_mode == ControlsInputMode::MovieBrowser ||
            controls_mode == ControlsInputMode::Capturing ||
            events.controls_command == ControlsCommand::Open;
        if (sandbox_3d_active())
        {
            auto& sandbox = *diagnostic_scene_presentation_->sandbox;
            const bool shortcut = checkpoint_available && sdl_input_->CheckpointShortcutAvailable();
            if (sandbox.checkpoint_shortcut_visible != shortcut)
            {
                sandbox.checkpoint_shortcut_visible = shortcut;
                sandbox.hud_last_text.clear(); // Controller hotplug can change just the key hint.
            }
            if (!shortcut || events.window_focus_lost || events.quit_requested)
                sandbox.checkpoint_prompt_open = false;
            else if (events.checkpoint_command == CheckpointCommand::Open)
                sandbox.checkpoint_prompt_open = true;
            else if (controls_mode == ControlsInputMode::Checkpoint &&
                     events.checkpoint_command != CheckpointCommand::None)
            {
                sandbox.checkpoint_prompt_open = false;
                if (events.checkpoint_command == CheckpointCommand::Save ||
                    events.checkpoint_command == CheckpointCommand::Load)
                    HandleMountedCheckpoint(events.checkpoint_command == CheckpointCommand::Save);
            }
        }
        const auto host_input = input_->EndFrame();
        const runtime::InputSnapshot neutral_input;
        const auto& input_snapshot = fixed_capture_step ? neutral_input : host_input;
        if (fixed_capture_step)
        {
            // Drain SDL and close one tracker frame as usual. A live menu
            // edge must never replace a fixed diagnostic frame with a menu.
            // Keep close/quit independent of the neutral simulation input.
            const bool quit = events.quit_requested || host_input.WasPressed(kQuitAction);
            events = {};
            events.quit_requested = quit;
            input_->ClearPointerPosition();
            sdl_input_->RequestControlReset();
        }
        if (!movie_was_active)
        {
            if (auto presentation_error = front_end_gate_failure())
            {
                (void)ContainOpeningMovieAudio();
                jobs_->WaitForIdle();
                log_->Error("presentation", *presentation_error);
                return RunLoopResult{
                    .result = result,
                    .operational_error = std::move(presentation_error),
                    .capture_error = std::nullopt,
                };
            }
        }
        if (capture_session != nullptr)
        {
            const auto captured = capture_session->AppendInput(input_snapshot);
            if (!captured)
            {
                (void)ContainOpeningMovieAudio();
                jobs_->WaitForIdle();
                return RunLoopResult{
                    .result = result,
                    .operational_error = std::nullopt,
                    .capture_error = captured.error(),
                };
            }
        }
        ++result.input_frames;
        if (host_input.rejected_event_count() != 0U)
        {
            log_->Warning("input", "rejected " +
                                       std::to_string(host_input.rejected_event_count()) +
                                       " host events in one frame");
        }
        if (capture_session != nullptr)
        {
            const bool host_quit_requested = events.quit_requested;
            const bool logical_quit_pressed =
                !movie_was_active && input_snapshot.WasPressed(kQuitAction);
            if (host_quit_requested || logical_quit_pressed)
            {
                const auto marked = capture_session->MarkTerminal(
                    host_quit_requested, logical_quit_pressed);
                if (!marked)
                {
                    (void)ContainOpeningMovieAudio();
                    jobs_->WaitForIdle();
                    return RunLoopResult{
                        .result = result,
                        .operational_error = std::nullopt,
                        .capture_error = marked.error(),
                    };
                }
                running = false;
                result.quit_requested = true;
                break;
            }
        }
        else if (events.quit_requested ||
                 (!movie_was_active && input_snapshot.WasPressed(kQuitAction)))
        {
            running = false;
            result.quit_requested = true;
            break;
        }

        // The project reducer can turn a menu Primary edge into a logical quit
        // request. Resolve it while capture still owns an unpaired input frame:
        // AppendElapsed closes that phase, after which MarkTerminal must reject
        // the request. Cache every non-terminal reduction for the normal
        // persistence/state-publication path later in this frame.
        // F1 / accept is normally a front-end action. In the information
        // strip it belongs to the inspector and must not also leave the level.
        const bool inspector_primary = editor_available && !controls_modal &&
            diagnostic_scene_presentation_->sandbox->view_mode == Sandbox3DViewMode::LevelInfo &&
            input_snapshot.WasPressed(kFrontEndPrimaryAction);
        const bool browser_cancel = browser_input && !controls_modal &&
            (input_snapshot.WasPressed(kFrontEndCancelAction) ||
                (inspector_primary && events.level_browser_back_key));
        const bool inspection_accept = browser_input ? browser_cancel : inspector_primary;
        std::optional<FrontEndReduction> project_front_end;
        if (!movie_was_active && !RetailPreviewActive())
        {
            project_front_end = ReduceFrontEnd(front_end_state_,
                ResolveFrontEndInputEdges(front_end_state_.mode,
                    FrontEndInputEdges{
                        .primary_pressed =
                            !inspector_primary && input_snapshot.WasPressed(kFrontEndPrimaryAction),
                        .previous_pressed =
                            input_snapshot.WasPressed(kFrontEndPreviousAction),
                        .next_pressed =
                            input_snapshot.WasPressed(kFrontEndNextAction),
                        .cancel_pressed =
                            !browser_input && input_snapshot.WasPressed(kFrontEndCancelAction),
                    },
                    input_snapshot.WasPressed(kDebugMoveLeftAction),
                    input_snapshot.WasPressed(kDebugMoveRightAction),
                    input_snapshot.WasPressed(kDebugFireAction),
                    input_snapshot.WasPressed(kDebugTargetAction)),
                front_end_startup_model_.visible_profiles,
                CurrentFrontEndCapabilities(), ActiveProfileIsConfirmed(),
                front_end_character_startup_model_.visible_characters,
                ActiveCharacterIsConfirmed());
            if (project_front_end->command.type ==
                FrontEndCommandType::RequestQuit)
            {
                if (capture_session != nullptr)
                {
                    const auto marked =
                        capture_session->MarkTerminal(false, true);
                    if (!marked)
                    {
                        (void)ContainOpeningMovieAudio();
                        jobs_->WaitForIdle();
                        return RunLoopResult{
                            .result = result,
                            .operational_error = std::nullopt,
                            .capture_error = marked.error(),
                        };
                    }
                }
                running = false;
                result.quit_requested = true;
                break;
            }
        }

        const auto current_frame = Clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
            current_frame - previous_frame);
        previous_frame = current_frame;
        if (fixed_capture_step)
        {
            // Keep frame-indexed evidence independent of GPU and disc loading
            // latency. This is run-local and does not alter audio or replay clocks.
            elapsed = frame_scheduler_->Snapshot().config.simulation_step;
        }
        else if (first_elapsed_override)
        {
            elapsed = *first_elapsed_override;
            first_elapsed_override.reset();
        }
        if (capture_session != nullptr)
        {
            const auto captured = capture_session->AppendElapsed(elapsed);
            if (!captured)
            {
                (void)ContainOpeningMovieAudio();
                jobs_->WaitForIdle();
                return RunLoopResult{
                    .result = result,
                    .operational_error = std::nullopt,
                    .capture_error = captured.error(),
                };
            }
        }

        if (telemetry_and_panel_state_ != nullptr &&
            telemetry_and_panel_state_->pc_mp_lobby != nullptr &&
            !events.quit_requested)
        {
            const double lobby_dt = std::clamp(
                std::chrono::duration<double>(elapsed).count(), 0.0, 0.25);
            TickPcMpLobby(lobby_dt);
        }

        const bool diagnostic_play_input_context =
            !movie_was_active &&
            front_end_state_.mode == FrontEndMode::DiagnosticPlay;
        if (movie_was_active)
        {
            const bool primary_pressed = opening_movie_skip_armed_ &&
                (events.keyboard_or_mouse_pressed ||
                    input_snapshot.WasPressed(kFrontEndPrimaryAction) ||
                    input_snapshot.WasPressed(kDebugFireAction));
            bool source_failed = false;
            bool source_completed = false;
            if (!primary_pressed)
            {
                AudioServiceSnapshot movie_audio = audio_->Snapshot();
                const OpeningMovieAudioFault movie_audio_fault =
                    ClassifyOpeningMovieAudioFault(
                        OpeningMovieAudioFaultCountersOf(audio_fault_baseline),
                        OpeningMovieAudioFaultCountersOf(movie_audio));
                if (DisposeOpeningMovieAudioFault(movie_audio_fault, true) ==
                    OpeningMovieAudioFaultDisposition::FailOpen)
                {
                    log_->Warning("opening_movie",
                        OpeningMovieAudioFaultMessage(movie_audio_fault));
                    source_failed = true;
                }
                else if (opening_movie_player_ == nullptr)
                {
                    source_failed = true;
                }
                else
                {
                    std::chrono::nanoseconds presentation_elapsed{0};
                    const OpeningMovieAudioClockResult clock_step =
                        AdvanceOpeningMovieAudioClock(
                            opening_movie_audio_clock_,
                            OpeningMovieAudioClockObservation{
                                .session_generation =
                                    movie_audio.opening_movie_session_generation,
                                .timeline_frames =
                                    movie_audio.opening_movie_timeline_frames,
                            });
                    if (!clock_step)
                    {
                        log_->Warning("opening_movie",
                            OpeningMovieAudioClockErrorMessage(clock_step.error()));
                        source_failed = true;
                    }
                    else
                    {
                        opening_movie_audio_clock_ = clock_step->state;
                        presentation_elapsed = clock_step->presentation_elapsed;
                    }

                    if (!source_failed)
                    {
                        auto movie_update = opening_movie_player_->Advance(presentation_elapsed);
                        if (!movie_update)
                        {
                            log_->Warning("opening_movie",
                                OpeningMoviePlayerErrorMessage(movie_update.error().code));
                            source_failed = true;
                        }
                        else
                        {
                            const bool video_completed = movie_update->status ==
                                OpeningMoviePlayerStatus::Completed;
                            if (movie_update->frame_updated)
                            {
                                if (movie_update->current_frame == nullptr)
                                {
                                    log_->Warning("opening_movie",
                                        "opening movie published an empty frame update");
                                    source_failed = true;
                                }
                                else
                                {
                                    const media::Rgba8VideoFrame& frame =
                                        *movie_update->current_frame;
                                    auto updated = host_->UpdateRgba8Texture(
                                        opening_movie_texture_,
                                        runtime::Rgba8TextureUploadView{
                                            .width = frame.width,
                                            .height = frame.height,
                                            .pixels = frame.pixels,
                                        });
                                    if (!updated)
                                    {
                                        log_->Warning("opening_movie",
                                            "opening movie presentation texture update failed");
                                        source_failed = true;
                                    }
                                }
                            }

                            if (!source_failed && movie_update->current_frame != nullptr &&
                                !opening_movie_player_->audio_finished())
                            {
                                const std::uint64_t available_frames =
                                    audio_->OpeningMovieAvailableFrames();
                                if (available_frames >= kOpeningMovieAudioRefillFrames)
                                {
                                    const std::size_t requested_samples =
                                        static_cast<std::size_t>(
                                            available_frames *
                                            SdlAudioService::kChannelCount);
                                    if (!opening_movie_audio_scratch_.valid() ||
                                        requested_samples >
                                            opening_movie_audio_scratch_.size())
                                    {
                                        log_->Warning("opening_movie",
                                            "opening movie audio scratch buffer is unavailable "
                                            "for refill");
                                        source_failed = true;
                                    }
                                    else
                                    {
                                    const auto output = std::span<std::int16_t>(
                                        opening_movie_audio_scratch_.data(),
                                        opening_movie_audio_scratch_.size())
                                                            .first(requested_samples);
                                    auto decoded =
                                        opening_movie_player_->ReadAudioFrames(output);
                                    if (!decoded)
                                    {
                                        log_->Warning("opening_movie",
                                            OpeningMoviePlayerErrorMessage(
                                                decoded.error().code));
                                        source_failed = true;
                                    }
                                    else if (*decoded > available_frames)
                                    {
                                        log_->Warning("opening_movie",
                                            "opening movie PCM decode exceeded the requested "
                                            "refill");
                                        source_failed = true;
                                    }
                                    else if (*decoded != 0U)
                                    {
                                        const auto samples = output.first(
                                            static_cast<std::size_t>(
                                                *decoded * SdlAudioService::kChannelCount));
                                        const AudioServiceSnapshot before_queue =
                                            audio_->Snapshot();
                                        if (!audio_->QueueOpeningMoviePcm16(samples,
                                                opening_movie_player_->audio_finished()))
                                        {
                                            log_->Warning("opening_movie",
                                                "opening movie audio queue rejected a bounded "
                                                "refill");
                                            source_failed = true;
                                        }
                                        else if (!opening_movie_audio_clock_.started)
                                        {
                                            const AudioServiceSnapshot after_queue =
                                                audio_->Snapshot();
                                            const OpeningMovieAudioClockResult clock_start =
                                                StartOpeningMovieAudioClock(
                                                    opening_movie_audio_clock_,
                                                    OpeningMovieAudioClockStartSignals{
                                                        .video_frame_available =
                                                            movie_update->current_frame != nullptr,
                                                        .pcm_queue_accepted = true,
                                                        .before_queue =
                                                            OpeningMovieAudioClockObservation{
                                                                .session_generation = before_queue
                                                                    .opening_movie_session_generation,
                                                                .timeline_frames = before_queue
                                                                    .opening_movie_timeline_frames,
                                                            },
                                                        .after_queue =
                                                            OpeningMovieAudioClockObservation{
                                                                .session_generation = after_queue
                                                                    .opening_movie_session_generation,
                                                                .timeline_frames = after_queue
                                                                    .opening_movie_timeline_frames,
                                                            },
                                                    });
                                            if (!clock_start)
                                            {
                                                log_->Warning("opening_movie",
                                                    OpeningMovieAudioClockErrorMessage(
                                                        clock_start.error()));
                                                source_failed = true;
                                            }
                                            else
                                            {
                                                opening_movie_audio_clock_ = clock_start->state;
                                            }
                                        }
                                    }
                                    }
                                }
                            }

                            if (!source_failed && video_completed &&
                                opening_movie_player_->audio_finished())
                            {
                                const AudioServiceSnapshot audio = audio_->Snapshot();
                                source_completed = audio.opening_movie_queued_frames == 0U &&
                                    !audio.opening_movie_active;
                            }
                        }
                    }
                }
            }

            const auto elapsed_microseconds =
                std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count();
            const std::uint64_t elapsed_ticks = elapsed_microseconds > 0
                ? static_cast<std::uint64_t>(elapsed_microseconds)
                : 0U;
            const BootSequenceReduction boot = ReduceBootSequence(
                boot_sequence_state_,
                BootSequenceInput{
                    .elapsed_ticks = elapsed_ticks,
                    .primary_pressed = primary_pressed,
                    .source_failed = source_failed,
                    .source_completed = source_completed,
                });
            boot_sequence_state_ = boot.state;
            if (boot.entered_front_end)
            {
                if (boot.completion_cause == BootSequenceCompletionCause::SafetyTimeout)
                {
                    log_->Warning("opening_movie",
                        "opening movie safety timeout reached; entering front end");
                }
                const bool contained = FinishOpeningMovieFrontEndTransition(
                    audio_fault_baseline, boot.completion_cause);
                if (!contained)
                {
                    jobs_->WaitForIdle();
                    constexpr std::string_view error =
                        "opening movie audio containment failed during the front-end transition";
                    log_->Error("opening_movie", error);
                    return RunLoopResult{
                        .result = result,
                        .operational_error = std::string(error),
                        .capture_error = std::nullopt,
                    };
                }
                if (auto presentation_error = front_end_gate_failure())
                {
                    jobs_->WaitForIdle();
                    log_->Error("presentation", *presentation_error);
                    return RunLoopResult{
                        .result = result,
                        .operational_error = std::move(presentation_error),
                        .capture_error = std::nullopt,
                    };
                }
            }
        }
        else if (title_panel_open)
        {
            // Consume the entire modal pump, including the closing edge.
            // Keep the last successfully published title and its clock intact.
        }
        else if (RetailPreviewActive())
        {
            // The explicit decoded-data preview owns input only after a complete
            // frame is published and its navigation marker agrees with it.
            const auto* pointer = events.preview_pointer ? &*events.preview_pointer : nullptr;
            const bool fire_pressed = input_snapshot.WasPressed(kDebugFireAction);
            const bool mouse_press = pointer && pointer->pressed;
            // A miss must consume the mouse's Fire alias. Keyboard/controller
            // Fire still accepts the highlighted button without a pointer.
            const auto retail_edges = ResolveFrontEndInputEdges(
                FrontEndMode::Title,
                FrontEndInputEdges{
                    .primary_pressed =
                        input_snapshot.WasPressed(kFrontEndPrimaryAction),
                    .previous_pressed =
                        input_snapshot.WasPressed(kFrontEndPreviousAction),
                    .next_pressed = input_snapshot.WasPressed(kFrontEndNextAction),
                    .cancel_pressed =
                        input_snapshot.WasPressed(kFrontEndCancelAction),
                },
                input_snapshot.WasPressed(kDebugMoveLeftAction),
                input_snapshot.WasPressed(kDebugMoveRightAction),
                fire_pressed && !mouse_press,
                input_snapshot.WasPressed(kDebugTargetAction));
            frontend::presentation::RetailFrontEndNavInput command{
                .previous = retail_edges.previous_pressed,
                .next = retail_edges.next_pressed,
                .accept = retail_edges.primary_pressed,
                .back = retail_edges.cancel_pressed,
            };
            if (pointer_preview && events.window_focus_lost)
            {
                command = {};
                pointer = nullptr;
            }
            // Explicit screenshot and recorded runs retain frame-indexed
            // sampling. Normal interactive animation follows measured time.
            const bool frame_indexed = screenshot_frame > 0 || capture_session || fixed_capture_step;
            const auto* const menu_pointer = mouse_press && !fire_pressed ? nullptr : pointer;
            const bool handled = local_controls && pc_agents_enabled_ &&
                retail_nav_.screen == content::FrontEndScreenKey::LoadAgent &&
                HandlePcAgentInput(command, menu_pointer);
            const bool options = !handled && UpdateRetailFrontEndPresentation(
                command, menu_pointer,
                frame_indexed ? std::nullopt : std::optional{elapsed});
            if (options && title_controls && !events.window_focus_lost)
            {
                InputPumpResult open_panel{};
                open_panel.controls_command = ControlsCommand::Open;
                HandlePcControls(open_panel);
            }
        }
        else
        {
            if (!project_front_end)
            {
                jobs_->WaitForIdle();
                constexpr std::string_view error =
                    "project front-end reduction was not resolved";
                log_->Error("frontend", error);
                return RunLoopResult{
                    .result = result,
                    .operational_error = std::string(error),
                    .capture_error = std::nullopt,
                };
            }
            const FrontEndReduction& front_end = *project_front_end;
            // The command is applied, and therefore persisted, before its state
            // is published. A failed command leaves the prior front-end state and
            // the prior activation in place.
            auto applied = ApplyFrontEndCommand(front_end.command);
            if (!applied)
            {
                jobs_->WaitForIdle();
                log_->Error("profiles", applied.error());
                return RunLoopResult{
                    .result = result,
                    .operational_error = std::move(applied.error()),
                    .capture_error = std::nullopt,
                };
            }
            front_end_state_ = front_end.state;
            ConsumeProjectDiagnosticLaunchIfInactive();
        }
        const bool diagnostic_mission_aborted_now =
            diagnostic_play_input_context &&
            diagnostic_mission_lifecycle_state_.status ==
                gameplay::DiagnosticMissionStatus::Active &&
            front_end_state_.mode != FrontEndMode::DiagnosticPlay;
        const bool simulation_allowed =
            !controls_modal && !movie_was_active && FrontEndAllowsSimulation(front_end_state_,
                                     CurrentFrontEndCapabilities(), ActiveProfileIsConfirmed(),
                                     ActiveCharacterIsConfirmed());
        debug_target_held_ = simulation_allowed && diagnostic_play_input_context &&
            input_snapshot.IsHeld(kDebugTargetAction);
        debug_fire_pressed_ = simulation_allowed && diagnostic_play_input_context &&
            input_snapshot.WasPressed(kDebugFireAction);
        std::optional<gameplay::DiagnosticAimPointQ16> diagnostic_aim_pointer;
        if (const auto pointer = input_snapshot.pointer_position())
        {
            diagnostic_aim_pointer = gameplay::DiagnosticAimPointQ16{
                .x = pointer->x,
                .y = pointer->y,
            };
        }
        const auto target_fire_step = gameplay::AdvanceDiagnosticTargetFire(
            gameplay::kProjectDiagnosticAimTarget,
            diagnostic_target_fire_state_,
            gameplay::DiagnosticTargetFireInput{
                .pointer = diagnostic_aim_pointer,
                .enabled = diagnostic_proximity_trigger_state_.objective_complete &&
                    simulation_allowed && diagnostic_play_input_context,
                .target_held = debug_target_held_,
                .fire_pressed = debug_fire_pressed_,
            });
        if (!target_fire_step)
        {
            (void)ContainOpeningMovieAudio();
            jobs_->WaitForIdle();
            constexpr std::string_view error =
                "diagnostic target/fire evaluation failed";
            log_->Error("simulation", error);
            return RunLoopResult{
                .result = result,
                .operational_error = std::string(error),
                .capture_error = std::nullopt,
            };
        }
        const std::chrono::nanoseconds effective_elapsed = simulation_allowed
            ? elapsed
            : std::chrono::nanoseconds::zero();
        const runtime::FramePlan plan = frame_scheduler_->BeginFrame(effective_elapsed);
        if (plan.simulation_steps >
            std::numeric_limits<std::uint64_t>::max() - result.planned_simulation_steps)
        {
            (void)ContainOpeningMovieAudio();
            jobs_->WaitForIdle();
            constexpr std::string_view error = "run-local simulation step counter exhausted";
            log_->Error("simulation", error);
            return RunLoopResult{
                .result = result,
                .operational_error = std::string(error),
                .capture_error = std::nullopt,
            };
        }
        result.planned_simulation_steps += plan.simulation_steps;
        if (plan.clamped_delta)
        {
            ++result.clamped_frame_count;
            if (result.clamped_frame_count == 1U)
                log_->Warning("frame", "wall-time delta reached the configured clamp");
        }
        if (plan.dropped_time)
        {
            ++result.dropped_time_frame_count;
            if (result.dropped_time_frame_count == 1U)
                log_->Warning(
                    "frame", "fixed-step backlog exceeded the configured frame budget");
        }

        simulation::SimulationStepInput simulation_input{};
        const bool sandbox_play_active =
            !movie_was_active && sandbox_3d_active() &&
            simulation_allowed && diagnostic_play_input_context &&
            front_end_state_.mode == FrontEndMode::DiagnosticPlay;
        if (!sandbox_play_active)
        {
            pending_sandbox_mouse_dx = 0.0F;
            pending_sandbox_mouse_dy = 0.0F;
            if (sandbox_3d_active())
                diagnostic_scene_presentation_->sandbox->pending_presses = {};
            if (diagnostic_scene_presentation_ &&
                diagnostic_scene_presentation_->sandbox &&
                diagnostic_scene_presentation_->sandbox->mouse_look_captured)
            {
                diagnostic_scene_presentation_->sandbox->mouse_look_captured = false;
                diagnostic_scene_presentation_->sandbox->smoothed_mouse_dx = 0.0F;
                diagnostic_scene_presentation_->sandbox->smoothed_mouse_dy = 0.0F;
                if (host_ != nullptr)
                    host_->SetRelativeMouseMode(false);
            }
            else if (host_ != nullptr && host_->RelativeMouseMode())
            {
                host_->SetRelativeMouseMode(false);
            }
        }
        if (sandbox_3d_active() &&
            (!sandbox_play_active || events.window_focus_lost || controls_modal))
        {
            diagnostic_scene_presentation_->sandbox->ResetInputToggleLatches();
        }
        Sandbox3DInput sandbox_frame_input{};
        bool fire_pressed = false;
        if (sandbox_play_active)
        {
            if (diagnostic_scene_presentation_ &&
                diagnostic_scene_presentation_->sandbox)
            {
                Sandbox3DState& sb = *diagnostic_scene_presentation_->sandbox;
                if (sb.mouse_look_captured && host_ != nullptr && !host_->RelativeMouseMode())
                    host_->SetRelativeMouseMode(true);
                // Drag follows the logical target action, including remapped mouse buttons.
                const bool target_drag = input_snapshot.IsHeld(kDebugTargetAction);
                bool suppress_mouse_deltas = false;
                if (events.window_focus_lost || sb.level_details_open ||
                    input_snapshot.WasPressed(kFrontEndCancelAction))
                {
                    sb.smoothed_mouse_dx = 0.0F;
                    sb.smoothed_mouse_dy = 0.0F;
                    if (sb.mouse_look_captured ||
                        (host_ != nullptr && host_->RelativeMouseMode()))
                    {
                        sb.mouse_look_captured = false;
                        if (host_ != nullptr)
                            host_->SetRelativeMouseMode(false);
                    }
                    pending_sandbox_mouse_dx = 0.0F;
                    pending_sandbox_mouse_dy = 0.0F;
                    suppress_mouse_deltas = true;
                }
                else if (input_snapshot.WasPressed(kSandboxMouseLookToggleAction))
                {
                    const bool was_captured = sb.mouse_look_captured;
                    sb.mouse_look_captured = !was_captured;
                    if (!was_captured)
                    {
                        // Suppress pre-toggle uncaptured cursor deltas on the engage frame.
                        pending_sandbox_mouse_dx = 0.0F;
                        pending_sandbox_mouse_dy = 0.0F;
                        suppress_mouse_deltas = true;
                    }
                    else
                    {
                        sb.smoothed_mouse_dx = 0.0F;
                        sb.smoothed_mouse_dy = 0.0F;
                        if (!target_drag)
                        {
                            pending_sandbox_mouse_dx = 0.0F;
                            pending_sandbox_mouse_dy = 0.0F;
                        }
                    }
                    if (host_ != nullptr)
                        host_->SetRelativeMouseMode(sb.mouse_look_captured);
                }
                if (!suppress_mouse_deltas &&
                    (sb.mouse_look_captured || target_drag))
                {
                    if (std::isfinite(events.mouse_delta_x))
                    {
                        pending_sandbox_mouse_dx = std::clamp(
                            pending_sandbox_mouse_dx + events.mouse_delta_x,
                            -500.0F, 500.0F);
                    }
                    if (std::isfinite(events.mouse_delta_y))
                    {
                        pending_sandbox_mouse_dy = std::clamp(
                            pending_sandbox_mouse_dy + events.mouse_delta_y,
                            -500.0F, 500.0F);
                    }
                }
                else
                {
                    pending_sandbox_mouse_dx = 0.0F;
                    pending_sandbox_mouse_dy = 0.0F;
                }
            }
            constexpr float kSandboxLookRateRadiansPerStep = 0.045F;
            sandbox_frame_input.move_forward =
                (input_snapshot.IsHeld(kDebugMoveForwardAction) ? 1.0F : 0.0F) -
                (input_snapshot.IsHeld(kDebugMoveBackwardAction) ? 1.0F : 0.0F);
            sandbox_frame_input.move_strafe =
                (input_snapshot.IsHeld(kDebugMoveRightAction) ? 1.0F : 0.0F) -
                (input_snapshot.IsHeld(kDebugMoveLeftAction) ? 1.0F : 0.0F);
            sandbox_frame_input.camera_vertical =
                (input_snapshot.IsHeld(kSandboxCameraUpAction) ? 1.0F : 0.0F) -
                (input_snapshot.IsHeld(kSandboxCameraDownAction) ? 1.0F : 0.0F);
            sandbox_frame_input.yaw_delta =
                ((input_snapshot.IsHeld(kSandboxYawRightAction) ? 1.0F : 0.0F) -
                    (input_snapshot.IsHeld(kSandboxYawLeftAction) ? 1.0F : 0.0F)) *
                kSandboxLookRateRadiansPerStep;
            sandbox_frame_input.pitch_delta =
                ((input_snapshot.IsHeld(kSandboxPitchUpAction) ? 1.0F : 0.0F) -
                    (input_snapshot.IsHeld(kSandboxPitchDownAction) ? 1.0F : 0.0F)) *
                kSandboxLookRateRadiansPerStep;
            // Prefer digital movement as a pair so stick drift cannot steer a
            // keyboard walk. Look axes are independent of movement and mouse.
            if (sandbox_frame_input.move_forward == 0.0F && sandbox_frame_input.move_strafe == 0.0F)
            {
                sandbox_frame_input.move_forward = events.move_y;
                sandbox_frame_input.move_strafe = events.move_x;
            }
            if (sandbox_frame_input.yaw_delta == 0.0F)
                sandbox_frame_input.yaw_delta = events.look_x * kSandboxLookRateRadiansPerStep;
            if (sandbox_frame_input.pitch_delta == 0.0F)
                sandbox_frame_input.pitch_delta = events.look_y * kSandboxLookRateRadiansPerStep;
            sandbox_frame_input.fire_held = input_snapshot.IsHeld(kDebugFireAction);
            sandbox_frame_input.toggle_camera_mode =
                input_snapshot.WasPressed(kSandboxToggleCameraAction);
            sandbox_frame_input.reload_pressed =
                input_snapshot.WasPressed(kSandboxReloadAction);
            sandbox_frame_input.sprint_held =
                input_snapshot.IsHeld(kSandboxSprintAction);
            sandbox_frame_input.crouch_held =
                input_snapshot.IsHeld(kSandboxCrouchAction);
            sandbox_frame_input.aim_held =
                input_snapshot.IsHeld(kSandboxAimAction) ||
                input_snapshot.IsHeld(kDebugTargetAction);
            if (diagnostic_scene_presentation_ &&
                diagnostic_scene_presentation_->sandbox)
            {
                Sandbox3DState& sb = *diagnostic_scene_presentation_->sandbox;
                if (events.window_focus_lost || sb.level_details_open ||
                    sandbox_frame_input.toggle_camera_mode ||
                    sb.view_mode != Sandbox3DViewMode::Diagnostics)
                {
                    sb.ResetInputToggleLatches();
                }
                else
                {
                    sandbox_frame_input.sprint_held = ApplyAccessibilityToggleLatch(
                        accessibility_settings_.toggle_sprint,
                        sandbox_frame_input.sprint_held,
                        sb.sprint_button_was_held, sb.sprint_toggle_latched);
                    sandbox_frame_input.crouch_held = ApplyAccessibilityToggleLatch(
                        accessibility_settings_.toggle_crouch,
                        sandbox_frame_input.crouch_held,
                        sb.crouch_button_was_held, sb.crouch_toggle_latched);
                    sandbox_frame_input.aim_held = ApplyAccessibilityToggleLatch(
                        accessibility_settings_.toggle_aim,
                        sandbox_frame_input.aim_held,
                        sb.aim_button_was_held, sb.aim_toggle_latched);
                }
            }
            sandbox_frame_input.mouse_delta_x = pending_sandbox_mouse_dx;
            sandbox_frame_input.mouse_delta_y = pending_sandbox_mouse_dy;
            if (plan.simulation_steps > 0U)
            {
                pending_sandbox_mouse_dx = 0.0F;
                pending_sandbox_mouse_dy = 0.0F;
            }
            if (input_snapshot.WasPressed(kSandboxSelectPrimaryAction))
                sandbox_frame_input.select_slot = gameplay::LoadoutSlot::Primary;
            else if (input_snapshot.WasPressed(kSandboxSelectSidearmAction))
                sandbox_frame_input.select_slot = gameplay::LoadoutSlot::Sidearm;
            if (input_snapshot.WasPressed(kSandboxReloadCookedPackageAction) &&
                cooked_sandbox_path_.has_value())
            {
                auto reloaded_pkg = ReloadCookedSandboxPackage();
                if (!reloaded_pkg && log_ != nullptr)
                {
                    log_->Warning("sandbox_3d",
                        "cooked sandbox package F5 reload failed; preserving live scene");
                }
            }
            bool changed_view = false;
            if (editor_available && input_snapshot.WasPressed(kSandboxCycleViewAction))
            {
                auto& sb = *diagnostic_scene_presentation_->sandbox;
                if (sb.HasMountedGeometry())
                {
                    changed_view = true;
                    sb.ResetInputToggleLatches();
                    switch (sb.view_mode)
                    {
                    case Sandbox3DViewMode::Diagnostics:
                        sb.bookmark_seconds = 0.0F;
                        sb.level_preview_seconds = 0.0F;
                        sb.inspection_pose = sb.free_fly_pose;
                        if (sb.camera_mode == Sandbox3DCameraMode::ThirdPersonFollow)
                        {
                            const auto rig = ComputeClippedSandboxFollowRig(sb);
                            sb.inspection_pose = SeedFreeFlyPoseFromLookAt(rig.eye, rig.target);
                        }
                        sb.view_mode = Sandbox3DViewMode::LevelInfo;
                        break;
                    case Sandbox3DViewMode::LevelInfo:
                        HideLevelDetails(sb);
                        sb.view_mode = Sandbox3DViewMode::Scenery;
                        break;
                    case Sandbox3DViewMode::Scenery:
                        sb.view_mode = Sandbox3DViewMode::Diagnostics;
                        // Held inputs from the inspection camera must not fire
                        // weapons or steer the player when play resumes.
                        sdl_input_->RequestControlReset();
                        break;
                    }
                    sb.smoothed_mouse_dx = sb.smoothed_mouse_dy = 0.0F;
                    pending_sandbox_mouse_dx = pending_sandbox_mouse_dy = 0.0F;
                    sandbox_frame_input = {};
                }
            }
            if (inspection_accept && !changed_view)
            {
                auto& sb = *diagnostic_scene_presentation_->sandbox;
                if (sb.view_mode == Sandbox3DViewMode::LevelInfo)
                {
                    if (sb.level_details_open)
                        HideLevelDetails(sb);
                    else
                    {
                        sb.level_details_open = true;
                        if (sb.mouse_look_captured && host_)
                        {
                            sb.mouse_look_captured = false;
                            host_->SetRelativeMouseMode(false);
                        }
                    }
                    sb.smoothed_mouse_dx = sb.smoothed_mouse_dy = 0.0F;
                    pending_sandbox_mouse_dx = pending_sandbox_mouse_dy = 0.0F;
                    sandbox_frame_input = {};
                    sdl_input_->RequestControlReset();
                }
            }
            const bool inspecting = diagnostic_scene_presentation_->sandbox->view_mode !=
                Sandbox3DViewMode::Diagnostics;
            const bool save_view = input_snapshot.WasPressed(kSandboxCaptureCheckpointAction);
            const bool load_view = input_snapshot.WasPressed(kSandboxRestoreCheckpointAction);
            if (inspecting && editor_available && !changed_view && !controls_modal &&
                !events.window_focus_lost && !inspection_accept && save_view != load_view &&
                !input_snapshot.WasPressed(kSandboxNextLevelAction) &&
                !input_snapshot.WasPressed(kSandboxPrevLevelAction) &&
                !input_snapshot.WasPressed(kSandboxBriefingDeployAction))
            {
                auto& sb = *diagnostic_scene_presentation_->sandbox;
                if (sb.view_mode == Sandbox3DViewMode::LevelInfo &&
                    !sb.level_details_open && sb.HasMountedGeometry())
                {
                    HandleInspectionBookmark(sb, save_view);
                    // Save the view the user saw, or publish the restored view
                    // before held inputs and pending mouse movement can move it.
                    sb.smoothed_mouse_dx = sb.smoothed_mouse_dy = 0.0F;
                    pending_sandbox_mouse_dx = pending_sandbox_mouse_dy = 0.0F;
                    sandbox_frame_input = {};
                }
            }
            const bool mounted_checkpoint = !inspecting && !changed_view && editor_available &&
                native_persistence_ && diagnostic_scene_presentation_->sandbox->HasMountedGeometry();
            if (mounted_checkpoint && !controls_modal && !events.window_focus_lost &&
                save_view != load_view && !input_snapshot.WasPressed(kSandboxNextLevelAction) &&
                !input_snapshot.WasPressed(kSandboxPrevLevelAction) &&
                !input_snapshot.WasPressed(kSandboxBriefingDeployAction))
            {
                HandleMountedCheckpoint(save_view);
                if (load_view)
                {
                    sandbox_frame_input = {};
                    pending_sandbox_mouse_dx = pending_sandbox_mouse_dy = 0.0F;
                    sdl_input_->RequestControlReset();
                }
            }
            if (!mounted_checkpoint && !inspecting && !changed_view && save_view)
            {
                auto captured_chk = CaptureSandbox3DCheckpoint();
                if (!captured_chk && log_ != nullptr)
                {
                    log_->Warning("sandbox_3d",
                        "3D sandbox F6 checkpoint capture failed");
                }
            }
            if (!mounted_checkpoint && !inspecting && !changed_view && load_view)
            {
                auto restored_chk = RestoreSandbox3DCheckpoint();
                if (!restored_chk && log_ != nullptr)
                {
                    log_->Warning("sandbox_3d",
                        "3D sandbox F7 checkpoint restore failed; preserving live state");
                }
            }
            if (input_snapshot.WasPressed(kSandboxNextLevelAction))
            {
                auto switched_lvl = CycleSandbox3DLevel(1);
                pending_sandbox_mouse_dx = 0.0F;
                pending_sandbox_mouse_dy = 0.0F;
                sandbox_frame_input.mouse_delta_x = 0.0F;
                sandbox_frame_input.mouse_delta_y = 0.0F;
                if (!switched_lvl && log_ != nullptr)
                {
                    log_->Warning("sandbox_3d",
                        "3D sandbox F8 next-level switch failed; preserving live level");
                }
            }
            else if (input_snapshot.WasPressed(kSandboxPrevLevelAction))
            {
                auto switched_lvl = CycleSandbox3DLevel(-1);
                pending_sandbox_mouse_dx = 0.0F;
                pending_sandbox_mouse_dy = 0.0F;
                sandbox_frame_input.mouse_delta_x = 0.0F;
                sandbox_frame_input.mouse_delta_y = 0.0F;
                if (!switched_lvl && log_ != nullptr)
                {
                    log_->Warning("sandbox_3d",
                        "3D sandbox F9 previous-level switch failed; preserving live level");
                }
            }
            const bool changing_level = input_snapshot.WasPressed(kSandboxNextLevelAction) ||
                input_snapshot.WasPressed(kSandboxPrevLevelAction);
            const bool browser_ready = editor_available && !controls_modal && !inspection_accept &&
                !events.window_focus_lost && !changed_view && !changing_level;
            const bool pad_browse = browser_ready &&
                diagnostic_scene_presentation_->sandbox->HasMountedGeometry() &&
                diagnostic_scene_presentation_->sandbox->view_mode != Sandbox3DViewMode::Scenery;
            const bool previous_level = (!browser_input || browser_ready) &&
                (input_snapshot.WasPressed(kSandboxBriefingPrevAction) ||
                    (pad_browse && input_snapshot.WasPressed(kSandboxPadPreviousLevelAction)));
            const bool next_level = (!browser_input || browser_ready) &&
                (input_snapshot.WasPressed(kSandboxBriefingNextAction) ||
                    (pad_browse && input_snapshot.WasPressed(kSandboxPadNextLevelAction)));
            if (previous_level)
            {
                SelectPreviousBriefingScene();
                if (log_ != nullptr)
                {
                    log_->Info("briefing",
                        briefing_room_session().FormatSelectedSceneHudLine());
                }
            }
            else if (next_level)
            {
                SelectNextBriefingScene();
                if (log_ != nullptr)
                {
                    log_->Info("briefing",
                        briefing_room_session().FormatSelectedSceneHudLine());
                }
            }
            if ((previous_level || next_level) && browser_ready)
            {
                auto& sb = *diagnostic_scene_presentation_->sandbox;
                if (sb.HasMountedGeometry() && !briefing_room_session().scenes().empty())
                {
                    sb.level_deploy_failed = false;
                    if (sb.view_mode == Sandbox3DViewMode::LevelInfo)
                    {
                        if (!sb.level_browser_open)
                        {
                            const auto rows = std::min(briefing_room_session().scenes().size(),
                                sb.level_bookmarks.size());
                            for (std::size_t row = 0; row < rows; ++row)
                                static_cast<void>(ReadBrowserView(sb, row));
                        }
                        sb.level_details_open = true;
                        sb.level_browser_open = true;
                        sb.level_browser_dirty = true;
                        sb.level_view_requested = false;
                        sb.bookmark_seconds = 0.0F;
                        if (sb.mouse_look_captured && host_)
                        {
                            sb.mouse_look_captured = false;
                            host_->SetRelativeMouseMode(false);
                        }
                        sb.smoothed_mouse_dx = sb.smoothed_mouse_dy = 0.0F;
                        pending_sandbox_mouse_dx = pending_sandbox_mouse_dy = 0.0F;
                        sandbox_frame_input = {};
                    }
                    else if (sb.view_mode == Sandbox3DViewMode::Diagnostics)
                        sb.level_preview_seconds = 4.0F;
                }
            }
            bool deploy_level = input_snapshot.WasPressed(kSandboxBriefingDeployAction) &&
                (!browser_input || browser_ready);
            // The details page borrows the browser's pointer and physical
            // West edge only while it was already open at the start of this
            // pump. A simultaneous navigation command always wins.
            if (details_input && browser_ready && !previous_level && !next_level &&
                !deploy_level && !events.quit_requested && !save_view && !load_view &&
                !input_snapshot.WasPressed(kToggleTelemetryHudAction))
            {
                auto& sb = *diagnostic_scene_presentation_->sandbox;
                const bool left = input_snapshot.WasPressed(kDebugMoveLeftAction);
                const bool right = input_snapshot.WasPressed(kDebugMoveRightAction);
                LevelAudioAction action = LevelAudioAction::None;
                if (left != right)
                    action = left ? LevelAudioAction::Previous : LevelAudioAction::Next;
                else if (!left && (input_snapshot.WasPressed(kSandboxReloadCookedPackageAction) ||
                             events.level_browser_view_pressed))
                    action = LevelAudioAction::Play;
                else if (!left && events.preview_pointer && events.preview_pointer->pressed &&
                         input_snapshot.WasPressed(kDebugFireAction))
                {
                    if (const auto point = MapPanelPointer(
                            *events.preview_pointer, kScreenshotWidth, kScreenshotHeight))
                        action = LevelAudioHit(point->x, point->y);
                }
                if (sb.audio_preview.Handle(action,
                        sb.realtime_audio_attached ? sb.realtime_audio_stream.get() : nullptr,
                        [&](const std::size_t ordinal, const runtime::AudioClipHandle prior) {
                            return LoadLevelAudioPreviewClip(sb, ordinal, prior);
                        }))
                {
                    ++sb.realtime_audio_enqueued;
                    sb.audio_caption_badge = "SFX:CLIP";
                    sb.audio_caption_seconds = 1.5F;
                }
            }
            std::optional<runtime::FreeFlyPose> selected_view;
            if (browser_input && browser_ready && !previous_level && !next_level)
            {
                deploy_level |= inspector_primary;
                auto& sb = *diagnostic_scene_presentation_->sandbox;
                auto& session = telemetry_and_panel_state_->briefing_room_session;
                bool open_view = !deploy_level && !save_view &&
                    (load_view || events.level_browser_view_pressed);
                if (!deploy_level && !open_view && events.preview_pointer &&
                    (!events.preview_pointer->pressed || input_snapshot.WasPressed(kDebugFireAction)))
                {
                    const auto point = MapPanelPointer(
                        *events.preview_pointer, kScreenshotWidth, kScreenshotHeight);
                    const auto row = point ? LevelBrowserRowAt(session, point->x, point->y)
                                           : std::nullopt;
                    const auto prior_row = session.selected_index();
                    if (row && session.SelectScene(*row))
                    {
                        if (*row != prior_row)
                        {
                            sb.level_browser_dirty = true;
                            sb.level_deploy_failed = false;
                            sb.level_view_requested = false;
                        }
                        if (events.preview_pointer->pressed)
                        {
                            open_view = session.CanDeploySelectedScene() &&
                                sb.level_bookmarks[*row] == BrowserBookmark::Saved &&
                                LevelBrowserViewHit(*row, point->x, point->y);
                            deploy_level = !open_view;
                        }
                    }
                }
                if (open_view)
                {
                    sb.level_view_requested = true;
                    sb.level_browser_dirty = true;
                    sb.level_deploy_failed = false;
                    if (session.CanDeploySelectedScene())
                        selected_view = ReadBrowserView(sb, session.selected_index());
                    // A stale badge, absent view or unsupported record leaves the
                    // browser and its paused scene untouched. Never fall back to
                    // a normal level load for a request to open a saved view.
                    deploy_level = selected_view.has_value();
                }
            }
            if (deploy_level)
            {
                auto deployed_briefing = DeployBriefingTarget(selected_view.has_value());
                // A successful deployment may have replaced the whole scene.
                auto& current = *diagnostic_scene_presentation_->sandbox;
                if (browser_input && deployed_briefing)
                {
                    sandbox_frame_input = {};
                    sdl_input_->RequestControlReset();
                    if (selected_view)
                    {
                        current.inspection_pose = *selected_view;
                        current.smoothed_mouse_dx = current.smoothed_mouse_dy = 0.0F;
                        current.bookmark_status = "VIEW LOADED";
                        current.bookmark_seconds = 2.0F;
                    }
                }
                if (current.level_browser_open)
                {
                    if (deployed_briefing)
                        HideLevelDetails(current);
                    else
                    {
                        current.level_deploy_failed = true;
                        current.level_browser_dirty = true;
                    }
                }
                else if (editor_available && current.HasMountedGeometry())
                {
                    current.level_deploy_failed = !deployed_briefing;
                    current.level_preview_seconds = deployed_briefing ? 0.0F : 4.0F;
                }
                pending_sandbox_mouse_dx = 0.0F;
                pending_sandbox_mouse_dy = 0.0F;
                sandbox_frame_input.mouse_delta_x = 0.0F;
                sandbox_frame_input.mouse_delta_y = 0.0F;
                if (!deployed_briefing && log_ != nullptr)
                {
                    log_->Warning("sandbox_3d",
                        "3D sandbox F4 briefing deploy failed; preserving live level");
                }
            }
            if (input_snapshot.WasPressed(kToggleTelemetryHudAction))
            {
                auto& sb = *diagnostic_scene_presentation_->sandbox;
                if (!inspecting)
                    static_cast<void>(ToggleTelemetryHud());
                else if (sb.level_details_open && !sb.level_browser_open && !inspection_accept)
                {
                    const bool select_common = !sb.common_models_selected;
                    HideLevelDetails(sb);
                    sb.common_models_selected = select_common;
                    sb.level_details_open = true;
                }
            }
            // The renderer may pump several input frames before the next
            // simulation tick. Keep one edge per action, even across a release.
            // Resolve the active presentation after any transactional switch.
            auto& pending = diagnostic_scene_presentation_->sandbox->pending_presses;
            if (inspecting || changed_view || events.window_focus_lost || sandbox_frame_input.toggle_camera_mode ||
                input_snapshot.WasPressed(kSandboxRestoreCheckpointAction) ||
                input_snapshot.WasPressed(kSandboxReloadCookedPackageAction) ||
                input_snapshot.WasPressed(kSandboxNextLevelAction) ||
                input_snapshot.WasPressed(kSandboxPrevLevelAction) ||
                input_snapshot.WasPressed(kSandboxBriefingDeployAction))
            {
                pending = {};
            }
            else
            {
                pending.jump |= input_snapshot.WasPressed(kSandboxJumpAction);
                pending.cover |= input_snapshot.WasPressed(kSandboxToggleCoverAction);
                pending.throw_item |= input_snapshot.WasPressed(kSandboxThrowProjectileAction);
                pending.fire |= input_snapshot.WasPressed(kDebugFireAction);
            }
            if (plan.simulation_steps != 0U)
            {
                sandbox_frame_input.jump_pressed = pending.jump;
                sandbox_frame_input.toggle_cover_pressed = pending.cover;
                sandbox_frame_input.throw_pressed = pending.throw_item;
                fire_pressed = pending.fire;
                pending = {};
            }
            if (!inspecting && plan.simulation_steps == 0U)
            {
                if (sandbox_frame_input.toggle_camera_mode)
                {
                    auto toggled = ToggleSandbox3DCameraMode();
                    if (!toggled && log_ != nullptr)
                    {
                        log_->Warning("sandbox_3d",
                            "3D sandbox camera mode toggle failed; keeping active camera");
                    }
                    sandbox_frame_input.toggle_camera_mode = false;
                }
                if (sandbox_frame_input.select_slot &&
                    diagnostic_scene_presentation_ &&
                    diagnostic_scene_presentation_->sandbox)
                {
                    Sandbox3DState& sb = *diagnostic_scene_presentation_->sandbox;
                    if (auto selected = gameplay::SelectActiveSlot(
                            sb.loadout, *sandbox_frame_input.select_slot))
                    {
                        sb.loadout = *selected;
                    }
                    sandbox_frame_input.select_slot.reset();
                }
                if (sandbox_frame_input.reload_pressed &&
                    diagnostic_scene_presentation_ &&
                    diagnostic_scene_presentation_->sandbox)
                {
                    Sandbox3DState& sb = *diagnostic_scene_presentation_->sandbox;
                    if (auto reloaded = gameplay::ReloadActiveWeapon(sb.loadout))
                    {
                        sb.loadout = reloaded->loadout;
                        ++sb.reload_count;
                        if (sb.realtime_audio_stream && !sb.rt_reload_cue_clip.IsNull())
                        {
                            if (sb.realtime_audio_stream->TryEnqueuePlay(
                                    sb.rt_reload_cue_clip,
                                    runtime::AudioPlayParams{.gain = 0.7F, .pan = 0.0F}))
                            {
                                ++sb.realtime_audio_enqueued;
                            }
                        }
                    }
                    sandbox_frame_input.reload_pressed = false;
                }
            }
        }
        else if (simulation_allowed && diagnostic_play_input_context)
        {
            const auto planned_translation = gameplay::PlanDebugLocomotionStep(
                gameplay::DigitalMoveCommand{
                    .lateral = static_cast<std::int8_t>(
                        (input_snapshot.IsHeld(kDebugMoveRightAction) ? 1 : 0) -
                        (input_snapshot.IsHeld(kDebugMoveLeftAction) ? 1 : 0)),
                    .longitudinal = static_cast<std::int8_t>(
                        (input_snapshot.IsHeld(kDebugMoveForwardAction) ? 1 : 0) -
                        (input_snapshot.IsHeld(kDebugMoveBackwardAction) ? 1 : 0)),
                });
            if (!planned_translation)
            {
                (void)ContainOpeningMovieAudio();
                jobs_->WaitForIdle();
                constexpr std::string_view error = "debug locomotion planning failed";
                log_->Error("simulation", error);
                return RunLoopResult{
                    .result = result,
                    .operational_error = std::string(error),
                    .capture_error = std::nullopt,
                };
            }
            simulation_input.translation = simulation::EntityTranslation{
                .entity = debug_locomotion_entity_,
                .delta = *planned_translation,
            };
        }

        const float sandbox_step_dt = std::chrono::duration<float>(
            frame_scheduler_->Snapshot().config.simulation_step).count();
        gameplay::DiagnosticProximityTriggerState next_proximity_trigger_state =
            diagnostic_proximity_trigger_state_;
        for (std::uint32_t step = 0; step < plan.simulation_steps; ++step)
        {
            if (simulation_->AdvanceOneStep(simulation_input) !=
                simulation::SimulationStepResult::Advanced)
            {
                (void)ContainOpeningMovieAudio();
                jobs_->WaitForIdle();
                constexpr std::string_view error =
                    "simulation world representation exhausted";
                log_->Error("simulation", error);
                return RunLoopResult{
                    .result = result,
                    .operational_error = std::string(error),
                    .capture_error = std::nullopt,
                };
            }
            ++result.executed_simulation_steps;
            if (sandbox_play_active)
            {
                Sandbox3DInput step_input = sandbox_frame_input;
                step_input.fire_held = step_input.fire_held || (step == 0U && fire_pressed);
                step_input.toggle_camera_mode =
                    (step == 0U) && sandbox_frame_input.toggle_camera_mode;
                // The follow rig and free camera use opposite yaw conventions.
                // Map screen-right after accounting for this step's Tab edge.
                const auto& scene = *diagnostic_scene_presentation_->sandbox;
                const bool was_following = scene.camera_mode == Sandbox3DCameraMode::ThirdPersonFollow;
                const bool follow = scene.view_mode == Sandbox3DViewMode::Diagnostics &&
                    (was_following != step_input.toggle_camera_mode);
                const float turn_sign = follow ? -scene.ViewRightSign() : scene.ViewRightSign();
                step_input.move_strafe *= turn_sign;
                step_input.yaw_delta *= turn_sign;
                step_input.reload_pressed =
                    (step == 0U) && sandbox_frame_input.reload_pressed;
                step_input.throw_pressed =
                    (step == 0U) && sandbox_frame_input.throw_pressed;
                step_input.toggle_cover_pressed =
                    (step == 0U) && sandbox_frame_input.toggle_cover_pressed;
                step_input.jump_pressed =
                    (step == 0U) && sandbox_frame_input.jump_pressed;
                step_input.mouse_delta_x =
                    (step == 0U) ? sandbox_frame_input.mouse_delta_x : 0.0F;
                step_input.mouse_delta_y =
                    (step == 0U) ? sandbox_frame_input.mouse_delta_y : 0.0F;
                step_input.toggle_mouse_look_capture = false;
                step_input.release_mouse_look_capture = false;
                if (step != 0U)
                    step_input.select_slot.reset();
                auto stepped_sandbox =
                    StepSandbox3DSimulationOnly(step_input, sandbox_step_dt);
                if (!stepped_sandbox)
                {
                    (void)ContainOpeningMovieAudio();
                    jobs_->WaitForIdle();
                    log_->Error("sandbox_3d", stepped_sandbox.error());
                    return RunLoopResult{
                        .result = result,
                        .operational_error = std::move(stepped_sandbox.error()),
                        .capture_error = std::nullopt,
                    };
                }
            }
            else if (simulation_allowed)
            {
                const std::optional<simulation::Position3> moved_position =
                    simulation_->PositionOf(debug_locomotion_entity_);
                if (!moved_position)
                {
                    (void)ContainOpeningMovieAudio();
                    jobs_->WaitForIdle();
                    constexpr std::string_view error =
                        "diagnostic actor position is unavailable";
                    log_->Error("simulation", error);
                    return RunLoopResult{
                        .result = result,
                        .operational_error = std::string(error),
                        .capture_error = std::nullopt,
                    };
                }
                const auto trigger_step =
                    gameplay::AdvanceDiagnosticProximityTrigger(
                        gameplay::kProjectDiagnosticObjectiveVolume,
                        next_proximity_trigger_state, *moved_position);
                if (!trigger_step)
                {
                    (void)ContainOpeningMovieAudio();
                    jobs_->WaitForIdle();
                    constexpr std::string_view error =
                        "diagnostic proximity trigger evaluation failed";
                    log_->Error("simulation", error);
                    return RunLoopResult{
                        .result = result,
                        .operational_error = std::string(error),
                        .capture_error = std::nullopt,
                    };
                }
                next_proximity_trigger_state = trigger_step->state;
                if (diagnostic_play_input_context && textured_level_scene_active() &&
                    diagnostic_scene_presentation_->tactical_runtime != nullptr)
                {
                    auto& rt = *diagnostic_scene_presentation_->tactical_runtime;
                    const std::uint32_t step_ms = std::max<std::uint32_t>(1U,
                        static_cast<std::uint32_t>(
                            std::chrono::duration_cast<std::chrono::milliseconds>(
                                frame_scheduler_->Snapshot().config.simulation_step)
                                .count()));
                    const TacticalStepInput tactical_input{
                        .select_primary = (step == 0U) &&
                            input_snapshot.WasPressed(kSandboxSelectPrimaryAction),
                        .select_sidearm = (step == 0U) &&
                            input_snapshot.WasPressed(kSandboxSelectSidearmAction),
                        .fire_pressed = (step == 0U) &&
                            input_snapshot.WasPressed(kDebugFireAction),
                        .reload_pressed = (step == 0U) &&
                            input_snapshot.WasPressed(kSandboxReloadAction),
                        .use_gadget_pressed = (step == 0U) &&
                            input_snapshot.WasPressed(kSandboxThrowProjectileAction),
                        .move_forward =
                            (input_snapshot.IsHeld(kDebugMoveForwardAction) ? 1.0F : 0.0F) -
                            (input_snapshot.IsHeld(kDebugMoveBackwardAction) ? 1.0F : 0.0F),
                        .move_right =
                            (input_snapshot.IsHeld(kDebugMoveRightAction) ? 1.0F : 0.0F) -
                            (input_snapshot.IsHeld(kDebugMoveLeftAction) ? 1.0F : 0.0F),
                        .jump_pressed = (step == 0U) &&
                            input_snapshot.WasPressed(kSandboxJumpAction),
                        .sprint_held = input_snapshot.IsHeld(kSandboxSprintAction),
                        .crouch_held = input_snapshot.IsHeld(kSandboxCrouchAction),
                        .step_ms = step_ms,
                    };
                    const bool toggle_cover_pressed = (step == 0U) &&
                        input_snapshot.WasPressed(kSandboxToggleCoverAction);
                    auto enqueue_ns_cue = [&](const runtime::AudioClipHandle clip,
                                              const float gain) noexcept {
                        if (rt.audio_attached && rt.audio_stream && !clip.IsNull())
                        {
                            if (rt.audio_stream->TryEnqueuePlay(clip,
                                    runtime::AudioPlayParams{.gain = gain, .pan = 0.0F}))
                            {
                                ++rt.audio_enqueued;
                            }
                        }
                    };
                    bool fired_this_step = false;
                    bool hit_npc_this_step = false;
                    bool defeated_npc_this_step = false;
                    std::uint32_t current_objective_mask = 0U;
                    if (rt.mission_world != nullptr)
                    {
                        const TacticalWorldStepResult world_result =
                            rt.mission_world->StepWorld(rt.session, tactical_input,
                                rt.aim_forward, toggle_cover_pressed);
                        fired_this_step = world_result.player_result.fired;
                        hit_npc_this_step = world_result.hit_npc;
                        defeated_npc_this_step = world_result.defeated_npc;
                        current_objective_mask = world_result.active_checkpoint_mask;
                        if (world_result.player_result.fired)
                        {
                            enqueue_ns_cue(rt.fire_clip, 0.8F);
                            PushAccessibilityCaption(runtime::SubtitlePriority::Action,
                                "SFX", "WEAPON FIRE");
                        }
                        else if (world_result.player_result.dry_fire)
                        {
                            enqueue_ns_cue(rt.dry_fire_clip, 0.55F);
                            PushAccessibilityCaption(runtime::SubtitlePriority::Action,
                                "SFX", "EMPTY MAGAZINE");
                        }
                        if (world_result.player_result.reloaded)
                        {
                            enqueue_ns_cue(rt.reload_clip, 0.7F);
                            PushAccessibilityCaption(runtime::SubtitlePriority::Action,
                                "SFX", "WEAPON RELOAD");
                        }
                        if (world_result.hit_npc)
                        {
                            enqueue_ns_cue(rt.hit_clip, 0.75F);
                            PushAccessibilityCaption(runtime::SubtitlePriority::Action,
                                "SFX", "TARGET HIT");
                        }
                        if (world_result.npc_alerted)
                        {
                            enqueue_ns_cue(rt.alert_clip, 0.65F);
                            PushAccessibilityCaption(runtime::SubtitlePriority::Alert,
                                "ALERT", "HOSTILE ALERTED");
                        }
                        if (world_result.objective_advanced)
                        {
                            PushAccessibilityCaption(runtime::SubtitlePriority::Objective,
                                "OBJ", "OBJECTIVE UPDATED");
                        }
                        if (world_result.mission_just_completed)
                        {
                            PushAccessibilityCaption(runtime::SubtitlePriority::Objective,
                                "OBJ", "MISSION COMPLETE");
                            static_cast<void>(CompleteCurrentNonSandboxMission(
                                world_result.active_checkpoint_mask));
                        }
                    }
                    else
                    {
                        const TacticalStepResult step_result = rt.session.Step(tactical_input);
                        fired_this_step = step_result.fired;
                        if (step_result.fired)
                        {
                            enqueue_ns_cue(rt.fire_clip, 0.8F);
                            PushAccessibilityCaption(runtime::SubtitlePriority::Action,
                                "SFX", "WEAPON FIRE");
                        }
                        else if (step_result.dry_fire)
                        {
                            enqueue_ns_cue(rt.dry_fire_clip, 0.55F);
                            PushAccessibilityCaption(runtime::SubtitlePriority::Action,
                                "SFX", "EMPTY MAGAZINE");
                        }
                        if (step_result.reloaded)
                        {
                            enqueue_ns_cue(rt.reload_clip, 0.7F);
                            PushAccessibilityCaption(runtime::SubtitlePriority::Action,
                                "SFX", "WEAPON RELOAD");
                        }
                    }

                    // Advance live ISO skinned actor animation clock & re-upload animated
                    // mesh transactionally using locomotion-matched .SKA clip selection.
                    const float dt_seconds = static_cast<float>(step_ms) * 0.001F;
                    const bool player_moving =
                        (std::fabs(tactical_input.move_forward) > 0.05F ||
                         std::fabs(tactical_input.move_right) > 0.05F ||
                         std::hypot(rt.session.character.velocity.x,
                             rt.session.character.velocity.y) > 0.25F);
                    const bool player_crouching = tactical_input.crouch_held;
                    const bool player_aiming =
                        fired_this_step || tactical_input.fire_pressed ||
                        input_snapshot.IsHeld(kSandboxAimAction);
                    if (rt.iso_actor_bundle.has_value() && rt.iso_actor_mesh_handle.valid() &&
                        host_ != nullptr)
                    {
                        rt.iso_actor_anim_time += dt_seconds;
                        if (!rt.iso_actor_bundle->clips.empty())
                        {
                            rt.active_actor_clip_index = SelectIsoActorClipIndex(
                                rt.iso_actor_bundle->clips, player_moving, player_crouching,
                                player_aiming);
                            const auto evaluated = EvaluateIsoSkinnedActorMesh(
                                rt.iso_actor_bundle->model,
                                &rt.iso_actor_bundle->clips[rt.active_actor_clip_index],
                                rt.iso_actor_anim_time, 1.8F);
                            if (evaluated && !evaluated->positions.empty() &&
                                !evaluated->indices.empty())
                            {
                                if (auto uploaded = host_->UploadRenderMesh(
                                        runtime::RenderMeshUploadView{
                                            .positions = evaluated->positions,
                                            .triangle_indices = evaluated->indices,
                                            .uvs = evaluated->uvs,
                                        }))
                                {
                                    const runtime::RenderMeshHandle old_handle =
                                        rt.iso_actor_mesh_handle;
                                    rt.iso_actor_mesh_handle = *uploaded;
                                    static_cast<void>(host_->ReleaseRenderMesh(old_handle));
                                }
                            }
                        }
                    }
                    if (rt.npc_actor_variant_count > 0U && host_ != nullptr)
                    {
                        for (std::size_t v = 0U; v < rt.npc_actor_variant_count; ++v)
                        {
                            auto& variant = rt.npc_actor_variants[v];
                            if (!variant.bundle.has_value() || !variant.mesh_handle.valid())
                                continue;
                            variant.anim_time += dt_seconds;
                            if (variant.bundle->clips.empty())
                                continue;
                            bool any_moving = false;
                            bool any_alert = false;
                            if (rt.mission_world != nullptr)
                            {
                                const auto& npcs = rt.mission_world->npcs();
                                for (std::size_t ni = 0U;
                                     ni < npcs.size() && ni < rt.npc_variant_indices.size(); ++ni)
                                {
                                    if (rt.npc_variant_indices[ni] != v || !npcs[ni].health.alive)
                                        continue;
                                    if (std::hypot(npcs[ni].character.velocity.x,
                                            npcs[ni].character.velocity.y) > 0.25F)
                                    {
                                        any_moving = true;
                                    }
                                    if (npcs[ni].ai.state == gameplay::NpcState::Alerted ||
                                        npcs[ni].ai.state == gameplay::NpcState::Chasing)
                                    {
                                        any_alert = true;
                                    }
                                }
                            }
                            variant.active_clip_index = SelectIsoActorClipIndex(
                                variant.bundle->clips, any_moving, false, any_alert);
                            const auto evaluated = EvaluateIsoSkinnedActorMesh(
                                variant.bundle->model,
                                &variant.bundle->clips[variant.active_clip_index],
                                variant.anim_time, 1.8F);
                            if (evaluated && !evaluated->positions.empty() &&
                                !evaluated->indices.empty())
                            {
                                if (auto uploaded = host_->UploadRenderMesh(
                                        runtime::RenderMeshUploadView{
                                            .positions = evaluated->positions,
                                            .triangle_indices = evaluated->indices,
                                            .uvs = evaluated->uvs,
                                        }))
                                {
                                    const runtime::RenderMeshHandle old_handle =
                                        variant.mesh_handle;
                                    variant.mesh_handle = *uploaded;
                                    static_cast<void>(host_->ReleaseRenderMesh(old_handle));
                                }
                            }
                        }
                    }

                    // Spatialized stereo-panned .POP SND: proximity ambient emitters.
                    if (!rt.ambient_emitters.empty() && rt.audio_attached && rt.audio_stream)
                    {
                        float ax = rt.aim_forward[0U];
                        float ay = rt.aim_forward[1U];
                        const float alen = std::hypot(ax, ay);
                        if (std::isfinite(alen) && alen > 1.0e-4F)
                        {
                            ax /= alen;
                            ay /= alen;
                        }
                        else
                        {
                            ax = 0.0F;
                            ay = 1.0F;
                        }
                        const float right_x = ay;
                        const float right_y = -ax;
                        const asset::Float3IR& player_pos = rt.session.character.position;
                        constexpr float kHearingRadius = 28.0F;
                        constexpr float kEmitterCooldownSeconds = 1.5F;
                        for (auto& emitter : rt.ambient_emitters)
                        {
                            emitter.cooldown_remaining_seconds = std::max(
                                0.0F, emitter.cooldown_remaining_seconds - dt_seconds);
                            if (emitter.cooldown_remaining_seconds > 0.0F ||
                                emitter.clip.IsNull())
                            {
                                continue;
                            }
                            const float dx = emitter.position.x - player_pos.x;
                            const float dy = emitter.position.y - player_pos.y;
                            const float dz = emitter.position.z - player_pos.z;
                            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                            if (!std::isfinite(dist) || dist > kHearingRadius)
                                continue;
                            const float atten =
                                std::clamp(1.0F - (dist / kHearingRadius), 0.1F, 1.0F);
                            const float gain = 0.45F * atten;
                            const float horiz = std::hypot(dx, dy);
                            const float pan = (horiz > 1.0e-4F)
                                ? std::clamp((dx * right_x + dy * right_y) / horiz, -1.0F, 1.0F)
                                : 0.0F;
                            if (rt.audio_stream->TryEnqueuePlay(emitter.clip,
                                    runtime::AudioPlayParams{.gain = gain, .pan = pan}))
                            {
                                ++rt.audio_enqueued;
                                ++rt.spatial_emitter_triggers;
                                emitter.cooldown_remaining_seconds = kEmitterCooldownSeconds;
                            }
                        }
                    }

                    // Live non-sandbox UDP co-op sync: publish OOPOSE01 pose + OOCOOP01
                    // combat/objective events and drain validated inbound peer updates.
                    if (rt.mp_session && rt.mp_session->IsRunning())
                    {
                        const std::optional<gameplay::InventoryItem> active_item =
                            gameplay::GetActiveItem(rt.session.loadout);
                        const std::uint16_t weapon_item_id =
                            active_item ? active_item->spec.item_id : std::uint16_t{0U};
                        if (fired_this_step)
                        {
                            static_cast<void>(QueueNonSandboxCoopEventIfInMatch(rt,
                                multiplayer::CoopGameplayEvent{
                                    .kind = multiplayer::CoopEventKind::WeaponShot,
                                    .weapon_item_id = weapon_item_id,
                                    .vec_a = {
                                        rt.session.character.position.x,
                                        rt.session.character.position.y,
                                        rt.session.character.position.z,
                                    },
                                    .vec_b = rt.aim_forward,
                                }));
                        }
                        if (hit_npc_this_step)
                        {
                            static_cast<void>(QueueNonSandboxCoopEventIfInMatch(rt,
                                multiplayer::CoopGameplayEvent{
                                    .kind = multiplayer::CoopEventKind::NpcDamaged,
                                    .flags = defeated_npc_this_step
                                        ? multiplayer::kCoopEventFlagNeutralized
                                        : std::uint8_t{0U},
                                    .weapon_item_id = weapon_item_id,
                                    .target_index = 0U,
                                    .scalar_a = active_item ? active_item->spec.base_damage : 20.0F,
                                    .scalar_b = defeated_npc_this_step ? 0.0F : 50.0F,
                                }));
                        }
                        const std::uint32_t newly_completed =
                            current_objective_mask & ~rt.mp_last_published_objective_mask;
                        if (newly_completed != 0U)
                        {
                            std::uint32_t node_id = 0U;
                            for (std::uint32_t bit = 0U; bit < 32U; ++bit)
                            {
                                if ((newly_completed & (std::uint32_t{1U} << bit)) != 0U)
                                {
                                    node_id = bit + 1U;
                                    break;
                                }
                            }
                            if (QueueNonSandboxCoopEventIfInMatch(rt,
                                    multiplayer::CoopGameplayEvent{
                                        .kind = multiplayer::CoopEventKind::ObjectiveCompleted,
                                        .target_index = node_id,
                                        .mask = current_objective_mask,
                                    }))
                            {
                                rt.mp_last_published_objective_mask = current_objective_mask;
                            }
                        }

                        const auto clamp_pose_coord = [](const float v) noexcept -> float {
                            return std::clamp(SanitizeFiniteOrZero(v),
                                -multiplayer::kMpPoseMaxCoordinateAbs,
                                multiplayer::kMpPoseMaxCoordinateAbs);
                        };
                        const multiplayer::MpLobbyViewModel mp_vm = rt.mp_session->ViewModel();
                        const std::uint8_t local_slot =
                            mp_vm.local_slot < multiplayer::kMpMaxSquadSlots
                                ? mp_vm.local_slot
                                : std::uint8_t{0U};
                        std::uint8_t pose_flags = 0U;
                        if (tactical_input.move_forward != 0.0F ||
                            tactical_input.move_right != 0.0F)
                        {
                            pose_flags |= multiplayer::kSandboxPoseFlagMoving;
                        }
                        if ((rt.session.crouching ||
                                (rt.mission_world != nullptr && rt.mission_world->in_cover())) &&
                            rt.session.health.alive)
                        {
                            pose_flags |= multiplayer::kSandboxPoseFlagCrouching;
                        }
                        if (fired_this_step && rt.session.health.alive)
                            pose_flags |= multiplayer::kSandboxPoseFlagFiring;
                        if (!rt.session.health.alive)
                            pose_flags |= multiplayer::kSandboxPoseFlagNeutralized;
                        const float aim_yaw = std::atan2(
                            SanitizeFiniteOrZero(rt.aim_forward[1U]),
                            SanitizeFiniteOrZero(rt.aim_forward[0U]));
                        const multiplayer::SandboxActorPoseFrame local_pose{
                            .peer_slot = local_slot,
                            .tick = ++rt.mp_local_pose_tick,
                            .pos = {
                                clamp_pose_coord(rt.session.character.position.x),
                                clamp_pose_coord(rt.session.character.position.y),
                                clamp_pose_coord(rt.session.character.position.z),
                            },
                            .yaw_radians = multiplayer::WrapSandboxYawRadians(aim_yaw),
                            .anim_phase = std::clamp(
                                static_cast<float>(rt.session.mission_elapsed_ms % 60000U) *
                                    0.001F,
                                0.0F, multiplayer::kMpPoseMaxAnimPhase),
                            .hp = std::clamp(SanitizeFiniteOrZero(rt.session.health.hitpoints),
                                0.0F, multiplayer::kMpPoseMaxHp),
                            .flags = pose_flags,
                            .objective_mask = current_objective_mask,
                        };
                        if (rt.mp_session->Step(static_cast<double>(step_ms) * 0.001, local_pose))
                        {
                            rt.mp_remote_peer_count =
                                rt.mp_session->RemotePeerSnapshots().size();
                            const std::vector<multiplayer::CoopGameplayEvent> received =
                                rt.mp_session->DrainReceivedCoopEvents();
                            for (const multiplayer::CoopGameplayEvent& ev : received)
                            {
                                ++rt.mp_coop_events_received;
                                if (ev.kind == multiplayer::CoopEventKind::WeaponShot)
                                    enqueue_ns_cue(rt.fire_clip, 0.65F);
                                else if (ev.kind == multiplayer::CoopEventKind::NpcDamaged)
                                    enqueue_ns_cue(rt.hit_clip, 0.65F);
                            }
                        }
                    }
                }
            }
        }
        if (plan.simulation_steps > 0U && telemetry_and_panel_state_ != nullptr &&
            !telemetry_and_panel_state_->subtitle_queue.empty())
        {
            const std::uint64_t per_step_ms = std::max<std::uint64_t>(1ULL,
                static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        frame_scheduler_->Snapshot().config.simulation_step)
                        .count()));
            const std::uint64_t total_ms = std::min<std::uint64_t>(
                static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()),
                per_step_ms * static_cast<std::uint64_t>(plan.simulation_steps));
            telemetry_and_panel_state_->subtitle_queue.Advance(
                static_cast<std::uint32_t>(total_ms));
        }
        if (!sandbox_play_active && simulation_allowed && diagnostic_play_input_context &&
            textured_level_scene_active() &&
            diagnostic_scene_presentation_->tactical_runtime != nullptr)
        {
            if (input_snapshot.WasPressed(kSandboxReloadCookedPackageAction) &&
                non_sandbox_cooked_active())
            {
                auto reloaded = TryReloadCookedNonSandboxPackage();
                if (!reloaded && log_ != nullptr)
                    log_->Warning("level_scene", reloaded.error());
            }
            if (input_snapshot.WasPressed(kSandboxCaptureCheckpointAction))
                static_cast<void>(CaptureNonSandboxCheckpoint());
            if (input_snapshot.WasPressed(kSandboxRestoreCheckpointAction))
                static_cast<void>(RestoreNonSandboxCheckpoint());
            if (input_snapshot.WasPressed(kSandboxBriefingPrevAction))
                SelectPreviousBriefingScene();
            if (input_snapshot.WasPressed(kSandboxBriefingNextAction))
                SelectNextBriefingScene();
            if (input_snapshot.WasPressed(kSandboxBriefingDeployAction))
                static_cast<void>(DeploySelectedBriefingLevel());
            if (input_snapshot.WasPressed(kSandboxCycleViewAction))
                static_cast<void>(CycleNonSandboxPopCameraPreset());
        }
        gameplay::DiagnosticMissionEvent mission_event =
            gameplay::DiagnosticMissionEvent::None;
        if (diagnostic_mission_aborted_now)
        {
            mission_event = gameplay::DiagnosticMissionEvent::Abort;
        }
        else if (diagnostic_mission_lifecycle_state_.status ==
                     gameplay::DiagnosticMissionStatus::Active &&
                 !diagnostic_target_fire_state_.target_complete &&
                 target_fire_step->state.target_complete)
        {
            mission_event = gameplay::DiagnosticMissionEvent::Complete;
        }
        const auto mission_step =
            gameplay::AdvanceDiagnosticMissionLifecycle(
                diagnostic_mission_lifecycle_state_, mission_event);
        if (!mission_step)
        {
            (void)ContainOpeningMovieAudio();
            jobs_->WaitForIdle();
            constexpr std::string_view error =
                "diagnostic mission lifecycle evaluation failed";
            log_->Error("simulation", error);
            return RunLoopResult{
                .result = result,
                .operational_error = std::string(error),
                .capture_error = std::nullopt,
            };
        }

        diagnostic_proximity_trigger_state_ = next_proximity_trigger_state;
        diagnostic_target_fire_state_ = target_fire_step->state;
        diagnostic_mission_lifecycle_state_ = mission_step->state;
        if (mission_step->enter_briefing_now &&
            mission_event == gameplay::DiagnosticMissionEvent::Complete)
        {
            if (CurrentFrontEndCapabilities().supports_character_selection)
            {
                front_end_state_.mode = FrontEndMode::BriefingRoom;
                front_end_state_.selected_main_row =
                    FrontEndMainRow::StartDiagnostic;
            }
            else
            {
                front_end_state_ = InitialFrontEndState();
            }
            ConsumeProjectDiagnosticLaunchIfInactive();
        }

        const simulation::SimulationState simulation_snapshot = simulation_->Snapshot();
        const bool movie_is_active = IsBootSequenceActive(boot_sequence_state_);
        if (!movie_was_active && !movie_is_active &&
            canonical_level_viewer_active() && diagnostic_play_input_context &&
            front_end_state_.mode == FrontEndMode::DiagnosticPlay)
        {
            const bool prev_page =
                input_snapshot.WasPressed(kCanonicalViewerPreviousPageAction);
            const bool next_page =
                input_snapshot.WasPressed(kCanonicalViewerNextPageAction);
            if (prev_page != next_page &&
                !canonical_level_viewer_model_->render_pages.pages.empty())
            {
                auto switched = StepCanonicalLevelPage(next_page ? 1 : -1);
                if (!switched && log_ != nullptr)
                {
                    log_->Warning("canonical_viewer",
                        "canonical level page switch failed; keeping the active page");
                }
            }

            constexpr float kOrbitRadiansPerFrame = 0.035F;
            constexpr float kZoomFactorPerFrame = 1.04F;
            const bool yaw_left =
                input_snapshot.IsHeld(kCanonicalViewerYawLeftAction);
            const bool yaw_right =
                input_snapshot.IsHeld(kCanonicalViewerYawRightAction);
            const bool pitch_up =
                input_snapshot.IsHeld(kCanonicalViewerPitchUpAction);
            const bool pitch_down =
                input_snapshot.IsHeld(kCanonicalViewerPitchDownAction);
            const bool zoom_in =
                input_snapshot.IsHeld(kCanonicalViewerZoomInAction);
            const bool zoom_out =
                input_snapshot.IsHeld(kCanonicalViewerZoomOutAction);
            const bool toggle_raster =
                input_snapshot.WasPressed(kCanonicalViewerToggleRasterModeAction);
            const bool reset_camera =
                input_snapshot.WasPressed(kCanonicalViewerResetCameraAction);

            runtime::CanonicalLevelViewerCameraDelta camera_delta{};
            if (yaw_left != yaw_right)
            {
                camera_delta.yaw_delta_radians =
                    yaw_right ? kOrbitRadiansPerFrame : -kOrbitRadiansPerFrame;
            }
            if (pitch_up != pitch_down)
            {
                camera_delta.pitch_delta_radians =
                    pitch_up ? kOrbitRadiansPerFrame : -kOrbitRadiansPerFrame;
            }
            if (zoom_in != zoom_out)
            {
                camera_delta.zoom_factor =
                    zoom_in ? kZoomFactorPerFrame : (1.0F / kZoomFactorPerFrame);
            }
            camera_delta.toggle_raster_mode = toggle_raster;
            camera_delta.reset = reset_camera;
            if (camera_delta != runtime::CanonicalLevelViewerCameraDelta{})
            {
                auto updated = ApplyCanonicalLevelViewerCameraDelta(camera_delta);
                if (!updated && log_ != nullptr)
                {
                    log_->Warning("canonical_viewer",
                        "canonical level camera update failed; keeping prior camera");
                }
            }
            if (input_snapshot.WasPressed(kToggleTelemetryHudAction))
            {
                static_cast<void>(ToggleTelemetryHud());
            }
            else if (telemetry_and_panel_state_ != nullptr &&
                     telemetry_and_panel_state_->telemetry_hud_enabled)
            {
                RefreshCanonicalLevelViewerHud();
            }
        }
        if (!movie_is_active && FrontEndAllowsSimulation(front_end_state_,
                                    CurrentFrontEndCapabilities(), ActiveProfileIsConfirmed(),
                                    ActiveCharacterIsConfirmed()))
        {
            auto refreshed_actor_draw_list = RefreshDiagnosticActorDrawList(
                input_snapshot.pointer_position());
            if (!refreshed_actor_draw_list)
            {
                (void)ContainOpeningMovieAudio();
                jobs_->WaitForIdle();
                log_->Error("render", refreshed_actor_draw_list.error());
                return RunLoopResult{
                    .result = result,
                    .operational_error =
                        std::move(refreshed_actor_draw_list.error()),
                    .capture_error = std::nullopt,
                };
            }
        }
        RefreshCaptionStrip();
        constexpr runtime::RenderClearColorRgba8 kOpeningMovieClearColor{
            .red = 0U,
            .green = 0U,
            .blue = 0U,
            .alpha = 255U,
        };
        static const runtime::RenderMeshDrawList kEmptyMeshDrawList{};
        if (!telemetry_and_panel_state_)
            telemetry_and_panel_state_ = std::make_unique<AppTelemetryAndPanelState>();
        runtime::RenderFramePacket& render_packet =
            telemetry_and_panel_state_->render_frame_packet_scratch;
        render_packet.rendered_frame_index =
            static_cast<std::uint64_t>(result.rendered_frames);
        render_packet.completed_simulation_steps = simulation_snapshot.completed_steps;
        render_packet.simulated_time = simulation_snapshot.simulated_time;
        render_packet.alive_entities = simulation_snapshot.alive_entities;
        render_packet.clear_color = movie_is_active
            ? kOpeningMovieClearColor
            : CurrentRenderClearColor();
        render_packet.atmosphere = movie_is_active
            ? runtime::RenderSceneAtmosphere{}
            : CurrentRenderAtmosphere();
        render_packet.draw_list = movie_is_active
            ? opening_movie_draw_list_
            : CurrentFrontEndDrawList();
        render_packet.mesh_draw_list = movie_is_active
            ? kEmptyMeshDrawList
            : CurrentFrontEndMeshDrawList();
        auto rendered = host_->RenderFrame(render_packet);
        if (!rendered)
        {
            (void)ContainOpeningMovieAudio();
            jobs_->WaitForIdle();
            log_->Error("render", rendered.error());
            return RunLoopResult{
                .result = result,
                .operational_error = rendered.error(),
                .capture_error = std::nullopt,
            };
        }
        const bool headless_screenshot_frame =
            screenshot_frame > 0 &&
            *next_rendered_frame_count ==
                static_cast<decltype(*next_rendered_frame_count)>(screenshot_frame);
        if (events.screenshot_requested || headless_screenshot_frame)
        {
            auto screenshot_pixels = host_->CaptureFrameRgba8(render_packet);
            if (!screenshot_pixels)
            {
                // SDL diagnostics can contain host/device identity. Keep the
                // normal runtime log categorical; detailed debugging remains
                // available at the host call boundary.
                log_->Warning("screenshot", "GPU readback failed");
            }
            else
            {
                auto screenshot = WriteScreenshotBmpToDefaultDirectory(
                    *screenshot_pixels);
                if (!screenshot)
                {
                    log_->Warning("screenshot",
                        "private BMP write failed [" +
                            std::string(ScreenshotErrorCodeName(
                                screenshot.error())) +
                            "]");
                }
                else
                {
                    log_->Info("screenshot",
                        "saved one private 640x448 BMP in the platform-local "
                        "OpenOmega screenshots directory");
                }
            }
        }
        result.rendered_frames = *next_rendered_frame_count;
        const std::uint64_t recorded_frame_ns = elapsed.count() > 0
            ? std::min<std::uint64_t>(
                  static_cast<std::uint64_t>(elapsed.count()), 10'000'000'000ULL)
            : 16'666'667ULL;
        if (telemetry_and_panel_state_ != nullptr)
        {
            static_cast<void>(
                telemetry_and_panel_state_->frame_time_tracker.RecordFrameNanoseconds(
                    recorded_frame_ns));
        }
        if (movie_is_active)
            opening_movie_skip_armed_ = true;

        const AudioServiceSnapshot audio_health = audio_->Snapshot();
        const OpeningMovieAudioFault audio_fault =
            ClassifyOpeningMovieAudioFault(
                OpeningMovieAudioFaultCountersOf(audio_fault_baseline),
                OpeningMovieAudioFaultCountersOf(audio_health));
        const OpeningMovieAudioFaultDisposition audio_fault_disposition =
            DisposeOpeningMovieAudioFault(audio_fault, movie_was_active);
        if (audio_fault_disposition ==
            OpeningMovieAudioFaultDisposition::FailOpen)
        {
            log_->Warning("opening_movie",
                OpeningMovieAudioFaultMessage(audio_fault));
            const bool contained = FinishOpeningMovieFrontEndTransition(
                audio_fault_baseline);
            if (!contained)
            {
                jobs_->WaitForIdle();
                constexpr std::string_view error =
                    "opening movie audio containment failed during the front-end transition";
                log_->Error("opening_movie", error);
                return RunLoopResult{
                    .result = result,
                    .operational_error = std::string(error),
                    .capture_error = std::nullopt,
                };
            }
        }
        else if (audio_fault_disposition ==
            OpeningMovieAudioFaultDisposition::Fatal)
        {
            const bool contained = ContainOpeningMovieAudio();
            jobs_->WaitForIdle();
            const std::string_view error = GeneralAudioFaultMessage(audio_fault);
            log_->Error("audio", error);
            if (!contained)
                log_->Error("audio", "audio containment also reported a control failure");
            return RunLoopResult{
                .result = result,
                .operational_error = std::string(error),
                .capture_error = std::nullopt,
            };
        }
    }

    const bool movie_window_open_at_exit =
        IsBootSequenceActive(boot_sequence_state_);
    const bool contained = ContainOpeningMovieAudio();
    jobs_->WaitForIdle();
    const AudioServiceSnapshot audio = audio_->Snapshot();
    const OpeningMovieAudioFault exit_audio_fault =
        ClassifyOpeningMovieAudioFault(
            OpeningMovieAudioFaultCountersOf(audio_fault_baseline),
            OpeningMovieAudioFaultCountersOf(audio));
    const OpeningMovieAudioFaultDisposition exit_audio_fault_disposition =
        DisposeOpeningMovieAudioFault(
            exit_audio_fault, movie_window_open_at_exit);
    if (exit_audio_fault_disposition ==
        OpeningMovieAudioFaultDisposition::FailOpen)
    {
        log_->Warning("opening_movie",
            OpeningMovieAudioFaultMessage(exit_audio_fault));
        ReleaseOpeningMovieForFrontEnd();
    }
    if (!contained)
    {
        constexpr std::string_view error =
            "audio playback containment operation failed";
        log_->Error("audio", error);
        return RunLoopResult{
            .result = result,
            .operational_error = std::string(error),
            .capture_error = std::nullopt,
        };
    }
    if (exit_audio_fault_disposition ==
        OpeningMovieAudioFaultDisposition::Fatal)
    {
        const std::string_view error = GeneralAudioFaultMessage(exit_audio_fault);
        log_->Error("audio", error);
        return RunLoopResult{
            .result = result,
            .operational_error = std::string(error),
            .capture_error = std::nullopt,
        };
    }
    result.audio_callback_count = audio.callback_count;
    result.audio_frames_provided = audio.provided_frames;
    log_->Info("runtime", "host loop ended after " +
                              std::to_string(result.rendered_frames) + " rendered frames and " +
                              std::to_string(result.executed_simulation_steps) +
                              " executed simulation steps");
    return RunLoopResult{
        .result = result,
        .operational_error = std::nullopt,
        .capture_error = std::nullopt,
    };
}

std::expected<void, std::string> OmegaApp::CreateFirstProfile()
{
    if (!can_create_first_profile_ || !first_profile_presentation_ ||
        native_persistence_ == nullptr ||
        front_end_startup_model_.total_profiles != 0U ||
        front_end_startup_model_.visible_profiles != 0U)
    {
        return std::unexpected(
            std::string{"first profile creation is not available"});
    }

    auto live_profiles = native_persistence_->profiles().List();
    if (!live_profiles)
    {
        return std::unexpected(
            "first profile catalog check failed: " +
            std::string(profiles::ProfileCatalogErrorCodeName(
                live_profiles.error().code)));
    }
    if (!live_profiles->empty())
    {
        return std::unexpected(
            std::string{"first profile creation requires an empty catalog"});
    }

    std::uint64_t timestamp = 0U;
    if (first_profile_timestamp_override_for_testing_)
    {
        timestamp = *first_profile_timestamp_override_for_testing_;
        first_profile_timestamp_override_for_testing_.reset();
    }
    else
    {
        const auto elapsed = std::chrono::system_clock::now().time_since_epoch();
        if (elapsed < std::chrono::system_clock::duration::zero())
        {
            return std::unexpected(
                std::string{"system clock precedes the supported UTC epoch"});
        }
        const auto milliseconds =
            std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
        if (milliseconds < 0)
        {
            return std::unexpected(
                std::string{"system clock precedes the supported UTC epoch"});
        }
        timestamp = static_cast<std::uint64_t>(milliseconds);
    }
    if (timestamp > profiles::kProfileTimestampMaxUnixMilliseconds)
    {
        return std::unexpected(
            std::string{"system clock exceeds the supported UTC range"});
    }

    try
    {
        std::array prospective_profiles{
            profiles::ProfileSummary{
                .id = kFirstProfileId,
                .metadata = profiles::ProfileMetadata{
                    .display_name = std::string{kFrontEndFirstProfileDisplayName},
                    .created_unix_milliseconds = timestamp,
                    .modified_unix_milliseconds = timestamp,
                },
                .metadata_revision = 1U,
            },
        };
        const auto projected_model =
            MakeFrontEndStartupModel(prospective_profiles);
        if (!projected_model)
        {
            return std::unexpected(
                std::string{"first profile projection failed"});
        }

        auto created = native_persistence_->profiles().Create(
            kFirstProfileId, std::move(prospective_profiles[0].metadata));
        if (!created)
        {
            return std::unexpected(
                "first profile creation failed: " +
                std::string(profiles::ProfileCatalogErrorCodeName(
                    created.error().code)));
        }

        // Every potentially failing allocation, catalog read, and GPU operation
        // completed before the durable mutation. These fixed-value swaps cannot
        // strand the database and visible presentation in different states.
        static_assert(std::is_nothrow_swappable_v<FrontEndPresentation>);
        std::swap(front_end_presentation_, *first_profile_presentation_);
        front_end_startup_model_ = *projected_model;
        can_create_first_profile_ = false;
        return {};
    }
    catch (const std::exception&)
    {
        return std::unexpected(
            std::string{"first profile preparation failed"});
    }
    catch (...)
    {
        return std::unexpected(
            std::string{"first profile preparation failed"});
    }
}

std::expected<void, std::string> OmegaApp::CreateFirstCharacter()
{
    if (!can_create_first_character_ || !character_presentation_ ||
        !first_character_presentation_ || native_persistence_ == nullptr ||
        !ActiveProfileIsConfirmed() ||
        front_end_character_startup_model_.total_characters != 0U ||
        front_end_character_startup_model_.visible_characters != 0U)
    {
        return std::unexpected(
            std::string{"first character creation is not available"});
    }

    auto live_characters = native_persistence_->characters().List(
        *active_profile_id_);
    if (!live_characters)
    {
        return std::unexpected(
            "first character catalog check failed: " +
            std::string(profiles::CharacterCatalogErrorCodeName(
                live_characters.error().code)));
    }
    if (!live_characters->empty())
    {
        return std::unexpected(
            std::string{"first character creation requires an empty catalog"});
    }

    const auto elapsed = std::chrono::system_clock::now().time_since_epoch();
    if (elapsed < std::chrono::system_clock::duration::zero())
    {
        return std::unexpected(
            std::string{"system clock precedes the supported UTC epoch"});
    }
    const auto milliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
    if (milliseconds < 0)
    {
        return std::unexpected(
            std::string{"system clock precedes the supported UTC epoch"});
    }
    const std::uint64_t timestamp =
        static_cast<std::uint64_t>(milliseconds);
    if (timestamp > profiles::kCharacterTimestampMaxUnixMilliseconds)
    {
        return std::unexpected(
            std::string{"system clock exceeds the supported UTC range"});
    }

    try
    {
        std::array prospective_characters{
            profiles::CharacterSummary{
                .id = kFirstCharacterId,
                .metadata = profiles::CharacterMetadata{
                    .display_name =
                        std::string{kFrontEndFirstCharacterDisplayName},
                    .created_unix_milliseconds = timestamp,
                    .modified_unix_milliseconds = timestamp,
                },
                .metadata_revision = 1U,
            },
        };
        const auto projected_model =
            MakeFrontEndCharacterStartupModel(prospective_characters);
        if (!projected_model)
        {
            return std::unexpected(
                std::string{"first character projection failed"});
        }

        auto created = native_persistence_->characters().Create(
            *active_profile_id_, kFirstCharacterId,
            std::move(prospective_characters[0].metadata));
        if (!created)
        {
            return std::unexpected(
                "first character creation failed: " +
                std::string(profiles::CharacterCatalogErrorCodeName(
                    created.error().code)));
        }

        static_assert(std::is_nothrow_swappable_v<CharacterPresentation>);
        std::swap(*character_presentation_,
                  *first_character_presentation_);
        // The preview now owns the obsolete empty card. Release it immediately
        // so reselecting this or another profile does not carry a third
        // character texture into the next transactional presentation build.
        ReleaseCharacterPresentation(first_character_presentation_);
        front_end_character_startup_model_ = *projected_model;
        can_create_first_character_ = false;
        return {};
    }
    catch (const std::exception&)
    {
        return std::unexpected(
            std::string{"first character preparation failed"});
    }
    catch (...)
    {
        return std::unexpected(
            std::string{"first character preparation failed"});
    }
}

FrontEndCapabilities OmegaApp::CurrentFrontEndCapabilities() const noexcept
{
    if (project_diagnostic_play_active_ &&
        front_end_state_.mode == FrontEndMode::DiagnosticPlay)
    {
        return FrontEndCapabilities{
            .can_create_first_profile = can_create_first_profile_,
            .can_start_diagnostic_campaign = true,
            .requires_active_profile_for_diagnostic_play = false,
            .supports_character_selection = false,
            .can_create_first_character = false,
            .requires_active_character_for_diagnostic_play = false,
        };
    }
    const bool active_profile_is_confirmed = ActiveProfileIsConfirmed();
    const bool active_character_is_confirmed = ActiveCharacterIsConfirmed();
    return FrontEndCapabilities{
        .can_create_first_profile = can_create_first_profile_,
        .can_start_diagnostic_campaign =
            native_persistence_ == nullptr ||
            (active_profile_is_confirmed && active_character_is_confirmed),
        .requires_active_profile_for_diagnostic_play =
            requires_active_profile_for_diagnostic_play_,
        .supports_character_selection = native_persistence_ != nullptr,
        .can_create_first_character = can_create_first_character_,
        .requires_active_character_for_diagnostic_play =
            requires_active_character_for_diagnostic_play_,
    };
}

bool OmegaApp::ActiveProfileIsConfirmed() const noexcept
{
    return FrontEndHasConfirmedActiveProfile(
        front_end_startup_model_, active_profile_id_);
}

bool OmegaApp::ActiveCharacterIsConfirmed() const noexcept
{
    return ActiveProfileIsConfirmed() &&
           FrontEndHasConfirmedActiveCharacter(
               front_end_character_startup_model_, active_character_id_);
}

std::expected<void, runtime::FrontEndPresentationGateError>
OmegaApp::AuthorizeCurrentFrontEndPresentation() const noexcept
{
    if (presentation_mode_ ==
        runtime::FrontEndPresentationMode::DeveloperDiagnostics)
    {
        return runtime::AuthorizeFrontEndPresentation(
            presentation_mode_, front_end_presentation_.provenance);
    }

    // RetailRequired is unconditionally fail-closed. GameDataService proves the
    // provenance of decoded DATA, not the DFS ordering, GUI/IE interleave,
    // submission depth, text-last policy, or frame cadence chosen by this
    // experimental PROJECT compositor. Publication cannot promote that policy
    // into a retail presentation capability.
    return runtime::AuthorizeFrontEndPresentation(
        presentation_mode_, std::nullopt);
}

void OmegaApp::LoadRetailFrontEndBundleIfEnabled() noexcept
{
    // An explicit project diagnostic start owns presentation and input for the
    // complete DiagnosticPlay lifetime. Defer optional preview discovery until
    // a later menu run instead of loading a presentation that cannot be active.
    if (front_end_state_.mode == FrontEndMode::DiagnosticPlay)
        return;
    if (retail_front_end_bundle_attempted_)
        return;
    retail_front_end_bundle_attempted_ = true;

    // Decoded assets arranged by this compositor are an explicit developer
    // preview, never a RetailRequired presentation.
    if (!IsRetailPreviewMode())
        return;

    // Explicit per-run opt-in in addition to --developer-diagnostics.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const char* const retail_front_end_opt_in =
        std::getenv("OPENOMEGA_ENABLE_RETAIL_FRONT_END");
    const char* const pc_agents = std::getenv("OPENOMEGA_ENABLE_PC_AGENTS");
    const bool enable_agents = pc_agents != nullptr && std::string_view{pc_agents} == "1";
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
    if (retail_front_end_opt_in == nullptr)
        return;

    pc_agents_enabled_ = enable_agents && native_persistence_ && sandbox_3d_active() &&
        !project_diagnostic_launch_consumed_ && !mp_host_port_ && !mp_join_target_ &&
        diagnostic_scene_presentation_->sandbox->HasMountedGeometry();

    if (!content_ || !content_->game_data.has_value())
    {
        log_->Warning("presentation",
            "retail front-end bundle requested but the game data service is unavailable");
        return;
    }

    // LoadFrontEndScreen reports domain failures through its expected error
    // channel, but is not declared noexcept; contain any allocation/decoder
    // exception here so this loader keeps its noexcept contract and stays
    // fail-closed (empty bundle, unavailable gate) rather than terminating.
    try
    {
        auto bundle = content_->game_data->LoadFrontEndScreen(
            content::FrontEndScreenKey::Title);
        if (!bundle)
        {
            // The decoder path already emits a specific stderr diagnostic; keep
            // the seam's own message host-path free and non-fabricated.
            log_->Error("presentation", "retail front-end Title bundle load failed");
            return;
        }
        retail_front_end_bundle_ = std::move(*bundle);
        log_->Info("presentation", "retail front-end Title bundle loaded (experimental)");
    }
    catch (...)
    {
        log_->Error("presentation", "retail front-end Title bundle load raised an exception");
        return;
    }

    // Optional exact debug start-screen override. It is staged below; an unknown
    // or failed candidate never mutates live navigation.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const char* const start_screen = std::getenv("OPENOMEGA_FRONTEND_START_SCREEN");
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
    const std::optional<content::FrontEndScreenKey> requested =
        start_screen != nullptr
        ? frontend::presentation::ResolveRetailStartScreenOverride(
              std::string_view(start_screen))
        : std::nullopt;
    BeginRetailFrontEndPresentation(requested, start_screen != nullptr);
}

std::optional<content::FrontEndScreenBundle>* OmegaApp::RetailBundleSlotForScreen(
    const content::FrontEndScreenKey screen) noexcept
{
    std::optional<content::FrontEndScreenBundle>* slot = nullptr;
    switch (screen)
    {
    case content::FrontEndScreenKey::Title:
        slot = &retail_front_end_bundle_;
        break;
    case content::FrontEndScreenKey::CreateAgent:
        slot = &retail_create_agent_bundle_;
        break;
    case content::FrontEndScreenKey::LoadAgent:
        slot = &retail_load_agent_bundle_;
        break;
    }
    return slot;
}

const content::FrontEndScreenBundle* OmegaApp::CachedRetailBundleForScreen(
    const content::FrontEndScreenKey screen) noexcept
{
    const std::optional<content::FrontEndScreenBundle>* const slot =
        RetailBundleSlotForScreen(screen);
    if (slot == nullptr || !slot->has_value())
        return nullptr;
    return &**slot;
}

const content::FrontEndScreenBundle* OmegaApp::LoadRetailBundleForScreen(
    const content::FrontEndScreenKey screen) noexcept
{
    std::optional<content::FrontEndScreenBundle>* const slot =
        RetailBundleSlotForScreen(screen);
    if (slot == nullptr)
        return nullptr;
    if (slot->has_value())
        return &**slot;
    if (!content_ || !content_->game_data.has_value())
        return nullptr;
    // Cache successes only. An explicit later Accept retries a failed load.
    try
    {
        auto bundle = content_->game_data->LoadFrontEndScreen(screen);
        if (!bundle)
            return nullptr;
        *slot = std::move(*bundle);
        return &**slot;
    }
    catch (...)
    {
        return nullptr;
    }
}

bool OmegaApp::TryAdoptRetailScreen(
    const content::FrontEndScreenKey screen) noexcept
{
    if (!IsRetailPreviewMode())
        return false;

    try
    {
        const auto* const bundle = LoadRetailBundleForScreen(screen);
        if (bundle == nullptr)
            return false;

        const frontend::presentation::RetailFrontEndNavState candidate{
            .screen = screen,
            .selected = 0U,
        };
        const auto buttons = RetailScreenSelectableButtons(*bundle);
        std::string_view selected_identifier;
        if (candidate.selected < buttons.size())
            selected_identifier = buttons[candidate.selected].identifier;

        const std::uint32_t candidate_tick =
            retail_animation_tick_ ==
                std::numeric_limits<std::uint32_t>::max()
            ? retail_animation_tick_
            : retail_animation_tick_ + 1U;
        bool candidate_has_animation = false;
        if (ComposeRetailScreenPresentation(*bundle, selected_identifier,
                candidate_tick, candidate_has_animation) !=
            frontend::presentation::RetailFrontEndPresentOutcome::Published)
        {
            return false;
        }

        retail_animation_tick_ = candidate_tick;
        retail_animation_remainder_ = {};
        retail_screen_has_animation_ = candidate_has_animation;
        retail_nav_ = candidate;
        retail_composed_nav_ = candidate;
        return true;
    }
    catch (...)
    {
        return false;
    }
}

void OmegaApp::BeginRetailFrontEndPresentation(
    const std::optional<content::FrontEndScreenKey> requested,
    const bool override_requested) noexcept
{
    if (!IsRetailPreviewMode())
        return;

    if (requested && TryAdoptRetailScreen(*requested))
        return;

    if (override_requested)
        log_->Warning(
            "presentation", kRetailStartScreenOverrideUnavailableWarning);

    // If Title itself cannot publish, the strict active predicate keeps the
    // authorized project developer UI on screen.
    if (!retail_composed_nav_.has_value())
        retail_nav_ = frontend::presentation::RetailFrontEndNavState{};
    static_cast<void>(
        TryAdoptRetailScreen(content::FrontEndScreenKey::Title));
}

std::vector<OmegaApp::RetailFrontEndButton> OmegaApp::RetailScreenSelectableButtons(
    const content::FrontEndScreenBundle& bundle)
{
    std::vector<RetailFrontEndButton> buttons;
    const auto visit = [&buttons](const auto& self,
                           const asset::FrontendWidgetIR& widget) -> void {
        // Match the compositor's inherited visibility: a hidden parent hides
        // its whole subtree, so descendants cannot acquire selection ordinals.
        if (!widget.visible)
            return;
        if (frontend::presentation::IsSelectableRetailButton(widget))
        {
            std::optional<content::FrontEndScreenKey> target;
            if (widget.identifier == "newagent")
                target = content::FrontEndScreenKey::CreateAgent;
            else if (widget.identifier == "loadagent")
                target = content::FrontEndScreenKey::LoadAgent;
            buttons.push_back(RetailFrontEndButton{
                .identifier = widget.identifier,
                .target = target,
                .rectangle = widget.rectangle,
            });
        }
        for (const auto& child : widget.children)
            self(self, child);
    };
    visit(visit, bundle.widget_document().root);
    return buttons;
}

std::optional<std::uint32_t> OmegaApp::RetailButtonAtPointer(
    const std::span<const RetailFrontEndButton> buttons,
    const PreviewPointerSample& pointer) noexcept
{
    const auto point = MapPanelPointer(pointer,
        frontend::presentation::kRetailFrontEndFrameWidth,
        frontend::presentation::kRetailFrontEndFrameHeight);
    if (!point)
        return std::nullopt;
    for (std::size_t i = 0U; i < buttons.size(); ++i)
    {
        if (frontend::presentation::RetailWidgetContainsRasterPoint(
                buttons[i].rectangle, point->x, point->y))
            return static_cast<std::uint32_t>(i);
    }
    return std::nullopt;
}

bool OmegaApp::PublishPcAgentMenu(const PcAgentMenu& page, const std::uint32_t selection)
{
    constexpr auto screen = content::FrontEndScreenKey::LoadAgent;
    const auto* const bundle = CachedRetailBundleForScreen(screen);
    const auto rows = ProjectPcAgentRows(page, front_end_startup_model_);
    if (!bundle || selection >= rows.count)
        return false;
    const auto buttons = RetailScreenSelectableButtons(*bundle);
    if (buttons.size() < rows.count || buttons[selection].identifier.empty())
        return false;

    bool animated = false;
    if (ComposeRetailScreenPresentation(*bundle, buttons[selection].identifier,
            retail_animation_tick_, animated, &page) !=
        frontend::presentation::RetailFrontEndPresentOutcome::Published)
        return false;
    pc_agent_menu_ = page;
    retail_screen_has_animation_ = animated;
    retail_nav_ = {.screen = screen, .selected = selection};
    retail_composed_nav_ = retail_nav_;
    return true;
}

bool OmegaApp::HandlePcAgentInput(
    const frontend::presentation::RetailFrontEndNavInput& input,
    const PreviewPointerSample* const pointer) noexcept
{
    const bool click = pointer && pointer->pressed &&
        input == frontend::presentation::RetailFrontEndNavInput{};
    if (!input.accept && !input.back && !click)
        return false; // Hover, directional input and animation stay with the compositor.
    if (input.back && pc_agent_menu_.page == PcAgentPage::Profiles)
        return false; // Back to the title.

    try
    {
        auto next = pc_agent_menu_;
        auto row = retail_nav_.selected;
        if (click)
        {
            const auto* bundle = CachedRetailBundleForScreen(retail_nav_.screen);
            if (!bundle)
                return true;
            const auto hit = RetailButtonAtPointer(RetailScreenSelectableButtons(*bundle), *pointer);
            if (!hit)
                return true;
            row = *hit;
        }
        if (row >= ProjectPcAgentRows(next, front_end_startup_model_).count)
            return true;

        std::uint32_t selected = 0U;
        if (input.back || next.page == PcAgentPage::Unavailable ||
            (next.page == PcAgentPage::Confirm && row == 0U))
        {
            if (next.page == PcAgentPage::Confirm && next.owner)
            {
                selected = next.character_slot;
                next.page = PcAgentPage::Characters;
                next.resume_level.reset();
            }
            else
            {
                selected = next.profile_slot;
                next = {};
            }
        }
        else if (next.page == PcAgentPage::Profiles)
        {
            next.profile_slot = row;
            if (front_end_startup_model_.total_profiles == 0U)
                next.page = PcAgentPage::Confirm;
            else
            {
                next.owner = front_end_startup_model_.profiles[row].id;
                const auto catalog = native_persistence_->characters().ListBounded(
                    *next.owner, kFrontEndMaximumCharacters);
                next.page = PcAgentPage::Unavailable;
                if (catalog)
                {
                    if (const auto projected = MakeFrontEndCharacterStartupModel(*catalog))
                    {
                        next.characters = *projected;
                        next.page = PcAgentPage::Characters;
                    }
                }
            }
        }
        else if (next.page == PcAgentPage::Characters)
        {
            next.character_slot = row;
            next.page = PcAgentPage::Confirm; // Always open on Back.
            if (next.characters.total_characters != 0U && sandbox_3d_active())
            {
                const auto level = runtime::checkpoint::CanonicalLevel(
                    diagnostic_scene_presentation_->sandbox->active_level_code);
                static_assert(content::kMaxRetailLevelCodeLength <= kFrontEndLabelCells);
                if (!level.empty() && level.size() <= content::kMaxRetailLevelCodeLength)
                {
                    auto& label = next.resume_level.emplace();
                    std::copy(level.begin(), level.end(), label.cells.begin());
                    label.length = static_cast<std::uint8_t>(level.size());
                    if (!ReadPcAgentCheckpoint(next))
                        next.resume_level.reset();
                }
            }
        }
        else if (next.page == PcAgentPage::Confirm && (row == 1U || row == 2U))
        {
            if (StartPcAgent(next, row == 2U))
                return true;
            next = {.page = PcAgentPage::Unavailable};
        }
        if (!PublishPcAgentMenu(next, selected) && log_)
            log_->Warning("presentation", "PC agent page unavailable");
    }
    catch (...)
    {
        // Do not retry a failed command on an idle frame or expose identities.
        try
        {
            static_cast<void>(PublishPcAgentMenu({.page = PcAgentPage::Unavailable}, 0U));
        }
        catch (...)
        {
        }
    }
    return true;
}

bool OmegaApp::ResetPcAgentScene(const std::string_view level)
{
    // Reject a fallback before it can replace the mounted scene. The switch
    // copies the code before changing any of the caller's scene storage.
    return SwitchSandboxLevel(level, true).has_value();
}

std::optional<SandboxCheckpoint> OmegaApp::ReadPcAgentCheckpoint(const PcAgentMenu& page) const
{
    if (!pc_agents_enabled_ || !native_persistence_ || !sandbox_3d_active() ||
        mp_host_port_ || mp_join_target_ || page.page != PcAgentPage::Confirm ||
        !page.owner || !page.resume_level ||
        ProjectPcAgentRows(page, front_end_startup_model_).count != 3U)
        return std::nullopt;

    const auto& sandbox = *diagnostic_scene_presentation_->sandbox;
    const auto level = runtime::checkpoint::CanonicalLevel(sandbox.active_level_code);
    const auto& label = *page.resume_level;
    if (level.empty() || level != std::string_view{label.cells.data(), label.length} ||
        !sandbox.HasMountedGeometry() || !sandbox.checkpoint_scene || !sandbox.mission_graph)
        return std::nullopt;

    // The validated catalog projection supplies both IDs. Never look at
    // guest records or the previous player's in-memory session copy.
    const auto live = SnapshotCheckpoint(sandbox);
    auto disk = ReadSandboxCheckpoint(native_persistence_->database(), SandboxCheckpointContext{
        .level = level,
        .owner = {*page.owner, page.characters.characters[page.character_slot].id},
        .scene = *sandbox.checkpoint_scene,
        .live = live,
        .graph = *sandbox.mission_graph,
        .cover = sandbox.cover_segments,
        .alternate_start = sandbox.alternate_start,
    });
    if (!disk)
        return std::nullopt;
    return std::move(*disk);
}

bool OmegaApp::StartPcAgent(const PcAgentMenu& confirmed, const bool resume)
{
    if (!pc_agents_enabled_ || !RetailPreviewActive() || !sandbox_3d_active() ||
        !diagnostic_scene_presentation_->sandbox->HasMountedGeometry() ||
        !native_persistence_ || mp_host_port_ || mp_join_target_ ||
        confirmed.page != PcAgentPage::Confirm ||
        ProjectPcAgentRows(confirmed, front_end_startup_model_).count < (resume ? 3U : 2U))
        return false;

    // Check the catalog again. Never apply a previous page's ordinal to a
    // changed list or let a missing slot turn into an implicit creation.
    const auto owners = native_persistence_->profiles().ListBounded(kFrontEndMaximumProfiles);
    if (!owners)
        return false;
    const auto model = MakeFrontEndStartupModel(*owners);
    if (!model || *model != front_end_startup_model_)
        return false;
    if (confirmed.owner)
    {
        const auto records = native_persistence_->characters().ListBounded(
            *confirmed.owner, kFrontEndMaximumCharacters);
        if (!records)
            return false;
        const auto current = MakeFrontEndCharacterStartupModel(*records);
        if (!current || *current != confirmed.characters)
            return false;
    }

    // A slot can change after the list appeared. Refuse the request before
    // switching scenes or confirming either record if it is no longer valid.
    auto saved = resume ? ReadPcAgentCheckpoint(confirmed) : std::nullopt;
    if (resume && !saved)
        return false;

    // Stage a safe return page before changing owners. A subsequent player
    // must start from a fresh scene, not from the previous owner's inventory.
    if (!TryAdoptRetailScreen(content::FrontEndScreenKey::Title))
        return false;
    pc_agent_menu_ = {};
    if (pc_agent_has_played_)
    {
        if (!ResetPcAgentScene(diagnostic_scene_presentation_->sandbox->active_level_code))
            return false;
        // Rebuild the candidate against this fresh scene and mission graph.
        if (resume)
        {
            saved = ReadPcAgentCheckpoint(confirmed);
            if (!saved)
                return false;
        }
    }

    const auto owner = static_cast<FrontEndProfileSlot>(confirmed.profile_slot);
    const auto character = static_cast<FrontEndCharacterSlot>(confirmed.character_slot);
    using Command = FrontEndCommandType;
    if (!confirmed.owner && !ApplyFrontEndCommand({.type = Command::CreateProfileOwner}))
        return false;
    if (!ApplyFrontEndCommand({.type = Command::ConfirmProfileOwner, .profile_slot = owner}) ||
        !ActiveProfileIsConfirmed() || (confirmed.owner && active_profile_id_ != confirmed.owner) ||
        front_end_character_startup_model_ != confirmed.characters)
        return false;
    const bool create = confirmed.characters.total_characters == 0U;
    if (create && !ApplyFrontEndCommand({.type = Command::CreateAgent, .profile_slot = owner}))
        return false;
    if (!ApplyFrontEndCommand({.type = Command::ConfirmAgent, .profile_slot = owner,
            .character_slot = character}) || !ActiveCharacterIsConfirmed())
        return false;

    const FrontEndState briefing{
        .mode = FrontEndMode::BriefingRoom,
        .selected_main_row = create ? FrontEndMainRow::CreateAgent : FrontEndMainRow::LoadAgent,
        .selected_profile_slot = owner,
        .selected_character_slot = character,
    };
    const auto deployment = ReduceFrontEnd(briefing, {.primary_pressed = true},
        front_end_startup_model_.visible_profiles, CurrentFrontEndCapabilities(),
        ActiveProfileIsConfirmed(), front_end_character_startup_model_.visible_characters,
        ActiveCharacterIsConfirmed());
    if (deployment.command.type != Command::StartCampaign ||
        deployment.state.mode != FrontEndMode::DiagnosticPlay)
        return false;
    if (saved)
    {
        const SandboxCheckpointOwner expected{
            confirmed.owner, confirmed.characters.characters[confirmed.character_slot].id};
        if (CurrentCheckpointOwner() != expected)
            return false;
        // Any later failure must force the next launch through a fresh scene.
        // Keep the title active until the restore and deployment both succeed.
        pc_agent_has_played_ = true;
        auto& sandbox = *diagnostic_scene_presentation_->sandbox;
        sandbox.level_preview_seconds = 0.0F;
        sandbox.checkpoint_seconds = 2.5F;
        sandbox.checkpoint_status = "PC CHECKPOINT LOADED";
        if (!ApplySandboxCheckpoint(sandbox, *saved))
            return false;
        sandbox.saved_checkpoint = *saved;
        sandbox.checkpoint_owner = expected;
    }
    if (!ApplyFrontEndCommand(deployment.command))
        return false;
    front_end_state_ = deployment.state;
    pc_agent_has_played_ = true;
    sdl_input_->RequestControlReset();
    return true;
}

bool OmegaApp::UpdateRetailFrontEndPresentation(
    const frontend::presentation::RetailFrontEndNavInput& input,
    const PreviewPointerSample* const pointer,
    const std::optional<std::chrono::nanoseconds> elapsed) noexcept
{
    if (!RetailPreviewActive() || !host_)
        return false;

    bool explicit_attempt = false;
    try
    {
        // Keep all candidate state local until these exact pixels publish.
        auto proposed = retail_nav_;
        auto command = input;
        bool options = false;
        std::uint32_t button_count = 0U;
        std::optional<content::FrontEndScreenKey> button_target;
        if (const auto* const current =
                CachedRetailBundleForScreen(retail_nav_.screen))
        {
            const auto buttons = RetailScreenSelectableButtons(*current);
            button_count = static_cast<std::uint32_t>(buttons.size());
            if (pc_agents_enabled_ && proposed.screen == content::FrontEndScreenKey::LoadAgent)
            {
                const auto rows = ProjectPcAgentRows(pc_agent_menu_, front_end_startup_model_);
                button_count = std::min(button_count, rows.count);
            }
            if (pointer && input == frontend::presentation::RetailFrontEndNavInput{})
            {
                if (const auto hit = RetailButtonAtPointer(buttons, *pointer);
                    hit && *hit < button_count)
                {
                    proposed.selected = *hit;
                    command.accept = pointer->pressed;
                }
            }
            if (proposed.selected < buttons.size())
            {
                const auto& button = buttons[proposed.selected];
                button_target = button.target;
                options = proposed.screen == content::FrontEndScreenKey::Title &&
                    command.accept && !command.back && button.identifier == "options";
            }
        }

        const bool probe =
            frontend::presentation::ShouldProbeRetailAcceptTarget(
                proposed, command, button_target);
        explicit_attempt = probe;
        bool target_bundle_is_loaded = false;
        if (probe)
        {
            target_bundle_is_loaded =
                LoadRetailBundleForScreen(*button_target) != nullptr;
        }
        const bool load_attempt_failed = probe && !target_bundle_is_loaded;

        const frontend::presentation::RetailFrontEndNavState candidate =
            frontend::presentation::PlanRetailFrontEndNavCandidate(
                load_attempt_failed ? retail_nav_ : proposed, command, button_count, button_target,
                target_bundle_is_loaded);

        const bool nav_unchanged = retail_front_end_ready_ &&
            retail_composed_nav_.has_value() &&
            *retail_composed_nav_ == candidate;
        // This project clock shares the configured tick duration, never the
        // gameplay accumulator. Slow frames may advance several ticks but
        // compose only once. Fast frames retain fractional time without a
        // second GPU upload unless input changes the displayed selection.
        auto remainder = retail_animation_remainder_;
        std::uint64_t steps = 1U;
        if (elapsed)
        {
            const auto config = frame_scheduler_->Snapshot().config;
            const auto delta = std::clamp(*elapsed, std::chrono::nanoseconds::zero(),
                config.max_frame_delta);
            // The validated step and maximum delta bound the sum, even for
            // an extreme host timestamp or a suspended window.
            const auto total = remainder + delta;
            steps = static_cast<std::uint64_t>(total / config.simulation_step);
            remainder = total % config.simulation_step;
        }
        constexpr auto last_tick = std::numeric_limits<std::uint32_t>::max();
        const auto candidate_tick = retail_animation_tick_ +
            static_cast<std::uint32_t>(std::min<std::uint64_t>(
                steps, last_tick - retail_animation_tick_));
        if (candidate_tick == last_tick)
            remainder = {};
        if (nav_unchanged &&
            (!retail_screen_has_animation_ || candidate_tick == retail_animation_tick_))
        {
            if (retail_screen_has_animation_)
                retail_animation_remainder_ = remainder;
            explicit_attempt = false;
            if (load_attempt_failed)
                log_->Warning(
                    "presentation", kRetailScreenChangeFailedWarning);
            return options;
        }

        frontend::presentation::RetailFrontEndPresentOutcome outcome =
            frontend::presentation::RetailFrontEndPresentOutcome::
                BundleUnavailable;
        bool candidate_has_animation = false;
        if (const auto* const candidate_bundle =
                CachedRetailBundleForScreen(candidate.screen))
        {
            const auto buttons =
                RetailScreenSelectableButtons(*candidate_bundle);
            std::string_view selected_identifier;
            if (candidate.selected < buttons.size())
                selected_identifier = buttons[candidate.selected].identifier;

            outcome = ComposeRetailScreenPresentation(*candidate_bundle,
                selected_identifier, candidate_tick,
                candidate_has_animation);
        }

        const frontend::presentation::RetailFrontEndNavCommit commit =
            frontend::presentation::ResolveRetailFrontEndNavCommit(
                retail_nav_, candidate, outcome, explicit_attempt);
        if (commit.commit)
        {
            retail_animation_tick_ = candidate_tick;
            retail_animation_remainder_ = candidate_has_animation
                ? remainder : std::chrono::nanoseconds{};
            retail_screen_has_animation_ = candidate_has_animation;
            retail_nav_ = commit.nav;
            retail_composed_nav_ = commit.nav;
            if (commit.nav.screen != content::FrontEndScreenKey::LoadAgent)
                pc_agent_menu_ = {};
        }

        const bool warn_now = load_attempt_failed || commit.warn;
        explicit_attempt = false;
        if (warn_now)
            log_->Warning("presentation", kRetailScreenChangeFailedWarning);
        return options && commit.commit;
    }
    catch (...)
    {
        if (explicit_attempt)
        {
            try
            {
                log_->Warning(
                    "presentation", kRetailScreenChangeFailedWarning);
            }
            catch (...)
            {
            }
        }
    }
    return false;
}

frontend::presentation::RetailFrontEndPresentOutcome
OmegaApp::ComposeRetailScreenPresentation(
    const content::FrontEndScreenBundle& bundle,
    const std::string_view selected_identifier,
    const std::uint32_t animation_tick, bool& out_has_animation,
    const PcAgentMenu* const candidate_page) noexcept
{
    if (!host_)
        return frontend::presentation::RetailFrontEndPresentOutcome::PublishFailed;

    // [game thread only] Borrow the app-owned pool for this synchronous decoded
    // preview compose. No executor or frame data survives the final idle join.
    frontend::presentation::RetailFrontEndRasterExecutor raster_executor;
    if (jobs_ != nullptr && jobs_->worker_count() > 1U)
    {
        raster_executor.context = jobs_.get();
        raster_executor.dispatch = [](void* const context,
            const std::uint32_t band_count,
            const frontend::presentation::RetailFrontEndRasterExecutor::Work work,
            void* const work_context) noexcept
        {
            auto& jobs = *static_cast<runtime::JobService*>(context);
            if (band_count == 0U)
                return;

            for (std::uint32_t band = 1U; band < band_count; ++band)
            {
                try
                {
                    if (jobs.Submit([work, work_context, band]() noexcept
                            { work(work_context, band); }))
                        continue;
                }
                catch (...)
                {
                    // Callable/queue allocation can fail before acceptance.
                }
                // Rejection never queues a task, so this band still runs once.
                work(work_context, band);
            }
            work(work_context, 0U);
            // Also joins each task's return, without a separate borrowed latch.
            jobs.WaitForIdle();
        };
    }

    // The preview borrows only projected startup labels. Empty slots keep
    // their positions and the synchronous compose cannot retain these views.
    constexpr std::string_view prefix = "PC 1 ";
    static_assert(kFrontEndVisibleProfiles <= 9U);
    constexpr auto row_size = frontend::presentation::kPcProfileLabelMaxBytes;
    static_assert(prefix.size() + kFrontEndLabelCells + 3U <= row_size);
    std::array<std::array<char, row_size>, kFrontEndVisibleProfiles> pc_rows{};
    std::array<std::string_view, kFrontEndVisibleProfiles> pc_profile_labels{};
    PcAgentRows choices{};
    if (pc_agents_enabled_ && bundle.key() == content::FrontEndScreenKey::LoadAgent)
    {
        choices = ProjectPcAgentRows(candidate_page ? *candidate_page : pc_agent_menu_,
            front_end_startup_model_);
        if (!choices.count || choices.count > pc_profile_labels.size())
            return frontend::presentation::RetailFrontEndPresentOutcome::ComposeFailed;
        for (std::size_t slot = 0; slot < choices.count; ++slot)
            pc_profile_labels[slot] = choices.Label(slot);
    }
    else if (bundle.key() == content::FrontEndScreenKey::LoadAgent)
    {
        const auto& model = front_end_startup_model_;
        const auto count = std::min<std::size_t>(
            {model.profiles.size(), model.visible_profiles, model.total_profiles});
        for (std::size_t slot = 0U; slot < count; ++slot)
        {
            const auto& profile = model.profiles[slot];
            const auto& label = profile.label;
            if (!profile.id || label.length == 0U || label.length > label.cells.size())
                continue;

            auto& row = pc_rows[slot];
            auto* end = std::copy(prefix.begin(), prefix.end(), row.data());
            row[3] = static_cast<char>('1' + slot);
            end = std::copy_n(label.cells.begin(), label.length, end);
            if (label.truncated)
                end = std::fill_n(end, 3U, '.');
            pc_profile_labels[slot] = std::string_view(
                row.data(), static_cast<std::size_t>(end - row.data()));
        }
    }

    frontend::presentation::RetailFrontEndFrameDiagnostics diagnostics;
    const auto frame = frontend::presentation::ComposeRetailFrontEndFrame(
        bundle, {}, &diagnostics, selected_identifier, animation_tick,
        raster_executor, pc_profile_labels);
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const char* const frontend_trace = std::getenv("OPENOMEGA_FRONTEND_TRACE");
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
    if (frontend_trace != nullptr)
    {
        // Identity-free aggregate tally (no owner strings/members): a durable,
        // rebuild-free inspection of which compositor code paths fired.
        log_->Info("presentation",
            "frontend-trace nodes=" +
                std::to_string(diagnostics.visual_nodes_visited) +
                " ie_tris=" + std::to_string(diagnostics.ie_triangles_emitted) +
                " alt_plane=" + std::to_string(diagnostics.alternate_plane_triangles) +
                " backdrop=" +
                std::to_string(diagnostics.shared_backdrop_triangles) +
                " skip_oob=" +
                std::to_string(diagnostics.triangles_skipped_out_of_range) +
                " skip_nonfinite=" +
                std::to_string(diagnostics.triangles_skipped_non_finite) +
                " skip_degenerate=" +
                std::to_string(diagnostics.triangles_skipped_degenerate) +
                " text_widgets=" +
                std::to_string(diagnostics.text_widgets_seen) + " str_ok=" +
                std::to_string(diagnostics.strings_resolved) + " pc_labels=" +
                std::to_string(diagnostics.pc_labels_resolved) + " str_miss=" +
                std::to_string(diagnostics.strings_missing) + " font_ok=" +
                std::to_string(diagnostics.fonts_resolved) + " font_miss=" +
                std::to_string(diagnostics.fonts_missing) + " layout_fail=" +
                std::to_string(diagnostics.text_layouts_failed) + " glyph_quads=" +
                std::to_string(diagnostics.glyph_quads_emitted) + " anim_nodes=" +
                std::to_string(diagnostics.animated_nodes) + " total_tris=" +
                std::to_string(diagnostics.total_triangles) + " frame=" +
                std::to_string(diagnostics.frame_width) + "x" +
                std::to_string(diagnostics.frame_height));
    }
    if (!frame)
    {
        if (frontend_trace != nullptr)
        {
            log_->Info("presentation",
                "frontend-trace compose_failed code=" +
                    std::to_string(static_cast<unsigned>(frame.error())));
        }
        return frontend::presentation::RetailFrontEndPresentOutcome::ComposeFailed;
    }

    // A text substitution alone is insufficient. Every actionable row must
    // also have produced on-canvas glyph geometry in this candidate frame.
    if (choices.count && diagnostics.pc_labels_emitted != choices.count)
        return frontend::presentation::RetailFrontEndPresentOutcome::ComposeFailed;
    const runtime::Rgba8TextureUploadView upload{
        .width = frame->width,
        .height = frame->height,
        .pixels = std::as_bytes(std::span<const std::uint8_t>(frame->pixels)),
    };
    if (!PublishRetailFrontEndFrame(upload))
        return frontend::presentation::RetailFrontEndPresentOutcome::PublishFailed;

    out_has_animation = diagnostics.animated_nodes > 0U;
    return frontend::presentation::RetailFrontEndPresentOutcome::Published;
}

bool OmegaApp::PublishRetailFrontEndFrame(
    const runtime::Rgba8TextureUploadView upload) noexcept
{
    // Every retail frame has the fixed compositor extent. Once the first frame
    // owns a resident texture and draw command, animated ticks can replace its
    // pixels in place: creating a new GPU texture, rebuilding the identical
    // full-screen draw list, and releasing the prior texture used to force a
    // wait-for-idle cycle on every animated frame.
    if (retail_front_end_texture_valid_)
    {
        const auto updated =
            host_->UpdateRgba8Texture(retail_front_end_texture_, upload);
        if (!updated)
            return false;
        return true;
    }

    auto uploaded = host_->UploadRgba8Texture(upload);
    if (!uploaded)
        return false;

    constexpr runtime::RenderSourceRectQ16 full_source{
        .left = 0U,
        .top = 0U,
        .right = runtime::kNormalizedRenderExtent,
        .bottom = runtime::kNormalizedRenderExtent,
    };
    constexpr runtime::RenderTargetRectQ16 full_target{
        .left = 0U,
        .top = 0U,
        .right = runtime::kNormalizedRenderExtent,
        .bottom = runtime::kNormalizedRenderExtent,
    };
    const runtime::RenderTextureBlitCommand command{
        .texture = *uploaded,
        .source = full_source,
        .destination = full_target,
        .fit_mode = runtime::RenderTextureFitMode::Contain,
        .filter_mode = runtime::RenderTextureFilterMode::Nearest,
    };
    auto draw_list = runtime::RenderDrawList::Create(
        std::span<const runtime::RenderTextureBlitCommand>{&command, 1U});
    if (!draw_list)
    {
        // The first upload is not yet owned by a published draw list.
        static_cast<void>(host_->ReleaseTexture(*uploaded));
        return false;
    }
    // First successful compose publishes the one resident texture and the one
    // full-screen draw command reused by every later in-place update.
    retail_front_end_texture_ = *uploaded;
    retail_front_end_texture_valid_ = true;
    retail_front_end_draw_list_ = std::move(*draw_list);
    // Log once on the first successful compose; recompose runs every frame for an
    // animated screen, so the per-compose detail lives behind OPENOMEGA_FRONTEND_TRACE.
    if (!retail_front_end_ready_)
        log_->Info("presentation",
            "experimental decoded front-end preview composited");
    retail_front_end_ready_ = true;
    return true;
}

std::expected<void, std::string> OmegaApp::DeployDiagnosticMission()
{
    const auto deployed = gameplay::AdvanceDiagnosticMissionLifecycle(
        diagnostic_mission_lifecycle_state_,
        gameplay::DiagnosticMissionEvent::Deploy);
    if (!deployed || !deployed->reset_gameplay_now ||
        deployed->enter_briefing_now)
    {
        return std::unexpected(
            std::string{"diagnostic mission deploy evaluation failed"});
    }
    if (simulation_->ResetPosition(
            debug_locomotion_entity_, simulation::Position3{}) !=
        simulation::PositionResetResult::Reset)
    {
        return std::unexpected(
            std::string{"diagnostic actor reset failed"});
    }

    diagnostic_proximity_trigger_state_ = {};
    diagnostic_target_fire_state_ = {};
    diagnostic_mission_lifecycle_state_ = deployed->state;
    debug_target_held_ = false;
    debug_fire_pressed_ = false;
    return {};
}

std::expected<void, std::string> OmegaApp::ApplyFrontEndCommand(
    const FrontEndCommand command,
    const FrontEndCommandPreparation preparation)
{
    if (preparation == FrontEndCommandPreparation::ProjectDiagnosticLaunch &&
        command.type != FrontEndCommandType::StartDiagnosticCampaign)
    {
        return std::unexpected(
            std::string{"project diagnostic launch command is invalid"});
    }
    if (command.type == FrontEndCommandType::CreateFirstProfile)
    {
        if (command.profile_slot != FrontEndProfileSlot::First)
        {
            return std::unexpected(
                std::string{"first profile command selected an invalid slot"});
        }
        return CreateFirstProfile();
    }
    if (command.type == FrontEndCommandType::CreateFirstCharacter)
    {
        if (command.character_slot != FrontEndCharacterSlot::First)
        {
            return std::unexpected(std::string{
                "first character command selected an invalid slot"});
        }
        return CreateFirstCharacter();
    }
    if (command.type == FrontEndCommandType::SetActiveCharacter)
    {
        constexpr std::string_view confirmation_failure_prefix =
            "active character confirmation failed: ";
        const auto confirmation_failure = [confirmation_failure_prefix](
                                              const ActiveCharacterConfirmationErrorCode code) {
            return std::string(confirmation_failure_prefix) +
                   std::string(ActiveCharacterConfirmationErrorCodeName(code));
        };
        if (native_persistence_ == nullptr || !ActiveProfileIsConfirmed())
        {
            return std::unexpected(confirmation_failure(
                ActiveCharacterConfirmationErrorCode::ActiveProfileRequired));
        }
        const std::size_t slot =
            static_cast<std::size_t>(command.character_slot);
        if (slot >= kFrontEndVisibleCharacters ||
            slot >= front_end_character_startup_model_.visible_characters ||
            slot >= front_end_character_startup_model_.total_characters)
        {
            return std::unexpected(confirmation_failure(
                ActiveCharacterConfirmationErrorCode::CharacterNotFound));
        }
        const auto& character_id =
            front_end_character_startup_model_.characters[slot].id;
        if (!character_id)
        {
            return std::unexpected(confirmation_failure(
                ActiveCharacterConfirmationErrorCode::CharacterNotFound));
        }
        auto confirmed = native_persistence_->ConfirmActiveCharacter(
            *active_profile_id_, *character_id);
        if (!confirmed)
            return std::unexpected(confirmation_failure(confirmed.error().code));
        active_character_id_ = *character_id;
        DiscardOtherOwnerCheckpoint();
        TryRefreshBriefingRoomFromPersistence();
        return {};
    }
    if (command.type == FrontEndCommandType::StartDiagnosticCampaign)
    {
        if (command.profile_slot != FrontEndProfileSlot::First)
        {
            return std::unexpected(std::string{
                "diagnostic campaign start selected an invalid slot"});
        }
        if (preparation ==
            FrontEndCommandPreparation::ProjectDiagnosticLaunch)
        {
            return DeployDiagnosticMission();
        }
        // Only private renderer/capture tests can construct OmegaApp without
        // NativePersistence. Production Create always owns the persistence
        // boundary, so this compatibility seam cannot bypass the runtime
        // active-profile prerequisite.
        if (native_persistence_ == nullptr)
            return {};

        constexpr std::string_view start_failure_prefix =
            "game session start failed: ";
        const auto start_failure = [start_failure_prefix](
                                       const GameSessionStartErrorCode code) {
            return std::string(start_failure_prefix) +
                   std::string(GameSessionStartErrorCodeName(code));
        };
        if (!ActiveProfileIsConfirmed())
        {
            return std::unexpected(start_failure(
                GameSessionStartErrorCode::ActiveProfileRequired));
        }
        if (!ActiveCharacterIsConfirmed())
        {
            return std::unexpected(start_failure(
                GameSessionStartErrorCode::ActiveCharacterRequired));
        }

        // ActiveProfileIsConfirmed resolves this same identity against the
        // current bounded startup model on the serialized game thread.
        auto prepared = native_persistence_->PrepareGameSessionStart(
            *active_profile_id_, *active_character_id_);
        if (!prepared)
            return std::unexpected(start_failure(prepared.error().code));
        return DeployDiagnosticMission();
    }
    if (command.type != FrontEndCommandType::SetActiveProfile)
        return {};

    constexpr std::string_view confirmation_failure_prefix =
        "active profile confirmation failed: ";
    const auto confirmation_failure = [confirmation_failure_prefix](
                                          const ActiveProfileConfirmationErrorCode code) {
        return std::string(confirmation_failure_prefix) +
               std::string(ActiveProfileConfirmationErrorCodeName(code));
    };

    const std::size_t slot = static_cast<std::size_t>(command.profile_slot);
    if (slot >= kFrontEndVisibleProfiles || slot >= front_end_startup_model_.visible_profiles ||
        slot >= front_end_startup_model_.total_profiles)
    {
        return std::unexpected(confirmation_failure(
            ActiveProfileConfirmationErrorCode::ProfileNotFound));
    }

    const std::optional<profiles::ProfileId>& profile_id = front_end_startup_model_.profiles[slot].id;
    if (!profile_id || native_persistence_ == nullptr)
    {
        return std::unexpected(confirmation_failure(
            ActiveProfileConfirmationErrorCode::ProfileNotFound));
    }

    auto live_characters = native_persistence_->characters().ListBounded(
        *profile_id, kFrontEndMaximumCharacters);
    if (!live_characters)
    {
        return std::unexpected(
            "character catalog selection failed: " +
            std::string(profiles::CharacterCatalogErrorCodeName(
                live_characters.error().code)));
    }
    const auto projected_characters =
        MakeFrontEndCharacterStartupModel(*live_characters);
    if (!projected_characters)
    {
        return std::unexpected(
            "character projection failed: " +
            std::string(FrontEndModelErrorMessage(
                projected_characters.error())));
    }

    const bool can_create_first_character =
        projected_characters->total_characters == 0U;
    auto built_character_presentation = BuildCharacterPresentation(
        *projected_characters,
        FrontEndCapabilities{
            .supports_character_selection = true,
            .can_create_first_character = can_create_first_character,
        });
    if (!built_character_presentation)
        return std::unexpected(built_character_presentation.error());
    std::optional<CharacterPresentation> next_character_presentation{
        std::in_place, std::move(*built_character_presentation)};

    std::optional<CharacterPresentation> next_first_character_presentation;
    if (can_create_first_character)
    {
        const std::array preview_characters{
            profiles::CharacterSummary{
                .id = kFirstCharacterId,
                .metadata = profiles::CharacterMetadata{
                    .display_name =
                        std::string{kFrontEndFirstCharacterDisplayName},
                    .created_unix_milliseconds = 0U,
                    .modified_unix_milliseconds = 0U,
                },
                .metadata_revision = 1U,
            },
        };
        const auto preview_model =
            MakeFrontEndCharacterStartupModel(preview_characters);
        if (!preview_model)
        {
            ReleaseCharacterPresentation(next_character_presentation);
            return std::unexpected(
                std::string{"first character preview projection failed"});
        }
        auto built_preview = BuildCharacterPresentation(
            *preview_model,
            FrontEndCapabilities{.supports_character_selection = true});
        if (!built_preview)
        {
            ReleaseCharacterPresentation(next_character_presentation);
            return std::unexpected(built_preview.error());
        }
        next_first_character_presentation.emplace(
            std::move(*built_preview));
    }

    auto confirmed = native_persistence_->ConfirmActiveProfile(*profile_id);
    if (!confirmed)
    {
        ReleaseCharacterPresentation(next_first_character_presentation);
        ReleaseCharacterPresentation(next_character_presentation);
        return std::unexpected(confirmation_failure(confirmed.error().code));
    }

    ReleaseCharacterPresentation(first_character_presentation_);
    ReleaseCharacterPresentation(character_presentation_);
    character_presentation_ = std::move(next_character_presentation);
    first_character_presentation_ =
        std::move(next_first_character_presentation);
    front_end_character_startup_model_ = *projected_characters;
    can_create_first_character_ = can_create_first_character;
    active_profile_id_ = *profile_id;
    active_character_id_.reset();
    DiscardOtherOwnerCheckpoint();
    try
    {
        if (telemetry_and_panel_state_ != nullptr)
        {
            telemetry_and_panel_state_->briefing_room_session.UpdateCampaignProgress(
                profiles::CampaignProgressState{});
        }
    }
    catch (...)
    {
    }
    return {};
}

std::expected<void, std::string> OmegaApp::RefreshDiagnosticActorDrawList(
    const std::optional<runtime::PointerPositionQ16>& pointer_position)
{
    if (simulation_ == nullptr)
    {
        return std::unexpected(
            std::string{"diagnostic actor position is unavailable"});
    }
    const std::optional<simulation::Position3> position =
        simulation_->PositionOf(debug_locomotion_entity_);
    if (!position)
    {
        return std::unexpected(
            std::string{"diagnostic actor position is unavailable"});
    }

    constexpr runtime::RenderSourceRectQ16 full_source{
        .left = 0U,
        .top = 0U,
        .right = runtime::kNormalizedRenderExtent,
        .bottom = runtime::kNormalizedRenderExtent,
    };
    // Fixed worst case: base, actor, one objective-or-target marker, two target bars, and fire.
    std::array<runtime::RenderTextureBlitCommand, 6U> commands{};
    const std::span<const runtime::RenderTextureBlitCommand> base_commands =
        diagnostic_hidden_draw_list_.commands();
    if (base_commands.size() > 1U)
    {
        return std::unexpected(
            std::string{"diagnostic actor draw-list creation failed"});
    }

    std::size_t command_count = 0U;
    if (!base_commands.empty())
        commands[command_count++] = base_commands.front();
    commands[command_count++] = runtime::RenderTextureBlitCommand{
        .texture = diagnostic_actor_marker_texture_,
        .source = full_source,
        .destination =
            PlanProjectDiagnosticActorMarkerDestination(*position),
        .fit_mode = runtime::RenderTextureFitMode::Stretch,
        .filter_mode = runtime::RenderTextureFilterMode::Nearest,
    };
    const std::size_t overlay_command_offset = command_count;
    const auto objective_destination =
        PlanProjectDiagnosticObjectiveMarkerDestination(
            diagnostic_proximity_trigger_state_);
    if (objective_destination)
    {
        commands[command_count++] = runtime::RenderTextureBlitCommand{
            .texture = diagnostic_actor_marker_texture_,
            .source = full_source,
            .destination = *objective_destination,
            .fit_mode = runtime::RenderTextureFitMode::Stretch,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        };
    }
    const auto target_destination =
        PlanProjectDiagnosticTargetMarkerDestination(
            diagnostic_proximity_trigger_state_, diagnostic_target_fire_state_);
    if (target_destination)
    {
        commands[command_count++] = runtime::RenderTextureBlitCommand{
            .texture = diagnostic_actor_marker_texture_,
            .source = full_source,
            .destination = *target_destination,
            .fit_mode = runtime::RenderTextureFitMode::Stretch,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        };
    }
    if (debug_target_held_)
    {
        const auto target_cue_destinations =
            PlanProjectDiagnosticTargetCueRectangles(pointer_position);
        for (const runtime::RenderTargetRectQ16 destination :
             target_cue_destinations)
        {
            commands[command_count++] = runtime::RenderTextureBlitCommand{
                .texture = diagnostic_actor_marker_texture_,
                .source = full_source,
                .destination = destination,
                .fit_mode = runtime::RenderTextureFitMode::Stretch,
                .filter_mode = runtime::RenderTextureFilterMode::Nearest,
            };
        }
    }
    if (debug_fire_pressed_)
    {
        commands[command_count++] = runtime::RenderTextureBlitCommand{
            .texture = diagnostic_actor_marker_texture_,
            .source = full_source,
            .destination =
                PlanProjectDiagnosticFireCueRectangle(pointer_position),
            .fit_mode = runtime::RenderTextureFitMode::Stretch,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        };
    }
    auto created = runtime::RenderDrawList::Create(
        std::span<const runtime::RenderTextureBlitCommand>{
            commands.data(), command_count});
    if (!created)
    {
        return std::unexpected(
            std::string{"diagnostic actor draw-list creation failed"});
    }
    auto created_scene_overlay = runtime::RenderDrawList::Create(
        std::span<const runtime::RenderTextureBlitCommand>{
            commands.data() + overlay_command_offset,
            command_count - overlay_command_offset});
    if (!created_scene_overlay)
    {
        return std::unexpected(
            std::string{"diagnostic scene overlay draw-list creation failed"});
    }

    if (diagnostic_scene_presentation_ &&
        diagnostic_scene_presentation_->sandbox.has_value())
    {
        auto refreshed_sandbox = RefreshSandbox3DDrawList();
        if (!refreshed_sandbox)
            return std::unexpected(std::move(refreshed_sandbox.error()));
    }
    else if (diagnostic_scene_presentation_ &&
             diagnostic_scene_presentation_->textured_level_scene &&
             !diagnostic_scene_presentation_->draw_list.empty())
    {
        const bool has_iso_actor =
            diagnostic_scene_presentation_->tactical_runtime != nullptr &&
            (diagnostic_scene_presentation_->tactical_runtime->iso_actor_mesh_handle.valid() ||
             diagnostic_scene_presentation_->tactical_runtime->npc_actor_variant_count > 0U);
        if (*position != diagnostic_scene_presentation_->level_scene_last_locomotion)
        {
            if (!diagnostic_scene_presentation_->active_pop_camera_index.has_value())
            {
                const float orbit_yaw = static_cast<float>(
                    std::clamp(position->x, std::int64_t{-256}, std::int64_t{256})) * 0.05F;
                const float distance_scale = std::clamp(
                    1.0F - static_cast<float>(position->z) * 0.02F, 0.35F, 2.0F);
                const auto updated_camera = FrameLevelSceneCamera(
                    diagnostic_scene_presentation_->level_scene_bounds,
                    kLevelSceneAspectRatio, orbit_yaw, distance_scale);
                if (!updated_camera)
                {
                    return std::unexpected(
                        std::string{"textured level scene transform is non-finite"});
                }
                auto applied = ApplyTexturedLevelSceneCamera(*updated_camera);
                if (!applied)
                    return applied;
            }
            else if (has_iso_actor)
            {
                auto applied = ApplyTexturedLevelSceneCamera(
                    diagnostic_scene_presentation_->camera);
                if (!applied)
                    return applied;
            }
            diagnostic_scene_presentation_->level_scene_last_locomotion = *position;
        }
        else if (has_iso_actor)
        {
            auto applied = ApplyTexturedLevelSceneCamera(
                diagnostic_scene_presentation_->camera);
            if (!applied)
                return applied;
        }
    }
    else if (diagnostic_scene_presentation_ &&
             !diagnostic_scene_presentation_->draw_list.empty())
    {
        const std::span<const runtime::RenderMeshDrawCommand> environment_commands =
            diagnostic_scene_presentation_->environment_draw_list.commands();
        if (environment_commands.size() !=
                diagnostic_scene_presentation_->environment_command_count ||
            environment_commands.size() >=
                runtime::kMaximumRenderMeshDrawsPerFrame ||
            !diagnostic_scene_presentation_->actor_mesh_handle.valid())
        {
            return std::unexpected(
                std::string{"diagnostic scene draw-list creation failed: invalid-state"});
        }

        const auto actor_object_to_clip = runtime::ComposeObjectToClip(
            diagnostic_scene_presentation_->camera,
            PlanProjectDiagnosticActorMeshTransform(*position));
        if (!actor_object_to_clip)
        {
            return std::unexpected(
                std::string{"diagnostic scene transform is non-finite"});
        }

        auto& mesh_commands = diagnostic_scene_presentation_->draw_command_scratch;
        mesh_commands.clear();
        if (mesh_commands.capacity() < environment_commands.size() + 1U)
        {
            try
            {
                mesh_commands.reserve(environment_commands.size() + 1U);
            }
            catch (const std::bad_alloc&)
            {
                return std::unexpected(
                    std::string{"diagnostic scene draw-list allocation failed"});
            }
        }
        for (const runtime::RenderMeshDrawCommand& command : environment_commands)
            mesh_commands.push_back(command);
        mesh_commands.push_back(runtime::RenderMeshDrawCommand{
            .mesh = diagnostic_scene_presentation_->actor_mesh_handle,
            .object_to_clip = *actor_object_to_clip,
            .color = kDiagnosticActorMeshColor,
            .raster_mode = runtime::RenderMeshRasterMode::Fill,
        });
        auto created_scene_draw_list = AssignValidatedRenderMeshDrawList(
            diagnostic_scene_presentation_->draw_list, mesh_commands,
            "diagnostic scene draw-list creation failed: ");
        if (!created_scene_draw_list)
        {
            return std::unexpected(std::move(created_scene_draw_list.error()));
        }
    }

    diagnostic_actor_draw_list_ = std::move(*created);
    // The sandbox refresh has already selected the overlay, including the
    // deliberately empty one used for clean scenery captures.
    if (diagnostic_scene_presentation_ && !sandbox_3d_active())
    {
        if (canonical_level_viewer_active())
        {
            // Keep the project-authored canonical level viewer 2D HUD banner
            // and suppress legacy 2D DiagnosticPlay magenta markers.
            diagnostic_scene_presentation_->overlay_draw_list =
                canonical_viewer_hud_draw_list_;
        }
        else if (diagnostic_scene_presentation_->textured_level_scene)
        {
            // Keep the textured mounted-level scene clean of legacy 2D magenta markers.
            diagnostic_scene_presentation_->overlay_draw_list = {};
        }
        else
        {
            diagnostic_scene_presentation_->overlay_draw_list =
                std::move(*created_scene_overlay);
        }
    }
    return {};
}

const runtime::RenderDrawList &OmegaApp::CurrentFrontEndDrawList() const noexcept
{
    // The decoded-data preview replaces the project developer UI only while its
    // complete publication invariant holds. RetailRequired can never satisfy
    // this predicate.
    if (RetailPreviewActive())
    {
        if (telemetry_and_panel_state_ && telemetry_and_panel_state_->pc_mp_lobby)
            return telemetry_and_panel_state_->pc_mp_lobby->draw_list;
        if (telemetry_and_panel_state_ && telemetry_and_panel_state_->pc_controls)
            return telemetry_and_panel_state_->pc_controls->draw_list;
        return retail_front_end_draw_list_;
    }

    if (telemetry_and_panel_state_ && telemetry_and_panel_state_->pc_mp_lobby)
        return telemetry_and_panel_state_->pc_mp_lobby->draw_list;

    const FrontEndView view = BuildFrontEndView(
        front_end_state_, content_stage_, front_end_startup_model_,
        active_profile_id_, front_end_character_startup_model_,
        active_character_id_);
    const std::size_t selected_main_row = static_cast<std::size_t>(view.selected_main_row);
    if (selected_main_row >= front_end_presentation_.main_draw_lists.size())
        return front_end_presentation_.main_draw_lists.front();

    switch (view.mode)
    {
    case FrontEndMode::Main:
    case FrontEndMode::AgentCreation:
    case FrontEndMode::BriefingRoom:
        return front_end_presentation_.main_draw_lists[selected_main_row];
    case FrontEndMode::Profiles:
    {
        const std::size_t profile_slot = static_cast<std::size_t>(view.selected_profile_slot);
        if (profile_slot < view.profiles.visible_profiles &&
            profile_slot < front_end_presentation_.profile_selection_draw_lists.size())
        {
            // The cue position comes only from the identifier the view resolved
            // against the model it publishes, so an unresolvable confirmation
            // simply falls back to the unmarked selection list.
            if (view.active_profile_slot &&
                front_end_presentation_.profile_active_draw_lists)
            {
                const std::size_t active_slot =
                    static_cast<std::size_t>(*view.active_profile_slot);
                if (active_slot <
                    (*front_end_presentation_.profile_active_draw_lists)[profile_slot]
                        .size())
                {
                    return (*front_end_presentation_.profile_active_draw_lists)
                        [profile_slot][active_slot];
                }
            }
            return front_end_presentation_.profile_selection_draw_lists[profile_slot];
        }
        return front_end_presentation_.profiles_draw_list;
    }
    case FrontEndMode::Characters:
    {
        if (!character_presentation_)
            return front_end_presentation_.main_draw_lists.front();
        const std::size_t character_slot =
            static_cast<std::size_t>(view.selected_character_slot);
        if (character_slot < view.characters.visible_characters &&
            character_slot <
                character_presentation_->selection_draw_lists.size())
        {
            return character_presentation_->selection_draw_lists[character_slot];
        }
        return character_presentation_->draw_list;
    }
    case FrontEndMode::Controls:
        return diagnostic_controls_draw_list_;
    case FrontEndMode::AssetTopology:
        return diagnostic_asset_topology_draw_list_;
    case FrontEndMode::DiagnosticPlay:
        if (telemetry_and_panel_state_ && telemetry_and_panel_state_->pc_controls)
            return telemetry_and_panel_state_->pc_controls->draw_list;
        if (telemetry_and_panel_state_ && telemetry_and_panel_state_->caption_strip &&
            telemetry_and_panel_state_->caption_strip->texture.valid() &&
            !telemetry_and_panel_state_->caption_overlay_draw_list.empty() &&
            (!sandbox_3d_active() ||
                (!diagnostic_scene_presentation_->sandbox->level_details_open &&
                    diagnostic_scene_presentation_->sandbox->view_mode !=
                        Sandbox3DViewMode::Scenery)))
        {
            return telemetry_and_panel_state_->caption_overlay_draw_list;
        }
        if (diagnostic_scene_presentation_ &&
            !diagnostic_scene_presentation_->draw_list.empty())
        {
            return diagnostic_scene_presentation_->overlay_draw_list;
        }
        return diagnostic_actor_draw_list_;
    }
    return front_end_presentation_.main_draw_lists.front();
}

const runtime::RenderMeshDrawList& OmegaApp::CurrentFrontEndMeshDrawList() const noexcept
{
    static const runtime::RenderMeshDrawList kEmpty{};
    if (telemetry_and_panel_state_ &&
        (telemetry_and_panel_state_->pc_controls || telemetry_and_panel_state_->pc_mp_lobby))
        return kEmpty;
    if (sandbox_3d_active() && diagnostic_scene_presentation_->sandbox->level_details_open)
        return kEmpty;
    // A live full-frame preview owns the complete presentation.
    if (RetailPreviewActive())
        return kEmpty;

    const FrontEndView view = BuildFrontEndView(
        front_end_state_, content_stage_, front_end_startup_model_,
        active_profile_id_, front_end_character_startup_model_,
        active_character_id_);
    if (view.mode != FrontEndMode::DiagnosticPlay)
        return kEmpty;
    return diagnostic_scene_presentation_
        ? diagnostic_scene_presentation_->draw_list
        : kEmpty;
}

runtime::RenderClearColorRgba8 OmegaApp::CurrentRenderClearColor() const noexcept
{
    if (!RetailPreviewActive() &&
        front_end_state_.mode == FrontEndMode::DiagnosticPlay &&
        (sandbox_3d_active() || canonical_level_viewer_active() ||
         textured_level_scene_active()))
    {
        if (diagnostic_scene_presentation_ != nullptr &&
            diagnostic_scene_presentation_->scene_clear_color.has_value())
        {
            return *diagnostic_scene_presentation_->scene_clear_color;
        }
        return kTactical3DClearColor;
    }
    return runtime::kDefaultRenderClearColor;
}

std::expected<void, std::string> OmegaApp::ApplyTexturedLevelSceneCamera(
    const asset::SceneCameraIR& updated_camera)
{
    if (diagnostic_scene_presentation_ == nullptr)
        return {};
    return ApplyTexturedLevelSceneCameraTo(*diagnostic_scene_presentation_, updated_camera);
}

std::expected<void, std::string> OmegaApp::ApplyTexturedLevelSceneCameraTo(
    DiagnosticScenePresentation& presentation,
    const asset::SceneCameraIR& updated_camera)
{
    if (!presentation.textured_level_scene || presentation.environment_draw_list.empty())
    {
        return {};
    }
    const auto updated_clip = runtime::ComposeObjectToClip(
        updated_camera, asset::kIdentityMatrix4x4IR);
    if (!updated_clip)
    {
        return std::unexpected(
            std::string{"textured level scene transform is non-finite"});
    }
    const std::span<const runtime::RenderMeshDrawCommand> existing_commands =
        presentation.environment_draw_list.commands();
    auto& mesh_commands = presentation.draw_command_scratch;
    mesh_commands.clear();
    const std::size_t desired_capacity = std::min<std::size_t>(
        runtime::kMaximumRenderMeshDrawsPerFrame, existing_commands.size() + 17U);
    if (mesh_commands.capacity() < desired_capacity)
    {
        try
        {
            mesh_commands.reserve(desired_capacity);
        }
        catch (const std::bad_alloc&)
        {
            return std::unexpected(
                std::string{"textured level scene draw-list allocation failed"});
        }
    }
    for (runtime::RenderMeshDrawCommand command : existing_commands)
    {
        command.object_to_clip = *updated_clip;
        mesh_commands.push_back(command);
    }

    // Append live ISO player + up to 16 NPC actor draw commands after environment draws
    // while keeping presentation.environment_command_count exact.
    if (presentation.tactical_runtime != nullptr &&
        (presentation.tactical_runtime->iso_actor_mesh_handle.valid() ||
         presentation.tactical_runtime->npc_actor_variant_count > 0U))
    {
        const auto& rt = *presentation.tactical_runtime;
        const runtime::RenderTextureHandle actor_tex = rt.iso_actor_texture_handle;
        if (rt.iso_actor_mesh_handle.valid() &&
            mesh_commands.size() < runtime::kMaximumRenderMeshDrawsPerFrame)
        {
            const float player_yaw = std::atan2(rt.aim_forward[0U], rt.aim_forward[1U]);
            if (const auto player_clip = runtime::ComposeObjectToClip(
                    updated_camera, MakeSandboxYawScaleTransform(
                                        rt.session.character.position, player_yaw, 1.0F, 1.0F)))
            {
                mesh_commands.push_back(runtime::RenderMeshDrawCommand{
                    .mesh = rt.iso_actor_mesh_handle,
                    .object_to_clip = *player_clip,
                    .color = kSandboxPlayerMeshColor,
                    .raster_mode = runtime::RenderMeshRasterMode::Fill,
                    .texture = actor_tex,
                });
            }
        }
        if (rt.mission_world != nullptr)
        {
            constexpr std::size_t kMaxNonSandboxActorNpcDraws = 16U;
            std::size_t npc_drawn = 0U;
            const auto& npcs = rt.mission_world->npcs();
            for (std::size_t npc_idx = 0U; npc_idx < npcs.size(); ++npc_idx)
            {
                if (npc_drawn >= kMaxNonSandboxActorNpcDraws ||
                    mesh_commands.size() >= runtime::kMaximumRenderMeshDrawsPerFrame)
                {
                    break;
                }
                runtime::RenderMeshHandle npc_mesh = rt.iso_actor_mesh_handle;
                runtime::RenderTextureHandle npc_tex = actor_tex;
                if (npc_idx < rt.npc_variant_indices.size())
                {
                    const std::uint8_t v = rt.npc_variant_indices[npc_idx];
                    if (v < rt.npc_actor_variant_count &&
                        rt.npc_actor_variants[v].mesh_handle.valid())
                    {
                        npc_mesh = rt.npc_actor_variants[v].mesh_handle;
                        if (rt.npc_actor_variants[v].texture_handle.valid())
                            npc_tex = rt.npc_actor_variants[v].texture_handle;
                    }
                }
                if (!npc_mesh.valid())
                    continue;
                const MissionNpcEntry& npc = npcs[npc_idx];
                const float npc_yaw = std::atan2(npc.facing.x, npc.facing.y);
                const float z_scale = npc.health.alive ? 1.0F : 0.35F;
                const runtime::RenderMeshColorRgba8 color = !npc.health.alive
                    ? kSandboxNpcNeutralizedColor
                    : ((npc.ai.state == gameplay::NpcState::Alerted ||
                        npc.ai.state == gameplay::NpcState::Chasing)
                           ? kSandboxNpcAlertedColor
                           : kSandboxNpcPatrolColor);
                if (const auto npc_clip = runtime::ComposeObjectToClip(
                        updated_camera,
                        MakeSandboxYawScaleTransform(
                            npc.character.position, npc_yaw, 1.0F, z_scale)))
                {
                    mesh_commands.push_back(runtime::RenderMeshDrawCommand{
                        .mesh = npc_mesh,
                        .object_to_clip = *npc_clip,
                        .color = color,
                        .raster_mode = runtime::RenderMeshRasterMode::Fill,
                        .texture = npc_tex,
                    });
                    ++npc_drawn;
                }
            }
        }
    }

    auto updated_draw_list = AssignValidatedRenderMeshDrawList(
        presentation.staged_draw_list_scratch, mesh_commands,
        "textured level scene draw-list update failed: ");
    if (!updated_draw_list)
    {
        return std::unexpected(std::move(updated_draw_list.error()));
    }
    presentation.camera = updated_camera;
    presentation.draw_list = presentation.staged_draw_list_scratch;
    return {};
}

bool OmegaApp::CycleNonSandboxPopCameraPreset() noexcept
{
    if (diagnostic_scene_presentation_ == nullptr || !textured_level_scene_active() ||
        diagnostic_scene_presentation_->pop_cameras.empty())
    {
        return false;
    }
    auto& active_idx = diagnostic_scene_presentation_->active_pop_camera_index;
    if (!active_idx.has_value())
        active_idx = 0U;
    else if (*active_idx + 1U < diagnostic_scene_presentation_->pop_cameras.size())
        active_idx = *active_idx + 1U;
    else
        active_idx.reset();

    std::optional<asset::SceneCameraIR> next_camera;
    if (active_idx.has_value())
    {
        next_camera = BuildPopCameraPreset(
            diagnostic_scene_presentation_->pop_cameras[*active_idx],
            diagnostic_scene_presentation_->level_scene_bounds);
    }
    if (!next_camera.has_value())
    {
        const simulation::Position3& loc =
            diagnostic_scene_presentation_->level_scene_last_locomotion;
        const float orbit_yaw = static_cast<float>(
            std::clamp(loc.x, std::int64_t{-256}, std::int64_t{256})) * 0.05F;
        const float distance_scale = std::clamp(
            1.0F - static_cast<float>(loc.z) * 0.02F, 0.35F, 2.0F);
        next_camera = FrameLevelSceneCamera(
            diagnostic_scene_presentation_->level_scene_bounds,
            kLevelSceneAspectRatio, orbit_yaw, distance_scale);
    }
    if (next_camera.has_value())
    {
        try
        {
            static_cast<void>(ApplyTexturedLevelSceneCamera(*next_camera));
        }
        catch (...)
        {
        }
    }
    return true;
}

runtime::RenderSceneAtmosphere OmegaApp::CurrentRenderAtmosphere() const noexcept
{
    if (!RetailPreviewActive() &&
        front_end_state_.mode == FrontEndMode::DiagnosticPlay &&
        diagnostic_scene_presentation_ != nullptr &&
        (sandbox_3d_active() || canonical_level_viewer_active() ||
         textured_level_scene_active()))
    {
        return ActiveRenderAtmosphere();
    }
    return runtime::RenderSceneAtmosphere{};
}

runtime::RenderSceneAtmosphere OmegaApp::ActiveRenderAtmosphere() const noexcept
{
    if (diagnostic_scene_presentation_ == nullptr)
        return runtime::RenderSceneAtmosphere{};
    runtime::RenderSceneAtmosphere atm = diagnostic_scene_presentation_->scene_atmosphere;
    if (!diagnostic_scene_presentation_->pop_point_lights.empty())
    {
        asset::Float3IR focus{};
        if (diagnostic_scene_presentation_->tactical_runtime != nullptr)
        {
            focus = diagnostic_scene_presentation_->tactical_runtime->session.character.position;
        }
        else if (diagnostic_scene_presentation_->sandbox.has_value())
        {
            const Sandbox3DState& sb = *diagnostic_scene_presentation_->sandbox;
            if (sb.view_mode != Sandbox3DViewMode::Diagnostics)
                focus = sb.inspection_pose.position;
            else if (sb.camera_mode == Sandbox3DCameraMode::ThirdPersonFollow)
                focus = sb.player_state.position;
            else
                focus = sb.free_fly_pose.position;
        }
        else if (diagnostic_scene_presentation_->level_scene_bounds.valid)
        {
            focus = {
                .x = 0.5F * (diagnostic_scene_presentation_->level_scene_bounds.min.x +
                             diagnostic_scene_presentation_->level_scene_bounds.max.x),
                .y = 0.5F * (diagnostic_scene_presentation_->level_scene_bounds.min.y +
                             diagnostic_scene_presentation_->level_scene_bounds.max.y),
                .z = 0.5F * (diagnostic_scene_presentation_->level_scene_bounds.min.z +
                             diagnostic_scene_presentation_->level_scene_bounds.max.z),
            };
        }
        PopulateNearestPopPointLights(
            atm, diagnostic_scene_presentation_->pop_point_lights, focus);
    }
    return atm;
}

std::size_t OmegaApp::PopCameraCount() const noexcept
{
    return diagnostic_scene_presentation_ != nullptr
               ? diagnostic_scene_presentation_->pop_cameras.size()
               : 0U;
}

std::optional<std::size_t> OmegaApp::ActivePopCameraPresetIndex() const noexcept
{
    return diagnostic_scene_presentation_ != nullptr
               ? diagnostic_scene_presentation_->active_pop_camera_index
               : std::nullopt;
}

std::size_t OmegaApp::PopPointLightCount() const noexcept
{
    return diagnostic_scene_presentation_ != nullptr
               ? diagnostic_scene_presentation_->pop_point_lights.size()
               : 0U;
}

bool OmegaApp::NonSandboxUsedPopPlayerSpawn() const noexcept
{
    return diagnostic_scene_presentation_ != nullptr &&
           diagnostic_scene_presentation_->tactical_runtime != nullptr &&
           diagnostic_scene_presentation_->tactical_runtime->mission_world != nullptr &&
           diagnostic_scene_presentation_->tactical_runtime->mission_world
               ->used_pop_player_spawn();
}

std::size_t OmegaApp::NonSandboxPickupCount() const noexcept
{
    return (diagnostic_scene_presentation_ != nullptr &&
            diagnostic_scene_presentation_->tactical_runtime != nullptr &&
            diagnostic_scene_presentation_->tactical_runtime->mission_world != nullptr)
               ? diagnostic_scene_presentation_->tactical_runtime->mission_world->pickup_count()
               : 0U;
}

std::size_t OmegaApp::NonSandboxNavLinkedNpcCount() const noexcept
{
    return (diagnostic_scene_presentation_ != nullptr &&
            diagnostic_scene_presentation_->tactical_runtime != nullptr &&
            diagnostic_scene_presentation_->tactical_runtime->mission_world != nullptr)
               ? diagnostic_scene_presentation_->tactical_runtime->mission_world
                     ->nav_linked_npc_count()
               : 0U;
}

bool OmegaApp::non_sandbox_cooked_active() const noexcept
{
    return textured_level_scene_active() &&
           diagnostic_scene_presentation_->tactical_runtime != nullptr &&
           diagnostic_scene_presentation_->tactical_runtime->uses_cooked_package;
}

std::uint32_t OmegaApp::non_sandbox_cooked_reload_count() const noexcept
{
    return non_sandbox_cooked_active()
               ? diagnostic_scene_presentation_->tactical_runtime->cooked_reload_count
               : 0U;
}

std::expected<runtime::CookedGenerationId, std::string>
OmegaApp::ReloadCookedNonSandboxPackage()
{
    return TryReloadCookedNonSandboxPackage();
}

bool OmegaApp::NonSandboxIsoActorLoaded() const noexcept
{
    return diagnostic_scene_presentation_ != nullptr &&
           diagnostic_scene_presentation_->tactical_runtime != nullptr &&
           diagnostic_scene_presentation_->tactical_runtime->iso_actor_bundle.has_value() &&
           diagnostic_scene_presentation_->tactical_runtime->iso_actor_mesh_handle.valid();
}

std::uint32_t OmegaApp::NonSandboxIsoActorTriangles() const noexcept
{
    return NonSandboxIsoActorLoaded()
               ? diagnostic_scene_presentation_->tactical_runtime->iso_actor_triangle_count
               : 0U;
}

std::uint32_t OmegaApp::NonSandboxVumBlendedBatchCount() const noexcept
{
    return diagnostic_scene_presentation_ != nullptr
               ? diagnostic_scene_presentation_->vum_blended_batch_count
               : 0U;
}

std::uint32_t OmegaApp::NonSandboxVumFogDisabledBatchCount() const noexcept
{
    return diagnostic_scene_presentation_ != nullptr
               ? diagnostic_scene_presentation_->vum_fog_disabled_batch_count
               : 0U;
}

std::uint32_t OmegaApp::NonSandboxSpatialEmitterTriggerCount() const noexcept
{
    return (diagnostic_scene_presentation_ != nullptr &&
            diagnostic_scene_presentation_->tactical_runtime != nullptr)
               ? diagnostic_scene_presentation_->tactical_runtime->spatial_emitter_triggers
               : 0U;
}

std::size_t OmegaApp::NonSandboxNpcVariantCount() const noexcept
{
    return (diagnostic_scene_presentation_ != nullptr &&
            diagnostic_scene_presentation_->tactical_runtime != nullptr)
               ? diagnostic_scene_presentation_->tactical_runtime->npc_actor_variant_count
               : 0U;
}

std::size_t OmegaApp::NonSandboxActiveActorClipIndex() const noexcept
{
    return (diagnostic_scene_presentation_ != nullptr &&
            diagnostic_scene_presentation_->tactical_runtime != nullptr)
               ? diagnostic_scene_presentation_->tactical_runtime->active_actor_clip_index
               : 0U;
}

std::string_view OmegaApp::driver_name() const noexcept
{
    return host_->driver_name();
}

std::string_view OmegaApp::audio_driver_name() const noexcept
{
    return audio_->driver_name();
}

int OmegaApp::audio_sample_rate() const noexcept
{
    return SdlAudioService::kSampleRate;
}

int OmegaApp::audio_channel_count() const noexcept
{
    return SdlAudioService::kChannelCount;
}

std::optional<profiles::ProfileId> OmegaApp::active_profile_id() const noexcept
{
    return active_profile_id_;
}

std::optional<profiles::CharacterId> OmegaApp::active_character_id() const noexcept
{
    return active_character_id_;
}

gameplay::DiagnosticTargetFireState OmegaApp::diagnostic_target_fire_state() const noexcept
{
    return diagnostic_target_fire_state_;
}

gameplay::DiagnosticMissionLifecycleState
OmegaApp::diagnostic_mission_lifecycle_state() const noexcept
{
    return diagnostic_mission_lifecycle_state_;
}

gameplay::DiagnosticProximityTriggerState
OmegaApp::diagnostic_proximity_trigger_state() const noexcept
{
    return diagnostic_proximity_trigger_state_;
}

std::optional<simulation::Position3>
OmegaApp::diagnostic_actor_position() const noexcept
{
    return simulation_->PositionOf(debug_locomotion_entity_);
}

FrontEndState OmegaApp::front_end_state() const noexcept
{
    return front_end_state_;
}

bool OmegaApp::textured_level_scene_active() const noexcept
{
    return presentation_mode_ == runtime::FrontEndPresentationMode::DeveloperDiagnostics &&
           !sandbox_3d_enabled_ && !canonical_level_viewer_enabled_ &&
           diagnostic_scene_presentation_ != nullptr &&
           diagnostic_scene_presentation_->textured_level_scene &&
           !diagnostic_scene_presentation_->draw_list.empty();
}

bool OmegaApp::TryAdoptTexturedLevelScene() noexcept
{
    if (presentation_mode_ != runtime::FrontEndPresentationMode::DeveloperDiagnostics ||
        sandbox_3d_enabled_ || canonical_level_viewer_enabled_ ||
        host_ == nullptr || content_ == nullptr ||
        !content_->game_data.has_value() ||
        !content_->level_manifest.has_value() ||
        !content_->level_content.has_value() ||
        content_->level_manifest->terrain_cells.empty())
    {
        return false;
    }
    try
    {
        const content::LevelTextureStore* const tex_store =
            content_->level_texture_store.has_value()
                ? &*content_->level_texture_store
                : nullptr;
        auto loaded_assets = BuildLoadedLevelSandboxAssetsFromParts(
            &*content_->game_data, &*content_->level_manifest, tex_store,
            nullptr, log_.get(), nullptr, &*content_->level_content,
            /*preview_audio=*/false, /*visual_only=*/true);
        if (!loaded_assets || loaded_assets->vum_render_batches.empty() ||
            loaded_assets->environment_textures.empty())
        {
            return false;
        }
        // Pre-allocate all CPU-side strings/vectors before uploading GPU meshes
        // and textures so an OOM cannot abandon resident GPU slots.
        std::string active_level_code;
        if (content_->level_manifest.has_value())
        {
            active_level_code.assign(ExtractLevelCodeFromDataHogPath(
                content_->level_manifest->data_hog_source.game_path));
        }
        std::vector<std::string> available_codes =
            CollectAvailableSandboxLevelCodes(*content_->game_data);

        auto textured = BuildTexturedLevelScenePresentation(
            *host_, *loaded_assets, log_.get());
        if (!textured)
        {
            if (log_ != nullptr)
            {
                log_->Info("level_scene",
                    "textured level scene unavailable; using untextured spatial fallback: " +
                        textured.error());
            }
            return false;
        }
        if (*textured == nullptr)
            return false;

        InitializeNonSandboxTacticalRuntime(**textured, active_level_code,
            std::move(available_codes), &content_->level_content->spatial,
            &*content_->game_data);
        if ((*textured)->tactical_runtime == nullptr)
        {
            ReleaseDiagnosticScenePresentation(*textured);
            return false;
        }

        std::unique_ptr<DiagnosticScenePresentation> prior_presentation =
            std::move(diagnostic_scene_presentation_);
        diagnostic_scene_presentation_ = std::move(*textured);
        ReleaseDiagnosticScenePresentation(prior_presentation);
        AttachNonSandboxRealtimeAudio();
        UpgradeInputBindingsForTexturedLevelScene();
        if (diagnostic_scene_presentation_->tactical_runtime != nullptr &&
            !diagnostic_scene_presentation_->tactical_runtime->active_level_code.empty())
        {
            SyncBriefingRoomSelectionToLevelCode(
                diagnostic_scene_presentation_->tactical_runtime->active_level_code);
        }
        return true;
    }
    catch (const std::bad_alloc&)
    {
        return false;
    }
}

void OmegaApp::InitializeNonSandboxTacticalRuntime(
    DiagnosticScenePresentation& presentation,
    const std::string_view active_level_code,
    std::vector<std::string> available_level_codes,
    const asset::LevelSpatialIR* const spatial,
    const content::GameDataService* const game_data,
    const std::uint32_t prior_switch_count,
    const std::uint32_t prior_campaign_saves) noexcept
{
    try
    {
        auto runtime_state =
            std::make_unique<DiagnosticScenePresentation::NonSandboxTacticalRuntime>();
        std::array<float, 3> spawn_position{0.0F, 0.0F, 0.0F};
        if (presentation.level_scene_bounds.valid)
        {
            spawn_position = {
                0.5F * (presentation.level_scene_bounds.min.x +
                        presentation.level_scene_bounds.max.x),
                0.5F * (presentation.level_scene_bounds.min.y +
                        presentation.level_scene_bounds.max.y),
                presentation.level_scene_bounds.min.z,
            };
        }
        runtime_state->session.Initialize(spawn_position);
        runtime_state->active_level_code.assign(active_level_code);
        runtime_state->available_level_codes = std::move(available_level_codes);
        runtime_state->level_switch_count = prior_switch_count;
        runtime_state->campaign_progress_saves = prior_campaign_saves;

        // Build bounded heap-owned mission world (.COL SpatialBvh, .POP entities,
        // stealth cover segments, and 3-phase objective DAG).
        auto world = std::make_unique<TacticalMissionWorld>();
        const std::span<const asset::SpatialMeshIR> spatial_meshes =
            spatial != nullptr ? std::span<const asset::SpatialMeshIR>{spatial->terrain_cells}
                               : std::span<const asset::SpatialMeshIR>{};
        const asset::Float3IR fallback_spawn{
            .x = spawn_position[0],
            .y = spawn_position[1],
            .z = spawn_position[2],
        };
        bool initialized_from_pop = false;
        std::vector<retail::PopSoundEmitter> raw_sound_emitters;
        std::vector<std::string> pop_npc_model_stems;
        if (game_data != nullptr && !active_level_code.empty())
        {
            if (auto pop = game_data->LoadLevelGameObjects(active_level_code))
            {
                presentation.scene_atmosphere = BuildPopRenderAtmosphere(&*pop, true);
                presentation.scene_clear_color = BuildPopSceneClearColor(&*pop);
                CopyBoundedPopCameras(*pop, presentation.pop_cameras);
                CopyBoundedPopPointLights(*pop, presentation.pop_point_lights);
                for (const retail::PopNpcSpawn& npc_spawn : pop->npc_spawns)
                {
                    if (pop_npc_model_stems.size() >= kMaxMissionNpcs)
                        break;
                    if (!std::isfinite(npc_spawn.position.x) ||
                        !std::isfinite(npc_spawn.position.y) ||
                        !std::isfinite(npc_spawn.position.z))
                    {
                        continue;
                    }
                    pop_npc_model_stems.push_back(NormalizeActorModelStem(npc_spawn.model));
                }
                constexpr std::size_t kMaxRetainedSoundEmitters = 12U;
                for (const retail::PopSoundEmitter& emitter : pop->sound_emitters)
                {
                    if (raw_sound_emitters.size() >= kMaxRetainedSoundEmitters)
                        break;
                    if (!std::isfinite(emitter.position.x) ||
                        !std::isfinite(emitter.position.y) ||
                        !std::isfinite(emitter.position.z))
                    {
                        continue;
                    }
                    raw_sound_emitters.push_back(emitter);
                }
                const bool has_pop_world_data =
                    !pop->player_spawns.empty() || !pop->npc_spawns.empty() ||
                    !pop->inventory_placements.empty() || !pop->weapon_loadouts.empty() ||
                    !pop->nav_nodes.empty() || !pop->instance_links.empty();
                if (has_pop_world_data)
                {
                    world->InitializeFromPop(*pop, spatial_meshes, fallback_spawn,
                        runtime_state->session);
                    if (world->used_pop_player_spawn())
                    {
                        const float yaw = world->resolved_initial_yaw_radians();
                        if (std::isfinite(yaw))
                        {
                            runtime_state->aim_forward = {
                                std::sin(yaw),
                                std::cos(yaw),
                                0.0F,
                            };
                        }
                    }
                    initialized_from_pop = true;
                }
            }
        }
        if (!initialized_from_pop)
        {
            if (!spatial_meshes.empty())
                world->BuildCollisionFromSpatialMeshes(spatial_meshes);
            if (world->npcs().empty())
            {
                world->AddPatrolNpc(
                    {spawn_position[0], spawn_position[1] + 20.0F, spawn_position[2]},
                    {spawn_position[0], spawn_position[1] + 28.0F, spawn_position[2]},
                    100.0F);
            }
            world->ConfigureDefaultMissionGraph(
                spawn_position,
                {spawn_position[0], spawn_position[1] + 10.0F, spawn_position[2]});
        }
        runtime_state->mission_world = std::move(world);

        constexpr std::uint32_t kStreamRate =
            static_cast<std::uint32_t>(SdlAudioService::kSampleRate);
        auto created_stream = runtime::AudioMixStream::Create(runtime::AudioMixerConfig{
            .output_sample_rate_hz = kStreamRate,
            .max_clips = 16U,
            .max_voices = 8U,
            .max_total_samples = 1'048'576ULL,
        });
        if (created_stream)
        {
            std::vector<runtime::AudioClipHandle> ambient_clip_pool;
            // Scan up to 32 mounted audio entries via IndexLevelAudio and decode
            // short (<= 0.45 s) level .VAG clips BEFORE AttachRealtimeMixStream.
            if (game_data != nullptr && !active_level_code.empty())
            {
                constexpr std::size_t kMaxIndexScan = 32U;
                constexpr std::size_t kMaxAmbientVagClips = 8U;
                if (auto index = game_data->IndexLevelAudio(active_level_code, kMaxIndexScan))
                {
                    const std::size_t scan_limit = std::min(index->size(), kMaxIndexScan);
                    for (std::size_t i = 0U; i < scan_limit; ++i)
                    {
                        const bool need_combat = runtime_state->mounted_audio_clips_loaded < 2U;
                        const bool need_ambient =
                            !raw_sound_emitters.empty() &&
                            ambient_clip_pool.size() < kMaxAmbientVagClips;
                        if (!need_combat && !need_ambient)
                            break;
                        auto decoded = game_data->LoadIndexedLevelAudio(*index, i);
                        if (!decoded || !content::IsShortLevelAudioCue(*decoded))
                            continue;
                        if (auto loaded = (*created_stream)->LoadClip(*decoded))
                        {
                            if (runtime_state->fire_clip.IsNull())
                            {
                                runtime_state->fire_clip = *loaded;
                                ++runtime_state->mounted_audio_clips_loaded;
                            }
                            else if (runtime_state->hit_clip.IsNull())
                            {
                                runtime_state->hit_clip = *loaded;
                                ++runtime_state->mounted_audio_clips_loaded;
                            }
                            if (ambient_clip_pool.size() < kMaxAmbientVagClips)
                                ambient_clip_pool.push_back(*loaded);
                        }
                    }
                }
            }

            // Fill any remaining cue slots with procedural fallbacks before attach.
            if (runtime_state->fire_clip.IsNull())
            {
                if (auto c = (*created_stream)->LoadClip(BuildSandboxGunshotAudioClip(kStreamRate)))
                    runtime_state->fire_clip = *c;
            }
            if (auto c = (*created_stream)->LoadClip(
                    BuildSandboxProceduralAudioClip(kStreamRate, 1600U, 220.0F, 6000.0F)))
            {
                runtime_state->dry_fire_clip = *c;
            }
            if (auto c = (*created_stream)->LoadClip(
                    BuildSandboxProceduralAudioClip(kStreamRate, 3200U, 520.0F, 10000.0F)))
            {
                runtime_state->reload_clip = *c;
            }
            if (runtime_state->hit_clip.IsNull())
            {
                if (auto c = (*created_stream)->LoadClip(
                        BuildSandboxProceduralAudioClip(kStreamRate, 1800U, 660.0F, 9000.0F)))
                {
                    runtime_state->hit_clip = *c;
                }
            }
            if (auto c = (*created_stream)->LoadClip(
                    BuildSandboxProceduralAudioClip(kStreamRate, 2400U, 880.0F, 7500.0F)))
            {
                runtime_state->alert_clip = *c;
            }
            if (!raw_sound_emitters.empty())
            {
                if (ambient_clip_pool.empty())
                {
                    if (auto c = (*created_stream)->LoadClip(
                            BuildSandboxProceduralAudioClip(kStreamRate, 2000U, 180.0F, 3500.0F)))
                    {
                        ambient_clip_pool.push_back(*c);
                    }
                }
                if (!ambient_clip_pool.empty())
                {
                    runtime_state->ambient_emitters.reserve(raw_sound_emitters.size());
                    for (std::size_t e = 0U; e < raw_sound_emitters.size(); ++e)
                    {
                        const retail::PopSoundEmitter& raw = raw_sound_emitters[e];
                        const std::size_t clip_idx =
                            (raw.id != 0U ? static_cast<std::size_t>(raw.id) : e) %
                            ambient_clip_pool.size();
                        runtime_state->ambient_emitters.push_back(
                            DiagnosticScenePresentation::NonSandboxTacticalRuntime::
                                SpatialAmbientEmitter{
                                    .position = raw.position,
                                    .clip = ambient_clip_pool[clip_idx],
                                    .cooldown_remaining_seconds = 0.0F,
                                });
                    }
                }
            }
            if (!runtime_state->fire_clip.IsNull() && !runtime_state->dry_fire_clip.IsNull() &&
                !runtime_state->reload_clip.IsNull())
            {
                runtime_state->audio_stream = std::move(*created_stream);
            }
        }

        // Fail-soft live ISO .SKL/.SKM/.SKEL/.SKA skinned actor + per-NPC variant load
        // & GPU upload with RAII rollback so any exception before handoff releases all handles.
        struct IsoActorGpuRollback final
        {
            SdlGpuHost* host = nullptr;
            runtime::RenderMeshHandle mesh{};
            runtime::RenderTextureHandle texture{};
            std::array<runtime::RenderMeshHandle,
                DiagnosticScenePresentation::NonSandboxTacticalRuntime::kMaxNpcActorVariants>
                variant_meshes{};
            std::array<runtime::RenderTextureHandle,
                DiagnosticScenePresentation::NonSandboxTacticalRuntime::kMaxNpcActorVariants>
                variant_textures{};
            bool committed = false;

            ~IsoActorGpuRollback() noexcept
            {
                if (committed || host == nullptr)
                    return;
                auto safe_release_mesh = [&](const runtime::RenderMeshHandle h) noexcept {
                    if (!h.valid())
                        return;
                    try
                    {
                        static_cast<void>(host->ReleaseRenderMesh(h));
                    }
                    catch (...)
                    {
                    }
                };
                auto safe_release_tex = [&](const runtime::RenderTextureHandle h) noexcept {
                    if (!h.valid())
                        return;
                    try
                    {
                        static_cast<void>(host->ReleaseTexture(h));
                    }
                    catch (...)
                    {
                    }
                };
                safe_release_mesh(mesh);
                safe_release_tex(texture);
                for (const auto& vm : variant_meshes)
                    safe_release_mesh(vm);
                for (const auto& vt : variant_textures)
                    safe_release_tex(vt);
            }
        } actor_gpu_rollback{.host = host_.get()};

        if (game_data != nullptr && !active_level_code.empty() && host_ != nullptr)
        {
            if (auto actor_bundle = game_data->LoadSkinnedActorBundle(active_level_code))
            {
                const std::size_t init_clip_idx =
                    SelectIsoActorClipIndex(actor_bundle->clips, false, false, false);
                const asset::CookedAnimationClipIR* first_clip =
                    !actor_bundle->clips.empty() ? &actor_bundle->clips[init_clip_idx] : nullptr;
                if (auto evaluated = EvaluateIsoSkinnedActorMesh(
                        actor_bundle->model, first_clip, 0.0F, 1.8F))
                {
                    if (auto uploaded_mesh = host_->UploadRenderMesh(runtime::RenderMeshUploadView{
                            .positions = evaluated->positions,
                            .triangle_indices = evaluated->indices,
                            .uvs = evaluated->uvs,
                        }))
                    {
                        actor_gpu_rollback.mesh = *uploaded_mesh;
                        runtime_state->iso_actor_mesh_handle = *uploaded_mesh;
                        runtime_state->iso_actor_triangle_count =
                            static_cast<std::uint32_t>(evaluated->indices.size() / 3U);
                        runtime_state->active_actor_clip_index = init_clip_idx;
                        if (actor_bundle->texture.has_value() &&
                            actor_bundle->texture->width > 0U &&
                            actor_bundle->texture->height > 0U &&
                            !actor_bundle->texture->rgba8_pixels.empty())
                        {
                            if (auto uploaded_tex = host_->UploadRgba8Texture(
                                    runtime::Rgba8TextureUploadView{
                                        .width = actor_bundle->texture->width,
                                        .height = actor_bundle->texture->height,
                                        .pixels = std::as_bytes(
                                            std::span<const std::uint8_t>{
                                                actor_bundle->texture->rgba8_pixels}),
                                    }))
                            {
                                actor_gpu_rollback.texture = *uploaded_tex;
                                runtime_state->iso_actor_texture_handle = *uploaded_tex;
                            }
                        }
                        runtime_state->iso_actor_bundle = std::move(*actor_bundle);
                    }
                }
            }

            // Load up to 4 distinct NPC actor variants keyed by PopNpcSpawn::model stem.
            if (!pop_npc_model_stems.empty())
            {
                constexpr std::uint8_t kNoVariant = static_cast<std::uint8_t>(
                    DiagnosticScenePresentation::NonSandboxTacticalRuntime::kMaxNpcActorVariants);
                runtime_state->npc_variant_indices.assign(pop_npc_model_stems.size(), kNoVariant);
                for (std::size_t npc_i = 0U; npc_i < pop_npc_model_stems.size(); ++npc_i)
                {
                    const std::string& stem = pop_npc_model_stems[npc_i];
                    if (stem.empty())
                        continue;
                    std::optional<std::size_t> existing_variant;
                    for (std::size_t v = 0U; v < runtime_state->npc_actor_variant_count; ++v)
                    {
                        if (runtime_state->npc_actor_variants[v].model_stem == stem)
                        {
                            existing_variant = v;
                            break;
                        }
                    }
                    if (existing_variant.has_value())
                    {
                        runtime_state->npc_variant_indices[npc_i] =
                            static_cast<std::uint8_t>(*existing_variant);
                        continue;
                    }
                    if (runtime_state->npc_actor_variant_count >=
                        DiagnosticScenePresentation::NonSandboxTacticalRuntime::
                            kMaxNpcActorVariants)
                    {
                        continue;
                    }
                    auto vbundle = game_data->LoadSkinnedActorBundle(active_level_code, stem);
                    if (!vbundle)
                        continue;
                    const std::size_t vclip_idx =
                        SelectIsoActorClipIndex(vbundle->clips, false, false, false);
                    const asset::CookedAnimationClipIR* vclip =
                        !vbundle->clips.empty() ? &vbundle->clips[vclip_idx] : nullptr;
                    auto veval = EvaluateIsoSkinnedActorMesh(vbundle->model, vclip, 0.0F, 1.8F);
                    if (!veval)
                        continue;
                    auto vmesh = host_->UploadRenderMesh(runtime::RenderMeshUploadView{
                        .positions = veval->positions,
                        .triangle_indices = veval->indices,
                        .uvs = veval->uvs,
                    });
                    if (!vmesh)
                        continue;
                    const std::size_t slot = runtime_state->npc_actor_variant_count;
                    actor_gpu_rollback.variant_meshes[slot] = *vmesh;
                    auto& dst = runtime_state->npc_actor_variants[slot];
                    dst.model_stem = stem;
                    dst.mesh_handle = *vmesh;
                    dst.active_clip_index = vclip_idx;
                    if (vbundle->texture.has_value() && vbundle->texture->width > 0U &&
                        vbundle->texture->height > 0U &&
                        !vbundle->texture->rgba8_pixels.empty())
                    {
                        if (auto vtex = host_->UploadRgba8Texture(runtime::Rgba8TextureUploadView{
                                .width = vbundle->texture->width,
                                .height = vbundle->texture->height,
                                .pixels = std::as_bytes(
                                    std::span<const std::uint8_t>{vbundle->texture->rgba8_pixels}),
                            }))
                        {
                            actor_gpu_rollback.variant_textures[slot] = *vtex;
                            dst.texture_handle = *vtex;
                        }
                    }
                    dst.bundle = std::move(*vbundle);
                    ++runtime_state->npc_actor_variant_count;
                    runtime_state->npc_variant_indices[npc_i] = static_cast<std::uint8_t>(slot);
                }
            }
        }

        presentation.tactical_runtime = std::move(runtime_state);
        actor_gpu_rollback.committed = true;
        if (presentation.tactical_runtime != nullptr &&
            (presentation.tactical_runtime->iso_actor_mesh_handle.valid() ||
             presentation.tactical_runtime->npc_actor_variant_count > 0U))
        {
            try
            {
                static_cast<void>(ApplyTexturedLevelSceneCameraTo(
                    presentation, presentation.camera));
            }
            catch (...)
            {
            }
        }
    }
    catch (...)
    {
        presentation.tactical_runtime.reset();
    }
}

void OmegaApp::InitializeCookedNonSandboxTacticalRuntime(
    DiagnosticScenePresentation& presentation,
    const runtime::CookedSandboxScene& cooked_scene,
    const std::uint32_t prior_reload_count,
    const std::uint32_t prior_campaign_saves) noexcept
{
    try
    {
        auto runtime_state =
            std::make_unique<DiagnosticScenePresentation::NonSandboxTacticalRuntime>();
        std::array<float, 3> spawn_position{0.0F, 0.0F, 0.0F};
        if (cooked_scene.scene_manifest.has_value() &&
            cooked_scene.scene_manifest->has_spawn &&
            std::isfinite(cooked_scene.scene_manifest->spawn.x) &&
            std::isfinite(cooked_scene.scene_manifest->spawn.y) &&
            std::isfinite(cooked_scene.scene_manifest->spawn.z))
        {
            spawn_position = {
                cooked_scene.scene_manifest->spawn.x,
                cooked_scene.scene_manifest->spawn.y,
                cooked_scene.scene_manifest->spawn.z,
            };
        }
        else if (presentation.level_scene_bounds.valid)
        {
            spawn_position = {
                0.5F * (presentation.level_scene_bounds.min.x +
                        presentation.level_scene_bounds.max.x),
                0.5F * (presentation.level_scene_bounds.min.y +
                        presentation.level_scene_bounds.max.y),
                presentation.level_scene_bounds.min.z,
            };
        }
        runtime_state->session.Initialize(spawn_position);
        runtime_state->active_level_code = "COOKED";
        runtime_state->uses_cooked_package = true;
        runtime_state->cooked_reload_count = prior_reload_count;
        runtime_state->campaign_progress_saves = prior_campaign_saves;

        auto world = std::make_unique<TacticalMissionWorld>();
        if (!cooked_scene.spatial.terrain_cells.empty())
            world->BuildCollisionFromSpatialMeshes(cooked_scene.spatial.terrain_cells);

        std::array<float, 3> infiltrate_point = spawn_position;
        std::array<float, 3> extract_point{
            spawn_position[0], spawn_position[1] + 10.0F, spawn_position[2]};
        if (cooked_scene.scene_manifest.has_value())
        {
            const asset::CookedSceneManifestIR& manifest = *cooked_scene.scene_manifest;
            for (const asset::CookedSceneCoverIR& cover : manifest.covers)
            {
                const float dx = cover.maximum.x - cover.minimum.x;
                const float dy = cover.maximum.y - cover.minimum.y;
                if (!std::isfinite(dx) || !std::isfinite(dy))
                    continue;
                const asset::Float3IR seg_start{
                    .x = cover.minimum.x, .y = cover.minimum.y, .z = cover.minimum.z};
                const asset::Float3IR seg_end = (std::fabs(dx) >= std::fabs(dy))
                    ? asset::Float3IR{.x = cover.maximum.x, .y = cover.minimum.y, .z = cover.minimum.z}
                    : asset::Float3IR{.x = cover.minimum.x, .y = cover.maximum.y, .z = cover.minimum.z};
                const asset::Float3IR normal = (std::fabs(dx) >= std::fabs(dy))
                    ? asset::Float3IR{.x = 0.0F, .y = -1.0F, .z = 0.0F}
                    : asset::Float3IR{.x = -1.0F, .y = 0.0F, .z = 0.0F};
                static_cast<void>(world->AddCoverSegment(gameplay::CoverSegment{
                    .id = static_cast<std::uint32_t>(world->cover_segments().size() + 1U),
                    .start = seg_start,
                    .end = seg_end,
                    .outward_normal = normal,
                    .height = (cover.height == asset::CookedCoverHeight::High)
                        ? gameplay::CoverHeight::HighCover
                        : gameplay::CoverHeight::LowCover,
                }));
            }
            for (const asset::CookedScenePatrolIR& patrol : manifest.patrols)
            {
                if (world->npcs().size() >= kMaxMissionNpcs)
                    break;
                if (patrol.waypoints.empty())
                    continue;
                const asset::Float3IR& wp0 = patrol.waypoints.front();
                const asset::Float3IR wp1 = (patrol.waypoints.size() >= 2U)
                    ? patrol.waypoints[1U]
                    : asset::Float3IR{.x = wp0.x, .y = wp0.y + 8.0F, .z = wp0.z};
                world->AddPatrolNpc({wp0.x, wp0.y, wp0.z}, {wp1.x, wp1.y, wp1.z}, 100.0F);
            }
            if (!manifest.triggers.empty())
            {
                const asset::Float3IR& first_t = manifest.triggers.front().position;
                if (std::isfinite(first_t.x) && std::isfinite(first_t.y) &&
                    std::isfinite(first_t.z))
                {
                    infiltrate_point = {first_t.x, first_t.y, first_t.z};
                }
                const asset::Float3IR& last_t = manifest.triggers.back().position;
                if (manifest.triggers.size() >= 2U && std::isfinite(last_t.x) &&
                    std::isfinite(last_t.y) && std::isfinite(last_t.z))
                {
                    extract_point = {last_t.x, last_t.y, last_t.z};
                }
            }
        }
        if (world->npcs().empty())
        {
            world->AddPatrolNpc(
                {spawn_position[0], spawn_position[1] + 20.0F, spawn_position[2]},
                {spawn_position[0], spawn_position[1] + 28.0F, spawn_position[2]},
                100.0F);
        }
        world->ConfigureDefaultMissionGraph(infiltrate_point, extract_point);
        runtime_state->mission_world = std::move(world);

        constexpr std::uint32_t kStreamRate =
            static_cast<std::uint32_t>(SdlAudioService::kSampleRate);
        auto created_stream = runtime::AudioMixStream::Create(runtime::AudioMixerConfig{
            .output_sample_rate_hz = kStreamRate,
            .max_clips = 8U,
            .max_voices = 8U,
            .max_total_samples = 524'288ULL,
        });
        if (created_stream)
        {
            for (const asset::MonoPcm16IR& clip : cooked_scene.audio_clips)
            {
                if (runtime_state->mounted_audio_clips_loaded >= 2U)
                    break;
                if (clip.samples.empty())
                    continue;
                if (auto loaded = (*created_stream)->LoadClip(clip))
                {
                    if (runtime_state->fire_clip.IsNull())
                        runtime_state->fire_clip = *loaded;
                    else if (runtime_state->hit_clip.IsNull())
                        runtime_state->hit_clip = *loaded;
                    ++runtime_state->mounted_audio_clips_loaded;
                }
            }
            if (runtime_state->fire_clip.IsNull())
            {
                if (auto c = (*created_stream)->LoadClip(BuildSandboxGunshotAudioClip(kStreamRate)))
                    runtime_state->fire_clip = *c;
            }
            if (auto c = (*created_stream)->LoadClip(
                    BuildSandboxProceduralAudioClip(kStreamRate, 1600U, 220.0F, 6000.0F)))
            {
                runtime_state->dry_fire_clip = *c;
            }
            if (auto c = (*created_stream)->LoadClip(
                    BuildSandboxProceduralAudioClip(kStreamRate, 3200U, 520.0F, 10000.0F)))
            {
                runtime_state->reload_clip = *c;
            }
            if (runtime_state->hit_clip.IsNull())
            {
                if (auto c = (*created_stream)->LoadClip(
                        BuildSandboxProceduralAudioClip(kStreamRate, 1800U, 660.0F, 9000.0F)))
                {
                    runtime_state->hit_clip = *c;
                }
            }
            if (auto c = (*created_stream)->LoadClip(
                    BuildSandboxProceduralAudioClip(kStreamRate, 2400U, 880.0F, 7500.0F)))
            {
                runtime_state->alert_clip = *c;
            }
            if (!runtime_state->fire_clip.IsNull() && !runtime_state->dry_fire_clip.IsNull() &&
                !runtime_state->reload_clip.IsNull())
            {
                runtime_state->audio_stream = std::move(*created_stream);
            }
        }
        presentation.tactical_runtime = std::move(runtime_state);
    }
    catch (...)
    {
        presentation.tactical_runtime.reset();
    }
}

std::expected<runtime::CookedGenerationId, std::string>
OmegaApp::TryReloadCookedNonSandboxPackage()
{
    if (!non_sandbox_cooked_active() || host_ == nullptr)
    {
        return std::unexpected(
            std::string{"non-sandbox cooked package scene is not active"});
    }
    if (!cooked_sandbox_path_.has_value())
    {
        return std::unexpected(
            std::string{"non-sandbox cooked scene has no package path to reload"});
    }
    if (!cooked_asset_cache_)
    {
        auto created_cache = runtime::CookedAssetCache::Create();
        if (!created_cache)
        {
            return std::unexpected(
                "non-sandbox cooked asset cache init failed: " +
                std::string(created_cache.error().message));
        }
        cooked_asset_cache_.emplace(std::move(*created_cache));
    }

    static_cast<void>(cooked_asset_cache_->RetireOldGenerations());

    auto staged = runtime::LoadCookedSandboxSceneAndStagePackageFromFile(
        *cooked_sandbox_path_, cooked_asset_cache_->config().container_limits);
    if (!staged)
    {
        return std::unexpected(
            "non-sandbox cooked package reload failed: " + staged.error());
    }

    auto loaded_assets = BuildLoadedLevelSandboxAssets(
        nullptr, &staged->scene, log_.get(), &staged->package, false);
    auto candidate = BuildCookedNonSandboxPresentation(
        *host_, staged->scene, loaded_assets.get(), log_.get());
    if (!candidate)
        return std::unexpected(std::move(candidate.error()));

    const auto& prior_rt = *diagnostic_scene_presentation_->tactical_runtime;
    InitializeCookedNonSandboxTacticalRuntime(
        **candidate, staged->scene, prior_rt.cooked_reload_count + 1U,
        prior_rt.campaign_progress_saves);
    if ((*candidate)->tactical_runtime == nullptr)
    {
        ReleaseDiagnosticScenePresentation(*candidate);
        return std::unexpected(
            std::string{"non-sandbox cooked package reload tactical runtime init failed"});
    }

    auto published = cooked_asset_cache_->PublishPackage(std::move(staged->package));
    if (!published)
    {
        ReleaseDiagnosticScenePresentation(*candidate);
        return std::unexpected(
            "non-sandbox cooked package reload [" +
            std::string(runtime::CookedCacheErrorCodeName(published.error().code)) +
            "]: " + std::string(published.error().message));
    }
    (*candidate)->tactical_runtime->cooked_cache_generation = *published;

    std::unique_ptr<DiagnosticScenePresentation> prior_presentation =
        std::move(diagnostic_scene_presentation_);
    diagnostic_scene_presentation_ = std::move(*candidate);
    ReleaseDiagnosticScenePresentation(prior_presentation);
    AttachNonSandboxRealtimeAudio();
    static_cast<void>(cooked_asset_cache_->RetireOldGenerations());
    return *published;
}

void OmegaApp::AttachNonSandboxRealtimeAudio() noexcept
{
    if (audio_ == nullptr || !diagnostic_scene_presentation_ ||
        diagnostic_scene_presentation_->tactical_runtime == nullptr)
    {
        return;
    }
    auto& rt = *diagnostic_scene_presentation_->tactical_runtime;
    if (!rt.audio_stream || rt.audio_attached)
        return;
    rt.audio_attached = audio_->AttachRealtimeMixStream(rt.audio_stream.get());
}

void OmegaApp::UpgradeInputBindingsForTexturedLevelScene() noexcept
{
    if (input_ == nullptr || input_->bindings().HasAction(kSandboxReloadAction))
        return;
    try
    {
        const auto existing = input_->bindings().bindings();
        std::vector<runtime::InputBinding> combined(existing.begin(), existing.end());
        // In mounted textured level play, Spacebar is dedicated to Jump (matching
        // --3d-sandbox), while Left Mouse Button and F cover weapon fire.
        std::erase_if(combined, [](const runtime::InputBinding& binding) noexcept {
            return binding.device == runtime::InputDevice::Keyboard &&
                   binding.code == static_cast<std::uint16_t>(SDL_SCANCODE_SPACE) &&
                   binding.action == kDebugFireAction;
        });
        const auto append_unique = [&combined](const runtime::InputBinding& candidate) {
            for (const runtime::InputBinding& current : combined)
            {
                if (current.device == candidate.device && current.code == candidate.code)
                    return;
            }
            combined.push_back(candidate);
        };

        const runtime::InputBindingProfile profile = runtime::DefaultInputBindingProfile();
        constexpr std::array<std::pair<runtime::LogicalInputAction, std::uint32_t>, 8U>
            kTacticalProfileActions{{
                {runtime::LogicalInputAction::Jump, kSandboxJumpAction},
                {runtime::LogicalInputAction::Sprint, kSandboxSprintAction},
                {runtime::LogicalInputAction::Crouch, kSandboxCrouchAction},
                {runtime::LogicalInputAction::Reload, kSandboxReloadAction},
                {runtime::LogicalInputAction::ToggleCover, kSandboxToggleCoverAction},
                {runtime::LogicalInputAction::ThrowProjectile, kSandboxThrowProjectileAction},
                {runtime::LogicalInputAction::SelectPrimary, kSandboxSelectPrimaryAction},
                {runtime::LogicalInputAction::SelectSidearm, kSandboxSelectSidearmAction},
            }};
        for (const auto& [logical_action, app_action] : kTacticalProfileActions)
        {
            const runtime::ActionBindingPair& pair =
                profile.actions[static_cast<std::size_t>(logical_action)];
            if (const auto primary = TranslateNeutralBinding(pair.primary, app_action))
                append_unique(*primary);
            if (const auto secondary = TranslateNeutralBinding(pair.secondary, app_action))
                append_unique(*secondary);
        }
        constexpr std::array kExtraBindings{
            runtime::InputBinding{
                .device = runtime::InputDevice::Keyboard,
                .code = static_cast<std::uint16_t>(SDL_SCANCODE_F),
                .action = kDebugFireAction,
            },
            runtime::InputBinding{
                .device = runtime::InputDevice::Keyboard,
                .code = static_cast<std::uint16_t>(SDL_SCANCODE_F6),
                .action = kSandboxCaptureCheckpointAction,
            },
            runtime::InputBinding{
                .device = runtime::InputDevice::Keyboard,
                .code = static_cast<std::uint16_t>(SDL_SCANCODE_F7),
                .action = kSandboxRestoreCheckpointAction,
            },
            runtime::InputBinding{
                .device = runtime::InputDevice::Keyboard,
                .code = static_cast<std::uint16_t>(SDL_SCANCODE_LEFTBRACKET),
                .action = kSandboxBriefingPrevAction,
            },
            runtime::InputBinding{
                .device = runtime::InputDevice::Keyboard,
                .code = static_cast<std::uint16_t>(SDL_SCANCODE_RIGHTBRACKET),
                .action = kSandboxBriefingNextAction,
            },
            runtime::InputBinding{
                .device = runtime::InputDevice::Keyboard,
                .code = static_cast<std::uint16_t>(SDL_SCANCODE_F4),
                .action = kSandboxBriefingDeployAction,
            },
            runtime::InputBinding{
                .device = runtime::InputDevice::Keyboard,
                .code = static_cast<std::uint16_t>(SDL_SCANCODE_F5),
                .action = kSandboxReloadCookedPackageAction,
            },
            runtime::InputBinding{
                .device = runtime::InputDevice::Keyboard,
                .code = static_cast<std::uint16_t>(SDL_SCANCODE_F11),
                .action = kSandboxCycleViewAction,
            },
        };
        for (const runtime::InputBinding& binding : kExtraBindings)
            append_unique(binding);

        auto table = runtime::InputBindingTable::FromBindings(combined);
        if (!table)
            return;
        auto tracker = runtime::InputTracker::Create(
            std::move(*table), input_->max_events_per_frame());
        if (!tracker)
            return;
        input_ = std::make_unique<runtime::InputTracker>(std::move(*tracker));
    }
    catch (...)
    {
        // Fail-soft: preserve prior base InputTracker on allocation error.
    }
}

std::expected<std::string, std::string> OmegaApp::SwitchNonSandboxTexturedLevel(
    const std::string_view level_code)
{
    if (!textured_level_scene_active() || host_ == nullptr ||
        diagnostic_scene_presentation_->tactical_runtime == nullptr)
    {
        return std::unexpected(
            std::string{"non-sandbox level switch requires an active textured level scene"});
    }
    if (content_ == nullptr || !content_->game_data.has_value())
    {
        return std::unexpected(
            std::string{"non-sandbox level switch requires mounted game data"});
    }
    if (level_code.empty())
    {
        return std::unexpected(
            std::string{"non-sandbox level code must not be empty"});
    }

    const std::string requested_code(level_code);

    // Stage 1: Load and decode CPU-side level data before touching live state.
    auto manifest = content_->game_data->LoadLevelManifest(requested_code);
    if (!manifest)
    {
        return std::unexpected(
            "non-sandbox level switch manifest failed: " + manifest.error().message);
    }
    if (manifest->terrain_cells.empty())
    {
        return std::unexpected(
            std::string{"non-sandbox level switch target has no terrain cells"});
    }
    auto level_content = content_->game_data->LoadLevelContent(*manifest);
    if (!level_content)
    {
        return std::unexpected(
            "non-sandbox level switch content failed: " + level_content.error().message);
    }
    auto tex_store = content::LevelTextureStore::Open(*content_->game_data, *manifest);
    if (!tex_store)
    {
        return std::unexpected(
            "non-sandbox level switch texture store failed: " + tex_store.error().message);
    }
    auto loaded_assets = BuildLoadedLevelSandboxAssetsFromParts(
        &*content_->game_data, &*manifest, &*tex_store, nullptr, log_.get(),
        nullptr, &*level_content, /*preview_audio=*/false, /*visual_only=*/true);
    if (!loaded_assets || loaded_assets->vum_render_batches.empty() ||
        loaded_assets->environment_textures.empty())
    {
        return std::unexpected(
            std::string{"non-sandbox level switch target produced no textured geometry"});
    }

    const std::string_view resolved_view = ExtractLevelCodeFromDataHogPath(
        manifest->data_hog_source.game_path);
    std::string resolved_code =
        !resolved_view.empty() ? std::string(resolved_view) : requested_code;
    std::string return_code = resolved_code;

    // Pre-copy available level catalog BEFORE Stage 2 GPU upload so an OOM
    // cannot leak newly uploaded candidate GPU meshes/textures.
    const auto& prior_rt = *diagnostic_scene_presentation_->tactical_runtime;
    std::vector<std::string> available_codes = prior_rt.available_level_codes;
    if (available_codes.empty())
    {
        try
        {
            available_codes = CollectAvailableSandboxLevelCodes(*content_->game_data);
        }
        catch (const std::bad_alloc&)
        {
            available_codes.clear();
        }
    }

    // Stage 2: Build and upload the complete candidate GPU presentation
    // transactionally while the active level remains live.
    auto candidate = BuildTexturedLevelScenePresentation(
        *host_, *loaded_assets, log_.get());
    if (!candidate || *candidate == nullptr)
    {
        return std::unexpected(
            "non-sandbox level switch presentation failed: " +
            (candidate ? std::string{"empty presentation"} : candidate.error()));
    }

    InitializeNonSandboxTacticalRuntime(**candidate, resolved_code,
        std::move(available_codes), &level_content->spatial, &*content_->game_data,
        prior_rt.level_switch_count + 1U, prior_rt.campaign_progress_saves);
    if ((*candidate)->tactical_runtime == nullptr)
    {
        ReleaseDiagnosticScenePresentation(*candidate);
        return std::unexpected(
            std::string{"non-sandbox level switch tactical runtime initialization failed"});
    }

    // Stage 3: Wait for idle workers, swap LevelTextureStore, and recreate
    // AssetService with rollback on failure.
    if (jobs_ != nullptr)
        jobs_->WaitForIdle();

    std::optional<content::LevelTextureStore> prior_tex_store;
    const bool had_assets = (assets_ != nullptr);
    assets_.reset();
    if (content_->level_texture_store.has_value())
        prior_tex_store.emplace(std::move(*content_->level_texture_store));
    content_->level_texture_store.emplace(std::move(*tex_store));

    std::unique_ptr<runtime::AssetService> next_assets;
    if (jobs_ != nullptr)
    {
        auto created_assets = runtime::AssetService::Create(
            *jobs_, *content_->game_data, *content_->level_texture_store);
        if (!created_assets)
        {
            content_->level_texture_store.reset();
            if (prior_tex_store.has_value())
            {
                content_->level_texture_store.emplace(std::move(*prior_tex_store));
                if (had_assets)
                {
                    if (auto restored_assets = runtime::AssetService::Create(
                            *jobs_, *content_->game_data,
                            *content_->level_texture_store))
                    {
                        assets_ = std::move(*restored_assets);
                    }
                }
            }
            ReleaseDiagnosticScenePresentation(*candidate);
            return std::unexpected(
                "non-sandbox level switch asset service failed: " +
                std::string(runtime::AssetServiceErrorCodeName(
                    created_assets.error().code)));
        }
        next_assets = std::move(*created_assets);
    }

    // Stage 4: Commit ownership atomically, detach/release prior presentation
    // cleanly before attaching new real-time audio, and sync briefing room.
    assets_ = std::move(next_assets);
    content_->level_manifest.emplace(std::move(*manifest));
    content_->level_content.emplace(std::move(*level_content));
    content_stage_ = runtime::ContentStartupStage::LevelContent;

    std::unique_ptr<DiagnosticScenePresentation> prior_presentation =
        std::move(diagnostic_scene_presentation_);
    diagnostic_scene_presentation_ = std::move(*candidate);
    ReleaseDiagnosticScenePresentation(prior_presentation);
    AttachNonSandboxRealtimeAudio();
    SyncBriefingRoomSelectionToLevelCode(resolved_code);
    return return_code;
}

bool OmegaApp::canonical_level_viewer_active() const noexcept
{
    return canonical_level_viewer_enabled_ &&
           presentation_mode_ ==
               runtime::FrontEndPresentationMode::DeveloperDiagnostics &&
           canonical_level_viewer_model_.has_value();
}

std::optional<runtime::CanonicalLevelViewerAccounting>
OmegaApp::canonical_level_viewer_accounting() const noexcept
{
    if (!canonical_level_viewer_active())
        return std::nullopt;
    return runtime::DescribeCanonicalLevelViewer(*canonical_level_viewer_model_);
}

std::optional<runtime::CanonicalLevelViewerCameraControl>
OmegaApp::canonical_level_viewer_camera_control() const noexcept
{
    if (!canonical_level_viewer_active())
        return std::nullopt;
    return canonical_level_viewer_model_->camera_control;
}

std::expected<void, std::string> OmegaApp::SelectCanonicalLevelPage(
    const std::size_t page_index)
{
    if (!canonical_level_viewer_active() || host_ == nullptr)
    {
        return std::unexpected(
            std::string{"canonical level viewer is not active"});
    }
    if (canonical_level_viewer_model_->render_pages.pages.empty())
    {
        return std::unexpected(
            std::string{"canonical level viewer has no renderable pages"});
    }
    if (page_index >= canonical_level_viewer_model_->render_pages.pages.size())
    {
        return std::unexpected(
            std::string{"canonical level viewer page index is out of range"});
    }

    auto candidate_scene = runtime::BuildCanonicalLevelViewerPageScene(
        *canonical_level_viewer_model_, page_index,
        canonical_level_viewer_model_->camera_control);
    if (!candidate_scene)
        return std::unexpected(std::move(candidate_scene.error()));

    auto candidate_presentation = BuildDiagnosticScenePresentation(
        *host_, *candidate_scene,
        canonical_level_viewer_model_->camera_control.raster_mode,
        true, canonical_viewer_surface_texture_);
    if (!candidate_presentation)
        return std::unexpected(std::move(candidate_presentation.error()));

    (*candidate_presentation)->overlay_draw_list = canonical_viewer_hud_draw_list_;

    std::unique_ptr<DiagnosticScenePresentation> prior_presentation =
        std::move(diagnostic_scene_presentation_);
    diagnostic_scene_presentation_ = std::move(*candidate_presentation);
    canonical_level_viewer_model_->active_page_index = page_index;
    ReleaseDiagnosticScenePresentation(prior_presentation);
    RefreshCanonicalLevelViewerHud();

    if (log_ != nullptr)
    {
        const runtime::CanonicalLevelViewerAccounting accounting =
            runtime::DescribeCanonicalLevelViewer(*canonical_level_viewer_model_);
        std::string vis_suffix;
        if (page_index < canonical_level_viewer_model_->render_pages.pages.size())
        {
            const auto vis = runtime::EvaluatePageFrustumVisibility(
                *canonical_level_viewer_model_,
                canonical_level_viewer_model_->render_pages.pages[page_index]);
            if (vis)
            {
                vis_suffix = " frustum_visible=" +
                             std::to_string(vis->possibly_visible_meshes) +
                             " frustum_culled=" +
                             std::to_string(vis->culled_meshes);
            }
        }
        log_->Info("canonical_viewer",
            "switched canonical level page: active_page=" +
                std::to_string(accounting.active_page_index) + "/" +
                std::to_string(accounting.page_count) +
                " active_meshes=" +
                std::to_string(accounting.active_page_mesh_count) +
                vis_suffix);
    }
    return {};
}

std::expected<std::size_t, std::string> OmegaApp::StepCanonicalLevelPage(
    const std::ptrdiff_t delta)
{
    if (!canonical_level_viewer_active())
    {
        return std::unexpected(
            std::string{"canonical level viewer is not active"});
    }
    const std::size_t page_count =
        canonical_level_viewer_model_->render_pages.pages.size();
    if (page_count == 0U)
    {
        return std::unexpected(
            std::string{"canonical level viewer has no renderable pages"});
    }
    if (canonical_level_viewer_model_->active_page_index >= page_count)
    {
        return std::unexpected(
            std::string{"canonical level viewer active page index is out of range"});
    }

    std::size_t target_index = canonical_level_viewer_model_->active_page_index;
    if (delta > 0)
    {
        const std::size_t step = static_cast<std::size_t>(delta) % page_count;
        target_index = (target_index + step) % page_count;
    }
    else if (delta < 0)
    {
        const std::size_t magnitude =
            static_cast<std::size_t>(-(delta + 1)) + 1U;
        const std::size_t step = magnitude % page_count;
        target_index = (target_index + page_count - step) % page_count;
    }

    auto selected = SelectCanonicalLevelPage(target_index);
    if (!selected)
        return std::unexpected(std::move(selected.error()));
    return target_index;
}

std::expected<void, std::string> OmegaApp::ApplyCanonicalLevelViewerCameraDelta(
    const runtime::CanonicalLevelViewerCameraDelta& delta)
{
    if (!canonical_level_viewer_active())
    {
        return std::unexpected(
            std::string{"canonical level viewer is not active"});
    }

    auto next_control = runtime::StepCanonicalLevelViewerCameraControl(
        canonical_level_viewer_model_->camera_control, delta);
    if (!next_control)
        return std::unexpected(std::move(next_control.error()));

    auto next_camera = runtime::ComposeCanonicalLevelViewerCamera(
        canonical_level_viewer_model_->base_view, *next_control);
    if (!next_camera)
        return std::unexpected(std::move(next_camera.error()));

    if (diagnostic_scene_presentation_ &&
        !diagnostic_scene_presentation_->environment_draw_list.empty())
    {
        const auto& pages = canonical_level_viewer_model_->render_pages.pages;
        const std::size_t active_page =
            canonical_level_viewer_model_->active_page_index;
        if (active_page >= pages.size())
        {
            return std::unexpected(
                std::string{"canonical level viewer active page index is out of range"});
        }
        const asset::SceneIR& page_scene = pages[active_page].scene;
        const std::span<const runtime::RenderMeshDrawCommand> current_env =
            diagnostic_scene_presentation_->environment_draw_list.commands();
        if (current_env.size() !=
                diagnostic_scene_presentation_->environment_command_count ||
            current_env.size() != page_scene.mesh_instances.size() ||
            current_env.size() >= runtime::kMaximumRenderMeshDrawsPerFrame ||
            !diagnostic_scene_presentation_->actor_mesh_handle.valid())
        {
            return std::unexpected(
                std::string{"canonical level viewer presentation state is invalid"});
        }

        const bool use_shaded_surface =
            canonical_viewer_surface_texture_.valid() &&
            next_control->raster_mode == runtime::RenderMeshRasterMode::Fill;
        auto& commands = diagnostic_scene_presentation_->draw_command_scratch;
        if (commands.size() < current_env.size() + 1U)
        {
            try
            {
                commands.resize(current_env.size() + 1U);
            }
            catch (const std::bad_alloc&)
            {
                return std::unexpected(
                    std::string{"canonical level viewer draw-list allocation failed"});
            }
        }
        for (std::size_t index = 0U; index < current_env.size(); ++index)
        {
            const auto composed = runtime::ComposeObjectToClip(
                *next_camera, page_scene.mesh_instances[index].local_to_world);
            if (!composed)
            {
                return std::unexpected(
                    std::string{"canonical level viewer transform is non-finite"});
            }
            commands[index] = current_env[index];
            commands[index].object_to_clip = *composed;
            commands[index].raster_mode = next_control->raster_mode;
            commands[index].texture = use_shaded_surface
                ? canonical_viewer_surface_texture_
                : runtime::RenderTextureHandle{};
            commands[index].color = use_shaded_surface
                ? runtime::RenderMeshColorRgba8{
                      .red = 232U,
                      .green = 240U,
                      .blue = 248U,
                      .alpha = 255U,
                  }
                : runtime::RenderMeshColorRgba8{
                      .red = 112U,
                      .green = 220U,
                      .blue = 255U,
                      .alpha = 255U,
                  };
        }

        auto next_env_draw_list = AssignValidatedRenderMeshDrawList(
            diagnostic_scene_presentation_->staged_draw_list_scratch,
            std::span<const runtime::RenderMeshDrawCommand>{
                commands.data(), current_env.size()},
            "canonical level viewer draw-list update failed: ");
        if (!next_env_draw_list)
        {
            return std::unexpected(
                std::string{"canonical level viewer draw-list update failed"});
        }

        const simulation::Position3 actor_position =
            simulation_ != nullptr
                ? simulation_->PositionOf(debug_locomotion_entity_)
                      .value_or(simulation::Position3{})
                : simulation::Position3{};
        const auto actor_object_to_clip = runtime::ComposeObjectToClip(
            *next_camera,
            PlanProjectDiagnosticActorMeshTransform(actor_position));
        if (!actor_object_to_clip)
        {
            return std::unexpected(
                std::string{"canonical level viewer actor transform is non-finite"});
        }
        commands[current_env.size()] = runtime::RenderMeshDrawCommand{
            .mesh = diagnostic_scene_presentation_->actor_mesh_handle,
            .object_to_clip = *actor_object_to_clip,
            .color = kDiagnosticActorMeshColor,
            .raster_mode = runtime::RenderMeshRasterMode::Fill,
        };
        auto next_draw_list = AssignValidatedRenderMeshDrawList(
            diagnostic_scene_presentation_->draw_list,
            std::span<const runtime::RenderMeshDrawCommand>{
                commands.data(), current_env.size() + 1U},
            "canonical level viewer draw-list update failed: ");
        if (!next_draw_list)
        {
            return std::unexpected(
                std::string{"canonical level viewer draw-list update failed"});
        }

        diagnostic_scene_presentation_->camera = *next_camera;
        diagnostic_scene_presentation_->environment_draw_list =
            diagnostic_scene_presentation_->staged_draw_list_scratch;
    }
    else if (diagnostic_scene_presentation_)
    {
        diagnostic_scene_presentation_->camera = *next_camera;
    }

    const runtime::RenderMeshRasterMode prior_raster_mode =
        canonical_level_viewer_model_->camera_control.raster_mode;
    canonical_level_viewer_model_->camera_control = *next_control;
    if (prior_raster_mode != next_control->raster_mode)
        RefreshCanonicalLevelViewerHud();
    return {};
}

bool OmegaApp::sandbox_3d_active() const noexcept
{
    return sandbox_3d_enabled_ &&
           presentation_mode_ ==
               runtime::FrontEndPresentationMode::DeveloperDiagnostics &&
           diagnostic_scene_presentation_ != nullptr &&
           diagnostic_scene_presentation_->sandbox.has_value();
}

std::optional<Sandbox3DSnapshot> OmegaApp::sandbox_3d_snapshot() const noexcept
{
    if (!sandbox_3d_active())
        return std::nullopt;
    const Sandbox3DState& s = *diagnostic_scene_presentation_->sandbox;
    std::uint32_t fired_triggers = 0U;
    for (std::uint32_t i = 0U; i < s.trigger_count; ++i)
    {
        if (s.triggers[i].fired)
            ++fired_triggers;
    }
    std::uint32_t alive_npcs = 0U;
    std::uint32_t alerted_or_chasing_npcs = 0U;
    for (std::uint32_t i = 0U; i < s.npc_count; ++i)
    {
        if (s.npcs[i].health.alive)
        {
            ++alive_npcs;
            if (s.npcs[i].awareness.state == gameplay::NpcState::Alerted ||
                s.npcs[i].awareness.state == gameplay::NpcState::Chasing)
            {
                ++alerted_or_chasing_npcs;
            }
        }
    }
    const std::optional<gameplay::InventoryItem> active_item =
        gameplay::GetActiveItem(s.loadout);
    std::array<gameplay::MissionObjectiveState, 3U> objective_states{
        gameplay::MissionObjectiveState::Locked,
        gameplay::MissionObjectiveState::Locked,
        gameplay::MissionObjectiveState::Locked,
    };
    std::uint32_t mission_phase = 1U;
    std::uint32_t mission_node_count = 0U;
    std::uint32_t completed_required = 0U;
    std::uint32_t total_required = kSandboxMissionRequiredCount;
    std::uint32_t checkpoint_mask = 0U;
    bool bonus_completed = false;
    gameplay::MissionOutcome mission_outcome = gameplay::MissionOutcome::InProgress;
    gameplay::MissionFailureReason mission_failure_reason =
        gameplay::MissionFailureReason::None;
    if (s.mission_graph)
    {
        const gameplay::MissionGraphRuntime& graph = *s.mission_graph;
        objective_states[0U] = graph.StateOf(1U)
            .value_or(gameplay::MissionObjectiveState::Locked);
        objective_states[1U] = graph.StateOf(2U)
            .value_or(gameplay::MissionObjectiveState::Locked);
        objective_states[2U] = graph.StateOf(3U)
            .value_or(gameplay::MissionObjectiveState::Locked);
        mission_phase = SandboxMissionDisplayPhase(
            graph, s.mission_total_phases, s.mission_node_phases,
            s.mission_node_required);
        mission_node_count = static_cast<std::uint32_t>(graph.NodeCount());
        completed_required = static_cast<std::uint32_t>(graph.CompletedRequiredCount());
        total_required = static_cast<std::uint32_t>(graph.TotalRequiredCount());
        checkpoint_mask = graph.CheckpointMask();
        if (s.mission_optional_node_id != 0U)
        {
            bonus_completed =
                graph.StateOf(s.mission_optional_node_id) ==
                gameplay::MissionObjectiveState::Completed;
        }
        mission_outcome = graph.Outcome();
        mission_failure_reason = graph.FailureReason();
    }
    const AudioServiceSnapshot audio_snap =
        audio_ != nullptr ? audio_->Snapshot() : AudioServiceSnapshot{};
    const runtime::AudioMixStreamStats rt_stats =
        s.realtime_audio_stream ? s.realtime_audio_stream->Stats()
                                : runtime::AudioMixStreamStats{};
    const bool mp_running =
        s.mp_session != nullptr && s.mp_session->IsRunning();
    const multiplayer_net::MpSessionRunnerStats mp_stats =
        mp_running ? s.mp_session->Stats() : multiplayer_net::MpSessionRunnerStats{};
    std::string mp_local_player_name;
    if (mp_running)
    {
        const auto view = s.mp_session->ViewModel();
        if (view.local_slot < view.slots.size() &&
            !view.slots[view.local_slot].player_name.view().empty())
        {
            mp_local_player_name.assign(
                view.slots[view.local_slot].player_name.view());
        }
        else if (mp_player_name_.has_value() && !mp_player_name_->empty())
        {
            mp_local_player_name = *mp_player_name_;
        }
        else
        {
            mp_local_player_name = s.mp_host_mode ? "Host" : "Client";
        }
    }
    std::size_t mp_peers_with_pose = 0U;
    std::array<asset::Float3IR, 3U> mp_peer_positions{};
    for (std::size_t p = 0U; p < s.mp_remote_peer_count && p < mp_peer_positions.size(); ++p)
    {
        if (s.mp_remote_peers[p].has_pose)
        {
            const auto& pose = s.mp_remote_peers[p].interpolated_pose;
            mp_peer_positions[mp_peers_with_pose] = asset::Float3IR{
                .x = pose.pos[0U],
                .y = pose.pos[1U],
                .z = pose.pos[2U],
            };
            ++mp_peers_with_pose;
        }
    }
    return Sandbox3DSnapshot{
        .camera_mode = s.camera_mode,
        .free_fly_pose = s.free_fly_pose,
        .player_yaw = s.player_yaw,
        .player_state = s.player_state,
        .player_health = s.player_health,
        .player_weapon = s.player_weapon,
        .active_loadout_slot = s.loadout.active_slot,
        .active_weapon_item_id = active_item ? active_item->spec.item_id : std::uint16_t{0U},
        .active_magazine_ammo = active_item ? active_item->magazine_ammo : std::uint16_t{0U},
        .active_reserve_ammo = active_item ? active_item->reserve_ammo : std::uint16_t{0U},
        .blocked_empty_shots = s.blocked_empty_shots,
        .reload_count = s.reload_count,
        .mission_graph_active = s.mission_graph.has_value(),
        .objective_states = objective_states,
        .mission_graph_phase = mission_phase,
        .mission_graph_total_phases = s.mission_total_phases,
        .mission_graph_node_count = mission_node_count,
        .mission_graph_completed_required = completed_required,
        .mission_graph_total_required = total_required,
        .mission_graph_checkpoint_mask = checkpoint_mask,
        .mission_graph_bonus_completed = bonus_completed,
        .mission_outcome = mission_outcome,
        .mission_failure_reason = mission_failure_reason,
        .checkpoint_saved = s.saved_checkpoint.has_value(),
        .checkpoint_capture_count = s.checkpoint_capture_count,
        .checkpoint_restore_count = s.checkpoint_restore_count,
        .total_triggers = s.trigger_count,
        .fired_triggers = fired_triggers,
        .npc_count = s.npc_count,
        .alive_npc_count = alive_npcs,
        .alerted_or_chasing_npc_count = alerted_or_chasing_npcs,
        .player_shots_fired = s.player_shots_fired,
        .player_hits_landed = s.player_hits_landed,
        .npc_shots_fired = s.npc_shots_fired,
        .level_mesh_count = static_cast<std::uint32_t>(s.environment_mesh_count),
        .collision_triangle_count = s.collision_triangles.size(),
        .bvh_active = !s.collision_bvh.empty(),
        .bvh_node_count = s.collision_bvh.node_count(),
        .active_camera_eye = s.active_camera_eye,
        .follow_camera_clipped = s.follow_camera_clipped,
        .follow_pitch_offset = s.follow_pitch_offset,
        .mouse_look_captured = s.mouse_look_captured,
        .player_crouching = s.player_crouching,
        .player_sprinting = s.player_sprinting,
        .player_aiming = s.player_aiming,
        .camera_stance_height_offset = s.camera_stance_height_offset,
        .camera_sprint_distance_offset = s.camera_sprint_distance_offset,
        .camera_air_height_offset = s.camera_air_height_offset,
        .camera_aim_blend = s.camera_aim_blend,
        .uses_loaded_level_geometry = s.uses_loaded_level_geometry,
        .uses_cooked_package_geometry = s.uses_cooked_package_geometry,
        .uses_scene_manifest = s.uses_scene_manifest,
        .uses_manifest_objectives = s.uses_manifest_objectives,
        .view_mode = s.view_mode,
        .level_details_open = s.level_details_open,
        .level_browser_open = s.level_browser_open,
        .common_models_selected = s.common_models_selected,
        .model_inventory_available = s.SelectedModels().has_value(),
        .model_inventory_candidates = s.SelectedModels() ? s.SelectedModels()->candidates : 0U,
        .cover_segment_count = s.cover_segments.size(),
        .player_in_cover = s.player_in_cover,
        .active_cover_height = s.player_in_cover
            ? std::optional<gameplay::CoverHeight>{s.active_cover_height}
            : std::nullopt,
        .cover_blocked_shots = s.cover_blocked_shots,
        .environment_textured = s.environment_texture_handle.valid(),
        .hud_active = s.hud_texture_handle.valid() && s.view_mode != Sandbox3DViewMode::Scenery &&
                      !s.hud_draw_list.empty(),
        .hud_update_count = s.hud_update_count,
        .hud_text = s.view_mode == Sandbox3DViewMode::Scenery ? std::string{} : s.hud_last_text,
        .telemetry_hud_enabled = telemetry_and_panel_state_ != nullptr &&
                                 telemetry_and_panel_state_->telemetry_hud_enabled,
        .telemetry_hud_summary = telemetry_and_panel_state_ != nullptr
            ? telemetry_and_panel_state_->frame_time_tracker.FormatHudSummary()
            : std::string{},
        .input_profile_conflict_free = s.input_profile_conflict_free,
        .input_profile_loaded_from_file = input_profile_loaded_from_file_,
        .audio_active_voices = s.audio_mixer ? s.audio_mixer->ActiveVoiceCount() : 0U,
        .audio_voices_triggered = s.audio_voices_triggered,
        .audio_mixed_frames = s.audio_mixed_frames,
        .audio_nonzero_samples = s.audio_nonzero_samples,
        .audio_jump_cues_triggered = s.audio_jump_cues_triggered,
        .audio_land_cues_triggered = s.audio_land_cues_triggered,
        .audio_footstep_cues_triggered = s.audio_footstep_cues_triggered,
        .audio_hit_cues_triggered = s.audio_hit_cues_triggered,
        .uses_cooked_audio_clip = s.uses_cooked_audio_clip,
        .realtime_audio_attached =
            s.realtime_audio_attached && audio_snap.realtime_mix_attached,
        .realtime_audio_enqueued = s.realtime_audio_enqueued,
        .realtime_audio_commands_processed = rt_stats.commands_processed,
        .realtime_audio_frames_pulled = audio_snap.realtime_mix_frames_pulled,
        .cooked_cache_generation = s.cooked_cache_generation,
        .cooked_reload_count = s.cooked_reload_count,
        .campaign_progress_saves = s.campaign_progress_saves,
        .skinned_actors_active = s.skinned_actors_active,
        .player_anim_time = s.player_anim_time,
        .player_walk_blend = s.player_walk_blend,
        .player_crouch_blend = s.player_crouch_blend,
        .player_aim_blend = s.player_aim_blend,
        .uses_cooked_animation_clips = s.uses_cooked_animation_clips,
        .cooked_animation_clip_count = s.cooked_animation_clip_count,
        .player_skinned_sample_vertex = s.player_skinned_sample_vertex,
        .actor_skin_uploads = s.actor_skin_uploads,
        .npc_alert_mesh_active = s.npc_alert_mesh_handle.valid(),
        .stealth_noise_alerts_triggered = s.stealth_noise_alerts_triggered,
        .active_projectile_count = s.projectiles.ActiveCount(),
        .projectiles_spawned = s.projectiles_spawned,
        .projectile_bounces = s.projectile_bounces,
        .projectile_detonations = s.projectile_detonations,
        .projectile_splash_hits = s.projectile_splash_hits,
        .active_tracer_count = s.tracer_count,
        .tracers_spawned = s.tracers_spawned,
        .mp_session_active = mp_running,
        .mp_is_host = mp_running && s.mp_host_mode,
        .mp_bound_port = mp_running ? s.mp_bound_port : std::uint16_t{0U},
        .mp_local_player_name = std::move(mp_local_player_name),
        .mp_remote_peer_count = s.mp_remote_peer_count,
        .mp_remote_peers_with_pose = mp_peers_with_pose,
        .mp_remote_peer_positions = mp_peer_positions,
        .mp_pose_packets_sent = mp_stats.pose_packets_sent,
        .mp_pose_packets_received = mp_stats.pose_packets_received,
        .mp_coop_events_sent = s.mp_coop_events_sent,
        .mp_coop_events_received = s.mp_coop_events_received,
        .mp_shared_objective_mask = s.mp_shared_objective_mask,
        .mp_coop_objective_syncs = s.mp_coop_objective_syncs,
        .mp_remote_projectiles_spawned = s.mp_remote_projectiles_spawned,
        .mp_remote_npc_hits_applied = s.mp_remote_npc_hits_applied,
        .uses_loaded_level_texture = s.uses_loaded_level_texture,
        .loaded_level_texture_width = s.loaded_level_texture_width,
        .loaded_level_texture_height = s.loaded_level_texture_height,
        .loaded_level_cell_count = s.loaded_level_cell_count,
        .loaded_level_rendered_cell_count = s.loaded_level_rendered_cell_count,
        .loaded_level_shared_cell_count = s.loaded_level_shared_cell_count,
        .loaded_level_texture_count = s.loaded_level_texture_count,
        .requested_texture_count = s.requested_texture_count,
        .mip_texture_count = s.mip_texture_count,
        .mip_level_count = s.mip_level_count,
        .mip_logical_bytes = s.mip_logical_bytes,
        .mip_omitted_count = s.mip_omitted_count,
        .fallback_visual_mesh_count = s.fallback_visual_mesh_count,
        .uses_loaded_level_audio = s.uses_loaded_level_audio,
        .loaded_level_audio_clip_count = s.loaded_level_audio_clip_count,
        .mounted_audio_examined = s.mounted_audio_examined,
        .mounted_audio_decoded = s.mounted_audio_decoded,
        .mounted_audio_eligible = s.mounted_audio_eligible,
        .mounted_audio_truncated = s.mounted_audio_truncated,
        .mounted_audio_read_failed = s.mounted_audio_read_failed,
        .provisional_visual_mesh_count = s.provisional_visual_mesh_count,
        .provisional_visual_decoded_cells = s.provisional_visual_decoded_cells,
        .provisional_visual_total_cells = s.provisional_visual_total_cells,
        .uses_provisional_vum_visual_meshes = s.uses_provisional_vum_visual_meshes,
        .uses_vum_vertex_lighting = s.uses_vum_vertex_lighting,
        .provisional_pop_npc_spawn_count = s.provisional_pop_npc_spawn_count,
        .provisional_pop_nav_node_count = s.provisional_pop_nav_node_count,
        .active_pop_npc_count = s.active_pop_npc_count,
        .active_pop_patrol_waypoint_count = s.active_pop_patrol_waypoint_count,
        .active_level_code = s.active_level_code,
        .active_level_index = s.active_level_index,
        .available_level_count =
            static_cast<std::uint32_t>(s.available_level_codes.size()),
        .level_switch_count = s.level_switch_count,
        .completed_steps = s.completed_steps,
    };
}

std::expected<void, std::string> OmegaApp::SetSandbox3DCameraMode(
    const Sandbox3DCameraMode mode)
{
    if (!sandbox_3d_active())
        return std::unexpected(std::string{"3D sandbox is not active"});
    if (mode != Sandbox3DCameraMode::ThirdPersonFollow &&
        mode != Sandbox3DCameraMode::FreeFly)
    {
        return std::unexpected(std::string{"3D sandbox camera mode is invalid"});
    }
    Sandbox3DState& sandbox = *diagnostic_scene_presentation_->sandbox;
    const Sandbox3DCameraMode prior_mode = sandbox.camera_mode;
    const runtime::FreeFlyPose prior_pose = sandbox.free_fly_pose;
    if (mode == Sandbox3DCameraMode::FreeFly &&
        prior_mode != Sandbox3DCameraMode::FreeFly)
    {
        const SandboxFollowCameraRig follow_rig = ComputeClippedSandboxFollowRig(sandbox);
        sandbox.free_fly_pose = SeedFreeFlyPoseFromLookAt(
            follow_rig.eye, follow_rig.target);
    }
    sandbox.camera_mode = mode;
    auto refreshed = RefreshSandbox3DDrawList();
    if (!refreshed)
    {
        sandbox.camera_mode = prior_mode;
        sandbox.free_fly_pose = prior_pose;
        return std::unexpected(std::move(refreshed.error()));
    }
    return {};
}

std::expected<Sandbox3DCameraMode, std::string>
OmegaApp::ToggleSandbox3DCameraMode()
{
    if (!sandbox_3d_active())
        return std::unexpected(std::string{"3D sandbox is not active"});
    const Sandbox3DCameraMode next_mode =
        diagnostic_scene_presentation_->sandbox->camera_mode ==
                Sandbox3DCameraMode::ThirdPersonFollow
            ? Sandbox3DCameraMode::FreeFly
            : Sandbox3DCameraMode::ThirdPersonFollow;
    auto switched = SetSandbox3DCameraMode(next_mode);
    if (!switched)
        return std::unexpected(std::move(switched.error()));
    return next_mode;
}

std::expected<void, std::string> OmegaApp::StepSandbox3DSimulationOnly(
    const Sandbox3DInput& input, const float dt)
{
    if (!sandbox_3d_active())
        return std::unexpected(std::string{"3D sandbox is not active"});
    if (!std::isfinite(dt) || !(dt > 0.0F))
    {
        return std::unexpected(
            std::string{"3D sandbox step delta must be finite and positive"});
    }

    Sandbox3DState& sandbox = *diagnostic_scene_presentation_->sandbox;
    if (sandbox.level_details_open)
        return {};
    sandbox.level_preview_seconds = std::max(0.0F, sandbox.level_preview_seconds - dt);
    sandbox.checkpoint_seconds = std::max(0.0F, sandbox.checkpoint_seconds - dt);
    const float move_forward = SanitizeFiniteOrZero(input.move_forward);
    const float move_strafe = SanitizeFiniteOrZero(input.move_strafe);
    const float camera_vertical = SanitizeFiniteOrZero(input.camera_vertical);
    const float yaw_delta = SanitizeFiniteOrZero(input.yaw_delta);
    const float pitch_delta = SanitizeFiniteOrZero(input.pitch_delta);
    const float raw_mouse_dx = std::isfinite(input.mouse_delta_x)
        ? std::clamp(input.mouse_delta_x, -500.0F, 500.0F)
        : 0.0F;
    const float raw_mouse_dy = std::isfinite(input.mouse_delta_y)
        ? std::clamp(input.mouse_delta_y, -500.0F, 500.0F)
        : 0.0F;

    if (input.release_mouse_look_capture)
    {
        sandbox.mouse_look_captured = false;
        sandbox.smoothed_mouse_dx = 0.0F;
        sandbox.smoothed_mouse_dy = 0.0F;
    }
    else if (input.toggle_mouse_look_capture)
    {
        sandbox.mouse_look_captured = !sandbox.mouse_look_captured;
        if (!sandbox.mouse_look_captured)
        {
            sandbox.smoothed_mouse_dx = 0.0F;
            sandbox.smoothed_mouse_dy = 0.0F;
        }
    }

    const float smooth_dt = std::clamp(dt, 0.0F, 1.0F);
    const float mouse_blend =
        (smooth_dt > 0.0F) ? (1.0F - std::exp(-smooth_dt * 24.0F)) : 1.0F;
    sandbox.smoothed_mouse_dx +=
        (raw_mouse_dx - sandbox.smoothed_mouse_dx) * mouse_blend;
    sandbox.smoothed_mouse_dy +=
        (raw_mouse_dy - sandbox.smoothed_mouse_dy) * mouse_blend;
    if (!std::isfinite(sandbox.smoothed_mouse_dx) ||
        std::fabs(sandbox.smoothed_mouse_dx) < 1e-4F)
    {
        sandbox.smoothed_mouse_dx = 0.0F;
    }
    if (!std::isfinite(sandbox.smoothed_mouse_dy) ||
        std::fabs(sandbox.smoothed_mouse_dy) < 1e-4F)
    {
        sandbox.smoothed_mouse_dy = 0.0F;
    }
    const float mouse_yaw =
        sandbox.smoothed_mouse_dx * kSandboxMouseLookRadiansPerPixel * sandbox.ViewRightSign();
    const float mouse_pitch =
        -sandbox.smoothed_mouse_dy * kSandboxMouseLookRadiansPerPixel;

    if (sandbox.view_mode != Sandbox3DViewMode::Diagnostics)
    {
        sandbox.bookmark_seconds = std::max(0.0F, sandbox.bookmark_seconds - dt);
        const runtime::FreeFlyInput inspection_input{
            .forward = move_forward,
            .strafe = move_strafe,
            .vertical = camera_vertical,
            .yaw_delta = yaw_delta + mouse_yaw,
            .pitch_delta = pitch_delta + mouse_pitch,
        };
        sandbox.inspection_pose = AdvanceSandboxFreeFly(
            sandbox.inspection_pose, inspection_input, sandbox.free_fly_move_speed * dt);
        return {};
    }

    if (input.toggle_camera_mode)
    {
        if (sandbox.camera_mode == Sandbox3DCameraMode::ThirdPersonFollow)
        {
            const SandboxFollowCameraRig follow_rig =
                ComputeClippedSandboxFollowRig(sandbox);
            sandbox.free_fly_pose = SeedFreeFlyPoseFromLookAt(
                follow_rig.eye, follow_rig.target);
            sandbox.camera_mode = Sandbox3DCameraMode::FreeFly;
        }
        else
        {
            sandbox.camera_mode = Sandbox3DCameraMode::ThirdPersonFollow;
        }
    }

    if (sandbox.audio_caption_seconds > 0.0F)
    {
        if (std::isfinite(dt) && dt > 0.0F)
            sandbox.audio_caption_seconds -= dt;
        if (sandbox.audio_caption_seconds <= 0.0F)
        {
            sandbox.audio_caption_seconds = 0.0F;
            sandbox.audio_caption_badge = {};
        }
    }
    if (!sandbox.player_health.alive)
        sandbox.ResetInputToggleLatches();

    const bool in_follow_mode =
        sandbox.camera_mode == Sandbox3DCameraMode::ThirdPersonFollow;
    if (in_follow_mode && input.jump_pressed && sandbox.player_health.alive &&
        sandbox.player_in_cover)
    {
        sandbox.player_in_cover = false;
        sandbox.active_cover_segment_index.reset();
        sandbox.player_skin_dirty = true;
    }
    const float input_move_mag = std::hypot(move_forward, move_strafe);
    const bool is_aiming =
        in_follow_mode && sandbox.player_health.alive && input.aim_held;
    const bool manual_crouch =
        in_follow_mode && sandbox.player_health.alive && input.crouch_held;
    const bool is_crouching =
        sandbox.player_health.alive && (manual_crouch || sandbox.player_in_cover);
    const bool is_sprinting =
        in_follow_mode && sandbox.player_health.alive &&
        input.sprint_held && !is_aiming && !input.crouch_held &&
        !sandbox.player_in_cover &&
        sandbox.player_state.grounded && (input_move_mag > 0.05F);
    sandbox.player_crouching = is_crouching;
    sandbox.player_sprinting = is_sprinting;
    sandbox.player_aiming = is_aiming;

    gameplay::CharacterInput player_move_input{};
    if (sandbox.camera_mode == Sandbox3DCameraMode::FreeFly)
    {
        const runtime::FreeFlyInput ff_input{
            .forward = move_forward,
            .strafe = move_strafe,
            .vertical = camera_vertical,
            .yaw_delta = yaw_delta + mouse_yaw,
            .pitch_delta = pitch_delta + mouse_pitch,
        };
        sandbox.free_fly_pose = AdvanceSandboxFreeFly(
            sandbox.free_fly_pose, ff_input, sandbox.free_fly_move_speed * dt);
    }
    else
    {
        // Follow uses +sin(yaw) while free fly uses -sin(yaw). The view
        // convention is already accounted for in mouse_yaw and the input adapter.
        sandbox.player_yaw =
            WrapSandboxRadians(sandbox.player_yaw + yaw_delta - mouse_yaw);
        const auto [pitch_min, pitch_max] = SandboxFollowPitchOffsetBounds(
            EffectiveSandboxFollowDistance(sandbox),
            EffectiveSandboxFollowHeight(sandbox));
        sandbox.follow_pitch_offset = std::clamp(
            SanitizeFiniteOrZero(sandbox.follow_pitch_offset) + pitch_delta + mouse_pitch,
            pitch_min, pitch_max);
        const asset::Float3IR forward = SandboxPlayerForward(sandbox.player_yaw);
        const asset::Float3IR right{
            .x = forward.y,
            .y = -forward.x,
            .z = 0.0F,
        };
        if (sandbox.player_health.alive)
        {
            player_move_input.move = asset::Float3IR{
                .x = forward.x * move_forward + right.x * move_strafe,
                .y = forward.y * move_forward + right.y * move_strafe,
                .z = 0.0F,
            };
        }
    }
    player_move_input.jump_requested =
        in_follow_mode && input.jump_pressed && sandbox.player_health.alive;

    // CharacterController::StepCharacter normalizes input.move to params.move_speed,
    // so apply crouch (0.55x) / sprint (1.35x) scaling on a local CharacterControllerParams
    // copy while leaving sandbox.player_params invariant.
    float speed_scale = 1.0F;
    if (in_follow_mode && sandbox.player_health.alive)
    {
        if (is_crouching)
            speed_scale = 0.55F;
        else if (is_sprinting)
            speed_scale = 1.35F;
    }
    gameplay::CharacterControllerParams step_params = sandbox.player_params;
    // The controller normalizes nonzero vectors. Preserve partial stick
    // deflection and cap digital diagonals at the normal top speed.
    step_params.move_speed = sandbox.player_params.move_speed * speed_scale *
        std::min(1.0F, input_move_mag);

    // Step kinematic player character against SpatialBvh broadphase scratch.
    const bool was_grounded = sandbox.player_state.grounded;
    const asset::Float3IR player_pos_before = sandbox.player_state.position;
    const double raw_player_cull =
        static_cast<double>(step_params.radius) +
        static_cast<double>(step_params.move_speed) *
            static_cast<double>(dt) +
        2.0;
    const float player_cull_radius =
        std::isfinite(raw_player_cull)
            ? static_cast<float>(std::clamp(raw_player_cull, 1.0, 256.0))
            : 256.0F;
    QuerySandboxNearbyTriangles(sandbox.collision_bvh,
        sandbox.player_state.position, player_cull_radius,
        sandbox.bvh_query_scratch, sandbox.player_nearby_scratch);
    const auto stepped_player = gameplay::StepCharacter(sandbox.player_state,
        player_move_input, step_params, sandbox.player_nearby_scratch, dt);
    sandbox.player_state = sandbox.HasMountedGeometry()
        ? KeepMountedGroundContact(sandbox.collision_bvh, sandbox.player_state,
              stepped_player, player_move_input, step_params, sandbox.player_nearby_scratch)
        : stepped_player;

    const double move_dx = static_cast<double>(sandbox.player_state.position.x) -
                           static_cast<double>(player_pos_before.x);
    const double move_dy = static_cast<double>(sandbox.player_state.position.y) -
                           static_cast<double>(player_pos_before.y);
    const double horiz_dist = std::sqrt(move_dx * move_dx + move_dy * move_dy);

    // Advance player humanoid animation clock & Idle/Walk blend from horizontal speed.
    const float safe_anim_dt =
        static_cast<float>(std::clamp(static_cast<double>(dt), 0.0, 0.25));
    if (sandbox.skinned_actors_active)
    {
        const double denom = std::max(
            1e-4, static_cast<double>(sandbox.player_params.move_speed) *
                      static_cast<double>(safe_anim_dt));
        const float target_blend =
            (std::isfinite(horiz_dist) && safe_anim_dt > 0.0F)
                ? static_cast<float>(std::clamp(horiz_dist / denom, 0.0, 1.0))
                : 0.0F;
        sandbox.player_walk_blend = target_blend;
        sandbox.player_anim_time =
            std::fmod(sandbox.player_anim_time + safe_anim_dt, 1000.0F);
        sandbox.player_skin_dirty = true;
    }

    if (log_ != nullptr && log_->WouldWrite(runtime::LogSeverity::Debug))
    {
        const gameplay::CharacterState& pp = sandbox.player_state;
        log_->Debug("sandbox_player",
            "pos=(" + std::to_string(pp.position.x) + "," +
                std::to_string(pp.position.y) + "," +
                std::to_string(pp.position.z) +
                ") grounded=" + (pp.grounded ? "yes" : "no") +
                " nearby=" + std::to_string(sandbox.player_nearby_scratch.size()));
    }

    // Helper to enqueue a lock-free SPSC sound cue onto the live SDL audio stream.
    auto enqueue_rt_cue = [&](const runtime::AudioClipHandle clip,
                              const float gain,
                              const float pan = 0.0F) noexcept -> bool {
        if (sandbox.realtime_audio_stream && !clip.IsNull())
        {
            if (sandbox.realtime_audio_stream->TryEnqueuePlay(
                    clip, runtime::AudioPlayParams{.gain = gain, .pan = pan}))
            {
                ++sandbox.realtime_audio_enqueued;
                return true;
            }
        }
        return false;
    };

    // Procedural locomotion audio cues: jump launch, landing impact, and
    // stride-accumulated left/right alternating footsteps (active only while
    // alive in ThirdPersonFollow so FreeFly and dead states never leak cues).
    if (!in_follow_mode || !sandbox.player_health.alive)
    {
        sandbox.footstep_distance_accum = 0.0F;
    }
    else if (was_grounded && !sandbox.player_state.grounded &&
             sandbox.player_state.velocity.z > 0.0F)
    {
        if (sandbox.audio_mixer && !sandbox.jump_cue_clip.IsNull())
        {
            if (sandbox.audio_mixer->Play(
                    sandbox.jump_cue_clip,
                    runtime::AudioPlayParams{.gain = 0.45F, .pan = 0.0F}))
            {
                ++sandbox.audio_voices_triggered;
            }
        }
        enqueue_rt_cue(sandbox.rt_jump_cue_clip, 0.45F, 0.0F);
        ++sandbox.audio_jump_cues_triggered;
        sandbox.footstep_distance_accum = 0.0F;
    }
    else if (!was_grounded && sandbox.player_state.grounded)
    {
        if (sandbox.audio_mixer && !sandbox.land_cue_clip.IsNull())
        {
            if (sandbox.audio_mixer->Play(
                    sandbox.land_cue_clip,
                    runtime::AudioPlayParams{.gain = 0.55F, .pan = 0.0F}))
            {
                ++sandbox.audio_voices_triggered;
            }
        }
        enqueue_rt_cue(sandbox.rt_land_cue_clip, 0.55F, 0.0F);
        ++sandbox.audio_land_cues_triggered;
        sandbox.footstep_distance_accum = 0.0F;
    }
    else if (sandbox.player_state.grounded &&
             std::isfinite(horiz_dist) && horiz_dist > 1e-4)
    {
        const float step_horiz = static_cast<float>(horiz_dist);
        if (std::isfinite(step_horiz) && step_horiz > 1e-4F)
        {
            const float stride = is_sprinting ? 3.2F : (is_crouching ? 5.0F : 4.0F);
            sandbox.footstep_distance_accum =
                SanitizeFiniteOrZero(sandbox.footstep_distance_accum) + step_horiz;
            if (sandbox.footstep_distance_accum >= stride)
            {
                sandbox.footstep_distance_accum =
                    std::min(sandbox.footstep_distance_accum - stride, stride * 0.5F);
                const float pan = sandbox.footstep_left_next ? -0.14F : 0.14F;
                sandbox.footstep_left_next = !sandbox.footstep_left_next;
                const float gain = is_crouching
                    ? 0.18F
                    : (is_sprinting ? 0.40F : 0.28F);
                if (sandbox.audio_mixer && !sandbox.footstep_cue_clip.IsNull())
                {
                    if (sandbox.audio_mixer->Play(
                            sandbox.footstep_cue_clip,
                            runtime::AudioPlayParams{.gain = gain, .pan = pan}))
                    {
                        ++sandbox.audio_voices_triggered;
                    }
                }
                enqueue_rt_cue(sandbox.rt_footstep_cue_clip, gain, pan);
                ++sandbox.audio_footstep_cues_triggered;
            }
        }
    }

    // Toggle tactical cover snap ('C' hotkey) against same-floor authored cover
    // volumes, and auto-disengage cover if player moves away from the snapped wall.
    const float player_feet_z =
        sandbox.player_state.position.z - sandbox.player_params.radius;
    const asset::Float3IR player_feet{
        .x = sandbox.player_state.position.x,
        .y = sandbox.player_state.position.y,
        .z = player_feet_z,
    };
    if (input.toggle_cover_pressed && sandbox.player_health.alive)
    {
        if (sandbox.player_in_cover)
        {
            sandbox.player_in_cover = false;
            sandbox.active_cover_segment_index.reset();
            sandbox.player_skin_dirty = true;
        }
        else if (sandbox.player_state.grounded && !sandbox.cover_segments.empty())
        {
            sandbox.floor_cover_scratch.clear();
            for (const gameplay::CoverSegment& seg : sandbox.cover_segments)
            {
                if (std::isfinite(seg.start.z) &&
                    std::fabs(player_feet_z - seg.start.z) <= 1.0F)
                {
                    sandbox.floor_cover_scratch.push_back(seg);
                }
            }
            if (!sandbox.floor_cover_scratch.empty())
            {
                if (const auto snap = gameplay::EvaluateCoverSnap(
                        player_feet, sandbox.player_params.radius,
                        sandbox.floor_cover_scratch, kSandboxCoverSnapMaxDistance))
                {
                    std::optional<std::uint32_t> resolved_index;
                    for (std::size_t idx = 0U; idx < sandbox.cover_segments.size(); ++idx)
                    {
                        if (sandbox.cover_segments[idx].id == snap->segment_id)
                        {
                            resolved_index = static_cast<std::uint32_t>(idx);
                            break;
                        }
                    }
                    if (resolved_index.has_value())
                    {
                        sandbox.player_in_cover = true;
                        sandbox.active_cover_segment_index = resolved_index;
                        sandbox.active_cover_height = snap->height;
                        sandbox.player_state.position.x = snap->snap_position.x;
                        sandbox.player_state.position.y = snap->snap_position.y;
                        sandbox.player_skin_dirty = true;
                    }
                }
            }
        }
    }
    if (sandbox.player_in_cover)
    {
        if (!sandbox.player_health.alive ||
            !sandbox.active_cover_segment_index.has_value() ||
            *sandbox.active_cover_segment_index >= sandbox.cover_segments.size())
        {
            sandbox.player_in_cover = false;
            sandbox.active_cover_segment_index.reset();
        }
        else if (std::fabs(move_forward) > 0.05F || std::fabs(move_strafe) > 0.05F)
        {
            const std::span<const gameplay::CoverSegment> active_span(
                &sandbox.cover_segments[*sandbox.active_cover_segment_index], 1U);
            if (!gameplay::EvaluateCoverSnap(player_feet,
                    sandbox.player_params.radius, active_span,
                    sandbox.player_params.radius + 3.0F)
                     .has_value())
            {
                sandbox.player_in_cover = false;
                sandbox.active_cover_segment_index.reset();
            }
        }
    }

    sandbox.player_crouching =
        sandbox.player_health.alive && (manual_crouch || sandbox.player_in_cover);
    sandbox.player_aiming =
        in_follow_mode && sandbox.player_health.alive && input.aim_held;
    if (!sandbox.player_state.grounded || !sandbox.player_health.alive ||
        sandbox.player_crouching || sandbox.player_aiming)
    {
        sandbox.player_sprinting = false;
    }

    // Smoothly approach stance, sprint, airborne, and tactical aim follow-camera
    // offsets while keeping standing/grounded un-aimed default state bit-identical (0.0F).
    {
        const float cam_alpha =
            (safe_anim_dt > 0.0F) ? (1.0F - std::exp(-safe_anim_dt * 10.0F)) : 0.0F;
        const float target_stance_height =
            ((sandbox.player_crouching || sandbox.player_in_cover) &&
             sandbox.player_health.alive)
                ? -0.55F
                : 0.0F;
        const float target_sprint_distance =
            sandbox.player_sprinting ? 1.8F : 0.0F;
        const float target_air_height =
            !sandbox.player_state.grounded
                ? std::clamp(
                      SanitizeFiniteOrZero(sandbox.player_state.velocity.z) * 0.035F,
                      -0.45F, 0.55F)
                : 0.0F;
        const float target_aim_blend = sandbox.player_aiming ? 1.0F : 0.0F;
        auto approach_offset = [&](float& value, const float target) noexcept {
            const float current = SanitizeFiniteOrZero(value);
            if (current == target)
            {
                value = target;
                return;
            }
            const float next = current + (target - current) * cam_alpha;
            value = (std::fabs(next - target) < 1e-4F) ? target : next;
        };
        approach_offset(sandbox.camera_stance_height_offset, target_stance_height);
        approach_offset(sandbox.camera_sprint_distance_offset, target_sprint_distance);
        approach_offset(sandbox.camera_air_height_offset, target_air_height);
        approach_offset(sandbox.camera_aim_blend, target_aim_blend);
        const auto [eff_pitch_min, eff_pitch_max] = SandboxFollowPitchOffsetBounds(
            EffectiveSandboxFollowDistance(sandbox),
            EffectiveSandboxFollowHeight(sandbox));
        sandbox.follow_pitch_offset = std::clamp(
            SanitizeFiniteOrZero(sandbox.follow_pitch_offset),
            eff_pitch_min, eff_pitch_max);
    }

    // Smoothly ramp tactical crouch and aim animation blends toward live cover/crouch/fire/aim state.
    if (sandbox.skinned_actors_active)
    {
        const float blend_step = std::min(1.0F, safe_anim_dt * 8.0F);
        const float crouch_target =
            ((sandbox.player_in_cover || sandbox.player_crouching) &&
             sandbox.player_health.alive)
                ? 1.0F
                : 0.0F;
        const float aim_target =
            ((input.fire_held || sandbox.player_aiming) && sandbox.player_health.alive)
                ? 1.0F
                : 0.0F;
        auto ramp_blend = [&](float& value, const float target) noexcept {
            const float current = std::clamp(SanitizeFiniteOrZero(value), 0.0F, 1.0F);
            float next = current;
            if (current < target)
                next = std::min(target, current + blend_step);
            else if (current > target)
                next = std::max(target, current - blend_step);
            if (next != value)
            {
                value = next;
                sandbox.player_skin_dirty = true;
            }
        };
        ramp_blend(sandbox.player_crouch_blend, crouch_target);
        ramp_blend(sandbox.player_aim_blend, aim_target);
    }

    bool objectives_progressed = false;
    auto check_all_npcs_neutralized = [&]() {
        if (!sandbox.mission_graph)
            return;
        bool any_alive = false;
        for (std::uint32_t i = 0U; i < sandbox.npc_count; ++i)
        {
            if (sandbox.npcs[i].health.alive)
            {
                any_alive = true;
                break;
            }
        }
        if (!any_alive &&
            (sandbox.mission_graph->NotifyGroupEliminated(kSandboxEnemyGroupId) +
                sandbox.mission_graph->NotifyOptionalBonusCompleted(
                    kSandboxNeutralizeBonusId)) > 0U)
        {
            objectives_progressed = true;
            if (sandbox.audio_mixer && !sandbox.objective_cue_clip.IsNull())
            {
                if (sandbox.audio_mixer->Play(
                        sandbox.objective_cue_clip,
                        runtime::AudioPlayParams{.gain = 0.9F, .pan = 0.0F}))
                {
                    ++sandbox.audio_voices_triggered;
                }
            }
            enqueue_rt_cue(sandbox.rt_objective_cue_clip, 0.9F);
        }
    };

    // Advance MissionGraphRuntime timers deterministically on each fixed step,
    // and immediately evaluate neutralize objectives that may have unlocked
    // after a SurviveTimer phase completes.
    if (sandbox.mission_graph)
    {
        static_cast<void>(sandbox.mission_graph->Step(safe_anim_dt));
        check_all_npcs_neutralized();
    }

    // Step project-authored world-space zone triggers driving MissionGraphRuntime.
    if (sandbox.trigger_count > 0U && sandbox.mission_graph)
    {
        for (std::uint32_t i = 0U; i < sandbox.trigger_count; ++i)
        {
            Sandbox3DState::ZoneTrigger& trigger = sandbox.triggers[i];
            if (trigger.fired || !std::isfinite(trigger.radius) || !(trigger.radius > 0.0F))
                continue;
            const double dx = static_cast<double>(sandbox.player_state.position.x) -
                              static_cast<double>(trigger.position.x);
            const double dy = static_cast<double>(sandbox.player_state.position.y) -
                              static_cast<double>(trigger.position.y);
            const double dz = static_cast<double>(sandbox.player_state.position.z) -
                              static_cast<double>(trigger.position.z);
            const double dist_sq = dx * dx + dy * dy + dz * dz;
            const double r_sq =
                static_cast<double>(trigger.radius) * static_cast<double>(trigger.radius);
            if (std::isfinite(dist_sq) && dist_sq <= r_sq)
            {
                const std::size_t completed_by_trigger =
                    sandbox.mission_graph->NotifyZoneReached(trigger.zone_id) +
                    sandbox.mission_graph->NotifyInteracted(trigger.zone_id) +
                    sandbox.mission_graph->NotifyOptionalBonusCompleted(trigger.zone_id);
                if (completed_by_trigger > 0U)
                {
                    bool has_remaining_for_zone = false;
                    const std::size_t node_count = std::min(
                        sandbox.mission_graph->NodeCount(),
                        sandbox.mission_node_trigger_zone_ids.size());
                    for (std::size_t k = 0U; k < node_count; ++k)
                    {
                        if (sandbox.mission_node_trigger_zone_ids[k] != trigger.zone_id)
                            continue;
                        const auto state = sandbox.mission_graph->StateOf(
                            static_cast<std::uint32_t>(k + 1U));
                        if (state == gameplay::MissionObjectiveState::Locked ||
                            state == gameplay::MissionObjectiveState::Active)
                        {
                            has_remaining_for_zone = true;
                            break;
                        }
                    }
                    if (!has_remaining_for_zone)
                        trigger.fired = true;
                    objectives_progressed = true;
                    if (sandbox.audio_mixer && !sandbox.objective_cue_clip.IsNull())
                    {
                        if (sandbox.audio_mixer->Play(sandbox.objective_cue_clip,
                                runtime::AudioPlayParams{.gain = 0.9F, .pan = 0.0F}))
                        {
                            ++sandbox.audio_voices_triggered;
                        }
                    }
                    enqueue_rt_cue(sandbox.rt_objective_cue_clip, 0.9F);
                    // If all NPCs were already neutralized before the prior phase completed,
                    // immediately advance unlocked EliminateGroup so play never soft-locks.
                    check_all_npcs_neutralized();
                }
            }
        }
    }

    // Apply project-authored InventoryLoadout weapon slot swap and reload actions.
    if (input.select_slot && gameplay::IsValidLoadoutSlot(*input.select_slot))
    {
        if (auto selected = gameplay::SelectActiveSlot(
                sandbox.loadout, *input.select_slot))
        {
            sandbox.loadout = *selected;
        }
    }
    if (input.reload_pressed)
    {
        if (auto reloaded = gameplay::ReloadActiveWeapon(sandbox.loadout))
        {
            sandbox.loadout = reloaded->loadout;
            ++sandbox.reload_count;
            enqueue_rt_cue(sandbox.rt_reload_cue_clip, 0.7F);
            PushAccessibilityCaption(runtime::SubtitlePriority::Action,
                "SFX", "WEAPON RELOAD");
        }
    }

    // Auditory stealth helper: evaluate a StealthNoiseEvent against every alive
    // NPC with BVH acoustic occlusion and escalate triggered NPCs toward origin.
    auto apply_noise_stimulus = [&](const gameplay::StealthNoiseEvent& noise) noexcept {
        for (std::uint32_t i = 0U; i < sandbox.npc_count; ++i)
        {
            Sandbox3DNpcRuntime& npc = sandbox.npcs[i];
            if (!npc.health.alive)
                continue;
            float occlusion = 1.0F;
            if (!sandbox.collision_bvh.empty() &&
                IsFinitePoint(noise.position) &&
                IsFinitePoint(npc.character.position))
            {
                const double dx = static_cast<double>(npc.character.position.x) -
                                  static_cast<double>(noise.position.x);
                const double dy = static_cast<double>(npc.character.position.y) -
                                  static_cast<double>(noise.position.y);
                const double dz = static_cast<double>(npc.character.position.z) -
                                  static_cast<double>(noise.position.z);
                const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (std::isfinite(dist) && dist > 1e-4)
                {
                    const asset::Float3IR dir{
                        .x = static_cast<float>(dx / dist),
                        .y = static_cast<float>(dy / dist),
                        .z = static_cast<float>(dz / dist),
                    };
                    if (const auto hit = sandbox.collision_bvh.Raycast(
                            noise.position, dir, static_cast<float>(dist)))
                    {
                        if (hit->distance + 0.25F < static_cast<float>(dist))
                            occlusion = 0.65F;
                    }
                }
            }
            const gameplay::NoiseStimulusResult stim =
                gameplay::EvaluateNoiseStimulus(
                    npc.character.position, noise, occlusion);
            if (stim.triggers_investigation)
            {
                ++sandbox.stealth_noise_alerts_triggered;
                npc.awareness.last_seen_player_pos = noise.position;
                npc.awareness.has_last_seen = true;
                if (npc.awareness.state == gameplay::NpcState::Patrol ||
                    npc.awareness.state == gameplay::NpcState::Searching)
                {
                    npc.awareness.state = gameplay::NpcState::Alerted;
                    npc.awareness.timer = 0.0F;
                }
                const double fdx = static_cast<double>(noise.position.x) -
                                   static_cast<double>(npc.character.position.x);
                const double fdy = static_cast<double>(noise.position.y) -
                                   static_cast<double>(npc.character.position.y);
                const double flen = std::sqrt(fdx * fdx + fdy * fdy);
                if (std::isfinite(flen) && flen > 1e-4)
                {
                    npc.facing = asset::Float3IR{
                        .x = static_cast<float>(fdx / flen),
                        .y = static_cast<float>(fdy / flen),
                        .z = 0.0F,
                    };
                }
            }
        }
    };

    // Decay and compact active hitscan tracer beams before emitting new shots.
    if (sandbox.tracer_count > 0U)
    {
        std::uint32_t kept_tracers = 0U;
        for (std::uint32_t t = 0U; t < sandbox.tracer_count; ++t)
        {
            Sandbox3DState::SandboxTracerBeam beam = sandbox.tracers[t];
            beam.remaining_seconds =
                SanitizeFiniteOrZero(beam.remaining_seconds) - safe_anim_dt;
            if (beam.remaining_seconds > 0.0F)
                sandbox.tracers[kept_tracers++] = beam;
        }
        sandbox.tracer_count = kept_tracers;
    }
    auto spawn_tracer = [&](const asset::Float3IR& start,
                            const asset::Float3IR& end,
                            const bool hit_target) noexcept {
        if (!IsFinitePoint(start) || !IsFinitePoint(end))
            return;
        constexpr float kSandboxTracerDurationSeconds = 0.09F;
        if (sandbox.tracer_count >= Sandbox3DState::kMaximumSandboxTracers)
        {
            for (std::size_t t = 1U; t < Sandbox3DState::kMaximumSandboxTracers; ++t)
                sandbox.tracers[t - 1U] = sandbox.tracers[t];
            sandbox.tracer_count =
                static_cast<std::uint32_t>(Sandbox3DState::kMaximumSandboxTracers - 1U);
        }
        sandbox.tracers[sandbox.tracer_count++] = Sandbox3DState::SandboxTracerBeam{
            .start = start,
            .end = end,
            .remaining_seconds = kSandboxTracerDurationSeconds,
            .hit_target = hit_target,
        };
        ++sandbox.tracers_spawned;
    };

    // Step player hitscan weapon gated by InventoryLoadout magazine ammo.
    const gameplay::WeaponStep player_shot = gameplay::StepPlayerWeapon(
        sandbox.player_weapon, input.fire_held && sandbox.player_health.alive,
        dt, sandbox.player_weapon_params);
    sandbox.player_weapon = player_shot.state;
    if (player_shot.fired)
    {
        const auto ammo_fire = gameplay::FireActiveWeapon(sandbox.loadout);
        if (!ammo_fire)
        {
            if (ammo_fire.error() == gameplay::InventoryError::EmptyMagazine)
                ++sandbox.blocked_empty_shots;
        }
        else
        {
            sandbox.loadout = ammo_fire->loadout;
            ++sandbox.player_shots_fired;
            sandbox.audio_caption_badge = "SFX:FIRE";
            sandbox.audio_caption_seconds = 1.5F;
            PushAccessibilityCaption(runtime::SubtitlePriority::Action,
                "SFX", "WEAPON FIRE");
            if (sandbox.audio_mixer && !sandbox.fire_cue_clip.IsNull())
            {
                if (sandbox.audio_mixer->Play(sandbox.fire_cue_clip,
                        runtime::AudioPlayParams{.gain = 0.8F, .pan = 0.0F}))
                {
                    ++sandbox.audio_voices_triggered;
                }
            }
            enqueue_rt_cue(sandbox.rt_fire_cue_clip, 0.8F);
            apply_noise_stimulus(gameplay::StealthNoiseEvent{
                .kind = gameplay::StealthNoiseKind::UnsuppressedShot,
                .position = sandbox.player_state.position,
                .radius = gameplay::DefaultNoiseRadius(
                    gameplay::StealthNoiseKind::UnsuppressedShot),
                .intensity_scale = 1.0F,
            });
            std::array<asset::Float3IR, Sandbox3DState::kMaximumSandboxNpcs>
                target_positions{};
            std::array<bool, Sandbox3DState::kMaximumSandboxNpcs> target_alive{};
            for (std::uint32_t i = 0U; i < sandbox.npc_count; ++i)
            {
                target_positions[i] = sandbox.npcs[i].character.position;
                target_alive[i] = sandbox.npcs[i].health.alive;
            }
            const asset::Float3IR aim_direction =
                SandboxPlayerForward(sandbox.player_yaw);
            const std::optional<gameplay::InventoryItem> fired_item =
                gameplay::GetActiveItem(sandbox.loadout);
            const std::uint16_t weapon_item_id =
                fired_item ? fired_item->spec.item_id : std::uint16_t{0U};
            static_cast<void>(QueueCoopEventIfInMatch(sandbox,
                multiplayer::CoopGameplayEvent{
                    .kind = multiplayer::CoopEventKind::WeaponShot,
                    .weapon_item_id = weapon_item_id,
                    .vec_a = {
                        sandbox.player_state.position.x,
                        sandbox.player_state.position.y,
                        sandbox.player_state.position.z,
                    },
                    .vec_b = {aim_direction.x, aim_direction.y, aim_direction.z},
                }));
            QuerySandboxRayOccluders(sandbox.collision_bvh,
                sandbox.player_state.position, aim_direction, 60.0F,
                sandbox.bvh_query_scratch, sandbox.hitscan_occluder_scratch);
            const gameplay::HitscanResult hit = gameplay::ResolveHitscan(
                sandbox.player_state.position, aim_direction,
                std::span<const asset::Float3IR>{
                    target_positions.data(), sandbox.npc_count},
                std::span<const bool>{target_alive.data(), sandbox.npc_count},
                sandbox.player_params.radius * 1.25F, 60.0F,
                sandbox.hitscan_occluder_scratch);
            const bool landed_hit = hit.hit && hit.target < sandbox.npc_count;
            {
                float effective_dist = 48.0F;
                if (landed_hit && std::isfinite(hit.distance) && hit.distance > 0.05F)
                {
                    effective_dist = hit.distance;
                }
                else if (!sandbox.collision_bvh.empty())
                {
                    if (const auto wall_hit = sandbox.collision_bvh.Raycast(
                            sandbox.player_state.position, aim_direction, 60.0F))
                    {
                        if (std::isfinite(wall_hit->distance) &&
                            wall_hit->distance > 0.05F)
                        {
                            effective_dist = wall_hit->distance;
                        }
                    }
                }
                const float muzzle_offset =
                    (effective_dist <= 1.35F) ? (effective_dist * 0.25F) : 1.1F;
                const float tracer_z = sandbox.player_state.position.z + 0.55F;
                const asset::Float3IR tracer_start{
                    .x = sandbox.player_state.position.x + aim_direction.x * muzzle_offset,
                    .y = sandbox.player_state.position.y + aim_direction.y * muzzle_offset,
                    .z = tracer_z,
                };
                const asset::Float3IR tracer_end{
                    .x = sandbox.player_state.position.x + aim_direction.x * effective_dist,
                    .y = sandbox.player_state.position.y + aim_direction.y * effective_dist,
                    .z = tracer_z,
                };
                spawn_tracer(tracer_start, tracer_end, landed_hit);
            }
            if (landed_hit)
            {
                ++sandbox.player_hits_landed;
                bool hit_cue_played = false;
                if (sandbox.audio_mixer && !sandbox.hit_cue_clip.IsNull())
                {
                    if (sandbox.audio_mixer->Play(sandbox.hit_cue_clip,
                            runtime::AudioPlayParams{.gain = 0.72F, .pan = 0.0F}))
                    {
                        ++sandbox.audio_voices_triggered;
                        hit_cue_played = true;
                    }
                }
                if (enqueue_rt_cue(sandbox.rt_hit_cue_clip, 0.72F))
                    hit_cue_played = true;
                if (hit_cue_played)
                {
                    ++sandbox.audio_hit_cues_triggered;
                    sandbox.audio_caption_badge = "SFX:HIT";
                    sandbox.audio_caption_seconds = 1.5F;
                    PushAccessibilityCaption(runtime::SubtitlePriority::Action,
                        "SFX", "TARGET HIT");
                }
                const float hp_before = sandbox.npcs[hit.target].health.hitpoints;
                sandbox.npcs[hit.target].health = gameplay::ApplyDamageToHealth(
                    sandbox.npcs[hit.target].health, ammo_fire->damage);
                const float damage_applied = std::max(
                    0.0F, hp_before - sandbox.npcs[hit.target].health.hitpoints);
                static_cast<void>(QueueCoopEventIfInMatch(sandbox,
                    multiplayer::CoopGameplayEvent{
                        .kind = multiplayer::CoopEventKind::NpcDamaged,
                        .flags = sandbox.npcs[hit.target].health.alive
                            ? std::uint8_t{0U}
                            : multiplayer::kCoopEventFlagNeutralized,
                        .weapon_item_id = weapon_item_id,
                        .target_index = hit.target,
                        .scalar_a = damage_applied,
                        .scalar_b = sandbox.npcs[hit.target].health.hitpoints,
                    }));
                sandbox.npc_skin_dirty = true;
                check_all_npcs_neutralized();
            }
        }
    }

    // Spawn & step zero-heap gravity-arcing throwables against SpatialBvh.
    if (input.throw_pressed && sandbox.player_health.alive)
    {
        const asset::Float3IR forward = SandboxPlayerForward(sandbox.player_yaw);
        const asset::Float3IR launch_origin{
            .x = sandbox.player_state.position.x +
                 forward.x * (sandbox.player_params.radius + 0.5F),
            .y = sandbox.player_state.position.y +
                 forward.y * (sandbox.player_params.radius + 0.5F),
            .z = sandbox.player_state.position.z + 1.0F,
        };
        const asset::Float3IR launch_velocity{
            .x = forward.x * 18.0F,
            .y = forward.y * 18.0F,
            .z = 10.0F,
        };
        constexpr float kSandboxThrowableFuseSeconds = 1.25F;
        if (const auto spawned = sandbox.projectiles.Spawn(gameplay::ProjectileDesc{
                .kind = gameplay::ProjectileKind::ArcingThrowable,
                .position = launch_origin,
                .velocity = launch_velocity,
                .gravity = 24.0F,
                .max_lifetime_seconds = 4.0F,
                .fuse_seconds = kSandboxThrowableFuseSeconds,
                .restitution = 0.45F,
                .max_bounces = 4U,
                .splash_radius = 12.0F,
                .damage = 30.0F,
                .owner_id = 1U,
            }))
        {
            ++sandbox.projectiles_spawned;
            enqueue_rt_cue(sandbox.rt_throw_cue_clip, 0.75F);
            if (sandbox.tracked_projectile_count <
                Sandbox3DState::kMaxVisibleSandboxProjectiles)
            {
                sandbox.tracked_projectiles[sandbox.tracked_projectile_count++] =
                    *spawned;
            }
            static_cast<void>(QueueCoopEventIfInMatch(sandbox,
                multiplayer::CoopGameplayEvent{
                    .kind = multiplayer::CoopEventKind::ThrowableToss,
                    .vec_a = {launch_origin.x, launch_origin.y, launch_origin.z},
                    .vec_b = {launch_velocity.x, launch_velocity.y, launch_velocity.z},
                    .scalar_a = kSandboxThrowableFuseSeconds,
                }));
        }
    }
    if (sandbox.projectiles.ActiveCount() > 0U)
    {
        std::array<gameplay::ProjectileEvent, 32U> proj_events{};
        const std::size_t event_count = sandbox.projectiles.StepProjectiles(
            safe_anim_dt, &sandbox.collision_bvh, proj_events);
        for (std::size_t e = 0U; e < event_count; ++e)
        {
            const gameplay::ProjectileEvent& ev = proj_events[e];
            const bool is_local_projectile = (ev.owner_id == 1U);
            switch (ev.kind)
            {
            case gameplay::ProjectileEventKind::Bounce:
                if (is_local_projectile)
                {
                    ++sandbox.projectile_bounces;
                    apply_noise_stimulus(gameplay::StealthNoiseEvent{
                        .kind = gameplay::StealthNoiseKind::Impact,
                        .position = ev.position,
                        .radius = gameplay::DefaultNoiseRadius(
                            gameplay::StealthNoiseKind::Impact),
                        .intensity_scale = 1.0F,
                    });
                }
                break;
            case gameplay::ProjectileEventKind::Impact:
                if (is_local_projectile)
                {
                    apply_noise_stimulus(gameplay::StealthNoiseEvent{
                        .kind = gameplay::StealthNoiseKind::Impact,
                        .position = ev.position,
                        .radius = gameplay::DefaultNoiseRadius(
                            gameplay::StealthNoiseKind::Impact),
                        .intensity_scale = 1.0F,
                    });
                }
                break;
            case gameplay::ProjectileEventKind::Detonated:
            {
                if (is_local_projectile)
                {
                    ++sandbox.projectile_detonations;
                    apply_noise_stimulus(gameplay::StealthNoiseEvent{
                        .kind = gameplay::StealthNoiseKind::Distraction,
                        .position = ev.position,
                        .radius = 28.0F,
                        .intensity_scale = 1.0F,
                    });
                }
                if (sandbox.audio_mixer && !sandbox.fire_cue_clip.IsNull())
                {
                    if (sandbox.audio_mixer->Play(sandbox.fire_cue_clip,
                            runtime::AudioPlayParams{.gain = 1.0F, .pan = 0.0F}))
                    {
                        ++sandbox.audio_voices_triggered;
                    }
                }
                enqueue_rt_cue(sandbox.rt_detonate_cue_clip, 1.0F);
                if (is_local_projectile && sandbox.mission_graph &&
                    sandbox.mission_graph->NotifyOptionalBonusCompleted(kSandboxBonusId) > 0U)
                {
                    objectives_progressed = true;
                    enqueue_rt_cue(sandbox.rt_objective_cue_clip, 0.85F);
                }
                if (is_local_projectile && sandbox.npc_count > 0U && ev.splash_radius > 0.0F)
                {
                    std::array<asset::Float3IR, Sandbox3DState::kMaximumSandboxNpcs>
                        npc_positions{};
                    for (std::uint32_t i = 0U; i < sandbox.npc_count; ++i)
                        npc_positions[i] = sandbox.npcs[i].character.position;
                    std::array<gameplay::SplashHit, Sandbox3DState::kMaximumSandboxNpcs>
                        splash_hits{};
                    const std::size_t splash_count = gameplay::QuerySplashRadius(
                        ev.position, ev.splash_radius,
                        std::span<const asset::Float3IR>{
                            npc_positions.data(), sandbox.npc_count},
                        &sandbox.collision_bvh, splash_hits);
                    bool damaged_any = false;
                    for (std::size_t h = 0U; h < splash_count; ++h)
                    {
                        const std::uint32_t idx = splash_hits[h].target_index;
                        if (idx < sandbox.npc_count && sandbox.npcs[idx].health.alive)
                        {
                            const float hp_before = sandbox.npcs[idx].health.hitpoints;
                            const float dmg = ev.damage * splash_hits[h].damage_scale;
                            sandbox.npcs[idx].health = gameplay::ApplyDamageToHealth(
                                sandbox.npcs[idx].health, dmg);
                            ++sandbox.projectile_splash_hits;
                            if (ev.owner_id == 1U)
                            {
                                const float damage_applied = std::max(
                                    0.0F, hp_before - sandbox.npcs[idx].health.hitpoints);
                                static_cast<void>(QueueCoopEventIfInMatch(sandbox,
                                    multiplayer::CoopGameplayEvent{
                                        .kind = multiplayer::CoopEventKind::NpcDamaged,
                                        .flags = sandbox.npcs[idx].health.alive
                                            ? std::uint8_t{0U}
                                            : multiplayer::kCoopEventFlagNeutralized,
                                        .target_index = idx,
                                        .scalar_a = damage_applied,
                                        .scalar_b = sandbox.npcs[idx].health.hitpoints,
                                    }));
                            }
                            damaged_any = true;
                        }
                    }
                    if (damaged_any)
                    {
                        sandbox.npc_skin_dirty = true;
                        check_all_npcs_neutralized();
                    }
                }
                break;
            }
            case gameplay::ProjectileEventKind::Expired:
                break;
            }
        }
        std::size_t kept = 0U;
        for (std::size_t p = 0U; p < sandbox.tracked_projectile_count; ++p)
        {
            if (sandbox.projectiles.IsActive(sandbox.tracked_projectiles[p]))
                sandbox.tracked_projectiles[kept++] = sandbox.tracked_projectiles[p];
        }
        sandbox.tracked_projectile_count = kept;
    }

    // Step sandbox NPCs (vision/LOS -> awareness -> patrol/pursuit/aim -> weapon)
    // using the retained broadphase scratch buffer and Debug log preflight.
    const bool log_npc_steps =
        log_ != nullptr && log_->WouldWrite(runtime::LogSeverity::Debug);
    gameplay::CharacterControllerParams npc_move_params = sandbox.player_params;
    npc_move_params.move_speed = 10.0F;
    for (std::uint32_t i = 0U; i < sandbox.npc_count; ++i)
    {
        Sandbox3DNpcRuntime& npc = sandbox.npcs[i];
        if (!npc.health.alive)
        {
            npc.sees_player = false;
            continue;
        }
        const float npc_cull_radius = std::max(
            npc.vision.range, sandbox.player_params.radius + 8.0F);
        QuerySandboxNearbyTriangles(sandbox.collision_bvh,
            npc.character.position, npc_cull_radius,
            sandbox.bvh_query_scratch, sandbox.npc_nearby_scratch);

        const bool raw_sees_player = sandbox.player_health.alive &&
            gameplay::NpcSeesPlayer(npc.character.position, npc.facing,
                sandbox.player_state.position, npc.vision,
                sandbox.npc_nearby_scratch);
        bool blocked_by_player_cover = false;
        if (raw_sees_player && sandbox.player_in_cover &&
            sandbox.active_cover_segment_index.has_value() &&
            *sandbox.active_cover_segment_index < sandbox.cover_segments.size())
        {
            const float npc_feet_z =
                npc.character.position.z - sandbox.player_params.radius;
            const asset::Float3IR shooter_eye{
                .x = npc.character.position.x,
                .y = npc.character.position.y,
                .z = npc_feet_z + 1.4F,
            };
            const asset::Float3IR covered_target{
                .x = sandbox.player_state.position.x,
                .y = sandbox.player_state.position.y,
                .z = player_feet_z + 0.75F,
            };
            blocked_by_player_cover = gameplay::IsFireBlockedByCover(
                shooter_eye, covered_target,
                sandbox.cover_segments[*sandbox.active_cover_segment_index], true);
            if (blocked_by_player_cover &&
                (npc.awareness.state == gameplay::NpcState::Alerted ||
                    npc.awareness.state == gameplay::NpcState::Chasing))
            {
                ++sandbox.cover_blocked_shots;
            }
        }
        npc.sees_player = raw_sees_player && !blocked_by_player_cover;
        const bool npc_was_alerted =
            npc.awareness.state == gameplay::NpcState::Alerted ||
            npc.awareness.state == gameplay::NpcState::Chasing;
        npc.awareness = gameplay::StepNpcAwarenessLoop(npc.awareness,
            npc.sees_player, sandbox.player_state.position,
            npc.awareness_params, dt);
        const bool npc_now_alerted =
            npc.awareness.state == gameplay::NpcState::Alerted ||
            npc.awareness.state == gameplay::NpcState::Chasing;
        if (!npc_was_alerted && npc_now_alerted)
        {
            sandbox.audio_caption_badge = "SFX:ALERT";
            sandbox.audio_caption_seconds = 1.5F;
            PushAccessibilityCaption(runtime::SubtitlePriority::Alert,
                "ALERT", "HOSTILE ALERTED");
        }

        gameplay::NpcPatrolPlan plan{
            .move = {},
            .facing = npc.facing,
            .waypoint = npc.current_waypoint,
        };
        if (gameplay::NpcHoldsPositionToAim(npc.awareness.state, npc.sees_player))
        {
            const float dx =
                sandbox.player_state.position.x - npc.character.position.x;
            const float dy =
                sandbox.player_state.position.y - npc.character.position.y;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len > 1e-4F && std::isfinite(len))
            {
                plan.facing = asset::Float3IR{
                    .x = dx / len,
                    .y = dy / len,
                    .z = 0.0F,
                };
            }
        }
        else if (gameplay::NpcPursuing(npc.awareness.state) &&
                 npc.awareness.has_last_seen)
        {
            plan = gameplay::PlanNpcPursuit(npc.character.position,
                npc.awareness.last_seen_player_pos,
                sandbox.player_params.radius * 1.5F, npc.facing);
        }
        else if (npc.patrol_waypoint_count > 0U)
        {
            plan = gameplay::PlanNpcPatrol(npc.character.position,
                std::span<const asset::Float3IR>{
                    npc.patrol_waypoints.data(), npc.patrol_waypoint_count},
                npc.current_waypoint, sandbox.player_params.radius * 1.5F,
                npc.facing);
            npc.current_waypoint = plan.waypoint;
        }

        if (plan.facing.x != 0.0F || plan.facing.y != 0.0F ||
            plan.facing.z != 0.0F)
        {
            npc.facing = plan.facing;
        }
        const asset::Float3IR npc_pos_before = npc.character.position;
        npc_move_params.move_speed =
            (std::isfinite(npc.move_speed) && npc.move_speed > 0.0F)
                ? npc.move_speed
                : 10.0F;
        npc.character = gameplay::StepCharacter(npc.character,
            gameplay::CharacterInput{.move = plan.move}, npc_move_params,
            sandbox.npc_nearby_scratch, dt);
        if (sandbox.skinned_actors_active)
        {
            const double ndx = static_cast<double>(npc.character.position.x) -
                               static_cast<double>(npc_pos_before.x);
            const double ndy = static_cast<double>(npc.character.position.y) -
                               static_cast<double>(npc_pos_before.y);
            const double ndist = std::sqrt(ndx * ndx + ndy * ndy);
            const double ndenom = std::max(
                1e-4, static_cast<double>(npc_move_params.move_speed) *
                          static_cast<double>(safe_anim_dt));
            npc.walk_blend = (std::isfinite(ndist) && safe_anim_dt > 0.0F)
                ? static_cast<float>(std::clamp(ndist / ndenom, 0.0, 1.0))
                : 0.0F;
            npc.anim_time = std::fmod(npc.anim_time + safe_anim_dt, 1000.0F);
            sandbox.npc_skin_dirty = true;
        }

        const bool engaging =
            (npc.awareness.state == gameplay::NpcState::Alerted ||
                npc.awareness.state == gameplay::NpcState::Chasing) &&
            npc.sees_player;
        const gameplay::WeaponStep npc_shot = gameplay::StepNpcWeapon(
            npc.weapon, engaging, dt, npc.weapon_params);
        npc.weapon = npc_shot.state;
        if (npc_shot.fired)
        {
            ++sandbox.npc_shots_fired;
            const asset::Float3IR npc_muzzle{
                .x = npc.character.position.x + npc.facing.x * 1.1F,
                .y = npc.character.position.y + npc.facing.y * 1.1F,
                .z = npc.character.position.z + 0.55F,
            };
            const asset::Float3IR player_target_pt{
                .x = sandbox.player_state.position.x,
                .y = sandbox.player_state.position.y,
                .z = sandbox.player_state.position.z + 0.55F,
            };
            spawn_tracer(npc_muzzle, player_target_pt, true);
            sandbox.player_health = gameplay::ApplyDamageToHealth(
                sandbox.player_health, npc.weapon_params.damage);
            if (!sandbox.player_health.alive && sandbox.mission_graph)
                sandbox.mission_graph->NotifyPlayerDefeated();
        }

        if (log_npc_steps)
        {
            log_->Debug("sandbox_npc",
                "npc=" + std::to_string(i) +
                    " state=" + std::to_string(static_cast<unsigned>(npc.awareness.state)) +
                    " sees=" + (npc.sees_player ? "yes" : "no") +
                    " hp=" + std::to_string(npc.health.hitpoints) +
                    " nearby=" + std::to_string(sandbox.npc_nearby_scratch.size()));
        }
    }

    // Advance AudioMixer allocation-free into retained fixed stereo PCM16 scratch.
    if (sandbox.audio_mixer)
    {
        const double desired_frames =
            static_cast<double>(sandbox.audio_mixer->output_sample_rate_hz()) *
            static_cast<double>(dt);
        const std::size_t max_frames = sandbox.audio_mix_scratch.size() / 2U;
        const std::size_t frame_count =
            (!std::isfinite(desired_frames) ||
                desired_frames >= static_cast<double>(max_frames))
                ? max_frames
                : (desired_frames <= 1.0
                        ? std::size_t{1U}
                        : static_cast<std::size_t>(desired_frames));
        const std::span<std::int16_t> slice(
            sandbox.audio_mix_scratch.data(), frame_count * 2U);
        const std::size_t mixed = sandbox.audio_mixer->MixStereoPcm16(slice);
        sandbox.audio_mixed_frames += static_cast<std::uint64_t>(mixed);
        for (std::size_t s = 0U; s < mixed * 2U; ++s)
        {
            if (slice[s] != 0)
                ++sandbox.audio_nonzero_samples;
        }
    }

    // Publish newly completed local mission objectives before stepping MpSessionRunner
    // so outbound OOCOOP01 batches flush immediately on the same tick.
    if (sandbox.mission_graph)
    {
        const std::uint32_t current_mask = sandbox.mission_graph->CheckpointMask();
        const std::uint32_t newly_completed =
            current_mask & ~sandbox.last_published_objective_mask;
        if (newly_completed != 0U)
        {
            const bool mp_running =
                sandbox.mp_session != nullptr && sandbox.mp_session->IsRunning();
            const bool mp_in_match = mp_running &&
                sandbox.mp_session->ViewModel().state ==
                    multiplayer::MpSessionState::InMatch;
            if (mp_in_match)
            {
                std::uint32_t newly_completed_node_id = 0U;
                for (std::uint32_t bit = 0U; bit < 32U; ++bit)
                {
                    if ((newly_completed & (std::uint32_t{1U} << bit)) != 0U)
                    {
                        newly_completed_node_id = bit + 1U;
                        break;
                    }
                }
                if (QueueCoopEventIfInMatch(sandbox,
                        multiplayer::CoopGameplayEvent{
                            .kind = multiplayer::CoopEventKind::ObjectiveCompleted,
                            .target_index = newly_completed_node_id,
                            .mask = current_mask,
                        }))
                {
                    sandbox.last_published_objective_mask = current_mask;
                }
            }
            else if (!mp_running)
            {
                sandbox.last_published_objective_mask = current_mask;
            }
        }
    }

    // Step live UDP co-op MpSessionRunner (publish local pose & co-op events,
    // ingest remote peers & OOCOOP01 gameplay events).
    if (sandbox.mp_session && sandbox.mp_session->IsRunning())
    {
        const auto clamp_coord = [](const float v) noexcept -> float {
            const float f = SanitizeFiniteOrZero(v);
            return std::clamp(f, -multiplayer::kMpPoseMaxCoordinateAbs,
                multiplayer::kMpPoseMaxCoordinateAbs);
        };
        const multiplayer::MpLobbyViewModel view = sandbox.mp_session->ViewModel();
        const std::uint8_t local_slot =
            view.local_slot < multiplayer::kMpMaxSquadSlots
                ? view.local_slot
                : std::uint8_t{0U};
        std::uint8_t pose_flags = 0U;
        if (sandbox.player_walk_blend > 0.1F)
            pose_flags |= multiplayer::kSandboxPoseFlagMoving;
        if ((sandbox.player_in_cover || sandbox.player_crouching) &&
            sandbox.player_health.alive)
            pose_flags |= multiplayer::kSandboxPoseFlagCrouching;
        if ((input.fire_held || sandbox.player_aiming) && sandbox.player_health.alive)
            pose_flags |= multiplayer::kSandboxPoseFlagFiring;
        if (!sandbox.player_health.alive)
            pose_flags |= multiplayer::kSandboxPoseFlagNeutralized;
        const multiplayer::SandboxActorPoseFrame local_pose{
            .peer_slot = local_slot,
            .tick = ++sandbox.mp_local_pose_tick,
            .pos = {
                clamp_coord(sandbox.player_state.position.x),
                clamp_coord(sandbox.player_state.position.y),
                clamp_coord(sandbox.player_state.position.z),
            },
            .yaw_radians = multiplayer::WrapSandboxYawRadians(sandbox.player_yaw),
            .anim_phase = std::clamp(SanitizeFiniteOrZero(sandbox.player_anim_time),
                0.0F, multiplayer::kMpPoseMaxAnimPhase),
            .hp = std::clamp(SanitizeFiniteOrZero(sandbox.player_health.hitpoints),
                0.0F, multiplayer::kMpPoseMaxHp),
            .flags = pose_flags,
            .objective_mask =
                sandbox.mission_graph ? sandbox.mission_graph->CheckpointMask() : 0U,
        };
        const auto mp_step =
            sandbox.mp_session->Step(static_cast<double>(safe_anim_dt), local_pose);
        if (mp_step)
        {
            const std::vector<multiplayer_net::RemotePeerPoseSnapshot> peers =
                sandbox.mp_session->RemotePeerSnapshots();
            const std::size_t copy_count = std::min(
                peers.size(), Sandbox3DState::kMaximumSandboxRemotePeers);
            for (std::size_t p = 0U; p < copy_count; ++p)
                sandbox.mp_remote_peers[p] = peers[p];
            for (std::size_t p = copy_count;
                 p < Sandbox3DState::kMaximumSandboxRemotePeers; ++p)
            {
                sandbox.mp_remote_peers[p] = {};
            }
            sandbox.mp_remote_peer_count = copy_count;

            // Drain and apply validated, deduplicated remote OOCOOP01 gameplay events.
            const std::vector<multiplayer::CoopGameplayEvent> received =
                sandbox.mp_session->DrainReceivedCoopEvents();
            bool remote_npc_neutralized = false;
            for (const multiplayer::CoopGameplayEvent& ev : received)
            {
                ++sandbox.mp_coop_events_received;
                switch (ev.kind)
                {
                case multiplayer::CoopEventKind::WeaponShot:
                {
                    if (sandbox.audio_mixer && !sandbox.fire_cue_clip.IsNull())
                    {
                        if (sandbox.audio_mixer->Play(sandbox.fire_cue_clip,
                                runtime::AudioPlayParams{.gain = 0.65F, .pan = 0.0F}))
                        {
                            ++sandbox.audio_voices_triggered;
                        }
                    }
                    enqueue_rt_cue(sandbox.rt_fire_cue_clip, 0.65F);
                    break;
                }
                case multiplayer::CoopEventKind::ThrowableToss:
                {
                    const auto clamp_ev_coord = [](const float v) noexcept -> float {
                        return std::clamp(SanitizeFiniteOrZero(v),
                            -multiplayer::kMpCoopMaxCoordinateAbs,
                            multiplayer::kMpCoopMaxCoordinateAbs);
                    };
                    const asset::Float3IR origin{
                        .x = clamp_ev_coord(ev.vec_a[0U]),
                        .y = clamp_ev_coord(ev.vec_a[1U]),
                        .z = clamp_ev_coord(ev.vec_a[2U]),
                    };
                    const asset::Float3IR velocity{
                        .x = clamp_ev_coord(ev.vec_b[0U]),
                        .y = clamp_ev_coord(ev.vec_b[1U]),
                        .z = clamp_ev_coord(ev.vec_b[2U]),
                    };
                    const float fuse = (std::isfinite(ev.scalar_a) && ev.scalar_a > 0.0F)
                        ? std::clamp(ev.scalar_a, 0.05F, multiplayer::kMpCoopMaxFuseSeconds)
                        : 1.25F;
                    if (const auto spawned = sandbox.projectiles.Spawn(
                            gameplay::ProjectileDesc{
                                .kind = gameplay::ProjectileKind::ArcingThrowable,
                                .position = origin,
                                .velocity = velocity,
                                .gravity = 24.0F,
                                .max_lifetime_seconds = std::max(4.0F, fuse + 1.0F),
                                .fuse_seconds = fuse,
                                .restitution = 0.45F,
                                .max_bounces = 4U,
                                .splash_radius = 0.0F,
                                .damage = 0.0F,
                                .owner_id = 100U + static_cast<std::uint32_t>(ev.peer_slot),
                            }))
                    {
                        ++sandbox.mp_remote_projectiles_spawned;
                        enqueue_rt_cue(sandbox.rt_throw_cue_clip, 0.65F);
                        if (sandbox.tracked_projectile_count <
                            Sandbox3DState::kMaxVisibleSandboxProjectiles)
                        {
                            sandbox.tracked_projectiles[sandbox.tracked_projectile_count++] =
                                *spawned;
                        }
                    }
                    break;
                }
                case multiplayer::CoopEventKind::NpcDamaged:
                {
                    if (ev.target_index < sandbox.npc_count &&
                        sandbox.npcs[ev.target_index].health.alive)
                    {
                        const float clamped_dmg = std::isfinite(ev.scalar_a)
                            ? std::clamp(
                                  ev.scalar_a, 0.0F, multiplayer::kMpCoopMaxDamageOrHp)
                            : 0.0F;
                        const bool neutralized_flag =
                            (ev.flags & multiplayer::kCoopEventFlagNeutralized) != 0U;
                        Sandbox3DNpcRuntime& target_npc = sandbox.npcs[ev.target_index];
                        const float remaining_hp = std::isfinite(target_npc.health.hitpoints)
                            ? std::max(0.0F, target_npc.health.hitpoints)
                            : 0.0F;
                        const float effective_dmg = neutralized_flag
                            ? std::max(clamped_dmg, remaining_hp)
                            : clamped_dmg;
                        if (effective_dmg > 0.0F || neutralized_flag)
                        {
                            const float next_hp = gameplay::ApplyDamage(
                                target_npc.health.hitpoints, effective_dmg);
                            target_npc.health.hitpoints = neutralized_flag ? 0.0F : next_hp;
                            if (neutralized_flag || target_npc.health.hitpoints <= 0.0F)
                            {
                                target_npc.health.hitpoints = 0.0F;
                                target_npc.health.alive = false;
                                sandbox.npc_skin_dirty = true;
                                remote_npc_neutralized = true;
                            }
                            ++sandbox.mp_remote_npc_hits_applied;
                        }
                    }
                    break;
                }
                case multiplayer::CoopEventKind::ObjectiveCompleted:
                case multiplayer::CoopEventKind::CheckpointSynced:
                    break;
                }
            }

            // Authoritative shared objective mask synchronization (fixed-point loop
            // bounded by active graph node count <= kMaxMissionObjectives so
            // prerequisites unlock downstream phases cleanly for full 32-node DAGs).
            const std::uint32_t shared_mask =
                sandbox.mp_session->shared_objective_mask() |
                sandbox.mp_session->shared_checkpoint_mask();
            sandbox.mp_shared_objective_mask = shared_mask;
            bool synced_any_objective = false;
            if (sandbox.mission_graph && shared_mask != 0U)
            {
                const std::size_t max_sync_iterations = std::min(
                    sandbox.mission_graph->NodeCount(),
                    gameplay::kMaxMissionObjectives);
                const std::size_t node_count = std::min(
                    max_sync_iterations,
                    sandbox.mission_graph_definition.node_count);
                for (std::size_t iter = 0U; iter < max_sync_iterations; ++iter)
                {
                    bool progressed_this_iter = false;
                    for (std::size_t idx = 0U; idx < node_count; ++idx)
                    {
                        const gameplay::MissionObjectiveNode& node =
                            sandbox.mission_graph_definition.nodes[idx];
                        const std::uint8_t bit_index =
                            node.checkpoint_bit.value_or(static_cast<std::uint8_t>(idx));
                        if (bit_index >= 32U ||
                            (shared_mask & (std::uint32_t{1U} << bit_index)) == 0U)
                        {
                            continue;
                        }
                        if (sandbox.mission_graph->StateOf(node.id) !=
                            gameplay::MissionObjectiveState::Active)
                        {
                            continue;
                        }
                        if (CompleteActiveMissionGraphNode(
                                *sandbox.mission_graph,
                                sandbox.mission_graph_definition, idx, shared_mask))
                        {
                            ++sandbox.mp_coop_objective_syncs;
                            synced_any_objective = true;
                            progressed_this_iter = true;
                        }
                    }
                    if (!progressed_this_iter)
                        break;
                }
                if (synced_any_objective)
                {
                    sandbox.last_published_objective_mask |=
                        sandbox.mission_graph->CheckpointMask();
                    for (std::uint32_t t = 0U; t < sandbox.trigger_count; ++t)
                    {
                        if (sandbox.triggers[t].fired)
                            continue;
                        bool references_zone = false;
                        bool has_remaining = false;
                        const std::size_t zcount = std::min(
                            node_count, sandbox.mission_node_trigger_zone_ids.size());
                        for (std::size_t k = 0U; k < zcount; ++k)
                        {
                            if (sandbox.mission_node_trigger_zone_ids[k] !=
                                sandbox.triggers[t].zone_id)
                            {
                                continue;
                            }
                            references_zone = true;
                            const auto state = sandbox.mission_graph->StateOf(
                                sandbox.mission_graph_definition.nodes[k].id);
                            if (state == gameplay::MissionObjectiveState::Locked ||
                                state == gameplay::MissionObjectiveState::Active)
                            {
                                has_remaining = true;
                                break;
                            }
                        }
                        if (references_zone && !has_remaining)
                            sandbox.triggers[t].fired = true;
                    }
                    objectives_progressed = true;
                    if (sandbox.audio_mixer && !sandbox.objective_cue_clip.IsNull())
                    {
                        if (sandbox.audio_mixer->Play(sandbox.objective_cue_clip,
                                runtime::AudioPlayParams{.gain = 0.9F, .pan = 0.0F}))
                        {
                            ++sandbox.audio_voices_triggered;
                        }
                    }
                    enqueue_rt_cue(sandbox.rt_objective_cue_clip, 0.9F);
                }
            }
            if (remote_npc_neutralized || synced_any_objective)
            {
                check_all_npcs_neutralized();
            }
        }
        else if (log_ != nullptr && log_->WouldWrite(runtime::LogSeverity::Debug))
        {
            log_->Debug("sandbox_mp",
                "MpSessionRunner step warning: " +
                    std::string(multiplayer_net::MpSessionRunnerErrorName(
                        mp_step.error())));
        }
    }

    if (objectives_progressed)
        TryPersistSandboxCampaignProgress();

    ++sandbox.completed_steps;
    return {};
}

std::expected<void, std::string> OmegaApp::RefreshSandbox3DDrawList()
{
    if (!sandbox_3d_active())
        return std::unexpected(std::string{"3D sandbox is not active"});
    Sandbox3DState& sandbox = *diagnostic_scene_presentation_->sandbox;

    std::optional<asset::Matrix4x4IR> world_to_view;
    asset::Float3IR resolved_eye = sandbox.active_camera_eye;
    bool resolved_clipped = false;
    if (sandbox.view_mode != Sandbox3DViewMode::Diagnostics)
    {
        resolved_eye = sandbox.inspection_pose.position;
        world_to_view = SandboxFreeFlyViewMatrix(sandbox.inspection_pose);
    }
    else if (sandbox.camera_mode == Sandbox3DCameraMode::ThirdPersonFollow)
    {
        const SandboxFollowCameraRig follow_rig =
            ComputeClippedSandboxFollowRig(sandbox);
        resolved_eye = follow_rig.eye;
        resolved_clipped = follow_rig.clipped;
        world_to_view = runtime::LookAtViewMatrix(
            resolved_eye, follow_rig.target,
            asset::Float3IR{.x = 0.0F, .y = 0.0F, .z = 1.0F});
    }
    else
    {
        resolved_eye = sandbox.free_fly_pose.position;
        resolved_clipped = false;
        world_to_view = SandboxFreeFlyViewMatrix(sandbox.free_fly_pose);
    }
    const auto view_to_clip = runtime::PerspectiveProjection(
        sandbox.fov_radians, sandbox.aspect_ratio, sandbox.near_plane,
        sandbox.camera_geometry.FarPlane(resolved_eye, sandbox.far_plane));
    if (!view_to_clip || !world_to_view)
    {
        return std::unexpected(
            std::string{"3D sandbox camera matrix composition failed"});
    }
    sandbox.active_camera_eye = resolved_eye;
    sandbox.follow_camera_clipped = resolved_clipped;
    const asset::SceneCameraIR next_camera{
        .world_to_view = sandbox.OrientView(*world_to_view),
        .view_to_clip = *view_to_clip,
    };

    auto& commands = sandbox.draw_command_scratch;
    commands.clear();
    if (commands.capacity() < runtime::kMaximumRenderMeshDrawsPerFrame)
    {
        try
        {
            commands.reserve(runtime::kMaximumRenderMeshDrawsPerFrame);
        }
        catch (const std::bad_alloc&)
        {
            return std::unexpected(
                std::string{"3D sandbox draw-command scratch allocation failed"});
        }
    }
    // Mounted visual batches are already in world space. Keep the near
    // cutaway off inspection, free flight, co-op and all actor draws.
    const bool fade_foreground = sandbox.view_mode == Sandbox3DViewMode::Diagnostics &&
        sandbox.camera_mode == Sandbox3DCameraMode::ThirdPersonFollow &&
        !mp_host_port_ && !mp_join_target_ && !sandbox.camera_geometry.empty();
    for (std::size_t i = 0U; i < sandbox.environment_mesh_count; ++i)
    {
        const auto composed = runtime::ComposeObjectToClip(
            next_camera, sandbox.environment_local_to_world[i]);
        if (!composed)
        {
            return std::unexpected(
                std::string{"3D sandbox environment transform is non-finite"});
        }
        const std::uint16_t tex_idx = sandbox.environment_texture_indices[i];
        const runtime::RenderTextureHandle draw_tex = tex_idx == kUnmappedTexture
            ? sandbox.hud_texture_handle :
            (tex_idx > 0U &&
             static_cast<std::size_t>(tex_idx - 1U) <
                 sandbox.extra_environment_texture_count &&
             sandbox.extra_environment_texture_handles[static_cast<std::size_t>(tex_idx - 1U)]
                 .valid())
                ? sandbox.extra_environment_texture_handles[static_cast<std::size_t>(tex_idx - 1U)]
                : sandbox.environment_texture_handle;
        commands.push_back(runtime::RenderMeshDrawCommand{
            .mesh = sandbox.environment_mesh_handles[i],
            .object_to_clip = *composed,
            .color = sandbox.environment_colors[i],
            .raster_mode = runtime::RenderMeshRasterMode::Fill,
            .texture = draw_tex,
            .cutout_fade = fade_foreground && sandbox.camera_geometry.IsCutout(tex_idx)
                ? runtime::RenderMeshCutoutFade{sandbox.player_state.position,
                      2.0F * sandbox.player_params.radius}
                : runtime::RenderMeshCutoutFade{},
            .blend_mode = sandbox.environment_blend_modes[i],
            .fog_enabled = sandbox.environment_fog_enabled[i],
        });
    }

    const auto update_hud = [&](std::string next_text) -> std::expected<void, std::string> {
        if (accessibility_settings_.audio_cue_captions &&
            !sandbox.checkpoint_prompt_open &&
            !sandbox.audio_caption_badge.empty() &&
            sandbox.audio_caption_seconds > 0.0F)
        {
            next_text.push_back(' ');
            next_text.append(sandbox.audio_caption_badge);
        }
        if (next_text != sandbox.hud_last_text)
        {
            const bool offline = !mp_host_port_ && !mp_join_target_;
            const bool diagnostic = sandbox.view_mode == Sandbox3DViewMode::Diagnostics &&
                !sandbox.checkpoint_prompt_open;
            RasterizeSandboxHudRgba8(next_text, sandbox.hud_pixels,
                offline && diagnostic, offline && diagnostic && sandbox.HasMountedGeometry(),
                offline && diagnostic && sandbox.checkpoint_shortcut_visible,
                accessibility_settings_.high_contrast_hud);
            auto updated = host_->UpdateRgba8Texture(
                sandbox.hud_texture_handle,
                runtime::Rgba8TextureUploadView{
                    .width = kSandboxHudTextureWidth,
                    .height = kSandboxHudAtlasHeight,
                    .pixels = sandbox.hud_pixels,
                });
            if (!updated)
                return std::unexpected("3D sandbox HUD refresh failed: " + updated.error());
            sandbox.hud_last_text = std::move(next_text);
            ++sandbox.hud_update_count;
        }
        diagnostic_scene_presentation_->overlay_draw_list = sandbox.hud_draw_list;
        return {};
    };

    // Publish the environment prefix without touching actor skins, projectiles
    // or markers. Keep all resident handles for the return to diagnostics.
    if (sandbox.view_mode != Sandbox3DViewMode::Diagnostics)
    {
        auto scene = AssignValidatedRenderMeshDrawList(
            diagnostic_scene_presentation_->draw_list, commands,
            "3D inspection draw-list update failed: ");
        if (!scene)
            return std::unexpected(std::move(scene.error()));
        diagnostic_scene_presentation_->camera = next_camera;
        if (sandbox.view_mode == Sandbox3DViewMode::Scenery)
        {
            diagnostic_scene_presentation_->overlay_draw_list = {};
            return {};
        }
        if (host_ == nullptr || !sandbox.hud_texture_handle.valid() || sandbox.hud_pixels.empty())
            return std::unexpected(std::string{"mounted level inspector has no HUD texture"});
        if (sandbox.level_details_open)
        {
            if (ShowLevelDetails(sandbox))
            {
                diagnostic_scene_presentation_->overlay_draw_list = sandbox.details_draw_list;
                return {};
            }
            HideLevelDetails(sandbox);
            if (log_)
                log_->Warning("sandbox_3d", "level details unavailable, keeping inspection strip");
        }
        std::string line = sandbox.active_level_code.substr(0U, 16U);
        for (auto& ch : line)
            if (ch >= 'a' && ch <= 'z')
                ch = static_cast<char>(ch - ('a' - 'A'));
        const bool bookmarks = native_persistence_ && content::IsRetailLevelCode(line);
        if (sandbox.bookmark_seconds > 0.0F)
        {
            line += " | ";
            line += sandbox.bookmark_status;
        }
        else
        {
            line += sandbox.uses_provisional_vum_visual_meshes ? " VIS CELLS " : " COL CELLS ";
            line += std::to_string(sandbox.loaded_level_rendered_cell_count);
            line += " TEX " + std::to_string(sandbox.loaded_level_texture_count);
            line += sandbox.uses_manifest_objectives ? " MANIFEST OBJ" : " TEST OBJ";
        }
        line += bookmarks ? " | F1 INFO F6 SAVE F7 LOAD F11 CLEAN" : " | F1 DETAILS | F11 CLEAN";
        return update_hud(std::move(line));
    }

    // Transactional re-upload of rigged 11-joint skinned humanoid meshes when
    // animation clocks advance: upload replacement first, then release prior handle
    // so any pool exhaustion leaves the prior handle resident with zero GPU leaks.
    if (sandbox.skinned_actors_active && host_ != nullptr)
    {
        auto replace_skinned_mesh = [&](const std::size_t slot_index,
                                        runtime::RenderMeshHandle& handle_ref,
                                        const float anim_time,
                                        const float walk_blend,
                                        const float crouch_blend,
                                        const float aim_blend,
                                        const std::uint32_t palette_band,
                                        const bool update_actor_handle,
                                        asset::Float3IR* const out_sample) {
            if (sandbox.iso_actor_bundle.has_value())
            {
                const std::size_t clip_idx = SelectIsoActorClipIndex(
                    sandbox.iso_actor_bundle->clips, walk_blend > 0.25F,
                    crouch_blend > 0.5F, aim_blend > 0.5F);
                const asset::CookedAnimationClipIR* clip =
                    !sandbox.iso_actor_bundle->clips.empty()
                        ? &sandbox.iso_actor_bundle->clips[clip_idx]
                        : nullptr;
                auto iso_mesh = EvaluateIsoSkinnedActorMesh(
                    sandbox.iso_actor_bundle->model, clip, anim_time,
                    1.8F / kSandboxHumanoidScale);
                if (!iso_mesh || iso_mesh->positions.empty() || iso_mesh->indices.empty())
                    return;
                auto uploaded = host_->UploadRenderMesh(runtime::RenderMeshUploadView{
                    .positions = iso_mesh->positions,
                    .triangle_indices = iso_mesh->indices,
                    .uvs = iso_mesh->uvs,
                });
                if (!uploaded)
                    return;
                const runtime::RenderMeshHandle old_handle = handle_ref;
                handle_ref = *uploaded;
                if (slot_index < diagnostic_scene_presentation_->mesh_count)
                    diagnostic_scene_presentation_->mesh_handles[slot_index] = *uploaded;
                if (update_actor_handle)
                    diagnostic_scene_presentation_->actor_mesh_handle = *uploaded;
                if (out_sample != nullptr)
                {
                    *out_sample = iso_mesh->positions[std::min(
                        kSandboxSkinnedSampleVertexIndex, iso_mesh->positions.size() - 1U)];
                }
                if (old_handle.valid())
                    static_cast<void>(host_->ReleaseRenderMesh(old_handle));
                ++sandbox.actor_skin_uploads;
                return;
            }
            auto frame = runtime::EvaluateTacticalActorMesh(
                sandbox.humanoid_actor, sandbox.humanoid_idle_clip,
                sandbox.humanoid_walk_clip, sandbox.humanoid_crouch_clip,
                sandbox.humanoid_aim_clip, anim_time, walk_blend,
                crouch_blend, aim_blend);
            if (!frame || frame->positions.empty() || frame->indices.empty())
                return;
            auto shaded = BuildShadedHumanoidGeometry(*frame, palette_band, sandbox.humanoid_actor);
            if (!shaded)
                return;
            auto uploaded = host_->UploadRenderMesh(runtime::RenderMeshUploadView{
                .positions = shaded->positions,
                .triangle_indices = shaded->indices,
                .uvs = shaded->uvs,
            });
            if (!uploaded)
                return;
            const runtime::RenderMeshHandle old_handle = handle_ref;
            handle_ref = *uploaded;
            if (slot_index < diagnostic_scene_presentation_->mesh_count)
                diagnostic_scene_presentation_->mesh_handles[slot_index] = *uploaded;
            if (update_actor_handle)
                diagnostic_scene_presentation_->actor_mesh_handle = *uploaded;
            if (out_sample != nullptr)
            {
                *out_sample = frame->positions[std::min(
                    kSandboxSkinnedSampleVertexIndex, frame->positions.size() - 1U)];
            }
            if (old_handle.valid())
                static_cast<void>(host_->ReleaseRenderMesh(old_handle));
            ++sandbox.actor_skin_uploads;
        };

        if (sandbox.player_skin_dirty)
        {
            replace_skinned_mesh(sandbox.player_mesh_slot_index,
                sandbox.player_mesh_handle, sandbox.player_anim_time,
                sandbox.player_walk_blend, sandbox.player_crouch_blend,
                sandbox.player_aim_blend, 0U, true,
                &sandbox.player_skinned_sample_vertex);
            sandbox.player_skin_dirty = false;
        }
        if (!sandbox.npc_skin_dirty && sandbox.npc_alert_mesh_handle.valid())
        {
            bool any_alert_alive = false;
            for (std::uint32_t i = 0U; i < sandbox.npc_count; ++i)
            {
                if (sandbox.npcs[i].health.alive &&
                    (sandbox.npcs[i].awareness.state == gameplay::NpcState::Alerted ||
                     sandbox.npcs[i].awareness.state == gameplay::NpcState::Chasing))
                {
                    any_alert_alive = true;
                    break;
                }
            }
            if (!any_alert_alive)
                sandbox.npc_skin_dirty = true;
        }
        if (sandbox.npc_skin_dirty && sandbox.npc_count > 0U)
        {
            // Select the first living NPC (preferring a patrolling/searching NPC
            // when alert and patrolling NPCs coexist) so patrolling guards stay
            // on Band 1 amber while alerted/chasing guards use the raised-weapon
            // Band 2 crimson alert mesh.
            std::uint32_t active_npc_index = 0U;
            bool any_living_npc = false;
            bool any_patrol_living_npc = false;
            bool any_alert_or_chasing_npc = false;
            std::uint32_t alert_npc_index = 0U;
            bool any_neutralized_npc = false;
            for (std::uint32_t i = 0U; i < sandbox.npc_count; ++i)
            {
                if (sandbox.npcs[i].health.alive)
                {
                    const bool is_alert =
                        (sandbox.npcs[i].awareness.state == gameplay::NpcState::Alerted ||
                         sandbox.npcs[i].awareness.state == gameplay::NpcState::Chasing);
                    if (!any_living_npc)
                        active_npc_index = i;
                    any_living_npc = true;
                    if (is_alert)
                    {
                        if (!any_alert_or_chasing_npc)
                            alert_npc_index = i;
                        any_alert_or_chasing_npc = true;
                    }
                    else if (!any_patrol_living_npc)
                    {
                        active_npc_index = i;
                        any_patrol_living_npc = true;
                    }
                }
                else
                {
                    any_neutralized_npc = true;
                }
            }
            const Sandbox3DNpcRuntime& anim_npc = sandbox.npcs[active_npc_index];
            const std::uint32_t npc_band = !anim_npc.health.alive
                ? 3U
                : ((anim_npc.awareness.state == gameplay::NpcState::Alerted ||
                       anim_npc.awareness.state == gameplay::NpcState::Chasing)
                          ? 2U
                          : 1U);
            replace_skinned_mesh(sandbox.npc_mesh_slot_index,
                sandbox.npc_mesh_handle, anim_npc.anim_time,
                anim_npc.walk_blend, 0.0F, 0.0F, npc_band, false, nullptr);

            // Lazily upload a distinct combat-ready Band 2 (crimson) raised-weapon
            // mesh whenever any living NPC is Alerted or Chasing, throttled to ~15 Hz
            // while walking/chasing (and static when standing still) so chasing NPCs
            // keep their leg cycle without 60 Hz upload churn.
            if (any_alert_or_chasing_npc)
            {
                const Sandbox3DNpcRuntime& alert_npc = sandbox.npcs[alert_npc_index];
                constexpr float kAlertReskinMinIntervalSeconds = 1.0F / 15.0F;
                const bool needs_alert_upload =
                    !sandbox.npc_alert_mesh_handle.valid() ||
                    std::fabs(alert_npc.walk_blend -
                              sandbox.npc_alert_mesh_last_walk_blend) > 0.10F ||
                    (alert_npc.walk_blend > 0.05F &&
                        std::fabs(alert_npc.anim_time -
                                  sandbox.npc_alert_mesh_last_anim_time) >=
                            kAlertReskinMinIntervalSeconds);
                if (needs_alert_upload)
                {
                    auto alert_frame = runtime::EvaluateTacticalActorMesh(
                        sandbox.humanoid_actor, sandbox.humanoid_idle_clip,
                        sandbox.humanoid_walk_clip, sandbox.humanoid_crouch_clip,
                        sandbox.humanoid_aim_clip, alert_npc.anim_time,
                        alert_npc.walk_blend, 0.0F, 1.0F);
                    if (alert_frame && !alert_frame->positions.empty() &&
                        !alert_frame->indices.empty())
                    {
                        if (auto alert_shaded =
                                BuildShadedHumanoidGeometry(*alert_frame, 2U, sandbox.humanoid_actor))
                        {
                            if (auto uploaded_alert = host_->UploadRenderMesh(
                                    runtime::RenderMeshUploadView{
                                        .positions = alert_shaded->positions,
                                        .triangle_indices = alert_shaded->indices,
                                        .uvs = alert_shaded->uvs,
                                    }))
                            {
                                const runtime::RenderMeshHandle prior =
                                    sandbox.npc_alert_mesh_handle;
                                sandbox.npc_alert_mesh_handle = *uploaded_alert;
                                sandbox.npc_alert_mesh_last_anim_time =
                                    alert_npc.anim_time;
                                sandbox.npc_alert_mesh_last_walk_blend =
                                    alert_npc.walk_blend;
                                ++sandbox.actor_skin_uploads;
                                if (prior.valid())
                                    static_cast<void>(host_->ReleaseRenderMesh(prior));
                            }
                        }
                    }
                }
            }
            else if (sandbox.npc_alert_mesh_handle.valid())
            {
                const runtime::RenderMeshHandle released =
                    sandbox.npc_alert_mesh_handle;
                sandbox.npc_alert_mesh_handle = {};
                sandbox.npc_alert_mesh_last_anim_time = -1.0F;
                sandbox.npc_alert_mesh_last_walk_blend = -1.0F;
                static_cast<void>(host_->ReleaseRenderMesh(released));
            }

            // When both living and neutralized NPCs coexist, maintain a distinct
            // Band 3 (slate) neutralized mesh so living (amber/crimson) and
            // neutralized (slate) NPCs never share the wrong shading band.
            if (any_living_npc && any_neutralized_npc)
            {
                if (!sandbox.npc_neutralized_mesh_handle.valid())
                {
                    auto neut_frame = runtime::EvaluateTacticalActorMesh(
                        sandbox.humanoid_actor, sandbox.humanoid_idle_clip,
                        sandbox.humanoid_walk_clip, sandbox.humanoid_crouch_clip,
                        sandbox.humanoid_aim_clip, 0.0F, 0.0F, 0.0F, 0.0F);
                    if (neut_frame && !neut_frame->positions.empty() &&
                        !neut_frame->indices.empty())
                    {
                        if (auto neut_shaded =
                                BuildShadedHumanoidGeometry(*neut_frame, 3U, sandbox.humanoid_actor))
                        {
                            if (auto uploaded_neut = host_->UploadRenderMesh(
                                    runtime::RenderMeshUploadView{
                                        .positions = neut_shaded->positions,
                                        .triangle_indices = neut_shaded->indices,
                                        .uvs = neut_shaded->uvs,
                                    }))
                            {
                                sandbox.npc_neutralized_mesh_handle = *uploaded_neut;
                            }
                        }
                    }
                }
            }
            else if (sandbox.npc_neutralized_mesh_handle.valid())
            {
                const runtime::RenderMeshHandle released =
                    sandbox.npc_neutralized_mesh_handle;
                sandbox.npc_neutralized_mesh_handle = {};
                static_cast<void>(host_->ReleaseRenderMesh(released));
            }
            sandbox.npc_skin_dirty = false;
        }

        // Maintain distinct Band 4 (emerald green) rigged 11-joint humanoid meshes
        // for connected remote co-op peers, releasing disconnected slots immediately
        // and skipping redundant re-skinning when (anim_phase, flags) are unchanged.
        for (std::size_t p = 0U; p < Sandbox3DState::kMaximumSandboxRemotePeers; ++p)
        {
            const bool peer_renderable =
                (p < sandbox.mp_remote_peer_count) && sandbox.mp_remote_peers[p].has_pose;
            if (!peer_renderable)
            {
                if (sandbox.mp_remote_peer_mesh_handles[p].valid())
                {
                    const runtime::RenderMeshHandle released =
                        sandbox.mp_remote_peer_mesh_handles[p];
                    sandbox.mp_remote_peer_mesh_handles[p] = {};
                    static_cast<void>(host_->ReleaseRenderMesh(released));
                }
                sandbox.mp_remote_peer_skin_cache[p] = {};
                continue;
            }
            const multiplayer::SandboxActorPoseFrame& peer_pose =
                sandbox.mp_remote_peers[p].interpolated_pose;
            const float peer_anim_phase = SanitizeFiniteOrZero(peer_pose.anim_phase);
            const Sandbox3DState::RemotePeerSkinCache& cached_skin =
                sandbox.mp_remote_peer_skin_cache[p];
            if (cached_skin.valid && sandbox.mp_remote_peer_mesh_handles[p].valid() &&
                cached_skin.anim_phase == peer_anim_phase &&
                cached_skin.flags == peer_pose.flags)
            {
                continue;
            }
            const bool peer_moving =
                (peer_pose.flags & multiplayer::kSandboxPoseFlagMoving) != 0U;
            const bool peer_crouching =
                (peer_pose.flags & multiplayer::kSandboxPoseFlagCrouching) != 0U;
            const bool peer_firing =
                (peer_pose.flags & multiplayer::kSandboxPoseFlagFiring) != 0U;
            const bool peer_down =
                (peer_pose.flags & multiplayer::kSandboxPoseFlagNeutralized) != 0U;
            const std::uint32_t peer_band = peer_down ? 3U : 4U;
            auto peer_frame = runtime::EvaluateTacticalActorMesh(
                sandbox.humanoid_actor, sandbox.humanoid_idle_clip,
                sandbox.humanoid_walk_clip, sandbox.humanoid_crouch_clip,
                sandbox.humanoid_aim_clip, peer_anim_phase,
                peer_moving ? 1.0F : 0.0F,
                peer_crouching ? 1.0F : 0.0F,
                peer_firing ? 1.0F : 0.0F);
            if (!peer_frame || peer_frame->positions.empty() ||
                peer_frame->indices.empty())
            {
                continue;
            }
            auto peer_shaded = BuildShadedHumanoidGeometry(*peer_frame, peer_band, sandbox.humanoid_actor);
            if (!peer_shaded)
                continue;
            auto uploaded_peer = host_->UploadRenderMesh(runtime::RenderMeshUploadView{
                .positions = peer_shaded->positions,
                .triangle_indices = peer_shaded->indices,
                .uvs = peer_shaded->uvs,
            });
            if (!uploaded_peer)
                continue;
            const runtime::RenderMeshHandle prior = sandbox.mp_remote_peer_mesh_handles[p];
            sandbox.mp_remote_peer_mesh_handles[p] = *uploaded_peer;
            sandbox.mp_remote_peer_skin_cache[p] = Sandbox3DState::RemotePeerSkinCache{
                .valid = true,
                .anim_phase = peer_anim_phase,
                .flags = peer_pose.flags,
            };
            if (prior.valid())
                static_cast<void>(host_->ReleaseRenderMesh(prior));
            ++sandbox.actor_skin_uploads;
        }
    }

    const asset::Float3IR player_feet{
        .x = sandbox.player_state.position.x,
        .y = sandbox.player_state.position.y,
        .z = sandbox.player_state.position.z - sandbox.player_params.radius,
    };
    const auto player_clip = runtime::ComposeObjectToClip(next_camera,
        MakeSandboxYawScaleTransform(
            player_feet, sandbox.player_yaw, kSandboxHumanoidScale,
            kSandboxHumanoidScale));
    if (!player_clip)
    {
        return std::unexpected(
            std::string{"3D sandbox player transform is non-finite"});
    }
    const runtime::RenderTextureHandle active_actor_tex =
        sandbox.iso_actor_texture_handle.valid()
            ? sandbox.iso_actor_texture_handle
            : sandbox.hud_texture_handle;
    commands.push_back(runtime::RenderMeshDrawCommand{
        .mesh = sandbox.player_mesh_handle,
        .object_to_clip = *player_clip,
        .color = kSandboxPlayerMeshColor,
        .raster_mode = runtime::RenderMeshRasterMode::Fill,
        .texture = active_actor_tex,
    });

    for (std::uint32_t i = 0U; i < sandbox.npc_count; ++i)
    {
        const Sandbox3DNpcRuntime& npc = sandbox.npcs[i];
        const float z_scale = npc.health.alive
            ? kSandboxHumanoidScale
            : (kSandboxHumanoidScale * 0.35F);
        const runtime::RenderMeshColorRgba8 color = !npc.health.alive
            ? kSandboxNpcNeutralizedColor
            : ((npc.awareness.state == gameplay::NpcState::Alerted ||
                   npc.awareness.state == gameplay::NpcState::Chasing)
                      ? kSandboxNpcAlertedColor
                      : kSandboxNpcPatrolColor);
        const asset::Float3IR npc_feet{
            .x = npc.character.position.x,
            .y = npc.character.position.y,
            .z = npc.character.position.z - sandbox.player_params.radius,
        };
        const float npc_yaw = std::atan2(npc.facing.x, npc.facing.y);
        const auto npc_clip = runtime::ComposeObjectToClip(next_camera,
            MakeSandboxYawScaleTransform(
                npc_feet, npc_yaw, kSandboxHumanoidScale, z_scale));
        if (!npc_clip)
        {
            return std::unexpected(
                std::string{"3D sandbox NPC transform is non-finite"});
        }
        const bool npc_alert_or_chasing = npc.health.alive &&
            (npc.awareness.state == gameplay::NpcState::Alerted ||
             npc.awareness.state == gameplay::NpcState::Chasing);
        const runtime::RenderMeshHandle npc_draw_mesh =
            (!npc.health.alive && sandbox.npc_neutralized_mesh_handle.valid())
                ? sandbox.npc_neutralized_mesh_handle
                : ((npc_alert_or_chasing && sandbox.npc_alert_mesh_handle.valid())
                      ? sandbox.npc_alert_mesh_handle
                      : sandbox.npc_mesh_handle);
        commands.push_back(runtime::RenderMeshDrawCommand{
            .mesh = npc_draw_mesh,
            .object_to_clip = *npc_clip,
            .color = color,
            .raster_mode = runtime::RenderMeshRasterMode::Fill,
            .texture = active_actor_tex,
        });
    }

    for (std::size_t p = 0U; p < sandbox.mp_remote_peer_count &&
                             p < Sandbox3DState::kMaximumSandboxRemotePeers;
         ++p)
    {
        if (commands.size() >= runtime::kMaximumRenderMeshDrawsPerFrame)
            break;
        if (!sandbox.mp_remote_peers[p].has_pose ||
            !sandbox.mp_remote_peer_mesh_handles[p].valid())
        {
            continue;
        }
        const multiplayer::SandboxActorPoseFrame& peer_pose =
            sandbox.mp_remote_peers[p].interpolated_pose;
        const bool peer_down =
            (peer_pose.flags & multiplayer::kSandboxPoseFlagNeutralized) != 0U;
        const float peer_z_scale = peer_down
            ? (kSandboxHumanoidScale * 0.35F)
            : kSandboxHumanoidScale;
        const asset::Float3IR peer_feet{
            .x = SanitizeFiniteOrZero(peer_pose.pos[0U]),
            .y = SanitizeFiniteOrZero(peer_pose.pos[1U]),
            .z = SanitizeFiniteOrZero(peer_pose.pos[2U]) - sandbox.player_params.radius,
        };
        const auto peer_clip = runtime::ComposeObjectToClip(next_camera,
            MakeSandboxYawScaleTransform(
                peer_feet, SanitizeFiniteOrZero(peer_pose.yaw_radians),
                kSandboxHumanoidScale, peer_z_scale));
        if (!peer_clip)
            continue;
        commands.push_back(runtime::RenderMeshDrawCommand{
            .mesh = sandbox.mp_remote_peer_mesh_handles[p],
            .object_to_clip = *peer_clip,
            .color = peer_down ? kSandboxNpcNeutralizedColor : kSandboxRemotePeerMeshColor,
            .raster_mode = runtime::RenderMeshRasterMode::Fill,
            .texture = sandbox.hud_texture_handle,
        });
    }

    for (std::uint32_t i = 0U; i < sandbox.trigger_count; ++i)
    {
        if (sandbox.triggers[i].fired)
            continue;
        const auto trigger_clip = runtime::ComposeObjectToClip(next_camera,
            MakeSandboxTriggerPadTransform(
                sandbox.triggers[i].position,
                sandbox.triggers[i].visual_floor_z,
                sandbox.triggers[i].radius));
        if (!trigger_clip)
        {
            return std::unexpected(
                std::string{"3D sandbox trigger transform is non-finite"});
        }
        commands.push_back(runtime::RenderMeshDrawCommand{
            .mesh = sandbox.trigger_mesh_handle,
            .object_to_clip = *trigger_clip,
            .color = kSandboxTriggerMeshColor,
            .raster_mode = runtime::RenderMeshRasterMode::Fill,
        });
    }

    if (sandbox.projectile_mesh_handle.valid())
    {
        std::size_t emitted_proj_and_tracers = 0U;
        for (std::size_t p = 0U;
             p < sandbox.tracked_projectile_count &&
             emitted_proj_and_tracers < Sandbox3DState::kMaxVisibleSandboxProjectiles;
             ++p)
        {
            if (commands.size() >= runtime::kMaximumRenderMeshDrawsPerFrame)
                break;
            const auto pos =
                sandbox.projectiles.PositionOf(sandbox.tracked_projectiles[p]);
            if (!pos)
                continue;
            const auto proj_clip = runtime::ComposeObjectToClip(next_camera,
                MakeSandboxTranslationScale(*pos, 1.0F, 1.0F, 1.0F));
            if (!proj_clip)
                continue;
            commands.push_back(runtime::RenderMeshDrawCommand{
                .mesh = sandbox.projectile_mesh_handle,
                .object_to_clip = *proj_clip,
                .color = kSandboxProjectileMeshColor,
                .raster_mode = runtime::RenderMeshRasterMode::Fill,
            });
            ++emitted_proj_and_tracers;
        }
        for (std::uint32_t t = 0U;
             t < sandbox.tracer_count &&
             emitted_proj_and_tracers < Sandbox3DState::kMaxVisibleSandboxProjectiles;
             ++t)
        {
            if (commands.size() >= runtime::kMaximumRenderMeshDrawsPerFrame)
                break;
            const Sandbox3DState::SandboxTracerBeam& beam = sandbox.tracers[t];
            if (!(beam.remaining_seconds > 0.0F))
                continue;
            const auto beam_xform = MakeSandboxTracerTransform(beam.start, beam.end);
            if (!beam_xform)
                continue;
            const auto tracer_clip =
                runtime::ComposeObjectToClip(next_camera, *beam_xform);
            if (!tracer_clip)
                continue;
            commands.push_back(runtime::RenderMeshDrawCommand{
                .mesh = sandbox.projectile_mesh_handle,
                .object_to_clip = *tracer_clip,
                .color = beam.hit_target ? kSandboxTracerHitColor
                                         : kSandboxTracerMissColor,
                .raster_mode = runtime::RenderMeshRasterMode::Fill,
            });
            ++emitted_proj_and_tracers;
        }
    }

    auto created_draw_list = AssignValidatedRenderMeshDrawList(
        diagnostic_scene_presentation_->draw_list, commands,
        "3D sandbox draw-list update failed: ");
    if (!created_draw_list)
    {
        return std::unexpected(std::move(created_draw_list.error()));
    }
    diagnostic_scene_presentation_->camera = next_camera;

    // Update the project-authored 2D HUD strip texture in-place only when its
    // live state line changed, keeping zero resident leaks and zero idle churn.
    if (host_ != nullptr && sandbox.hud_texture_handle.valid() &&
        !sandbox.hud_pixels.empty())
    {
        const std::size_t completed_objectives = sandbox.mission_graph
            ? sandbox.mission_graph->CompletedRequiredCount()
            : std::size_t{0U};
        const std::size_t total_objectives = sandbox.mission_graph
            ? sandbox.mission_graph->TotalRequiredCount()
            : std::size_t{kSandboxMissionRequiredCount};
        const bool mp_active =
            sandbox.mp_session != nullptr && sandbox.mp_session->IsRunning();
        const bool telemetry_enabled =
            telemetry_and_panel_state_ != nullptr &&
            telemetry_and_panel_state_->telemetry_hud_enabled;
        std::string next_hud_text;
        const auto* selected = briefing_room_session().selected_scene();
        if (sandbox.checkpoint_prompt_open)
        {
            next_hud_text = "PAUSED | PC CHECKPOINT | SOUTH SAVE | WEST LOAD | EAST CANCEL";
        }
        else if (sandbox.level_preview_seconds > 0.0F && selected)
        {
            std::string destination = selected->scene_id.substr(0U, 16U);
            for (char& ch : destination)
                if (ch >= 'a' && ch <= 'z')
                    ch = static_cast<char>(ch - ('a' - 'A'));
            next_hud_text = "LVL " + sandbox.active_level_code.substr(0U, 16U) +
                " | " + (sandbox.level_deploy_failed ? "LOAD FAILED " : "SELECTED ") +
                destination + " | [ ] SELECT F4 LOAD";
        }
        else if (sandbox.checkpoint_seconds > 0.0F)
        {
            const auto item = gameplay::GetActiveItem(sandbox.loadout);
            next_hud_text = "LVL " + sandbox.active_level_code.substr(0U, 8U) + " | ";
            next_hud_text += sandbox.checkpoint_status;
            next_hud_text += " | AMMO " + std::to_string(item ? item->magazine_ammo : 0U);
            next_hud_text += " | F6 SAVE F7 LOAD";
        }
        else if (telemetry_enabled)
        {
            next_hud_text = FormatSandboxTelemetryHudLine(
                telemetry_and_panel_state_->frame_time_tracker.FormatHudSummary(),
                completed_objectives, total_objectives,
                sandbox.player_health.hitpoints,
                sandbox.saved_checkpoint.has_value(),
                mp_active, sandbox.mp_host_mode,
                sandbox.mp_remote_peer_count, sandbox.player_in_cover);
        }
        else
        {
            const std::optional<gameplay::InventoryItem> active_item =
                gameplay::GetActiveItem(sandbox.loadout);
            const std::uint32_t display_phase = sandbox.mission_graph
                ? SandboxMissionDisplayPhase(*sandbox.mission_graph,
                      sandbox.mission_total_phases, sandbox.mission_node_phases,
                      sandbox.mission_node_required)
                : 1U;
            std::string_view npc_label = "CLEAR";
            for (std::uint32_t i = 0U; i < sandbox.npc_count; ++i)
            {
                if (sandbox.npcs[i].health.alive)
                {
                    npc_label = SandboxNpcHudLabel(sandbox.npcs[i].awareness.state);
                    break;
                }
            }
            next_hud_text = FormatSandboxHudLine(
                active_item ? active_item->magazine_ammo : std::uint16_t{0U},
                active_item ? active_item->reserve_ammo : std::uint16_t{0U},
                sandbox.loadout.active_slot, sandbox.camera_mode,
                completed_objectives, total_objectives, display_phase,
                sandbox.mission_total_phases, sandbox.player_health.hitpoints,
                npc_label, sandbox.saved_checkpoint.has_value(),
                mp_active, sandbox.mp_host_mode, sandbox.mp_remote_peer_count,
                sandbox.player_in_cover, sandbox.active_level_code,
                SandboxStanceHudBadge(sandbox.player_state.grounded,
                    sandbox.player_crouching, sandbox.player_sprinting),
                sandbox.mouse_look_captured, sandbox.player_aiming);
        }
        return update_hud(std::move(next_hud_text));
    }
    return {};
}

std::expected<void, std::string> OmegaApp::StepSandbox3D(
    const Sandbox3DInput& input, const float dt)
{
    auto stepped = StepSandbox3DSimulationOnly(input, dt);
    if (!stepped)
        return std::unexpected(std::move(stepped.error()));
    return RefreshSandbox3DDrawList();
}

LevelAudioPreview::LoadResult OmegaApp::LoadLevelAudioPreviewClip(
    Sandbox3DState& sandbox, const std::size_t ordinal,
    const runtime::AudioClipHandle prior) noexcept
{
    using Status = LevelAudioStatus;
    // Nothing below touches the stream until the clip is decoded and checked, so a
    // missing output, a stale mount, a long or malformed clip leaves the scene exactly as is.
    if (audio_ == nullptr || !sandbox.realtime_audio_stream || !sandbox.realtime_audio_attached ||
        !sandbox.audio_index || content_ == nullptr || !content_->game_data.has_value())
        return std::unexpected(Status::Unavailable);
    runtime::AudioMixStream& stream = *sandbox.realtime_audio_stream;
    try
    {
        // The service rejects an index from another mount or service instance.
        auto pcm = content_->game_data->LoadIndexedLevelAudio(*sandbox.audio_index, ordinal);
        if (!pcm)
            return std::unexpected(Status::BadClip);
        if (!content::IsShortLevelAudioCue(*pcm))
            return std::unexpected(Status::TooLong);

        // LoadClip/UnloadClip are legal only while the SDL callback cannot run. Detach
        // excludes it through SDL's stream lock. If detach reports failure but the stream is
        // still attached, the callback may still be running: do not touch the bank.
        if (!audio_->DetachRealtimeMixStream() && audio_->Snapshot().realtime_mix_attached)
        {
            // Detach may have paused the device before its lock failed: resume it.
            static_cast<void>(audio_->AttachRealtimeMixStream(&stream));
            return std::unexpected(Status::Unavailable);
        }
        sandbox.realtime_audio_attached = false;

        // Only one scratch clip is ever resident, so selections cannot exhaust the bank.
        if (!prior.IsNull() && stream.HasClip(prior))
            static_cast<void>(stream.UnloadClip(prior));
        std::expected<runtime::AudioClipHandle, runtime::AudioMixerError> loaded =
            std::unexpected(runtime::AudioMixerError{
                runtime::AudioMixerErrorCode::InvalidClip, "clip load did not run"});
        try
        {
            loaded = stream.LoadClip(std::move(*pcm));
        }
        catch (const std::bad_alloc&)
        {
        }

        // Always restore output before reporting, whatever the load did.
        sandbox.realtime_audio_attached = audio_->AttachRealtimeMixStream(&stream);
        if (!sandbox.realtime_audio_attached)
            return std::unexpected(Status::Unavailable);
        if (!loaded)
        {
            const auto code = loaded.error().code;
            return std::unexpected(code == runtime::AudioMixerErrorCode::ClipBankFull ||
                    code == runtime::AudioMixerErrorCode::SampleBudgetExceeded
                ? Status::NoRoom : Status::BadClip);
        }
        return *loaded;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(Status::BadClip);
    }
}

void OmegaApp::AttachSandbox3DRealtimeAudio() noexcept
{
    if (audio_ == nullptr || !diagnostic_scene_presentation_ ||
        !diagnostic_scene_presentation_->sandbox)
    {
        return;
    }
    Sandbox3DState& sandbox = *diagnostic_scene_presentation_->sandbox;
    if (!sandbox.realtime_audio_stream || sandbox.realtime_audio_attached)
        return;
    sandbox.realtime_audio_attached =
        audio_->AttachRealtimeMixStream(sandbox.realtime_audio_stream.get());
}

void OmegaApp::StartSandbox3DMultiplayerSession() noexcept
{
    if (!diagnostic_scene_presentation_ || !diagnostic_scene_presentation_->sandbox)
        return;
    if (!mp_host_port_.has_value() && !mp_join_target_.has_value())
        return;

    Sandbox3DState& sandbox = *diagnostic_scene_presentation_->sandbox;
    if (sandbox.mp_session && sandbox.mp_session->IsRunning())
        return;

    try
    {
        auto runner = std::make_unique<multiplayer_net::MpSessionRunner>();
        if (mp_host_port_.has_value())
        {
            const std::string_view host_name =
                (mp_player_name_.has_value() && !mp_player_name_->empty())
                    ? std::string_view{*mp_player_name_}
                    : std::string_view{"Host"};
            const multiplayer_net::MpSessionRunnerHostConfig host_cfg{
                .bind_endpoint = multiplayer_net::MpIpv4Endpoint::Loopback(*mp_host_port_),
                .session_id = 1U,
                .lobby_name = "OpenOmegaSandbox",
                .host_player_name = host_name,
                .match_seed = 1U,
                .tick_rate_hz = 60U,
                .auto_start_when_ready = true,
                .min_players_to_auto_start = 2U,
            };
            const auto started = runner->StartHost(host_cfg, 0U);
            if (!started)
            {
                if (log_ != nullptr)
                {
                    log_->Warning("sandbox_mp",
                        "3D sandbox MP host startup failed [" +
                            std::string(multiplayer_net::MpSessionRunnerErrorName(
                                started.error())) +
                            "]; continuing in local sandbox mode");
                }
                return;
            }
            sandbox.mp_host_mode = true;
            sandbox.mp_client_mode = false;
            sandbox.mp_bound_port = runner->bound_endpoint().port;
            sandbox.mp_session = std::move(runner);
            if (log_ != nullptr)
            {
                log_->Info("sandbox_mp",
                    "3D sandbox live UDP host active on loopback port=" +
                        std::to_string(sandbox.mp_bound_port));
            }
        }
        else if (mp_join_target_.has_value())
        {
            const multiplayer_net::MpIpv4Endpoint host_ep{
                .octets = mp_join_target_->ipv4_octets,
                .port = mp_join_target_->port,
            };
            const multiplayer_net::MpIpv4Endpoint bind_ep = host_ep.IsLoopback()
                ? multiplayer_net::MpIpv4Endpoint::Loopback(0U)
                : multiplayer_net::MpIpv4Endpoint::Any(0U);
            const std::string_view client_name =
                (mp_player_name_.has_value() && !mp_player_name_->empty())
                    ? std::string_view{*mp_player_name_}
                    : std::string_view{"Client"};
            std::uint32_t client_nonce = 101U;
            if (mp_player_name_.has_value() && !mp_player_name_->empty())
            {
                std::uint32_t hash = 2166136261U;
                for (const char ch : *mp_player_name_)
                {
                    hash ^= static_cast<std::uint8_t>(ch);
                    hash *= 16777619U;
                }
                client_nonce = (hash == 0U) ? 101U : hash;
            }
            const multiplayer_net::MpSessionRunnerClientConfig client_cfg{
                .host_endpoint = host_ep,
                .bind_endpoint = bind_ep,
                .player_name = client_name,
                .client_nonce = client_nonce,
                .auto_ready = true,
            };
            const auto started = runner->StartClient(client_cfg, 0U);
            if (!started)
            {
                if (log_ != nullptr)
                {
                    log_->Warning("sandbox_mp",
                        "3D sandbox MP client startup failed [" +
                            std::string(multiplayer_net::MpSessionRunnerErrorName(
                                started.error())) +
                            "]; continuing in local sandbox mode");
                }
                return;
            }
            sandbox.mp_host_mode = false;
            sandbox.mp_client_mode = true;
            sandbox.mp_bound_port = runner->bound_endpoint().port;
            sandbox.mp_session = std::move(runner);
            if (log_ != nullptr)
            {
                log_->Info("sandbox_mp",
                    "3D sandbox live UDP client active on port=" +
                        std::to_string(sandbox.mp_bound_port));
            }
        }
    }
    catch (...)
    {
        if (log_ != nullptr)
        {
            try
            {
                log_->Warning("sandbox_mp",
                    "3D sandbox MP session allocation failed; continuing in local sandbox mode");
            }
            catch (...)
            {
            }
        }
    }
}

void OmegaApp::ApplyCookedSandboxAnimationClips(Sandbox3DState& sandbox) noexcept
{
    sandbox.uses_cooked_animation_clips = false;
    sandbox.cooked_animation_clip_count = 0U;
    if (!cooked_asset_cache_ || !sandbox.humanoid_actor.model.skeleton.has_value())
        return;
    const std::shared_ptr<const runtime::CookedAssetSnapshot> snapshot =
        cooked_asset_cache_->ActiveSnapshot();
    if (!snapshot)
        return;

    const asset::SkeletonIR& skeleton = *sandbox.humanoid_actor.model.skeleton;
    std::uint32_t loaded_count = 0U;

    auto try_override = [&](const std::string_view clip_name,
                            runtime::AnimationClip& target_clip) noexcept {
        const std::shared_ptr<const asset::CookedAnimationClipIR> cooked =
            snapshot->FindAnimationClipByName(clip_name);
        if (!cooked)
            return;
        auto converted = runtime::ConvertCookedAnimationClipToRuntime(*cooked, skeleton);
        if (!converted)
        {
            if (log_ != nullptr)
            {
                try
                {
                    log_->Warning("sandbox_3d",
                        "cooked animation clip override rejected [" +
                            std::string(runtime::AnimationClipErrorCodeName(
                                converted.error().code)) +
                            "]; keeping procedural fallback");
                }
                catch (...)
                {
                }
            }
            return;
        }
        target_clip = std::move(*converted);
        ++loaded_count;
    };

    try_override("idle", sandbox.humanoid_idle_clip);
    try_override("walk", sandbox.humanoid_walk_clip);
    try_override("crouch", sandbox.humanoid_crouch_clip);
    try_override("aim", sandbox.humanoid_aim_clip);

    sandbox.cooked_animation_clip_count = loaded_count;
    sandbox.uses_cooked_animation_clips = (loaded_count > 0U);
    if (sandbox.uses_cooked_animation_clips)
    {
        sandbox.player_skin_dirty = true;
        sandbox.npc_skin_dirty = true;
    }
}

void OmegaApp::DiscardOtherOwnerCheckpoint() noexcept
{
    if (!sandbox_3d_active())
        return;
    auto& sandbox = *diagnostic_scene_presentation_->sandbox;
    sandbox.checkpoint_prompt_open = false;
    if (sandbox.checkpoint_owner != SandboxCheckpointOwner{active_profile_id_, active_character_id_})
    {
        sandbox.saved_checkpoint.reset();
        sandbox.checkpoint_owner.reset();
        sandbox.checkpoint_seconds = 0.0F;
    }
}

std::optional<SandboxCheckpointOwner> OmegaApp::CurrentCheckpointOwner() const noexcept
{
    if (!native_persistence_)
        return std::nullopt;
    if (project_diagnostic_play_active_ && !active_profile_id_ && !active_character_id_)
        return SandboxCheckpointOwner{};
    if (!ActiveCharacterIsConfirmed() ||
        native_persistence_->persisted_confirmed_profile_id() != active_profile_id_ ||
        native_persistence_->persisted_confirmed_character_id() != active_character_id_)
        return std::nullopt;
    return SandboxCheckpointOwner{active_profile_id_, active_character_id_};
}

void OmegaApp::HandleMountedCheckpoint(const bool save)
{
    auto& sandbox = *diagnostic_scene_presentation_->sandbox;
    sandbox.level_preview_seconds = 0.0F;
    sandbox.checkpoint_seconds = 2.5F;
    sandbox.checkpoint_status = save ? "SAVE FAILED" : "CHECKPOINT UNAVAILABLE";
    if (!sandbox.mission_graph)
        return;

    // F6 always keeps its session copy, even with a read-only database.
    // Memory has priority over a potentially older on-disk checkpoint.
    if (save)
    {
        if (!CaptureSandbox3DCheckpoint())
            return;
        sandbox.checkpoint_status = "SAVED IN SESSION ONLY";
    }
    else if (sandbox.saved_checkpoint &&
             sandbox.checkpoint_owner == SandboxCheckpointOwner{active_profile_id_, active_character_id_})
    {
        if (RestoreSandbox3DCheckpoint())
            sandbox.checkpoint_status = "SESSION CHECKPOINT LOADED";
        return;
    }

    const auto owner = CurrentCheckpointOwner();
    const auto index = content::FindRetailLevelIndex(sandbox.active_level_code);
    if (!owner || !index || !sandbox.checkpoint_scene)
        return;
    const auto current = save ? *sandbox.saved_checkpoint : SnapshotCheckpoint(sandbox);
    const SandboxCheckpointContext context{
        .level = content::RetailLevelCodeAt(*index),
        .owner = *owner,
        .scene = *sandbox.checkpoint_scene,
        .live = current,
        .graph = *sandbox.mission_graph,
        .cover = sandbox.cover_segments,
        .alternate_start = sandbox.alternate_start,
    };
    auto& database = native_persistence_->database();
    if (save)
    {
        if (WriteSandboxCheckpoint(database, context))
            sandbox.checkpoint_status = "PC CHECKPOINT SAVED";
        return;
    }
    const auto disk = ReadSandboxCheckpoint(database, context);
    if (!disk)
    {
        if (disk.error() == SandboxCheckpointError::Incompatible)
            sandbox.checkpoint_status = "CHECKPOINT INCOMPATIBLE";
        return;
    }
    if (!*disk)
    {
        sandbox.checkpoint_status = "NO PC CHECKPOINT";
        return;
    }
    if (!ApplySandboxCheckpoint(sandbox, **disk))
        return;
    sandbox.saved_checkpoint = **disk;
    sandbox.checkpoint_owner = *owner;
    sandbox.checkpoint_status = "PC CHECKPOINT LOADED";
}

SandboxCheckpoint OmegaApp::SnapshotCheckpoint(const Sandbox3DState& sandbox)
{
    SandboxCheckpoint chk;
    chk.mission_checkpoint = sandbox.mission_graph->CaptureCheckpoint();
    chk.camera_mode = sandbox.camera_mode;
    chk.free_fly_pose = sandbox.free_fly_pose;
    chk.player_yaw = sandbox.player_yaw;
    chk.follow_pitch_offset = sandbox.follow_pitch_offset;
    chk.player_crouching = sandbox.player_crouching;
    chk.player_sprinting = sandbox.player_sprinting;
    chk.player_aiming = sandbox.player_aiming;
    chk.camera_stance_height_offset = sandbox.camera_stance_height_offset;
    chk.camera_sprint_distance_offset = sandbox.camera_sprint_distance_offset;
    chk.camera_air_height_offset = sandbox.camera_air_height_offset;
    chk.camera_aim_blend = sandbox.camera_aim_blend;
    chk.player_anim_time = sandbox.player_anim_time;
    chk.player_walk_blend = sandbox.player_walk_blend;
    chk.player_crouch_blend = sandbox.player_crouch_blend;
    chk.player_aim_blend = sandbox.player_aim_blend;
    chk.player_state = sandbox.player_state;
    chk.player_health = sandbox.player_health;
    chk.player_weapon = sandbox.player_weapon;
    chk.loadout = sandbox.loadout;
    chk.player_in_cover = sandbox.player_in_cover;
    chk.active_cover_segment_index = sandbox.active_cover_segment_index;
    chk.active_cover_height = sandbox.active_cover_height;
    chk.triggers = sandbox.triggers;
    chk.trigger_count = sandbox.trigger_count;
    chk.npcs = sandbox.npcs;
    chk.npc_count = sandbox.npc_count;
    return chk;
}

std::expected<void, std::string> OmegaApp::CaptureSandbox3DCheckpoint()
{
    if (!sandbox_3d_active())
        return std::unexpected(std::string{"3D sandbox is not active"});
    Sandbox3DState& sandbox = *diagnostic_scene_presentation_->sandbox;
    if (!sandbox.mission_graph)
        return std::unexpected(std::string{"3D sandbox mission graph is unavailable"});
    sandbox.saved_checkpoint = SnapshotCheckpoint(sandbox);
    sandbox.checkpoint_owner = SandboxCheckpointOwner{active_profile_id_, active_character_id_};
    ++sandbox.checkpoint_capture_count;
    static_cast<void>(QueueCoopEventIfInMatch(sandbox,
        multiplayer::CoopGameplayEvent{
            .kind = multiplayer::CoopEventKind::CheckpointSynced,
            .mask = sandbox.mission_graph->CheckpointMask(),
        }));
    PushAccessibilityCaption(runtime::SubtitlePriority::Action,
        "SYSTEM", "CHECKPOINT SAVED");
    return RefreshSandbox3DDrawList();
}

std::expected<void, std::string> OmegaApp::RestoreSandbox3DCheckpoint()
{
    if (!sandbox_3d_active())
        return std::unexpected(std::string{"3D sandbox is not active"});
    Sandbox3DState& sandbox = *diagnostic_scene_presentation_->sandbox;
    if (!sandbox.mission_graph)
        return std::unexpected(std::string{"3D sandbox mission graph is unavailable"});
    if (!sandbox.saved_checkpoint)
        return std::unexpected(std::string{"no 3D sandbox checkpoint has been captured"});
    if (sandbox.checkpoint_owner &&
        *sandbox.checkpoint_owner != SandboxCheckpointOwner{active_profile_id_, active_character_id_})
        return std::unexpected(std::string{"3D sandbox checkpoint belongs to another session"});
    auto applied = ApplySandboxCheckpoint(sandbox, *sandbox.saved_checkpoint);
    if (applied)
    {
        PushAccessibilityCaption(runtime::SubtitlePriority::Action,
            "SYSTEM", "CHECKPOINT LOADED");
    }
    return applied;
}

std::expected<void, std::string> OmegaApp::ApplySandboxCheckpoint(
    Sandbox3DState& sandbox, const SandboxCheckpoint& chk)
{
    const bool switching_start = chk.restored_scene && chk.restored_scene != sandbox.checkpoint_scene;
    if (switching_start && (!sandbox.checkpoint_scene || !sandbox.alternate_start ||
            sandbox.alternate_start->scene != *chk.restored_scene ||
            sandbox.trigger_count != 1U || chk.trigger_count != 1U))
        return std::unexpected("3D sandbox checkpoint does not belong to this start");

    // Validate and restore MissionGraphRuntime transactionally BEFORE mutating
    // any live sandbox entity state.
    auto restored = sandbox.mission_graph->RestoreCheckpoint(chk.mission_checkpoint);
    if (!restored)
    {
        return std::unexpected(
            "3D sandbox checkpoint restore rejected [" +
            std::string(gameplay::MissionGraphErrorCodeName(restored.error().code)) +
            "]: " + std::string(restored.error().message));
    }

    sandbox.pending_presses = {};
    sandbox.camera_mode = chk.camera_mode;
    sandbox.free_fly_pose = chk.free_fly_pose;
    sandbox.player_yaw = chk.player_yaw;
    sandbox.player_crouching = chk.player_crouching;
    sandbox.player_sprinting = chk.player_sprinting;
    sandbox.player_aiming = chk.player_aiming;
    sandbox.camera_stance_height_offset = std::clamp(
        SanitizeFiniteOrZero(chk.camera_stance_height_offset), -1.0F, 0.5F);
    sandbox.camera_sprint_distance_offset = std::clamp(
        SanitizeFiniteOrZero(chk.camera_sprint_distance_offset), 0.0F, 3.0F);
    sandbox.camera_air_height_offset = std::clamp(
        SanitizeFiniteOrZero(chk.camera_air_height_offset), -1.0F, 1.0F);
    sandbox.camera_aim_blend = std::clamp(
        SanitizeFiniteOrZero(chk.camera_aim_blend), 0.0F, 1.0F);
    const auto [restore_pitch_min, restore_pitch_max] =
        SandboxFollowPitchOffsetBounds(
            EffectiveSandboxFollowDistance(sandbox),
            EffectiveSandboxFollowHeight(sandbox));
    sandbox.follow_pitch_offset = std::clamp(
        SanitizeFiniteOrZero(chk.follow_pitch_offset),
        restore_pitch_min, restore_pitch_max);
    sandbox.smoothed_mouse_dx = 0.0F;
    sandbox.smoothed_mouse_dy = 0.0F;
    sandbox.footstep_distance_accum = 0.0F;
    sandbox.player_anim_time = chk.player_anim_time;
    sandbox.player_walk_blend = chk.player_walk_blend;
    sandbox.player_crouch_blend = chk.player_crouch_blend;
    sandbox.player_aim_blend = chk.player_aim_blend;
    sandbox.player_state = chk.player_state;
    sandbox.player_health = chk.player_health;
    sandbox.player_weapon = chk.player_weapon;
    sandbox.loadout = chk.loadout;
    sandbox.player_in_cover = chk.player_in_cover;
    sandbox.active_cover_segment_index = chk.active_cover_segment_index;
    sandbox.active_cover_height = chk.active_cover_height;
    if (switching_start)
    {
        // Keep the other exact start available when switching PC profiles.
        sandbox.alternate_start = SandboxStartLayout{*sandbox.checkpoint_scene, sandbox.triggers[0]};
        sandbox.checkpoint_scene = chk.restored_scene;
    }
    sandbox.triggers = chk.triggers;
    sandbox.trigger_count = chk.trigger_count;
    sandbox.npcs = chk.npcs;
    sandbox.npc_count = chk.npc_count;
    if (sandbox.audio_mixer)
        sandbox.audio_mixer->StopAll();
    if (sandbox.realtime_audio_stream)
        static_cast<void>(sandbox.realtime_audio_stream->TryEnqueueStopAll());
    sandbox.projectiles.Clear();
    sandbox.tracked_projectile_count = 0U;
    sandbox.tracer_count = 0U;
    sandbox.last_published_objective_mask = sandbox.mission_graph->CheckpointMask();
    sandbox.player_skin_dirty = true;
    sandbox.npc_skin_dirty = true;
    ++sandbox.checkpoint_restore_count;
    return RefreshSandbox3DDrawList();
}

std::expected<runtime::CookedGenerationId, std::string>
OmegaApp::ReloadCookedSandboxPackage()
{
    if (!sandbox_3d_active() || host_ == nullptr)
        return std::unexpected(std::string{"3D sandbox is not active"});
    if (!cooked_sandbox_path_.has_value())
    {
        return std::unexpected(
            std::string{"3D sandbox has no cooked package path to reload"});
    }

    if (!cooked_asset_cache_)
    {
        auto created_cache = runtime::CookedAssetCache::Create();
        if (!created_cache)
        {
            return std::unexpected(
                "3D sandbox cooked asset cache init failed: " +
                std::string(created_cache.error().message));
        }
        cooked_asset_cache_.emplace(std::move(*created_cache));
    }

    // Retire prior inactive generations before publishing so repeated F5
    // hot-reloads never hit maximum_generations.
    static_cast<void>(cooked_asset_cache_->RetireOldGenerations());

    // Single-read transactional staging: read and verify OOCOOK01 ONCE, extract
    // CookedSandboxScene from that exact in-memory package, and build the full
    // candidate GPU presentation BEFORE publishing into CookedAssetCache.
    auto staged = runtime::LoadCookedSandboxSceneAndStagePackageFromFile(
        *cooked_sandbox_path_, cooked_asset_cache_->config().container_limits);
    if (!staged)
    {
        return std::unexpected(
            "3D sandbox cooked package reload failed: " + staged.error());
    }

    auto loaded_assets = BuildLoadedLevelSandboxAssets(
        nullptr, &staged->scene, log_.get(), &staged->package);
    auto candidate = BuildSandbox3DScenePresentation(
        *host_, nullptr, &staged->scene, log_.get(), loaded_assets.get(), false,
        accessibility_settings_);
    if (!candidate)
    {
        return std::unexpected(std::move(candidate.error()));
    }

    auto published = cooked_asset_cache_->PublishPackage(std::move(staged->package));
    if (!published)
    {
        ReleaseDiagnosticScenePresentation(*candidate);
        return std::unexpected(
            "3D sandbox cooked package reload [" +
            std::string(runtime::CookedCacheErrorCodeName(published.error().code)) +
            "]: " + std::string(published.error().message));
    }

    const std::uint32_t prior_reload_count =
        diagnostic_scene_presentation_->sandbox->cooked_reload_count;
    const std::uint32_t prior_campaign_saves =
        diagnostic_scene_presentation_->sandbox->campaign_progress_saves;
    (*candidate)->sandbox->cooked_cache_generation = *published;
    (*candidate)->sandbox->cooked_reload_count = prior_reload_count + 1U;
    (*candidate)->sandbox->campaign_progress_saves = prior_campaign_saves;
    ApplyCookedSandboxAnimationClips(*(*candidate)->sandbox);

    std::unique_ptr<DiagnosticScenePresentation> prior_presentation =
        std::move(diagnostic_scene_presentation_);
    diagnostic_scene_presentation_ = std::move(*candidate);
    ReleaseDiagnosticScenePresentation(prior_presentation);
    if (sdl_input_ != nullptr && diagnostic_scene_presentation_->sandbox)
    {
        diagnostic_scene_presentation_->sandbox->input_profile =
            sdl_input_->BindingProfile();
        diagnostic_scene_presentation_->sandbox->input_profile_conflict_free =
            runtime::DetectConflicts(
                diagnostic_scene_presentation_->sandbox->input_profile)
                .empty();
    }
    AttachSandbox3DRealtimeAudio();
    StartSandbox3DMultiplayerSession();
    if ((diagnostic_scene_presentation_->sandbox->mp_session &&
            diagnostic_scene_presentation_->sandbox->mp_session->IsRunning()) ||
        diagnostic_scene_presentation_->sandbox->player_skin_dirty ||
        diagnostic_scene_presentation_->sandbox->npc_skin_dirty)
    {
        static_cast<void>(RefreshSandbox3DDrawList());
    }
    static_cast<void>(cooked_asset_cache_->RetireOldGenerations());

    if (log_ != nullptr)
    {
        log_->Info("sandbox_3d",
            "reloaded cooked sandbox package: generation=" +
                std::to_string(*published) +
                " env_meshes=" +
                std::to_string(
                    diagnostic_scene_presentation_->sandbox->environment_mesh_count) +
                " collision_tris=" +
                std::to_string(
                    diagnostic_scene_presentation_->sandbox->collision_triangles.size()));
    }
    return *published;
}

std::expected<std::string, std::string> OmegaApp::SwitchSandbox3DLevel(
    const std::string_view level_code)
{
    return SwitchSandboxLevel(level_code, false);
}

std::expected<std::string, std::string> OmegaApp::SwitchSandboxLevel(
    const std::string_view level_code, const bool require_mounted_view)
{
    if (!sandbox_3d_active() || host_ == nullptr)
        return std::unexpected(std::string{"3D sandbox is not active"});
    if (cooked_sandbox_path_.has_value() ||
        diagnostic_scene_presentation_->sandbox->uses_cooked_package_geometry)
    {
        return std::unexpected(
            std::string{"3D sandbox level switching is unavailable in cooked-package mode"});
    }
    if (!content_ || !content_->game_data.has_value())
    {
        return std::unexpected(
            std::string{"3D sandbox level switching requires mounted game data"});
    }
    if (level_code.empty())
    {
        return std::unexpected(
            std::string{"3D sandbox level code must not be empty"});
    }

    // Copy the requested code upfront so callers passing a view into the live
    // Sandbox3DState can never alias memory swapped later.
    const std::string requested_code(level_code);

    // Stage 1: Load and decode ALL CPU-side level data before touching live
    // content_, assets_, or GPU residency.
    auto manifest = content_->game_data->LoadLevelManifest(requested_code);
    if (!manifest)
    {
        return std::unexpected(
            "3D sandbox level switch manifest failed: " + manifest.error().message);
    }
    auto level_content = content_->game_data->LoadLevelContent(*manifest);
    if (!level_content)
    {
        return std::unexpected(
            "3D sandbox level switch content failed: " + level_content.error().message);
    }
    auto tex_store = content::LevelTextureStore::Open(*content_->game_data, *manifest);
    if (!tex_store)
    {
        return std::unexpected(
            "3D sandbox level switch texture store failed: " + tex_store.error().message);
    }
    auto loaded_assets = BuildLoadedLevelSandboxAssetsFromParts(
        &*content_->game_data, &*manifest, &*tex_store, nullptr, log_.get(),
        nullptr, &*level_content, !mp_host_port_ && !mp_join_target_);

    // Pre-resolve level catalog, normalized code, return copy, and fallback
    // debug image BEFORE Stage 2 GPU upload so Stage 4 commit is strictly
    // noexcept / allocation-free and cannot throw after mutating assets_/content_.
    const std::string_view resolved_view = ExtractLevelCodeFromDataHogPath(
        manifest->data_hog_source.game_path);
    std::string resolved_code =
        !resolved_view.empty() ? std::string(resolved_view) : requested_code;
    std::string return_code = resolved_code;
    std::optional<runtime::DebugImage> fallback_debug_image;
    if (!content_->debug_image.has_value())
        fallback_debug_image = BuildProjectFrontEndDiagnosticPlayImage();
    std::vector<std::string> fallback_available_codes;
    if (diagnostic_scene_presentation_->sandbox->available_level_codes.empty())
    {
        try
        {
            fallback_available_codes =
                CollectAvailableSandboxLevelCodes(*content_->game_data);
        }
        catch (const std::bad_alloc&)
        {
            fallback_available_codes.clear();
        }
    }

    // Stage 2: Build and upload the complete candidate GPU presentation
    // transactionally while the active level remains live. Any upload failure
    // rolls back every candidate GPU handle with zero leaks.
    auto candidate = BuildSandbox3DScenePresentation(
        *host_, &level_content->spatial, nullptr, log_.get(), loaded_assets.get(),
        !mp_host_port_ && !mp_join_target_, accessibility_settings_);
    if (!candidate)
    {
        return std::unexpected(
            "3D sandbox level switch presentation failed: " + candidate.error());
    }

    // A saved view or agent reset requires the requested mounted geometry.
    // Reject it before replacing any part of the current presentation.
    if (require_mounted_view && (!(*candidate)->sandbox ||
            !(*candidate)->sandbox->uses_loaded_level_geometry ||
            (*candidate)->sandbox->uses_cooked_package_geometry ||
            !AsciiEqualIgnoreCase(requested_code, resolved_code)))
    {
        ReleaseDiagnosticScenePresentation(*candidate);
        return std::unexpected(std::string{"saved view requires the selected mounted level"});
    }

    // Stage 3: Wait for idle workers, replace content_->level_texture_store at
    // its stable address, and recreate AssetService pointing into *content_ with
    // full rollback if AssetService::Create fails.
    if (jobs_ != nullptr)
        jobs_->WaitForIdle();

    std::optional<content::LevelTextureStore> prior_tex_store;
    const bool had_assets = (assets_ != nullptr);
    assets_.reset();
    if (content_->level_texture_store.has_value())
        prior_tex_store.emplace(std::move(*content_->level_texture_store));
    content_->level_texture_store.emplace(std::move(*tex_store));

    std::unique_ptr<runtime::AssetService> next_assets;
    if (jobs_ != nullptr)
    {
        auto created_assets = runtime::AssetService::Create(
            *jobs_, *content_->game_data, *content_->level_texture_store);
        if (!created_assets)
        {
            content_->level_texture_store.reset();
            if (prior_tex_store.has_value())
            {
                content_->level_texture_store.emplace(std::move(*prior_tex_store));
                if (had_assets)
                {
                    if (auto restored_assets = runtime::AssetService::Create(
                            *jobs_, *content_->game_data,
                            *content_->level_texture_store))
                    {
                        assets_ = std::move(*restored_assets);
                    }
                }
            }
            ReleaseDiagnosticScenePresentation(*candidate);
            return std::unexpected(
                "3D sandbox level switch asset service failed: " +
                std::string(runtime::AssetServiceErrorCodeName(
                    created_assets.error().code)));
        }
        next_assets = std::move(*created_assets);
    }

    // Stage 4: Commit ownership atomically and release the prior presentation
    // cleanly (detaching old real-time audio, releasing OS mouse capture, and
    // freeing every prior GPU mesh and texture with zero leaks).
    assets_ = std::move(next_assets);
    content_->level_manifest.emplace(std::move(*manifest));
    content_->level_content.emplace(std::move(*level_content));
    if (!content_->debug_image.has_value() && fallback_debug_image.has_value())
        content_->debug_image.emplace(std::move(*fallback_debug_image));
    content_stage_ = runtime::ContentStartupStage::LevelContent;

    Sandbox3DState& prior_sandbox = *diagnostic_scene_presentation_->sandbox;
    const std::uint32_t prior_switch_count = prior_sandbox.level_switch_count;
    const std::uint32_t prior_campaign_saves = prior_sandbox.campaign_progress_saves;
    const bool retain_catalog = !prior_sandbox.available_level_codes.empty();
    std::vector<std::string> available_codes =
        retain_catalog
            ? std::move(prior_sandbox.available_level_codes)
            : std::move(fallback_available_codes);
    const std::uint32_t resolved_index =
        FindSandboxLevelCodeIndex(available_codes, resolved_code);

    if ((*candidate)->sandbox)
    {
        Sandbox3DState& next_sb = *(*candidate)->sandbox;
        next_sb.active_level_code = std::move(resolved_code);
        next_sb.available_level_codes = std::move(available_codes);
        next_sb.active_level_index = resolved_index;
        if (retain_catalog)
            next_sb.level_model_counts = prior_sandbox.level_model_counts;
        next_sb.level_switch_count = prior_switch_count + 1U;
        next_sb.campaign_progress_saves = prior_campaign_saves;
        if (next_sb.HasMountedGeometry())
        {
            // A newly built level already seeds its free pose from its own spawn.
            next_sb.view_mode = prior_sandbox.view_mode;
            next_sb.level_details_open =
                prior_sandbox.level_details_open && !prior_sandbox.level_browser_open;
            // The level switch retains the same immutable data mount.
            next_sb.common_models_selected = prior_sandbox.common_models_selected;
            next_sb.common_inventory_attempted = prior_sandbox.common_inventory_attempted;
            next_sb.common_inventory = prior_sandbox.common_inventory;
            next_sb.inspection_pose = next_sb.free_fly_pose;
        }
    }

    std::unique_ptr<DiagnosticScenePresentation> prior_presentation =
        std::move(diagnostic_scene_presentation_);
    diagnostic_scene_presentation_ = std::move(*candidate);
    ReleaseDiagnosticScenePresentation(prior_presentation);
    if (diagnostic_scene_presentation_->sandbox)
    {
        SyncBriefingRoomSelectionToLevelCode(
            diagnostic_scene_presentation_->sandbox->active_level_code);
    }

    if (sdl_input_ != nullptr && diagnostic_scene_presentation_->sandbox)
    {
        diagnostic_scene_presentation_->sandbox->input_profile =
            sdl_input_->BindingProfile();
        diagnostic_scene_presentation_->sandbox->input_profile_conflict_free =
            runtime::DetectConflicts(
                diagnostic_scene_presentation_->sandbox->input_profile)
                .empty();
    }
    AttachSandbox3DRealtimeAudio();
    StartSandbox3DMultiplayerSession();
    static_cast<void>(RefreshSandbox3DDrawList());

    if (log_ != nullptr && diagnostic_scene_presentation_->sandbox)
    {
        const Sandbox3DState& sb = *diagnostic_scene_presentation_->sandbox;
        log_->Info("sandbox_3d",
            "switched live level -> " + sb.active_level_code +
                " (level " + std::to_string(sb.active_level_index + 1U) + "/" +
                std::to_string(
                    std::max<std::size_t>(1U, sb.available_level_codes.size())) +
                ", env_meshes=" + std::to_string(sb.environment_mesh_count) +
                ", npcs=" + std::to_string(sb.npc_count) +
                ", active_pop_npcs=" + std::to_string(sb.active_pop_npc_count) + ")");
    }
    return return_code;
}

std::expected<std::string, std::string> OmegaApp::CycleSandbox3DLevel(
    const int step_delta)
{
    if (!sandbox_3d_active() || host_ == nullptr)
        return std::unexpected(std::string{"3D sandbox is not active"});
    if (cooked_sandbox_path_.has_value() ||
        diagnostic_scene_presentation_->sandbox->uses_cooked_package_geometry)
    {
        return std::unexpected(
            std::string{"3D sandbox level cycling is unavailable in cooked-package mode"});
    }
    const Sandbox3DState& sandbox = *diagnostic_scene_presentation_->sandbox;
    if (sandbox.available_level_codes.size() < 2U)
    {
        return std::unexpected(
            std::string{"3D sandbox level cycling requires at least 2 complete levels"});
    }
    if (step_delta == 0)
        return sandbox.active_level_code;

    const std::int64_t count =
        static_cast<std::int64_t>(sandbox.available_level_codes.size());
    const std::int64_t active =
        static_cast<std::int64_t>(
            sandbox.active_level_index %
            static_cast<std::uint32_t>(sandbox.available_level_codes.size()));
    const std::int64_t delta = static_cast<std::int64_t>(step_delta) % count;
    const std::int64_t wrapped = ((active + delta) % count + count) % count;
    const std::string target_code =
        sandbox.available_level_codes[static_cast<std::size_t>(wrapped)];
    return SwitchSandbox3DLevel(target_code);
}

bool OmegaApp::input_profile_loaded_from_file() const noexcept
{
    return input_profile_loaded_from_file_;
}

runtime::InputBindingProfile OmegaApp::active_input_binding_profile() const noexcept
{
    return sdl_input_ != nullptr ? sdl_input_->BindingProfile()
                                 : runtime::DefaultInputBindingProfile();
}

bool OmegaApp::QueueCoopEventIfInMatch(
    Sandbox3DState& sandbox, multiplayer::CoopGameplayEvent ev) noexcept
{
    if (!sandbox.mp_session || !sandbox.mp_session->IsRunning() ||
        sandbox.mp_session->ViewModel().state != multiplayer::MpSessionState::InMatch)
    {
        return false;
    }
    const auto clamp_coord = [](const float v) noexcept -> float {
        return std::clamp(SanitizeFiniteOrZero(v),
            -multiplayer::kMpCoopMaxCoordinateAbs,
            multiplayer::kMpCoopMaxCoordinateAbs);
    };
    for (float& c : ev.vec_a)
        c = clamp_coord(c);
    for (float& c : ev.vec_b)
        c = clamp_coord(c);
    const float max_scalar_a =
        (ev.kind == multiplayer::CoopEventKind::ThrowableToss)
            ? multiplayer::kMpCoopMaxFuseSeconds
            : multiplayer::kMpCoopMaxDamageOrHp;
    ev.scalar_a = std::clamp(SanitizeFiniteOrZero(ev.scalar_a), 0.0F, max_scalar_a);
    ev.scalar_b = std::clamp(
        SanitizeFiniteOrZero(ev.scalar_b), 0.0F, multiplayer::kMpCoopMaxDamageOrHp);
    ev.tick = sandbox.mp_local_pose_tick;
    if (!sandbox.mp_session->QueueLocalCoopEvent(ev).has_value())
        return false;
    ++sandbox.mp_coop_events_sent;
    return true;
}

bool OmegaApp::QueueNonSandboxCoopEventIfInMatch(
    DiagnosticScenePresentation::NonSandboxTacticalRuntime& rt,
    multiplayer::CoopGameplayEvent ev) noexcept
{
    if (!rt.mp_session || !rt.mp_session->IsRunning() ||
        rt.mp_session->ViewModel().state != multiplayer::MpSessionState::InMatch)
    {
        return false;
    }
    const auto clamp_coord = [](const float v) noexcept -> float {
        return std::clamp(SanitizeFiniteOrZero(v),
            -multiplayer::kMpCoopMaxCoordinateAbs,
            multiplayer::kMpCoopMaxCoordinateAbs);
    };
    for (float& c : ev.vec_a)
        c = clamp_coord(c);
    for (float& c : ev.vec_b)
        c = clamp_coord(c);
    const float max_scalar_a =
        (ev.kind == multiplayer::CoopEventKind::ThrowableToss)
            ? multiplayer::kMpCoopMaxFuseSeconds
            : multiplayer::kMpCoopMaxDamageOrHp;
    ev.scalar_a = std::clamp(SanitizeFiniteOrZero(ev.scalar_a), 0.0F, max_scalar_a);
    ev.scalar_b = std::clamp(
        SanitizeFiniteOrZero(ev.scalar_b), 0.0F, multiplayer::kMpCoopMaxDamageOrHp);
    ev.tick = rt.mp_local_pose_tick;
    if (!rt.mp_session->QueueLocalCoopEvent(ev).has_value())
        return false;
    ++rt.mp_coop_events_sent;
    return true;
}

void OmegaApp::SetTelemetryHudEnabled(const bool enabled) noexcept
{
    if (telemetry_and_panel_state_ == nullptr ||
        telemetry_and_panel_state_->telemetry_hud_enabled == enabled)
    {
        return;
    }
    telemetry_and_panel_state_->telemetry_hud_enabled = enabled;
    if (sandbox_3d_active())
    {
        try
        {
            static_cast<void>(RefreshSandbox3DDrawList());
        }
        catch (...)
        {
        }
    }
    else if (canonical_level_viewer_active())
    {
        RefreshCanonicalLevelViewerHud();
    }
}

bool OmegaApp::ToggleTelemetryHud() noexcept
{
    if (telemetry_and_panel_state_ == nullptr)
        return false;
    SetTelemetryHudEnabled(!telemetry_and_panel_state_->telemetry_hud_enabled);
    return telemetry_and_panel_state_->telemetry_hud_enabled;
}

bool OmegaApp::telemetry_hud_enabled() const noexcept
{
    return telemetry_and_panel_state_ != nullptr &&
           telemetry_and_panel_state_->telemetry_hud_enabled;
}

runtime::FrameTimeSnapshot OmegaApp::frame_time_snapshot() const noexcept
{
    return telemetry_and_panel_state_ != nullptr
        ? telemetry_and_panel_state_->frame_time_tracker.Snapshot()
        : runtime::FrameTimeSnapshot{};
}

const BriefingRoomSession& OmegaApp::briefing_room_session() const noexcept
{
    if (telemetry_and_panel_state_ == nullptr)
    {
        static const BriefingRoomSession kMovedFromFallback{};
        return kMovedFromFallback;
    }
    return telemetry_and_panel_state_->briefing_room_session;
}

const InteractiveControlsEditor& OmegaApp::controls_editor() const noexcept
{
    if (telemetry_and_panel_state_ == nullptr)
    {
        static const InteractiveControlsEditor kMovedFromFallback{};
        return kMovedFromFallback;
    }
    return telemetry_and_panel_state_->controls_editor;
}

void OmegaApp::SelectNextBriefingScene() noexcept
{
    if (telemetry_and_panel_state_ != nullptr)
        telemetry_and_panel_state_->briefing_room_session.SelectNextScene();
}

void OmegaApp::SelectPreviousBriefingScene() noexcept
{
    if (telemetry_and_panel_state_ != nullptr)
        telemetry_and_panel_state_->briefing_room_session.SelectPreviousScene();
}

std::expected<std::string, std::string> OmegaApp::DeploySelectedBriefingLevel()
{
    return DeployBriefingTarget(false);
}

std::expected<std::string, std::string> OmegaApp::DeployBriefingTarget(
    const bool require_mounted_view)
{
    const bool is_sandbox = sandbox_3d_active();
    const bool is_textured = textured_level_scene_active() &&
                             diagnostic_scene_presentation_->tactical_runtime != nullptr;
    if ((!is_sandbox && !is_textured) || host_ == nullptr)
    {
        return std::unexpected(
            std::string{"briefing level deploy requires active 3D sandbox or textured level scene"});
    }
    if (telemetry_and_panel_state_ == nullptr)
    {
        return std::unexpected(
            std::string{"briefing room session is unavailable"});
    }
    const BriefingRoomSession& session =
        telemetry_and_panel_state_->briefing_room_session;
    const BriefingSceneEntry* const selected = session.selected_scene();
    if (selected == nullptr)
    {
        return std::unexpected(
            std::string{"no briefing scene is currently selected"});
    }
    if (!session.CanDeploySelectedScene())
    {
        return std::unexpected(
            std::string{"selected briefing scene is locked"});
    }
    if (!is_sandbox)
    {
        const auto& rt = *diagnostic_scene_presentation_->tactical_runtime;
        if (rt.available_level_codes.empty())
        {
            return std::unexpected(
                std::string{"no mounted levels are available for briefing deploy"});
        }
        std::string matched_level_code;
        for (const std::string& code : rt.available_level_codes)
        {
            if (AsciiEqualIgnoreCase(code, selected->scene_id))
            {
                matched_level_code = code;
                break;
            }
        }
        if (matched_level_code.empty())
        {
            return std::unexpected(
                std::string{"selected briefing scene does not match any mounted level"});
        }
        if (AsciiEqualIgnoreCase(matched_level_code, rt.active_level_code))
            return rt.active_level_code;
        return SwitchNonSandboxTexturedLevel(matched_level_code);
    }
    const Sandbox3DState& sandbox = *diagnostic_scene_presentation_->sandbox;
    if (cooked_sandbox_path_.has_value() || sandbox.uses_cooked_package_geometry)
    {
        return std::unexpected(
            std::string{"briefing level deploy is unavailable in cooked-package mode"});
    }
    if (sandbox.available_level_codes.empty())
    {
        return std::unexpected(
            std::string{"no mounted levels are available for briefing deploy"});
    }
    std::string matched_level_code;
    for (const std::string& code : sandbox.available_level_codes)
    {
        if (AsciiEqualIgnoreCase(code, selected->scene_id))
        {
            matched_level_code = code;
            break;
        }
    }
    if (matched_level_code.empty())
    {
        return std::unexpected(
            std::string{"selected briefing scene does not match any mounted level"});
    }
    if (AsciiEqualIgnoreCase(matched_level_code, sandbox.active_level_code))
        return sandbox.active_level_code;
    return SwitchSandboxLevel(matched_level_code, require_mounted_view);
}

void OmegaApp::SyncBriefingRoomSelectionToLevelCode(
    const std::string_view level_code) noexcept
{
    if (telemetry_and_panel_state_ == nullptr || level_code.empty())
        return;
    BriefingRoomSession& session =
        telemetry_and_panel_state_->briefing_room_session;
    const auto& scenes = session.scenes();
    for (std::size_t i = 0U; i < scenes.size(); ++i)
    {
        if (AsciiEqualIgnoreCase(scenes[i].scene_id, level_code))
        {
            static_cast<void>(session.SelectScene(i));
            return;
        }
    }
}

namespace
{
// Stable native diagnostic progress slots. These identifiers do not describe
// the reference title's mission ordering or save format. Keep the lower half
// available for project scenes, including the standalone sandbox at slot zero.
constexpr std::uint16_t kMountedDiagnosticSlotBase = 32U;
static_assert(kMountedDiagnosticSlotBase + content::kRetailLevelCount <=
              profiles::kCampaignProgressMaxMissions);

[[nodiscard]] std::optional<std::uint16_t> MountedDiagnosticSlot(
    const std::string_view level_code) noexcept
{
    const auto index = content::FindRetailLevelIndex(level_code);
    if (!index)
        return std::nullopt;
    return static_cast<std::uint16_t>(kMountedDiagnosticSlotBase + *index);
}
} // namespace

void OmegaApp::SyncBriefingRoomToMountedLevels(
    const std::span<const std::string> level_codes,
    const std::string_view active_level_code) noexcept
{
    if (telemetry_and_panel_state_ == nullptr || level_codes.empty())
        return;
    try
    {
        std::vector<BriefingSceneEntry> mounted_scenes =
            BuildMountedLevelBriefingScenes(level_codes);
        if (mounted_scenes.empty())
            return;
        for (auto& scene : mounted_scenes)
        {
            if (const auto slot = MountedDiagnosticSlot(scene.scene_id))
                scene.mission_slot = *slot;
        }
        if (telemetry_and_panel_state_->briefing_room_session
                .SetScenes(std::move(mounted_scenes))
                .has_value())
        {
            SyncBriefingRoomSelectionToLevelCode(active_level_code);
        }
    }
    catch (...)
    {
        // Fail-soft: preserve prior briefing scenes on allocation failure.
    }
}

std::expected<void, std::string> OmegaApp::CompleteCurrentNonSandboxMission(
    const std::uint32_t checkpoint_mask)
{
    if (!textured_level_scene_active() ||
        diagnostic_scene_presentation_->tactical_runtime == nullptr)
    {
        return std::unexpected(
            std::string{"non-sandbox mission completion requires an active textured level scene"});
    }
    if (native_persistence_ == nullptr || !ActiveProfileIsConfirmed() ||
        !ActiveCharacterIsConfirmed() || !active_profile_id_.has_value() ||
        !active_character_id_.has_value())
    {
        return std::unexpected(
            std::string{"campaign persistence requires an active confirmed profile and character"});
    }
    const persistence::SaveDatabaseConfig* const db_config =
        native_persistence_->database().config();
    if (db_config == nullptr ||
        db_config->limits.max_key_bytes < profiles::kCampaignProgressKeyBytes)
    {
        return std::unexpected(
            std::string{"campaign persistence database key limit is too small"});
    }

    auto& rt = *diagnostic_scene_presentation_->tactical_runtime;
    std::uint16_t mission_slot = 0U;
    bool resolved_slot = false;
    if (telemetry_and_panel_state_ != nullptr && !rt.active_level_code.empty())
    {
        for (const BriefingSceneEntry& scene :
             telemetry_and_panel_state_->briefing_room_session.scenes())
        {
            if (AsciiEqualIgnoreCase(scene.scene_id, rt.active_level_code))
            {
                mission_slot = scene.mission_slot;
                resolved_slot = true;
                break;
            }
        }
    }
    if (!resolved_slot && !rt.active_level_code.empty())
    {
        if (const auto mounted_slot = MountedDiagnosticSlot(rt.active_level_code))
        {
            mission_slot = *mounted_slot;
            resolved_slot = true;
        }
    }
    if (!resolved_slot)
    {
        return std::unexpected(
            std::string{"active mounted level has no campaign mission slot"});
    }

    std::uint64_t timestamp_ms = 1U;
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch())
                            .count();
    if (now_ms > 0)
        timestamp_ms = static_cast<std::uint64_t>(now_ms);

    profiles::CampaignProgressStore store(native_persistence_->database());
    auto recorded = rt.session.RecordMissionCompletion(
        store, *active_profile_id_, *active_character_id_,
        mission_slot, checkpoint_mask, timestamp_ms);
    if (!recorded)
        return std::unexpected(std::move(recorded.error()));

    ++rt.campaign_progress_saves;
    TryRefreshBriefingRoomFromPersistence();
    return {};
}

std::expected<void, std::string> OmegaApp::CaptureNonSandboxCheckpoint()
{
    if (!textured_level_scene_active() ||
        diagnostic_scene_presentation_->tactical_runtime == nullptr ||
        diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
    {
        return std::unexpected(
            std::string{"non-sandbox checkpoint requires an active textured level scene"});
    }
    auto& rt = *diagnostic_scene_presentation_->tactical_runtime;
    rt.session_checkpoint = rt.mission_world->CaptureCheckpoint(rt.session);
    ++rt.checkpoint_captures;
    static_cast<void>(QueueNonSandboxCoopEventIfInMatch(rt,
        multiplayer::CoopGameplayEvent{
            .kind = multiplayer::CoopEventKind::CheckpointSynced,
            .mask = rt.mission_world->active_checkpoint_mask(),
        }));
    PushAccessibilityCaption(runtime::SubtitlePriority::Action,
        "SYSTEM", "CHECKPOINT SAVED");
    return {};
}

std::expected<void, std::string> OmegaApp::RestoreNonSandboxCheckpoint()
{
    if (!textured_level_scene_active() ||
        diagnostic_scene_presentation_->tactical_runtime == nullptr ||
        diagnostic_scene_presentation_->tactical_runtime->mission_world == nullptr)
    {
        return std::unexpected(
            std::string{"non-sandbox checkpoint restore requires an active textured level scene"});
    }
    auto& rt = *diagnostic_scene_presentation_->tactical_runtime;
    if (!rt.session_checkpoint.has_value())
    {
        return std::unexpected(
            std::string{"no non-sandbox checkpoint has been captured"});
    }
    if (!rt.mission_world->RestoreCheckpoint(rt.session, *rt.session_checkpoint))
    {
        return std::unexpected(
            std::string{"non-sandbox checkpoint snapshot failed validation"});
    }
    ++rt.checkpoint_restores;
    PushAccessibilityCaption(runtime::SubtitlePriority::Action,
        "SYSTEM", "CHECKPOINT LOADED");
    return {};
}

void OmegaApp::HandleInspectionBookmark(Sandbox3DState& sb, const bool save) noexcept
{
    sb.bookmark_seconds = 2.0F;
    sb.bookmark_status = "VIEW UNAVAILABLE";
    const auto index = content::FindRetailLevelIndex(sb.active_level_code);
    if (!native_persistence_ || !index)
        return;
    const auto level = content::RetailLevelCodeAt(*index);
    auto& database = native_persistence_->database();
    if (save)
    {
        const auto result = WriteInspectionBookmark(database, level, sb.inspection_pose);
        sb.bookmark_status = result ? "VIEW SAVED" : "VIEW SAVE FAILED";
        return;
    }
    const auto saved = ReadInspectionBookmark(database, level);
    if (!saved)
        return;
    if (!*saved)
    {
        sb.bookmark_status = "NO VIEW";
        return;
    }
    sb.inspection_pose = **saved;
    sb.bookmark_status = "VIEW LOADED";
}

std::optional<runtime::FreeFlyPose> OmegaApp::ReadBrowserView(
    Sandbox3DState& sb, const std::size_t row) noexcept
{
    const auto& scenes = briefing_room_session().scenes();
    if (row >= sb.level_bookmarks.size() || row >= scenes.size())
        return std::nullopt;
    auto& status = sb.level_bookmarks[row];
    status = BrowserBookmark::Unavailable;
    const auto index = content::FindRetailLevelIndex(scenes[row].scene_id);
    if (!native_persistence_ || !index)
        return std::nullopt;
    const auto saved = ReadInspectionBookmark(
        native_persistence_->database(), content::RetailLevelCodeAt(*index));
    if (!saved)
        return std::nullopt;
    status = *saved ? BrowserBookmark::Saved : BrowserBookmark::None;
    return *saved;
}

bool OmegaApp::ShowLevelDetails(Sandbox3DState& sb)
{
    if (sb.details_texture.valid() && !sb.level_browser_dirty && !sb.audio_preview.dirty)
        return !sb.details_draw_list.empty();
    if (!host_ || !sb.HasMountedGeometry())
        return false;

    try
    {
        if (sb.level_browser_open)
        {
            std::vector<std::byte> pixels(kScreenshotRgba8ByteCount);
            RasterizeLevelBrowser(pixels, briefing_room_session(), sb.active_level_code,
                sb.level_deploy_failed, SandboxHudGlyph5x7,
                sdl_input_ && sdl_input_->GamepadEnabled(), sb.level_bookmarks,
                sb.level_view_requested);
            if (!PublishLevelPanel(sb, pixels))
                return false;
            sb.level_browser_dirty = false;
            return true;
        }
        // Inspect only on demand. A previous complete result can serve a
        // return visit to this level on the same mount.
        auto& attempted = sb.common_models_selected
            ? sb.common_inventory_attempted : sb.model_inventory_attempted;
        if (!attempted && content_ && content_->game_data)
        {
            attempted = true;
            if (sb.common_models_selected)
            {
                if (const auto result = content_->game_data->InspectCommonModels())
                    sb.common_inventory = *result;
            }
            else
                sb.model_inventory = sb.InspectLocalModels([&](const std::string_view code) {
                    return content_->game_data->InspectLevelModels(code);
                });
        }
        const auto models = sb.SelectedModels().value_or(content::MountedModelInventory{});
        const LevelDetailsData details{
            .level = sb.active_level_code,
            .visual = sb.uses_provisional_vum_visual_meshes,
            .drawn = sb.loaded_level_rendered_cell_count,
            .spatial = sb.loaded_level_cell_count,
            .shared = sb.loaded_level_shared_cell_count,
            .triangles = static_cast<std::uint32_t>(sb.collision_triangles.size()),
            .textures = sb.loaded_level_texture_count,
            .requested_textures = sb.requested_texture_count,
            .mip_levels = sb.mip_level_count,
            .omitted_mips = sb.mip_omitted_count,
            .fallback_meshes = sb.fallback_visual_mesh_count,
            .total_meshes = sb.provisional_visual_mesh_count,
            .audio_examined = sb.mounted_audio_examined,
            .audio_eligible = sb.mounted_audio_eligible,
            .audio_bound = sb.loaded_level_audio_clip_count,
            .preview_count = static_cast<std::uint32_t>(sb.audio_preview.count),
            .preview_selected = static_cast<std::uint32_t>(sb.audio_preview.selected),
            .preview_status = sb.realtime_audio_attached
                ? sb.audio_preview.status : LevelAudioStatus::Unavailable,
            .gamepad = sdl_input_ && sdl_input_->GamepadEnabled(),
            .audio_truncated = sb.mounted_audio_truncated,
            .audio_read_failed = sb.mounted_audio_read_failed,
            .models_available = sb.SelectedModels().has_value(),
            .models_truncated = models.truncated,
            .common_models = sb.common_models_selected,
            .skm = models.skm, .ska = models.ska, .skas = models.skas, .skl = models.skl,
            .model_failures = models.failed, .archive_failures = models.archive_failures,
            .archive_skipped = models.archive_skipped,
            .manifest_objectives = sb.uses_manifest_objectives,
            .high_contrast = accessibility_settings_.high_contrast_hud,
        };
        std::vector<std::byte> pixels(kScreenshotRgba8ByteCount);
        RasterizeLevelDetails(pixels, details, SandboxHudGlyph5x7);
        if (!PublishLevelPanel(sb, pixels))
            return false;
        sb.audio_preview.dirty = false;
        return true;
    }
    catch (const std::bad_alloc&)
    {
        return false;
    }
}

bool OmegaApp::PublishLevelPanel(Sandbox3DState& sb, const std::span<const std::byte> pixels)
{
    const runtime::Rgba8TextureUploadView upload{
        .width = kScreenshotWidth, .height = kScreenshotHeight, .pixels = pixels,
    };
    if (sb.details_texture.valid())
        return !sb.details_draw_list.empty() &&
            host_->UpdateRgba8Texture(sb.details_texture, upload).has_value();
    auto texture = host_->UploadRgba8Texture(upload);
    if (!texture)
        return false;
    sb.details_texture = *texture;
    constexpr auto edge = runtime::kNormalizedRenderExtent;
    const std::array commands{runtime::RenderTextureBlitCommand{
        .texture = *texture,
        .source = {0U, 0U, edge, edge},
        .destination = {0U, 0U, edge, edge},
        .fit_mode = runtime::RenderTextureFitMode::Contain,
        .filter_mode = runtime::RenderTextureFilterMode::Nearest,
    }};
    auto list = runtime::RenderDrawList::Create(commands);
    if (!list)
        return false;
    sb.details_draw_list = std::move(*list);
    return true;
}

void OmegaApp::HideLevelDetails(Sandbox3DState& sb) noexcept
{
    sb.audio_preview.ResetSelection();
    if (sb.level_browser_open)
        SyncBriefingRoomSelectionToLevelCode(sb.active_level_code);
    sb.level_browser_open = false;
    sb.level_browser_dirty = false;
    sb.level_view_requested = false;
    sb.level_bookmarks = {};
    sb.level_deploy_failed = false;
    sb.level_details_open = false;
    sb.common_models_selected = false;
    sb.details_draw_list = {};
    const auto texture = sb.details_texture;
    sb.details_texture = {};
    if (host_ && texture.valid())
    {
        try
        {
            static_cast<void>(host_->ReleaseTexture(texture));
        }
        catch (...)
        {
            // The GPU host releases any surviving slot at shutdown.
        }
    }
}

void OmegaApp::ClosePcControls() noexcept
{
    if (!telemetry_and_panel_state_ || !telemetry_and_panel_state_->pc_controls)
        return;
    auto panel = std::move(telemetry_and_panel_state_->pc_controls);
    if (host_ && panel->texture.valid())
    {
        try
        {
            static_cast<void>(host_->ReleaseTexture(panel->texture));
        }
        catch (...)
        {
            // The GPU host retains and releases any surviving slot at shutdown.
        }
    }
}

bool OmegaApp::RefreshPcControls()
{
    auto& panel = *telemetry_and_panel_state_->pc_controls;
    panel.pixels.resize(kScreenshotRgba8ByteCount);
    if (panel.movies)
    {
        std::array<PcMovieRow, kPcMoviePageSize> rows{};
        const auto& browser = *panel.movies;
        const auto count = browser.ReadPage(rows);
        const auto movie_glyph = [](const char c) noexcept -> std::array<std::uint8_t, 7U> {
            if (c == '_') return {0U, 0U, 0U, 0U, 0U, 0U, 31U};
            if (c == '<') return {1U, 2U, 4U, 8U, 4U, 2U, 1U};
            if (c == '>') return {16U, 8U, 4U, 2U, 4U, 8U, 16U};
            return SandboxHudGlyph5x7(c);
        };
        RasterizePcMovies(panel.pixels, std::span{rows}.first(count), browser.entries.size(),
            browser.selected, browser.status, movie_glyph, sdl_input_->GamepadEnabled(),
            browser.hover, browser.truncated);
    }
    else
    {
        const bool dirty = panel.draft != sdl_input_->BindingProfile() ||
            panel.a11y_draft != accessibility_settings_;
        RasterizePcControls(panel.pixels, panel.draft, panel.selected, panel.capturing,
            dirty, panel.status, SandboxHudGlyph5x7,
            panel.secondary, sdl_input_->GamepadEnabled(), panel.hover, panel.movies_available,
            panel.page, panel.a11y_draft.high_contrast_hud, &panel.a11y_draft);
    }
    const runtime::Rgba8TextureUploadView upload{
        .width = kScreenshotWidth,
        .height = kScreenshotHeight,
        .pixels = panel.pixels,
    };
    if (panel.texture.valid())
        return host_->UpdateRgba8Texture(panel.texture, upload).has_value();

    auto texture = host_->UploadRgba8Texture(upload);
    if (!texture)
        return false;
    panel.texture = *texture;
    constexpr auto edge = runtime::kNormalizedRenderExtent;
    const std::array commands{runtime::RenderTextureBlitCommand{
        .texture = panel.texture,
        .source = {0U, 0U, edge, edge},
        .destination = {0U, 0U, edge, edge},
        .fit_mode = runtime::RenderTextureFitMode::Contain,
        .filter_mode = runtime::RenderTextureFilterMode::Nearest,
    }};
    auto draw_list = runtime::RenderDrawList::Create(commands);
    if (!draw_list)
        return false;
    panel.draw_list = std::move(*draw_list);
    return true;
}

void OmegaApp::OpenPcMovies(PcControlsPanel& panel)
{
    // Snapshot the directory on entry. Media bytes stay in the archive
    // until the user presses Play on a populated row.
    panel.hover = {};
    auto& browser = panel.movies.emplace();
    try
    {
        auto members = content_->game_data->ListOpeningMovieMembers();
        if (members)
        {
            for (auto& member : *members)
                if (!browser.Append(std::move(member.member_name), member.byte_size))
                    break;
            return;
        }
    }
    catch (...)
    {
        browser.entries.clear();
    }
    browser.status = "MOVIE CATALOG UNAVAILABLE";
}

bool OmegaApp::PlayPcMovie(const PcMovieBrowser& browser)
{
    if (browser.selected >= browser.entries.size() || !RetailPreviewActive() ||
        retail_nav_.screen != content::FrontEndScreenKey::Title || !content_ || !content_->game_data ||
        mp_host_port_ || mp_join_target_ || opening_movie_player_ || opening_movie_texture_.valid() ||
        IsBootSequenceActive(boot_sequence_state_))
        return false;
    try
    {
        auto source = content_->game_data->LoadOpeningMovieSource(
            browser.entries[browser.selected].member_name);
        if (!source)
            return false;
        auto decoded = OpeningMoviePlayer::Create(std::move(*source));
        if (!decoded)
        {
            log_->Warning("opening_movie", OpeningMoviePlayerErrorMessage(decoded.error().code));
            return false;
        }
        auto player = std::make_unique<OpeningMoviePlayer>(std::move(*decoded));
        if (!PrepareMoviePresentation(*host_, *log_, *player,
                opening_movie_texture_, opening_movie_draw_list_, boot_sequence_state_))
            return false;
        opening_movie_player_ = std::move(player);
        opening_movie_skip_armed_ = false;
        opening_movie_audio_clock_ = {};
        sdl_input_->RequestControlReset();
        return true;
    }
    catch (...)
    {
        // Only categorical feedback may leave this boundary.
        return false;
    }
}

void OmegaApp::HandlePcMovieBrowser(PcControlsPanel& panel, const InputPumpResult& events)
{
    auto& browser = *panel.movies;
    auto command = events.controls_command;
    if (events.window_focus_lost)
    {
        browser.hover = {};
        return;
    }
    if (command == ControlsCommand::None)
    {
        const auto& pointer = events.controls_pointer;
        const auto point = pointer
            ? MapPanelPointer(*pointer, kScreenshotWidth, kScreenshotHeight)
            : std::nullopt;
        const auto hit = point ? PcMovieHitAt(point->x, point->y) : PcMovieHit{};
        browser.hover = hit;
        if (!pointer || !pointer->pressed)
            return;
        switch (hit.region)
        {
        case PcMovieRegion::Row:
        {
            const auto index = browser.FirstRow() + hit.row;
            if (index < browser.entries.size())
            {
                browser.selected = index;
                browser.status = {};
            }
            return;
        }
        case PcMovieRegion::PreviousPage: command = ControlsCommand::MoviePagePrevious; break;
        case PcMovieRegion::NextPage: command = ControlsCommand::MoviePageNext; break;
        case PcMovieRegion::Play: command = ControlsCommand::Capture; break;
        case PcMovieRegion::Back: command = ControlsCommand::Close; break;
        case PcMovieRegion::None: return;
        }
    }

    browser.hover = {};
    switch (command)
    {
    case ControlsCommand::Close:
        panel.movies.reset();
        return;
    case ControlsCommand::Previous:
    case ControlsCommand::Next:
        browser.Step(command == ControlsCommand::Next, false);
        break;
    case ControlsCommand::MoviePagePrevious:
    case ControlsCommand::MoviePageNext:
        browser.Step(command == ControlsCommand::MoviePageNext, true);
        break;
    case ControlsCommand::Capture:
        if (browser.selected < browser.entries.size())
            browser.status = PlayPcMovie(browser) ? "" : "CANNOT PLAY SELECTED MOVIE";
        break;
    default:
        break;
    }
}

void OmegaApp::HandlePcControls(const InputPumpResult& events)
{
    auto& state = *telemetry_and_panel_state_;
    auto command = events.controls_command;
    try
    {
        if (!state.pc_controls)
        {
            if (command != ControlsCommand::Open)
                return;
            state.pc_controls = std::make_unique<PcControlsPanel>();
            state.pc_controls->draft = sdl_input_->BindingProfile();
            state.pc_controls->a11y_draft = accessibility_settings_;
            state.pc_controls->movies_available = RetailPreviewActive() &&
                retail_nav_.screen == content::FrontEndScreenKey::Title &&
                content_ && content_->game_data && !mp_host_port_ && !mp_join_target_;
        }
        auto& panel = *state.pc_controls;
        if (panel.movies)
        {
            const auto hover = panel.movies->hover;
            const auto selected = panel.movies->selected;
            const auto status = panel.movies->status;
            HandlePcMovieBrowser(panel, events);
            if (IsBootSequenceActive(boot_sequence_state_) ||
                (panel.movies && panel.movies->hover == hover &&
                    panel.movies->selected == selected && panel.movies->status == status))
                return;
            if (!RefreshPcControls())
                ClosePcControls();
            return;
        }
        if (command == ControlsCommand::None)
        {
            const auto& pointer = events.controls_pointer;
            const auto point = pointer && !events.window_focus_lost
                ? MapPanelPointer(*pointer, kScreenshotWidth, kScreenshotHeight)
                : std::nullopt;
            const auto hit = point ? PcControlsHitAt(point->x, point->y,
                panel.movies_available && !panel.capturing, panel.page) : PcControlHit{};
            if (!pointer || !pointer->pressed || hit.region == PcControlRegion::None)
            {
                // Moving to Clear or Save must not select the intervening rows.
                // Keep the draft, selected action and feedback intact.
                if (panel.hover == hit)
                    return;
                panel.hover = hit;
                if (RefreshPcControls())
                    return;
                ClosePcControls();
                log_->Warning("input_bindings", "PC controls panel unavailable");
                return;
            }
            switch (hit.region)
            {
            case PcControlRegion::Row:
            case PcControlRegion::Binding:
                panel.selected = hit.action;
                if (panel.page == 2U || hit.region == PcControlRegion::Binding)
                    command = ControlsCommand::Capture;
                break;
            case PcControlRegion::Slot: command = ControlsCommand::OtherSlot; break;
            case PcControlRegion::Clear: command = ControlsCommand::Clear; break;
            case PcControlRegion::Save: command = ControlsCommand::Save; break;
            case PcControlRegion::Close: command = ControlsCommand::Close; break;
            case PcControlRegion::Movies: command = ControlsCommand::Movies; break;
            case PcControlRegion::Page: command = ControlsCommand::OtherPage; break;
            case PcControlRegion::None: return;
            }
        }
        if (command == ControlsCommand::Movies)
        {
            if (panel.movies_available && !panel.capturing && !events.window_focus_lost)
            {
                OpenPcMovies(panel);
                if (!RefreshPcControls())
                    ClosePcControls();
            }
            return;
        }
        if (command == ControlsCommand::Close)
        {
            ClosePcControls();
            return;
        }
        panel.hover = {};
        const bool is_page3 = panel.page == 2U;
        const auto page_actions = PcControlsActionsForPage(panel.page);
        const std::size_t row_count = PcControlsRowCountForPage(panel.page);
        panel.selected = std::min(panel.selected, row_count - 1U);
        const auto action = !is_page3
            ? page_actions[panel.selected]
            : runtime::LogicalInputAction::MoveForward;
        panel.status.clear();
        panel.capturing = false;
        switch (command)
        {
        case ControlsCommand::Previous:
            panel.selected = (panel.selected + row_count - 1U) % row_count;
            break;
        case ControlsCommand::Next:
            panel.selected = (panel.selected + 1U) % row_count;
            break;
        case ControlsCommand::OtherColumn:
            if (is_page3)
            {
                panel.selected = (panel.selected + row_count / 2U) % row_count;
            }
            else if (row_count > 8U)
            {
                panel.selected = (panel.selected + row_count / 2U) % row_count;
            }
            break;
        case ControlsCommand::OtherPage:
            panel.page = (panel.page + 1U) % kPcControlsPageCount;
            panel.selected = 0U;
            break;
        case ControlsCommand::OtherSlot:
            if (is_page3)
                panel.status = "ENTER OR CLICK TO ADJUST";
            else
                panel.secondary = !panel.secondary;
            break;
        case ControlsCommand::Capture:
            if (is_page3)
            {
                if (AdjustPcControlsPage3Setting(
                        panel.selected, panel.draft.tuning, panel.a11y_draft, true))
                {
                    panel.status = "SETTING UPDATED / F8 TO SAVE";
                }
            }
            else
            {
                panel.capturing = true;
            }
            break;
        case ControlsCommand::Unsupported:
            panel.status = "UNSUPPORTED OR RESERVED INPUT";
            break;
        case ControlsCommand::Cancel:
            panel.status = "INPUT CANCELLED";
            break;
        case ControlsCommand::Defaults:
            runtime::ResetToDefaults(panel.draft);
            panel.draft.tuning = runtime::InputTuningProfile{};
            panel.a11y_draft = runtime::AccessibilitySettings{};
            panel.status = "DEFAULTS READY / F8 TO APPLY";
            break;
        case ControlsCommand::Bind:
        case ControlsCommand::Clear:
        {
            if (is_page3)
            {
                if (command == ControlsCommand::Clear &&
                    ResetPcControlsPage3Setting(
                        panel.selected, panel.draft.tuning, panel.a11y_draft))
                {
                    panel.status = "SETTING RESET / F8 TO SAVE";
                }
                break;
            }
            const auto key = command == ControlsCommand::Clear
                ? runtime::NeutralControlBinding::Unbound() : events.captured_binding;
            const auto changed = runtime::RebindAction(panel.draft, action,
                panel.secondary ? runtime::BindingSlot::Secondary : runtime::BindingSlot::Primary,
                key, runtime::RebindConflictPolicy::RejectOnConflict);
            if (changed)
            {
                panel.status = key.IsBound() ? "BINDING UPDATED"
                    : panel.secondary ? "SECONDARY CLEARED" : "PRIMARY CLEARED";
                break;
            }
            panel.status = "BINDING UNAVAILABLE";
            for (std::size_t i = 0U; key.IsBound() && i < panel.draft.actions.size(); ++i)
            {
                const auto& pair = panel.draft.actions[i];
                if (pair.primary != key && pair.secondary != key)
                    continue;
                panel.status = pair.secondary == key ? "IN USE BY SECONDARY " : "IN USE BY ";
                for (const char ch : runtime::LogicalInputActionName(
                         static_cast<runtime::LogicalInputAction>(i)))
                {
                    panel.status += ch == '_' ? ' ' : static_cast<char>(ch - 'a' + 'A');
                }
                break;
            }
            break;
        }
        case ControlsCommand::Save:
        {
            // Validate drafts first, then persist accessibility before bindings so a
            // rejected config path never partially overwrites input_bindings.cfg.
            const bool a11y_changed = panel.a11y_draft != accessibility_settings_;
            InteractiveControlsEditor candidate = state.controls_editor;
            if (!state.resolved_input_profile_path ||
                !candidate.LoadFromProfile(panel.draft))
            {
                panel.status = "SAVE FAILED / ACTIVE BINDINGS UNCHANGED";
                break;
            }
            const bool write_a11y = a11y_changed && state.resolved_runtime_config_path;
            if (write_a11y)
            {
                const auto saved_a11y = runtime::SaveRuntimeAccessibilitySettingsAtomically(
                    *state.resolved_runtime_config_path, panel.a11y_draft);
                if (!saved_a11y)
                {
                    panel.status = "SAVE FAILED / ACCESSIBILITY UNCHANGED";
                    break;
                }
            }
            if (!candidate.SaveToFile(*state.resolved_input_profile_path))
            {
                if (write_a11y)
                {
                    static_cast<void>(runtime::SaveRuntimeAccessibilitySettingsAtomically(
                        *state.resolved_runtime_config_path, accessibility_settings_));
                }
                panel.status = "SAVE FAILED / ACTIVE BINDINGS UNCHANGED";
                break;
            }
            if (!sdl_input_->SetBindingProfile(panel.draft) ||
                !sdl_input_->SetInputTuning(panel.draft.tuning))
            {
                panel.status = "SAVED / RESTART TO APPLY";
                break;
            }
            state.controls_editor = std::move(candidate);
            if (sandbox_3d_active())
            {
                auto& sandbox = *diagnostic_scene_presentation_->sandbox;
                sandbox.input_profile = panel.draft;
                sandbox.input_profile_conflict_free = true;
            }
            if (a11y_changed)
                ApplyAccessibilitySettingsLive(panel.a11y_draft);
            panel.status = "SAVED AND APPLIED";
            break;
        }
        case ControlsCommand::Open:
        case ControlsCommand::Close:
        case ControlsCommand::Movies:
        case ControlsCommand::MoviePagePrevious:
        case ControlsCommand::MoviePageNext:
        case ControlsCommand::None:
            break;
        }
        if (panel.status.empty())
        {
            panel.status = panel.page == 2U
                ? "TUNING & ACCESSIBILITY / F8 TO SAVE"
                : (panel.secondary ? "SECONDARY CONTROLS / F8 TO SAVE"
                                   : "PRIMARY CONTROLS / F8 TO SAVE");
        }
        if (RefreshPcControls())
            return;
    }
    catch (const std::bad_alloc&)
    {
        // If the optional overlay cannot be allocated, never trap input.
    }
    ClosePcControls();
    log_->Warning("input_bindings", "PC controls panel unavailable");
}

void OmegaApp::ApplyAccessibilitySettingsLive(
    const runtime::AccessibilitySettings& next) noexcept
{
    accessibility_settings_ = next;
    try
    {
        if (sandbox_3d_active())
        {
            auto& sb = *diagnostic_scene_presentation_->sandbox;
            if (!next.toggle_aim)
                sb.aim_toggle_latched = false;
            if (!next.toggle_crouch)
                sb.crouch_toggle_latched = false;
            if (!next.toggle_sprint)
                sb.sprint_toggle_latched = false;
            if (sb.hud_texture_handle.valid())
            {
                const std::array hud_commands{
                    runtime::RenderTextureBlitCommand{
                        .texture = sb.hud_texture_handle,
                        .source = {
                            .left = 0U,
                            .top = 0U,
                            .right = runtime::kNormalizedRenderExtent,
                            .bottom = runtime::kNormalizedRenderExtent / 4U,
                        },
                        .destination = ScaleAccessibilityHudRect(
                            runtime::RenderTargetRectQ16{
                                .left = 0U,
                                .top = 0U,
                                .right = runtime::kNormalizedRenderExtent,
                                .bottom = 3584U,
                            },
                            next.ui_scale_percent),
                        .fit_mode = runtime::RenderTextureFitMode::Stretch,
                        .filter_mode = runtime::RenderTextureFilterMode::Nearest,
                    },
                };
                if (auto updated_list = runtime::RenderDrawList::Create(hud_commands))
                    sb.hud_draw_list = std::move(*updated_list);
            }
            sb.hud_last_text.clear();
        }
        if (canonical_level_viewer_active() && canonical_viewer_hud_texture_.valid())
        {
            const std::array viewer_hud_commands{
                runtime::RenderTextureBlitCommand{
                    .texture = canonical_viewer_hud_texture_,
                    .source = {
                        .left = 0U,
                        .top = 0U,
                        .right = runtime::kNormalizedRenderExtent,
                        .bottom = runtime::kNormalizedRenderExtent,
                    },
                    .destination = ScaleAccessibilityHudRect(
                        runtime::RenderTargetRectQ16{
                            .left = 0U,
                            .top = 0U,
                            .right = runtime::kNormalizedRenderExtent,
                            .bottom = 3584U,
                        },
                        next.ui_scale_percent),
                    .fit_mode = runtime::RenderTextureFitMode::Stretch,
                    .filter_mode = runtime::RenderTextureFilterMode::Nearest,
                },
            };
            if (auto updated_viewer = runtime::RenderDrawList::Create(viewer_hud_commands))
            {
                canonical_viewer_hud_draw_list_ = std::move(*updated_viewer);
                if (diagnostic_scene_presentation_ != nullptr)
                    diagnostic_scene_presentation_->overlay_draw_list =
                        canonical_viewer_hud_draw_list_;
            }
        }
    }
    catch (...)
    {
        // Fail-soft: preserve updated scalar settings even if HUD list allocation fails.
    }
    if (!next.audio_cue_captions)
    {
        ReleaseCaptionStrip();
        if (telemetry_and_panel_state_ != nullptr)
            telemetry_and_panel_state_->subtitle_queue.Clear();
    }
    else
    {
        RefreshCaptionStrip();
    }
}

void OmegaApp::PushAccessibilityCaption(
    const runtime::SubtitlePriority priority, const std::string_view speaker,
    const std::string_view text, const std::uint32_t duration_ms) noexcept
{
    if (!accessibility_settings_.audio_cue_captions ||
        telemetry_and_panel_state_ == nullptr)
    {
        return;
    }
    static_cast<void>(telemetry_and_panel_state_->subtitle_queue.Push(
        priority, speaker, text, duration_ms));
}

void OmegaApp::ReleaseCaptionStrip() noexcept
{
    if (telemetry_and_panel_state_ == nullptr)
        return;
    telemetry_and_panel_state_->caption_overlay_draw_list = {};
    auto strip = std::move(telemetry_and_panel_state_->caption_strip);
    if (strip && host_ != nullptr && strip->texture.valid())
    {
        try
        {
            static_cast<void>(host_->ReleaseTexture(strip->texture));
        }
        catch (...)
        {
            // The GPU host retains and releases any surviving slot at shutdown.
        }
    }
}

void OmegaApp::RefreshCaptionStrip() noexcept
{
    if (telemetry_and_panel_state_ == nullptr)
        return;
    auto& state = *telemetry_and_panel_state_;
    const runtime::SubtitleCue* const active = state.subtitle_queue.ActiveCue();
    if (!accessibility_settings_.audio_cue_captions || active == nullptr || host_ == nullptr)
    {
        ReleaseCaptionStrip();
        return;
    }

    std::array<char, 96U> line_buf{};
    const std::size_t line_len = state.subtitle_queue.FormatActiveLine(line_buf);
    if (line_len == 0U)
    {
        ReleaseCaptionStrip();
        return;
    }
    const std::string_view line(line_buf.data(), line_len);

    try
    {
        const bool is_new = (state.caption_strip == nullptr);
        if (is_new)
            state.caption_strip = std::make_unique<CaptionStripState>();
        auto& strip = *state.caption_strip;

        const bool high_contrast = accessibility_settings_.high_contrast_hud;
        const std::uint32_t ui_scale = accessibility_settings_.ui_scale_percent;
        const bool needs_upload = !strip.texture.valid() ||
                                  strip.last_line != line ||
                                  strip.last_priority != active->priority ||
                                  strip.last_high_contrast != high_contrast;
        if (needs_upload)
        {
            constexpr std::size_t kBytes =
                static_cast<std::size_t>(kSandboxHudTextureWidth) *
                static_cast<std::size_t>(kSandboxHudBarHeight) * 4U;
            strip.pixels.resize(kBytes);
            RasterizeCaptionStripRgba8(line, active->priority, high_contrast, strip.pixels);
            const runtime::Rgba8TextureUploadView upload{
                .width = kSandboxHudTextureWidth,
                .height = kSandboxHudBarHeight,
                .pixels = strip.pixels,
            };
            if (strip.texture.valid())
            {
                if (!host_->UpdateRgba8Texture(strip.texture, upload).has_value())
                {
                    ReleaseCaptionStrip();
                    return;
                }
            }
            else
            {
                auto uploaded = host_->UploadRgba8Texture(upload);
                if (!uploaded)
                {
                    ReleaseCaptionStrip();
                    return;
                }
                strip.texture = *uploaded;
            }
            strip.last_line.assign(line);
            strip.last_priority = active->priority;
            strip.last_high_contrast = high_contrast;
        }

        // Compose active base DiagnosticPlay overlay commands + bottom-center caption strip.
        std::vector<runtime::RenderTextureBlitCommand> commands;
        if (diagnostic_scene_presentation_ &&
            !diagnostic_scene_presentation_->draw_list.empty())
        {
            const auto base_cmds = diagnostic_scene_presentation_->overlay_draw_list.commands();
            commands.assign(base_cmds.begin(), base_cmds.end());
        }
        else
        {
            const auto base_cmds = diagnostic_actor_draw_list_.commands();
            commands.assign(base_cmds.begin(), base_cmds.end());
        }
        const std::uint32_t scaled_height = ScaleAccessibilityHudRect(
            runtime::RenderTargetRectQ16{
                .left = 0U,
                .top = 0U,
                .right = runtime::kNormalizedRenderExtent,
                .bottom = 3584U,
            },
            ui_scale)
                                                .bottom;
        constexpr std::uint32_t kCaptionBottom = 63488U;
        const std::uint32_t caption_top =
            scaled_height < kCaptionBottom ? (kCaptionBottom - scaled_height) : 0U;
        commands.push_back(runtime::RenderTextureBlitCommand{
            .texture = strip.texture,
            .source = {
                .left = 0U,
                .top = 0U,
                .right = runtime::kNormalizedRenderExtent,
                .bottom = runtime::kNormalizedRenderExtent,
            },
            .destination = {
                .left = 8192U,
                .top = caption_top,
                .right = 57344U,
                .bottom = kCaptionBottom,
            },
            .fit_mode = runtime::RenderTextureFitMode::Stretch,
            .filter_mode = runtime::RenderTextureFilterMode::Nearest,
        });
        if (auto created_list = runtime::RenderDrawList::Create(commands))
        {
            state.caption_overlay_draw_list = std::move(*created_list);
            strip.last_ui_scale_percent = ui_scale;
        }
        else
        {
            ReleaseCaptionStrip();
        }
    }
    catch (...)
    {
        ReleaseCaptionStrip();
    }
}

bool OmegaApp::mp_lobby_open() const noexcept
{
    return telemetry_and_panel_state_ != nullptr &&
           telemetry_and_panel_state_->pc_mp_lobby != nullptr;
}

bool OmegaApp::OpenMpLobby() noexcept
{
    if (presentation_mode_ != runtime::FrontEndPresentationMode::DeveloperDiagnostics ||
        IsBootSequenceActive(boot_sequence_state_) ||
        mp_host_port_.has_value() || mp_join_target_.has_value() ||
        host_ == nullptr || telemetry_and_panel_state_ == nullptr)
    {
        return false;
    }
    if (telemetry_and_panel_state_->pc_mp_lobby != nullptr)
        return true;

    ClosePcControls();
    try
    {
        auto panel = std::make_unique<PcMpLobbyPanel>();
        panel->status = "SELECT HOST OR CONNECT";
        telemetry_and_panel_state_->pc_mp_lobby = std::move(panel);
        if (RefreshPcMpLobby())
            return true;
    }
    catch (...)
    {
    }
    CloseMpLobby(true);
    return false;
}

void OmegaApp::CloseMpLobby(const bool stop_runner) noexcept
{
    if (!telemetry_and_panel_state_ || !telemetry_and_panel_state_->pc_mp_lobby)
        return;
    auto panel = std::move(telemetry_and_panel_state_->pc_mp_lobby);
    if (stop_runner && panel->runner)
    {
        if (panel->runner->IsRunning())
            panel->runner->Stop(panel->runner->current_time_ms());
        panel->runner.reset();
    }
    if (host_ && panel->texture.valid())
    {
        try
        {
            static_cast<void>(host_->ReleaseTexture(panel->texture));
        }
        catch (...)
        {
            // The GPU host retains and releases any surviving slot at shutdown.
        }
    }
}

bool OmegaApp::RefreshPcMpLobby()
{
    if (!telemetry_and_panel_state_ || !telemetry_and_panel_state_->pc_mp_lobby ||
        host_ == nullptr)
    {
        return false;
    }
    auto& panel = *telemetry_and_panel_state_->pc_mp_lobby;
    constexpr std::size_t kLobbyBytes =
        static_cast<std::size_t>(kMpLobbyWidth) *
        static_cast<std::size_t>(kMpLobbyHeight) * 4U;
    panel.pixels.resize(kLobbyBytes);

    std::array<PcMpDiscoveredServerEntry, PcMpLobbyPanel::kMaxDiscoveredServers> discovered_views{};
    const std::size_t discovered_count = std::min(
        panel.discovered_servers.size(), discovered_views.size());
    for (std::size_t i = 0U; i < discovered_count; ++i)
    {
        const auto& row = panel.discovered_servers[i];
        discovered_views[i] = PcMpDiscoveredServerEntry{
            .name = row.name,
            .address = row.address,
            .players = row.players,
            .max_players = row.max_players,
            .in_match = row.in_match,
        };
    }

    PcMpLobbyRenderData data{
        .menu = panel.menu,
        .in_session = panel.runner != nullptr && panel.runner->IsRunning(),
        .is_host = panel.is_host,
        .bound_port = panel.bound_port,
        .lobby = (panel.runner && panel.runner->IsRunning())
            ? panel.runner->ViewModel()
            : multiplayer::MpLobbyViewModel{},
        .status_line = panel.status,
        .high_contrast = accessibility_settings_.high_contrast_hud,
        .hovered = panel.hover,
        .discovered_servers = std::span<const PcMpDiscoveredServerEntry>(
            discovered_views.data(), discovered_count),
        .selected_server_index = panel.selected_server_index,
    };
    RasterizePcMpLobby(panel.pixels, data, SandboxHudGlyph5x7);

    const runtime::Rgba8TextureUploadView upload{
        .width = kMpLobbyWidth,
        .height = kMpLobbyHeight,
        .pixels = panel.pixels,
    };
    if (panel.texture.valid())
    {
        if (!host_->UpdateRgba8Texture(panel.texture, upload).has_value())
            return false;
        panel.dirty = false;
        return true;
    }

    auto texture = host_->UploadRgba8Texture(upload);
    if (!texture)
        return false;
    panel.texture = *texture;
    constexpr auto edge = runtime::kNormalizedRenderExtent;
    const std::array commands{runtime::RenderTextureBlitCommand{
        .texture = panel.texture,
        .source = {0U, 0U, edge, edge},
        .destination = {0U, 0U, edge, edge},
        .fit_mode = runtime::RenderTextureFitMode::Contain,
        .filter_mode = runtime::RenderTextureFilterMode::Nearest,
    }};
    auto list = runtime::RenderDrawList::Create(commands);
    if (!list)
        return false;
    panel.draw_list = std::move(*list);
    panel.dirty = false;
    return true;
}

void OmegaApp::HandlePcMpLobby(const InputPumpResult& events)
{
    if (!telemetry_and_panel_state_ || !telemetry_and_panel_state_->pc_mp_lobby)
        return;

    try
    {
        auto& panel = *telemetry_and_panel_state_->pc_mp_lobby;
        if (events.window_focus_lost)
        {
            if (panel.hover != PcMpLobbyRegion::None)
            {
                panel.hover = PcMpLobbyRegion::None;
                panel.dirty = true;
            }
            return;
        }

        const auto toggle_ready = [&]() {
            if (!panel.runner || !panel.runner->IsRunning())
                return;
            const bool next_ready = !panel.local_ready;
            const auto res = panel.runner->SetReady(
                next_ready, panel.runner->current_time_ms());
            if (res)
            {
                panel.local_ready = next_ready;
                panel.status = panel.local_ready ? "READY" : "NOT READY";
            }
            else
            {
                panel.status = "READY FAILED: " +
                    std::string(multiplayer_net::MpSessionRunnerErrorName(res.error()));
            }
            panel.dirty = true;
        };

        const auto start_match = [&]() {
            if (!panel.runner || !panel.runner->IsRunning())
                return;
            if (!panel.is_host)
            {
                panel.status = "HOST ONLY";
                panel.dirty = true;
                return;
            }
            const auto res = panel.runner->RequestStartMatch(
                panel.runner->current_time_ms());
            if (res)
            {
                panel.status = "MATCH STARTING";
            }
            else
            {
                panel.status = "CANNOT START: " +
                    std::string(multiplayer_net::MpSessionRunnerErrorName(res.error()));
            }
            panel.dirty = true;
        };

        const auto leave_session = [&]() {
            if (panel.runner)
            {
                if (panel.runner->IsRunning())
                    panel.runner->Stop(panel.runner->current_time_ms());
                panel.runner.reset();
            }
            panel.is_host = false;
            panel.local_ready = false;
            panel.bound_port = 0U;
            panel.status = "LEFT LOBBY";
            panel.dirty = true;
        };

        const auto apply_menu_step = [&](const multiplayer::MpMenuInput& menu_in) {
            const auto step = multiplayer::StepMpMenu(panel.menu, menu_in);
            panel.menu = step.state;
            panel.dirty = true;
            if (panel.menu.exit_requested)
            {
                CloseMpLobby(true);
                return;
            }
            switch (step.action.type)
            {
            case multiplayer::MpMenuActionType::StartHost:
            {
                auto runner = std::make_unique<multiplayer_net::MpSessionRunner>();
                const std::string_view lobby_name = step.action.server_name.empty()
                    ? std::string_view{"OpenOmegaLobby"}
                    : step.action.server_name.view();
                const std::string_view host_name =
                    (mp_player_name_.has_value() && !mp_player_name_->empty())
                        ? std::string_view{*mp_player_name_}
                        : std::string_view{"Host"};
                const multiplayer_net::MpSessionRunnerHostConfig cfg{
                    .bind_endpoint = multiplayer_net::MpIpv4Endpoint::Loopback(0U),
                    .session_id = 1U,
                    .lobby_name = lobby_name,
                    .host_player_name = host_name,
                    .match_seed = 1U,
                    .tick_rate_hz = 60U,
                    .auto_start_when_ready = false,
                    .min_players_to_auto_start = 2U,
                };
                const auto started = runner->StartHost(cfg, 0U);
                if (started)
                {
                    panel.bound_port = runner->bound_endpoint().port;
                    panel.is_host = true;
                    panel.local_ready = false;
                    panel.runner = std::move(runner);
                    panel.status = "HOSTING PORT " + std::to_string(panel.bound_port);
                }
                else
                {
                    panel.status = "HOST FAILED: " +
                        std::string(multiplayer_net::MpSessionRunnerErrorName(started.error()));
                }
                break;
            }
            case multiplayer::MpMenuActionType::Connect:
            {
                const auto parsed = multiplayer_net::MpIpv4Endpoint::ParseHostPort(
                    step.action.connection_target.view());
                if (!parsed || parsed->port == 0U)
                {
                    panel.status = "INVALID TARGET (USE HOST:PORT)";
                    break;
                }
                auto runner = std::make_unique<multiplayer_net::MpSessionRunner>();
                const std::string_view client_name =
                    (mp_player_name_.has_value() && !mp_player_name_->empty())
                        ? std::string_view{*mp_player_name_}
                        : std::string_view{"Client"};
                const multiplayer_net::MpSessionRunnerClientConfig cfg{
                    .host_endpoint = *parsed,
                    .bind_endpoint = parsed->IsLoopback()
                        ? multiplayer_net::MpIpv4Endpoint::Loopback(0U)
                        : multiplayer_net::MpIpv4Endpoint::Any(0U),
                    .player_name = client_name,
                    .client_nonce = 1U,
                    .auto_ready = false,
                };
                const auto started = runner->StartClient(cfg, 0U);
                if (started)
                {
                    panel.bound_port = runner->bound_endpoint().port;
                    panel.is_host = false;
                    panel.local_ready = false;
                    panel.runner = std::move(runner);
                    panel.status = "CONNECTING...";
                }
                else
                {
                    panel.status = "CONNECT FAILED: " +
                        std::string(multiplayer_net::MpSessionRunnerErrorName(started.error()));
                }
                break;
            }
            case multiplayer::MpMenuActionType::RefreshServerList:
            {
                panel.discovered_servers.clear();
                panel.selected_server_index = 0U;
                const auto& targets = telemetry_and_panel_state_->mp_discovery_probe_targets;
                const std::uint16_t bcast_port =
                    telemetry_and_panel_state_->mp_discovery_broadcast_port;
                if (!targets.empty() || bcast_port != 0U)
                {
                    const auto found = multiplayer_net::DiscoverLanServers(
                        targets, bcast_port, 80U, PcMpLobbyPanel::kMaxDiscoveredServers);
                    for (const auto& srv : found)
                    {
                        if (panel.discovered_servers.size() >=
                            PcMpLobbyPanel::kMaxDiscoveredServers)
                        {
                            break;
                        }
                        multiplayer_net::MpIpv4Endpoint connect_ep = srv.endpoint;
                        if (srv.beacon.game_port != 0U)
                            connect_ep.port = srv.beacon.game_port;
                        const auto formatted = connect_ep.Format();
                        panel.discovered_servers.push_back(PcMpLobbyPanel::DiscoveredServerRow{
                            .endpoint = connect_ep,
                            .name = std::string(srv.beacon.lobby_name.view()),
                            .address = std::string(formatted.view()),
                            .players = srv.beacon.connected_count,
                            .max_players = srv.beacon.max_slots,
                            .in_match = srv.beacon.in_match,
                        });
                    }
                }
                if (panel.discovered_servers.empty())
                {
                    panel.status = "NO LAN SERVERS FOUND";
                }
                else
                {
                    panel.status = "FOUND " +
                        std::to_string(panel.discovered_servers.size()) + " SERVER(S)";
                }
                break;
            }
            case multiplayer::MpMenuActionType::JoinSelectedServer:
            {
                if (panel.discovered_servers.empty())
                {
                    panel.status = "NO LAN SERVERS FOUND";
                    break;
                }
                const std::size_t idx = std::min(
                    panel.selected_server_index, panel.discovered_servers.size() - 1U);
                const multiplayer_net::MpIpv4Endpoint target =
                    panel.discovered_servers[idx].endpoint;
                if (!target.IsValidSendTarget())
                {
                    panel.status = "INVALID SERVER TARGET";
                    break;
                }
                auto runner = std::make_unique<multiplayer_net::MpSessionRunner>();
                const std::string_view client_name =
                    (mp_player_name_.has_value() && !mp_player_name_->empty())
                        ? std::string_view{*mp_player_name_}
                        : std::string_view{"Client"};
                const multiplayer_net::MpSessionRunnerClientConfig cfg{
                    .host_endpoint = target,
                    .bind_endpoint = target.IsLoopback()
                        ? multiplayer_net::MpIpv4Endpoint::Loopback(0U)
                        : multiplayer_net::MpIpv4Endpoint::Any(0U),
                    .player_name = client_name,
                    .client_nonce = 1U,
                    .auto_ready = false,
                };
                const auto started = runner->StartClient(cfg, 0U);
                if (started)
                {
                    panel.bound_port = runner->bound_endpoint().port;
                    panel.is_host = false;
                    panel.local_ready = false;
                    panel.runner = std::move(runner);
                    panel.status = "CONNECTING...";
                }
                else
                {
                    panel.status = "CONNECT FAILED: " +
                        std::string(multiplayer_net::MpSessionRunnerErrorName(started.error()));
                }
                break;
            }
            case multiplayer::MpMenuActionType::None:
                break;
            }
        };

        if (events.controls_pointer)
        {
            const auto mapped = MapPanelPointer(
                *events.controls_pointer, kMpLobbyWidth, kMpLobbyHeight);
            const PcMpLobbyRegion hit = mapped
                ? PcMpLobbyHitAt(static_cast<int>(mapped->x), static_cast<int>(mapped->y),
                      panel.runner != nullptr && panel.runner->IsRunning(),
                      panel.menu.screen)
                : PcMpLobbyRegion::None;
            if (panel.hover != hit)
            {
                panel.hover = hit;
                panel.dirty = true;
            }
            if (events.controls_pointer->pressed)
            {
                if (hit == PcMpLobbyRegion::CloseButton)
                {
                    CloseMpLobby(true);
                    return;
                }
                if (panel.runner && panel.runner->IsRunning())
                {
                    if (hit == PcMpLobbyRegion::ReadyButton)
                        toggle_ready();
                    else if (hit == PcMpLobbyRegion::StartButton)
                        start_match();
                    else if (hit == PcMpLobbyRegion::LeaveButton)
                        leave_session();
                }
                else if (hit == PcMpLobbyRegion::Row0 || hit == PcMpLobbyRegion::Row1 ||
                         hit == PcMpLobbyRegion::Row2 || hit == PcMpLobbyRegion::Row3)
                {
                    const auto row_idx = static_cast<std::uint8_t>(
                        static_cast<std::uint8_t>(hit) -
                        static_cast<std::uint8_t>(PcMpLobbyRegion::Row0));
                    if (row_idx < multiplayer::MpScreenRowCount(panel.menu.screen))
                    {
                        panel.menu.selection = row_idx;
                        panel.menu.editing = false;
                        apply_menu_step(multiplayer::MpMenuInput{.primary = true});
                    }
                }
                else if (panel.menu.screen == multiplayer::MpScreen::ServerList &&
                         !panel.discovered_servers.empty() && mapped &&
                         mapped->x >= 24.0 && mapped->x < 616.0 &&
                         mapped->y >= 270.0 && mapped->y < static_cast<double>(kMpLobbyHeight))
                {
                    const auto rel_y = static_cast<std::uint32_t>(mapped->y - 270.0);
                    const std::size_t srv_idx = static_cast<std::size_t>(rel_y / 24U);
                    if ((rel_y % 24U) < 21U && srv_idx < panel.discovered_servers.size())
                    {
                        panel.selected_server_index = srv_idx;
                        panel.dirty = true;
                    }
                }
            }
            return;
        }

        if (panel.runner && panel.runner->IsRunning())
        {
            switch (events.lobby_command)
            {
            case LobbyCommand::ReadyToggle:
            case LobbyCommand::Primary:
                toggle_ready();
                break;
            case LobbyCommand::StartMatch:
                start_match();
                break;
            case LobbyCommand::Leave:
            case LobbyCommand::Cancel:
                leave_session();
                break;
            case LobbyCommand::TogglePanel:
                CloseMpLobby(true);
                return;
            case LobbyCommand::Previous:
            case LobbyCommand::Next:
            case LobbyCommand::Backspace:
            case LobbyCommand::None:
                break;
            }
            return;
        }

        const multiplayer::MpMenuInput menu_in{
            .up = events.lobby_command == LobbyCommand::Previous,
            .down = events.lobby_command == LobbyCommand::Next,
            .primary = events.lobby_command == LobbyCommand::Primary,
            .cancel = events.lobby_command == LobbyCommand::Cancel,
            .backspace = events.lobby_command == LobbyCommand::Backspace,
            .text_char = events.lobby_text_char,
        };
        if (menu_in != multiplayer::MpMenuInput{})
            apply_menu_step(menu_in);
    }
    catch (const std::bad_alloc&)
    {
        CloseMpLobby(true);
        if (log_ != nullptr)
            log_->Warning("multiplayer", "MP lobby panel unavailable");
    }
}

void OmegaApp::TickPcMpLobby(const double dt_seconds)
{
    if (!telemetry_and_panel_state_ || !telemetry_and_panel_state_->pc_mp_lobby)
        return;

    auto& panel = *telemetry_and_panel_state_->pc_mp_lobby;
    if (panel.runner && panel.runner->IsRunning())
    {
        const auto prev_vm = panel.runner->ViewModel();
        static_cast<void>(panel.runner->Step(
            dt_seconds, multiplayer::SandboxActorPoseFrame{}));
        const auto vm = panel.runner->ViewModel();
        if (vm != prev_vm)
            panel.dirty = true;
        if (vm.state == multiplayer::MpSessionState::InMatch)
        {
            if (sandbox_3d_active())
            {
                auto& sb = *diagnostic_scene_presentation_->sandbox;
                if (sb.mp_session && sb.mp_session->IsRunning())
                    sb.mp_session->Stop(sb.mp_session->current_time_ms());
                sb.mp_session = std::move(panel.runner);
                sb.mp_host_mode = panel.is_host;
                sb.mp_client_mode = !panel.is_host;
                sb.mp_bound_port = panel.bound_port;
                sb.mp_remote_peer_count = 0U;
                static_cast<void>(RefreshSandbox3DDrawList());
                CloseMpLobby(/*stop_runner=*/false);
                return;
            }
            if (textured_level_scene_active() &&
                diagnostic_scene_presentation_->tactical_runtime != nullptr)
            {
                auto& rt = *diagnostic_scene_presentation_->tactical_runtime;
                if (rt.mp_session && rt.mp_session->IsRunning())
                    rt.mp_session->Stop(rt.mp_session->current_time_ms());
                rt.mp_session = std::move(panel.runner);
                rt.mp_is_host = panel.is_host;
                rt.mp_bound_port = panel.bound_port;
                rt.mp_local_pose_tick = 0U;
                rt.mp_remote_peer_count = 0U;
                rt.mp_coop_events_sent = 0U;
                rt.mp_coop_events_received = 0U;
                rt.mp_last_published_objective_mask =
                    (rt.mission_world != nullptr) ? rt.mission_world->active_checkpoint_mask() : 0U;
                CloseMpLobby(/*stop_runner=*/false);
                return;
            }
            if (panel.status != "IN MATCH")
            {
                panel.status = "IN MATCH";
                panel.dirty = true;
            }
        }
    }
    if (panel.dirty)
    {
        try
        {
            if (!RefreshPcMpLobby())
                CloseMpLobby(true);
        }
        catch (const std::bad_alloc&)
        {
            CloseMpLobby(true);
        }
    }
}

void OmegaApp::SelectNextControlsAction() noexcept
{
    if (telemetry_and_panel_state_ != nullptr)
        telemetry_and_panel_state_->controls_editor.SelectNextAction();
}

void OmegaApp::SelectPreviousControlsAction() noexcept
{
    if (telemetry_and_panel_state_ != nullptr)
        telemetry_and_panel_state_->controls_editor.SelectPreviousAction();
}

std::expected<void, std::string> OmegaApp::CycleActiveControlsBinding()
{
    if (sdl_input_ == nullptr || telemetry_and_panel_state_ == nullptr)
    {
        return std::unexpected(
            std::string{"SDL input service is unavailable"});
    }
    InteractiveControlsEditor candidate =
        telemetry_and_panel_state_->controls_editor;
    candidate.CycleSelectedPrimaryBinding();
    if (!sdl_input_->SetBindingProfile(candidate.profile()))
    {
        return std::unexpected(
            std::string{"failed to apply updated input binding profile"});
    }
    telemetry_and_panel_state_->controls_editor = std::move(candidate);
    if (diagnostic_scene_presentation_ &&
        diagnostic_scene_presentation_->sandbox)
    {
        Sandbox3DState& sandbox = *diagnostic_scene_presentation_->sandbox;
        sandbox.input_profile =
            telemetry_and_panel_state_->controls_editor.profile();
        sandbox.input_profile_conflict_free =
            runtime::DetectConflicts(sandbox.input_profile).empty();
    }
    return {};
}

std::expected<void, std::string> OmegaApp::SaveActiveControlsProfile(
    std::optional<std::filesystem::path> explicit_path)
{
    if (telemetry_and_panel_state_ == nullptr)
    {
        return std::unexpected(
            std::string{"input binding profile state is unavailable"});
    }
    const std::optional<std::filesystem::path> target_path =
        explicit_path.has_value()
            ? std::move(explicit_path)
            : telemetry_and_panel_state_->resolved_input_profile_path;
    if (!target_path.has_value() || target_path->empty())
    {
        return std::unexpected(
            std::string{"input binding profile save path is unavailable"});
    }
    const auto saved =
        telemetry_and_panel_state_->controls_editor.SaveToFile(*target_path);
    if (!saved)
    {
        return std::unexpected(
            "input binding profile save failed [" +
            std::string(runtime::InputBindingErrorCodeName(saved.error().code)) +
            "]");
    }
    telemetry_and_panel_state_->resolved_input_profile_path = *target_path;
    return {};
}

void OmegaApp::TryRefreshBriefingRoomFromPersistence() noexcept
{
    if (native_persistence_ == nullptr || telemetry_and_panel_state_ == nullptr ||
        !ActiveProfileIsConfirmed() || !ActiveCharacterIsConfirmed() ||
        !active_profile_id_.has_value() || !active_character_id_.has_value())
    {
        return;
    }
    const persistence::SaveDatabaseConfig* const db_config =
        native_persistence_->database().config();
    if (db_config == nullptr ||
        db_config->limits.max_key_bytes < profiles::kCampaignProgressKeyBytes)
    {
        return;
    }
    try
    {
        profiles::CampaignProgressStore store(native_persistence_->database());
        static_cast<void>(
            telemetry_and_panel_state_->briefing_room_session.RefreshFromStore(
                store, *active_profile_id_, *active_character_id_));
    }
    catch (...)
    {
        // Fail-soft by contract: never disrupt front-end or sandbox persistence flows.
    }
}

void OmegaApp::TryPersistSandboxCampaignProgress() noexcept
{
    if (!sandbox_3d_active() || native_persistence_ == nullptr ||
        !ActiveProfileIsConfirmed() || !ActiveCharacterIsConfirmed() ||
        !active_profile_id_.has_value() || !active_character_id_.has_value())
    {
        return;
    }

    const persistence::SaveDatabaseConfig* const db_config =
        native_persistence_->database().config();
    if (db_config == nullptr ||
        db_config->limits.max_key_bytes < profiles::kCampaignProgressKeyBytes)
    {
        return;
    }

    try
    {
        Sandbox3DState& sandbox = *diagnostic_scene_presentation_->sandbox;
        std::uint16_t mission_slot = 0U;
        if (!sandbox.uses_cooked_package_geometry &&
            (sandbox.uses_loaded_level_geometry || !sandbox.active_level_code.empty()))
        {
            // A mounted manifest can survive a fallback to the synthetic arena.
            // Do not save that arena's results against the requested level.
            if (!sandbox.HasMountedGeometry())
                return;
            const auto mounted_slot = MountedDiagnosticSlot(sandbox.active_level_code);
            if (!mounted_slot)
                return;
            mission_slot = *mounted_slot;
        }
        profiles::CampaignProgressStore store(native_persistence_->database());
        auto existing = store.Load(*active_profile_id_, *active_character_id_);
        if (!existing)
            return;

        profiles::CampaignProgress progress =
            existing->has_value() ? (*existing)->progress : profiles::CampaignProgress{};
        const std::optional<std::uint64_t> expected_revision =
            existing->has_value()
                ? std::optional<std::uint64_t>{(*existing)->revision}
                : std::nullopt;

        const std::uint32_t checkpoint_mask = sandbox.mission_graph
            ? sandbox.mission_graph->CheckpointMask()
            : 0U;
        const std::uint32_t completed_count = sandbox.mission_graph
            ? static_cast<std::uint32_t>(sandbox.mission_graph->CompletedRequiredCount())
            : 0U;
        const gameplay::MissionOutcome outcome = sandbox.mission_graph
            ? sandbox.mission_graph->Outcome()
            : gameplay::MissionOutcome::InProgress;
        const profiles::MissionProgressStatus status =
            outcome == gameplay::MissionOutcome::Succeeded
                ? profiles::MissionProgressStatus::Completed
                : profiles::MissionProgressStatus::Unlocked;
        const std::uint32_t score =
            sandbox.player_hits_landed * 100U + completed_count * 250U;

        std::uint64_t timestamp_ms = 1U;
        if (first_profile_timestamp_override_for_testing_)
        {
            timestamp_ms = *first_profile_timestamp_override_for_testing_;
        }
        else
        {
            const auto elapsed = std::chrono::system_clock::now().time_since_epoch();
            if (elapsed > std::chrono::system_clock::duration::zero())
            {
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
                if (ms > 0)
                {
                    timestamp_ms = std::min<std::uint64_t>(
                        static_cast<std::uint64_t>(ms),
                        profiles::kCharacterTimestampMaxUnixMilliseconds);
                }
            }
        }
        progress.updated_unix_milliseconds = timestamp_ms;

        auto it = std::find_if(progress.missions.begin(), progress.missions.end(),
            [mission_slot](const profiles::MissionProgressRecord& rec) {
                return rec.mission_slot == mission_slot;
            });
        if (it == progress.missions.end())
        {
            progress.missions.push_back(profiles::MissionProgressRecord{
                .mission_slot = mission_slot,
                .status = status,
                .best_score = score,
                .best_time_milliseconds = 0U,
                .checkpoint_mask = checkpoint_mask,
            });
        }
        else
        {
            if (static_cast<std::uint8_t>(status) > static_cast<std::uint8_t>(it->status))
                it->status = status;
            it->best_score = std::max(it->best_score, score);
            it->checkpoint_mask |= checkpoint_mask;
        }

        auto saved = store.Save(*active_profile_id_, *active_character_id_,
            std::move(progress), expected_revision);
        if (saved)
        {
            ++sandbox.campaign_progress_saves;
            TryRefreshBriefingRoomFromPersistence();
        }
    }
    catch (...)
    {
        // Fail-soft by contract: sandbox play never fails due to optional persistence.
    }
}
} // namespace omega::app
