#include "omega/content/game_data_service.h"
#include "omega/runtime/content_startup.h"
#include "omega/runtime/content_startup_diagnostic.h"
#include "omega/vfs/virtual_file_system.h"
#include "pop_commands.h"

#include <algorithm>
#include <array>
#include <barrier>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <initializer_list>
#include <limits>
#include <ranges>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace omega::content
{
struct GameDataServiceTestAccess final
{
    [[nodiscard]] static GameDataService::SourceBinding Bind(
        const GameDataService& service) noexcept
    {
        return service.source_binding();
    }

    [[nodiscard]] static std::expected<GameDataService::ResolvedSourceLocator, GameDataError>
    Resolve(const GameDataService& service, const GameDataService::SourceBinding& binding,
        const asset::SourceLocator& locator, const asset::DecodeLimits limits = {})
    {
        return service.ResolveSourceLocator(binding, locator, limits);
    }
};
} // namespace omega::content

namespace
{
void AppendU32(std::vector<std::byte>& bytes, const std::uint32_t value)
{
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}

void AppendText(std::vector<std::byte>& bytes, const std::string_view value)
{
    for (const char character : value)
        bytes.push_back(static_cast<std::byte>(character));
}

void WriteU16(
    std::vector<std::byte>& bytes, const std::size_t offset, const std::uint16_t value)
{
    bytes[offset] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

void WriteU32(
    std::vector<std::byte>& bytes, const std::size_t offset, const std::uint32_t value)
{
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes[offset + shift / 8U] = static_cast<std::byte>((value >> shift) & 0xFFU);
}

void WriteF32(std::vector<std::byte>& bytes, const std::size_t offset, const float value)
{
    WriteU32(bytes, offset, std::bit_cast<std::uint32_t>(value));
}

void WriteText(
    std::vector<std::byte>& bytes, const std::size_t offset, const std::string_view value)
{
    for (std::size_t index = 0; index < value.size(); ++index)
        bytes[offset + index] = static_cast<std::byte>(value[index]);
}

std::vector<std::byte> Bytes(const std::string_view value)
{
    std::vector<std::byte> bytes;
    AppendText(bytes, value);
    return bytes;
}

struct HogMember
{
    std::string_view name;
    std::vector<std::byte> payload;
};

constexpr std::string_view kSyntheticOpeningMovieMember = "MiXeD-Opening.PSS";
constexpr std::string_view kSyntheticOpeningMoviePayload =
    "synthetic opening movie bytes";

class StreamCapture final
{
public:
    explicit StreamCapture(std::ostream& stream)
        : stream_(stream), original_(stream.rdbuf(buffer_.rdbuf()))
    {
    }

    ~StreamCapture()
    {
        if (active_)
            stream_.rdbuf(original_);
    }

    StreamCapture(const StreamCapture&) = delete;
    StreamCapture& operator=(const StreamCapture&) = delete;

    [[nodiscard]] std::string Release()
    {
        stream_.rdbuf(original_);
        active_ = false;
        return buffer_.str();
    }

private:
    std::ostream& stream_;
    std::ostringstream buffer_;
    std::streambuf* original_ = nullptr;
    bool active_ = true;
};

struct ToolRun
{
    int exit_code = 0;
    std::string standard_output;
    std::string standard_error;
};

[[nodiscard]] ToolRun RunLevelMaterialCatalogTool(const std::filesystem::path& root)
{
    StreamCapture output(std::cout);
    StreamCapture error(std::cerr);
    const int exit_code = omega::tool::LevelMaterialCatalogsVerifyTree(root);
    return ToolRun{
        .exit_code = exit_code,
        .standard_output = output.Release(),
        .standard_error = error.Release(),
    };
}

std::vector<std::byte> MakeHog(
    const std::vector<HogMember>& members, const std::size_t trailing_zero_bytes = 0)
{
    const std::size_t names_offset = 0x14U + 4U * (members.size() + 1U);
    std::size_t names_end = names_offset;
    std::size_t payload_bytes = 0;
    for (const auto& member : members)
    {
        names_end += member.name.size() + 1U;
        payload_bytes += member.payload.size();
    }
    const std::size_t data_offset = (names_end + 15U) & ~std::size_t{15U};
    std::vector<std::byte> bytes(data_offset, std::byte{0});
    WriteU32(bytes, 0x00, 0x4052673D);
    WriteU32(bytes, 0x04, static_cast<std::uint32_t>(members.size()));
    WriteU32(bytes, 0x08, 0x14);
    WriteU32(bytes, 0x0C, static_cast<std::uint32_t>(names_offset));
    WriteU32(bytes, 0x10, static_cast<std::uint32_t>(data_offset));

    std::size_t name_cursor = names_offset;
    std::uint32_t payload_cursor = 0;
    for (std::size_t index = 0; index < members.size(); ++index)
    {
        WriteU32(bytes, 0x14U + 4U * index, payload_cursor);
        for (const char character : members[index].name)
            bytes[name_cursor++] = static_cast<std::byte>(character);
        ++name_cursor;
        payload_cursor += static_cast<std::uint32_t>(members[index].payload.size());
    }
    WriteU32(bytes, 0x14U + 4U * members.size(), payload_cursor);
    bytes.reserve(data_offset + payload_bytes + trailing_zero_bytes);
    for (const auto& member : members)
        bytes.insert(bytes.end(), member.payload.begin(), member.payload.end());
    bytes.resize(bytes.size() + trailing_zero_bytes, std::byte{0});
    return bytes;
}

bool WriteSparseSingleMemberHog(const std::filesystem::path& path,
    const std::string_view member_name, const std::uint32_t payload_bytes)
{
    const std::size_t names_offset = 0x14U + 2U * sizeof(std::uint32_t);
    const std::size_t names_end = names_offset + member_name.size() + 1U;
    const std::size_t data_offset = (names_end + 15U) & ~std::size_t{15U};
    std::vector<std::byte> prefix(data_offset, std::byte{0});
    WriteU32(prefix, 0x00U, 0x4052673D);
    WriteU32(prefix, 0x04U, 1U);
    WriteU32(prefix, 0x08U, 0x14U);
    WriteU32(prefix, 0x0CU, static_cast<std::uint32_t>(names_offset));
    WriteU32(prefix, 0x10U, static_cast<std::uint32_t>(data_offset));
    WriteU32(prefix, 0x14U, 0U);
    WriteU32(prefix, 0x18U, payload_bytes);
    WriteText(prefix, names_offset, member_name);

    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;
    output.write(reinterpret_cast<const char*>(prefix.data()),
        static_cast<std::streamsize>(prefix.size()));
    if (payload_bytes != 0U)
    {
        const std::uint64_t last_byte = data_offset +
            static_cast<std::uint64_t>(payload_bytes) - 1U;
        output.seekp(static_cast<std::streamoff>(last_byte), std::ios::beg);
        output.put('\0');
    }
    return output.good();
}

std::vector<std::byte> MakeDataHog()
{
    return MakeHog({HogMember{.name = "CELL.HOG", .payload = Bytes("xyz")}});
}

std::vector<std::byte> MakeEmptyHog()
{
    return MakeHog({});
}

std::vector<std::byte> MakeDirect24Tdx(const std::uint8_t seed)
{
    constexpr std::uint16_t width = 16;
    constexpr std::uint16_t height = 16;
    constexpr std::uint32_t descriptor_bytes = 128;
    constexpr std::uint32_t primary_base = 0x20;
    constexpr std::uint32_t primary_start = primary_base + descriptor_bytes;
    constexpr std::uint32_t payload_bytes = width * height * 3U;
    constexpr std::uint32_t stride = primary_start + payload_bytes;

    std::vector<std::byte> bytes(64, std::byte{0});
    WriteU16(bytes, 0x00, 5);
    WriteU16(bytes, 0x02, 0);
    WriteU16(bytes, 0x04, width);
    WriteU16(bytes, 0x06, height);
    WriteU16(bytes, 0x08, 24);
    WriteU16(bytes, 0x0A, 0x01);
    WriteU16(bytes, 0x0C, 1);
    WriteU16(bytes, 0x0E, 3);
    WriteU16(bytes, 0x22, 1);
    WriteU16(bytes, 0x24, 1);
    WriteU16(bytes, 0x26, 0);
    WriteU16(bytes, 0x34, descriptor_bytes);
    WriteU16(bytes, 0x36, 0);
    WriteU32(bytes, 0x38, stride);

    std::vector<std::byte> block(stride, std::byte{0});
    WriteU32(block, 0x18, primary_base);
    WriteU32(block, 0x1C, primary_base);
    WriteU32(block, 0x00, 0x20);
    constexpr std::size_t object = primary_base + 0x20;
    WriteU32(block, object + 0x04, 0x01U << 24U);
    WriteU32(block, object + 0x20, width);
    WriteU32(block, object + 0x24, height);
    WriteU32(block, object + 0x40, payload_bytes / 4U);
    WriteU32(block, object + 0x54, 0);
    for (std::uint32_t index = 0; index < payload_bytes; ++index)
        block[primary_start + index] =
            static_cast<std::byte>(static_cast<std::uint8_t>(seed + index));
    bytes.insert(bytes.end(), block.begin(), block.end());
    return bytes;
}

std::vector<std::byte> MakePop()
{
    std::vector<std::byte> bytes;
    AppendU32(bytes, 70);
    AppendText(bytes, "TER:");
    AppendU32(bytes, 1);
    AppendU32(bytes, 4);
    AppendU32(bytes, 10);
    AppendText(bytes, "CELL.VUM");
    bytes.push_back(std::byte{0});
    while (bytes.size() % 4U != 0)
        bytes.push_back(std::byte{0x5A});
    AppendText(bytes, "GOB:");
    return bytes;
}

void WriteBounds(std::vector<std::byte>& bytes, const std::size_t offset,
    const float maximum_x)
{
    WriteF32(bytes, offset, 0.0F);
    WriteF32(bytes, offset + 4U, 0.0F);
    WriteF32(bytes, offset + 8U, 0.0F);
    WriteF32(bytes, offset + 12U, 1.0F);
    WriteF32(bytes, offset + 16U, maximum_x);
    WriteF32(bytes, offset + 20U, 1.0F);
    WriteF32(bytes, offset + 24U, 0.0F);
    WriteF32(bytes, offset + 28U, 1.0F);
}

void WriteVertex(std::vector<std::byte>& bytes, const std::size_t offset,
    const float x, const float y)
{
    WriteF32(bytes, offset, x);
    WriteF32(bytes, offset + 4U, y);
    WriteF32(bytes, offset + 8U, 0.0F);
    WriteF32(bytes, offset + 12U, 1.0F);
}

std::vector<std::byte> MakeDirectLeafCol(
    const float maximum_x, const std::uint8_t version = 5)
{
    std::vector<std::byte> bytes(176U, std::byte{0});
    bytes[0] = std::byte{'C'};
    bytes[1] = std::byte{'O'};
    bytes[2] = std::byte{'L'};
    bytes[3] = static_cast<std::byte>(version);
    WriteU32(bytes, 4, 0);
    WriteU32(bytes, 8, 48);
    WriteU32(bytes, 12, 1);
    WriteU32(bytes, 16, 48);
    WriteU32(bytes, 20, 1);
    WriteU32(bytes, 24, 96);
    WriteU32(bytes, 28, 3);
    WriteU32(bytes, 32, 112);
    WriteU32(bytes, 36, 160);
    WriteU32(bytes, 40, 1);
    WriteU32(bytes, 44, 176);
    WriteBounds(bytes, 48, maximum_x);
    WriteU32(bytes, 80, 1);
    WriteU32(bytes, 84, 160);
    WriteU16(bytes, 100, 0);
    WriteU16(bytes, 102, 1);
    WriteU16(bytes, 104, 2);
    WriteVertex(bytes, 112, 0.0F, 0.0F);
    WriteVertex(bytes, 128, maximum_x, 0.0F);
    WriteVertex(bytes, 144, 0.0F, 1.0F);
    WriteU32(bytes, 160, 0);
    return bytes;
}

void WriteVumMaterial(std::vector<std::byte>& bytes, const std::size_t offset,
    const std::vector<std::uint32_t>& name_indices)
{
    WriteText(bytes, offset, "MTRL");
    WriteU32(bytes, offset + 68U, 0xFFFFFFFFU);
    WriteU32(bytes, offset + 84U, 0xFFFFFFFFU);
    constexpr std::uint32_t inactive = 0xFFFFFFFFU;
    for (std::size_t slot = 0; slot < 3; ++slot)
    {
        WriteU32(bytes, offset + 56U + slot * 4U,
            slot < name_indices.size() ? name_indices[slot] : inactive);
        WriteU32(bytes, offset + 72U + slot * 4U, inactive);
    }
    if (name_indices.size() == 1)
        WriteU32(bytes, offset + 72U, 2);
    else if (name_indices.size() == 2)
    {
        WriteU32(bytes, offset + 72U, 2);
        WriteU32(bytes, offset + 76U, 11);
    }
    else
    {
        WriteU32(bytes, offset + 72U, 2);
        WriteU32(bytes, offset + 76U, 12);
        WriteU32(bytes, offset + 80U, 14);
    }
    WriteU32(bytes, offset + 88U, static_cast<std::uint32_t>(name_indices.size()));
}

std::vector<std::byte> MakeVumCatalog(const std::string_view first_name)
{
    constexpr std::uint32_t names_end = 132;
    constexpr std::uint32_t materials_end = 316;
    constexpr std::uint32_t payload_a = 368;
    constexpr std::uint32_t payload_b = 384;
    constexpr std::uint32_t primary_end = 432;
    constexpr std::uint32_t first_material = names_end;
    constexpr std::uint32_t second_material = names_end + 92U;
    constexpr std::uint32_t metadata_t = materials_end;
    constexpr std::uint32_t metadata_q = materials_end + 16U;
    constexpr std::uint32_t metadata_p = materials_end + 32U;

    if (first_name.size() != 8U)
        return {};
    std::vector<std::byte> bytes(448, std::byte{0});
    WriteText(bytes, 0, "VUMS");
    WriteU32(bytes, 4, 2);
    WriteU32(bytes, 12, 3);
    WriteU32(bytes, 16, 1);
    WriteU32(bytes, 20, 2);
    WriteU32(bytes, 24, 2);
    WriteU32(bytes, 28, 1);
    WriteU32(bytes, 80, names_end);
    WriteU32(bytes, 84, materials_end);
    WriteU32(bytes, 88, primary_end);
    WriteU32(bytes, 92, payload_a);
    WriteU32(bytes, 96, payload_b);
    WriteText(bytes, 112, first_name);
    WriteText(bytes, 121, "DETAIL.TDX");
    WriteVumMaterial(bytes, first_material, {0});
    WriteVumMaterial(bytes, second_material, {1, 0, 1});
    WriteU32(bytes, metadata_t + 8U, metadata_q);
    WriteU32(bytes, metadata_q + 4U, payload_a);
    WriteU32(bytes, payload_a + 4U, payload_b + 16U);
    WriteU32(bytes, metadata_q + 12U, payload_b + 32U);
    WriteU32(bytes, metadata_p, payload_b + 36U);
    WriteU32(bytes, metadata_p + 8U, payload_b + 40U);
    WriteU32(bytes, metadata_p + 12U, payload_b + 44U);
    std::fill(bytes.begin() + primary_end, bytes.end(), std::byte{0xA5});
    return bytes;
}

std::vector<std::byte> MakeCellHog(const std::string_view vum_name,
    const std::vector<std::byte>& vum_payload,
    const std::vector<HogMember>& spatial_members, const std::size_t trailing_zero_bytes = 11)
{
    std::vector<HogMember> members;
    members.reserve(spatial_members.size() + 1U);
    members.push_back(HogMember{.name = vum_name, .payload = vum_payload});
    members.insert(members.end(), spatial_members.begin(), spatial_members.end());
    return MakeHog(members, trailing_zero_bytes);
}

std::vector<std::byte> MakeSpatialDataHog(
    const std::vector<std::byte>& cell_a, const std::vector<std::byte>& cell_b)
{
    return MakeHog({HogMember{.name = "CeLlA.HoG", .payload = cell_a},
        HogMember{.name = "cElLb.hOg", .payload = cell_b}});
}

std::vector<std::byte> MakeSpatialPop()
{
    std::vector<std::byte> bytes;
    AppendU32(bytes, 70);
    AppendText(bytes, "TER:");
    AppendU32(bytes, 2);
    AppendU32(bytes, 4);
    AppendU32(bytes, 20);
    AppendText(bytes, "cElLb.VuM");
    bytes.push_back(std::byte{0});
    while (bytes.size() % 4U != 0)
        bytes.push_back(std::byte{0});
    AppendU32(bytes, 4);
    AppendU32(bytes, 10);
    AppendText(bytes, "CELLA.vum");
    bytes.push_back(std::byte{0});
    while (bytes.size() % 4U != 0)
        bytes.push_back(std::byte{0});
    AppendText(bytes, "GOB:");
    return bytes;
}

struct SpatialFixture
{
    std::vector<std::byte> col_a;
    std::vector<std::byte> col_b;
    std::vector<std::byte> vum_a;
    std::vector<std::byte> vum_b;
    std::vector<std::byte> cell_a;
    std::vector<std::byte> cell_b;
    std::vector<std::byte> data_hog;
    std::vector<std::byte> pop;
};

SpatialFixture MakeSpatialFixture()
{
    SpatialFixture fixture;
    fixture.col_a = MakeDirectLeafCol(1.0F, 3);
    fixture.col_b = MakeDirectLeafCol(2.0F, 5);
    fixture.vum_a = MakeVumCatalog("CELL.TDX");
    fixture.vum_b = MakeVumCatalog("BASE.TDX");
    fixture.cell_a = MakeCellHog("CeLlA.vUm", fixture.vum_a,
        {HogMember{.name = "aLpHa.CoL", .payload = fixture.col_a}});
    fixture.cell_b = MakeCellHog("cElLb.VuM", fixture.vum_b,
        {HogMember{.name = "BeTa.cOl", .payload = fixture.col_b}});
    fixture.data_hog = MakeSpatialDataHog(fixture.cell_a, fixture.cell_b);
    fixture.pop = MakeSpatialPop();
    return fixture;
}

bool WriteBytes(const std::filesystem::path& path, const std::span<const std::byte> bytes)
{
    std::ofstream output(path, std::ios::binary);
    if (!output)
        return false;
    if (!bytes.empty())
        output.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    return output.good();
}

bool WriteText(const std::filesystem::path& path, const std::string_view text)
{
    const auto* first = reinterpret_cast<const std::byte*>(text.data());
    return WriteBytes(path, std::span(first, text.size()));
}

bool MakeValidTree(const std::filesystem::path& root)
{
    std::error_code error;
    std::filesystem::create_directories(root / "GAMEDATA" / "MINSK", error);
    if (error)
        return false;
    std::filesystem::create_directories(root / "ZMEDIA", error);
    return !error &&
           WriteText(root / "SYSTEM.CNF",
               "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n") &&
           WriteText(root / "SCUS_972.64", "synthetic placeholder") &&
           WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG", MakeDataHog()) &&
           WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.POP", MakePop()) &&
           WriteBytes(root / "GAMEDATA" / "MINSK" / "TEX.HOG", MakeEmptyHog()) &&
           WriteBytes(root / "GAMEDATA" / "MINSK" / "MAPTEX.HOG", MakeEmptyHog()) &&
           WriteBytes(root / "ZMEDIA" / "ZMOVIES.HOG",
               MakeHog({HogMember{.name = kSyntheticOpeningMovieMember,
                   .payload = Bytes(kSyntheticOpeningMoviePayload)}}));
}

int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

void CheckStartupDiagnostic(const omega::runtime::ContentStartupError& error,
    const std::string_view expected_category, const std::string_view message)
{
    const auto diagnostic = omega::runtime::DescribeContentStartupError(error);
    Check(diagnostic && diagnostic->category == expected_category &&
              diagnostic->message == error.message &&
              diagnostic->message.data() == error.message.data(),
        message);
}

void RunContentStartupDiagnosticShapeTests()
{
    constexpr std::array codes{
        omega::runtime::ContentStartupErrorCode::InvalidOptions,
        omega::runtime::ContentStartupErrorCode::GameData,
        omega::runtime::ContentStartupErrorCode::LevelTextures,
        omega::runtime::ContentStartupErrorCode::DebugImage,
    };
    constexpr std::array<std::uint8_t, 4> required_nested_masks{0U, 1U, 2U, 0U};
    constexpr std::array<std::string_view, 4> expected_categories{
        "invalid-options",
        "missing-required-file",
        "invalid-reference",
        "debug-image",
    };

    for (std::size_t code_index = 0; code_index < codes.size(); ++code_index)
    {
        for (std::uint8_t nested_mask = 0U; nested_mask < 4U; ++nested_mask)
        {
            omega::runtime::ContentStartupError error{
                .code = codes[code_index],
                .message = "borrowed startup diagnostic",
            };
            if ((nested_mask & 1U) != 0U)
            {
                error.game_data_error.emplace();
                error.game_data_error->code =
                    omega::content::GameDataErrorCode::MissingRequiredFile;
            }
            if ((nested_mask & 2U) != 0U)
            {
                error.level_texture_error.emplace();
                error.level_texture_error->code =
                    omega::content::LevelTextureStoreErrorCode::InvalidReference;
            }

            const auto diagnostic = omega::runtime::DescribeContentStartupError(error);
            const bool should_succeed = nested_mask == required_nested_masks[code_index];
            Check(diagnostic.has_value() == should_succeed,
                "the startup diagnostic adapter accepts only the nested shape for its outer code");
            if (diagnostic)
            {
                Check(diagnostic->category == expected_categories[code_index] &&
                          diagnostic->message == error.message &&
                          diagnostic->message.data() == error.message.data(),
                    "a valid startup diagnostic borrows the outer message and stable category");
            }
            else
            {
                Check(diagnostic.error() ==
                          omega::runtime::ContentStartupDiagnosticErrorCode::
                              InconsistentRepresentation,
                    "an invalid startup diagnostic shape has the stable typed error");
            }
        }
    }

    omega::runtime::ContentStartupError empty_message{
        .code = omega::runtime::ContentStartupErrorCode::InvalidOptions,
    };
    const auto empty_message_diagnostic =
        omega::runtime::DescribeContentStartupError(empty_message);
    Check(!empty_message_diagnostic &&
              empty_message_diagnostic.error() ==
                  omega::runtime::ContentStartupDiagnosticErrorCode::
                      InconsistentRepresentation,
        "an empty outer startup message is rejected");

    omega::runtime::ContentStartupError invalid_outer{
        .code = static_cast<omega::runtime::ContentStartupErrorCode>(0xFFU),
        .message = "invalid outer code",
    };
    const auto invalid_outer_diagnostic =
        omega::runtime::DescribeContentStartupError(invalid_outer);
    Check(!invalid_outer_diagnostic &&
              invalid_outer_diagnostic.error() ==
                  omega::runtime::ContentStartupDiagnosticErrorCode::
                      InconsistentRepresentation &&
              omega::runtime::ContentStartupErrorCodeName(invalid_outer.code) == "unknown",
        "an unknown outer startup code is rejected despite its stable code-name fallback");

    omega::runtime::ContentStartupError invalid_game_data_code{
        .code = omega::runtime::ContentStartupErrorCode::GameData,
        .message = "unknown nested game-data code",
    };
    invalid_game_data_code.game_data_error.emplace();
    invalid_game_data_code.game_data_error->code =
        static_cast<omega::content::GameDataErrorCode>(0xFFU);
    const auto invalid_game_data_diagnostic =
        omega::runtime::DescribeContentStartupError(invalid_game_data_code);
    Check(!invalid_game_data_diagnostic &&
              invalid_game_data_diagnostic.error() ==
                  omega::runtime::ContentStartupDiagnosticErrorCode::
                      InconsistentRepresentation &&
              omega::content::GameDataErrorCodeName(
                  invalid_game_data_code.game_data_error->code) == "unknown",
        "an unknown nested game-data code is rejected despite its stable name fallback");

    omega::runtime::ContentStartupError invalid_level_texture_code{
        .code = omega::runtime::ContentStartupErrorCode::LevelTextures,
        .message = "unknown nested level-texture code",
    };
    invalid_level_texture_code.level_texture_error.emplace();
    invalid_level_texture_code.level_texture_error->code =
        static_cast<omega::content::LevelTextureStoreErrorCode>(0xFFU);
    const auto invalid_level_texture_diagnostic =
        omega::runtime::DescribeContentStartupError(invalid_level_texture_code);
    Check(!invalid_level_texture_diagnostic &&
              invalid_level_texture_diagnostic.error() ==
                  omega::runtime::ContentStartupDiagnosticErrorCode::
                      InconsistentRepresentation &&
              omega::content::LevelTextureStoreErrorCodeName(
                  invalid_level_texture_code.level_texture_error->code) == "unknown",
        "an unknown nested level-texture code is rejected despite its stable name fallback");

    const omega::runtime::ContentStartupError debug_image_error{
        .code = omega::runtime::ContentStartupErrorCode::DebugImage,
        .message = "synthetic debug-image failure",
    };
    CheckStartupDiagnostic(debug_image_error, "debug-image",
        "a direct debug-image startup error has a borrowed stable diagnostic");
}

template <typename Value>
void CheckError(const std::expected<Value, omega::content::GameDataError>& result,
    const omega::content::GameDataErrorCode code, const std::string_view message)
{
    Check(!result && result.error().code == code, message);
}

template <typename Value>
void CheckDecodeError(const std::expected<Value, omega::content::GameDataError>& result,
    const omega::asset::DecodeErrorCode code, const std::string_view message)
{
    Check(!result && result.error().code == omega::content::GameDataErrorCode::DecodeFailed &&
              result.error().decode_error && result.error().decode_error->code == code,
        message);
}

// Exact failure path: DecodeFailed + LimitExceeded and the specific decode detail message.
template <typename Value>
void CheckLimit(const std::expected<Value, omega::content::GameDataError>& result,
    const std::string_view detail, const std::string_view message)
{
    Check(!result && result.error().code == omega::content::GameDataErrorCode::DecodeFailed &&
              result.error().decode_error &&
              result.error().decode_error->code == omega::asset::DecodeErrorCode::LimitExceeded &&
              result.error().decode_error->message == detail,
        message);
}

std::expected<omega::asset::LevelSpatialIR, omega::content::GameDataError>
LoadSpatialWithLimits(const std::filesystem::path& root,
    const omega::asset::LevelManifestIR& manifest, const omega::asset::DecodeLimits limits,
    const std::uint64_t maximum_nested_hog_bytes = 64ULL * 1024ULL * 1024ULL)
{
    omega::content::GameDataServiceConfig config{.root = root};
    config.maximum_nested_hog_bytes = maximum_nested_hog_bytes;
    config.decode_limits = limits;
    auto service = omega::content::GameDataService::Open(std::move(config));
    if (!service)
        return std::unexpected(service.error());
    return service->LoadLevelSpatial(manifest);
}

std::expected<omega::asset::LevelMaterialCatalogsIR, omega::content::GameDataError>
LoadMaterialCatalogsWithLimits(const std::filesystem::path& root,
    const omega::asset::LevelManifestIR& manifest, const omega::asset::DecodeLimits limits,
    const std::uint64_t maximum_nested_hog_bytes = 64ULL * 1024ULL * 1024ULL)
{
    omega::content::GameDataServiceConfig config{.root = root};
    config.maximum_nested_hog_bytes = maximum_nested_hog_bytes;
    config.decode_limits = limits;
    auto service = omega::content::GameDataService::Open(std::move(config));
    if (!service)
        return std::unexpected(service.error());
    return service->LoadLevelMaterialCatalogs(manifest);
}

std::expected<omega::asset::LevelContentIR, omega::content::GameDataError>
LoadContentWithLimits(const std::filesystem::path& root,
    const omega::asset::LevelManifestIR& manifest, const omega::asset::DecodeLimits limits,
    const std::uint64_t maximum_nested_hog_bytes = 64ULL * 1024ULL * 1024ULL)
{
    omega::content::GameDataServiceConfig config{.root = root};
    config.maximum_nested_hog_bytes = maximum_nested_hog_bytes;
    config.decode_limits = limits;
    auto service = omega::content::GameDataService::Open(std::move(config));
    if (!service)
        return std::unexpected(service.error());
    return service->LoadLevelContent(manifest);
}

// Synchronous fixture owner: borrows root, owns each service and result, and removes only its
// two synthetic subtrees before returning. No shared state or thread affinity beyond Check().
void RunModelInspectionServiceLimitTests(const std::filesystem::path& root)
{
    using omega::content::GameDataErrorCode;
    using omega::content::GameDataService;
    using omega::content::GameDataServiceConfig;
    const auto level_root = root / "GAMEDATA" / "MODTEST";
    const auto common_root = root / "GAMEDATA" / "COMMON";
    {
        auto service = GameDataService::Open({.root = root});
        Check(service.has_value(), "model scope absence fixture opens");
        if (service)
        {
            CheckError(service->InspectCommonModels(), GameDataErrorCode::MissingRequiredFile,
                "absent common scope is unavailable");
            CheckError(service->InspectLevelModels("MODTEST"), GameDataErrorCode::MissingRequiredFile,
                "absent level scope is unavailable");
            CheckError(service->InspectLevelModels("../MODTEST"), GameDataErrorCode::InvalidLevelCode,
                "model inspection rejects invalid level codes");
        }
    }
    std::error_code error;
    std::filesystem::create_directories(level_root, error);
    Check(!error, "model level fixture directory is created");
    std::filesystem::create_directories(common_root, error);
    Check(!error && WriteText(level_root / "DATA.POP", "synthetic") &&
              WriteText(common_root / "README.TXT", "synthetic"),
        "present empty model scopes are created");
    {
        auto service = GameDataService::Open({.root = root});
        Check(service.has_value(), "empty model scope fixture opens");
        if (service)
        {
            const auto level = service->InspectLevelModels("modtest");
            const auto common = service->InspectCommonModels();
            Check(level && common && level->candidates == 0 && common->candidates == 0 &&
                      !level->truncated && !common->truncated,
                "present scopes with no models return complete empty inventories");
        }
    }
    // Same deterministic structural SKM envelope as the standalone model-member tests.
    std::vector<std::byte> model(160U, std::byte{0});
    model[0] = std::byte{2};
    model[1] = std::byte{3};
    model[2] = std::byte{4};
    model[3] = std::byte{1};
    model[4] = std::byte{5};
    model[5] = std::byte{2};
    for (const auto& scope : {level_root, common_root})
        Check(WriteBytes(scope / "A.SKM", model) && WriteBytes(scope / "B.SKM", model),
            "two model members are created per service scope");
    for (unsigned limit_case = 0; limit_case < 5U; ++limit_case)
    {
        GameDataServiceConfig config{.root = root};
        if (limit_case == 1U)
            config.decode_limits.maximum_input_bytes = model.size();
        else if (limit_case == 2U)
            config.decode_limits.maximum_input_bytes = 0;
        else if (limit_case == 3U)
            config.decode_limits.maximum_output_bytes = 0;
        else if (limit_case == 4U)
            config.decode_limits.maximum_items = 0;
        auto service = GameDataService::Open(std::move(config));
        Check(service.has_value(), "service with model inspection limits opens");
        if (!service)
            continue;
        for (const auto& inventory :
            {service->InspectLevelModels("MODTEST"), service->InspectCommonModels()})
        {
            Check(inventory.has_value(), "bounded model inspection returns an inventory");
            if (!inventory)
                continue;
            const auto expected_models = limit_case == 0U ? 2U : limit_case == 1U ? 1U : 0U;
            Check(inventory->skm == expected_models && inventory->truncated == (limit_case != 0U),
                "both service scopes enforce zero and cumulative tighter model limits");
        }
    }
    for (const auto& scope : {level_root, common_root})
        Check(WriteBytes(scope / "DATA.HOG", MakeHog({HogMember{"C.SKM", model}})),
            "nested model archive fixture is created");
    for (const bool deny_nesting : {false, true})
    {
        GameDataServiceConfig config{.root = root};
        config.maximum_nested_hog_bytes = 1U;
        if (deny_nesting)
            config.decode_limits.maximum_nesting_depth = 0;
        auto service = GameDataService::Open(std::move(config));
        Check(service.has_value(), "metadata-only archive inspection fixture opens");
        if (!service)
            continue;
        for (const auto& inventory :
            {service->InspectLevelModels("MODTEST"), service->InspectCommonModels()})
            Check(inventory && inventory->skm == (deny_nesting ? 2U : 3U) &&
                      inventory->truncated == deny_nesting &&
                      inventory->archive_skipped == (deny_nesting ? 1U : 0U),
                "service nesting limits tighten ranged inspection without a whole-HOG size cap");
    }
    const auto inner = MakeHog({HogMember{"N.SKM", model}});
    const auto outer = MakeHog({HogMember{"CHILD.HOG", inner}});
    const auto prefix_bytes = outer.size() - inner.size();
    for (const auto& scope : {level_root, common_root})
        Check(WriteBytes(scope / "DATA.HOG", outer), "nested inventory archive installed");
    for (unsigned which = 0; which != 3U; ++which)
    {
        GameDataServiceConfig config{.root = root};
        config.maximum_data_hog_bytes = prefix_bytes - (which == 1U ? 1U : 0U);
        config.maximum_nested_hog_bytes = inner.size() - (which == 2U ? 1U : 0U);
        auto service = GameDataService::Open(std::move(config));
        Check(service.has_value(), "bounded model service opens for both archive scopes");
        if (!service)
            continue;
        for (const auto& inventory :
            {service->InspectLevelModels("MODTEST"), service->InspectCommonModels()})
        {
            Check(inventory && inventory->skm == (which == 0U ? 3U : 2U) &&
                      inventory->truncated == (which != 0U) &&
                      inventory->archives == (which == 1U ? 1U : 2U) &&
                      inventory->archive_skipped == (which == 0U ? 0U : 1U) &&
                      inventory->archive_failures == 0U,
                "ranged model reads honor exact and one-short top directory and nested range limits");
        }
    }
    // A structurally valid SKAS envelope is always larger than the generic
    // 4096-byte per-string ceiling. Retain its fixed format limit by default.
    std::string envelope(5129U - (67U * 5U + 5U * 2U), 'X');
    for (unsigned line = 0; line < 67U; ++line)
        envelope += "K:V\r\n";
    for (unsigned blank = 0; blank < 5U; ++blank)
        envelope += "\r\n";
    envelope.append(3U, '\0');
    Check(envelope.size() == 5132U && WriteBytes(common_root / "ANIM.SKAS", Bytes(envelope)),
        "synthetic shared text envelope installed");
    for (const std::uint32_t text_limit : {4096U, 4095U, 5128U, 5129U})
    {
        GameDataServiceConfig config{.root = root};
        config.decode_limits.maximum_string_bytes = text_limit;
        auto service = GameDataService::Open(std::move(config));
        Check(service.has_value(), "shared model string budget fixture opens");
        if (!service)
            continue;
        const auto inventory = service->InspectCommonModels();
        const bool accepted = text_limit == 4096U || text_limit == 5129U;
        Check(inventory && inventory->skas == (accepted ? 1U : 0U) &&
                  inventory->truncated == !accepted && inventory->failed == (accepted ? 0U : 1U),
            "shared model string budgets preserve SKAS defaults and honor tighter limits");
    }
    std::filesystem::remove_all(level_root, error);
    Check(!error, "model level fixture is removed");
    std::filesystem::remove_all(common_root, error);
    Check(!error, "model common fixture is removed");
}

void RunSourceResolverTests(const std::filesystem::path& root)
{
    using Access = omega::content::GameDataServiceTestAccess;
    auto service = omega::content::GameDataService::Open({.root = root});
    Check(service.has_value(), "source resolver fixture service opens");
    if (!service)
        return;
    const auto binding = Access::Bind(*service);
    const auto game_path = std::string{"GAMEDATA/MINSK/DATA.HOG"};

    const auto locator_scratch = [](const omega::asset::SourceLocator& locator) {
        std::uint64_t bytes =
            sizeof(std::string) + sizeof(std::vector<std::string>) + locator.game_path.size() +
            locator.hog_entries.size() * sizeof(std::string);
        for (const auto& component : locator.hog_entries)
            bytes += component.size();
        return bytes;
    };
    const auto directory_scratch = [](const std::initializer_list<std::string_view> names) {
        using ScratchDirectory = std::unordered_map<std::string, const void*>;
        std::uint64_t bytes = names.size() *
            (sizeof(ScratchDirectory::value_type) + 3U * sizeof(void*));
        for (const auto name : names)
            bytes += name.size();
        return bytes;
    };

    const auto direct_hog = MakeDataHog();
    const omega::asset::SourceLocator direct_locator{.game_path = game_path};
    const std::uint64_t direct_locator_scratch = locator_scratch(direct_locator);
    auto direct_file = Access::Resolve(*service, binding, direct_locator);
    Check(direct_file && direct_file->terminal_bytes == direct_hog &&
              direct_file->ancestor_input_bytes == 0U &&
              direct_file->ancestor_directory_items == 0U &&
              direct_file->archive_depth == 0U &&
              direct_file->peak_scratch_bytes == direct_locator_scratch,
        "empty source chain returns the owned VFS file without charging a terminal parser");

    auto direct_scratch_limits = omega::asset::DecodeLimits{};
    direct_scratch_limits.maximum_scratch_bytes = direct_locator_scratch;
    Check(Access::Resolve(*service, binding, direct_locator, direct_scratch_limits).has_value(),
        "source resolver accepts the exact normalized-locator scratch limit");
    --direct_scratch_limits.maximum_scratch_bytes;
    const std::filesystem::path direct_hog_path =
        root / "GAMEDATA" / "MINSK" / "DATA.HOG";
    std::error_code direct_hog_error;
    const bool direct_hog_removed = std::filesystem::remove(
        direct_hog_path, direct_hog_error);
    Check(direct_hog_removed && !direct_hog_error,
        "direct source is removed after the service freezes its VFS mapping");
    if (direct_hog_removed && !direct_hog_error)
    {
        CheckDecodeError(Access::Resolve(
                             *service, binding, direct_locator, direct_scratch_limits),
            omega::asset::DecodeErrorCode::LimitExceeded,
            "source resolver rejects one below normalized-locator scratch before VFS I/O");
        Check(WriteBytes(direct_hog_path, direct_hog),
            "direct source is restored after scratch-ordering coverage");
    }

    auto direct_leaf = Access::Resolve(*service, binding, omega::asset::SourceLocator{
        .game_path = game_path,
        .hog_entries = {"cell.hog"},
    });
    Check(direct_leaf && direct_leaf->terminal_bytes == Bytes("xyz") &&
              direct_leaf->ancestor_input_bytes == direct_hog.size() &&
              direct_leaf->ancestor_directory_items == 1U &&
              direct_leaf->archive_depth == 0U,
        "direct source member charges one ancestor archive and excludes the terminal leaf");

    auto exact_limits = omega::asset::DecodeLimits{};
    exact_limits.maximum_input_bytes = direct_hog.size() + 3U;
    exact_limits.maximum_items = 1U;
    exact_limits.maximum_nesting_depth = 0U;
    Check(Access::Resolve(*service, binding, omega::asset::SourceLocator{
              .game_path = game_path,
              .hog_entries = {"CELL.HOG"},
          }, exact_limits)
              .has_value(),
        "direct source member accepts exact input, item, and depth limits");
    --exact_limits.maximum_input_bytes;
    CheckDecodeError(Access::Resolve(*service, binding, omega::asset::SourceLocator{
                         .game_path = game_path,
                         .hog_entries = {"CELL.HOG"},
                     }, exact_limits),
        omega::asset::DecodeErrorCode::LimitExceeded,
        "direct source member rejects a one-below cumulative input limit");
    exact_limits.maximum_input_bytes = direct_hog.size() + 3U;
    exact_limits.maximum_items = 0U;
    CheckDecodeError(Access::Resolve(*service, binding, omega::asset::SourceLocator{
                         .game_path = game_path,
                         .hog_entries = {"CELL.HOG"},
                     }, exact_limits),
        omega::asset::DecodeErrorCode::LimitExceeded,
        "direct source member rejects a one-below ancestor-directory item limit");

    const auto leaf_bytes = Bytes("resolved-leaf");
    const auto inner_hog = MakeHog({HogMember{
        .name = "SECRET-LEAF.BIN",
        .payload = leaf_bytes,
    }});
    const auto outer_hog = MakeHog({HogMember{
        .name = "InNeR.HoG",
        .payload = inner_hog,
    }});
    Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG", outer_hog),
        "nested source resolver fixture is written");

    auto terminal_container = Access::Resolve(*service, binding,
        omega::asset::SourceLocator{
            .game_path = game_path,
            .hog_entries = {"inner.hog"},
        });
    Check(terminal_container && terminal_container->terminal_bytes == inner_hog &&
              terminal_container->ancestor_input_bytes == outer_hog.size() &&
              terminal_container->ancestor_directory_items == 1U &&
              terminal_container->archive_depth == 0U,
        "a final locator component may return an owned nested container");

    auto terminal_cap_config = omega::content::GameDataServiceConfig{.root = root};
    terminal_cap_config.maximum_nested_hog_bytes = inner_hog.size() - 1U;
    auto terminal_cap_service =
        omega::content::GameDataService::Open(std::move(terminal_cap_config));
    Check(terminal_cap_service.has_value(), "terminal-container cap fixture service opens");
    if (terminal_cap_service)
    {
        const auto terminal_cap_binding = Access::Bind(*terminal_cap_service);
        CheckDecodeError(Access::Resolve(*terminal_cap_service, terminal_cap_binding,
                             omega::asset::SourceLocator{
                                 .game_path = game_path,
                                 .hog_entries = {"INNER.HOG"},
                             }),
            omega::asset::DecodeErrorCode::LimitExceeded,
            "terminal HOG member obeys the configured nested-container byte cap");
    }

    const omega::asset::SourceLocator nested_locator{
        .game_path = game_path,
        .hog_entries = {"inner.hog", "secret-leaf.bin"},
    };
    const std::uint64_t nested_resolver_scratch = locator_scratch(nested_locator) +
        std::max(directory_scratch({"InNeR.HoG"}),
            directory_scratch({"SECRET-LEAF.BIN"}));
    auto nested_leaf = Access::Resolve(*service, binding, nested_locator);
    Check(nested_leaf && nested_leaf->terminal_bytes == leaf_bytes &&
              nested_leaf->ancestor_input_bytes == outer_hog.size() + inner_hog.size() &&
              nested_leaf->ancestor_directory_items == 2U &&
              nested_leaf->archive_depth == 1U &&
              nested_leaf->peak_scratch_bytes == nested_resolver_scratch,
        "nested source resolution returns exact ancestor input, directory items, and depth");

    auto nested_scratch_limits = omega::asset::DecodeLimits{};
    nested_scratch_limits.maximum_scratch_bytes = nested_resolver_scratch;
    Check(Access::Resolve(*service, binding, nested_locator, nested_scratch_limits).has_value(),
        "nested source resolver accepts exact locator-plus-directory scratch");
    --nested_scratch_limits.maximum_scratch_bytes;
    CheckDecodeError(Access::Resolve(
                         *service, binding, nested_locator, nested_scratch_limits),
        omega::asset::DecodeErrorCode::LimitExceeded,
        "nested source resolver rejects one below peak sequential-directory scratch");

    auto nested_limits = omega::asset::DecodeLimits{};
    nested_limits.maximum_input_bytes =
        outer_hog.size() + inner_hog.size() + leaf_bytes.size();
    nested_limits.maximum_items = 2U;
    nested_limits.maximum_nesting_depth = 1U;
    Check(Access::Resolve(*service, binding, nested_locator, nested_limits).has_value(),
        "nested source resolution accepts exact cumulative limits");
    nested_limits.maximum_nesting_depth = 0U;
    CheckDecodeError(Access::Resolve(*service, binding, nested_locator, nested_limits),
        omega::asset::DecodeErrorCode::LimitExceeded,
        "nested source resolution rejects one-below depth before lookup");
    nested_limits.maximum_nesting_depth = 1U;
    --nested_limits.maximum_input_bytes;
    CheckDecodeError(Access::Resolve(*service, binding, nested_locator, nested_limits),
        omega::asset::DecodeErrorCode::LimitExceeded,
        "nested source resolution rejects one-below cumulative input");
    ++nested_limits.maximum_input_bytes;
    nested_limits.maximum_items = 1U;
    CheckDecodeError(Access::Resolve(*service, binding, nested_locator, nested_limits),
        omega::asset::DecodeErrorCode::LimitExceeded,
        "nested source resolution rejects one-below cumulative directory items");

    const auto colliding_hog = MakeHog({
        HogMember{.name = "Secret.bin", .payload = leaf_bytes},
        HogMember{.name = "SECRET.BIN", .payload = leaf_bytes},
    });
    Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG", colliding_hog),
        "normalized-collision source fixture is written");
    auto collision = Access::Resolve(*service, binding, omega::asset::SourceLocator{
        .game_path = game_path,
        .hog_entries = {"SECRET.BIN"},
    });
    CheckDecodeError(collision, omega::asset::DecodeErrorCode::DuplicateReference,
        "source resolver rejects a normalized archive-name collision");
    Check(!collision && collision.error().message.find("SECRET") == std::string::npos &&
              (!collision.error().decode_error ||
                  collision.error().decode_error->message.find("SECRET") == std::string::npos),
        "source resolver collision diagnostics do not echo member identity");

    Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG", direct_hog),
        "valid source resolver fixture is restored");
    auto foreign_service = omega::content::GameDataService::Open({.root = root});
    Check(foreign_service.has_value(), "foreign source resolver fixture service opens");
    if (foreign_service)
    {
        auto foreign = Access::Resolve(*foreign_service, binding,
            omega::asset::SourceLocator{.game_path = "MISSING/SECRET.HOG"});
        CheckError(foreign, omega::content::GameDataErrorCode::ForeignService,
            "foreign source binding is rejected before locator validation or I/O");
        Check(!foreign && foreign.error().message.find("MISSING") == std::string::npos &&
                  foreign.error().message.find("SECRET") == std::string::npos,
            "foreign-binding diagnostics do not echo locator identity");
    }

    auto move_source = omega::content::GameDataService::Open({.root = root});
    auto move_destination = omega::content::GameDataService::Open({.root = root});
    Check(move_source && move_destination, "move-identity resolver services open");
    if (move_source && move_destination)
    {
        const auto source_binding = Access::Bind(*move_source);
        const auto overwritten_binding = Access::Bind(*move_destination);
        *move_destination = std::move(*move_source);
        Check(Access::Resolve(*move_destination, source_binding,
                  omega::asset::SourceLocator{.game_path = game_path})
                  .has_value(),
            "service move-assignment preserves the moved source identity");
        CheckError(Access::Resolve(*move_destination, overwritten_binding,
                       omega::asset::SourceLocator{.game_path = game_path}),
            omega::content::GameDataErrorCode::ForeignService,
            "service move-assignment invalidates the overwritten destination identity");

        auto move_constructed = std::move(*move_destination);
        Check(Access::Resolve(move_constructed, source_binding,
                  omega::asset::SourceLocator{.game_path = game_path})
                  .has_value(),
            "service move construction preserves source identity");
    }
}

void AppendS16(std::vector<std::byte>& bytes, const std::int16_t value)
{
    const auto raw = static_cast<std::uint16_t>(value);
    bytes.push_back(static_cast<std::byte>(raw & 0xFFU));
    bytes.push_back(static_cast<std::byte>((raw >> 8U) & 0xFFU));
}

void AppendF32(std::vector<std::byte>& bytes, const float value)
{
    AppendU32(bytes, std::bit_cast<std::uint32_t>(value));
}

void AppendVifCode(
    std::vector<std::byte>& bytes, const std::uint8_t cmd, const std::uint8_t num)
{
    bytes.push_back(std::byte{0});
    bytes.push_back(std::byte{0});
    bytes.push_back(static_cast<std::byte>(num));
    bytes.push_back(static_cast<std::byte>(cmd));
}

void PadBytesTo(std::vector<std::byte>& bytes, const std::size_t alignment)
{
    while ((bytes.size() % alignment) != 0U)
        bytes.push_back(std::byte{0});
}

std::vector<std::byte> MakeVumWithVisualGeometry(const std::string_view first_name,
    const float anchor_a_x, const float anchor_b_x, const std::uint8_t vertex_count)
{
    constexpr std::uint32_t names_end = 132U;
    constexpr std::uint32_t materials_end = 316U;
    constexpr std::uint32_t payload_a = 368U;
    constexpr std::uint32_t payload_b = 384U;
    constexpr std::uint32_t first_material = names_end;
    constexpr std::uint32_t second_material = names_end + 92U;
    constexpr std::uint32_t metadata_t = materials_end;
    constexpr std::uint32_t metadata_q = materials_end + 16U;
    constexpr std::uint32_t metadata_p = materials_end + 32U;

    if (first_name.size() != 8U || vertex_count < 3U)
        return {};

    std::vector<std::byte> vif_bytes;
    // V4-32 anchor box (cmd 0x6C, num=2)
    AppendVifCode(vif_bytes, 0x6CU, 2U);
    AppendF32(vif_bytes, anchor_a_x);
    AppendF32(vif_bytes, -2.0F);
    AppendF32(vif_bytes, -1.0F);
    AppendF32(vif_bytes, 1.0F);
    AppendF32(vif_bytes, anchor_b_x);
    AppendF32(vif_bytes, 2.0F);
    AppendF32(vif_bytes, 1.0F);
    AppendF32(vif_bytes, 1.0F);

    // V3-16 signed box-fraction positions (cmd 0x69)
    AppendVifCode(vif_bytes, 0x69U, vertex_count);
    for (std::uint8_t index = 0U; index < vertex_count; ++index)
    {
        std::int16_t sample = 0;
        if (index == 1U)
            sample = 32767;
        else if (index == 2U)
            sample = -32768;
        else if (index == 3U)
            sample = 16384;
        AppendS16(vif_bytes, sample);
        AppendS16(vif_bytes, sample);
        AppendS16(vif_bytes, sample);
    }
    PadBytesTo(vif_bytes, 4U);

    // V3-8 diffuse colors (cmd 0x6A)
    AppendVifCode(vif_bytes, 0x6AU, vertex_count);
    for (std::uint8_t index = 0U; index < vertex_count; ++index)
    {
        vif_bytes.push_back(std::byte{255});
        vif_bytes.push_back(std::byte{128});
        vif_bytes.push_back(std::byte{64});
    }
    PadBytesTo(vif_bytes, 4U);

    // V2-16 UVs (cmd 0x65)
    AppendVifCode(vif_bytes, 0x65U, vertex_count);
    for (std::uint8_t index = 0U; index < vertex_count; ++index)
    {
        AppendS16(vif_bytes, static_cast<std::int16_t>(index == 0U ? 4096 : 2048));
        AppendS16(vif_bytes, static_cast<std::int16_t>(index == 0U ? 2048 : 1024));
    }
    PadBytesTo(vif_bytes, 16U);

    const std::uint32_t primary_end = payload_b + static_cast<std::uint32_t>(vif_bytes.size());
    std::vector<std::byte> bytes(primary_end + 16U, std::byte{0});
    WriteText(bytes, 0U, "VUMS");
    WriteU32(bytes, 4U, 2U);
    WriteU32(bytes, 12U, 3U);
    WriteU32(bytes, 16U, 1U);
    WriteU32(bytes, 20U, 2U);
    WriteU32(bytes, 24U, 2U);
    WriteU32(bytes, 28U, 1U);
    WriteU32(bytes, 80U, names_end);
    WriteU32(bytes, 84U, materials_end);
    WriteU32(bytes, 88U, primary_end);
    WriteU32(bytes, 92U, payload_a);
    WriteU32(bytes, 96U, payload_b);
    WriteText(bytes, 112U, first_name);
    WriteText(bytes, 121U, "DETAIL.TDX");
    WriteVumMaterial(bytes, first_material, {0U});
    WriteVumMaterial(bytes, second_material, {1U, 0U, 1U});
    WriteU32(bytes, metadata_t + 8U, metadata_q);
    WriteU32(bytes, metadata_q + 4U, payload_a);
    WriteU32(bytes, payload_a + 4U, payload_b + 16U);
    WriteU32(bytes, metadata_q + 12U, primary_end - 16U);
    WriteU32(bytes, metadata_p, primary_end - 12U);
    WriteU32(bytes, metadata_p + 8U, primary_end - 8U);
    WriteU32(bytes, metadata_p + 12U, primary_end - 4U);
    std::ranges::copy(vif_bytes, bytes.begin() + static_cast<std::ptrdiff_t>(payload_b));
    std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(primary_end), bytes.end(),
        std::byte{0xA5});
    return bytes;
}

std::vector<std::byte> MakeVumWithCustomVif(
    const std::string_view first_name, std::vector<std::byte> vif_bytes)
{
    constexpr std::uint32_t names_end = 132U;
    constexpr std::uint32_t materials_end = 316U;
    constexpr std::uint32_t payload_a = 368U;
    constexpr std::uint32_t payload_b = 384U;
    constexpr std::uint32_t first_material = names_end;
    constexpr std::uint32_t second_material = names_end + 92U;
    constexpr std::uint32_t metadata_t = materials_end;
    constexpr std::uint32_t metadata_q = materials_end + 16U;
    constexpr std::uint32_t metadata_p = materials_end + 32U;

    if (first_name.size() != 8U)
        return {};
    if (vif_bytes.size() < 48U)
        vif_bytes.resize(48U, std::byte{0});
    PadBytesTo(vif_bytes, 16U);

    const std::uint32_t primary_end = payload_b + static_cast<std::uint32_t>(vif_bytes.size());
    std::vector<std::byte> bytes(primary_end + 16U, std::byte{0});
    WriteText(bytes, 0U, "VUMS");
    WriteU32(bytes, 4U, 2U);
    WriteU32(bytes, 12U, 3U);
    WriteU32(bytes, 16U, 1U);
    WriteU32(bytes, 20U, 2U);
    WriteU32(bytes, 24U, 2U);
    WriteU32(bytes, 28U, 1U);
    WriteU32(bytes, 80U, names_end);
    WriteU32(bytes, 84U, materials_end);
    WriteU32(bytes, 88U, primary_end);
    WriteU32(bytes, 92U, payload_a);
    WriteU32(bytes, 96U, payload_b);
    WriteText(bytes, 112U, first_name);
    WriteText(bytes, 121U, "DETAIL.TDX");
    WriteVumMaterial(bytes, first_material, {0U});
    WriteVumMaterial(bytes, second_material, {1U, 0U, 1U});
    WriteU32(bytes, metadata_t + 8U, metadata_q);
    WriteU32(bytes, metadata_q + 4U, payload_a);
    WriteU32(bytes, payload_a + 4U, payload_b + 16U);
    WriteU32(bytes, metadata_q + 12U, primary_end - 16U);
    WriteU32(bytes, metadata_p, primary_end - 12U);
    WriteU32(bytes, metadata_p + 8U, primary_end - 8U);
    WriteU32(bytes, metadata_p + 12U, primary_end - 4U);
    std::ranges::copy(vif_bytes, bytes.begin() + static_cast<std::ptrdiff_t>(payload_b));
    std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(primary_end), bytes.end(),
        std::byte{0xA5});
    return bytes;
}

std::vector<std::byte> MakeMultiCellPop(
    const std::initializer_list<std::string_view> vum_names)
{
    std::vector<std::byte> bytes;
    AppendU32(bytes, 70U);
    AppendText(bytes, "TER:");
    AppendU32(bytes, static_cast<std::uint32_t>(vum_names.size()));
    std::uint32_t observed_index = 10U;
    for (const std::string_view vum_name : vum_names)
    {
        AppendU32(bytes, 4U);
        AppendU32(bytes, observed_index);
        observed_index += 10U;
        AppendText(bytes, vum_name);
        bytes.push_back(std::byte{0});
        while ((bytes.size() % 4U) != 0U)
            bytes.push_back(std::byte{0});
    }
    AppendText(bytes, "GOB:");
    return bytes;
}

void AppendPopNpcRecord(std::vector<std::byte>& bytes, const std::uint32_t id,
    const std::string_view model, const float x, const float y, const float z)
{
    const std::size_t record_start = bytes.size();
    AppendU32(bytes, 12U);
    AppendU32(bytes, id);
    AppendText(bytes, model);
    bytes.push_back(std::byte{0});
    while (((bytes.size() - record_start) % 4U) != 0U)
        bytes.push_back(std::byte{0});
    AppendU32(bytes, 0xFFFFFF00U);
    AppendU32(bytes, 200U);
    AppendU32(bytes, 100U);
    AppendF32(bytes, x);
    AppendF32(bytes, y);
    AppendF32(bytes, z);
    AppendF32(bytes, 0.0F);
    AppendF32(bytes, 0.0F);
    AppendF32(bytes, 0.0F);
    AppendF32(bytes, 1.0F);
}

void AppendPopNodRecord(std::vector<std::byte>& bytes, const std::uint32_t id,
    const float x, const float y, const float z,
    const std::vector<std::pair<std::uint32_t, std::uint32_t>>& links)
{
    AppendU32(bytes, 12U);
    AppendU32(bytes, id);
    AppendU32(bytes, 0U);
    AppendU32(bytes, 0U);
    AppendF32(bytes, x);
    AppendF32(bytes, y);
    AppendF32(bytes, z);
    for (int index = 0; index < 6; ++index)
        AppendF32(bytes, 0.0F);
    AppendU32(bytes, static_cast<std::uint32_t>(links.size()));
    for (const auto& [neighbor, weight] : links)
    {
        AppendU32(bytes, neighbor);
        AppendU32(bytes, weight);
    }
}

std::vector<std::byte> MakeIsoPopWithGameObjects()
{
    std::vector<std::byte> bytes = MakeSpatialPop();
    AppendText(bytes, "NPC:");
    AppendU32(bytes, 2U);
    AppendPopNpcRecord(bytes, 0x1001U, "guard_a.mdl", 12.0F, 24.0F, 36.0F);
    AppendPopNpcRecord(bytes, 0x1002U, "officer.mdl", -4.0F, 8.0F, -2.0F);
    AppendText(bytes, "WPN:");
    AppendU32(bytes, 0U);
    AppendText(bytes, "NOD:");
    AppendU32(bytes, 2U);
    AppendPopNodRecord(bytes, 100U, 1.0F, 2.0F, 3.0F, {{1U, 50U}});
    AppendPopNodRecord(bytes, 101U, 10.0F, 20.0F, 30.0F, {{0U, 75U}});
    AppendText(bytes, "GEN:");
    AppendU32(bytes, 0U);
    AppendText(bytes, "BOX:");
    AppendU32(bytes, 5U);
    return bytes;
}

std::vector<std::byte> MakeSyntheticVag(
    const std::uint8_t flags, const std::uint8_t nibble_byte)
{
    std::vector<std::byte> bytes(48U + 16U, std::byte{0});
    bytes[0] = std::byte{'V'};
    bytes[1] = std::byte{'A'};
    bytes[2] = std::byte{'G'};
    bytes[3] = std::byte{'p'};
    bytes[0x0FU] = std::byte{16};
    bytes[0x12U] = std::byte{0x56};
    bytes[0x13U] = std::byte{0x22};
    bytes[48U] = std::byte{0x04};
    bytes[49U] = static_cast<std::byte>(flags);
    for (std::size_t index = 0U; index < 14U; ++index)
        bytes[50U + index] = static_cast<std::byte>(nibble_byte);
    return bytes;
}

constexpr std::size_t kTestIsoSectorBytes = 2048U;

struct SyntheticIsoFile
{
    std::string name;
    std::vector<std::byte> payload;
};

struct SyntheticIsoDir
{
    std::string name;
    std::vector<SyntheticIsoFile> files;
    std::vector<SyntheticIsoDir> subdirs;
};

void WriteIsoBothEndianU16(
    std::vector<std::byte>& bytes, const std::size_t offset, const std::uint16_t value)
{
    bytes[offset] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::byte>(value & 0xFFU);
}

void WriteIsoBothEndianU32(
    std::vector<std::byte>& bytes, const std::size_t offset, const std::uint32_t value)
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

std::size_t IsoRecordLength(const std::size_t identifier_length) noexcept
{
    return 33U + identifier_length + ((identifier_length % 2U) == 0U ? 1U : 0U);
}

void AdvanceIsoDirectoryCursor(std::size_t& cursor, const std::size_t record_length) noexcept
{
    const std::size_t offset_in_sector = cursor % kTestIsoSectorBytes;
    if (offset_in_sector + record_length > kTestIsoSectorBytes)
        cursor += kTestIsoSectorBytes - offset_in_sector;
}

void WriteIsoDirectoryRecord(std::vector<std::byte>& image, std::size_t& cursor,
    const std::uint32_t extent_sector, const std::uint32_t data_length,
    const bool is_directory, const std::span<const std::byte> identifier)
{
    const std::size_t record_length = IsoRecordLength(identifier.size());
    AdvanceIsoDirectoryCursor(cursor, record_length);
    const std::size_t start = cursor;
    image[start] = static_cast<std::byte>(record_length);
    WriteIsoBothEndianU32(image, start + 2U, extent_sector);
    WriteIsoBothEndianU32(image, start + 10U, data_length);
    image[start + 25U] = is_directory ? std::byte{0x02} : std::byte{0};
    WriteIsoBothEndianU16(image, start + 28U, 1U);
    image[start + 32U] = static_cast<std::byte>(identifier.size());
    std::ranges::copy(identifier, image.begin() + static_cast<std::ptrdiff_t>(start + 33U));
    cursor += record_length;
}

std::vector<std::byte> BuildSyntheticIso9660Image(const SyntheticIsoDir& root)
{
    struct FlatDir
    {
        const SyntheticIsoDir* spec = nullptr;
        std::size_t parent_index = 0U;
        std::vector<std::size_t> child_dir_indices;
        std::vector<std::size_t> child_file_indices;
        std::uint32_t extent_sector = 0U;
        std::uint32_t data_length = 0U;
    };
    struct FlatFile
    {
        const SyntheticIsoFile* spec = nullptr;
        std::uint32_t extent_sector = 0U;
    };

    std::vector<FlatDir> dirs;
    std::vector<FlatFile> files;
    const auto flatten = [&](const auto& self, const SyntheticIsoDir& dir,
                             const std::size_t parent_index) -> std::size_t {
        const std::size_t my_index = dirs.size();
        dirs.push_back(FlatDir{
            .spec = &dir,
            .parent_index = parent_index,
            .child_dir_indices = {},
            .child_file_indices = {},
            .extent_sector = 0U,
            .data_length = 0U,
        });
        for (const auto& file : dir.files)
        {
            const std::size_t file_index = files.size();
            files.push_back(FlatFile{.spec = &file, .extent_sector = 0U});
            dirs[my_index].child_file_indices.push_back(file_index);
        }
        for (const auto& sub : dir.subdirs)
        {
            const std::size_t sub_index = self(self, sub, my_index);
            dirs[my_index].child_dir_indices.push_back(sub_index);
        }
        return my_index;
    };
    flatten(flatten, root, 0U);

    std::uint32_t next_sector = 18U;
    for (auto& dir : dirs)
    {
        std::size_t cursor = 0U;
        cursor += IsoRecordLength(1U);
        cursor += IsoRecordLength(1U);
        for (const std::size_t file_index : dir.child_file_indices)
        {
            const std::size_t rec = IsoRecordLength(files[file_index].spec->name.size() + 2U);
            AdvanceIsoDirectoryCursor(cursor, rec);
            cursor += rec;
        }
        for (const std::size_t child_index : dir.child_dir_indices)
        {
            const std::size_t rec = IsoRecordLength(dirs[child_index].spec->name.size());
            AdvanceIsoDirectoryCursor(cursor, rec);
            cursor += rec;
        }
        const std::size_t sectors =
            std::max<std::size_t>(1U, (cursor + kTestIsoSectorBytes - 1U) / kTestIsoSectorBytes);
        dir.extent_sector = next_sector;
        dir.data_length = static_cast<std::uint32_t>(sectors * kTestIsoSectorBytes);
        next_sector += static_cast<std::uint32_t>(sectors);
    }
    for (auto& file : files)
    {
        const std::size_t sectors = std::max<std::size_t>(
            1U, (file.spec->payload.size() + kTestIsoSectorBytes - 1U) / kTestIsoSectorBytes);
        file.extent_sector = next_sector;
        next_sector += static_cast<std::uint32_t>(sectors);
    }

    const std::uint32_t volume_sectors = next_sector;
    std::vector<std::byte> image(
        static_cast<std::size_t>(volume_sectors) * kTestIsoSectorBytes, std::byte{0});

    constexpr std::array<std::byte, 5> signature{
        std::byte{'C'}, std::byte{'D'}, std::byte{'0'}, std::byte{'0'}, std::byte{'1'}};
    const std::size_t primary = 16U * kTestIsoSectorBytes;
    image[primary] = std::byte{1};
    std::ranges::copy(signature, image.begin() + static_cast<std::ptrdiff_t>(primary + 1U));
    image[primary + 6U] = std::byte{1};
    WriteIsoBothEndianU32(image, primary + 80U, volume_sectors);
    WriteIsoBothEndianU16(image, primary + 120U, 1U);
    WriteIsoBothEndianU16(image, primary + 124U, 1U);
    WriteIsoBothEndianU16(image, primary + 128U, static_cast<std::uint16_t>(kTestIsoSectorBytes));
    image[primary + 881U] = std::byte{1};
    constexpr std::array<std::byte, 1> current_dir_id{std::byte{0}};
    constexpr std::array<std::byte, 1> parent_dir_id{std::byte{1}};
    std::size_t root_descriptor_cursor = primary + 156U;
    WriteIsoDirectoryRecord(image, root_descriptor_cursor, dirs[0].extent_sector,
        dirs[0].data_length, true, current_dir_id);

    const std::size_t terminator = 17U * kTestIsoSectorBytes;
    image[terminator] = std::byte{0xFF};
    std::ranges::copy(signature, image.begin() + static_cast<std::ptrdiff_t>(terminator + 1U));
    image[terminator + 6U] = std::byte{1};

    for (const auto& dir : dirs)
    {
        std::size_t cursor = static_cast<std::size_t>(dir.extent_sector) * kTestIsoSectorBytes;
        const auto& parent = dirs[dir.parent_index];
        WriteIsoDirectoryRecord(
            image, cursor, dir.extent_sector, dir.data_length, true, current_dir_id);
        WriteIsoDirectoryRecord(
            image, cursor, parent.extent_sector, parent.data_length, true, parent_dir_id);
        for (const std::size_t file_index : dir.child_file_indices)
        {
            const std::string iso_name = files[file_index].spec->name + ";1";
            WriteIsoDirectoryRecord(image, cursor, files[file_index].extent_sector,
                static_cast<std::uint32_t>(files[file_index].spec->payload.size()), false,
                std::as_bytes(std::span(iso_name.data(), iso_name.size())));
        }
        for (const std::size_t child_index : dir.child_dir_indices)
        {
            const std::string& sub_name = dirs[child_index].spec->name;
            WriteIsoDirectoryRecord(image, cursor, dirs[child_index].extent_sector,
                dirs[child_index].data_length, true,
                std::as_bytes(std::span(sub_name.data(), sub_name.size())));
        }
    }
    for (const auto& file : files)
    {
        if (!file.spec->payload.empty())
        {
            const std::size_t offset =
                static_cast<std::size_t>(file.extent_sector) * kTestIsoSectorBytes;
            std::ranges::copy(
                file.spec->payload, image.begin() + static_cast<std::ptrdiff_t>(offset));
        }
    }
    return image;
}

void RunLevelAudioCueTests(const std::int64_t nonce)
{
    using omega::content::GameDataService;
    using omega::content::GameDataErrorCode;
    using omega::asset::MonoPcm16IR;

    // This is the previous app's selection policy, intentionally independent of
    // IsShortLevelAudioCue and of the new incremental discovery implementation.
    const auto short_cue = [](const MonoPcm16IR& pcm) {
        return pcm.sample_rate_hz != 0U && !pcm.samples.empty() &&
               static_cast<std::uint64_t>(pcm.samples.size()) * 20ULL <=
                   static_cast<std::uint64_t>(pcm.sample_rate_hz) * 9ULL;
    };
    MonoPcm16IR boundary{.sample_rate_hz = 20U, .samples = std::vector<std::int16_t>(9U)};
    Check(omega::content::IsShortLevelAudioCue(boundary),
        "cue eligibility includes exactly 0.45 seconds");
    boundary.samples.push_back(0);
    Check(!omega::content::IsShortLevelAudioCue(boundary),
        "cue eligibility excludes the first sample beyond 0.45 seconds");
    boundary.samples.clear();
    Check(!omega::content::IsShortLevelAudioCue(boundary),
        "cue eligibility excludes empty PCM");
    boundary.samples.push_back(0);
    boundary.sample_rate_hz = 0U;
    Check(!omega::content::IsShortLevelAudioCue(boundary),
        "cue eligibility excludes zero sample rate");

    const auto root = std::filesystem::temp_directory_path() /
        ("openomega-audio-cues-" + std::to_string(nonce));
    Check(MakeValidTree(root), "cue discovery synthetic tree is created");
    // Long clips differ only by their ADPCM nibble byte, so each decodes to distinct samples while
    // keeping identical sizes and item counts for the budget-boundary tests.
    const auto long_vag_with = [](const std::uint8_t nibble_byte) {
        // Repeat the existing one-frame synthetic fixture, using the same
        // 48-byte header / 16-byte frame layout as vag_adpcm_decoder_tests.
        const auto frame = MakeSyntheticVag(0x02U, nibble_byte);
        auto bytes = frame;
        constexpr std::uint32_t frame_count = 355U;
        for (std::uint32_t i = 1U; i < frame_count; ++i)
            bytes.insert(bytes.end(), frame.begin() + 48, frame.end());
        constexpr std::uint32_t payload_bytes = frame_count * 16U;
        for (unsigned i = 0U; i < 4U; ++i)
            bytes[0x0CU + i] = static_cast<std::byte>(payload_bytes >> (24U - i * 8U));
        return bytes;
    };
    const auto long_vag = long_vag_with(0x31U);
    const auto make_files = [&](const std::size_t count,
                                const std::initializer_list<std::size_t> eligible) {
        std::vector<SyntheticIsoFile> files;
        files.reserve(count);
        for (std::size_t i = 0U; i < count; ++i)
        {
            const auto number = std::to_string(1000U + i);
            const bool is_short = std::ranges::find(eligible, i) != eligible.end();
            files.push_back({.name = "A" + number + ".VAG",
                .payload = is_short ? MakeSyntheticVag(static_cast<std::uint8_t>(i % 8U),
                                          static_cast<std::uint8_t>(0x11U + i % 64U))
                                    : long_vag_with(static_cast<std::uint8_t>(0x11U + i))});
        }
        return files;
    };
    const auto as_hog = [](const std::vector<SyntheticIsoFile>& files) {
        std::vector<HogMember> members;
        for (const auto& file : files)
            members.push_back({.name = file.name, .payload = file.payload});
        return MakeHog(members);
    };
    const auto install = [&](const std::string_view level,
                             const std::vector<SyntheticIsoFile>& files) {
        const auto directory = root / "GAMEDATA" / level;
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        Check(!error, "cue discovery level directory is created");
        for (const auto& file : files)
            Check(WriteBytes(directory / file.name, file.payload),
                "cue discovery synthetic audio file is written");
    };
    install("EMPTY", {{.name = "EMPTY.BIN", .payload = Bytes("empty")}});
    install("EIGHT", make_files(8U, {}));
    install("NINE", make_files(9U, {}));
    install("EXACT32", make_files(32U, {}));
    install("THIRTY3", make_files(33U, {}));
    install("EXACT128", make_files(128U, {}));
    install("CEILING", make_files(129U, {}));
    install("MIXED", make_files(5U, {1U, 4U}));
    install("TWOEARLY", make_files(40U, {0U, 7U}));
    install("TWOLATE", make_files(40U, {8U, 9U}));
    install("MANY", make_files(20U, {0U, 8U, 9U, 10U, 11U, 12U, 13U, 14U, 15U, 16U}));
    auto preview_limit = make_files(70U, {});
    for (std::size_t i = 32U; i < preview_limit.size(); ++i)
        preview_limit[i].payload = MakeSyntheticVag(0x02U, static_cast<std::uint8_t>(0x80U + i));
    install("PREVIEW", preview_limit);
    install("ONE", make_files(33U, {0U}));

    auto trailing = make_files(2U, {0U, 1U});
    auto top = make_files(8U, {});
    top.push_back({.name = "Z_AFTER.HOG", .payload = as_hog(trailing)});
    install("TOPPROBE", top);
    auto nested = make_files(8U, {});
    nested.push_back({.name = "Z_INNER.HOG", .payload = as_hog(trailing)});
    install("NESTPROB", {{.name = "A_OUTER.HOG", .payload = as_hog(nested)}});
    auto quiet = make_files(8U, {});
    quiet.push_back({.name = "Z_QUIET.HOG", .payload = MakeHog({
        {.name = "INNER.HOG", .payload = MakeHog({{.name = "NO.BIN", .payload = Bytes("ok")}})}})});
    install("QUIET", quiet);
    // Use the same prefix as Z_QUIET.HOG so ordering is explicit on both
    // sides of the archive even with ASCII punctuation in the filenames.
    quiet.push_back({.name = "Z_NEXT.VAG", .payload = trailing.front().payload});
    install("BEFORE", quiet);
    quiet.back().name = "Z_TAIL.VAG";
    install("GAP", quiet);

    // A top-level archive of clips followed by a direct clip later in sort order.
    const auto short_file = [](std::string name, const std::uint8_t flags,
                               const std::uint8_t nibble_byte) {
        return SyntheticIsoFile{.name = std::move(name),
            .payload = MakeSyntheticVag(flags, nibble_byte)};
    };
    install("TOPCLIPS", {
        {.name = "B_CLIPS.HOG", .payload = as_hog({short_file("A1.VAG", 0x00U, 0x51U),
             short_file("A2.VAG", 0x01U, 0x52U), short_file("A3.VAG", 0x02U, 0x53U)})},
        short_file("C_LATE.VAG", 0x03U, 0x54U)});
    // A nested archive that sorts between two clips of its parent archive.
    install("NESTMID", {{.name = "A_OUTER.HOG", .payload = as_hog({
        short_file("A1000.VAG", 0x00U, 0x61U),
        {.name = "M_INNER.HOG", .payload = as_hog({short_file("B1.VAG", 0x01U, 0x62U),
             short_file("B2.VAG", 0x02U, 0x63U)})},
        short_file("Z1000.VAG", 0x03U, 0x64U)})}});
    // Index-mode limit fixtures. Every archive here has a 48-byte directory prefix.
    const auto simple_hog = [&] {
        return as_hog({short_file("A.VAG", 0x00U, 0x71U)});
    };
    const auto nested_hog = [&] {
        return as_hog({{.name = "N.HOG", .payload = simple_hog()}});
    };
    install("HOGDIR1", {{.name = "A.HOG", .payload = simple_hog()}});
    install("HOGNEST", {{.name = "A.HOG", .payload = nested_hog()}});
    // Equal-length names keep the per-entry listing charge identical.
    install("HOGSCR1", {{.name = "A.HOG", .payload = simple_hog()}});
    install("HOGSCR2", {{.name = "A.HOG", .payload = nested_hog()}});

    auto corrupt = make_files(11U, {0U, 8U, 9U});
    corrupt.back().payload = Bytes("bad-vag");
    install("FAIL10", corrupt);
    corrupt = make_files(35U, {});
    corrupt.back().payload = Bytes("bad-vag");
    install("FAIL34", corrupt);
    install("FAIL0", {{.name = "A.VAG", .payload = Bytes("bad-vag")}});

    const auto compare = [&](const GameDataService& service, const std::string_view level,
                             const std::uint32_t expected_examined,
                             const std::uint32_t expected_eligible,
                             const bool expected_truncated, const bool expected_failed,
                             const std::uint32_t expected_decoded) {
        auto reference = service.LoadLevelAudioClips(level, 8U);
        Check(reference.has_value(), "cue reference initial catalog succeeds");
        if (!reference)
            return;
        auto eligible = [&] {
            return static_cast<std::uint32_t>(std::count_if(reference->clips.begin(),
                reference->clips.end(), [&](const auto& entry) { return short_cue(entry.pcm); }));
        };
        bool failed = false;
        for (const std::size_t limit : {32U, 128U})
        {
            if (!reference->truncated_by_max_clips || eligible() >= 2U)
                break;
            auto expanded = service.LoadLevelAudioClips(level, limit);
            if (!expanded)
            {
                failed = true;
                break;
            }
            reference = std::move(expanded);
        }
        const auto examined = static_cast<std::uint32_t>(reference->clips.size());
        const auto eligible_count = eligible();
        std::vector<MonoPcm16IR> retained;
        for (const auto& entry : reference->clips)
        {
            if ((failed || (examined > 8U && eligible_count > 0U)) && !short_cue(entry.pcm))
                continue;
            if (retained.size() < 8U)
                retained.push_back(entry.pcm);
        }
        Check(examined == expected_examined && eligible_count == expected_eligible &&
                  reference->truncated_by_max_clips == expected_truncated && failed == expected_failed,
            "cue reference reaches the expected checkpoint: " + std::string(level));
        auto actual = service.LoadLevelAudioCues(level);
        Check(actual.has_value(), "incremental cue discovery succeeds: " + std::string(level));
        if (!actual)
            return;
        Check(actual->examined == examined && actual->eligible == eligible_count &&
                  actual->truncated == reference->truncated_by_max_clips && actual->read_failed == failed,
            "cue discovery preserves reference counts and flags: " + std::string(level));
        Check(actual->clips == retained,
            "cue discovery preserves ordered samples, rates and frame flags: " + std::string(level));
        Check(actual->decoded == expected_decoded,
            "cue discovery counts each successful decoder call once: " + std::string(level));
        auto previews = service.LoadLevelAudioPreviews(level);
        Check(previews && previews->examined == actual->examined &&
                  previews->eligible == actual->eligible && previews->decoded == actual->decoded &&
                  previews->read_failed == actual->read_failed && previews->truncated == actual->truncated,
            "preview retention leaves scan boundaries and rollback unchanged: " + std::string(level));
        std::vector<MonoPcm16IR> short_only;
        for (const auto& entry : reference->clips)
            if (short_cue(entry.pcm) && short_only.size() < 32U)
                short_only.push_back(entry.pcm);
        Check(previews && previews->clips == short_only,
            "preview retains only short clips in source order with exact samples: " + std::string(level));
    };
    auto service = GameDataService::Open({.root = root});
    Check(service.has_value(), "cue discovery service opens");
    if (service)
    {
        compare(*service, "EMPTY", 0U, 0U, false, false, 0U);
        compare(*service, "EIGHT", 8U, 0U, false, false, 8U);
        compare(*service, "NINE", 9U, 0U, false, false, 9U);
        compare(*service, "EXACT32", 32U, 0U, false, false, 32U);
        compare(*service, "THIRTY3", 33U, 0U, false, false, 33U);
        compare(*service, "EXACT128", 128U, 0U, false, false, 128U);
        compare(*service, "CEILING", 128U, 0U, true, false, 128U);
        compare(*service, "MIXED", 5U, 2U, false, false, 5U);
        compare(*service, "TWOEARLY", 8U, 2U, true, false, 8U);
        compare(*service, "TWOLATE", 32U, 2U, true, false, 32U);
        compare(*service, "MANY", 20U, 10U, false, false, 20U);
        compare(*service, "PREVIEW", 70U, 38U, false, false, 70U);
        compare(*service, "ONE", 33U, 1U, false, false, 33U);
        compare(*service, "TOPPROBE", 10U, 2U, false, false, 10U);
        compare(*service, "NESTPROB", 10U, 2U, false, false, 10U);
        compare(*service, "QUIET", 8U, 0U, false, false, 8U);
        compare(*service, "BEFORE", 9U, 1U, false, false, 9U);
        compare(*service, "GAP", 9U, 1U, false, false, 9U);
        compare(*service, "FAIL10", 8U, 1U, true, true, 10U);
        compare(*service, "FAIL34", 32U, 0U, true, true, 34U);
        CheckError(service->LoadLevelAudioCues("FAIL0"), GameDataErrorCode::DecodeFailed,
            "cue discovery propagates initial decode failure");
        CheckError(service->LoadLevelAudioPreviews("FAIL0"), GameDataErrorCode::DecodeFailed,
            "audio preview cannot publish clips after an initial decode failure");
        CheckError(service->LoadLevelAudioCues("../NINE"), GameDataErrorCode::InvalidLevelCode,
            "cue discovery rejects invalid level codes");
        CheckError(service->LoadLevelAudioCues("ABSENT"), GameDataErrorCode::MissingRequiredFile,
            "cue discovery propagates missing-level errors");
        // Indexing is independent of PCM validity. Only a selected entry
        // is decoded, in the same order as the eager catalog.
        for (const auto level : {"EMPTY", "MIXED", "MANY", "TOPPROBE", "NESTPROB", "GAP", "TOPCLIPS",
                 "NESTMID", "NINE", "EXACT128"})
        {
            const auto catalog = service->LoadLevelAudioClips(level, 128U);
            const auto index = service->IndexLevelAudio(level);
            Check(catalog && index && !index->truncated() && index->size() == catalog->clips.size(),
                "indexed audio matches complete direct and archived catalogs");
            if (!catalog || !index || index->size() != catalog->clips.size())
                continue;
            // Clip identity must be observable: no two clips of a level decode identically,
            // so a swap of any pair would fail the reverse comparison below.
            for (std::size_t a = 0U; a < catalog->clips.size(); ++a)
                for (std::size_t b = a + 1U; b < catalog->clips.size(); ++b)
                    if (catalog->clips[a].pcm == catalog->clips[b].pcm)
                        Check(false, "synthetic audio clips are pairwise distinct: " +
                                         std::string(level));
            if (std::string_view(level) == "TOPCLIPS" || std::string_view(level) == "NESTMID")
                Check(index->size() == 4U, "mixed archive fixture indexes four clips");
            for (std::size_t i = index->size(); i > 0U; --i)
            {
                auto selected = service->LoadIndexedLevelAudio(*index, i - 1U);
                Check(selected && *selected == catalog->clips[i - 1U].pcm,
                    "reverse selection matches eager samples and source frame flags");
            }
            CheckError(service->LoadIndexedLevelAudio(*index, index->size()),
                GameDataErrorCode::InvalidConfiguration, "one-past-end selection is rejected");
        }
        auto prefix = service->IndexLevelAudio("NESTPROB", 9U);
        auto exact = service->IndexLevelAudio("NESTPROB", 10U);
        Check(prefix && prefix->size() == 9U && prefix->truncated() &&
                  exact && exact->size() == 10U && !exact->truncated(),
            "nested lookahead distinguishes a capped index from an exact fit");
        auto partial = service->IndexLevelAudio("FAIL10");
        Check(partial && partial->size() == 11U &&
                  service->LoadIndexedLevelAudio(*partial, 9U).has_value(),
            "a later malformed sound does not prevent earlier selections");
        if (partial)
            CheckError(service->LoadIndexedLevelAudio(*partial, 10U), GameDataErrorCode::DecodeFailed,
                "malformed selected sound fails during decode");
        CheckError(service->IndexLevelAudio("MIXED", 0U), GameDataErrorCode::InvalidConfiguration,
            "zero index capacity rejected");
        CheckError(service->IndexLevelAudio("MIXED", 513U), GameDataErrorCode::InvalidConfiguration,
            "excess index capacity rejected");
        auto other = GameDataService::Open({.root = root});
        Check(other.has_value(), "second mount opens");
        if (other && prefix)
            CheckError(other->LoadIndexedLevelAudio(*prefix, 0U), GameDataErrorCode::ForeignService,
                "a second mount of the same source cannot resolve an index");
        auto moved = std::move(*service);
        if (prefix)
        {
            CheckError(service->LoadIndexedLevelAudio(*prefix, 0U), GameDataErrorCode::ForeignService,
                "moved-from mount cannot resolve its previous index");
            Check(moved.LoadIndexedLevelAudio(*prefix, 8U).has_value(),
                "audio index follows the service implementation after a move");
        }
        CheckError(service->LoadLevelAudioCues("NINE"), GameDataErrorCode::ForeignService,
            "moved-from service rejects cue discovery");
        compare(moved, "NINE", 9U, 0U, false, false, 9U);
    }
    {
        auto config = omega::content::GameDataServiceConfig{.root = root};
        config.decode_limits.maximum_input_bytes = long_vag.size();
        auto one = GameDataService::Open(config);
        Check(one.has_value(), "single sound budget opens");
        if (one)
        {
            const auto index = one->IndexLevelAudio("NINE");
            Check(index && index->size() == 9U && one->LoadIndexedLevelAudio(*index, 8U),
                "only the chosen direct file consumes the clip read budget");
        }
        config.decode_limits.maximum_input_bytes = 19U;
        auto tight = GameDataService::Open(config);
        Check(tight.has_value(), "narrow directory budget opens");
        if (tight)
        {
            CheckError(tight->IndexLevelAudio("NESTPROB"), GameDataErrorCode::DecodeFailed,
                "archive preflight observes the directory input ceiling");
            const auto index = tight->IndexLevelAudio("NINE");
            Check(index.has_value(), "tight input budget still indexes direct files");
            if (index)
                CheckLimit(tight->LoadIndexedLevelAudio(*index, 0U),
                    "selected clip exceeds the read limit",
                    "an oversized selected member is rejected before allocation");
        }
    }
    // Index-mode directory limits. Directory-prefix size is 48 bytes for every fixture:
    // top-level cost = 20 (header preflight) + 20 (header read) + 48 (directory read) = 88,
    // each nested archive adds the same 88 again (its own preflight + header + directory).
    {
        const auto open_limited = [&](const std::uint64_t input, const std::uint64_t scratch) {
            auto config = omega::content::GameDataServiceConfig{.root = root};
            config.decode_limits.maximum_input_bytes = input;
            config.decode_limits.maximum_scratch_bytes = scratch;
            return GameDataService::Open(std::move(config));
        };
        constexpr std::uint64_t default_scratch = 72ULL * 1024ULL * 1024ULL;
        constexpr std::string_view read_budget = "audio directory exceeds the read budget";
        constexpr std::string_view input_limit = "audio directory input limit";
        const auto expect_index = [&](const std::string_view level, const std::uint64_t input,
                                      const std::uint64_t scratch, const std::string_view detail,
                                      const std::string_view label) {
            auto limited = open_limited(input, scratch);
            Check(limited.has_value(), "index limit fixture opens: " + std::string(label));
            if (!limited)
                return;
            const auto result = limited->IndexLevelAudio(level);
            if (detail.empty())
                Check(result.has_value() && result->size() == 1U, label);
            else
                CheckLimit(result, detail, label);
        };
        // data_offset must fit in the remaining input once the 20-byte header is paid.
        expect_index("HOGDIR1", 67U, default_scratch, read_budget,
            "top-level data_offset beyond remaining input is rejected");
        // Header and prefix pass the pre-check, then the directory read hits the ceiling.
        expect_index("HOGDIR1", 68U, default_scratch, input_limit,
            "top-level directory read at the input ceiling (lower bound) is limited");
        expect_index("HOGDIR1", 87U, default_scratch, input_limit,
            "top-level directory read one byte short of the ceiling is limited");
        expect_index("HOGDIR1", 88U, default_scratch, {}, "top-level exact input fit indexes");
        // Nested: 88 for the parent, then 20 preflight + 20 header + 48 directory.
        expect_index("HOGNEST", 155U, default_scratch, read_budget,
            "nested data_offset beyond remaining input is rejected");
        expect_index("HOGNEST", 156U, default_scratch, input_limit,
            "nested directory read at the input ceiling (lower bound) is limited");
        expect_index("HOGNEST", 175U, default_scratch, input_limit,
            "nested directory read one byte short of the ceiling is limited");
        expect_index("HOGNEST", 176U, default_scratch, {}, "nested exact input fit indexes");

        // Directory scratch: per-entry listing charge, then per-archive estimates.
        const std::uint64_t listing = sizeof(omega::vfs::VfsFileEntry) +
            std::string_view("GAMEDATA/HOGSCR1/A.HOG").size();
        constexpr std::uint64_t huge_input = 72ULL * 1024ULL * 1024ULL;
        expect_index("HOGSCR1", huge_input, listing - 1U, "audio listing exceeds scratch limit",
            "listing charge one byte short of scratch is rejected");
        expect_index("HOGSCR1", huge_input, 1U, "audio listing exceeds scratch limit",
            "listing charge with minimal scratch is rejected");
        // The archive estimate is 4 * data_offset + count * (entry bytes + 64); find the smallest
        // scratch that admits one simple archive rather than hardcoding library struct sizes.
        const auto admits = [&](const std::uint64_t scratch) {
            auto limited = open_limited(huge_input, scratch);
            return limited && limited->IndexLevelAudio("HOGSCR1").has_value();
        };
        std::uint64_t one_archive = 0U;
        if (admits(listing + 4096U) && !admits(listing))
        {
            std::uint64_t low = listing;         // rejected
            std::uint64_t high = listing + 4096U; // admitted
            while (high - low > 1U)
            {
                const std::uint64_t mid = low + (high - low) / 2U;
                (admits(mid) ? high : low) = mid;
            }
            one_archive = high;
        }
        Check(one_archive >= listing + 4U * 48U + 64U,
            "per-archive scratch estimate is at least the 4x directory plus per-entry slack");
        if (one_archive != 0U)
        {
            expect_index("HOGSCR1", huge_input, one_archive - 1U, read_budget,
                "per-archive scratch estimate one byte short is rejected");
            expect_index("HOGSCR1", huge_input, one_archive, {},
                "per-archive scratch estimate exact fit indexes");
            // Same listing size, but two archives: the second estimate must be charged cumulatively.
            expect_index("HOGSCR2", huge_input, one_archive, read_budget,
                "nested archive estimate is charged in addition to its parent's");
            expect_index("HOGSCR2", huge_input, 2U * one_archive - listing, {},
                "two archive estimates fit when scratch covers both");
        }
    }
    for (const auto maximum : {8U, 9U})
    {
        auto config = omega::content::GameDataServiceConfig{.root = root};
        config.decode_limits.maximum_input_bytes = maximum * long_vag.size();
        auto budget_service = GameDataService::Open(std::move(config));
        Check(budget_service.has_value(), "cue discovery budget service opens");
        if (budget_service)
            compare(*budget_service, "NINE", maximum, 0U, maximum == 8U, maximum == 8U, maximum);
    }
    // The narrow pass can probe a quiet archive without reading its entire
    // body. The wider pass must still pay for the body before the next VAG.
    {
        auto config = omega::content::GameDataServiceConfig{.root = root};
        config.decode_limits.maximum_input_bytes = 8U * long_vag.size() + trailing.front().payload.size();
        auto limited = GameDataService::Open(std::move(config));
        Check(limited.has_value(), "quiet archive input budget fixture opens");
        if (limited)
        {
            // With the clip first, expansion can decode one extra clip.
            // Either ordering must roll back to the original eight.
            compare(*limited, "BEFORE", 8U, 0U, true, true, 9U);
            compare(*limited, "GAP", 8U, 0U, true, true, 8U);
        }
    }
    // One directory item per loose file or HOG member, plus one item for
    // each PCM header and each frame. Probe charges cannot be counted twice.
    constexpr std::uint64_t long_items = 1U + 355U;
    // long_vag_with keeps every long clip the same size as the shared long_vag fixture.
    Check(long_vag_with(0x11U).size() == long_vag.size(), "long clip variants keep one size");
    constexpr std::uint64_t short_items = 1U + 1U;
    const auto item_boundary = [&](std::string_view level, std::uint64_t exact,
                                   std::uint32_t length, std::uint32_t eligible) {
        for (const bool shortfall : {true, false})
        {
            auto config = omega::content::GameDataServiceConfig{.root = root};
            config.decode_limits.maximum_items = exact - (shortfall ? 1U : 0U);
            auto limited = GameDataService::Open(std::move(config));
            Check(limited.has_value(), "lookahead item boundary fixture opens");
            if (limited)
                compare(*limited, level, shortfall ? 8U : length, shortfall ? 0U : eligible,
                    shortfall, shortfall, shortfall ? length - 1U : length);
        }
    };
    item_boundary("NINE", 9U * (1U + long_items), 9U, 0U);
    item_boundary("TOPPROBE", 8U * (1U + long_items) + 1U + 2U + 2U * short_items, 10U, 2U);
    item_boundary("NESTPROB", 1U + 9U + 8U * long_items + 2U + 2U * short_items, 10U, 2U);
    std::error_code error;
    std::filesystem::remove_all(root, error);
    Check(!error, "cue discovery synthetic tree is removed");
}

void RunRichIsoLoaderTests(const std::int64_t nonce)
{
    const std::string sentinel = "PrivateIsoOwnerVault";
    const auto iso_dir = std::filesystem::temp_directory_path() /
        ("openomega-" + sentinel + "-" + std::to_string(nonce));
    std::error_code dir_error;
    std::filesystem::create_directories(iso_dir, dir_error);
    Check(!dir_error, "rich ISO test temporary directory is created");
    if (dir_error)
        return;

    const auto check_no_host_path = [&](const omega::content::GameDataError& err,
                                        const std::string_view label) {
        Check(err.message.find(sentinel) == std::string::npos &&
                  err.message.find(iso_dir.string()) == std::string::npos &&
                  (!err.decode_error ||
                      (err.decode_error->message.find(sentinel) == std::string::npos &&
                          err.decode_error->message.find(iso_dir.string()) ==
                              std::string::npos)),
            label);
    };

    const auto vag_ambient = MakeSyntheticVag(0x02U, 0x21U);
    const auto vag_alpha = MakeSyntheticVag(0x00U, 0x31U);
    const auto vag_zebra = MakeSyntheticVag(0x01U, 0x42U);
    const auto vum_a = MakeVumWithVisualGeometry("CELL.TDX", -10.0F, -6.0F, 4U);
    const auto vum_b = MakeVumWithVisualGeometry("BASE.TDX", 2.0F, 6.0F, 3U);
    const auto col_a = MakeDirectLeafCol(1.0F, 3);
    const auto col_b = MakeDirectLeafCol(2.0F, 5);
    const auto cell_a = MakeCellHog("CeLlA.vUm", vum_a,
        {HogMember{.name = "aLpHa.CoL", .payload = col_a},
            HogMember{.name = "Ambient.Vag", .payload = vag_ambient}});
    const auto cell_b = MakeCellHog(
        "cElLb.VuM", vum_b, {HogMember{.name = "BeTa.cOl", .payload = col_b}});
    const auto data_hog = MakeSpatialDataHog(cell_a, cell_b);
    const auto pop_with_objects = MakeIsoPopWithGameObjects();
    const auto sfx_hog = MakeHog({
        HogMember{.name = "Zebra.Vag", .payload = vag_zebra},
        HogMember{.name = "alpha.vag", .payload = vag_alpha},
    });
    // Include malformed .VAG data inside TEX.HOG and MAPTEX.HOG to verify they are skipped.
    const auto skipped_tex_hog =
        MakeHog({HogMember{.name = "IGNORED.VAG", .payload = Bytes("bad-vag")}});
    const auto movie_hog = MakeHog({
        HogMember{.name = "Z_Outro.PSS", .payload = Bytes("outro-movie-payload-bytes")},
        HogMember{.name = "a_intro.pss", .payload = Bytes("intro-bytes")},
    });

    SyntheticIsoDir iso_root{
        .name = "",
        .files =
            {
                SyntheticIsoFile{
                    .name = "SYSTEM.CNF",
                    .payload = Bytes(
                        "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
                },
                SyntheticIsoFile{
                    .name = "SCUS_972.64",
                    .payload = Bytes("synthetic boot placeholder"),
                },
            },
        .subdirs =
            {
                SyntheticIsoDir{
                    .name = "ZMEDIA",
                    .files = {SyntheticIsoFile{.name = "ZMOVIES.HOG", .payload = movie_hog}},
                    .subdirs = {},
                },
                SyntheticIsoDir{
                    .name = "GAMEDATA",
                    .files = {},
                    .subdirs =
                        {
                            SyntheticIsoDir{
                                .name = "MINSK",
                                .files =
                                    {
                                        SyntheticIsoFile{
                                            .name = "DATA.POP", .payload = pop_with_objects},
                                        SyntheticIsoFile{
                                            .name = "DATA.HOG", .payload = data_hog},
                                        SyntheticIsoFile{
                                            .name = "TEX.HOG", .payload = skipped_tex_hog},
                                        SyntheticIsoFile{
                                            .name = "MAPTEX.HOG", .payload = skipped_tex_hog},
                                        SyntheticIsoFile{
                                            .name = "NPCTEX.HOG", .payload = skipped_tex_hog},
                                        SyntheticIsoFile{
                                            .name = "SFX.HOG", .payload = sfx_hog},
                                    },
                                .subdirs = {},
                            },
                            SyntheticIsoDir{
                                .name = "CUSTOM1",
                                .files =
                                    {
                                        SyntheticIsoFile{.name = "DATA.POP", .payload = MakePop()},
                                    },
                                .subdirs = {},
                            },
                            SyntheticIsoDir{
                                .name = "COMMON",
                                .files =
                                    {
                                        SyntheticIsoFile{
                                            .name = "FONTS.HOG", .payload = MakeEmptyHog()},
                                    },
                                .subdirs = {},
                            },
                            SyntheticIsoDir{
                                .name = "BAD_CODE",
                                .files =
                                    {
                                        SyntheticIsoFile{.name = "DATA.POP", .payload = MakePop()},
                                    },
                                .subdirs = {},
                            },
                        },
                },
            },
    };

    const auto iso_path = iso_dir / (sentinel + "-disc.iso");
    const auto iso_bytes = BuildSyntheticIso9660Image(iso_root);
    Check(WriteBytes(iso_path, iso_bytes), "rich synthetic ISO9660 disc image is written");

    auto service = omega::content::GameDataService::Open({.root = iso_path});
    Check(service.has_value(), "rich synthetic ISO9660 disc mounts in GameDataService");
    if (service)
    {
        // 1. ListAvailableLevels()
        auto levels = service->ListAvailableLevels();
        Check(levels && levels->size() == 2U,
            "ISO ListAvailableLevels enumerates valid level directories with canonical files");
        if (levels && levels->size() == 2U)
        {
            const auto& custom = (*levels)[0];
            Check(custom.level_code == "CUSTOM1" && !custom.is_known_retail_level &&
                      custom.has_pop && !custom.has_data_hog && !custom.has_tex_hog &&
                      !custom.has_maptex_hog && !custom.is_complete(),
                "ISO ListAvailableLevels reports CUSTOM1 first as incomplete non-retail level");
            const auto& minsk = (*levels)[1];
            Check(minsk.level_code == "MINSK" && minsk.is_known_retail_level && minsk.has_pop &&
                      minsk.has_data_hog && minsk.has_tex_hog && minsk.has_maptex_hog &&
                      minsk.is_complete(),
                "ISO ListAvailableLevels reports MINSK second as complete known retail level");
        }

        // 2. ListOpeningMovieMembers()
        auto movies = service->ListOpeningMovieMembers();
        Check(movies && movies->size() == 2U,
            "ISO ListOpeningMovieMembers lists all members from mounted ZMOVIES.HOG");
        if (movies && movies->size() == 2U)
        {
            Check((*movies)[0].member_name == "A_INTRO.PSS" &&
                      (*movies)[0].byte_size == std::string_view("intro-bytes").size() &&
                      (*movies)[1].member_name == "Z_OUTRO.PSS" &&
                      (*movies)[1].byte_size ==
                          std::string_view("outro-movie-payload-bytes").size(),
                "ISO ListOpeningMovieMembers returns deterministically sorted names and exact sizes");
        }

        // 3. LoadLevelGameObjects("minsk")
        auto objects = service->LoadLevelGameObjects("minsk");
        Check(objects.has_value(), "ISO LoadLevelGameObjects decodes post-TER POP sections");
        if (objects)
        {
            Check(objects->npc_section_count == 2U && objects->nav_node_count == 2U &&
                      objects->hotbox_count == 5U,
                "ISO LoadLevelGameObjects reports declared NPC/NOD/BOX section counts");
            Check(objects->npc_spawns.size() == 2U &&
                      objects->npc_spawns[0].id == 0x1001U &&
                      objects->npc_spawns[0].model == "guard_a.mdl" &&
                      objects->npc_spawns[0].position ==
                          omega::asset::Float3IR{12.0F, 24.0F, 36.0F} &&
                      objects->npc_spawns[1].id == 0x1002U &&
                      objects->npc_spawns[1].model == "officer.mdl" &&
                      objects->npc_spawns[1].position ==
                          omega::asset::Float3IR{-4.0F, 8.0F, -2.0F},
                "ISO LoadLevelGameObjects decodes exact NPC spawn records");
            Check(objects->nav_nodes.size() == 2U &&
                      objects->nav_nodes[0].id == 100U &&
                      objects->nav_nodes[0].position ==
                          omega::asset::Float3IR{1.0F, 2.0F, 3.0F} &&
                      objects->nav_nodes[0].links.size() == 1U &&
                      objects->nav_nodes[0].links[0] ==
                          omega::retail::PopNavLink{.neighbor = 1U, .weight = 50U} &&
                      objects->nav_nodes[1].id == 101U &&
                      objects->nav_nodes[1].links.size() == 1U &&
                      objects->nav_nodes[1].links[0] ==
                          omega::retail::PopNavLink{.neighbor = 0U, .weight = 75U},
                "ISO LoadLevelGameObjects decodes exact NOD nav nodes and adjacency links");
        }

        auto missing_objects = service->LoadLevelGameObjects("MISSING9");
        CheckError(missing_objects, omega::content::GameDataErrorCode::MissingRequiredFile,
            "ISO LoadLevelGameObjects fails closed on a missing level");
        if (!missing_objects)
            check_no_host_path(
                missing_objects.error(), "missing-level game objects error omits host path");

        auto invalid_objects = service->LoadLevelGameObjects("../MINSK");
        CheckError(invalid_objects, omega::content::GameDataErrorCode::InvalidLevelCode,
            "ISO LoadLevelGameObjects rejects invalid level codes");

        // Tight maximum_input_bytes rejects DATA.POP with DecodeFailed(LimitExceeded).
        {
            auto tight_pop_config = omega::content::GameDataServiceConfig{.root = iso_path};
            tight_pop_config.decode_limits.maximum_input_bytes = pop_with_objects.size() - 1U;
            auto tight_pop_service =
                omega::content::GameDataService::Open(std::move(tight_pop_config));
            Check(tight_pop_service.has_value(), "tight POP input budget ISO service opens");
            if (tight_pop_service)
            {
                auto limited_pop = tight_pop_service->LoadLevelGameObjects("minsk");
                CheckDecodeError(limited_pop, omega::asset::DecodeErrorCode::LimitExceeded,
                    "ISO LoadLevelGameObjects enforces decode_limits.maximum_input_bytes");
                if (!limited_pop)
                    check_no_host_path(
                        limited_pop.error(), "tight POP input error omits host path");
            }
        }

        // 4. LoadLevelVisualGeometry(manifest)
        auto manifest = service->LoadLevelManifest("minsk");
        Check(manifest && manifest->terrain_cells.size() == 2U,
            "ISO LoadLevelManifest decodes two-cell manifest from ISO");
        if (manifest)
        {
            auto visual = service->LoadLevelVisualGeometry(*manifest);
            Check(visual && visual->terrain_cells.size() == 2U,
                "ISO LoadLevelVisualGeometry decodes one visual-geometry container per cell");
            if (visual && visual->terrain_cells.size() == 2U)
            {
                // Manifest order is CELLB (3 verts, anchor [2, 6]) then CELLA (4 verts, anchor [-10, -6]).
                const auto& cell0 = visual->terrain_cells[0];
                const auto& cell1 = visual->terrain_cells[1];
                Check(cell0.meshes.size() == 1U && cell0.meshes[0].positions.size() == 3U &&
                          cell0.meshes[0].triangle_indices.size() == 3U &&
                          std::fabs(cell0.meshes[0].positions[0].x - 4.0F) < 0.02F,
                    "ISO LoadLevelVisualGeometry preserves manifest order for cell 0 (CELLB)");
                Check(cell1.meshes.size() == 1U && cell1.meshes[0].positions.size() == 4U &&
                          cell1.meshes[0].triangle_indices.size() == 6U &&
                          std::fabs(cell1.meshes[0].positions[0].x - (-8.0F)) < 0.02F,
                    "ISO LoadLevelVisualGeometry preserves manifest order for cell 1 (CELLA)");
            }

            // Tight budget fails closed with DecodeFailed (LimitExceeded).
            auto tight_visual_config = omega::content::GameDataServiceConfig{.root = iso_path};
            tight_visual_config.decode_limits.maximum_output_bytes =
                sizeof(omega::content::LevelVisualGeometryIR) +
                2U * sizeof(omega::retail::VumVisualGeometryIR);
            auto tight_visual_service =
                omega::content::GameDataService::Open(std::move(tight_visual_config));
            Check(tight_visual_service.has_value(),
                "tight visual-geometry budget ISO service opens");
            if (tight_visual_service)
            {
                auto over_budget = tight_visual_service->LoadLevelVisualGeometry(*manifest);
                CheckDecodeError(over_budget, omega::asset::DecodeErrorCode::LimitExceeded,
                    "ISO LoadLevelVisualGeometry enforces shared output budget without partial output");
                if (!over_budget)
                    check_no_host_path(over_budget.error(),
                        "visual-geometry budget failure omits host path");
            }
        }

        // 5. LoadLevelAudioClips("minsk")
        auto audio = service->LoadLevelAudioClips("minsk");
        Check(audio && !audio->truncated_by_max_clips && audio->clips.size() == 3U,
            "ISO LoadLevelAudioClips decodes nested DATA.HOG and SFX.HOG clips while skipping TEX/MAPTEX");
        if (audio && audio->clips.size() == 3U)
        {
            Check(audio->clips[0].normalized_member_name == "DATA.HOG/CELLA.HOG/AMBIENT.VAG" &&
                      audio->clips[1].normalized_member_name == "SFX.HOG/ALPHA.VAG" &&
                      audio->clips[2].normalized_member_name == "SFX.HOG/ZEBRA.VAG",
                "ISO LoadLevelAudioClips returns deterministically sorted normalized member names");
            Check(audio->clips[0].pcm.sample_rate_hz == 22050U &&
                      audio->clips[0].pcm.samples.size() == 28U &&
                      audio->clips[0].pcm.source_frames.size() == 1U &&
                      audio->clips[0].pcm.source_frames[0].source_flags == 0x02U &&
                      audio->clips[1].pcm.samples.size() == 28U &&
                      audio->clips[2].pcm.samples.size() == 28U,
                "ISO LoadLevelAudioClips decodes valid canonical mono PCM16 waveforms");
        }

        auto truncated_audio = service->LoadLevelAudioClips("minsk", 2U);
        Check(truncated_audio && truncated_audio->truncated_by_max_clips &&
                  truncated_audio->clips.size() == 2U &&
                  truncated_audio->clips[0].normalized_member_name ==
                      "DATA.HOG/CELLA.HOG/AMBIENT.VAG" &&
                  truncated_audio->clips[1].normalized_member_name == "SFX.HOG/ALPHA.VAG",
            "ISO LoadLevelAudioClips max_clips=2 stops early with truncated_by_max_clips=true");

        auto exact_audio = service->LoadLevelAudioClips("minsk", 3U);
        Check(exact_audio && !exact_audio->truncated_by_max_clips &&
                  exact_audio->clips.size() == 3U,
            "ISO LoadLevelAudioClips exact max_clips=3 reports truncated_by_max_clips=false");

        auto empty_level_audio = service->LoadLevelAudioClips("custom1");
        Check(empty_level_audio && empty_level_audio->clips.empty() &&
                  !empty_level_audio->truncated_by_max_clips,
            "ISO LoadLevelAudioClips succeeds with zero clips on a valid clip-free level");

        CheckError(service->LoadLevelAudioClips("minsk", 0U),
            omega::content::GameDataErrorCode::InvalidConfiguration,
            "LoadLevelAudioClips rejects max_clips == 0 with InvalidConfiguration");
        CheckError(service->LoadLevelAudioClips(
                       "minsk", omega::content::kHardMaximumLevelAudioClips + 1U),
            omega::content::GameDataErrorCode::InvalidConfiguration,
            "LoadLevelAudioClips rejects max_clips > kHardMaximumLevelAudioClips");

        auto missing_audio = service->LoadLevelAudioClips("MISSING9");
        CheckError(missing_audio, omega::content::GameDataErrorCode::MissingRequiredFile,
            "ISO LoadLevelAudioClips fails closed on a missing level");
        if (!missing_audio)
            check_no_host_path(
                missing_audio.error(), "missing-level audio error omits host path");

        // 6. Moved-from service fails closed with ForeignService on all 5 new loaders.
        omega::content::GameDataService moved_target = std::move(*service);
        (void)moved_target;
        auto moved_levels = service->ListAvailableLevels();
        CheckError(moved_levels, omega::content::GameDataErrorCode::ForeignService,
            "moved-from service ListAvailableLevels fails with ForeignService");
        auto moved_movies = service->ListOpeningMovieMembers();
        CheckError(moved_movies, omega::content::GameDataErrorCode::ForeignService,
            "moved-from service ListOpeningMovieMembers fails with ForeignService");
        auto moved_objects = service->LoadLevelGameObjects("minsk");
        CheckError(moved_objects, omega::content::GameDataErrorCode::ForeignService,
            "moved-from service LoadLevelGameObjects fails with ForeignService");
        if (manifest)
        {
            auto moved_visual = service->LoadLevelVisualGeometry(*manifest);
            CheckError(moved_visual, omega::content::GameDataErrorCode::ForeignService,
                "moved-from service LoadLevelVisualGeometry fails with ForeignService");
        }
        auto moved_audio = service->LoadLevelAudioClips("minsk");
        CheckError(moved_audio, omega::content::GameDataErrorCode::ForeignService,
            "moved-from service LoadLevelAudioClips fails with ForeignService");
        if (!moved_audio)
            check_no_host_path(moved_audio.error(), "moved-from service error omits host path");
    }

    // Malformed .VAG fails closed with DecodeFailed and omits host path.
    SyntheticIsoDir malformed_vag_root{
        .name = "",
        .files =
            {
                SyntheticIsoFile{
                    .name = "SYSTEM.CNF",
                    .payload = Bytes("BOOT2 = cdrom0:\\SCUS_972.64;1\r\n"),
                },
                SyntheticIsoFile{
                    .name = "SCUS_972.64",
                    .payload = Bytes("synthetic boot placeholder"),
                },
            },
        .subdirs =
            {
                SyntheticIsoDir{
                    .name = "GAMEDATA",
                    .files = {},
                    .subdirs =
                        {
                            SyntheticIsoDir{
                                .name = "MINSK",
                                .files =
                                    {
                                        SyntheticIsoFile{
                                            .name = "DIRECT.VAG", .payload = vag_alpha},
                                        SyntheticIsoFile{
                                            .name = "SFX.HOG",
                                            .payload = MakeHog({HogMember{
                                                .name = "CORRUPT.VAG",
                                                .payload = Bytes("not-a-valid-vag-file")}}),
                                        },
                                    },
                                .subdirs = {},
                            },
                        },
                },
            },
    };
    const auto bad_vag_iso_path = iso_dir / (sentinel + "-bad-vag.iso");
    Check(WriteBytes(bad_vag_iso_path, BuildSyntheticIso9660Image(malformed_vag_root)),
        "malformed-VAG synthetic ISO image is written");
    auto bad_vag_service = omega::content::GameDataService::Open({.root = bad_vag_iso_path});
    Check(bad_vag_service.has_value(), "malformed-VAG ISO service opens");
    if (bad_vag_service)
    {
        auto direct_only = bad_vag_service->LoadLevelAudioClips("minsk", 1U);
        Check(direct_only && direct_only->truncated_by_max_clips &&
                  direct_only->clips.size() == 1U &&
                  direct_only->clips[0].normalized_member_name == "DIRECT.VAG",
            "ISO LoadLevelAudioClips decodes direct .VAG files and stops honestly before malformed trailing clip when capped");

        auto failed_audio = bad_vag_service->LoadLevelAudioClips("minsk");
        CheckDecodeError(failed_audio, omega::asset::DecodeErrorCode::Truncated,
            "ISO LoadLevelAudioClips fails closed with DecodeFailed on truncated .VAG");
        if (!failed_audio)
            check_no_host_path(failed_audio.error(), "truncated VAG error omits host path");
    }

    // 64-byte malformed .VAG (bad magic) also fails closed with DecodeFailed (Malformed).
    std::vector<std::byte> bad_magic_vag = MakeSyntheticVag(0x00U, 0x11U);
    bad_magic_vag[0] = std::byte{'X'};
    SyntheticIsoDir bad_magic_root{
        .name = "",
        .files =
            {
                SyntheticIsoFile{
                    .name = "SYSTEM.CNF",
                    .payload = Bytes("BOOT2 = cdrom0:\\SCUS_972.64;1\r\n"),
                },
                SyntheticIsoFile{
                    .name = "SCUS_972.64",
                    .payload = Bytes("synthetic boot placeholder"),
                },
            },
        .subdirs =
            {
                SyntheticIsoDir{
                    .name = "GAMEDATA",
                    .files = {},
                    .subdirs =
                        {
                            SyntheticIsoDir{
                                .name = "MINSK",
                                .files =
                                    {
                                        SyntheticIsoFile{
                                            .name = "BADMAGIC.VAG", .payload = bad_magic_vag},
                                    },
                                .subdirs = {},
                            },
                        },
                },
            },
    };
    const auto bad_magic_iso_path = iso_dir / (sentinel + "-bad-magic.iso");
    Check(WriteBytes(bad_magic_iso_path, BuildSyntheticIso9660Image(bad_magic_root)),
        "bad-magic-VAG synthetic ISO image is written");
    auto bad_magic_service = omega::content::GameDataService::Open({.root = bad_magic_iso_path});
    Check(bad_magic_service.has_value(), "bad-magic-VAG ISO service opens");
    if (bad_magic_service)
    {
        auto failed_magic = bad_magic_service->LoadLevelAudioClips("minsk");
        CheckDecodeError(failed_magic, omega::asset::DecodeErrorCode::Malformed,
            "ISO LoadLevelAudioClips fails closed with DecodeFailed on bad-magic .VAG");
        if (!failed_magic)
            check_no_host_path(failed_magic.error(), "bad-magic VAG error omits host path");
    }

    // Negative LoadLevelGameObjects tests: empty (0-byte), truncated, and bad-magic DATA.POP
    // (including a bad-magic payload embedding fake NPC: records to prove TER:/GOB: validation).
    {
        std::vector<std::byte> truncated_pop;
        AppendU32(truncated_pop, 70U);
        AppendText(truncated_pop, "TER:");
        AppendU32(truncated_pop, 1U);
        AppendU32(truncated_pop, 4U);

        std::vector<std::byte> bad_magic_pop = Bytes("BADMAGIC");
        AppendText(bad_magic_pop, "NPC:");
        AppendU32(bad_magic_pop, 1U);
        AppendPopNpcRecord(bad_magic_pop, 0x1001U, "guard_a.mdl", 1.0F, 2.0F, 3.0F);
        AppendText(bad_magic_pop, "WPN:");
        AppendU32(bad_magic_pop, 0U);

        SyntheticIsoDir bad_pop_root{
            .name = "",
            .files =
                {
                    SyntheticIsoFile{
                        .name = "SYSTEM.CNF",
                        .payload = Bytes("BOOT2 = cdrom0:\\SCUS_972.64;1\r\n"),
                    },
                    SyntheticIsoFile{
                        .name = "SCUS_972.64",
                        .payload = Bytes("synthetic boot placeholder"),
                    },
                },
            .subdirs =
                {
                    SyntheticIsoDir{
                        .name = "GAMEDATA",
                        .files = {},
                        .subdirs =
                            {
                                SyntheticIsoDir{
                                    .name = "EMPTY1",
                                    .files = {SyntheticIsoFile{.name = "DATA.POP", .payload = {}}},
                                    .subdirs = {},
                                },
                                SyntheticIsoDir{
                                    .name = "TRUNC1",
                                    .files = {SyntheticIsoFile{
                                        .name = "DATA.POP", .payload = truncated_pop}},
                                    .subdirs = {},
                                },
                                SyntheticIsoDir{
                                    .name = "BADMAG1",
                                    .files = {SyntheticIsoFile{
                                        .name = "DATA.POP", .payload = bad_magic_pop}},
                                    .subdirs = {},
                                },
                            },
                    },
                },
        };
        const auto bad_pop_iso_path = iso_dir / (sentinel + "-bad-pop.iso");
        Check(WriteBytes(bad_pop_iso_path, BuildSyntheticIso9660Image(bad_pop_root)),
            "bad-POP synthetic ISO image is written");
        auto bad_pop_service = omega::content::GameDataService::Open({.root = bad_pop_iso_path});
        Check(bad_pop_service.has_value(), "bad-POP ISO service opens");
        if (bad_pop_service)
        {
            auto empty_res = bad_pop_service->LoadLevelGameObjects("empty1");
            CheckDecodeError(empty_res, omega::asset::DecodeErrorCode::Truncated,
                "LoadLevelGameObjects rejects 0-byte DATA.POP with DecodeFailed(Truncated)");
            if (!empty_res)
                check_no_host_path(empty_res.error(), "empty DATA.POP error omits host path");

            auto trunc_res = bad_pop_service->LoadLevelGameObjects("trunc1");
            CheckDecodeError(trunc_res, omega::asset::DecodeErrorCode::Truncated,
                "LoadLevelGameObjects rejects truncated DATA.POP with DecodeFailed(Truncated)");
            if (!trunc_res)
                check_no_host_path(trunc_res.error(), "truncated DATA.POP error omits host path");

            auto bad_magic_res = bad_pop_service->LoadLevelGameObjects("badmag1");
            CheckDecodeError(bad_magic_res, omega::asset::DecodeErrorCode::Malformed,
                "LoadLevelGameObjects rejects bad-magic DATA.POP even with embedded NPC: tag");
            if (!bad_magic_res)
                check_no_host_path(
                    bad_magic_res.error(), "bad-magic DATA.POP error omits host path");
        }
    }

    // LoadLevelAudioClips budget, depth, preflight, probing, and malformed-archive tests.
    {
        // 1. Depth enforcement: depth 0 allows direct .VAG + skipped texture HOGs, rejects .HOG;
        //    depth 1 allows top-level .HOG, rejects nested .HOG; depth 2 allows nested .HOG.
        SyntheticIsoDir depth_root{
            .name = "",
            .files =
                {
                    SyntheticIsoFile{
                        .name = "SYSTEM.CNF",
                        .payload = Bytes("BOOT2 = cdrom0:\\SCUS_972.64;1\r\n"),
                    },
                    SyntheticIsoFile{
                        .name = "SCUS_972.64",
                        .payload = Bytes("synthetic boot placeholder"),
                    },
                },
            .subdirs =
                {
                    SyntheticIsoDir{
                        .name = "GAMEDATA",
                        .files = {},
                        .subdirs =
                            {
                                SyntheticIsoDir{
                                    .name = "DIRECT0",
                                    .files =
                                        {
                                            SyntheticIsoFile{
                                                .name = "A.VAG", .payload = vag_alpha},
                                            SyntheticIsoFile{
                                                .name = "TEX.HOG", .payload = skipped_tex_hog},
                                            SyntheticIsoFile{
                                                .name = "MAPTEX.HOG", .payload = skipped_tex_hog},
                                            SyntheticIsoFile{
                                                .name = "NPCTEX.HOG", .payload = skipped_tex_hog},
                                        },
                                    .subdirs = {},
                                },
                                SyntheticIsoDir{
                                    .name = "TOP1",
                                    .files =
                                        {
                                            SyntheticIsoFile{
                                                .name = "SFX.HOG", .payload = sfx_hog},
                                        },
                                    .subdirs = {},
                                },
                                SyntheticIsoDir{
                                    .name = "NESTED2",
                                    .files =
                                        {
                                            SyntheticIsoFile{
                                                .name = "DATA.HOG", .payload = data_hog},
                                        },
                                    .subdirs = {},
                                },
                                SyntheticIsoDir{
                                    .name = "BADHOG1",
                                    .files =
                                        {
                                            SyntheticIsoFile{
                                                .name = "SFX.HOG", .payload = Bytes("not-a-hog")},
                                        },
                                    .subdirs = {},
                                },
                                SyntheticIsoDir{
                                    .name = "BADNEST",
                                    .files =
                                        {
                                            SyntheticIsoFile{
                                                .name = "DATA.HOG",
                                                .payload = MakeHog({HogMember{
                                                    .name = "BROKEN.HOG",
                                                    .payload = Bytes("not-a-nested-hog")}}),
                                            },
                                        },
                                    .subdirs = {},
                                },
                            },
                    },
                },
        };
        const auto depth_iso_path = iso_dir / (sentinel + "-audio-bounds.iso");
        Check(WriteBytes(depth_iso_path, BuildSyntheticIso9660Image(depth_root)),
            "audio bounds synthetic ISO image is written");

        // Depth == 0
        {
            auto cfg = omega::content::GameDataServiceConfig{.root = depth_iso_path};
            cfg.decode_limits.maximum_nesting_depth = 0U;
            auto svc = omega::content::GameDataService::Open(std::move(cfg));
            Check(svc.has_value(), "depth-0 audio ISO service opens");
            if (svc)
            {
                auto direct_ok = svc->LoadLevelAudioClips("direct0");
                Check(direct_ok && direct_ok->clips.size() == 1U &&
                          !direct_ok->truncated_by_max_clips,
                    "LoadLevelAudioClips depth 0 succeeds for direct .VAG plus skipped texture HOGs");
                auto top_denied = svc->LoadLevelAudioClips("top1");
                CheckDecodeError(top_denied, omega::asset::DecodeErrorCode::LimitExceeded,
                    "LoadLevelAudioClips depth 0 rejects top-level non-texture .HOG");
                if (!top_denied)
                    check_no_host_path(top_denied.error(), "depth-0 error omits host path");
            }
        }

        // Depth == 1
        {
            auto cfg = omega::content::GameDataServiceConfig{.root = depth_iso_path};
            cfg.decode_limits.maximum_nesting_depth = 1U;
            auto svc = omega::content::GameDataService::Open(std::move(cfg));
            Check(svc.has_value(), "depth-1 audio ISO service opens");
            if (svc)
            {
                auto top_ok = svc->LoadLevelAudioClips("top1");
                Check(top_ok && top_ok->clips.size() == 2U && !top_ok->truncated_by_max_clips,
                    "LoadLevelAudioClips depth 1 succeeds for top-level .HOG without nested .HOG");
                auto nested_denied = svc->LoadLevelAudioClips("nested2");
                CheckDecodeError(nested_denied, omega::asset::DecodeErrorCode::LimitExceeded,
                    "LoadLevelAudioClips depth 1 rejects nested .HOG");
                if (!nested_denied)
                    check_no_host_path(nested_denied.error(), "depth-1 error omits host path");
            }
        }

        // Depth == 2 + malformed top-level & nested HOG + tight budgets
        {
            auto cfg = omega::content::GameDataServiceConfig{.root = depth_iso_path};
            cfg.decode_limits.maximum_nesting_depth = 2U;
            auto svc = omega::content::GameDataService::Open(std::move(cfg));
            Check(svc.has_value(), "depth-2 audio ISO service opens");
            if (svc)
            {
                auto nested_ok = svc->LoadLevelAudioClips("nested2");
                Check(nested_ok && nested_ok->clips.size() == 1U,
                    "LoadLevelAudioClips depth 2 decodes nested .HOG clip");

                auto bad_top = svc->LoadLevelAudioClips("badhog1");
                CheckError(bad_top, omega::content::GameDataErrorCode::MalformedArchive,
                    "LoadLevelAudioClips rejects malformed top-level .HOG with MalformedArchive");
                if (!bad_top)
                    check_no_host_path(bad_top.error(), "malformed top HOG omits host path");

                auto bad_nested = svc->LoadLevelAudioClips("badnest");
                CheckError(bad_nested, omega::content::GameDataErrorCode::MalformedArchive,
                    "LoadLevelAudioClips rejects malformed nested .HOG with MalformedArchive");
                if (!bad_nested)
                    check_no_host_path(
                        bad_nested.error(), "malformed nested HOG omits host path");
            }
        }

        // Tight maximum_items (rejects HOG directory entry preflight, nested HOG preflight, and VFS entries)
        {
            auto cfg = omega::content::GameDataServiceConfig{.root = depth_iso_path};
            cfg.decode_limits.maximum_items = 2U;
            auto svc = omega::content::GameDataService::Open(std::move(cfg));
            Check(svc.has_value(), "tight-items audio ISO service opens");
            if (svc)
            {
                CheckDecodeError(svc->LoadLevelAudioClips("top1"),
                    omega::asset::DecodeErrorCode::LimitExceeded,
                    "LoadLevelAudioClips enforces tight maximum_items on HOG directory preflight");
                CheckDecodeError(svc->LoadLevelAudioClips("direct0"),
                    omega::asset::DecodeErrorCode::LimitExceeded,
                    "LoadLevelAudioClips enforces tight maximum_items on VFS entries + clip items");
            }

            auto nested_items_cfg = omega::content::GameDataServiceConfig{.root = depth_iso_path};
            // DATA.HOG VFS entry (1) + DATA.HOG dir count (2) = 3; CELLA.HOG dir count (3) -> 6 > 4.
            nested_items_cfg.decode_limits.maximum_items = 4U;
            auto nested_items_svc =
                omega::content::GameDataService::Open(std::move(nested_items_cfg));
            Check(nested_items_svc.has_value(), "tight-nested-items audio ISO service opens");
            if (nested_items_svc)
            {
                CheckDecodeError(nested_items_svc->LoadLevelAudioClips("nested2"),
                    omega::asset::DecodeErrorCode::LimitExceeded,
                    "LoadLevelAudioClips enforces tight maximum_items on nested HOG directory preflight");
            }
        }

        // Tight maximum_input_bytes
        {
            auto cfg = omega::content::GameDataServiceConfig{.root = depth_iso_path};
            cfg.decode_limits.maximum_input_bytes = 32U;
            auto svc = omega::content::GameDataService::Open(std::move(cfg));
            Check(svc.has_value(), "tight-input audio ISO service opens");
            if (svc)
            {
                CheckDecodeError(svc->LoadLevelAudioClips("direct0"),
                    omega::asset::DecodeErrorCode::LimitExceeded,
                    "LoadLevelAudioClips enforces tight maximum_input_bytes on direct .VAG");
                CheckDecodeError(svc->LoadLevelAudioClips("top1"),
                    omega::asset::DecodeErrorCode::LimitExceeded,
                    "LoadLevelAudioClips enforces tight maximum_input_bytes on .HOG archive");
            }
        }

        // Tight maximum_output_bytes
        {
            auto cfg = omega::content::GameDataServiceConfig{.root = depth_iso_path};
            cfg.decode_limits.maximum_output_bytes = sizeof(omega::content::LevelAudioCatalogIR);
            auto svc = omega::content::GameDataService::Open(std::move(cfg));
            Check(svc.has_value(), "tight-output audio ISO service opens");
            if (svc)
            {
                CheckDecodeError(svc->LoadLevelAudioClips("direct0"),
                    omega::asset::DecodeErrorCode::LimitExceeded,
                    "LoadLevelAudioClips enforces tight maximum_output_bytes");
            }
        }

        // Tight maximum_nested_hog_bytes
        {
            auto cfg = omega::content::GameDataServiceConfig{.root = depth_iso_path};
            cfg.maximum_nested_hog_bytes = cell_a.size() - 1U;
            auto svc = omega::content::GameDataService::Open(std::move(cfg));
            Check(svc.has_value(), "tight-nested-hog audio ISO service opens");
            if (svc)
            {
                CheckDecodeError(svc->LoadLevelAudioClips("nested2"),
                    omega::asset::DecodeErrorCode::LimitExceeded,
                    "LoadLevelAudioClips enforces maximum_nested_hog_bytes");
            }
        }

        // Probing past max_clips uses HogIndex::Open via ReadRange without full-archive read
        // or input-budget consumption.
        {
            const std::vector<std::byte> filler(4096U, std::byte{0x33});
            const auto big_with_vag = MakeHog({
                HogMember{.name = "FILLER.BIN", .payload = filler},
                HogMember{.name = "TRAIL.VAG", .payload = vag_zebra},
            });
            const auto big_with_nested_vag = MakeHog({
                HogMember{.name = "FILLER.BIN", .payload = filler},
                HogMember{
                    .name = "INNER.HOG",
                    .payload = MakeHog({HogMember{.name = "DEEP.VAG", .payload = vag_zebra}}),
                },
            });
            const auto big_without_vag = MakeHog({
                HogMember{.name = "FILLER.BIN", .payload = filler},
                HogMember{
                    .name = "INNER.HOG",
                    .payload = MakeHog({HogMember{.name = "NOAUDIO.BIN", .payload = Bytes("ok")}}),
                },
            });

            SyntheticIsoDir probe_root{
                .name = "",
                .files =
                    {
                        SyntheticIsoFile{
                            .name = "SYSTEM.CNF",
                            .payload = Bytes("BOOT2 = cdrom0:\\SCUS_972.64;1\r\n"),
                        },
                        SyntheticIsoFile{
                            .name = "SCUS_972.64",
                            .payload = Bytes("synthetic boot placeholder"),
                        },
                    },
                .subdirs =
                    {
                        SyntheticIsoDir{
                            .name = "GAMEDATA",
                            .files = {},
                            .subdirs =
                                {
                                    SyntheticIsoDir{
                                        .name = "PROBE1",
                                        .files =
                                            {
                                                SyntheticIsoFile{
                                                    .name = "A_FIRST.VAG", .payload = vag_alpha},
                                                SyntheticIsoFile{
                                                    .name = "Z_BIG.HOG", .payload = big_with_vag},
                                            },
                                        .subdirs = {},
                                    },
                                    SyntheticIsoDir{
                                        .name = "PROBE2",
                                        .files =
                                            {
                                                SyntheticIsoFile{
                                                    .name = "A_FIRST.VAG", .payload = vag_alpha},
                                                SyntheticIsoFile{.name = "Z_NESTED.HOG",
                                                    .payload = big_with_nested_vag},
                                            },
                                        .subdirs = {},
                                    },
                                    SyntheticIsoDir{
                                        .name = "PROBE3",
                                        .files =
                                            {
                                                SyntheticIsoFile{
                                                    .name = "A_FIRST.VAG", .payload = vag_alpha},
                                                SyntheticIsoFile{.name = "Z_QUIET.HOG",
                                                    .payload = big_without_vag},
                                            },
                                        .subdirs = {},
                                    },
                                },
                        },
                    },
            };
            const auto probe_iso_path = iso_dir / (sentinel + "-audio-probe.iso");
            Check(WriteBytes(probe_iso_path, BuildSyntheticIso9660Image(probe_root)),
                "audio probe synthetic ISO image is written");
            auto cfg = omega::content::GameDataServiceConfig{.root = probe_iso_path};
            // Enough for A_FIRST.VAG (64 bytes), far smaller than the 4 KiB trailing .HOGs!
            cfg.decode_limits.maximum_input_bytes = 128U;
            auto svc = omega::content::GameDataService::Open(std::move(cfg));
            Check(svc.has_value(), "audio probe ISO service opens");
            if (svc)
            {
                auto p1 = svc->LoadLevelAudioClips("probe1", 1U);
                Check(p1 && p1->clips.size() == 1U && p1->truncated_by_max_clips,
                    "probing trailing top-level .HOG past max_clips avoids full read and detects .VAG");
                auto p2 = svc->LoadLevelAudioClips("probe2", 1U);
                Check(p2 && p2->clips.size() == 1U && p2->truncated_by_max_clips,
                    "probing trailing nested .HOG past max_clips avoids full read and detects .VAG");
                auto p3 = svc->LoadLevelAudioClips("probe3", 1U);
                Check(p3 && p3->clips.size() == 1U && !p3->truncated_by_max_clips,
                    "probing trailing .HOG with no .VAG reports truncated_by_max_clips=false");
            }
        }

        // Direct .VAG preflight cap (> 4 MiB + 48 + 2032 ceiling and > maximum_data_hog_bytes)
        {
            const auto oversized_vag_dir = iso_dir / "oversized-vag-tree";
            std::error_code vag_dir_err;
            std::filesystem::create_directories(
                oversized_vag_dir / "GAMEDATA" / "MINSK", vag_dir_err);
            Check(!vag_dir_err &&
                      WriteText(oversized_vag_dir / "SYSTEM.CNF",
                          "BOOT2 = cdrom0:\\SCUS_972.64;1\r\n") &&
                      WriteText(oversized_vag_dir / "SCUS_972.64", "placeholder"),
                "oversized direct-VAG fixture root created");
            const auto huge_vag_path =
                oversized_vag_dir / "GAMEDATA" / "MINSK" / "OVERSIZED.VAG";
            constexpr std::uint64_t kOverVagCeiling =
                48ULL + 4ULL * 1024ULL * 1024ULL + 2032ULL + 1ULL;
            {
                std::ofstream out(huge_vag_path, std::ios::binary | std::ios::trunc);
                out.seekp(static_cast<std::streamoff>(kOverVagCeiling - 1U), std::ios::beg);
                out.put('\0');
                Check(out.good(), "sparse oversized direct .VAG file written");
            }
            auto svc = omega::content::GameDataService::Open({.root = oversized_vag_dir});
            Check(svc.has_value(), "oversized direct-VAG service opens");
            if (svc)
            {
                auto res = svc->LoadLevelAudioClips("minsk");
                CheckDecodeError(res, omega::asset::DecodeErrorCode::LimitExceeded,
                    "direct .VAG exceeding fixed VAG preflight ceiling is rejected pre-read");
                if (!res)
                    check_no_host_path(
                        res.error(), "oversized direct .VAG error omits host path");
            }

            // Also verify direct .VAG capped by maximum_data_hog_bytes.
            Check(WriteBytes(huge_vag_path, vag_alpha), "small direct .VAG replaces sparse file");
            auto small_cap_cfg = omega::content::GameDataServiceConfig{.root = oversized_vag_dir};
            small_cap_cfg.maximum_data_hog_bytes = vag_alpha.size() - 1U;
            auto small_cap_svc =
                omega::content::GameDataService::Open(std::move(small_cap_cfg));
            Check(small_cap_svc.has_value(), "small maximum_data_hog_bytes service opens");
            if (small_cap_svc)
            {
                CheckDecodeError(small_cap_svc->LoadLevelAudioClips("minsk"),
                    omega::asset::DecodeErrorCode::LimitExceeded,
                    "direct .VAG exceeding maximum_data_hog_bytes is rejected pre-read");
            }
        }
    }

    // LoadLevelVisualGeometryDiagnostic synthetic ISO tests.
    {
        const auto check_reconciled = [&](
                                          const omega::content::LevelVisualGeometryDiagnosticReport&
                                              report,
                                          const std::string_view label) {
            const std::uint64_t accounted =
                static_cast<std::uint64_t>(report.decoded_cells) +
                static_cast<std::uint64_t>(report.unsupported_variant_cells) +
                static_cast<std::uint64_t>(report.malformed_cells) +
                static_cast<std::uint64_t>(report.limit_skipped_cells);
            Check(accounted == report.total_manifest_cells &&
                      report.decoded_cells == report.geometry.terrain_cells.size() &&
                      report.decoded_cells == report.decoded_cell_indices.size() &&
                      report.truncated_by_budget == (report.limit_skipped_cells > 0U),
                label);
        };

        const auto diag_vum0 = MakeVumWithVisualGeometry("BASE.TDX", 2.0F, 6.0F, 3U);
        // Fill-mode STCYCL (CL=1, WL=2 -> WL > CL) returns DecodeErrorCode::UnsupportedVariant.
        const std::vector<std::byte> fill_stcycl_vif{
            std::byte{0x01}, std::byte{0x02}, std::byte{0x00}, std::byte{0x01}};
        const auto diag_vum1_unsupported = MakeVumWithCustomVif("UNSP.TDX", fill_stcycl_vif);
        const auto diag_vum2 = MakeVumWithVisualGeometry("CELL.TDX", -10.0F, -6.0F, 4U);

        std::vector<std::byte> bad_anchor_vif;
        AppendVifCode(bad_anchor_vif, 0x6CU, 2U);
        AppendF32(bad_anchor_vif, 2.0e6F);
        AppendF32(bad_anchor_vif, 0.0F);
        AppendF32(bad_anchor_vif, 0.0F);
        AppendF32(bad_anchor_vif, 1.0F);
        AppendF32(bad_anchor_vif, 3.0e6F);
        AppendF32(bad_anchor_vif, 0.0F);
        AppendF32(bad_anchor_vif, 0.0F);
        AppendF32(bad_anchor_vif, 1.0F);
        const auto diag_vum_bad_anchor = MakeVumWithCustomVif("BAD0.TDX", bad_anchor_vif);
        auto diag_vum_extreme_materials = diag_vum0;
        WriteU32(diag_vum_extreme_materials, 24U, 0xFFFFFFFFU);

        const auto diag_cell0 = MakeCellHog(
            "CELL0.VUM", diag_vum0, {HogMember{.name = "C0.COL", .payload = col_a}});
        const auto diag_cell1_unsupported = MakeCellHog(
            "CELL1.VUM", diag_vum1_unsupported, {HogMember{.name = "C1.COL", .payload = col_a}});
        const auto diag_cell2 = MakeCellHog(
            "CELL2.VUM", diag_vum2, {HogMember{.name = "C2.COL", .payload = col_b}});

        const auto diag_cell_truncated_vum = MakeCellHog(
            "CELL1.VUM", Bytes("not-vum"), {HogMember{.name = "C1.COL", .payload = col_a}});
        const auto diag_cell_bad_anchor = MakeCellHog(
            "CELL2.VUM", diag_vum_bad_anchor, {HogMember{.name = "C2.COL", .payload = col_b}});
        const auto diag_cell_extreme_materials = MakeCellHog(
            "CELL1.VUM", diag_vum_extreme_materials, {HogMember{.name = "C1.COL", .payload = col_a}});
        const auto diag_cell_no_vum = MakeHog(
            {HogMember{.name = "C0.COL", .payload = col_a}}, 11U);

        const auto diag_pop3 = MakeMultiCellPop({"CELL0.VUM", "CELL1.VUM", "CELL2.VUM"});
        const auto diag_pop2 = MakeMultiCellPop({"CELL0.VUM", "CELL1.VUM"});
        const auto diag_pop1 = MakeMultiCellPop({"CELL0.VUM"});

        const auto diag_data_hog = MakeHog({
            HogMember{.name = "CELL0.HOG", .payload = diag_cell0},
            HogMember{.name = "CELL1.HOG", .payload = diag_cell1_unsupported},
            HogMember{.name = "CELL2.HOG", .payload = diag_cell2},
        });
        const auto diag_malformed_vums_hog = MakeHog({
            HogMember{.name = "CELL0.HOG", .payload = diag_cell0},
            HogMember{.name = "CELL1.HOG", .payload = diag_cell_truncated_vum},
            HogMember{.name = "CELL2.HOG", .payload = diag_cell_bad_anchor},
        });
        const auto diag_extreme_materials_hog = MakeHog({
            HogMember{.name = "CELL0.HOG", .payload = diag_cell0},
            HogMember{.name = "CELL1.HOG", .payload = diag_cell_extreme_materials},
        });
        const auto diag_corrupt_cell_hog = MakeHog({
            HogMember{.name = "CELL0.HOG", .payload = diag_cell0},
            HogMember{
                .name = "CELL1.HOG",
                .payload = Bytes("corrupt-nested-cell-hog-payload-over-24-bytes"),
            },
        });
        const auto diag_no_vum_data_hog = MakeHog({
            HogMember{.name = "CELL0.HOG", .payload = diag_cell_no_vum},
        });

        SyntheticIsoDir diag_root{
            .name = "",
            .files =
                {
                    SyntheticIsoFile{
                        .name = "SYSTEM.CNF",
                        .payload = Bytes("BOOT2 = cdrom0:\\SCUS_972.64;1\r\n"),
                    },
                    SyntheticIsoFile{
                        .name = "SCUS_972.64",
                        .payload = Bytes("synthetic boot placeholder"),
                    },
                },
            .subdirs =
                {
                    SyntheticIsoDir{
                        .name = "GAMEDATA",
                        .files = {},
                        .subdirs =
                            {
                                SyntheticIsoDir{
                                    .name = "MINSK",
                                    .files =
                                        {
                                            SyntheticIsoFile{
                                                .name = "DATA.POP", .payload = diag_pop3},
                                            SyntheticIsoFile{
                                                .name = "DATA.HOG", .payload = diag_data_hog},
                                            SyntheticIsoFile{
                                                .name = "TEX.HOG", .payload = MakeEmptyHog()},
                                            SyntheticIsoFile{
                                                .name = "MAPTEX.HOG", .payload = MakeEmptyHog()},
                                        },
                                    .subdirs = {},
                                },
                                SyntheticIsoDir{
                                    .name = "MALFORM1",
                                    .files =
                                        {
                                            SyntheticIsoFile{
                                                .name = "DATA.POP", .payload = diag_pop3},
                                            SyntheticIsoFile{
                                                .name = "DATA.HOG",
                                                .payload = diag_malformed_vums_hog},
                                            SyntheticIsoFile{
                                                .name = "TEX.HOG", .payload = MakeEmptyHog()},
                                            SyntheticIsoFile{
                                                .name = "MAPTEX.HOG", .payload = MakeEmptyHog()},
                                        },
                                    .subdirs = {},
                                },
                                SyntheticIsoDir{
                                    .name = "MALFORM2",
                                    .files =
                                        {
                                            SyntheticIsoFile{
                                                .name = "DATA.POP", .payload = diag_pop2},
                                            SyntheticIsoFile{
                                                .name = "DATA.HOG",
                                                .payload = diag_extreme_materials_hog},
                                            SyntheticIsoFile{
                                                .name = "TEX.HOG", .payload = MakeEmptyHog()},
                                            SyntheticIsoFile{
                                                .name = "MAPTEX.HOG", .payload = MakeEmptyHog()},
                                        },
                                    .subdirs = {},
                                },
                                SyntheticIsoDir{
                                    .name = "BADDATA",
                                    .files =
                                        {
                                            SyntheticIsoFile{
                                                .name = "DATA.HOG",
                                                .payload = Bytes("not-a-valid-data-hog")},
                                        },
                                    .subdirs = {},
                                },
                                SyntheticIsoDir{
                                    .name = "BADCELL",
                                    .files =
                                        {
                                            SyntheticIsoFile{
                                                .name = "DATA.POP", .payload = diag_pop2},
                                            SyntheticIsoFile{
                                                .name = "DATA.HOG",
                                                .payload = diag_corrupt_cell_hog},
                                            SyntheticIsoFile{
                                                .name = "TEX.HOG", .payload = MakeEmptyHog()},
                                            SyntheticIsoFile{
                                                .name = "MAPTEX.HOG", .payload = MakeEmptyHog()},
                                        },
                                    .subdirs = {},
                                },
                                SyntheticIsoDir{
                                    .name = "NOVUM1",
                                    .files =
                                        {
                                            SyntheticIsoFile{
                                                .name = "DATA.POP", .payload = diag_pop1},
                                            SyntheticIsoFile{
                                                .name = "DATA.HOG",
                                                .payload = diag_no_vum_data_hog},
                                            SyntheticIsoFile{
                                                .name = "TEX.HOG", .payload = MakeEmptyHog()},
                                            SyntheticIsoFile{
                                                .name = "MAPTEX.HOG", .payload = MakeEmptyHog()},
                                        },
                                    .subdirs = {},
                                },
                            },
                    },
                },
        };

        const auto diag_iso_path = iso_dir / (sentinel + "-visual-diag.iso");
        Check(WriteBytes(diag_iso_path, BuildSyntheticIso9660Image(diag_root)),
            "visual-geometry diagnostic synthetic ISO image is written");

        auto diag_service = omega::content::GameDataService::Open({.root = diag_iso_path});
        Check(diag_service.has_value(), "visual-geometry diagnostic ISO service opens");
        if (diag_service)
        {
            auto manifest = diag_service->LoadLevelManifest("minsk");
            Check(manifest && manifest->terrain_cells.size() == 3U,
                "diagnostic 3-cell ISO manifest loads cleanly");
            if (manifest)
            {
                // Strict loader fails closed on UnsupportedVariant in cell 1.
                auto strict_res = diag_service->LoadLevelVisualGeometry(*manifest);
                CheckDecodeError(strict_res, omega::asset::DecodeErrorCode::UnsupportedVariant,
                    "strict LoadLevelVisualGeometry still fails closed on UnsupportedVariant cell");

                // Fail-soft diagnostic loader returns cells 0 and 2 and counts cell 1 honestly.
                auto diag_res = diag_service->LoadLevelVisualGeometryDiagnostic(*manifest);
                Check(diag_res.has_value(),
                    "LoadLevelVisualGeometryDiagnostic succeeds across mixed UnsupportedVariant cells");
                if (diag_res)
                {
                    check_reconciled(*diag_res,
                        "diagnostic report reconciles decoded + skipped counters to manifest total");
                    Check(diag_res->total_manifest_cells == 3U &&
                              diag_res->cells_attempted == 3U &&
                              diag_res->decoded_cells == 2U &&
                              diag_res->unsupported_variant_cells == 1U &&
                              diag_res->malformed_cells == 0U &&
                              diag_res->limit_skipped_cells == 0U &&
                              !diag_res->truncated_by_budget &&
                              diag_res->decoded_cell_indices ==
                                  std::vector<std::uint32_t>{0U, 2U} &&
                              diag_res->geometry.terrain_cells.size() == 2U,
                        "diagnostic report records exact counts and preserves cell indices {0, 2}");
                    if (diag_res->geometry.terrain_cells.size() == 2U)
                    {
                        const auto& c0 = diag_res->geometry.terrain_cells[0];
                        const auto& c2 = diag_res->geometry.terrain_cells[1];
                        Check(c0.meshes.size() == 1U && c0.meshes[0].positions.size() == 3U &&
                                  c0.meshes[0].triangle_indices.size() == 3U &&
                                  std::fabs(c0.meshes[0].positions[0].x - 4.0F) < 0.02F,
                            "diagnostic cell 0 preserves expected decoded geometry");
                        Check(c2.meshes.size() == 1U && c2.meshes[0].positions.size() == 4U &&
                                  c2.meshes[0].triangle_indices.size() == 6U &&
                                  std::fabs(c2.meshes[0].positions[0].x - (-8.0F)) < 0.02F,
                            "diagnostic cell 2 preserves expected decoded geometry");
                    }
                }

                // max_cells = 1 caps attempted cells and reconciles remaining cells to limit_skipped.
                auto capped1 = diag_service->LoadLevelVisualGeometryDiagnostic(*manifest, 1U);
                Check(capped1.has_value(),
                    "LoadLevelVisualGeometryDiagnostic max_cells=1 succeeds");
                if (capped1)
                {
                    check_reconciled(*capped1,
                        "max_cells=1 diagnostic report reconciles to total_manifest_cells");
                    Check(capped1->total_manifest_cells == 3U &&
                              capped1->cells_attempted == 1U &&
                              capped1->decoded_cells == 1U &&
                              capped1->unsupported_variant_cells == 0U &&
                              capped1->malformed_cells == 0U &&
                              capped1->limit_skipped_cells == 2U &&
                              capped1->truncated_by_budget &&
                              capped1->decoded_cell_indices == std::vector<std::uint32_t>{0U} &&
                              capped1->geometry.terrain_cells.size() == 1U,
                        "max_cells=1 returns cell 0, skips 2 cells, and sets truncated_by_budget");
                }

                // Empty manifest succeeds with zero counts and no truncation.
                auto empty_manifest = *manifest;
                empty_manifest.terrain_cells.clear();
                auto empty_diag =
                    diag_service->LoadLevelVisualGeometryDiagnostic(empty_manifest);
                Check(empty_diag && empty_diag->total_manifest_cells == 0U &&
                          empty_diag->cells_attempted == 0U &&
                          empty_diag->decoded_cells == 0U &&
                          empty_diag->unsupported_variant_cells == 0U &&
                          empty_diag->malformed_cells == 0U &&
                          empty_diag->limit_skipped_cells == 0U &&
                          !empty_diag->truncated_by_budget &&
                          empty_diag->decoded_cell_indices.empty() &&
                          empty_diag->geometry.terrain_cells.empty(),
                    "empty manifest produces clean zeroed diagnostic report");

                // Tight decode_limits.maximum_output_bytes keeps cell 0 and skips over-budget cells.
                constexpr std::uint64_t cell0_output_bytes =
                    sizeof(omega::retail::VumVisualGeometryIR) +
                    sizeof(omega::retail::VumVisualMeshIR) +
                    3U * (sizeof(omega::asset::Float3IR) + sizeof(std::array<float, 2>) +
                             sizeof(omega::asset::Float3IR)) +
                    3U * sizeof(std::uint32_t);
                {
                    // Exact fit for cell 0 plus root struct for cell 1, too small for cell 2 mesh.
                    auto tight_out_cfg =
                        omega::content::GameDataServiceConfig{.root = diag_iso_path};
                    tight_out_cfg.decode_limits.maximum_output_bytes =
                        sizeof(omega::content::LevelVisualGeometryIR) + cell0_output_bytes +
                        sizeof(omega::retail::VumVisualGeometryIR);
                    auto tight_out_svc =
                        omega::content::GameDataService::Open(std::move(tight_out_cfg));
                    Check(tight_out_svc.has_value(),
                        "tight output-budget diagnostic ISO service opens");
                    if (tight_out_svc)
                    {
                        auto tight_res =
                            tight_out_svc->LoadLevelVisualGeometryDiagnostic(*manifest);
                        Check(tight_res.has_value(),
                            "tight maximum_output_bytes diagnostic call succeeds with partial cells");
                        if (tight_res)
                        {
                            check_reconciled(*tight_res,
                                "tight output-budget report reconciles to total_manifest_cells");
                            Check(tight_res->total_manifest_cells == 3U &&
                                      tight_res->cells_attempted == 3U &&
                                      tight_res->decoded_cells == 1U &&
                                      tight_res->unsupported_variant_cells == 1U &&
                                      tight_res->malformed_cells == 0U &&
                                      tight_res->limit_skipped_cells == 1U &&
                                      tight_res->truncated_by_budget &&
                                      tight_res->decoded_cell_indices ==
                                          std::vector<std::uint32_t>{0U} &&
                                      tight_res->geometry.terrain_cells.size() == 1U,
                                "tight output budget retains cell 0, classifies cell 1 unsupported, and skips cell 2");
                        }
                    }
                }
                {
                    // Exact fit for cell 0 only (zero output headroom left after cell 0).
                    auto exact_cell0_cfg =
                        omega::content::GameDataServiceConfig{.root = diag_iso_path};
                    exact_cell0_cfg.decode_limits.maximum_output_bytes =
                        sizeof(omega::content::LevelVisualGeometryIR) + cell0_output_bytes;
                    auto exact_cell0_svc =
                        omega::content::GameDataService::Open(std::move(exact_cell0_cfg));
                    Check(exact_cell0_svc.has_value(),
                        "exact-cell0 output-budget diagnostic ISO service opens");
                    if (exact_cell0_svc)
                    {
                        auto exact_res =
                            exact_cell0_svc->LoadLevelVisualGeometryDiagnostic(*manifest);
                        Check(exact_res.has_value(),
                            "exact-cell0 output budget returns cell 0 and skips remaining cells");
                        if (exact_res)
                        {
                            check_reconciled(*exact_res,
                                "exact-cell0 report reconciles to total_manifest_cells");
                            Check(exact_res->decoded_cells == 1U &&
                                      exact_res->limit_skipped_cells == 2U &&
                                      exact_res->truncated_by_budget &&
                                      exact_res->decoded_cell_indices ==
                                          std::vector<std::uint32_t>{0U},
                                "zero remaining output bytes skips subsequent cells without error");
                        }
                    }
                }

                // Tight maximum_nested_hog_bytes skips oversized cell 2 while retaining cell 0.
                {
                    auto nested_cap_cfg =
                        omega::content::GameDataServiceConfig{.root = diag_iso_path};
                    nested_cap_cfg.maximum_nested_hog_bytes =
                        std::max(diag_cell0.size(), diag_cell1_unsupported.size());
                    Check(diag_cell2.size() > nested_cap_cfg.maximum_nested_hog_bytes,
                        "diagnostic cell 2 exceeds nested-HOG cap chosen from cells 0 and 1");
                    auto nested_cap_svc =
                        omega::content::GameDataService::Open(std::move(nested_cap_cfg));
                    Check(nested_cap_svc.has_value(),
                        "nested-HOG cap diagnostic ISO service opens");
                    if (nested_cap_svc)
                    {
                        auto nested_res =
                            nested_cap_svc->LoadLevelVisualGeometryDiagnostic(*manifest);
                        Check(nested_res.has_value(),
                            "nested-HOG cap skips oversized cell and retains smaller cells");
                        if (nested_res)
                        {
                            check_reconciled(*nested_res,
                                "nested-HOG cap report reconciles to total_manifest_cells");
                            Check(nested_res->decoded_cells == 1U &&
                                      nested_res->unsupported_variant_cells == 1U &&
                                      nested_res->limit_skipped_cells == 1U &&
                                      nested_res->truncated_by_budget &&
                                      nested_res->decoded_cell_indices ==
                                          std::vector<std::uint32_t>{0U},
                                "nested-HOG cap skips cell 2 atomically and counts it as limit_skipped");
                        }
                    }
                }

                // Caller-tightened maximum_items (< standalone default) remains enforced rather
                // than being widened by the whole-level diagnostic default item allowance.
                {
                    auto tight_items_cfg =
                        omega::content::GameDataServiceConfig{.root = diag_iso_path};
                    tight_items_cfg.decode_limits.maximum_items = 30U;
                    auto tight_items_svc =
                        omega::content::GameDataService::Open(std::move(tight_items_cfg));
                    Check(tight_items_svc.has_value(),
                        "tight maximum_items diagnostic ISO service opens");
                    if (tight_items_svc)
                    {
                        auto tight_items_res =
                            tight_items_svc->LoadLevelVisualGeometryDiagnostic(*manifest);
                        Check(tight_items_res.has_value(),
                            "tight maximum_items diagnostic call succeeds with partial cells");
                        if (tight_items_res)
                        {
                            check_reconciled(*tight_items_res,
                                "tight maximum_items report reconciles to total_manifest_cells");
                            Check(tight_items_res->decoded_cells == 1U &&
                                      tight_items_res->unsupported_variant_cells == 1U &&
                                      tight_items_res->limit_skipped_cells == 1U &&
                                      tight_items_res->truncated_by_budget &&
                                      tight_items_res->decoded_cell_indices ==
                                          std::vector<std::uint32_t>{0U},
                                "caller-tightened maximum_items retains cell 0 and skips cell 2");
                        }
                    }
                }
            }

            // Malformed / truncated VUM payloads are counted under malformed_cells.
            auto malform_manifest = diag_service->LoadLevelManifest("malform1");
            Check(malform_manifest && malform_manifest->terrain_cells.size() == 3U,
                "malformed-VUM 3-cell manifest loads");
            if (malform_manifest)
            {
                auto malform_diag =
                    diag_service->LoadLevelVisualGeometryDiagnostic(*malform_manifest);
                Check(malform_diag.has_value(),
                    "diagnostic loader skips truncated and malformed VUM payloads");
                if (malform_diag)
                {
                    check_reconciled(*malform_diag,
                        "malformed-VUM diagnostic report reconciles to total_manifest_cells");
                    Check(malform_diag->total_manifest_cells == 3U &&
                              malform_diag->cells_attempted == 3U &&
                              malform_diag->decoded_cells == 1U &&
                              malform_diag->unsupported_variant_cells == 0U &&
                              malform_diag->malformed_cells == 2U &&
                              malform_diag->limit_skipped_cells == 0U &&
                              !malform_diag->truncated_by_budget &&
                              malform_diag->decoded_cell_indices ==
                                  std::vector<std::uint32_t>{0U},
                        "truncated and out-of-range-anchor VUM cells count as malformed_cells");
                }
            }

            // Corrupt extreme header counts count as malformed_cells, never truncated_by_budget.
            auto malform2_manifest = diag_service->LoadLevelManifest("malform2");
            Check(malform2_manifest && malform2_manifest->terrain_cells.size() == 2U,
                "corrupt-header VUM 2-cell manifest loads");
            if (malform2_manifest)
            {
                auto malform2_diag =
                    diag_service->LoadLevelVisualGeometryDiagnostic(*malform2_manifest);
                Check(malform2_diag.has_value(),
                    "diagnostic loader skips corrupt-header VUM payload without aborting");
                if (malform2_diag)
                {
                    check_reconciled(*malform2_diag,
                        "corrupt-header VUM diagnostic report reconciles to total_manifest_cells");
                    Check(malform2_diag->total_manifest_cells == 2U &&
                              malform2_diag->cells_attempted == 2U &&
                              malform2_diag->decoded_cells == 1U &&
                              malform2_diag->unsupported_variant_cells == 0U &&
                              malform2_diag->malformed_cells == 1U &&
                              malform2_diag->limit_skipped_cells == 0U &&
                              !malform2_diag->truncated_by_budget &&
                              malform2_diag->decoded_cell_indices ==
                                  std::vector<std::uint32_t>{0U},
                        "corrupt-header VUM cell counts as malformed_cells with truncated_by_budget=false");
                }
            }

            // Container/archive corruption and broken references still fail closed.
            if (manifest)
            {
                auto bad_data_manifest = *manifest;
                bad_data_manifest.data_hog_source.game_path = "GAMEDATA/BADDATA/DATA.HOG";
                auto bad_data_res =
                    diag_service->LoadLevelVisualGeometryDiagnostic(bad_data_manifest);
                CheckError(bad_data_res, omega::content::GameDataErrorCode::MalformedArchive,
                    "diagnostic loader fails closed with MalformedArchive on corrupt DATA.HOG");
                if (!bad_data_res)
                    check_no_host_path(
                        bad_data_res.error(), "corrupt DATA.HOG error omits host path");

                auto missing_cell_manifest = *manifest;
                missing_cell_manifest.terrain_cells[1].data_hog_entry = "MISSING.HOG";
                auto missing_cell_res =
                    diag_service->LoadLevelVisualGeometryDiagnostic(missing_cell_manifest);
                CheckDecodeError(missing_cell_res, omega::asset::DecodeErrorCode::InvalidReference,
                    "diagnostic loader fails closed with DecodeFailed on missing cell entry");
                if (!missing_cell_res)
                    check_no_host_path(
                        missing_cell_res.error(), "missing cell entry error omits host path");
            }

            auto bad_cell_manifest = diag_service->LoadLevelManifest("badcell");
            Check(bad_cell_manifest.has_value(), "corrupt cell-HOG manifest loads");
            if (bad_cell_manifest)
            {
                auto res = diag_service->LoadLevelVisualGeometryDiagnostic(*bad_cell_manifest);
                CheckError(res, omega::content::GameDataErrorCode::MalformedArchive,
                    "diagnostic loader fails closed with MalformedArchive on corrupt cell HOG");
                if (!res)
                    check_no_host_path(res.error(), "corrupt cell HOG error omits host path");
            }

            auto no_vum_manifest = diag_service->LoadLevelManifest("novum1");
            Check(no_vum_manifest.has_value(), "missing VUM-member manifest loads");
            if (no_vum_manifest)
            {
                auto res = diag_service->LoadLevelVisualGeometryDiagnostic(*no_vum_manifest);
                CheckDecodeError(res, omega::asset::DecodeErrorCode::InvalidReference,
                    "diagnostic loader fails closed with DecodeFailed when cell HOG lacks VUM");
                if (!res)
                    check_no_host_path(res.error(), "missing VUM member error omits host path");
            }

            // Moved-from service fails closed with ForeignService.
            if (manifest)
            {
                omega::content::GameDataService moved_diag_service = std::move(*diag_service);
                (void)moved_diag_service;
                auto moved_res = diag_service->LoadLevelVisualGeometryDiagnostic(*manifest);
                CheckError(moved_res, omega::content::GameDataErrorCode::ForeignService,
                    "moved-from service LoadLevelVisualGeometryDiagnostic fails with ForeignService");
                if (!moved_res)
                    check_no_host_path(
                        moved_res.error(), "moved-from diagnostic error omits host path");
            }
        }
    }

    std::filesystem::remove_all(iso_dir, dir_error);
    Check(!dir_error, "rich ISO test temporary directory is removed");
}

void RunWave30ModularActorWeaponAndBnkTests(const std::int64_t nonce)
{
    static_assert(omega::content::kMaxAgentBodyVariants == 12U);
    static_assert(omega::content::kMaxAgentHeadVariants == 12U);
    static_assert(omega::content::PackAgentVariant(3U, 7U) == 0x0703U);
    static_assert(omega::content::UnpackAgentBodyVariant(0x0703U) == 3U);
    static_assert(omega::content::UnpackAgentHeadVariant(0x0703U) == 7U);

    const auto root = std::filesystem::temp_directory_path() /
        ("openomega-wave30-core-" + std::to_string(nonce));
    std::error_code dir_error;
    std::filesystem::remove_all(root, dir_error);

    auto push_u8 = [](std::vector<std::byte>& out, const std::uint8_t v) {
        out.push_back(static_cast<std::byte>(v));
    };
    auto push_u16 = [&](std::vector<std::byte>& out, const std::uint16_t v) {
        push_u8(out, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(out, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };
    auto push_u32 = [&](std::vector<std::byte>& out, const std::uint32_t v) {
        push_u8(out, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(out, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
        push_u8(out, static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
        push_u8(out, static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
    };
    auto push_f32 = [&](std::vector<std::byte>& out, const float v) {
        push_u32(out, std::bit_cast<std::uint32_t>(v));
    };
    auto push_vif = [&](std::vector<std::byte>& out, const std::uint8_t cmd,
                        const std::uint8_t num, const std::uint16_t imm) {
        push_u32(out, static_cast<std::uint32_t>(imm) |
                          (static_cast<std::uint32_t>(num) << 16U) |
                          (static_cast<std::uint32_t>(cmd) << 24U));
    };

    auto build_skel21 = [&](const float neck_z_bias) {
        std::vector<std::byte> out;
        push_u32(out, 21U);
        push_u32(out, 0U);
        push_u32(out, 0U);
        push_u32(out, 0U);
        for (std::uint32_t i = 0U; i < 21U; ++i)
        {
            const std::int8_t parent =
                (i == 0U) ? static_cast<std::int8_t>(-1) : static_cast<std::int8_t>(i - 1U);
            push_u8(out, static_cast<std::uint8_t>(parent));
            push_u8(out, static_cast<std::uint8_t>(i));
            push_u8(out, 0U);
            push_u8(out, 0U);
            push_u32(out, 0U);
            push_f32(out, 0.0F);
            push_f32(out, 0.0F);
            push_f32(out, i == 0U ? 0.0F : (0.12F + (i == 9U ? neck_z_bias : 0.0F)));
            push_f32(out, 0.0F);
            push_f32(out, 0.0F);
            push_f32(out, 0.0F);
        }
        return out;
    };

    auto build_quad_skm = [&](const std::uint32_t bone_index, const float x0,
                              const float z0, const float z1,
                              const std::int16_t nx_fp = 0, const std::int16_t ny_fp = 256,
                              const std::int16_t nz_fp = 0, const bool neck_seam = false) {
        const auto to_fp = [](const float v) -> std::int16_t {
            return static_cast<std::int16_t>(std::lround(v * 256.0F));
        };
        const std::array<std::array<std::int16_t, 3>, 4> pts{{
            {to_fp(x0), 0, to_fp(z0)},
            {to_fp(x0 + 0.5F), 0, to_fp(z0)},
            {to_fp(x0), 0, to_fp(z1)},
            {to_fp(x0 + 0.5F), 0, to_fp(z1)},
        }};
        const auto vu1_reg = static_cast<std::uint16_t>(133U + bone_index * 7U);

        std::vector<std::byte> chunk;
        push_vif(chunk, 0x6CU, 1U, 117U);
        push_f32(chunk, 0.0F);
        push_f32(chunk, 1.0F);
        push_f32(chunk, -1.0F);
        push_f32(chunk, 16.0F);

        const std::uint8_t header_count = neck_seam ? 3U : 2U;
        push_vif(chunk, 0x6DU, header_count,
            static_cast<std::uint16_t>(0x4000U | (104U - header_count)));
        push_u16(chunk, 0U);
        push_u16(chunk, neck_seam ? 3U : 4U);
        push_u16(chunk, vu1_reg);
        push_u16(chunk, 0U);
        if (neck_seam)
        {
            // Only the last shoulder vertex follows the head.
            push_u16(chunk, 3U);
            push_u16(chunk, 1U);
            push_u16(chunk, 133U + 14U * 7U);
            push_u16(chunk, 0U);
        }
        push_u16(chunk, 4U);
        push_u16(chunk, 4U);
        push_u16(chunk, 1U);
        push_u16(chunk, 3U);

        push_vif(chunk, 0x05U, 0U, 1U);
        push_vif(chunk, 0x6DU, 8U, 0x4004U);
        for (const auto& pt : pts)
        {
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(pt[0]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(pt[1]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(pt[2]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(nz_fp) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(32768 + (pt[0] == pts[0][0] ? -128 : 256)));
            push_u16(chunk, static_cast<std::uint16_t>(32768 + (pt[2] == pts[0][2] ? 0 : 256)));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(nx_fp) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(ny_fp) + 32768));
        }

        push_vif(chunk, 0x05U, 0U, 0U);
        push_vif(chunk, 0x6EU, 1U, 80U);
        push_u8(chunk, 0x80U);
        push_u8(chunk, 0x81U);
        push_u8(chunk, 0x02U);
        push_u8(chunk, 0x03U);

        push_vif(chunk, 0x14U, 0U, 0U);
        while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
            push_u32(chunk, 0U);

        std::vector<std::byte> skm;
        push_u8(skm, 1U);
        push_u8(skm, 3U);
        push_u8(skm, static_cast<std::uint8_t>(chunk.size() / 16U));
        push_u8(skm, 4U);
        while ((skm.size() % 16U) != 0U)
            push_u8(skm, 0U);
        skm.insert(skm.end(), chunk.begin(), chunk.end());
        return skm;
    };

    auto build_skl_manifest = [](const std::string_view skel_file,
                                 const std::initializer_list<std::pair<std::string_view,
                                                                       std::string_view>> parts) {
        std::string text = "NONE_BON\r\nPRESET\r\nNONE_SHADOW\r\n";
        text.append(skel_file);
        text += "\r\n";
        for (const auto& [skm, tdx] : parts)
        {
            text.append(skm);
            text += "\r\n";
            text.append(tdx);
            text += "\r\n";
        }
        return Bytes(text);
    };

    auto build_gun_rig = [&](const float barrel_span) {
        std::vector<std::byte> buf;
        for (int j = 0; j < 2; ++j)
        {
            push_f32(buf, 0.0F);
            push_f32(buf, 0.0F);
            push_f32(buf, 0.0F);
            push_f32(buf, 1.0F);
            push_f32(buf, j == 0 ? 0.0F : barrel_span);
            push_f32(buf, 0.0F);
            push_f32(buf, 0.0F);
            push_u32(buf, 0U);
        }
        push_f32(buf, 0.0F);
        push_f32(buf, 0.0F);
        push_f32(buf, 0.0F);
        push_u32(buf, 1U);
        return buf;
    };

    auto build_adpcm_block = [](const std::uint8_t pred, const std::uint8_t shift,
                                const std::uint8_t flags, const std::uint8_t nibble_pair) {
        std::array<std::byte, 16> blk{};
        blk[0] = static_cast<std::byte>(((pred & 0x0FU) << 4U) | (shift & 0x0FU));
        blk[1] = static_cast<std::byte>(flags);
        for (std::size_t i = 2U; i < 16U; ++i)
            blk[i] = static_cast<std::byte>(nibble_pair);
        return blk;
    };

    auto build_bnk = [&](const std::vector<std::array<std::byte, 16>>& blocks) {
        constexpr std::uint32_t kTableBytes = 16U;
        const auto payload_bytes = static_cast<std::uint32_t>(blocks.size() * 16U);
        std::vector<std::byte> out;
        push_u32(out, 3U);
        push_u32(out, 2U);
        push_u32(out, 24U);
        push_u32(out, kTableBytes);
        push_u32(out, 24U + kTableBytes);
        push_u32(out, payload_bytes);
        out.push_back(std::byte{'S'});
        out.push_back(std::byte{'B'});
        out.push_back(std::byte{'N'});
        out.push_back(std::byte{'K'});
        push_u32(out, 3U);
        push_u32(out, 12U);
        push_u32(out, 0U);
        for (const auto& blk : blocks)
            out.insert(out.end(), blk.begin(), blk.end());
        return out;
    };

    // Build synthetic .BNK containing:
    // - 2-block lead-out (< 4 blocks, skipped)
    // - 4-block quiet clip (peak < 64, skipped)
    // - 620-block ambient stream (truncated to 600 blocks = 0.7619s > 0.75s, excluded from cues)
    // - 5-block cue 1 + exact duplicate 5-block cue 1 (deduplicated!)
    // - 14-block cue 2 (distinct duration/energy)
    // - 28-block cue 3 (distinct duration/energy)
    std::vector<std::array<std::byte, 16>> bnk_blocks;
    bnk_blocks.push_back(build_adpcm_block(0U, 3U, 0x00U, 0x52U));
    bnk_blocks.push_back(build_adpcm_block(0U, 3U, 0x01U, 0x52U));
    for (std::size_t i = 0U; i < 4U; ++i)
        bnk_blocks.push_back(build_adpcm_block(0U, 12U, i == 3U ? 0x01U : 0x00U, 0x11U));
    for (std::size_t i = 0U; i < 620U; ++i)
        bnk_blocks.push_back(build_adpcm_block(1U, 4U, i == 619U ? 0x01U : 0x00U, 0x4AU));
    for (int dup = 0; dup < 2; ++dup)
    {
        for (std::size_t i = 0U; i < 5U; ++i)
            bnk_blocks.push_back(build_adpcm_block(2U, 2U, i == 4U ? 0x01U : 0x00U, 0x6AU));
    }
    for (std::size_t i = 0U; i < 14U; ++i)
        bnk_blocks.push_back(build_adpcm_block(1U, 5U, i == 13U ? 0x01U : 0x00U, 0x3DU));
    for (std::size_t i = 0U; i < 28U; ++i)
        bnk_blocks.push_back(build_adpcm_block(3U, 3U, i == 27U ? 0x01U : 0x00U, 0x79U));
    const auto combat_bnk = build_bnk(bnk_blocks);

    std::vector<HogMember> char_members{
        HogMember{.name = "HERO_0.SKEL", .payload = build_skel21(0.0F)},
        HogMember{.name = "OTHER_1.SKEL", .payload = build_skel21(0.15F)},
        HogMember{.name = "TEX0.TDX", .payload = MakeDirect24Tdx(0x10U)},
        HogMember{.name = "TEX1.TDX", .payload = MakeDirect24Tdx(0x30U)},
        HogMember{.name = "TEX2.TDX", .payload = MakeDirect24Tdx(0x50U)},
        HogMember{.name = "TEX3.TDX", .payload = MakeDirect24Tdx(0x70U)},
        // Suit A body parts (8 parts, one shared neck vertex, x = 0.0)
        HogMember{.name = "SA_TORSO1.SKM", .payload = build_quad_skm(2U, 0.0F, 0.0F, 0.6F)},
        HogMember{.name = "SA_TORSO2.SKM", .payload = build_quad_skm(5U, 0.0F, 0.6F, 1.1F)},
        HogMember{.name = "SA_SHL.SKM",
            .payload = build_quad_skm(8U, 0.0F, 1.1F, 1.4F, 0, 256, 0, true)},
        HogMember{.name = "SA_ALT.SKM",
            .payload = build_quad_skm(8U, -0.5F, 1.1F, 1.4F, 0, 256, 0, true)},
        HogMember{.name = "SA_SHR.SKM", .payload = build_quad_skm(10U, 0.0F, 1.1F, 1.4F)},
        HogMember{.name = "SA_ARML.SKM", .payload = build_quad_skm(17U, 0.0F, 0.2F, 1.0F)},
        HogMember{.name = "SA_ARMR.SKM", .payload = build_quad_skm(18U, 0.0F, 0.2F, 1.0F)},
        HogMember{.name = "SA_LEGL.SKM", .payload = build_quad_skm(12U, 0.0F, -3.0F, 0.0F)},
        HogMember{.name = "SA_LEGR.SKM", .payload = build_quad_skm(16U, 0.0F, -3.0F, 0.0F)},
        // Headless Base Suit B parts (9 parts, !uses_joint_14, x = 2.0)
        HogMember{.name = "SB_TORSO1.SKM", .payload = build_quad_skm(2U, 2.0F, 0.0F, 0.6F)},
        HogMember{.name = "SB_TORSO2.SKM", .payload = build_quad_skm(5U, 2.0F, 0.6F, 1.1F)},
        HogMember{.name = "SB_PACK.SKM", .payload = build_quad_skm(5U, 2.0F, 0.4F, 1.0F)},
        HogMember{.name = "SB_SHL.SKM", .payload = build_quad_skm(8U, 2.0F, 1.1F, 1.4F)},
        HogMember{.name = "SB_SHR.SKM", .payload = build_quad_skm(10U, 2.0F, 1.1F, 1.4F)},
        HogMember{.name = "SB_ARML.SKM", .payload = build_quad_skm(19U, 2.0F, 0.2F, 1.0F)},
        HogMember{.name = "SB_ARMR.SKM", .payload = build_quad_skm(20U, 2.0F, 0.2F, 1.0F)},
        HogMember{.name = "SB_LEGL.SKM", .payload = build_quad_skm(12U, 2.0F, -3.0F, 0.0F)},
        HogMember{.name = "SB_LEGR.SKM", .payload = build_quad_skm(16U, 2.0F, -3.0F, 0.0F)},
        // Head clusters on joint 14 (HEAD_B* carry distinct +Z normals to test modular normal merge)
        HogMember{.name = "HEAD_A.SKM", .payload = build_quad_skm(14U, 0.0F, 1.6F, 2.10F)},
        HogMember{.name = "HEAD_B1.SKM",
            .payload = build_quad_skm(14U, 0.25F, 1.6F, 2.00F, 0, 0, 256)},
        HogMember{.name = "HEAD_B2.SKM",
            .payload = build_quad_skm(14U, 0.25F, 2.00F, 2.35F, 0, 0, 256)},
        HogMember{.name = "HEAD_OTHER.SKM",
            .payload = build_quad_skm(14U, -1.0F, 1.6F, 2.90F, 256, 0, 0)},
        // 1. AGENT_A.SKL (headed on HERO_0.SKEL: 8 Suit A + 1 HEAD_A = 9 parts)
        HogMember{
            .name = "A_AGENT1.SKL",
            .payload = build_skl_manifest("HERO_0.SKEL",
                {
                    {"SA_TORSO1", "TEX0"}, {"SA_TORSO2", "TEX0"},
                    {"SA_SHL", "TEX1"},    {"SA_SHR", "TEX1"},
                    {"SA_ARML", "TEX2"},   {"SA_ARMR", "TEX2"},
                    {"SA_LEGL", "TEX3"},   {"SA_LEGR", "TEX3"},
                    {"HEAD_A", "TEX0"},
                }),
        },
        // A material option preceding B must not displace its saved selection.
        HogMember{
            .name = "A_AGENT2.SKL",
            .payload = build_skl_manifest("HERO_0.SKEL",
                {
                    {"SA_TORSO1", "TEX0"}, {"SA_TORSO2", "TEX0"},
                    {"SA_SHL", "TEX1"},    {"SA_SHR", "TEX1"},
                    {"SA_ARML", "TEX2"},   {"SA_ARMR", "TEX2"},
                    {"SA_LEGL", "TEX3"},   {"SA_LEGR", "TEX3"},
                    {"HEAD_A", "TEX1"},
                }),
        },
        // A second material needs a new slot after the existing choices.
        HogMember{
            .name = "A_AGENT3.SKL",
            .payload = build_skl_manifest("HERO_0.SKEL",
                {
                    {"SA_TORSO1", "TEX0"}, {"SA_TORSO2", "TEX0"},
                    {"SA_SHL", "TEX1"},    {"SA_SHR", "TEX1"},
                    {"SA_ARML", "TEX2"},   {"SA_ARMR", "TEX2"},
                    {"SA_LEGL", "TEX3"},   {"SA_LEGR", "TEX3"},
                    {"HEAD_A", "TEX2"},
                }),
        },
        // 2. AGENT_B.SKL (headed on HERO_0.SKEL: 8 Suit A + 2 HEAD_B* = 10 parts)
        HogMember{
            .name = "B_AGENT2.SKL",
            .payload = build_skl_manifest("HERO_0.SKEL",
                {
                    {"SA_TORSO1", "TEX0"}, {"SA_TORSO2", "TEX0"},
                    {"SA_SHL", "TEX1"},    {"SA_SHR", "TEX1"},
                    {"SA_ARML", "TEX2"},   {"SA_ARMR", "TEX2"},
                    {"SA_LEGL", "TEX3"},   {"SA_LEGR", "TEX3"},
                    {"HEAD_B1", "TEX1"},   {"HEAD_B2", "TEX2"},
                }),
        },
        // A distinct body with a different retained shoulder still wears head B.
        HogMember{
            .name = "B_AGENT3.SKL",
            .payload = build_skl_manifest("HERO_0.SKEL",
                {
                    {"SA_TORSO1", "TEX3"}, {"SA_TORSO2", "TEX0"},
                    {"SA_ALT", "TEX1"},    {"SA_SHR", "TEX1"},
                    {"SA_ARML", "TEX2"},   {"SA_ARMR", "TEX2"},
                    {"SA_LEGL", "TEX3"},   {"SA_LEGR", "TEX3"},
                    {"HEAD_B1", "TEX1"},   {"HEAD_B2", "TEX2"},
                }),
        },
        // 3. C_OTHER_SKEL.SKL (headed on OTHER_1.SKEL: 8 Suit A + HEAD_OTHER = 9 parts)
        HogMember{
            .name = "C_OTHER.SKL",
            .payload = build_skl_manifest("OTHER_1.SKEL",
                {
                    {"SA_TORSO1", "TEX0"},   {"SA_TORSO2", "TEX0"},
                    {"SA_SHL", "TEX1"},      {"SA_SHR", "TEX1"},
                    {"SA_ARML", "TEX2"},     {"SA_ARMR", "TEX2"},
                    {"SA_LEGL", "TEX3"},     {"SA_LEGR", "TEX3"},
                    {"HEAD_OTHER", "TEX3"},
                }),
        },
        // 4. D_BASE_SUIT.SKL (headless full-body base suit on HERO_0.SKEL: 9 parts, 0 joint-14)
        HogMember{
            .name = "D_BASESUIT.SKL",
            .payload = build_skl_manifest("HERO_0.SKEL",
                {
                    {"SB_TORSO1", "TEX0"}, {"SB_TORSO2", "TEX0"}, {"SB_PACK", "TEX1"},
                    {"SB_SHL", "TEX1"},    {"SB_SHR", "TEX1"},    {"SB_ARML", "TEX2"},
                    {"SB_ARMR", "TEX2"},   {"SB_LEGL", "TEX3"},   {"SB_LEGR", "TEX3"},
                }),
        },
    };

    std::filesystem::create_directories(root / "GAMEDATA" / "COMMON", dir_error);
    std::filesystem::create_directories(root / "GAMEDATA" / "MINSK", dir_error);
    std::filesystem::create_directories(root / "GAMEDATA" / "QUIET", dir_error);
    std::filesystem::create_directories(root / "GAMEDATA" / "WPNTEST", dir_error);

    auto build_strip_skm = [&](const std::uint8_t vert_count, const float x0, const float x1,
                               const float y1, const float z1, const std::int16_t nx_fp,
                               const std::int16_t ny_fp, const std::int16_t nz_fp) {
        const auto to_fp = [](const float v) -> std::int16_t {
            return static_cast<std::int16_t>(std::lround(v * 256.0F));
        };
        std::vector<std::byte> chunk;
        push_vif(chunk, 0x6CU, 1U, 117U);
        push_f32(chunk, 0.0F);
        push_f32(chunk, 1.0F);
        push_f32(chunk, -1.0F);
        push_f32(chunk, 16.0F);
        push_vif(chunk, 0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | (104U - 2U)));
        push_u16(chunk, 0U);
        push_u16(chunk, vert_count);
        push_u16(chunk, 133U);
        push_u16(chunk, 0U);
        push_u16(chunk, vert_count);
        push_u16(chunk, vert_count);
        push_u16(chunk, 1U);
        push_u16(chunk, 3U);
        push_vif(chunk, 0x05U, 0U, 1U);
        push_vif(chunk, 0x6DU, static_cast<std::uint8_t>(vert_count * 2U), 0x4004U);
        for (std::uint8_t i = 0U; i < vert_count; ++i)
        {
            const float t = vert_count > 1U
                                ? static_cast<float>(i) / static_cast<float>(vert_count - 1U)
                                : 0.0F;
            const float px = x0 + (x1 - x0) * t;
            const float py = (i & 1U) != 0U ? y1 : 0.0F;
            const float pz = (i & 2U) != 0U ? z1 : 0.0F;
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(to_fp(px)) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(to_fp(py)) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(to_fp(pz)) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(nz_fp) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(32768 + ((i & 1U) != 0U ? 192 : 64)));
            push_u16(chunk, static_cast<std::uint16_t>(32768 + ((i & 2U) != 0U ? 192 : 64)));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(nx_fp) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(ny_fp) + 32768));
        }
        push_vif(chunk, 0x05U, 0U, 0U);
        const auto adc_qwords = static_cast<std::uint8_t>((vert_count + 3U) / 4U);
        push_vif(chunk, 0x6EU, adc_qwords, 80U);
        for (std::uint8_t vi = 0U; vi < adc_qwords * 4U; ++vi)
        {
            if (vi < vert_count)
                push_u8(chunk, static_cast<std::uint8_t>((vi < 2U ? 0x80U : 0x00U) | vi));
            else
                push_u8(chunk, 0x80U);
        }
        push_vif(chunk, 0x14U, 0U, 0U);
        while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
            push_u32(chunk, 0U);
        std::vector<std::byte> skm;
        push_u8(skm, 1U);
        push_u8(skm, 3U);
        push_u8(skm, static_cast<std::uint8_t>(chunk.size() / 16U));
        push_u8(skm, vert_count);
        while ((skm.size() % 16U) != 0U)
            push_u8(skm, 0U);
        skm.insert(skm.end(), chunk.begin(), chunk.end());
        return skm;
    };
    const auto wpn_hog = MakeHog({
        HogMember{.name = "GUNSKL.GUN", .payload = build_gun_rig(2.40F)},
        HogMember{
            .name = "GUNSKL.SKL",
            .payload = build_skl_manifest(
                "GUNSKL.SKEL", {{"GS_A", "NONE_TEX"}, {"GS_B", "NONE_TEX"}, {"GS_B", "NONE_TEX"}}),
        },
        HogMember{.name = "GS_A.SKM",
            .payload = build_strip_skm(28U, 0.0F, 1.0F, 0.20F, 0.20F, 0, 256, 0)},
        HogMember{.name = "GS_B.SKM",
            .payload = build_strip_skm(4U, 1.0F, 1.2F, 0.20F, 0.20F, 0, 0, 256)},
        HogMember{.name = "COMPACT.SKM",
            .payload = build_strip_skm(8U, 0.0F, 0.85F, 0.18F, 0.18F, 0, 0, -256)},
    });
    const auto vag_single = MakeSyntheticVag(0x01U, 0x35U);
    const auto level_sfx_hog = MakeHog({
        HogMember{.name = "ONLY.VAG", .payload = vag_single},
        HogMember{.name = "COMBAT.BNK", .payload = combat_bnk},
        HogMember{.name = "SIDEARM.GUN", .payload = build_gun_rig(1.50F)},
        HogMember{.name = "RIFLE.GUN", .payload = build_gun_rig(2.40F)},
    });
    const bool ok =
        !dir_error &&
        WriteText(root / "SYSTEM.CNF", "BOOT2 = cdrom0:\\SCUS_972.64;1\r\n") &&
        WriteText(root / "SCUS_972.64", "placeholder") &&
        WriteBytes(root / "GAMEDATA" / "COMMON" / "CHARS.HOG", MakeHog(char_members)) &&
        WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.POP", MakePop()) &&
        WriteBytes(root / "GAMEDATA" / "MINSK" / "SFX.HOG", level_sfx_hog) &&
        WriteBytes(root / "GAMEDATA" / "QUIET" / "DATA.POP", MakePop()) &&
        WriteBytes(root / "GAMEDATA" / "WPNTEST" / "DATA.POP", MakePop()) &&
        WriteBytes(root / "GAMEDATA" / "WPNTEST" / "WPN.HOG", wpn_hog);
    Check(ok, "Wave 30 modular actor / .GUN / .BNK synthetic fixture written");
    if (!ok)
        return;

    auto svc = omega::content::GameDataService::Open({.root = root});
    Check(svc.has_value(), "Wave 30 synthetic GameDataService opens");
    if (svc)
    {
        // 1. Modular (body, head) composition tests
        const auto v_0_0 = svc->LoadSkinnedActorBundle(
            "MINSK", {}, omega::content::PackAgentVariant(0U, 0U));
        const auto v_0_1 = svc->LoadSkinnedActorBundle(
            "MINSK", {}, omega::content::PackAgentVariant(0U, 1U));
        const auto v_2_1 = svc->LoadSkinnedActorBundle(
            "MINSK", {}, omega::content::PackAgentVariant(2U, 1U));
        const auto v_3_1 = svc->LoadSkinnedActorBundle(
            "MINSK", {}, omega::content::PackAgentVariant(3U, 1U));
        const auto v_3_2 = svc->LoadSkinnedActorBundle(
            "MINSK", {}, omega::content::PackAgentVariant(3U, 2U));

        Check(v_0_0.has_value() && v_0_1.has_value() && v_2_1.has_value() &&
                  v_3_1.has_value() && v_3_2.has_value(),
            "modular PackAgentVariant(body, head) bundles all decode cleanly");

        if (v_0_0 && v_0_1 && v_2_1 && v_3_1 && v_3_2)
        {
            auto max_z_of = [](const omega::content::LoadedSkinnedActorBundle& b) {
                float mz = -100.0F;
                for (const auto& p : b.model.mesh.positions)
                    mz = std::max(mz, p.z);
                return mz;
            };
            auto has_joint_14 = [](const omega::content::LoadedSkinnedActorBundle& b) {
                if (!b.model.skin_influences)
                    return false;
                for (const auto& inf : *b.model.skin_influences)
                {
                    for (std::size_t k = 0U; k < inf.used_influences; ++k)
                    {
                        if (inf.joint_indices[k] == 14U && inf.weights[k] > 0.0F)
                            return true;
                    }
                }
                return false;
            };

            Check(v_0_0->decoded_part_count == 9U && v_0_1->decoded_part_count == 10U &&
                      v_0_0->model.mesh.positions.size() == 36U &&
                      v_0_1->model.mesh.positions.size() == 40U,
                "PackAgentVariant(0, 1) swaps 1-part HEAD_A for 2-part HEAD_B cluster on Suit A");
            Check(v_0_1->part_uvs.size() == 40U &&
                      v_0_1->part_uvs.front() == std::array<float, 2>{-0.5F, 0.0F} &&
                      v_0_1->part_uvs[35U] == std::array<float, 2>{1.0F, 1.0F} &&
                      v_0_1->part_uvs[36U] == std::array<float, 2>{-0.5F, 0.0F},
                "body and swapped head parts preserve signed UVs across part boundaries");
            const auto v_0_2 = svc->LoadSkinnedActorBundle(
                "MINSK", {}, omega::content::PackAgentVariant(0U, 2U));
            Check(v_0_2 && v_0_2->model.mesh.positions == v_0_0->model.mesh.positions &&
                      !v_0_2->part_ranges.empty() && !v_0_0->part_ranges.empty() &&
                      v_0_2->part_ranges.back().texture_index == 1U &&
                      v_0_0->part_ranges.back().texture_index == 0U,
                "a retained shoulder does not duplicate head B or hide the alternate material on A");
            const auto v_0_3 = svc->LoadSkinnedActorBundle(
                "MINSK", {}, omega::content::PackAgentVariant(0U, 3U));
            Check(v_0_3 && v_0_3->model.mesh.positions == v_0_0->model.mesh.positions &&
                      !v_0_3->part_ranges.empty() && v_0_3->part_ranges.back().texture_index == 2U,
                "a second additional material follows the original choices");
            const auto v_1_1 = svc->LoadSkinnedActorBundle(
                "MINSK", {}, omega::content::PackAgentVariant(1U, 1U));
            Check(v_1_1 && !v_1_1->part_ranges.empty() &&
                      v_1_1->model.mesh.positions.size() == 36U &&
                      v_1_1->part_ranges.back().texture_index < v_1_1->part_textures.size() &&
                      !v_0_0->part_textures.empty() &&
                      v_1_1->part_textures[v_1_1->part_ranges.back().texture_index] ==
                          v_0_0->part_textures.front(),
                "a body starting at the last legacy head still wraps to the first face");
            const auto& influences = v_0_1->model.skin_influences;
            Check(influences && influences->size() >= 12U &&
                      (*influences)[8U].joint_indices[0] == 8U &&
                      (*influences)[11U].joint_indices[0] == 14U &&
                      (*influences)[11U].used_influences == 1U &&
                      (*influences)[11U].weights[0] == 1.0F,
                "a neck seam retains the shoulder in the body and preserves its head weight");
            Check(std::equal(v_0_0->model.mesh.positions.begin(),
                      v_0_0->model.mesh.positions.begin() + 32,
                      v_0_1->model.mesh.positions.begin()) &&
                      has_joint_14(*v_0_1) &&
                      max_z_of(*v_0_0) < 2.20F &&
                      max_z_of(*v_0_1) > 2.30F && max_z_of(*v_0_1) < 2.60F,
                "head swap preserves Suit A body vertices, keeps joint 14, and excludes mismatched SKEL head");
            Check(max_z_of(*v_2_1) > 2.80F && has_joint_14(*v_2_1),
                "body on OTHER_1.SKEL matches only its own OTHER_1.SKEL head cluster");
            Check(v_3_1->decoded_part_count == 10U && v_3_2->decoded_part_count == 11U &&
                      v_3_1->model.mesh.positions.front().x >= 1.9F &&
                      has_joint_14(*v_3_1) && has_joint_14(*v_3_2) &&
                      v_3_1->model.mesh.positions != v_3_2->model.mesh.positions,
                "headless full-body base suit D_BASESUIT.SKL composes distinct HERO_0 head clusters cleanly");

            Check(v_0_0->part_normals.size() == v_0_0->model.mesh.positions.size() &&
                      v_0_1->part_normals.size() == v_0_1->model.mesh.positions.size() &&
                      v_2_1->part_normals.size() == v_2_1->model.mesh.positions.size() &&
                      v_3_1->part_normals.size() == v_3_1->model.mesh.positions.size() &&
                      v_3_2->part_normals.size() == v_3_2->model.mesh.positions.size(),
                "LoadSkinnedActorBundle populates part_normals index-parallel with positions across all modular variants");
            Check(v_0_1->part_normals.size() >= 40U && v_2_1->part_normals.size() >= 33U &&
                      std::fabs(v_0_1->part_normals[0].y - 1.0F) < 1.0e-4F &&
                      std::fabs(v_0_1->part_normals[31].y - 1.0F) < 1.0e-4F &&
                      std::fabs(v_0_1->part_normals[32].z - 1.0F) < 1.0e-4F &&
                      std::fabs(v_0_1->part_normals[39].z - 1.0F) < 1.0e-4F &&
                      std::fabs(v_2_1->part_normals[32].x - 1.0F) < 1.0e-4F,
                "modular head swap preserves Suit A (+Y) body normals and merges swapped head (+Z/+X) normals");
        }

        static_assert(static_cast<std::uint8_t>(omega::content::WeaponMeshArchetype::Unknown) == 0U);
        static_assert(static_cast<std::uint8_t>(omega::content::WeaponMeshArchetype::Carbine) == 1U);
        static_assert(static_cast<std::uint8_t>(omega::content::WeaponMeshArchetype::Smg) == 2U);
        static_assert(static_cast<std::uint8_t>(omega::content::WeaponMeshArchetype::Marksman) == 3U);
        static_assert(static_cast<std::uint8_t>(omega::content::WeaponMeshArchetype::Sidearm) == 4U);
        static_assert(static_cast<std::uint8_t>(omega::content::WeaponMeshArchetype::Gadget) == 5U);
        static_assert(omega::content::ClassifyWeaponArchetypeFromBarrelSpan(-0.1F) ==
                      omega::content::WeaponMeshArchetype::Unknown);
        static_assert(omega::content::ClassifyWeaponArchetypeFromBarrelSpan(1.50F) ==
                      omega::content::WeaponMeshArchetype::Sidearm);
        static_assert(omega::content::ClassifyWeaponArchetypeFromBarrelSpan(2.05F) ==
                      omega::content::WeaponMeshArchetype::Smg);
        static_assert(omega::content::ClassifyWeaponArchetypeFromBarrelSpan(2.45F) ==
                      omega::content::WeaponMeshArchetype::Carbine);
        static_assert(omega::content::ClassifyWeaponArchetypeFromBarrelSpan(2.90F) ==
                      omega::content::WeaponMeshArchetype::Marksman);

        const auto wpn_meshes = svc->LoadWeaponPreviewMeshes("WPNTEST", 3U);
        Check(wpn_meshes.has_value() && wpn_meshes->size() == 2U &&
                  (*wpn_meshes)[0].stem == "GUNSKL" &&
                  (*wpn_meshes)[0].archetype == omega::content::WeaponMeshArchetype::Carbine &&
                  (*wpn_meshes)[0].normals.size() == (*wpn_meshes)[0].model.mesh.positions.size() &&
                  (*wpn_meshes)[0].normals.size() == 36U &&
                  std::fabs((*wpn_meshes)[0].normals[0].y - 1.0F) < 1.0e-4F &&
                  std::fabs((*wpn_meshes)[0].normals[28].z - 1.0F) < 1.0e-4F &&
                  (*wpn_meshes)[1].stem == "COMPACT" &&
                  (*wpn_meshes)[1].archetype == omega::content::WeaponMeshArchetype::Sidearm &&
                  (*wpn_meshes)[1].normals.size() == (*wpn_meshes)[1].model.mesh.positions.size() &&
                  (*wpn_meshes)[1].normals.size() == 8U &&
                  std::fabs((*wpn_meshes)[1].normals[0].z - (-1.0F)) < 1.0e-4F,
            "LoadWeaponPreviewMeshes populates .SKM smooth normals and archetypes across multi-part .GUN .SKL and standalone .SKM");

        // 1b. Slot-class sorting ([0]=Primary, [1]=Sidearm, [2]=Gadget), shared-scope .GUN/.TDX
        //     resolution, .SKL->.TDX material binding, and bulky dumbbell/spool prop rejection.
        {
            // Builds a valid 2-chunk .SKM container (each chunk <= 30 verts per SKM version-3
            // kMaximumSecondaryCount=30). When weld_seam is true, chunk 1 welds at x_mid into a
            // single 100%-connected mesh; when false, chunk 1 is separated across a gap to model
            // a disconnected 2-cylinder world prop (50% < 65% primary component).
            auto build_two_chunk_strip_skm = [&](const std::uint8_t per_chunk_verts, const float x0,
                                                 const float x1, const float y1, const float z1,
                                                 const std::int16_t nx_fp, const std::int16_t ny_fp,
                                                 const std::int16_t nz_fp,
                                                 const bool weld_seam = true) {
                const auto to_fp = [](const float v) -> std::int16_t {
                    return static_cast<std::int16_t>(std::lround(v * 256.0F));
                };
                const float span = x1 - x0;
                const float c0_end = weld_seam ? (x0 + 0.5F * span) : (x0 + 0.25F * span);
                const float c1_start = weld_seam ? c0_end : (x0 + 0.75F * span);
                auto build_chunk = [&](const bool with_model_header, const float cx0,
                                       const float cx1) {
                    std::vector<std::byte> chunk;
                    if (with_model_header)
                    {
                        push_vif(chunk, 0x6CU, 1U, 117U);
                        push_f32(chunk, 0.0F);
                        push_f32(chunk, 1.0F);
                        push_f32(chunk, -1.0F);
                        push_f32(chunk, 16.0F);
                    }
                    push_vif(
                        chunk, 0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | (104U - 2U)));
                    push_u16(chunk, 0U);
                    push_u16(chunk, per_chunk_verts);
                    push_u16(chunk, 133U);
                    push_u16(chunk, 0U);
                    push_u16(chunk, per_chunk_verts);
                    push_u16(chunk, per_chunk_verts);
                    push_u16(chunk, 1U);
                    push_u16(chunk, 3U);
                    push_vif(chunk, 0x05U, 0U, 1U);
                    push_vif(
                        chunk, 0x6DU, static_cast<std::uint8_t>(per_chunk_verts * 2U), 0x4004U);
                    for (std::uint8_t i = 0U; i < per_chunk_verts; ++i)
                    {
                        const float t =
                            (weld_seam && !with_model_header && i <= 1U)
                                ? 0.0F
                                : (per_chunk_verts > 1U
                                       ? static_cast<float>(i) /
                                             static_cast<float>(per_chunk_verts - 1U)
                                       : 0.0F);
                        const float px = cx0 + (cx1 - cx0) * t;
                        const float py = (i & 1U) != 0U ? y1 : 0.0F;
                        const float pz = (i & 2U) != 0U ? z1 : 0.0F;
                        push_u16(chunk,
                            static_cast<std::uint16_t>(static_cast<std::int32_t>(to_fp(px)) + 32768));
                        push_u16(chunk,
                            static_cast<std::uint16_t>(static_cast<std::int32_t>(to_fp(py)) + 32768));
                        push_u16(chunk,
                            static_cast<std::uint16_t>(static_cast<std::int32_t>(to_fp(pz)) + 32768));
                        push_u16(chunk,
                            static_cast<std::uint16_t>(static_cast<std::int32_t>(nz_fp) + 32768));
                        push_u16(chunk, static_cast<std::uint16_t>(0 + 32768));
                        push_u16(chunk, static_cast<std::uint16_t>(0 + 32768));
                        push_u16(chunk,
                            static_cast<std::uint16_t>(static_cast<std::int32_t>(nx_fp) + 32768));
                        push_u16(chunk,
                            static_cast<std::uint16_t>(static_cast<std::int32_t>(ny_fp) + 32768));
                    }
                    push_vif(chunk, 0x05U, 0U, 0U);
                    const auto adc_qwords = static_cast<std::uint8_t>((per_chunk_verts + 3U) / 4U);
                    push_vif(chunk, 0x6EU, adc_qwords, 80U);
                    for (std::uint8_t vi = 0U; vi < adc_qwords * 4U; ++vi)
                    {
                        if (vi < per_chunk_verts)
                            push_u8(chunk, static_cast<std::uint8_t>((vi < 2U ? 0x80U : 0x00U) | vi));
                        else
                            push_u8(chunk, 0x80U);
                    }
                    push_vif(chunk, 0x14U, 0U, 0U);
                    while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
                        push_u32(chunk, 0U);
                    return chunk;
                };
                const std::vector<std::byte> chunk0 = build_chunk(true, x0, c0_end);
                const std::vector<std::byte> chunk1 = build_chunk(false, c1_start, x1);
                std::vector<std::byte> skm;
                push_u8(skm, 2U);
                push_u8(skm, 3U);
                push_u8(skm, static_cast<std::uint8_t>(chunk0.size() / 16U));
                push_u8(skm, per_chunk_verts);
                push_u8(skm, static_cast<std::uint8_t>(chunk1.size() / 16U));
                push_u8(skm, per_chunk_verts);
                while ((skm.size() % 16U) != 0U)
                    push_u8(skm, 0U);
                skm.insert(skm.end(), chunk0.begin(), chunk0.end());
                skm.insert(skm.end(), chunk1.begin(), chunk1.end());
                return skm;
            };

            const auto sort_root = std::filesystem::temp_directory_path() /
                ("openomega-wave32-wpnsort-" + std::to_string(nonce));
            std::error_code sort_err;
            std::filesystem::remove_all(sort_root, sort_err);
            std::filesystem::create_directories(sort_root / "GAMEDATA" / "COMMON", sort_err);
            std::filesystem::create_directories(sort_root / "GAMEDATA" / "TORONTO1", sort_err);
            std::filesystem::create_directories(sort_root / "GAMEDATA" / "MINSK", sort_err);
            std::filesystem::create_directories(sort_root / "GAMEDATA" / "BELARUS2", sort_err);

            // Level archive places bulky spools, an OBJ_-prefixed prop colliding with Z_CARBINE,
            // a .GUN-stem radial pinwheel/dish (aspect < 1.80), and a .GUN-stem disconnected
            // 2-cylinder prop FIRST, followed by a compact gadget and a genuine .GUN sidearm;
            // the primary carbine + its .TDX live in COMMON.
            const auto level_wpn_hog = MakeHog({
                HogMember{.name = "A_SPOOL_HEAVY.SKM",
                    .payload = build_two_chunk_strip_skm(26U, 0.0F, 1.60F, 0.85F, 0.82F, 0, 256, 0)},
                HogMember{.name = "A_SPOOL_HEAVY.TDX", .payload = MakeDirect24Tdx(0x11U)},
                HogMember{.name = "A_SPOOL_PROP.SKM",
                    .payload = build_strip_skm(24U, 0.0F, 1.60F, 0.85F, 0.82F, 0, 256, 0)},
                HogMember{.name = "A_SPOOL_PROP.TDX", .payload = MakeDirect24Tdx(0x22U)},
                HogMember{.name = "OBJ_Z_CARBINE_01.SKM",
                    .payload = build_strip_skm(28U, 0.0F, 2.45F, 0.24F, 0.12F, 0, 256, 0)},
                HogMember{.name = "OBJ_Z_CARBINE_01.TDX", .payload = MakeDirect24Tdx(0x31U)},
                HogMember{.name = "Z_CARBINE_02.SKM",
                    .payload = build_strip_skm(28U, 0.0F, 1.10F, 0.82F, 0.14F, 0, 256, 0)},
                HogMember{.name = "Z_CARBINE_02.TDX", .payload = MakeDirect24Tdx(0x32U)},
                HogMember{.name = "B_PISTOL_02.SKM",
                    .payload = build_two_chunk_strip_skm(
                        26U, 0.0F, 2.30F, 0.24F, 0.12F, 0, 256, 0, false)},
                HogMember{.name = "B_PISTOL_02.TDX", .payload = MakeDirect24Tdx(0x33U)},
                HogMember{.name = "A_GADGET.SKM",
                    .payload = build_strip_skm(12U, 0.0F, 0.48F, 0.18F, 0.13F, 0, 256, 0)},
                HogMember{.name = "B_PISTOL.GUN", .payload = build_gun_rig(1.42F)},
                HogMember{.name = "B_PISTOL.SKM",
                    .payload = build_strip_skm(26U, 0.0F, 0.44F, 0.20F, 0.06F, 0, 256, 0)},
                HogMember{.name = "B_PISTOL.TDX", .payload = MakeDirect24Tdx(0x44U)},
            });
            const auto common_wpn_hog = MakeHog({
                HogMember{.name = "Z_CARBINE.GUN", .payload = build_gun_rig(2.48F)},
                HogMember{.name = "W_Z_CARBINE_01.SKM",
                    .payload = build_strip_skm(28U, 0.0F, 1.35F, 0.24F, 0.10F, 0, 256, 0)},
                HogMember{.name = "Z_CARBINE_TEX.TDX", .payload = MakeDirect24Tdx(0x66U)},
            });
            // .SKL-bound shared weapon atlas + Marksman > SMG primary priority within same scope.
            // MARK_RIFLE uses the same 2-chunk 52-vert/48-tri builder with elongated rifle extents,
            // proving at runtime that build_two_chunk_strip_skm decodes cleanly and A_SPOOL_HEAVY /
            // B_PISTOL_02 above are rejected purely by geometry/connectivity.
            const auto skl_tex_hog = MakeHog({
                HogMember{.name = "SMG_UNIT.GUN", .payload = build_gun_rig(2.08F)},
                HogMember{.name = "W_SMG_UNIT.SKL",
                    .payload = build_skl_manifest("WRAPPER.SKEL",
                        {
                            {"SMG_PART_A", "SHARED_ATLAS"},
                            {"SMG_SUB", "SHARED_ATLAS"},
                            {"SMG_SUB", "SHARED_ATLAS"},
                        })},
                HogMember{.name = "SMG_PART_A.SKM",
                    .payload = build_strip_skm(28U, 0.0F, 0.95F, 0.24F, 0.09F, 0, 256, 0)},
                HogMember{.name = "SMG_SUB.SKM",
                    .payload = build_strip_skm(4U, 0.95F, 1.05F, 0.24F, 0.09F, 0, 256, 0)},
                HogMember{.name = "SHARED_ATLAS.TDX", .payload = MakeDirect24Tdx(0x88U)},
                HogMember{.name = "MARK_RIFLE.GUN", .payload = build_gun_rig(2.95F)},
                HogMember{.name = "MARK_RIFLE.SKM",
                    .payload = build_two_chunk_strip_skm(26U, 0.0F, 1.55F, 0.22F, 0.09F, 0, 256, 0)},
                HogMember{.name = "MARK_RIFLE.TDX", .payload = MakeDirect24Tdx(0x99U)},
            });
            // Non-.GUN level prop with Carbine-like geometry + texture must never displace a
            // COMMON .GUN rifle (Slot 0) or an untextured .GUN sidearm (Slot 1).
            const auto prop_priority_hog = MakeHog({
                HogMember{.name = "LONG_PIPE_PROP.SKM",
                    .payload = build_two_chunk_strip_skm(26U, 0.0F, 2.10F, 0.24F, 0.18F, 0, 256, 0)},
                HogMember{.name = "LONG_PIPE_PROP.TDX", .payload = MakeDirect24Tdx(0x55U)},
                HogMember{.name = "SIDE_HANDGUN.GUN", .payload = build_gun_rig(1.40F)},
                HogMember{.name = "SIDE_HANDGUN.SKM",
                    .payload = build_strip_skm(26U, 0.0F, 0.44F, 0.20F, 0.06F, 0, 256, 0)},
            });

            const bool sort_wrote =
                !sort_err &&
                WriteText(sort_root / "SYSTEM.CNF", "BOOT2 = cdrom0:\\SCUS_972.64;1\r\n") &&
                WriteText(sort_root / "SCUS_972.64", "placeholder") &&
                WriteBytes(sort_root / "GAMEDATA" / "COMMON" / "WEAPONS.HOG", common_wpn_hog) &&
                WriteBytes(sort_root / "GAMEDATA" / "TORONTO1" / "DATA.POP", MakePop()) &&
                WriteBytes(sort_root / "GAMEDATA" / "TORONTO1" / "LEVEL.HOG", level_wpn_hog) &&
                WriteBytes(sort_root / "GAMEDATA" / "MINSK" / "DATA.POP", MakePop()) &&
                WriteBytes(sort_root / "GAMEDATA" / "MINSK" / "LEVEL.HOG", skl_tex_hog) &&
                WriteBytes(sort_root / "GAMEDATA" / "BELARUS2" / "DATA.POP", MakePop()) &&
                WriteBytes(sort_root / "GAMEDATA" / "BELARUS2" / "LEVEL.HOG", prop_priority_hog);
            Check(sort_wrote, "Wave 32 weapon slot-sorting & prop-rejection fixture written");
            if (sort_wrote)
            {
                auto sort_svc = omega::content::GameDataService::Open({.root = sort_root});
                Check(sort_svc.has_value(), "Wave 32 weapon slot-sorting service opens");
                if (sort_svc)
                {
                    const auto sorted = sort_svc->LoadWeaponPreviewMeshes("TORONTO1", 3U);
                    Check(sorted.has_value() && sorted->size() == 3U,
                        "LoadWeaponPreviewMeshes returns 3 slot-sorted weapons while rejecting spool, OBJ_, radial pinwheel, and disconnected props");
                    if (sorted && sorted->size() == 3U)
                    {
                        Check((*sorted)[0].stem == "W_Z_CARBINE_01" &&
                                  (*sorted)[0].archetype ==
                                      omega::content::WeaponMeshArchetype::Carbine &&
                                  (*sorted)[0].texture.has_value() &&
                                  (*sorted)[1].stem == "B_PISTOL" &&
                                  (*sorted)[1].archetype ==
                                      omega::content::WeaponMeshArchetype::Sidearm &&
                                  (*sorted)[1].texture.has_value() &&
                                  (*sorted)[2].stem == "A_GADGET" &&
                                  (*sorted)[2].archetype ==
                                      omega::content::WeaponMeshArchetype::Gadget,
                            "LoadWeaponPreviewMeshes assigns [0]=Carbine (with COMMON .TDX), [1]=Sidearm, [2]=Gadget");
                    }

                    const auto skl_tx = sort_svc->LoadWeaponPreviewMeshes("MINSK", 3U);
                    Check(skl_tx.has_value() && skl_tx->size() == 3U &&
                              (*skl_tx)[0].stem == "MARK_RIFLE" &&
                              (*skl_tx)[0].archetype ==
                                  omega::content::WeaponMeshArchetype::Marksman &&
                              (*skl_tx)[0].model.mesh.positions.size() == 52U &&
                              (*skl_tx)[0].model.mesh.triangle_indices.size() == 48U * 3U &&
                              (*skl_tx)[0].texture.has_value() &&
                              (*skl_tx)[1].stem == "W_SMG_UNIT" &&
                              (*skl_tx)[1].archetype == omega::content::WeaponMeshArchetype::Smg &&
                              (*skl_tx)[1].texture.has_value() &&
                              (*skl_tx)[2].stem == "W_Z_CARBINE_01" &&
                              (*skl_tx)[2].archetype ==
                                  omega::content::WeaponMeshArchetype::Carbine,
                        "LoadWeaponPreviewMeshes prioritizes Marksman/Carbine over SMG in Slot 0 and resolves .SKL-bound shared atlas .TDX");

                    Check(skl_tx && skl_tx->size() == 3U && (*skl_tx)[1].texture &&
                              (*skl_tx)[1].uvs.size() >= 32U &&
                              (*skl_tx)[1].uvs[27U] == std::array<float, 2>{0.75F, 0.75F} &&
                              (*skl_tx)[1].uvs[28U] == std::array<float, 2>{0.25F, 0.25F},
                        "shared weapon atlas preserves fractional UVs across mesh parts");

                    const auto gun_over_prop = sort_svc->LoadWeaponPreviewMeshes("BELARUS2", 3U);
                    Check(gun_over_prop.has_value() && gun_over_prop->size() == 3U &&
                              (*gun_over_prop)[0].stem == "W_Z_CARBINE_01" &&
                              (*gun_over_prop)[0].archetype ==
                                  omega::content::WeaponMeshArchetype::Carbine &&
                              (*gun_over_prop)[1].stem == "SIDE_HANDGUN" &&
                              (*gun_over_prop)[1].archetype ==
                                  omega::content::WeaponMeshArchetype::Sidearm &&
                              (*gun_over_prop)[2].stem == "LONG_PIPE_PROP",
                        "LoadWeaponPreviewMeshes ranks COMMON .GUN rifle and untextured .GUN sidearm strictly ahead of textured non-.GUN level Carbine prop in Slots 0/1");

                    const auto multi_band_curves = sort_svc->LoadLevelWeaponCurves("MINSK", 8U);
                    Check(multi_band_curves.has_value() && multi_band_curves->size() == 3U,
                        "LoadLevelWeaponCurves loads Marksman/SMG/Carbine curves for MINSK");
                    if (multi_band_curves && multi_band_curves->size() == 3U)
                    {
                        // Sorted alphabetically: MARK_RIFLE, SMG_UNIT, Z_CARBINE
                        const auto& marksman = (*multi_band_curves)[0];
                        const auto& smg = (*multi_band_curves)[1];
                        const auto& carbine = (*multi_band_curves)[2];
                        Check(marksman.stem == "MARK_RIFLE" &&
                                  smg.stem == "SMG_UNIT" &&
                                  carbine.stem == "Z_CARBINE" &&
                                  std::isfinite(smg.reload_duration_seconds) &&
                                  std::isfinite(carbine.reload_duration_seconds) &&
                                  std::isfinite(marksman.reload_duration_seconds) &&
                                  smg.reload_duration_seconds >= 0.90F &&
                                  smg.reload_duration_seconds <= 2.40F &&
                                  carbine.reload_duration_seconds >= 0.90F &&
                                  carbine.reload_duration_seconds <= 2.40F &&
                                  marksman.reload_duration_seconds >= 0.90F &&
                                  marksman.reload_duration_seconds <= 2.40F &&
                                  smg.reload_duration_seconds < carbine.reload_duration_seconds &&
                                  carbine.reload_duration_seconds < marksman.reload_duration_seconds,
                            "LoadLevelWeaponCurves computes bounded deterministic reload_duration_seconds ordered SMG < Carbine < Marksman");
                    }
                }
            }
            // A differently named wrapper can bind an otherwise untextured
            // standalone item. Reopen on each change so no index is reused.
            if (sort_wrote)
            {
                const auto read_items = [&]() {
                    auto catalog = omega::content::GameDataService::Open({.root = sort_root});
                    if (catalog)
                    {
                        if (auto items = catalog->LoadWeaponPreviewMeshes("BELARUS2", 3U))
                            return std::move(*items);
                    }
                    return std::vector<omega::content::LoadedWeaponMesh>{};
                };
                const auto before = read_items();
                Check(before.size() == 3U && before[0].texture && !before[1].texture,
                    "unbound secondary and textured reference swatch are present");
                const auto check_binding = [&](const std::vector<HogMember>& extra, bool bound) {
                    if (before.size() != 3U || !before[0].texture ||
                        !WriteBytes(sort_root / "GAMEDATA" / "BELARUS2" / "EXTRA.HOG",
                            MakeHog(extra)))
                        return false;
                    const auto after = read_items();
                    if (after.size() != before.size())
                        return false;
                    for (std::size_t i = 0U; i < before.size(); ++i)
                    {
                        if (before[i].stem != after[i].stem ||
                            before[i].archetype != after[i].archetype ||
                            before[i].model != after[i].model || before[i].uvs != after[i].uvs ||
                            before[i].normals != after[i].normals ||
                            (i != 1U && before[i].texture != after[i].texture))
                            return false;
                    }
                    return bound ? after[1].texture == before[0].texture : !after[1].texture;
                };
                const HogMember wrapper{"ACCESSORY.SKL",
                    build_skl_manifest("ITEM.SKEL",
                        {{"side_handgun", "COATING"}, {"OTHER", "DUMMY"}, {"LAST", "DUMMY"}})};
                const HogMember sheet{"COATING.TDX", MakeDirect24Tdx(0x66U)};
                const HogMember decoy{"COATING_TEX.TDX", MakeDirect24Tdx(0x44U)};
                Check(check_binding({wrapper, decoy, sheet}, true),
                    "a differently named wrapper supplies the exact texture without changing slot order");
                const HogMember multi{"DISPLAY.SKL", build_skl_manifest("ITEM.SKEL",
                    {{"UNRELATED", "DUMMY"}, {"SIDE_HANDGUN", "coating"}, {"THIRD", "DUMMY"}})};
                Check(check_binding({multi, sheet}, true) &&
                          check_binding({multi, sheet, wrapper}, true),
                    "multipart and repeated identical bindings resolve the standalone material");
                const HogMember conflict{"DIFFERENT.SKL",
                    build_skl_manifest("ITEM.SKEL",
                        {{"SIDE_HANDGUN", "COATING_TEX"}, {"OTHER", "DUMMY"}, {"LAST", "DUMMY"}})};
                Check(check_binding({conflict, sheet}, false) &&
                          check_binding({conflict, {"COATING_TEX.TDX", MakeDirect24Tdx(0x66U)}}, true),
                    "the alternate declaration resolves only its own texture in isolation");
                Check(check_binding({wrapper, conflict, sheet, decoy}, false) &&
                          check_binding({conflict, wrapper, sheet, decoy}, false),
                    "conflicting wrapper materials stay unresolved in either order");
                Check(check_binding({wrapper, decoy}, false) &&
                          check_binding({wrapper, decoy, {"COATING.TDX", Bytes("bad")}}, false),
                    "missing or malformed explicit textures never borrow a similar name");
            }
            std::filesystem::remove_all(sort_root, sort_err);
        }

        // 2. .GUN weapon curves tests
        const auto curves = svc->LoadLevelWeaponCurves("MINSK", 8U);
        Check(curves.has_value() && curves->size() == 2U,
            "LoadLevelWeaponCurves loads nested .HOG .GUN rigs");
        if (curves && curves->size() == 2U)
        {
            Check((*curves)[0].stem == "RIFLE" && !(*curves)[0].is_sidearm &&
                      (*curves)[0].archetype == omega::content::WeaponMeshArchetype::Carbine &&
                      (*curves)[0].magazine_capacity == 30U &&
                      std::isfinite((*curves)[0].recoil_kick_radians) &&
                      (*curves)[0].recoil_kick_radians >= 0.008F &&
                      (*curves)[0].recoil_kick_radians <= 0.065F &&
                      std::isfinite((*curves)[0].reload_duration_seconds) &&
                      (*curves)[0].reload_duration_seconds >= 0.90F &&
                      (*curves)[0].reload_duration_seconds <= 2.40F &&
                      (*curves)[1].stem == "SIDEARM" && (*curves)[1].is_sidearm &&
                      (*curves)[1].archetype == omega::content::WeaponMeshArchetype::Sidearm &&
                      (*curves)[1].magazine_capacity == 15U &&
                      std::isfinite((*curves)[1].recoil_kick_radians) &&
                      (*curves)[1].recoil_kick_radians >= 0.008F &&
                      (*curves)[1].recoil_kick_radians <= 0.065F &&
                      std::isfinite((*curves)[1].reload_duration_seconds) &&
                      (*curves)[1].reload_duration_seconds >= 0.90F &&
                      (*curves)[1].reload_duration_seconds <= 2.40F &&
                      (*curves)[0].recoil_kick_radians != (*curves)[1].recoil_kick_radians &&
                      (*curves)[1].reload_duration_seconds < (*curves)[0].reload_duration_seconds,
                "LoadLevelWeaponCurves sorts stems deterministically and assigns curve specs, archetypes, bounded recoil, and ordered reload duration");
        }
        const auto no_curves = svc->LoadLevelWeaponCurves("QUIET", 8U);
        Check(no_curves.has_value() && no_curves->empty(),
            "LoadLevelWeaponCurves returns empty vector when no .GUN exists");

        // 3. .BNK combat/UI audio cue tests + strict .VAG isolation check
        const auto bnk_cues = svc->LoadLevelSoundBankCues("MINSK", 8U);
        Check(bnk_cues.has_value() && bnk_cues->size() == 3U,
            "LoadLevelSoundBankCues extracts 3 distinct short cues while skipping <4-blk, <64-peak, >0.75s, and duplicates");
        if (bnk_cues && bnk_cues->size() == 3U)
        {
            Check((*bnk_cues)[0].samples.size() == 5U * 28U &&
                      (*bnk_cues)[1].samples.size() == 14U * 28U &&
                      (*bnk_cues)[2].samples.size() == 28U * 28U,
                "LoadLevelSoundBankCues returns exact deduplicated short PCM16 clips");
        }
        const auto no_bnk_cues = svc->LoadLevelSoundBankCues("QUIET", 8U);
        Check(no_bnk_cues.has_value() && no_bnk_cues->empty(),
            "LoadLevelSoundBankCues returns empty vector cleanly when no .BNK exists");

        const auto vag_index = svc->IndexLevelAudio("MINSK");
        const auto vag_clips = svc->LoadLevelAudioClips("MINSK");
        Check(vag_index.has_value() && vag_index->size() == 1U &&
                  vag_clips.has_value() && vag_clips->clips.size() == 1U,
            "IndexLevelAudio and LoadLevelAudioClips remain strictly .VAG-only alongside .BNK");

        CheckError(svc->LoadLevelSoundBankCues("../MINSK"),
            omega::content::GameDataErrorCode::InvalidLevelCode,
            "LoadLevelSoundBankCues rejects invalid level codes");

        // 4. Nested OBJECTS.HOG loader slice
        const auto obj_root =
            std::filesystem::temp_directory_path() /
            ("openomega-objects-bundle-test-" + std::to_string(nonce));
        std::error_code obj_err;
        std::filesystem::remove_all(obj_root, obj_err);
        std::filesystem::create_directories(obj_root / "GAMEDATA" / "TORONTO1", obj_err);
        std::filesystem::create_directories(obj_root / "GAMEDATA" / "EMPTY1", obj_err);
        const auto valid_vum = MakeVumWithVisualGeometry("PROP.TDX", 2.0F, 6.0F, 3U);
        const auto bad_vum = std::vector<std::byte>(16U, std::byte{0});
        const auto prop_tdx = MakeDirect24Tdx(0x42U);
        const auto nested_prop_hog = MakeHog({
            {.name = "CAR_AMBULANCE.VUM", .payload = valid_vum},
            {.name = "RETRY_PROP.VUM", .payload = bad_vum},
            {.name = "RETRY_TEX.TDX", .payload = bad_vum},
            {.name = "PROP.TDX", .payload = prop_tdx},
        });
        const auto nested_dup_hog = MakeHog({
            {.name = "CAR_AMBULANCE.VUM", .payload = valid_vum},
            {.name = "RETRY_PROP.VUM", .payload = valid_vum},
            {.name = "RETRY_TEX.TDX", .payload = prop_tdx},
            {.name = "PROP.TDX", .payload = prop_tdx},
            {.name = "DOOR_GLASS.VUM", .payload = valid_vum},
        });
        const auto objects_hog = MakeHog({
            {.name = "CAR_AMBULANCE.HOG", .payload = nested_prop_hog},
            {.name = "DOOR_GLASS.HOG", .payload = nested_dup_hog},
        });
        const auto minimal_pop = MakePop();
        const bool obj_wrote =
            !obj_err &&
            WriteText(obj_root / "SYSTEM.CNF", "BOOT2 = cdrom0:\\SCUS_972.64;1\r\n") &&
            WriteText(obj_root / "SCUS_972.64", "placeholder") &&
            WriteBytes(obj_root / "GAMEDATA" / "TORONTO1" / "DATA.POP", minimal_pop) &&
            WriteBytes(obj_root / "GAMEDATA" / "TORONTO1" / "OBJECTS.HOG", objects_hog) &&
            WriteBytes(obj_root / "GAMEDATA" / "EMPTY1" / "DATA.POP", minimal_pop);
        Check(obj_wrote, "synthetic OBJECTS.HOG test fixture created");
        if (obj_wrote)
        {
            omega::content::GameDataServiceConfig obj_cfg{};
            obj_cfg.root = obj_root;
            auto obj_svc = omega::content::GameDataService::Open(std::move(obj_cfg));
            Check(obj_svc.has_value(), "OBJECTS.HOG test service opens");
            if (obj_svc)
            {
                const auto bundle = obj_svc->LoadLevelObjectsBundle("TORONTO1");
                Check(bundle.has_value(), "LoadLevelObjectsBundle decodes nested OBJECTS.HOG");
                if (bundle)
                {
                    Check(bundle->nested_hog_count == 2U && bundle->meshes.size() == 3U &&
                              bundle->textures.size() == 2U && bundle->skipped_vum_count == 1U &&
                              bundle->skipped_tdx_count == 1U &&
                              bundle->meshes[0].vum_name == "car_ambulance.vum" &&
                              bundle->meshes[1].vum_name == "retry_prop.vum" &&
                              bundle->meshes[2].vum_name == "door_glass.vum" &&
                              bundle->textures[0].tdx_name == "prop.tdx" &&
                              bundle->textures[1].tdx_name == "retry_tex.tdx",
                        "LoadLevelObjectsBundle deduplicates nested .VUM/.TDX, retries malformed "
                        "same-name entries across archives, and counts malformed skips");
                }
                const auto capped = obj_svc->LoadLevelObjectsBundle("TORONTO1", 0U);
                Check(capped.has_value() && capped->meshes.empty() && capped->textures.empty() &&
                          capped->nested_hog_count == 0U,
                    "LoadLevelObjectsBundle respects zero max_nested_archives");
                const auto empty_bundle = obj_svc->LoadLevelObjectsBundle("EMPTY1");
                Check(empty_bundle.has_value() && empty_bundle->meshes.empty() &&
                          empty_bundle->textures.empty(),
                    "LoadLevelObjectsBundle returns empty bundle cleanly when OBJECTS.HOG is absent");
                CheckError(obj_svc->LoadLevelObjectsBundle("../TORONTO1"),
                    omega::content::GameDataErrorCode::InvalidLevelCode,
                    "LoadLevelObjectsBundle rejects invalid level codes");
            }

            // Shared DecodeLimits enforcement: nesting depth < 2, tight string/input/output/item limits.
            auto check_obj_limit = [&](auto mutate_limits, const std::string_view label) {
                omega::content::GameDataServiceConfig cfg{};
                cfg.root = obj_root;
                mutate_limits(cfg.decode_limits);
                auto svc_lim = omega::content::GameDataService::Open(std::move(cfg));
                Check(svc_lim.has_value(), "OBJECTS.HOG tight-limit service opens");
                if (svc_lim)
                {
                    CheckDecodeError(svc_lim->LoadLevelObjectsBundle("TORONTO1"),
                        omega::asset::DecodeErrorCode::LimitExceeded, label);
                }
            };
            check_obj_limit([](omega::asset::DecodeLimits& l) { l.maximum_nesting_depth = 1U; },
                "LoadLevelObjectsBundle rejects maximum_nesting_depth < 2 fail-closed");
            check_obj_limit([](omega::asset::DecodeLimits& l) { l.maximum_string_bytes = 4U; },
                "LoadLevelObjectsBundle enforces maximum_string_bytes on member names");
            check_obj_limit([](omega::asset::DecodeLimits& l) { l.maximum_input_bytes = 8U; },
                "LoadLevelObjectsBundle enforces shared maximum_input_bytes fail-closed");
            check_obj_limit([](omega::asset::DecodeLimits& l) { l.maximum_output_bytes = 128U; },
                "LoadLevelObjectsBundle enforces shared maximum_output_bytes fail-closed");
            check_obj_limit([](omega::asset::DecodeLimits& l) { l.maximum_items = 2U; },
                "LoadLevelObjectsBundle enforces shared maximum_items fail-closed");
            check_obj_limit([](omega::asset::DecodeLimits& l) { l.maximum_scratch_bytes = 8U; },
                "LoadLevelObjectsBundle enforces maximum_scratch_bytes fail-closed");
        }
        std::filesystem::remove_all(obj_root, obj_err);

        omega::content::GameDataService moved_svc = std::move(*svc);
        (void)moved_svc;
        CheckError(svc->LoadLevelWeaponCurves("MINSK"),
            omega::content::GameDataErrorCode::ForeignService,
            "moved-from service LoadLevelWeaponCurves fails with ForeignService");
        CheckError(svc->LoadLevelSoundBankCues("MINSK"),
            omega::content::GameDataErrorCode::ForeignService,
            "moved-from service LoadLevelSoundBankCues fails with ForeignService");
        CheckError(svc->LoadLevelObjectsBundle("TORONTO1"),
            omega::content::GameDataErrorCode::ForeignService,
            "moved-from service LoadLevelObjectsBundle fails with ForeignService");
    }

    // Creation presets are loose manifests with archived rigs and parts.
    // Reuse common names but change the vertices to detect scope mixing.
    const auto frontend = root / "GAMEDATA" / "FRONTEND";
    std::filesystem::create_directories(frontend, dir_error);
    const auto preset = [&](const std::string_view rig, const std::string_view torso) {
        return build_skl_manifest(rig, {
            {torso, "TEX0"}, {"SA_TORSO2", "TEX0"}, {"SA_SHL", "TEX1"},
            {"SA_SHR", "TEX1"}, {"SA_ARML", "TEX2"}, {"SA_ARMR", "TEX2"},
            {"SA_LEGL", "TEX3"}, {"SA_LEGR", "TEX3"}, {"HEAD_A", "TEX0"},
        });
    };
    std::vector<HogMember> creation_parts{
        {.name = "FEMALE.SKEL", .payload = build_skel21(0.25F)},
        {.name = "MALE.SKEL", .payload = build_skel21(0.0F)},
        {.name = "SA_TORSO1.SKM", .payload = build_quad_skm(2U, 3.0F, 0.0F, 0.6F)},
        {.name = "ALT_TORSO.SKM", .payload = build_quad_skm(2U, 4.0F, 0.0F, 0.6F)},
    };
    for (const auto& member : char_members)
    {
        if ((member.name.ends_with(".SKM") && member.name != "SA_TORSO1.SKM") ||
            member.name.ends_with(".TDX"))
            creation_parts.push_back(member);
    }
    // Four synthetic frames with 21 identity rotations each. Use different
    // sampling intervals to distinguish same-named menu and gameplay clips.
    const auto make_idle = [&](float dt) {
        std::vector<std::byte> bytes(112U, std::byte{0});
        WriteU32(bytes, 0U, 3U);
        WriteU32(bytes, 4U, 4U);
        WriteU32(bytes, 8U, 88U);
        WriteU32(bytes, 12U, std::bit_cast<std::uint32_t>(dt));
        WriteU32(bytes, 16U, 1U);
        WriteU32(bytes, 32U, 0x1FFFFFU);
        for (unsigned frame = 0; frame < 4U; ++frame)
        {
            for (unsigned word = 0; word < 88U; ++word)
                push_f32(bytes, word >= 4U && word % 4U == 3U ? 1.0F : 0.0F);
        }
        return bytes;
    };
    const auto idle_path = frontend / "MENU_IDLE.SKA";
    const bool creation_ready = !dir_error &&
        WriteBytes(idle_path, make_idle(0.125F)) &&
        WriteBytes(root / "GAMEDATA" / "COMMON" / "MENU_IDLE.SKA", make_idle(0.25F)) &&
        WriteBytes(frontend / "FEMALE.SKL", preset("FEMALE.SKEL", "ALT_TORSO")) &&
        WriteBytes(frontend / "MALE.SKL", preset("MALE.SKEL", "SA_TORSO1")) &&
        WriteBytes(frontend / "PARTS.HOG", MakeHog(creation_parts));
    Check(creation_ready, "front-end preset fixture is available");
    if (creation_ready)
    {
        auto catalog = omega::content::GameDataService::Open({.root = root});
        Check(catalog.has_value(), "creation catalog mounts");
        if (catalog)
        {
            const auto first = catalog->LoadSkinnedActorBundle("MINSK");
            const auto second = catalog->LoadSkinnedActorBundle("MINSK", {}, 1U);
            Check(first && second && first->model.mesh.positions.front().x == 3.0F &&
                      second->model.mesh.positions.front().x == 4.0F &&
                      first->model.skeleton && second->model.skeleton &&
                      first->model.skeleton->joints[9].local_bind_transform.row_major[11] !=
                          second->model.skeleton->joints[9].local_bind_transform.row_major[11],
                "both starting selections use the matching archived front-end rig and parts");
            for (const auto selection : {0U, 1U})
            {
                const auto& game = selection == 0U ? first : second;
                const auto menu = catalog->LoadSkinnedActorBundle("MINSK", {}, selection,
                    omega::content::ActorClipSource::CreationPreview);
                Check(game && menu && game->model == menu->model &&
                          game->part_textures == menu->part_textures &&
                          game->clips.size() == 1U && menu->clips.size() == 1U &&
                          game->clips.front().duration_seconds == 0.75F &&
                          menu->clips.front().duration_seconds == 0.375F &&
                          menu->clips.front().joint_count == 21U,
                    "creation pose uses the menu idle and preserves the gameplay clip set");
            }
            const auto named = catalog->LoadSkinnedActorBundle("MINSK", "A_AGENT1");
            const auto modular = catalog->LoadSkinnedActorBundle(
                "MINSK", {}, omega::content::PackAgentVariant(0U, 1U));
            Check(named && modular && named->model.mesh.positions.front().x == 0.0F &&
                      modular->model.mesh.positions.front().x == 0.0F &&
                      !catalog->LoadSkinnedActorBundle("MINSK", "ALT_TORSO"),
                "named actors and alternate heads stay in level and shared scopes");
        }
    }
    {
        const bool corrupted = WriteText(idle_path, "bad test clip");
        auto fallback = omega::content::GameDataService::Open({.root = root});
        Check(corrupted && fallback, "invalid menu clip fixture mounts");
        if (fallback)
        {
            const auto menu = fallback->LoadSkinnedActorBundle("MINSK", {}, 0U,
                omega::content::ActorClipSource::CreationPreview);
            Check(menu && menu->clips.size() == 1U &&
                      menu->clips[0].duration_seconds == 0.75F &&
                      menu->model.mesh.positions.front().x == 3.0F,
                "bad menu idle retains the preset and falls back to gameplay idle");
        }
    }
    {
        const bool duplicate = WriteBytes(idle_path, make_idle(0.125F)) &&
            WriteBytes(frontend / "SECOND_IDLE.SKA", make_idle(0.0625F));
        auto ambiguous = omega::content::GameDataService::Open({.root = root});
        Check(duplicate && ambiguous, "ambiguous menu clips fixture mounts");
        if (ambiguous)
        {
            const auto menu = ambiguous->LoadSkinnedActorBundle("MINSK", {}, 1U,
                omega::content::ActorClipSource::CreationPreview);
            Check(menu && menu->clips.size() == 1U &&
                      menu->clips.front().duration_seconds == 0.75F,
                "multiple menu idles fall back without choosing by directory order");
        }
    }
    // A numbered front-end head binding uses alternatives from the same
    // family. Reverse directory order and include misleading near matches.
    creation_parts.push_back({"1HEAD_SYN.SKM", build_quad_skm(14U, 0.0F, 1.6F, 2.10F)});
    creation_parts.push_back({"1HEAD_SK1AB050.TDX", Bytes("malformed")});
    creation_parts.push_back({"1HEAD_SK1AB040.TDX", MakeDirect24Tdx(0x30U)});
    creation_parts.push_back({"1HEAD_SK1AB031.TDX", MakeDirect24Tdx(0x80U)});
    creation_parts.push_back({"1HEAD_SK2AB040.TDX", MakeDirect24Tdx(0x90U)});
    creation_parts.push_back({"2HEAD_SK1AB040.TDX", MakeDirect24Tdx(0xA0U)});
    creation_parts.push_back({"1HEAD_SK1AB030.TDX", MakeDirect24Tdx(0x10U)});
    creation_parts.push_back({"1HEAD_SK1AB020.TDX", MakeDirect24Tdx(0x50U)});
    const auto face_preset = build_skl_manifest("MALE.SKEL", {
        {"SA_TORSO1", "TEX0"}, {"SA_TORSO2", "TEX0"}, {"SA_SHL", "TEX1"},
        {"SA_SHR", "TEX1"}, {"SA_ARML", "TEX2"}, {"SA_ARMR", "TEX2"},
        {"SA_LEGL", "TEX3"}, {"SA_LEGR", "TEX3"}, {"1HEAD_SYN", "1HEAD_SK1AB030"},
    });
    const bool faces_ready = WriteBytes(frontend / "MALE.SKL", face_preset) &&
        WriteBytes(frontend / "PARTS.HOG", MakeHog(creation_parts));
    {
        auto faces = omega::content::GameDataService::Open({.root = root});
        Check(faces_ready && faces, "numbered front-end face fixture mounts");
        if (faces_ready && faces)
        {
            const auto base = faces->LoadSkinnedActorBundle("MINSK");
            const auto check_face = [&](std::uint32_t head, std::size_t expected) {
                const auto pick = faces->LoadSkinnedActorBundle(
                    "MINSK", {}, omega::content::PackAgentVariant(0U, head));
                if (!base || !pick || base->model != pick->model ||
                    base->part_ranges != pick->part_ranges || base->part_uvs != pick->part_uvs ||
                    base->part_normals != pick->part_normals || base->part_ranges.size() != 9U ||
                    base->part_textures.size() != 5U || pick->part_textures.size() != 5U)
                    return false;
                // Known seed colors in TEX0, TEX1 and TEX2 are reference swatches.
                return base->part_ranges.back().texture_index == 4U &&
                    std::equal(base->part_textures.begin(), base->part_textures.begin() + 4,
                        pick->part_textures.begin()) &&
                    pick->part_textures[4] == base->part_textures[expected];
            };
            Check(check_face(1U, 1U), "head control changes only the matching face material");
            Check(check_face(2U, 0U), "unreadable alternative keeps the complete creation preset");
            Check(check_face(3U, 2U), "face ordering wraps before the original material");
        }
    }

    // A matching, dedicated hair slot can be blended. A shared atlas or
    // mismatched material must keep the default depth-writing policy.
    creation_parts.push_back({"1HAIR_SYN.SKM", build_quad_skm(14U, 0.0F, 1.6F, 2.10F)});
    creation_parts.push_back({"1HAIR_A.TDX", MakeDirect24Tdx(0x40U)});
    creation_parts.push_back({"2HAIR_A.TDX", MakeDirect24Tdx(0x60U)});
    const auto check_hair = [&](std::string_view hair, std::string_view sleeve, bool dedicated) {
        const auto manifest = build_skl_manifest("MALE.SKEL", {
            {"1HAIR_SYN", hair}, {"SA_TORSO1", "TEX0"}, {"SA_TORSO2", "TEX0"},
            {"SA_SHL", sleeve}, {"SA_SHR", "TEX1"}, {"SA_ARML", "TEX2"},
            {"SA_ARMR", "TEX2"}, {"SA_LEGL", "TEX3"}, {"SA_LEGR", "TEX3"},
            {"1HEAD_SYN", "1HEAD_SK1AB030"},
        });
        if (!WriteBytes(frontend / "MALE.SKL", manifest) ||
            !WriteBytes(frontend / "PARTS.HOG", MakeHog(creation_parts)))
            return false;
        auto catalog = omega::content::GameDataService::Open({.root = root});
        if (!catalog)
            return false;
        const auto actor = catalog->LoadSkinnedActorBundle("MINSK");
        if (!actor || actor->part_ranges.size() != 10U || actor->part_textures.size() != 6U)
            return false;
        return dedicated ? actor->creation_hair_slot == actor->part_ranges.front().texture_index
                         : !actor->creation_hair_slot;
    };
    Check(check_hair("1HAIR_A", "TEX1", true), "dedicated matching hair slot survives assembly");
    Check(check_hair("1HAIR_A", "1HAIR_A", false), "hair and sleeve sharing a slot stay opaque");
    Check(check_hair("2HAIR_A", "TEX1", false), "mismatched hair material stays opaque");
    Check(WriteBytes(frontend / "MALE.SKL", face_preset), "restore complete face fixture");

    // A crowded catalog must leave space for distinct player actions. The
    // first standing-looking name is an interaction and the first aim is broken.
    {
        using Role = omega::content::PlayerClipRole;
        std::vector<HogMember> actions{
            {"KNIFE_STAND_GRAB.SKA", make_idle(0.1F)},
            {"BACKWARDS_CROUCH_STRAFE.SKA", make_idle(0.1F)},
            {"COMBAT_JOG_BACKWARDS.SKA", make_idle(0.1F)},
            {"STAND_RIFLE_AIM.SKA", Bytes("bad clip")},
        };
        // HogMember borrows the name through serialization.
        for (const auto* name : {"IDLE_0.SKA", "IDLE_1.SKA", "IDLE_2.SKA", "IDLE_3.SKA",
                 "IDLE_4.SKA", "IDLE_5.SKA", "IDLE_6.SKA", "IDLE_7.SKA", "IDLE_8.SKA",
                 "IDLE_9.SKA", "STAND_IDLE_FREE.SKA", "WALK_FORWARD.SKA", "CROUCH_IDLE.SKA",
                 "RIFLE_AIM.SKA", "DEATH.SKA", "STAND_PISTOL_FIRING.SKA",
                 "RELOAD_RIFLE_STAND.SKA", "CROUCH_RIFLE_AIM.SKA"})
            actions.push_back({name, make_idle(0.1F)});
        Check(WriteBytes(root / "GAMEDATA" / "COMMON" / "ACTIONS.HOG", MakeHog(actions)),
            "player role archive writes");
        auto catalog = omega::content::GameDataService::Open({.root = root});
        Check(catalog.has_value(), "player role archive mounts");
        if (catalog)
        {
            const auto player = catalog->LoadSkinnedActorBundle("MINSK");
            const auto matches = [&](Role role, std::string_view name) {
                if (!player)
                    return false;
                const auto index = player->player_clips.Find(role);
                return index && *index < player->clips.size() &&
                    player->clips[*index].clip_name == name;
            };
            Check(player && player->clips.size() == 8U && matches(Role::Idle, "STAND_IDLE_FREE") &&
                      matches(Role::Move, "WALK_FORWARD") && matches(Role::Crouch, "CROUCH_IDLE") &&
                      matches(Role::RifleAim, "RIFLE_AIM") && matches(Role::Downed, "DEATH") &&
                      matches(Role::SidearmAim, "STAND_PISTOL_FIRING") &&
                      matches(Role::Reload, "RELOAD_RIFLE_STAND") &&
                      matches(Role::CrouchAim, "CROUCH_RIFLE_AIM"),
                "eight validated roles survive duplicate idles and a malformed rifle action");
            const auto named = catalog->LoadSkinnedActorBundle("MINSK", "A_AGENT1");
            const auto preview = catalog->LoadSkinnedActorBundle("MINSK", {}, 0U,
                omega::content::ActorClipSource::CreationPreview);
            Check(named && preview && !named->player_clips.Find(Role::Idle) &&
                      !preview->player_clips.Find(Role::Idle),
                "named actors and ambiguous preview fallback bypass player reservations");
            const auto named_has = [&](std::string_view name) {
                return named && std::any_of(named->clips.begin(), named->clips.end(),
                    [name](const auto& clip) { return clip.clip_name == name; });
            };
            Check(named && named->clips.size() <= 8U &&
                      named_has("RIFLE_AIM") && named_has("STAND_PISTOL_FIRING") &&
                      named_has("STAND_IDLE_FREE") && named_has("CROUCH_IDLE") &&
                      !named_has("KNIFE_STAND_GRAB") && !named_has("COMBAT_JOG_BACKWARDS") &&
                      !named->player_clips.Find(Role::RifleAim),
                "named gameplay actors keep valid aim and idle actions ahead of stunts and duplicate idles");
        }
        actions.push_back({"CROUCHING_WALK_A.SKA", Bytes("malformed")});
        auto invalid_joint = make_idle(0.1F);
        WriteU32(invalid_joint, 32U, 0x2FFFFFU);
        actions.push_back({"CROUCHING_WALK_B.SKA", std::move(invalid_joint)});
        actions.push_back({"CROUCH_WALK_FORWARD.SKA", make_idle(0.1F)});
        for (const auto* name : {"WALK_COMBAT_BACKWARDS.SKA", "SLOW_STRAFE_LEFT.SKA",
                 "FAST_STRAFE_RIGHT.SKA", "CROUCHING_WALK_BACKWARDS.SKA", "COMBAT_RUN.SKA",
                 "BACKWARDS_CROUCH_STRAFE_LEFT.SKA", "CROUCHING_WALK_RIGHT_STRAFE.SKA"})
            actions.push_back({name, make_idle(0.1F)});
        Check(WriteBytes(root / "GAMEDATA" / "COMMON" / "ACTIONS.HOG", MakeHog(actions)),
            "optional crouch locomotion archive writes");
        auto extended = omega::content::GameDataService::Open({.root = root});
        Check(extended.has_value(), "extended locomotion catalog mounts");
        if (extended)
        {
            const auto player = extended->LoadSkinnedActorBundle("MINSK");
            const auto named = extended->LoadSkinnedActorBundle("MINSK", "A_AGENT1");
            const auto preview = extended->LoadSkinnedActorBundle("MINSK", {}, 0U,
                omega::content::ActorClipSource::CreationPreview);
            Check(player && player->clips.size() == 16U &&
                      player->player_clips.stride_begin == 9U &&
                      player->player_clips.Find(Role::Reverse) == 9U &&
                      player->player_clips.Find(Role::CrouchRight) == 15U &&
                      player->player_clips.Find(Role::CrouchMove) == 8U &&
                      player->clips[8].clip_name == "CROUCH_WALK_FORWARD" &&
                      named && named->clips.size() <= 8U && preview && preview->clips.size() <= 8U,
                "only the player gets a validated ninth crouch stride and seven extra directional clips");
        }
    }

    // Omit a required part which is still available under the same shared name.
    std::erase_if(creation_parts, [](const auto& part) { return part.name == "SA_SHR.SKM"; });
    const bool incomplete = WriteBytes(frontend / "PARTS.HOG", MakeHog(creation_parts));
    auto missing = omega::content::GameDataService::Open({.root = root});
    Check(incomplete && missing, "incomplete front-end fixture mounts");
    if (missing)
    {
        const auto fallback = missing->LoadSkinnedActorBundle("MINSK");
        Check(fallback && fallback->model.mesh.positions.front().x == 0.0F &&
                  fallback->decoded_part_count == 9U,
            "missing front-end part retries a complete shared model without mixing outfits");
    }

    std::filesystem::remove_all(root, dir_error);
    Check(!dir_error, "Wave 30 synthetic test tree is removed");
}

void RunWave36ModalUiScreenTests(const std::uint64_t nonce)
{
    const auto root =
        std::filesystem::temp_directory_path() / ("openomega-wave36-ui-" + std::to_string(nonce));
    std::error_code dir_error;
    std::filesystem::remove_all(root, dir_error);
    std::filesystem::create_directories(root / "GAMEDATA" / "FRONTEND", dir_error);
    std::filesystem::create_directories(root / "GAMEDATA" / "COMMON", dir_error);
    Check(!dir_error, "Wave 36 modal UI test directories are created");
    if (dir_error)
        return;

    auto append_u16 = [](std::vector<std::byte>& b, const std::uint16_t v) {
        b.push_back(static_cast<std::byte>(v & 0xFFU));
        b.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
    };
    auto append_u32 = [](std::vector<std::byte>& b, const std::uint32_t v) {
        for (unsigned s = 0U; s < 32U; s += 8U)
            b.push_back(static_cast<std::byte>((v >> s) & 0xFFU));
    };
    auto append_f32 = [&](std::vector<std::byte>& b, const float v) {
        append_u32(b, std::bit_cast<std::uint32_t>(v));
    };
    auto append_cstr = [](std::vector<std::byte>& b, const std::string_view s) {
        for (const char ch : s)
            b.push_back(static_cast<std::byte>(ch));
        b.push_back(std::byte{0});
    };
    auto align4 = [](std::vector<std::byte>& b) {
        while ((b.size() & 3U) != 0U)
            b.push_back(std::byte{0});
    };
    auto align16 = [](std::vector<std::byte>& b) {
        while ((b.size() & 15U) != 0U)
            b.push_back(std::byte{0});
    };
    auto write_u64 = [](std::vector<std::byte>& b, const std::size_t off, const std::uint64_t v) {
        for (unsigned s = 0U; s < 64U; s += 8U)
            b[off + s / 8U] = static_cast<std::byte>((v >> s) & 0xFFU);
    };

    const auto make_indexed_tdx = [&](const std::uint8_t seed) {
        constexpr std::size_t kHdr = 64U;
        constexpr std::size_t kPalObj = kHdr + 0x40U;
        constexpr std::size_t kPriObj = kHdr + 0xC0U;
        constexpr std::size_t kPalData = kHdr + 0x120U;
        constexpr std::size_t kPriData = kHdr + 0x520U;
        constexpr std::uint16_t width = 32U;
        constexpr std::uint16_t height = 32U;
        constexpr std::uint16_t up_w = 16U;
        constexpr std::uint16_t up_h = 16U;
        constexpr std::uint32_t pri_bytes = up_w * up_h * 4U;
        constexpr std::uint32_t pal_bytes = 16U * 16U * 4U;
        constexpr std::uint32_t stride = 0x520U + pri_bytes;
        std::vector<std::byte> b(kHdr + stride, std::byte{0});
        WriteU16(b, 0x00U, 5U);
        WriteU16(b, 0x02U, 5U);
        WriteU16(b, 0x04U, width);
        WriteU16(b, 0x06U, height);
        WriteU16(b, 0x08U, 8U);
        WriteU16(b, 0x0AU, 0x13U);
        WriteU16(b, 0x0CU, 2U);
        WriteU16(b, 0x0EU, 4U);
        WriteU16(b, 0x10U, 16U);
        WriteU16(b, 0x12U, 16U);
        WriteU16(b, 0x14U, 32U);
        WriteU16(b, 0x18U, 1U);
        WriteU16(b, 0x1AU, 4U);
        WriteU16(b, 0x22U, 1U);
        WriteU16(b, 0x24U, 1U);
        WriteU16(b, 0x26U, 1U);
        WriteU16(b, 0x34U, 128U);
        WriteU16(b, 0x36U, 128U);
        WriteU32(b, 0x38U, stride);
        WriteU32(b, kHdr + 0x00U, 0x20U);
        WriteU32(b, kHdr + 0x14U, 0x20U);
        WriteU32(b, kHdr + 0x18U, 0xA0U);
        WriteU32(b, kHdr + 0x1CU, 0x20U);
        for (const std::size_t p : {kHdr + 0x20U, kHdr + 0xA0U})
        {
            WriteU32(b, p + 0x00U, (1U << 28U) | 6U);
            write_u64(b, p + 0x10U, (1ULL << 60U) | 4U);
            write_u64(b, p + 0x18U, 0x0EULL);
        }
        auto write_pkt = [&](const std::size_t obj, const std::uint16_t w, const std::uint16_t h,
                             const std::uint32_t payload) {
            const std::uint32_t qw = payload / 16U;
            WriteU32(b, obj + 0x04U, 1U << 16U);
            write_u64(b, obj + 0x08U, 0x50U);
            write_u64(b, obj + 0x18U, 0x51U);
            WriteU32(b, obj + 0x20U, w);
            WriteU32(b, obj + 0x24U, h);
            write_u64(b, obj + 0x28U, 0x52U);
            write_u64(b, obj + 0x38U, 0x53U);
            WriteU32(b, obj + 0x40U, qw);
            WriteU32(b, obj + 0x44U, 0x08000000U);
            WriteU32(b, obj + 0x50U, 0x30000000U | qw);
        };
        write_pkt(kPriObj, up_w, up_h, pri_bytes);
        write_pkt(kPalObj, 16U, 16U, pal_bytes);
        for (std::uint32_t i = 0U; i < 256U; ++i)
        {
            b[kPalData + i * 4U] = static_cast<std::byte>(i & 0xFFU);
            b[kPalData + i * 4U + 1U] = static_cast<std::byte>(seed);
            b[kPalData + i * 4U + 2U] = std::byte{0x44};
            b[kPalData + i * 4U + 3U] = std::byte{0x80};
        }
        for (std::uint32_t i = 0U; i < pri_bytes; ++i)
            b[kPriData + i] = static_cast<std::byte>((i + seed) & 0xFFU);
        return b;
    };

    const auto make_fnt = [&]() {
        constexpr std::string_view kAtlas = "SYNTH001.TDX";
        constexpr std::size_t kGlyphOff = 19U;
        std::vector<std::byte> b(kGlyphOff + 18U + 11U, std::byte{0});
        WriteU16(b, 0U, 3U);
        b[2U] = std::byte{13};
        for (std::size_t i = 0U; i < kAtlas.size(); ++i)
            b[3U + i] = static_cast<std::byte>(kAtlas[i]);
        b[16U] = std::byte{4};
        b[17U] = std::byte{9};
        b[18U] = std::byte{1};
        WriteF32(b, kGlyphOff + 0U, 0.0F);
        WriteF32(b, kGlyphOff + 4U, 0.25F);
        WriteF32(b, kGlyphOff + 8U, 0.0F);
        WriteF32(b, kGlyphOff + 12U, 0.5F);
        b[kGlyphOff + 16U] = std::byte{5};
        return b;
    };

    const auto make_strings = [&]() {
        std::vector<std::byte> b;
        append_u32(b, 1U);
        align4(b);
        const std::size_t k_off = b.size();
        b.resize(k_off + 16U, std::byte{0});
        const std::string_view key = "ModalOk";
        for (std::size_t i = 0U; i < key.size(); ++i)
            b[k_off + i] = static_cast<std::byte>(key[i]);
        const std::string_view val = "Synthetic Modal Label";
        append_u32(b, static_cast<std::uint32_t>(val.size() + 1U));
        append_cstr(b, val);
        align4(b);
        return b;
    };

    const auto make_modal_gui = [&](const std::string_view id, const bool use_slider_child) {
        std::vector<std::byte> b{
            std::byte{'G'}, std::byte{'U'}, std::byte{'I'},
            std::byte{0x7E}, std::byte{0x34}, std::byte{0x12}};
        auto append_node = [&](const std::string_view factory, const std::string_view node_id,
                               const bool is_text, const std::uint16_t children) {
            append_cstr(b, factory);
            append_cstr(b, "");
            append_cstr(b, node_id);
            align4(b);
            append_f32(b, 0.0F);
            append_f32(b, 0.0F);
            append_f32(b, 640.0F);
            append_f32(b, 448.0F);
            append_u16(b, 1U);
            append_u16(b, 0U);
            if (is_text)
            {
                append_cstr(b, "$ModalOk");
                append_cstr(b, "default");
                align4(b);
                append_f32(b, 0.8F);
                append_f32(b, 0.9F);
                append_f32(b, 1.0F);
                append_u32(b, 0U);
            }
            append_u16(b, children);
        };
        append_node("GuiWidget", id, false, 2U);
        append_node("GuiTextWidget", "title_text", true, 0U);
        append_node(use_slider_child ? "GuiSliderWidget" : "GuiWidget", "body_ctrl", false, 0U);
        align16(b);
        return b;
    };

    const auto make_modal_ie = [&](const std::string_view id, const std::string_view tex_stem) {
        std::vector<std::byte> b{
            std::byte{0x11}, std::byte{0x22}, std::byte{0x33}, std::byte{0x44}};
        auto append_ie = [&](const std::string_view node_id, const std::string_view tex,
                             const std::uint32_t children) {
            append_cstr(b, node_id);
            append_cstr(b, tex);
            align4(b);
            for (unsigned i = 0U; i < 12U; ++i)
                append_f32(b, static_cast<float>(i));
            for (unsigned i = 0U; i < 6U; ++i)
                append_u32(b, 0U);
            append_u32(b, children);
        };
        append_ie(std::string(id) + "_root", "", 1U);
        append_ie("panel_bg", tex_stem, 0U);
        align16(b);
        return b;
    };

    const auto make_modal_hog = [&](const std::string_view stem, const std::string_view tex_stem,
                                    const std::uint8_t seed, const bool use_slider) {
        return MakeHog({
            HogMember{.name = std::string(stem) + ".GUI", .payload = make_modal_gui(stem, use_slider)},
            HogMember{.name = std::string(stem) + ".IE", .payload = make_modal_ie(stem, tex_stem)},
            HogMember{.name = std::string(tex_stem) + ".TDX", .payload = make_indexed_tdx(seed)},
            HogMember{.name = "EXTRA_CHROME.TDX", .payload = make_indexed_tdx(static_cast<std::uint8_t>(seed + 1U))},
        });
    };

    const auto ntsc_hog = MakeHog({
        HogMember{.name = "AGENTNEW.HOG", .payload = make_modal_hog("AGENTNEW", "CREATETEX", 0x10U, true)},
        HogMember{.name = "GAMEOPT.HOG", .payload = make_modal_hog("GAMEOPT", "OPTTEX", 0x20U, true)},
        HogMember{.name = "AGENTOPN.HOG", .payload = make_modal_hog("AGENTOPN", "AGNTTEX", 0x30U, false)},
        HogMember{.name = "SHELL.HOG", .payload = make_modal_hog("SHELL", "SHELLTEX", 0x40U, true)},
        HogMember{.name = "JOINMIS.HOG", .payload = make_modal_hog("JOINMIS", "JOINTEX", 0x50U, true)},
    });
    const auto fonts_hog = MakeHog({
        HogMember{.name = "DEFAULT.FNT", .payload = make_fnt()},
        HogMember{.name = "SYNTH001.TDX", .payload = make_indexed_tdx(0x77U)},
    });

    const bool wrote =
        WriteText(root / "SYSTEM.CNF", "BOOT2 = cdrom0:\\SCUS_972.64;1\r\n") &&
        WriteText(root / "SCUS_972.64", "placeholder") &&
        WriteBytes(root / "GAMEDATA" / "FRONTEND" / "NTSC.HOG", ntsc_hog) &&
        WriteBytes(root / "GAMEDATA" / "COMMON" / "FONTS.HOG", fonts_hog) &&
        WriteBytes(root / "GAMEDATA" / "COMMON" / "STRINGS.DAT", make_strings());
    Check(wrote, "Wave 36 modal UI test fixture is written");
    if (wrote)
    {
        auto svc = omega::content::GameDataService::Open({.root = root});
        Check(svc.has_value(), "Wave 36 modal UI service opens");
        if (svc)
        {
            // Strict LoadFrontEndScreen preserves allow_extended_ui_records = false.
            CheckDecodeError(svc->LoadFrontEndScreen(omega::content::FrontEndScreenKey::CreateAgent),
                omega::asset::DecodeErrorCode::UnsupportedVariant,
                "LoadFrontEndScreen preserves allow_extended_ui_records=false strictness");

            const std::array<std::pair<omega::content::RetailUiScreenKey, std::string_view>, 4U> cases{{
                {omega::content::RetailUiScreenKey::OptionsMenu, "GAMEOPT"},
                {omega::content::RetailUiScreenKey::AgentMenu, "AGENTOPN"},
                {omega::content::RetailUiScreenKey::ShellModal, "SHELL"},
                {omega::content::RetailUiScreenKey::MpJoinLobby, "JOINMIS"},
            }};
            for (const auto& [screen_key, expected_scope] : cases)
            {
                const auto bundle = svc->LoadRetailUiScreen(screen_key);
                Check(bundle.has_value() && bundle->primary_scope() == expected_scope &&
                          bundle->screen_textures().contains("EXTRA_CHROME.TDX"),
                    "LoadRetailUiScreen loads modal bundle with extended UI records and retained primary .TDX");
            }

            omega::content::GameDataService moved_svc = std::move(*svc);
            (void)moved_svc;
            CheckError(svc->LoadRetailUiScreen(omega::content::RetailUiScreenKey::OptionsMenu),
                omega::content::GameDataErrorCode::ForeignService,
                "moved-from service LoadRetailUiScreen fails with ForeignService");
        }
    }

    std::filesystem::remove_all(root, dir_error);
    Check(!dir_error, "Wave 36 modal UI synthetic test tree is removed");
}

void RunWave52MovieSubtitleTests(const std::uint64_t nonce)
{
    const auto root =
        std::filesystem::temp_directory_path() / ("openomega-wave52-sub-" + std::to_string(nonce));
    std::error_code dir_error;
    std::filesystem::remove_all(root, dir_error);
    std::filesystem::create_directories(root / "ZMEDIA", dir_error);
    std::filesystem::create_directories(root / "GAMEDATA" / "FRONTEND", dir_error);
    Check(!dir_error, "Wave 52 movie subtitle test directories are created");
    if (dir_error)
        return;

    const std::string intro_sub =
        "# synthetic movie subtitle fixture\n"
        "0:01:00 0:03:50 [OP_CTRL]\n"
        "Signal lock confirmed.\n"
        "0:04:00 0:07:25 [OP_LEAD]\n"
        "Proceed to waypoint.\n";
    const std::string other_sub =
        "0:00:50 0:02:00 [OTHER]\n"
        "Wrong stem cue.\n";
    const std::string direct_sub =
        "0:02:00 0:05:00 [DIRECT]\n"
        "Direct folder subtitle.\n";
    const std::string frontend_sub =
        "0:01:25 0:04:00 [SHELL]\n"
        "Frontend fallback subtitle.\n";

    const auto zmovies_hog = MakeHog({
        HogMember{.name = "INTRO.PSS", .payload = Bytes("synthetic-movie-bytes")},
        HogMember{.name = "OTHER.SUB", .payload = Bytes(other_sub)},
        HogMember{.name = "intro.sub", .payload = Bytes(intro_sub)},
    });

    const bool wrote =
        WriteText(root / "SYSTEM.CNF", "BOOT2 = cdrom0:\\SCUS_972.64;1\r\n") &&
        WriteText(root / "SCUS_972.64", "placeholder") &&
        WriteBytes(root / "ZMEDIA" / "ZMOVIES.HOG", zmovies_hog) &&
        WriteText(root / "ZMEDIA" / "DIRECT_CLIP.SUB", direct_sub) &&
        WriteText(root / "GAMEDATA" / "FRONTEND" / "MENU_CLIP.SUB", frontend_sub);
    Check(wrote, "Wave 52 movie subtitle test fixture is written");
    if (wrote)
    {
        auto svc = omega::content::GameDataService::Open({.root = root});
        Check(svc.has_value(), "Wave 52 movie subtitle service opens");
        if (svc)
        {
            const auto from_pss = svc->LoadMovieSubtitles("INTRO.PSS");
            Check(from_pss.has_value() && from_pss->size() == 2U &&
                      (*from_pss)[0].speaker_tag == "[OP_CTRL]" &&
                      (*from_pss)[0].text == "Signal lock confirmed." &&
                      (*from_pss)[1].speaker_tag == "[OP_LEAD]" &&
                      (*from_pss)[1].text == "Proceed to waypoint.",
                "LoadMovieSubtitles resolves INTRO.PSS to exact INTRO.SUB cues");

            const auto from_stem = svc->LoadMovieSubtitles("intro");
            Check(from_stem.has_value() && from_stem->size() == 2U && *from_stem == *from_pss,
                "LoadMovieSubtitles resolves lowercase bare stem case-insensitively");

            const auto clamped = svc->LoadMovieSubtitles("INTRO.SUB", 1U);
            Check(clamped.has_value() && clamped->size() == 1U &&
                      (*clamped)[0] == (*from_pss)[0],
                "LoadMovieSubtitles strips .SUB suffix and clamps to max_cues");

            const auto direct = svc->LoadMovieSubtitles("DIRECT_CLIP");
            Check(direct.has_value() && direct->size() == 1U &&
                      (*direct)[0].speaker_tag == "[DIRECT]" &&
                      (*direct)[0].text == "Direct folder subtitle.",
                "LoadMovieSubtitles falls back to direct ZMEDIA/ .SUB files");

            const auto frontend = svc->LoadMovieSubtitles("menu_clip.pss");
            Check(frontend.has_value() && frontend->size() == 1U &&
                      (*frontend)[0].speaker_tag == "[SHELL]" &&
                      (*frontend)[0].text == "Frontend fallback subtitle.",
                "LoadMovieSubtitles falls back to GAMEDATA/FRONTEND/ .SUB files");

            const auto missing = svc->LoadMovieSubtitles("MISSING_MOVIE");
            Check(missing.has_value() && missing->empty(),
                "LoadMovieSubtitles returns empty vector cleanly when stem is absent");

            const auto zero_max = svc->LoadMovieSubtitles("INTRO", 0U);
            Check(zero_max.has_value() && zero_max->empty(),
                "LoadMovieSubtitles returns empty vector when max_cues is 0");

            for (const std::string_view bad :
                 {"", ".", "..", "../INTRO", "ZMEDIA/INTRO", "A\\INTRO", ".PSS", ".SUB"})
            {
                const auto rejected = svc->LoadMovieSubtitles(bad);
                Check(rejected.has_value() && rejected->empty(),
                    "LoadMovieSubtitles rejects empty and path-traversal movie stems cleanly");
            }

            omega::content::GameDataService moved_svc = std::move(*svc);
            (void)moved_svc;
            CheckError(svc->LoadMovieSubtitles("INTRO"),
                omega::content::GameDataErrorCode::ForeignService,
                "moved-from service LoadMovieSubtitles fails with ForeignService");
        }
    }

    std::filesystem::remove_all(root, dir_error);
    Check(!dir_error, "Wave 52 movie subtitle synthetic test tree is removed");
}

void RunWave53ExtendedRetailUiScreenTests(const std::uint64_t nonce)
{
    const auto root =
        std::filesystem::temp_directory_path() / ("openomega-wave53-ui-" + std::to_string(nonce));
    std::error_code dir_error;
    std::filesystem::remove_all(root, dir_error);
    std::filesystem::create_directories(root / "GAMEDATA" / "FRONTEND", dir_error);
    std::filesystem::create_directories(root / "GAMEDATA" / "COMMON", dir_error);
    Check(!dir_error, "Wave 53 extended retail UI test directories are created");
    if (dir_error)
        return;

    auto append_u16 = [](std::vector<std::byte>& b, const std::uint16_t v) {
        b.push_back(static_cast<std::byte>(v & 0xFFU));
        b.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
    };
    auto append_u32 = [](std::vector<std::byte>& b, const std::uint32_t v) {
        for (unsigned s = 0U; s < 32U; s += 8U)
            b.push_back(static_cast<std::byte>((v >> s) & 0xFFU));
    };
    auto append_f32 = [&](std::vector<std::byte>& b, const float v) {
        append_u32(b, std::bit_cast<std::uint32_t>(v));
    };
    auto append_cstr = [](std::vector<std::byte>& b, const std::string_view s) {
        for (const char ch : s)
            b.push_back(static_cast<std::byte>(ch));
        b.push_back(std::byte{0});
    };
    auto align4 = [](std::vector<std::byte>& b) {
        while ((b.size() & 3U) != 0U)
            b.push_back(std::byte{0});
    };
    auto align16 = [](std::vector<std::byte>& b) {
        while ((b.size() & 15U) != 0U)
            b.push_back(std::byte{0});
    };
    auto write_u64 = [](std::vector<std::byte>& b, const std::size_t off, const std::uint64_t v) {
        for (unsigned s = 0U; s < 64U; s += 8U)
            b[off + s / 8U] = static_cast<std::byte>((v >> s) & 0xFFU);
    };

    const auto make_indexed_tdx = [&](const std::uint8_t seed) {
        constexpr std::size_t kHdr = 64U;
        constexpr std::size_t kPalObj = kHdr + 0x40U;
        constexpr std::size_t kPriObj = kHdr + 0xC0U;
        constexpr std::size_t kPalData = kHdr + 0x120U;
        constexpr std::size_t kPriData = kHdr + 0x520U;
        constexpr std::uint16_t width = 32U;
        constexpr std::uint16_t height = 32U;
        constexpr std::uint16_t up_w = 16U;
        constexpr std::uint16_t up_h = 16U;
        constexpr std::uint32_t pri_bytes = up_w * up_h * 4U;
        constexpr std::uint32_t pal_bytes = 16U * 16U * 4U;
        constexpr std::uint32_t stride = 0x520U + pri_bytes;
        std::vector<std::byte> b(kHdr + stride, std::byte{0});
        WriteU16(b, 0x00U, 5U);
        WriteU16(b, 0x02U, 5U);
        WriteU16(b, 0x04U, width);
        WriteU16(b, 0x06U, height);
        WriteU16(b, 0x08U, 8U);
        WriteU16(b, 0x0AU, 0x13U);
        WriteU16(b, 0x0CU, 2U);
        WriteU16(b, 0x0EU, 4U);
        WriteU16(b, 0x10U, 16U);
        WriteU16(b, 0x12U, 16U);
        WriteU16(b, 0x14U, 32U);
        WriteU16(b, 0x18U, 1U);
        WriteU16(b, 0x1AU, 4U);
        WriteU16(b, 0x22U, 1U);
        WriteU16(b, 0x24U, 1U);
        WriteU16(b, 0x26U, 1U);
        WriteU16(b, 0x34U, 128U);
        WriteU16(b, 0x36U, 128U);
        WriteU32(b, 0x38U, stride);
        WriteU32(b, kHdr + 0x00U, 0x20U);
        WriteU32(b, kHdr + 0x14U, 0x20U);
        WriteU32(b, kHdr + 0x18U, 0xA0U);
        WriteU32(b, kHdr + 0x1CU, 0x20U);
        for (const std::size_t p : {kHdr + 0x20U, kHdr + 0xA0U})
        {
            WriteU32(b, p + 0x00U, (1U << 28U) | 6U);
            write_u64(b, p + 0x10U, (1ULL << 60U) | 4U);
            write_u64(b, p + 0x18U, 0x0EULL);
        }
        auto write_pkt = [&](const std::size_t obj, const std::uint16_t w, const std::uint16_t h,
                             const std::uint32_t payload) {
            const std::uint32_t qw = payload / 16U;
            WriteU32(b, obj + 0x04U, 1U << 16U);
            write_u64(b, obj + 0x08U, 0x50U);
            write_u64(b, obj + 0x18U, 0x51U);
            WriteU32(b, obj + 0x20U, w);
            WriteU32(b, obj + 0x24U, h);
            write_u64(b, obj + 0x28U, 0x52U);
            write_u64(b, obj + 0x38U, 0x53U);
            WriteU32(b, obj + 0x40U, qw);
            WriteU32(b, obj + 0x44U, 0x08000000U);
            WriteU32(b, obj + 0x50U, 0x30000000U | qw);
        };
        write_pkt(kPriObj, up_w, up_h, pri_bytes);
        write_pkt(kPalObj, 16U, 16U, pal_bytes);
        for (std::uint32_t i = 0U; i < 256U; ++i)
        {
            b[kPalData + i * 4U] = static_cast<std::byte>(i & 0xFFU);
            b[kPalData + i * 4U + 1U] = static_cast<std::byte>(seed);
            b[kPalData + i * 4U + 2U] = std::byte{0x44};
            b[kPalData + i * 4U + 3U] = std::byte{0x80};
        }
        for (std::uint32_t i = 0U; i < pri_bytes; ++i)
            b[kPriData + i] = static_cast<std::byte>((i + seed) & 0xFFU);
        return b;
    };

    const auto make_fnt = [&]() {
        constexpr std::string_view kAtlas = "SYNTH001.TDX";
        constexpr std::size_t kGlyphOff = 19U;
        std::vector<std::byte> b(kGlyphOff + 18U + 11U, std::byte{0});
        WriteU16(b, 0U, 3U);
        b[2U] = std::byte{13};
        for (std::size_t i = 0U; i < kAtlas.size(); ++i)
            b[3U + i] = static_cast<std::byte>(kAtlas[i]);
        b[16U] = std::byte{4};
        b[17U] = std::byte{9};
        b[18U] = std::byte{1};
        WriteF32(b, kGlyphOff + 0U, 0.0F);
        WriteF32(b, kGlyphOff + 4U, 0.25F);
        WriteF32(b, kGlyphOff + 8U, 0.0F);
        WriteF32(b, kGlyphOff + 12U, 0.5F);
        b[kGlyphOff + 16U] = std::byte{5};
        return b;
    };

    const auto make_strings = [&]() {
        std::vector<std::byte> b;
        append_u32(b, 1U);
        align4(b);
        const std::size_t k_off = b.size();
        b.resize(k_off + 16U, std::byte{0});
        const std::string_view key = "SubViewOk";
        for (std::size_t i = 0U; i < key.size(); ++i)
            b[k_off + i] = static_cast<std::byte>(key[i]);
        const std::string_view val = "Synthetic SubView Label";
        append_u32(b, static_cast<std::uint32_t>(val.size() + 1U));
        append_cstr(b, val);
        align4(b);
        return b;
    };

    const auto make_gui = [&](const std::string_view id) {
        std::vector<std::byte> b{
            std::byte{'G'}, std::byte{'U'}, std::byte{'I'},
            std::byte{0x7E}, std::byte{0x34}, std::byte{0x12}};
        auto append_node = [&](const std::string_view factory, const std::string_view node_id,
                               const bool is_text, const std::uint16_t children) {
            append_cstr(b, factory);
            append_cstr(b, "");
            append_cstr(b, node_id);
            align4(b);
            append_f32(b, 0.0F);
            append_f32(b, 0.0F);
            append_f32(b, 640.0F);
            append_f32(b, 448.0F);
            append_u16(b, 1U);
            append_u16(b, 0U);
            if (is_text)
            {
                append_cstr(b, "$SubViewOk");
                append_cstr(b, "default");
                align4(b);
                append_f32(b, 0.8F);
                append_f32(b, 0.9F);
                append_f32(b, 1.0F);
                append_u32(b, 0U);
            }
            append_u16(b, children);
        };
        append_node("GuiWidget", id, false, 2U);
        append_node("GuiTextWidget", "title_text", true, 0U);
        append_node("GuiSliderWidget", "ext_ctrl", false, 0U);
        align16(b);
        return b;
    };

    const auto make_ie = [&](const std::string_view id, const std::string_view tex_stem) {
        std::vector<std::byte> b{
            std::byte{0x11}, std::byte{0x22}, std::byte{0x33}, std::byte{0x44}};
        auto append_ie = [&](const std::string_view node_id, const std::string_view tex,
                             const std::uint32_t children) {
            append_cstr(b, node_id);
            append_cstr(b, tex);
            align4(b);
            for (unsigned i = 0U; i < 12U; ++i)
                append_f32(b, static_cast<float>(i));
            for (unsigned i = 0U; i < 6U; ++i)
                append_u32(b, 0U);
            append_u32(b, children);
        };
        append_ie(std::string(id) + "_root", "", 1U);
        append_ie("panel_bg", tex_stem, 0U);
        align16(b);
        return b;
    };

    const auto make_screen_hog = [&](const std::string_view stem, const std::string_view tex_stem,
                                     const std::uint8_t seed) {
        return MakeHog({
            HogMember{.name = std::string(stem) + ".GUI", .payload = make_gui(stem)},
            HogMember{.name = std::string(stem) + ".IE", .payload = make_ie(stem, tex_stem)},
            HogMember{.name = std::string(tex_stem) + ".TDX", .payload = make_indexed_tdx(seed)},
            HogMember{.name = "EXTRA_CHROME.TDX",
                .payload = make_indexed_tdx(static_cast<std::uint8_t>(seed + 1U))},
        });
    };

    struct ExtendedRouteCase
    {
        omega::content::RetailUiScreenKey key;
        std::string_view stem;
        std::string_view tex_stem;
        std::uint8_t seed;
    };
    constexpr std::array<ExtendedRouteCase, 8U> cases{{
        {omega::content::RetailUiScreenKey::Briefing, "BRIEFING", "BRFTEX", 0x10U},
        {omega::content::RetailUiScreenKey::Dossiers, "DOSSIERS", "DOSTEX", 0x20U},
        {omega::content::RetailUiScreenKey::EquipSetup, "EQSETUP", "EQSTEX", 0x30U},
        {omega::content::RetailUiScreenKey::EquipModify, "EQMODIFY", "EQMTEX", 0x40U},
        {omega::content::RetailUiScreenKey::OptionsAdvanced, "GAMEOPT2", "OP2TEX", 0x50U},
        {omega::content::RetailUiScreenKey::Medals, "MEDALS", "MEDTEX", 0x60U},
        {omega::content::RetailUiScreenKey::Ranks, "RANKS", "RNKTEX", 0x70U},
        {omega::content::RetailUiScreenKey::Stats, "STATS", "STATEX", 0x80U},
    }};

    std::vector<HogMember> ntsc_members;
    std::vector<std::vector<std::byte>> ntsc_payloads;
    ntsc_payloads.reserve(cases.size() + 1U);
    ntsc_payloads.push_back(make_screen_hog("AGENTNEW", "CRTTEX", 0x05U));
    ntsc_members.push_back(HogMember{.name = "AGENTNEW.HOG", .payload = ntsc_payloads.back()});
    std::vector<std::string> archive_names;
    archive_names.reserve(cases.size());
    for (const auto& c : cases)
    {
        archive_names.push_back(std::string(c.stem) + ".HOG");
        ntsc_payloads.push_back(make_screen_hog(c.stem, c.tex_stem, c.seed));
        ntsc_members.push_back(
            HogMember{.name = archive_names.back(), .payload = ntsc_payloads.back()});
    }

    const auto fonts_hog = MakeHog({
        HogMember{.name = "DEFAULT.FNT", .payload = make_fnt()},
        HogMember{.name = "SYNTH001.TDX", .payload = make_indexed_tdx(0x99U)},
    });

    const bool wrote =
        WriteText(root / "SYSTEM.CNF", "BOOT2 = cdrom0:\\SCUS_972.64;1\r\n") &&
        WriteText(root / "SCUS_972.64", "placeholder") &&
        WriteBytes(root / "GAMEDATA" / "FRONTEND" / "NTSC.HOG", MakeHog(ntsc_members)) &&
        WriteBytes(root / "GAMEDATA" / "COMMON" / "FONTS.HOG", fonts_hog) &&
        WriteBytes(root / "GAMEDATA" / "COMMON" / "STRINGS.DAT", make_strings());
    Check(wrote, "Wave 53 extended retail UI test fixture is written");
    if (wrote)
    {
        auto svc = omega::content::GameDataService::Open({.root = root});
        Check(svc.has_value(), "Wave 53 extended retail UI service opens");
        if (svc)
        {
            CheckDecodeError(svc->LoadFrontEndScreen(omega::content::FrontEndScreenKey::CreateAgent),
                omega::asset::DecodeErrorCode::UnsupportedVariant,
                "Wave 53 LoadFrontEndScreen preserves allow_extended_ui_records=false strictness");

            for (const auto& c : cases)
            {
                const auto bundle = svc->LoadRetailUiScreen(c.key);
                Check(bundle.has_value() && bundle->primary_scope() == c.stem &&
                          bundle->screen_textures().contains("EXTRA_CHROME.TDX"),
                    "LoadRetailUiScreen loads Wave 53 extended sub-view bundle with retained .TDX");
            }

            CheckError(
                svc->LoadRetailUiScreen(static_cast<omega::content::RetailUiScreenKey>(255U)),
                omega::content::GameDataErrorCode::InvalidConfiguration,
                "LoadRetailUiScreen rejects unknown key 255 with InvalidConfiguration");

            omega::content::GameDataService moved_svc = std::move(*svc);
            (void)moved_svc;
            CheckError(svc->LoadRetailUiScreen(omega::content::RetailUiScreenKey::Briefing),
                omega::content::GameDataErrorCode::ForeignService,
                "moved-from service LoadRetailUiScreen(Briefing) fails with ForeignService");
        }
    }

    std::filesystem::remove_all(root, dir_error);
    Check(!dir_error, "Wave 53 extended retail UI synthetic test tree is removed");
}

void RunWave54ExtendedGuiFactoriesTests(const std::uint64_t nonce)
{
    const auto root =
        std::filesystem::temp_directory_path() / ("openomega-wave54-ui-" + std::to_string(nonce));
    std::error_code dir_error;
    std::filesystem::remove_all(root, dir_error);
    std::filesystem::create_directories(root / "GAMEDATA" / "FRONTEND", dir_error);
    std::filesystem::create_directories(root / "GAMEDATA" / "COMMON", dir_error);
    Check(!dir_error, "Wave 54 extended GUI factory test directories are created");
    if (dir_error)
        return;

    auto append_u16 = [](std::vector<std::byte>& b, const std::uint16_t v) {
        b.push_back(static_cast<std::byte>(v & 0xFFU));
        b.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
    };
    auto append_u32 = [](std::vector<std::byte>& b, const std::uint32_t v) {
        for (unsigned s = 0U; s < 32U; s += 8U)
            b.push_back(static_cast<std::byte>((v >> s) & 0xFFU));
    };
    auto append_f32 = [&](std::vector<std::byte>& b, const float v) {
        append_u32(b, std::bit_cast<std::uint32_t>(v));
    };
    auto append_cstr = [](std::vector<std::byte>& b, const std::string_view s) {
        for (const char ch : s)
            b.push_back(static_cast<std::byte>(ch));
        b.push_back(std::byte{0});
    };
    auto align4 = [](std::vector<std::byte>& b) {
        while ((b.size() & 3U) != 0U)
            b.push_back(std::byte{0});
    };
    auto align16 = [](std::vector<std::byte>& b) {
        while ((b.size() & 15U) != 0U)
            b.push_back(std::byte{0});
    };
    auto write_u64 = [](std::vector<std::byte>& b, const std::size_t off, const std::uint64_t v) {
        for (unsigned s = 0U; s < 64U; s += 8U)
            b[off + s / 8U] = static_cast<std::byte>((v >> s) & 0xFFU);
    };

    const auto make_indexed_tdx = [&](const std::uint8_t seed, const std::uint16_t flags) {
        constexpr std::size_t kHdr = 64U;
        constexpr std::size_t kPalObj = kHdr + 0x40U;
        constexpr std::size_t kPriObj = kHdr + 0xC0U;
        constexpr std::size_t kPalData = kHdr + 0x120U;
        constexpr std::size_t kPriData = kHdr + 0x520U;
        constexpr std::uint16_t width = 32U;
        constexpr std::uint16_t height = 32U;
        constexpr std::uint16_t up_w = 16U;
        constexpr std::uint16_t up_h = 16U;
        constexpr std::uint32_t pri_bytes = up_w * up_h * 4U;
        constexpr std::uint32_t pal_bytes = 16U * 16U * 4U;
        constexpr std::uint32_t stride = 0x520U + pri_bytes;
        std::vector<std::byte> b(kHdr + stride, std::byte{0});
        WriteU16(b, 0x00U, 5U);
        WriteU16(b, 0x02U, flags);
        WriteU16(b, 0x04U, width);
        WriteU16(b, 0x06U, height);
        WriteU16(b, 0x08U, 8U);
        WriteU16(b, 0x0AU, 0x13U);
        WriteU16(b, 0x0CU, 2U);
        WriteU16(b, 0x0EU, 4U);
        WriteU16(b, 0x10U, 16U);
        WriteU16(b, 0x12U, 16U);
        WriteU16(b, 0x14U, 32U);
        WriteU16(b, 0x18U, 1U);
        WriteU16(b, 0x1AU, 4U);
        WriteU16(b, 0x22U, 1U);
        WriteU16(b, 0x24U, 1U);
        WriteU16(b, 0x26U, 1U);
        WriteU16(b, 0x34U, 128U);
        WriteU16(b, 0x36U, 128U);
        WriteU32(b, 0x38U, stride);
        WriteU32(b, kHdr + 0x00U, 0x20U);
        WriteU32(b, kHdr + 0x14U, 0x20U);
        WriteU32(b, kHdr + 0x18U, 0xA0U);
        WriteU32(b, kHdr + 0x1CU, 0x20U);
        for (const std::size_t p : {kHdr + 0x20U, kHdr + 0xA0U})
        {
            WriteU32(b, p + 0x00U, (1U << 28U) | 6U);
            write_u64(b, p + 0x10U, (1ULL << 60U) | 4U);
            write_u64(b, p + 0x18U, 0x0EULL);
        }
        auto write_pkt = [&](const std::size_t obj, const std::uint16_t w, const std::uint16_t h,
                             const std::uint32_t payload) {
            const std::uint32_t qw = payload / 16U;
            WriteU32(b, obj + 0x04U, 1U << 16U);
            write_u64(b, obj + 0x08U, 0x50U);
            write_u64(b, obj + 0x18U, 0x51U);
            WriteU32(b, obj + 0x20U, w);
            WriteU32(b, obj + 0x24U, h);
            write_u64(b, obj + 0x28U, 0x52U);
            write_u64(b, obj + 0x38U, 0x53U);
            WriteU32(b, obj + 0x40U, qw);
            WriteU32(b, obj + 0x44U, 0x08000000U);
            WriteU32(b, obj + 0x50U, 0x30000000U | qw);
        };
        write_pkt(kPriObj, up_w, up_h, pri_bytes);
        write_pkt(kPalObj, 16U, 16U, pal_bytes);
        for (std::uint32_t i = 0U; i < 256U; ++i)
        {
            b[kPalData + i * 4U] = static_cast<std::byte>(i & 0xFFU);
            b[kPalData + i * 4U + 1U] = static_cast<std::byte>(seed);
            b[kPalData + i * 4U + 2U] = std::byte{0x44};
            b[kPalData + i * 4U + 3U] = std::byte{0x80};
        }
        for (std::uint32_t i = 0U; i < pri_bytes; ++i)
            b[kPriData + i] = static_cast<std::byte>((i + seed) & 0xFFU);
        return b;
    };

    const auto make_fnt = [&]() {
        constexpr std::string_view kAtlas = "SYNTH001.TDX";
        constexpr std::size_t kGlyphOff = 19U;
        std::vector<std::byte> b(kGlyphOff + 18U + 11U, std::byte{0});
        WriteU16(b, 0U, 3U);
        b[2U] = std::byte{13};
        for (std::size_t i = 0U; i < kAtlas.size(); ++i)
            b[3U + i] = static_cast<std::byte>(kAtlas[i]);
        b[16U] = std::byte{4};
        b[17U] = std::byte{9};
        b[18U] = std::byte{1};
        WriteF32(b, kGlyphOff + 0U, 0.0F);
        WriteF32(b, kGlyphOff + 4U, 0.25F);
        WriteF32(b, kGlyphOff + 8U, 0.0F);
        WriteF32(b, kGlyphOff + 12U, 0.5F);
        b[kGlyphOff + 16U] = std::byte{5};
        return b;
    };

    const auto make_strings = [&]() {
        std::vector<std::byte> b;
        append_u32(b, 1U);
        align4(b);
        const std::size_t k_off = b.size();
        b.resize(k_off + 16U, std::byte{0});
        const std::string_view key = "ExtGuiOk";
        for (std::size_t i = 0U; i < key.size(); ++i)
            b[k_off + i] = static_cast<std::byte>(key[i]);
        const std::string_view val = "Extended GUI Label";
        append_u32(b, static_cast<std::uint32_t>(val.size() + 1U));
        append_cstr(b, val);
        align4(b);
        return b;
    };

    const auto make_gui_with_factories = [&](const std::string_view id,
                                             const std::span<const std::string_view> factories) {
        std::vector<std::byte> b{
            std::byte{'G'}, std::byte{'U'}, std::byte{'I'},
            std::byte{0x7E}, std::byte{0x34}, std::byte{0x12}};
        auto append_node = [&](const std::string_view factory, const std::string_view node_id,
                               const bool is_text, const std::uint16_t children) {
            append_cstr(b, factory);
            append_cstr(b, "");
            append_cstr(b, node_id);
            align4(b);
            append_f32(b, 0.0F);
            append_f32(b, 0.0F);
            append_f32(b, 640.0F);
            append_f32(b, 448.0F);
            append_u16(b, 1U);
            append_u16(b, 0U);
            if (is_text)
            {
                append_cstr(b, "$ExtGuiOk");
                append_cstr(b, "default");
                align4(b);
                append_f32(b, 0.8F);
                append_f32(b, 0.9F);
                append_f32(b, 1.0F);
                append_u32(b, 0U);
            }
            append_u16(b, children);
        };
        append_node("GuiWidget", id, false, static_cast<std::uint16_t>(1U + factories.size()));
        append_node("GuiTextWidget", "title_text", true, 0U);
        for (std::size_t i = 0U; i < factories.size(); ++i)
            append_node(factories[i], "ext_ctrl_" + std::to_string(i), false, 0U);
        align16(b);
        return b;
    };

    const auto make_ie = [&](const std::string_view id, const std::string_view tex_stem) {
        std::vector<std::byte> b{
            std::byte{0x11}, std::byte{0x22}, std::byte{0x33}, std::byte{0x44}};
        auto append_ie = [&](const std::string_view node_id, const std::string_view tex,
                             const std::uint32_t children) {
            append_cstr(b, node_id);
            append_cstr(b, tex);
            align4(b);
            for (unsigned i = 0U; i < 12U; ++i)
                append_f32(b, static_cast<float>(i));
            for (unsigned i = 0U; i < 6U; ++i)
                append_u32(b, 0U);
            append_u32(b, children);
        };
        append_ie(std::string(id) + "_root", "", 1U);
        append_ie("panel_bg", tex_stem, 0U);
        align16(b);
        return b;
    };

    constexpr std::array<std::string_view, 7U> kNewFactories{{
        "GuiScrollBarWidget",
        "GuiMLTextWidget",
        "GuiWeaponDisplay",
        "GuiBitmapWidget",
        "GuiChatWindow",
        "GuiMissionList",
        "GuiTextArrayWidget",
    }};

    const auto fonts_hog = MakeHog({
        HogMember{.name = "DEFAULT.FNT", .payload = make_fnt()},
        HogMember{.name = "SYNTH001.TDX", .payload = make_indexed_tdx(0x99U, 5U)},
    });

    const bool base_wrote =
        WriteText(root / "SYSTEM.CNF", "BOOT2 = cdrom0:\\SCUS_972.64;1\r\n") &&
        WriteText(root / "SCUS_972.64", "placeholder") &&
        WriteBytes(root / "GAMEDATA" / "COMMON" / "FONTS.HOG", fonts_hog) &&
        WriteBytes(root / "GAMEDATA" / "COMMON" / "STRINGS.DAT", make_strings());
    Check(base_wrote, "Wave 54 base test files written");
    if (base_wrote)
    {
        // Combined test: all 7 factories + flags=1 indexed8 TDX load under LoadRetailUiScreen.
        const auto gameopt_hog = MakeHog({
            HogMember{.name = "GAMEOPT.GUI", .payload = make_gui_with_factories("GAMEOPT", kNewFactories)},
            HogMember{.name = "GAMEOPT.IE", .payload = make_ie("GAMEOPT", "OPTTEX")},
            HogMember{.name = "OPTTEX.TDX", .payload = make_indexed_tdx(0x21U, 1U)},
        });
        const auto ntsc_hog = MakeHog({
            HogMember{.name = "GAMEOPT.HOG", .payload = gameopt_hog},
        });
        if (WriteBytes(root / "GAMEDATA" / "FRONTEND" / "NTSC.HOG", ntsc_hog))
        {
            auto svc = omega::content::GameDataService::Open({.root = root});
            Check(svc.has_value(), "Wave 54 extended GUI service opens");
            if (svc)
            {
                const auto bundle = svc->LoadRetailUiScreen(omega::content::RetailUiScreenKey::OptionsMenu);
                Check(bundle.has_value() && bundle->primary_scope() == "GAMEOPT" &&
                          bundle->screen_textures().contains("OPTTEX.TDX"),
                    "LoadRetailUiScreen decodes all 7 extended container factories and flags=1 .TDX");
            }
        }

        // Strictness test: each of the 7 new factories still fails with UnsupportedVariant under LoadFrontEndScreen.
        for (const std::string_view factory : kNewFactories)
        {
            const std::array<std::string_view, 1U> one_factory{factory};
            const auto title_hog = MakeHog({
                HogMember{.name = "TITLESCR.GUI",
                    .payload = make_gui_with_factories("TITLESCR", one_factory)},
                HogMember{.name = "TITLESCR.IE", .payload = make_ie("TITLESCR", "TTEX")},
                HogMember{.name = "TTEX.TDX", .payload = make_indexed_tdx(0x31U, 5U)},
            });
            const auto strict_ntsc = MakeHog({
                HogMember{.name = "TITLESCR.HOG", .payload = title_hog},
            });
            if (WriteBytes(root / "GAMEDATA" / "FRONTEND" / "NTSC.HOG", strict_ntsc))
            {
                auto svc = omega::content::GameDataService::Open({.root = root});
                Check(svc.has_value(), "Wave 54 strictness service opens");
                if (svc)
                {
                    CheckDecodeError(
                        svc->LoadFrontEndScreen(omega::content::FrontEndScreenKey::Title),
                        omega::asset::DecodeErrorCode::UnsupportedVariant,
                        "LoadFrontEndScreen rejects extended container factory with UnsupportedVariant");
                }
            }
        }
    }

    std::filesystem::remove_all(root, dir_error);
    Check(!dir_error, "Wave 54 extended GUI factory synthetic test tree is removed");
}

void RunCombatSoundBankCuesTests(const std::uint64_t nonce)
{
    auto make_adpcm_blocks = [](const std::size_t count, const std::uint8_t predictor,
                                const std::uint8_t shift, const std::uint8_t nibble_pair) {
        std::vector<std::byte> out;
        out.reserve(count * 16U);
        for (std::size_t i = 0U; i < count; ++i)
        {
            out.push_back(static_cast<std::byte>(((predictor & 0x0FU) << 4U) | (shift & 0x0FU)));
            out.push_back(static_cast<std::byte>(i + 1U == count ? 0x01U : 0x00U));
            for (std::size_t k = 2U; k < 16U; ++k)
                out.push_back(static_cast<std::byte>(nibble_pair));
        }
        return out;
    };

    struct SyntheticCue
    {
        std::string_view name;
        std::vector<std::byte> adpcm;
    };

    auto make_sblk_bnk = [](const std::vector<SyntheticCue>& cues,
                            const bool include_name_table = true) {
        std::vector<std::byte> payload;
        std::vector<std::uint32_t> adpcm_offs;
        adpcm_offs.reserve(cues.size());
        for (const auto& cue : cues)
        {
            adpcm_offs.push_back(static_cast<std::uint32_t>(payload.size()));
            payload.insert(payload.end(), cue.adpcm.begin(), cue.adpcm.end());
        }

        std::vector<std::byte> sblk(0x40U, std::byte{0});
        sblk[0] = std::byte{'S'};
        sblk[1] = std::byte{'B'};
        sblk[2] = std::byte{'l'};
        sblk[3] = std::byte{'k'};
        WriteU32(sblk, 4U, 3U);
        WriteU32(sblk, 8U, 0x40U);
        WriteU16(sblk, 0x16U, static_cast<std::uint16_t>(cues.size()));

        const auto sound_table_off = static_cast<std::uint32_t>(sblk.size());
        sblk.resize(sblk.size() + cues.size() * 12U, std::byte{0});

        const auto grain_table_off = static_cast<std::uint32_t>(sblk.size());
        std::vector<std::byte> grain_bytes;
        std::vector<std::byte> tone_bytes;
        for (std::size_t i = 0U; i < cues.size(); ++i)
        {
            const std::size_t snd_pos = sound_table_off + i * 12U;
            const auto g_off = static_cast<std::uint32_t>(grain_bytes.size());
            const auto t_rel = static_cast<std::uint32_t>(tone_bytes.size());
            const std::size_t tbase = tone_bytes.size();
            tone_bytes.resize(tbase + 24U, std::byte{0});
            WriteU32(tone_bytes, tbase + 16U, adpcm_offs[i]);
            // Prelude non-tone grain (op=27) followed by tone grain (op=1).
            AppendU32(grain_bytes, (27U << 24U) | 25U);
            AppendU32(grain_bytes, 0U);
            AppendU32(grain_bytes, (1U << 24U) | (t_rel & 0x00FFFFFFU));
            AppendU32(grain_bytes, 0U);
            WriteU32(sblk, snd_pos + 4U, 2U);
            WriteU32(sblk, snd_pos + 8U, g_off);
        }

        sblk.insert(sblk.end(), grain_bytes.begin(), grain_bytes.end());
        const auto samp_table_off = static_cast<std::uint32_t>(sblk.size());
        sblk.insert(sblk.end(), tone_bytes.begin(), tone_bytes.end());

        std::uint32_t name_tbl_off = 0U;
        std::uint32_t name_tbl_end = 0U;
        if (include_name_table)
        {
            name_tbl_off = static_cast<std::uint32_t>(sblk.size());
            AppendU32(sblk, 0U);
            AppendU32(sblk, 0U);
            AppendU32(sblk, 16U);
            AppendU32(sblk, 0U);
            sblk.resize(sblk.size() + 20U, std::byte{0}); // empty slot
            for (std::size_t i = 0U; i < cues.size(); ++i)
            {
                const std::size_t rec = sblk.size();
                sblk.resize(rec + 20U, std::byte{0});
                const std::size_t nlen = std::min<std::size_t>(cues[i].name.size(), 16U);
                for (std::size_t k = 0U; k < nlen; ++k)
                    sblk[rec + k] = static_cast<std::byte>(cues[i].name[k]);
                WriteU32(sblk, rec + 16U, static_cast<std::uint32_t>(i));
            }
            name_tbl_end = static_cast<std::uint32_t>(sblk.size());
        }

        WriteU32(sblk, 0x1CU, sound_table_off);
        WriteU32(sblk, 0x20U, grain_table_off);
        WriteU32(sblk, 0x34U, samp_table_off);
        WriteU32(sblk, 0x38U, name_tbl_off);
        WriteU32(sblk, 0x3CU, name_tbl_end);

        std::vector<std::byte> out;
        const auto table_bytes = static_cast<std::uint32_t>(sblk.size());
        const auto payload_bytes = static_cast<std::uint32_t>(payload.size());
        out.reserve(24U + table_bytes + payload_bytes);
        AppendU32(out, 3U);
        AppendU32(out, 2U);
        AppendU32(out, 24U);
        AppendU32(out, table_bytes);
        AppendU32(out, 24U + table_bytes);
        AppendU32(out, payload_bytes);
        out.insert(out.end(), sblk.begin(), sblk.end());
        out.insert(out.end(), payload.begin(), payload.end());
        return out;
    };

    auto make_raw_bnk = [](const std::vector<std::byte>& payload) {
        std::vector<std::byte> out;
        constexpr std::uint32_t kTableBytes = 16U;
        out.reserve(24U + kTableBytes + payload.size());
        AppendU32(out, 3U);
        AppendU32(out, 2U);
        AppendU32(out, 24U);
        AppendU32(out, kTableBytes);
        AppendU32(out, 24U + kTableBytes);
        AppendU32(out, static_cast<std::uint32_t>(payload.size()));
        AppendText(out, "SBNK");
        AppendU32(out, 3U);
        AppendU32(out, 12U);
        AppendU32(out, 0U);
        out.insert(out.end(), payload.begin(), payload.end());
        return out;
    };

    // 1. Named SBlk v3 banks across LEVEL, FRONTEND, and ZMEDIA with strict VOX isolation.
    const auto root = std::filesystem::temp_directory_path() /
        ("openomega-combat-bnk-cues-test-" + std::to_string(nonce));
    std::error_code fs_err;
    std::filesystem::remove_all(root, fs_err);
    const bool tree_ok = MakeValidTree(root);
    std::filesystem::create_directories(root / "GAMEDATA" / "TORONTO1", fs_err);
    std::filesystem::create_directories(root / "GAMEDATA" / "VOXONLY", fs_err);
    std::filesystem::create_directories(root / "GAMEDATA" / "FRONTEND", fs_err);

    const auto environ_bnk = make_sblk_bnk({
        {.name = "F_CONCRETE", .adpcm = make_adpcm_blocks(11U, 1U, 3U, 0x4DU)},
        {.name = "O_BANK_ALARM", .adpcm = make_adpcm_blocks(12U, 2U, 3U, 0x6EU)},
    });
    const auto vox_bnk = make_sblk_bnk({
        {.name = "V_NPC_DETH", .adpcm = make_adpcm_blocks(14U, 1U, 3U, 0x71U)},
        {.name = "V_NPC_HIT", .adpcm = make_adpcm_blocks(13U, 2U, 4U, 0x39U)},
        {.name = "G_FAKE_IN_VOX", .adpcm = make_adpcm_blocks(15U, 1U, 3U, 0x55U)},
    });
    const auto weps_bnk = make_sblk_bnk({
        {.name = "V_STRAY_VOICE", .adpcm = make_adpcm_blocks(16U, 1U, 3U, 0x7EU)},
        {.name = "E_BACKPACK", .adpcm = make_adpcm_blocks(17U, 1U, 3U, 0x22U)},
        {.name = "F_SNEAK", .adpcm = make_adpcm_blocks(18U, 1U, 3U, 0x33U)},
        {.name = "G_RIFLE_TEST", .adpcm = make_adpcm_blocks(5U, 1U, 3U, 0x5AU)},
        {.name = "G_PISTOL_TEST", .adpcm = make_adpcm_blocks(6U, 2U, 3U, 0x3CU)},
        {.name = "G_RIFLE_RELOAD", .adpcm = make_adpcm_blocks(7U, 1U, 4U, 0x69U)},
        {.name = "G_RIFLE_DRYFIRE", .adpcm = make_adpcm_blocks(4U, 2U, 4U, 0x2DU)},
        {.name = "T_FLESH_HIT", .adpcm = make_adpcm_blocks(8U, 3U, 3U, 0x73U)},
        {.name = "G_GREN_EXP", .adpcm = make_adpcm_blocks(10U, 2U, 3U, 0x48U)},
    });
    const auto frontend_shell_bnk = make_sblk_bnk({
        {.name = "GS_SELECT", .adpcm = make_adpcm_blocks(9U, 1U, 3U, 0x51U)},
    });
    const auto frontend_unnamed_bnk = make_sblk_bnk(
        {{.name = "UNUSED", .adpcm = make_adpcm_blocks(19U, 1U, 3U, 0x5FU)}}, false);
    const auto zmedia_shell_bnk = make_sblk_bnk({
        {.name = "GS_SELECT", .adpcm = make_adpcm_blocks(21U, 2U, 3U, 0x41U)},
        {.name = "GS_OBJTIV_DONE", .adpcm = make_adpcm_blocks(20U, 1U, 4U, 0x64U)},
    });

    // Deliberately order ENVIRON.BNK and VOX.BNK before WEPS.BNK inside SND.HOG.
    const auto toronto_snd_hog = MakeHog({
        HogMember{.name = "ENVIRON.BNK", .payload = environ_bnk},
        HogMember{.name = "VOX.BNK", .payload = vox_bnk},
        HogMember{.name = "WEPS.BNK", .payload = weps_bnk},
    });
    const auto frontend_snd_hog = MakeHog({
        HogMember{.name = "FRONTEND.BNK", .payload = frontend_unnamed_bnk},
        HogMember{.name = "SHELL.BNK", .payload = frontend_shell_bnk},
    });
    const auto zmedia_snd_hog = MakeHog({
        HogMember{.name = "SHELL.BNK", .payload = zmedia_shell_bnk},
    });
    const auto vox_only_snd_hog = MakeHog({
        HogMember{.name = "VOX.BNK", .payload = vox_bnk},
        HogMember{.name = "VOX_RAW.BNK",
            .payload = make_raw_bnk(make_adpcm_blocks(22U, 1U, 3U, 0x5AU))},
    });

    const bool wrote =
        tree_ok && !fs_err &&
        WriteBytes(root / "GAMEDATA" / "TORONTO1" / "DATA.POP", MakePop()) &&
        WriteBytes(root / "GAMEDATA" / "TORONTO1" / "SND.HOG", toronto_snd_hog) &&
        WriteBytes(root / "GAMEDATA" / "VOXONLY" / "DATA.POP", MakePop()) &&
        WriteBytes(root / "GAMEDATA" / "VOXONLY" / "SND.HOG", vox_only_snd_hog) &&
        WriteBytes(root / "GAMEDATA" / "FRONTEND" / "SND.HOG", frontend_snd_hog) &&
        WriteBytes(root / "ZMEDIA" / "SND.HOG", zmedia_snd_hog);
    Check(wrote, "combat SBlk v3 sound bank test fixture written");
    if (wrote)
    {
        auto svc = omega::content::GameDataService::Open({.root = root});
        Check(svc.has_value(), "combat SBlk v3 sound bank service opens");
        if (svc)
        {
            const auto cues = svc->LoadLevelCombatSoundBankCues("TORONTO1");
            Check(cues.has_value(), "LoadLevelCombatSoundBankCues succeeds for TORONTO1");
            if (cues)
            {
                Check(cues->primary_fire_clip.has_value() &&
                          cues->primary_fire_clip->samples.size() == 5U * 28U &&
                          cues->primary_fire_cue_name == "G_RIFLE_TEST",
                    "LoadLevelCombatSoundBankCues binds WEPS.BNK G_RIFLE_TEST ahead of ENVIRON/VOX");
                Check(cues->sidearm_fire_clip.has_value() &&
                          cues->sidearm_fire_clip->samples.size() == 6U * 28U &&
                          cues->sidearm_fire_cue_name == "G_PISTOL_TEST" &&
                          *cues->sidearm_fire_clip != *cues->primary_fire_clip,
                    "LoadLevelCombatSoundBankCues binds distinct WEPS.BNK G_PISTOL_TEST sidearm cue");
                Check(cues->reload_clip.has_value() &&
                          cues->reload_clip->samples.size() == 7U * 28U &&
                          cues->dry_fire_clip.has_value() &&
                          cues->dry_fire_clip->samples.size() == 4U * 28U &&
                          cues->hit_clip.has_value() &&
                          cues->hit_clip->samples.size() == 8U * 28U &&
                          cues->explosion_clip.has_value() &&
                          cues->explosion_clip->samples.size() == 10U * 28U,
                    "LoadLevelCombatSoundBankCues binds reload, dryfire, flesh hit, and grenade explosion without E_BACKPACK hijacking");
                Check(cues->footstep_clip.has_value() &&
                          cues->footstep_clip->samples.size() == 11U * 28U &&
                          cues->alert_clip.has_value() &&
                          cues->alert_clip->samples.size() == 12U * 28U,
                    "LoadLevelCombatSoundBankCues binds ENVIRON.BNK F_CONCRETE and O_BANK_ALARM without F_SNEAK hijacking");
                Check(cues->ui_select_clip.has_value() &&
                          cues->ui_select_clip->samples.size() == 9U * 28U &&
                          cues->objective_clip.has_value() &&
                          cues->objective_clip->samples.size() == 20U * 28U,
                    "LoadLevelCombatSoundBankCues fills SHELL.BNK ui_select from FRONTEND and objective from ZMEDIA");
                Check(cues->npc_death_clip.has_value() &&
                          cues->npc_death_clip->samples.size() == 14U * 28U &&
                          cues->npc_hit_clip.has_value() &&
                          cues->npc_hit_clip->samples.size() == 13U * 28U,
                    "LoadLevelCombatSoundBankCues binds VOX.BNK V_NPC_DETH and V_NPC_HIT into NPC vocal slots");
            }

            // Strict VOX isolation: VOXONLY has only VOX.BNK + VOX_RAW.BNK at level scope.
            const auto vox_only = svc->LoadLevelCombatSoundBankCues("VOXONLY");
            Check(vox_only.has_value(), "LoadLevelCombatSoundBankCues succeeds for VOXONLY");
            if (vox_only)
            {
                Check(!vox_only->primary_fire_clip.has_value() &&
                          !vox_only->sidearm_fire_clip.has_value() &&
                          !vox_only->reload_clip.has_value() &&
                          !vox_only->dry_fire_clip.has_value() &&
                          !vox_only->hit_clip.has_value() &&
                          !vox_only->footstep_clip.has_value() &&
                          !vox_only->alert_clip.has_value() &&
                          !vox_only->explosion_clip.has_value() &&
                          vox_only->primary_fire_cue_name.empty() &&
                          vox_only->sidearm_fire_cue_name.empty(),
                    "VOX.BNK and V_* cues never leak into weapon, impact, footstep, alert, or explosion slots");
                Check(vox_only->npc_death_clip.has_value() &&
                          vox_only->npc_death_clip->samples.size() == 14U * 28U &&
                          vox_only->npc_hit_clip.has_value() &&
                          vox_only->npc_hit_clip->samples.size() == 13U * 28U &&
                          vox_only->ui_select_clip.has_value() &&
                          vox_only->objective_clip.has_value(),
                    "VOXONLY still populates NPC vocal slots and FRONTEND/ZMEDIA SHELL cues");
            }

            CheckError(svc->LoadLevelCombatSoundBankCues("../TORONTO1"),
                omega::content::GameDataErrorCode::InvalidLevelCode,
                "LoadLevelCombatSoundBankCues rejects invalid level codes");

            omega::content::GameDataService moved_svc = std::move(*svc);
            (void)moved_svc;
            CheckError(svc->LoadLevelCombatSoundBankCues("TORONTO1"),
                omega::content::GameDataErrorCode::ForeignService,
                "moved-from service LoadLevelCombatSoundBankCues fails with ForeignService");
        }
    }
    std::filesystem::remove_all(root, fs_err);

    // 2. Raw non-SBlk fallback and WEPS-before-VOX ordering in LoadLevelSoundBankCues.
    const auto raw_root = std::filesystem::temp_directory_path() /
        ("openomega-raw-bnk-fallback-test-" + std::to_string(nonce));
    std::filesystem::remove_all(raw_root, fs_err);
    const bool raw_tree_ok = MakeValidTree(raw_root);
    std::filesystem::create_directories(raw_root / "GAMEDATA" / "RAWLVL", fs_err);
    std::filesystem::create_directories(raw_root / "GAMEDATA" / "RAWVOX", fs_err);
    std::filesystem::create_directories(raw_root / "GAMEDATA" / "NOBNK", fs_err);

    std::vector<std::byte> raw_weps_payload = make_adpcm_blocks(5U, 1U, 3U, 0x5AU);
    const auto raw_weps_second = make_adpcm_blocks(14U, 2U, 3U, 0x3CU);
    raw_weps_payload.insert(
        raw_weps_payload.end(), raw_weps_second.begin(), raw_weps_second.end());
    const auto raw_weps_bnk = make_raw_bnk(raw_weps_payload);
    const auto raw_vox_bnk = make_raw_bnk(make_adpcm_blocks(28U, 1U, 4U, 0x71U));

    const bool raw_wrote =
        raw_tree_ok && !fs_err &&
        WriteBytes(raw_root / "GAMEDATA" / "RAWLVL" / "DATA.POP", MakePop()) &&
        WriteBytes(raw_root / "GAMEDATA" / "RAWLVL" / "SND.HOG",
            MakeHog({
                HogMember{.name = "ENVIRON.BNK",
                    .payload = make_raw_bnk(make_adpcm_blocks(20U, 2U, 4U, 0x44U))},
                HogMember{.name = "VOX.BNK", .payload = raw_vox_bnk},
                HogMember{.name = "WEPS.BNK", .payload = raw_weps_bnk},
            })) &&
        WriteBytes(raw_root / "GAMEDATA" / "RAWVOX" / "DATA.POP", MakePop()) &&
        WriteBytes(raw_root / "GAMEDATA" / "RAWVOX" / "SND.HOG",
            MakeHog({HogMember{.name = "VOX.BNK", .payload = raw_vox_bnk}})) &&
        WriteBytes(raw_root / "GAMEDATA" / "NOBNK" / "DATA.POP", MakePop());
    Check(raw_wrote, "raw non-SBlk fallback sound bank fixture written");
    if (raw_wrote)
    {
        auto raw_svc = omega::content::GameDataService::Open({.root = raw_root});
        Check(raw_svc.has_value(), "raw non-SBlk fallback service opens");
        if (raw_svc)
        {
            const auto raw_cues = raw_svc->LoadLevelCombatSoundBankCues("RAWLVL");
            Check(raw_cues.has_value() && raw_cues->primary_fire_clip.has_value() &&
                      raw_cues->primary_fire_clip->samples.size() == 5U * 28U &&
                      raw_cues->sidearm_fire_clip.has_value() &&
                      raw_cues->sidearm_fire_clip->samples.size() == 14U * 28U &&
                      raw_cues->footstep_clip.has_value() &&
                      raw_cues->footstep_clip->samples.size() == 20U * 28U &&
                      raw_cues->primary_fire_cue_name.empty() &&
                      raw_cues->sidearm_fire_cue_name.empty() &&
                      !raw_cues->npc_death_clip.has_value() &&
                      !raw_cues->npc_hit_clip.has_value(),
                "LoadLevelCombatSoundBankCues falls back cleanly to non-VOX raw ADPCM banks when no SBlk name table exists");

            const auto raw_vox_only = raw_svc->LoadLevelCombatSoundBankCues("RAWVOX");
            Check(raw_vox_only.has_value() &&
                      *raw_vox_only == omega::content::LevelCombatAudioBankCues{},
                "raw non-SBlk VOX.BNK never leaks into combat sound bank fallback");

            const auto empty_cues = raw_svc->LoadLevelCombatSoundBankCues("NOBNK");
            Check(empty_cues.has_value() &&
                      *empty_cues == omega::content::LevelCombatAudioBankCues{},
                "LoadLevelCombatSoundBankCues returns empty struct cleanly when no .BNK exists");

            const auto ordered_cues = raw_svc->LoadLevelSoundBankCues("RAWLVL", 4U);
            Check(ordered_cues.has_value() && ordered_cues->size() >= 2U &&
                      (*ordered_cues)[0].samples.size() == 5U * 28U &&
                      (*ordered_cues)[1].samples.size() == 14U * 28U,
                "LoadLevelSoundBankCues ranks WEPS.BNK ahead of ENVIRON.BNK and VOX.BNK");
        }
    }
    std::filesystem::remove_all(raw_root, fs_err);
}

void RunAgentAppearanceHelpersTests()
{
    using namespace omega::content;

    // 1. ParseManSortCameraPresets: parses all 4 zones, strips comments, prioritizes exact tags.
    const std::string_view mansort_text =
        "// Synthetic ManSort table\r\n"
        "0BODY.xxxx1xxx 1 0.523599 -2.35 10.15 0.39 0.0 0.0 3.14\r\n"
        "0BOOT.xxxx2xxx 2 0.523599 -1.00 5.00 -0.50 0.0 0.0 -1.00\r\n"
        "0LEGS.xxxx2xxx 2 0.523599 -2.00 7.88 -1.10 0.0 0.0 -3.04 // preferred lower\r\n"
        "1VEST.xxxx2xxx 2 0.523599 -1.10 5.10 1.10 0.0 0.0 -2.00\r\n"
        "1SHIR.xxxx3xxx 3 0.523599 -1.63 6.31 1.49 0.0 0.0 -2.91\r\n"
        "2EYE-.xxxx3xxx 3 0.523599 -0.50 2.00 2.00 0.0 0.0 -2.00\r\n"
        "2HEAD.xxxx3xxx 3 0.523599 -0.99 3.78 2.32 0.0 0.0 -3.04\r\n"
        "BAD_LINE_ONLY_THREE 1 0.5\r\n"
        "2HAIR.xxxx2xxx 2 9.99 0 0 0 0 0 0\r\n";
    const auto presets = ParseManSortCameraPresets(mansort_text);
    const auto full_zone = static_cast<std::size_t>(AgentCameraZone::FullBody);
    const auto head_zone = static_cast<std::size_t>(AgentCameraZone::Head);
    const auto upper_zone = static_cast<std::size_t>(AgentCameraZone::UpperBody);
    const auto lower_zone = static_cast<std::size_t>(AgentCameraZone::LowerBody);
    Check(presets[full_zone].valid && presets[head_zone].valid &&
              presets[upper_zone].valid && presets[lower_zone].valid,
        "ParseManSortCameraPresets populates all 4 camera zones");
    Check(std::fabs(presets[full_zone].location.y - 10.15F) < 1e-3F &&
              std::fabs(presets[head_zone].location.z - 2.32F) < 1e-3F &&
              std::fabs(presets[upper_zone].location.y - 6.31F) < 1e-3F &&
              std::fabs(presets[lower_zone].location.z - (-1.10F)) < 1e-3F,
        "ParseManSortCameraPresets prioritizes 2HEAD, 1SHIR, and 0LEGS coordinates cleanly");

    const auto empty_presets = ParseManSortCameraPresets("// comments only\n");
    Check(!empty_presets[full_zone].valid && !empty_presets[head_zone].valid &&
              !empty_presets[upper_zone].valid && !empty_presets[lower_zone].valid,
        "ParseManSortCameraPresets leaves zones invalid on empty/comment-only input");

    // 2. ParseManLightStudioLighting: leading '+' floats, selects strongest DIRECT key light.
    const std::string_view manlight_text =
        "; Synthetic lighting file\r\n"
        "LIGHT : header\r\n"
        "{\r\n"
        "\tFill01, -1, false, DIRECT, +1.0 0.0 0.0  0.0 1.0 0.0  -0.6000 +0.8000 +0.0000  0 0 0, 0.25 0.25 0.40, 1.0000 ; fill\r\n"
        "\tKey01,  -1, false, DIRECT, -0.7034 +0.7108 +0.0000  -0.3189 -0.3156 +0.8937  +0.6000 +0.8000 +0.0000  +5.0 +5.0 +4.0, 0.95 0.90 0.85, 1.0000 ; key\r\n"
        "\tSpot01, -1, false, SPOT,   1 0 0 0 1 0 0 0 1 0 0 0, 1.0 1.0 1.0, 5.0\r\n"
        "}\r\n";
    const AgentStudioLighting lighting = ParseManLightStudioLighting(manlight_text);
    Check(lighting.from_disc &&
              std::fabs(lighting.key_direction.x - 0.60F) < 1e-3F &&
              std::fabs(lighting.key_direction.y - 0.80F) < 1e-3F &&
              std::fabs(lighting.key_direction.z) < 1e-3F &&
              std::fabs(lighting.key_color_rgb.x - 0.95F) < 1e-3F &&
              std::fabs(lighting.key_color_rgb.z - 0.85F) < 1e-3F,
        "ParseManLightStudioLighting selects strongest DIRECT light with leading '+' floats");
    const AgentStudioLighting default_lighting = ParseManLightStudioLighting("invalid data");
    Check(!default_lighting.from_disc && default_lighting.key_color_rgb.x == 1.0F,
        "ParseManLightStudioLighting falls back cleanly on invalid input");

    // 3. CameraZoneForAgentControl mapping.
    Check(CameraZoneForAgentControl("head") == AgentCameraZone::Head &&
              CameraZoneForAgentControl("FaceShape") == AgentCameraZone::Head &&
              CameraZoneForAgentControl(" haircolor ") == AgentCameraZone::Head &&
              CameraZoneForAgentControl("eyecolor") == AgentCameraZone::Head &&
              CameraZoneForAgentControl("makeup") == AgentCameraZone::Head &&
              CameraZoneForAgentControl("beard") == AgentCameraZone::Head &&
              CameraZoneForAgentControl("hat") == AgentCameraZone::Head &&
              CameraZoneForAgentControl("eyewear") == AgentCameraZone::Head &&
              CameraZoneForAgentControl("shirt") == AgentCameraZone::UpperBody &&
              CameraZoneForAgentControl("vest") == AgentCameraZone::UpperBody &&
              CameraZoneForAgentControl("pants") == AgentCameraZone::LowerBody &&
              CameraZoneForAgentControl("boots") == AgentCameraZone::LowerBody &&
              CameraZoneForAgentControl("gender") == AgentCameraZone::FullBody &&
              CameraZoneForAgentControl("bodyshape") == AgentCameraZone::FullBody &&
              CameraZoneForAgentControl("skintone") == AgentCameraZone::FullBody &&
              CameraZoneForAgentControl("randomize") == AgentCameraZone::FullBody,
        "CameraZoneForAgentControl maps every agent control to its studio framing zone");

    // 4. StepAgentAppearanceControl, NormalizeAgentAppearance, FormatAgentAppearanceTraitReadout.
    AgentCustomizationCatalog synth_cat{};
    synth_cat.available = true;
    synth_cat.body_shape_bon_stems = {"", "PC_JACKED", "PC_SKINNY"};
    synth_cat.genders[0].base_skl_stem = "MALE";
    synth_cat.genders[0].face_tdx_by_tone[0] = {"1HEAD_PLA1PC010", "1HEAD_PLA1PC020", "1HEAD_PLA1PC030"};
    synth_cat.genders[0].face_tdx_by_tone[1] = {"1HEAD_PLA2PC010", "1HEAD_PLA2PC020"};
    synth_cat.genders[0].hair_styles = {
        AgentHairOption{"A01", "1HAIR_A01_HAIR0", "1HAIR_A01_HAT-0", {"1HAIR_A01_BLAC0", "1HAIR_A01_BROW0"}},
        AgentHairOption{"A02", "1HAIR_A02_HAIR0", "1HAIR_A02_HAT-0", {"1HAIR_A02_BLON0"}},
        AgentHairOption{"NONE", "", "", {}},
    };
    synth_cat.genders[0].eye_tdx_stems = {"1EYE-_PLA_DEFA0", "_EYE-_PLA_BLUE0"};
    synth_cat.genders[0].beard_tdx_stems = {"_BEAR_BLA_NONE0", "_BEAR_GOA_BLAC0"};
    synth_cat.genders[0].makeup_tdx_stems = {"_MAKE_BLA_NONE0", "_MAKE_CRA_SCAR0"};
    synth_cat.genders[0].hats = {{"NONE", "", ""}, {"H01 BLAC", "1HAT-_H01_HAT-0", "_HAT-_H01_BLAC0"}};
    synth_cat.genders[0].eyewear = {{"NONE", "", ""}, {"SUN BLAC", "1GLAS_SUN_E01-0", "_GLAS_SUN_BLAC0"}};
    synth_cat.genders[0].shirts = {{"CRE BLAC", "1SHIR_CRE_U03-0", "_SHIR_CRE_BLAC0"}, {"OXF NAVY", "1SHIR_OXF_U06-0", "_SHIR_OXF_NAVY0"}};
    synth_cat.genders[0].vests = {{"NONE", "", ""}, {"TAC BLAC", "1VEST_TAC_V01-0", "_VEST_TAC_BLAC0"}};
    synth_cat.genders[0].pants = {{"PAN BROW", "1LEGS_PAN_L01-0", "_LEGS_PAN_BROW0"}, {"BAG BLAC", "1LEGS_BAG_L09-0", "_LEGS_BAG_BLAC0"}};
    synth_cat.genders[0].boots = {{"COM BLAC", "1BOOT_COM_B01-0", "_BOOT_COM_BLAC0"}, {"HIK BROW", "1BOOT_HIK_B03-0", "_BOOT_HIK_BROW0"}};
    synth_cat.genders[1].base_skl_stem = "FEMALE";
    synth_cat.genders[1].face_tdx_by_tone[0] = {"2HEAD_PLA1PC010", "2HEAD_PLA1PC020"};
    synth_cat.genders[1].hair_styles = {
        AgentHairOption{"A01", "2HAIR_A01_HAIR0", "2HAIR_A01_HAT-0", {"2HAIR_A01_BLAC0"}},
    };
    synth_cat.genders[1].eye_tdx_stems = {"2EYE-_PLA_DEFA0"};
    synth_cat.genders[1].makeup_tdx_stems = {"_MAKE_BLA_NONE0", "2MAKE_EYE_BLAC0"};

    AgentAppearanceSpec spec{};
    std::uint32_t seed = 42U;
    Check(!StepAgentAppearanceControl(spec, synth_cat, "agentname", 1, seed).has_value(),
        "StepAgentAppearanceControl returns nullopt for non-appearance controls");

    auto stepped = StepAgentAppearanceControl(spec, synth_cat, "bodyshape", 1, seed);
    Check(stepped && stepped->body_shape == AgentBodyShape::Muscular,
        "StepAgentAppearanceControl steps bodyshape forward");
    stepped = StepAgentAppearanceControl(*stepped, synth_cat, "body", -1, seed);
    Check(stepped && stepped->body_shape == AgentBodyShape::Standard,
        "StepAgentAppearanceControl steps body backward");
    stepped = StepAgentAppearanceControl(*stepped, synth_cat, "body", -1, seed);
    Check(stepped && stepped->body_shape == AgentBodyShape::Lean,
        "StepAgentAppearanceControl wraps body backward to Lean");

    stepped = StepAgentAppearanceControl(spec, synth_cat, "skintone", 1, seed);
    Check(stepped && stepped->skin_tone == 1U && stepped->face_index == 1U,
        "StepAgentAppearanceControl advances skintone and clamps face_index to tone count");
    stepped = StepAgentAppearanceControl(*stepped, synth_cat, "hairstyle", 1, seed);
    Check(stepped && stepped->hair_style == 1U && stepped->hair_color == 0U,
        "StepAgentAppearanceControl advances hairstyle and clamps hair_color");
    stepped = StepAgentAppearanceControl(*stepped, synth_cat, "beard", 1, seed);
    Check(stepped && stepped->beard_index == 1U,
        "StepAgentAppearanceControl advances beard on Male");
    stepped = StepAgentAppearanceControl(*stepped, synth_cat, "gender", 1, seed);
    Check(stepped && stepped->gender == AgentGender::Female && stepped->beard_index == 0U,
        "StepAgentAppearanceControl toggles gender to Female and resets unsupported beard index");

    for (const std::string_view ctrl :
         {"head", "face", "faceshape", "haircolor", "eyecolor", "makeup", "hat", "eyewear",
          "shirt", "vest", "pants", "boots"})
    {
        Check(StepAgentAppearanceControl(spec, synth_cat, ctrl, 1, seed).has_value(),
            "StepAgentAppearanceControl accepts all front-end appearance control identifiers");
    }

    std::uint32_t rand_seed_a = 1337U;
    std::uint32_t rand_seed_b = 1337U;
    const auto rand_a = StepAgentAppearanceControl(spec, synth_cat, "randomize", 1, rand_seed_a);
    const auto rand_b = StepAgentAppearanceControl(spec, synth_cat, "randomize", 1, rand_seed_b);
    Check(rand_a && rand_b && *rand_a == *rand_b && rand_seed_a == rand_seed_b &&
              rand_seed_a != 1337U && *rand_a != spec,
        "StepAgentAppearanceControl randomize is deterministic and advances seed");

    const std::string hair_pill = FormatAgentAppearanceTraitReadout(spec, synth_cat, "hairstyle");
    const std::string tone_pill = FormatAgentAppearanceTraitReadout(spec, synth_cat, "skintone");
    const std::string build_pill = FormatAgentAppearanceTraitReadout(spec, synth_cat, "bodyshape");
    Check(hair_pill.find("HAIR STYLE 1/3") != std::string::npos &&
              hair_pill.find("COLOR 1/2") != std::string::npos &&
              tone_pill.find("SKIN TONE 1/2") != std::string::npos &&
              tone_pill.find("FACE 3/3") != std::string::npos &&
              build_pill.find("STANDARD") != std::string::npos &&
              build_pill.find("MALE") != std::string::npos,
        "FormatAgentAppearanceTraitReadout formats clear uppercase trait summaries");

    // 5. SerializeAgentAppearance / ParseAgentAppearance round-trip & fail-closed rejections.
    const AgentAppearanceSpec custom_spec{
        .gender = AgentGender::Female,
        .body_shape = AgentBodyShape::Lean,
        .skin_tone = 3U,
        .face_index = 17U,
        .hair_style = 12U,
        .hair_color = 4U,
        .eye_color = 6U,
        .beard_index = 0U,
        .makeup_index = 9U,
        .hat_index = 5U,
        .eyewear_index = 3U,
        .shirt_index = 8U,
        .vest_index = 2U,
        .pants_index = 11U,
        .boots_index = 4U,
    };
    const std::string serialized_default = SerializeAgentAppearance(AgentAppearanceSpec{});
    const std::string serialized_custom = SerializeAgentAppearance(custom_spec);
    Check(ParseAgentAppearance(serialized_default) == AgentAppearanceSpec{} &&
              ParseAgentAppearance(serialized_custom) == custom_spec,
        "SerializeAgentAppearance and ParseAgentAppearance round-trip all 15 fields cleanly");

    Check(!ParseAgentAppearance("").has_value() &&
              !ParseAgentAppearance("v2:g=0,b=0,st=0,f=0,hs=0,hc=0,ec=0,bd=0,mk=0,ht=0,ew=0,sh=0,vs=0,pt=0,bt=0").has_value() &&
              !ParseAgentAppearance("v1:g=0,b=0,st=0").has_value() &&
              !ParseAgentAppearance(serialized_default + ",").has_value() &&
              !ParseAgentAppearance("v1:g=2,b=0,st=0,f=0,hs=0,hc=0,ec=0,bd=0,mk=0,ht=0,ew=0,sh=0,vs=0,pt=0,bt=0").has_value() &&
              !ParseAgentAppearance("v1:g=0,b=3,st=0,f=0,hs=0,hc=0,ec=0,bd=0,mk=0,ht=0,ew=0,sh=0,vs=0,pt=0,bt=0").has_value() &&
              !ParseAgentAppearance("v1:g=0,b=0,st=4,f=0,hs=0,hc=0,ec=0,bd=0,mk=0,ht=0,ew=0,sh=0,vs=0,pt=0,bt=0").has_value() &&
              !ParseAgentAppearance("v1:g=0,b=0,st=0,f=256,hs=0,hc=0,ec=0,bd=0,mk=0,ht=0,ew=0,sh=0,vs=0,pt=0,bt=0").has_value() &&
              !ParseAgentAppearance("v1:g=0,g=0,st=0,f=0,hs=0,hc=0,ec=0,bd=0,mk=0,ht=0,ew=0,sh=0,vs=0,pt=0,bt=0").has_value() &&
              !ParseAgentAppearance("v1:g=0,b=0,st=0,f=-1,hs=0,hc=0,ec=0,bd=0,mk=0,ht=0,ew=0,sh=0,vs=0,pt=0,bt=0").has_value() &&
              !ParseAgentAppearance("v1:g=0,b=0,st=0,f=abc,hs=0,hc=0,ec=0,bd=0,mk=0,ht=0,ew=0,sh=0,vs=0,pt=0,bt=0").has_value() &&
              !ParseAgentAppearance("v1:g=0,b=0,st=0,f=0,hs=0,hc=0,ec=0,bd=0,mk=0,ht=0,ew=0,sh=0,vs=0,pt=0,bt=0,zz=1").has_value(),
        "ParseAgentAppearance fails closed on malformed, partial, duplicate, or out-of-range records");
}

void RunAgentCustomizationCatalogAndLoaderTests(const std::int64_t nonce)
{
    using namespace omega::content;

    const auto root = std::filesystem::temp_directory_path() /
        ("openomega-agent-custom-" + std::to_string(nonce));
    std::error_code fs_err;
    std::filesystem::remove_all(root, fs_err);
    Check(MakeValidTree(root), "agent customization synthetic root is created");

    // 1. Without FRONTEND customization archives, DiscoverAgentCustomizationCatalog returns available == false.
    {
        auto svc = GameDataService::Open({.root = root});
        Check(svc.has_value(), "agent customization absent-fixture service opens");
        if (svc)
        {
            const auto absent_cat = svc->DiscoverAgentCustomizationCatalog();
            Check(absent_cat.has_value() && !absent_cat->available,
                "DiscoverAgentCustomizationCatalog returns available == false cleanly when absent");
        }
    }

    auto push_u8 = [](std::vector<std::byte>& out, const std::uint8_t v) {
        out.push_back(static_cast<std::byte>(v));
    };
    auto push_u16 = [&](std::vector<std::byte>& out, const std::uint16_t v) {
        push_u8(out, static_cast<std::uint8_t>(v & 0xFFU));
        push_u8(out, static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    };
    auto push_u32 = [&](std::vector<std::byte>& out, const std::uint32_t v) {
        for (unsigned s = 0U; s < 32U; s += 8U)
            push_u8(out, static_cast<std::uint8_t>((v >> s) & 0xFFU));
    };
    auto push_f32 = [&](std::vector<std::byte>& out, const float v) {
        push_u32(out, std::bit_cast<std::uint32_t>(v));
    };
    auto push_vif = [&](std::vector<std::byte>& out, const std::uint8_t cmd,
                        const std::uint8_t num, const std::uint16_t imm) {
        push_u32(out, static_cast<std::uint32_t>(imm) |
                          (static_cast<std::uint32_t>(num) << 16U) |
                          (static_cast<std::uint32_t>(cmd) << 24U));
    };
    auto write_u64 = [](std::vector<std::byte>& b, const std::size_t off, const std::uint64_t v) {
        for (unsigned s = 0U; s < 64U; s += 8U)
            b[off + s / 8U] = static_cast<std::byte>((v >> s) & 0xFFU);
    };

    auto build_skel21 = [&]() {
        std::vector<std::byte> out;
        push_u32(out, 21U);
        push_u32(out, 0U);
        push_u32(out, 0U);
        push_u32(out, 0U);
        for (std::uint32_t i = 0U; i < 21U; ++i)
        {
            const std::int8_t parent =
                (i == 0U) ? static_cast<std::int8_t>(-1) : static_cast<std::int8_t>(i - 1U);
            push_u8(out, static_cast<std::uint8_t>(parent));
            push_u8(out, static_cast<std::uint8_t>(i));
            push_u8(out, 0U);
            push_u8(out, 0U);
            push_u32(out, 0U);
            push_f32(out, 0.0F);
            push_f32(out, 0.0F);
            push_f32(out, i == 0U ? 0.0F : 0.12F);
            push_f32(out, 0.0F);
            push_f32(out, 0.0F);
            push_f32(out, 0.0F);
        }
        return out;
    };

    auto build_bon = [&](const float scale_xyz) {
        std::vector<std::byte> out;
        out.reserve(21U * 16U);
        for (std::uint32_t i = 0U; i < 21U; ++i)
        {
            push_f32(out, scale_xyz);
            push_f32(out, scale_xyz);
            push_f32(out, scale_xyz);
            push_f32(out, 1.0F);
        }
        return out;
    };

    auto build_quad_skm = [&](const std::uint32_t bone_index, const float x0,
                              const float z0, const float z1) {
        const auto to_fp = [](const float v) -> std::int16_t {
            return static_cast<std::int16_t>(std::lround(v * 256.0F));
        };
        const std::array<std::array<std::int16_t, 3>, 4> pts{{
            {to_fp(x0), 0, to_fp(z0)},
            {to_fp(x0 + 0.4F), 0, to_fp(z0)},
            {to_fp(x0), 0, to_fp(z1)},
            {to_fp(x0 + 0.4F), 0, to_fp(z1)},
        }};
        const auto vu1_reg = static_cast<std::uint16_t>(133U + bone_index * 7U);
        std::vector<std::byte> chunk;
        push_vif(chunk, 0x6CU, 1U, 117U);
        push_f32(chunk, 0.0F);
        push_f32(chunk, 1.0F);
        push_f32(chunk, -1.0F);
        push_f32(chunk, 16.0F);
        push_vif(chunk, 0x6DU, 2U, static_cast<std::uint16_t>(0x4000U | 102U));
        push_u16(chunk, 0U);
        push_u16(chunk, 4U);
        push_u16(chunk, vu1_reg);
        push_u16(chunk, 0U);
        push_u16(chunk, 4U);
        push_u16(chunk, 4U);
        push_u16(chunk, 1U);
        push_u16(chunk, 3U);
        push_vif(chunk, 0x05U, 0U, 1U);
        push_vif(chunk, 0x6DU, 8U, 0x4004U);
        for (const auto& pt : pts)
        {
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(pt[0]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(pt[1]) + 32768));
            push_u16(chunk, static_cast<std::uint16_t>(static_cast<std::int32_t>(pt[2]) + 32768));
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U);
            push_u16(chunk, 32768U + 256U);
        }
        push_vif(chunk, 0x05U, 0U, 0U);
        push_vif(chunk, 0x6EU, 1U, 80U);
        push_u8(chunk, 0x80U);
        push_u8(chunk, 0x81U);
        push_u8(chunk, 0x02U);
        push_u8(chunk, 0x03U);
        push_vif(chunk, 0x14U, 0U, 0U);
        while ((chunk.size() % 16U) != 0U || chunk.size() < 64U)
            push_u32(chunk, 0U);
        std::vector<std::byte> skm;
        push_u8(skm, 1U);
        push_u8(skm, 3U);
        push_u8(skm, static_cast<std::uint8_t>(chunk.size() / 16U));
        push_u8(skm, 4U);
        while ((skm.size() % 16U) != 0U)
            push_u8(skm, 0U);
        skm.insert(skm.end(), chunk.begin(), chunk.end());
        return skm;
    };

    auto build_indexed8_tdx = [&](const std::array<std::uint8_t, 4> lo_rgba,
                                  const std::array<std::uint8_t, 4> hi_rgba,
                                  const bool split_half) {
        constexpr std::size_t kHdr = 64U;
        constexpr std::size_t kPalObj = kHdr + 0x40U;
        constexpr std::size_t kPriObj = kHdr + 0xC0U;
        constexpr std::size_t kPalData = kHdr + 0x120U;
        constexpr std::size_t kPriData = kHdr + 0x520U;
        constexpr std::uint16_t width = 32U;
        constexpr std::uint16_t height = 32U;
        constexpr std::uint16_t up_w = 16U;
        constexpr std::uint16_t up_h = 16U;
        constexpr std::uint32_t pri_bytes = up_w * up_h * 4U;
        constexpr std::uint32_t pal_bytes = 16U * 16U * 4U;
        constexpr std::uint32_t stride = 0x520U + pri_bytes;
        std::vector<std::byte> b(kHdr + stride, std::byte{0});
        WriteU16(b, 0x00U, 5U);
        WriteU16(b, 0x02U, 5U);
        WriteU16(b, 0x04U, width);
        WriteU16(b, 0x06U, height);
        WriteU16(b, 0x08U, 8U);
        WriteU16(b, 0x0AU, 0x13U);
        WriteU16(b, 0x0CU, 2U);
        WriteU16(b, 0x0EU, 4U);
        WriteU16(b, 0x10U, 16U);
        WriteU16(b, 0x12U, 16U);
        WriteU16(b, 0x14U, 32U);
        WriteU16(b, 0x18U, 1U);
        WriteU16(b, 0x1AU, 4U);
        WriteU16(b, 0x22U, 1U);
        WriteU16(b, 0x24U, 1U);
        WriteU16(b, 0x26U, 1U);
        WriteU16(b, 0x34U, 128U);
        WriteU16(b, 0x36U, 128U);
        WriteU32(b, 0x38U, stride);
        WriteU32(b, kHdr + 0x00U, 0x20U);
        WriteU32(b, kHdr + 0x14U, 0x20U);
        WriteU32(b, kHdr + 0x18U, 0xA0U);
        WriteU32(b, kHdr + 0x1CU, 0x20U);
        for (const std::size_t p : {kHdr + 0x20U, kHdr + 0xA0U})
        {
            WriteU32(b, p + 0x00U, (1U << 28U) | 6U);
            write_u64(b, p + 0x10U, (1ULL << 60U) | 4U);
            write_u64(b, p + 0x18U, 0x0EULL);
        }
        auto write_pkt = [&](const std::size_t obj, const std::uint16_t w, const std::uint16_t h,
                             const std::uint32_t payload) {
            const std::uint32_t qw = payload / 16U;
            WriteU32(b, obj + 0x04U, 1U << 16U);
            write_u64(b, obj + 0x08U, 0x50U);
            write_u64(b, obj + 0x18U, 0x51U);
            WriteU32(b, obj + 0x20U, w);
            WriteU32(b, obj + 0x24U, h);
            write_u64(b, obj + 0x28U, 0x52U);
            write_u64(b, obj + 0x38U, 0x53U);
            WriteU32(b, obj + 0x40U, qw);
            WriteU32(b, obj + 0x44U, 0x08000000U);
            WriteU32(b, obj + 0x50U, 0x30000000U | qw);
        };
        write_pkt(kPriObj, up_w, up_h, pri_bytes);
        write_pkt(kPalObj, 16U, 16U, pal_bytes);
        for (std::uint32_t i = 0U; i < 256U; ++i)
        {
            const auto& rgba = (i < 128U) ? lo_rgba : hi_rgba;
            b[kPalData + i * 4U + 0U] = static_cast<std::byte>(rgba[0]);
            b[kPalData + i * 4U + 1U] = static_cast<std::byte>(rgba[1]);
            b[kPalData + i * 4U + 2U] = static_cast<std::byte>(rgba[2]);
            b[kPalData + i * 4U + 3U] = static_cast<std::byte>(rgba[3]);
        }
        for (std::uint32_t i = 0U; i < pri_bytes; ++i)
            b[kPriData + i] = static_cast<std::byte>((split_half && i >= pri_bytes / 2U) ? 255U : 0U);
        return b;
    };
    auto build_solid_tdx = [&](const std::uint8_t r, const std::uint8_t g, const std::uint8_t b,
                               const std::uint8_t ps2_a = 0x80U) {
        return build_indexed8_tdx({r, g, b, ps2_a}, {r, g, b, ps2_a}, false);
    };

    auto build_skl = [](const std::string_view skel_file,
                        const std::initializer_list<std::pair<std::string_view, std::string_view>> parts) {
        std::string text = "BONENOSCALE\r\nSHAPE_PCBASE\r\n1HARD_DEF_V99-0\r\n";
        text.append(skel_file);
        text += "\r\n";
        for (const auto& [skm, tdx] : parts)
        {
            text.append(skm);
            text += "\r\n";
            text.append(tdx);
            text += "\r\n";
        }
        text += "\r\n_MAKE_BLA_NONE0\r\n";
        return Bytes(text);
    };

    const auto male_skl = build_skl("MALE.SKEL", {
        {"1BOOT_COM_B01-0", "_BOOT_COM_BLAC0"},
        {"1LEGS_PAN_L01-0", "_LEGS_PAN_BROW0"},
        {"1HAND1BAR_NONE0", "1HAND_BAR1----0"},
        {"1HAND2BAR_NONE0", "1HAND_BAR1----0"},
        {"1NECK_PLA_DEFA0", "1NECK_PLA1----0"},
        {"1EYE-_PLA_DEFA0", "1EYE-_PLA_DEFA0"},
        {"1BEAR_PLA_DEFA0", "_BEAR_BLA_NONE0"},
        {"1HEAD_PLA_DEFA0", "1HEAD_PLA1PC010"},
        {"1HAIR_A01_HAIR0", "1HAIR_A01_BLAC0"},
        {"1SHIR_CRE_U03-0", "_SHIR_CRE_BLAC0"},
    });
    const auto female_skl = build_skl("FEMALE.SKEL", {
        {"2BOOT_COM_B01-0", "_BOOT_COM_BLAC0"},
        {"2LEGS_PAN_L01-0", "_LEGS_PAN_BROW0"},
        {"2HAND1BAR_NONE0", "2HAND_BAR1----0"},
        {"2HAND2BAR_NONE0", "2HAND_BAR1----0"},
        {"2NECK_PLA_DEFA0", "2NECK_PLA1----0"},
        {"2EYE-_PLA_DEFA0", "2EYE-_PLA_DEFA0"},
        {"2HEAD_PLA_DEFA0", "2HEAD_PLA1PC010"},
        {"2HAIR_A01_HAIR0", "2HAIR_A01_BLAC0"},
        {"2SHIR_CRE_U03-0", "_SHIR_CRE_BLAC0"},
    });

    const auto skel_hog = MakeHog({
        HogMember{.name = "MALE.SKEL", .payload = build_skel21()},
        HogMember{.name = "FEMALE.SKEL", .payload = build_skel21()},
    });
    const auto morph_hog = MakeHog({
        HogMember{.name = "1HAND1BAR_NONE0.SKM", .payload = build_quad_skm(17U, -0.5F, 0.2F, 0.6F)},
        HogMember{.name = "1HAND2BAR_NONE0.SKM", .payload = build_quad_skm(18U, 0.5F, 0.2F, 0.6F)},
        HogMember{.name = "1NECK_PLA_DEFA0.SKM", .payload = build_quad_skm(9U, 0.0F, 1.5F, 1.8F)},
        HogMember{.name = "1EYE-_PLA_DEFA0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.0F, 2.1F)},
        HogMember{.name = "1BEAR_PLA_DEFA0.SKM", .payload = build_quad_skm(14U, 0.0F, 1.8F, 1.95F)},
        HogMember{.name = "1HEAD_PLA_DEFA0.SKM", .payload = build_quad_skm(14U, 0.0F, 1.8F, 2.3F)},
        HogMember{.name = "2HAND1BAR_NONE0.SKM", .payload = build_quad_skm(17U, -0.5F, 0.2F, 0.6F)},
        HogMember{.name = "2HAND2BAR_NONE0.SKM", .payload = build_quad_skm(18U, 0.5F, 0.2F, 0.6F)},
        HogMember{.name = "2NECK_PLA_DEFA0.SKM", .payload = build_quad_skm(9U, 0.0F, 1.5F, 1.8F)},
        HogMember{.name = "2EYE-_PLA_DEFA0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.0F, 2.1F)},
        HogMember{.name = "2HEAD_PLA_DEFA0.SKM", .payload = build_quad_skm(14U, 0.0F, 1.8F, 2.3F)},
    });
    const auto manskm_hog = MakeHog({
        HogMember{.name = "PC_JACKED.BON", .payload = build_bon(1.5F)},
        HogMember{.name = "1BOOT_COM_B01-0.SKM", .payload = build_quad_skm(12U, 0.0F, -2.9F, -2.2F)},
        HogMember{.name = "1LEGS_PAN_L01-0.SKM", .payload = build_quad_skm(1U, 0.0F, -2.2F, 0.0F)},
        HogMember{.name = "1HAIR_A01_HAIR0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.2F, 2.85F)},
        HogMember{.name = "1HAIR_A01_HAT-0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.05F, 2.25F)},
        HogMember{.name = "1HAIR_BLA_HAT-0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.0F, 2.1F)},
        HogMember{.name = "1HAT-_BLA_HAIR0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.3F, 2.4F)},
        HogMember{.name = "1HAT-_H01_HAT-0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.3F, 2.55F)},
        HogMember{.name = "1GLAS_BLA_NONE0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.0F, 2.05F)},
        HogMember{.name = "1GLAS_SUN_E01-0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.0F, 2.12F)},
        HogMember{.name = "1SHIR_CRE_U03-0.SKM", .payload = build_quad_skm(5U, 0.0F, 0.0F, 1.5F)},
        HogMember{.name = "1VEST_BLA_V99-0.SKM", .payload = build_quad_skm(5U, 0.0F, 0.2F, 1.2F)},
        HogMember{.name = "1VEST_TAC_V01-0.SKM", .payload = build_quad_skm(5U, 0.0F, 0.2F, 1.3F)},
        HogMember{.name = "2BOOT_COM_B01-0.SKM", .payload = build_quad_skm(12U, 0.0F, -2.9F, -2.2F)},
        HogMember{.name = "2LEGS_PAN_L01-0.SKM", .payload = build_quad_skm(1U, 0.0F, -2.2F, 0.0F)},
        HogMember{.name = "2HAIR_A01_HAIR0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.2F, 2.85F)},
        HogMember{.name = "2HAIR_A01_HAT-0.SKM", .payload = build_quad_skm(14U, 0.0F, 2.05F, 2.25F)},
        HogMember{.name = "2SHIR_CRE_U03-0.SKM", .payload = build_quad_skm(5U, 0.0F, 0.0F, 1.5F)},
    });

    const auto mantex_hog = MakeHog({
        HogMember{.name = "1HEAD_PLA1PC010.TDX", .payload = build_solid_tdx(200U, 160U, 130U)},
        HogMember{.name = "1HEAD_PLA1PC020.TDX", .payload = build_solid_tdx(190U, 150U, 120U)},
        HogMember{.name = "1HEAD_PLA2PC010.TDX", .payload = build_solid_tdx(120U, 80U, 50U)},
        HogMember{.name = "1HEAD_PLA2PC020.TDX", .payload = build_solid_tdx(110U, 70U, 40U)},
        HogMember{.name = "1NECK_PLA1----0.TDX", .payload = build_solid_tdx(201U, 161U, 131U)},
        HogMember{.name = "1NECK_PLA2----0.TDX", .payload = build_solid_tdx(121U, 81U, 51U)},
        HogMember{.name = "1HAND_BAR1----0.TDX", .payload = build_solid_tdx(202U, 162U, 132U)},
        HogMember{.name = "1HAND_BAR2----0.TDX", .payload = build_solid_tdx(122U, 82U, 52U)},
        HogMember{.name = "1HAIR_A01_BLAC0.TDX", .payload = build_solid_tdx(20U, 20U, 20U)},
        HogMember{.name = "1HAIR_A01_BROW0.TDX", .payload = build_solid_tdx(90U, 50U, 20U)},
        HogMember{.name = "1EYE-_PLA_DEFA0.TDX", .payload = build_solid_tdx(60U, 60U, 60U)},
        HogMember{.name = "_EYE-_PLA_BLUE0.TDX", .payload = build_solid_tdx(40U, 100U, 220U)},
        HogMember{.name = "_BEAR_BLA_NONE0.TDX", .payload = build_solid_tdx(0U, 0U, 0U, 0x00U)},
        HogMember{.name = "_BEAR_GOA_BLAC0.TDX", .payload = build_solid_tdx(30U, 25U, 20U)},
        HogMember{.name = "_MAKE_BLA_NONE0.TDX", .payload = build_solid_tdx(0U, 0U, 0U, 0x00U)},
        HogMember{.name = "_MAKE_CRA_SCAR0.TDX",
                  .payload = build_indexed8_tdx({0U, 0U, 0U, 0x00U}, {240U, 20U, 20U, 0x80U}, true)},
        HogMember{.name = "_HAT-_H01_BLAC0.TDX", .payload = build_solid_tdx(45U, 45U, 45U)},
        HogMember{.name = "_GLAS_SUN_BLAC0.TDX", .payload = build_solid_tdx(15U, 15U, 15U)},
        HogMember{.name = "_SHIR_CRE_BLAC0.TDX", .payload = build_solid_tdx(35U, 35U, 35U)},
        HogMember{.name = "_VEST_TAC_BLAC0.TDX", .payload = build_solid_tdx(55U, 65U, 55U)},
        HogMember{.name = "_LEGS_PAN_BROW0.TDX", .payload = build_solid_tdx(85U, 70U, 50U)},
        HogMember{.name = "_BOOT_COM_BLAC0.TDX", .payload = build_solid_tdx(25U, 25U, 25U)},
        HogMember{.name = "2HEAD_PLA1PC010.TDX", .payload = build_solid_tdx(205U, 165U, 135U)},
        HogMember{.name = "2NECK_PLA1----0.TDX", .payload = build_solid_tdx(205U, 165U, 135U)},
        HogMember{.name = "2HAND_BAR1----0.TDX", .payload = build_solid_tdx(205U, 165U, 135U)},
        HogMember{.name = "2HAIR_A01_BLAC0.TDX", .payload = build_solid_tdx(22U, 22U, 22U)},
        HogMember{.name = "2EYE-_PLA_DEFA0.TDX", .payload = build_solid_tdx(62U, 62U, 62U)},
        HogMember{.name = "2MAKE_EYE_BLAC0.TDX", .payload = build_solid_tdx(10U, 10U, 10U)},
    });

    const std::string_view mansort =
        "0BODY.xxxx1xxx 1 0.523599 -2.35 10.15 0.39 0.0 0.0 3.14\r\n"
        "2HEAD.xxxx3xxx 3 0.523599 -0.99 3.78 2.32 0.0 0.0 -3.04\r\n"
        "1SHIR.xxxx3xxx 3 0.523599 -1.63 6.31 1.49 0.0 0.0 -2.91\r\n"
        "0LEGS.xxxx2xxx 2 0.523599 -2.00 7.88 -1.10 0.0 0.0 -3.04\r\n";
    const std::string_view manlight =
        "LIGHT : synth\r\n{\r\n"
        "  Key01, -1, false, DIRECT, 1 0 0 0 1 0 +0.6352 +0.6287 +0.4487 5 5 4, 1.0 0.98 0.88, 1.0\r\n"
        "}\r\n";

    std::filesystem::create_directories(root / "GAMEDATA" / "FRONTEND", fs_err);
    const bool wrote =
        WriteBytes(root / "GAMEDATA" / "FRONTEND" / "MALE.SKL", male_skl) &&
        WriteBytes(root / "GAMEDATA" / "FRONTEND" / "FEMALE.SKL", female_skl) &&
        WriteBytes(root / "GAMEDATA" / "FRONTEND" / "SKEL.HOG", skel_hog) &&
        WriteBytes(root / "GAMEDATA" / "FRONTEND" / "MORPH.HOG", morph_hog) &&
        WriteBytes(root / "GAMEDATA" / "FRONTEND" / "MANSKM.HOG", manskm_hog) &&
        WriteBytes(root / "GAMEDATA" / "FRONTEND" / "MANTEX.HOG", mantex_hog) &&
        WriteText(root / "GAMEDATA" / "FRONTEND" / "MANSORT2.TXT", mansort) &&
        WriteText(root / "GAMEDATA" / "FRONTEND" / "MANLIGHT.TXT", manlight);
    Check(wrote, "synthetic FRONTEND customization fixture is written");

    auto svc = GameDataService::Open({.root = root});
    Check(svc.has_value(), "agent customization fixture service opens");
    if (svc)
    {
        const auto cat = svc->DiscoverAgentCustomizationCatalog();
        Check(cat.has_value() && cat->available,
            "DiscoverAgentCustomizationCatalog discovers synthetic FRONTEND fixture");
        if (cat && cat->available)
        {
            const AgentGenderCatalog& male = cat->genders[0U];
            const AgentGenderCatalog& female = cat->genders[1U];
            Check(cat->body_shape_bon_stems.size() == 2U &&
                      cat->body_shape_bon_stems[0U].empty() &&
                      cat->body_shape_bon_stems[1U] == "PC_JACKED",
                "DiscoverAgentCustomizationCatalog discovers PC_JACKED.BON physique scale");
            Check(male.face_tdx_by_tone[0U].size() == 2U &&
                      male.face_tdx_by_tone[1U].size() == 2U &&
                      male.neck_tdx_by_tone[0U] == "1NECK_PLA1----0" &&
                      male.neck_tdx_by_tone[1U] == "1NECK_PLA2----0" &&
                      male.hand_tdx_by_tone[0U] == "1HAND_BAR1----0" &&
                      male.hand_tdx_by_tone[1U] == "1HAND_BAR2----0",
                "DiscoverAgentCustomizationCatalog indexes faces, necks, and hands by skin tone");
            Check(male.hair_styles.size() == 2U &&
                      male.hair_styles[0U].hair_skm == "1HAIR_A01_HAIR0" &&
                      male.hair_styles[0U].hat_hair_skm == "1HAIR_A01_HAT-0" &&
                      male.hair_styles[0U].color_tdx_stems.size() == 2U &&
                      male.hair_styles[1U].style_code == "NONE",
                "DiscoverAgentCustomizationCatalog pairs _HAIR0/_HAT-0 hair meshes, colors, and NONE");
            Check(male.eye_tdx_stems.size() == 2U && male.beard_tdx_stems.size() == 2U &&
                      male.makeup_tdx_stems.size() == 2U && male.hats.size() == 2U &&
                      male.eyewear.size() == 2U && male.vests.size() == 2U,
                "DiscoverAgentCustomizationCatalog skips BLA placeholders and indexes gear slots");
            Check(female.base_skl_stem == "FEMALE" && female.beard_tdx_stems.empty() &&
                      female.makeup_tdx_stems.size() == 3U,
                "DiscoverAgentCustomizationCatalog includes 2MAKE_* for Female and omits beards");
            Check(cat->camera_presets[0U].valid && cat->camera_presets[1U].valid &&
                      cat->camera_presets[2U].valid && cat->camera_presets[3U].valid &&
                      cat->studio_lighting.from_disc,
                "DiscoverAgentCustomizationCatalog parses MANSORT2.TXT and MANLIGHT.TXT");

            auto range_max_z = [](const LoadedSkinnedActorBundle& bundle,
                                  const std::size_t range_idx) -> float {
                float best = -1e9F;
                const auto& r = bundle.part_ranges[range_idx];
                for (std::size_t k = 0U; k < r.index_count; ++k)
                {
                    const std::uint32_t vi = bundle.model.mesh.triangle_indices[r.first_index + k];
                    best = std::max(best, bundle.model.mesh.positions[vi].z);
                }
                return best;
            };
            auto tex_first_rgb = [](const LoadedSkinnedActorBundle& bundle,
                                    const std::size_t range_idx) -> std::array<std::uint8_t, 3> {
                const auto& tex = bundle.part_textures[bundle.part_ranges[range_idx].texture_index];
                return {tex.rgba8_pixels[0U], tex.rgba8_pixels[1U], tex.rgba8_pixels[2U]};
            };

            // Baseline Male: tone 0, face 0, standard build, no hat, no makeup.
            AgentAppearanceSpec base_spec{};
            base_spec.skin_tone = 0U;
            base_spec.face_index = 0U;
            const auto base_actor = svc->LoadCustomAgentBundle(
                "MINSK", base_spec, ActorClipSource::CreationPreview, &*cat);
            Check(base_actor.has_value() && base_actor->decoded_part_count == 10U &&
                      base_actor->has_skeleton,
                "LoadCustomAgentBundle assembles baseline Male custom agent");
            if (base_actor && base_actor->decoded_part_count == 10U)
            {
                // Parts order in MALE.SKL: 0=BOOT, 1=LEGS, 2=HAND1, 3=HAND2, 4=NECK,
                // 5=EYE-, 6=BEAR, 7=HEAD, 8=HAIR, 9=SHIR.
                Check(tex_first_rgb(*base_actor, 2U) == std::array<std::uint8_t, 3>{202U, 162U, 132U} &&
                          tex_first_rgb(*base_actor, 4U) == std::array<std::uint8_t, 3>{201U, 161U, 131U} &&
                          tex_first_rgb(*base_actor, 7U) == std::array<std::uint8_t, 3>{200U, 160U, 130U},
                    "baseline Male agent binds Tone-1 textures to HAND, NECK, and HEAD");
                Check(std::fabs(range_max_z(*base_actor, 8U) - 2.85F) < 0.05F,
                    "baseline Male without hat uses standalone _HAIR0 mesh");
                Check(std::fabs(base_actor->model.skeleton->joints[1U].local_bind_transform.row_major[11U] -
                                0.12F) < 1e-4F,
                    "baseline Standard build leaves skeleton bind translations unscaled");
            }

            // Customized Male: Muscular (PC_JACKED), tone 1, face 1, brown hair, hat, eyewear,
            // vest, and split alpha makeup scar.
            AgentAppearanceSpec custom_spec{};
            custom_spec.gender = AgentGender::Male;
            custom_spec.body_shape = AgentBodyShape::Muscular;
            custom_spec.skin_tone = 1U;
            custom_spec.face_index = 1U;
            custom_spec.hair_style = 0U;
            custom_spec.hair_color = 1U;
            custom_spec.eye_color = 1U;
            custom_spec.beard_index = 1U;
            custom_spec.makeup_index = 1U;
            custom_spec.hat_index = 1U;
            custom_spec.eyewear_index = 1U;
            custom_spec.vest_index = 1U;
            const auto custom_actor = svc->LoadCustomAgentBundle(
                "MINSK", custom_spec, ActorClipSource::CreationPreview, &*cat);
            Check(custom_actor.has_value() && custom_actor->decoded_part_count == 13U &&
                      custom_actor->has_skeleton,
                "LoadCustomAgentBundle appends vest, hat, and eyewear parts");
            if (custom_actor && custom_actor->decoded_part_count == 13U)
            {
                Check(std::fabs(custom_actor->model.skeleton->joints[1U].local_bind_transform.row_major[11U] -
                                0.18F) < 1e-3F,
                    "Muscular physique applies PC_JACKED.BON scale table to skeleton");
                Check(tex_first_rgb(*custom_actor, 2U) == std::array<std::uint8_t, 3>{122U, 82U, 52U} &&
                          tex_first_rgb(*custom_actor, 3U) == std::array<std::uint8_t, 3>{122U, 82U, 52U} &&
                          tex_first_rgb(*custom_actor, 4U) == std::array<std::uint8_t, 3>{121U, 81U, 51U},
                    "skin tone selection propagates to both HANDs and NECK textures");
                Check(std::fabs(range_max_z(*custom_actor, 8U) - 2.25F) < 0.05F,
                    "equipping a hat switches hair mesh from _HAIR0 to hat-fitted _HAT-0");
                Check(custom_actor->creation_hair_slot.has_value() &&
                          tex_first_rgb(*custom_actor, 8U) == std::array<std::uint8_t, 3>{90U, 50U, 20U},
                    "hair color override selects alternate hair texture and preserves hair slot");

                // Verify split-alpha makeup scar composited onto Tone-2 face (110, 70, 40).
                const auto& head_tex =
                    custom_actor->part_textures[custom_actor->part_ranges[7U].texture_index];
                std::size_t skin_pixels = 0U;
                std::size_t scar_pixels = 0U;
                for (std::size_t p = 0U; p + 3U < head_tex.rgba8_pixels.size(); p += 4U)
                {
                    const auto r = head_tex.rgba8_pixels[p + 0U];
                    const auto g = head_tex.rgba8_pixels[p + 1U];
                    const auto b = head_tex.rgba8_pixels[p + 2U];
                    if (r == 110U && g == 70U && b == 40U)
                        ++skin_pixels;
                    else if (r == 240U && g == 20U && b == 20U)
                        ++scar_pixels;
                }
                Check(skin_pixels == 512U && scar_pixels == 512U,
                    "makeup TDX alpha-composites opaque scar onto Tone-2 HEAD while preserving transparent skin");
            }

            // Bald Male omits hair mesh cleanly.
            AgentAppearanceSpec bald_spec = base_spec;
            bald_spec.hair_style = 1U;
            const auto bald_actor = svc->LoadCustomAgentBundle(
                "MINSK", bald_spec, ActorClipSource::CreationPreview, &*cat);
            Check(bald_actor.has_value() && bald_actor->decoded_part_count == 9U &&
                      !bald_actor->creation_hair_slot.has_value(),
                "LoadCustomAgentBundle omits hair mesh cleanly when NONE hair style is chosen");

            // Female custom agent loads FEMALE.SKL + FEMALE.SKEL cleanly.
            AgentAppearanceSpec female_spec{};
            female_spec.gender = AgentGender::Female;
            female_spec.face_index = 0U;
            const auto female_actor = svc->LoadCustomAgentBundle(
                "MINSK", female_spec, ActorClipSource::CreationPreview, &*cat);
            Check(female_actor.has_value() && female_actor->decoded_part_count == 9U,
                "LoadCustomAgentBundle assembles Female custom agent from FEMALE.SKL");
        }
    }

    std::filesystem::remove_all(root, fs_err);
}

void RunBriefingWeaponsDbAndNamedCueTests(const std::int64_t nonce)
{
    using namespace omega::content;

    auto make_strings_dat =
        [](const std::initializer_list<std::pair<std::string_view, std::string_view>> entries) {
            std::vector<std::byte> out;
            AppendU32(out, static_cast<std::uint32_t>(entries.size()));
            for (const auto& [key, val] : entries)
            {
                const std::size_t key_start = out.size();
                out.resize(key_start + 16U, std::byte{0});
                WriteText(out, key_start, key);
                const auto span = static_cast<std::uint32_t>(val.size() + 1U);
                AppendU32(out, span);
                AppendText(out, val);
                out.push_back(std::byte{0});
                while ((out.size() % 4U) != 0U)
                    out.push_back(std::byte{0});
            }
            return out;
        };

    struct SynthWdbSpec
    {
        std::string_view model_skl;
        std::string_view fire_cue;
        std::string_view reload_cue;
        std::uint32_t category = 2U;
        std::uint32_t damage = 40U;
        std::uint32_t effective_range = 120U;
        std::uint32_t max_range = 200U;
        float fire_rate_param = 1.0F;
        float reload_seconds = 3.0F;
        std::uint32_t magazine_capacity = 30U;
        std::uint32_t reserve_magazines = 3U;
        std::string_view name_key;
    };

    auto make_wdb = [](const std::vector<SynthWdbSpec>& recs, const std::uint32_t version = 4U) {
        std::vector<std::byte> out(16U + recs.size() * 320U, std::byte{0});
        WriteU32(out, 0U, version);
        WriteU32(out, 4U, static_cast<std::uint32_t>(recs.size()));
        WriteU32(out, 8U, 0U);
        WriteU32(out, 12U, 0U);
        for (std::size_t i = 0U; i < recs.size(); ++i)
        {
            const std::size_t base = 16U + i * 320U;
            WriteText(out, base + 0U, recs[i].model_skl);
            WriteText(out, base + 16U, recs[i].fire_cue);
            WriteText(out, base + 32U, recs[i].reload_cue);
            WriteU32(out, base + 48U, recs[i].category);
            WriteU32(out, base + 52U, recs[i].damage);
            WriteU32(out, base + 56U, recs[i].effective_range);
            WriteU32(out, base + 60U, recs[i].max_range);
            WriteF32(out, base + 80U, recs[i].fire_rate_param);
            WriteF32(out, base + 84U, recs[i].reload_seconds);
            WriteU32(out, base + 112U, recs[i].magazine_capacity);
            WriteU32(out, base + 116U, recs[i].reserve_magazines);
            WriteText(out, base + 128U, recs[i].name_key);
        }
        return out;
    };

    // 1. Pure ParseWeaponsDatabase unit checks & rejections.
    const std::vector<SynthWdbSpec> wdb_specs{
        {"s_carbine.skl", "G_SYNTH_RIFLE", "G_SYNTH_RELOAD", 2U, 45U, 150U, 220U, 1.0F, 2.5F, 30U, 3U, "Synth_Carbine"},
        {"s_pistol.skl", "G_SYNTH_PISTOL", "G_HGUN_RELOAD", 3U, 25U, 70U, 130U, 0.0F, 3.5F, 12U, 10U, "Synth_Sidearm"},
        {"s_smg.skl", "G_SYNTH_SMG", "G_HGUN_RELOAD", 5U, 20U, 100U, 150U, 0.2F, 3.0F, 32U, 5U, "Synth_SMG"},
        {"s_sniper.skl", "G_SYNTH_SNIPER", "G_SYNTH_RELOAD", 2U, 120U, 170U, 250U, 2.0F, 4.0F, 8U, 3U, "Synth_Marksman"},
        {"s_gadget.skl", "G_SYNTH_TOSS", "G_SYNTH_BOUNCE", 8U, 32U, 80U, 120U, 0.1F, 5.0F, 1U, 5U, "Synth_Device"},
    };
    const auto wdb_bytes = make_wdb(wdb_specs);
    const auto parsed_wdb = ParseWeaponsDatabase(wdb_bytes);
    Check(parsed_wdb.has_value() && parsed_wdb->size() == 5U,
        "ParseWeaponsDatabase decodes valid 320-byte WEAPONS.WDB records");
    if (parsed_wdb && parsed_wdb->size() == 5U)
    {
        Check((*parsed_wdb)[0].record_index == 0U &&
                  (*parsed_wdb)[0].model_skl == "s_carbine.skl" &&
                  (*parsed_wdb)[0].fire_sound_cue == "G_SYNTH_RIFLE" &&
                  (*parsed_wdb)[0].reload_sound_cue == "G_SYNTH_RELOAD" &&
                  (*parsed_wdb)[0].display_name == "Synth Carbine" &&
                  (*parsed_wdb)[0].damage == 45U && (*parsed_wdb)[0].magazine_capacity == 30U &&
                  (*parsed_wdb)[0].archetype == WeaponMeshArchetype::Carbine &&
                  !(*parsed_wdb)[0].is_sidearm,
            "ParseWeaponsDatabase decodes carbine fields and formats underscore display name");
        Check((*parsed_wdb)[1].is_sidearm &&
                  (*parsed_wdb)[1].archetype == WeaponMeshArchetype::Sidearm &&
                  (*parsed_wdb)[2].archetype == WeaponMeshArchetype::Smg &&
                  (*parsed_wdb)[3].archetype == WeaponMeshArchetype::Marksman &&
                  (*parsed_wdb)[4].archetype == WeaponMeshArchetype::Gadget,
            "ParseWeaponsDatabase classifies Sidearm, Smg, Marksman, and Gadget archetypes");
    }

    const auto empty_wdb = make_wdb({});
    Check(ParseWeaponsDatabase(empty_wdb).has_value() && ParseWeaponsDatabase(empty_wdb)->empty(),
        "ParseWeaponsDatabase accepts valid empty 16-byte WDB header");

    const std::vector<std::byte> short_header(12U, std::byte{0});
    Check(!ParseWeaponsDatabase(short_header).has_value() &&
              ParseWeaponsDatabase(short_header).error().code == omega::asset::DecodeErrorCode::Truncated,
        "ParseWeaponsDatabase rejects truncated header");

    const auto bad_ver_wdb = make_wdb({wdb_specs[0]}, 3U);
    Check(!ParseWeaponsDatabase(bad_ver_wdb).has_value() &&
              ParseWeaponsDatabase(bad_ver_wdb).error().code ==
                  omega::asset::DecodeErrorCode::UnsupportedVariant,
        "ParseWeaponsDatabase rejects unsupported WDB version");

    std::vector<std::byte> oversized_count_wdb(16U, std::byte{0});
    WriteU32(oversized_count_wdb, 0U, 4U);
    WriteU32(oversized_count_wdb, 4U, 1025U);
    Check(!ParseWeaponsDatabase(oversized_count_wdb).has_value() &&
              ParseWeaponsDatabase(oversized_count_wdb).error().code ==
                  omega::asset::DecodeErrorCode::LimitExceeded,
        "ParseWeaponsDatabase rejects count exceeding 1024 ceiling");

    std::vector<std::byte> truncated_payload = wdb_bytes;
    truncated_payload.pop_back();
    Check(!ParseWeaponsDatabase(truncated_payload).has_value() &&
              ParseWeaponsDatabase(truncated_payload).error().code ==
                  omega::asset::DecodeErrorCode::Truncated,
        "ParseWeaponsDatabase rejects truncated record payload");

    std::vector<std::byte> trailing_payload = wdb_bytes;
    trailing_payload.push_back(std::byte{0});
    Check(!ParseWeaponsDatabase(trailing_payload).has_value() &&
              ParseWeaponsDatabase(trailing_payload).error().code ==
                  omega::asset::DecodeErrorCode::Malformed,
        "ParseWeaponsDatabase rejects trailing bytes after counted records");

    std::vector<std::byte> nan_float_wdb = make_wdb({wdb_specs[0]});
    WriteU32(nan_float_wdb, 16U + 80U, 0x7FC00000U);
    Check(!ParseWeaponsDatabase(nan_float_wdb).has_value() &&
              ParseWeaponsDatabase(nan_float_wdb).error().code ==
                  omega::asset::DecodeErrorCode::Malformed,
        "ParseWeaponsDatabase rejects non-finite float fields");

    // 2. Service-level LoadLevelBriefingMetadata, LoadWeaponsDatabase, LoadLevelNamedSoundBankCue.
    const auto root = std::filesystem::temp_directory_path() /
        ("openomega-briefing-wdb-cue-" + std::to_string(nonce));
    std::error_code fs_err;
    std::filesystem::remove_all(root, fs_err);
    Check(MakeValidTree(root), "briefing/WDB/cue synthetic root is created");

    // Absent WEAPONS.WDB and absent level STRINGS.DAT return cleanly without error.
    {
        auto empty_svc = GameDataService::Open({.root = root});
        Check(empty_svc.has_value(), "absent WDB/briefing service opens");
        if (empty_svc)
        {
            const auto absent_wdb = empty_svc->LoadWeaponsDatabase();
            Check(absent_wdb.has_value() && absent_wdb->empty(),
                "LoadWeaponsDatabase returns empty vector cleanly when WEAPONS.WDB is absent");
            const auto absent_brief = empty_svc->LoadLevelBriefingMetadata("ABSENTLVL");
            Check(absent_brief.has_value() && !absent_brief->from_strings_dat &&
                      absent_brief->level_code == "ABSENTLVL" &&
                      absent_brief->briefing_text.empty(),
                "LoadLevelBriefingMetadata returns from_strings_dat == false cleanly when absent");
        }
    }

    // Build synthetic SBlk v3 sound banks for LoadLevelNamedSoundBankCue.
    auto make_adpcm_blocks = [](const std::size_t count, const std::uint8_t nibble_pair) {
        std::vector<std::byte> out;
        out.reserve(count * 16U);
        for (std::size_t i = 0U; i < count; ++i)
        {
            out.push_back(static_cast<std::byte>(0x13U));
            out.push_back(static_cast<std::byte>(i + 1U == count ? 0x01U : 0x00U));
            for (std::size_t k = 2U; k < 16U; ++k)
                out.push_back(static_cast<std::byte>(nibble_pair));
        }
        return out;
    };
    struct NamedCueFixture
    {
        std::string_view name;
        std::vector<std::byte> adpcm;
    };
    auto make_sblk_bnk = [](const std::vector<NamedCueFixture>& cues) {
        std::vector<std::byte> payload;
        std::vector<std::uint32_t> adpcm_offs;
        for (const auto& cue : cues)
        {
            adpcm_offs.push_back(static_cast<std::uint32_t>(payload.size()));
            payload.insert(payload.end(), cue.adpcm.begin(), cue.adpcm.end());
        }
        std::vector<std::byte> sblk(0x40U, std::byte{0});
        WriteText(sblk, 0U, "SBlk");
        WriteU32(sblk, 4U, 3U);
        WriteU32(sblk, 8U, 0x40U);
        WriteU16(sblk, 0x16U, static_cast<std::uint16_t>(cues.size()));
        const auto sound_table_off = static_cast<std::uint32_t>(sblk.size());
        sblk.resize(sblk.size() + cues.size() * 12U, std::byte{0});
        const auto grain_table_off = static_cast<std::uint32_t>(sblk.size());
        std::vector<std::byte> grain_bytes;
        std::vector<std::byte> tone_bytes;
        for (std::size_t i = 0U; i < cues.size(); ++i)
        {
            const std::size_t snd_pos = sound_table_off + i * 12U;
            const auto g_off = static_cast<std::uint32_t>(grain_bytes.size());
            const auto t_rel = static_cast<std::uint32_t>(tone_bytes.size());
            const std::size_t tbase = tone_bytes.size();
            tone_bytes.resize(tbase + 24U, std::byte{0});
            WriteU32(tone_bytes, tbase + 16U, adpcm_offs[i]);
            AppendU32(grain_bytes, (1U << 24U) | (t_rel & 0x00FFFFFFU));
            AppendU32(grain_bytes, 0U);
            WriteU32(sblk, snd_pos + 4U, 1U);
            WriteU32(sblk, snd_pos + 8U, g_off);
        }
        sblk.insert(sblk.end(), grain_bytes.begin(), grain_bytes.end());
        const auto samp_table_off = static_cast<std::uint32_t>(sblk.size());
        sblk.insert(sblk.end(), tone_bytes.begin(), tone_bytes.end());
        const auto name_tbl_off = static_cast<std::uint32_t>(sblk.size());
        AppendU32(sblk, 0U);
        AppendU32(sblk, 0U);
        AppendU32(sblk, 16U);
        AppendU32(sblk, 0U);
        for (std::size_t i = 0U; i < cues.size(); ++i)
        {
            const std::size_t rec = sblk.size();
            sblk.resize(rec + 20U, std::byte{0});
            WriteText(sblk, rec, cues[i].name.substr(0U, 16U));
            WriteU32(sblk, rec + 16U, static_cast<std::uint32_t>(i));
        }
        const auto name_tbl_end = static_cast<std::uint32_t>(sblk.size());
        WriteU32(sblk, 0x1CU, sound_table_off);
        WriteU32(sblk, 0x20U, grain_table_off);
        WriteU32(sblk, 0x34U, samp_table_off);
        WriteU32(sblk, 0x38U, name_tbl_off);
        WriteU32(sblk, 0x3CU, name_tbl_end);

        std::vector<std::byte> out;
        const auto table_bytes = static_cast<std::uint32_t>(sblk.size());
        const auto payload_bytes = static_cast<std::uint32_t>(payload.size());
        AppendU32(out, 3U);
        AppendU32(out, 2U);
        AppendU32(out, 24U);
        AppendU32(out, table_bytes);
        AppendU32(out, 24U + table_bytes);
        AppendU32(out, payload_bytes);
        out.insert(out.end(), sblk.begin(), sblk.end());
        out.insert(out.end(), payload.begin(), payload.end());
        return out;
    };

    const std::string raw_briefing =
        std::string("Briefing") + static_cast<char>(0x97) + "Field team" +
        static_cast<char>(0x92) + "s objective.\r\nHold position.";
    const auto level_strings = make_strings_dat({
        {"level_name", "Synthetic Station Alpha"},
        {"level_techname1", "Northern Sector:"},
        {"level_techname2", "Station Alpha"},
        {"level_briefing", raw_briefing},
    });
    const auto common_strings = make_strings_dat({
        {"Synth_Carbine", "MK-IV Carbine"},
    });
    const auto weps_bnk = make_sblk_bnk({
        {.name = "G_SYNTH_RIFLE", .adpcm = make_adpcm_blocks(7U, 0x5CU)},
        {.name = "G_SYNTH_PISTOL", .adpcm = make_adpcm_blocks(9U, 0x4AU)},
        {.name = "G_SYNTH_RELOAD", .adpcm = make_adpcm_blocks(13U, 0x3BU)},
    });
    const auto vox_bnk = make_sblk_bnk({
        {.name = "V_SYNTH_VOICE", .adpcm = make_adpcm_blocks(11U, 0x66U)},
        {.name = "G_SYNTH_SHADOW", .adpcm = make_adpcm_blocks(8U, 0x55U)},
    });

    std::filesystem::create_directories(root / "GAMEDATA" / "TESTLVL", fs_err);
    std::filesystem::create_directories(root / "GAMEDATA" / "COMMON", fs_err);
    const bool wrote =
        WriteBytes(root / "GAMEDATA" / "TESTLVL" / "STRINGS.DAT", level_strings) &&
        WriteBytes(root / "GAMEDATA" / "TESTLVL" / "WEPS.BNK", weps_bnk) &&
        WriteBytes(root / "GAMEDATA" / "TESTLVL" / "VOX.BNK", vox_bnk) &&
        WriteBytes(root / "GAMEDATA" / "COMMON" / "WEAPONS.WDB", wdb_bytes) &&
        WriteBytes(root / "GAMEDATA" / "COMMON" / "STRINGS.DAT", common_strings);
    Check(wrote, "briefing, WDB, and SBlk v3 WEPS.BNK fixtures are written");

    auto svc = GameDataService::Open({.root = root});
    Check(svc.has_value(), "populated briefing/WDB/cue service opens");
    if (svc)
    {
        const auto brief = svc->LoadLevelBriefingMetadata("testlvl");
        Check(brief.has_value() && brief->from_strings_dat &&
                  brief->level_code == "TESTLVL" &&
                  brief->level_name == "Synthetic Station Alpha" &&
                  brief->location_line == "Northern Sector:" &&
                  brief->sublocation_line == "Station Alpha" &&
                  brief->briefing_text == "Briefing-Field team's objective.\nHold position.",
            "LoadLevelBriefingMetadata decodes level STRINGS.DAT and sanitizes CP1252 bytes");

        CheckError(svc->LoadLevelBriefingMetadata("bad/level"),
            GameDataErrorCode::InvalidLevelCode,
            "LoadLevelBriefingMetadata rejects invalid level codes");

        const auto loaded_wdb = svc->LoadWeaponsDatabase();
        Check(loaded_wdb.has_value() && loaded_wdb->size() == 5U &&
                  (*loaded_wdb)[0].display_name == "MK-IV Carbine" &&
                  (*loaded_wdb)[1].display_name == "Synth Sidearm",
            "LoadWeaponsDatabase enriches display_name from COMMON/STRINGS.DAT with clean fallback");

        const auto pistol_cue = svc->LoadLevelNamedSoundBankCue("TESTLVL", "g_synth_pistol");
        Check(pistol_cue.has_value() && pistol_cue->has_value() &&
                  (*pistol_cue)->samples.size() == 9U * 28U,
            "LoadLevelNamedSoundBankCue decodes exact case-insensitive weapon fire cue from WEPS.BNK");

        const auto reload_cue = svc->LoadLevelNamedSoundBankCue("TESTLVL", "G_SYNTH_RELOAD");
        Check(reload_cue.has_value() && reload_cue->has_value() &&
                  (*reload_cue)->samples.size() == 13U * 28U,
            "LoadLevelNamedSoundBankCue decodes exact reload cue from WEPS.BNK");

        const auto vox_excluded = svc->LoadLevelNamedSoundBankCue("TESTLVL", "G_SYNTH_SHADOW");
        Check(vox_excluded.has_value() && !vox_excluded->has_value(),
            "LoadLevelNamedSoundBankCue excludes VOX.BNK for non-vocal cue names");

        const auto vox_allowed = svc->LoadLevelNamedSoundBankCue("TESTLVL", "V_SYNTH_VOICE");
        Check(vox_allowed.has_value() && vox_allowed->has_value() &&
                  (*vox_allowed)->samples.size() == 11U * 28U,
            "LoadLevelNamedSoundBankCue allows VOX.BNK lookup for V_* vocal cues");

        const auto missing_cue = svc->LoadLevelNamedSoundBankCue("TESTLVL", "G_UNKNOWN_CUE");
        const auto empty_cue = svc->LoadLevelNamedSoundBankCue("TESTLVL", "");
        Check(missing_cue.has_value() && !missing_cue->has_value() &&
                  empty_cue.has_value() && !empty_cue->has_value(),
            "LoadLevelNamedSoundBankCue returns std::nullopt cleanly on unmatched or empty cue");
    }

    std::filesystem::remove_all(root, fs_err);
}
} // namespace

int GameDataServiceFailureCount()
{
    static_assert(std::is_move_constructible_v<omega::asset::OpeningMovieSource>);
    static_assert(!std::is_move_assignable_v<omega::asset::OpeningMovieSource>);
    static_assert(!std::is_copy_constructible_v<omega::asset::OpeningMovieSource>);
    static_assert(!std::is_copy_assignable_v<omega::asset::OpeningMovieSource>);
    static_assert(omega::asset::kOpeningMovieMaximumSourceBytes ==
                  512ULL * 1024ULL * 1024ULL);
    static_assert(sizeof(omega::runtime::ContentStartupStage) == 1U);
    static_assert(sizeof(omega::runtime::ContentStartupStateErrorCode) == 1U);
    static_assert(sizeof(omega::runtime::ContentStartupDiagnosticErrorCode) == 1U);
    static_assert(static_cast<std::uint8_t>(
                      omega::runtime::ContentStartupStage::NoContent) == 0U);
    static_assert(static_cast<std::uint8_t>(
                      omega::runtime::ContentStartupStage::DataMounted) == 1U);
    static_assert(static_cast<std::uint8_t>(
                      omega::runtime::ContentStartupStage::LevelContent) == 2U);
    static_assert(static_cast<std::uint8_t>(
                      omega::runtime::ContentStartupStateErrorCode::InconsistentOwnership) ==
                  0U);
    static_assert(static_cast<std::uint8_t>(
                      omega::runtime::ContentStartupDiagnosticErrorCode::
                          InconsistentRepresentation) == 0U);
    static_assert(noexcept(omega::runtime::ClassifyContentStartupState(
        std::declval<const omega::runtime::ContentStartupState&>())));
    static_assert(noexcept(omega::runtime::DescribeContentStartupError(
        std::declval<const omega::runtime::ContentStartupError&>())));

    RunContentStartupDiagnosticShapeTests();

    const omega::runtime::ContentStartupState empty_startup_state;
    const auto empty_startup_stage =
        omega::runtime::ClassifyContentStartupState(empty_startup_state);
    Check(empty_startup_stage &&
              *empty_startup_stage == omega::runtime::ContentStartupStage::NoContent,
        "an empty startup ownership state classifies as NoContent");

    omega::runtime::ContentStartupState manifest_only_state;
    manifest_only_state.level_manifest.emplace();
    const auto manifest_only_stage =
        omega::runtime::ClassifyContentStartupState(manifest_only_state);
    Check(!manifest_only_stage &&
              manifest_only_stage.error() ==
                  omega::runtime::ContentStartupStateErrorCode::InconsistentOwnership,
        "a manifest-only startup ownership state is rejected");

    omega::runtime::ContentStartupState debug_only_state;
    debug_only_state.debug_image.emplace();
    const auto debug_only_stage =
        omega::runtime::ClassifyContentStartupState(debug_only_state);
    Check(!debug_only_stage &&
              debug_only_stage.error() ==
                  omega::runtime::ContentStartupStateErrorCode::InconsistentOwnership,
        "a debug-image-only startup ownership state is rejected");

    Check(omega::asset::DecodeLimits{}.maximum_input_bytes == 64ULL * 1024ULL * 1024ULL,
        "standalone decoders retain their narrower default input budget");
    Check(omega::content::GameDataServiceConfig{}.decode_limits.maximum_input_bytes ==
              72ULL * 1024ULL * 1024ULL,
        "the service default shared input budget covers confirmed whole-level composition");
    Check(MakeEmptyHog().size() == 32U,
        "empty texture-container fixtures retain a bounded canonical HOG header");

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = std::filesystem::temp_directory_path() /
        ("openomega-game-data-tests-" + std::to_string(nonce));
    const auto private_missing_root = root.parent_path() /
        ("PrivateUser-SecretVault-missing-game-data-" + std::to_string(nonce));
    std::error_code missing_root_error;
    std::filesystem::remove_all(private_missing_root, missing_root_error);
    auto missing_root_service =
        omega::content::GameDataService::Open({.root = private_missing_root});
    Check(!missing_root_service &&
              missing_root_service.error().code ==
                  omega::content::GameDataErrorCode::MountFailed &&
              missing_root_service.error().message == "unable to mount game-data root" &&
              missing_root_service.error().message.find("PrivateUser") == std::string::npos &&
              missing_root_service.error().message.find(private_missing_root.string()) ==
                  std::string::npos,
        "missing private-looking roots fail with a fixed host-path-free diagnostic");
    Check(MakeValidTree(root), "synthetic NTSC-U-like data tree is created");

    RunSourceResolverTests(root);
    RunModelInspectionServiceLimitTests(root);

    auto service = omega::content::GameDataService::Open({.root = root});
    Check(service.has_value(), "valid owner-supplied data tree opens");
    if (service)
    {
        Check(service->identity().build == omega::content::RetailBuild::NtscUScus97264 &&
                  service->identity().boot_executable == "SCUS_972.64",
            "validated retail identity is published without executable contents");
        auto opening_movie = service->LoadOpeningMovieSource(
            kSyntheticOpeningMovieMember);
        Check(opening_movie &&
                  std::ranges::equal(opening_movie->bytes(),
                      Bytes(kSyntheticOpeningMoviePayload)),
            "the fixed movie archive returns exactly the explicitly selected owned member");
        if (opening_movie)
        {
            omega::asset::OpeningMovieSource moved = std::move(*opening_movie);
            Check(opening_movie->empty() &&
                      std::ranges::equal(moved.bytes(),
                          Bytes(kSyntheticOpeningMoviePayload)),
                "opening movie bytes have one observable move-only owner");
        }
        auto mixed_case_opening_movie = service->LoadOpeningMovieSource(
            "mixed-opening.pss");
        Check(mixed_case_opening_movie &&
                  std::ranges::equal(mixed_case_opening_movie->bytes(),
                      Bytes(kSyntheticOpeningMoviePayload)),
            "explicit archive-member lookup follows the existing case-insensitive game path rule");
        auto missing_opening_movie = service->LoadOpeningMovieSource(
            "PrivateOwner-MissingMovie.pss");
        CheckDecodeError(missing_opening_movie,
            omega::asset::DecodeErrorCode::InvalidReference,
            "a missing explicit movie member has a typed invalid-reference failure");
        Check(!missing_opening_movie &&
                  missing_opening_movie.error().message.find("PrivateOwner") ==
                      std::string::npos &&
                  (!missing_opening_movie.error().decode_error ||
                      missing_opening_movie.error().decode_error->message.find(
                          "PrivateOwner") == std::string::npos),
            "missing movie-member diagnostics do not echo the selected identity");
        auto manifest = service->LoadLevelManifest("minsk");
        Check(manifest.has_value(), "named level loads through the frozen VFS");
        if (manifest)
        {
            Check(manifest->data_hog_source.game_path == "GAMEDATA/MINSK/DATA.HOG",
                "level bootstrap publishes a normalized canonical source path");
            Check(manifest->texture_sources.size() == 2U &&
                      manifest->texture_sources[0].game_path ==
                          "GAMEDATA/MINSK/TEX.HOG" &&
                      manifest->texture_sources[0].hog_entries.empty() &&
                      manifest->texture_sources[1].game_path ==
                          "GAMEDATA/MINSK/MAPTEX.HOG" &&
                      manifest->texture_sources[1].hog_entries.empty(),
                "level bootstrap owns exactly the primary then map texture container sources");
            auto copied_texture_sources = manifest->texture_sources;
            copied_texture_sources[0].game_path.clear();
            Check(copied_texture_sources[0].game_path.empty() &&
                      manifest->texture_sources[0].game_path == "GAMEDATA/MINSK/TEX.HOG",
                "canonical texture source paths are independently owned values");
            Check(manifest->terrain_cells.size() == 1 &&
                      manifest->terrain_cells[0].data_hog_entry == "CELL.HOG" &&
                      manifest->terrain_cells[0].observed_kind == 4 &&
                      manifest->terrain_cells[0].observed_index == 10,
                "level bootstrap preserves the canonical manifest record");
        }

        CheckError(service->LoadLevelManifest("../MINSK"),
            omega::content::GameDataErrorCode::InvalidLevelCode,
            "level traversal syntax is rejected before VFS lookup");
        CheckError(service->LoadLevelManifest("UNKNOWN"),
            omega::content::GameDataErrorCode::MissingRequiredFile,
            "missing named levels have a stable error category");

        std::error_code texture_file_error;
        Check(std::filesystem::remove(
                  root / "GAMEDATA" / "MINSK" / "TEX.HOG", texture_file_error) &&
                  !texture_file_error,
            "primary texture-container fixture is removed");
        {
            auto missing_primary_service =
                omega::content::GameDataService::Open({.root = root});
            Check(missing_primary_service.has_value(),
                "a fresh service opens after the primary texture fixture is removed");
            if (missing_primary_service)
            {
                auto missing_primary_texture =
                    missing_primary_service->LoadLevelManifest("MINSK");
                CheckError(missing_primary_texture,
                    omega::content::GameDataErrorCode::MissingRequiredFile,
                    "a missing primary texture container has a stable error category");
                Check(!missing_primary_texture &&
                          missing_primary_texture.error().message ==
                              "level is missing required primary texture container" &&
                          manifest && manifest->texture_sources.size() == 2U,
                    "missing primary texture diagnostics are sanitized and prior sources remain "
                    "owned");
            }
        }
        Check(WriteBytes(
                  root / "GAMEDATA" / "MINSK" / "TEX.HOG", MakeEmptyHog()),
            "primary texture-container fixture is restored");

        texture_file_error.clear();
        Check(std::filesystem::remove(
                  root / "GAMEDATA" / "MINSK" / "MAPTEX.HOG", texture_file_error) &&
                  !texture_file_error,
            "map texture-container fixture is removed");
        {
            auto missing_map_service =
                omega::content::GameDataService::Open({.root = root});
            Check(missing_map_service.has_value(),
                "a fresh service opens after the map texture fixture is removed");
            if (missing_map_service)
            {
                auto missing_map_texture = missing_map_service->LoadLevelManifest("MINSK");
                CheckError(missing_map_texture,
                    omega::content::GameDataErrorCode::MissingRequiredFile,
                    "a missing map texture container has a stable error category");
                Check(!missing_map_texture &&
                          missing_map_texture.error().message ==
                              "level is missing required map texture container" &&
                          manifest && manifest->texture_sources.size() == 2U,
                    "missing map texture diagnostics are sanitized and prior sources remain "
                    "owned");
            }
        }
        Check(WriteBytes(
                  root / "GAMEDATA" / "MINSK" / "MAPTEX.HOG", MakeEmptyHog()),
            "map texture-container fixture is restored");

        Check(WriteText(root / "GAMEDATA" / "MINSK" / "DATA.HOG", "not a HOG"),
            "malformed archive replacement is written");
        CheckError(service->LoadLevelManifest("MINSK"),
            omega::content::GameDataErrorCode::MalformedArchive,
            "malformed DATA.HOG is distinguished from I/O and POP failures");
        Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG", MakeDataHog()),
            "valid archive fixture is restored");
        Check(WriteText(root / "GAMEDATA" / "MINSK" / "DATA.POP", "not a POP"),
            "malformed POP replacement is written");
        auto malformed_pop = service->LoadLevelManifest("MINSK");
        CheckError(malformed_pop, omega::content::GameDataErrorCode::DecodeFailed,
            "malformed DATA.POP is reported at the canonical decoder boundary");
        Check(!malformed_pop && malformed_pop.error().decode_error.has_value(),
            "typed decoder details survive the startup error translation");
        Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.POP", MakePop()),
            "valid POP fixture is restored");
    }

    constexpr std::string_view data_hog_game_path = "GAMEDATA/MINSK/DATA.HOG";
    constexpr std::string_view primary_texture_game_path = "GAMEDATA/MINSK/TEX.HOG";
    constexpr std::string_view map_texture_game_path = "GAMEDATA/MINSK/MAPTEX.HOG";
    constexpr std::string_view resolved_cell_entry = "CELL.HOG";
    const std::uint64_t exact_manifest_output_bytes =
        sizeof(omega::asset::LevelManifestIR) + data_hog_game_path.size() +
        sizeof(omega::asset::LevelCellSourceIR) + resolved_cell_entry.size() +
        2U * sizeof(omega::asset::SourceLocator) + primary_texture_game_path.size() +
        map_texture_game_path.size();
    constexpr std::uint64_t exact_manifest_items = 4U;

    auto exact_manifest_config = omega::content::GameDataServiceConfig{.root = root};
    exact_manifest_config.decode_limits.maximum_output_bytes = exact_manifest_output_bytes;
    exact_manifest_config.decode_limits.maximum_items = exact_manifest_items;
    auto exact_manifest_service =
        omega::content::GameDataService::Open(std::move(exact_manifest_config));
    Check(exact_manifest_service.has_value(),
        "exact manifest result budgets do not prevent root validation");
    if (exact_manifest_service)
    {
        auto exact_manifest = exact_manifest_service->LoadLevelManifest("MINSK");
        Check(exact_manifest && exact_manifest->texture_sources.size() == 2U,
            "exact cumulative item/output budgets admit the complete owned manifest");
    }

    auto short_output_config = omega::content::GameDataServiceConfig{.root = root};
    short_output_config.decode_limits.maximum_output_bytes = exact_manifest_output_bytes - 1U;
    short_output_config.decode_limits.maximum_items = exact_manifest_items;
    auto short_output_service =
        omega::content::GameDataService::Open(std::move(short_output_config));
    Check(short_output_service.has_value(),
        "one-below manifest output budget does not prevent root validation");
    if (short_output_service)
        CheckDecodeError(short_output_service->LoadLevelManifest("MINSK"),
            omega::asset::DecodeErrorCode::LimitExceeded,
            "one-below cumulative manifest output budget fails before publication");

    auto short_item_config = omega::content::GameDataServiceConfig{.root = root};
    short_item_config.decode_limits.maximum_output_bytes = exact_manifest_output_bytes;
    short_item_config.decode_limits.maximum_items = exact_manifest_items - 1U;
    auto short_item_service =
        omega::content::GameDataService::Open(std::move(short_item_config));
    Check(short_item_service.has_value(),
        "one-below manifest item budget does not prevent root validation");
    if (short_item_service)
        CheckDecodeError(short_item_service->LoadLevelManifest("MINSK"),
            omega::asset::DecodeErrorCode::LimitExceeded,
            "one-below cumulative manifest item budget fails before publication");

    omega::runtime::LaunchOptions invalid_startup;
    invalid_startup.level_code = "MINSK";
    auto invalid = omega::runtime::StartContent(invalid_startup);
    Check(!invalid && invalid.error().code ==
              omega::runtime::ContentStartupErrorCode::InvalidOptions,
        "application startup independently enforces its data-root invariant");
    if (!invalid)
    {
        CheckStartupDiagnostic(invalid.error(), "invalid-options",
            "the synthetic invalid-options startup failure has a borrowed diagnostic");
    }

    omega::runtime::LaunchOptions service_only_options;
    service_only_options.data_root = root;
    auto service_only = omega::runtime::StartContent(service_only_options);
    Check(service_only && service_only->game_data && !service_only->level_manifest &&
              !service_only->level_content && !service_only->debug_image &&
              !service_only->level_texture_store,
        "startup without a level leaves the level texture inventory disengaged");
    if (service_only)
    {
        const auto service_only_stage =
            omega::runtime::ClassifyContentStartupState(*service_only);
        Check(service_only_stage &&
                  *service_only_stage ==
                      omega::runtime::ContentStartupStage::DataMounted,
            "a service-only startup ownership state classifies as DataMounted");

        service_only->level_manifest.emplace();
        const auto incomplete_level_stage =
            omega::runtime::ClassifyContentStartupState(*service_only);
        Check(!incomplete_level_stage &&
                  incomplete_level_stage.error() ==
                      omega::runtime::ContentStartupStateErrorCode::InconsistentOwnership,
            "an incomplete level-content startup ownership state is rejected");
    }

    auto small_read_config = omega::content::GameDataServiceConfig{.root = root};
    small_read_config.maximum_pop_bytes = 8;
    auto small_read_service = omega::content::GameDataService::Open(std::move(small_read_config));
    Check(small_read_service.has_value(), "per-level byte limits do not prevent root validation");
    if (small_read_service)
        CheckError(small_read_service->LoadLevelManifest("MINSK"),
            omega::content::GameDataErrorCode::ReadFailed,
            "POP reads honor the configured byte limit");

    auto small_decode_config = omega::content::GameDataServiceConfig{.root = root};
    small_decode_config.decode_limits.maximum_input_bytes = 8;
    auto small_decode_service = omega::content::GameDataService::Open(
        std::move(small_decode_config));
    Check(small_decode_service.has_value(), "decoder limits do not prevent root validation");
    if (small_decode_service)
    {
        auto limited = small_decode_service->LoadLevelManifest("MINSK");
        CheckError(limited, omega::content::GameDataErrorCode::DecodeFailed,
            "manifest decoding honors the configured input limit");
        Check(!limited && limited.error().decode_error &&
                  limited.error().decode_error->code ==
                      omega::asset::DecodeErrorCode::LimitExceeded,
            "decoder limit errors remain typed through startup");
    }

    const SpatialFixture spatial_fixture = MakeSpatialFixture();
    Check(spatial_fixture.vum_a.size() == 448U && spatial_fixture.vum_b.size() == 448U &&
              spatial_fixture.cell_a.size() == 699U &&
              spatial_fixture.cell_b.size() == 699U &&
              spatial_fixture.data_hog.size() == 1462U,
        "nested spatial/material fixtures have stable bounded byte sizes");
    Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
              spatial_fixture.data_hog) &&
              WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.POP", spatial_fixture.pop),
        "mixed-case two-cell spatial fixture is written");

    omega::runtime::LaunchOptions startup_options;
    startup_options.data_root = root;
    startup_options.level_code = "MINSK";
    startup_options.probe_only = true;
    auto startup = omega::runtime::StartContent(startup_options);
    Check(startup && startup->game_data && startup->level_manifest && startup->level_content &&
              startup->debug_image && startup->level_texture_store,
        "the exact non-SDL startup path owns validated manifest, spatial, material, debug, and "
        "texture-inventory data");
    if (startup)
    {
        const auto startup_stage = omega::runtime::ClassifyContentStartupState(*startup);
        Check(startup_stage &&
                  *startup_stage == omega::runtime::ContentStartupStage::LevelContent,
            "a complete startup ownership state classifies as LevelContent");
    }

    const auto direct_tdx = MakeDirect24Tdx(0x52);
    Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "TEX.HOG",
              MakeHog({HogMember{.name = "STARTUP.TDX", .payload = direct_tdx}})),
        "a valid direct startup TDX fixture is written");
    auto textured_startup = omega::runtime::StartContent(startup_options);
    Check(textured_startup && textured_startup->game_data &&
              textured_startup->level_texture_store &&
              textured_startup->level_texture_store->size() == 1U,
        "startup inventories one direct TDX without loading or binding it");
    if (textured_startup && textured_startup->game_data &&
        textured_startup->level_texture_store &&
        textured_startup->level_texture_store->size() == 1U)
    {
        auto handle = textured_startup->level_texture_store->HandleAt(0);
        Check(handle.has_value(), "startup texture inventory publishes its bounded handle");
        if (handle)
        {
            auto moved_startup = std::move(*textured_startup);
            auto loaded = moved_startup.level_texture_store->Load(
                *moved_startup.game_data, *handle);
            Check(loaded && loaded->storage.width == 16U && loaded->storage.height == 16U,
                "moving startup state retains the store-to-service binding and handle identity");
        }
    }
    Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "TEX.HOG", MakeEmptyHog()),
        "the empty primary texture fixture is restored after the move proof");

    Check(WriteText(root / "GAMEDATA" / "MINSK" / "TEX.HOG", "not a HOG"),
        "a malformed startup texture source is written");
    auto malformed_texture_startup = omega::runtime::StartContent(startup_options);
    Check(!malformed_texture_startup &&
              malformed_texture_startup.error().code ==
                  omega::runtime::ContentStartupErrorCode::LevelTextures &&
              !malformed_texture_startup.error().game_data_error &&
              malformed_texture_startup.error().level_texture_error &&
              malformed_texture_startup.error().level_texture_error->code ==
                  omega::content::LevelTextureStoreErrorCode::MalformedArchive,
        "startup returns no partial state and preserves the typed malformed-texture error");
    if (!malformed_texture_startup)
    {
        CheckStartupDiagnostic(malformed_texture_startup.error(), "malformed-archive",
            "the synthetic malformed-texture startup failure has a borrowed diagnostic");
    }
    Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "TEX.HOG", MakeEmptyHog()),
        "the empty primary texture fixture is restored after the typed startup failure");

    if (startup && startup->level_manifest && startup->level_content && startup->debug_image)
    {
        Check(startup->level_manifest->terrain_cells.size() == 2 &&
                  startup->level_content->spatial.terrain_cells.size() == 2 &&
                  startup->level_content->material_catalogs.terrain_cells.size() == 2 &&
                  startup->level_content->material_catalogs.terrain_cells[0].names[0] ==
                      "BASE.TDX" &&
                  startup->level_content->material_catalogs.terrain_cells[1].names[0] ==
                      "CELL.TDX" &&
                  startup->debug_image->width != 0 && startup->debug_image->height != 0,
            "application startup composes matching manifest-order canonical cardinalities");

        const std::vector<std::byte> original_debug_pixels(
            startup->debug_image->pixels().begin(), startup->debug_image->pixels().end());
        auto changed_col_a = MakeDirectLeafCol(4.0F, 3);
        WriteF32(changed_col_a, 48U + 20U, 3.0F);
        WriteF32(changed_col_a, 128U + 4U, 1.0F);
        WriteF32(changed_col_a, 144U, 1.0F);
        WriteF32(changed_col_a, 144U + 4U, 3.0F);
        const auto changed_cell_a = MakeCellHog("CeLlA.vUm", spatial_fixture.vum_a,
            {HogMember{.name = "aLpHa.CoL", .payload = std::move(changed_col_a)}});
        Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                  MakeSpatialDataHog(changed_cell_a, spatial_fixture.cell_b)),
            "same-manifest fixture with changed canonical spatial geometry is written");

        auto changed_geometry_startup = omega::runtime::StartContent(startup_options);
        Check(changed_geometry_startup && changed_geometry_startup->level_manifest &&
                  changed_geometry_startup->level_content &&
                  changed_geometry_startup->debug_image,
            "startup rebuilds the synthetic diagnostic from changed canonical spatial geometry");
        if (changed_geometry_startup && changed_geometry_startup->level_manifest &&
            changed_geometry_startup->level_content &&
            changed_geometry_startup->debug_image)
        {
            const std::vector<std::byte> changed_debug_pixels(
                changed_geometry_startup->debug_image->pixels().begin(),
                changed_geometry_startup->debug_image->pixels().end());
            const auto& original_cells = startup->level_manifest->terrain_cells;
            const auto& changed_cells =
                changed_geometry_startup->level_manifest->terrain_cells;
            const bool same_manifest_records = changed_cells.size() == original_cells.size() &&
                std::equal(original_cells.begin(), original_cells.end(), changed_cells.begin(),
                    [](const omega::asset::LevelCellSourceIR& left,
                        const omega::asset::LevelCellSourceIR& right) {
                        return left.observed_kind == right.observed_kind &&
                               left.observed_index == right.observed_index &&
                               left.data_hog_entry == right.data_hog_entry;
                    });
            Check(same_manifest_records &&
                      changed_geometry_startup->level_content->material_catalogs ==
                          startup->level_content->material_catalogs &&
                      (changed_geometry_startup->debug_image->width !=
                              startup->debug_image->width ||
                          changed_geometry_startup->debug_image->height !=
                              startup->debug_image->height ||
                          changed_debug_pixels != original_debug_pixels),
                "unchanged manifest records produce a different diagnostic when canonical "
                "spatial geometry changes");
        }
        Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                  spatial_fixture.data_hog),
            "original spatial fixture is restored after the startup diagnostic proof");

        const auto changed_vum_a = MakeVumCatalog("NEXT.TDX");
        const auto changed_material_cell_a = MakeCellHog("CeLlA.vUm", changed_vum_a,
            {HogMember{.name = "aLpHa.CoL", .payload = spatial_fixture.col_a}});
        Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                  MakeSpatialDataHog(changed_material_cell_a, spatial_fixture.cell_b)),
            "same-manifest fixture with only one canonical material catalog changed is written");
        auto changed_material_startup = omega::runtime::StartContent(startup_options);
        Check(changed_material_startup && changed_material_startup->level_content &&
                  changed_material_startup->debug_image &&
                  changed_material_startup->level_content->spatial ==
                      startup->level_content->spatial &&
                  changed_material_startup->level_content->material_catalogs !=
                      startup->level_content->material_catalogs &&
                  changed_material_startup->level_content->material_catalogs.terrain_cells[1]
                          .names[0] == "NEXT.TDX" &&
                  changed_material_startup->debug_image->width == startup->debug_image->width &&
                  changed_material_startup->debug_image->height == startup->debug_image->height &&
                  std::equal(changed_material_startup->debug_image->pixels().begin(),
                      changed_material_startup->debug_image->pixels().end(),
                      startup->debug_image->pixels().begin(),
                      startup->debug_image->pixels().end()),
            "material-only changes remain owned but do not invent spatial or diagnostic bindings");
        Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                  spatial_fixture.data_hog),
            "original fixture is restored after the material independence proof");
    }

    auto spatial_service = omega::content::GameDataService::Open({.root = root});
    Check(spatial_service.has_value(), "two-cell spatial fixture opens through GameDataService");
    if (spatial_service)
    {
        auto spatial_manifest = spatial_service->LoadLevelManifest("minsk");
        Check(spatial_manifest && spatial_manifest->terrain_cells.size() == 2 &&
                  spatial_manifest->terrain_cells[0].data_hog_entry == "CELLB.HOG" &&
                  spatial_manifest->terrain_cells[1].data_hog_entry == "CELLA.HOG",
            "mixed-case POP references normalize while preserving manifest order");
        if (spatial_manifest)
        {
            auto spatial = spatial_service->LoadLevelSpatial(*spatial_manifest);
            Check(spatial && spatial->terrain_cells.size() == 2,
                "level spatial loading returns one owned mesh per manifest cell");
            if (spatial && spatial->terrain_cells.size() == 2)
            {
                const bool ordered = spatial->terrain_cells[0].vertices.size() == 3 &&
                                     spatial->terrain_cells[1].vertices.size() == 3 &&
                                     spatial->terrain_cells[0].vertices[1].x == 2.0F &&
                                     spatial->terrain_cells[1].vertices[1].x == 1.0F;
                Check(ordered,
                    "archive lookup is case-insensitive and output follows manifest, not HOG, order");

                const omega::asset::LevelSpatialIR owned = *spatial;
                Check(WriteText(root / "GAMEDATA" / "MINSK" / "DATA.HOG", "replaced"),
                    "spatial source archive is replaced after decoding");
                Check(owned.terrain_cells[0].vertices[1] ==
                          omega::asset::Float3IR{2.0F, 0.0F, 0.0F} &&
                          owned.terrain_cells[1].vertices[1] ==
                              omega::asset::Float3IR{1.0F, 0.0F, 0.0F},
                    "level spatial output owns all mesh data after source bytes change");
                Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                          spatial_fixture.data_hog),
                    "valid spatial source archive is restored after ownership proof");
            }

            auto material_catalogs =
                spatial_service->LoadLevelMaterialCatalogs(*spatial_manifest);
            Check(material_catalogs && material_catalogs->terrain_cells.size() == 2 &&
                      material_catalogs->terrain_cells[0].names[0] == "BASE.TDX" &&
                      material_catalogs->terrain_cells[1].names[0] == "CELL.TDX",
                "level material loading follows manifest order rather than outer HOG order");
            if (material_catalogs && material_catalogs->terrain_cells.size() == 2)
            {
                const omega::asset::LevelMaterialCatalogsIR owned = *material_catalogs;
                Check(WriteText(root / "GAMEDATA" / "MINSK" / "DATA.HOG", "replaced"),
                    "material source archive is replaced after decoding");
                Check(owned.terrain_cells[0].names[1] == "DETAIL.TDX" &&
                          owned.terrain_cells[1].materials[1].name_indices[2] == 1,
                    "level material output owns all catalog data after source bytes change");
                Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                          spatial_fixture.data_hog),
                    "valid material source archive is restored after ownership proof");
            }

            auto content = spatial_service->LoadLevelContent(*spatial_manifest);
            Check(content && content->spatial.terrain_cells.size() == 2 &&
                      content->material_catalogs.terrain_cells.size() == 2 &&
                      content->spatial.terrain_cells[0].vertices[1].x == 2.0F &&
                      content->spatial.terrain_cells[1].vertices[1].x == 1.0F &&
                      content->material_catalogs.terrain_cells[0].names[0] == "BASE.TDX" &&
                      content->material_catalogs.terrain_cells[1].names[0] == "CELL.TDX",
                "single-pass level content preserves both canonical collections in manifest order");
            if (content)
            {
                const omega::asset::LevelContentIR owned = *content;
                Check(WriteText(root / "GAMEDATA" / "MINSK" / "DATA.HOG", "replaced"),
                    "single-pass content source archive is replaced after decoding");
                Check(owned.spatial.terrain_cells[0].vertices[1] ==
                          omega::asset::Float3IR{2.0F, 0.0F, 0.0F} &&
                          owned.material_catalogs.terrain_cells[1].materials[1]
                                  .name_indices[2] == 1,
                    "single-pass level content owns meshes and catalogs after source replacement");
                Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                          spatial_fixture.data_hog),
                    "valid content source archive is restored after ownership proof");
            }

            std::array<bool, 4> concurrent_results{};
            {
                std::barrier start_line(static_cast<std::ptrdiff_t>(concurrent_results.size()));
                std::vector<std::jthread> workers;
                workers.reserve(concurrent_results.size());
                for (std::size_t worker = 0; worker < concurrent_results.size(); ++worker)
                {
                    workers.emplace_back([&, worker] {
                        start_line.arrive_and_wait();
                        bool matches = true;
                        for (std::size_t repetition = 0; repetition < 8; ++repetition)
                        {
                            auto loaded_content =
                                spatial_service->LoadLevelContent(*spatial_manifest);
                            if (!loaded_content || !content || *loaded_content != *content)
                                matches = false;
                        }
                        concurrent_results[worker] = matches;
                    });
                }
            }
            Check(std::ranges::all_of(concurrent_results, [](const bool value) { return value; }),
                "immutable single-pass level content loads agree across concurrent worker bursts");

            auto empty_manifest = *spatial_manifest;
            empty_manifest.terrain_cells.clear();
            auto empty_limits = omega::asset::DecodeLimits{};
            empty_limits.maximum_nesting_depth = 0;
            auto empty_content =
                LoadContentWithLimits(root, empty_manifest, empty_limits);
            Check(empty_content && empty_content->spatial.terrain_cells.empty() &&
                      empty_content->material_catalogs.terrain_cells.empty(),
                "empty level content needs no cell archive depth and returns paired empty state");

            auto nested_manifest = *spatial_manifest;
            nested_manifest.data_hog_source.hog_entries = {"INNER.HOG"};
            const auto nested_source = MakeHog(
                {HogMember{.name = "INNER.HOG", .payload = spatial_fixture.data_hog}});
            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG", nested_source),
                "single-pass nested source-chain fixture is written");
            auto nested_content = spatial_service->LoadLevelContent(nested_manifest);
            Check(nested_content && content && *nested_content == *content,
                "single-pass content resolves a non-empty container-only source chain");
            constexpr std::uint64_t nested_material_items = 34;
            auto nested_material_limits = omega::asset::DecodeLimits{};
            nested_material_limits.maximum_items = nested_material_items;
            Check(LoadMaterialCatalogsWithLimits(
                      root, nested_manifest, nested_material_limits).has_value(),
                "exact nested-source level-material item budget succeeds");
            nested_material_limits.maximum_items = nested_material_items - 1U;
            CheckDecodeError(
                LoadMaterialCatalogsWithLimits(root, nested_manifest, nested_material_limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below nested-source level-material item budget fails");
            auto nested_limits = omega::asset::DecodeLimits{};
            nested_limits.maximum_nesting_depth = 1;
            CheckDecodeError(LoadContentWithLimits(root, nested_manifest, nested_limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "source chain plus cell edge rejects a one-below combined depth budget");
            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                      spatial_fixture.data_hog),
                "direct single-pass source archive is restored after nested-chain coverage");

            auto repeated_manifest = *spatial_manifest;
            repeated_manifest.terrain_cells[1].data_hog_entry =
                repeated_manifest.terrain_cells[0].data_hog_entry;
            auto repeated_materials =
                spatial_service->LoadLevelMaterialCatalogs(repeated_manifest);
            Check(repeated_materials && repeated_materials->terrain_cells.size() == 2 &&
                      repeated_materials->terrain_cells[0] ==
                          repeated_materials->terrain_cells[1],
                "repeated manifest references preserve cardinality instead of deduplicating");
            auto repeated_content = spatial_service->LoadLevelContent(repeated_manifest);
            Check(repeated_content && repeated_content->spatial.terrain_cells.size() == 2 &&
                      repeated_content->material_catalogs.terrain_cells.size() == 2 &&
                      repeated_content->spatial.terrain_cells[0] ==
                          repeated_content->spatial.terrain_cells[1] &&
                      repeated_content->material_catalogs.terrain_cells[0] ==
                          repeated_content->material_catalogs.terrain_cells[1],
                "single-pass loading preserves repeated manifest cardinality without deduplication");

            const auto duplicate_outer_names = MakeHog(
                {HogMember{.name = "CeLlA.HoG", .payload = spatial_fixture.cell_a},
                    HogMember{.name = "CELLA.HOG", .payload = spatial_fixture.cell_a},
                    HogMember{.name = "cElLb.hOg", .payload = spatial_fixture.cell_b}});
            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                      duplicate_outer_names),
                "outer DATA.HOG with duplicate normalized names is written");
            CheckDecodeError(spatial_service->LoadLevelSpatial(*spatial_manifest),
                omega::asset::DecodeErrorCode::DuplicateReference,
                "case-colliding outer HOG names are rejected before cell lookup");
            CheckDecodeError(spatial_service->LoadLevelMaterialCatalogs(*spatial_manifest),
                omega::asset::DecodeErrorCode::DuplicateReference,
                "material loading rejects case-colliding outer HOG names before cell lookup");
            CheckDecodeError(spatial_service->LoadLevelContent(*spatial_manifest),
                omega::asset::DecodeErrorCode::DuplicateReference,
                "single-pass loading rejects case-colliding outer HOG names before cell lookup");

            const auto no_col_cell = MakeCellHog(
                "CeLlA.vUm", spatial_fixture.vum_a, std::vector<HogMember>{});
            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                      MakeSpatialDataHog(no_col_cell, spatial_fixture.cell_b)),
                "cell archive without a COL member is written");
            CheckDecodeError(spatial_service->LoadLevelSpatial(*spatial_manifest),
                omega::asset::DecodeErrorCode::InvalidReference,
                "a cell archive with zero COL members has a typed invalid-reference error");
            CheckDecodeError(spatial_service->LoadLevelContent(*spatial_manifest),
                omega::asset::DecodeErrorCode::InvalidReference,
                "single-pass content requires exactly one COL member per cell");

            const auto two_col_cell = MakeCellHog("CeLlA.vUm", spatial_fixture.vum_a,
                {HogMember{.name = "aLpHa.CoL", .payload = spatial_fixture.col_a},
                    HogMember{.name = "other.COL", .payload = spatial_fixture.col_a}});
            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                      MakeSpatialDataHog(two_col_cell, spatial_fixture.cell_b)),
                "cell archive with two COL members is written");
            CheckDecodeError(spatial_service->LoadLevelSpatial(*spatial_manifest),
                omega::asset::DecodeErrorCode::DuplicateReference,
                "a cell archive with two COL members has a typed duplicate-reference error");
            CheckDecodeError(spatial_service->LoadLevelContent(*spatial_manifest),
                omega::asset::DecodeErrorCode::DuplicateReference,
                "single-pass content rejects multiple COL members per cell");

            auto malformed_cell = spatial_fixture.cell_a;
            WriteU32(malformed_cell, 0x08, 0x15);
            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                      MakeSpatialDataHog(malformed_cell, spatial_fixture.cell_b)),
                "malformed nested cell archive is written");
            CheckError(spatial_service->LoadLevelSpatial(*spatial_manifest),
                omega::content::GameDataErrorCode::MalformedArchive,
                "malformed nested HOG data has a stable archive error category");
            CheckError(spatial_service->LoadLevelMaterialCatalogs(*spatial_manifest),
                omega::content::GameDataErrorCode::MalformedArchive,
                "material loading preserves the malformed nested-HOG error category");
            CheckError(spatial_service->LoadLevelContent(*spatial_manifest),
                omega::content::GameDataErrorCode::MalformedArchive,
                "single-pass content preserves the malformed nested-HOG error category");

            auto nonzero_tail_cell = spatial_fixture.cell_a;
            nonzero_tail_cell.back() = std::byte{0x7E};
            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                      MakeSpatialDataHog(nonzero_tail_cell, spatial_fixture.cell_b)),
                "nested cell archive with a nonzero tail is written");
            CheckError(spatial_service->LoadLevelSpatial(*spatial_manifest),
                omega::content::GameDataErrorCode::MalformedArchive,
                "nonzero bytes after a nested HOG logical end are rejected");
            CheckError(spatial_service->LoadLevelMaterialCatalogs(*spatial_manifest),
                omega::content::GameDataErrorCode::MalformedArchive,
                "material loading rejects nonzero bytes after a nested HOG logical end");

            auto unsupported_col = spatial_fixture.col_a;
            unsupported_col[3] = std::byte{4};
            const auto unsupported_col_cell = MakeCellHog(
                "CeLlA.vUm", spatial_fixture.vum_a,
                {HogMember{.name = "aLpHa.CoL", .payload = unsupported_col}});
            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                      MakeSpatialDataHog(unsupported_col_cell, spatial_fixture.cell_b)),
                "cell archive with an unsupported COL variant is written");
            CheckDecodeError(spatial_service->LoadLevelSpatial(*spatial_manifest),
                omega::asset::DecodeErrorCode::UnsupportedVariant,
                "typed COL decoder failures survive the level-spatial service boundary");
            CheckDecodeError(spatial_service->LoadLevelContent(*spatial_manifest),
                omega::asset::DecodeErrorCode::UnsupportedVariant,
                "typed COL decoder failures survive the single-pass content boundary");

            const auto no_vum_cell = MakeHog(
                {HogMember{.name = "aLpHa.CoL", .payload = spatial_fixture.col_a}}, 11U);
            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                      MakeSpatialDataHog(no_vum_cell, spatial_fixture.cell_b)),
                "cell archive without a VUM member is written");
            CheckDecodeError(spatial_service->LoadLevelMaterialCatalogs(*spatial_manifest),
                omega::asset::DecodeErrorCode::InvalidReference,
                "a cell archive with zero VUM members has a typed invalid-reference error");
            CheckDecodeError(spatial_service->LoadLevelContent(*spatial_manifest),
                omega::asset::DecodeErrorCode::InvalidReference,
                "single-pass content requires exactly one VUM member per cell");
            CheckDecodeError(spatial_service->LoadLevelVisualGeometry(*spatial_manifest),
                omega::asset::DecodeErrorCode::InvalidReference,
                "LoadLevelVisualGeometry rejects cell archive with zero VUM members");
            const auto failed_material_startup = omega::runtime::StartContent(startup_options);
            Check(!failed_material_startup &&
                      failed_material_startup.error().code ==
                          omega::runtime::ContentStartupErrorCode::GameData &&
                      failed_material_startup.error().game_data_error &&
                      failed_material_startup.error().game_data_error->decode_error &&
                      failed_material_startup.error().game_data_error->decode_error->code ==
                          omega::asset::DecodeErrorCode::InvalidReference,
                "startup returns no partial state when one cell lacks its canonical VUM catalog");
            if (!failed_material_startup)
            {
                CheckStartupDiagnostic(failed_material_startup.error(), "decode-failed",
                    "the synthetic game-data startup failure has a borrowed diagnostic");
            }

            const auto two_vum_cell = MakeHog(
                {HogMember{.name = "CeLlA.vUm", .payload = spatial_fixture.vum_a},
                    HogMember{.name = "OTHER.VUM", .payload = spatial_fixture.vum_b},
                    HogMember{.name = "aLpHa.CoL", .payload = spatial_fixture.col_a}},
                11U);
            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                      MakeSpatialDataHog(two_vum_cell, spatial_fixture.cell_b)),
                "cell archive with two distinct VUM members is written");
            CheckDecodeError(spatial_service->LoadLevelMaterialCatalogs(*spatial_manifest),
                omega::asset::DecodeErrorCode::DuplicateReference,
                "a cell archive with two VUM members has a typed duplicate-reference error");
            CheckDecodeError(spatial_service->LoadLevelContent(*spatial_manifest),
                omega::asset::DecodeErrorCode::DuplicateReference,
                "single-pass content rejects multiple VUM members per cell");
            CheckDecodeError(spatial_service->LoadLevelVisualGeometry(*spatial_manifest),
                omega::asset::DecodeErrorCode::DuplicateReference,
                "LoadLevelVisualGeometry rejects cell archive with duplicate VUM members");

            const auto colliding_vum_names = MakeHog(
                {HogMember{.name = "CeLlA.vUm", .payload = spatial_fixture.vum_a},
                    HogMember{.name = "CELLA.VUM", .payload = spatial_fixture.vum_b},
                    HogMember{.name = "aLpHa.CoL", .payload = spatial_fixture.col_a}},
                11U);
            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                      MakeSpatialDataHog(colliding_vum_names, spatial_fixture.cell_b)),
                "cell archive with case-colliding normalized VUM names is written");
            CheckDecodeError(spatial_service->LoadLevelMaterialCatalogs(*spatial_manifest),
                omega::asset::DecodeErrorCode::DuplicateReference,
                "normalized VUM name collisions fail before unique-member selection");

            const auto malformed_vum_cell = MakeCellHog("CeLlA.vUm", Bytes("not-vum"),
                {HogMember{.name = "aLpHa.CoL", .payload = spatial_fixture.col_a}});
            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                      MakeSpatialDataHog(malformed_vum_cell, spatial_fixture.cell_b)),
                "cell archive with a malformed VUM catalog is written");
            CheckDecodeError(spatial_service->LoadLevelMaterialCatalogs(*spatial_manifest),
                omega::asset::DecodeErrorCode::Truncated,
                "typed VUM decoder failures survive the level-material service boundary");
            CheckDecodeError(spatial_service->LoadLevelContent(*spatial_manifest),
                omega::asset::DecodeErrorCode::Truncated,
                "typed VUM decoder failures survive the single-pass content boundary");
            CheckDecodeError(spatial_service->LoadLevelVisualGeometry(*spatial_manifest),
                omega::asset::DecodeErrorCode::Truncated,
                "LoadLevelVisualGeometry rejects malformed/truncated VUM member");

            Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
                      spatial_fixture.data_hog),
                "valid spatial source archive is restored for budget tests");

            auto limits = omega::asset::DecodeLimits{};
            auto exact_nested = LoadSpatialWithLimits(root, *spatial_manifest, limits,
                spatial_fixture.cell_a.size());
            Check(exact_nested.has_value(), "exact nested-HOG byte cap succeeds");
            auto below_nested = LoadSpatialWithLimits(root, *spatial_manifest, limits,
                spatial_fixture.cell_a.size() - 1U);
            CheckDecodeError(below_nested, omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below nested-HOG byte cap has a typed limit-exceeded error");

            const std::uint64_t exact_input_bytes = spatial_fixture.data_hog.size() +
                spatial_fixture.cell_a.size() + spatial_fixture.col_a.size() +
                spatial_fixture.cell_b.size() + spatial_fixture.col_b.size();
            Check(exact_input_bytes == 3212U,
                "two-cell spatial fixture pins the exact cumulative input budget");
            limits = omega::asset::DecodeLimits{};
            limits.maximum_input_bytes = exact_input_bytes;
            Check(LoadSpatialWithLimits(root, *spatial_manifest, limits).has_value(),
                "exact shared level-spatial input budget succeeds");
            limits.maximum_input_bytes = exact_input_bytes - 1U;
            CheckDecodeError(LoadSpatialWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below shared level-spatial input budget fails");

            constexpr std::uint64_t exact_items = 20;
            limits = omega::asset::DecodeLimits{};
            limits.maximum_items = exact_items;
            Check(LoadSpatialWithLimits(root, *spatial_manifest, limits).has_value(),
                "exact shared level-spatial item budget succeeds");
            limits.maximum_items = exact_items - 1U;
            CheckDecodeError(LoadSpatialWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below shared level-spatial item budget fails");

            constexpr std::uint64_t mesh_output_bytes =
                sizeof(omega::asset::SpatialMeshIR) +
                3U * sizeof(omega::asset::Float3IR) +
                sizeof(omega::asset::SpatialTriangleIR) + sizeof(std::uint32_t) +
                sizeof(omega::asset::SpatialLeafIR);
            constexpr std::uint64_t exact_output_bytes =
                sizeof(omega::asset::LevelSpatialIR) + 2U * mesh_output_bytes;
            limits = omega::asset::DecodeLimits{};
            limits.maximum_output_bytes = exact_output_bytes;
            Check(LoadSpatialWithLimits(root, *spatial_manifest, limits).has_value(),
                "exact shared logical level-spatial output budget succeeds");
            limits.maximum_output_bytes = exact_output_bytes - 1U;
            CheckDecodeError(LoadSpatialWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below shared logical level-spatial output budget fails");

            constexpr std::uint64_t exact_scratch_bytes = sizeof(std::uint8_t) +
                sizeof(omega::asset::SpatialElementRefIR) + sizeof(std::uint32_t);
            limits = omega::asset::DecodeLimits{};
            limits.maximum_scratch_bytes = exact_scratch_bytes;
            Check(LoadSpatialWithLimits(root, *spatial_manifest, limits).has_value(),
                "exact peak semantic COL scratch budget succeeds through level loading");
            limits.maximum_scratch_bytes = exact_scratch_bytes - 1U;
            CheckDecodeError(LoadSpatialWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below peak semantic COL scratch budget fails through level loading");

            limits = omega::asset::DecodeLimits{};
            limits.maximum_nesting_depth = 1;
            Check(LoadSpatialWithLimits(root, *spatial_manifest, limits).has_value(),
                "one cell-HOG edge plus a direct-leaf COL fits exact depth one");
            limits.maximum_nesting_depth = 0;
            CheckDecodeError(LoadSpatialWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below composed archive and COL nesting-depth budget fails");

            limits = omega::asset::DecodeLimits{};
            auto exact_material_nested = LoadMaterialCatalogsWithLimits(root,
                *spatial_manifest, limits, spatial_fixture.cell_a.size());
            Check(exact_material_nested.has_value(),
                "exact material cell-HOG byte cap succeeds");
            auto below_material_nested = LoadMaterialCatalogsWithLimits(root,
                *spatial_manifest, limits, spatial_fixture.cell_a.size() - 1U);
            CheckDecodeError(below_material_nested,
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below material cell-HOG byte cap has a typed limit-exceeded error");

            const std::uint64_t material_input_bytes = spatial_fixture.data_hog.size() +
                spatial_fixture.cell_a.size() + spatial_fixture.vum_a.size() +
                spatial_fixture.cell_b.size() + spatial_fixture.vum_b.size();
            Check(material_input_bytes == 3756U,
                "two-cell material fixture pins exact cumulative parser and decoder input work");
            limits = omega::asset::DecodeLimits{};
            limits.maximum_input_bytes = material_input_bytes;
            Check(LoadMaterialCatalogsWithLimits(root, *spatial_manifest, limits).has_value(),
                "exact shared level-material input budget succeeds");
            limits.maximum_input_bytes = material_input_bytes - 1U;
            CheckDecodeError(
                LoadMaterialCatalogsWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below shared level-material input budget fails");

            auto empty_material_manifest = *spatial_manifest;
            empty_material_manifest.terrain_cells.clear();
            constexpr std::uint64_t empty_material_items = 2;
            limits = omega::asset::DecodeLimits{};
            limits.maximum_items = empty_material_items;
            Check(LoadMaterialCatalogsWithLimits(
                      root, empty_material_manifest, limits).has_value(),
                "exact zero-cell level-material item budget charges only the source directory");
            limits.maximum_items = empty_material_items - 1U;
            CheckDecodeError(
                LoadMaterialCatalogsWithLimits(root, empty_material_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below zero-cell level-material item budget fails");

            auto one_cell_material_manifest = *spatial_manifest;
            one_cell_material_manifest.terrain_cells.resize(1U);
            constexpr std::uint64_t one_cell_material_items = 17;
            limits = omega::asset::DecodeLimits{};
            limits.maximum_items = one_cell_material_items;
            Check(LoadMaterialCatalogsWithLimits(
                      root, one_cell_material_manifest, limits).has_value(),
                "exact one-cell level-material item budget includes the manifest cell");
            limits.maximum_items = one_cell_material_items - 1U;
            CheckDecodeError(
                LoadMaterialCatalogsWithLimits(root, one_cell_material_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below one-cell level-material item budget fails");

            constexpr std::uint64_t material_items = 32;
            limits = omega::asset::DecodeLimits{};
            limits.maximum_items = material_items;
            Check(LoadMaterialCatalogsWithLimits(root, *spatial_manifest, limits).has_value(),
                "exact two-cell level-material item budget includes both manifest cells");
            limits.maximum_items = material_items - 1U;
            CheckDecodeError(
                LoadMaterialCatalogsWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below shared level-material item budget fails");

            constexpr std::uint64_t catalog_output_bytes =
                sizeof(omega::asset::MaterialCatalogIR) + 2U * sizeof(std::string) +
                2U * sizeof(omega::asset::MaterialCatalogEntryIR) + 18U;
            constexpr std::uint64_t material_output_bytes =
                sizeof(omega::asset::LevelMaterialCatalogsIR) +
                2U * catalog_output_bytes;
            limits = omega::asset::DecodeLimits{};
            limits.maximum_output_bytes = material_output_bytes;
            Check(LoadMaterialCatalogsWithLimits(root, *spatial_manifest, limits).has_value(),
                "exact shared logical level-material output budget succeeds");
            limits.maximum_output_bytes = material_output_bytes - 1U;
            CheckDecodeError(
                LoadMaterialCatalogsWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below shared logical level-material output budget fails");

            limits = omega::asset::DecodeLimits{};
            limits.maximum_scratch_bytes = 0;
            Check(LoadMaterialCatalogsWithLimits(root, *spatial_manifest, limits).has_value(),
                "level material loading needs no dynamic semantic scratch");

            limits = omega::asset::DecodeLimits{};
            limits.maximum_nesting_depth = 1;
            Check(LoadMaterialCatalogsWithLimits(root, *spatial_manifest, limits).has_value(),
                "one cell-HOG edge fits the exact level-material depth budget");
            limits.maximum_nesting_depth = 0;
            CheckDecodeError(
                LoadMaterialCatalogsWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below level-material archive depth budget fails");

            limits = omega::asset::DecodeLimits{};
            Check(LoadContentWithLimits(root, *spatial_manifest, limits,
                      spatial_fixture.cell_a.size())
                      .has_value(),
                "single-pass content accepts the exact cell-HOG byte cap");
            CheckDecodeError(
                LoadContentWithLimits(root, *spatial_manifest, limits,
                    spatial_fixture.cell_a.size() - 1U),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "single-pass content rejects a one-below cell-HOG byte cap");

            const std::uint64_t content_input_bytes = spatial_fixture.data_hog.size() +
                spatial_fixture.cell_a.size() + spatial_fixture.col_a.size() +
                spatial_fixture.vum_a.size() + spatial_fixture.cell_b.size() +
                spatial_fixture.col_b.size() + spatial_fixture.vum_b.size();
            Check(content_input_bytes == 4108U,
                "two-cell fixture pins single-pass cumulative parser and decoder input work");
            limits = omega::asset::DecodeLimits{};
            limits.maximum_input_bytes = content_input_bytes;
            Check(LoadContentWithLimits(root, *spatial_manifest, limits).has_value(),
                "exact shared single-pass content input budget succeeds");
            limits.maximum_input_bytes = content_input_bytes - 1U;
            CheckDecodeError(LoadContentWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below shared single-pass content input budget fails");

            constexpr std::uint64_t content_items = 44;
            limits = omega::asset::DecodeLimits{};
            limits.maximum_items = content_items;
            Check(LoadContentWithLimits(root, *spatial_manifest, limits).has_value(),
                "exact shared single-pass content item budget succeeds");
            limits.maximum_items = content_items - 1U;
            CheckDecodeError(LoadContentWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below shared single-pass content item budget fails");

            constexpr std::uint64_t content_output_bytes =
                sizeof(omega::asset::LevelContentIR) +
                2U * (mesh_output_bytes + catalog_output_bytes);
            limits = omega::asset::DecodeLimits{};
            limits.maximum_output_bytes = content_output_bytes;
            Check(LoadContentWithLimits(root, *spatial_manifest, limits).has_value(),
                "exact shared logical single-pass content output budget succeeds");
            limits.maximum_output_bytes = content_output_bytes - 1U;
            CheckDecodeError(LoadContentWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "one-below shared logical single-pass content output budget fails");

            limits = omega::asset::DecodeLimits{};
            limits.maximum_scratch_bytes = exact_scratch_bytes;
            Check(LoadContentWithLimits(root, *spatial_manifest, limits).has_value(),
                "single-pass content uses the exact peak COL scratch budget");
            limits.maximum_scratch_bytes = exact_scratch_bytes - 1U;
            CheckDecodeError(LoadContentWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "single-pass content rejects one-below peak scratch budget");

            limits = omega::asset::DecodeLimits{};
            limits.maximum_nesting_depth = 1;
            Check(LoadContentWithLimits(root, *spatial_manifest, limits).has_value(),
                "single-pass content fits the exact cell archive and leaf decoder depth");
            limits.maximum_nesting_depth = 0;
            CheckDecodeError(LoadContentWithLimits(root, *spatial_manifest, limits),
                omega::asset::DecodeErrorCode::LimitExceeded,
                "single-pass content rejects one-below archive depth");
        }
    }

    const ToolRun aggregate_tool = RunLevelMaterialCatalogTool(root);
    Check(aggregate_tool.exit_code == 0 && aggregate_tool.standard_error.empty() &&
              aggregate_tool.standard_output ==
                  "{\"levels\":1,\"valid\":1,\"errors\":0,\"terrain_cells\":2,"
                  "\"catalogs\":2,\"names\":4,\"materials\":4,"
                  "\"name_references\":8}\n",
        "level material tool publishes only exact tree-wide canonical aggregate counts");
    Check(aggregate_tool.standard_output.find("MINSK") == std::string::npos &&
              aggregate_tool.standard_output.find("BASE.TDX") == std::string::npos &&
              aggregate_tool.standard_output.find("CELL.TDX") == std::string::npos &&
              aggregate_tool.standard_output.find("GAMEDATA") == std::string::npos,
        "successful level material aggregate output contains no level, asset, or path identity");

    const auto invalid_level_directory = root / "GAMEDATA" / "SECRET-LEVEL";
    std::error_code discovery_fixture_error;
    std::filesystem::create_directories(invalid_level_directory, discovery_fixture_error);
    Check(!discovery_fixture_error &&
              WriteText(invalid_level_directory / "DATA.POP", "synthetic"),
        "invalid-code level directory is created for discovery-error sanitization");
    const ToolRun discovery_error_tool = RunLevelMaterialCatalogTool(root);
    Check(discovery_error_tool.exit_code == 2 &&
              discovery_error_tool.standard_output ==
                  "{\"levels\":1,\"valid\":1,\"errors\":1,\"terrain_cells\":2,"
                  "\"catalogs\":2,\"names\":4,\"materials\":4,"
                  "\"name_references\":8}\n" &&
              discovery_error_tool.standard_error ==
                  "game-data: discover: level-entry-error\n" &&
              discovery_error_tool.standard_error.find("SECRET-LEVEL") ==
                  std::string::npos,
        "level material tool reports discovery failures without directory identity");
    std::filesystem::remove_all(invalid_level_directory, discovery_fixture_error);
    Check(!discovery_fixture_error,
        "invalid-code discovery fixture is removed after aggregate-tool coverage");

    const auto malformed_tool_cell = MakeCellHog("CeLlA.vUm", Bytes("not-vum"),
        {HogMember{.name = "aLpHa.CoL", .payload = spatial_fixture.col_a}});
    Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
              MakeSpatialDataHog(malformed_tool_cell, spatial_fixture.cell_b)),
        "malformed material fixture is written for aggregate-tool error sanitization");
    const ToolRun failed_aggregate_tool = RunLevelMaterialCatalogTool(root);
    Check(failed_aggregate_tool.exit_code == 2 &&
              failed_aggregate_tool.standard_output ==
                  "{\"levels\":1,\"valid\":0,\"errors\":1,\"terrain_cells\":0,"
                  "\"catalogs\":0,\"names\":0,\"materials\":0,"
                  "\"name_references\":0}\n" &&
              failed_aggregate_tool.standard_error ==
                  "game-data: materials: decode-failed:truncated\n",
        "level material tool fails one level atomically with sanitized typed diagnostics");
    Check(failed_aggregate_tool.standard_error.find("MINSK") == std::string::npos &&
              failed_aggregate_tool.standard_error.find("CeLlA") == std::string::npos &&
              failed_aggregate_tool.standard_error.find("GAMEDATA") == std::string::npos,
        "level material aggregate errors contain no level, member, or path identity");
    Check(WriteBytes(root / "GAMEDATA" / "MINSK" / "DATA.HOG",
              spatial_fixture.data_hog),
        "valid material fixture is restored after aggregate-tool failure coverage");

    const auto movie_archive_path = root / "ZMEDIA" / "ZMOVIES.HOG";
    std::error_code movie_archive_error;
    Check(std::filesystem::remove(movie_archive_path, movie_archive_error) &&
              !movie_archive_error,
        "synthetic opening movie archive is removed");
    auto missing_movie_archive_service =
        omega::content::GameDataService::Open({.root = root});
    Check(missing_movie_archive_service.has_value(),
        "an absent optional opening movie archive does not block game-data startup");
    if (missing_movie_archive_service)
    {
        auto missing_archive = missing_movie_archive_service->LoadOpeningMovieSource(
            "PrivateOwner-Movie.pss");
        CheckError(missing_archive,
            omega::content::GameDataErrorCode::MissingRequiredFile,
            "an absent fixed movie archive fails only the explicit movie request");
        Check(!missing_archive &&
                  missing_archive.error().message.find("PrivateOwner") == std::string::npos &&
                  missing_archive.error().message.find("ZMEDIA") == std::string::npos,
            "missing movie-archive diagnostics contain no path or member identity");
        CheckError(missing_movie_archive_service->ListOpeningMovieMembers(),
            omega::content::GameDataErrorCode::MissingRequiredFile,
            "ListOpeningMovieMembers reports MissingRequiredFile when ZMOVIES.HOG is absent");
    }

    Check(WriteText(movie_archive_path, "not a HOG"),
        "malformed opening movie archive fixture is written");
    auto malformed_movie_archive_service =
        omega::content::GameDataService::Open({.root = root});
    Check(malformed_movie_archive_service.has_value(),
        "a malformed optional opening movie archive does not block game-data startup");
    if (malformed_movie_archive_service)
    {
        auto malformed_archive = malformed_movie_archive_service->LoadOpeningMovieSource(
            "PrivateOwner-Movie.pss");
        CheckError(malformed_archive,
            omega::content::GameDataErrorCode::MalformedArchive,
            "a malformed fixed movie archive fails only the explicit movie request");
        Check(!malformed_archive &&
                  malformed_archive.error().message.find("PrivateOwner") ==
                      std::string::npos &&
                  malformed_archive.error().message.find("ZMEDIA") == std::string::npos,
            "malformed movie-archive diagnostics contain no path or member identity");
        CheckError(malformed_movie_archive_service->ListOpeningMovieMembers(),
            omega::content::GameDataErrorCode::MalformedArchive,
            "ListOpeningMovieMembers reports MalformedArchive when ZMOVIES.HOG is malformed");
    }

    constexpr std::uint64_t oversized_movie_bytes =
        omega::asset::kOpeningMovieMaximumSourceBytes + 1U;
    static_assert(oversized_movie_bytes <=
                  std::numeric_limits<std::uint32_t>::max());
    Check(WriteSparseSingleMemberHog(movie_archive_path, "Synthetic-Oversized.pss",
              static_cast<std::uint32_t>(oversized_movie_bytes)),
        "a sparse oversized movie-member fixture is written without allocating its payload");
    auto oversized_movie_archive_service =
        omega::content::GameDataService::Open({.root = root});
    Check(oversized_movie_archive_service.has_value(),
        "an indexed archive with an oversized member does not block game-data startup");
    if (oversized_movie_archive_service)
    {
        auto oversized_members = oversized_movie_archive_service->ListOpeningMovieMembers();
        Check(oversized_members && oversized_members->size() == 1U &&
                  (*oversized_members)[0].member_name == "SYNTHETIC-OVERSIZED.PSS" &&
                  (*oversized_members)[0].byte_size == oversized_movie_bytes,
            "ListOpeningMovieMembers enumerates a >512 MiB member without materializing it");
        auto oversized_member = oversized_movie_archive_service->LoadOpeningMovieSource(
            "synthetic-oversized.pss");
        CheckDecodeError(oversized_member,
            omega::asset::DecodeErrorCode::LimitExceeded,
            "a movie member one byte above 512 MiB is rejected before payload allocation");
    }
    Check(WriteBytes(movie_archive_path,
              MakeHog({HogMember{.name = kSyntheticOpeningMovieMember,
                  .payload = Bytes(kSyntheticOpeningMoviePayload)}})),
        "valid opening movie archive fixture is restored");

    Check(WriteText(root / "SYSTEM.CNF", "BOOT2 = cdrom0:\\SLES_000.00;1\r\n"),
        "wrong-region system configuration is written");
    CheckError(omega::content::GameDataService::Open({.root = root}),
        omega::content::GameDataErrorCode::UnsupportedBuild,
        "wrong-region data trees fail with an explicit unsupported-build error");

    Check(WriteText(root / "SYSTEM.CNF", "BOOT2 = cdrom0:\\SCUS_972.64;1\r\n"),
        "valid system configuration is restored");
    std::error_code error;
    Check(std::filesystem::remove(root / "SCUS_972.64", error) && !error,
        "synthetic boot executable placeholder is removed");
    CheckError(omega::content::GameDataService::Open({.root = root}),
        omega::content::GameDataErrorCode::MissingRequiredFile,
        "a matching BOOT2 line cannot mask a missing boot executable");

    Check(WriteText(root / "SCUS_972.64", "synthetic placeholder"),
        "synthetic boot executable placeholder is restored");
    Check(std::filesystem::remove(root / "SYSTEM.CNF", error) && !error,
        "synthetic SYSTEM.CNF is removed");
    CheckError(omega::content::GameDataService::Open({.root = root}),
        omega::content::GameDataErrorCode::MissingRequiredFile,
        "a root without SYSTEM.CNF has a stable missing-file error");

    CheckError(omega::content::GameDataService::Open({}),
        omega::content::GameDataErrorCode::InvalidConfiguration,
        "an empty service configuration is rejected before filesystem access");

    RunLevelAudioCueTests(nonce);
    RunRichIsoLoaderTests(nonce);
    RunWave30ModularActorWeaponAndBnkTests(nonce);
    RunWave36ModalUiScreenTests(nonce);
    RunWave52MovieSubtitleTests(nonce);
    RunWave53ExtendedRetailUiScreenTests(nonce);
    RunWave54ExtendedGuiFactoriesTests(nonce);
    RunCombatSoundBankCuesTests(nonce);
    RunAgentAppearanceHelpersTests();
    RunAgentCustomizationCatalogAndLoaderTests(nonce);
    RunBriefingWeaponsDbAndNamedCueTests(nonce);

    std::filesystem::remove_all(root, error);
    Check(!error, "synthetic game-data test tree is removed");
    return failures;
}
