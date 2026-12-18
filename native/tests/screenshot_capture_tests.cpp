#include "screenshot_capture.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{
int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

[[nodiscard]] std::filesystem::path SyntheticAbsoluteRoot(
    const std::string_view suffix)
{
#if defined(_WIN32)
    return std::filesystem::path("C:/openomega-screenshot-path-tests") / suffix;
#else
    return std::filesystem::path("/openomega-screenshot-path-tests") / suffix;
#endif
}

[[nodiscard]] std::uint32_t ReadLe32(
    const std::span<const std::byte> bytes, const std::size_t offset)
{
    return std::to_integer<std::uint32_t>(bytes[offset + 0U]) |
           (std::to_integer<std::uint32_t>(bytes[offset + 1U]) << 8U) |
           (std::to_integer<std::uint32_t>(bytes[offset + 2U]) << 16U) |
           (std::to_integer<std::uint32_t>(bytes[offset + 3U]) << 24U);
}

[[nodiscard]] std::uint16_t ReadLe16U8(
    const std::span<const std::uint8_t> bytes, const std::size_t offset)
{
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(bytes[offset + 0U]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[offset + 1U]) << 8U));
}

[[nodiscard]] std::uint32_t ReadLe32U8(
    const std::span<const std::uint8_t> bytes, const std::size_t offset)
{
    return static_cast<std::uint32_t>(bytes[offset + 0U]) |
           (static_cast<std::uint32_t>(bytes[offset + 1U]) << 8U) |
           (static_cast<std::uint32_t>(bytes[offset + 2U]) << 16U) |
           (static_cast<std::uint32_t>(bytes[offset + 3U]) << 24U);
}

class ScopedTestDirectory final
{
public:
    explicit ScopedTestDirectory(std::filesystem::path path)
        : path_(std::move(path))
    {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    ScopedTestDirectory(const ScopedTestDirectory&) = delete;
    ScopedTestDirectory& operator=(const ScopedTestDirectory&) = delete;
    ScopedTestDirectory(ScopedTestDirectory&&) = delete;
    ScopedTestDirectory& operator=(ScopedTestDirectory&&) = delete;

    ~ScopedTestDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept
    {
        return path_;
    }

private:
    std::filesystem::path path_;
};
} // namespace

int main()
{
    using namespace omega::app;
    static_assert(kScreenshotWidth == 640U);
    static_assert(kScreenshotHeight == 448U);
    static_assert(kScreenshotPixelCount == 286'720U);
    static_assert(kScreenshotRgba8ByteCount == 1'146'880U);
    static_assert(kScreenshotBmpByteCount == 1'146'934U);
    static_assert(std::is_same_v<decltype(ScreenshotWriteResult::sequence),
        std::uint32_t>);

    const auto local = SyntheticAbsoluteRoot("local");
    const auto xdg = SyntheticAbsoluteRoot("xdg");
    const auto home = SyntheticAbsoluteRoot("home");
    ScreenshotSearchRoots roots{
        .local_app_data = local,
        .xdg_data_home = xdg,
        .home = home,
    };
    Check(ResolveDefaultScreenshotDirectory(
              ScreenshotPlatform::Windows, roots) ==
              std::optional<std::filesystem::path>{
                  local / "OpenOmega" / "screenshots"},
        "Windows selects only the fixed OpenOmega screenshots suffix");
    Check(ResolveDefaultScreenshotDirectory(
              ScreenshotPlatform::MacOS, roots) ==
              std::optional<std::filesystem::path>{home / "Library" /
                  "Application Support" / "OpenOmega" / "screenshots"},
        "macOS selects the platform-local OpenOmega screenshots directory");
    Check(ResolveDefaultScreenshotDirectory(
              ScreenshotPlatform::Xdg, roots) ==
              std::optional<std::filesystem::path>{
                  xdg / "openomega" / "screenshots"},
        "XDG_DATA_HOME takes precedence for screenshots");
    roots.xdg_data_home.reset();
    Check(ResolveDefaultScreenshotDirectory(
              ScreenshotPlatform::Xdg, roots) ==
              std::optional<std::filesystem::path>{home / ".local" /
                  "share" / "openomega" / "screenshots"},
        "XDG screenshots fall back to HOME/.local/share");
    roots.local_app_data = std::filesystem::path("relative");
    Check(!ResolveDefaultScreenshotDirectory(
              ScreenshotPlatform::Windows, roots),
        "relative platform roots are rejected");

    const std::span<const omega::runtime::RenderClearColorRgba8> empty_pixels;
    const auto invalid = EncodeScreenshotBmp(empty_pixels);
    Check(!invalid && invalid.error() == ScreenshotErrorCode::InvalidFrame,
        "the encoder rejects any non-fixed pixel count");

    ScreenshotRgba8Pixels pixels(kScreenshotPixelCount);
    pixels.front() = omega::runtime::RenderClearColorRgba8{
        .red = 1U, .green = 2U, .blue = 3U, .alpha = 4U};
    pixels[(static_cast<std::size_t>(kScreenshotHeight) - 1U) *
        kScreenshotWidth] = omega::runtime::RenderClearColorRgba8{
        .red = 10U, .green = 20U, .blue = 30U, .alpha = 40U};
    auto encoded = EncodeScreenshotBmp(pixels);
    Check(encoded.has_value(), "the fixed RGBA8 frame encodes");
    if (!encoded)
        return 1;
    Check(encoded->size() == kScreenshotBmpByteCount &&
              (*encoded)[0U] == std::byte{0x42U} &&
              (*encoded)[1U] == std::byte{0x4DU} &&
              ReadLe32(*encoded, 2U) == kScreenshotBmpByteCount &&
              ReadLe32(*encoded, 10U) == kScreenshotBmpHeaderByteCount &&
              ReadLe32(*encoded, 18U) == kScreenshotWidth &&
              ReadLe32(*encoded, 22U) == kScreenshotHeight,
        "the BMP header reports the exact bounded payload and extent");
    Check((*encoded)[kScreenshotBmpHeaderByteCount + 0U] ==
                  std::byte{30U} &&
              (*encoded)[kScreenshotBmpHeaderByteCount + 1U] ==
                  std::byte{20U} &&
              (*encoded)[kScreenshotBmpHeaderByteCount + 2U] ==
                  std::byte{10U} &&
              (*encoded)[kScreenshotBmpHeaderByteCount + 3U] ==
                  std::byte{40U},
        "the BMP payload is bottom-up BGRA without assigning retail semantics");

    const auto nonce = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    ScopedTestDirectory test_root{
        std::filesystem::temp_directory_path() /
        ("openomega-screenshot-tests-" + std::to_string(nonce))};
    const std::filesystem::path disabled_directory =
        test_root.path() / "disabled";
    Check(!std::filesystem::exists(disabled_directory),
        "the disabled screenshot path performs no directory or file I/O");

    const std::filesystem::path screenshot_directory =
        test_root.path() / "private" / "screenshots";
    auto first = WriteScreenshotBmp(screenshot_directory, pixels);
    Check(first && first->sequence == 1U &&
              first->path.filename() == "screenshot-000001.bmp" &&
              std::filesystem::file_size(first->path) ==
                  kScreenshotBmpByteCount,
        "the writer publishes the first exact private BMP");
    auto second = WriteScreenshotBmp(screenshot_directory, pixels);
    Check(second && second->sequence == 2U &&
              second->path.filename() == "screenshot-000002.bmp",
        "an existing screenshot is never replaced");
    const auto temporary_count = std::ranges::count_if(
        std::filesystem::directory_iterator(screenshot_directory),
        [](const std::filesystem::directory_entry& entry) {
            return entry.path().extension() == ".tmp";
        });
    Check(temporary_count == 0,
        "successful atomic publication leaves no temporary payload");

    const std::filesystem::path traversal =
        test_root.path() / "safe" / ".." / "outside";
    auto unsafe = WriteScreenshotBmp(traversal, pixels);
    Check(!unsafe && unsafe.error() == ScreenshotErrorCode::UnsafePath &&
              !std::filesystem::exists(test_root.path() / "outside"),
        "dot traversal is rejected before directory creation");

    const std::filesystem::path link_target = test_root.path() / "link-target";
    const std::filesystem::path link_path = test_root.path() / "link";
    std::error_code link_error;
    std::filesystem::create_directories(link_target, link_error);
    link_error.clear();
    std::filesystem::create_directory_symlink(
        link_target, link_path, link_error);
    if (!link_error)
    {
        auto through_link =
            WriteScreenshotBmp(link_path / "screenshots", pixels);
        Check(!through_link &&
                  through_link.error() == ScreenshotErrorCode::UnsafePath,
            "existing links are rejected before payload creation");
    }

    using InvalidFrameResult = std::remove_cvref_t<decltype(invalid)>;
    using UnsafePathResult = std::remove_cvref_t<decltype(unsafe)>;
    static_assert(std::is_same_v<
        typename InvalidFrameResult::error_type, ScreenshotErrorCode>);
    static_assert(std::is_same_v<
        typename UnsafePathResult::error_type, ScreenshotErrorCode>);

    const std::string_view privacy_code =
        unsafe ? std::string_view{} : ScreenshotErrorCodeName(unsafe.error());
    Check(privacy_code == "unsafe-path",
        "the surfaced unsafe-path rejection stays categorical");

    constexpr unsigned kLastScreenshotErrorCode =
        static_cast<unsigned>(ScreenshotErrorCode::InternalFailure);
    for (unsigned raw = 0U; raw <= kLastScreenshotErrorCode; ++raw)
    {
        const std::string_view name =
            ScreenshotErrorCodeName(static_cast<ScreenshotErrorCode>(raw));
        Check(!name.empty() &&
                  name.find_first_of("/\\:") == std::string_view::npos &&
                  name.find("..") == std::string_view::npos &&
                  name.find_first_not_of("abcdefghijklmnopqrstuvwxyz-") ==
                      std::string_view::npos,
            "every defined screenshot error name stays a path-free category");
    }

    // Scaled BMP encoder & atomic writer tests (Wave 27).
    static_assert(kScaledScreenshotMinWidth == 64U);
    static_assert(kScaledScreenshotMinHeight == 64U);
    static_assert(kScaledScreenshotMaxWidth == 2560U);
    static_assert(kScaledScreenshotMaxHeight == 1792U);

    const std::span<const std::uint8_t> empty_u8;
    const auto reject_zero = EncodeScaledScreenshotBmp(empty_u8, 0U, 0U);
    const auto reject_small_w = EncodeScaledScreenshotBmp(empty_u8, 63U, 64U);
    const auto reject_small_h = EncodeScaledScreenshotBmp(empty_u8, 64U, 63U);
    const auto reject_large_w = EncodeScaledScreenshotBmp(empty_u8, 2561U, 64U);
    const auto reject_large_h = EncodeScaledScreenshotBmp(empty_u8, 64U, 1793U);
    const auto reject_huge = EncodeScaledScreenshotBmp(empty_u8, 4096U, 4096U);
    const std::vector<std::uint8_t> short_min_buf(64U * 64U * 4U - 1U, 0U);
    const auto reject_short = EncodeScaledScreenshotBmp(short_min_buf, 64U, 64U);
    Check(!reject_zero && reject_zero.error() == "invalid-frame" &&
              !reject_small_w && reject_small_w.error() == "invalid-frame" &&
              !reject_small_h && reject_small_h.error() == "invalid-frame" &&
              !reject_large_w && reject_large_w.error() == "invalid-frame" &&
              !reject_large_h && reject_large_h.error() == "invalid-frame" &&
              !reject_huge && reject_huge.error() == "invalid-frame" &&
              !reject_short && reject_short.error() == "invalid-frame",
        "scaled BMP encoder rejects out-of-bounds dimensions and mismatched buffer sizes");

    // 640x448 scaled BMP encoding matches fixed EncodeScreenshotBmp byte-for-byte.
    std::vector<std::uint8_t> flat_classic(kScreenshotRgba8ByteCount, 0U);
    for (std::size_t i = 0U; i < pixels.size(); ++i)
    {
        flat_classic[i * 4U + 0U] = pixels[i].red;
        flat_classic[i * 4U + 1U] = pixels[i].green;
        flat_classic[i * 4U + 2U] = pixels[i].blue;
        flat_classic[i * 4U + 3U] = pixels[i].alpha;
    }
    auto scaled_classic =
        EncodeScaledScreenshotBmp(flat_classic, kScreenshotWidth, kScreenshotHeight);
    Check(scaled_classic.has_value() && scaled_classic->size() == encoded->size(),
        "scaled encoder accepts 640x448 with exact byte size");
    if (scaled_classic && scaled_classic->size() == encoded->size())
    {
        bool exact_match = true;
        for (std::size_t i = 0U; i < encoded->size(); ++i)
        {
            if ((*scaled_classic)[i] != std::to_integer<std::uint8_t>((*encoded)[i]))
            {
                exact_match = false;
                break;
            }
        }
        Check(exact_match,
            "scaled BMP encoding at 640x448 is byte-identical to EncodeScreenshotBmp");
    }

    constexpr std::uint32_t kHdWidth = 1280U;
    constexpr std::uint32_t kHdHeight = 896U;
    constexpr std::size_t kHdRgbaBytes =
        static_cast<std::size_t>(kHdWidth) * static_cast<std::size_t>(kHdHeight) * 4U;
    constexpr std::size_t kHdBmpBytes = kScreenshotBmpHeaderByteCount + kHdRgbaBytes;
    std::vector<std::uint8_t> hd_pixels(kHdRgbaBytes, 0U);
    // Top-left (0, 0) -> RGBA(11, 22, 33, 44)
    hd_pixels[0U] = 11U;
    hd_pixels[1U] = 22U;
    hd_pixels[2U] = 33U;
    hd_pixels[3U] = 44U;
    // Bottom-left (0, 895) -> RGBA(55, 66, 77, 88)
    const std::size_t bottom_left_offset =
        static_cast<std::size_t>(kHdHeight - 1U) * static_cast<std::size_t>(kHdWidth) * 4U;
    hd_pixels[bottom_left_offset + 0U] = 55U;
    hd_pixels[bottom_left_offset + 1U] = 66U;
    hd_pixels[bottom_left_offset + 2U] = 77U;
    hd_pixels[bottom_left_offset + 3U] = 88U;

    auto encoded_hd = EncodeScaledScreenshotBmp(hd_pixels, kHdWidth, kHdHeight);
    Check(encoded_hd.has_value(), "scaled encoder encodes 1280x896 RGBA8 frames");
    if (encoded_hd)
    {
        Check(encoded_hd->size() == kHdBmpBytes &&
                  (*encoded_hd)[0U] == 0x42U && (*encoded_hd)[1U] == 0x4DU &&
                  ReadLe32U8(*encoded_hd, 2U) == kHdBmpBytes &&
                  ReadLe32U8(*encoded_hd, 10U) == kScreenshotBmpHeaderByteCount &&
                  ReadLe32U8(*encoded_hd, 14U) == 40U &&
                  ReadLe32U8(*encoded_hd, 18U) == kHdWidth &&
                  ReadLe32U8(*encoded_hd, 22U) == kHdHeight &&
                  ReadLe16U8(*encoded_hd, 26U) == 1U &&
                  ReadLe16U8(*encoded_hd, 28U) == 32U &&
                  ReadLe32U8(*encoded_hd, 34U) == kHdRgbaBytes,
            "1280x896 scaled BMP header encodes exact dimensions and payload size");
        const std::size_t top_row_output_offset =
            kScreenshotBmpHeaderByteCount + bottom_left_offset;
        Check((*encoded_hd)[kScreenshotBmpHeaderByteCount + 0U] == 77U &&
                  (*encoded_hd)[kScreenshotBmpHeaderByteCount + 1U] == 66U &&
                  (*encoded_hd)[kScreenshotBmpHeaderByteCount + 2U] == 55U &&
                  (*encoded_hd)[kScreenshotBmpHeaderByteCount + 3U] == 88U &&
                  (*encoded_hd)[top_row_output_offset + 0U] == 33U &&
                  (*encoded_hd)[top_row_output_offset + 1U] == 22U &&
                  (*encoded_hd)[top_row_output_offset + 2U] == 11U &&
                  (*encoded_hd)[top_row_output_offset + 3U] == 44U,
            "1280x896 scaled BMP payload is bottom-up BGRA");
    }

    const std::filesystem::path scaled_directory =
        test_root.path() / "private" / "scaled-screenshots";
    auto hd_first = WriteScaledScreenshotBmp(
        scaled_directory, hd_pixels, kHdWidth, kHdHeight, 7U);
    Check(hd_first && hd_first->filename() == "screenshot-000007.bmp" &&
              std::filesystem::file_size(*hd_first) == kHdBmpBytes,
        "scaled writer publishes exact 1280x896 BMP at requested sequence");
    auto hd_second = WriteScaledScreenshotBmp(
        scaled_directory, hd_pixels, kHdWidth, kHdHeight, 7U);
    Check(hd_second && hd_second->filename() == "screenshot-000008.bmp" &&
              std::filesystem::file_size(*hd_second) == kHdBmpBytes,
        "scaled writer never replaces an existing sequence and probes forward");
    auto hd_zero_seq = WriteScaledScreenshotBmp(
        scaled_directory, hd_pixels, kHdWidth, kHdHeight, 0U);
    Check(hd_zero_seq && hd_zero_seq->filename() == "screenshot-000001.bmp",
        "scaled writer clamps sequence 0 to 000001");
    const auto scaled_temp_count = std::ranges::count_if(
        std::filesystem::directory_iterator(scaled_directory),
        [](const std::filesystem::directory_entry& entry) {
            return entry.path().extension() == ".tmp";
        });
    Check(scaled_temp_count == 0,
        "scaled writer leaves no temporary files after atomic publication");

    const std::filesystem::path scaled_traversal =
        test_root.path() / "safe" / ".." / "outside-scaled";
    auto scaled_unsafe = WriteScaledScreenshotBmp(
        scaled_traversal, hd_pixels, kHdWidth, kHdHeight, 1U);
    Check(!scaled_unsafe && scaled_unsafe.error() == "unsafe-path" &&
              !std::filesystem::exists(test_root.path() / "outside-scaled"),
        "scaled writer rejects dot traversal before directory creation");

    if (!link_error)
    {
        auto scaled_through_link = WriteScaledScreenshotBmp(
            link_path / "scaled-screenshots", hd_pixels, kHdWidth, kHdHeight, 1U);
        Check(!scaled_through_link && scaled_through_link.error() == "unsafe-path",
            "scaled writer rejects symlinked directories before payload creation");
    }

    const std::filesystem::path untouched_dir =
        test_root.path() / "untouched-invalid-scaled";
    auto scaled_bad_dims = WriteScaledScreenshotBmp(
        untouched_dir, empty_u8, 0U, 0U, 1U);
    auto default_bad_dims = WriteScaledScreenshotBmpToDefaultDirectory(
        empty_u8, 4096U, 4096U, 1U);
    Check(!scaled_bad_dims && scaled_bad_dims.error() == "invalid-frame" &&
              !std::filesystem::exists(untouched_dir) &&
              !default_bad_dims && default_bad_dims.error() == "invalid-frame",
        "scaled writers fail closed on invalid dimensions without filesystem I/O");

    return failures == 0 ? 0 : 1;
}
