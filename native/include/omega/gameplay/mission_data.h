#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace omega::gameplay
{
// Project-owned, declarative mission data for the native simulation. This is not a recovered
// retail mission-state representation or script VM, and it carries no retail content: callers
// supply synthetic or project-authored definitions. The native gameplay drives these
// deterministically.

inline constexpr std::size_t kMaxMissionObjectives = 32U;

enum class ObjectiveKind : std::uint8_t
{
    Primary,   // required for mission success
    Optional,
};

// One objective definition. String views reference static mission data that
// outlives any state derived from it; the schema owns no allocations.
struct ObjectiveDef
{
    std::uint16_t id = 0U;
    std::string_view menu_key;   // HUD/objective-list label key
    std::string_view map_key;    // map-marker key
    std::string_view voice_cue;  // audio cue key played on activation/completion; may be empty
    ObjectiveKind kind = ObjectiveKind::Primary;

    [[nodiscard]] friend constexpr bool operator==(
        const ObjectiveDef&, const ObjectiveDef&) noexcept = default;
};

// A mission's declarative content. `objectives` references static storage. A mission is valid
// only when it holds at most kMaxMissionObjectives objectives with pairwise-distinct ids (see
// IsMissionDataValid in objective_tracker.h); every operation rejects an invalid mission rather
// than truncating it.
struct MissionData
{
    std::string_view label;                      // free-form project label (diagnostics only)
    std::span<const ObjectiveDef> objectives;    // ordered; index is the state slot
};
} // namespace omega::gameplay
