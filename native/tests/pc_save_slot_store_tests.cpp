#include "omega/compat/ps2_memory_card_filesystem.h"
#include "omega/compat/ps2_memory_card_image.h"
#include "omega/persistence/pc_save_slot_store.h"
#include "omega/persistence/save_database.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using namespace omega::persistence;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

std::filesystem::path MakeTempDir(const std::string_view tag)
{
    static std::atomic<std::uint64_t> seq{0U};
    const auto stamp = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        ("openomega_" + std::string(tag) + "_" + std::to_string(stamp) + "_" +
         std::to_string(seq.fetch_add(1U, std::memory_order_relaxed)));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

void StoreU16(std::vector<std::byte>& buf, const std::size_t off, const std::uint16_t v)
{
    buf[off + 0U] = static_cast<std::byte>(v & 0xFFU);
    buf[off + 1U] = static_cast<std::byte>((v >> 8U) & 0xFFU);
}

void StoreU32(std::vector<std::byte>& buf, const std::size_t off, const std::uint32_t v)
{
    for (std::size_t i = 0U; i < 4U; ++i)
        buf[off + i] = static_cast<std::byte>((v >> (i * 8U)) & 0xFFU);
}

void WriteDirEntry(std::vector<std::byte>& card, const std::size_t off,
                   const std::uint16_t mode, const std::uint32_t length,
                   const std::uint32_t first_cluster, const std::uint32_t dir_entry,
                   const std::string_view name)
{
    StoreU16(card, off + 0x00U, mode);
    StoreU32(card, off + 0x04U, length);
    StoreU32(card, off + 0x10U, first_cluster);
    StoreU32(card, off + 0x14U, dir_entry);
    for (std::size_t i = 0U; i < name.size() && i < 31U; ++i)
        card[off + 0x40U + i] = static_cast<std::byte>(static_cast<unsigned char>(name[i]));
}

// Build a minimal valid 8 MiB logical PS2 memory card image containing one save directory
// `dir_name` with two regular opaque files (128B + 700B = 828B).
std::vector<std::byte> BuildSyntheticPs2CardLogical(const std::string_view dir_name)
{
    constexpr std::size_t kClusterBytes = 1024U;
    constexpr std::uint32_t kIfcCluster = 8U;
    constexpr std::uint32_t kFatStartCluster = 9U;
    constexpr std::uint32_t kAllocOffset = 41U;
    // Exclude backup erase blocks 1022..1023 (16 clusters) from allocation range.
    constexpr std::uint32_t kAllocEnd = 8192U - 16U - kAllocOffset;
    constexpr std::uint32_t kEnd = 0xFFFFFFFFU;
    constexpr std::uint16_t kDirMode = 0x8027U;
    constexpr std::uint16_t kFileMode = 0x8017U;

    std::vector<std::byte> card(omega::compat::kPs2MemoryCardLogicalImageBytes, std::byte{0});

    const std::string_view magic = "Sony PS2 Memory Card Format ";
    for (std::size_t i = 0U; i < magic.size(); ++i)
        card[i] = static_cast<std::byte>(static_cast<unsigned char>(magic[i]));
    const std::string_view version = "1.2.0.0";
    for (std::size_t i = 0U; i < version.size(); ++i)
        card[0x1CU + i] = static_cast<std::byte>(static_cast<unsigned char>(version[i]));

    StoreU16(card, 0x28U, 512U);
    StoreU16(card, 0x2AU, 2U);
    StoreU16(card, 0x2CU, 16U);
    StoreU32(card, 0x30U, 8192U);
    StoreU32(card, 0x34U, kAllocOffset);
    StoreU32(card, 0x38U, kAllocEnd);
    StoreU32(card, 0x3CU, 0U); // root dir at rel cluster 0
    StoreU32(card, 0x40U, 1023U);
    StoreU32(card, 0x44U, 1022U);
    StoreU32(card, 0x50U, kIfcCluster);
    for (std::size_t i = 1U; i < 32U; ++i)
        StoreU32(card, 0x50U + i * 4U, kEnd);
    for (std::size_t i = 0U; i < 32U; ++i)
        StoreU32(card, 0xD0U + i * 4U, kEnd);
    card[0x150U] = std::byte{2U};

    // IFC points to 32 FAT clusters (9..40) covering 8192 entries (>= kAllocEnd).
    for (std::uint32_t i = 0U; i < 32U; ++i)
        StoreU32(card, kIfcCluster * kClusterBytes + i * 4U, kFatStartCluster + i);

    auto set_fat = [&](const std::uint32_t rel_c, const std::uint32_t val) {
        const std::uint32_t fat_c = kFatStartCluster + (rel_c / 256U);
        const std::uint32_t idx = rel_c % 256U;
        StoreU32(card, fat_c * kClusterBytes + idx * 4U, val);
    };
    // Rel clusters:
    // 0 -> 1 (root dir: 3 entries = 2 clusters)
    // 2 -> 3 (save dir: 4 entries = 2 clusters)
    // 4 (file A: 128B = 1 cluster)
    // 5 (file B: 700B = 1 cluster)
    set_fat(0U, 0x80000000U | 1U);
    set_fat(1U, kEnd);
    set_fat(2U, 0x80000000U | 3U);
    set_fat(3U, kEnd);
    set_fat(4U, kEnd);
    set_fat(5U, kEnd);

    const auto cluster_off = [&](const std::uint32_t rel_c) {
        return static_cast<std::size_t>(kAllocOffset + rel_c) * kClusterBytes;
    };
    WriteDirEntry(card, cluster_off(0U) + 0U, kDirMode, 3U, 0U, 0U, ".");
    WriteDirEntry(card, cluster_off(0U) + 512U, kDirMode, 0U, 0U, 0U, "..");
    WriteDirEntry(card, cluster_off(1U) + 0U, kDirMode, 4U, 2U, 0U, dir_name);

    WriteDirEntry(card, cluster_off(2U) + 0U, kDirMode, 0U, 0U, 2U, ".");
    WriteDirEntry(card, cluster_off(2U) + 512U, kDirMode, 0U, 0U, 0U, "..");
    WriteDirEntry(card, cluster_off(3U) + 0U, kFileMode, 128U, 4U, 0U, "FILE_A");
    WriteDirEntry(card, cluster_off(3U) + 512U, kFileMode, 700U, 5U, 0U, "FILE_B");

    for (std::size_t i = 0U; i < 128U; ++i)
        card[cluster_off(4U) + i] = static_cast<std::byte>((i * 7U) & 0xFFU);
    for (std::size_t i = 0U; i < 700U; ++i)
        card[cluster_off(5U) + i] = static_cast<std::byte>((i * 13U) & 0xFFU);
    return card;
}

void TestCrudAndPersistenceAcrossReopen()
{
    const std::filesystem::path dir = MakeTempDir("pc_save_slot_crud");

    {
        auto db = SaveDatabase::Open(SaveDatabaseConfig{.directory = dir});
        Check(db.has_value(), "SaveDatabase opens fresh temp dir");
        if (!db)
            return;

        PcSaveSlotStore store(*db);
        const auto empty_slots = store.ListSlots();
        Check(empty_slots.has_value(), "ListSlots succeeds on empty db");
        if (empty_slots)
        {
            for (std::size_t i = 0U; i < kMaxPcSaveSlots; ++i)
            {
                Check((*empty_slots)[i].slot_index == i && !(*empty_slots)[i].occupied,
                      "empty slot has expected index and occupied=false");
            }
        }

        const auto del_empty = store.DeleteSlot(0U);
        Check(del_empty.has_value() && !*del_empty, "DeleteSlot on empty slot returns false");

        PcSaveSlotRecord rec{};
        rec.summary.label = "QUICKSAVE";
        rec.summary.agent_name = "AGENT_ONE";
        rec.summary.level_code = "MINSK";
        rec.summary.mission_slot = 34U;
        rec.summary.saved_epoch_ms = 1700000000123ULL;
        rec.summary.objective_mask = 0x05ULL;
        rec.summary.checkpoint_mask = 0x03ULL;
        rec.summary.player_health = 88U;
        rec.summary.player_ammo = 42U;
        rec.summary.agent_variant_index = 5U;
        rec.checkpoint_blob = {std::byte{0x11}, std::byte{0x22}, std::byte{0x33}, std::byte{0x44}};

        const auto written = store.WriteSlot(0U, rec);
        Check(written.has_value() && written->occupied && written->slot_index == 0U &&
                  written->label == "QUICKSAVE" && written->checkpoint_blob_bytes == 4U &&
                  written->agent_variant_index == 5U,
              "WriteSlot persists slot 0 with agent_variant_index and returns canonical summary");

        PcSaveSlotRecord slot7{};
        slot7.summary.label = "MANUAL SLOT 8";
        slot7.summary.agent_name = "FIELD_OP";
        slot7.summary.level_code = "TORONTO1";
        slot7.summary.player_health = 100U;
        slot7.summary.player_ammo = 60U;
        Check(store.WriteSlot(7U, slot7).has_value(), "WriteSlot succeeds on slot 7");
    }

    // Reopen database to verify cross-restart durability.
    {
        auto db = SaveDatabase::Open(SaveDatabaseConfig{.directory = dir});
        Check(db.has_value(), "SaveDatabase reopens cleanly");
        if (!db)
            return;

        PcSaveSlotStore store(*db);
        const auto slots = store.ListSlots();
        Check(slots.has_value() && (*slots)[0].occupied && (*slots)[0].label == "QUICKSAVE" &&
                  (*slots)[0].level_code == "MINSK" && (*slots)[0].player_health == 88U &&
                  (*slots)[0].player_ammo == 42U && (*slots)[7].occupied &&
                  (*slots)[7].label == "MANUAL SLOT 8" && !(*slots)[1].occupied,
              "ListSlots preserves written slots across SaveDatabase restart");

        const auto read0 = store.ReadSlot(0U);
        Check(read0.has_value() && read0->has_value() &&
                  (*read0)->checkpoint_blob.size() == 4U &&
                  (*read0)->checkpoint_blob[0] == std::byte{0x11} &&
                  (*read0)->checkpoint_blob[3] == std::byte{0x44} &&
                  (*read0)->summary.objective_mask == 0x05ULL &&
                  (*read0)->summary.checkpoint_mask == 0x03ULL &&
                  (*read0)->summary.agent_variant_index == 5U,
              "ReadSlot round-trips exact checkpoint blob, agent_variant_index, and metadata after reopen");

        const auto del0 = store.DeleteSlot(0U);
        Check(del0.has_value() && *del0, "DeleteSlot erases occupied slot 0");
        const auto after_del = store.ReadSlot(0U);
        Check(after_del.has_value() && !after_del->has_value(),
              "ReadSlot returns nullopt after DeleteSlot");
    }

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void TestValidationAndCorruptionFailClosed()
{
    const std::filesystem::path dir = MakeTempDir("pc_save_slot_failclosed");
    {
        auto db = SaveDatabase::Open(SaveDatabaseConfig{.directory = dir});
        Check(db.has_value(), "SaveDatabase opens for fail-closed tests");
        if (db)
        {
            PcSaveSlotStore store(*db);

            const auto bad_read = store.ReadSlot(kMaxPcSaveSlots);
            Check(!bad_read && bad_read.error().code == PcSaveSlotErrorCode::InvalidSlotIndex,
                  "ReadSlot rejects out-of-range slot index");
            const auto bad_del = store.DeleteSlot(99U);
            Check(!bad_del && bad_del.error().code == PcSaveSlotErrorCode::InvalidSlotIndex,
                  "DeleteSlot rejects out-of-range slot index");

            PcSaveSlotRecord bad_label{};
            bad_label.summary.label = "BAD\nLABEL";
            const auto r1 = store.WriteSlot(1U, bad_label);
            Check(!r1 && r1.error().code == PcSaveSlotErrorCode::InvalidField,
                  "WriteSlot rejects non-printable label characters");

            PcSaveSlotRecord long_label{};
            long_label.summary.label.assign(kMaxPcSaveSlotLabelBytes + 1U, 'A');
            const auto r2 = store.WriteSlot(1U, long_label);
            Check(!r2 && r2.error().code == PcSaveSlotErrorCode::InvalidField,
                  "WriteSlot rejects oversized label");

            PcSaveSlotRecord big_blob{};
            big_blob.summary.label = "TOO_BIG";
            big_blob.checkpoint_blob.assign(kMaxPcSaveCheckpointBlobBytes + 1U, std::byte{0x5A});
            const auto r3 = store.WriteSlot(1U, big_blob);
            Check(!r3 && r3.error().code == PcSaveSlotErrorCode::BlobTooLarge,
                  "WriteSlot rejects checkpoint blob exceeding 16 KiB");

            // Inject corrupt record bytes directly into SaveDatabase and verify fail-closed.
            const std::array<SaveMutation, 1U> corrupt_mut{
                SaveMutation::Put("pc_save_slot_2", 1U, {std::byte{0xDE}, std::byte{0xAD}}),
            };
            Check(db->Commit(corrupt_mut).has_value(), "injects truncated slot 2 record");
            const auto corrupt_read = store.ReadSlot(2U);
            Check(!corrupt_read && corrupt_read.error().code == PcSaveSlotErrorCode::CorruptRecord,
                  "ReadSlot fails closed on truncated/corrupt slot bytes");
            const auto corrupt_list = store.ListSlots();
            Check(!corrupt_list && corrupt_list.error().code == PcSaveSlotErrorCode::CorruptRecord,
                  "ListSlots fails closed when any slot is corrupt");
        }
    }

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void TestPs2CardReadOnlyMetadataImport()
{
    const std::filesystem::path dir = MakeTempDir("pc_save_slot_ps2_import");
    const std::filesystem::path card_path = dir / "synthetic_card.ps2";

    const auto logical_card = BuildSyntheticPs2CardLogical("SYNTH_SAVE_01");
    // Cross-check our synthetic card against omega_ps2_compat directly.
    const auto compat_dir =
        omega::compat::ReadPs2MemoryCardSaveDirectory(logical_card, "SYNTH_SAVE_01");
    Check(compat_dir.has_value() && compat_dir->files.size() == 2U,
          "synthetic PS2 card validates cleanly under omega_ps2_compat");

    {
        std::ofstream out(card_path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(logical_card.data()),
                  static_cast<std::streamsize>(logical_card.size()));
    }

    {
        auto db = SaveDatabase::Open(SaveDatabaseConfig{.directory = dir / "db"});
        Check(db.has_value(), "SaveDatabase opens for PS2 import test");
        if (db)
        {
            PcSaveSlotStore store(*db);
            const auto imported = store.ImportPs2CardSaveMetadata(
                3U, card_path, "SYNTH_SAVE_01", "PS2 BACKUP", 1700000000999ULL);
            Check(imported.has_value() && imported->occupied && imported->slot_index == 3U &&
                      imported->imported_from_ps2_card &&
                      imported->imported_ps2_save_dir == "SYNTH_SAVE_01" &&
                      imported->label == "PS2 BACKUP" && imported->checkpoint_blob_bytes == 828U,
                  "ImportPs2CardSaveMetadata records neutral provenance + exact byte count (828B)");

            const auto read_back = store.ReadSlot(3U);
            Check(read_back.has_value() && read_back->has_value() &&
                      (*read_back)->summary.imported_from_ps2_card &&
                      (*read_back)->summary.imported_ps2_save_dir == "SYNTH_SAVE_01" &&
                      (*read_back)->summary.checkpoint_blob_bytes == 828U &&
                      (*read_back)->checkpoint_blob.empty(),
                  "imported PS2 slot round-trips without interpreting retail save payloads");

            const auto missing_dir = store.ImportPs2CardSaveMetadata(4U, card_path, "NO_SUCH_SAVE");
            Check(!missing_dir && missing_dir.error().code == PcSaveSlotErrorCode::Ps2ImportFailed,
                  "ImportPs2CardSaveMetadata rejects absent save directory");

            // Verify raw 528B+ECC card image also imports identically and never mutates source.
            const auto raw_card = omega::compat::ConvertPs2MemoryCardImageToRaw(logical_card);
            Check(raw_card.has_value(), "converts synthetic logical card to raw 528B+ECC");
            if (raw_card)
            {
                const std::filesystem::path raw_path = dir / "synthetic_raw.ps2";
                {
                    std::ofstream out(raw_path, std::ios::binary | std::ios::trunc);
                    out.write(reinterpret_cast<const char*>(raw_card->data()),
                              static_cast<std::streamsize>(raw_card->size()));
                }
                const auto imported_raw =
                    store.ImportPs2CardSaveMetadata(4U, raw_path, "SYNTH_SAVE_01");
                Check(imported_raw.has_value() && imported_raw->checkpoint_blob_bytes == 828U &&
                          imported_raw->label == "SYNTH_SAVE_01",
                      "ImportPs2CardSaveMetadata supports 528B+ECC raw PS2 cards");
            }
        }
    }

    // Confirm original card bytes are strictly unchanged.
    {
        std::ifstream in(card_path, std::ios::binary);
        std::vector<std::byte> after(logical_card.size());
        in.read(reinterpret_cast<char*>(after.data()),
                static_cast<std::streamsize>(after.size()));
        Check(after == logical_card, "ImportPs2CardSaveMetadata never mutates .ps2 card file");
    }

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void TestLegacyV1RecordBackwardsCompatibility()
{
    const std::filesystem::path dir = MakeTempDir("pc_save_slot_v1_compat");
    {
        auto db = SaveDatabase::Open(SaveDatabaseConfig{.directory = dir});
        Check(db.has_value(), "SaveDatabase opens for legacy OOSLOT01 compatibility test");
        if (db)
        {
            auto append_u16 = [](std::vector<std::byte>& out, const std::uint16_t v) {
                out.push_back(static_cast<std::byte>(v & 0xFFU));
                out.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
            };
            auto append_u32 = [](std::vector<std::byte>& out, const std::uint32_t v) {
                for (unsigned s = 0U; s < 32U; s += 8U)
                    out.push_back(static_cast<std::byte>((v >> s) & 0xFFU));
            };
            auto append_u64 = [](std::vector<std::byte>& out, const std::uint64_t v) {
                for (unsigned s = 0U; s < 64U; s += 8U)
                    out.push_back(static_cast<std::byte>((v >> s) & 0xFFU));
            };
            auto append_str = [&](std::vector<std::byte>& out, const std::string_view s) {
                append_u16(out, static_cast<std::uint16_t>(s.size()));
                for (const char ch : s)
                    out.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
            };

            // Build exact legacy OOSLOT01 (v1, 64-byte header, no agent_variant_index field).
            std::vector<std::byte> v1;
            const std::string_view magic = "OOSLOT01";
            for (const char ch : magic)
                v1.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
            append_u32(v1, 1U);     // format version 1
            append_u32(v1, 0U);     // CRC32 placeholder
            append_u32(v1, 5U);     // slot_index = 5
            append_u32(v1, 33U);    // mission_slot
            append_u64(v1, 12345U); // saved_epoch_ms
            append_u64(v1, 0x07U);  // objective_mask
            append_u64(v1, 0x01U);  // checkpoint_mask
            append_u32(v1, 91U);    // player_health
            append_u32(v1, 24U);    // player_ammo
            append_u32(v1, 0U);     // flags
            append_u32(v1, 2U);     // checkpoint_blob_bytes
            append_str(v1, "LEGACY V1");
            append_str(v1, "OLD_AGENT");
            append_str(v1, "TOKYO");
            append_str(v1, "");
            append_u32(v1, 2U);
            v1.push_back(std::byte{0xAB});
            v1.push_back(std::byte{0xCD});

            std::uint32_t crc = 0xFFFFFFFFU;
            for (std::size_t i = 16U; i < v1.size(); ++i)
            {
                crc ^= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(v1[i]));
                for (int bit = 0; bit < 8; ++bit)
                    crc = (crc >> 1U) ^ ((crc & 1U) != 0U ? 0xEDB88320U : 0U);
            }
            StoreU32(v1, 12U, ~crc);

            const std::array<SaveMutation, 1U> mut{
                SaveMutation::Put("pc_save_slot_5", 1U, v1),
            };
            Check(db->Commit(mut).has_value(), "commits legacy OOSLOT01 slot 5 payload");

            PcSaveSlotStore store(*db);
            const auto decoded = store.ReadSlot(5U);
            Check(decoded.has_value() && decoded->has_value() &&
                      (*decoded)->summary.label == "LEGACY V1" &&
                      (*decoded)->summary.level_code == "TOKYO" &&
                      (*decoded)->summary.player_health == 91U &&
                      (*decoded)->summary.agent_variant_index == 0U &&
                      (*decoded)->checkpoint_blob.size() == 2U &&
                      (*decoded)->checkpoint_blob[0] == std::byte{0xAB},
                  "legacy OOSLOT01 record decodes cleanly with agent_variant_index == 0");
        }
    }

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
} // namespace

int main()
{
    TestCrudAndPersistenceAcrossReopen();
    TestValidationAndCorruptionFailClosed();
    TestPs2CardReadOnlyMetadataImport();
    TestLegacyV1RecordBackwardsCompatibility();

    if (g_failures == 0)
    {
        std::cout << "omega_pc_save_slot_store_tests: all checks passed\n";
        return 0;
    }
    std::cerr << "omega_pc_save_slot_store_tests: " << g_failures << " failure(s)\n";
    return 1;
}
