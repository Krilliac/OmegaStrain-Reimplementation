#include "briefing_controls_panel.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::app
{
namespace
{
constexpr std::size_t kMaxSceneIdBytes = 64U;
constexpr std::size_t kMaxDisplayLabelBytes = kMaxBriefingDisplayLabelBytes;
constexpr std::size_t kMaxMountedLevelDisplayLabelBytes = 64U;
constexpr std::size_t kMaxRelativePackagePathBytes = 256U;

constexpr std::array<runtime::NeutralKeyCode, 27U> kCycleableKeys{{
    runtime::NeutralKeyCode::W,
    runtime::NeutralKeyCode::A,
    runtime::NeutralKeyCode::S,
    runtime::NeutralKeyCode::D,
    runtime::NeutralKeyCode::Q,
    runtime::NeutralKeyCode::E,
    runtime::NeutralKeyCode::R,
    runtime::NeutralKeyCode::F,
    runtime::NeutralKeyCode::V,
    runtime::NeutralKeyCode::Up,
    runtime::NeutralKeyCode::Down,
    runtime::NeutralKeyCode::Left,
    runtime::NeutralKeyCode::Right,
    runtime::NeutralKeyCode::Space,
    runtime::NeutralKeyCode::Enter,
    runtime::NeutralKeyCode::Escape,
    runtime::NeutralKeyCode::Backspace,
    runtime::NeutralKeyCode::Tab,
    runtime::NeutralKeyCode::LeftShift,
    runtime::NeutralKeyCode::LeftCtrl,
    runtime::NeutralKeyCode::BracketLeft,
    runtime::NeutralKeyCode::BracketRight,
    runtime::NeutralKeyCode::PageUp,
    runtime::NeutralKeyCode::PageDown,
    runtime::NeutralKeyCode::Key0,
    runtime::NeutralKeyCode::Key1,
    runtime::NeutralKeyCode::Key2,
}};

[[nodiscard]] BriefingSceneError MakeSceneError(
    const BriefingSceneErrorCode code, const std::string_view message)
{
    return BriefingSceneError{
        .code = code,
        .message = std::string(message),
    };
}

[[nodiscard]] bool IsValidSceneId(const std::string_view scene_id) noexcept
{
    if (scene_id.empty() || scene_id.size() > kMaxSceneIdBytes)
        return false;
    for (const char ch : scene_id)
    {
        const bool is_alpha = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
        const bool is_digit = (ch >= '0' && ch <= '9');
        if (!is_alpha && !is_digit && ch != '_' && ch != '-')
            return false;
    }
    return true;
}

[[nodiscard]] bool IsValidDisplayLabel(const std::string_view label) noexcept
{
    if (label.empty() || label.size() > kMaxDisplayLabelBytes)
        return false;
    bool has_visible = false;
    for (const char ch : label)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20U || byte >= 0x7FU)
            return false;
        if (ch != ' ')
            has_visible = true;
    }
    return has_visible;
}

[[nodiscard]] bool AsciiEqualIgnoreCase(
    const std::string_view lhs, const std::string_view rhs) noexcept
{
    if (lhs.size() != rhs.size())
        return false;
    for (std::size_t i = 0U; i < lhs.size(); ++i)
    {
        char a = lhs[i];
        char b = rhs[i];
        if (a >= 'A' && a <= 'Z')
            a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
            b = static_cast<char>(b - 'A' + 'a');
        if (a != b)
            return false;
    }
    return true;
}

[[nodiscard]] bool IsWindowsReservedDeviceStem(const std::string_view stem) noexcept
{
    std::string_view trimmed = stem;
    while (!trimmed.empty() && trimmed.back() == ' ')
        trimmed.remove_suffix(1U);

    if (AsciiEqualIgnoreCase(trimmed, "con") || AsciiEqualIgnoreCase(trimmed, "prn") ||
        AsciiEqualIgnoreCase(trimmed, "aux") || AsciiEqualIgnoreCase(trimmed, "nul") ||
        AsciiEqualIgnoreCase(trimmed, "conin$") || AsciiEqualIgnoreCase(trimmed, "conout$") ||
        AsciiEqualIgnoreCase(trimmed, "clock$"))
    {
        return true;
    }
    if (trimmed.size() == 4U && trimmed[3] >= '1' && trimmed[3] <= '9')
    {
        const std::string_view prefix = trimmed.substr(0U, 3U);
        if (AsciiEqualIgnoreCase(prefix, "com") || AsciiEqualIgnoreCase(prefix, "lpt"))
            return true;
    }
    return false;
}

[[nodiscard]] bool IsSafeRelativePackagePath(const std::string_view path) noexcept
{
    if (path.empty() || path.size() > kMaxRelativePackagePathBytes)
        return false;
    if (path.front() == '/' || path.front() == '\\' || path.back() == '/' || path.back() == '\\')
        return false;

    for (const char ch : path)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20U || byte >= 0x7FU)
            return false;
        if (ch == ':' || ch == '<' || ch == '>' || ch == '"' || ch == '|' || ch == '?' ||
            ch == '*')
        {
            return false;
        }
    }

    std::size_t cursor = 0U;
    while (cursor < path.size())
    {
        std::size_t sep = cursor;
        while (sep < path.size() && path[sep] != '/' && path[sep] != '\\')
            ++sep;

        const std::string_view segment = path.substr(cursor, sep - cursor);
        if (segment.empty() || segment == "." || segment == "..")
            return false;
        if (segment.back() == ' ' || segment.back() == '.')
            return false;

        const std::size_t dot = segment.find('.');
        std::string_view stem =
            dot == std::string_view::npos ? segment : segment.substr(0U, dot);
        while (!stem.empty() && stem.back() == ' ')
            stem.remove_suffix(1U);
        if (IsWindowsReservedDeviceStem(stem))
            return false;

        if (sep == path.size())
            break;
        cursor = sep + 1U;
    }

    try
    {
        const std::filesystem::path fs_path(path);
        if (fs_path.empty() || fs_path.is_absolute() || fs_path.has_root_path() ||
            fs_path.has_root_name() || fs_path.has_root_directory())
        {
            return false;
        }
        for (const auto &part : fs_path)
        {
            if (part == "." || part == "..")
                return false;
        }
    }
    catch (...)
    {
        return false;
    }

    return true;
}

[[nodiscard]] std::string UppercaseAscii(const std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    for (const char ch : input)
    {
        if (ch >= 'a' && ch <= 'z')
            out.push_back(static_cast<char>(ch - 'a' + 'A'));
        else
            out.push_back(ch);
    }
    return out;
}

[[nodiscard]] std::string LowercaseAscii(const std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    for (const char ch : input)
    {
        if (ch >= 'A' && ch <= 'Z')
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        else
            out.push_back(ch);
    }
    return out;
}

[[nodiscard]] bool IsAsciiWhitespace(const char ch) noexcept
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f';
}

[[nodiscard]] std::string SanitizeSingleLineMetadata(
    const std::string_view raw, const std::size_t max_bytes)
{
    if (raw.empty() || max_bytes == 0U)
        return {};

    std::size_t begin = 0U;
    while (begin < raw.size() && IsAsciiWhitespace(raw[begin]))
        ++begin;

    std::size_t end = raw.size();
    while (end > begin && IsAsciiWhitespace(raw[end - 1U]))
        --end;

    const std::string_view trimmed = raw.substr(begin, end - begin);
    if (trimmed.empty())
        return {};

    for (const char ch : trimmed)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20U || byte >= 0x7FU)
            return {};
    }

    std::string_view bounded =
        trimmed.size() > max_bytes ? trimmed.substr(0U, max_bytes) : trimmed;
    while (!bounded.empty() && bounded.back() == ' ')
        bounded.remove_suffix(1U);

    if (bounded.empty())
        return {};

    return std::string(bounded);
}

[[nodiscard]] std::string SanitizeBriefingText(
    const std::string_view raw, const std::size_t max_bytes)
{
    if (raw.empty() || max_bytes == 0U)
        return {};

    std::string out;
    out.reserve(std::min<std::size_t>(raw.size(), max_bytes));

    bool seen_visible = false;
    for (std::size_t i = 0U; i < raw.size() && out.size() < max_bytes; ++i)
    {
        const char ch = raw[i];
        if (ch == '\r' || ch == '\n')
        {
            if (ch == '\r' && (i + 1U) < raw.size() && raw[i + 1U] == '\n')
                ++i;
            if (seen_visible)
            {
                while (!out.empty() && out.back() == ' ')
                    out.pop_back();
                if (out.size() < max_bytes)
                    out.push_back('\n');
            }
            continue;
        }
        if (ch == '\t')
        {
            if (seen_visible)
                out.push_back(' ');
            continue;
        }

        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20U || byte >= 0x7FU)
            continue;

        if (!seen_visible)
        {
            if (ch == ' ')
                continue;
            seen_visible = true;
        }
        out.push_back(ch);
    }

    while (!out.empty() && (out.back() == ' ' || out.back() == '\n'))
        out.pop_back();

    return out;
}
} // namespace

std::string_view BriefingSceneErrorCodeName(const BriefingSceneErrorCode code) noexcept
{
    switch (code)
    {
    case BriefingSceneErrorCode::EmptyRoster:
        return "empty-roster";
    case BriefingSceneErrorCode::TooManyScenes:
        return "too-many-scenes";
    case BriefingSceneErrorCode::InvalidMissionSlot:
        return "invalid-mission-slot";
    case BriefingSceneErrorCode::DuplicateMissionSlot:
        return "duplicate-mission-slot";
    case BriefingSceneErrorCode::InvalidSceneId:
        return "invalid-scene-id";
    case BriefingSceneErrorCode::DuplicateSceneId:
        return "duplicate-scene-id";
    case BriefingSceneErrorCode::InvalidDisplayLabel:
        return "invalid-display-label";
    case BriefingSceneErrorCode::UnsafePackagePath:
        return "unsafe-package-path";
    case BriefingSceneErrorCode::InvalidPrerequisite:
        return "invalid-prerequisite";
    }
    return "unknown";
}

std::vector<BriefingSceneEntry> DefaultProjectBriefingScenes()
{
    return {
        BriefingSceneEntry{
            .mission_slot = 0U,
            .scene_id = "training_courtyard",
            .display_label = "TRAINING COURTYARD",
            .relative_package_path = "samples/sdk6/training_courtyard.ooscene",
            .prereq_slots = {},
            .prereq_count = 0U,
        },
        BriefingSceneEntry{
            .mission_slot = 1U,
            .scene_id = "dockyard_infiltration",
            .display_label = "DOCKYARD INFILTRATION",
            .relative_package_path = "samples/sdk6/dockyard_infiltration.ooscene",
            .prereq_slots = {0U, 0U, 0U, 0U},
            .prereq_count = 1U,
        },
        BriefingSceneEntry{
            .mission_slot = 2U,
            .scene_id = "research_facility",
            .display_label = "RESEARCH FACILITY",
            .relative_package_path = "samples/sdk6/research_facility.ooscene",
            .prereq_slots = {1U, 0U, 0U, 0U},
            .prereq_count = 1U,
        },
    };
}

std::vector<BriefingSceneEntry> BuildMountedLevelBriefingScenes(
    const std::span<const std::string> level_codes)
{
    const std::size_t max_entries =
        std::min<std::size_t>(kMaxBriefingScenes, profiles::kCampaignProgressMaxMissions);

    std::vector<BriefingSceneEntry> out;
    out.reserve(std::min<std::size_t>(level_codes.size(), max_entries));

    for (const std::string &raw_code : level_codes)
    {
        if (out.size() >= max_entries)
            break;

        if (!IsValidSceneId(raw_code))
            continue;

        std::string scene_id = LowercaseAscii(raw_code);
        if (!IsValidSceneId(scene_id))
            continue;

        const bool already_present = std::any_of(
            out.begin(), out.end(),
            [&scene_id](const BriefingSceneEntry &existing) {
                return existing.scene_id == scene_id;
            });
        if (already_present)
            continue;

        std::string display_label = "LEVEL ";
        display_label += UppercaseAscii(raw_code);
        if (display_label.size() > kMaxMountedLevelDisplayLabelBytes ||
            !IsValidDisplayLabel(display_label))
            continue;

        std::string relative_package_path = "level/";
        relative_package_path += scene_id;
        relative_package_path += ".oocook";
        if (!IsSafeRelativePackagePath(relative_package_path))
            continue;

        out.push_back(BriefingSceneEntry{
            .mission_slot = static_cast<std::uint16_t>(out.size()),
            .scene_id = std::move(scene_id),
            .display_label = std::move(display_label),
            .relative_package_path = std::move(relative_package_path),
            .prereq_slots = {},
            .prereq_count = 0U,
        });
    }

    return out;
}

void ApplyMountedBriefingMetadata(
    std::vector<BriefingSceneEntry> &scenes,
    const std::span<const MountedBriefingMetadataPatch> patches)
{
    if (scenes.empty() || patches.empty())
        return;

    for (const MountedBriefingMetadataPatch &patch : patches)
    {
        if (patch.scene_id.empty())
            continue;

        for (BriefingSceneEntry &entry : scenes)
        {
            if (!AsciiEqualIgnoreCase(entry.scene_id, patch.scene_id))
                continue;

            if (!patch.display_label.empty())
            {
                std::string sanitized_label =
                    SanitizeSingleLineMetadata(patch.display_label, kMaxBriefingDisplayLabelBytes);
                if (!sanitized_label.empty() && IsValidDisplayLabel(sanitized_label))
                    entry.display_label = std::move(sanitized_label);
            }

            if (!patch.location_line.empty())
            {
                std::string sanitized_location =
                    SanitizeSingleLineMetadata(patch.location_line, kMaxBriefingMetadataLineBytes);
                if (!sanitized_location.empty())
                    entry.location_line = std::move(sanitized_location);
            }

            if (!patch.sublocation_line.empty())
            {
                std::string sanitized_sublocation = SanitizeSingleLineMetadata(
                    patch.sublocation_line, kMaxBriefingMetadataLineBytes);
                if (!sanitized_sublocation.empty())
                    entry.sublocation_line = std::move(sanitized_sublocation);
            }

            if (!patch.briefing_text.empty())
            {
                std::string sanitized_briefing =
                    SanitizeBriefingText(patch.briefing_text, kMaxBriefingTextBytes);
                if (!sanitized_briefing.empty())
                    entry.briefing_text = std::move(sanitized_briefing);
            }
        }
    }
}

BriefingRoomSession::BriefingRoomSession()
    : scenes_(DefaultProjectBriefingScenes()),
      selected_index_(0U),
      progress_{},
      summary_(profiles::ComputeCampaignSummary(progress_)),
      brief_line_(profiles::FormatCampaignBriefLine(progress_))
{
}

std::expected<void, BriefingSceneError> BriefingRoomSession::SetScenes(
    std::vector<BriefingSceneEntry> scenes)
{
    if (scenes.empty())
    {
        return std::unexpected(MakeSceneError(
            BriefingSceneErrorCode::EmptyRoster, "briefing scene roster must not be empty"));
    }
    if (scenes.size() > kMaxBriefingScenes)
    {
        return std::unexpected(MakeSceneError(
            BriefingSceneErrorCode::TooManyScenes, "briefing scene roster exceeds maximum limit"));
    }

    std::uint64_t seen_slots = 0ULL;
    for (std::size_t i = 0U; i < scenes.size(); ++i)
    {
        const BriefingSceneEntry &entry = scenes[i];
        if (entry.mission_slot >= profiles::kCampaignProgressMaxMissions)
        {
            return std::unexpected(MakeSceneError(
                BriefingSceneErrorCode::InvalidMissionSlot, "briefing mission slot is out of range"));
        }
        const std::uint64_t slot_bit = std::uint64_t{1U} << entry.mission_slot;
        if ((seen_slots & slot_bit) != 0ULL)
        {
            return std::unexpected(MakeSceneError(
                BriefingSceneErrorCode::DuplicateMissionSlot,
                "briefing roster contains duplicate mission slot"));
        }
        seen_slots |= slot_bit;

        if (!IsValidSceneId(entry.scene_id))
        {
            return std::unexpected(MakeSceneError(
                BriefingSceneErrorCode::InvalidSceneId, "briefing scene identifier is invalid"));
        }
        for (std::size_t j = 0U; j < i; ++j)
        {
            if (scenes[j].scene_id == entry.scene_id)
            {
                return std::unexpected(MakeSceneError(
                    BriefingSceneErrorCode::DuplicateSceneId,
                    "briefing roster contains duplicate scene identifier"));
            }
        }

        if (!IsValidDisplayLabel(entry.display_label))
        {
            return std::unexpected(MakeSceneError(
                BriefingSceneErrorCode::InvalidDisplayLabel,
                "briefing scene display label is invalid"));
        }
        if (!IsSafeRelativePackagePath(entry.relative_package_path))
        {
            return std::unexpected(MakeSceneError(
                BriefingSceneErrorCode::UnsafePackagePath,
                "briefing scene package path must be a safe relative path"));
        }
        if (entry.prereq_count > entry.prereq_slots.size())
        {
            return std::unexpected(MakeSceneError(
                BriefingSceneErrorCode::InvalidPrerequisite,
                "briefing scene prerequisite count exceeds capacity"));
        }
        std::uint64_t seen_prereqs = 0ULL;
        for (std::size_t p = 0U; p < static_cast<std::size_t>(entry.prereq_count); ++p)
        {
            const std::uint16_t prereq = entry.prereq_slots[p];
            if (prereq >= profiles::kCampaignProgressMaxMissions || prereq == entry.mission_slot)
            {
                return std::unexpected(MakeSceneError(
                    BriefingSceneErrorCode::InvalidPrerequisite,
                    "briefing scene prerequisite slot is invalid or self-referential"));
            }
            const std::uint64_t prereq_bit = std::uint64_t{1U} << prereq;
            if ((seen_prereqs & prereq_bit) != 0ULL)
            {
                return std::unexpected(MakeSceneError(
                    BriefingSceneErrorCode::InvalidPrerequisite,
                    "briefing scene contains duplicate prerequisite slot"));
            }
            seen_prereqs |= prereq_bit;
        }
    }

    scenes_ = std::move(scenes);
    selected_index_ = 0U;
    return {};
}

void BriefingRoomSession::UpdateCampaignProgress(const profiles::CampaignProgressState &progress)
{
    progress_ = progress;
    summary_ = profiles::ComputeCampaignSummary(progress_);
    brief_line_ = profiles::FormatCampaignBriefLine(progress_);
}

std::expected<void, profiles::CampaignProgressError> BriefingRoomSession::RefreshFromStore(
    const profiles::CampaignProgressStore &store, const profiles::ProfileId profile_id,
    const profiles::CharacterId character_id)
{
    const auto loaded = store.Load(profile_id, character_id);
    if (!loaded)
        return std::unexpected(loaded.error());

    if (loaded->has_value())
        UpdateCampaignProgress((*loaded)->progress);
    else
        UpdateCampaignProgress(profiles::CampaignProgressState{});
    return {};
}

void BriefingRoomSession::SelectNextScene() noexcept
{
    if (scenes_.empty())
    {
        selected_index_ = 0U;
        return;
    }
    if (selected_index_ + 1U < scenes_.size())
        ++selected_index_;
}

void BriefingRoomSession::SelectPreviousScene() noexcept
{
    if (scenes_.empty())
    {
        selected_index_ = 0U;
        return;
    }
    if (selected_index_ > 0U)
        --selected_index_;
}

bool BriefingRoomSession::SelectScene(const std::size_t index) noexcept
{
    if (index >= scenes_.size())
        return false;
    selected_index_ = index;
    return true;
}

bool BriefingRoomSession::IsSceneUnlocked(const std::size_t index) const noexcept
{
    if (index >= scenes_.size())
        return false;
    const BriefingSceneEntry &entry = scenes_[index];
    return profiles::IsMissionSlotUnlocked(progress_, entry.mission_slot, entry.prereq_span());
}

bool BriefingRoomSession::CanDeploySelectedScene() const noexcept
{
    return !scenes_.empty() && selected_index_ < scenes_.size() &&
           IsSceneUnlocked(selected_index_);
}

const BriefingSceneEntry *BriefingRoomSession::selected_scene() const noexcept
{
    if (selected_index_ >= scenes_.size())
        return nullptr;
    return &scenes_[selected_index_];
}

std::string BriefingRoomSession::FormatSelectedSceneHudLine() const
{
    const BriefingSceneEntry *const scene = selected_scene();
    if (scene == nullptr)
        return "SCENE NONE - LOCKED";

    std::string line;
    line.reserve(scene->display_label.size() + 32U);
    line += "SCENE ";
    line += std::to_string(selected_index_ + 1U);
    line += '/';
    line += std::to_string(scenes_.size());
    line += ' ';
    line += UppercaseAscii(scene->display_label);
    line += IsSceneUnlocked(selected_index_) ? " - READY" : " - LOCKED";
    return line;
}

std::vector<std::string> BriefingRoomSession::FormatSelectedSceneBriefingLines(
    const std::size_t max_columns, const std::size_t max_lines) const
{
    const BriefingSceneEntry *const scene = selected_scene();
    if (scene == nullptr || scene->briefing_text.empty() || max_columns == 0U || max_lines == 0U)
        return {};

    std::vector<std::string> lines;
    lines.reserve(std::min<std::size_t>(max_lines, 16U));

    std::string current_line;
    current_line.reserve(std::min<std::size_t>(max_columns, 128U));
    std::string word;
    bool truncated = false;

    const std::size_t max_word_needed =
        (max_lines <= (std::numeric_limits<std::size_t>::max() - 1U) / max_columns)
            ? (max_lines * max_columns + 1U)
            : std::numeric_limits<std::size_t>::max();

    const auto flush_line = [&]() -> bool {
        if (current_line.empty())
            return true;
        if (lines.size() >= max_lines)
        {
            truncated = true;
            current_line.clear();
            return false;
        }
        lines.push_back(std::move(current_line));
        current_line.clear();
        return true;
    };

    const auto commit_word = [&]() -> bool {
        if (word.empty())
            return true;

        if (!current_line.empty())
        {
            if (current_line.size() < max_columns &&
                word.size() <= (max_columns - current_line.size() - 1U))
            {
                current_line.push_back(' ');
                current_line += word;
                word.clear();
                return true;
            }
            if (!flush_line())
            {
                word.clear();
                return false;
            }
        }

        if (lines.size() >= max_lines)
        {
            truncated = true;
            word.clear();
            return false;
        }

        std::size_t offset = 0U;
        while (offset < word.size())
        {
            const std::size_t remaining = word.size() - offset;
            if (remaining <= max_columns)
            {
                current_line.assign(word.data() + offset, remaining);
                offset = word.size();
            }
            else
            {
                current_line.assign(word.data() + offset, max_columns);
                offset += max_columns;
                if (!flush_line())
                {
                    word.clear();
                    return false;
                }
                if (lines.size() >= max_lines && offset < word.size())
                {
                    truncated = true;
                    word.clear();
                    return false;
                }
            }
        }

        word.clear();
        return true;
    };

    const std::string_view text = scene->briefing_text;
    for (std::size_t i = 0U; i < text.size(); ++i)
    {
        const char ch = text[i];
        if (ch == '\r' || ch == '\n')
        {
            if (ch == '\r' && (i + 1U) < text.size() && text[i + 1U] == '\n')
                ++i;
            if (!commit_word() || !flush_line())
                break;
            continue;
        }
        if (ch == ' ' || ch == '\t')
        {
            if (!commit_word())
                break;
            continue;
        }

        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20U || byte >= 0x7FU)
            continue;

        if (word.size() < max_word_needed)
        {
            if (ch >= 'a' && ch <= 'z')
                word.push_back(static_cast<char>(ch - 'a' + 'A'));
            else
                word.push_back(ch);
        }
    }

    if (!truncated)
    {
        if (commit_word())
            (void)flush_line();
    }

    if (truncated && !lines.empty() && max_columns >= 3U)
    {
        std::string &last = lines.back();
        const std::size_t keep = max_columns - 3U;
        if (last.size() <= keep)
        {
            last += "...";
        }
        else
        {
            std::size_t cut = keep;
            if (cut < last.size() && last[cut] != ' ')
            {
                const std::size_t prev_space = last.rfind(' ', cut);
                if (prev_space != std::string::npos && prev_space > 0U)
                    cut = prev_space;
            }
            last.resize(cut);
            while (!last.empty() && last.back() == ' ')
                last.pop_back();
            last += "...";
        }
    }

    return lines;
}

std::string_view FormatBindingDisplayToken(const runtime::NeutralControlBinding binding) noexcept
{
    if (!binding.IsBound())
    {
        return (binding.device == runtime::NeutralControlDevice::Unbound && binding.code == 0U)
                   ? std::string_view{"UNBOUND"}
                   : std::string_view{"INVALID"};
    }

    switch (binding.device)
    {
    case runtime::NeutralControlDevice::Unbound:
        return "UNBOUND";
    case runtime::NeutralControlDevice::Keyboard:
        switch (static_cast<runtime::NeutralKeyCode>(binding.code))
        {
        case runtime::NeutralKeyCode::None:
            return "INVALID";
        case runtime::NeutralKeyCode::W:
            return "KEY W";
        case runtime::NeutralKeyCode::A:
            return "KEY A";
        case runtime::NeutralKeyCode::S:
            return "KEY S";
        case runtime::NeutralKeyCode::D:
            return "KEY D";
        case runtime::NeutralKeyCode::Q:
            return "KEY Q";
        case runtime::NeutralKeyCode::E:
            return "KEY E";
        case runtime::NeutralKeyCode::R:
            return "KEY R";
        case runtime::NeutralKeyCode::F:
            return "KEY F";
        case runtime::NeutralKeyCode::V:
            return "KEY V";
        case runtime::NeutralKeyCode::Up:
            return "KEY UP";
        case runtime::NeutralKeyCode::Down:
            return "KEY DOWN";
        case runtime::NeutralKeyCode::Left:
            return "KEY LEFT";
        case runtime::NeutralKeyCode::Right:
            return "KEY RIGHT";
        case runtime::NeutralKeyCode::Space:
            return "KEY SPACE";
        case runtime::NeutralKeyCode::Enter:
            return "KEY ENTER";
        case runtime::NeutralKeyCode::Escape:
            return "KEY ESC";
        case runtime::NeutralKeyCode::Backspace:
            return "KEY BKSP";
        case runtime::NeutralKeyCode::Tab:
            return "KEY TAB";
        case runtime::NeutralKeyCode::LeftShift:
            return "KEY LSHIFT";
        case runtime::NeutralKeyCode::LeftCtrl:
            return "KEY LCTRL";
        case runtime::NeutralKeyCode::BracketLeft:
            return "KEY LBRK";
        case runtime::NeutralKeyCode::BracketRight:
            return "KEY RBRK";
        case runtime::NeutralKeyCode::PageUp:
            return "KEY PGUP";
        case runtime::NeutralKeyCode::PageDown:
            return "KEY PGDN";
        case runtime::NeutralKeyCode::Key0:
            return "KEY 0";
        case runtime::NeutralKeyCode::Key1:
            return "KEY 1";
        case runtime::NeutralKeyCode::Key2:
            return "KEY 2";
        case runtime::NeutralKeyCode::B:
            return "KEY B";
        case runtime::NeutralKeyCode::C:
            return "KEY C";
        case runtime::NeutralKeyCode::G:
            return "KEY G";
        case runtime::NeutralKeyCode::H:
            return "KEY H";
        case runtime::NeutralKeyCode::I:
            return "KEY I";
        case runtime::NeutralKeyCode::J:
            return "KEY J";
        case runtime::NeutralKeyCode::K:
            return "KEY K";
        case runtime::NeutralKeyCode::L:
            return "KEY L";
        case runtime::NeutralKeyCode::M:
            return "KEY M";
        case runtime::NeutralKeyCode::N:
            return "KEY N";
        case runtime::NeutralKeyCode::O:
            return "KEY O";
        case runtime::NeutralKeyCode::P:
            return "KEY P";
        case runtime::NeutralKeyCode::T:
            return "KEY T";
        case runtime::NeutralKeyCode::U:
            return "KEY U";
        case runtime::NeutralKeyCode::X:
            return "KEY X";
        case runtime::NeutralKeyCode::Y:
            return "KEY Y";
        case runtime::NeutralKeyCode::Z:
            return "KEY Z";
        case runtime::NeutralKeyCode::Key3:
            return "KEY 3";
        case runtime::NeutralKeyCode::Key4:
            return "KEY 4";
        case runtime::NeutralKeyCode::Key5:
            return "KEY 5";
        case runtime::NeutralKeyCode::Key6:
            return "KEY 6";
        case runtime::NeutralKeyCode::Key7:
            return "KEY 7";
        case runtime::NeutralKeyCode::Key8:
            return "KEY 8";
        case runtime::NeutralKeyCode::Key9:
            return "KEY 9";
        case runtime::NeutralKeyCode::RightShift:
            return "KEY RSHIFT";
        case runtime::NeutralKeyCode::RightCtrl:
            return "KEY RCTRL";
        case runtime::NeutralKeyCode::LeftAlt:
            return "KEY LALT";
        case runtime::NeutralKeyCode::RightAlt:
            return "KEY RALT";
        case runtime::NeutralKeyCode::Home:
            return "KEY HOME";
        case runtime::NeutralKeyCode::End:
            return "KEY END";
        case runtime::NeutralKeyCode::Insert:
            return "KEY INS";
        case runtime::NeutralKeyCode::Delete:
            return "KEY DEL";
        case runtime::NeutralKeyCode::Minus:
            return "KEY MINUS";
        case runtime::NeutralKeyCode::Equals:
            return "KEY EQUAL";
        case runtime::NeutralKeyCode::Comma:
            return "KEY COMMA";
        case runtime::NeutralKeyCode::Period:
            return "KEY DOT";
        case runtime::NeutralKeyCode::Slash:
            return "KEY SLASH";
        case runtime::NeutralKeyCode::Semicolon:
            return "KEY SEMI";
        case runtime::NeutralKeyCode::Apostrophe:
            return "KEY QUOTE";
        case runtime::NeutralKeyCode::Backslash:
            return "KEY BSLSH";
        case runtime::NeutralKeyCode::Grave:
            return "KEY GRAVE";
        case runtime::NeutralKeyCode::CapsLock:
            return "KEY CAPS";
        case runtime::NeutralKeyCode::Kp0:
            return "KEY KP0";
        case runtime::NeutralKeyCode::Kp1:
            return "KEY KP1";
        case runtime::NeutralKeyCode::Kp2:
            return "KEY KP2";
        case runtime::NeutralKeyCode::Kp3:
            return "KEY KP3";
        case runtime::NeutralKeyCode::Kp4:
            return "KEY KP4";
        case runtime::NeutralKeyCode::Kp5:
            return "KEY KP5";
        case runtime::NeutralKeyCode::Kp6:
            return "KEY KP6";
        case runtime::NeutralKeyCode::Kp7:
            return "KEY KP7";
        case runtime::NeutralKeyCode::Kp8:
            return "KEY KP8";
        case runtime::NeutralKeyCode::Kp9:
            return "KEY KP9";
        case runtime::NeutralKeyCode::KpPeriod:
            return "KEY KPDOT";
        case runtime::NeutralKeyCode::KpPlus:
            return "KEY KPADD";
        case runtime::NeutralKeyCode::KpMinus:
            return "KEY KPSUB";
        case runtime::NeutralKeyCode::KpMultiply:
            return "KEY KPMUL";
        case runtime::NeutralKeyCode::KpDivide:
            return "KEY KPDIV";
        }
        return "INVALID";
    case runtime::NeutralControlDevice::MouseButton:
        switch (static_cast<runtime::NeutralMouseButton>(binding.code))
        {
        case runtime::NeutralMouseButton::None:
            return "INVALID";
        case runtime::NeutralMouseButton::Left:
            return "MOUSE L";
        case runtime::NeutralMouseButton::Right:
            return "MOUSE R";
        case runtime::NeutralMouseButton::Middle:
            return "MOUSE M";
        case runtime::NeutralMouseButton::X1:
            return "MOUSE X1";
        case runtime::NeutralMouseButton::X2:
            return "MOUSE X2";
        }
        return "INVALID";
    case runtime::NeutralControlDevice::GamepadButton:
        switch (static_cast<runtime::NeutralGamepadButton>(binding.code))
        {
        case runtime::NeutralGamepadButton::None:
            return "INVALID";
        case runtime::NeutralGamepadButton::South:
            return "GP SOUTH";
        case runtime::NeutralGamepadButton::East:
            return "GP EAST";
        case runtime::NeutralGamepadButton::West:
            return "GP WEST";
        case runtime::NeutralGamepadButton::North:
            return "GP NORTH";
        case runtime::NeutralGamepadButton::LeftShoulder:
            return "GP LB";
        case runtime::NeutralGamepadButton::RightShoulder:
            return "GP RB";
        case runtime::NeutralGamepadButton::LeftTrigger:
            return "GP LT";
        case runtime::NeutralGamepadButton::RightTrigger:
            return "GP RT";
        case runtime::NeutralGamepadButton::Back:
            return "GP BACK";
        case runtime::NeutralGamepadButton::Start:
            return "GP START";
        case runtime::NeutralGamepadButton::DpadUp:
            return "GP UP";
        case runtime::NeutralGamepadButton::DpadDown:
            return "GP DOWN";
        case runtime::NeutralGamepadButton::DpadLeft:
            return "GP LEFT";
        case runtime::NeutralGamepadButton::DpadRight:
            return "GP RIGHT";
        case runtime::NeutralGamepadButton::LeftStick:
            return "GP LS";
        case runtime::NeutralGamepadButton::RightStick:
            return "GP RS";
        }
        return "INVALID";
    }
    return "INVALID";
}

std::string FormatConflictMessage(
    const runtime::InputBindingProfile &profile, const runtime::NeutralControlBinding binding)
{
    if (!binding.IsBound() || !runtime::IsValidControlBinding(binding))
        return "BINDING UNAVAILABLE";

    for (std::size_t index = 0U; index < profile.actions.size(); ++index)
    {
        const runtime::ActionBindingPair &pair = profile.actions[index];
        if (pair.primary != binding && pair.secondary != binding)
            continue;
        std::string message = pair.secondary == binding ? "IN USE BY SECONDARY " : "IN USE BY ";
        const std::string_view action_name =
            runtime::LogicalInputActionName(static_cast<runtime::LogicalInputAction>(index));
        message.reserve(message.size() + action_name.size());
        for (const char ch : action_name)
        {
            if (ch == '_')
                message.push_back(' ');
            else if (ch >= 'a' && ch <= 'z')
                message.push_back(static_cast<char>(ch - 'a' + 'A'));
            else
                message.push_back(ch);
        }
        return message;
    }
    return "BINDING UNAVAILABLE";
}

std::expected<void, runtime::InputBindingError> InteractiveControlsEditor::LoadFromProfile(
    const runtime::InputBindingProfile &profile)
{
    const auto valid = runtime::ValidateInputBindingProfile(profile);
    if (!valid)
        return std::unexpected(valid.error());

    profile_ = profile;
    dirty_ = false;
    status_label_ = "LOADED";
    return {};
}

std::expected<void, runtime::InputBindingError> InteractiveControlsEditor::LoadFromFile(
    const std::filesystem::path &path)
{
    const auto loaded = runtime::LoadInputBindingProfileFromFile(path);
    if (!loaded)
    {
        status_label_ = "LOAD ERROR";
        return std::unexpected(loaded.error());
    }

    profile_ = *loaded;
    dirty_ = false;
    status_label_ = "LOADED";
    return {};
}

std::expected<void, runtime::InputBindingError> InteractiveControlsEditor::SaveToFile(
    const std::filesystem::path &path)
{
    const auto saved = runtime::SaveInputBindingProfileToFile(path, profile_);
    if (!saved)
    {
        status_label_ = "SAVE ERROR";
        return std::unexpected(saved.error());
    }

    dirty_ = false;
    status_label_ = "SAVED";
    return {};
}

void InteractiveControlsEditor::SelectNextAction() noexcept
{
    if (selected_action_index_ + 1U < runtime::kLogicalInputActionCount)
        ++selected_action_index_;
}

void InteractiveControlsEditor::SelectPreviousAction() noexcept
{
    if (selected_action_index_ > 0U)
        --selected_action_index_;
}

bool InteractiveControlsEditor::SelectAction(const std::size_t index) noexcept
{
    if (index >= runtime::kLogicalInputActionCount)
        return false;
    selected_action_index_ = index;
    return true;
}

bool InteractiveControlsEditor::SelectSlot(const runtime::BindingSlot slot) noexcept
{
    if (slot != runtime::BindingSlot::Primary && slot != runtime::BindingSlot::Secondary)
        return false;
    selected_slot_ = slot;
    return true;
}

void InteractiveControlsEditor::CycleSelectedPrimaryBinding()
{
    const runtime::LogicalInputAction action = selected_action();
    const std::size_t index = static_cast<std::size_t>(action);
    const runtime::NeutralControlBinding current = profile_.actions[index].primary;

    std::size_t next_index = 0U;
    if (current.device == runtime::NeutralControlDevice::Keyboard)
    {
        for (std::size_t i = 0U; i < kCycleableKeys.size(); ++i)
        {
            if (static_cast<std::uint16_t>(kCycleableKeys[i]) == current.code)
            {
                next_index = (i + 1U) % kCycleableKeys.size();
                break;
            }
        }
    }

    const runtime::NeutralControlBinding next_binding =
        runtime::NeutralControlBinding::Key(kCycleableKeys[next_index]);
    const auto rebound = runtime::RebindAction(
        profile_, action, runtime::BindingSlot::Primary, next_binding,
        runtime::RebindConflictPolicy::SwapWithConflictingSlot);
    if (rebound.has_value())
    {
        dirty_ = true;
        status_label_ = "MODIFIED";
    }
}

std::expected<void, runtime::InputBindingError> InteractiveControlsEditor::RebindSelected(
    const runtime::NeutralControlBinding binding, const runtime::RebindConflictPolicy policy)
{
    const auto rebound =
        runtime::RebindAction(profile_, selected_action(), selected_slot_, binding, policy);
    if (!rebound)
    {
        if (rebound.error().code == runtime::InputBindingErrorCode::BindingConflict)
            status_label_ = FormatConflictMessage(profile_, binding);
        else
            status_label_ = "BINDING UNAVAILABLE";
        return std::unexpected(rebound.error());
    }

    dirty_ = true;
    status_label_ = binding.IsBound()
                        ? "MODIFIED"
                        : (selected_slot_ == runtime::BindingSlot::Secondary ? "SECONDARY CLEARED"
                                                                             : "PRIMARY CLEARED");
    return {};
}

std::expected<void, runtime::InputBindingError> InteractiveControlsEditor::ClearSelected()
{
    return RebindSelected(
        runtime::NeutralControlBinding::Unbound(), runtime::RebindConflictPolicy::RejectOnConflict);
}

void InteractiveControlsEditor::ResetToDefaults()
{
    runtime::ResetToDefaults(profile_);
    dirty_ = true;
    status_label_ = "DEFAULTS";
}

std::string InteractiveControlsEditor::FormatSelectedActionLine() const
{
    const runtime::LogicalInputAction action = selected_action();
    const runtime::ActionBindingPair &pair = profile_.actions[static_cast<std::size_t>(action)];

    std::string line;
    line.reserve(64U);
    line += UppercaseAscii(runtime::LogicalInputActionName(action));
    line += "  ";
    line += FormatBindingDisplayToken(pair.primary);
    line += " / ";
    line += FormatBindingDisplayToken(pair.secondary);
    return line;
}

std::string_view InteractiveControlsEditor::FormatBindingDisplayToken(
    const runtime::NeutralControlBinding binding) noexcept
{
    return omega::app::FormatBindingDisplayToken(binding);
}

std::string InteractiveControlsEditor::FormatConflictMessage(
    const runtime::InputBindingProfile &profile, const runtime::NeutralControlBinding binding)
{
    return omega::app::FormatConflictMessage(profile, binding);
}

runtime::LogicalInputAction InteractiveControlsEditor::selected_action() const noexcept
{
    const std::size_t bounded =
        std::min<std::size_t>(selected_action_index_, runtime::kLogicalInputActionCount - 1U);
    return static_cast<runtime::LogicalInputAction>(bounded);
}
} // namespace omega::app
