#include "omega/asset/project_scene_source.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::asset
{
namespace
{
inline constexpr std::string_view kMeshKeyPrefix = "scene/mesh/";
inline constexpr std::string_view kAudioKeyPrefix = "scene/audio/";
inline constexpr std::string_view kSceneManifestKey = "scene/manifest";

[[nodiscard]] constexpr ProjectSceneError MakeError(const ProjectSceneErrorCode code,
                                                    const std::uint32_t line_number,
                                                    const std::string_view message) noexcept
{
    return ProjectSceneError{
        .code = code,
        .line_number = line_number,
        .message = message,
    };
}

[[nodiscard]] bool IsValidSceneLimits(const ProjectSceneLimits& limits) noexcept
{
    return limits.maximum_source_bytes > 0U &&
           limits.maximum_source_bytes <= kProjectSceneHardLimits.maximum_source_bytes &&
           limits.maximum_lines > 0U &&
           limits.maximum_lines <= kProjectSceneHardLimits.maximum_lines &&
           limits.maximum_entities > 0U &&
           limits.maximum_entities <= kProjectSceneHardLimits.maximum_entities &&
           limits.maximum_name_bytes > 0U &&
           limits.maximum_name_bytes <= kProjectSceneHardLimits.maximum_name_bytes &&
           limits.maximum_tone_samples > 0U &&
           limits.maximum_tone_samples <= kProjectSceneHardLimits.maximum_tone_samples;
}

[[nodiscard]] bool IsValidCookedContainerLimits(const CookedContainerLimits& limits) noexcept
{
    const CookedContainerLimits maxima{};
    return limits.maximum_package_bytes >= kCookedContainerHeaderBytes &&
           limits.maximum_package_bytes <= maxima.maximum_package_bytes &&
           limits.maximum_chunks > 0U && limits.maximum_chunks <= maxima.maximum_chunks &&
           limits.maximum_string_bytes > 0U &&
           limits.maximum_string_bytes <= maxima.maximum_string_bytes &&
           limits.maximum_elements_per_vector > 0U &&
           limits.maximum_elements_per_vector <= maxima.maximum_elements_per_vector &&
           limits.maximum_payload_bytes > 0U &&
           limits.maximum_payload_bytes <= maxima.maximum_payload_bytes &&
           limits.maximum_payload_bytes <= limits.maximum_package_bytes;
}

[[nodiscard]] bool IsAllowedNameChar(const char ch) noexcept
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
           ch == '.' || ch == '_' || ch == '/' || ch == '-';
}

[[nodiscard]] bool IsValidCanonicalName(const std::string_view name,
                                        const std::uint32_t max_name_bytes) noexcept
{
    if (name.empty() || name.size() > static_cast<std::size_t>(max_name_bytes))
        return false;
    if (name.front() == '/' || name.back() == '/')
        return false;

    for (const char ch : name)
    {
        if (!IsAllowedNameChar(ch))
            return false;
    }

    std::size_t seg_start = 0U;
    while (seg_start < name.size())
    {
        const std::size_t slash = name.find('/', seg_start);
        const std::size_t seg_end = slash == std::string_view::npos ? name.size() : slash;
        const std::string_view segment = name.substr(seg_start, seg_end - seg_start);
        if (segment.empty() || segment == "." || segment == "..")
            return false;
        if (slash == std::string_view::npos)
            break;
        seg_start = slash + 1U;
    }
    return true;
}

[[nodiscard]] bool IsValidCoordinate(const float value) noexcept
{
    return std::isfinite(value) && std::fabs(value) <= kProjectSceneMaxCoordinateAbs;
}

[[nodiscard]] constexpr bool IsValidCoverHeight(const SceneCoverHeight height) noexcept
{
    switch (height)
    {
    case SceneCoverHeight::Low:
    case SceneCoverHeight::High:
        return true;
    }
    return false;
}

[[nodiscard]] constexpr bool IsValidObjectiveKind(const SceneObjectiveKind kind) noexcept
{
    switch (kind)
    {
    case SceneObjectiveKind::Reach:
    case SceneObjectiveKind::Neutralize:
    case SceneObjectiveKind::Survive:
    case SceneObjectiveKind::Interact:
        return true;
    }
    return false;
}

[[nodiscard]] std::expected<float, ProjectSceneError> ParseFiniteFloatToken(
    const std::string_view token, const std::uint32_t line_number) noexcept
{
    if (token.empty())
    {
        return std::unexpected(
            MakeError(ProjectSceneErrorCode::InvalidNumber, line_number, "missing numeric token"));
    }

    float value = 0.0F;
    const char* const begin = token.data();
    const char* const end = token.data() + token.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value);
    if (ec == std::errc::result_out_of_range)
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidNumber, line_number,
                                         "floating-point literal out of range"));
    }
    if (ec != std::errc{} || ptr != end)
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidNumber, line_number,
                                         "malformed floating-point literal"));
    }
    if (!std::isfinite(value))
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::NonFiniteValue, line_number,
                                         "non-finite floating-point value is forbidden"));
    }
    return value;
}

[[nodiscard]] std::expected<float, ProjectSceneError> ParseCoordinateToken(
    const std::string_view token, const std::uint32_t line_number) noexcept
{
    const auto parsed = ParseFiniteFloatToken(token, line_number);
    if (!parsed.has_value())
        return parsed;
    if (std::fabs(*parsed) > kProjectSceneMaxCoordinateAbs)
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds, line_number,
                                         "coordinate exceeds maximum magnitude bound"));
    }
    return *parsed == 0.0F ? 0.0F : *parsed;
}

[[nodiscard]] std::expected<std::uint32_t, ProjectSceneError> ParseUint32Token(
    const std::string_view token, const std::uint32_t line_number) noexcept
{
    if (token.empty())
    {
        return std::unexpected(
            MakeError(ProjectSceneErrorCode::InvalidNumber, line_number, "missing integer token"));
    }

    std::uint32_t value = 0U;
    const char* const begin = token.data();
    const char* const end = token.data() + token.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value);
    if (ec != std::errc{} || ptr != end)
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidNumber, line_number,
                                         "malformed or out-of-range unsigned integer literal"));
    }
    return value;
}

[[nodiscard]] bool InsertUniqueName(std::vector<std::string>& sorted_names,
                                    const std::string_view name)
{
    const auto it = std::lower_bound(sorted_names.begin(), sorted_names.end(), name);
    if (it != sorted_names.end() && *it == name)
        return false;
    sorted_names.emplace(it, name);
    return true;
}

[[nodiscard]] std::expected<std::uint64_t, ProjectSceneError> ComputeToneSampleCount(
    const std::uint32_t sample_rate_hz,
    const std::uint32_t duration_ms,
    const std::uint32_t line_number) noexcept
{
    if (sample_rate_hz < kProjectSceneMinSampleRateHz ||
        sample_rate_hz > kProjectSceneMaxSampleRateHz)
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidNumber, line_number,
                                         "tone sample rate outside supported range"));
    }
    if (duration_ms < kProjectSceneMinToneDurationMs ||
        duration_ms > kProjectSceneMaxToneDurationMs)
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidNumber, line_number,
                                         "tone duration outside supported range"));
    }
    const std::uint64_t raw_samples =
        (static_cast<std::uint64_t>(sample_rate_hz) * static_cast<std::uint64_t>(duration_ms)) /
        1000ULL;
    return raw_samples == 0ULL ? 1ULL : raw_samples;
}

[[nodiscard]] std::expected<std::vector<std::string_view>, ProjectSceneError> TokenizeLine(
    const std::string_view line, const std::uint32_t line_number)
{
    // Validate every byte on the line (including comments) for strict ASCII safety.
    std::size_t comment_pos = line.size();
    for (std::size_t idx = 0U; idx < line.size(); ++idx)
    {
        const unsigned char byte = static_cast<unsigned char>(line[idx]);
        if (byte >= 0x7FU || (byte < 0x20U && byte != static_cast<unsigned char>('\t')))
        {
            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidCharacter, line_number,
                                             "forbidden control, DEL, or non-ASCII byte"));
        }
        if (comment_pos == line.size() && line[idx] == '#')
            comment_pos = idx;
    }

    const std::string_view active = line.substr(0U, comment_pos);
    std::vector<std::string_view> tokens;
    std::size_t pos = 0U;
    while (pos < active.size())
    {
        while (pos < active.size() && (active[pos] == ' ' || active[pos] == '\t'))
            ++pos;
        if (pos >= active.size())
            break;
        const std::size_t start = pos;
        while (pos < active.size() && active[pos] != ' ' && active[pos] != '\t')
            ++pos;
        tokens.push_back(active.substr(start, pos - start));
        // Bound per-line token accumulation above the maximum valid patrol line
        // (`patrol <npc_id> <speed>` + kProjectSceneMaxPatrolWaypoints triples)
        // so oversized lines still trigger BudgetExceeded without unbounded growth.
        if (tokens.size() > static_cast<std::size_t>(kProjectSceneMaxPatrolWaypoints) + 4U)
            break;
    }
    return tokens;
}

[[nodiscard]] std::expected<Float3IR, ProjectSceneError> ParseCoordinateTripleToken(
    const std::string_view token, const std::uint32_t line_number) noexcept
{
    const std::size_t first_comma = token.find(',');
    if (first_comma == std::string_view::npos)
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidNumber, line_number,
                                         "patrol waypoint must use x,y,z triple syntax"));
    }
    const std::size_t second_comma = token.find(',', first_comma + 1U);
    if (second_comma == std::string_view::npos ||
        token.find(',', second_comma + 1U) != std::string_view::npos)
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidNumber, line_number,
                                         "patrol waypoint must contain exactly three coordinates"));
    }
    const std::string_view x_tok = token.substr(0U, first_comma);
    const std::string_view y_tok = token.substr(first_comma + 1U, second_comma - first_comma - 1U);
    const std::string_view z_tok = token.substr(second_comma + 1U);
    const auto x = ParseCoordinateToken(x_tok, line_number);
    if (!x.has_value())
        return std::unexpected(x.error());
    const auto y = ParseCoordinateToken(y_tok, line_number);
    if (!y.has_value())
        return std::unexpected(y.error());
    const auto z = ParseCoordinateToken(z_tok, line_number);
    if (!z.has_value())
        return std::unexpected(z.error());
    return Float3IR{*x, *y, *z};
}

[[nodiscard]] std::expected<void, ProjectSceneError> ValidateSceneObjectivesForCompile(
    const std::vector<SceneObjectiveSpec>& objectives)
{
    if (objectives.size() > static_cast<std::size_t>(kProjectSceneMaxObjectives))
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                         "scene objective count exceeds maximum budget"));
    }

    std::vector<std::string> objective_names;
    objective_names.reserve(objectives.size());
    for (const SceneObjectiveSpec& obj : objectives)
    {
        if (!IsValidCanonicalName(obj.id, kProjectSceneHardLimits.maximum_name_bytes))
        {
            return std::unexpected(
                MakeError(ProjectSceneErrorCode::InvalidName, 0U, "invalid objective id"));
        }
        if (!InsertUniqueName(objective_names, obj.id))
        {
            return std::unexpected(
                MakeError(ProjectSceneErrorCode::DuplicateName, 0U, "duplicate objective id"));
        }
        if (!IsValidObjectiveKind(obj.kind))
        {
            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidDirectiveValue, 0U,
                                             "invalid objective kind"));
        }
        if (obj.phase == 0U || obj.phase > kProjectSceneMaxObjectivePhase)
        {
            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds, 0U,
                                             "objective phase outside supported range"));
        }
        if (!std::isfinite(obj.time_limit_seconds))
        {
            return std::unexpected(MakeError(ProjectSceneErrorCode::NonFiniteValue, 0U,
                                             "objective time limit must be finite"));
        }
        if (obj.time_limit_seconds < 0.0F ||
            obj.time_limit_seconds > kProjectSceneMaxObjectiveTimeLimitSeconds)
        {
            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds, 0U,
                                             "objective time limit outside supported range"));
        }
        if (obj.kind == SceneObjectiveKind::Survive && !(obj.time_limit_seconds > 0.0F))
        {
            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds, 0U,
                                             "survive objective requires a positive time limit"));
        }
        if (!obj.prerequisite_id.empty() &&
            !IsValidCanonicalName(obj.prerequisite_id, kProjectSceneHardLimits.maximum_name_bytes))
        {
            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidReference, 0U,
                                             "invalid objective prerequisite id"));
        }
    }

    // Resolve prerequisites, enforce !required -> required and phase invariants, and detect cycles.
    auto find_objective_index = [&](const std::string_view id) -> std::size_t {
        for (std::size_t i = 0U; i < objectives.size(); ++i)
        {
            if (objectives[i].id == id)
                return i;
        }
        return objectives.size();
    };

    std::array<std::size_t, kProjectSceneMaxObjectives> prereq_indices{};
    for (std::size_t i = 0U; i < objectives.size(); ++i)
    {
        const SceneObjectiveSpec& obj = objectives[i];
        if (obj.prerequisite_id.empty())
        {
            prereq_indices[i] = objectives.size();
            continue;
        }
        const std::size_t prereq_idx = find_objective_index(obj.prerequisite_id);
        if (prereq_idx >= objectives.size() || prereq_idx == i)
        {
            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidReference, 0U,
                                             "objective prerequisite is unknown or self-referential"));
        }
        const SceneObjectiveSpec& prereq = objectives[prereq_idx];
        if (obj.required && !prereq.required)
        {
            return std::unexpected(
                MakeError(ProjectSceneErrorCode::InvalidReference, 0U,
                          "required objective cannot depend on an optional prerequisite"));
        }
        if (prereq.phase > obj.phase)
        {
            return std::unexpected(
                MakeError(ProjectSceneErrorCode::InvalidReference, 0U,
                          "objective cannot depend on a later-phase prerequisite"));
        }
        prereq_indices[i] = prereq_idx;
    }

    for (std::size_t i = 0U; i < objectives.size(); ++i)
    {
        std::size_t curr = prereq_indices[i];
        for (std::size_t steps = 0U; curr < objectives.size(); ++steps)
        {
            if (steps >= objectives.size() || curr == i)
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidReference, 0U,
                                                 "objective prerequisite graph contains a cycle"));
            }
            curr = prereq_indices[curr];
        }
    }
    return {};
}

[[nodiscard]] constexpr float CanonicalZero(const float value) noexcept
{
    return value == 0.0F ? 0.0F : value;
}

[[nodiscard]] SpatialMeshIR BuildBoxSpatialMesh(const ProjectSceneBox& box)
{
    const float x0 = CanonicalZero(box.minimum.x);
    const float y0 = CanonicalZero(box.minimum.y);
    const float z0 = CanonicalZero(box.minimum.z);
    const float x1 = CanonicalZero(box.maximum.x);
    const float y1 = CanonicalZero(box.maximum.y);
    const float z1 = CanonicalZero(box.maximum.z);

    SpatialMeshIR mesh{};
    mesh.vertices = {
        Float3IR{x0, y0, z0}, // 0
        Float3IR{x1, y0, z0}, // 1
        Float3IR{x1, y1, z0}, // 2
        Float3IR{x0, y1, z0}, // 3
        Float3IR{x0, y0, z1}, // 4
        Float3IR{x1, y0, z1}, // 5
        Float3IR{x1, y1, z1}, // 6
        Float3IR{x0, y1, z1}, // 7
    };
    // 12 outward-wound triangles (2 per face, CCW viewed from outside).
    mesh.triangles = {
        // Bottom (-Z)
        SpatialTriangleIR{.vertex_indices = {0U, 2U, 1U}},
        SpatialTriangleIR{.vertex_indices = {0U, 3U, 2U}},
        // Top (+Z)
        SpatialTriangleIR{.vertex_indices = {4U, 5U, 6U}},
        SpatialTriangleIR{.vertex_indices = {4U, 6U, 7U}},
        // Front (-Y)
        SpatialTriangleIR{.vertex_indices = {0U, 1U, 5U}},
        SpatialTriangleIR{.vertex_indices = {0U, 5U, 4U}},
        // Back (+Y)
        SpatialTriangleIR{.vertex_indices = {2U, 3U, 7U}},
        SpatialTriangleIR{.vertex_indices = {2U, 7U, 6U}},
        // Left (-X)
        SpatialTriangleIR{.vertex_indices = {3U, 0U, 4U}},
        SpatialTriangleIR{.vertex_indices = {3U, 4U, 7U}},
        // Right (+X)
        SpatialTriangleIR{.vertex_indices = {1U, 2U, 6U}},
        SpatialTriangleIR{.vertex_indices = {1U, 6U, 5U}},
    };
    mesh.leaf_triangle_references = {0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U, 11U};
    mesh.leaves = {SpatialLeafIR{
        .bounds =
            Bounds3IR{
                .minimum = Float3IR{x0, y0, z0},
                .maximum = Float3IR{x1, y1, z1},
            },
        .first_triangle_reference = 0U,
        .triangle_reference_count = 12U,
    }};
    mesh.root = SpatialElementRefIR{.kind = SpatialElementKind::Leaf, .index = 0U};
    return mesh;
}

[[nodiscard]] SpatialMeshIR BuildFloorSpatialMesh(const ProjectSceneFloor& floor)
{
    const float x0 = CanonicalZero(floor.min_x);
    const float y0 = CanonicalZero(floor.min_y);
    const float x1 = CanonicalZero(floor.max_x);
    const float y1 = CanonicalZero(floor.max_y);
    const float z = CanonicalZero(floor.z);

    SpatialMeshIR mesh{};
    mesh.vertices = {
        Float3IR{x0, y0, z}, // 0
        Float3IR{x1, y0, z}, // 1
        Float3IR{x1, y1, z}, // 2
        Float3IR{x0, y1, z}, // 3
    };
    // Upward (+Z) CCW winding.
    mesh.triangles = {
        SpatialTriangleIR{.vertex_indices = {0U, 1U, 2U}},
        SpatialTriangleIR{.vertex_indices = {0U, 2U, 3U}},
    };
    mesh.leaf_triangle_references = {0U, 1U};
    mesh.leaves = {SpatialLeafIR{
        .bounds =
            Bounds3IR{
                .minimum = Float3IR{x0, y0, z},
                .maximum = Float3IR{x1, y1, z},
            },
        .first_triangle_reference = 0U,
        .triangle_reference_count = 2U,
    }};
    mesh.root = SpatialElementRefIR{.kind = SpatialElementKind::Leaf, .index = 0U};
    return mesh;
}

[[nodiscard]] SpatialMeshIR BuildRampSpatialMesh(const ProjectSceneRamp& ramp)
{
    const float x0 = CanonicalZero(ramp.min_x);
    const float y0 = CanonicalZero(ramp.min_y);
    const float x1 = CanonicalZero(ramp.max_x);
    const float y1 = CanonicalZero(ramp.max_y);
    const float z0 = CanonicalZero(ramp.z0);
    const float z1 = CanonicalZero(ramp.z1);
    const float z_min = std::min(z0, z1);
    const float z_max = std::max(z0, z1);

    SpatialMeshIR mesh{};
    mesh.vertices = {
        Float3IR{x0, y0, z0}, // 0 (start edge y=min_y)
        Float3IR{x1, y0, z0}, // 1
        Float3IR{x1, y1, z1}, // 2 (end edge y=max_y)
        Float3IR{x0, y1, z1}, // 3
    };
    // Upward (+Z component > 0) walkable slope winding.
    mesh.triangles = {
        SpatialTriangleIR{.vertex_indices = {0U, 1U, 2U}},
        SpatialTriangleIR{.vertex_indices = {0U, 2U, 3U}},
    };
    mesh.leaf_triangle_references = {0U, 1U};
    mesh.leaves = {SpatialLeafIR{
        .bounds =
            Bounds3IR{
                .minimum = Float3IR{x0, y0, z_min},
                .maximum = Float3IR{x1, y1, z_max},
            },
        .first_triangle_reference = 0U,
        .triangle_reference_count = 2U,
    }};
    mesh.root = SpatialElementRefIR{.kind = SpatialElementKind::Leaf, .index = 0U};
    return mesh;
}

[[nodiscard]] MonoPcm16IR SynthesizeTonePcm16(const ProjectSceneTone& tone,
                                              const std::size_t sample_count)
{
    MonoPcm16IR pcm{};
    pcm.sample_rate_hz = tone.sample_rate_hz;
    pcm.samples.resize(sample_count);

    constexpr double kPeakAmplitude = 12000.0;
    const double two_pi_freq_over_rate =
        (2.0 * std::numbers::pi * static_cast<double>(tone.frequency_hz)) /
        static_cast<double>(tone.sample_rate_hz);

    // Short 2 ms linear fade-in/fade-out envelope to avoid start/end click.
    const std::size_t fade_samples =
        std::min<std::size_t>(sample_count / 2U,
                              static_cast<std::size_t>(tone.sample_rate_hz) / 500U);

    for (std::size_t i = 0U; i < sample_count; ++i)
    {
        double envelope = 1.0;
        if (fade_samples > 0U)
        {
            if (i < fade_samples)
                envelope = static_cast<double>(i) / static_cast<double>(fade_samples);
            else if (i >= sample_count - fade_samples)
                envelope =
                    static_cast<double>(sample_count - 1U - i) / static_cast<double>(fade_samples);
        }
        const double raw =
            std::sin(two_pi_freq_over_rate * static_cast<double>(i)) * kPeakAmplitude * envelope;
        const double clamped = std::clamp(std::isfinite(raw) ? raw : 0.0, -32767.0, 32767.0);
        pcm.samples[i] = static_cast<std::int16_t>(std::llround(clamped));
    }

    pcm.source_frames = {
        AudioSourceFrameIR{.sample_offset = 0U, .source_flags = 0x00U},
        AudioSourceFrameIR{
            .sample_offset = static_cast<std::uint64_t>(sample_count),
            .source_flags = 0x01U,
        },
    };
    return pcm;
}
} // namespace

std::expected<ProjectSceneSource, ProjectSceneError> ParseProjectSceneSource(
    const std::string_view text, const ProjectSceneLimits limits)
{
    if (!IsValidSceneLimits(limits))
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidLimits, 0U,
                                         "project scene limits are outside hard ceilings"));
    }
    if (static_cast<std::uint64_t>(text.size()) > limits.maximum_source_bytes)
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::SourceTooLarge, 0U,
                                         "project scene source exceeds byte budget"));
    }

    try
    {
        ProjectSceneSource scene{};
        std::vector<std::string> mesh_names;
        std::vector<std::string> trigger_names;
        std::vector<std::string> tone_names;
        std::vector<std::string> objective_names;
        std::vector<std::string> patrol_npc_ids;

        bool saw_header = false;
        std::uint32_t entity_count = 0U;
        std::uint32_t line_number = 0U;

        auto consume_entity_slot = [&](const std::uint32_t ln) -> std::expected<void, ProjectSceneError> {
            if (entity_count >= limits.maximum_entities)
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, ln,
                                                 "project scene entity budget exceeded"));
            }
            ++entity_count;
            return {};
        };

        std::size_t cursor = 0U;
        while (cursor <= text.size())
        {
            if (cursor == text.size() && line_number > 0U && !text.empty() && text.back() == '\n')
                break;

            if (line_number >= limits.maximum_lines)
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded,
                                                 line_number + 1U,
                                                 "project scene line budget exceeded"));
            }
            ++line_number;

            const std::size_t nl = text.find('\n', cursor);
            const std::size_t line_end = nl == std::string_view::npos ? text.size() : nl;
            std::string_view line = text.substr(cursor, line_end - cursor);
            if (nl != std::string_view::npos && !line.empty() && line.back() == '\r')
                line.remove_suffix(1U);

            const auto tokens_res = TokenizeLine(line, line_number);
            if (!tokens_res.has_value())
                return std::unexpected(tokens_res.error());
            const auto& tokens = *tokens_res;

            if (!tokens.empty())
            {
                if (!saw_header)
                {
                    if (tokens.size() != 1U || tokens[0U] != kProjectSceneHeaderMagic)
                    {
                        return std::unexpected(
                            MakeError(ProjectSceneErrorCode::MissingOrInvalidHeader, line_number,
                                      "first directive must be OOSCENE1"));
                    }
                    saw_header = true;
                }
                else
                {
                    const std::string_view directive = tokens[0U];
                    if (directive == "box")
                    {
                        if (tokens.size() != 8U)
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidArgumentCount, line_number,
                                          "box directive requires 7 arguments"));
                        }
                        if (auto slot = consume_entity_slot(line_number); !slot)
                            return std::unexpected(slot.error());
                        if (!IsValidCanonicalName(tokens[1U], limits.maximum_name_bytes))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidName,
                                                             line_number, "invalid box name"));
                        }
                        if (!InsertUniqueName(mesh_names, tokens[1U]))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName,
                                                             line_number,
                                                             "duplicate geometry entity name"));
                        }
                        std::array<float, 6U> coords{};
                        for (std::size_t i = 0U; i < 6U; ++i)
                        {
                            const auto val = ParseCoordinateToken(tokens[i + 2U], line_number);
                            if (!val.has_value())
                                return std::unexpected(val.error());
                            coords[i] = *val;
                        }
                        if (!(coords[0U] < coords[3U] && coords[1U] < coords[4U] &&
                              coords[2U] < coords[5U]))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds,
                                                             line_number,
                                                             "box minimum must be strictly less than maximum"));
                        }
                        scene.boxes.push_back(ProjectSceneBox{
                            .name = std::string(tokens[1U]),
                            .minimum = Float3IR{coords[0U], coords[1U], coords[2U]},
                            .maximum = Float3IR{coords[3U], coords[4U], coords[5U]},
                        });
                    }
                    else if (directive == "floor")
                    {
                        if (tokens.size() != 7U)
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidArgumentCount, line_number,
                                          "floor directive requires 6 arguments"));
                        }
                        if (auto slot = consume_entity_slot(line_number); !slot)
                            return std::unexpected(slot.error());
                        if (!IsValidCanonicalName(tokens[1U], limits.maximum_name_bytes))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidName,
                                                             line_number, "invalid floor name"));
                        }
                        if (!InsertUniqueName(mesh_names, tokens[1U]))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName,
                                                             line_number,
                                                             "duplicate geometry entity name"));
                        }
                        std::array<float, 5U> coords{};
                        for (std::size_t i = 0U; i < 5U; ++i)
                        {
                            const auto val = ParseCoordinateToken(tokens[i + 2U], line_number);
                            if (!val.has_value())
                                return std::unexpected(val.error());
                            coords[i] = *val;
                        }
                        if (!(coords[0U] < coords[2U] && coords[1U] < coords[3U]))
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidBounds, line_number,
                                          "floor minimum XY must be strictly less than maximum XY"));
                        }
                        scene.floors.push_back(ProjectSceneFloor{
                            .name = std::string(tokens[1U]),
                            .min_x = coords[0U],
                            .min_y = coords[1U],
                            .max_x = coords[2U],
                            .max_y = coords[3U],
                            .z = coords[4U],
                        });
                    }
                    else if (directive == "ramp")
                    {
                        if (tokens.size() != 8U)
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidArgumentCount, line_number,
                                          "ramp directive requires 7 arguments"));
                        }
                        if (auto slot = consume_entity_slot(line_number); !slot)
                            return std::unexpected(slot.error());
                        if (!IsValidCanonicalName(tokens[1U], limits.maximum_name_bytes))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidName,
                                                             line_number, "invalid ramp name"));
                        }
                        if (!InsertUniqueName(mesh_names, tokens[1U]))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName,
                                                             line_number,
                                                             "duplicate geometry entity name"));
                        }
                        std::array<float, 6U> coords{};
                        for (std::size_t i = 0U; i < 6U; ++i)
                        {
                            const auto val = ParseCoordinateToken(tokens[i + 2U], line_number);
                            if (!val.has_value())
                                return std::unexpected(val.error());
                            coords[i] = *val;
                        }
                        if (!(coords[0U] < coords[2U] && coords[1U] < coords[3U]))
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidBounds, line_number,
                                          "ramp minimum XY must be strictly less than maximum XY"));
                        }
                        scene.ramps.push_back(ProjectSceneRamp{
                            .name = std::string(tokens[1U]),
                            .min_x = coords[0U],
                            .min_y = coords[1U],
                            .max_x = coords[2U],
                            .max_y = coords[3U],
                            .z0 = coords[4U],
                            .z1 = coords[5U],
                        });
                    }
                    else if (directive == "spawn")
                    {
                        if (tokens.size() != 4U)
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidArgumentCount, line_number,
                                          "spawn directive requires 3 arguments"));
                        }
                        if (scene.spawn.has_value())
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateSpawn,
                                                             line_number,
                                                             "duplicate spawn directive"));
                        }
                        if (auto slot = consume_entity_slot(line_number); !slot)
                            return std::unexpected(slot.error());
                        std::array<float, 3U> coords{};
                        for (std::size_t i = 0U; i < 3U; ++i)
                        {
                            const auto val = ParseCoordinateToken(tokens[i + 1U], line_number);
                            if (!val.has_value())
                                return std::unexpected(val.error());
                            coords[i] = *val;
                        }
                        scene.spawn = Float3IR{coords[0U], coords[1U], coords[2U]};
                    }
                    else if (directive == "trigger")
                    {
                        if (tokens.size() != 6U)
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidArgumentCount, line_number,
                                          "trigger directive requires 5 arguments"));
                        }
                        if (auto slot = consume_entity_slot(line_number); !slot)
                            return std::unexpected(slot.error());
                        if (!IsValidCanonicalName(tokens[1U], limits.maximum_name_bytes))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidName,
                                                             line_number, "invalid trigger name"));
                        }
                        if (!InsertUniqueName(trigger_names, tokens[1U]))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName,
                                                             line_number,
                                                             "duplicate trigger entity name"));
                        }
                        std::array<float, 3U> coords{};
                        for (std::size_t i = 0U; i < 3U; ++i)
                        {
                            const auto val = ParseCoordinateToken(tokens[i + 2U], line_number);
                            if (!val.has_value())
                                return std::unexpected(val.error());
                            coords[i] = *val;
                        }
                        const auto radius = ParseCoordinateToken(tokens[5U], line_number);
                        if (!radius.has_value())
                            return std::unexpected(radius.error());
                        if (!(*radius > 0.0F))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds,
                                                             line_number,
                                                             "trigger radius must be positive"));
                        }
                        scene.triggers.push_back(ProjectSceneTrigger{
                            .name = std::string(tokens[1U]),
                            .position = Float3IR{coords[0U], coords[1U], coords[2U]},
                            .radius = *radius,
                        });
                    }
                    else if (directive == "waypoint")
                    {
                        if (tokens.size() != 4U)
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidArgumentCount, line_number,
                                          "waypoint directive requires 3 arguments"));
                        }
                        if (auto slot = consume_entity_slot(line_number); !slot)
                            return std::unexpected(slot.error());
                        std::array<float, 3U> coords{};
                        for (std::size_t i = 0U; i < 3U; ++i)
                        {
                            const auto val = ParseCoordinateToken(tokens[i + 1U], line_number);
                            if (!val.has_value())
                                return std::unexpected(val.error());
                            coords[i] = *val;
                        }
                        scene.waypoints.push_back(Float3IR{coords[0U], coords[1U], coords[2U]});
                    }
                    else if (directive == "tone")
                    {
                        if (tokens.size() != 5U)
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidArgumentCount, line_number,
                                          "tone directive requires 4 arguments"));
                        }
                        if (auto slot = consume_entity_slot(line_number); !slot)
                            return std::unexpected(slot.error());
                        if (!IsValidCanonicalName(tokens[1U], limits.maximum_name_bytes))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidName,
                                                             line_number, "invalid tone name"));
                        }
                        if (!InsertUniqueName(tone_names, tokens[1U]))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName,
                                                             line_number,
                                                             "duplicate tone entity name"));
                        }
                        const auto sample_rate = ParseUint32Token(tokens[2U], line_number);
                        if (!sample_rate.has_value())
                            return std::unexpected(sample_rate.error());
                        const auto freq_hz = ParseFiniteFloatToken(tokens[3U], line_number);
                        if (!freq_hz.has_value())
                            return std::unexpected(freq_hz.error());
                        const auto duration_ms = ParseUint32Token(tokens[4U], line_number);
                        if (!duration_ms.has_value())
                            return std::unexpected(duration_ms.error());

                        const auto sample_count =
                            ComputeToneSampleCount(*sample_rate, *duration_ms, line_number);
                        if (!sample_count.has_value())
                            return std::unexpected(sample_count.error());
                        if (*sample_count > static_cast<std::uint64_t>(limits.maximum_tone_samples))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded,
                                                             line_number,
                                                             "tone sample count exceeds budget"));
                        }
                        const double nyquist = 0.5 * static_cast<double>(*sample_rate);
                        if (!(*freq_hz > 0.0F) || static_cast<double>(*freq_hz) > nyquist)
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidBounds, line_number,
                                          "tone frequency must be in (0, sample_rate/2]"));
                        }
                        scene.tones.push_back(ProjectSceneTone{
                            .name = std::string(tokens[1U]),
                            .sample_rate_hz = *sample_rate,
                            .frequency_hz = *freq_hz,
                            .duration_ms = *duration_ms,
                        });
                    }
                    else if (directive == "cover")
                    {
                        if (tokens.size() != 9U)
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidArgumentCount, line_number,
                                          "cover directive requires 8 arguments"));
                        }
                        if (auto slot = consume_entity_slot(line_number); !slot)
                            return std::unexpected(slot.error());
                        if (!IsValidCanonicalName(tokens[1U], limits.maximum_name_bytes))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidName,
                                                             line_number, "invalid cover id"));
                        }
                        if (!InsertUniqueName(mesh_names, tokens[1U]))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName,
                                                             line_number,
                                                             "duplicate geometry entity name"));
                        }
                        std::array<float, 6U> coords{};
                        for (std::size_t i = 0U; i < 6U; ++i)
                        {
                            const auto val = ParseCoordinateToken(tokens[i + 2U], line_number);
                            if (!val.has_value())
                                return std::unexpected(val.error());
                            coords[i] = *val;
                        }
                        if (!(coords[0U] < coords[3U] && coords[1U] < coords[4U] &&
                              coords[2U] < coords[5U]))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds,
                                                             line_number,
                                                             "cover minimum must be strictly less than maximum"));
                        }
                        SceneCoverHeight height = SceneCoverHeight::Low;
                        if (tokens[8U] == "low")
                        {
                            height = SceneCoverHeight::Low;
                        }
                        else if (tokens[8U] == "high")
                        {
                            height = SceneCoverHeight::High;
                        }
                        else
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidDirectiveValue, line_number,
                                          "cover height must be low or high"));
                        }
                        scene.covers.push_back(SceneCoverSpec{
                            .id = std::string(tokens[1U]),
                            .minimum = Float3IR{coords[0U], coords[1U], coords[2U]},
                            .maximum = Float3IR{coords[3U], coords[4U], coords[5U]},
                            .height = height,
                        });
                    }
                    else if (directive == "objective")
                    {
                        if (tokens.size() != 6U && tokens.size() != 7U)
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidArgumentCount, line_number,
                                          "objective directive requires 5 or 6 arguments"));
                        }
                        if (scene.objectives.size() >=
                            static_cast<std::size_t>(kProjectSceneMaxObjectives))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded,
                                                             line_number,
                                                             "scene objective count exceeds budget"));
                        }
                        if (auto slot = consume_entity_slot(line_number); !slot)
                            return std::unexpected(slot.error());
                        if (!IsValidCanonicalName(tokens[1U], limits.maximum_name_bytes))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidName,
                                                             line_number, "invalid objective id"));
                        }
                        if (!InsertUniqueName(objective_names, tokens[1U]))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName,
                                                             line_number,
                                                             "duplicate objective id"));
                        }
                        SceneObjectiveKind kind = SceneObjectiveKind::Reach;
                        if (tokens[2U] == "reach")
                            kind = SceneObjectiveKind::Reach;
                        else if (tokens[2U] == "neutralize")
                            kind = SceneObjectiveKind::Neutralize;
                        else if (tokens[2U] == "survive")
                            kind = SceneObjectiveKind::Survive;
                        else if (tokens[2U] == "interact")
                            kind = SceneObjectiveKind::Interact;
                        else
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidDirectiveValue, line_number,
                                          "objective kind must be reach, neutralize, survive, or interact"));
                        }

                        bool required = true;
                        if (tokens[3U] == "1")
                        {
                            required = true;
                        }
                        else if (tokens[3U] == "0")
                        {
                            required = false;
                        }
                        else
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidDirectiveValue, line_number,
                                          "objective required flag must be 0 or 1"));
                        }

                        const auto phase = ParseUint32Token(tokens[4U], line_number);
                        if (!phase.has_value())
                            return std::unexpected(phase.error());
                        if (*phase == 0U || *phase > kProjectSceneMaxObjectivePhase)
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds,
                                                             line_number,
                                                             "objective phase outside supported range"));
                        }

                        std::string prereq_id;
                        if (tokens[5U] != "-")
                        {
                            if (!IsValidCanonicalName(tokens[5U], limits.maximum_name_bytes))
                            {
                                return std::unexpected(
                                    MakeError(ProjectSceneErrorCode::InvalidReference, line_number,
                                              "invalid objective prerequisite id"));
                            }
                            const SceneObjectiveSpec* prereq_ptr = nullptr;
                            for (const SceneObjectiveSpec& existing : scene.objectives)
                            {
                                if (existing.id == tokens[5U])
                                {
                                    prereq_ptr = &existing;
                                    break;
                                }
                            }
                            if (prereq_ptr == nullptr)
                            {
                                return std::unexpected(
                                    MakeError(ProjectSceneErrorCode::InvalidReference, line_number,
                                              "objective prerequisite is unknown or not yet declared"));
                            }
                            if (required && !prereq_ptr->required)
                            {
                                return std::unexpected(
                                    MakeError(ProjectSceneErrorCode::InvalidReference, line_number,
                                              "required objective cannot depend on an optional prerequisite"));
                            }
                            if (prereq_ptr->phase > *phase)
                            {
                                return std::unexpected(
                                    MakeError(ProjectSceneErrorCode::InvalidReference, line_number,
                                              "objective cannot depend on a later-phase prerequisite"));
                            }
                            prereq_id = std::string(tokens[5U]);
                        }

                        float time_limit_seconds = 0.0F;
                        if (tokens.size() == 7U)
                        {
                            const auto parsed_limit =
                                ParseFiniteFloatToken(tokens[6U], line_number);
                            if (!parsed_limit.has_value())
                                return std::unexpected(parsed_limit.error());
                            if (*parsed_limit < 0.0F ||
                                *parsed_limit > kProjectSceneMaxObjectiveTimeLimitSeconds)
                            {
                                return std::unexpected(
                                    MakeError(ProjectSceneErrorCode::InvalidBounds, line_number,
                                              "objective time limit outside supported range"));
                            }
                            time_limit_seconds = CanonicalZero(*parsed_limit);
                        }
                        if (kind == SceneObjectiveKind::Survive && !(time_limit_seconds > 0.0F))
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidBounds, line_number,
                                          "survive objective requires a positive time limit"));
                        }

                        scene.objectives.push_back(SceneObjectiveSpec{
                            .id = std::string(tokens[1U]),
                            .kind = kind,
                            .required = required,
                            .phase = *phase,
                            .prerequisite_id = std::move(prereq_id),
                            .time_limit_seconds = time_limit_seconds,
                        });
                    }
                    else if (directive == "patrol")
                    {
                        if (tokens.size() < 4U)
                        {
                            return std::unexpected(
                                MakeError(ProjectSceneErrorCode::InvalidArgumentCount, line_number,
                                          "patrol directive requires npc_id, speed, and at least one waypoint"));
                        }
                        const std::size_t waypoint_count = tokens.size() - 3U;
                        if (waypoint_count > static_cast<std::size_t>(kProjectSceneMaxPatrolWaypoints))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded,
                                                             line_number,
                                                             "patrol waypoint count exceeds budget"));
                        }
                        if (auto slot = consume_entity_slot(line_number); !slot)
                            return std::unexpected(slot.error());
                        if (!IsValidCanonicalName(tokens[1U], limits.maximum_name_bytes))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidName,
                                                             line_number, "invalid patrol npc_id"));
                        }
                        if (!InsertUniqueName(patrol_npc_ids, tokens[1U]))
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName,
                                                             line_number,
                                                             "duplicate patrol npc_id"));
                        }
                        const auto speed = ParseFiniteFloatToken(tokens[2U], line_number);
                        if (!speed.has_value())
                            return std::unexpected(speed.error());
                        if (!(*speed > 0.0F) || *speed > kProjectSceneMaxPatrolSpeed)
                        {
                            return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds,
                                                             line_number,
                                                             "patrol speed must be in (0, max_speed]"));
                        }
                        std::vector<Float3IR> route;
                        route.reserve(waypoint_count);
                        for (std::size_t i = 3U; i < tokens.size(); ++i)
                        {
                            const auto wp = ParseCoordinateTripleToken(tokens[i], line_number);
                            if (!wp.has_value())
                                return std::unexpected(wp.error());
                            route.push_back(*wp);
                        }
                        scene.patrols.push_back(ScenePatrolSpec{
                            .npc_id = std::string(tokens[1U]),
                            .speed = *speed,
                            .waypoints = std::move(route),
                        });
                    }
                    else
                    {
                        return std::unexpected(MakeError(ProjectSceneErrorCode::UnknownDirective,
                                                         line_number,
                                                         "unknown scene source directive"));
                    }
                }
            }

            if (nl == std::string_view::npos)
                break;
            cursor = nl + 1U;
        }

        if (!saw_header)
        {
            return std::unexpected(MakeError(ProjectSceneErrorCode::MissingOrInvalidHeader, 1U,
                                             "scene source missing OOSCENE1 header"));
        }

        return scene;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::AllocationFailed, 0U,
                                         "allocation failed parsing project scene source"));
    }
}

std::expected<CookedAssetPackage, ProjectSceneError> CompileProjectSceneToCookedPackage(
    const ProjectSceneSource& scene, const CookedContainerLimits container_limits)
{
    if (!IsValidCookedContainerLimits(container_limits))
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidLimits, 0U,
                                         "cooked container limits are invalid"));
    }

    try
    {
        const bool has_manifest = scene.spawn.has_value() || !scene.triggers.empty() ||
                                  !scene.covers.empty() || !scene.objectives.empty() ||
                                  !scene.patrols.empty() || !scene.waypoints.empty();
        const std::uint64_t total_chunks =
            static_cast<std::uint64_t>(scene.boxes.size()) +
            static_cast<std::uint64_t>(scene.floors.size()) +
            static_cast<std::uint64_t>(scene.ramps.size()) +
            static_cast<std::uint64_t>(scene.covers.size()) +
            static_cast<std::uint64_t>(scene.tones.size()) +
            (has_manifest ? 1ULL : 0ULL);
        if (total_chunks > static_cast<std::uint64_t>(container_limits.maximum_chunks))
        {
            return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                             "compiled scene chunk count exceeds container budget"));
        }

        if (scene.triggers.size() > kCookedSceneManifestMaxTriggers ||
            scene.triggers.size() > container_limits.maximum_elements_per_vector ||
            scene.covers.size() > kCookedSceneManifestMaxCovers ||
            scene.covers.size() > container_limits.maximum_elements_per_vector ||
            scene.objectives.size() > kCookedSceneManifestMaxObjectives ||
            scene.objectives.size() > container_limits.maximum_elements_per_vector ||
            scene.patrols.size() > kCookedSceneManifestMaxPatrols ||
            scene.patrols.size() > container_limits.maximum_elements_per_vector ||
            scene.waypoints.size() > kCookedSceneManifestMaxWaypoints ||
            scene.waypoints.size() > container_limits.maximum_elements_per_vector)
        {
            return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                             "compiled scene manifest exceeds container limits"));
        }

        const std::size_t max_key_bytes = std::min<std::size_t>(
            kMaximumCookedAssetKeyBytes,
            static_cast<std::size_t>(container_limits.maximum_string_bytes));
        if (max_key_bytes <= std::max(kMeshKeyPrefix.size(), kAudioKeyPrefix.size()) ||
            (has_manifest && max_key_bytes < kSceneManifestKey.size()))
        {
            return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                             "string budget too small for canonical scene chunk keys"));
        }
        const auto max_mesh_name =
            static_cast<std::uint32_t>(max_key_bytes - kMeshKeyPrefix.size());
        const auto max_audio_name =
            static_cast<std::uint32_t>(max_key_bytes - kAudioKeyPrefix.size());

        std::vector<std::string> mesh_names;
        std::vector<std::string> trigger_names;
        std::vector<std::string> tone_names;
        std::vector<std::string> patrol_npc_ids;
        std::uint64_t estimated_payload_bytes = 0U;

        auto charge_payload_bytes = [&](const std::uint64_t delta) -> bool {
            if (delta > container_limits.maximum_payload_bytes ||
                estimated_payload_bytes > container_limits.maximum_payload_bytes - delta)
            {
                return false;
            }
            estimated_payload_bytes += delta;
            return true;
        };

        CookedAssetPackage package{};
        package.chunks.reserve(static_cast<std::size_t>(total_chunks));

        // Validate non-chunk scene metadata too so programmatic callers cannot pass NaN/bad bounds.
        if (scene.spawn.has_value())
        {
            if (!IsValidCoordinate(scene.spawn->x) || !IsValidCoordinate(scene.spawn->y) ||
                !IsValidCoordinate(scene.spawn->z))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::NonFiniteValue, 0U,
                                                 "scene spawn coordinate is non-finite or out of bounds"));
            }
        }
        for (const Float3IR& wp : scene.waypoints)
        {
            if (!IsValidCoordinate(wp.x) || !IsValidCoordinate(wp.y) || !IsValidCoordinate(wp.z))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::NonFiniteValue, 0U,
                                                 "scene waypoint coordinate is non-finite or out of bounds"));
            }
        }
        for (const ProjectSceneTrigger& trigger : scene.triggers)
        {
            if (!IsValidCanonicalName(trigger.name, kProjectSceneHardLimits.maximum_name_bytes))
            {
                return std::unexpected(
                    MakeError(ProjectSceneErrorCode::InvalidName, 0U, "invalid trigger name"));
            }
            if (!InsertUniqueName(trigger_names, trigger.name))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName, 0U,
                                                 "duplicate trigger entity name"));
            }
            if (!IsValidCoordinate(trigger.position.x) || !IsValidCoordinate(trigger.position.y) ||
                !IsValidCoordinate(trigger.position.z) || !IsValidCoordinate(trigger.radius) ||
                !(trigger.radius > 0.0F))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds, 0U,
                                                 "invalid trigger position or radius"));
            }
        }

        if (const auto obj_ok = ValidateSceneObjectivesForCompile(scene.objectives); !obj_ok)
            return std::unexpected(obj_ok.error());

        for (const ScenePatrolSpec& patrol : scene.patrols)
        {
            if (!IsValidCanonicalName(patrol.npc_id, kProjectSceneHardLimits.maximum_name_bytes))
            {
                return std::unexpected(
                    MakeError(ProjectSceneErrorCode::InvalidName, 0U, "invalid patrol npc_id"));
            }
            if (!InsertUniqueName(patrol_npc_ids, patrol.npc_id))
            {
                return std::unexpected(
                    MakeError(ProjectSceneErrorCode::DuplicateName, 0U, "duplicate patrol npc_id"));
            }
            if (!std::isfinite(patrol.speed))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::NonFiniteValue, 0U,
                                                 "patrol speed must be finite"));
            }
            if (!(patrol.speed > 0.0F) || patrol.speed > kProjectSceneMaxPatrolSpeed)
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds, 0U,
                                                 "patrol speed outside supported range"));
            }
            if (patrol.waypoints.empty())
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidArgumentCount, 0U,
                                                 "patrol requires at least one waypoint"));
            }
            if (patrol.waypoints.size() > static_cast<std::size_t>(kProjectSceneMaxPatrolWaypoints))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                                 "patrol waypoint count exceeds budget"));
            }
            for (const Float3IR& wp : patrol.waypoints)
            {
                if (!IsValidCoordinate(wp.x) || !IsValidCoordinate(wp.y) || !IsValidCoordinate(wp.z))
                {
                    return std::unexpected(MakeError(ProjectSceneErrorCode::NonFiniteValue, 0U,
                                                     "patrol waypoint coordinate is non-finite or out of bounds"));
                }
            }
        }

        for (const ProjectSceneBox& box : scene.boxes)
        {
            if (container_limits.maximum_elements_per_vector < 12U || !charge_payload_bytes(360ULL))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                                 "compiled box mesh exceeds container budget"));
            }
            if (!IsValidCanonicalName(box.name, max_mesh_name))
            {
                return std::unexpected(
                    MakeError(ProjectSceneErrorCode::InvalidName, 0U, "invalid box name"));
            }
            if (!InsertUniqueName(mesh_names, box.name))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName, 0U,
                                                 "duplicate geometry entity name"));
            }
            if (!IsValidCoordinate(box.minimum.x) || !IsValidCoordinate(box.minimum.y) ||
                !IsValidCoordinate(box.minimum.z) || !IsValidCoordinate(box.maximum.x) ||
                !IsValidCoordinate(box.maximum.y) || !IsValidCoordinate(box.maximum.z))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::NonFiniteValue, 0U,
                                                 "box coordinate is non-finite or out of bounds"));
            }
            if (!(box.minimum.x < box.maximum.x && box.minimum.y < box.maximum.y &&
                  box.minimum.z < box.maximum.z))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds, 0U,
                                                 "box minimum must be strictly less than maximum"));
            }
            std::string key;
            key.reserve(kMeshKeyPrefix.size() + box.name.size());
            key.append(kMeshKeyPrefix);
            key.append(box.name);
            package.chunks.push_back(CookedAssetChunk{
                .key = std::move(key),
                .payload = BuildBoxSpatialMesh(box),
            });
        }

        for (const ProjectSceneFloor& floor : scene.floors)
        {
            if (container_limits.maximum_elements_per_vector < 4U || !charge_payload_bytes(144ULL))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                                 "compiled floor mesh exceeds container budget"));
            }
            if (!IsValidCanonicalName(floor.name, max_mesh_name))
            {
                return std::unexpected(
                    MakeError(ProjectSceneErrorCode::InvalidName, 0U, "invalid floor name"));
            }
            if (!InsertUniqueName(mesh_names, floor.name))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName, 0U,
                                                 "duplicate geometry entity name"));
            }
            if (!IsValidCoordinate(floor.min_x) || !IsValidCoordinate(floor.min_y) ||
                !IsValidCoordinate(floor.max_x) || !IsValidCoordinate(floor.max_y) ||
                !IsValidCoordinate(floor.z))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::NonFiniteValue, 0U,
                                                 "floor coordinate is non-finite or out of bounds"));
            }
            if (!(floor.min_x < floor.max_x && floor.min_y < floor.max_y))
            {
                return std::unexpected(
                    MakeError(ProjectSceneErrorCode::InvalidBounds, 0U,
                              "floor minimum XY must be strictly less than maximum XY"));
            }
            std::string key;
            key.reserve(kMeshKeyPrefix.size() + floor.name.size());
            key.append(kMeshKeyPrefix);
            key.append(floor.name);
            package.chunks.push_back(CookedAssetChunk{
                .key = std::move(key),
                .payload = BuildFloorSpatialMesh(floor),
            });
        }

        for (const ProjectSceneRamp& ramp : scene.ramps)
        {
            if (container_limits.maximum_elements_per_vector < 4U || !charge_payload_bytes(144ULL))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                                 "compiled ramp mesh exceeds container budget"));
            }
            if (!IsValidCanonicalName(ramp.name, max_mesh_name))
            {
                return std::unexpected(
                    MakeError(ProjectSceneErrorCode::InvalidName, 0U, "invalid ramp name"));
            }
            if (!InsertUniqueName(mesh_names, ramp.name))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName, 0U,
                                                 "duplicate geometry entity name"));
            }
            if (!IsValidCoordinate(ramp.min_x) || !IsValidCoordinate(ramp.min_y) ||
                !IsValidCoordinate(ramp.max_x) || !IsValidCoordinate(ramp.max_y) ||
                !IsValidCoordinate(ramp.z0) || !IsValidCoordinate(ramp.z1))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::NonFiniteValue, 0U,
                                                 "ramp coordinate is non-finite or out of bounds"));
            }
            if (!(ramp.min_x < ramp.max_x && ramp.min_y < ramp.max_y))
            {
                return std::unexpected(
                    MakeError(ProjectSceneErrorCode::InvalidBounds, 0U,
                              "ramp minimum XY must be strictly less than maximum XY"));
            }
            std::string key;
            key.reserve(kMeshKeyPrefix.size() + ramp.name.size());
            key.append(kMeshKeyPrefix);
            key.append(ramp.name);
            package.chunks.push_back(CookedAssetChunk{
                .key = std::move(key),
                .payload = BuildRampSpatialMesh(ramp),
            });
        }

        for (const SceneCoverSpec& cover : scene.covers)
        {
            if (container_limits.maximum_elements_per_vector < 12U || !charge_payload_bytes(360ULL))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                                 "compiled cover mesh exceeds container budget"));
            }
            if (!IsValidCoverHeight(cover.height))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidDirectiveValue, 0U,
                                                 "invalid cover height classification"));
            }
            if (!IsValidCanonicalName(cover.id, max_mesh_name))
            {
                return std::unexpected(
                    MakeError(ProjectSceneErrorCode::InvalidName, 0U, "invalid cover id"));
            }
            if (!InsertUniqueName(mesh_names, cover.id))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName, 0U,
                                                 "duplicate geometry entity name"));
            }
            if (!IsValidCoordinate(cover.minimum.x) || !IsValidCoordinate(cover.minimum.y) ||
                !IsValidCoordinate(cover.minimum.z) || !IsValidCoordinate(cover.maximum.x) ||
                !IsValidCoordinate(cover.maximum.y) || !IsValidCoordinate(cover.maximum.z))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::NonFiniteValue, 0U,
                                                 "cover coordinate is non-finite or out of bounds"));
            }
            if (!(cover.minimum.x < cover.maximum.x && cover.minimum.y < cover.maximum.y &&
                  cover.minimum.z < cover.maximum.z))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds, 0U,
                                                 "cover minimum must be strictly less than maximum"));
            }
            const ProjectSceneBox cover_box{
                .name = cover.id,
                .minimum = cover.minimum,
                .maximum = cover.maximum,
            };
            std::string key;
            key.reserve(kMeshKeyPrefix.size() + cover.id.size());
            key.append(kMeshKeyPrefix);
            key.append(cover.id);
            package.chunks.push_back(CookedAssetChunk{
                .key = std::move(key),
                .payload = BuildBoxSpatialMesh(cover_box),
            });
        }

        for (const ProjectSceneTone& tone : scene.tones)
        {
            if (!IsValidCanonicalName(tone.name, max_audio_name))
            {
                return std::unexpected(
                    MakeError(ProjectSceneErrorCode::InvalidName, 0U, "invalid tone name"));
            }
            if (!InsertUniqueName(tone_names, tone.name))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::DuplicateName, 0U,
                                                 "duplicate tone entity name"));
            }
            const auto sample_count =
                ComputeToneSampleCount(tone.sample_rate_hz, tone.duration_ms, 0U);
            if (!sample_count.has_value())
                return std::unexpected(sample_count.error());
            if (*sample_count > static_cast<std::uint64_t>(container_limits.maximum_elements_per_vector) ||
                *sample_count > static_cast<std::uint64_t>(kProjectSceneHardLimits.maximum_tone_samples) ||
                !charge_payload_bytes((*sample_count * 2ULL) + 30ULL))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                                 "tone sample count exceeds container budget"));
            }
            if (!std::isfinite(tone.frequency_hz) || !(tone.frequency_hz > 0.0F) ||
                static_cast<double>(tone.frequency_hz) > 0.5 * static_cast<double>(tone.sample_rate_hz))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::InvalidBounds, 0U,
                                                 "tone frequency must be in (0, sample_rate/2]"));
            }
            std::string key;
            key.reserve(kAudioKeyPrefix.size() + tone.name.size());
            key.append(kAudioKeyPrefix);
            key.append(tone.name);
            package.chunks.push_back(CookedAssetChunk{
                .key = std::move(key),
                .payload = SynthesizeTonePcm16(tone, static_cast<std::size_t>(*sample_count)),
            });
        }

        if (has_manifest)
        {
            CookedSceneManifestIR manifest{};
            std::uint64_t manifest_wire_bytes = 21ULL;
            if (scene.spawn.has_value())
            {
                manifest.has_spawn = true;
                manifest.spawn = Float3IR{
                    CanonicalZero(scene.spawn->x),
                    CanonicalZero(scene.spawn->y),
                    CanonicalZero(scene.spawn->z),
                };
                manifest_wire_bytes += 12ULL;
            }

            manifest.triggers.reserve(scene.triggers.size());
            for (const ProjectSceneTrigger& trig : scene.triggers)
            {
                if (trig.name.size() > max_key_bytes)
                {
                    return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                                     "trigger name exceeds container string limit"));
                }
                manifest_wire_bytes += 20ULL + trig.name.size();
                manifest.triggers.push_back(CookedSceneTriggerIR{
                    .name = trig.name,
                    .position = Float3IR{
                        CanonicalZero(trig.position.x),
                        CanonicalZero(trig.position.y),
                        CanonicalZero(trig.position.z),
                    },
                    .radius = CanonicalZero(trig.radius),
                });
            }

            manifest.covers.reserve(scene.covers.size());
            for (const SceneCoverSpec& cov : scene.covers)
            {
                if (cov.id.size() > max_key_bytes)
                {
                    return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                                     "cover id exceeds container string limit"));
                }
                manifest_wire_bytes += 29ULL + cov.id.size();
                manifest.covers.push_back(CookedSceneCoverIR{
                    .id = cov.id,
                    .minimum = Float3IR{
                        CanonicalZero(cov.minimum.x),
                        CanonicalZero(cov.minimum.y),
                        CanonicalZero(cov.minimum.z),
                    },
                    .maximum = Float3IR{
                        CanonicalZero(cov.maximum.x),
                        CanonicalZero(cov.maximum.y),
                        CanonicalZero(cov.maximum.z),
                    },
                    .height = cov.height == SceneCoverHeight::High ? CookedCoverHeight::High
                                                                   : CookedCoverHeight::Low,
                });
            }

            manifest.objectives.reserve(scene.objectives.size());
            for (const SceneObjectiveSpec& obj : scene.objectives)
            {
                if (obj.id.size() > max_key_bytes || obj.prerequisite_id.size() > max_key_bytes)
                {
                    return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                                     "objective id exceeds container string limit"));
                }
                manifest_wire_bytes += 18ULL + obj.id.size() + obj.prerequisite_id.size();
                CookedObjectiveKind cooked_kind = CookedObjectiveKind::Reach;
                switch (obj.kind)
                {
                case SceneObjectiveKind::Reach:
                    cooked_kind = CookedObjectiveKind::Reach;
                    break;
                case SceneObjectiveKind::Neutralize:
                    cooked_kind = CookedObjectiveKind::Neutralize;
                    break;
                case SceneObjectiveKind::Survive:
                    cooked_kind = CookedObjectiveKind::Survive;
                    break;
                case SceneObjectiveKind::Interact:
                    cooked_kind = CookedObjectiveKind::Interact;
                    break;
                }
                manifest.objectives.push_back(CookedSceneObjectiveIR{
                    .id = obj.id,
                    .kind = cooked_kind,
                    .required = obj.required,
                    .phase = obj.phase,
                    .prerequisite_id = obj.prerequisite_id,
                    .time_limit_seconds = CanonicalZero(obj.time_limit_seconds),
                });
            }

            manifest.patrols.reserve(scene.patrols.size());
            for (const ScenePatrolSpec& patrol : scene.patrols)
            {
                if (patrol.npc_id.size() > max_key_bytes)
                {
                    return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                                     "patrol npc_id exceeds container string limit"));
                }
                manifest_wire_bytes += 12ULL + patrol.npc_id.size() + patrol.waypoints.size() * 12ULL;
                std::vector<Float3IR> wps;
                wps.reserve(patrol.waypoints.size());
                for (const Float3IR& wp : patrol.waypoints)
                {
                    wps.push_back(Float3IR{
                        CanonicalZero(wp.x),
                        CanonicalZero(wp.y),
                        CanonicalZero(wp.z),
                    });
                }
                manifest.patrols.push_back(CookedScenePatrolIR{
                    .npc_id = patrol.npc_id,
                    .speed = CanonicalZero(patrol.speed),
                    .waypoints = std::move(wps),
                });
            }

            manifest.waypoints.reserve(scene.waypoints.size());
            manifest_wire_bytes += scene.waypoints.size() * 12ULL;
            for (const Float3IR& wp : scene.waypoints)
            {
                manifest.waypoints.push_back(Float3IR{
                    CanonicalZero(wp.x),
                    CanonicalZero(wp.y),
                    CanonicalZero(wp.z),
                });
            }

            if (!charge_payload_bytes(manifest_wire_bytes))
            {
                return std::unexpected(MakeError(ProjectSceneErrorCode::BudgetExceeded, 0U,
                                                 "compiled scene manifest exceeds container byte budget"));
            }

            package.chunks.push_back(CookedAssetChunk{
                .key = std::string(kSceneManifestKey),
                .payload = std::move(manifest),
            });
        }

        // Canonical deterministic order matching OOCOOK01 directory ordering.
        std::sort(package.chunks.begin(), package.chunks.end(),
                  [](const CookedAssetChunk& left, const CookedAssetChunk& right) {
                      const auto left_kind = static_cast<std::uint8_t>(CookedChunkKindOf(left.payload));
                      const auto right_kind = static_cast<std::uint8_t>(CookedChunkKindOf(right.payload));
                      if (left_kind != right_kind)
                          return left_kind < right_kind;
                      return left.key < right.key;
                  });

        return package;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(ProjectSceneErrorCode::AllocationFailed, 0U,
                                         "allocation failed compiling project scene package"));
    }
}
} // namespace omega::asset
