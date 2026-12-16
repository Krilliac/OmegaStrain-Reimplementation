#include "front_end.h"

#include "omega/debug/subsystem_entry_break.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <new>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::app
{
namespace
{
using Color = std::array<std::byte, 4U>;

constexpr std::uint32_t kChannelsPerPixel = 4U;
constexpr std::uint32_t kBorderPixels = 2U;
constexpr std::uint32_t kGlyphScale = 1U;
constexpr std::uint32_t kGlyphWidth = 3U;
constexpr std::uint32_t kGlyphHeight = 5U;
constexpr std::uint32_t kGlyphAdvance = 4U;

using GlyphRows = std::array<std::uint8_t, kGlyphHeight>;

struct Glyph
{
    char symbol;
    GlyphRows rows;
};

constexpr Glyph kFallbackGlyph{'?', {{0b110U, 0b001U, 0b010U, 0b000U, 0b010U}}};

constexpr Color kBackgroundColor{std::byte{8U}, std::byte{12U}, std::byte{24U}, std::byte{255U}};
constexpr Color kCyanColor{std::byte{112U}, std::byte{220U}, std::byte{255U}, std::byte{255U}};
constexpr Color kSlateColor{std::byte{28U}, std::byte{38U}, std::byte{58U}, std::byte{255U}};
constexpr Color kAmberColor{std::byte{255U}, std::byte{196U}, std::byte{64U}, std::byte{255U}};

// Project-authored 3x5 block masks. Each row's three mask bits are read
// left-to-right after integer promotion; no font or external glyph data is
// involved. This table is also the complete ASCII allow-list used by
// profile-label projection.
constexpr std::array<Glyph, 44U> kProjectGlyphs{{
    {'A', {{0b010U, 0b101U, 0b111U, 0b101U, 0b101U}}},
    {'B', {{0b110U, 0b101U, 0b110U, 0b101U, 0b110U}}},
    {'C', {{0b011U, 0b100U, 0b100U, 0b100U, 0b011U}}},
    {'D', {{0b110U, 0b101U, 0b101U, 0b101U, 0b110U}}},
    {'E', {{0b111U, 0b100U, 0b110U, 0b100U, 0b111U}}},
    {'F', {{0b111U, 0b100U, 0b110U, 0b100U, 0b100U}}},
    {'G', {{0b011U, 0b100U, 0b101U, 0b101U, 0b011U}}},
    {'H', {{0b101U, 0b101U, 0b111U, 0b101U, 0b101U}}},
    {'I', {{0b111U, 0b010U, 0b010U, 0b010U, 0b111U}}},
    {'J', {{0b001U, 0b001U, 0b001U, 0b101U, 0b010U}}},
    {'K', {{0b101U, 0b101U, 0b110U, 0b101U, 0b101U}}},
    {'L', {{0b100U, 0b100U, 0b100U, 0b100U, 0b111U}}},
    {'M', {{0b101U, 0b111U, 0b111U, 0b101U, 0b101U}}},
    {'N', {{0b101U, 0b111U, 0b111U, 0b111U, 0b101U}}},
    {'O', {{0b010U, 0b101U, 0b101U, 0b101U, 0b010U}}},
    {'P', {{0b110U, 0b101U, 0b110U, 0b100U, 0b100U}}},
    {'Q', {{0b010U, 0b101U, 0b101U, 0b111U, 0b011U}}},
    {'R', {{0b110U, 0b101U, 0b110U, 0b101U, 0b101U}}},
    {'S', {{0b011U, 0b100U, 0b010U, 0b001U, 0b110U}}},
    {'T', {{0b111U, 0b010U, 0b010U, 0b010U, 0b010U}}},
    {'U', {{0b101U, 0b101U, 0b101U, 0b101U, 0b111U}}},
    {'V', {{0b101U, 0b101U, 0b101U, 0b101U, 0b010U}}},
    {'W', {{0b101U, 0b101U, 0b101U, 0b111U, 0b101U}}},
    {'X', {{0b101U, 0b101U, 0b010U, 0b101U, 0b101U}}},
    {'Y', {{0b101U, 0b101U, 0b010U, 0b010U, 0b010U}}},
    {'Z', {{0b111U, 0b001U, 0b010U, 0b100U, 0b111U}}},
    {'0', {{0b111U, 0b101U, 0b101U, 0b101U, 0b111U}}},
    {'1', {{0b010U, 0b110U, 0b010U, 0b010U, 0b111U}}},
    {'2', {{0b110U, 0b001U, 0b010U, 0b100U, 0b111U}}},
    {'3', {{0b110U, 0b001U, 0b010U, 0b001U, 0b110U}}},
    {'4', {{0b101U, 0b101U, 0b111U, 0b001U, 0b001U}}},
    {'5', {{0b111U, 0b100U, 0b110U, 0b001U, 0b110U}}},
    {'6', {{0b011U, 0b100U, 0b110U, 0b101U, 0b010U}}},
    {'7', {{0b111U, 0b001U, 0b010U, 0b010U, 0b010U}}},
    {'8', {{0b010U, 0b101U, 0b010U, 0b101U, 0b010U}}},
    {'9', {{0b010U, 0b101U, 0b011U, 0b001U, 0b110U}}},
    {'/', {{0b001U, 0b001U, 0b010U, 0b100U, 0b100U}}},
    {'-', {{0b000U, 0b000U, 0b111U, 0b000U, 0b000U}}},
    {'.', {{0b000U, 0b000U, 0b000U, 0b000U, 0b010U}}},
    {'+', {{0b000U, 0b010U, 0b111U, 0b010U, 0b000U}}},
    {'>', {{0b100U, 0b010U, 0b001U, 0b010U, 0b100U}}},
    {'_', {{0b000U, 0b000U, 0b000U, 0b000U, 0b111U}}},
    kFallbackGlyph,
    {' ', {{0b000U, 0b000U, 0b000U, 0b000U, 0b000U}}},
}};

static_assert(kBorderPixels * 2U < kFrontEndImageWidth);
static_assert(kBorderPixels * 2U < kFrontEndImageHeight);

void SetPixel(runtime::DebugImage &image, const std::uint32_t x, const std::uint32_t y, const Color &color) noexcept
{
    const std::size_t offset = (static_cast<std::size_t>(y) * image.width + x) * color.size();
    for (std::size_t channel = 0U; channel < color.size(); ++channel)
        image.rgba8_pixels[offset + channel] = color[channel];
}

// Half-open integer rectangle. Every call below uses compile-time in-range
// coordinates.
void FillRectangle(runtime::DebugImage &image, const std::uint32_t left, const std::uint32_t top,
                   const std::uint32_t right, const std::uint32_t bottom, const Color &color) noexcept
{
    for (std::uint32_t y = top; y < bottom; ++y)
    {
        for (std::uint32_t x = left; x < right; ++x)
            SetPixel(image, x, y, color);
    }
}

void DrawGlyph(runtime::DebugImage &image, const GlyphRows &rows, const std::uint32_t origin_x,
               const std::uint32_t origin_y) noexcept
{
    for (std::uint32_t row = 0U; row < kGlyphHeight; ++row)
    {
        for (std::uint32_t column = 0U; column < kGlyphWidth; ++column)
        {
            const std::uint32_t bit = 1U << (kGlyphWidth - 1U - column);
            if ((static_cast<std::uint32_t>(rows[row]) & bit) == 0U)
                continue;

            const std::uint32_t left = origin_x + column * kGlyphScale;
            const std::uint32_t top = origin_y + row * kGlyphScale;
            FillRectangle(image, left, top, left + kGlyphScale, top + kGlyphScale, kCyanColor);
        }
    }
}

const GlyphRows &FindGlyph(const char symbol) noexcept
{
    for (const auto &glyph : kProjectGlyphs)
    {
        if (glyph.symbol == symbol)
            return glyph.rows;
    }
    return kFallbackGlyph.rows;
}

[[nodiscard]] bool IsSupportedProjectFontAscii(const char symbol) noexcept
{
    return std::ranges::any_of(kProjectGlyphs,
                               [symbol](const Glyph &glyph) noexcept { return glyph.symbol == symbol; });
}

void DrawText(runtime::DebugImage &image, const std::string_view label, const std::uint32_t origin_x,
              const std::uint32_t origin_y) noexcept
{
    for (std::size_t index = 0U; index < label.size(); ++index)
    {
        DrawGlyph(image, FindGlyph(label[index]), origin_x + static_cast<std::uint32_t>(index) * kGlyphAdvance,
                  origin_y);
    }
}

template <std::size_t Size>
void DrawLabel(runtime::DebugImage &image, const char (&label)[Size], const std::uint32_t origin_x,
               const std::uint32_t origin_y) noexcept
{
    static_assert(Size > 0U);
    DrawText(image, std::string_view(label, Size - 1U), origin_x, origin_y);
}

void DrawLabel(runtime::DebugImage &image, const FrontEndLabel &label, const std::uint32_t origin_x,
               const std::uint32_t origin_y) noexcept
{
    DrawText(image, std::string_view(label.cells.data(), std::min<std::size_t>(label.length, label.cells.size())),
             origin_x, origin_y);
}

void DrawUnsigned(runtime::DebugImage &image, const std::uint16_t value, const std::uint32_t origin_x,
                  const std::uint32_t origin_y) noexcept
{
    std::array<char, 5U> digits{};
    const auto converted = std::to_chars(digits.data(), digits.data() + digits.size(), value);
    if (converted.ec == std::errc{})
    {
        DrawText(image, std::string_view(digits.data(), static_cast<std::size_t>(converted.ptr - digits.data())),
                 origin_x, origin_y);
    }
}

[[nodiscard]] std::uint32_t DecodeUtf8Scalar(const std::string_view text, std::size_t &cursor) noexcept
{
    const auto *const bytes = reinterpret_cast<const unsigned char *>(text.data());
    const std::uint8_t first = bytes[cursor++];
    if (first <= 0x7fU)
        return first;

    std::size_t continuation_count = 0U;
    std::uint32_t scalar = 0U;
    std::uint32_t minimum = 0U;
    if (first >= 0xc2U && first <= 0xdfU)
    {
        continuation_count = 1U;
        scalar = first & 0x1fU;
        minimum = 0x80U;
    }
    else if (first >= 0xe0U && first <= 0xefU)
    {
        continuation_count = 2U;
        scalar = first & 0x0fU;
        minimum = 0x800U;
    }
    else if (first >= 0xf0U && first <= 0xf4U)
    {
        continuation_count = 3U;
        scalar = first & 0x07U;
        minimum = 0x10000U;
    }
    else
    {
        return 0xfffdU;
    }

    if (continuation_count > text.size() - cursor)
        return 0xfffdU;
    const std::size_t continuation_begin = cursor;
    for (std::size_t index = 0U; index < continuation_count; ++index)
    {
        const std::uint8_t next = bytes[cursor];
        if (next < 0x80U || next > 0xbfU)
        {
            cursor = continuation_begin;
            return 0xfffdU;
        }
        scalar = (scalar << 6U) | (next & 0x3fU);
        ++cursor;
    }
    if (scalar < minimum || scalar > 0x10ffffU || (scalar >= 0xd800U && scalar <= 0xdfffU))
    {
        cursor = continuation_begin;
        return 0xfffdU;
    }
    return scalar;
}

[[nodiscard]] FrontEndLabel ProjectLabel(const std::string_view text) noexcept
{
    FrontEndLabel result{};
    std::size_t cursor = 0U;
    while (cursor < text.size())
    {
        const std::uint32_t scalar = DecodeUtf8Scalar(text, cursor);
        if (result.length == result.cells.size())
        {
            result.truncated = true;
            break;
        }

        char cell = '?';
        if (scalar <= 0x7fU)
        {
            cell = static_cast<char>(scalar);
            if (cell >= 'a' && cell <= 'z')
                cell = static_cast<char>(cell - 'a' + 'A');
            if (!IsSupportedProjectFontAscii(cell))
                cell = '?';
        }
        result.cells[result.length++] = cell;
    }
    return result;
}

[[nodiscard]] runtime::DebugImage BuildDiagnosticCardBase()
{
    constexpr std::size_t output_bytes = static_cast<std::size_t>(kFrontEndImageWidth) *
                                         static_cast<std::size_t>(kFrontEndImageHeight) * kChannelsPerPixel;

    runtime::DebugImage image{
        .width = kFrontEndImageWidth,
        .height = kFrontEndImageHeight,
        .rgba8_pixels = std::vector<std::byte>(output_bytes),
    };

    FillRectangle(image, 0U, 0U, image.width, image.height, kBackgroundColor);

    // Fully opaque two-pixel frame.
    FillRectangle(image, 0U, 0U, image.width, kBorderPixels, kCyanColor);
    FillRectangle(image, 0U, image.height - kBorderPixels, image.width, image.height, kCyanColor);
    FillRectangle(image, 0U, kBorderPixels, kBorderPixels, image.height - kBorderPixels, kCyanColor);
    FillRectangle(image, image.width - kBorderPixels, kBorderPixels, image.width, image.height - kBorderPixels,
                  kCyanColor);
    return image;
}

void DrawOpenOmegaHeader(runtime::DebugImage &image) noexcept
{
    FillRectangle(image, 6U, 6U, 122U, 20U, kSlateColor);
    DrawLabel(image, "OPEN", 8U, 8U);
    DrawLabel(image, "OMEGA", 8U, 14U);
    FillRectangle(image, 36U, 10U, 116U, 16U, kAmberColor);
}

[[nodiscard]] std::size_t TopologyPayloadSize(const std::uint32_t width, const std::uint32_t height,
                                              const asset::TextureTransferElementEncoding encoding) noexcept
{
    const std::size_t area = static_cast<std::size_t>(width) * height;
    switch (encoding)
    {
    case asset::TextureTransferElementEncoding::Packed4:
        return area / 2U + area % 2U;
    case asset::TextureTransferElementEncoding::Packed8:
        return area;
    case asset::TextureTransferElementEncoding::Packed24:
        return area * 3U;
    case asset::TextureTransferElementEncoding::Packed32:
        return area * 4U;
    }
    return 0U;
}

[[nodiscard]] asset::TextureStoragePlaneIR MakeTopologyPlane(const asset::TextureTransferElementEncoding encoding,
                                                             const std::uint32_t width = 1U,
                                                             const std::uint32_t height = 1U)
{
    return asset::TextureStoragePlaneIR{
        .width = width,
        .height = height,
        .element_encoding = encoding,
        .bytes = std::vector<std::byte>(TopologyPayloadSize(width, height, encoding), std::byte{0x5aU}),
    };
}

[[nodiscard]] asset::TexturePaletteStorageIR MakeTopologyPalette(const std::uint32_t width, const std::uint32_t height)
{
    asset::TexturePaletteStorageIR palette{
        .width = width,
        .height = height,
        .entries = std::vector<std::array<std::byte, 4U>>(static_cast<std::size_t>(width) * height),
    };
    for (auto &entry : palette.entries)
    {
        entry = {std::byte{0x35U}, std::byte{0x71U}, std::byte{0xa4U}, std::byte{0xffU}};
    }
    return palette;
}

[[nodiscard]] asset::TextureStorageIR MakeProjectDiagnosticTopologyStorage()
{
    asset::TextureStorageBlockIR first{
        .planes =
            {
                MakeTopologyPlane(asset::TextureTransferElementEncoding::Packed4, 3U, 3U),
                MakeTopologyPlane(asset::TextureTransferElementEncoding::Packed8, 2U, 3U),
                MakeTopologyPlane(asset::TextureTransferElementEncoding::Packed24, 2U, 2U),
                MakeTopologyPlane(asset::TextureTransferElementEncoding::Packed32, 2U, 2U),
            },
        .palette = MakeTopologyPalette(2U, 2U),
    };
    asset::TextureStorageBlockIR second{
        .planes =
            {
                MakeTopologyPlane(asset::TextureTransferElementEncoding::Packed32),
                MakeTopologyPlane(asset::TextureTransferElementEncoding::Packed4, 3U, 1U),
            },
    };
    asset::TextureStorageBlockIR third{
        .planes =
            {
                MakeTopologyPlane(asset::TextureTransferElementEncoding::Packed8, 3U, 2U),
            },
        .palette = MakeTopologyPalette(1U, 2U),
    };
    return asset::TextureStorageIR{
        .width = 64U,
        .height = 32U,
        .sample_encoding = asset::TextureSampleEncoding::Indexed8,
        .blocks = {std::move(first), std::move(second), std::move(third)},
    };
}

[[nodiscard]] constexpr runtime::TextureStorageTopologyDebugImageError TopologyAllocationError() noexcept
{
    constexpr auto code = runtime::TextureStorageTopologyDebugImageErrorCode::AllocationFailed;
    return runtime::TextureStorageTopologyDebugImageError{
        .code = code,
        .message = runtime::TextureStorageTopologyDebugImageErrorMessage(code),
    };
}

void AppendBufferText(char *const dst, std::size_t &length, const std::size_t capacity,
                      const std::string_view text) noexcept
{
    const std::size_t available = length < capacity ? capacity - length : 0U;
    const std::size_t count = std::min<std::size_t>(text.size(), available);
    for (std::size_t index = 0U; index < count; ++index)
        dst[length++] = text[index];
}

void AppendClampedUnsigned(char *const dst, std::size_t &length, const std::size_t capacity,
                           const std::uint64_t value, const std::uint64_t maximum) noexcept
{
    const std::uint64_t clamped = std::min<std::uint64_t>(value, maximum);
    std::array<char, 20U> digits{};
    const auto converted = std::to_chars(digits.data(), digits.data() + digits.size(), clamped);
    if (converted.ec == std::errc{})
    {
        AppendBufferText(dst, length, capacity,
                         std::string_view(digits.data(), static_cast<std::size_t>(converted.ptr - digits.data())));
    }
}

[[nodiscard]] std::string_view InteractiveControlActionLabel(const runtime::LogicalInputAction action) noexcept
{
    switch (action)
    {
    case runtime::LogicalInputAction::MoveForward:
        return "MOVE FORWARD";
    case runtime::LogicalInputAction::MoveBack:
        return "MOVE BACK";
    case runtime::LogicalInputAction::MoveLeft:
        return "MOVE LEFT";
    case runtime::LogicalInputAction::MoveRight:
        return "MOVE RIGHT";
    case runtime::LogicalInputAction::PrimaryFire:
        return "PRIMARY FIRE";
    case runtime::LogicalInputAction::SecondaryTarget:
        return "SECOND TARGET";
    case runtime::LogicalInputAction::CancelBack:
        return "CANCEL BACK";
    case runtime::LogicalInputAction::Confirm:
        return "CONFIRM";
    case runtime::LogicalInputAction::ToggleCamera:
        return "TOGGLE CAMERA";
    case runtime::LogicalInputAction::NextPage:
        return "NEXT PAGE";
    case runtime::LogicalInputAction::PrevPage:
        return "PREV PAGE";
    case runtime::LogicalInputAction::ToggleWireframe:
        return "WIREFRAME";
    case runtime::LogicalInputAction::PauseQuit:
        return "PAUSE QUIT";
    }
    return "UNKNOWN";
}

[[nodiscard]] std::string_view InteractiveControlBindingToken(const runtime::NeutralControlBinding binding) noexcept
{
    if (!binding.IsBound())
    {
        return (binding.device == runtime::NeutralControlDevice::Unbound && binding.code == 0U)
                   ? std::string_view{"UNBOUND"}
                   : std::string_view{"INVALID"};
    }

    switch (binding.device)
    {
    case runtime::NeutralControlDevice::Unbound:
        return "UNBOUND";
    case runtime::NeutralControlDevice::Keyboard:
        switch (static_cast<runtime::NeutralKeyCode>(binding.code))
        {
        case runtime::NeutralKeyCode::None:
            return "INVALID";
        case runtime::NeutralKeyCode::W:
            return "KEY W";
        case runtime::NeutralKeyCode::A:
            return "KEY A";
        case runtime::NeutralKeyCode::S:
            return "KEY S";
        case runtime::NeutralKeyCode::D:
            return "KEY D";
        case runtime::NeutralKeyCode::Q:
            return "KEY Q";
        case runtime::NeutralKeyCode::E:
            return "KEY E";
        case runtime::NeutralKeyCode::R:
            return "KEY R";
        case runtime::NeutralKeyCode::F:
            return "KEY F";
        case runtime::NeutralKeyCode::V:
            return "KEY V";
        case runtime::NeutralKeyCode::Up:
            return "KEY UP";
        case runtime::NeutralKeyCode::Down:
            return "KEY DOWN";
        case runtime::NeutralKeyCode::Left:
            return "KEY LEFT";
        case runtime::NeutralKeyCode::Right:
            return "KEY RIGHT";
        case runtime::NeutralKeyCode::Space:
            return "KEY SPACE";
        case runtime::NeutralKeyCode::Enter:
            return "KEY ENTER";
        case runtime::NeutralKeyCode::Escape:
            return "KEY ESC";
        case runtime::NeutralKeyCode::Backspace:
            return "KEY BKSP";
        case runtime::NeutralKeyCode::Tab:
            return "KEY TAB";
        case runtime::NeutralKeyCode::LeftShift:
            return "KEY LSHIFT";
        case runtime::NeutralKeyCode::LeftCtrl:
            return "KEY LCTRL";
        case runtime::NeutralKeyCode::BracketLeft:
            return "KEY LBRK";
        case runtime::NeutralKeyCode::BracketRight:
            return "KEY RBRK";
        case runtime::NeutralKeyCode::PageUp:
            return "KEY PGUP";
        case runtime::NeutralKeyCode::PageDown:
            return "KEY PGDN";
        case runtime::NeutralKeyCode::Key0:
            return "KEY 0";
        case runtime::NeutralKeyCode::Key1:
            return "KEY 1";
        case runtime::NeutralKeyCode::Key2:
            return "KEY 2";
        }
        return "INVALID";
    case runtime::NeutralControlDevice::MouseButton:
        switch (static_cast<runtime::NeutralMouseButton>(binding.code))
        {
        case runtime::NeutralMouseButton::None:
            return "INVALID";
        case runtime::NeutralMouseButton::Left:
            return "MOUSE L";
        case runtime::NeutralMouseButton::Right:
            return "MOUSE R";
        case runtime::NeutralMouseButton::Middle:
            return "MOUSE M";
        case runtime::NeutralMouseButton::X1:
            return "MOUSE X1";
        case runtime::NeutralMouseButton::X2:
            return "MOUSE X2";
        }
        return "INVALID";
    case runtime::NeutralControlDevice::GamepadButton:
        switch (static_cast<runtime::NeutralGamepadButton>(binding.code))
        {
        case runtime::NeutralGamepadButton::None:
            return "INVALID";
        case runtime::NeutralGamepadButton::South:
            return "GP SOUTH";
        case runtime::NeutralGamepadButton::East:
            return "GP EAST";
        case runtime::NeutralGamepadButton::West:
            return "GP WEST";
        case runtime::NeutralGamepadButton::North:
            return "GP NORTH";
        case runtime::NeutralGamepadButton::LeftShoulder:
            return "GP LB";
        case runtime::NeutralGamepadButton::RightShoulder:
            return "GP RB";
        case runtime::NeutralGamepadButton::LeftTrigger:
            return "GP LT";
        case runtime::NeutralGamepadButton::RightTrigger:
            return "GP RT";
        case runtime::NeutralGamepadButton::Back:
            return "GP BACK";
        case runtime::NeutralGamepadButton::Start:
            return "GP START";
        case runtime::NeutralGamepadButton::DpadUp:
            return "GP UP";
        case runtime::NeutralGamepadButton::DpadDown:
            return "GP DOWN";
        case runtime::NeutralGamepadButton::DpadLeft:
            return "GP LEFT";
        case runtime::NeutralGamepadButton::DpadRight:
            return "GP RIGHT";
        case runtime::NeutralGamepadButton::LeftStick:
            return "GP LS";
        case runtime::NeutralGamepadButton::RightStick:
            return "GP RS";
        }
        return "INVALID";
    }
    return "INVALID";
}
} // namespace

std::expected<FrontEndStartupModel, FrontEndModelError> MakeFrontEndStartupModel(
    const std::span<const profiles::ProfileSummary> summaries) noexcept
{
    OMEGA_DEBUG_BREAK_SUBSYSTEM_ENTRY("omega_app_core");
    if (summaries.size() > kFrontEndMaximumProfiles)
        return std::unexpected(FrontEndModelError::TooManyProfiles);

    for (std::size_t index = 1U; index < summaries.size(); ++index)
    {
        if (!(summaries[index - 1U].id < summaries[index].id))
            return std::unexpected(FrontEndModelError::UnsortedProfiles);
    }

    FrontEndStartupModel model{
        .total_profiles = static_cast<std::uint16_t>(summaries.size()),
        .visible_profiles =
            static_cast<std::uint8_t>(std::min<std::size_t>(summaries.size(), kFrontEndVisibleProfiles)),
    };
    for (std::size_t index = 0U; index < model.visible_profiles; ++index)
    {
        model.profiles[index] = FrontEndProfile{
            .id = summaries[index].id,
            .label = ProjectLabel(summaries[index].metadata.display_name),
        };
    }
    return model;
}

std::expected<FrontEndCharacterStartupModel, FrontEndModelError> MakeFrontEndCharacterStartupModel(
    const std::span<const profiles::CharacterSummary> summaries) noexcept
{
    if (summaries.size() > kFrontEndMaximumCharacters)
        return std::unexpected(FrontEndModelError::TooManyCharacters);

    for (std::size_t index = 1U; index < summaries.size(); ++index)
    {
        if (!(summaries[index - 1U].id < summaries[index].id))
            return std::unexpected(FrontEndModelError::UnsortedCharacters);
    }

    FrontEndCharacterStartupModel model{
        .total_characters = static_cast<std::uint16_t>(summaries.size()),
        .visible_characters =
            static_cast<std::uint8_t>(std::min<std::size_t>(summaries.size(), kFrontEndVisibleCharacters)),
    };
    for (std::size_t index = 0U; index < model.visible_characters; ++index)
    {
        model.characters[index] = FrontEndCharacter{
            .id = summaries[index].id,
            .label = ProjectLabel(summaries[index].metadata.display_name),
        };
    }
    return model;
}

runtime::DebugImage BuildProjectFrontEndMainImage(const runtime::ContentStartupStage content_stage,
                                                  const std::uint16_t profile_count)
{
    runtime::DebugImage image = BuildDiagnosticCardBase();

    DrawOpenOmegaHeader(image);
    DrawLabel(image, "BRIEFING ROOM", 56U, 11U);
    DrawLabel(image, "CONTENT", 8U, 22U);
    switch (content_stage)
    {
    case runtime::ContentStartupStage::DataMounted:
        DrawLabel(image, "DATA", 40U, 22U);
        break;
    case runtime::ContentStartupStage::LevelContent:
        DrawLabel(image, "LEVEL", 40U, 22U);
        break;
    case runtime::ContentStartupStage::NoContent:
    default:
        DrawLabel(image, "NONE", 40U, 22U);
        break;
    }
    DrawLabel(image, "PROFILES", 68U, 22U);
    DrawUnsigned(image, profile_count, 104U, 22U);

    constexpr std::array row_tops{28U, 38U, 48U, 58U};
    constexpr std::array<std::string_view, kFrontEndMainRowCount> row_labels{"MISSION SELECT", "PROFILES", "CONTROLS",
                                                                             "ASSET TOPOLOGY"};
    for (std::size_t row = 0U; row < row_tops.size(); ++row)
    {
        FillRectangle(image, 8U, row_tops[row], 120U, row_tops[row] + 8U, kSlateColor);
        FillRectangle(image, 8U, row_tops[row], 12U, row_tops[row] + 8U, kCyanColor);
        DrawText(image, row_labels[row], 16U, row_tops[row] + 1U);
    }

    return image;
}

runtime::DebugImage BuildProjectFrontEndProfilesImage(const FrontEndStartupModel &profiles,
                                                      const FrontEndCapabilities capabilities)
{
    runtime::DebugImage image = BuildDiagnosticCardBase();
    DrawOpenOmegaHeader(image);
    DrawLabel(image, "NATIVE PROFILES", 38U, 11U);

    FillRectangle(image, 8U, 24U, 120U, 57U, kSlateColor);
    if (profiles.visible_profiles == 0U || profiles.total_profiles == 0U)
    {
        if (capabilities.can_create_first_profile)
        {
            DrawLabel(image, "CREATE PROFILE", 16U, 32U);
            DrawText(image, kFrontEndFirstProfileDisplayName, 16U, 42U);
        }
        else
        {
            DrawLabel(image, "NO NATIVE PROFILES", 28U, 38U);
        }
    }
    else
    {
        constexpr std::array label_rows{28U, 38U, 48U};
        const std::size_t visible = std::min<std::size_t>(profiles.visible_profiles, kFrontEndVisibleProfiles);
        for (std::size_t index = 0U; index < visible; ++index)
        {
            DrawLabel(image, profiles.profiles[index].label, 16U, label_rows[index]);
            if (profiles.profiles[index].label.truncated)
                DrawLabel(image, ">", 113U, label_rows[index]);
        }
    }

    FillRectangle(image, 8U, 59U, 120U, 68U, kSlateColor);
    if (profiles.visible_profiles == 0U || profiles.total_profiles == 0U)
    {
        if (capabilities.can_create_first_profile)
            DrawLabel(image, "F1/ENTER CREATE", 12U, 61U);
        else
            DrawLabel(image, "F1/ENTER RETURN", 12U, 61U);
    }
    else if (profiles.total_profiles > profiles.visible_profiles)
    {
        DrawLabel(image, "+", 12U, 61U);
        DrawUnsigned(image, static_cast<std::uint16_t>(profiles.total_profiles - profiles.visible_profiles), 16U, 61U);
        DrawLabel(image, " MORE", 32U, 61U);
        DrawLabel(image, "SELECT", 88U, 61U);
    }
    else
    {
        DrawLabel(image, "F1/ENTER SELECT", 12U, 61U);
    }
    return image;
}

runtime::DebugImage BuildProjectFrontEndCharactersImage(const FrontEndCharacterStartupModel &characters,
                                                        const FrontEndCapabilities capabilities)
{
    runtime::DebugImage image = BuildDiagnosticCardBase();
    DrawOpenOmegaHeader(image);
    DrawLabel(image, "NATIVE CHARACTERS", 30U, 11U);

    FillRectangle(image, 8U, 24U, 120U, 57U, kSlateColor);
    if (characters.visible_characters == 0U || characters.total_characters == 0U)
    {
        if (capabilities.can_create_first_character)
        {
            DrawLabel(image, "CREATE CHARACTER", 16U, 32U);
            DrawText(image, kFrontEndFirstCharacterDisplayName, 16U, 42U);
        }
        else
        {
            DrawLabel(image, "NO NATIVE CHARACTERS", 20U, 38U);
        }
    }
    else
    {
        constexpr std::array label_rows{28U, 38U, 48U};
        const std::size_t visible = std::min<std::size_t>(characters.visible_characters, kFrontEndVisibleCharacters);
        for (std::size_t index = 0U; index < visible; ++index)
        {
            DrawLabel(image, characters.characters[index].label, 16U, label_rows[index]);
            if (characters.characters[index].label.truncated)
                DrawLabel(image, ">", 113U, label_rows[index]);
        }
    }

    FillRectangle(image, 8U, 59U, 120U, 68U, kSlateColor);
    if (characters.visible_characters == 0U || characters.total_characters == 0U)
    {
        if (capabilities.can_create_first_character)
            DrawLabel(image, "F1/ENTER CREATE", 12U, 61U);
        else
            DrawLabel(image, "BACKSPACE RETURN", 12U, 61U);
    }
    else if (characters.total_characters > characters.visible_characters)
    {
        DrawLabel(image, "+", 12U, 61U);
        DrawUnsigned(image, static_cast<std::uint16_t>(characters.total_characters - characters.visible_characters),
                     16U, 61U);
        DrawLabel(image, " MORE", 32U, 61U);
        DrawLabel(image, "SELECT", 88U, 61U);
    }
    else
    {
        DrawLabel(image, "F1/ENTER SELECT", 12U, 61U);
    }
    return image;
}

runtime::DebugImage BuildProjectFrontEndDiagnosticPlayImage()
{
    runtime::DebugImage image = BuildDiagnosticCardBase();

    DrawOpenOmegaHeader(image);
    DrawLabel(image, "DIAGNOSTIC PLAY", 34U, 24U);

    FillRectangle(image, 8U, 34U, 120U, 52U, kSlateColor);
    DrawLabel(image, "NO LEVEL IMAGE", 36U, 40U);

    FillRectangle(image, 8U, 56U, 120U, 68U, kSlateColor);
    DrawLabel(image, "ENTER/F1 MENU", 12U, 59U);
    DrawLabel(image, "F10 QUIT", 86U, 59U);
    return image;
}

runtime::DebugImage BuildProjectFrontEndControlsImage()
{
    runtime::DebugImage image = BuildDiagnosticCardBase();

    DrawOpenOmegaHeader(image);
    DrawLabel(image, "CONTROLS", 42U, 11U);

    FillRectangle(image, 8U, 24U, 120U, 52U, kSlateColor);
    DrawLabel(image, "WASD/ARROWS MOVE/NAV", 12U, 25U);
    DrawLabel(image, "ENTER/SPACE/LMB SELECT", 12U, 32U);
    DrawLabel(image, "ESC/BKSP/RMB BACK", 12U, 39U);
    DrawLabel(image, "F10 QUIT", 12U, 46U);

    FillRectangle(image, 8U, 54U, 120U, 68U, kSlateColor);
    DrawLabel(image, "LMB/SPACE FIRE", 12U, 55U);
    DrawLabel(image, "T/RMB TARGET", 12U, 62U);
    return image;
}

std::expected<runtime::DebugImage, runtime::TextureStorageTopologyDebugImageError>
BuildProjectFrontEndAssetTopologyImage()
{
    try
    {
        const asset::TextureStorageIR storage = MakeProjectDiagnosticTopologyStorage();
        return runtime::BuildTextureStorageTopologyDebugImage(storage);
    }
    catch (const std::bad_alloc &)
    {
        return std::unexpected(TopologyAllocationError());
    }
    catch (const std::length_error &)
    {
        return std::unexpected(TopologyAllocationError());
    }
}

runtime::DebugImage BuildProjectFrontEndBriefingSummaryImage(const profiles::CampaignSummary &summary,
                                                             const std::string_view selected_scene_label,
                                                             const bool scene_unlocked)
{
    runtime::DebugImage image = BuildDiagnosticCardBase();

    DrawOpenOmegaHeader(image);
    DrawLabel(image, "BRIEFING", 42U, 11U);

    // Campaign summary panel: max 26 chars at x=12 -> 12 + 26 * 4 = 116 <= 120.
    FillRectangle(image, 8U, 23U, 120U, 40U, kSlateColor);
    {
        constexpr std::size_t kSummaryLineCapacity = 26U;
        std::array<char, kSummaryLineCapacity> done_line{};
        std::size_t done_length = 0U;
        AppendBufferText(done_line.data(), done_length, done_line.size(), "DONE ");
        AppendClampedUnsigned(done_line.data(), done_length, done_line.size(), summary.completed_missions, 9999U);
        AppendBufferText(done_line.data(), done_length, done_line.size(), "/");
        AppendClampedUnsigned(done_line.data(), done_length, done_line.size(), summary.total_missions_recorded, 9999U);
        DrawText(image, std::string_view(done_line.data(), done_length), 12U, 25U);

        std::array<char, kSummaryLineCapacity> stats_line{};
        std::size_t stats_length = 0U;
        AppendBufferText(stats_line.data(), stats_length, stats_line.size(), "OBJ ");
        AppendClampedUnsigned(stats_line.data(), stats_length, stats_line.size(), summary.total_objectives_completed,
                              9999U);
        AppendBufferText(stats_line.data(), stats_length, stats_line.size(), " SCR ");
        AppendClampedUnsigned(stats_line.data(), stats_length, stats_line.size(), summary.total_best_score,
                              9'999'999U);
        DrawText(image, std::string_view(stats_line.data(), stats_length), 12U, 33U);
    }

    // Selected scene panel: projected label has <= 24 cells -> 14 + 24 * 4 = 110 <= 120.
    FillRectangle(image, 8U, 42U, 120U, 56U, kSlateColor);
    FillRectangle(image, 8U, 42U, 11U, 56U, scene_unlocked ? kAmberColor : kCyanColor);
    const FrontEndLabel projected = ProjectLabel(selected_scene_label);
    if (projected.length == 0U)
    {
        DrawLabel(image, "NO SCENE", 14U, 47U);
    }
    else
    {
        DrawLabel(image, projected, 14U, 47U);
        if (projected.truncated)
            DrawLabel(image, ">", 113U, 47U);
    }

    // Bottom status & unlock badge panel: READY (5 chars) or LOCKED (6 chars) at x=92 -> 92 + 24 = 116 <= 120.
    FillRectangle(image, 8U, 58U, 120U, 68U, kSlateColor);
    DrawLabel(image, "DEPLOY", 12U, 61U);
    FillRectangle(image, 84U, 59U, 88U, 67U, scene_unlocked ? kAmberColor : kBackgroundColor);
    if (scene_unlocked)
        DrawLabel(image, "READY", 92U, 61U);
    else
        DrawLabel(image, "LOCKED", 92U, 61U);

    return image;
}

runtime::DebugImage BuildProjectFrontEndInteractiveControlsImage(const runtime::InputBindingProfile &profile,
                                                                 const std::size_t selected_action_index,
                                                                 const bool dirty_unsaved)
{
    constexpr std::size_t kVisibleRows = 3U;
    static_assert(runtime::kLogicalInputActionCount >= kVisibleRows);

    runtime::DebugImage image = BuildDiagnosticCardBase();

    DrawOpenOmegaHeader(image);
    DrawLabel(image, "CONTROLS", 42U, 11U);

    const std::size_t clamped_selected =
        std::min<std::size_t>(selected_action_index, runtime::kLogicalInputActionCount - 1U);
    std::size_t window_start = 0U;
    if (clamped_selected == 0U)
        window_start = 0U;
    else if (clamped_selected + 1U >= runtime::kLogicalInputActionCount)
        window_start = runtime::kLogicalInputActionCount - kVisibleRows;
    else
        window_start = clamped_selected - 1U;

    constexpr std::array<std::uint32_t, kVisibleRows> row_tops{24U, 35U, 46U};
    for (std::size_t row = 0U; row < kVisibleRows; ++row)
    {
        const std::size_t action_index = window_start + row;
        const bool is_selected = (action_index == clamped_selected);
        const std::uint32_t top = row_tops[row];

        FillRectangle(image, 8U, top, 120U, top + 9U, kSlateColor);
        FillRectangle(image, 8U, top, 12U, top + 9U, is_selected ? kAmberColor : kCyanColor);
        if (is_selected)
            FillRectangle(image, 8U, top + 8U, 120U, top + 9U, kAmberColor);

        const auto action = static_cast<runtime::LogicalInputAction>(action_index);
        // Max action label is 13 chars -> 14 + 13 * 4 = 66 < 76.
        DrawText(image, InteractiveControlActionLabel(action), 14U, top + 2U);
        // Max binding token is 10 chars -> 76 + 10 * 4 = 116 <= 120.
        DrawText(image, InteractiveControlBindingToken(profile.actions[action_index].primary), 76U, top + 2U);
    }

    // Bottom persistence status bar: "UNSAVED - F8 SAVE" is 17 chars -> 16 + 68 = 84 < 96;
    // row counter "<1..13>/13" is <= 5 chars -> 96 + 20 = 116 <= 120.
    FillRectangle(image, 8U, 57U, 120U, 68U, kSlateColor);
    FillRectangle(image, 8U, 57U, 12U, 68U, dirty_unsaved ? kAmberColor : kCyanColor);
    if (dirty_unsaved)
        DrawLabel(image, "UNSAVED - F8 SAVE", 16U, 60U);
    else
        DrawLabel(image, "SAVED", 16U, 60U);

    std::array<char, 8U> index_badge{};
    std::size_t index_length = 0U;
    AppendClampedUnsigned(index_badge.data(), index_length, index_badge.size(),
                          static_cast<std::uint64_t>(clamped_selected + 1U),
                          static_cast<std::uint64_t>(runtime::kLogicalInputActionCount));
    AppendBufferText(index_badge.data(), index_length, index_badge.size(), "/");
    AppendClampedUnsigned(index_badge.data(), index_length, index_badge.size(),
                          static_cast<std::uint64_t>(runtime::kLogicalInputActionCount),
                          static_cast<std::uint64_t>(runtime::kLogicalInputActionCount));
    DrawText(image, std::string_view(index_badge.data(), index_length), 96U, 60U);

    return image;
}
} // namespace omega::app
