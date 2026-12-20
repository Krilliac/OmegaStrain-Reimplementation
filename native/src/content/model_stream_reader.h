#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace omega::content::model_stream
{
// Private to the mounted adapter. Offsets are relative to the start of the
// supplied walk. No descriptor contains a pointer into the caller's bytes.
inline constexpr std::size_t kMaxBytes = 55U * 16U;
inline constexpr std::size_t kMaxArrays = kMaxBytes / 8U;
inline constexpr std::size_t kMaxElements = 256U;

struct UnpackRange
{
    std::uint16_t offset = 0;
    std::uint16_t bytes = 0;
    std::uint16_t count = 0;
    std::uint8_t components = 0;
    std::uint8_t lane_bytes = 0;
    bool is_unsigned = false;
};

struct Layout
{
    std::array<UnpackRange, kMaxArrays> arrays{};
    std::size_t used = 0;
};

// [reentrant] Only publishes a complete, bounded walk. The level reader
// supports the same lengths, but can also recover an earlier visual batch.
// Here an invalid suffix invalidates this start position in its entirety.
[[nodiscard]] inline std::optional<Layout> ReadLayout(
    const std::span<const std::byte> bytes) noexcept
{
    if (bytes.size() > kMaxBytes)
        return std::nullopt;
    Layout result;
    std::size_t cursor = 0;
    while (cursor < bytes.size())
    {
        if (bytes.size() - cursor < 4U)
            return std::nullopt;
        const auto word = bytes.subspan(cursor, 4U);
        const auto command = std::to_integer<unsigned>(word[3]) & 0x7FU;
        cursor += 4U;
        std::size_t extra = 0;
        if (command >= 0x60U)
        {
            const auto width = command & 3U;
            if (width == 3U || result.used == result.arrays.size())
                return std::nullopt;
            const auto components = ((command >> 2U) & 3U) + 1U;
            const auto encoded = std::to_integer<unsigned>(word[2]);
            const auto count = encoded ? encoded : 256U;
            const auto lane_bytes = 4U >> width;
            // At most 256 x 4 x 4. Advance over padding but never count
            // alignment bytes as part of the array.
            const auto size = count * components * lane_bytes;
            extra = (size + 3U) & ~3U;
            result.arrays[result.used++] = {
                .offset = static_cast<std::uint16_t>(cursor),
                .bytes = static_cast<std::uint16_t>(size),
                .count = static_cast<std::uint16_t>(count),
                .components = static_cast<std::uint8_t>(components),
                .lane_bytes = static_cast<std::uint8_t>(lane_bytes),
                .is_unsigned = (std::to_integer<unsigned>(word[1]) & 0x40U) != 0U,
            };
        }
        else if (command == 0x01U)
        {
            const auto cycle = std::to_integer<unsigned>(word[0]);
            const auto write = std::to_integer<unsigned>(word[1]);
            if ((write ? write : 256U) > (cycle ? cycle : 256U))
                return std::nullopt;
        }
        else if (command == 0x20U)
            extra = 4U;
        else if (command == 0x30U || command == 0x31U)
            extra = 16U;
        else if (command > 0x07U && command != 0x10U && command != 0x11U &&
                 command != 0x13U && command != 0x14U && command != 0x15U && command != 0x17U)
            return std::nullopt;
        if (extra > bytes.size() - cursor)
            return std::nullopt;
        cursor += extra;
    }
    if (result.used < 2U)
        return std::nullopt;
    return result;
}

struct Pairing
{
    bool paired = false;
    bool plus_two = false;
    struct Indices { std::size_t three, two; };
    std::optional<Indices> unique;
};

// The search is bounded by 110 short arrays. Never break ties using order.
[[nodiscard]] inline Pairing FindPairs(const Layout& layout, const std::uint8_t secondary) noexcept
{
    Pairing result;
    if (layout.used > layout.arrays.size())
        return result;
    std::size_t combinations = 0;
    for (std::size_t i = 0; i < layout.used; ++i)
    {
        const auto& a = layout.arrays[i];
        if (a.count < 3U)
            continue;
        for (std::size_t j = i + 1U; j < layout.used; ++j)
        {
            const auto& b = layout.arrays[j];
            if (a.count != b.count)
                continue;
            result.paired = true;
            result.plus_two |= a.count == secondary + 2U;
            if (a.lane_bytes != 2U || b.lane_bytes != 2U)
                continue;
            if (a.components == 3U && b.components == 2U)
                result.unique = Pairing::Indices{i, j};
            else if (a.components == 2U && b.components == 3U)
                result.unique = Pairing::Indices{j, i};
            else
                continue;
            ++combinations;
        }
    }
    if (combinations != 1U)
        result.unique.reset();
    return result;
}

// Decode into owned rows before the source buffer is recycled. No packing,
// axis conversion, normalization, register emulation or mesh role is assumed.
struct Row
{
    std::array<std::int32_t, 3> three{};
    std::array<std::int32_t, 2> two{};
};

struct Rows
{
    std::array<Row, kMaxElements> data{};
    std::size_t count = 0;
};

[[nodiscard]] inline std::optional<Rows> ReadRows(const std::span<const std::byte> bytes,
    const UnpackRange& three, const UnpackRange& two) noexcept
{
    const auto valid = [bytes](const UnpackRange& range, const unsigned components) {
        return range.components == components && range.lane_bytes == 2U &&
            range.bytes == range.count * components * 2U && range.offset <= bytes.size() &&
            range.bytes <= bytes.size() - range.offset;
    };
    if (bytes.size() > kMaxBytes || three.count < 3U || three.count > kMaxElements ||
        three.count != two.count || !valid(three, 3U) || !valid(two, 2U))
        return std::nullopt;
    const auto lane = [bytes](const UnpackRange& range, const std::size_t index) {
        const auto at = range.offset + index * 2U;
        const auto value = std::to_integer<std::int32_t>(bytes[at]) |
            (std::to_integer<std::int32_t>(bytes[at + 1U]) << 8);
        return range.is_unsigned || value < 32768 ? value : value - 65536;
    };
    Rows rows;
    rows.count = three.count;
    for (std::size_t i = 0; i < rows.count; ++i)
    {
        rows.data[i].three = {lane(three, i * 3U), lane(three, i * 3U + 1U),
            lane(three, i * 3U + 2U)};
        rows.data[i].two = {lane(two, i * 2U), lane(two, i * 2U + 1U)};
    }
    return rows;
}

// Decoded 16-bit lanes differ by at most 65535. The determinant can exceed
// 32 bits. Evaluate both arrays at the same three consecutive indices.
[[nodiscard]] inline bool HasSharedArea(const Rows& rows) noexcept
{
    if (rows.count > rows.data.size())
        return false;
    const auto area = [](const auto& a, const auto& b, const auto& c,
                          const std::size_t x, const std::size_t y) {
        const auto dx = static_cast<std::int64_t>(b[x]) - a[x];
        const auto dy = static_cast<std::int64_t>(b[y]) - a[y];
        return dx * (static_cast<std::int64_t>(c[y]) - a[y]) !=
               dy * (static_cast<std::int64_t>(c[x]) - a[x]);
    };
    for (std::size_t i = 2; i < rows.count; ++i)
    {
        const auto& a = rows.data[i - 2U];
        const auto& b = rows.data[i - 1U];
        const auto& c = rows.data[i];
        if (area(a.two, b.two, c.two, 0, 1) &&
            (area(a.three, b.three, c.three, 0, 1) ||
             area(a.three, b.three, c.three, 0, 2) ||
             area(a.three, b.three, c.three, 1, 2)))
            return true;
    }
    return false;
}

static_assert(sizeof(Layout) + sizeof(Rows) + sizeof(Pairing) < 8U * 1024U);
} // namespace omega::content::model_stream
