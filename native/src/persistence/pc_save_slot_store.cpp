#include "omega/persistence/pc_save_slot_store.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace omega::persistence
{
namespace
{
using namespace std::string_view_literals;

constexpr std::array<std::byte, 8U> kSlotMagicV1{
    std::byte{'O'}, std::byte{'O'}, std::byte{'S'}, std::byte{'L'},
    std::byte{'O'}, std::byte{'T'}, std::byte{'0'}, std::byte{'1'},
};
constexpr std::array<std::byte, 8U> kSlotMagicV2{
    std::byte{'O'}, std::byte{'O'}, std::byte{'S'}, std::byte{'L'},
    std::byte{'O'}, std::byte{'T'}, std::byte{'0'}, std::byte{'2'},
};
constexpr std::uint32_t kSlotFormatVersionV1 = 1U;
constexpr std::uint32_t kSlotFormatVersionV2 = 2U;
constexpr std::uint32_t kSlotSchemaVersion = 1U;
constexpr std::uint32_t kFlagImportedFromPs2Card = 1U << 0U;
constexpr std::size_t kSlotHeaderBytesV1 = 64U;
constexpr std::size_t kSlotHeaderBytesV2 = 68U;

constexpr std::size_t kPs2LogicalPageBytes = 512U;
constexpr std::size_t kPs2SpareBytes = 16U;
constexpr std::size_t kPs2RawPageBytes = kPs2LogicalPageBytes + kPs2SpareBytes;
constexpr std::size_t kPs2PageCount = 16'384U;
constexpr std::size_t kPs2LogicalImageBytes = kPs2LogicalPageBytes * kPs2PageCount;
constexpr std::size_t kPs2RawImageBytes = kPs2RawPageBytes * kPs2PageCount;
constexpr std::size_t kPs2ClusterBytes = 1024U;
constexpr std::size_t kPs2DirEntryBytes = 512U;
constexpr std::size_t kPs2EntriesPerCluster = kPs2ClusterBytes / kPs2DirEntryBytes;
constexpr std::size_t kPs2FatEntriesPerCluster = 256U;
constexpr std::size_t kPs2IfcEntriesPerCluster = 256U;
constexpr std::size_t kPs2IfcListOffset = 0x50U;
constexpr std::size_t kPs2IfcListEntries = 32U;
constexpr std::uint32_t kPs2ClustersPerEraseBlock = 8U;
constexpr std::uint32_t kPs2StandardClusters = 8192U;
constexpr std::uint32_t kPs2EndOfChain = std::numeric_limits<std::uint32_t>::max();
constexpr std::uint32_t kPs2AllocatedBit = 0x80000000U;
constexpr std::uint32_t kPs2ClusterIndexMask = 0x7FFFFFFFU;
constexpr std::uint16_t kPs2ModeFile = 0x0010U;
constexpr std::uint16_t kPs2ModeDirectory = 0x0020U;
constexpr std::uint16_t kPs2ModeExists = 0x8000U;
constexpr auto kPs2SuperblockMagic = "Sony PS2 Memory Card Format "sv;
constexpr auto kPs2SupportedVersion = "1.2.0.0"sv;

[[nodiscard]] PcSaveSlotError MakeError(const PcSaveSlotErrorCode code, std::string message)
{
    return PcSaveSlotError{.code = code, .message = std::move(message)};
}

[[nodiscard]] std::string SlotKey(const std::size_t slot_index)
{
    return "pc_save_slot_" + std::to_string(slot_index);
}

[[nodiscard]] bool IsPrintableAscii(const std::string_view text) noexcept
{
    return std::all_of(text.begin(), text.end(), [](const char ch) noexcept {
        const auto byte = static_cast<unsigned char>(ch);
        return byte >= 0x20U && byte <= 0x7EU;
    });
}

[[nodiscard]] std::uint32_t ComputeCrc32(const std::span<const std::byte> data) noexcept
{
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const std::byte b : data)
    {
        crc ^= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b));
        for (int bit = 0; bit < 8; ++bit)
        {
            const std::uint32_t mask = (crc & 1U) != 0U ? 0xEDB88320U : 0U;
            crc = (crc >> 1U) ^ mask;
        }
    }
    return ~crc;
}

void AppendU16Le(std::vector<std::byte>& out, const std::uint16_t value)
{
    out.push_back(static_cast<std::byte>(value & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
}

void AppendU32Le(std::vector<std::byte>& out, const std::uint32_t value)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
        out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}

void AppendU64Le(std::vector<std::byte>& out, const std::uint64_t value)
{
    for (unsigned shift = 0U; shift < 64U; shift += 8U)
        out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}

void StoreU32Le(std::span<std::byte> out, const std::size_t offset,
                const std::uint32_t value) noexcept
{
    for (std::size_t i = 0U; i < 4U; ++i)
        out[offset + i] = static_cast<std::byte>((value >> (i * 8U)) & 0xFFU);
}

[[nodiscard]] std::uint16_t ReadU16Le(const std::span<const std::byte> data,
                                      const std::size_t offset) noexcept
{
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(data[offset])) |
        static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(data[offset + 1U])) << 8U));
}

[[nodiscard]] std::uint32_t ReadU32Le(const std::span<const std::byte> data,
                                      const std::size_t offset) noexcept
{
    std::uint32_t value = 0U;
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        value |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[offset + i]))
                 << static_cast<unsigned>(i * 8U);
    }
    return value;
}

[[nodiscard]] std::uint64_t ReadU64Le(const std::span<const std::byte> data,
                                      const std::size_t offset) noexcept
{
    std::uint64_t value = 0U;
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        value |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(data[offset + i]))
                 << static_cast<unsigned>(i * 8U);
    }
    return value;
}

void AppendLenPrefixedString(std::vector<std::byte>& out, const std::string_view text)
{
    AppendU16Le(out, static_cast<std::uint16_t>(text.size()));
    for (const char ch : text)
        out.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
}

[[nodiscard]] bool ReadLenPrefixedString(const std::span<const std::byte> data,
                                         std::size_t& cursor,
                                         const std::size_t max_len,
                                         std::string& out)
{
    if (cursor + 2U > data.size())
        return false;
    const std::size_t len = ReadU16Le(data, cursor);
    cursor += 2U;
    if (len > max_len || cursor + len > data.size())
        return false;
    out.clear();
    out.reserve(len);
    for (std::size_t i = 0U; i < len; ++i)
    {
        const auto byte = std::to_integer<std::uint8_t>(data[cursor + i]);
        if (byte < 0x20U || byte > 0x7EU)
            return false;
        out.push_back(static_cast<char>(byte));
    }
    cursor += len;
    return true;
}

[[nodiscard]] std::expected<std::vector<std::byte>, PcSaveSlotError> EncodeSlotRecord(
    const std::size_t slot_index, const PcSaveSlotRecord& record)
{
    const PcSaveSlotSummary& s = record.summary;
    if (s.label.size() > kMaxPcSaveSlotLabelBytes || !IsPrintableAscii(s.label))
        return std::unexpected(MakeError(PcSaveSlotErrorCode::InvalidField, "invalid slot label"));
    if (s.agent_name.size() > kMaxPcSaveAgentNameBytes || !IsPrintableAscii(s.agent_name))
        return std::unexpected(MakeError(PcSaveSlotErrorCode::InvalidField, "invalid agent_name"));
    if (s.level_code.size() > kMaxPcSaveLevelCodeBytes || !IsPrintableAscii(s.level_code))
        return std::unexpected(MakeError(PcSaveSlotErrorCode::InvalidField, "invalid level_code"));
    if (s.imported_ps2_save_dir.size() > kMaxPcSaveImportedPs2DirBytes ||
        !IsPrintableAscii(s.imported_ps2_save_dir))
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::InvalidField, "invalid imported_ps2_save_dir"));
    }
    if (record.checkpoint_blob.size() > kMaxPcSaveCheckpointBlobBytes)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::BlobTooLarge, "checkpoint blob exceeds 16 KiB limit"));
    }

    const std::uint32_t reported_blob_bytes =
        s.imported_from_ps2_card && record.checkpoint_blob.empty()
            ? s.checkpoint_blob_bytes
            : static_cast<std::uint32_t>(record.checkpoint_blob.size());
    const std::uint32_t flags = s.imported_from_ps2_card ? kFlagImportedFromPs2Card : 0U;

    std::vector<std::byte> bytes;
    bytes.reserve(kSlotHeaderBytesV2 + 64U + record.checkpoint_blob.size());
    bytes.insert(bytes.end(), kSlotMagicV2.begin(), kSlotMagicV2.end());
    AppendU32Le(bytes, kSlotFormatVersionV2);
    AppendU32Le(bytes, 0U); // CRC32 placeholder at offset 12
    AppendU32Le(bytes, static_cast<std::uint32_t>(slot_index));
    AppendU32Le(bytes, s.mission_slot);
    AppendU64Le(bytes, s.saved_epoch_ms);
    AppendU64Le(bytes, s.objective_mask);
    AppendU64Le(bytes, s.checkpoint_mask);
    AppendU32Le(bytes, s.player_health);
    AppendU32Le(bytes, s.player_ammo);
    AppendU32Le(bytes, flags);
    AppendU32Le(bytes, reported_blob_bytes);
    AppendU32Le(bytes, s.agent_variant_index);
    AppendLenPrefixedString(bytes, s.label);
    AppendLenPrefixedString(bytes, s.agent_name);
    AppendLenPrefixedString(bytes, s.level_code);
    AppendLenPrefixedString(bytes, s.imported_ps2_save_dir);
    AppendU32Le(bytes, static_cast<std::uint32_t>(record.checkpoint_blob.size()));
    bytes.insert(bytes.end(), record.checkpoint_blob.begin(), record.checkpoint_blob.end());

    const std::uint32_t crc = ComputeCrc32(std::span<const std::byte>(bytes).subspan(16U));
    StoreU32Le(bytes, 12U, crc);
    return bytes;
}

[[nodiscard]] std::expected<PcSaveSlotRecord, PcSaveSlotError> DecodeSlotRecord(
    const std::size_t expected_slot_index, const std::span<const std::byte> data)
{
    if (data.size() < kSlotHeaderBytesV1 + 12U)
        return std::unexpected(MakeError(PcSaveSlotErrorCode::CorruptRecord, "truncated slot record"));

    const bool is_v1 = std::equal(kSlotMagicV1.begin(), kSlotMagicV1.end(), data.begin());
    const bool is_v2 = std::equal(kSlotMagicV2.begin(), kSlotMagicV2.end(), data.begin());
    if (!is_v1 && !is_v2)
        return std::unexpected(MakeError(PcSaveSlotErrorCode::CorruptRecord, "bad slot magic"));

    const std::uint32_t version = ReadU32Le(data, 8U);
    if ((is_v1 && version != kSlotFormatVersionV1) || (is_v2 && version != kSlotFormatVersionV2))
        return std::unexpected(MakeError(PcSaveSlotErrorCode::CorruptRecord, "unsupported slot version"));
    if (is_v2 && data.size() < kSlotHeaderBytesV2 + 12U)
        return std::unexpected(MakeError(PcSaveSlotErrorCode::CorruptRecord, "truncated v2 slot record"));

    const std::uint32_t stored_crc = ReadU32Le(data, 12U);
    const std::uint32_t computed_crc = ComputeCrc32(data.subspan(16U));
    if (stored_crc != computed_crc)
        return std::unexpected(MakeError(PcSaveSlotErrorCode::CorruptRecord, "slot CRC32 mismatch"));

    const std::uint32_t stored_slot = ReadU32Le(data, 16U);
    if (stored_slot != static_cast<std::uint32_t>(expected_slot_index))
        return std::unexpected(MakeError(PcSaveSlotErrorCode::CorruptRecord, "slot index mismatch"));

    const std::uint32_t flags = ReadU32Le(data, 56U);
    if ((flags & ~kFlagImportedFromPs2Card) != 0U)
        return std::unexpected(MakeError(PcSaveSlotErrorCode::CorruptRecord, "unknown slot flags"));

    PcSaveSlotRecord record{};
    record.summary.slot_index = stored_slot;
    record.summary.occupied = true;
    record.summary.mission_slot = ReadU32Le(data, 20U);
    record.summary.saved_epoch_ms = ReadU64Le(data, 24U);
    record.summary.objective_mask = ReadU64Le(data, 32U);
    record.summary.checkpoint_mask = ReadU64Le(data, 40U);
    record.summary.player_health = ReadU32Le(data, 48U);
    record.summary.player_ammo = ReadU32Le(data, 52U);
    record.summary.imported_from_ps2_card = (flags & kFlagImportedFromPs2Card) != 0U;
    record.summary.checkpoint_blob_bytes = ReadU32Le(data, 60U);
    record.summary.agent_variant_index = is_v2 ? ReadU32Le(data, 64U) : 0U;

    std::size_t cursor = is_v2 ? kSlotHeaderBytesV2 : kSlotHeaderBytesV1;
    if (!ReadLenPrefixedString(data, cursor, kMaxPcSaveSlotLabelBytes, record.summary.label) ||
        !ReadLenPrefixedString(data, cursor, kMaxPcSaveAgentNameBytes, record.summary.agent_name) ||
        !ReadLenPrefixedString(data, cursor, kMaxPcSaveLevelCodeBytes, record.summary.level_code) ||
        !ReadLenPrefixedString(data, cursor, kMaxPcSaveImportedPs2DirBytes,
                               record.summary.imported_ps2_save_dir))
    {
        return std::unexpected(MakeError(PcSaveSlotErrorCode::CorruptRecord, "corrupt slot string"));
    }

    if (cursor + 4U > data.size())
        return std::unexpected(MakeError(PcSaveSlotErrorCode::CorruptRecord, "missing blob length"));
    const std::uint32_t stored_blob_len = ReadU32Le(data, cursor);
    cursor += 4U;
    if (stored_blob_len > kMaxPcSaveCheckpointBlobBytes || cursor + stored_blob_len != data.size())
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::CorruptRecord, "corrupt checkpoint blob length"));
    }
    if (!record.summary.imported_from_ps2_card &&
        record.summary.checkpoint_blob_bytes != stored_blob_len)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::CorruptRecord, "blob byte count mismatch"));
    }
    record.checkpoint_blob.assign(data.begin() + static_cast<std::ptrdiff_t>(cursor), data.end());
    return record;
}

[[nodiscard]] bool IsReparseOrSymlink(const std::filesystem::path& p) noexcept
{
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(p, ec);
    if (ec || st.type() == std::filesystem::file_type::symlink)
        return true;
#if defined(_WIN32)
    const DWORD attrs = GetFileAttributesW(p.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0U)
        return true;
#endif
    return false;
}

[[nodiscard]] bool VerifySafeRegularCardPath(const std::filesystem::path& path) noexcept
{
    if (path.empty())
        return false;
    for (const auto& part : path)
    {
        if (part == "..")
            return false;
    }
    std::filesystem::path walk;
    for (const auto& part : path)
    {
        walk /= part;
        if (walk == path.root_name() || walk == path.root_path())
            continue;
        if (IsReparseOrSymlink(walk))
            return false;
    }
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(path, ec);
    return !ec && std::filesystem::is_regular_file(st);
}

[[nodiscard]] bool IsLegalPs2EntryNameByte(const std::uint8_t value) noexcept
{
    return value >= 0x20U && value != 0x7FU && value != '?' && value != '*' && value != '/';
}

[[nodiscard]] bool IsLegalPs2SelectionName(const std::string_view name) noexcept
{
    if (name.empty() || name.size() >= 32U || name == "." || name == "..")
        return false;
    return std::all_of(name.begin(), name.end(), [](const char ch) noexcept {
        return IsLegalPs2EntryNameByte(static_cast<std::uint8_t>(ch));
    });
}

[[nodiscard]] bool EqualsAscii(const std::span<const std::byte> data, const std::size_t offset,
                               const std::string_view expected) noexcept
{
    if (offset + expected.size() > data.size())
        return false;
    for (std::size_t i = 0U; i < expected.size(); ++i)
    {
        if (std::to_integer<std::uint8_t>(data[offset + i]) !=
            static_cast<std::uint8_t>(expected[i]))
        {
            return false;
        }
    }
    return true;
}

struct Ps2DirEntry final
{
    bool exists = false;
    bool is_file = false;
    bool is_directory = false;
    std::uint32_t length = 0U;
    std::uint32_t first_cluster = 0U;
    std::uint32_t directory_entry = 0U;
    std::string name;
};

[[nodiscard]] std::optional<Ps2DirEntry> DecodePs2DirEntry(const std::span<const std::byte> bytes)
{
    if (bytes.size() < kPs2DirEntryBytes)
        return std::nullopt;
    Ps2DirEntry e{};
    const std::uint16_t mode = ReadU16Le(bytes, 0U);
    e.length = ReadU32Le(bytes, 4U);
    e.first_cluster = ReadU32Le(bytes, 0x10U);
    e.directory_entry = ReadU32Le(bytes, 0x14U);
    e.exists = (mode & kPs2ModeExists) != 0U;
    if (!e.exists)
        return e;
    e.is_file = (mode & kPs2ModeFile) != 0U;
    e.is_directory = (mode & kPs2ModeDirectory) != 0U;
    if (e.is_file == e.is_directory)
        return std::nullopt;

    constexpr std::size_t kNameOff = 0x40U;
    constexpr std::size_t kNameCap = 32U;
    std::size_t len = kNameCap;
    for (std::size_t i = 0U; i < kNameCap; ++i)
    {
        const std::uint8_t v = std::to_integer<std::uint8_t>(bytes[kNameOff + i]);
        if (v == 0U)
        {
            len = i;
            break;
        }
        if (!IsLegalPs2EntryNameByte(v))
            return std::nullopt;
    }
    if (len == 0U || len == kNameCap)
        return std::nullopt;
    for (std::size_t i = len + 1U; i < kNameCap; ++i)
    {
        if (bytes[kNameOff + i] != std::byte{0})
            return std::nullopt;
    }
    e.name.reserve(len);
    for (std::size_t i = 0U; i < len; ++i)
        e.name.push_back(static_cast<char>(std::to_integer<std::uint8_t>(bytes[kNameOff + i])));
    return e;
}

// Read-only bounded structural inspection of an 8 MiB standard PS2 memory card image.
// Returns the total live regular file bytes inside `save_dir_name`, never decoding
// game-proprietary save payloads or mutating the image.
[[nodiscard]] std::expected<std::uint32_t, PcSaveSlotError> InspectPs2CardSaveDirTotalBytes(
    const std::filesystem::path& card_path, const std::string_view save_dir_name)
{
    if (!IsLegalPs2SelectionName(save_dir_name))
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "invalid PS2 save directory name"));
    }
    if (!VerifySafeRegularCardPath(card_path))
    {
        return std::unexpected(MakeError(PcSaveSlotErrorCode::Ps2ImportFailed,
                                         "PS2 card path is missing, unsafe, or not a regular file"));
    }

    std::error_code ec;
    const std::uintmax_t file_size = std::filesystem::file_size(card_path, ec);
    if (ec || (file_size != kPs2LogicalImageBytes && file_size != kPs2RawImageBytes))
    {
        return std::unexpected(MakeError(PcSaveSlotErrorCode::Ps2ImportFailed,
                                         "unsupported PS2 memory card image size"));
    }

    std::ifstream in(card_path, std::ios::binary);
    if (!in)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "failed to open PS2 card read-only"));
    }
    std::vector<std::byte> raw(static_cast<std::size_t>(file_size));
    in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
    if (!in || static_cast<std::size_t>(in.gcount()) != raw.size())
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "failed to read PS2 card image"));
    }

    std::vector<std::byte> logical;
    if (raw.size() == kPs2LogicalImageBytes)
    {
        logical = std::move(raw);
    }
    else
    {
        logical.resize(kPs2LogicalImageBytes);
        for (std::size_t page = 0U; page < kPs2PageCount; ++page)
        {
            const auto src_off = static_cast<std::ptrdiff_t>(page * kPs2RawPageBytes);
            const auto dst_off = static_cast<std::ptrdiff_t>(page * kPs2LogicalPageBytes);
            std::copy_n(raw.begin() + src_off, kPs2LogicalPageBytes, logical.begin() + dst_off);
        }
    }

    const std::span<const std::byte> sb(logical.data(), kPs2LogicalPageBytes);
    if (!EqualsAscii(sb, 0U, kPs2SuperblockMagic) || !EqualsAscii(sb, 0x1CU, kPs2SupportedVersion))
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "invalid PS2 card superblock"));
    }
    const std::uint16_t page_len = ReadU16Le(sb, 0x28U);
    const std::uint16_t pages_per_cluster = ReadU16Le(sb, 0x2AU);
    const std::uint16_t pages_per_block = ReadU16Le(sb, 0x2CU);
    const std::uint32_t clusters_per_card = ReadU32Le(sb, 0x30U);
    const std::uint32_t alloc_offset = ReadU32Le(sb, 0x34U);
    const std::uint32_t alloc_end = ReadU32Le(sb, 0x38U);
    const std::uint32_t root_cluster = ReadU32Le(sb, 0x3CU);
    const std::uint8_t card_type = std::to_integer<std::uint8_t>(sb[0x150U]);
    if (page_len != kPs2LogicalPageBytes || pages_per_cluster != 2U || pages_per_block != 16U ||
        clusters_per_card != kPs2StandardClusters || card_type != 2U || alloc_end == 0U ||
        alloc_offset >= clusters_per_card || alloc_end > clusters_per_card - alloc_offset ||
        root_cluster >= alloc_end)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "unsupported PS2 card geometry"));
    }

    const auto cluster_span = [&](const std::uint64_t abs_cluster)
        -> std::optional<std::span<const std::byte>> {
        if (abs_cluster >= clusters_per_card)
            return std::nullopt;
        return std::span<const std::byte>(logical).subspan(
            static_cast<std::size_t>(abs_cluster) * kPs2ClusterBytes, kPs2ClusterBytes);
    };

    const std::size_t fat_clusters =
        (static_cast<std::size_t>(alloc_end) + kPs2FatEntriesPerCluster - 1U) /
        kPs2FatEntriesPerCluster;
    const std::size_t ifc_clusters =
        (fat_clusters + kPs2IfcEntriesPerCluster - 1U) / kPs2IfcEntriesPerCluster;
    if (ifc_clusters == 0U || ifc_clusters > kPs2IfcListEntries)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "invalid PS2 card IFC count"));
    }

    std::vector<std::uint8_t> meta_used(clusters_per_card, std::uint8_t{0U});
    std::vector<std::uint32_t> fat;
    fat.reserve(alloc_end);
    std::size_t fat_read = 0U;
    for (std::size_t i = 0U; i < ifc_clusters; ++i)
    {
        const std::uint32_t ifc_c = ReadU32Le(logical, kPs2IfcListOffset + i * 4U);
        if (ifc_c < kPs2ClustersPerEraseBlock || ifc_c >= alloc_offset || meta_used[ifc_c] != 0U)
            return std::unexpected(MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "bad PS2 IFC"));
        meta_used[ifc_c] = 1U;
        const auto ifc_bytes = cluster_span(ifc_c);
        if (!ifc_bytes)
            return std::unexpected(MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "bad PS2 IFC"));
        for (std::size_t j = 0U; j < kPs2IfcEntriesPerCluster && fat_read < fat_clusters; ++j)
        {
            const std::uint32_t fat_c = ReadU32Le(*ifc_bytes, j * 4U);
            if (fat_c < kPs2ClustersPerEraseBlock || fat_c >= alloc_offset ||
                meta_used[fat_c] != 0U)
            {
                return std::unexpected(
                    MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "bad PS2 FAT cluster"));
            }
            meta_used[fat_c] = 1U;
            const auto fat_bytes = cluster_span(fat_c);
            if (!fat_bytes)
            {
                return std::unexpected(
                    MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "bad PS2 FAT cluster"));
            }
            for (std::size_t k = 0U; k < kPs2FatEntriesPerCluster && fat.size() < alloc_end; ++k)
                fat.push_back(ReadU32Le(*fat_bytes, k * 4U));
            ++fat_read;
        }
    }
    if (fat_read != fat_clusters || fat.size() != alloc_end)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "incomplete PS2 FAT"));
    }

    std::vector<std::uint8_t> claimed(alloc_end, std::uint8_t{0U});
    auto read_chain = [&](const std::uint32_t first,
                          const std::size_t count) -> std::optional<std::vector<std::uint32_t>> {
        if (count > alloc_end)
            return std::nullopt;
        if (count == 0U)
            return first == kPs2EndOfChain
                       ? std::optional<std::vector<std::uint32_t>>{std::in_place}
                       : std::nullopt;
        if (first == kPs2EndOfChain)
            return std::nullopt;
        std::vector<std::uint32_t> chain;
        chain.reserve(count);
        std::uint32_t cur = first;
        for (std::size_t i = 0U; i < count; ++i)
        {
            if (cur >= alloc_end || claimed[cur] != 0U)
                return std::nullopt;
            claimed[cur] = 1U;
            chain.push_back(cur);
            const std::uint32_t next = fat[cur];
            if (i + 1U == count)
            {
                if (next != kPs2EndOfChain)
                    return std::nullopt;
            }
            else
            {
                if (next == kPs2EndOfChain || (next & kPs2AllocatedBit) == 0U)
                    return std::nullopt;
                cur = next & kPs2ClusterIndexMask;
            }
        }
        return chain;
    };

    auto read_dir = [&](const std::uint32_t first_cluster, const std::uint32_t count,
                        const std::size_t max_entries) -> std::optional<std::vector<Ps2DirEntry>> {
        if (count < 2U || count > max_entries)
            return std::nullopt;
        const std::size_t need_clusters =
            (static_cast<std::size_t>(count) + kPs2EntriesPerCluster - 1U) / kPs2EntriesPerCluster;
        const auto chain = read_chain(first_cluster, need_clusters);
        if (!chain)
            return std::nullopt;
        std::vector<Ps2DirEntry> out;
        out.reserve(count);
        for (const std::uint32_t rel_c : *chain)
        {
            const auto cspan = cluster_span(static_cast<std::uint64_t>(alloc_offset) + rel_c);
            if (!cspan)
                return std::nullopt;
            for (std::size_t slot = 0U; slot < kPs2EntriesPerCluster && out.size() < count; ++slot)
            {
                auto dec = DecodePs2DirEntry(cspan->subspan(slot * kPs2DirEntryBytes, kPs2DirEntryBytes));
                if (!dec)
                    return std::nullopt;
                out.push_back(std::move(*dec));
            }
        }
        return out;
    };

    const auto root_cspan = cluster_span(static_cast<std::uint64_t>(alloc_offset) + root_cluster);
    if (!root_cspan)
        return std::unexpected(MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "invalid root dir"));
    const auto root_dot = DecodePs2DirEntry(root_cspan->first(kPs2DirEntryBytes));
    if (!root_dot || !root_dot->exists || !root_dot->is_directory || root_dot->name != "." ||
        root_dot->length < 2U)
    {
        return std::unexpected(MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "invalid root dir"));
    }
    const auto root_entries = read_dir(root_cluster, root_dot->length, 1024U);
    if (!root_entries || root_entries->size() < 2U || !(*root_entries)[1].exists ||
        !(*root_entries)[1].is_directory || (*root_entries)[1].name != "..")
    {
        return std::unexpected(MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "invalid root dir"));
    }

    const Ps2DirEntry* selected = nullptr;
    for (std::size_t i = 2U; i < root_entries->size(); ++i)
    {
        const Ps2DirEntry& e = (*root_entries)[i];
        if (!e.exists)
            continue;
        if (e.name == "." || e.name == "..")
            return std::unexpected(MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "bad root entry"));
        if (e.name != save_dir_name)
            continue;
        if (!e.is_directory || selected != nullptr)
        {
            return std::unexpected(
                MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "ambiguous or non-dir PS2 save"));
        }
        selected = &e;
    }
    if (selected == nullptr)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "PS2 save directory not found"));
    }

    const auto save_entries = read_dir(selected->first_cluster, selected->length, 1024U);
    if (!save_entries || save_entries->size() < 2U || !(*save_entries)[0].exists ||
        (*save_entries)[0].name != "." || !(*save_entries)[1].exists ||
        (*save_entries)[1].name != "..")
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "invalid PS2 save directory"));
    }

    std::uint64_t total_bytes = 0U;
    std::vector<std::string> seen_files;
    for (std::size_t i = 2U; i < save_entries->size(); ++i)
    {
        const Ps2DirEntry& e = (*save_entries)[i];
        if (!e.exists)
            continue;
        if (!e.is_file || e.name == "." || e.name == ".." || seen_files.size() >= 256U)
        {
            return std::unexpected(
                MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "unsupported PS2 save entry"));
        }
        if (std::find(seen_files.begin(), seen_files.end(), e.name) != seen_files.end())
        {
            return std::unexpected(
                MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "duplicate PS2 save file"));
        }
        if (e.length > kPs2LogicalImageBytes || total_bytes + e.length > kPs2LogicalImageBytes)
        {
            return std::unexpected(
                MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "PS2 save exceeds card limit"));
        }
        const std::size_t file_clusters =
            (static_cast<std::size_t>(e.length) + kPs2ClusterBytes - 1U) / kPs2ClusterBytes;
        if (!read_chain(e.first_cluster, file_clusters))
        {
            return std::unexpected(
                MakeError(PcSaveSlotErrorCode::Ps2ImportFailed, "corrupt PS2 save file chain"));
        }
        total_bytes += e.length;
        seen_files.push_back(e.name);
    }

    return static_cast<std::uint32_t>(total_bytes);
}
} // namespace

PcSaveSlotStore::PcSaveSlotStore(SaveDatabase& database) noexcept : database_(&database) {}

std::expected<std::array<PcSaveSlotSummary, kMaxPcSaveSlots>, PcSaveSlotError>
PcSaveSlotStore::ListSlots() const
{
    std::array<PcSaveSlotSummary, kMaxPcSaveSlots> result{};
    for (std::size_t i = 0U; i < kMaxPcSaveSlots; ++i)
    {
        result[i].slot_index = static_cast<std::uint32_t>(i);
        result[i].occupied = false;
        auto read = ReadSlot(i);
        if (!read)
            return std::unexpected(read.error());
        if (read->has_value())
            result[i] = std::move((*read)->summary);
    }
    return result;
}

std::expected<std::optional<PcSaveSlotRecord>, PcSaveSlotError>
PcSaveSlotStore::ReadSlot(const std::size_t slot_index) const
{
    if (slot_index >= kMaxPcSaveSlots)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::InvalidSlotIndex, "save slot index out of range"));
    }
    const auto rec = database_->Read(SlotKey(slot_index));
    if (!rec)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::StorageFailure, rec.error().message));
    }
    if (!rec->has_value())
        return std::optional<PcSaveSlotRecord>{std::nullopt};
    if ((*rec)->schema_version != kSlotSchemaVersion)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::CorruptRecord, "unexpected slot schema version"));
    }
    auto decoded = DecodeSlotRecord(slot_index, (*rec)->value);
    if (!decoded)
        return std::unexpected(decoded.error());
    return std::optional<PcSaveSlotRecord>{std::move(*decoded)};
}

std::expected<PcSaveSlotSummary, PcSaveSlotError>
PcSaveSlotStore::WriteSlot(const std::size_t slot_index, const PcSaveSlotRecord& record)
{
    if (slot_index >= kMaxPcSaveSlots)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::InvalidSlotIndex, "save slot index out of range"));
    }
    auto encoded = EncodeSlotRecord(slot_index, record);
    if (!encoded)
        return std::unexpected(encoded.error());

    const std::array<SaveMutation, 1U> mutations{
        SaveMutation::Put(SlotKey(slot_index), kSlotSchemaVersion, std::move(*encoded)),
    };
    const auto committed = database_->Commit(mutations);
    if (!committed)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::StorageFailure, committed.error().message));
    }

    PcSaveSlotSummary summary = record.summary;
    summary.slot_index = static_cast<std::uint32_t>(slot_index);
    summary.occupied = true;
    if (!summary.imported_from_ps2_card || !record.checkpoint_blob.empty())
        summary.checkpoint_blob_bytes = static_cast<std::uint32_t>(record.checkpoint_blob.size());
    return summary;
}

std::expected<bool, PcSaveSlotError> PcSaveSlotStore::DeleteSlot(const std::size_t slot_index)
{
    if (slot_index >= kMaxPcSaveSlots)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::InvalidSlotIndex, "save slot index out of range"));
    }
    const std::string key = SlotKey(slot_index);
    const auto existing = database_->Read(key);
    if (!existing)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::StorageFailure, existing.error().message));
    }
    if (!existing->has_value())
        return false;

    const std::array<SaveMutation, 1U> mutations{
        SaveMutation::Erase(key, SaveWriteCondition::MustExist()),
    };
    const auto committed = database_->Commit(mutations);
    if (!committed)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::StorageFailure, committed.error().message));
    }
    return true;
}

std::expected<PcSaveSlotSummary, PcSaveSlotError> PcSaveSlotStore::ImportPs2CardSaveMetadata(
    const std::size_t slot_index,
    const std::filesystem::path& card_path,
    const std::string_view save_dir_name,
    const std::string_view label,
    const std::uint64_t saved_epoch_ms)
{
    if (slot_index >= kMaxPcSaveSlots)
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::InvalidSlotIndex, "save slot index out of range"));
    }
    const std::string_view effective_label = label.empty() ? save_dir_name : label;
    if (effective_label.size() > kMaxPcSaveSlotLabelBytes || !IsPrintableAscii(effective_label))
    {
        return std::unexpected(
            MakeError(PcSaveSlotErrorCode::InvalidField, "invalid imported slot label"));
    }

    const auto total_bytes = InspectPs2CardSaveDirTotalBytes(card_path, save_dir_name);
    if (!total_bytes)
        return std::unexpected(total_bytes.error());

    PcSaveSlotRecord rec{};
    rec.summary.slot_index = static_cast<std::uint32_t>(slot_index);
    rec.summary.occupied = true;
    rec.summary.label.assign(effective_label);
    rec.summary.saved_epoch_ms = saved_epoch_ms;
    rec.summary.checkpoint_blob_bytes = *total_bytes;
    rec.summary.imported_from_ps2_card = true;
    rec.summary.imported_ps2_save_dir.assign(save_dir_name);
    return WriteSlot(slot_index, rec);
}
} // namespace omega::persistence
