#pragma once

#include "omega/asset/cooked_asset_container.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace omega::asset
{
// Project-owned SDK-6 human-readable ASCII scene source DSL (`OOSCENE1`) and
// deterministic compiler to `OOCOOK01` `CookedAssetPackage`.
// Strictly clean-room, stdlib-only, and independent of any retail format.

inline constexpr std::string_view kProjectSceneHeaderMagic = "OOSCENE1";
inline constexpr float kProjectSceneMaxCoordinateAbs = 1.0e6F;
inline constexpr std::uint32_t kProjectSceneMinSampleRateHz = 4000U;
inline constexpr std::uint32_t kProjectSceneMaxSampleRateHz = 192000U;
inline constexpr std::uint32_t kProjectSceneMinToneDurationMs = 1U;
inline constexpr std::uint32_t kProjectSceneMaxToneDurationMs = 10000U;
inline constexpr float kProjectSceneMaxPatrolSpeed = 100.0F;
inline constexpr float kProjectSceneMaxObjectiveTimeLimitSeconds = 86400.0F;
inline constexpr std::uint32_t kProjectSceneMaxObjectives = 32U;
inline constexpr std::uint32_t kProjectSceneMaxObjectivePhase = 32U;
inline constexpr std::uint32_t kProjectSceneMaxPatrolWaypoints = 32U;

enum class ProjectSceneErrorCode : std::uint8_t
{
    InvalidLimits = 0U,
    SourceTooLarge,
    InvalidCharacter,
    MissingOrInvalidHeader,
    UnknownDirective,
    InvalidArgumentCount,
    InvalidName,
    InvalidNumber,
    NonFiniteValue,
    InvalidBounds,
    DuplicateName,
    DuplicateSpawn,
    BudgetExceeded,
    AllocationFailed,
    InvalidDirectiveValue,
    InvalidReference,
};

[[nodiscard]] constexpr std::string_view ProjectSceneErrorCodeName(
    const ProjectSceneErrorCode code) noexcept
{
    switch (code)
    {
    case ProjectSceneErrorCode::InvalidLimits:
        return "invalid_limits";
    case ProjectSceneErrorCode::SourceTooLarge:
        return "source_too_large";
    case ProjectSceneErrorCode::InvalidCharacter:
        return "invalid_character";
    case ProjectSceneErrorCode::MissingOrInvalidHeader:
        return "missing_or_invalid_header";
    case ProjectSceneErrorCode::UnknownDirective:
        return "unknown_directive";
    case ProjectSceneErrorCode::InvalidArgumentCount:
        return "invalid_argument_count";
    case ProjectSceneErrorCode::InvalidName:
        return "invalid_name";
    case ProjectSceneErrorCode::InvalidNumber:
        return "invalid_number";
    case ProjectSceneErrorCode::NonFiniteValue:
        return "non_finite_value";
    case ProjectSceneErrorCode::InvalidBounds:
        return "invalid_bounds";
    case ProjectSceneErrorCode::DuplicateName:
        return "duplicate_name";
    case ProjectSceneErrorCode::DuplicateSpawn:
        return "duplicate_spawn";
    case ProjectSceneErrorCode::BudgetExceeded:
        return "budget_exceeded";
    case ProjectSceneErrorCode::AllocationFailed:
        return "allocation_failed";
    case ProjectSceneErrorCode::InvalidDirectiveValue:
        return "invalid_directive_value";
    case ProjectSceneErrorCode::InvalidReference:
        return "invalid_reference";
    }
    return "invalid_limits";
}

// Identity-free error value: carries an error code, exact 1-based line number
// (0 when not tied to a source line), and a static message with zero paths or
// echoed user tokens.
struct ProjectSceneError final
{
    ProjectSceneErrorCode code = ProjectSceneErrorCode::InvalidLimits;
    std::uint32_t line_number = 0U;
    std::string_view message;

    [[nodiscard]] constexpr bool operator==(const ProjectSceneError&) const noexcept = default;
};

// Tighten-only parse and compilation budgets.
struct ProjectSceneLimits final
{
    std::uint64_t maximum_source_bytes = 2ULL * 1024ULL * 1024ULL;
    std::uint32_t maximum_lines = 16384U;
    std::uint32_t maximum_entities = 2048U;
    std::uint32_t maximum_name_bytes = 128U;
    std::uint32_t maximum_tone_samples = 480000U;

    [[nodiscard]] constexpr bool operator==(const ProjectSceneLimits&) const noexcept = default;
};

inline constexpr ProjectSceneLimits kProjectSceneHardLimits{
    .maximum_source_bytes = 16ULL * 1024ULL * 1024ULL,
    .maximum_lines = 65536U,
    .maximum_entities = 4096U,
    .maximum_name_bytes = 200U,
    .maximum_tone_samples = 1920000U,
};

struct ProjectSceneBox final
{
    std::string name;
    Float3IR minimum{};
    Float3IR maximum{};

    [[nodiscard]] bool operator==(const ProjectSceneBox&) const noexcept = default;
};

struct ProjectSceneFloor final
{
    std::string name;
    float min_x = 0.0F;
    float min_y = 0.0F;
    float max_x = 0.0F;
    float max_y = 0.0F;
    float z = 0.0F;

    [[nodiscard]] bool operator==(const ProjectSceneFloor&) const noexcept = default;
};

struct ProjectSceneRamp final
{
    std::string name;
    float min_x = 0.0F;
    float min_y = 0.0F;
    float max_x = 0.0F;
    float max_y = 0.0F;
    float z0 = 0.0F;
    float z1 = 0.0F;

    [[nodiscard]] bool operator==(const ProjectSceneRamp&) const noexcept = default;
};

struct ProjectSceneTrigger final
{
    std::string name;
    Float3IR position{};
    float radius = 0.0F;

    [[nodiscard]] bool operator==(const ProjectSceneTrigger&) const noexcept = default;
};

struct ProjectSceneTone final
{
    std::string name;
    std::uint32_t sample_rate_hz = 0U;
    float frequency_hz = 0.0F;
    std::uint32_t duration_ms = 0U;

    [[nodiscard]] bool operator==(const ProjectSceneTone&) const noexcept = default;
};

enum class SceneCoverHeight : std::uint8_t
{
    Low = 0U,
    High = 1U,
};

struct SceneCoverSpec final
{
    std::string id;
    Float3IR minimum{};
    Float3IR maximum{};
    SceneCoverHeight height = SceneCoverHeight::Low;

    [[nodiscard]] bool operator==(const SceneCoverSpec&) const noexcept = default;
};

enum class SceneObjectiveKind : std::uint8_t
{
    Reach = 0U,
    Neutralize = 1U,
    Survive = 2U,
    Interact = 3U,
};

struct SceneObjectiveSpec final
{
    std::string id;
    SceneObjectiveKind kind = SceneObjectiveKind::Reach;
    bool required = true;
    std::uint32_t phase = 1U;
    // Empty when no prerequisite ("-" in OOSCENE1 source).
    std::string prerequisite_id;
    // 0.0F when untimed; strictly > 0.0F for Survive objectives.
    float time_limit_seconds = 0.0F;

    [[nodiscard]] bool operator==(const SceneObjectiveSpec&) const noexcept = default;
};

struct ScenePatrolSpec final
{
    std::string npc_id;
    float speed = 0.0F;
    std::vector<Float3IR> waypoints;

    [[nodiscard]] bool operator==(const ScenePatrolSpec&) const noexcept = default;
};

struct ProjectSceneSource final
{
    std::vector<ProjectSceneBox> boxes;
    std::vector<ProjectSceneFloor> floors;
    std::vector<ProjectSceneRamp> ramps;
    std::optional<Float3IR> spawn;
    std::vector<ProjectSceneTrigger> triggers;
    std::vector<Float3IR> waypoints;
    std::vector<ProjectSceneTone> tones;
    std::vector<SceneCoverSpec> covers;
    std::vector<SceneObjectiveSpec> objectives;
    std::vector<ScenePatrolSpec> patrols;

    [[nodiscard]] bool operator==(const ProjectSceneSource&) const noexcept = default;
};

// [any thread; reentrant] Parses an `OOSCENE1` ASCII source document into an
// owned, validated `ProjectSceneSource`. Fails closed with exact 1-based line
// numbers on syntax, encoding, bounds, duplicate-name, or budget violations.
[[nodiscard]] std::expected<ProjectSceneSource, ProjectSceneError> ParseProjectSceneSource(
    std::string_view text, ProjectSceneLimits limits = {});

// [any thread; reentrant] Compiles a `ProjectSceneSource` into a deterministic,
// canonically sorted `OOCOOK01` `CookedAssetPackage` containing `SpatialMeshIR`
// chunks (`scene/mesh/<name>`) and `MonoPcm16IR` tone clips (`scene/audio/<name>`).
[[nodiscard]] std::expected<CookedAssetPackage, ProjectSceneError>
CompileProjectSceneToCookedPackage(
    const ProjectSceneSource& scene,
    CookedContainerLimits container_limits = {});
} // namespace omega::asset
