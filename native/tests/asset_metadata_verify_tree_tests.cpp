#include "asset_commands.h"

#include "omega/retail/skas_text_envelope_decoder.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

struct TempDir final
{
    std::filesystem::path path;

    explicit TempDir(const std::string_view tag)
    {
        static std::atomic<std::uint64_t> counter{0U};
        const auto ticks = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const std::uint64_t id = counter.fetch_add(1U, std::memory_order_relaxed);
        path = std::filesystem::temp_directory_path() /
               ("openomega-" + std::string(tag) + "-" + std::to_string(ticks) + "-" +
                   std::to_string(id));
        std::filesystem::create_directories(path);
    }

    ~TempDir()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

struct StreamCapture final
{
    std::ostream& target;
    std::streambuf* previous = nullptr;
    std::ostringstream buffer;

    explicit StreamCapture(std::ostream& stream) : target(stream), previous(stream.rdbuf(buffer.rdbuf()))
    {
    }

    ~StreamCapture() { target.rdbuf(previous); }
};

void WriteFileBytes(const std::filesystem::path& path, const std::vector<std::byte>& bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    Check(static_cast<bool>(out), "open synthetic asset file for writing");
    if (!out)
        return;
    if (!bytes.empty())
    {
        out.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }
    Check(static_cast<bool>(out), "flush synthetic asset file bytes");
}

void WriteU16(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint16_t value)
{
    bytes[offset] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

void WriteU32(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint32_t value)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
        bytes[offset + shift / 8U] = static_cast<std::byte>((value >> shift) & 0xFFU);
}

void WriteF32(std::vector<std::byte>& bytes, const std::size_t offset, const float value)
{
    WriteU32(bytes, offset, std::bit_cast<std::uint32_t>(value));
}

void WriteText(std::vector<std::byte>& bytes, const std::size_t offset, const std::string_view text)
{
    for (std::size_t i = 0U; i < text.size(); ++i)
        bytes[offset + i] = static_cast<std::byte>(static_cast<unsigned char>(text[i]));
}

// 1. Minimal valid synthetic COL (v5, 0 nodes, 1 direct leaf, 1 triangle, 3 vertices).
std::vector<std::byte> MakeSyntheticCol()
{
    std::vector<std::byte> bytes(176U, std::byte{0});
    bytes[0] = std::byte{'C'};
    bytes[1] = std::byte{'O'};
    bytes[2] = std::byte{'L'};
    bytes[3] = static_cast<std::byte>(5U);
    WriteU32(bytes, 4U, 0U);
    WriteU32(bytes, 8U, 48U);
    WriteU32(bytes, 12U, 1U);
    WriteU32(bytes, 16U, 48U);
    WriteU32(bytes, 20U, 1U);
    WriteU32(bytes, 24U, 96U);
    WriteU32(bytes, 28U, 3U);
    WriteU32(bytes, 32U, 112U);
    WriteU32(bytes, 36U, 160U);
    WriteU32(bytes, 40U, 1U);
    WriteU32(bytes, 44U, 176U);

    // Leaf bounds [0,0,0]..[1,1,0]
    WriteF32(bytes, 48U, 0.0F);
    WriteF32(bytes, 52U, 0.0F);
    WriteF32(bytes, 56U, 0.0F);
    WriteF32(bytes, 60U, 1.0F);
    WriteF32(bytes, 64U, 1.0F);
    WriteF32(bytes, 68U, 1.0F);
    WriteF32(bytes, 72U, 0.0F);
    WriteF32(bytes, 76U, 1.0F);
    WriteU32(bytes, 80U, 1U);
    WriteU32(bytes, 84U, 160U);

    // Triangle (0, 1, 2)
    WriteU32(bytes, 96U, 0x7F800000U);
    WriteU16(bytes, 100U, 0U);
    WriteU16(bytes, 102U, 1U);
    WriteU16(bytes, 104U, 2U);
    WriteU16(bytes, 106U, 0xFFFFU);
    WriteU32(bytes, 108U, 0xA5A55A5AU);

    // Vertices
    WriteF32(bytes, 112U, 0.0F);
    WriteF32(bytes, 116U, 0.0F);
    WriteF32(bytes, 120U, 0.0F);
    WriteF32(bytes, 124U, 1.0F);
    WriteF32(bytes, 128U, 1.0F);
    WriteF32(bytes, 132U, 0.0F);
    WriteF32(bytes, 136U, 0.0F);
    WriteF32(bytes, 140U, 1.0F);
    WriteF32(bytes, 144U, 0.0F);
    WriteF32(bytes, 148U, 1.0F);
    WriteF32(bytes, 152U, 0.0F);
    WriteF32(bytes, 156U, 1.0F);
    WriteU32(bytes, 160U, 0U);
    return bytes;
}

// 2. Minimal valid synthetic VUM (VUMS, 2 texture names, 2 materials, valid metadata/payload).
std::vector<std::byte> MakeSyntheticVum()
{
    constexpr std::uint32_t kNamesEnd = 132U;
    constexpr std::uint32_t kMaterialsEnd = 316U;
    constexpr std::uint32_t kPayloadA = 368U;
    constexpr std::uint32_t kPayloadB = 384U;
    constexpr std::uint32_t kPrimaryEnd = 432U;
    constexpr std::uint32_t kFirstMaterial = kNamesEnd;
    constexpr std::uint32_t kSecondMaterial = kNamesEnd + 92U;
    constexpr std::uint32_t kMetadataT = kMaterialsEnd;
    constexpr std::uint32_t kMetadataQ = kMaterialsEnd + 16U;
    constexpr std::uint32_t kMetadataP = kMaterialsEnd + 32U;

    auto write_material = [](std::vector<std::byte>& bytes, const std::size_t offset,
                              const std::vector<std::uint32_t>& name_indices) {
        WriteText(bytes, offset, "MTRL");
        WriteU32(bytes, offset + 68U, 0xFFFFFFFFU);
        WriteU32(bytes, offset + 84U, 0xFFFFFFFFU);
        constexpr std::uint32_t kInactive = 0xFFFFFFFFU;
        for (std::size_t slot = 0U; slot < 3U; ++slot)
        {
            WriteU32(bytes, offset + 56U + slot * 4U,
                slot < name_indices.size() ? name_indices[slot] : kInactive);
            WriteU32(bytes, offset + 72U + slot * 4U, kInactive);
        }
        if (name_indices.size() == 1U)
        {
            WriteU32(bytes, offset + 72U, 2U);
        }
        else
        {
            WriteU32(bytes, offset + 72U, 2U);
            WriteU32(bytes, offset + 76U, 12U);
            WriteU32(bytes, offset + 80U, 14U);
        }
        WriteU32(bytes, offset + 88U, static_cast<std::uint32_t>(name_indices.size()));
    };

    std::vector<std::byte> bytes(448U, std::byte{0});
    WriteText(bytes, 0U, "VUMS");
    WriteU32(bytes, 4U, 2U);
    WriteU32(bytes, 12U, 3U);
    WriteU32(bytes, 16U, 1U);
    WriteU32(bytes, 20U, 2U);
    WriteU32(bytes, 24U, 2U);
    WriteU32(bytes, 28U, 1U);
    WriteU32(bytes, 80U, kNamesEnd);
    WriteU32(bytes, 84U, kMaterialsEnd);
    WriteU32(bytes, 88U, kPrimaryEnd);
    WriteU32(bytes, 92U, kPayloadA);
    WriteU32(bytes, 96U, kPayloadB);
    WriteText(bytes, 112U, "BASE.TDX");
    WriteText(bytes, 121U, "DETAIL.TDX");
    write_material(bytes, kFirstMaterial, {0U});
    write_material(bytes, kSecondMaterial, {1U, 0U, 1U});
    WriteU32(bytes, kMetadataT + 8U, kMetadataQ);
    WriteU32(bytes, kMetadataQ + 4U, kPayloadA);
    WriteU32(bytes, kPayloadA + 4U, kPayloadB + 16U);
    WriteU32(bytes, kMetadataQ + 12U, kPayloadB + 32U);
    WriteU32(bytes, kMetadataP, kPayloadB + 36U);
    WriteU32(bytes, kMetadataP + 8U, kPayloadB + 40U);
    WriteU32(bytes, kMetadataP + 12U, kPayloadB + 44U);
    std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(kPrimaryEnd), bytes.end(),
        std::byte{0xA5});
    return bytes;
}

// 3. Minimal valid synthetic TDX (16x16 8-bit indexed single plane + palette).
std::vector<std::byte> MakeSyntheticTdx()
{
    constexpr std::uint16_t kWidth = 16U;
    constexpr std::uint16_t kHeight = 16U;
    constexpr std::uint16_t kBpp = 8U;
    constexpr std::uint32_t kDescriptorBytes = 128U;
    constexpr std::uint64_t kPrimaryBase = 0xA0U;
    constexpr std::uint64_t kSecondaryBase = 0x20U;
    constexpr std::uint64_t kPrimaryStart = kPrimaryBase + kDescriptorBytes + 0x400U;
    constexpr std::uint64_t kPrimaryBytes = static_cast<std::uint64_t>(kWidth) * kHeight;
    constexpr std::uint32_t kStride = static_cast<std::uint32_t>(kPrimaryStart + kPrimaryBytes);

    std::vector<std::byte> bytes(64U, std::byte{0});
    WriteU16(bytes, 0x00U, 5U);
    WriteU16(bytes, 0x02U, 1U);
    WriteU16(bytes, 0x04U, kWidth);
    WriteU16(bytes, 0x06U, kHeight);
    WriteU16(bytes, 0x08U, kBpp);
    WriteU16(bytes, 0x0AU, 0x13U);
    WriteU16(bytes, 0x0CU, 2U);
    WriteU16(bytes, 0x0EU, 1U);
    WriteU16(bytes, 0x10U, 16U);
    WriteU16(bytes, 0x12U, 16U);
    WriteU16(bytes, 0x14U, 32U);
    WriteU16(bytes, 0x18U, 1U);
    WriteU16(bytes, 0x1AU, 4U);
    WriteU16(bytes, 0x22U, 1U);
    WriteU16(bytes, 0x24U, 1U);
    WriteU16(bytes, 0x26U, 1U);
    WriteU16(bytes, 0x34U, static_cast<std::uint16_t>(kDescriptorBytes));
    WriteU16(bytes, 0x36U, 128U);
    WriteU32(bytes, 0x38U, kStride);

    std::vector<std::byte> block(kStride, std::byte{0});
    WriteU32(block, 0x18U, static_cast<std::uint32_t>(kPrimaryBase));
    WriteU32(block, 0x1CU, static_cast<std::uint32_t>(kSecondaryBase));
    WriteU32(block, 0x00U, 0x20U);
    const std::size_t primary_obj = static_cast<std::size_t>(kPrimaryBase + 0x20U);
    WriteU32(block, primary_obj + 0x04U, static_cast<std::uint32_t>(0x13U) << 24U);
    WriteU32(block, primary_obj + 0x20U, kWidth);
    WriteU32(block, primary_obj + 0x24U, kHeight);
    WriteU32(block, primary_obj + 0x40U, static_cast<std::uint32_t>(kPrimaryBytes / 4U));
    WriteU32(block, primary_obj + 0x54U, 0U);
    for (std::size_t i = 0U; i < static_cast<std::size_t>(kPrimaryBytes); ++i)
        block[static_cast<std::size_t>(kPrimaryStart) + i] = static_cast<std::byte>(i & 0xFFU);

    WriteU32(block, 0x14U, 0x20U);
    const std::size_t palette_obj = static_cast<std::size_t>(kSecondaryBase + 0x20U);
    WriteU32(block, palette_obj + 0x04U, 0U);
    WriteU32(block, palette_obj + 0x20U, 16U);
    WriteU32(block, palette_obj + 0x24U, 16U);
    WriteU32(block, palette_obj + 0x40U, 256U);
    WriteU32(block, palette_obj + 0x54U, 0U);
    const std::size_t palette_data =
        static_cast<std::size_t>(kSecondaryBase + kDescriptorBytes + 128U);
    for (std::uint32_t entry = 0U; entry < 256U; ++entry)
    {
        block[palette_data + entry * 4U] = static_cast<std::byte>(entry & 0xFFU);
        block[palette_data + entry * 4U + 1U] = static_cast<std::byte>(0x40U);
        block[palette_data + entry * 4U + 2U] = static_cast<std::byte>(0x80U);
        block[palette_data + entry * 4U + 3U] = static_cast<std::byte>(0x80U);
    }

    bytes.insert(bytes.end(), block.begin(), block.end());
    return bytes;
}

// 4. Minimal valid synthetic SKA (v3, 1 group x 88 words -> 464 bytes).
std::vector<std::byte> MakeSyntheticSka()
{
    constexpr std::uint32_t kWords = 88U;
    constexpr std::size_t kLogicalBytes = 112U + 4U * kWords;
    std::vector<std::byte> bytes(kLogicalBytes, std::byte{0});
    WriteU32(bytes, 0U, 3U);
    WriteU32(bytes, 4U, 1U);
    WriteU32(bytes, 8U, kWords);
    WriteU32(bytes, 16U, 1U);
    for (std::size_t offset = 112U; offset < kLogicalBytes; ++offset)
        bytes[offset] = static_cast<std::byte>((offset * 17U + 3U) & 0xFFU);
    return bytes;
}

// 5. Minimal valid synthetic SKM (v3, 2 chunks with qwords>=4 and secondary>=1).
std::vector<std::byte> MakeSyntheticSkm()
{
    constexpr std::size_t kHeaderBytes = 16U; // Align16(2 + 2*2)
    constexpr std::size_t kLogicalBytes = kHeaderBytes + 16U * (4U + 6U);
    std::vector<std::byte> bytes(kLogicalBytes, std::byte{0});
    bytes[0] = static_cast<std::byte>(2U);
    bytes[1] = static_cast<std::byte>(3U);
    bytes[2] = static_cast<std::byte>(4U);
    bytes[3] = static_cast<std::byte>(1U);
    bytes[4] = static_cast<std::byte>(6U);
    bytes[5] = static_cast<std::byte>(2U);
    for (std::size_t offset = kHeaderBytes; offset < kLogicalBytes; ++offset)
        bytes[offset] = static_cast<std::byte>((offset * 29U + 7U) & 0xFFU);
    return bytes;
}

// 6. Minimal valid synthetic SKL (10 CRLF-delimited ASCII records including a .SKEL entry).
std::vector<std::byte> MakeSyntheticSkl()
{
    constexpr std::string_view kRecords =
        "BONENOSCALE\r\nROOT\r\nPELVIS\r\nUNIT.SKEL\r\nSPINE\r\n"
        "CHEST\r\nARM_L\r\nARM_R\r\nNECK\r\nHEAD\r\n";
    std::vector<std::byte> bytes;
    bytes.reserve(kRecords.size());
    for (const char ch : kRecords)
        bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
    return bytes;
}

// 7. Minimal valid synthetic SKAS (72 lines: 67 single-colon + 5 blank, 5129 logical + 3 NUL).
std::vector<std::byte> MakeSyntheticSkas()
{
    const std::size_t nonblank = static_cast<std::size_t>(omega::retail::kSkasSingleColonLineCount);
    const std::size_t blank = static_cast<std::size_t>(omega::retail::kSkasBlankLineCount);
    const std::size_t logical_target =
        static_cast<std::size_t>(omega::retail::kSkasMinimumLogicalTextBytes);
    const std::size_t base_bytes = nonblank * 5U + blank * 2U;

    std::string logical;
    logical.reserve(logical_target);
    logical.append("K:V");
    logical.append(logical_target - base_bytes, 'X');
    logical.append("\r\n");
    for (std::size_t i = 1U; i < nonblank; ++i)
        logical.append("K:V\r\n");
    for (std::size_t i = 0U; i < blank; ++i)
        logical.append("\r\n");

    std::vector<std::byte> physical(logical.size() + 3U, std::byte{0});
    for (std::size_t i = 0U; i < logical.size(); ++i)
        physical[i] = static_cast<std::byte>(static_cast<unsigned char>(logical[i]));
    return physical;
}

void TestAllSevenFamiliesPositivePass()
{
    TempDir dir("asset-verify-tree-all7");
    WriteFileBytes(dir.path / "synthetic.col", MakeSyntheticCol());
    WriteFileBytes(dir.path / "synthetic.vum", MakeSyntheticVum());
    WriteFileBytes(dir.path / "synthetic.tdx", MakeSyntheticTdx());
    WriteFileBytes(dir.path / "synthetic.ska", MakeSyntheticSka());
    WriteFileBytes(dir.path / "synthetic.skm", MakeSyntheticSkm());
    WriteFileBytes(dir.path / "synthetic.skl", MakeSyntheticSkl());
    WriteFileBytes(dir.path / "synthetic.skas", MakeSyntheticSkas());

    std::string json_out;
    std::string err_out;
    int rc = -1;
    {
        StreamCapture capture_out(std::cout);
        StreamCapture capture_err(std::cerr);
        rc = omega::tool::AssetMetadataVerifyTree(dir.path);
        json_out = capture_out.buffer.str();
        err_out = capture_err.buffer.str();
    }

    Check(rc == 0, "AssetMetadataVerifyTree returns exit 0 for valid 7-family synthetic tree");
    Check(err_out.empty(), "valid 7-family synthetic tree writes zero stderr");
    Check(json_out.find("\"asset_candidates\":7,") != std::string::npos,
        "JSON reports exact 7 asset_candidates across all families");
    Check(json_out.find("\"col\":{\"candidates\":1,\"valid\":1,\"errors\":0,") != std::string::npos,
        "JSON verifies COL candidate=1 valid=1 errors=0");
    Check(json_out.find("\"vum\":{\"candidates\":1,\"valid\":1,\"errors\":0,") != std::string::npos,
        "JSON verifies VUM candidate=1 valid=1 errors=0");
    Check(json_out.find("\"tdx\":{\"candidates\":1,\"valid\":1,\"errors\":0,") != std::string::npos,
        "JSON verifies TDX candidate=1 valid=1 errors=0");
    Check(json_out.find("\"ska\":{\"candidates\":1,\"valid\":1,\"errors\":0,") != std::string::npos,
        "JSON verifies SKA candidate=1 valid=1 errors=0");
    Check(json_out.find("\"skm\":{\"candidates\":1,\"valid\":1,\"errors\":0,") != std::string::npos,
        "JSON verifies SKM candidate=1 valid=1 errors=0");
    Check(json_out.find("\"skl\":{\"candidates\":1,\"valid\":1,\"errors\":0,") != std::string::npos,
        "JSON verifies SKL candidate=1 valid=1 errors=0");
    Check(json_out.find("\"skas\":{\"candidates\":1,\"valid\":1,\"errors\":0,") != std::string::npos,
        "JSON verifies SKAS candidate=1 valid=1 errors=0");
    Check(json_out.find("\"errors\":0}") != std::string::npos,
        "JSON reports total errors=0");
}

void TestCorruptLayoutAndEmptyTreeReturnExitTwo()
{
    // 1. Corrupt asset alongside valid asset must fail closed with exit 2.
    {
        TempDir dir("asset-verify-tree-corrupt");
        WriteFileBytes(dir.path / "good.skl", MakeSyntheticSkl());
        WriteFileBytes(dir.path / "corrupt.col",
            std::vector<std::byte>{std::byte{'B'}, std::byte{'A'}, std::byte{'D'}, std::byte{0}});
        WriteFileBytes(dir.path / "corrupt.skm",
            std::vector<std::byte>{std::byte{0xFF}, std::byte{0xFF}});

        std::string json_out;
        int rc = -1;
        {
            StreamCapture capture_out(std::cout);
            StreamCapture capture_err(std::cerr);
            rc = omega::tool::AssetMetadataVerifyTree(dir.path);
            json_out = capture_out.buffer.str();
        }

        Check(rc == 2, "AssetMetadataVerifyTree returns exit 2 on corrupt COL/SKM assets");
        Check(json_out.find("\"col\":{\"candidates\":1,\"valid\":0,\"errors\":1,") !=
                  std::string::npos,
            "JSON records corrupt COL candidate=1 valid=0 errors=1");
        Check(json_out.find("\"skm\":{\"candidates\":1,\"valid\":0,\"errors\":1,") !=
                  std::string::npos,
            "JSON records corrupt SKM candidate=1 valid=0 errors=1");
        Check(json_out.find("\"skl\":{\"candidates\":1,\"valid\":1,\"errors\":0,") !=
                  std::string::npos,
            "JSON still records valid sibling SKL asset");
        Check(json_out.find("\"errors\":2}") != std::string::npos,
            "JSON reports total errors=2");
    }

    // 2. Empty directory fails closed with exit 2.
    {
        TempDir empty_dir("asset-verify-tree-empty");
        std::string json_out;
        int rc = -1;
        {
            StreamCapture capture_out(std::cout);
            StreamCapture capture_err(std::cerr);
            rc = omega::tool::AssetMetadataVerifyTree(empty_dir.path);
            json_out = capture_out.buffer.str();
        }
        Check(rc == 2, "AssetMetadataVerifyTree returns exit 2 on empty directory");
        Check(json_out.find("\"asset_candidates\":0,") != std::string::npos,
            "empty directory reports asset_candidates=0");
    }
}
} // namespace

int main()
{
    TestAllSevenFamiliesPositivePass();
    TestCorruptLayoutAndEmptyTreeReturnExitTwo();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " asset-metadata-verify-tree test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_asset_metadata_verify_tree_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
