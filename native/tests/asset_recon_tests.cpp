#include "omega/content/asset_reconnaissance.h"
#include "omega/vfs/virtual_file_system.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
using namespace omega::content;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

void AppendLe32(std::vector<std::byte>& out, const std::uint32_t value)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
        out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}

void WriteBe32(std::vector<std::byte>& out, const std::size_t offset, const std::uint32_t value)
{
    out[offset] = static_cast<std::byte>((value >> 24U) & 0xFFU);
    out[offset + 1U] = static_cast<std::byte>((value >> 16U) & 0xFFU);
    out[offset + 2U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    out[offset + 3U] = static_cast<std::byte>(value & 0xFFU);
}

void WriteLe16(std::vector<std::byte>& out, const std::size_t offset, const std::uint16_t value)
{
    out[offset] = static_cast<std::byte>(value & 0xFFU);
    out[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

void WriteLe32(std::vector<std::byte>& out, const std::size_t offset, const std::uint32_t value)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
        out[offset + shift / 8U] = static_cast<std::byte>((value >> shift) & 0xFFU);
}

void WriteF32(std::vector<std::byte>& out, const std::size_t offset, const float value)
{
    WriteLe32(out, offset, std::bit_cast<std::uint32_t>(value));
}

void AppendText(std::vector<std::byte>& out, const std::string_view text)
{
    for (const char ch : text)
        out.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
}

void AppendNulString(std::vector<std::byte>& out, const std::string_view text)
{
    AppendText(out, text);
    out.push_back(std::byte{0});
}

// Synthetic valid VAG (canonical decoder).
std::vector<std::byte> MakeSyntheticVag(const std::uint32_t version = 0x20U)
{
    std::vector<std::byte> bytes(48U + 16U, std::byte{0});
    bytes[0] = std::byte{'V'};
    bytes[1] = std::byte{'A'};
    bytes[2] = std::byte{'G'};
    bytes[3] = std::byte{'p'};
    WriteBe32(bytes, 0x04U, version);
    WriteBe32(bytes, 0x08U, 0U);
    WriteBe32(bytes, 0x0CU, 16U);
    WriteBe32(bytes, 0x10U, 22050U);
    // One silent ADPCM frame (predictor=0, shift=0, flags=0).
    bytes[48U] = std::byte{0x00};
    bytes[49U] = std::byte{0x00};
    return bytes;
}

// Synthetic valid FNT v3 (canonical) or v3 with nonzero pair_table_present (partial).
std::vector<std::byte> MakeSyntheticFntV3(const bool unsupported_pair_table = false)
{
    constexpr std::uint8_t kGlyphCount = 2U;
    constexpr std::size_t kGlyphsOffset = 19U;
    constexpr std::size_t kGlyphBytes = 16U;
    std::vector<std::byte> bytes(kGlyphsOffset + kGlyphCount * kGlyphBytes + 2U, std::byte{0});
    WriteLe16(bytes, 0U, 3U);
    bytes[2U] = std::byte{13U};
    constexpr std::string_view kAtlas = "SYNTH001.TDX";
    for (std::size_t i = 0U; i < kAtlas.size(); ++i)
        bytes[3U + i] = static_cast<std::byte>(static_cast<unsigned char>(kAtlas[i]));
    bytes[15U] = std::byte{0};
    bytes[16U] = std::byte{4};
    bytes[17U] = std::byte{8};
    bytes[18U] = static_cast<std::byte>(kGlyphCount);
    for (std::size_t g = 0U; g < kGlyphCount; ++g)
    {
        const std::size_t off = kGlyphsOffset + g * kGlyphBytes;
        WriteF32(bytes, off + 0U, 0.0F);
        WriteF32(bytes, off + 4U, 0.25F);
        WriteF32(bytes, off + 8U, 0.0F);
        WriteF32(bytes, off + 12U, 0.25F);
    }
    const std::size_t tail = kGlyphsOffset + kGlyphCount * kGlyphBytes;
    bytes[tail] = std::byte{0xFC};
    bytes[tail + 1U] = unsupported_pair_table ? std::byte{1} : std::byte{0};
    return bytes;
}

// Synthetic valid POP (exact TER:+GOB: => CanonicalDecoded; trailing bytes => PartiallyDecoded).
std::vector<std::byte> MakeSyntheticPop(const bool with_trailing_post_terrain)
{
    std::vector<std::byte> bytes;
    AppendLe32(bytes, 70U);
    AppendText(bytes, "TER:");
    AppendLe32(bytes, 1U);
    AppendLe32(bytes, 4U);
    AppendLe32(bytes, 1U);
    AppendNulString(bytes, "CELL_A.HOG");
    while (bytes.size() % 4U != 0U)
        bytes.push_back(std::byte{0});
    AppendText(bytes, "GOB:");
    if (with_trailing_post_terrain)
        AppendLe32(bytes, 0x12345678U);
    return bytes;
}

// Synthetic valid LPD (structural envelope).
std::vector<std::byte> MakeSyntheticLpd()
{
    constexpr std::uint32_t kHeaderWords = 22U;
    std::vector<std::byte> bytes(kHeaderWords * 4U + 4U, std::byte{0});
    WriteLe32(bytes, 0U, kHeaderWords);
    WriteLe32(bytes, 4U, 1U); // 1 entry on track 0
    bytes[kHeaderWords * 4U] = std::byte{0x11};
    return bytes;
}

// Synthetic valid PAR (structural envelope).
std::vector<std::byte> MakeSyntheticPar()
{
    constexpr std::string_view kText = "1.300000;version\r\nsynthetic line";
    std::vector<std::byte> bytes(2048U, std::byte{0});
    for (std::size_t i = 0U; i < kText.size(); ++i)
        bytes[i] = static_cast<std::byte>(static_cast<unsigned char>(kText[i]));
    return bytes;
}

// Synthetic valid TBL (passive descriptor).
std::vector<std::byte> MakeSyntheticTbl()
{
    std::vector<std::byte> bytes(128U + 16U, std::byte{0xA5});
    std::fill_n(bytes.begin() + 128, 16U, std::byte{0});
    return bytes;
}

struct HogMemberSpec final
{
    std::string name;
    std::vector<std::byte> payload;
};

// Synthetic valid HOG archive builder (aligned name table + exact or zero-padded end).
std::vector<std::byte> MakeSyntheticHog(const std::vector<HogMemberSpec>& members,
                                        const std::size_t zero_tail_padding = 0U)
{
    const auto count = static_cast<std::uint32_t>(members.size());
    constexpr std::uint32_t kOffsetsOffset = 0x14U;
    const std::uint32_t names_offset = kOffsetsOffset + (count + 1U) * 4U;

    std::vector<std::byte> name_table;
    for (const auto& member : members)
        AppendNulString(name_table, member.name);
    while ((names_offset + name_table.size()) % 16U != 0U)
        name_table.push_back(std::byte{0});

    const auto data_offset = static_cast<std::uint32_t>(names_offset + name_table.size());

    std::vector<std::byte> bytes;
    AppendLe32(bytes, 0x4052673DU);
    AppendLe32(bytes, count);
    AppendLe32(bytes, kOffsetsOffset);
    AppendLe32(bytes, names_offset);
    AppendLe32(bytes, data_offset);

    std::uint32_t cursor = 0U;
    AppendLe32(bytes, cursor);
    for (const auto& member : members)
    {
        cursor += static_cast<std::uint32_t>(member.payload.size());
        AppendLe32(bytes, cursor);
    }

    bytes.insert(bytes.end(), name_table.begin(), name_table.end());
    for (const auto& member : members)
        bytes.insert(bytes.end(), member.payload.begin(), member.payload.end());

    bytes.resize(bytes.size() + zero_tail_padding, std::byte{0});
    return bytes;
}

// Synthetic in-memory AssetReconTreeSource supporting fault injection, symlinks,
// collisions, and call counting.
class SyntheticTreeSource final : public AssetReconTreeSource
{
public:
    struct NodeData final
    {
        std::vector<AssetReconTreeEntry> children;
        std::vector<std::byte> bytes;
        std::optional<AssetReconSourceError> list_error;
        std::optional<AssetReconSourceError> read_error;
        bool throw_on_list = false;
        bool throw_on_read = false;
    };

    SyntheticTreeSource() { nodes_[0U] = NodeData{}; }

    std::uint64_t AddDirectory(const std::uint64_t parent_id,
                               std::string name,
                               const bool is_symlink_or_reparse = false)
    {
        const std::uint64_t id = next_id_++;
        nodes_[id] = NodeData{};
        nodes_[parent_id].children.push_back(AssetReconTreeEntry{
            .name = std::move(name),
            .kind = AssetReconNodeKind::Directory,
            .byte_size = 0U,
            .is_symlink_or_reparse = is_symlink_or_reparse,
            .node_id = id,
        });
        return id;
    }

    std::uint64_t AddFile(const std::uint64_t parent_id,
                          std::string name,
                          std::vector<std::byte> payload,
                          const bool is_symlink_or_reparse = false,
                          const std::optional<std::uint64_t> declared_size_override = std::nullopt)
    {
        const std::uint64_t id = next_id_++;
        const std::uint64_t declared_size =
            declared_size_override.value_or(static_cast<std::uint64_t>(payload.size()));
        NodeData data{};
        data.bytes = std::move(payload);
        nodes_[id] = std::move(data);
        nodes_[parent_id].children.push_back(AssetReconTreeEntry{
            .name = std::move(name),
            .kind = AssetReconNodeKind::File,
            .byte_size = declared_size,
            .is_symlink_or_reparse = is_symlink_or_reparse,
            .node_id = id,
        });
        return id;
    }

    void SetReadError(const std::uint64_t id, const AssetReconSourceError error)
    {
        nodes_[id].read_error = error;
    }

    void SetListError(const std::uint64_t id, const AssetReconSourceError error)
    {
        nodes_[id].list_error = error;
    }

    void SetThrowOnRead(const std::uint64_t id) { nodes_[id].throw_on_read = true; }

    void ReverseChildrenOrder(const std::uint64_t directory_id)
    {
        auto& children = nodes_[directory_id].children;
        std::reverse(children.begin(), children.end());
    }

    std::uint64_t ReadCount(const std::uint64_t id) const
    {
        const auto it = read_counts_.find(id);
        return it == read_counts_.end() ? 0U : it->second;
    }

    std::uint64_t ListCount(const std::uint64_t id) const
    {
        const auto it = list_counts_.find(id);
        return it == list_counts_.end() ? 0U : it->second;
    }

    std::expected<std::vector<AssetReconTreeEntry>, AssetReconSourceError> ListChildren(
        const std::uint64_t directory_node_id) const override
    {
        ++list_counts_[directory_node_id];
        const auto it = nodes_.find(directory_node_id);
        if (it == nodes_.end())
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::InternalError, "missing_dir"});
        }
        if (it->second.throw_on_list)
            throw std::runtime_error("injected list exception");
        if (it->second.list_error.has_value())
            return std::unexpected(*it->second.list_error);
        return it->second.children;
    }

    std::expected<std::vector<std::byte>, AssetReconSourceError> ReadFile(
        const std::uint64_t file_node_id, const std::uint64_t max_bytes) const override
    {
        ++read_counts_[file_node_id];
        const auto it = nodes_.find(file_node_id);
        if (it == nodes_.end())
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::InternalError, "missing_file"});
        }
        if (it->second.throw_on_read)
            throw std::runtime_error("injected read exception");
        if (it->second.read_error.has_value())
            return std::unexpected(*it->second.read_error);
        if (it->second.bytes.size() > max_bytes)
        {
            return std::unexpected(AssetReconSourceError{
                AssetReconSourceErrorKind::ReadError, "exceeds_read_cap"});
        }
        return it->second.bytes;
    }

private:
    std::uint64_t next_id_ = 1U;
    std::map<std::uint64_t, NodeData> nodes_;
    mutable std::map<std::uint64_t, std::uint64_t> list_counts_;
    mutable std::map<std::uint64_t, std::uint64_t> read_counts_;
};

void AssertNonObserverPublicReportEqual(const AssetReconPublicReport& left,
                                        const AssetReconPublicReport& right,
                                        const std::string_view context)
{
    Check(left.schema_version == right.schema_version, context);
    Check(left.discovered_nodes == right.discovered_nodes, context);
    Check(left.outcome_counts == right.outcome_counts, context);
    Check(left.family_counts == right.family_counts, context);
    Check(left.unknown_cohort == right.unknown_cohort, context);
    Check(left.max_depth_reached == right.max_depth_reached, context);
    Check(left.total_input_bytes_consumed == right.total_input_bytes_consumed, context);
    Check(left.truncated == right.truncated, context);
    Check(left.node_limit_hit == right.node_limit_hit, context);
    Check(left.depth_limit_hit == right.depth_limit_hit, context);
    Check(left.input_bytes_limit_hit == right.input_bytes_limit_hit, context);
    Check(left.member_bytes_limit_hit == right.member_bytes_limit_hit, context);
    Check(left.string_bytes_limit_hit == right.string_bytes_limit_hit, context);
    Check(left.report_record_limit_hit == right.report_record_limit_hit, context);
    Check(left.reconciled == right.reconciled, context);
}

void TestRegistryAndPssSeparation()
{
    const auto registry = AssetReconFormatRegistry();
    Check(registry.size() == 18U, "registry contains exactly 18 tracked format families");

    std::size_t canonical_count = 0U;
    std::size_t structural_count = 0U;
    std::size_t passive_count = 0U;
    for (const auto& entry : registry)
    {
        switch (entry.tier)
        {
        case AssetFormatCapabilityTier::CanonicalDecoder:
            ++canonical_count;
            break;
        case AssetFormatCapabilityTier::StructuralEnvelope:
            ++structural_count;
            break;
        case AssetFormatCapabilityTier::PassiveDescriptor:
            ++passive_count;
            break;
        }
        const auto found = FindAssetFormatBySuffix(entry.canonical_suffix);
        Check(found.has_value() && *found == entry,
              "every registered family resolves deterministically by suffix");
    }
    Check(canonical_count == 9U, "registry records exactly 9 canonical decoder families");
    Check(structural_count == 4U, "registry records exactly 4 structural envelope families");
    Check(passive_count == 5U, "registry records exactly 5 passive descriptor families");

    // Case-insensitive lookup and no-leading-dot lookup.
    Check(FindAssetFormatBySuffix(".VAG").has_value() &&
              FindAssetFormatBySuffix(".VAG")->family == AssetFormatFamily::Vag,
          "suffix lookup is ASCII case-insensitive");
    Check(FindAssetFormatBySuffix("SkAs").has_value() &&
              FindAssetFormatBySuffix("SkAs")->family == AssetFormatFamily::Skas,
          "suffix lookup accepts bare extension without leading dot");

    // PSS, PF, TM2 are explicitly excluded from suffix-wide canonical decoding.
    Check(!FindAssetFormatBySuffix(".pss").has_value(),
          ".pss is excluded from the 18-family native format registry");
    Check(!FindAssetFormatBySuffix(".PSS").has_value(),
          ".PSS uppercase is excluded from the native format registry");
    Check(IsSuffixExcludedFromSuffixWideCanonicalDecoding(".pss"),
          ".pss is explicitly flagged as excluded from suffix-wide canonical decoding");
    Check(IsSuffixExcludedFromSuffixWideCanonicalDecoding(".pf") &&
              IsSuffixExcludedFromSuffixWideCanonicalDecoding(".TM2"),
          ".pf and .tm2 remain explicitly excluded");
    Check(!IsSuffixExcludedFromSuffixWideCanonicalDecoding(".vag"),
          ".vag is not excluded from canonical decoding");

    // Verify a synthetic .pss file never produces CanonicalDecoded.
    SyntheticTreeSource source;
    std::vector<std::byte> mpeg_ps_pack{
        std::byte{0x00}, std::byte{0x00}, std::byte{0x01}, std::byte{0xBA},
        std::byte{0x44}, std::byte{0x00}, std::byte{0x04}, std::byte{0x00},
    };
    source.AddFile(0U, "intro_movie.pss", std::move(mpeg_ps_pack));
    const auto report = RunAssetReconnaissance(source);
    Check(report.has_value(), "PSS synthetic scan succeeds");
    if (report)
    {
        Check(report->reconciled, "PSS scan report is reconciled");
        Check(report->discovered_nodes == 1U, "PSS scan discovers 1 node");
        Check(report->OutcomeCount(AssetReconOutcome::CanonicalDecoded) == 0U,
              "PSS is never promoted to CanonicalDecoded");
        Check(report->OutcomeCount(AssetReconOutcome::UnknownFormat) == 1U,
              "PSS is classified as UnknownFormat with neutral structural facts");
        Check(report->unknown_cohort.total_unknown_nodes == 1U,
              "PSS increments unknown cohort count");
    }
}

void TestAllTwelveTerminalOutcomesAndReconciliation()
{
    SyntheticTreeSource source;

    // 1. CanonicalDecoded (VAG, FNT v3, exact POP)
    source.AddFile(0U, "sound.vag", MakeSyntheticVag());
    source.AddFile(0U, "font_v3.fnt", MakeSyntheticFntV3(false));
    source.AddFile(0U, "level_exact.pop", MakeSyntheticPop(false));

    // 2. StructuralDecoded (LPD, PAR)
    source.AddFile(0U, "track.lpd", MakeSyntheticLpd());
    source.AddFile(0U, "params.par", MakeSyntheticPar());

    // 3. PassiveDescribed (TBL)
    source.AddFile(0U, "table.tbl", MakeSyntheticTbl());

    // 4. PartiallyDecoded (FNT v3 with unsupported pair table -> passive fallback; POP with tail)
    source.AddFile(0U, "font_pair.fnt", MakeSyntheticFntV3(true));
    source.AddFile(0U, "level_tail.pop", MakeSyntheticPop(true));

    // 5. UnknownFormat (multiple neutral size buckets & magic classes)
    source.AddFile(0U, "zero_len.dat", {});
    source.AddFile(0U, "zeros.bin", std::vector<std::byte>(16U, std::byte{0}));
    source.AddFile(0U, "tag4.xyz",
                   {std::byte{'T'}, std::byte{'A'}, std::byte{'G'}, std::byte{'4'},
                    std::byte{0xFF}, std::byte{0x01}});
    source.AddFile(0U, "notes.txt",
                   {std::byte{'H'}, std::byte{'e'}, std::byte{'l'}, std::byte{'l'},
                    std::byte{'o'}, std::byte{'\n'}});
    source.AddFile(0U, "no_ext_binary",
                   std::vector<std::byte>(80U, std::byte{0xFE}));

    // 6. UnsupportedVariant (VAG with unsupported version 99)
    source.AddFile(0U, "future.vag", MakeSyntheticVag(99U));

    // 7. AmbiguousFormat (valid VAGp bytes named .tdx; valid POP bytes named .vag)
    source.AddFile(0U, "disguised.tdx", MakeSyntheticVag());
    source.AddFile(0U, "disguised.vag", MakeSyntheticPop(false));

    // 8. MalformedKnownFormat (corrupt VAG, corrupt LPD)
    source.AddFile(0U, "corrupt.vag",
                   {std::byte{0xDE}, std::byte{0xAD}, std::byte{0xBE}, std::byte{0xEF}});
    source.AddFile(0U, "corrupt.lpd", {std::byte{0x01}, std::byte{0x02}});

    // 9. LimitExceeded (member exceeds tightened max_member_bytes = 4096)
    const std::uint64_t oversized_id =
        source.AddFile(0U, "huge.vag", {}, false, std::uint64_t{8192U});

    // 10. ReadFailed
    const std::uint64_t read_fail_id = source.AddFile(0U, "unreadable.vag", MakeSyntheticVag());
    source.SetReadError(read_fail_id,
                        AssetReconSourceError{AssetReconSourceErrorKind::ReadError, "io_fail"});

    // 11. IntegrityFailure (symlink + size mismatch)
    source.AddFile(0U, "link.vag", MakeSyntheticVag(), true);
    source.AddFile(0U, "size_drift.vag", MakeSyntheticVag(), false, std::uint64_t{100U});

    // 12. InternalFailure (source internal error + thrown exception caught safely)
    const std::uint64_t internal_err_id = source.AddFile(0U, "fault.vag", MakeSyntheticVag());
    source.SetReadError(
        internal_err_id,
        AssetReconSourceError{AssetReconSourceErrorKind::InternalError, "injected_internal"});
    const std::uint64_t throw_id = source.AddFile(0U, "throws.vag", MakeSyntheticVag());
    source.SetThrowOnRead(throw_id);

    AssetReconLimits limits = DefaultAssetReconLimits();
    limits.max_member_bytes = 4096U;

    AssetReconPrivateReport private_report;
    const auto report = RunAssetReconnaissance(source, limits, &private_report);
    Check(report.has_value(), "all-outcomes run completes without config error");
    if (!report)
        return;

    Check(report->reconciled, "all-outcomes report reconciles strictly");
    Check(report->discovered_nodes == report->SumOutcomeCounts(),
          "discovered_nodes equals sum of all outcome_counts");
    Check(report->discovered_nodes == report->SumFamilyCounts(),
          "discovered_nodes equals sum of all family_counts");
    Check(private_report.records.size() + private_report.dropped_records == report->discovered_nodes,
          "private record accounting reconciles with discovered_nodes");

    // Verify EVERY ONE of the 12 terminal outcomes occurred at least once.
    for (std::size_t idx = 0U; idx < kAssetReconOutcomeCount; ++idx)
    {
        const auto outcome = static_cast<AssetReconOutcome>(idx);
        Check(report->OutcomeCount(outcome) >= 1U,
              std::string("all-outcomes sweep covers ") + std::string(AssetReconOutcomeName(outcome)));
    }

    Check(report->OutcomeCount(AssetReconOutcome::CanonicalDecoded) == 3U, "3 canonical decoded");
    Check(report->OutcomeCount(AssetReconOutcome::StructuralDecoded) == 2U, "2 structural decoded");
    Check(report->OutcomeCount(AssetReconOutcome::PassiveDescribed) == 1U, "1 passive described");
    Check(report->OutcomeCount(AssetReconOutcome::PartiallyDecoded) == 2U, "2 partially decoded");
    Check(report->OutcomeCount(AssetReconOutcome::UnknownFormat) == 5U, "5 unknown format");
    Check(report->OutcomeCount(AssetReconOutcome::UnsupportedVariant) == 1U, "1 unsupported variant");
    Check(report->OutcomeCount(AssetReconOutcome::AmbiguousFormat) == 2U, "2 ambiguous format");
    Check(report->OutcomeCount(AssetReconOutcome::MalformedKnownFormat) == 2U, "2 malformed known");
    Check(report->OutcomeCount(AssetReconOutcome::LimitExceeded) == 1U, "1 limit exceeded");
    Check(report->OutcomeCount(AssetReconOutcome::ReadFailed) == 1U, "1 read failed");
    Check(report->OutcomeCount(AssetReconOutcome::IntegrityFailure) == 2U, "2 integrity failure");
    Check(report->OutcomeCount(AssetReconOutcome::InternalFailure) == 2U, "2 internal failure");

    // Oversized node must fail closed before reading any bytes.
    Check(source.ReadCount(oversized_id) == 0U,
          "oversized member is rejected pre-read without calling ReadFile");

    // Unknown cohort neutral structural facts.
    Check(report->unknown_cohort.total_unknown_nodes == 5U, "unknown cohort totals 5");
    Check(report->unknown_cohort
                  .size_bucket_counts[static_cast<std::size_t>(AssetReconSizeBucket::Empty0)] == 1U,
          "unknown cohort captures Empty0 bucket");
    Check(report->unknown_cohort
                  .size_bucket_counts[static_cast<std::size_t>(AssetReconSizeBucket::Tiny1To64)] ==
              3U,
          "unknown cohort captures Tiny1To64 bucket");
    Check(report->unknown_cohort.size_bucket_counts[static_cast<std::size_t>(
              AssetReconSizeBucket::Small65To1KiB)] == 1U,
          "unknown cohort captures Small65To1KiB bucket");
    Check(report->unknown_cohort.magic_prefix_class_counts[static_cast<std::size_t>(
              AssetReconMagicPrefixClass::Empty)] == 1U,
          "unknown cohort captures Empty prefix class");
    Check(report->unknown_cohort.magic_prefix_class_counts[static_cast<std::size_t>(
              AssetReconMagicPrefixClass::AllZeroPrefix)] == 1U,
          "unknown cohort captures AllZeroPrefix class");
    Check(report->unknown_cohort.magic_prefix_class_counts[static_cast<std::size_t>(
              AssetReconMagicPrefixClass::AsciiTag4)] == 1U,
          "unknown cohort captures AsciiTag4 class");
    Check(report->unknown_cohort.magic_prefix_class_counts[static_cast<std::size_t>(
              AssetReconMagicPrefixClass::PrintableAsciiText)] == 1U,
          "unknown cohort captures PrintableAsciiText class");
    Check(report->unknown_cohort.magic_prefix_class_counts[static_cast<std::size_t>(
              AssetReconMagicPrefixClass::BinaryOther)] == 1U,
          "unknown cohort captures BinaryOther class");
}

void TestNestedHogAndMalformedRanges()
{
    // Level 2 leaf payloads inside inner.hog (with 16 bytes valid zero padding).
    auto inner_hog = MakeSyntheticHog(
        {
            HogMemberSpec{"SUB/LEAF.VAG", MakeSyntheticVag()},
            HogMemberSpec{"TABLE.TBL", MakeSyntheticTbl()},
            HogMemberSpec{"UNKNOWN.BIN", {std::byte{0x01}, std::byte{0x02}, std::byte{0x03}}},
        },
        16U);

    // A malformed nested HOG with non-zero trailing byte (must fail closed with 0 children!).
    auto dirty_nested_hog = MakeSyntheticHog({HogMemberSpec{"OK.VAG", MakeSyntheticVag()}}, 4U);
    dirty_nested_hog.back() = std::byte{0x7F};

    // Outer HOG containing inner.hog + dirty_nested.hog + track.lpd.
    auto outer_hog = MakeSyntheticHog({
        HogMemberSpec{"INNER.HOG", inner_hog},
        HogMemberSpec{"DIRTY.HOG", dirty_nested_hog},
        HogMemberSpec{"TRACK.LPD", MakeSyntheticLpd()},
    });

    // Malformed top-level HOG with non-monotonic offset table (must fail closed with 0 children!).
    auto non_monotonic_hog = MakeSyntheticHog({
        HogMemberSpec{"A.VAG", MakeSyntheticVag()},
        HogMemberSpec{"B.TBL", MakeSyntheticTbl()},
    });
    // Corrupt offset[1] to be greater than offset[2].
    WriteLe32(non_monotonic_hog, 0x14U + 4U, 999999U);

    // Malformed top-level HOG with terminal payload boundary beyond archive size.
    auto oob_terminal_hog = MakeSyntheticHog({HogMemberSpec{"A.VAG", MakeSyntheticVag()}});
    WriteLe32(oob_terminal_hog, 0x14U + 4U, 0xFFFFU);

    SyntheticTreeSource source;
    source.AddFile(0U, "outer.hog", std::move(outer_hog));
    source.AddFile(0U, "bad_order.hog", std::move(non_monotonic_hog));
    source.AddFile(0U, "bad_oob.hog", std::move(oob_terminal_hog));

    AssetReconPrivateReport priv;
    const auto report = RunAssetReconnaissance(source, DefaultAssetReconLimits(), &priv);
    Check(report.has_value(), "nested HOG scan succeeds");
    if (!report)
        return;

    // Nodes expected:
    //   outer.hog (depth 0, CanonicalDecoded)
    //     dirty.hog (depth 1, MalformedKnownFormat -> 0 children!)
    //     inner.hog (depth 1, CanonicalDecoded)
    //       sub/leaf.vag (depth 2, CanonicalDecoded)
    //       table.tbl (depth 2, PassiveDescribed)
    //       unknown.bin (depth 2, UnknownFormat)
    //     track.lpd (depth 1, StructuralDecoded)
    //   bad_order.hog (depth 0, MalformedKnownFormat -> 0 children!)
    //   bad_oob.hog (depth 0, MalformedKnownFormat -> 0 children!)
    Check(report->reconciled, "nested HOG report reconciles");
    Check(report->discovered_nodes == 9U, "nested HOG discovers exact 9 nodes with zero leak from malformed HOGs");
    Check(report->max_depth_reached == 2U, "nested HOG reaches depth 2");
    Check(report->OutcomeCount(AssetReconOutcome::CanonicalDecoded) == 3U,
          "outer.hog + inner.hog + sub/leaf.vag canonically decoded");
    Check(report->OutcomeCount(AssetReconOutcome::StructuralDecoded) == 1U, "track.lpd structural");
    Check(report->OutcomeCount(AssetReconOutcome::PassiveDescribed) == 1U, "table.tbl passive");
    Check(report->OutcomeCount(AssetReconOutcome::UnknownFormat) == 1U, "unknown.bin unknown");
    Check(report->OutcomeCount(AssetReconOutcome::MalformedKnownFormat) == 3U,
          "dirty nested HOG + non-monotonic HOG + OOB terminal HOG rejected as MalformedKnownFormat");
}

void TestUnsafePathsAndCollisionsAndSymlinks()
{
    SyntheticTreeSource source;

    // Unsafe directory entry names (all must fail closed as IntegrityFailure).
    source.AddFile(0U, "..", MakeSyntheticVag());
    source.AddFile(0U, ".", MakeSyntheticVag());
    source.AddFile(0U, "/abs.vag", MakeSyntheticVag());
    source.AddFile(0U, "C:drive.vag", MakeSyntheticVag());
    source.AddFile(0U, std::string("ctrl\x01") + ".vag", MakeSyntheticVag());
    source.AddFile(0U, "bad<char>.vag", MakeSyntheticVag());
    source.AddFile(0U, "CON.vag", MakeSyntheticVag());
    source.AddFile(0U, "NUL", MakeSyntheticVag());
    source.AddFile(0U, "LPT1.tdx", MakeSyntheticVag());
    source.AddFile(0U, "trailing.", MakeSyntheticVag());
    source.AddFile(0U, "trailing ", MakeSyntheticVag());
    source.AddFile(0U, "", MakeSyntheticVag());

    // Directory-level normalized case collision (BOTH must become IntegrityFailure!).
    const std::uint64_t coll_a = source.AddFile(0U, "Alpha.VAG", MakeSyntheticVag());
    const std::uint64_t coll_b = source.AddFile(0U, "alpha.vag", MakeSyntheticVag());

    // Symlink directory (MUST NOT be listed/descended into!).
    const std::uint64_t sym_dir = source.AddDirectory(0U, "sym_dir", true);
    source.AddFile(sym_dir, "hidden.vag", MakeSyntheticVag());

    // HOG with unsafe member path ("../escape.vag") -> whole HOG fails closed (0 children!).
    auto hog_unsafe_member = MakeSyntheticHog({
        HogMemberSpec{"GOOD.VAG", MakeSyntheticVag()},
        HogMemberSpec{"../ESCAPE.VAG", MakeSyntheticVag()},
    });
    source.AddFile(0U, "unsafe_member.hog", std::move(hog_unsafe_member));

    // HOG with Windows reserved member name ("AUX.VAG") -> whole HOG fails closed.
    auto hog_reserved_member = MakeSyntheticHog({
        HogMemberSpec{"AUX.VAG", MakeSyntheticVag()},
    });
    source.AddFile(0U, "reserved_member.hog", std::move(hog_reserved_member));

    // HOG with normalized case collision ("A.VAG" vs "a.vag") -> whole HOG fails closed.
    auto hog_case_collision = MakeSyntheticHog({
        HogMemberSpec{"A.VAG", MakeSyntheticVag()},
        HogMemberSpec{"a.vag", MakeSyntheticVag()},
    });
    source.AddFile(0U, "case_collision.hog", std::move(hog_case_collision));

    // HOG with normalized separator collision ("dir/a.vag" vs "dir\\a.vag") -> whole HOG fails closed.
    auto hog_sep_collision = MakeSyntheticHog({
        HogMemberSpec{"dir/a.vag", MakeSyntheticVag()},
        HogMemberSpec{"dir\\a.vag", MakeSyntheticVag()},
    });
    source.AddFile(0U, "sep_collision.hog", std::move(hog_sep_collision));

    const auto report = RunAssetReconnaissance(source);
    Check(report.has_value(), "unsafe/collision/symlink scan succeeds");
    if (!report)
        return;

    // 12 unsafe names + 2 colliding files + 1 symlink dir + 4 rejected HOGs = 19 IntegrityFailure.
    Check(report->reconciled, "unsafe/collision/symlink report reconciles");
    Check(report->discovered_nodes == 19U, "exact 19 rejected nodes with zero partial children");
    Check(report->OutcomeCount(AssetReconOutcome::IntegrityFailure) == 19U,
          "every unsafe path, collision, symlink, and bad HOG fails closed with IntegrityFailure");
    Check(report->OutcomeCount(AssetReconOutcome::CanonicalDecoded) == 0U,
          "zero partial canonical publication on unsafe/colliding inputs");
    Check(source.ListCount(sym_dir) == 0U, "symlink directory is never listed or descended into");
    Check(source.ReadCount(coll_a) == 0U && source.ReadCount(coll_b) == 0U,
          "colliding directory entries are rejected before reading");
}

void TestWidenedLimitsAndEveryTightenableBudget()
{
    // 1. Widened-limit rejection for ALL 7 budgets.
    {
        auto bad = DefaultAssetReconLimits();
        bad.max_nodes = kAssetReconHardLimits.max_nodes + 1U;
        const auto res = ValidateAssetReconLimits(bad);
        Check(!res && res.error().code == AssetReconConfigErrorCode::LimitExceedsHardCeiling &&
                  res.error().field_name == "max_nodes",
              "widened max_nodes rejected");
    }
    {
        auto bad = DefaultAssetReconLimits();
        bad.max_depth = kAssetReconHardLimits.max_depth + 1U;
        const auto res = ValidateAssetReconLimits(bad);
        Check(!res && res.error().code == AssetReconConfigErrorCode::LimitExceedsHardCeiling &&
                  res.error().field_name == "max_depth",
              "widened max_depth rejected");
    }
    {
        auto bad = DefaultAssetReconLimits();
        bad.max_input_bytes = kAssetReconHardLimits.max_input_bytes + 1U;
        const auto res = ValidateAssetReconLimits(bad);
        Check(!res && res.error().code == AssetReconConfigErrorCode::LimitExceedsHardCeiling &&
                  res.error().field_name == "max_input_bytes",
              "widened max_input_bytes rejected");
    }
    {
        auto bad = DefaultAssetReconLimits();
        bad.max_member_bytes = kAssetReconHardLimits.max_member_bytes + 1U;
        const auto res = ValidateAssetReconLimits(bad);
        Check(!res && res.error().code == AssetReconConfigErrorCode::LimitExceedsHardCeiling &&
                  res.error().field_name == "max_member_bytes",
              "widened max_member_bytes rejected");
    }
    {
        auto bad = DefaultAssetReconLimits();
        bad.max_string_bytes = kAssetReconHardLimits.max_string_bytes + 1U;
        const auto res = ValidateAssetReconLimits(bad);
        Check(!res && res.error().code == AssetReconConfigErrorCode::LimitExceedsHardCeiling &&
                  res.error().field_name == "max_string_bytes",
              "widened max_string_bytes rejected");
    }
    {
        auto bad = DefaultAssetReconLimits();
        bad.max_report_records = kAssetReconHardLimits.max_report_records + 1U;
        const auto res = ValidateAssetReconLimits(bad);
        Check(!res && res.error().code == AssetReconConfigErrorCode::LimitExceedsHardCeiling &&
                  res.error().field_name == "max_report_records",
              "widened max_report_records rejected");
    }
    {
        auto bad = DefaultAssetReconLimits();
        bad.max_observer_events = kAssetReconHardLimits.max_observer_events + 1U;
        const auto res = ValidateAssetReconLimits(bad);
        Check(!res && res.error().code == AssetReconConfigErrorCode::LimitExceedsHardCeiling &&
                  res.error().field_name == "max_observer_events",
              "widened max_observer_events rejected");
    }

    // Zero required limits rejected.
    {
        auto bad = DefaultAssetReconLimits();
        bad.max_nodes = 0U;
        Check(!ValidateAssetReconLimits(bad), "zero max_nodes rejected");
    }
    {
        auto bad = DefaultAssetReconLimits();
        bad.max_input_bytes = 0U;
        Check(!ValidateAssetReconLimits(bad), "zero max_input_bytes rejected");
    }
    {
        auto bad = DefaultAssetReconLimits();
        bad.max_member_bytes = 0U;
        Check(!ValidateAssetReconLimits(bad), "zero max_member_bytes rejected");
    }
    {
        auto bad = DefaultAssetReconLimits();
        bad.max_string_bytes = 0U;
        Check(!ValidateAssetReconLimits(bad), "zero max_string_bytes rejected");
    }

    // RunAssetReconnaissance fails closed on widened limit without calling source.
    {
        SyntheticTreeSource source;
        auto bad = DefaultAssetReconLimits();
        bad.max_nodes = kAssetReconHardLimits.max_nodes + 1U;
        const auto res = RunAssetReconnaissance(source, bad);
        Check(!res.has_value(), "RunAssetReconnaissance rejects widened limits");
        Check(source.ListCount(0U) == 0U, "widened limits fail before touching source");
    }

    // 2. Test tightening EVERY ONE of the 7 caller-tightenable budgets.
    // 2a. max_nodes
    {
        SyntheticTreeSource source;
        source.AddFile(0U, "a.vag", MakeSyntheticVag());
        source.AddFile(0U, "b.vag", MakeSyntheticVag());
        source.AddFile(0U, "c.vag", MakeSyntheticVag());
        auto limits = DefaultAssetReconLimits();
        limits.max_nodes = 2U;
        const auto report = RunAssetReconnaissance(source, limits);
        Check(report.has_value() && report->reconciled && report->Reconciles() &&
                  report->enumerated_nodes == 3U && report->discovered_nodes == 2U &&
                  report->directories_traversed == 0U && report->skipped_by_limit == 1U &&
                  report->node_limit_hit && report->truncated,
              "max_nodes ceiling bounds discovery and independently reconciles skipped entries");

        // Verify Reconciles() fails closed if counts are tampered/mismatched (non-tautological).
        if (report.has_value())
        {
            AssetReconPublicReport forged = *report;
            forged.skipped_by_limit = 0U;
            Check(!forged.Reconciles(),
                  "Reconciles() rejects reports with unaccounted enumerated entries");
        }
    }

    // 2a-bis. Directory cycle detection via custom tree source fails closed with IntegrityFailure.
    {
        class CyclicTreeSource final : public AssetReconTreeSource
        {
        public:
            std::expected<std::vector<AssetReconTreeEntry>, AssetReconSourceError>
            ListChildren(const std::uint64_t directory_node_id) const override
            {
                if (directory_node_id == 0U)
                {
                    return std::vector<AssetReconTreeEntry>{
                        AssetReconTreeEntry{
                            .name = "loop_back",
                            .kind = AssetReconNodeKind::Directory,
                            .byte_size = 0U,
                            .is_symlink_or_reparse = false,
                            .node_id = 0U, // points directly back to root!
                        },
                    };
                }
                return std::vector<AssetReconTreeEntry>{};
            }

            std::expected<std::vector<std::byte>, AssetReconSourceError> ReadFile(
                std::uint64_t, std::uint64_t) const override
            {
                return std::unexpected(AssetReconSourceError{
                    AssetReconSourceErrorKind::ReadError, "unused"});
            }
        };

        CyclicTreeSource cyclic;
        const auto report = RunAssetReconnaissance(cyclic, DefaultAssetReconLimits());
        Check(report.has_value() && report->reconciled && report->enumerated_nodes == 1U &&
                  report->discovered_nodes == 1U && report->directories_traversed == 0U &&
                  report->OutcomeCount(AssetReconOutcome::IntegrityFailure) == 1U,
              "directory cycle is detected and recorded as reconciled IntegrityFailure");
    }

    // 2b. max_depth (directory + HOG nesting)
    {
        SyntheticTreeSource source;
        const std::uint64_t sub = source.AddDirectory(0U, "sub");
        source.AddFile(sub, "deep.vag", MakeSyntheticVag());
        source.AddFile(0U, "pack.hog", MakeSyntheticHog({HogMemberSpec{"in.vag", MakeSyntheticVag()}}));
        auto limits = DefaultAssetReconLimits();
        limits.max_depth = 0U;
        const auto report = RunAssetReconnaissance(source, limits);
        Check(report.has_value() && report->reconciled && report->depth_limit_hit &&
                  report->truncated && report->OutcomeCount(AssetReconOutcome::LimitExceeded) == 2U,
              "max_depth=0 blocks both directory descent and HOG child decode");
        Check(source.ListCount(sub) == 0U, "directory beyond max_depth is never listed");
    }

    // 2c. max_input_bytes
    {
        SyntheticTreeSource source;
        source.AddFile(0U, "a.vag", MakeSyntheticVag()); // 64 bytes
        source.AddFile(0U, "b.vag", MakeSyntheticVag()); // 64 bytes
        auto limits = DefaultAssetReconLimits();
        limits.max_input_bytes = 80U;
        const auto report = RunAssetReconnaissance(source, limits);
        Check(report.has_value() && report->reconciled && report->input_bytes_limit_hit &&
                  report->total_input_bytes_consumed == 64U &&
                  report->OutcomeCount(AssetReconOutcome::CanonicalDecoded) == 1U &&
                  report->OutcomeCount(AssetReconOutcome::LimitExceeded) == 1U,
              "max_input_bytes bounds cumulative consumed bytes");
    }

    // 2d. max_member_bytes
    {
        SyntheticTreeSource source;
        source.AddFile(0U, "small.vag", MakeSyntheticVag()); // 64 bytes
        source.AddFile(0U, "bigger.tbl", MakeSyntheticTbl()); // 144 bytes
        auto limits = DefaultAssetReconLimits();
        limits.max_member_bytes = 100U;
        const auto report = RunAssetReconnaissance(source, limits);
        Check(report.has_value() && report->reconciled && report->member_bytes_limit_hit &&
                  report->OutcomeCount(AssetReconOutcome::CanonicalDecoded) == 1U &&
                  report->OutcomeCount(AssetReconOutcome::LimitExceeded) == 1U,
              "max_member_bytes bounds per-member payload size");
    }

    // 2e. max_string_bytes
    {
        SyntheticTreeSource source;
        source.AddFile(0U, "ok.vag", MakeSyntheticVag());
        source.AddFile(0U, "this_filename_is_way_too_long.vag", MakeSyntheticVag());
        auto limits = DefaultAssetReconLimits();
        limits.max_string_bytes = 12U;
        const auto report = RunAssetReconnaissance(source, limits);
        Check(report.has_value() && report->reconciled && report->string_bytes_limit_hit &&
                  report->OutcomeCount(AssetReconOutcome::CanonicalDecoded) == 1U &&
                  report->OutcomeCount(AssetReconOutcome::LimitExceeded) == 1U,
              "max_string_bytes bounds path string length");
    }

    // 2f. max_report_records
    {
        SyntheticTreeSource source;
        source.AddFile(0U, "a.vag", MakeSyntheticVag());
        source.AddFile(0U, "b.vag", MakeSyntheticVag());
        source.AddFile(0U, "c.vag", MakeSyntheticVag());
        auto limits = DefaultAssetReconLimits();
        limits.max_report_records = 2U;
        AssetReconPrivateReport priv;
        const auto report = RunAssetReconnaissance(source, limits, &priv);
        Check(report.has_value() && report->reconciled && report->discovered_nodes == 3U &&
                  report->report_record_limit_hit && priv.truncated && priv.records.size() == 2U &&
                  priv.dropped_records == 1U,
              "max_report_records bounds private record sink with explicit drop count");
    }

    // 2g. max_observer_events
    {
        SyntheticTreeSource source;
        source.AddFile(0U, "a.vag", MakeSyntheticVag());
        source.AddFile(0U, "b.vag", MakeSyntheticVag());
        auto limits = DefaultAssetReconLimits();
        limits.max_observer_events = 2U;
        BoundedAssetReconObserver observer(64U);
        const auto report = RunAssetReconnaissance(source, limits, nullptr, &observer);
        // Total attempted events = RunStarted(1) + 2 NodeCompleted(2) + RunCompleted(1) = 4.
        Check(report.has_value() && report->reconciled && report->observer_event_limit_hit &&
                  report->observer_emitted_events == 2U && report->observer_dropped_events == 2U &&
                  observer.events().size() == 2U,
              "max_observer_events bounds observer telemetry with explicit drop count");
    }
}

void TestDeterminismPrivacyAndObserverInvariance()
{
    auto build_tree = [](const std::string& dir_name,
                         const std::string& vag_name,
                         const std::string& hog_name,
                         const std::string& hog_member_name,
                         const std::string& unknown_name,
                         const std::string& unknown_text) {
        SyntheticTreeSource source;
        const std::uint64_t sub = source.AddDirectory(0U, dir_name);
        source.AddFile(sub, vag_name, MakeSyntheticVag());
        source.AddFile(
            sub, hog_name, MakeSyntheticHog({HogMemberSpec{hog_member_name, MakeSyntheticTbl()}}));
        std::vector<std::byte> payload;
        AppendText(payload, unknown_text);
        source.AddFile(sub, unknown_name, std::move(payload));
        return source;
    };

    SyntheticTreeSource tree_a =
        build_tree("SECRET_CANARY_DIR_99182", "PRIVATE_SOUND_ALPHA.vag", "OWNER_ARCHIVE_XYZ.hog",
                   "INNER_CONFIDENTIAL.tbl", "SENSITIVE_UNKNOWN_TOKEN.dat", "SECRET_TEXT_BODY");
    SyntheticTreeSource tree_b =
        build_tree("OTHER_DIR_44210", "A.vag", "B.hog", "NEUTRAL_MEMBER_001.tbl",
                   "C.xyz", "DIFFERENT_ASCII!");
    // Reverse enumeration order in tree_b to prove order-independent determinism.
    tree_b.ReverseChildrenOrder(0U);
    tree_b.ReverseChildrenOrder(1U);

    AssetReconPrivateReport priv_a1;
    AssetReconPrivateReport priv_a2;
    const auto rep_a1 = RunAssetReconnaissance(tree_a, DefaultAssetReconLimits(), &priv_a1, nullptr);
    const auto rep_a2 = RunAssetReconnaissance(tree_a, DefaultAssetReconLimits(), &priv_a2, nullptr);
    const auto rep_b = RunAssetReconnaissance(tree_b, DefaultAssetReconLimits(), nullptr, nullptr);

    Check(rep_a1.has_value() && rep_a2.has_value() && rep_b.has_value(),
          "determinism and privacy scans succeed");
    if (!rep_a1 || !rep_a2 || !rep_b)
        return;

    // 1. Exact deterministic repeatability.
    Check(*rep_a1 == *rep_a2, "repeated runs produce identical public reports");
    Check(priv_a1.records == priv_a2.records, "repeated runs produce identical private records");

    // 2. Public-report privacy invariance across completely different paths/names/unknown payload text.
    Check(*rep_a1 == *rep_b,
          "public report is strictly invariant to filenames, paths, member names, and unknown text");
    const std::string json_a = SerializeAssetReconPublicReportJson(*rep_a1);
    const std::string json_b = SerializeAssetReconPublicReportJson(*rep_b);
    Check(json_a == json_b, "serialized public JSON is byte-identical across renamed trees");

    for (const std::string_view canary :
         {"SECRET", "CANARY", "99182", "PRIVATE_SOUND", "OWNER_ARCHIVE", "CONFIDENTIAL",
          "SENSITIVE", ".dat", ".xyz"})
    {
        Check(json_a.find(canary) == std::string::npos,
              std::string("public JSON leaks zero identity token: ") + std::string(canary));
    }

    // Private report is explicitly marked non-public and opt-in.
    static_assert(AssetReconPrivateRecord::kOwnerPrivateNonPublic);
    static_assert(AssetReconPrivateReport::kOwnerPrivateNonPublic);
    Check(priv_a1.records.size() == rep_a1->discovered_nodes,
          "opt-in private report records every discovered node");

    // 3. Disabled-observer invariance + bounded observer backpressure & limit drop accounting.
    Check(rep_a1->observer_emitted_events == 0U && rep_a1->observer_dropped_events == 0U &&
              !rep_a1->observer_event_limit_hit,
          "disabled observer (nullptr) emits 0 events and drops 0 events");

    BoundedAssetReconObserver full_observer(128U);
    AssetReconPrivateReport priv_full;
    const auto rep_full =
        RunAssetReconnaissance(tree_a, DefaultAssetReconLimits(), &priv_full, &full_observer);
    Check(rep_full.has_value(), "full-observer run succeeds");
    if (!rep_full)
        return;

    AssertNonObserverPublicReportEqual(*rep_a1, *rep_full,
                                       "disabled observer vs full observer invariance");
    Check(priv_a1.records == priv_full.records,
          "observer presence does not alter private records");
    const std::uint64_t expected_total_events = 2U + rep_full->discovered_nodes;
    Check(rep_full->observer_emitted_events == expected_total_events &&
              rep_full->observer_dropped_events == 0U &&
              full_observer.events().size() == expected_total_events,
          "full observer receives RunStarted + NodeCompleted*N + RunCompleted");

    // Backpressure drops (observer queue capacity = 2, limits.max_observer_events = default).
    BoundedAssetReconObserver tiny_observer(2U);
    AssetReconPrivateReport priv_tiny;
    const auto rep_tiny =
        RunAssetReconnaissance(tree_a, DefaultAssetReconLimits(), &priv_tiny, &tiny_observer);
    Check(rep_tiny.has_value(), "backpressure-observer run succeeds");
    if (!rep_tiny)
        return;

    AssertNonObserverPublicReportEqual(*rep_a1, *rep_tiny,
                                       "disabled observer vs backpressure observer invariance");
    Check(priv_a1.records == priv_tiny.records,
          "observer backpressure does not alter traversal or private records");
    Check(tiny_observer.events().size() == 2U, "bounded observer respects fixed capacity");
    Check(tiny_observer.dropped_events() == expected_total_events - 2U,
          "bounded observer explicitly accounts every dropped event");
    Check(rep_tiny->observer_emitted_events == 2U &&
              rep_tiny->observer_dropped_events == expected_total_events - 2U &&
              rep_tiny->observer_emitted_events + rep_tiny->observer_dropped_events ==
                  expected_total_events,
          "report explicitly reconciles emitted + dropped observer events");
}

void TestFilesystemDirectoryTraversal()
{
    const auto unique_tag = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("omega-asset-recon-fs-test-" + std::to_string(unique_tag));

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "nested", ec);
    Check(!ec, "filesystem test root created");
    if (ec)
        return;

    auto write_file = [](const std::filesystem::path& path,
                         const std::span<const std::byte> data) -> bool {
        std::ofstream out(path, std::ios::binary);
        if (!out)
            return false;
        if (!data.empty())
            out.write(reinterpret_cast<const char*>(data.data()),
                      static_cast<std::streamsize>(data.size()));
        return out.good();
    };

    const auto vag = MakeSyntheticVag();
    const auto hog = MakeSyntheticHog({HogMemberSpec{"INNER.TBL", MakeSyntheticTbl()}});
    const std::vector<std::byte> unknown_bytes{std::byte{0x42}, std::byte{0x99}};
    Check(write_file(root / "sound.vag", vag), "wrote synthetic vag on disk");
    Check(write_file(root / "nested" / "pack.hog", hog), "wrote synthetic hog on disk");
    Check(write_file(root / "nested" / "raw.dat", unknown_bytes), "wrote synthetic dat on disk");

    // Attempt symlink creation if host privilege permits; always test missing root fail-closed.
    bool symlink_created = false;
    std::filesystem::create_symlink(root / "sound.vag", root / "link.vag", ec);
    if (!ec)
        symlink_created = true;
    ec.clear();

    const auto report = RunAssetReconnaissanceOnDirectory(root);
    Check(report.has_value(), "filesystem directory scan succeeds");
    if (report)
    {
        Check(report->reconciled, "filesystem directory report reconciles");
        const std::uint64_t expected_nodes = symlink_created ? 5U : 4U;
        Check(report->discovered_nodes == expected_nodes,
              "filesystem scan discovers sound.vag + pack.hog + inner.tbl + raw.dat (+ optional symlink)");
        Check(report->OutcomeCount(AssetReconOutcome::CanonicalDecoded) == 2U,
              "filesystem scan canonically decodes sound.vag and pack.hog");
        Check(report->OutcomeCount(AssetReconOutcome::PassiveDescribed) == 1U,
              "filesystem scan passively describes nested HOG inner.tbl");
        Check(report->OutcomeCount(AssetReconOutcome::UnknownFormat) == 1U,
              "filesystem scan classifies raw.dat as UnknownFormat");
        if (symlink_created)
        {
            Check(report->OutcomeCount(AssetReconOutcome::IntegrityFailure) == 1U,
                  "real filesystem symlink is rejected with IntegrityFailure");
        }
    }

    // Non-existent root fails closed with reconciled ReadFailed.
    const auto missing = RunAssetReconnaissanceOnDirectory(root / "does_not_exist");
    Check(missing.has_value() && missing->reconciled && missing->discovered_nodes == 1U &&
              missing->OutcomeCount(AssetReconOutcome::ReadFailed) == 1U,
          "non-existent directory root fails closed with reconciled ReadFailed");

    std::filesystem::remove_all(root, ec);
    Check(!ec, "filesystem test root cleaned up");
}

void WriteBothEndianU16(std::vector<std::byte>& bytes,
                        const std::size_t offset,
                        const std::uint16_t value)
{
    bytes[offset] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::byte>(value & 0xFFU);
}

void WriteBothEndianU32(std::vector<std::byte>& bytes,
                        const std::size_t offset,
                        const std::uint32_t value)
{
    bytes[offset] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::byte>((value >> 16U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::byte>((value >> 24U) & 0xFFU);
    bytes[offset + 4U] = static_cast<std::byte>((value >> 24U) & 0xFFU);
    bytes[offset + 5U] = static_cast<std::byte>((value >> 16U) & 0xFFU);
    bytes[offset + 6U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    bytes[offset + 7U] = static_cast<std::byte>(value & 0xFFU);
}

void WriteIsoDirectoryRecord(std::vector<std::byte>& bytes,
                             std::size_t& cursor,
                             const std::uint32_t extent_sector,
                             const std::uint32_t data_length,
                             const bool is_directory,
                             const std::span<const std::byte> identifier)
{
    const std::size_t start = cursor;
    const std::size_t record_length =
        33U + identifier.size() + (identifier.size() % 2U == 0U ? 1U : 0U);
    bytes[start] = static_cast<std::byte>(record_length);
    WriteBothEndianU32(bytes, start + 2U, extent_sector);
    WriteBothEndianU32(bytes, start + 10U, data_length);
    bytes[start + 25U] = is_directory ? std::byte{0x02} : std::byte{0};
    WriteBothEndianU16(bytes, start + 28U, 1U);
    bytes[start + 32U] = static_cast<std::byte>(identifier.size());
    std::ranges::copy(identifier, bytes.begin() + static_cast<std::ptrdiff_t>(start + 33U));
    cursor += record_length;
}

void WriteIsoDirectoryRecord(std::vector<std::byte>& bytes,
                             std::size_t& cursor,
                             const std::uint32_t extent_sector,
                             const std::uint32_t data_length,
                             const bool is_directory,
                             const std::string_view identifier)
{
    WriteIsoDirectoryRecord(bytes, cursor, extent_sector, data_length, is_directory,
                            std::as_bytes(std::span(identifier.data(), identifier.size())));
}

// Synthetic 2048-byte-sector ISO9660 image builder with PVD + terminator + root +
// GAMEDATA/MINSK/ subdirectory + nested HOG (VAG + TBL + unknown DAT) + SYSTEM.CNF.
std::vector<std::byte> MakeSyntheticIso9660()
{
    constexpr std::uint32_t kSectorBytes = 2048U;
    constexpr std::uint32_t kRootSector = 20U;
    constexpr std::uint32_t kGameDataSector = 21U;
    constexpr std::uint32_t kMinskSector = 22U;
    constexpr std::uint32_t kSystemSector = 23U;

    constexpr std::string_view kSystemConfig =
        "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n";

    std::vector<std::byte> unknown_payload;
    AppendText(unknown_payload, "CANARY_SECRET_UNKNOWN_PAYLOAD");
    const std::vector<std::byte> pack_hog = MakeSyntheticHog({
        HogMemberSpec{"SOUND.VAG", MakeSyntheticVag()},
        HogMemberSpec{"TABLE.TBL", MakeSyntheticTbl()},
        HogMemberSpec{"SECRET_UNKNOWN_CANARY.DAT", std::move(unknown_payload)},
    });

    const auto sectors_for = [](const std::size_t byte_count) -> std::uint32_t {
        if (byte_count == 0U)
            return 1U;
        return static_cast<std::uint32_t>((byte_count + kSectorBytes - 1U) / kSectorBytes);
    };

    const std::uint32_t kSystemSectors = sectors_for(kSystemConfig.size());
    const std::uint32_t kPackHogSector = kSystemSector + kSystemSectors;
    const std::uint32_t kPackHogSectors = sectors_for(pack_hog.size());
    const std::uint32_t kVolumeSectors = kPackHogSector + kPackHogSectors;

    std::vector<std::byte> image(static_cast<std::size_t>(kVolumeSectors) * kSectorBytes,
                                 std::byte{0});

    constexpr std::array<std::byte, 5> kCdSignature{
        std::byte{'C'}, std::byte{'D'}, std::byte{'0'}, std::byte{'0'}, std::byte{'1'}};
    constexpr std::array<std::byte, 1> kCurrentDir{std::byte{0}};
    constexpr std::array<std::byte, 1> kParentDir{std::byte{1}};

    // Sector 16: Primary Volume Descriptor.
    const std::size_t pvd = static_cast<std::size_t>(16U) * kSectorBytes;
    image[pvd] = std::byte{1};
    std::ranges::copy(kCdSignature, image.begin() + static_cast<std::ptrdiff_t>(pvd + 1U));
    image[pvd + 6U] = std::byte{1};
    WriteBothEndianU32(image, pvd + 80U, kVolumeSectors);
    WriteBothEndianU16(image, pvd + 120U, 1U);
    WriteBothEndianU16(image, pvd + 124U, 1U);
    WriteBothEndianU16(image, pvd + 128U, static_cast<std::uint16_t>(kSectorBytes));
    image[pvd + 881U] = std::byte{1};
    std::size_t root_desc = pvd + 156U;
    WriteIsoDirectoryRecord(image, root_desc, kRootSector, kSectorBytes, true, kCurrentDir);

    // Sector 17: Volume Descriptor Set Terminator.
    const std::size_t term = static_cast<std::size_t>(17U) * kSectorBytes;
    image[term] = std::byte{0xFF};
    std::ranges::copy(kCdSignature, image.begin() + static_cast<std::ptrdiff_t>(term + 1U));
    image[term + 6U] = std::byte{1};

    // Sector 20: Root directory.
    std::size_t cursor = static_cast<std::size_t>(kRootSector) * kSectorBytes;
    WriteIsoDirectoryRecord(image, cursor, kRootSector, kSectorBytes, true, kCurrentDir);
    WriteIsoDirectoryRecord(image, cursor, kRootSector, kSectorBytes, true, kParentDir);
    WriteIsoDirectoryRecord(image, cursor, kSystemSector,
                            static_cast<std::uint32_t>(kSystemConfig.size()), false,
                            "SYSTEM.CNF;1");
    WriteIsoDirectoryRecord(image, cursor, kGameDataSector, kSectorBytes, true, "GAMEDATA");

    // Sector 21: GAMEDATA directory.
    cursor = static_cast<std::size_t>(kGameDataSector) * kSectorBytes;
    WriteIsoDirectoryRecord(image, cursor, kGameDataSector, kSectorBytes, true, kCurrentDir);
    WriteIsoDirectoryRecord(image, cursor, kRootSector, kSectorBytes, true, kParentDir);
    WriteIsoDirectoryRecord(image, cursor, kMinskSector, kSectorBytes, true, "MINSK");

    // Sector 22: GAMEDATA/MINSK directory.
    cursor = static_cast<std::size_t>(kMinskSector) * kSectorBytes;
    WriteIsoDirectoryRecord(image, cursor, kMinskSector, kSectorBytes, true, kCurrentDir);
    WriteIsoDirectoryRecord(image, cursor, kGameDataSector, kSectorBytes, true, kParentDir);
    WriteIsoDirectoryRecord(image, cursor, kPackHogSector,
                            static_cast<std::uint32_t>(pack_hog.size()), false, "PACK.HOG;1");

    // File payloads.
    const auto sys_bytes =
        std::as_bytes(std::span(kSystemConfig.data(), kSystemConfig.size()));
    std::ranges::copy(sys_bytes,
                      image.begin() + static_cast<std::ptrdiff_t>(
                                          static_cast<std::size_t>(kSystemSector) * kSectorBytes));
    std::ranges::copy(pack_hog,
                      image.begin() + static_cast<std::ptrdiff_t>(
                                          static_cast<std::size_t>(kPackHogSector) * kSectorBytes));

    return image;
}

void TestIsoAndVfsReconnaissance()
{
    const auto unique_tag = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        ("omega-asset-recon-iso-test-" + std::to_string(unique_tag));

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "dir_mount" / "EXTRA", ec);
    Check(!ec, "ISO/VFS test root created");
    if (ec)
        return;

    auto write_file = [](const std::filesystem::path& path,
                         const std::span<const std::byte> data) -> bool {
        std::ofstream out(path, std::ios::binary);
        if (!out)
            return false;
        if (!data.empty())
            out.write(reinterpret_cast<const char*>(data.data()),
                      static_cast<std::streamsize>(data.size()));
        return out.good();
    };

    const std::filesystem::path iso_path = root / "canary_disc_secret.iso";
    const std::filesystem::path corrupt_iso_path = root / "canary_corrupt_secret.iso";
    Check(write_file(iso_path, MakeSyntheticIso9660()), "wrote synthetic ISO9660 image");
    const std::vector<std::byte> corrupt_bytes{std::byte{'B'}, std::byte{'A'}, std::byte{'D'}};
    Check(write_file(corrupt_iso_path, corrupt_bytes), "wrote corrupt non-ISO image");
    Check(write_file(root / "dir_mount" / "EXTRA" / "CLIP.VAG", MakeSyntheticVag()),
          "wrote directory overlay VAG");

    // 1. Direct RunAssetReconnaissanceOnIso on synthetic ISO9660 image.
    {
        AssetReconPrivateReport priv;
        const auto report =
            RunAssetReconnaissanceOnIso(iso_path, DefaultAssetReconLimits(), &priv, nullptr);
        Check(report.has_value(), "RunAssetReconnaissanceOnIso succeeds on synthetic ISO");
        if (report)
        {
            Check(report->reconciled && report->Reconciles(),
                  "ISO reconnaissance report reconciles strictly");
            Check(report->discovered_nodes == 5U,
                  "ISO scan discovers SYSTEM.CNF + PACK.HOG + 3 nested HOG members");
            Check(report->directories_traversed == 2U,
                  "ISO scan traverses GAMEDATA and MINSK directories");
            Check(report->enumerated_nodes == 7U,
                  "ISO scan accounts all 7 enumerated nodes");
            Check(report->OutcomeCount(AssetReconOutcome::CanonicalDecoded) == 2U,
                  "ISO scan canonically decodes PACK.HOG and nested SOUND.VAG");
            Check(report->OutcomeCount(AssetReconOutcome::PassiveDescribed) == 1U,
                  "ISO scan passively describes nested TABLE.TBL");
            Check(report->OutcomeCount(AssetReconOutcome::UnknownFormat) == 2U,
                  "ISO scan classifies SYSTEM.CNF and unknown DAT as UnknownFormat");
            Check(report->max_depth_reached == 3U,
                  "ISO scan reaches depth 3 inside GAMEDATA/MINSK/PACK.HOG::*");

            Check(priv.records.size() == 5U, "ISO private report records all 5 discovered nodes");
            bool saw_system = false;
            bool saw_hog = false;
            bool saw_nested_vag = false;
            for (const auto& rec : priv.records)
            {
                Check(AssetReconPrivateRecord::kOwnerPrivateNonPublic,
                      "private record marks owner_private_non_public");
                if (rec.owner_private_virtual_path == "system.cnf")
                    saw_system = true;
                if (rec.owner_private_virtual_path == "gamedata/minsk/pack.hog")
                    saw_hog = true;
                if (rec.owner_private_virtual_path == "gamedata/minsk/pack.hog::sound.vag")
                    saw_nested_vag = true;
            }
            Check(saw_system && saw_hog && saw_nested_vag,
                  "ISO private report preserves normalized virtual paths and HOG :: members");

            const std::string json = SerializeAssetReconPublicReportJson(*report);
            for (const std::string_view canary :
                 {"canary", "CANARY", "SECRET", "SYSTEM", "GAMEDATA", "MINSK", "PACK.HOG",
                  "omega-asset-recon-iso-test"})
            {
                Check(json.find(canary) == std::string::npos,
                      std::string("ISO public JSON leaks zero identity/path token: ") +
                          std::string(canary));
            }
        }
    }

    // 2. Direct RunAssetReconnaissanceOnVfs on frozen combined VFS (ISO + directory).
    {
        omega::vfs::VirtualFileSystem unfrozen_vfs;
        Check(unfrozen_vfs.MountIso9660(iso_path).has_value(), "ISO mounts into VFS");

        AssetReconPrivateReport stale_priv;
        AssetReconPrivateRecord stale_rec{};
        stale_rec.owner_private_virtual_path = "stale";
        stale_priv.records.push_back(std::move(stale_rec));
        const auto unfrozen_res =
            RunAssetReconnaissanceOnVfs(unfrozen_vfs, DefaultAssetReconLimits(), &stale_priv);
        Check(!unfrozen_res.has_value() &&
                  unfrozen_res.error().code == AssetReconConfigErrorCode::InternalFailure &&
                  unfrozen_res.error().field_name == "vfs",
              "RunAssetReconnaissanceOnVfs fails closed on unfrozen VFS");
        Check(stale_priv.records.empty(),
              "RunAssetReconnaissanceOnVfs clears private_report on unfrozen failure");

        Check(unfrozen_vfs.MountDirectory(root / "dir_mount").has_value(),
              "directory mounts into combined VFS");
        unfrozen_vfs.Freeze();

        AssetReconPrivateReport combined_priv;
        const auto combined_res =
            RunAssetReconnaissanceOnVfs(unfrozen_vfs, DefaultAssetReconLimits(), &combined_priv);
        Check(combined_res.has_value() && combined_res->reconciled,
              "RunAssetReconnaissanceOnVfs succeeds on frozen ISO + directory VFS");
        if (combined_res)
        {
            Check(combined_res->discovered_nodes == 6U,
                  "combined VFS discovers 5 ISO/HOG nodes + 1 directory VAG");
            Check(combined_res->directories_traversed == 3U,
                  "combined VFS traverses GAMEDATA, MINSK, and EXTRA");
            Check(combined_res->OutcomeCount(AssetReconOutcome::CanonicalDecoded) == 3U,
                  "combined VFS canonically decodes PACK.HOG, SOUND.VAG, and EXTRA/CLIP.VAG");
        }

        // Tight max_nodes truncates cleanly with reconciled == true.
        AssetReconLimits tight = DefaultAssetReconLimits();
        tight.max_nodes = 2U;
        const auto truncated_res = RunAssetReconnaissanceOnVfs(unfrozen_vfs, tight);
        Check(truncated_res.has_value() && truncated_res->reconciled &&
                  truncated_res->Reconciles() && truncated_res->truncated &&
                  truncated_res->node_limit_hit && truncated_res->skipped_by_limit > 0U &&
                  truncated_res->discovered_nodes + truncated_res->directories_traversed <= 2U,
              "RunAssetReconnaissanceOnVfs enforces tight max_nodes and reconciles");

        // Moved-from VFS fails closed and clears private_report.
        omega::vfs::VirtualFileSystem moved_dest = std::move(unfrozen_vfs);
        AssetReconPrivateReport moved_priv;
        moved_priv.records.push_back(AssetReconPrivateRecord{
            .owner_private_virtual_path = "stale_moved",
        });
        const auto moved_res =
            RunAssetReconnaissanceOnVfs(unfrozen_vfs, DefaultAssetReconLimits(), &moved_priv);
        Check(!moved_res.has_value() &&
                  moved_res.error().code == AssetReconConfigErrorCode::InternalFailure &&
                  moved_res.error().field_name == "vfs" && moved_priv.records.empty(),
              "RunAssetReconnaissanceOnVfs rejects moved-from VFS and clears private_report");

        // Invalid limits clear private_report across all four reconnaissance entry points.
        AssetReconLimits invalid_limits = DefaultAssetReconLimits();
        invalid_limits.max_nodes = kAssetReconHardLimits.max_nodes + 1U;
        {
            AssetReconPrivateReport stale;
            stale.records.push_back(AssetReconPrivateRecord{.owner_private_virtual_path = "s1"});
            SyntheticTreeSource dummy_source;
            const auto r1 = RunAssetReconnaissance(dummy_source, invalid_limits, &stale);
            Check(!r1.has_value() &&
                      r1.error().code == AssetReconConfigErrorCode::LimitExceedsHardCeiling &&
                      stale.records.empty(),
                  "RunAssetReconnaissance clears private_report on invalid limits");

            stale.records.push_back(AssetReconPrivateRecord{.owner_private_virtual_path = "s2"});
            const auto r2 =
                RunAssetReconnaissanceOnDirectory(root / "dir_mount", invalid_limits, &stale);
            Check(!r2.has_value() &&
                      r2.error().code == AssetReconConfigErrorCode::LimitExceedsHardCeiling &&
                      stale.records.empty(),
                  "RunAssetReconnaissanceOnDirectory clears private_report on invalid limits");

            stale.records.push_back(AssetReconPrivateRecord{.owner_private_virtual_path = "s3"});
            const auto r3 = RunAssetReconnaissanceOnVfs(moved_dest, invalid_limits, &stale);
            Check(!r3.has_value() &&
                      r3.error().code == AssetReconConfigErrorCode::LimitExceedsHardCeiling &&
                      stale.records.empty(),
                  "RunAssetReconnaissanceOnVfs clears private_report on invalid limits");

            stale.records.push_back(AssetReconPrivateRecord{.owner_private_virtual_path = "s4"});
            const auto r4 = RunAssetReconnaissanceOnIso(iso_path, invalid_limits, &stale);
            Check(!r4.has_value() &&
                      r4.error().code == AssetReconConfigErrorCode::LimitExceedsHardCeiling &&
                      stale.records.empty(),
                  "RunAssetReconnaissanceOnIso clears private_report on invalid limits");
        }
    }

    // 2b. Deep VFS paths exceeding limits.max_depth match FilesystemTreeSource semantics.
    {
        const std::filesystem::path deep_root = root / "deep_tree";
        std::filesystem::create_directories(deep_root / "A" / "B" / "C" / "D", ec);
        Check(!ec, "deep VFS test directory created");
        Check(write_file(deep_root / "ROOT.VAG", MakeSyntheticVag()), "wrote ROOT.VAG");
        Check(write_file(deep_root / "A" / "TOP.VAG", MakeSyntheticVag()), "wrote A/TOP.VAG");
        Check(write_file(deep_root / "A" / "B" / "C" / "D" / "DEEP.VAG", MakeSyntheticVag()),
              "wrote A/B/C/D/DEEP.VAG");

        omega::vfs::VirtualFileSystem deep_vfs;
        Check(deep_vfs.MountDirectory(deep_root).has_value(), "deep directory mounts into VFS");
        deep_vfs.Freeze();

        for (const std::uint32_t cap : {0U, 1U, 2U})
        {
            AssetReconLimits depth_limits = DefaultAssetReconLimits();
            depth_limits.max_depth = cap;
            const auto vfs_report = RunAssetReconnaissanceOnVfs(deep_vfs, depth_limits);
            const auto fs_report = RunAssetReconnaissanceOnDirectory(deep_root, depth_limits);
            Check(vfs_report.has_value() && fs_report.has_value(),
                  "deep path reconnaissance succeeds on VFS and filesystem");
            if (vfs_report && fs_report)
            {
                Check(vfs_report->reconciled && vfs_report->Reconciles() &&
                          vfs_report->depth_limit_hit && vfs_report->truncated,
                      "VFS deep paths exceeding max_depth set depth_limit_hit, truncated, and reconciled");
                Check(*vfs_report == *fs_report,
                      "VFS max_depth enforcement matches FilesystemTreeSource bit-for-bit");
            }
        }
    }

    // 2c. VFS path collision (file A/B vs file A/B/C across two mounts) -> IntegrityFailure.
    {
        const std::filesystem::path mount_file_root = root / "collision_mount_a";
        const std::filesystem::path mount_dir_root = root / "collision_mount_b";
        std::filesystem::create_directories(mount_file_root / "A", ec);
        std::filesystem::create_directories(mount_dir_root / "A" / "B", ec);
        Check(!ec, "collision mount directories created");
        Check(write_file(mount_file_root / "A" / "B", MakeSyntheticVag()),
              "wrote collision file A/B");
        Check(write_file(mount_dir_root / "A" / "B" / "C", MakeSyntheticVag()),
              "wrote collision file A/B/C");

        omega::vfs::VirtualFileSystem collision_vfs;
        Check(collision_vfs.MountDirectory(mount_file_root).has_value() &&
                  collision_vfs.MountDirectory(mount_dir_root).has_value(),
              "colliding directory mounts mount cleanly before tree build");
        collision_vfs.Freeze();

        AssetReconPrivateReport collision_priv;
        const auto collision_report =
            RunAssetReconnaissanceOnVfs(collision_vfs, DefaultAssetReconLimits(), &collision_priv);
        Check(collision_report.has_value() && collision_report->reconciled &&
                  collision_report->Reconciles() && collision_report->discovered_nodes == 1U &&
                  collision_report->OutcomeCount(AssetReconOutcome::IntegrityFailure) == 1U &&
                  collision_priv.records.size() == 1U &&
                  collision_priv.records[0].diagnostic_token == "vfs_path_collision",
              "VFS file-vs-directory collision maps to reconciled IntegrityFailure (vfs_path_collision)");
    }

    // 2d. ISO mutation after mount maps to IntegrityFailure (both Initialize and ReadFile).
    {
        // Case 1: Mutate before RunAssetReconnaissanceOnVfs (caught during VfsTreeSource::Initialize).
        const std::filesystem::path init_mut_iso = root / "canary_init_mutate_secret.iso";
        Check(write_file(init_mut_iso, MakeSyntheticIso9660()), "wrote init-mutation ISO");
        omega::vfs::VirtualFileSystem init_mut_vfs;
        Check(init_mut_vfs.MountIso9660(init_mut_iso).has_value(), "init-mutation ISO mounted");
        init_mut_vfs.Freeze();

        const auto orig_time = std::filesystem::last_write_time(init_mut_iso, ec);
        Check(!ec, "read init-mutation ISO timestamp");
        {
            std::fstream mut_stream(init_mut_iso, std::ios::binary | std::ios::in | std::ios::out);
            mut_stream.seekp(static_cast<std::streamoff>(23U * 2048U));
            mut_stream.put('Z');
            Check(static_cast<bool>(mut_stream), "mutated init-mutation ISO payload");
        }
        std::filesystem::last_write_time(init_mut_iso, orig_time + std::chrono::seconds(5), ec);
        Check(!ec, "bumped init-mutation ISO timestamp");

        AssetReconPrivateReport init_mut_priv;
        const auto init_mut_report =
            RunAssetReconnaissanceOnVfs(init_mut_vfs, DefaultAssetReconLimits(), &init_mut_priv);
        Check(init_mut_report.has_value() && init_mut_report->reconciled &&
                  init_mut_report->Reconciles() && init_mut_report->discovered_nodes == 1U &&
                  init_mut_report->OutcomeCount(AssetReconOutcome::IntegrityFailure) == 1U &&
                  init_mut_report->OutcomeCount(AssetReconOutcome::ReadFailed) == 0U &&
                  init_mut_priv.records.size() == 1U &&
                  init_mut_priv.records[0].diagnostic_token == "vfs_integrity_failure",
              "ISO mutation before listing maps to reconciled IntegrityFailure (vfs_integrity_failure)");
        if (init_mut_report)
        {
            const std::string json = SerializeAssetReconPublicReportJson(*init_mut_report);
            Check(json.find("canary_init_mutate_secret") == std::string::npos,
                  "init-mutation public JSON leaks zero host path");
        }

        // Case 2: Mutate on RunStarted observer event (after Initialize succeeded, before ReadFile).
        const std::filesystem::path read_mut_iso = root / "canary_read_mutate_secret.iso";
        Check(write_file(read_mut_iso, MakeSyntheticIso9660()), "wrote read-mutation ISO");
        omega::vfs::VirtualFileSystem read_mut_vfs;
        Check(read_mut_vfs.MountIso9660(read_mut_iso).has_value(), "read-mutation ISO mounted");
        read_mut_vfs.Freeze();

        class MutateOnStartObserver final : public AssetReconObserver
        {
        public:
            explicit MutateOnStartObserver(std::filesystem::path path) : path_(std::move(path)) {}

            bool OnEvent(const AssetReconObserverEvent& event) noexcept override
            {
                if (!mutated_ && event.kind == AssetReconObserverEventKind::RunStarted)
                {
                    mutated_ = true;
                    try
                    {
                        std::error_code obs_ec;
                        const auto ts = std::filesystem::last_write_time(path_, obs_ec);
                        if (!obs_ec)
                        {
                            std::fstream stream(path_,
                                                std::ios::binary | std::ios::in | std::ios::out);
                            stream.seekp(static_cast<std::streamoff>(23U * 2048U));
                            stream.put('Q');
                            stream.close();
                            std::filesystem::last_write_time(
                                path_, ts + std::chrono::seconds(5), obs_ec);
                            mutation_ok_ = !obs_ec;
                        }
                    }
                    catch (...)
                    {
                        mutation_ok_ = false;
                    }
                }
                return true;
            }

            [[nodiscard]] bool mutation_ok() const noexcept { return mutation_ok_; }

        private:
            std::filesystem::path path_;
            bool mutated_ = false;
            bool mutation_ok_ = false;
        };

        MutateOnStartObserver mutating_observer(read_mut_iso);
        AssetReconPrivateReport read_mut_priv;
        const auto read_mut_report = RunAssetReconnaissanceOnVfs(
            read_mut_vfs, DefaultAssetReconLimits(), &read_mut_priv, &mutating_observer);
        Check(mutating_observer.mutation_ok(), "RunStarted observer mutated ISO before ReadFile");
        Check(read_mut_report.has_value() && read_mut_report->reconciled &&
                  read_mut_report->Reconciles() && read_mut_report->discovered_nodes == 2U &&
                  read_mut_report->OutcomeCount(AssetReconOutcome::IntegrityFailure) == 2U &&
                  read_mut_report->OutcomeCount(AssetReconOutcome::ReadFailed) == 0U &&
                  read_mut_priv.records.size() == 2U &&
                  read_mut_priv.records[0].diagnostic_token == "vfs_integrity_failure" &&
                  read_mut_priv.records[1].diagnostic_token == "vfs_integrity_failure",
              "ISO mutation before ReadFile maps to reconciled IntegrityFailure (vfs_integrity_failure)");
        if (read_mut_report)
        {
            const std::string json = SerializeAssetReconPublicReportJson(*read_mut_report);
            Check(json.find("canary_read_mutate_secret") == std::string::npos,
                  "read-mutation public JSON leaks zero host path");
        }
    }

    // 3. Fail-closed checks on corrupt ISO, directory, missing file, and optional symlink.
    {
        AssetReconPrivateReport stale_priv;
        AssetReconPrivateRecord stale_rec{};
        stale_rec.owner_private_virtual_path = "stale";
        stale_priv.records.push_back(std::move(stale_rec));
        const auto corrupt_res =
            RunAssetReconnaissanceOnIso(corrupt_iso_path, DefaultAssetReconLimits(), &stale_priv);
        Check(!corrupt_res.has_value() &&
                  corrupt_res.error().code == AssetReconConfigErrorCode::InternalFailure &&
                  corrupt_res.error().field_name == "iso_path",
              "RunAssetReconnaissanceOnIso rejects malformed non-ISO file");
        Check(corrupt_res.error().message.find("canary") == std::string_view::npos,
              "RunAssetReconnaissanceOnIso corrupt diagnostic never leaks host filename");
        Check(stale_priv.records.empty(),
              "RunAssetReconnaissanceOnIso clears private_report on mount failure");

        const auto dir_res = RunAssetReconnaissanceOnIso(root);
        Check(!dir_res.has_value() && dir_res.error().field_name == "iso_path",
              "RunAssetReconnaissanceOnIso rejects directories");

        const auto missing_res = RunAssetReconnaissanceOnIso(root / "missing.iso");
        Check(!missing_res.has_value() && missing_res.error().field_name == "iso_path",
              "RunAssetReconnaissanceOnIso rejects missing ISO paths");

        const std::filesystem::path link_iso = root / "link.iso";
        std::filesystem::create_symlink(iso_path, link_iso, ec);
        if (!ec)
        {
            const auto link_res = RunAssetReconnaissanceOnIso(link_iso);
            Check(!link_res.has_value() && link_res.error().field_name == "iso_path",
                  "RunAssetReconnaissanceOnIso rejects symlink ISO paths");
        }
        ec.clear();
    }

    std::filesystem::remove_all(root, ec);
    Check(!ec, "ISO/VFS test root cleaned up");
}
} // namespace

int main()
{
    TestRegistryAndPssSeparation();
    TestAllTwelveTerminalOutcomesAndReconciliation();
    TestNestedHogAndMalformedRanges();
    TestUnsafePathsAndCollisionsAndSymlinks();
    TestWidenedLimitsAndEveryTightenableBudget();
    TestDeterminismPrivacyAndObserverInvariance();
    TestFilesystemDirectoryTraversal();
    TestIsoAndVfsReconnaissance();

    if (g_failures == 0)
    {
        std::cout << "omega_asset_recon_tests: all checks passed\n";
        return 0;
    }
    std::cerr << "omega_asset_recon_tests: " << g_failures << " failure(s)\n";
    return 1;
}
