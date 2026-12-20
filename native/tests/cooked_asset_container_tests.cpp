#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/model_ir_validate.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
using namespace omega::asset;

int g_failures = 0;

void Expect(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] std::string HexEncode(const std::span<const std::byte> bytes)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2U);
    for (const std::byte value : bytes)
    {
        const std::uint8_t byte_value = std::to_integer<std::uint8_t>(value);
        out.push_back(kHex[(byte_value >> 4U) & 0x0FU]);
        out.push_back(kHex[byte_value & 0x0FU]);
    }
    return out;
}

[[nodiscard]] std::vector<std::byte> BytesFromString(const std::string_view text)
{
    std::vector<std::byte> bytes(text.size());
    for (std::size_t i = 0U; i < text.size(); ++i)
        bytes[i] = static_cast<std::byte>(static_cast<unsigned char>(text[i]));
    return bytes;
}

void WriteU32LE(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint32_t value)
{
    bytes[offset + 0U] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::byte>((value >> 16U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::byte>((value >> 24U) & 0xFFU);
}

void WriteU64LE(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint64_t value)
{
    for (std::size_t i = 0U; i < 8U; ++i)
        bytes[offset + i] = static_cast<std::byte>((value >> (i * 8U)) & 0xFFU);
}

void RecomputeHeaderDigest(std::vector<std::byte>& bytes)
{
    if (bytes.size() < kCookedContainerHeaderBytes)
        return;
    std::vector<std::byte> hashed;
    hashed.reserve(bytes.size() - kCookedContainerDigestBytes);
    hashed.insert(hashed.end(), bytes.begin(), bytes.begin() + 24);
    hashed.insert(
        hashed.end(),
        bytes.begin() + static_cast<std::ptrdiff_t>(kCookedContainerHeaderBytes),
        bytes.end());
    const auto digest = ComputeCookedSha256(hashed);
    std::memcpy(bytes.data() + 24, digest.data(), digest.size());
}

[[nodiscard]] SpatialMeshIR MakeSampleSpatialMesh()
{
    SpatialMeshIR mesh{};
    mesh.vertices = {
        Float3IR{-2.0F, 0.0F, -1.5F},
        Float3IR{2.0F, 0.0F, -1.5F},
        Float3IR{0.0F, 3.5F, 1.25F},
        Float3IR{0.0F, -1.0F, 2.5F},
    };
    mesh.triangles = {
        SpatialTriangleIR{.vertex_indices = {0U, 1U, 2U}},
        SpatialTriangleIR{.vertex_indices = {1U, 3U, 2U}},
    };
    mesh.leaf_triangle_references = {0U, 1U, 0U};

    SpatialLeafIR leaf0{};
    leaf0.bounds = Bounds3IR{
        .minimum = Float3IR{-2.0F, 0.0F, -1.5F},
        .maximum = Float3IR{2.0F, 3.5F, 1.25F},
    };
    leaf0.first_triangle_reference = 0U;
    leaf0.triangle_reference_count = 1U;

    SpatialLeafIR leaf1{};
    leaf1.bounds = Bounds3IR{
        .minimum = Float3IR{0.0F, -1.0F, -1.5F},
        .maximum = Float3IR{2.0F, 3.5F, 2.5F},
    };
    leaf1.first_triangle_reference = 1U;
    leaf1.triangle_reference_count = 2U;

    SpatialNodeIR child_node{};
    child_node.bounds = leaf1.bounds;
    child_node.children[5U] = SpatialElementRefIR{
        .kind = SpatialElementKind::Leaf,
        .index = 1U,
    };

    SpatialNodeIR root_node{};
    root_node.bounds = Bounds3IR{
        .minimum = Float3IR{-2.0F, -1.0F, -1.5F},
        .maximum = Float3IR{2.0F, 3.5F, 2.5F},
    };
    root_node.children[0U] = SpatialElementRefIR{
        .kind = SpatialElementKind::Leaf,
        .index = 0U,
    };
    root_node.children[7U] = SpatialElementRefIR{
        .kind = SpatialElementKind::Node,
        .index = 1U,
    };

    mesh.nodes = {root_node, child_node};
    mesh.leaves = {leaf0, leaf1};
    mesh.root = SpatialElementRefIR{
        .kind = SpatialElementKind::Node,
        .index = 0U,
    };
    return mesh;
}

[[nodiscard]] MaterialCatalogIR MakeSampleMaterialCatalog()
{
    MaterialCatalogIR catalog{};
    catalog.names = {"mat_albedo_a", "mat_detail_b", "mat_mask_c", "mat_extra_d"};
    catalog.materials = {
        MaterialCatalogEntryIR{.name_indices = {0U, 0U, 0U}, .name_count = 0U},
        MaterialCatalogEntryIR{.name_indices = {2U, 0U, 0U}, .name_count = 1U},
        MaterialCatalogEntryIR{.name_indices = {0U, 3U, 0U}, .name_count = 2U},
        MaterialCatalogEntryIR{.name_indices = {1U, 2U, 3U}, .name_count = 3U},
    };
    return catalog;
}

[[nodiscard]] TextureStorageIR MakeSampleTextureStorage()
{
    TextureStorageIR texture{};
    texture.width = 4U;
    texture.height = 2U;
    texture.sample_encoding = TextureSampleEncoding::Indexed8;

    TextureStoragePlaneIR plane0{};
    plane0.width = 4U;
    plane0.height = 2U;
    plane0.element_encoding = TextureTransferElementEncoding::Packed8;
    plane0.bytes = {
        std::byte{0x00U}, std::byte{0x01U}, std::byte{0x02U}, std::byte{0x03U},
        std::byte{0x10U}, std::byte{0x20U}, std::byte{0xFEU}, std::byte{0xFFU},
    };

    TextureStoragePlaneIR plane1{};
    plane1.width = 2U;
    plane1.height = 1U;
    plane1.element_encoding = TextureTransferElementEncoding::Packed4;
    plane1.bytes = {std::byte{0x12U}};

    TexturePaletteStorageIR palette{};
    palette.width = 2U;
    palette.height = 1U;
    palette.entries = {
        std::array<std::byte, 4>{std::byte{0x11U}, std::byte{0x22U}, std::byte{0x33U}, std::byte{0x44U}},
        std::array<std::byte, 4>{std::byte{0xAAU}, std::byte{0xBBU}, std::byte{0xCCU}, std::byte{0xDDU}},
    };

    TextureStorageBlockIR block0{};
    block0.planes = {plane0, plane1};
    block0.palette = palette;

    TextureStoragePlaneIR plane2{};
    plane2.width = 1U;
    plane2.height = 1U;
    plane2.element_encoding = TextureTransferElementEncoding::Packed32;
    plane2.bytes = {std::byte{0xDEU}, std::byte{0xADU}, std::byte{0xBEU}, std::byte{0xEFU}};

    TextureStorageBlockIR block1{};
    block1.planes = {plane2};
    block1.palette = std::nullopt;

    texture.blocks = {block0, block1};
    return texture;
}

[[nodiscard]] MonoPcm16IR MakeSampleMonoPcm16()
{
    MonoPcm16IR pcm{};
    pcm.sample_rate_hz = 22050U;
    pcm.samples = {
        static_cast<std::int16_t>(-32768),
        static_cast<std::int16_t>(-1024),
        static_cast<std::int16_t>(0),
        static_cast<std::int16_t>(1024),
        static_cast<std::int16_t>(32767),
    };
    pcm.source_frames = {
        AudioSourceFrameIR{.sample_offset = 0U, .source_flags = 0x00U},
        AudioSourceFrameIR{.sample_offset = 3U, .source_flags = 0x06U},
        AudioSourceFrameIR{.sample_offset = 5U, .source_flags = 0x01U},
    };
    return pcm;
}

[[nodiscard]] ModelIR MakeSampleSkinnedModel()
{
    ModelIR model{};
    model.mesh.positions = {
        Float3IR{0.0F, 0.0F, 0.0F},
        Float3IR{1.0F, 0.0F, 0.0F},
        Float3IR{0.0F, 2.0F, 0.5F},
    };
    model.mesh.triangle_indices = {0U, 1U, 2U};

    SkeletonIR skeleton{};
    JointIR root_joint{};
    root_joint.name = "root_joint";
    root_joint.parent_index = std::nullopt;
    root_joint.local_bind_transform = kIdentityMatrix4x4IR;

    JointIR child_joint{};
    child_joint.name = "arm_joint";
    child_joint.parent_index = 0U;
    child_joint.local_bind_transform.row_major = {
        1.0F, 0.0F, 0.0F, 0.5F,
        0.0F, 1.0F, 0.0F, 1.25F,
        0.0F, 0.0F, 1.0F, -0.75F,
        0.0F, 0.0F, 0.0F, 1.0F,
    };
    skeleton.joints = {root_joint, child_joint};
    model.skeleton = skeleton;

    model.skin_influences = std::vector<SkinInfluenceIR>{
        SkinInfluenceIR{
            .joint_indices = {0U, 0U, 0U, 0U},
            .weights = {1.0F, 0.0F, 0.0F, 0.0F},
            .used_influences = 1U,
        },
        SkinInfluenceIR{
            .joint_indices = {0U, 1U, 0U, 0U},
            .weights = {0.25F, 0.75F, 0.0F, 0.0F},
            .used_influences = 2U,
        },
        SkinInfluenceIR{
            .joint_indices = {0U, 0U, 0U, 0U},
            .weights = {0.0F, 0.0F, 0.0F, 0.0F},
            .used_influences = 0U,
        },
    };
    return model;
}

[[nodiscard]] CookedAssetPackage MakeFullScenePackage()
{
    CookedAssetPackage pkg{};
    // Intentionally out of canonical (kind, key) order to exercise sorting.
    pkg.chunks = {
        CookedAssetChunk{.key = "models/hero_rig", .payload = MakeSampleSkinnedModel()},
        CookedAssetChunk{.key = "audio/ui_confirm", .payload = MakeSampleMonoPcm16()},
        CookedAssetChunk{.key = "textures/panel_atlas", .payload = MakeSampleTextureStorage()},
        CookedAssetChunk{.key = "materials/default_set", .payload = MakeSampleMaterialCatalog()},
        CookedAssetChunk{.key = "world/cell_01", .payload = MakeSampleSpatialMesh()},
        CookedAssetChunk{.key = "models/static_prop", .payload = ModelIR{
            .mesh = RenderMeshIR{
                .positions = {
                    Float3IR{-1.0F, -1.0F, 0.0F},
                    Float3IR{1.0F, -1.0F, 0.0F},
                    Float3IR{0.0F, 1.0F, 0.0F},
                },
                .triangle_indices = {0U, 1U, 2U},
            },
            .skeleton = std::nullopt,
            .skin_influences = std::nullopt,
        }},
        CookedAssetChunk{.key = "world/cell_00", .payload = SpatialMeshIR{}},
    };
    return pkg;
}

class TempDirGuard final
{
public:
    TempDirGuard()
    {
        const auto stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        path_ = std::filesystem::temp_directory_path() /
                ("omega_cooked_container_test_" + std::to_string(stamp));
        std::error_code ec;
        std::filesystem::create_directories(path_, ec);
    }

    ~TempDirGuard()
    {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept
    {
        return path_;
    }

private:
    std::filesystem::path path_;
};

void TestSha256NistVectors()
{
    {
        const auto digest = ComputeCookedSha256({});
        Expect(
            HexEncode(digest) ==
                "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
            "SHA-256 empty string NIST vector");
    }
    {
        const auto input = BytesFromString("abc");
        const auto digest = ComputeCookedSha256(input);
        Expect(
            HexEncode(digest) ==
                "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            "SHA-256 'abc' NIST vector");
    }
    {
        const auto input = BytesFromString(
            "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq");
        const auto digest = ComputeCookedSha256(input);
        Expect(
            HexEncode(digest) ==
                "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
            "SHA-256 448-bit NIST vector");
    }
    {
        const auto input = BytesFromString(
            "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
            "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu");
        const auto digest = ComputeCookedSha256(input);
        Expect(
            HexEncode(digest) ==
                "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1",
            "SHA-256 896-bit multi-block NIST vector");
    }
}

void TestEmptyPackageRoundTrip()
{
    const CookedAssetPackage empty{};
    const auto serialized = SerializeCookedPackage(empty);
    Expect(serialized.has_value(), "empty package serializes");
    if (!serialized)
        return;

    Expect(
        serialized->size() == kCookedContainerHeaderBytes,
        "empty package is exact 56-byte OOCOOK01 header");
    Expect(
        std::equal(
            kCookedContainerMagic.begin(),
            kCookedContainerMagic.end(),
            serialized->begin()),
        "empty package starts with OOCOOK01 magic");

    const auto round_trip = DeserializeCookedPackage(*serialized);
    Expect(round_trip.has_value(), "empty package deserializes");
    if (round_trip)
    {
        Expect(*round_trip == empty, "empty package round-trips identically");
    }
}

void TestAllFiveIRsAndDeterminism()
{
    const CookedAssetPackage scene_a = MakeFullScenePackage();
    const auto bytes_a1 = SerializeCookedPackage(scene_a);
    const auto bytes_a2 = SerializeCookedPackage(scene_a);
    Expect(bytes_a1.has_value() && bytes_a2.has_value(), "full multi-chunk scene serializes");
    if (!bytes_a1 || !bytes_a2)
        return;

    Expect(*bytes_a1 == *bytes_a2, "repeated serialization is bit-for-bit identical");

    // Reverse input chunk order and verify canonical sorting yields bit-exact output.
    CookedAssetPackage scene_reversed = scene_a;
    std::reverse(scene_reversed.chunks.begin(), scene_reversed.chunks.end());
    const auto bytes_rev = SerializeCookedPackage(scene_reversed);
    Expect(bytes_rev.has_value(), "reversed multi-chunk scene serializes");
    if (bytes_rev)
    {
        Expect(
            *bytes_a1 == *bytes_rev,
            "serialization is invariant to input chunk ordering");
    }

    // Deserialize and verify canonical sorted order and exact IR equality for all 5 IRs.
    const auto decoded = DeserializeCookedPackage(*bytes_a1);
    Expect(decoded.has_value(), "full multi-chunk scene deserializes");
    if (!decoded)
        return;

    CookedAssetPackage expected_sorted = scene_a;
    std::sort(
        expected_sorted.chunks.begin(),
        expected_sorted.chunks.end(),
        [](const CookedAssetChunk& lhs, const CookedAssetChunk& rhs)
        {
            const auto lhs_kind = static_cast<std::uint8_t>(CookedChunkKindOf(lhs.payload));
            const auto rhs_kind = static_cast<std::uint8_t>(CookedChunkKindOf(rhs.payload));
            if (lhs_kind != rhs_kind)
                return lhs_kind < rhs_kind;
            return lhs.key < rhs.key;
        });

    Expect(*decoded == expected_sorted, "deserialized multi-chunk package equals sorted input");
    Expect(decoded->chunks.size() == 7U, "all 7 chunks survived round-trip");

    // Same key under different chunk kinds must be permitted and preserved.
    CookedAssetPackage same_key_diff_kinds{};
    same_key_diff_kinds.chunks = {
        CookedAssetChunk{.key = "shared/asset_01", .payload = MakeSampleSpatialMesh()},
        CookedAssetChunk{.key = "shared/asset_01", .payload = MakeSampleMaterialCatalog()},
        CookedAssetChunk{.key = "shared/asset_01", .payload = MakeSampleTextureStorage()},
        CookedAssetChunk{.key = "shared/asset_01", .payload = MakeSampleMonoPcm16()},
        CookedAssetChunk{.key = "shared/asset_01", .payload = MakeSampleSkinnedModel()},
    };
    const auto multi_kind_bytes = SerializeCookedPackage(same_key_diff_kinds);
    Expect(multi_kind_bytes.has_value(), "same key across distinct chunk kinds serializes");
    if (multi_kind_bytes)
    {
        const auto multi_kind_decoded = DeserializeCookedPackage(*multi_kind_bytes);
        Expect(
            multi_kind_decoded.has_value() && *multi_kind_decoded == same_key_diff_kinds,
            "same key across distinct chunk kinds round-trips cleanly");
    }

    // Negative zero canonicalization produces bit-identical output to +0.0F.
    CookedAssetPackage neg_zero_pkg{};
    SpatialMeshIR neg_mesh{};
    neg_mesh.vertices = {Float3IR{-0.0F, 1.5F, -0.0F}};
    neg_zero_pkg.chunks = {CookedAssetChunk{.key = "zero/test", .payload = neg_mesh}};

    CookedAssetPackage pos_zero_pkg{};
    SpatialMeshIR pos_mesh{};
    pos_mesh.vertices = {Float3IR{0.0F, 1.5F, 0.0F}};
    pos_zero_pkg.chunks = {CookedAssetChunk{.key = "zero/test", .payload = pos_mesh}};

    const auto neg_bytes = SerializeCookedPackage(neg_zero_pkg);
    const auto pos_bytes = SerializeCookedPackage(pos_zero_pkg);
    Expect(
        neg_bytes.has_value() && pos_bytes.has_value() && *neg_bytes == *pos_bytes,
        "-0.0F canonicalizes to +0.0F for deterministic wire encoding");
}

void TestCorruptionAndHeaderRejections()
{
    const auto valid_bytes = SerializeCookedPackage(MakeFullScenePackage());
    Expect(valid_bytes.has_value(), "baseline valid bytes exist");
    if (!valid_bytes)
        return;

    // 1-bit flip across every header byte, every digest byte, and sampled directory/payload bytes.
    std::vector<std::size_t> probe_offsets;
    for (std::size_t i = 0U; i < std::min<std::size_t>(valid_bytes->size(), 96U); ++i)
        probe_offsets.push_back(i);
    for (std::size_t i = 96U; i < valid_bytes->size(); i += 17U)
        probe_offsets.push_back(i);
    probe_offsets.push_back(valid_bytes->size() - 1U);

    for (const std::size_t offset : probe_offsets)
    {
        std::vector<std::byte> mutated = *valid_bytes;
        mutated[offset] ^= std::byte{0x01U};
        const auto res = DeserializeCookedPackage(mutated);
        Expect(!res.has_value(), "1-bit flip must fail deserialization");
        if (!res && offset >= 24U)
        {
            Expect(
                res.error().code == CookedContainerErrorCode::IntegrityMismatch,
                "1-bit flip in digest/directory/payload reports IntegrityMismatch");
        }
    }

    // Bad magic.
    {
        auto mutated = *valid_bytes;
        mutated[0U] = std::byte{'X'};
        const auto res = DeserializeCookedPackage(mutated);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::InvalidMagic,
            "bad magic rejected with InvalidMagic");
    }

    // Unsupported version (0 and 2).
    for (const std::uint32_t bad_ver : {0U, 2U, 999U})
    {
        auto mutated = *valid_bytes;
        WriteU32LE(mutated, 8U, bad_ver);
        RecomputeHeaderDigest(mutated);
        const auto res = DeserializeCookedPackage(mutated);
        Expect(
            !res.has_value() &&
                res.error().code == CookedContainerErrorCode::UnsupportedVersion,
            "unsupported version rejected with UnsupportedVersion");
    }

    // Nonzero flags and nonzero reserved.
    {
        auto mutated = *valid_bytes;
        WriteU32LE(mutated, 12U, 1U);
        RecomputeHeaderDigest(mutated);
        const auto res = DeserializeCookedPackage(mutated);
        Expect(
            !res.has_value() &&
                res.error().code == CookedContainerErrorCode::UnsupportedFlags,
            "nonzero flags rejected with UnsupportedFlags");
    }
    {
        auto mutated = *valid_bytes;
        WriteU32LE(mutated, 20U, 1U);
        RecomputeHeaderDigest(mutated);
        const auto res = DeserializeCookedPackage(mutated);
        Expect(
            !res.has_value() &&
                res.error().code == CookedContainerErrorCode::UnsupportedFlags,
            "nonzero reserved rejected with UnsupportedFlags");
    }

    // Truncation (< 56 bytes -> TruncatedInput; mid-body with recomputed digest -> TruncatedInput).
    {
        const std::vector<std::byte> short_buf(
            valid_bytes->begin(), valid_bytes->begin() + 20);
        const auto res = DeserializeCookedPackage(short_buf);
        Expect(
            !res.has_value() &&
                res.error().code == CookedContainerErrorCode::TruncatedInput,
            "header truncation rejected with TruncatedInput");
    }
    {
        std::vector<std::byte> body_trunc(
            valid_bytes->begin(), valid_bytes->end() - 10);
        RecomputeHeaderDigest(body_trunc);
        const auto res = DeserializeCookedPackage(body_trunc);
        Expect(
            !res.has_value() &&
                (res.error().code == CookedContainerErrorCode::TruncatedInput ||
                 res.error().code == CookedContainerErrorCode::InvalidChunkRange),
            "re-hashed body truncation rejected");
    }

    // Trailing byte (without and with recomputed digest).
    {
        auto trailing = *valid_bytes;
        trailing.push_back(std::byte{0x00U});
        const auto res_raw = DeserializeCookedPackage(trailing);
        Expect(
            !res_raw.has_value() &&
                res_raw.error().code == CookedContainerErrorCode::IntegrityMismatch,
            "raw trailing byte triggers IntegrityMismatch");

        RecomputeHeaderDigest(trailing);
        const auto res_rehashed = DeserializeCookedPackage(trailing);
        Expect(
            !res_rehashed.has_value() &&
                res_rehashed.error().code == CookedContainerErrorCode::TrailingBytes,
            "re-hashed trailing byte rejected with TrailingBytes");
    }

    // Unsorted directory and duplicate key in wire stream (with recomputed SHA-256).
    {
        CookedAssetPackage two_chunks{};
        two_chunks.chunks = {
            CookedAssetChunk{.key = "a/first", .payload = SpatialMeshIR{}},
            CookedAssetChunk{.key = "b/second", .payload = SpatialMeshIR{}},
        };
        const auto raw = SerializeCookedPackage(two_chunks);
        Expect(raw.has_value(), "two-chunk baseline serializes");
        if (raw)
        {
            // Directory entry 0 starts at offset 56:
            // [56]=kind(1), [57..61)=key_len(7), [61..68)="a/first", [68..76)=offset, [76..84)=size
            // Entry 1 starts at 84:
            // [84]=kind(1), [85..89)=key_len(8), [89..97)="b/second", ...
            // Replace "a/first" with "z/first" so entry 0 > entry 1 -> UnsortedDirectory.
            auto unsorted = *raw;
            unsorted[61U] = std::byte{'z'};
            RecomputeHeaderDigest(unsorted);
            const auto res = DeserializeCookedPackage(unsorted);
            Expect(
                !res.has_value() &&
                    res.error().code == CookedContainerErrorCode::UnsortedDirectory,
                "unsorted directory rejected with UnsortedDirectory");

            // Invalid chunk kind byte -> InvalidChunkKind.
            auto bad_kind = *raw;
            bad_kind[56U] = std::byte{99U};
            RecomputeHeaderDigest(bad_kind);
            const auto res_kind = DeserializeCookedPackage(bad_kind);
            Expect(
                !res_kind.has_value() &&
                    res_kind.error().code == CookedContainerErrorCode::InvalidChunkKind,
                "unknown chunk kind byte rejected with InvalidChunkKind");

            // Invalid chunk range (non-contiguous offset) -> InvalidChunkRange.
            auto bad_range = *raw;
            WriteU64LE(bad_range, 68U, 4U);
            RecomputeHeaderDigest(bad_range);
            const auto res_range = DeserializeCookedPackage(bad_range);
            Expect(
                !res_range.has_value() &&
                    res_range.error().code == CookedContainerErrorCode::InvalidChunkRange,
                "non-contiguous chunk offset rejected with InvalidChunkRange");
        }
    }

    // Duplicate key in wire stream (same length keys made identical, recomputed SHA-256).
    {
        CookedAssetPackage dup_base{};
        dup_base.chunks = {
            CookedAssetChunk{.key = "mesh/a", .payload = SpatialMeshIR{}},
            CookedAssetChunk{.key = "mesh/b", .payload = SpatialMeshIR{}},
        };
        const auto raw = SerializeCookedPackage(dup_base);
        Expect(raw.has_value(), "equal-length key baseline serializes");
        if (raw)
        {
            // Entry 0: [56]=kind, [57..61)=6, [61..67)="mesh/a", [67..75)=off, [75..83)=sz
            // Entry 1: [83]=kind, [84..88)=6, [88..94)="mesh/b"
            auto wire_dup = *raw;
            wire_dup[93U] = std::byte{'a'};
            RecomputeHeaderDigest(wire_dup);
            const auto res = DeserializeCookedPackage(wire_dup);
            Expect(
                !res.has_value() &&
                    res.error().code == CookedContainerErrorCode::DuplicateChunkKey,
                "duplicate wire chunk key rejected with DuplicateChunkKey");
        }
    }
}

void TestValidationAndBudgetRejections()
{
    // Duplicate (kind, key) on serialize.
    {
        CookedAssetPackage pkg{};
        pkg.chunks = {
            CookedAssetChunk{.key = "dup/mesh", .payload = SpatialMeshIR{}},
            CookedAssetChunk{.key = "dup/mesh", .payload = SpatialMeshIR{}},
        };
        const auto res = SerializeCookedPackage(pkg);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::DuplicateChunkKey,
            "duplicate (kind, key) rejected on serialize");
    }

    // Invalid asset keys.
    const std::string too_long_key(kMaximumCookedAssetKeyBytes + 1U, 'a');
    const std::vector<std::string> bad_keys{
        "",
        "/leading",
        "trailing/",
        "double//slash",
        ".",
        "..",
        "a/../b",
        "a/./b",
        "back\\slash",
        "C:/drive/letter",
        "has space",
        too_long_key,
    };
    for (const std::string& bad_key : bad_keys)
    {
        CookedAssetPackage pkg{};
        pkg.chunks = {CookedAssetChunk{.key = bad_key, .payload = SpatialMeshIR{}}};
        const auto res = SerializeCookedPackage(pkg);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::InvalidAssetKey,
            "invalid asset key rejected");
        if (!res && !bad_key.empty())
        {
            Expect(
                res.error().message.find(bad_key) == std::string_view::npos,
                "error message stays identity-free (does not echo key)");
        }
    }

    // Non-finite floats on serialize (NaN, +Inf, -Inf) and on deserialize (wire NaN).
    const float nan_val = std::numeric_limits<float>::quiet_NaN();
    const float inf_val = std::numeric_limits<float>::infinity();
    for (const float bad_float : {nan_val, inf_val, -inf_val})
    {
        SpatialMeshIR mesh{};
        mesh.vertices = {Float3IR{bad_float, 0.0F, 0.0F}};
        CookedAssetPackage pkg{};
        pkg.chunks = {CookedAssetChunk{.key = "mesh/nonfinite", .payload = mesh}};
        const auto res = SerializeCookedPackage(pkg);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::NonFiniteValue,
            "non-finite SpatialMeshIR vertex rejected on serialize");

        ModelIR model = MakeSampleSkinnedModel();
        model.skeleton->joints[0U].local_bind_transform.row_major[3U] = bad_float;
        CookedAssetPackage mpkg{};
        mpkg.chunks = {CookedAssetChunk{.key = "model/nonfinite", .payload = model}};
        const auto mres = SerializeCookedPackage(mpkg);
        Expect(
            !mres.has_value() && mres.error().code == CookedContainerErrorCode::NonFiniteValue,
            "non-finite ModelIR matrix rejected on serialize");
    }

    // Wire-injected NaN with recomputed SHA-256 -> NonFiniteValue on deserialize.
    {
        SpatialMeshIR mesh{};
        mesh.vertices = {Float3IR{1.0F, 2.0F, 3.0F}};
        CookedAssetPackage pkg{};
        pkg.chunks = {CookedAssetChunk{.key = "mesh/one", .payload = mesh}};
        const auto raw = SerializeCookedPackage(pkg);
        Expect(raw.has_value(), "single-vertex mesh serializes");
        if (raw)
        {
            // Locate bit pattern of 1.0F (0x3F800000 LE) inside payload and replace with qNaN.
            auto mutated = *raw;
            const std::uint32_t one_bits = std::bit_cast<std::uint32_t>(1.0F);
            const std::uint32_t nan_bits = std::bit_cast<std::uint32_t>(nan_val);
            bool patched = false;
            for (std::size_t i = kCookedContainerHeaderBytes; i + 4U <= mutated.size(); ++i)
            {
                const std::uint32_t word =
                    static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(mutated[i])) |
                    (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(mutated[i + 1U])) << 8U) |
                    (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(mutated[i + 2U])) << 16U) |
                    (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(mutated[i + 3U])) << 24U);
                if (word == one_bits)
                {
                    WriteU32LE(mutated, i, nan_bits);
                    patched = true;
                    break;
                }
            }
            Expect(patched, "found 1.0F wire payload slot to patch with NaN");
            RecomputeHeaderDigest(mutated);
            const auto res = DeserializeCookedPackage(mutated);
            Expect(
                !res.has_value() && res.error().code == CookedContainerErrorCode::NonFiniteValue,
                "wire-injected NaN rejected with NonFiniteValue on deserialize");
        }
    }

    // Semantic IR invariant rejections.
    {
        SpatialMeshIR bad_tri{};
        bad_tri.vertices = {Float3IR{0.0F, 0.0F, 0.0F}};
        bad_tri.triangles = {SpatialTriangleIR{.vertex_indices = {0U, 1U, 0U}}};
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/tri", .payload = bad_tri}}});
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
            "out-of-range SpatialMeshIR triangle vertex rejected");
    }
    {
        MaterialCatalogIR bad_mat{};
        bad_mat.names = {"a"};
        bad_mat.materials = {
            MaterialCatalogEntryIR{.name_indices = {0U, 99U, 0U}, .name_count = 1U},
        };
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/mat", .payload = bad_mat}}});
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
            "non-zero unused MaterialCatalogEntryIR slot rejected");
    }
    {
        MonoPcm16IR bad_pcm{};
        bad_pcm.sample_rate_hz = 22050U;
        bad_pcm.samples = {1, 2};
        bad_pcm.source_frames = {AudioSourceFrameIR{.sample_offset = 3U, .source_flags = 0U}};
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/pcm", .payload = bad_pcm}}});
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
            "out-of-range AudioSourceFrameIR sample_offset rejected");
    }
    {
        ModelIR bad_model = MakeSampleSkinnedModel();
        bad_model.skeleton->joints[0U].parent_index = 0U; // self-cycle
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/skel", .payload = bad_model}}});
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
            "cyclic SkeletonIR parent_index rejected");
    }
    {
        ModelIR bad_skin = MakeSampleSkinnedModel();
        bad_skin.skin_influences->pop_back(); // size mismatch vs positions
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/skin", .payload = bad_skin}}});
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
            "mismatched skin_influences cardinality rejected");
    }
    {
        ModelIR bad_pad = MakeSampleSkinnedModel();
        (*bad_pad.skin_influences)[0U].weights[3U] = 0.5F; // unused slot nonzero
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/pad", .payload = bad_pad}}});
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
            "non-canonical unused SkinInfluenceIR padding rejected");
    }

    // Tighten-only limits rejections.
    {
        CookedContainerLimits wide{};
        wide.maximum_chunks += 1U;
        const auto res = SerializeCookedPackage(CookedAssetPackage{}, wide);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::InvalidLimits,
            "widened maximum_chunks rejected with InvalidLimits");
    }
    {
        CookedContainerLimits zero_chunks{};
        zero_chunks.maximum_chunks = 0U;
        const auto res = SerializeCookedPackage(CookedAssetPackage{}, zero_chunks);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::InvalidLimits,
            "zero maximum_chunks rejected with InvalidLimits");
    }
    {
        CookedContainerLimits tiny_pkg{};
        tiny_pkg.maximum_package_bytes = kCookedContainerHeaderBytes - 1U;
        const auto res = SerializeCookedPackage(CookedAssetPackage{}, tiny_pkg);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::InvalidLimits,
            "maximum_package_bytes below header rejected with InvalidLimits");
    }

    // Budget exceeded on serialize and deserialize.
    {
        const auto scene = MakeFullScenePackage();
        const auto full_bytes = SerializeCookedPackage(scene);
        Expect(full_bytes.has_value(), "full scene serializes under default limits");
        if (full_bytes)
        {
            CookedContainerLimits tight_chunks{};
            tight_chunks.maximum_chunks = 2U;
            const auto ser_res = SerializeCookedPackage(scene, tight_chunks);
            Expect(
                !ser_res.has_value() && ser_res.error().code == CookedContainerErrorCode::BudgetExceeded,
                "exceeded maximum_chunks fails serialize with BudgetExceeded");
            const auto de_res = DeserializeCookedPackage(*full_bytes, tight_chunks);
            Expect(
                !de_res.has_value() && de_res.error().code == CookedContainerErrorCode::BudgetExceeded,
                "exceeded maximum_chunks fails deserialize with BudgetExceeded");

            CookedContainerLimits tight_bytes{};
            tight_bytes.maximum_package_bytes = kCookedContainerHeaderBytes + 8U;
            tight_bytes.maximum_payload_bytes = tight_bytes.maximum_package_bytes;
            const auto ser_bytes = SerializeCookedPackage(scene, tight_bytes);
            Expect(
                !ser_bytes.has_value() && ser_bytes.error().code == CookedContainerErrorCode::BudgetExceeded,
                "exceeded maximum_package_bytes fails serialize with BudgetExceeded");
            const auto de_bytes = DeserializeCookedPackage(*full_bytes, tight_bytes);
            Expect(
                !de_bytes.has_value() && de_bytes.error().code == CookedContainerErrorCode::BudgetExceeded,
                "exceeded maximum_package_bytes fails deserialize with BudgetExceeded");
        }
    }
}

void TestAtomicFileHelpers()
{
    TempDirGuard temp_dir;
    Expect(std::filesystem::exists(temp_dir.path()), "temp directory created");

    const std::filesystem::path pkg_path = temp_dir.path() / "scene_pack.oocook";
    const CookedAssetPackage scene = MakeFullScenePackage();

    const auto write_res = WriteCookedPackageAtomic(pkg_path, scene);
    Expect(write_res.has_value(), "WriteCookedPackageAtomic succeeds on new file");

    const auto read_res = ReadCookedPackageFile(pkg_path);
    Expect(read_res.has_value(), "ReadCookedPackageFile succeeds");

    const auto expected_bytes = SerializeCookedPackage(scene);
    Expect(expected_bytes.has_value(), "SerializeCookedPackage matches file bytes");
    if (expected_bytes && read_res)
    {
        const auto expected_pkg = DeserializeCookedPackage(*expected_bytes);
        Expect(
            expected_pkg.has_value() && *read_res == *expected_pkg,
            "atomic file write + read round-trips full multi-chunk scene");
    }

    // Atomic overwrite with a second distinct package leaves no temp residue.
    CookedAssetPackage replacement{};
    replacement.chunks = {
        CookedAssetChunk{.key = "audio/ping", .payload = MakeSampleMonoPcm16()},
    };
    const auto overwrite_res = WriteCookedPackageAtomic(pkg_path, replacement);
    Expect(overwrite_res.has_value(), "WriteCookedPackageAtomic overwrites existing file");
    const auto read_replacement = ReadCookedPackageFile(pkg_path);
    Expect(
        read_replacement.has_value() && *read_replacement == replacement,
        "overwritten package reads back cleanly");

    std::size_t file_count = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(temp_dir.path()))
    {
        (void)entry;
        ++file_count;
    }
    Expect(file_count == 1U, "no temporary sibling files remain after atomic write");

    // Reject tightened byte ceiling before reading file.
    CookedContainerLimits tight{};
    tight.maximum_package_bytes = kCookedContainerHeaderBytes;
    tight.maximum_payload_bytes = kCookedContainerHeaderBytes;
    const auto over_budget = ReadCookedPackageFile(pkg_path, tight);
    Expect(
        !over_budget.has_value() &&
            over_budget.error().code == CookedContainerErrorCode::BudgetExceeded,
        "ReadCookedPackageFile rejects file exceeding maximum_package_bytes");

    // Reject empty path, directory path, and missing file.
    const auto empty_read = ReadCookedPackageFile({});
    Expect(
        !empty_read.has_value() && empty_read.error().code == CookedContainerErrorCode::UnsafePath,
        "ReadCookedPackageFile rejects empty path");

    const auto dir_read = ReadCookedPackageFile(temp_dir.path());
    Expect(
        !dir_read.has_value() && dir_read.error().code == CookedContainerErrorCode::UnsafePath,
        "ReadCookedPackageFile rejects directory path");

    const auto missing_read = ReadCookedPackageFile(temp_dir.path() / "does_not_exist.oocook");
    Expect(
        !missing_read.has_value() &&
            missing_read.error().code == CookedContainerErrorCode::UnsafePath,
        "ReadCookedPackageFile rejects missing file");

    const auto dir_write = WriteCookedPackageAtomic(temp_dir.path(), replacement);
    Expect(
        !dir_write.has_value() && dir_write.error().code == CookedContainerErrorCode::UnsafePath,
        "WriteCookedPackageAtomic rejects directory target");

    // Failed write (invalid package) must leave existing target file untouched.
    CookedAssetPackage invalid_pkg{};
    invalid_pkg.chunks = {
        CookedAssetChunk{.key = "../escape", .payload = SpatialMeshIR{}},
    };
    const auto failed_write = WriteCookedPackageAtomic(pkg_path, invalid_pkg);
    Expect(
        !failed_write.has_value() &&
            failed_write.error().code == CookedContainerErrorCode::InvalidAssetKey,
        "WriteCookedPackageAtomic rejects invalid package");
    const auto preserved = ReadCookedPackageFile(pkg_path);
    Expect(
        preserved.has_value() && *preserved == replacement,
        "failed WriteCookedPackageAtomic preserves prior target file intact");

    // Truncated file on disk rejected cleanly.
    const std::filesystem::path trunc_path = temp_dir.path() / "truncated.oocook";
    {
        std::ofstream out(trunc_path, std::ios::binary | std::ios::trunc);
        const char stub[] = "OOCOOK01";
        out.write(stub, 8);
    }
    const auto trunc_read = ReadCookedPackageFile(trunc_path);
    Expect(
        !trunc_read.has_value() &&
            trunc_read.error().code == CookedContainerErrorCode::TruncatedInput,
        "ReadCookedPackageFile rejects truncated file with TruncatedInput");
}

void AppendU32LE(std::vector<std::byte>& out, const std::uint32_t value)
{
    out.push_back(static_cast<std::byte>(value & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 16U) & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 24U) & 0xFFU));
}

void AppendU64LE(std::vector<std::byte>& out, const std::uint64_t value)
{
    for (std::size_t i = 0U; i < 8U; ++i)
        out.push_back(static_cast<std::byte>((value >> (i * 8U)) & 0xFFU));
}

[[nodiscard]] std::vector<std::byte> BuildSingleChunkWireContainer(
    const CookedChunkKind kind,
    const std::string_view key,
    const std::span<const std::byte> payload)
{
    std::vector<std::byte> bytes;
    bytes.reserve(kCookedContainerHeaderBytes + 21U + key.size() + payload.size());
    bytes.insert(bytes.end(), kCookedContainerMagic.begin(), kCookedContainerMagic.end());
    AppendU32LE(bytes, kCookedContainerFormatVersion);
    AppendU32LE(bytes, 0U); // flags
    AppendU32LE(bytes, 1U); // chunk_count
    AppendU32LE(bytes, 0U); // reserved
    bytes.resize(kCookedContainerHeaderBytes, std::byte{0U});

    // Directory entry 0
    bytes.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(kind)));
    AppendU32LE(bytes, static_cast<std::uint32_t>(key.size()));
    for (const char ch : key)
        bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
    AppendU64LE(bytes, 0ULL); // payload_offset
    AppendU64LE(bytes, static_cast<std::uint64_t>(payload.size()));

    bytes.insert(bytes.end(), payload.begin(), payload.end());
    RecomputeHeaderDigest(bytes);
    return bytes;
}

void TestPreValidationReserveDosRejection()
{
    const CookedContainerLimits defaults{};
    const std::uint32_t max_elems = defaults.maximum_elements_per_vector;

    // 1. Header declares maximum_chunks = 4096 in a 56-byte valid-SHA256 container.
    {
        std::vector<std::byte> wire;
        wire.insert(wire.end(), kCookedContainerMagic.begin(), kCookedContainerMagic.end());
        AppendU32LE(wire, kCookedContainerFormatVersion);
        AppendU32LE(wire, 0U);
        AppendU32LE(wire, defaults.maximum_chunks);
        AppendU32LE(wire, 0U);
        wire.resize(kCookedContainerHeaderBytes, std::byte{0U});
        RecomputeHeaderDigest(wire);

        const auto res = DeserializeCookedPackage(wire);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
            "inflated chunk_count in 56-byte container rejected with TruncatedInput");
    }

    // 2. SpatialMeshIR tiny payload declaring node_count = 4,194,304 (436+ MiB reserve DoS).
    {
        std::vector<std::byte> payload;
        AppendU32LE(payload, 0U);        // vertex_count = 0
        AppendU32LE(payload, 0U);        // triangle_count = 0
        AppendU32LE(payload, 0U);        // leaf_ref_count = 0
        AppendU32LE(payload, max_elems); // node_count = 4,194,304
        const auto wire = BuildSingleChunkWireContainer(
            CookedChunkKind::SpatialMesh, "dos/spatial_nodes", payload);
        const auto res = DeserializeCookedPackage(wire);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
            "inflated SpatialMeshIR node_count rejected before reserve with TruncatedInput");
    }

    // 3. TextureStorageIR tiny payload declaring block_count = 4,194,304.
    {
        std::vector<std::byte> payload;
        AppendU32LE(payload, 1U); // width
        AppendU32LE(payload, 1U); // height
        payload.push_back(static_cast<std::byte>(TextureSampleEncoding::Indexed8));
        AppendU32LE(payload, max_elems); // block_count = 4,194,304
        const auto wire = BuildSingleChunkWireContainer(
            CookedChunkKind::TextureStorage, "dos/tex_blocks", payload);
        const auto res = DeserializeCookedPackage(wire);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
            "inflated TextureStorageIR block_count rejected before reserve with TruncatedInput");
    }

    // 4. MaterialCatalogIR tiny payload declaring name_count = 4,194,304.
    {
        std::vector<std::byte> payload;
        AppendU32LE(payload, max_elems); // name_count
        const auto wire = BuildSingleChunkWireContainer(
            CookedChunkKind::MaterialCatalog, "dos/mat_names", payload);
        const auto res = DeserializeCookedPackage(wire);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
            "inflated MaterialCatalogIR name_count rejected before reserve with TruncatedInput");
    }

    // 5. MonoPcm16IR tiny payload declaring sample_count = 4,194,304.
    {
        std::vector<std::byte> payload;
        AppendU32LE(payload, 22050U);    // sample_rate_hz
        AppendU32LE(payload, max_elems); // sample_count
        const auto wire = BuildSingleChunkWireContainer(
            CookedChunkKind::MonoPcm16, "dos/pcm_samples", payload);
        const auto res = DeserializeCookedPackage(wire);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
            "inflated MonoPcm16IR sample_count rejected before reserve with TruncatedInput");
    }

    // 6. ModelIR tiny payload declaring position_count = 4,194,304.
    {
        std::vector<std::byte> payload;
        AppendU32LE(payload, max_elems); // position_count
        const auto wire = BuildSingleChunkWireContainer(
            CookedChunkKind::Model, "dos/model_positions", payload);
        const auto res = DeserializeCookedPackage(wire);
        Expect(
            !res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
            "inflated ModelIR position_count rejected before reserve with TruncatedInput");
    }
}

void TestModelIrInvariantParity()
{
    // Confirm valid round-tripped ModelIR passes ValidateModelIR directly.
    {
        const ModelIR valid_model = MakeSampleSkinnedModel();
        const auto bytes = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "model/valid", .payload = valid_model}}});
        Expect(bytes.has_value(), "valid skinned ModelIR serializes");
        if (bytes)
        {
            const auto decoded = DeserializeCookedPackage(*bytes);
            Expect(decoded.has_value() && decoded->chunks.size() == 1U, "valid skinned ModelIR deserializes");
            if (decoded && decoded->chunks.size() == 1U)
            {
                const auto* decoded_model = std::get_if<ModelIR>(&decoded->chunks[0U].payload);
                Expect(decoded_model != nullptr, "decoded chunk holds ModelIR");
                if (decoded_model != nullptr)
                {
                    const auto validated = ValidateModelIR(*decoded_model);
                    Expect(validated.has_value(), "deserialized ModelIR passes ValidateModelIR");
                }
            }
        }
    }

    // 1. Serialize & deserialize rejection: skin_influences present without skeleton.
    {
        ModelIR skin_no_skel = MakeSampleSkinnedModel();
        skin_no_skel.skeleton = std::nullopt;
        const auto ser_res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/skin_no_skel", .payload = skin_no_skel}}});
        Expect(
            !ser_res.has_value() && ser_res.error().code == CookedContainerErrorCode::InvalidSemanticData,
            "EncodeModel rejects skin_influences without skeleton");

        // Wire payload: 1 vertex, 0 indices, has_skeleton = 0, has_skin = 1, 1 influence (0 used).
        std::vector<std::byte> payload;
        AppendU32LE(payload, 1U); // position_count
        AppendU32LE(payload, 0U);
        AppendU32LE(payload, 0U);
        AppendU32LE(payload, 0U);
        AppendU32LE(payload, 0U); // index_count
        payload.push_back(std::byte{0U}); // has_skeleton = 0
        payload.push_back(std::byte{1U}); // has_skin = 1
        AppendU32LE(payload, 1U); // influence_count
        payload.push_back(std::byte{0U}); // used_influences = 0
        for (std::size_t s = 0U; s < kMaximumSkinInfluencesPerVertex; ++s)
        {
            AppendU32LE(payload, 0U);
            AppendU32LE(payload, 0U);
        }
        const auto wire = BuildSingleChunkWireContainer(
            CookedChunkKind::Model, "wire/skin_no_skel", payload);
        const auto de_res = DeserializeCookedPackage(wire);
        Expect(
            !de_res.has_value() && de_res.error().code == CookedContainerErrorCode::InvalidSemanticData,
            "DecodeModel rejects wire skin_influences without skeleton");
    }

    // 2. Serialize & deserialize rejection: negative active skin weight.
    {
        ModelIR neg_weight = MakeSampleSkinnedModel();
        (*neg_weight.skin_influences)[0U].weights[0U] = -0.25F;
        const auto ser_res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/neg_weight", .payload = neg_weight}}});
        Expect(
            !ser_res.has_value() && ser_res.error().code == CookedContainerErrorCode::InvalidSemanticData,
            "EncodeModel rejects negative active skin weight");

        // Build valid baseline and patch active weight 1.0F -> -0.25F in skin section.
        ModelIR base_model{};
        base_model.mesh.positions = {Float3IR{0.0F, 0.0F, 0.0F}};
        SkeletonIR skel{};
        skel.joints = {JointIR{.name = "root", .parent_index = std::nullopt, .local_bind_transform = kIdentityMatrix4x4IR}};
        base_model.skeleton = skel;
        base_model.skin_influences = std::vector<SkinInfluenceIR>{
            SkinInfluenceIR{
                .joint_indices = {0U, 0U, 0U, 0U},
                .weights = {0.75F, 0.0F, 0.0F, 0.0F},
                .used_influences = 1U,
            },
        };
        const auto valid_wire = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "wire/neg_weight", .payload = base_model}}});
        Expect(valid_wire.has_value(), "single-vertex skinned model serializes");
        if (valid_wire)
        {
            auto mutated = *valid_wire;
            const std::uint32_t target_bits = std::bit_cast<std::uint32_t>(0.75F);
            const std::uint32_t neg_bits = std::bit_cast<std::uint32_t>(-0.25F);
            bool patched = false;
            for (std::size_t i = kCookedContainerHeaderBytes; i + 4U <= mutated.size(); ++i)
            {
                const std::uint32_t word =
                    static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(mutated[i])) |
                    (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(mutated[i + 1U])) << 8U) |
                    (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(mutated[i + 2U])) << 16U) |
                    (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(mutated[i + 3U])) << 24U);
                if (word == target_bits)
                {
                    WriteU32LE(mutated, i, neg_bits);
                    patched = true;
                    break;
                }
            }
            Expect(patched, "located active 0.75F weight slot in wire stream");
            RecomputeHeaderDigest(mutated);
            const auto de_res = DeserializeCookedPackage(mutated);
            Expect(
                !de_res.has_value() && de_res.error().code == CookedContainerErrorCode::InvalidSemanticData,
                "DecodeModel rejects wire negative active skin weight");
        }
    }

    // 3. Serialize & deserialize rejection: -0.0F in unused skin weight slot.
    {
        ModelIR neg_zero_unused = MakeSampleSkinnedModel();
        (*neg_zero_unused.skin_influences)[0U].weights[3U] = -0.0F;
        const auto ser_res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/neg_zero_unused", .payload = neg_zero_unused}}});
        Expect(
            !ser_res.has_value() && ser_res.error().code == CookedContainerErrorCode::InvalidSemanticData,
            "EncodeModel rejects -0.0F in unused skin weight slot");

        // Build valid 1-vertex skinned model and patch the final 4 bytes (unused slot 3 weight) to -0.0F.
        ModelIR base_model{};
        base_model.mesh.positions = {Float3IR{0.0F, 0.0F, 0.0F}};
        SkeletonIR skel{};
        skel.joints = {JointIR{.name = "root", .parent_index = std::nullopt, .local_bind_transform = kIdentityMatrix4x4IR}};
        base_model.skeleton = skel;
        base_model.skin_influences = std::vector<SkinInfluenceIR>{
            SkinInfluenceIR{
                .joint_indices = {0U, 0U, 0U, 0U},
                .weights = {1.0F, 0.0F, 0.0F, 0.0F},
                .used_influences = 1U,
            },
        };
        const auto valid_wire = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "wire/neg_zero_unused", .payload = base_model}}});
        Expect(valid_wire.has_value(), "single-vertex skinned model serializes for -0.0F wire test");
        if (valid_wire)
        {
            auto mutated = *valid_wire;
            const std::uint32_t neg_zero_bits = std::bit_cast<std::uint32_t>(-0.0F);
            WriteU32LE(mutated, mutated.size() - 4U, neg_zero_bits);
            RecomputeHeaderDigest(mutated);
            const auto de_res = DeserializeCookedPackage(mutated);
            Expect(
                !de_res.has_value() && de_res.error().code == CookedContainerErrorCode::InvalidSemanticData,
                "DecodeModel rejects wire -0.0F in unused skin weight slot");
        }
    }
}

[[nodiscard]] CookedAnimationClipIR MakeSampleAnimationClip(
    const std::string_view name = "humanoid_walk", const float duration = 1.25F)
{
    CookedAnimationClipIR clip{};
    clip.clip_name = std::string(name);
    clip.duration_seconds = duration;
    clip.looping = true;
    clip.joint_count = 4U;

    const float half_sqrt2 = 0.70710678F;
    CookedAnimationTrackIR root_track{};
    root_track.joint_index = 0U;
    root_track.keyframes = {
        CookedAnimationKeyframeIR{
            .time_seconds = 0.0F,
            .translation = {0.0F, 0.0F, 0.0F},
            .rotation_xyzw = {0.0F, 0.0F, 0.0F, 1.0F},
            .scale = {1.0F, 1.0F, 1.0F},
        },
        CookedAnimationKeyframeIR{
            .time_seconds = 0.5F,
            .translation = {0.0F, 0.5F, 0.05F},
            .rotation_xyzw = {0.0F, 0.0F, half_sqrt2, half_sqrt2},
            .scale = {1.0F, 1.0F, 1.0F},
        },
        // Equal timestamp exercises monotonically non-decreasing allowance.
        CookedAnimationKeyframeIR{
            .time_seconds = 0.5F,
            .translation = {0.0F, 0.5F, 0.05F},
            .rotation_xyzw = {0.0F, 0.0F, half_sqrt2, half_sqrt2},
            .scale = {1.0F, 1.0F, 1.0F},
        },
        CookedAnimationKeyframeIR{
            .time_seconds = duration,
            .translation = {0.0F, 1.0F, 0.0F},
            .rotation_xyzw = {0.0F, 0.0F, 0.0F, 1.0F},
            .scale = {1.0F, 1.0F, 1.0F},
        },
    };

    CookedAnimationTrackIR limb_track{};
    limb_track.joint_index = 3U;
    limb_track.keyframes = {
        CookedAnimationKeyframeIR{
            .time_seconds = 0.0F,
            .translation = {0.25F, 0.0F, 1.0F},
            .rotation_xyzw = {0.0F, 0.0F, 0.0F, 1.0F},
            .scale = {1.0F, 1.0F, 1.0F},
        },
        CookedAnimationKeyframeIR{
            .time_seconds = duration,
            .translation = {0.25F, 0.0F, 1.0F},
            .rotation_xyzw = {half_sqrt2, 0.0F, 0.0F, half_sqrt2},
            .scale = {1.0F, 1.0F, 1.0F},
        },
    };

    clip.tracks = {std::move(root_track), std::move(limb_track)};
    return clip;
}

void TestAnimationClipChunkRoundTripAndHardening()
{
    // 1. Round-trip + bit-determinism alongside existing chunk kinds.
    {
        CookedAssetPackage pkg = MakeFullScenePackage();
        pkg.chunks.push_back(CookedAssetChunk{
            .key = "anim/humanoid_walk",
            .payload = MakeSampleAnimationClip("humanoid_walk", 1.25F),
        });
        pkg.chunks.push_back(CookedAssetChunk{
            .key = "anim/empty_pose",
            .payload = CookedAnimationClipIR{
                .clip_name = "empty_pose",
                .duration_seconds = 0.0F,
                .looping = false,
                .joint_count = 0U,
                .tracks = {},
            },
        });

        const auto bytes1 = SerializeCookedPackage(pkg);
        const auto bytes2 = SerializeCookedPackage(pkg);
        Expect(bytes1.has_value() && bytes2.has_value(), "Package with AnimationClip serializes");
        if (bytes1 && bytes2)
        {
            Expect(*bytes1 == *bytes2, "AnimationClip OOCOOK01 serialization is bit-identical");
            const auto decoded = DeserializeCookedPackage(*bytes1);
            Expect(decoded.has_value(), "Package with AnimationClip deserializes cleanly");
            if (decoded)
            {
                bool found_walk = false;
                for (const CookedAssetChunk& chunk : decoded->chunks)
                {
                    if (chunk.key == "anim/humanoid_walk")
                    {
                        const auto* clip = std::get_if<CookedAnimationClipIR>(&chunk.payload);
                        Expect(clip != nullptr && *clip == MakeSampleAnimationClip("humanoid_walk", 1.25F),
                               "Decoded CookedAnimationClipIR matches source exactly");
                        found_walk = true;
                    }
                }
                Expect(found_walk, "Found decoded AnimationClip chunk in package");
            }
        }
    }

    // 2. DoS count-bomb wire payloads rejected BEFORE reserve() with TruncatedInput.
    {
        // Inflated track_count = 256 on tiny payload.
        std::vector<std::byte> payload;
        AppendU32LE(payload, 4U); // clip_name len = 4
        payload.push_back(std::byte{'w'});
        payload.push_back(std::byte{'a'});
        payload.push_back(std::byte{'l'});
        payload.push_back(std::byte{'k'});
        AppendU32LE(payload, std::bit_cast<std::uint32_t>(1.0F)); // duration
        payload.push_back(std::byte{1U});                         // looping
        AppendU32LE(payload, 256U);                               // joint_count
        AppendU32LE(payload, 256U);                               // inflated track_count
        const auto wire = BuildSingleChunkWireContainer(
            CookedChunkKind::AnimationClip, "dos/anim_tracks", payload);
        const auto res = DeserializeCookedPackage(wire);
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
               "Inflated AnimationClip track_count rejected before reserve with TruncatedInput");
    }
    {
        // Inflated keyframe_count = 4096 on tiny payload.
        std::vector<std::byte> payload;
        AppendU32LE(payload, 4U);
        payload.push_back(std::byte{'i'});
        payload.push_back(std::byte{'d'});
        payload.push_back(std::byte{'l'});
        payload.push_back(std::byte{'e'});
        AppendU32LE(payload, std::bit_cast<std::uint32_t>(1.0F));
        payload.push_back(std::byte{0U});
        AppendU32LE(payload, 2U);    // joint_count
        AppendU32LE(payload, 1U);    // track_count
        AppendU32LE(payload, 0U);    // joint_index
        AppendU32LE(payload, 4096U); // inflated keyframe_count (4096 * 44 bytes > remaining)
        const auto wire = BuildSingleChunkWireContainer(
            CookedChunkKind::AnimationClip, "dos/anim_keyframes", payload);
        const auto res = DeserializeCookedPackage(wire);
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
               "Inflated AnimationClip keyframe_count rejected before reserve with TruncatedInput");
    }
    {
        // Truncated payload mid-keyframe.
        const auto valid = SerializeCookedPackage(CookedAssetPackage{
            .chunks = {{.key = "anim/trunc", .payload = MakeSampleAnimationClip()}}});
        Expect(valid.has_value(), "Baseline AnimationClip serializes for truncation test");
        if (valid)
        {
            // Extract payload from wire, chop 8 bytes, re-wrap with valid SHA-256.
            const std::size_t key_len = std::string_view("anim/trunc").size();
            const std::size_t payload_start = kCookedContainerHeaderBytes + 1U + 4U + key_len + 8U + 8U;
            std::vector<std::byte> truncated_payload(
                valid->begin() + static_cast<std::ptrdiff_t>(payload_start),
                valid->end() - 8);
            const auto wire = BuildSingleChunkWireContainer(
                CookedChunkKind::AnimationClip, "anim/trunc", truncated_payload);
            const auto res = DeserializeCookedPackage(wire);
            Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
                   "Truncated AnimationClip payload rejected with TruncatedInput");
        }
    }

    // 3. Semantic & NaN / zero-quaternion / out-of-order keyframe / joint-index rejections.
    {
        auto bad = MakeSampleAnimationClip();
        bad.tracks[0U].keyframes[0U].rotation_xyzw = {0.0F, 0.0F, 0.0F, 0.0F};
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/zero_q", .payload = bad}}});
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
               "EncodeAnimationClip rejects zero quaternion");
    }
    {
        auto bad = MakeSampleAnimationClip();
        bad.tracks[0U].keyframes[0U].rotation_xyzw = {1.0F, 1.0F, 0.0F, 0.0F};
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/nonunit_q", .payload = bad}}});
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
               "EncodeAnimationClip rejects non-unit quaternion");
    }
    {
        auto bad = MakeSampleAnimationClip();
        bad.tracks[0U].keyframes[0U].translation[1U] = std::numeric_limits<float>::quiet_NaN();
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/nan_t", .payload = bad}}});
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::NonFiniteValue,
               "EncodeAnimationClip rejects NaN translation");
    }
    {
        auto bad = MakeSampleAnimationClip();
        bad.tracks[0U].keyframes[2U].time_seconds = 0.25F; // < 0.5F
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/order", .payload = bad}}});
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
               "EncodeAnimationClip rejects out-of-order keyframe timestamp");
    }
    {
        auto bad = MakeSampleAnimationClip();
        bad.tracks[1U].joint_index = 4U; // >= joint_count (4)
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/joint_oob", .payload = bad}}});
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
               "EncodeAnimationClip rejects joint_index >= joint_count");
    }
    {
        auto bad = MakeSampleAnimationClip();
        bad.tracks[1U].joint_index = 0U; // duplicate track for joint 0
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "bad/dup_joint", .payload = bad}}});
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
               "EncodeAnimationClip rejects duplicate joint track");
    }
    {
        // Wire-level decode rejection: patch valid clip's quaternion w=1.0F to 0.0F (zero quat).
        CookedAnimationClipIR one_kf{};
        one_kf.clip_name = "q";
        one_kf.duration_seconds = 1.0F;
        one_kf.looping = false;
        one_kf.joint_count = 1U;
        one_kf.tracks = {CookedAnimationTrackIR{
            .joint_index = 0U,
            .keyframes = {CookedAnimationKeyframeIR{
                .time_seconds = 0.0F,
                .translation = {0.0F, 0.0F, 0.0F},
                .rotation_xyzw = {0.0F, 0.0F, 0.0F, 1.0F},
                .scale = {1.0F, 1.0F, 1.0F},
            }},
        }};
        const auto valid_wire = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "wire/zero_q", .payload = one_kf}}});
        Expect(valid_wire.has_value(), "Single-keyframe clip serializes for wire patch test");
        if (valid_wire)
        {
            auto mutated = *valid_wire;
            // Last 3 floats (12 bytes) are scale; the float immediately before scale is quat.w.
            WriteU32LE(mutated, mutated.size() - 16U, std::bit_cast<std::uint32_t>(0.0F));
            RecomputeHeaderDigest(mutated);
            const auto res = DeserializeCookedPackage(mutated);
            Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
                   "DecodeAnimationClip rejects wire zero quaternion");
        }
    }
}

[[nodiscard]] CookedSceneManifestIR MakeSampleSceneManifest()
{
    CookedSceneManifestIR manifest{};
    manifest.has_spawn = true;
    manifest.spawn = Float3IR{0.0F, -8.0F, 0.0F};
    manifest.triggers = {
        CookedSceneTriggerIR{.name = "trig/entry", .position = Float3IR{0.0F, 0.0F, 0.0F}, .radius = 2.5F},
        CookedSceneTriggerIR{.name = "trig/uplink", .position = Float3IR{12.0F, 4.0F, 3.0F}, .radius = 1.5F},
    };
    manifest.covers = {
        CookedSceneCoverIR{
            .id = "cov/low_a",
            .minimum = Float3IR{-2.0F, -1.0F, 0.0F},
            .maximum = Float3IR{2.0F, 0.0F, 1.1F},
            .height = CookedCoverHeight::Low,
        },
        CookedSceneCoverIR{
            .id = "cov/high_b",
            .minimum = Float3IR{4.0F, 1.0F, 0.0F},
            .maximum = Float3IR{5.0F, 3.0F, 2.4F},
            .height = CookedCoverHeight::High,
        },
    };
    manifest.objectives = {
        CookedSceneObjectiveIR{
            .id = "obj/entry",
            .kind = CookedObjectiveKind::Reach,
            .required = true,
            .phase = 1U,
            .prerequisite_id = "",
            .time_limit_seconds = 0.0F,
        },
        CookedSceneObjectiveIR{
            .id = "obj/hold",
            .kind = CookedObjectiveKind::Survive,
            .required = true,
            .phase = 2U,
            .prerequisite_id = "obj/entry",
            .time_limit_seconds = 20.0F,
        },
        CookedSceneObjectiveIR{
            .id = "obj/bonus",
            .kind = CookedObjectiveKind::Interact,
            .required = false,
            .phase = 2U,
            .prerequisite_id = "obj/entry",
            .time_limit_seconds = 30.0F,
        },
    };
    manifest.patrols = {
        CookedScenePatrolIR{
            .npc_id = "guard/alpha",
            .speed = 3.25F,
            .waypoints = {Float3IR{-4.0F, 2.0F, 0.0F}, Float3IR{4.0F, 2.0F, 0.0F}},
        },
    };
    manifest.waypoints = {Float3IR{0.0F, 4.0F, 0.0F}, Float3IR{8.0F, 4.0F, 3.0F}};
    return manifest;
}

void TestSceneManifestChunkRoundTripAndHardening()
{
    // 1. Round-trip + bit-determinism alongside all other chunk kinds.
    {
        CookedAssetPackage pkg = MakeFullScenePackage();
        pkg.chunks.push_back(CookedAssetChunk{
            .key = "scene/manifest",
            .payload = MakeSampleSceneManifest(),
        });
        const auto bytes1 = SerializeCookedPackage(pkg);
        const auto bytes2 = SerializeCookedPackage(pkg);
        Expect(bytes1.has_value() && bytes2.has_value(), "Package with SceneManifest serializes");
        if (bytes1 && bytes2)
        {
            Expect(*bytes1 == *bytes2, "SceneManifest OOCOOK01 serialization is bit-identical");
            const auto decoded = DeserializeCookedPackage(*bytes1);
            Expect(decoded.has_value(), "Package with SceneManifest deserializes cleanly");
            if (decoded)
            {
                bool found = false;
                for (const CookedAssetChunk& ch : decoded->chunks)
                {
                    if (ch.key == "scene/manifest")
                    {
                        const auto* m = std::get_if<CookedSceneManifestIR>(&ch.payload);
                        Expect(m != nullptr && *m == MakeSampleSceneManifest(),
                               "Decoded CookedSceneManifestIR matches source exactly");
                        found = true;
                    }
                }
                Expect(found, "Found decoded SceneManifest chunk");
            }
        }
    }

    // 2. Pre-reserve DoS count-bombs rejected with TruncatedInput.
    {
        std::vector<std::byte> payload;
        payload.push_back(std::byte{0U}); // has_spawn = 0
        AppendU32LE(payload, 256U);       // inflated trigger_count
        const auto wire = BuildSingleChunkWireContainer(
            CookedChunkKind::SceneManifest, "dos/manifest_triggers", payload);
        const auto res = DeserializeCookedPackage(wire);
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
               "Inflated SceneManifest trigger_count rejected before reserve");
    }
    {
        std::vector<std::byte> payload;
        payload.push_back(std::byte{0U}); // has_spawn = 0
        AppendU32LE(payload, 0U);         // triggers = 0
        AppendU32LE(payload, 512U);       // inflated cover_count
        const auto wire = BuildSingleChunkWireContainer(
            CookedChunkKind::SceneManifest, "dos/manifest_covers", payload);
        const auto res = DeserializeCookedPackage(wire);
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
               "Inflated SceneManifest cover_count rejected before reserve");
    }
    {
        std::vector<std::byte> payload;
        payload.push_back(std::byte{0U}); // has_spawn = 0
        AppendU32LE(payload, 0U);         // triggers = 0
        AppendU32LE(payload, 0U);         // covers = 0
        AppendU32LE(payload, 32U);        // inflated objective_count
        const auto wire = BuildSingleChunkWireContainer(
            CookedChunkKind::SceneManifest, "dos/manifest_objectives", payload);
        const auto res = DeserializeCookedPackage(wire);
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
               "Inflated SceneManifest objective_count rejected before reserve");
    }
    {
        std::vector<std::byte> payload;
        payload.push_back(std::byte{0U}); // has_spawn = 0
        AppendU32LE(payload, 0U);         // triggers = 0
        AppendU32LE(payload, 0U);         // covers = 0
        AppendU32LE(payload, 0U);         // objectives = 0
        AppendU32LE(payload, 64U);        // inflated patrol_count
        const auto wire = BuildSingleChunkWireContainer(
            CookedChunkKind::SceneManifest, "dos/manifest_patrols", payload);
        const auto res = DeserializeCookedPackage(wire);
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::TruncatedInput,
               "Inflated SceneManifest patrol_count rejected before reserve");
    }

    // 3. Semantic / DAG / NaN rejections on encode.
    {
        auto bad = MakeSampleSceneManifest();
        bad.spawn.z = std::numeric_limits<float>::quiet_NaN();
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "scene/manifest", .payload = bad}}});
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::NonFiniteValue,
               "EncodeSceneManifest rejects NaN spawn");
    }
    {
        auto bad = MakeSampleSceneManifest();
        bad.objectives = {
            CookedSceneObjectiveIR{.id = "a", .kind = CookedObjectiveKind::Reach, .required = true, .phase = 1U, .prerequisite_id = "b"},
            CookedSceneObjectiveIR{.id = "b", .kind = CookedObjectiveKind::Reach, .required = true, .phase = 1U, .prerequisite_id = "a"},
        };
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "scene/manifest", .payload = bad}}});
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
               "EncodeSceneManifest rejects cyclic objectives");
    }
    {
        auto bad = MakeSampleSceneManifest();
        bad.objectives = {
            CookedSceneObjectiveIR{.id = "opt", .kind = CookedObjectiveKind::Reach, .required = false, .phase = 1U, .prerequisite_id = ""},
            CookedSceneObjectiveIR{.id = "req", .kind = CookedObjectiveKind::Reach, .required = true, .phase = 1U, .prerequisite_id = "opt"},
        };
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "scene/manifest", .payload = bad}}});
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
               "EncodeSceneManifest rejects required objective depending on optional prerequisite");
    }
    {
        auto bad = MakeSampleSceneManifest();
        bad.covers[0U].minimum.x = 10.0F;
        const auto res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "scene/manifest", .payload = bad}}});
        Expect(!res.has_value() && res.error().code == CookedContainerErrorCode::InvalidSemanticData,
               "EncodeSceneManifest rejects inverted cover bounds");
    }
}

void TestUiLayoutChunkAndMigration()
{
    CookedUiLayoutIR ui{};
    ui.layout_name = "hud_main";
    ui.canvas_width = 640U;
    ui.canvas_height = 448U;
    ui.elements = {
        CookedUiElementIR{
            .id = "reticle",
            .label = "+",
            .x = 312.0F,
            .y = 216.0F,
            .width = 16.0F,
            .height = 16.0F,
            .flags = 0x1U,
        },
        CookedUiElementIR{
            .id = "ammo_box",
            .label = "AMMO",
            .x = 500.0F,
            .y = 390.0F,
            .width = 120.0F,
            .height = 36.0F,
            .flags = 0x3U,
        },
    };

    const CookedAssetPackage ui_pkg{
        .chunks = {{.key = "ui/hud_main", .payload = ui}},
    };
    Expect(CookedChunkKindOf(ui_pkg.chunks[0].payload) == CookedChunkKind::UiLayout,
           "CookedChunkKindOf maps CookedUiLayoutIR to UiLayout");

    const auto wire = SerializeCookedPackage(ui_pkg);
    Expect(wire.has_value(), "UiLayout package serializes cleanly");
    if (!wire)
        return;

    const auto strict_decoded = DeserializeCookedPackage(*wire);
    Expect(strict_decoded.has_value() && *strict_decoded == ui_pkg,
           "DeserializeCookedPackage round-trips UiLayout chunk cleanly");

    // Migration-aware decode of v1 package reports source_version=1, migrated=false.
    const auto v1_mig = DeserializeCookedPackageWithMigration(*wire);
    Expect(v1_mig.has_value() && v1_mig->source_version == 1U &&
               v1_mig->skipped_unknown_chunks == 0U && !v1_mig->migrated &&
               v1_mig->package == ui_pkg,
           "DeserializeCookedPackageWithMigration decodes v1 package with migrated=false");

    // Forward v2 header (with valid SHA-256): strict rejects, migration succeeds.
    {
        auto v2_wire = *wire;
        WriteU32LE(v2_wire, 8U, 2U);
        RecomputeHeaderDigest(v2_wire);
        const auto strict_v2 = DeserializeCookedPackage(v2_wire);
        Expect(!strict_v2.has_value() &&
                   strict_v2.error().code == CookedContainerErrorCode::UnsupportedVersion,
               "strict DeserializeCookedPackage continues rejecting v2");
        const auto mig_v2 = DeserializeCookedPackageWithMigration(v2_wire);
        Expect(mig_v2.has_value() && mig_v2->source_version == 2U &&
                   mig_v2->skipped_unknown_chunks == 0U && mig_v2->migrated &&
                   mig_v2->package == ui_pkg,
               "DeserializeCookedPackageWithMigration migrates valid v2 package");
    }

    // Forward v2 package containing known UiLayout (kind=8) + future chunk (kind=99).
    {
        // Build directory + payload manually from v1 wire's known payload.
        // In v1 wire: header=56 bytes; directory entry = 1(kind) + 4(len) + 11("ui/hud_main") + 8(off) + 8(sz) = 32 bytes.
        const std::size_t orig_dir_size = 1U + 4U + std::string_view("ui/hud_main").size() + 16U;
        const std::span<const std::byte> orig_payload =
            std::span<const std::byte>(*wire).subspan(kCookedContainerHeaderBytes + orig_dir_size);

        std::vector<std::byte> body;
        auto push_u8 = [&](const std::uint8_t v) { body.push_back(static_cast<std::byte>(v)); };
        auto push_u32 = [&](const std::uint32_t v) {
            for (unsigned s = 0U; s < 32U; s += 8U)
                body.push_back(static_cast<std::byte>((v >> s) & 0xFFU));
        };
        auto push_u64 = [&](const std::uint64_t v) {
            for (unsigned s = 0U; s < 64U; s += 8U)
                body.push_back(static_cast<std::byte>((v >> s) & 0xFFU));
        };
        auto push_str = [&](const std::string_view s) {
            push_u32(static_cast<std::uint32_t>(s.size()));
            for (const char ch : s)
                body.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
        };

        // Entry 0: UiLayout (kind=8)
        push_u8(static_cast<std::uint8_t>(CookedChunkKind::UiLayout));
        push_str("ui/hud_main");
        push_u64(0U);
        push_u64(orig_payload.size());
        // Entry 1: Future unknown chunk (kind=99)
        push_u8(99U);
        push_str("future/ext");
        push_u64(orig_payload.size());
        push_u64(4U);
        // Payloads
        body.insert(body.end(), orig_payload.begin(), orig_payload.end());
        push_u32(0x12345678U);

        std::vector<std::byte> v2_ext(kCookedContainerHeaderBytes, std::byte{0});
        std::copy(kCookedContainerMagic.begin(), kCookedContainerMagic.end(), v2_ext.begin());
        WriteU32LE(v2_ext, 8U, 2U);  // version 2
        WriteU32LE(v2_ext, 12U, 0U); // flags
        WriteU32LE(v2_ext, 16U, 2U); // chunk_count = 2
        WriteU32LE(v2_ext, 20U, 0U); // reserved
        v2_ext.insert(v2_ext.end(), body.begin(), body.end());
        RecomputeHeaderDigest(v2_ext);

        const auto mig = DeserializeCookedPackageWithMigration(v2_ext);
        Expect(mig.has_value() && mig->source_version == 2U &&
                   mig->skipped_unknown_chunks == 1U && mig->migrated &&
                   mig->package == ui_pkg,
               "DeserializeCookedPackageWithMigration skips future kind=99 and keeps known UiLayout");

        // Tampered digest fails closed with IntegrityMismatch.
        auto tampered = v2_ext;
        tampered.back() = static_cast<std::byte>(std::to_integer<std::uint8_t>(tampered.back()) ^ 0xFFU);
        const auto bad_hash = DeserializeCookedPackageWithMigration(tampered);
        Expect(!bad_hash.has_value() &&
                   bad_hash.error().code == CookedContainerErrorCode::IntegrityMismatch,
               "DeserializeCookedPackageWithMigration fails closed on tampered SHA-256");

        // Version 0 and 999 fail closed with UnsupportedVersion.
        for (const std::uint32_t bad_ver : std::array<std::uint32_t, 2U>{0U, 999U})
        {
            auto bad_v = v2_ext;
            WriteU32LE(bad_v, 8U, bad_ver);
            RecomputeHeaderDigest(bad_v);
            const auto res = DeserializeCookedPackageWithMigration(bad_v);
            Expect(!res.has_value() &&
                       res.error().code == CookedContainerErrorCode::UnsupportedVersion,
                   "DeserializeCookedPackageWithMigration rejects version 0 and 999");
        }
    }

    // Invalid UiLayout semantics rejected cleanly.
    {
        auto bad = ui;
        bad.elements[1].id = bad.elements[0].id;
        const auto dup = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "ui/dup", .payload = bad}}});
        Expect(!dup.has_value() && dup.error().code == CookedContainerErrorCode::InvalidSemanticData,
               "EncodeUiLayout rejects duplicate element id");

        auto bad_nan = ui;
        bad_nan.elements[0].x = std::numeric_limits<float>::quiet_NaN();
        const auto nan_res = SerializeCookedPackage(
            CookedAssetPackage{.chunks = {{.key = "ui/nan", .payload = bad_nan}}});
        Expect(!nan_res.has_value() && nan_res.error().code == CookedContainerErrorCode::NonFiniteValue,
               "EncodeUiLayout rejects NaN element coordinate");
    }
}
} // namespace

int main()
{
    TestSha256NistVectors();
    TestEmptyPackageRoundTrip();
    TestAllFiveIRsAndDeterminism();
    TestCorruptionAndHeaderRejections();
    TestValidationAndBudgetRejections();
    TestAtomicFileHelpers();
    TestPreValidationReserveDosRejection();
    TestModelIrInvariantParity();
    TestAnimationClipChunkRoundTripAndHardening();
    TestSceneManifestChunkRoundTripAndHardening();
    TestUiLayoutChunkAndMigration();

    if (g_failures != 0)
    {
        std::cerr << "cooked_asset_container_tests: " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "cooked_asset_container_tests: all checks passed\n";
    return 0;
}
