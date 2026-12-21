#include "omega/content/agent_appearance.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace omega::content
{
namespace
{
constexpr std::size_t kMaxTextInputBytes = 1024U * 1024U;
constexpr std::size_t kMaxSerializedBytes = 256U;
constexpr std::size_t kFallbackHeadCount = 12U;
constexpr std::size_t kSkinToneSlots = 4U;

[[nodiscard]] constexpr char ToLowerAscii(const char ch) noexcept
{
    if (ch >= 'A' && ch <= 'Z')
        return static_cast<char>(ch - 'A' + 'a');
    return ch;
}

[[nodiscard]] constexpr char ToUpperAscii(const char ch) noexcept
{
    if (ch >= 'a' && ch <= 'z')
        return static_cast<char>(ch - 'a' + 'A');
    return ch;
}

[[nodiscard]] constexpr bool IsAsciiSpace(const char ch) noexcept
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f';
}

[[nodiscard]] constexpr std::string_view TrimAscii(std::string_view view) noexcept
{
    while (!view.empty() && IsAsciiSpace(view.front()))
        view.remove_prefix(1U);
    while (!view.empty() && IsAsciiSpace(view.back()))
        view.remove_suffix(1U);
    return view;
}

[[nodiscard]] constexpr bool AsciiCaseEqual(
    const std::string_view left, const std::string_view right) noexcept
{
    if (left.size() != right.size())
        return false;
    for (std::size_t i = 0U; i < left.size(); ++i)
    {
        if (ToLowerAscii(left[i]) != ToLowerAscii(right[i]))
            return false;
    }
    return true;
}

[[nodiscard]] constexpr bool AsciiStartsWithCaseInsensitive(
    const std::string_view value, const std::string_view prefix) noexcept
{
    if (value.size() < prefix.size())
        return false;
    for (std::size_t i = 0U; i < prefix.size(); ++i)
    {
        if (ToLowerAscii(value[i]) != ToLowerAscii(prefix[i]))
            return false;
    }
    return true;
}

[[nodiscard]] std::uint8_t ClampIndex(const std::uint8_t value, const std::size_t count) noexcept
{
    if (count == 0U)
        return 0U;
    const std::size_t max_index = std::min<std::size_t>(count - 1U, 255U);
    return static_cast<std::uint8_t>(std::min<std::size_t>(value, max_index));
}

[[nodiscard]] std::uint8_t WrapStep(
    const std::uint8_t current, const std::size_t count, const int direction) noexcept
{
    if (count <= 1U)
        return 0U;
    const std::size_t capped_count = std::min<std::size_t>(count, 256U);
    const std::size_t cur = std::min<std::size_t>(current, capped_count - 1U);
    if (direction < 0)
        return static_cast<std::uint8_t>((cur + capped_count - 1U) % capped_count);
    return static_cast<std::uint8_t>((cur + 1U) % capped_count);
}

[[nodiscard]] std::uint32_t NextRandomU32(std::uint32_t& seed) noexcept
{
    if (seed == 0U)
        seed = 0x9E3779B9U;
    seed ^= seed << 13U;
    seed ^= seed >> 17U;
    seed ^= seed << 5U;
    return seed;
}

[[nodiscard]] std::uint8_t RandomIndex(std::uint32_t& seed, const std::size_t count) noexcept
{
    if (count <= 1U)
        return 0U;
    const std::size_t capped_count = std::min<std::size_t>(count, 256U);
    return static_cast<std::uint8_t>(NextRandomU32(seed) % static_cast<std::uint32_t>(capped_count));
}

[[nodiscard]] std::size_t AvailableBodyShapeCount(const AgentCustomizationCatalog& catalog) noexcept
{
    if (!catalog.available)
        return 3U;
    if (catalog.body_shape_bon_stems.empty())
        return 1U;
    return std::min<std::size_t>(catalog.body_shape_bon_stems.size(), 3U);
}

[[nodiscard]] std::size_t CollectValidSkinTones(
    const AgentGenderCatalog& gender_catalog,
    std::array<std::uint8_t, kSkinToneSlots>& out_tones) noexcept
{
    std::size_t count = 0U;
    for (std::size_t t = 0U; t < kSkinToneSlots; ++t)
    {
        if (!gender_catalog.face_tdx_by_tone[t].empty() ||
            !gender_catalog.neck_tdx_by_tone[t].empty() ||
            !gender_catalog.hand_tdx_by_tone[t].empty())
        {
            out_tones[count++] = static_cast<std::uint8_t>(t);
        }
    }
    return count;
}

[[nodiscard]] bool ParseAsciiInt(const std::string_view token, int& out_value) noexcept
{
    std::string_view trimmed = TrimAscii(token);
    if (trimmed.empty())
        return false;
    if (trimmed.front() == '+')
    {
        trimmed.remove_prefix(1U);
        if (trimmed.empty() || trimmed.front() < '0' || trimmed.front() > '9')
            return false;
    }
    int parsed = 0;
    const auto [ptr, ec] =
        std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), parsed);
    if (ec != std::errc{} || ptr != trimmed.data() + trimmed.size())
        return false;
    out_value = parsed;
    return true;
}

[[nodiscard]] bool ParseAsciiU8(const std::string_view token, std::uint8_t& out_value) noexcept
{
    if (token.empty())
        return false;
    for (const char ch : token)
    {
        if (ch < '0' || ch > '9')
            return false;
    }
    unsigned int parsed = 0U;
    const auto [ptr, ec] =
        std::from_chars(token.data(), token.data() + token.size(), parsed);
    if (ec != std::errc{} || ptr != token.data() + token.size() || parsed > 255U)
        return false;
    out_value = static_cast<std::uint8_t>(parsed);
    return true;
}

[[nodiscard]] bool ParseAsciiFloat(const std::string_view token, float& out_value) noexcept
{
    std::string_view trimmed = TrimAscii(token);
    if (trimmed.empty())
        return false;
    if (trimmed.front() == '+')
    {
        trimmed.remove_prefix(1U);
        if (trimmed.empty() || ((trimmed.front() < '0' || trimmed.front() > '9') &&
                                trimmed.front() != '.'))
        {
            return false;
        }
    }
    float parsed = 0.0F;
    const auto [ptr, ec] =
        std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), parsed);
    if (ec != std::errc{} || ptr != trimmed.data() + trimmed.size() || !std::isfinite(parsed))
        return false;
    out_value = parsed;
    return true;
}

[[nodiscard]] bool ParseWhitespaceFloats(
    const std::string_view field, float* out_values, const std::size_t expected_count) noexcept
{
    std::size_t pos = 0U;
    std::size_t parsed_count = 0U;
    while (pos < field.size())
    {
        while (pos < field.size() && IsAsciiSpace(field[pos]))
            ++pos;
        if (pos >= field.size())
            break;
        const std::size_t start = pos;
        while (pos < field.size() && !IsAsciiSpace(field[pos]))
            ++pos;
        if (parsed_count >= expected_count)
            return false;
        if (!ParseAsciiFloat(field.substr(start, pos - start), out_values[parsed_count]))
            return false;
        ++parsed_count;
    }
    return parsed_count == expected_count;
}

[[nodiscard]] std::string_view BodyShapeDisplayName(
    const AgentBodyShape shape, const AgentCustomizationCatalog& catalog) noexcept
{
    const auto idx = static_cast<std::size_t>(shape);
    if (catalog.available && idx < catalog.body_shape_bon_stems.size())
    {
        const std::string_view bon = catalog.body_shape_bon_stems[idx];
        if (bon.empty())
            return "STANDARD";
        if (AsciiCaseEqual(bon, "PC_JACKED"))
            return "MUSCULAR";
        if (AsciiCaseEqual(bon, "PC_SKINNY"))
            return "LEAN";
    }
    switch (shape)
    {
    case AgentBodyShape::Standard:
        return "STANDARD";
    case AgentBodyShape::Muscular:
        return "MUSCULAR";
    case AgentBodyShape::Lean:
        return "LEAN";
    }
    return "STANDARD";
}

[[nodiscard]] std::string SanitizeUpperAsciiToken(const std::string_view raw)
{
    std::string out;
    out.reserve(raw.size());
    for (const char ch : raw)
    {
        if (ch >= 'a' && ch <= 'z')
            out.push_back(ToUpperAscii(ch));
        else if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == ' ')
            out.push_back(ch);
        else if (ch == '_' || ch == '-')
            out.push_back(' ');
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    std::size_t lead = 0U;
    while (lead < out.size() && out[lead] == ' ')
        ++lead;
    if (lead > 0U)
        out.erase(0U, lead);
    return out;
}

[[nodiscard]] std::string ExtractEyeColorTag(const std::string_view stem)
{
    if (stem.size() < 11U)
        return {};
    std::string_view tail = stem.substr(10U);
    if (!tail.empty() && tail.back() >= '0' && tail.back() <= '9')
        tail.remove_suffix(1U);
    return SanitizeUpperAsciiToken(tail);
}

[[nodiscard]] bool IsNoneTokenStem(const std::string_view stem) noexcept
{
    if (stem.empty())
        return true;
    return stem.find("_NONE") != std::string_view::npos;
}
} // namespace

AgentAppearanceSpec NormalizeAgentAppearance(
    const AgentAppearanceSpec& spec, const AgentCustomizationCatalog& catalog) noexcept
{
    AgentAppearanceSpec out = spec;

    const auto raw_gender = static_cast<std::uint8_t>(out.gender);
    out.gender = (raw_gender == 1U) ? AgentGender::Female : AgentGender::Male;

    if (!catalog.available)
    {
        const auto raw_body = static_cast<std::uint8_t>(out.body_shape);
        out.body_shape = (raw_body <= 2U) ? static_cast<AgentBodyShape>(raw_body)
                                          : AgentBodyShape::Standard;
        out.skin_tone = static_cast<std::uint8_t>(std::min<std::uint8_t>(out.skin_tone, 3U));
        return out;
    }

    std::size_t g_idx = (out.gender == AgentGender::Female) ? 1U : 0U;
    if (catalog.genders[g_idx].base_skl_stem.empty())
    {
        const std::size_t alt = 1U - g_idx;
        if (!catalog.genders[alt].base_skl_stem.empty())
        {
            g_idx = alt;
            out.gender = (g_idx == 1U) ? AgentGender::Female : AgentGender::Male;
        }
    }

    const AgentGenderCatalog& gc = catalog.genders[g_idx];
    const std::size_t body_count = AvailableBodyShapeCount(catalog);
    const auto raw_body = static_cast<std::uint8_t>(out.body_shape);
    out.body_shape = static_cast<AgentBodyShape>(ClampIndex(raw_body, body_count));

    std::array<std::uint8_t, kSkinToneSlots> valid_tones{};
    const std::size_t valid_tone_count = CollectValidSkinTones(gc, valid_tones);
    if (valid_tone_count == 0U)
    {
        out.skin_tone = 0U;
        out.face_index = 0U;
    }
    else
    {
        bool found_tone = false;
        for (std::size_t i = 0U; i < valid_tone_count; ++i)
        {
            if (valid_tones[i] == out.skin_tone)
            {
                found_tone = true;
                break;
            }
        }
        if (!found_tone)
        {
            std::uint8_t clamped_tone = valid_tones[0U];
            for (std::size_t i = 0U; i < valid_tone_count; ++i)
            {
                if (valid_tones[i] <= out.skin_tone)
                    clamped_tone = valid_tones[i];
            }
            out.skin_tone = clamped_tone;
        }
        out.face_index = ClampIndex(out.face_index, gc.face_tdx_by_tone[out.skin_tone].size());
    }

    out.hair_style = ClampIndex(out.hair_style, gc.hair_styles.size());
    if (!gc.hair_styles.empty())
    {
        out.hair_color =
            ClampIndex(out.hair_color, gc.hair_styles[out.hair_style].color_tdx_stems.size());
    }
    else
    {
        out.hair_color = 0U;
    }

    out.eye_color = ClampIndex(out.eye_color, gc.eye_tdx_stems.size());
    out.beard_index = ClampIndex(out.beard_index, gc.beard_tdx_stems.size());
    out.makeup_index = ClampIndex(out.makeup_index, gc.makeup_tdx_stems.size());
    out.hat_index = ClampIndex(out.hat_index, gc.hats.size());
    out.eyewear_index = ClampIndex(out.eyewear_index, gc.eyewear.size());
    out.shirt_index = ClampIndex(out.shirt_index, gc.shirts.size());
    out.vest_index = ClampIndex(out.vest_index, gc.vests.size());
    out.pants_index = ClampIndex(out.pants_index, gc.pants.size());
    out.boots_index = ClampIndex(out.boots_index, gc.boots.size());
    return out;
}

std::optional<AgentAppearanceSpec> StepAgentAppearanceControl(
    const AgentAppearanceSpec& spec,
    const AgentCustomizationCatalog& catalog,
    const std::string_view control_identifier,
    const int direction,
    std::uint32_t& randomize_seed) noexcept
{
    const std::string_view ctrl = TrimAscii(control_identifier);
    if (ctrl.empty())
        return std::nullopt;

    AgentAppearanceSpec next = NormalizeAgentAppearance(spec, catalog);
    const std::size_t g_idx = (next.gender == AgentGender::Female) ? 1U : 0U;
    const AgentGenderCatalog& gc = catalog.genders[g_idx];

    if (AsciiCaseEqual(ctrl, "gender"))
    {
        const AgentGender target =
            (next.gender == AgentGender::Male) ? AgentGender::Female : AgentGender::Male;
        const std::size_t target_idx = (target == AgentGender::Female) ? 1U : 0U;
        if (!catalog.available || !catalog.genders[target_idx].base_skl_stem.empty())
            next.gender = target;
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "randomize"))
    {
        const AgentAppearanceSpec original = next;
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            const std::size_t body_count = AvailableBodyShapeCount(catalog);
            next.body_shape =
                static_cast<AgentBodyShape>(RandomIndex(randomize_seed, body_count));

            if (catalog.available)
            {
                std::array<std::uint8_t, kSkinToneSlots> valid_tones{};
                const std::size_t tone_count = CollectValidSkinTones(gc, valid_tones);
                if (tone_count > 0U)
                {
                    next.skin_tone = valid_tones[RandomIndex(randomize_seed, tone_count)];
                    next.face_index = RandomIndex(
                        randomize_seed, gc.face_tdx_by_tone[next.skin_tone].size());
                }
                else
                {
                    next.skin_tone = 0U;
                    next.face_index = 0U;
                }

                next.hair_style = RandomIndex(randomize_seed, gc.hair_styles.size());
                if (!gc.hair_styles.empty())
                {
                    next.hair_color = RandomIndex(
                        randomize_seed, gc.hair_styles[next.hair_style].color_tdx_stems.size());
                }
                else
                {
                    next.hair_color = 0U;
                }
                next.eye_color = RandomIndex(randomize_seed, gc.eye_tdx_stems.size());
                next.beard_index = RandomIndex(randomize_seed, gc.beard_tdx_stems.size());
                next.makeup_index = RandomIndex(randomize_seed, gc.makeup_tdx_stems.size());
                next.hat_index = RandomIndex(randomize_seed, gc.hats.size());
                next.eyewear_index = RandomIndex(randomize_seed, gc.eyewear.size());
                next.shirt_index = RandomIndex(randomize_seed, gc.shirts.size());
                next.vest_index = RandomIndex(randomize_seed, gc.vests.size());
                next.pants_index = RandomIndex(randomize_seed, gc.pants.size());
                next.boots_index = RandomIndex(randomize_seed, gc.boots.size());
            }
            else
            {
                next.skin_tone = RandomIndex(randomize_seed, kSkinToneSlots);
                next.face_index = RandomIndex(randomize_seed, kFallbackHeadCount);
            }

            next = NormalizeAgentAppearance(next, catalog);
            if (next != original)
                break;
        }
        return next;
    }

    if (AsciiCaseEqual(ctrl, "body") || AsciiCaseEqual(ctrl, "bodyshape"))
    {
        const std::size_t body_count = AvailableBodyShapeCount(catalog);
        next.body_shape = static_cast<AgentBodyShape>(
            WrapStep(static_cast<std::uint8_t>(next.body_shape), body_count, direction));
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "skintone"))
    {
        if (!catalog.available)
        {
            next.skin_tone = WrapStep(next.skin_tone, kSkinToneSlots, direction);
            return next;
        }
        std::array<std::uint8_t, kSkinToneSlots> valid_tones{};
        const std::size_t tone_count = CollectValidSkinTones(gc, valid_tones);
        if (tone_count > 1U)
        {
            std::size_t pos = 0U;
            for (std::size_t i = 0U; i < tone_count; ++i)
            {
                if (valid_tones[i] == next.skin_tone)
                {
                    pos = i;
                    break;
                }
            }
            const std::size_t stepped = (direction < 0)
                                            ? ((pos + tone_count - 1U) % tone_count)
                                            : ((pos + 1U) % tone_count);
            next.skin_tone = valid_tones[stepped];
        }
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "head") || AsciiCaseEqual(ctrl, "face") ||
        AsciiCaseEqual(ctrl, "faceshape"))
    {
        const std::size_t face_count = catalog.available
                                           ? gc.face_tdx_by_tone[next.skin_tone].size()
                                           : kFallbackHeadCount;
        next.face_index = WrapStep(next.face_index, face_count, direction);
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "hairstyle"))
    {
        if (catalog.available)
            next.hair_style = WrapStep(next.hair_style, gc.hair_styles.size(), direction);
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "haircolor"))
    {
        if (catalog.available && next.hair_style < gc.hair_styles.size())
        {
            next.hair_color = WrapStep(
                next.hair_color, gc.hair_styles[next.hair_style].color_tdx_stems.size(), direction);
        }
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "eyecolor"))
    {
        if (catalog.available)
            next.eye_color = WrapStep(next.eye_color, gc.eye_tdx_stems.size(), direction);
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "makeup"))
    {
        if (catalog.available)
            next.makeup_index = WrapStep(next.makeup_index, gc.makeup_tdx_stems.size(), direction);
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "beard"))
    {
        if (catalog.available)
            next.beard_index = WrapStep(next.beard_index, gc.beard_tdx_stems.size(), direction);
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "hat"))
    {
        if (catalog.available)
            next.hat_index = WrapStep(next.hat_index, gc.hats.size(), direction);
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "eyewear"))
    {
        if (catalog.available)
            next.eyewear_index = WrapStep(next.eyewear_index, gc.eyewear.size(), direction);
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "shirt"))
    {
        if (catalog.available)
            next.shirt_index = WrapStep(next.shirt_index, gc.shirts.size(), direction);
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "vest"))
    {
        if (catalog.available)
            next.vest_index = WrapStep(next.vest_index, gc.vests.size(), direction);
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "pants"))
    {
        if (catalog.available)
            next.pants_index = WrapStep(next.pants_index, gc.pants.size(), direction);
        return NormalizeAgentAppearance(next, catalog);
    }

    if (AsciiCaseEqual(ctrl, "boots"))
    {
        if (catalog.available)
            next.boots_index = WrapStep(next.boots_index, gc.boots.size(), direction);
        return NormalizeAgentAppearance(next, catalog);
    }

    return std::nullopt;
}

AgentCameraZone CameraZoneForAgentControl(const std::string_view control_identifier) noexcept
{
    const std::string_view ctrl = TrimAscii(control_identifier);
    if (AsciiCaseEqual(ctrl, "head") || AsciiCaseEqual(ctrl, "face") ||
        AsciiCaseEqual(ctrl, "faceshape") || AsciiCaseEqual(ctrl, "hairstyle") ||
        AsciiCaseEqual(ctrl, "haircolor") || AsciiCaseEqual(ctrl, "eyecolor") ||
        AsciiCaseEqual(ctrl, "makeup") || AsciiCaseEqual(ctrl, "beard") ||
        AsciiCaseEqual(ctrl, "hat") || AsciiCaseEqual(ctrl, "eyewear"))
    {
        return AgentCameraZone::Head;
    }
    if (AsciiCaseEqual(ctrl, "shirt") || AsciiCaseEqual(ctrl, "vest"))
        return AgentCameraZone::UpperBody;
    if (AsciiCaseEqual(ctrl, "pants") || AsciiCaseEqual(ctrl, "boots"))
        return AgentCameraZone::LowerBody;
    return AgentCameraZone::FullBody;
}

std::string FormatAgentAppearanceTraitReadout(
    const AgentAppearanceSpec& spec,
    const AgentCustomizationCatalog& catalog,
    const std::string_view focused_control)
{
    const AgentAppearanceSpec norm = NormalizeAgentAppearance(spec, catalog);
    const std::size_t g_idx = (norm.gender == AgentGender::Female) ? 1U : 0U;
    const AgentGenderCatalog& gc = catalog.genders[g_idx];
    const std::string_view ctrl = TrimAscii(focused_control);

    auto format_mesh_slot = [](const std::string_view prefix,
                               const std::uint8_t index,
                               const std::vector<AgentMeshTexOption>& options,
                               const bool index_zero_is_none) -> std::string {
        if (options.empty())
            return std::string(prefix) + ": NONE";
        const std::size_t idx = std::min<std::size_t>(index, options.size() - 1U);
        if (index_zero_is_none && idx == 0U && options[0U].skm_stem.empty())
            return std::string(prefix) + ": NONE";
        std::string out(prefix);
        out += " ";
        out += std::to_string(idx + 1U);
        out += "/";
        out += std::to_string(options.size());
        if (!options[idx].label.empty() && !AsciiCaseEqual(options[idx].label, "NONE"))
        {
            out += " (";
            out += SanitizeUpperAsciiToken(options[idx].label);
            out += ")";
        }
        return out;
    };

    if (AsciiCaseEqual(ctrl, "skintone") || AsciiCaseEqual(ctrl, "head") ||
        AsciiCaseEqual(ctrl, "face") || AsciiCaseEqual(ctrl, "faceshape"))
    {
        std::array<std::uint8_t, kSkinToneSlots> valid_tones{};
        const std::size_t tone_count =
            catalog.available ? CollectValidSkinTones(gc, valid_tones) : kSkinToneSlots;
        std::size_t tone_ordinal = 1U;
        if (catalog.available && tone_count > 0U)
        {
            for (std::size_t i = 0U; i < tone_count; ++i)
            {
                if (valid_tones[i] == norm.skin_tone)
                {
                    tone_ordinal = i + 1U;
                    break;
                }
            }
        }
        else
        {
            tone_ordinal = static_cast<std::size_t>(norm.skin_tone) + 1U;
        }
        const std::size_t face_count = catalog.available
                                           ? gc.face_tdx_by_tone[norm.skin_tone].size()
                                           : kFallbackHeadCount;
        std::string out = "SKIN TONE ";
        out += std::to_string(tone_ordinal);
        out += "/";
        out += std::to_string(std::max<std::size_t>(tone_count, 1U));
        out += "  //  FACE ";
        out += std::to_string(face_count > 0U ? static_cast<std::size_t>(norm.face_index) + 1U : 0U);
        out += "/";
        out += std::to_string(face_count);
        return out;
    }

    if (AsciiCaseEqual(ctrl, "hairstyle") || AsciiCaseEqual(ctrl, "haircolor"))
    {
        if (!catalog.available || gc.hair_styles.empty())
            return "HAIR STYLE 1/1";
        const AgentHairOption& hopt = gc.hair_styles[norm.hair_style];
        std::string out = "HAIR STYLE ";
        out += std::to_string(static_cast<std::size_t>(norm.hair_style) + 1U);
        out += "/";
        out += std::to_string(gc.hair_styles.size());
        if (hopt.hair_skm.empty() && hopt.hat_hair_skm.empty())
        {
            out += " (NONE)";
            return out;
        }
        if (!hopt.color_tdx_stems.empty())
        {
            out += "  //  COLOR ";
            out += std::to_string(static_cast<std::size_t>(norm.hair_color) + 1U);
            out += "/";
            out += std::to_string(hopt.color_tdx_stems.size());
        }
        return out;
    }

    if (AsciiCaseEqual(ctrl, "eyecolor"))
    {
        if (!catalog.available || gc.eye_tdx_stems.empty())
            return "EYE COLOR 1/1";
        std::string out = "EYE COLOR ";
        out += std::to_string(static_cast<std::size_t>(norm.eye_color) + 1U);
        out += "/";
        out += std::to_string(gc.eye_tdx_stems.size());
        const std::string tag = ExtractEyeColorTag(gc.eye_tdx_stems[norm.eye_color]);
        if (!tag.empty())
        {
            out += " (";
            out += tag;
            out += ")";
        }
        return out;
    }

    if (AsciiCaseEqual(ctrl, "beard"))
    {
        if (!catalog.available || gc.beard_tdx_stems.empty())
            return "BEARD: NONE";
        const std::string_view stem = gc.beard_tdx_stems[norm.beard_index];
        if (norm.beard_index == 0U && IsNoneTokenStem(stem))
        {
            return "BEARD: NONE (1/" + std::to_string(gc.beard_tdx_stems.size()) + ")";
        }
        return "BEARD " + std::to_string(static_cast<std::size_t>(norm.beard_index) + 1U) + "/" +
               std::to_string(gc.beard_tdx_stems.size());
    }

    if (AsciiCaseEqual(ctrl, "makeup"))
    {
        if (!catalog.available || gc.makeup_tdx_stems.empty())
            return "MAKEUP: NONE";
        const std::string_view stem = gc.makeup_tdx_stems[norm.makeup_index];
        if (norm.makeup_index == 0U && IsNoneTokenStem(stem))
        {
            return "MAKEUP: NONE (1/" + std::to_string(gc.makeup_tdx_stems.size()) + ")";
        }
        return "MAKEUP " + std::to_string(static_cast<std::size_t>(norm.makeup_index) + 1U) + "/" +
               std::to_string(gc.makeup_tdx_stems.size());
    }

    if (AsciiCaseEqual(ctrl, "hat"))
        return format_mesh_slot("HAT", norm.hat_index, gc.hats, true);
    if (AsciiCaseEqual(ctrl, "eyewear"))
        return format_mesh_slot("EYEWEAR", norm.eyewear_index, gc.eyewear, true);
    if (AsciiCaseEqual(ctrl, "shirt"))
        return format_mesh_slot("SHIRT", norm.shirt_index, gc.shirts, false);
    if (AsciiCaseEqual(ctrl, "vest"))
        return format_mesh_slot("VEST", norm.vest_index, gc.vests, true);
    if (AsciiCaseEqual(ctrl, "pants"))
        return format_mesh_slot("PANTS", norm.pants_index, gc.pants, false);
    if (AsciiCaseEqual(ctrl, "boots"))
        return format_mesh_slot("BOOTS", norm.boots_index, gc.boots, false);

    std::string out = "BUILD: ";
    out += BodyShapeDisplayName(norm.body_shape, catalog);
    out += "  //  ";
    out += (norm.gender == AgentGender::Female) ? "FEMALE" : "MALE";
    return out;
}

std::array<AgentStudioCameraPreset, 4U> ParseManSortCameraPresets(const std::string_view text)
{
    std::array<AgentStudioCameraPreset, 4U> presets{};
    std::array<int, 4U> priorities{};
    if (text.empty() || text.size() > kMaxTextInputBytes)
        return presets;

    std::size_t cursor = 0U;
    while (cursor < text.size())
    {
        std::size_t line_end = cursor;
        while (line_end < text.size() && text[line_end] != '\n' && text[line_end] != '\r')
            ++line_end;
        std::string_view line = text.substr(cursor, line_end - cursor);
        cursor = line_end;
        while (cursor < text.size() && (text[cursor] == '\n' || text[cursor] == '\r'))
            ++cursor;

        if (const std::size_t comment_pos = line.find("//"); comment_pos != std::string_view::npos)
            line = line.substr(0U, comment_pos);
        line = TrimAscii(line);
        if (line.empty())
            continue;

        std::array<std::string_view, 9U> tokens{};
        std::size_t tok_count = 0U;
        bool too_many_tokens = false;
        std::size_t pos = 0U;
        while (pos < line.size())
        {
            while (pos < line.size() && IsAsciiSpace(line[pos]))
                ++pos;
            if (pos >= line.size())
                break;
            const std::size_t start = pos;
            while (pos < line.size() && !IsAsciiSpace(line[pos]))
                ++pos;
            if (tok_count >= tokens.size())
            {
                too_many_tokens = true;
                break;
            }
            tokens[tok_count++] = line.substr(start, pos - start);
        }
        if (too_many_tokens || tok_count != 9U)
            continue;

        int ir_tex = 0;
        std::array<float, 7U> vals{};
        if (!ParseAsciiInt(tokens[1U], ir_tex))
            continue;
        bool floats_ok = true;
        for (std::size_t i = 0U; i < 7U; ++i)
        {
            if (!ParseAsciiFloat(tokens[2U + i], vals[i]))
            {
                floats_ok = false;
                break;
            }
        }
        if (!floats_ok || !(vals[0U] > 0.01F && vals[0U] < 3.10F))
            continue;

        std::optional<AgentCameraZone> zone;
        int priority = 0;
        const std::string_view pat = tokens[0U];
        if (AsciiStartsWithCaseInsensitive(pat, "0BODY"))
        {
            zone = AgentCameraZone::FullBody;
            priority = 2;
        }
        else if (AsciiStartsWithCaseInsensitive(pat, "2HEAD"))
        {
            zone = AgentCameraZone::Head;
            priority = 2;
        }
        else if (AsciiStartsWithCaseInsensitive(pat, "2HAIR") ||
                 AsciiStartsWithCaseInsensitive(pat, "2EYE-") ||
                 AsciiStartsWithCaseInsensitive(pat, "2BEAR") ||
                 AsciiStartsWithCaseInsensitive(pat, "2HAT-") ||
                 AsciiStartsWithCaseInsensitive(pat, "2GLAS") ||
                 AsciiStartsWithCaseInsensitive(pat, "2MAKE"))
        {
            zone = AgentCameraZone::Head;
            priority = 1;
        }
        else if (AsciiStartsWithCaseInsensitive(pat, "1SHIR"))
        {
            zone = AgentCameraZone::UpperBody;
            priority = 2;
        }
        else if (AsciiStartsWithCaseInsensitive(pat, "1VEST") ||
                 AsciiStartsWithCaseInsensitive(pat, "1TORS"))
        {
            zone = AgentCameraZone::UpperBody;
            priority = 1;
        }
        else if (AsciiStartsWithCaseInsensitive(pat, "0LEGS"))
        {
            zone = AgentCameraZone::LowerBody;
            priority = 2;
        }
        else if (AsciiStartsWithCaseInsensitive(pat, "0BOOT"))
        {
            zone = AgentCameraZone::LowerBody;
            priority = 1;
        }

        if (!zone)
            continue;

        const auto z_idx = static_cast<std::size_t>(*zone);
        if (priority > priorities[z_idx])
        {
            priorities[z_idx] = priority;
            presets[z_idx] = AgentStudioCameraPreset{
                .fov_radians = vals[0U],
                .location = asset::Float3IR{.x = vals[1U], .y = vals[2U], .z = vals[3U]},
                .rotation = asset::Float3IR{.x = vals[4U], .y = vals[5U], .z = vals[6U]},
                .valid = true,
            };
        }
    }

    return presets;
}

AgentStudioLighting ParseManLightStudioLighting(const std::string_view text)
{
    AgentStudioLighting lighting{};
    if (text.empty() || text.size() > kMaxTextInputBytes)
        return lighting;

    float best_score = 0.0F;
    std::size_t cursor = 0U;
    while (cursor < text.size())
    {
        std::size_t line_end = cursor;
        while (line_end < text.size() && text[line_end] != '\n' && text[line_end] != '\r')
            ++line_end;
        std::string_view line = text.substr(cursor, line_end - cursor);
        cursor = line_end;
        while (cursor < text.size() && (text[cursor] == '\n' || text[cursor] == '\r'))
            ++cursor;

        if (const std::size_t semi = line.find(';'); semi != std::string_view::npos)
            line = line.substr(0U, semi);
        if (const std::size_t slash = line.find("//"); slash != std::string_view::npos)
            line = line.substr(0U, slash);
        line = TrimAscii(line);
        if (line.empty())
            continue;

        std::array<std::string_view, 7U> fields{};
        std::size_t field_count = 0U;
        std::size_t fpos = 0U;
        while (fpos <= line.size() && field_count < fields.size())
        {
            const std::size_t comma = line.find(',', fpos);
            if (comma == std::string_view::npos)
            {
                fields[field_count++] = TrimAscii(line.substr(fpos));
                break;
            }
            fields[field_count++] = TrimAscii(line.substr(fpos, comma - fpos));
            fpos = comma + 1U;
        }
        if (field_count < 6U || !AsciiCaseEqual(fields[3U], "DIRECT"))
            continue;

        std::array<float, 12U> tm{};
        std::array<float, 3U> rgb{};
        if (!ParseWhitespaceFloats(fields[4U], tm.data(), tm.size()) ||
            !ParseWhitespaceFloats(fields[5U], rgb.data(), rgb.size()))
        {
            continue;
        }
        float intensity = 1.0F;
        if (field_count >= 7U && !fields[6U].empty())
        {
            if (!ParseAsciiFloat(fields[6U], intensity))
                continue;
        }
        if (!(intensity > 0.0F))
            continue;

        const float dx = tm[6U];
        const float dy = tm[7U];
        const float dz = tm[8U];
        const float len_sq = dx * dx + dy * dy + dz * dz;
        if (!std::isfinite(len_sq) || !(len_sq > 1.0e-8F))
            continue;

        const float cr = std::clamp(rgb[0U], 0.0F, 1.0F);
        const float cg = std::clamp(rgb[1U], 0.0F, 1.0F);
        const float cb = std::clamp(rgb[2U], 0.0F, 1.0F);
        const float score = intensity * (cr + cg + cb);
        if (!std::isfinite(score) || score <= best_score)
            continue;

        const float inv_len = 1.0F / std::sqrt(len_sq);
        best_score = score;
        lighting.key_direction = asset::Float3IR{
            .x = dx * inv_len,
            .y = dy * inv_len,
            .z = dz * inv_len,
        };
        lighting.key_color_rgb = asset::Float3IR{.x = cr, .y = cg, .z = cb};
        lighting.from_disc = true;
    }

    return lighting;
}

std::string SerializeAgentAppearance(const AgentAppearanceSpec& spec)
{
    std::string out;
    out.reserve(96U);
    out += "v1:";
    out += "g=" + std::to_string(static_cast<unsigned>(static_cast<std::uint8_t>(spec.gender)));
    out += ",b=" +
           std::to_string(static_cast<unsigned>(static_cast<std::uint8_t>(spec.body_shape)));
    out += ",st=" + std::to_string(static_cast<unsigned>(spec.skin_tone));
    out += ",f=" + std::to_string(static_cast<unsigned>(spec.face_index));
    out += ",hs=" + std::to_string(static_cast<unsigned>(spec.hair_style));
    out += ",hc=" + std::to_string(static_cast<unsigned>(spec.hair_color));
    out += ",ec=" + std::to_string(static_cast<unsigned>(spec.eye_color));
    out += ",bd=" + std::to_string(static_cast<unsigned>(spec.beard_index));
    out += ",mk=" + std::to_string(static_cast<unsigned>(spec.makeup_index));
    out += ",ht=" + std::to_string(static_cast<unsigned>(spec.hat_index));
    out += ",ew=" + std::to_string(static_cast<unsigned>(spec.eyewear_index));
    out += ",sh=" + std::to_string(static_cast<unsigned>(spec.shirt_index));
    out += ",vs=" + std::to_string(static_cast<unsigned>(spec.vest_index));
    out += ",pt=" + std::to_string(static_cast<unsigned>(spec.pants_index));
    out += ",bt=" + std::to_string(static_cast<unsigned>(spec.boots_index));
    return out;
}

std::optional<AgentAppearanceSpec> ParseAgentAppearance(const std::string_view text) noexcept
{
    if (text.size() < 4U || text.size() > kMaxSerializedBytes)
        return std::nullopt;
    if (text.substr(0U, 3U) != "v1:")
        return std::nullopt;

    const std::string_view body = text.substr(3U);
    if (body.empty())
        return std::nullopt;

    AgentAppearanceSpec spec{};
    std::uint32_t seen_mask = 0U;
    constexpr std::uint32_t kAllFieldsMask = (1U << 15U) - 1U;

    std::size_t pos = 0U;
    while (pos <= body.size())
    {
        const std::size_t comma = body.find(',', pos);
        const std::string_view pair =
            (comma == std::string_view::npos) ? body.substr(pos) : body.substr(pos, comma - pos);
        if (pair.empty())
            return std::nullopt;

        const std::size_t eq = pair.find('=');
        if (eq == std::string_view::npos || eq == 0U || eq + 1U >= pair.size())
            return std::nullopt;

        const std::string_view key = pair.substr(0U, eq);
        const std::string_view val_str = pair.substr(eq + 1U);
        std::uint8_t val = 0U;
        if (!ParseAsciiU8(val_str, val))
            return std::nullopt;

        unsigned bit = 99U;
        if (key == "g")
        {
            if (val > 1U)
                return std::nullopt;
            spec.gender = static_cast<AgentGender>(val);
            bit = 0U;
        }
        else if (key == "b")
        {
            if (val > 2U)
                return std::nullopt;
            spec.body_shape = static_cast<AgentBodyShape>(val);
            bit = 1U;
        }
        else if (key == "st")
        {
            if (val > 3U)
                return std::nullopt;
            spec.skin_tone = val;
            bit = 2U;
        }
        else if (key == "f")
        {
            spec.face_index = val;
            bit = 3U;
        }
        else if (key == "hs")
        {
            spec.hair_style = val;
            bit = 4U;
        }
        else if (key == "hc")
        {
            spec.hair_color = val;
            bit = 5U;
        }
        else if (key == "ec")
        {
            spec.eye_color = val;
            bit = 6U;
        }
        else if (key == "bd")
        {
            spec.beard_index = val;
            bit = 7U;
        }
        else if (key == "mk")
        {
            spec.makeup_index = val;
            bit = 8U;
        }
        else if (key == "ht")
        {
            spec.hat_index = val;
            bit = 9U;
        }
        else if (key == "ew")
        {
            spec.eyewear_index = val;
            bit = 10U;
        }
        else if (key == "sh")
        {
            spec.shirt_index = val;
            bit = 11U;
        }
        else if (key == "vs")
        {
            spec.vest_index = val;
            bit = 12U;
        }
        else if (key == "pt")
        {
            spec.pants_index = val;
            bit = 13U;
        }
        else if (key == "bt")
        {
            spec.boots_index = val;
            bit = 14U;
        }
        else
        {
            return std::nullopt;
        }

        const std::uint32_t mask = 1U << bit;
        if ((seen_mask & mask) != 0U)
            return std::nullopt;
        seen_mask |= mask;

        if (comma == std::string_view::npos)
            break;
        pos = comma + 1U;
        if (pos == body.size())
            return std::nullopt; // trailing comma
    }

    if (seen_mask != kAllFieldsMask)
        return std::nullopt;
    return spec;
}
} // namespace omega::content
