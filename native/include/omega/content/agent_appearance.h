#pragma once

#include "omega/asset/geometry_ir.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace omega::content
{
// Pure value types describing modular player agent appearance options discovered dynamically
// from mounted GAMEDATA/FRONTEND/ customization assets. All types are copyable/movable value
// aggregates with no external ownership or thread affinity.

enum class AgentGender : std::uint8_t
{
    Male = 0U,
    Female = 1U,
};

enum class AgentBodyShape : std::uint8_t
{
    Standard = 0U,
    Muscular = 1U,
    Lean = 2U,
};

enum class AgentCameraZone : std::uint8_t
{
    FullBody = 0U,
    Head = 1U,
    UpperBody = 2U,
    LowerBody = 3U,
};

// All 15 customizable player appearance traits. Defaults correspond to the canonical
// base MALE.SKL manifest (Standard physique, skin tone 0, face index 2, default hair/outfit
// placed at index 0 of each catalog list).
struct AgentAppearanceSpec
{
    AgentGender gender = AgentGender::Male;
    AgentBodyShape body_shape = AgentBodyShape::Standard;
    std::uint8_t skin_tone = 0U;
    std::uint8_t face_index = 2U;
    std::uint8_t hair_style = 0U;
    std::uint8_t hair_color = 0U;
    std::uint8_t eye_color = 0U;
    std::uint8_t beard_index = 0U;
    std::uint8_t makeup_index = 0U;
    std::uint8_t hat_index = 0U;
    std::uint8_t eyewear_index = 0U;
    std::uint8_t shirt_index = 0U;
    std::uint8_t vest_index = 0U;
    std::uint8_t pants_index = 0U;
    std::uint8_t boots_index = 0U;

    [[nodiscard]] constexpr bool operator==(const AgentAppearanceSpec&) const noexcept = default;
};

struct AgentHairOption
{
    std::string style_code;
    std::string hair_skm;
    std::string hat_hair_skm;
    std::vector<std::string> color_tdx_stems;

    [[nodiscard]] bool operator==(const AgentHairOption&) const = default;
};

struct AgentMeshTexOption
{
    std::string label;
    std::string skm_stem;
    std::string tdx_stem;

    [[nodiscard]] bool operator==(const AgentMeshTexOption&) const = default;
};

struct AgentGenderCatalog
{
    std::string base_skl_stem;
    std::string skeleton_filename;
    std::array<std::vector<std::string>, 4U> face_tdx_by_tone;
    std::array<std::string, 4U> neck_tdx_by_tone;
    std::array<std::string, 4U> hand_tdx_by_tone;
    std::vector<AgentHairOption> hair_styles;
    std::vector<std::string> eye_tdx_stems;
    std::vector<std::string> beard_tdx_stems;
    std::vector<std::string> makeup_tdx_stems;
    std::vector<AgentMeshTexOption> hats;
    std::vector<AgentMeshTexOption> eyewear;
    std::vector<AgentMeshTexOption> shirts;
    std::vector<AgentMeshTexOption> vests;
    std::vector<AgentMeshTexOption> pants;
    std::vector<AgentMeshTexOption> boots;

    [[nodiscard]] bool operator==(const AgentGenderCatalog&) const = default;
};

struct AgentStudioCameraPreset
{
    float fov_radians = 0.523599F;
    asset::Float3IR location{};
    asset::Float3IR rotation{};
    bool valid = false;

    [[nodiscard]] bool operator==(const AgentStudioCameraPreset&) const = default;
};

struct AgentStudioLighting
{
    asset::Float3IR key_direction{.x = 0.6352F, .y = 0.6287F, .z = 0.4487F};
    asset::Float3IR key_color_rgb{.x = 1.0F, .y = 0.9843F, .z = 0.8824F};
    bool from_disc = false;

    [[nodiscard]] bool operator==(const AgentStudioLighting&) const = default;
};

struct AgentCustomizationCatalog
{
    bool available = false;
    std::array<AgentGenderCatalog, 2U> genders;
    std::vector<std::string> body_shape_bon_stems;
    std::array<AgentStudioCameraPreset, 4U> camera_presets;
    AgentStudioLighting studio_lighting;

    [[nodiscard]] bool operator==(const AgentCustomizationCatalog&) const = default;
};

// [any thread; pure, noexcept, allocation-free] Clamps every field of `spec` to valid ranges
// supported by `catalog` (or safe default ranges when `!catalog.available`).
[[nodiscard]] AgentAppearanceSpec NormalizeAgentAppearance(
    const AgentAppearanceSpec& spec, const AgentCustomizationCatalog& catalog) noexcept;

// [any thread; pure, noexcept, allocation-free] Applies one step (`direction < 0` backward,
// `direction >= 0` forward) or deterministic randomization (advancing `randomize_seed`) for any
// front-end agent creation/modification control identifier (`gender`, `randomize`, `body`,
// `bodyshape`, `skintone`, `head`, `face`, `faceshape`, `hairstyle`, `haircolor`, `eyecolor`,
// `makeup`, `beard`, `hat`, `eyewear`, `shirt`, `vest`, `pants`, `boots`). Returns std::nullopt
// for unrecognized identifiers.
[[nodiscard]] std::optional<AgentAppearanceSpec> StepAgentAppearanceControl(
    const AgentAppearanceSpec& spec,
    const AgentCustomizationCatalog& catalog,
    std::string_view control_identifier,
    int direction,
    std::uint32_t& randomize_seed) noexcept;

// [any thread; pure, noexcept, allocation-free] Maps an agent customization control identifier
// to its studio turntable camera framing zone.
[[nodiscard]] AgentCameraZone CameraZoneForAgentControl(
    std::string_view control_identifier) noexcept;

// [any thread; pure] Formats a concise uppercase ASCII trait readout suitable for the agent
// turntable status pill based on the currently focused customization control.
[[nodiscard]] std::string FormatAgentAppearanceTraitReadout(
    const AgentAppearanceSpec& spec,
    const AgentCustomizationCatalog& catalog,
    std::string_view focused_control);

// [any thread; pure] Parses MANSORT2.TXT turntable camera framing rows into the 4 camera zones
// (`FullBody`, `Head`, `UpperBody`, `LowerBody`). Invalid or non-finite lines are skipped cleanly.
[[nodiscard]] std::array<AgentStudioCameraPreset, 4U> ParseManSortCameraPresets(
    std::string_view text);

// [any thread; pure] Parses MANLIGHT.TXT studio directional lights and selects the strongest
// valid DIRECT key light. Falls back cleanly to defaults (`from_disc = false`) when absent/invalid.
[[nodiscard]] AgentStudioLighting ParseManLightStudioLighting(std::string_view text);

// [any thread; pure] Encodes all 15 appearance fields into a compact deterministic ASCII record
// suitable for native PC profile/save persistence.
[[nodiscard]] std::string SerializeAgentAppearance(const AgentAppearanceSpec& spec);

// [any thread; pure, noexcept, allocation-free] Parses a serialized appearance record produced by
// SerializeAgentAppearance. Fails closed (std::nullopt) on malformed, truncated, duplicate,
// unknown, or out-of-range fields.
[[nodiscard]] std::optional<AgentAppearanceSpec> ParseAgentAppearance(
    std::string_view text) noexcept;
} // namespace omega::content
