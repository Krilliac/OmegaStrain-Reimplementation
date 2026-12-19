#include "launcher_config.h"

#include "omega/runtime/config_service.h"
#include "omega/debug/subsystem_entry_break.h"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace omega::launcher
{
namespace
{
constexpr std::string_view kDataSourceKey = "content.data_root";
constexpr std::string_view kOpeningMovieMemberKey =
    "content.opening_movie_member";
constexpr std::string_view kGamepadEnabledKey = "input.gamepad_enabled";
constexpr std::string_view kAccessibilityUiScaleKey = "accessibility.ui_scale_percent";
constexpr std::string_view kAccessibilityHighContrastKey = "accessibility.high_contrast_hud";
constexpr std::string_view kAccessibilityToggleAimKey = "accessibility.toggle_aim";
constexpr std::string_view kAccessibilityToggleCrouchKey = "accessibility.toggle_crouch";
constexpr std::string_view kAccessibilityToggleSprintKey = "accessibility.toggle_sprint";
constexpr std::string_view kAccessibilityAudioCaptionsKey = "accessibility.audio_cue_captions";
constexpr std::string_view kGraphicsPresetKey = "graphics.preset";
constexpr std::string_view kGraphicsInternalScaleKey = "graphics.internal_scale_percent";
constexpr std::string_view kGraphicsEnhancedLightingKey = "graphics.enhanced_lighting";
constexpr std::string_view kGraphicsActorContactShadowsKey = "graphics.actor_contact_shadows";
constexpr std::string_view kGraphicsAnisotropicFilteringKey = "graphics.anisotropic_filtering";
constexpr std::string_view kGraphicsFilmicTonemapKey = "graphics.filmic_tonemap";
constexpr std::string_view kGraphicsPcAdaptedTextKey = "graphics.pc_adapted_text";
constexpr std::string_view kGraphicsUiStyleKey = "graphics.ui_style";

[[nodiscard]] bool IsContinuationByte(const unsigned char byte) noexcept
{
    return byte >= 0x80U && byte <= 0xBFU;
}

[[nodiscard]] bool IsValidUtf8(const std::string_view text) noexcept
{
    std::size_t cursor = 0U;
    while (cursor < text.size())
    {
        const unsigned char first = static_cast<unsigned char>(text[cursor]);
        if (first <= 0x7FU)
        {
            ++cursor;
            continue;
        }

        if (first >= 0xC2U && first <= 0xDFU)
        {
            if (cursor + 1U >= text.size() ||
                !IsContinuationByte(static_cast<unsigned char>(text[cursor + 1U])))
                return false;
            cursor += 2U;
            continue;
        }

        if (first >= 0xE0U && first <= 0xEFU)
        {
            if (cursor + 2U >= text.size())
                return false;
            const unsigned char second = static_cast<unsigned char>(text[cursor + 1U]);
            const unsigned char third = static_cast<unsigned char>(text[cursor + 2U]);
            const bool valid_second = first == 0xE0U   ? second >= 0xA0U && second <= 0xBFU
                                      : first == 0xEDU ? second >= 0x80U && second <= 0x9FU
                                                       : IsContinuationByte(second);
            if (!valid_second || !IsContinuationByte(third))
                return false;
            cursor += 3U;
            continue;
        }

        if (first >= 0xF0U && first <= 0xF4U)
        {
            if (cursor + 3U >= text.size())
                return false;
            const unsigned char second = static_cast<unsigned char>(text[cursor + 1U]);
            const unsigned char third = static_cast<unsigned char>(text[cursor + 2U]);
            const unsigned char fourth = static_cast<unsigned char>(text[cursor + 3U]);
            const bool valid_second = first == 0xF0U   ? second >= 0x90U && second <= 0xBFU
                                      : first == 0xF4U ? second >= 0x80U && second <= 0x8FU
                                                       : IsContinuationByte(second);
            if (!valid_second || !IsContinuationByte(third) || !IsContinuationByte(fourth))
                return false;
            cursor += 4U;
            continue;
        }
        return false;
    }
    return true;
}

[[nodiscard]] bool IsSafePathValue(const std::string_view value) noexcept
{
    if (value.empty() || value.size() > runtime::kMaxConfigValueBytes || value.front() == ' ' ||
        value.front() == '\t' || value.back() == ' ' || value.back() == '\t')
        return false;
    for (const unsigned char byte : value)
    {
        if (byte < 0x20U || byte == 0x7FU)
            return false;
    }
    return IsValidUtf8(value);
}

[[nodiscard]] std::expected<std::filesystem::path, std::string> DecodePathValue(
    const std::string_view value)
{
    if (!IsSafePathValue(value))
        return std::unexpected("launcher content path is not a valid UTF-8 config value");
    try
    {
        std::u8string utf8;
        utf8.resize(value.size());
        std::memcpy(utf8.data(), value.data(), value.size());
        std::filesystem::path decoded(utf8);
        if (decoded.empty())
            return std::unexpected("launcher content path is empty");
        return decoded;
    }
    catch (...)
    {
        return std::unexpected("launcher content path cannot be decoded");
    }
}

[[nodiscard]] std::expected<std::string, std::string> EncodePathValue(
    const std::filesystem::path& path)
{
    if (path.empty())
        return std::unexpected("launcher content path is empty");
    try
    {
        const std::u8string utf8 = path.u8string();
        std::string encoded;
        encoded.resize(utf8.size());
        std::memcpy(encoded.data(), utf8.data(), utf8.size());
        if (!IsSafePathValue(encoded))
        {
            return std::unexpected("launcher content path is not a valid UTF-8 config value");
        }
        return encoded;
    }
    catch (...)
    {
        return std::unexpected("launcher content path cannot be encoded");
    }
}

[[nodiscard]] std::expected<std::optional<runtime::ConfigStore>, std::string> LoadExistingStore(
    const std::filesystem::path& config_path)
{
    try
    {
        std::error_code status_error;
        const std::filesystem::file_status status =
            std::filesystem::symlink_status(config_path, status_error);
        if (status_error)
        {
            if (status_error == std::errc::no_such_file_or_directory)
                return std::optional<runtime::ConfigStore>{};
            return std::unexpected("unable to inspect launcher config file");
        }
        if (status.type() == std::filesystem::file_type::not_found)
            return std::optional<runtime::ConfigStore>{};

        auto loaded = runtime::LoadConfigFile(config_path);
        if (!loaded)
            return std::unexpected("launcher config: " + loaded.error());
        return std::optional<runtime::ConfigStore>{std::move(*loaded)};
    }
    catch (...)
    {
        return std::unexpected("unable to inspect launcher config file");
    }
}

void AppendEntry(std::string& text, const std::string_view key, const std::string_view value)
{
    text.append(key);
    text.append(" = ");
    text.append(value);
    text.push_back('\n');
}

[[nodiscard]] std::string SerializeStore(const runtime::ConfigStore& store)
{
    std::string text;
    for (const runtime::ConfigEntry& entry : store.entries())
        AppendEntry(text, entry.key, entry.value);
    return text;
}

[[nodiscard]] std::filesystem::path MakeTemporaryPath(const std::filesystem::path& target,
                                                      const std::uint64_t nonce)
{
    std::filesystem::path temporary = target;
#if defined(_WIN32)
    temporary +=
        L".openomega.tmp." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(nonce);
#else
    temporary += ".openomega.tmp." + std::to_string(static_cast<long long>(::getpid())) + "." +
                 std::to_string(nonce);
#endif
    return temporary;
}

enum class TemporaryWriteResult : std::uint8_t
{
    Written = 0U,
    Collision,
    Failure,
};

[[nodiscard]] TemporaryWriteResult WriteTemporaryFile(const std::filesystem::path& path,
                                                      const std::string_view bytes)
{
#if defined(_WIN32)
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS)
            return TemporaryWriteResult::Collision;
        return TemporaryWriteResult::Failure;
    }

    bool ok = true;
    std::size_t offset = 0U;
    while (offset < bytes.size())
    {
        const std::size_t remaining = bytes.size() - offset;
        const DWORD requested = static_cast<DWORD>(remaining);
        DWORD written = 0U;
        if (WriteFile(file, bytes.data() + offset, requested, &written, nullptr) == FALSE ||
            written != requested)
        {
            ok = false;
            break;
        }
        offset += written;
    }
    if (ok && FlushFileBuffers(file) == FALSE)
        ok = false;
    if (CloseHandle(file) == FALSE)
        ok = false;
    if (!ok)
    {
        static_cast<void>(DeleteFileW(path.c_str()));
        return TemporaryWriteResult::Failure;
    }
    return TemporaryWriteResult::Written;
#else
    const int file = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (file < 0)
    {
        if (errno == EEXIST)
            return TemporaryWriteResult::Collision;
        return TemporaryWriteResult::Failure;
    }

    bool ok = true;
    std::size_t offset = 0U;
    while (offset < bytes.size())
    {
        const ssize_t written = ::write(file, bytes.data() + offset, bytes.size() - offset);
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
        {
            ok = false;
            break;
        }
        offset += static_cast<std::size_t>(written);
    }
    while (ok && ::fsync(file) != 0)
    {
        if (errno != EINTR)
            ok = false;
    }
    if (::close(file) != 0)
        ok = false;
    if (!ok)
    {
        static_cast<void>(::unlink(path.c_str()));
        return TemporaryWriteResult::Failure;
    }
    return TemporaryWriteResult::Written;
#endif
}

[[nodiscard]] std::expected<std::filesystem::path, std::string> WriteSiblingTemporary(
    const std::filesystem::path& target, const std::string_view bytes)
{
    static std::atomic<std::uint64_t> next_nonce{1U};
    try
    {
        for (std::size_t attempt = 0U; attempt < 64U; ++attempt)
        {
            std::filesystem::path temporary =
                MakeTemporaryPath(target, next_nonce.fetch_add(1U, std::memory_order_relaxed));
            switch (WriteTemporaryFile(temporary, bytes))
            {
            case TemporaryWriteResult::Written:
                return temporary;
            case TemporaryWriteResult::Collision:
                continue;
            case TemporaryWriteResult::Failure:
                return std::unexpected("unable to write launcher config temporary file");
            }
        }
    }
    catch (...)
    {
        return std::unexpected("unable to reserve launcher config temporary file");
    }
    return std::unexpected("unable to reserve launcher config temporary file");
}

void RemoveTemporary(const std::filesystem::path& temporary) noexcept
{
#if defined(_WIN32)
    static_cast<void>(DeleteFileW(temporary.c_str()));
#else
    static_cast<void>(::unlink(temporary.c_str()));
#endif
}

[[nodiscard]] std::expected<void, std::string> ReplaceConfigFile(
    const std::filesystem::path& temporary, const std::filesystem::path& target)
{
#if defined(_WIN32)
    if (MoveFileExW(temporary.c_str(), target.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE)
    {
        RemoveTemporary(temporary);
        return std::unexpected("unable to replace launcher config file");
    }
#else
    std::error_code rename_error;
    std::filesystem::rename(temporary, target, rename_error);
    if (rename_error)
    {
        RemoveTemporary(temporary);
        return std::unexpected("unable to replace launcher config file");
    }
#endif
    return {};
}
} // namespace

std::expected<LauncherPreferences, std::string> LoadLauncherPreferences(
    const std::filesystem::path& config_path)
{
    OMEGA_DEBUG_BREAK_SUBSYSTEM_ENTRY("omega_launcher_core");
    auto existing = LoadExistingStore(config_path);
    if (!existing)
        return std::unexpected(std::move(existing).error());

    LauncherPreferences preferences;
    if (!existing->has_value())
        return preferences;

    const runtime::ConfigStore& store = **existing;
    if (const auto value = store.GetString(kDataSourceKey))
    {
        auto decoded = DecodePathValue(*value);
        if (!decoded)
            return std::unexpected(std::move(decoded).error());
        preferences.data_source = std::move(*decoded);
    }

    if (const auto value = store.GetString(kOpeningMovieMemberKey))
    {
        if (value->empty() || !IsSafePathValue(*value))
        {
            return std::unexpected(
                "launcher opening movie selection is not a valid UTF-8 config value");
        }
        preferences.opening_movie_member = std::string(*value);
    }

    auto gamepad = store.GetBool(kGamepadEnabledKey);
    if (!gamepad)
        return std::unexpected("launcher gamepad setting: " + gamepad.error());
    preferences.gamepad_enabled = gamepad->value_or(false);

    auto ui_scale = store.GetInt64(kAccessibilityUiScaleKey);
    if (!ui_scale)
        return std::unexpected("launcher accessibility ui scale: " + ui_scale.error());
    if (ui_scale->has_value())
    {
        if (**ui_scale < static_cast<std::int64_t>(runtime::kMinAccessibilityUiScalePercent) ||
            **ui_scale > static_cast<std::int64_t>(runtime::kMaxAccessibilityUiScalePercent))
        {
            return std::unexpected(
                "launcher accessibility ui scale must be between 100 and 200");
        }
        preferences.accessibility.ui_scale_percent = static_cast<std::uint32_t>(**ui_scale);
    }

    const auto read_accessibility_bool = [&](const std::string_view key, bool& out)
        -> std::expected<void, std::string> {
        auto parsed = store.GetBool(key);
        if (!parsed)
            return std::unexpected("launcher accessibility setting: " + parsed.error());
        out = parsed->value_or(false);
        return {};
    };
    if (auto ok = read_accessibility_bool(
            kAccessibilityHighContrastKey, preferences.accessibility.high_contrast_hud);
        !ok)
    {
        return std::unexpected(std::move(ok).error());
    }
    if (auto ok = read_accessibility_bool(
            kAccessibilityToggleAimKey, preferences.accessibility.toggle_aim);
        !ok)
    {
        return std::unexpected(std::move(ok).error());
    }
    if (auto ok = read_accessibility_bool(
            kAccessibilityToggleCrouchKey, preferences.accessibility.toggle_crouch);
        !ok)
    {
        return std::unexpected(std::move(ok).error());
    }
    if (auto ok = read_accessibility_bool(
            kAccessibilityToggleSprintKey, preferences.accessibility.toggle_sprint);
        !ok)
    {
        return std::unexpected(std::move(ok).error());
    }
    if (auto ok = read_accessibility_bool(
            kAccessibilityAudioCaptionsKey, preferences.accessibility.audio_cue_captions);
        !ok)
    {
        return std::unexpected(std::move(ok).error());
    }

    preferences.graphics = runtime::GraphicsSettings::MakeRetailPs2();
    if (const auto preset_val = store.GetString(kGraphicsPresetKey))
    {
        if (*preset_val == "ps2-classic")
        {
            preferences.graphics = runtime::GraphicsSettings::MakeRetailPs2();
        }
        else if (*preset_val == "enhanced-pc")
        {
            preferences.graphics = runtime::GraphicsSettings::MakeEnhancedPc();
        }
        else
        {
            return std::unexpected(
                "launcher graphics preset must be ps2-classic or enhanced-pc");
        }
    }
    auto render_scale = store.GetInt64(kGraphicsInternalScaleKey);
    if (!render_scale)
        return std::unexpected("launcher graphics render scale: " + render_scale.error());
    if (render_scale->has_value())
    {
        if (**render_scale < static_cast<std::int64_t>(runtime::kMinRenderScalePercent) ||
            **render_scale > static_cast<std::int64_t>(runtime::kMaxRenderScalePercent))
        {
            return std::unexpected(
                "launcher graphics render scale must be between 100 and 200");
        }
        preferences.graphics.internal_scale_percent =
            static_cast<std::uint32_t>(**render_scale);
    }
    const auto read_graphics_bool = [&](const std::string_view key, bool& out)
        -> std::expected<void, std::string> {
        auto parsed = store.GetBool(key);
        if (!parsed)
            return std::unexpected("launcher graphics setting: " + parsed.error());
        if (parsed->has_value())
            out = **parsed;
        return {};
    };
    if (auto ok = read_graphics_bool(
            kGraphicsEnhancedLightingKey, preferences.graphics.enhanced_lighting);
        !ok)
        return std::unexpected(std::move(ok).error());
    if (auto ok = read_graphics_bool(
            kGraphicsActorContactShadowsKey, preferences.graphics.actor_contact_shadows);
        !ok)
        return std::unexpected(std::move(ok).error());
    if (auto ok = read_graphics_bool(
            kGraphicsAnisotropicFilteringKey, preferences.graphics.anisotropic_filtering);
        !ok)
        return std::unexpected(std::move(ok).error());
    if (auto ok = read_graphics_bool(
            kGraphicsFilmicTonemapKey, preferences.graphics.filmic_tonemap);
        !ok)
        return std::unexpected(std::move(ok).error());
    if (auto ok = read_graphics_bool(
            kGraphicsPcAdaptedTextKey, preferences.graphics.pc_adapted_text);
        !ok)
        return std::unexpected(std::move(ok).error());
    if (const auto ui_style_val = store.GetString(kGraphicsUiStyleKey))
    {
        if (*ui_style_val == "custom-ipca")
        {
            preferences.graphics.ui_style = runtime::UiThemeStyle::CustomIpca;
        }
        else if (*ui_style_val == "vanilla-disc")
        {
            preferences.graphics.ui_style = runtime::UiThemeStyle::VanillaDisc;
        }
        else
        {
            return std::unexpected(
                "launcher graphics ui style must be custom-ipca or vanilla-disc");
        }
    }
    return preferences;
}

std::expected<void, std::string> SaveLauncherPreferencesAtomically(
    const std::filesystem::path& config_path, const LauncherPreferences& preferences)
{
    std::optional<std::string> encoded_source;
    if (preferences.data_source)
    {
        auto encoded = EncodePathValue(*preferences.data_source);
        if (!encoded)
            return std::unexpected(std::move(encoded).error());
        encoded_source = std::move(*encoded);
    }
    if (preferences.opening_movie_member &&
        (preferences.opening_movie_member->empty() ||
         !IsSafePathValue(*preferences.opening_movie_member)))
    {
        return std::unexpected(
            "launcher opening movie selection is not a valid UTF-8 config value");
    }
    if (preferences.accessibility.ui_scale_percent < runtime::kMinAccessibilityUiScalePercent ||
        preferences.accessibility.ui_scale_percent > runtime::kMaxAccessibilityUiScalePercent)
    {
        return std::unexpected("launcher accessibility ui scale must be between 100 and 200");
    }
    if (preferences.graphics.preset != runtime::RenderingPreset::RetailPs2 &&
        preferences.graphics.preset != runtime::RenderingPreset::EnhancedPc)
    {
        return std::unexpected("launcher graphics preset is invalid");
    }
    if (preferences.graphics.internal_scale_percent < runtime::kMinRenderScalePercent ||
        preferences.graphics.internal_scale_percent > runtime::kMaxRenderScalePercent)
    {
        return std::unexpected("launcher graphics render scale must be between 100 and 200");
    }
    if (preferences.graphics.ui_style != runtime::UiThemeStyle::CustomIpca &&
        preferences.graphics.ui_style != runtime::UiThemeStyle::VanillaDisc)
    {
        return std::unexpected("launcher graphics ui style is invalid");
    }

    auto existing = LoadExistingStore(config_path);
    if (!existing)
        return std::unexpected(std::move(existing).error());

    const runtime::GraphicsSettings gfx_base =
        preferences.graphics.preset == runtime::RenderingPreset::EnhancedPc
            ? runtime::GraphicsSettings::MakeEnhancedPc()
            : runtime::GraphicsSettings::MakeRetailPs2();
    const bool write_gfx_preset = preferences.graphics.preset != runtime::RenderingPreset::RetailPs2;
    const bool write_gfx_scale =
        preferences.graphics.internal_scale_percent != gfx_base.internal_scale_percent;
    const bool write_gfx_lighting =
        preferences.graphics.enhanced_lighting != gfx_base.enhanced_lighting;
    const bool write_gfx_shadows =
        preferences.graphics.actor_contact_shadows != gfx_base.actor_contact_shadows;
    const bool write_gfx_aniso =
        preferences.graphics.anisotropic_filtering != gfx_base.anisotropic_filtering;
    const bool write_gfx_filmic = preferences.graphics.filmic_tonemap != gfx_base.filmic_tonemap;
    const bool write_gfx_pc_text =
        preferences.graphics.pc_adapted_text != gfx_base.pc_adapted_text;
    const bool write_gfx_ui_style =
        preferences.graphics.ui_style != gfx_base.ui_style;

    std::string candidate;
    bool wrote_source = false;
    bool wrote_opening_movie_member = false;
    bool wrote_gamepad = false;
    bool wrote_ui_scale = false;
    bool wrote_high_contrast = false;
    bool wrote_toggle_aim = false;
    bool wrote_toggle_crouch = false;
    bool wrote_toggle_sprint = false;
    bool wrote_audio_captions = false;
    bool wrote_gfx_preset = false;
    bool wrote_gfx_scale = false;
    bool wrote_gfx_lighting = false;
    bool wrote_gfx_shadows = false;
    bool wrote_gfx_aniso = false;
    bool wrote_gfx_filmic = false;
    bool wrote_gfx_pc_text = false;
    bool wrote_gfx_ui_style = false;
    const bool non_default_ui_scale =
        preferences.accessibility.ui_scale_percent != runtime::kDefaultAccessibilityUiScalePercent;
    if (existing->has_value())
    {
        for (const runtime::ConfigEntry& entry : (**existing).entries())
        {
            if (entry.key == kDataSourceKey)
            {
                if (encoded_source)
                {
                    AppendEntry(candidate, kDataSourceKey, *encoded_source);
                    wrote_source = true;
                }
                continue;
            }
            if (entry.key == kGamepadEnabledKey)
            {
                AppendEntry(candidate, kGamepadEnabledKey,
                            preferences.gamepad_enabled ? "true" : "false");
                wrote_gamepad = true;
                continue;
            }
            if (entry.key == kOpeningMovieMemberKey)
            {
                if (preferences.opening_movie_member)
                {
                    AppendEntry(candidate, kOpeningMovieMemberKey,
                                *preferences.opening_movie_member);
                    wrote_opening_movie_member = true;
                }
                continue;
            }
            if (entry.key == kAccessibilityUiScaleKey)
            {
                if (non_default_ui_scale)
                {
                    AppendEntry(candidate, kAccessibilityUiScaleKey,
                        std::to_string(preferences.accessibility.ui_scale_percent));
                    wrote_ui_scale = true;
                }
                continue;
            }
            if (entry.key == kAccessibilityHighContrastKey)
            {
                if (preferences.accessibility.high_contrast_hud)
                {
                    AppendEntry(candidate, kAccessibilityHighContrastKey, "true");
                    wrote_high_contrast = true;
                }
                continue;
            }
            if (entry.key == kAccessibilityToggleAimKey)
            {
                if (preferences.accessibility.toggle_aim)
                {
                    AppendEntry(candidate, kAccessibilityToggleAimKey, "true");
                    wrote_toggle_aim = true;
                }
                continue;
            }
            if (entry.key == kAccessibilityToggleCrouchKey)
            {
                if (preferences.accessibility.toggle_crouch)
                {
                    AppendEntry(candidate, kAccessibilityToggleCrouchKey, "true");
                    wrote_toggle_crouch = true;
                }
                continue;
            }
            if (entry.key == kAccessibilityToggleSprintKey)
            {
                if (preferences.accessibility.toggle_sprint)
                {
                    AppendEntry(candidate, kAccessibilityToggleSprintKey, "true");
                    wrote_toggle_sprint = true;
                }
                continue;
            }
            if (entry.key == kAccessibilityAudioCaptionsKey)
            {
                if (preferences.accessibility.audio_cue_captions)
                {
                    AppendEntry(candidate, kAccessibilityAudioCaptionsKey, "true");
                    wrote_audio_captions = true;
                }
                continue;
            }
            if (entry.key == kGraphicsPresetKey)
            {
                if (write_gfx_preset)
                {
                    AppendEntry(candidate, kGraphicsPresetKey,
                        runtime::RenderingPresetName(preferences.graphics.preset));
                    wrote_gfx_preset = true;
                }
                continue;
            }
            if (entry.key == kGraphicsInternalScaleKey)
            {
                if (write_gfx_scale)
                {
                    AppendEntry(candidate, kGraphicsInternalScaleKey,
                        std::to_string(preferences.graphics.internal_scale_percent));
                    wrote_gfx_scale = true;
                }
                continue;
            }
            if (entry.key == kGraphicsEnhancedLightingKey)
            {
                if (write_gfx_lighting)
                {
                    AppendEntry(candidate, kGraphicsEnhancedLightingKey,
                        preferences.graphics.enhanced_lighting ? "true" : "false");
                    wrote_gfx_lighting = true;
                }
                continue;
            }
            if (entry.key == kGraphicsActorContactShadowsKey)
            {
                if (write_gfx_shadows)
                {
                    AppendEntry(candidate, kGraphicsActorContactShadowsKey,
                        preferences.graphics.actor_contact_shadows ? "true" : "false");
                    wrote_gfx_shadows = true;
                }
                continue;
            }
            if (entry.key == kGraphicsAnisotropicFilteringKey)
            {
                if (write_gfx_aniso)
                {
                    AppendEntry(candidate, kGraphicsAnisotropicFilteringKey,
                        preferences.graphics.anisotropic_filtering ? "true" : "false");
                    wrote_gfx_aniso = true;
                }
                continue;
            }
            if (entry.key == kGraphicsFilmicTonemapKey)
            {
                if (write_gfx_filmic)
                {
                    AppendEntry(candidate, kGraphicsFilmicTonemapKey,
                        preferences.graphics.filmic_tonemap ? "true" : "false");
                    wrote_gfx_filmic = true;
                }
                continue;
            }
            if (entry.key == kGraphicsPcAdaptedTextKey)
            {
                if (write_gfx_pc_text)
                {
                    AppendEntry(candidate, kGraphicsPcAdaptedTextKey,
                        preferences.graphics.pc_adapted_text ? "true" : "false");
                    wrote_gfx_pc_text = true;
                }
                continue;
            }
            if (entry.key == kGraphicsUiStyleKey)
            {
                if (write_gfx_ui_style)
                {
                    AppendEntry(candidate, kGraphicsUiStyleKey,
                        runtime::UiThemeStyleName(preferences.graphics.ui_style));
                    wrote_gfx_ui_style = true;
                }
                continue;
            }
            AppendEntry(candidate, entry.key, entry.value);
        }
    }
    if (encoded_source && !wrote_source)
        AppendEntry(candidate, kDataSourceKey, *encoded_source);
    if (preferences.opening_movie_member && !wrote_opening_movie_member)
    {
        AppendEntry(candidate, kOpeningMovieMemberKey,
                    *preferences.opening_movie_member);
    }
    if (!wrote_gamepad)
    {
        AppendEntry(candidate, kGamepadEnabledKey, preferences.gamepad_enabled ? "true" : "false");
    }
    if (non_default_ui_scale && !wrote_ui_scale)
    {
        AppendEntry(candidate, kAccessibilityUiScaleKey,
            std::to_string(preferences.accessibility.ui_scale_percent));
    }
    if (preferences.accessibility.high_contrast_hud && !wrote_high_contrast)
        AppendEntry(candidate, kAccessibilityHighContrastKey, "true");
    if (preferences.accessibility.toggle_aim && !wrote_toggle_aim)
        AppendEntry(candidate, kAccessibilityToggleAimKey, "true");
    if (preferences.accessibility.toggle_crouch && !wrote_toggle_crouch)
        AppendEntry(candidate, kAccessibilityToggleCrouchKey, "true");
    if (preferences.accessibility.toggle_sprint && !wrote_toggle_sprint)
        AppendEntry(candidate, kAccessibilityToggleSprintKey, "true");
    if (preferences.accessibility.audio_cue_captions && !wrote_audio_captions)
        AppendEntry(candidate, kAccessibilityAudioCaptionsKey, "true");
    if (write_gfx_preset && !wrote_gfx_preset)
    {
        AppendEntry(candidate, kGraphicsPresetKey,
            runtime::RenderingPresetName(preferences.graphics.preset));
    }
    if (write_gfx_scale && !wrote_gfx_scale)
    {
        AppendEntry(candidate, kGraphicsInternalScaleKey,
            std::to_string(preferences.graphics.internal_scale_percent));
    }
    if (write_gfx_lighting && !wrote_gfx_lighting)
    {
        AppendEntry(candidate, kGraphicsEnhancedLightingKey,
            preferences.graphics.enhanced_lighting ? "true" : "false");
    }
    if (write_gfx_shadows && !wrote_gfx_shadows)
    {
        AppendEntry(candidate, kGraphicsActorContactShadowsKey,
            preferences.graphics.actor_contact_shadows ? "true" : "false");
    }
    if (write_gfx_aniso && !wrote_gfx_aniso)
    {
        AppendEntry(candidate, kGraphicsAnisotropicFilteringKey,
            preferences.graphics.anisotropic_filtering ? "true" : "false");
    }
    if (write_gfx_filmic && !wrote_gfx_filmic)
    {
        AppendEntry(candidate, kGraphicsFilmicTonemapKey,
            preferences.graphics.filmic_tonemap ? "true" : "false");
    }
    if (write_gfx_pc_text && !wrote_gfx_pc_text)
    {
        AppendEntry(candidate, kGraphicsPcAdaptedTextKey,
            preferences.graphics.pc_adapted_text ? "true" : "false");
    }
    if (write_gfx_ui_style && !wrote_gfx_ui_style)
    {
        AppendEntry(candidate, kGraphicsUiStyleKey,
            runtime::UiThemeStyleName(preferences.graphics.ui_style));
    }

    auto validated = runtime::ParseConfigText(candidate);
    if (!validated)
        return std::unexpected("launcher config serialization: " + validated.error());
    const std::string canonical = SerializeStore(*validated);

    try
    {
        const std::filesystem::path parent = config_path.parent_path();
        if (!parent.empty())
        {
            std::error_code directory_error;
            std::filesystem::create_directories(parent, directory_error);
            if (directory_error)
                return std::unexpected("unable to create launcher config directory");
        }
    }
    catch (...)
    {
        return std::unexpected("unable to create launcher config directory");
    }

    auto temporary = WriteSiblingTemporary(config_path, canonical);
    if (!temporary)
        return std::unexpected(std::move(temporary).error());
    return ReplaceConfigFile(*temporary, config_path);
}

std::filesystem::path DefaultLauncherCrashSentinelPath(const std::filesystem::path& config_path)
{
    if (config_path.empty())
        return {};
    const std::filesystem::path leaf = config_path.filename();
    if (leaf.empty() || leaf == "." || leaf == "..")
        return {};
    const std::filesystem::path parent = config_path.parent_path();
    if (parent.empty())
        return std::filesystem::path("openomega-session.sentinel");
    return parent / "openomega-session.sentinel";
}

LauncherCrashRecoveryReport InspectLauncherCrashRecoveryStatus(
    const std::filesystem::path& config_path) noexcept
{
    try
    {
        const std::filesystem::path sentinel_path = DefaultLauncherCrashSentinelPath(config_path);
        if (sentinel_path.empty())
        {
            return LauncherCrashRecoveryReport{
                .status = LauncherCrashRecoveryStatus::Unavailable,
                .consecutive_unclean_starts = 0U,
            };
        }

        const auto inspected = runtime::InspectCrashRecoverySentinel(sentinel_path);
        if (!inspected)
        {
            switch (inspected.error().code)
            {
            case runtime::CrashRecoveryErrorCode::MalformedSentinel:
            case runtime::CrashRecoveryErrorCode::LimitExceeded:
                return LauncherCrashRecoveryReport{
                    .status = LauncherCrashRecoveryStatus::MalformedSentinel,
                    .consecutive_unclean_starts = 1U,
                };
            case runtime::CrashRecoveryErrorCode::UnsafePath:
            case runtime::CrashRecoveryErrorCode::IoError:
                return LauncherCrashRecoveryReport{
                    .status = LauncherCrashRecoveryStatus::Unavailable,
                    .consecutive_unclean_starts = 0U,
                };
            }
            return LauncherCrashRecoveryReport{
                .status = LauncherCrashRecoveryStatus::Unavailable,
                .consecutive_unclean_starts = 0U,
            };
        }

        if (inspected->recommend_safe_mode)
        {
            return LauncherCrashRecoveryReport{
                .status = LauncherCrashRecoveryStatus::SafeModeRecommended,
                .consecutive_unclean_starts =
                    inspected->consecutive_unclean_starts > 0U
                        ? inspected->consecutive_unclean_starts
                        : std::uint8_t{1U},
            };
        }

        return LauncherCrashRecoveryReport{
            .status = LauncherCrashRecoveryStatus::Clean,
            .consecutive_unclean_starts = 0U,
        };
    }
    catch (...)
    {
        return LauncherCrashRecoveryReport{
            .status = LauncherCrashRecoveryStatus::Unavailable,
            .consecutive_unclean_starts = 0U,
        };
    }
}

std::expected<runtime::CrashRecoveryInspection, std::string> InspectLauncherCrashRecovery(
    const std::filesystem::path& config_path)
{
    try
    {
        const std::filesystem::path sentinel_path = DefaultLauncherCrashSentinelPath(config_path);
        if (sentinel_path.empty())
        {
            return std::unexpected(
                std::string("launcher crash recovery: config path is unsafe or empty"));
        }
        auto inspected = runtime::InspectCrashRecoverySentinel(sentinel_path);
        if (!inspected)
        {
            const std::string detail =
                inspected.error().message.empty()
                    ? std::string(runtime::CrashRecoveryErrorCodeName(inspected.error().code))
                    : inspected.error().message;
            return std::unexpected("launcher crash recovery: " + detail);
        }
        return *inspected;
    }
    catch (...)
    {
        return std::unexpected(
            std::string("launcher crash recovery: unable to inspect crash recovery sentinel"));
    }
}

std::expected<void, std::string> ClearLauncherCrashRecovery(
    const std::filesystem::path& config_path)
{
    try
    {
        const std::filesystem::path sentinel_path = DefaultLauncherCrashSentinelPath(config_path);
        if (sentinel_path.empty())
        {
            return std::unexpected(
                std::string("launcher crash recovery: config path is unsafe or empty"));
        }
        auto cleared = runtime::MarkCleanShutdown(sentinel_path);
        if (!cleared)
        {
            const std::string detail =
                cleared.error().message.empty()
                    ? std::string(runtime::CrashRecoveryErrorCodeName(cleared.error().code))
                    : cleared.error().message;
            return std::unexpected("launcher crash recovery: " + detail);
        }
        return {};
    }
    catch (...)
    {
        return std::unexpected(
            std::string("launcher crash recovery: unable to clear crash recovery sentinel"));
    }
}
} // namespace omega::launcher
