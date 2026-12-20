#pragma once

#include "omega/persistence/save_database.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace omega::persistence
{
// OpenOmega-owned native PC multi-slot save store built over SaveDatabase.
// Stores bounded native PC progress/checkpoint snapshots and optional read-only
// PS2 memory card provenance records; makes no claim about retail PS2 save
// formats and never mutates any user-supplied .ps2 card image.
inline constexpr std::size_t kMaxPcSaveSlots = 8U;
inline constexpr std::size_t kMaxPcSaveSlotLabelBytes = 32U;
inline constexpr std::size_t kMaxPcSaveAgentNameBytes = 24U;
inline constexpr std::size_t kMaxPcSaveLevelCodeBytes = 16U;
inline constexpr std::size_t kMaxPcSaveCheckpointBlobBytes = 16U * 1024U;
inline constexpr std::size_t kMaxPcSaveImportedPs2DirBytes = 32U;

enum class PcSaveSlotErrorCode : std::uint8_t
{
    InvalidSlotIndex = 0U,
    InvalidField = 1U,
    BlobTooLarge = 2U,
    CorruptRecord = 3U,
    StorageFailure = 4U,
    Ps2ImportFailed = 5U,
};

[[nodiscard]] constexpr std::string_view PcSaveSlotErrorCodeName(
    const PcSaveSlotErrorCode code) noexcept
{
    switch (code)
    {
    case PcSaveSlotErrorCode::InvalidSlotIndex:
        return "invalid-slot-index";
    case PcSaveSlotErrorCode::InvalidField:
        return "invalid-field";
    case PcSaveSlotErrorCode::BlobTooLarge:
        return "blob-too-large";
    case PcSaveSlotErrorCode::CorruptRecord:
        return "corrupt-record";
    case PcSaveSlotErrorCode::StorageFailure:
        return "storage-failure";
    case PcSaveSlotErrorCode::Ps2ImportFailed:
        return "ps2-import-failed";
    }
    return "unknown";
}

struct PcSaveSlotError
{
    PcSaveSlotErrorCode code = PcSaveSlotErrorCode::StorageFailure;
    std::string message;
};

struct PcSaveSlotSummary
{
    std::uint32_t slot_index = 0U;
    bool occupied = false;
    std::string label;
    std::string agent_name;
    std::string level_code;
    std::uint32_t mission_slot = 0U;
    std::uint64_t saved_epoch_ms = 0U;
    std::uint64_t objective_mask = 0U;
    std::uint64_t checkpoint_mask = 0U;
    std::uint32_t player_health = 0U;
    std::uint32_t player_ammo = 0U;
    std::uint32_t checkpoint_blob_bytes = 0U;
    bool imported_from_ps2_card = false;
    std::string imported_ps2_save_dir;
    std::uint32_t agent_variant_index = 0U;

    [[nodiscard]] bool operator==(const PcSaveSlotSummary&) const = default;
};

struct PcSaveSlotRecord
{
    PcSaveSlotSummary summary;
    std::vector<std::byte> checkpoint_blob;

    [[nodiscard]] bool operator==(const PcSaveSlotRecord&) const = default;
};

// [owning persistence/game thread] Non-owning view over an active SaveDatabase.
// Caller keeps `database` alive for the lifetime of this store.
class PcSaveSlotStore final
{
public:
    explicit PcSaveSlotStore(SaveDatabase& database) noexcept;

    [[nodiscard]] std::expected<std::array<PcSaveSlotSummary, kMaxPcSaveSlots>, PcSaveSlotError>
    ListSlots() const;

    [[nodiscard]] std::expected<std::optional<PcSaveSlotRecord>, PcSaveSlotError>
    ReadSlot(std::size_t slot_index) const;

    [[nodiscard]] std::expected<PcSaveSlotSummary, PcSaveSlotError>
    WriteSlot(std::size_t slot_index, const PcSaveSlotRecord& record);

    // Returns true if an existing slot record was erased, false if the slot was already empty.
    [[nodiscard]] std::expected<bool, PcSaveSlotError>
    DeleteSlot(std::size_t slot_index);

    // Read-only provenance import from a standard 8 MiB PS2 memory card image (.ps2,
    // 512B logical or 528B raw+ECC). Validates container/filesystem structure without
    // modifying the card file or decoding game-proprietary save payloads.
    [[nodiscard]] std::expected<PcSaveSlotSummary, PcSaveSlotError>
    ImportPs2CardSaveMetadata(std::size_t slot_index,
                              const std::filesystem::path& card_path,
                              std::string_view save_dir_name,
                              std::string_view label = {},
                              std::uint64_t saved_epoch_ms = 0U);

private:
    SaveDatabase* database_ = nullptr;
};
} // namespace omega::persistence
