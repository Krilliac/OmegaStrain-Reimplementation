#include "compat_diff_commands.h"

#include "omega/asset/cooked_asset_container.h"
#include "omega/compat/ps2_memory_card_image.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
using namespace std::string_view_literals;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

struct ScopedTempDir final
{
    std::filesystem::path root;

    ScopedTempDir()
    {
        static std::atomic<std::uint64_t> counter{0U};
        const auto stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const std::uint64_t id = counter.fetch_add(1U, std::memory_order_relaxed);
        root = std::filesystem::temp_directory_path() /
               ("openomega_compat_diff_test_" + std::to_string(stamp) + "_" + std::to_string(id));
        std::error_code ec;
        std::filesystem::create_directories(root, ec);
    }

    ~ScopedTempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
};

[[nodiscard]] bool WriteBytes(
    const std::filesystem::path& path, const std::span<const std::byte> bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    if (!bytes.empty())
    {
        out.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }
    return static_cast<bool>(out);
}

void WriteU16(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint16_t value)
{
    bytes[offset] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

void WriteU32(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint32_t value)
{
    for (std::size_t i = 0U; i < 4U; ++i)
        bytes[offset + i] = static_cast<std::byte>((value >> (i * 8U)) & 0xFFU);
}

void WriteText(std::vector<std::byte>& bytes, const std::size_t offset, const std::string_view text)
{
    for (std::size_t i = 0U; i < text.size(); ++i)
        bytes[offset + i] = static_cast<std::byte>(text[i]);
}

constexpr std::size_t kClusterBytes = 1024U;
constexpr std::uint32_t kAllocationOffset = 41U;
constexpr std::uint32_t kEndOfChain = 0xFFFFFFFFU;
constexpr std::uint32_t kAllocatedBit = 0x80000000U;
constexpr std::uint16_t kFileMode = 0x8413U;
constexpr std::uint16_t kDirectoryMode = 0x8427U;
constexpr auto kSyntheticSaveName = "SYNTH-TEST-SAVE"sv;

[[nodiscard]] std::size_t AbsCluster(const std::uint32_t c)
{
    return static_cast<std::size_t>(c) * kClusterBytes;
}

[[nodiscard]] std::size_t RelCluster(const std::uint32_t c)
{
    return AbsCluster(kAllocationOffset + c);
}

void SetFat(std::vector<std::byte>& card, const std::uint32_t rel, const std::uint32_t val)
{
    const auto fat_cluster = 9U + rel / 256U;
    const auto fat_index = rel % 256U;
    WriteU32(card, AbsCluster(fat_cluster) + fat_index * 4U, val);
}

void WriteDirEntry(std::vector<std::byte>& card, const std::size_t offset, const std::uint16_t mode,
    const std::uint32_t length, const std::uint32_t first_cluster, const std::uint32_t attributes,
    const std::string_view name, const std::uint32_t directory_entry = 0U)
{
    std::fill_n(card.begin() + static_cast<std::ptrdiff_t>(offset), 512U, std::byte{0});
    WriteU16(card, offset, mode);
    WriteU32(card, offset + 4U, length);
    WriteU32(card, offset + 0x10U, first_cluster);
    WriteU32(card, offset + 0x14U, directory_entry);
    WriteU32(card, offset + 0x20U, attributes);
    WriteText(card, offset + 0x40U, name);
}

[[nodiscard]] std::vector<std::byte> MakeSyntheticPs2Card()
{
    std::vector<std::byte> card(omega::compat::kPs2MemoryCardLogicalImageBytes, std::byte{0xFF});
    WriteText(card, 0U, "Sony PS2 Memory Card Format ");
    std::fill_n(card.begin() + 0x1C, 12U, std::byte{0});
    WriteText(card, 0x1CU, "1.2.0.0");
    WriteU16(card, 0x28U, 512U);
    WriteU16(card, 0x2AU, 2U);
    WriteU16(card, 0x2CU, 16U);
    WriteU16(card, 0x2EU, 0xFF00U);
    WriteU32(card, 0x30U, 8192U);
    WriteU32(card, 0x34U, kAllocationOffset);
    WriteU32(card, 0x38U, 8135U);
    WriteU32(card, 0x3CU, 0U);
    WriteU32(card, 0x40U, 1023U);
    WriteU32(card, 0x44U, 1022U);
    std::fill_n(card.begin() + 0x48, 8U, std::byte{0});
    WriteU32(card, 0x50U, 8U);
    card[0x150U] = std::byte{2};
    card[0x151U] = std::byte{0x52};

    const auto ifc_offset = AbsCluster(8U);
    for (std::uint32_t i = 0U; i < 32U; ++i)
        WriteU32(card, ifc_offset + i * 4U, 9U + i);
    for (std::uint32_t fc = 9U; fc <= 40U; ++fc)
    {
        const auto off = AbsCluster(fc);
        for (std::size_t i = 0U; i < 256U; ++i)
            WriteU32(card, off + i * 4U, 0x7FFFFFFFU);
    }

    SetFat(card, 0U, kAllocatedBit | 1U);
    SetFat(card, 1U, kEndOfChain);
    SetFat(card, 2U, kAllocatedBit | 3U);
    SetFat(card, 3U, kEndOfChain);
    SetFat(card, 4U, kAllocatedBit | 5U);
    SetFat(card, 5U, kEndOfChain);

    const auto root_0 = RelCluster(0U);
    const auto root_1 = RelCluster(1U);
    WriteDirEntry(card, root_0, kDirectoryMode, 3U, 0U, 0x01020304U, ".");
    WriteDirEntry(card, root_0 + 512U, kDirectoryMode, 0U, 0U, 0U, "..");
    WriteDirEntry(card, root_1, kDirectoryMode, 4U, 2U, 0x12345678U, kSyntheticSaveName);

    const auto save_0 = RelCluster(2U);
    const auto save_1 = RelCluster(3U);
    WriteDirEntry(card, save_0, kDirectoryMode, 0U, 0U, 0U, ".", 2U);
    WriteDirEntry(card, save_0 + 512U, kDirectoryMode, 0U, 0U, 0U, "..");
    WriteDirEntry(card, save_1, kFileMode, 1300U, 4U, 0xAABBCCDDU, "icon.sys");
    WriteDirEntry(card, save_1 + 512U, kFileMode, 0U, kEndOfChain, 0x0BADF00DU, "empty.bin");

    for (std::size_t i = 0U; i < 1300U; ++i)
    {
        const auto c = static_cast<std::uint32_t>(4U + i / kClusterBytes);
        card[RelCluster(c) + (i % kClusterBytes)] =
            static_cast<std::byte>((i * 31U + 5U) & 0xFFU);
    }
    return card;
}

[[nodiscard]] omega::asset::SpatialMeshIR MakeTriangleMesh()
{
    omega::asset::SpatialMeshIR mesh{};
    mesh.vertices = {
        omega::asset::Float3IR{0.0F, 0.0F, 0.0F},
        omega::asset::Float3IR{2.0F, 0.0F, 0.0F},
        omega::asset::Float3IR{0.0F, 2.0F, 0.0F},
    };
    mesh.triangles = {
        omega::asset::SpatialTriangleIR{.vertex_indices = {0U, 1U, 2U}},
    };
    mesh.leaf_triangle_references = {0U};
    mesh.leaves = {
        omega::asset::SpatialLeafIR{
            .bounds = omega::asset::Bounds3IR{
                .minimum = omega::asset::Float3IR{0.0F, 0.0F, 0.0F},
                .maximum = omega::asset::Float3IR{2.0F, 2.0F, 0.0F},
            },
            .first_triangle_reference = 0U,
            .triangle_reference_count = 1U,
        },
    };
    mesh.root = omega::asset::SpatialElementRefIR{
        .kind = omega::asset::SpatialElementKind::Leaf,
        .index = 0U,
    };
    return mesh;
}

[[nodiscard]] omega::asset::CookedUiLayoutIR MakeHudLayout(const std::string_view name)
{
    omega::asset::CookedUiLayoutIR ui{};
    ui.layout_name = std::string(name);
    ui.canvas_width = 1280U;
    ui.canvas_height = 720U;
    ui.elements = {
        omega::asset::CookedUiElementIR{
            .id = "ammo_bar",
            .label = "AMMO",
            .x = 24.0F,
            .y = 640.0F,
            .width = 200.0F,
            .height = 32.0F,
            .flags = 0x1U,
        },
    };
    return ui;
}

void WriteLe32(std::vector<std::byte>& bytes, const std::size_t off, const std::uint32_t v)
{
    bytes[off + 0U] = static_cast<std::byte>(v & 0xFFU);
    bytes[off + 1U] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    bytes[off + 2U] = static_cast<std::byte>((v >> 16U) & 0xFFU);
    bytes[off + 3U] = static_cast<std::byte>((v >> 24U) & 0xFFU);
}

void RecomputeCookedSha256(std::vector<std::byte>& container)
{
    if (container.size() < omega::asset::kCookedContainerHeaderBytes)
        return;
    std::vector<std::byte> hashed;
    hashed.reserve(container.size() - omega::asset::kCookedContainerDigestBytes);
    hashed.insert(hashed.end(), container.begin(), container.begin() + 24);
    hashed.insert(hashed.end(),
        container.begin() + static_cast<std::ptrdiff_t>(omega::asset::kCookedContainerHeaderBytes),
        container.end());
    const auto digest = omega::asset::ComputeCookedSha256(hashed);
    std::copy(digest.begin(), digest.end(), container.begin() + 24);
}

void TestPs2MemcardInspect(const ScopedTempDir& temp)
{
    const auto card = MakeSyntheticPs2Card();
    const auto logical_path = temp.root / "synthetic_logical.ps2";
    Check(WriteBytes(logical_path, card), "write synthetic logical PS2 card");

    // 1. Inspect logical image without --save.
    {
        std::ostringstream out;
        std::ostringstream err;
        const int rc = omega::tool::Ps2MemcardInspect(logical_path, std::nullopt, out, err);
        Check(rc == 0, "ps2-memcard-inspect returns 0 on valid logical card");
        Check(err.str().empty(), "ps2-memcard-inspect emits no stderr on success");
        const std::string json = out.str();
        Check(json.find("\"command\":\"ps2-memcard-inspect\"") != std::string::npos &&
                  json.find("\"layout\":\"logical512\"") != std::string::npos &&
                  json.find("\"stored_page_bytes\":512") != std::string::npos &&
                  json.find("\"clusters_per_card\":8192") != std::string::npos &&
                  json.find("\"save_directory\"") == std::string::npos,
            "ps2-memcard-inspect reports exact logical512 geometry without save_directory");
    }

    // 2. Inspect logical image with --save.
    {
        std::ostringstream out;
        std::ostringstream err;
        const int rc = omega::tool::Ps2MemcardInspect(logical_path, kSyntheticSaveName, out, err);
        Check(rc == 0, "ps2-memcard-inspect with --save returns 0 on existing save dir");
        const std::string json = out.str();
        Check(json.find("\"save_directory\":{\"file_count\":2,\"total_bytes\":1300}") !=
                      std::string::npos &&
                  json.find("icon.sys") == std::string::npos,
            "ps2-memcard-inspect reports aggregate save file count/bytes only (no payload/names)");
    }

    // 3. Inspect raw 528-byte image with --save.
    {
        const auto raw_card = omega::compat::ConvertPs2MemoryCardImageToRaw(card);
        Check(raw_card.has_value(), "synthetic logical card converts to raw 528-byte layout");
        if (raw_card)
        {
            const auto raw_path = temp.root / "synthetic_raw.ps2";
            Check(WriteBytes(raw_path, *raw_card), "write synthetic raw PS2 card");
            std::ostringstream out;
            std::ostringstream err;
            const int rc = omega::tool::Ps2MemcardInspect(raw_path, kSyntheticSaveName, out, err);
            Check(rc == 0, "ps2-memcard-inspect returns 0 on valid raw528 card");
            const std::string json = out.str();
            Check(json.find("\"layout\":\"raw528\"") != std::string::npos &&
                      json.find("\"stored_page_bytes\":528") != std::string::npos &&
                      json.find("\"save_directory\":{\"file_count\":2,\"total_bytes\":1300}") !=
                          std::string::npos,
                "ps2-memcard-inspect reports raw528 layout and save aggregate");
        }
    }

    // 4. Error paths: missing save dir, truncated image, directory path, missing path.
    {
        std::ostringstream out;
        std::ostringstream err;
        const int rc = omega::tool::Ps2MemcardInspect(logical_path, "MISSING-SAVE", out, err);
        Check(rc == 2 && !err.str().empty(), "missing save directory returns rc=2");
    }
    {
        const auto bad_path = temp.root / "truncated.ps2";
        const std::array<std::byte, 64U> junk{};
        Check(WriteBytes(bad_path, junk), "write truncated ps2 file");
        std::ostringstream out;
        std::ostringstream err;
        const int rc = omega::tool::Ps2MemcardInspect(bad_path, std::nullopt, out, err);
        Check(rc == 2 && !err.str().empty(), "truncated ps2 image returns rc=2");
    }
    {
        std::ostringstream out;
        std::ostringstream err;
        const int rc = omega::tool::Ps2MemcardInspect(temp.root, std::nullopt, out, err);
        Check(rc == 2 && !err.str().empty(), "directory input to ps2-memcard-inspect returns rc=2");
    }
    {
        std::ostringstream out;
        std::ostringstream err;
        const int rc = omega::tool::Ps2MemcardInspect(
            temp.root / "nonexistent.ps2", std::nullopt, out, err);
        Check(rc == 2 && !err.str().empty(), "missing file returns rc=2");
    }
    {
        std::ostringstream out;
        std::ostringstream err;
        const auto traversal = temp.root / ".." / temp.root.filename() / "synthetic_logical.ps2";
        const int rc = omega::tool::Ps2MemcardInspect(traversal, std::nullopt, out, err);
        Check(rc == 2 && !err.str().empty(),
            "parent-directory traversal ('..') path rejected by ps2-memcard-inspect");
    }
}

void TestDiffCookedPackages(const ScopedTempDir& temp)
{
    omega::asset::CookedAssetPackage pkg_a{};
    pkg_a.chunks.push_back(omega::asset::CookedAssetChunk{
        .key = "mesh/base",
        .payload = MakeTriangleMesh(),
    });
    pkg_a.chunks.push_back(omega::asset::CookedAssetChunk{
        .key = "sfx/ping",
        .payload = omega::asset::MonoPcm16IR{.sample_rate_hz = 22050U, .samples = {100, -100, 50}},
    });
    pkg_a.chunks.push_back(omega::asset::CookedAssetChunk{
        .key = "ui/hud",
        .payload = MakeHudLayout("hud_main"),
    });

    const auto bytes_a = omega::asset::SerializeCookedPackage(pkg_a);
    Check(bytes_a.has_value(), "serialize base cooked package A");
    if (!bytes_a)
        return;

    const auto path_a = temp.root / "pkg_a.oocook";
    const auto path_a_copy = temp.root / "pkg_a_copy.oocook";
    Check(WriteBytes(path_a, *bytes_a) && WriteBytes(path_a_copy, *bytes_a),
        "write identical cooked packages");

    // 1. Identical packages -> rc=0, identical=true, unchanged=3.
    {
        std::ostringstream out;
        std::ostringstream err;
        const int rc = omega::tool::DiffCookedPackages(path_a, path_a_copy, out, err);
        Check(rc == 0 && err.str().empty(), "diff-cooked returns 0 on identical packages");
        const std::string json = out.str();
        Check(json.find("\"identical\":true") != std::string::npos &&
                  json.find("\"summary\":{\"added\":0,\"removed\":0,\"changed\":0,\"unchanged\":3}") !=
                      std::string::npos &&
                  json.find("\"ui_layout\":1") != std::string::npos,
            "diff-cooked identical JSON reports 3 unchanged chunks including ui_layout");
    }

    // 2. Modified package: remove mesh/base, change sfx/ping, add ui/menu, keep ui/hud.
    {
        omega::asset::CookedAssetPackage pkg_b{};
        pkg_b.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "sfx/ping",
            .payload =
                omega::asset::MonoPcm16IR{.sample_rate_hz = 22050U, .samples = {100, -100, 999}},
        });
        pkg_b.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "ui/hud",
            .payload = MakeHudLayout("hud_main"),
        });
        pkg_b.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "ui/menu",
            .payload = MakeHudLayout("pause_menu"),
        });
        const auto bytes_b = omega::asset::SerializeCookedPackage(pkg_b);
        Check(bytes_b.has_value(), "serialize modified cooked package B");
        if (bytes_b)
        {
            const auto path_b = temp.root / "pkg_b.oocook";
            Check(WriteBytes(path_b, *bytes_b), "write modified cooked package B");
            std::ostringstream out;
            std::ostringstream err;
            const int rc = omega::tool::DiffCookedPackages(path_a, path_b, out, err);
            Check(rc == 1 && err.str().empty(), "diff-cooked returns 1 on differing packages");
            const std::string json = out.str();
            Check(json.find("\"identical\":false") != std::string::npos &&
                      json.find("\"summary\":{\"added\":1,\"removed\":1,\"changed\":1,\"unchanged\":1}") !=
                          std::string::npos &&
                      json.find("\"key\":\"ui/menu\"") != std::string::npos &&
                      json.find("\"key\":\"mesh/base\"") != std::string::npos &&
                      json.find("\"key\":\"sfx/ping\"") != std::string::npos &&
                      json.find("\"key\":\"ui/hud\"") != std::string::npos,
                "diff-cooked reports exact added, removed, changed, and unchanged chunks");
        }
    }

    // 3. v2 migrated container with future chunk kind 99U compared against v1 single-chunk package.
    {
        omega::asset::CookedAssetPackage ui_only{};
        ui_only.chunks.push_back(omega::asset::CookedAssetChunk{
            .key = "ui/hud",
            .payload = MakeHudLayout("hud_main"),
        });
        const auto ui_wire = omega::asset::SerializeCookedPackage(ui_only);
        Check(ui_wire.has_value(), "serialize single UiLayout package for v2 diff test");
        if (ui_wire)
        {
            const std::size_t orig_dir_size = 1U + 4U + std::string_view("ui/hud").size() + 16U;
            const std::span<const std::byte> orig_payload = std::span<const std::byte>(*ui_wire)
                .subspan(omega::asset::kCookedContainerHeaderBytes + orig_dir_size);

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
            push_u8(static_cast<std::uint8_t>(omega::asset::CookedChunkKind::UiLayout));
            push_str("ui/hud");
            push_u64(0U);
            push_u64(orig_payload.size());
            // Entry 1: Future unknown chunk (kind=99)
            push_u8(99U);
            push_str("future/ext");
            push_u64(orig_payload.size());
            push_u64(4U);
            // Payloads
            body.insert(body.end(), orig_payload.begin(), orig_payload.end());
            push_u32(0xDEADBEEFU);

            std::vector<std::byte> v2_future(
                omega::asset::kCookedContainerHeaderBytes, std::byte{0});
            std::copy(omega::asset::kCookedContainerMagic.begin(),
                omega::asset::kCookedContainerMagic.end(), v2_future.begin());
            WriteLe32(v2_future, 8U, 2U);  // version 2
            WriteLe32(v2_future, 12U, 0U); // flags
            WriteLe32(v2_future, 16U, 2U); // chunk_count = 2
            WriteLe32(v2_future, 20U, 0U); // reserved
            v2_future.insert(v2_future.end(), body.begin(), body.end());
            RecomputeCookedSha256(v2_future);

            const auto path_v1_ui = temp.root / "pkg_v1_ui.oocook";
            const auto path_v2_ui = temp.root / "pkg_v2_future.oocook";
            Check(WriteBytes(path_v1_ui, *ui_wire) && WriteBytes(path_v2_ui, v2_future),
                "write v1 and v2 future-chunk cooked packages");

            std::ostringstream out;
            std::ostringstream err;
            const int rc = omega::tool::DiffCookedPackages(path_v1_ui, path_v2_ui, out, err);
            Check(rc == 1 && err.str().empty(),
                "diff-cooked migrates v2 package and reports version/skipped difference (rc=1)");
            const std::string json = out.str();
            Check(json.find("\"source_version\":2,\"migrated\":true,\"skipped_unknown_chunks\":1") !=
                          std::string::npos &&
                      json.find("\"summary\":{\"added\":0,\"removed\":0,\"changed\":0,\"unchanged\":1}") !=
                          std::string::npos,
                "diff-cooked JSON records v2 migration metadata while matching known UiLayout chunk");
        }
    }

    // 4. Error paths: corrupt package, missing path, directory path.
    {
        auto tampered = *bytes_a;
        tampered.back() ^= std::byte{0xFF};
        const auto bad_path = temp.root / "tampered.oocook";
        Check(WriteBytes(bad_path, tampered), "write tampered cooked package");
        std::ostringstream out;
        std::ostringstream err;
        const int rc = omega::tool::DiffCookedPackages(path_a, bad_path, out, err);
        Check(rc == 2 && !err.str().empty(), "diff-cooked returns 2 on tampered package");
    }
    {
        std::ostringstream out;
        std::ostringstream err;
        const int rc = omega::tool::DiffCookedPackages(
            path_a, temp.root / "missing.oocook", out, err);
        Check(rc == 2 && !err.str().empty(), "diff-cooked returns 2 on missing package");
    }
    {
        std::ostringstream out;
        std::ostringstream err;
        const int rc = omega::tool::DiffCookedPackages(temp.root, path_a, out, err);
        Check(rc == 2 && !err.str().empty(), "diff-cooked returns 2 on directory input");
    }
    {
        std::ostringstream out;
        std::ostringstream err;
        const auto traversal = temp.root / ".." / temp.root.filename() / "pkg_a.oocook";
        const int rc = omega::tool::DiffCookedPackages(traversal, path_a, out, err);
        Check(rc == 2 && !err.str().empty(),
            "parent-directory traversal ('..') path rejected by diff-cooked");
    }
}
} // namespace

int main()
{
    ScopedTempDir temp;
    TestPs2MemcardInspect(temp);
    TestDiffCookedPackages(temp);

    if (g_failures != 0)
    {
        std::cerr << g_failures << " omega_tool_compat_diff_tests failure(s)\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_tool_compat_diff_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
