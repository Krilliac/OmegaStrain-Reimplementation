#pragma once

#include "omega/profiles/campaign_progress.h"
#include "omega/runtime/input_bindings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace omega::app
{
inline constexpr std::size_t kMaxBriefingScenes = 32U;
inline constexpr std::size_t kMaxBriefingScenePrereqs = 4U;
inline constexpr std::size_t kMaxBriefingDisplayLabelBytes = 80U;
inline constexpr std::size_t kMaxBriefingMetadataLineBytes = 80U;
inline constexpr std::size_t kMaxBriefingTextBytes = 2048U;

// Project-owned clean-room briefing scene metadata entry. Asserts no retail
// mission identifier, roster order, or host filesystem layout.
struct BriefingSceneEntry final
{
    std::uint16_t mission_slot = 0U;
    std::string scene_id;
    std::string display_label;
    std::string relative_package_path;
    std::array<std::uint16_t, kMaxBriefingScenePrereqs> prereq_slots{};
    std::uint8_t prereq_count = 0U;
    // Optional mounted-level metadata supplied from user-owned disc strings
    // (empty when unavailable or on synthetic project scenes).
    std::string location_line{};
    std::string sublocation_line{};
    std::string briefing_text{};

    [[nodiscard]] std::span<const std::uint16_t> prereq_span() const noexcept
    {
        const std::size_t bounded = prereq_count <= prereq_slots.size()
                                        ? static_cast<std::size_t>(prereq_count)
                                        : prereq_slots.size();
        return std::span<const std::uint16_t>(prereq_slots.data(), bounded);
    }

    [[nodiscard]] bool operator==(const BriefingSceneEntry &) const = default;
};

// Project-owned metadata patch applied to mounted briefing scene entries from
// user-supplied level string tables. Asserts no retail mission names or layout.
struct MountedBriefingMetadataPatch final
{
    std::string scene_id{};
    std::string display_label{};
    std::string location_line{};
    std::string sublocation_line{};
    std::string briefing_text{};

    [[nodiscard]] bool operator==(const MountedBriefingMetadataPatch &) const = default;
};

enum class BriefingSceneErrorCode : std::uint8_t
{
    EmptyRoster = 0U,
    TooManyScenes,
    InvalidMissionSlot,
    DuplicateMissionSlot,
    InvalidSceneId,
    DuplicateSceneId,
    InvalidDisplayLabel,
    UnsafePackagePath,
    InvalidPrerequisite,
};

[[nodiscard]] std::string_view BriefingSceneErrorCodeName(BriefingSceneErrorCode code) noexcept;

struct BriefingSceneError final
{
    BriefingSceneErrorCode code = BriefingSceneErrorCode::InvalidSceneId;
    std::string message;

    [[nodiscard]] bool operator==(const BriefingSceneError &) const = default;
};

// [any thread; reentrant] Returns the three clean-room SDK-6 project scenes
// (training_courtyard, dockyard_infiltration requiring slot 0, and
// research_facility requiring slot 1). Strictly project-owned; zero retail IDs.
[[nodiscard]] std::vector<BriefingSceneEntry> DefaultProjectBriefingScenes();

// [any thread; reentrant] Builds clean-room unlocked briefing scene entries
// for up to kMaxBriefingScenes valid, unique mounted level codes
// (case-insensitive deduplication). Invalid or duplicate codes are skipped
// deterministically; each valid code produces mission_slot = output index
// (0..N-1), scene_id = lowercased ASCII level code,
// display_label = "LEVEL " + uppercased ASCII level code,
// relative_package_path = "level/" + lowercased ASCII level code + ".oocook",
// and prereq_count = 0U (always unlocked). Strictly clean-room; asserts no
// retail mission names, campaign order, or host filesystem layout.
[[nodiscard]] std::vector<BriefingSceneEntry> BuildMountedLevelBriefingScenes(
    std::span<const std::string> level_codes);

// [any thread; reentrant on disjoint scene vectors] Applies sanitized optional
// metadata patches to matching entries in `scenes` (ASCII case-insensitive
// match on `scene_id`). Non-empty `display_label`, `location_line`, and
// `sublocation_line` values are trimmed, validated as printable ASCII, and
// bounded to 80 bytes; invalid or empty `display_label` patches are skipped so
// existing fallback labels (e.g. "LEVEL CODE") are preserved. `briefing_text`
// collapses CR/LF to `\n`, strips non-printable control bytes, and bounds to
// 2048 bytes.
void ApplyMountedBriefingMetadata(
    std::vector<BriefingSceneEntry> &scenes,
    std::span<const MountedBriefingMetadataPatch> patches);

// Owned UI/application session model for the Briefing Room campaign summary and
// clean-room scene selector. Externally serialized on the owning game/UI thread;
// RefreshFromStore must run on the SaveDatabase's owning persistence/game thread.
class BriefingRoomSession final
{
public:
    BriefingRoomSession();

    BriefingRoomSession(const BriefingRoomSession &) = default;
    BriefingRoomSession &operator=(const BriefingRoomSession &) = default;
    BriefingRoomSession(BriefingRoomSession &&) = default;
    BriefingRoomSession &operator=(BriefingRoomSession &&) = default;
    ~BriefingRoomSession() = default;

    [[nodiscard]] std::expected<void, BriefingSceneError> SetScenes(
        std::vector<BriefingSceneEntry> scenes);

    void UpdateCampaignProgress(const profiles::CampaignProgressState &progress);

    [[nodiscard]] std::expected<void, profiles::CampaignProgressError> RefreshFromStore(
        const profiles::CampaignProgressStore &store, profiles::ProfileId profile_id,
        profiles::CharacterId character_id);

    void SelectNextScene() noexcept;
    void SelectPreviousScene() noexcept;
    [[nodiscard]] bool SelectScene(std::size_t index) noexcept;

    [[nodiscard]] bool IsSceneUnlocked(std::size_t index) const noexcept;
    [[nodiscard]] bool CanDeploySelectedScene() const noexcept;

    [[nodiscard]] const std::vector<BriefingSceneEntry> &scenes() const noexcept
    {
        return scenes_;
    }
    [[nodiscard]] std::size_t selected_index() const noexcept
    {
        return selected_index_;
    }
    [[nodiscard]] const BriefingSceneEntry *selected_scene() const noexcept;
    [[nodiscard]] const profiles::CampaignProgressState &progress() const noexcept
    {
        return progress_;
    }
    [[nodiscard]] const profiles::CampaignSummary &summary() const noexcept
    {
        return summary_;
    }
    [[nodiscard]] std::string_view brief_line() const noexcept
    {
        return brief_line_;
    }
    [[nodiscard]] std::string FormatSelectedSceneHudLine() const;
    [[nodiscard]] std::vector<std::string> FormatSelectedSceneBriefingLines(
        std::size_t max_columns = 56U, std::size_t max_lines = 8U) const;

private:
    std::vector<BriefingSceneEntry> scenes_{};
    std::size_t selected_index_ = 0U;
    profiles::CampaignProgressState progress_{};
    profiles::CampaignSummary summary_{};
    std::string brief_line_{};
};

// [any thread; reentrant] Maps any neutral control binding into a concise,
// uppercase ASCII display token safe for 3x5 project-font cards and HUD rows
// (e.g. "KEY W", "MOUSE L", "GP SOUTH", "UNBOUND").
[[nodiscard]] std::string_view FormatBindingDisplayToken(
    runtime::NeutralControlBinding binding) noexcept;

// [any thread; reentrant] Formats an uppercase ASCII conflict status message for a control
// binding already assigned inside `profile` (e.g. "IN USE BY MOVE BACK" or
// "IN USE BY SECONDARY MOVE FORWARD"), or "BINDING UNAVAILABLE" when not found or invalid.
[[nodiscard]] std::string FormatConflictMessage(
    const runtime::InputBindingProfile &profile, runtime::NeutralControlBinding binding);

// Owned UI/application session model for interactive input binding edits and
// atomic file persistence. Externally serialized on the owning game/UI thread.
class InteractiveControlsEditor final
{
public:
    InteractiveControlsEditor() = default;

    InteractiveControlsEditor(const InteractiveControlsEditor &) = default;
    InteractiveControlsEditor &operator=(const InteractiveControlsEditor &) = default;
    InteractiveControlsEditor(InteractiveControlsEditor &&) = default;
    InteractiveControlsEditor &operator=(InteractiveControlsEditor &&) = default;
    ~InteractiveControlsEditor() = default;

    [[nodiscard]] std::expected<void, runtime::InputBindingError> LoadFromProfile(
        const runtime::InputBindingProfile &profile);

    [[nodiscard]] std::expected<void, runtime::InputBindingError> LoadFromFile(
        const std::filesystem::path &path);

    [[nodiscard]] std::expected<void, runtime::InputBindingError> SaveToFile(
        const std::filesystem::path &path);

    void SelectNextAction() noexcept;
    void SelectPreviousAction() noexcept;
    [[nodiscard]] bool SelectAction(std::size_t index) noexcept;
    [[nodiscard]] bool SelectSlot(runtime::BindingSlot slot) noexcept;

    void CycleSelectedPrimaryBinding();
    [[nodiscard]] std::expected<void, runtime::InputBindingError> RebindSelected(
        runtime::NeutralControlBinding binding,
        runtime::RebindConflictPolicy policy = runtime::RebindConflictPolicy::RejectOnConflict);
    [[nodiscard]] std::expected<void, runtime::InputBindingError> ClearSelected();
    void ResetToDefaults();

    [[nodiscard]] std::string FormatSelectedActionLine() const;
    [[nodiscard]] static std::string_view FormatBindingDisplayToken(
        runtime::NeutralControlBinding binding) noexcept;
    [[nodiscard]] static std::string FormatConflictMessage(
        const runtime::InputBindingProfile &profile, runtime::NeutralControlBinding binding);

    [[nodiscard]] const runtime::InputBindingProfile &profile() const noexcept
    {
        return profile_;
    }
    [[nodiscard]] std::size_t selected_action_index() const noexcept
    {
        return selected_action_index_;
    }
    [[nodiscard]] runtime::LogicalInputAction selected_action() const noexcept;
    [[nodiscard]] runtime::BindingSlot selected_slot() const noexcept
    {
        return selected_slot_;
    }
    [[nodiscard]] bool dirty() const noexcept
    {
        return dirty_;
    }
    [[nodiscard]] std::string_view status_label() const noexcept
    {
        return status_label_;
    }

private:
    runtime::InputBindingProfile profile_ = runtime::DefaultInputBindingProfile();
    std::size_t selected_action_index_ = 0U;
    runtime::BindingSlot selected_slot_ = runtime::BindingSlot::Primary;
    bool dirty_ = false;
    std::string status_label_ = "READY";
};
} // namespace omega::app
