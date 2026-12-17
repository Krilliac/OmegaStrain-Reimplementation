#include "model_stream_reader.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>

namespace
{
using namespace omega::content::model_stream;

int failures = 0;

void Check(const bool value, const char* message)
{
    if (!value)
    {
        ++failures;
        std::cerr << "FAILED: " << message << '\n';
    }
}

void TestBounds()
{
    // Fill the complete 55-block payload with minimum-size scalar commands.
    std::array<std::byte, 880> full{};
    for (std::size_t i = 0; i < full.size(); i += 8U)
    {
        full[i + 2U] = std::byte{1};
        full[i + 3U] = std::byte{0x62};
        full[i + 7U] = std::byte{0xFF}; // inline alignment, never a command
    }
    const auto layout = ReadLayout(full);
    Check(layout && layout->used == 110U && layout->arrays[109].offset == 876U &&
              layout->arrays[109].bytes == 1U,
        "exact command capacity, offsets and unpadded sizes");
    Check(!ReadLayout(std::span{full}.first(879U)), "truncated last padding invalidates the walk");
    std::array<std::byte, 884> extra{};
    std::copy(full.begin(), full.end(), extra.begin());
    Check(!ReadLayout(extra), "overlong input with otherwise valid trailing NOP is rejected");
    Check(!ReadLayout({}), "empty input cannot produce a layout");
    std::array<std::byte, 520> zero{};
    zero[3] = zero[263] = std::byte{0xE2};
    const auto normalized = ReadLayout(zero);
    Check(normalized && normalized->used == 2U && normalized->arrays[0].count == 256U &&
              normalized->arrays[1].offset == 264U && normalized->arrays[1].bytes == 256U &&
              FindPairs(*normalized, 1U).paired,
        "zero field means 256, with no wrapping in the paired count");
}

void TestRows()
{
    std::array<std::byte, 64> bytes{};
    bytes[2] = bytes[26] = std::byte{3};
    bytes[3] = std::byte{0xE9}; // 3x16 signed, interrupt set
    bytes[25] = std::byte{0x40};
    bytes[27] = std::byte{0x65}; // 2x16 unsigned
    bytes[22] = bytes[23] = std::byte{0xFF}; // padding after 18 bytes
    const auto store = [&](const std::size_t at, const unsigned value) {
        bytes[at] = static_cast<std::byte>(value & 0xFFU);
        bytes[at + 1U] = static_cast<std::byte>(value >> 8U);
    };
    store(4U, 0x8000U);
    store(6U, 0xFFFFU);
    store(8U, 0x7FFFU);
    store(20U, 0x8123U);
    store(28U, 0x8000U);
    store(30U, 0xFFFFU);
    store(38U, 0x1234U);
    const auto layout = ReadLayout(bytes);
    Check(layout && layout->used == 2U, "two complete UNPACKs");
    if (!layout || layout->used != 2U)
        return;
    const auto a = layout->arrays[0];
    const auto b = layout->arrays[1];
    Check(a.offset == 4U && a.bytes == 18U && !a.is_unsigned &&
              b.offset == 28U && b.bytes == 12U && b.is_unsigned,
        "offsets, padding and sign flags are independent");
    const auto rows = ReadRows(bytes, a, b);
    bytes.fill(std::byte{0});
    Check(rows && rows->count == 3U &&
              rows->data[0].three == std::array<std::int32_t, 3>{-32768, -1, 32767} &&
              rows->data[0].two == std::array<std::int32_t, 2>{32768, 65535} &&
              rows->data[2].three[2] == -32477 && rows->data[2].two[1] == 4660,
        "first and last signed and unsigned lanes survive source reuse");
    Check(!ReadRows(std::span{bytes}.first(39U), a, b), "missing final byte rejects both arrays");
    auto invalid = a;
    invalid.offset = 65535U;
    Check(!ReadRows(bytes, invalid, b), "invalid offset is rejected before indexing");
    invalid = a;
    ++invalid.bytes;
    Check(!ReadRows(bytes, invalid, b), "padding cannot become data");
    Check(!ReadRows(bytes, b, a), "swapped shapes cannot be decoded as ordered rows");
}
} // namespace

int main()
{
    TestBounds();
    TestRows();
    return failures == 0 ? 0 : 1;
}
