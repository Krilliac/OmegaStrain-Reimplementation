#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vector>

namespace omega::runtime::checkpoint
{
using Digest = std::array<std::byte, 32>;
inline constexpr std::uint32_t kSchema = 1U;
inline constexpr std::size_t kMaxPayloadBytes = 16U * 1024U;
inline constexpr std::size_t kMaxCoverSegments = 2048U;
enum class Error { Invalid, Incompatible, Storage };

// [any thread, reentrant] Uppercase code in static storage, empty on failure.
[[nodiscard]] std::string_view CanonicalLevel(std::string_view level) noexcept;
[[nodiscard]] Digest Fingerprint(std::span<const std::byte> bytes) noexcept;

// [any thread, reentrant] Borrows input only during the call. The envelope
// binds the payload to its exact slot key and scene. It is integrity checked,
// not authenticated. Wrap allocates a bounded record. Unwrap returns a
// non-owning view that is valid only while its input remains alive and unchanged.
[[nodiscard]] std::expected<std::vector<std::byte>, Error> Wrap(
    std::string_view key, const Digest& scene, std::span<const std::byte> payload) noexcept;
[[nodiscard]] std::expected<std::span<const std::byte>, Error> Unwrap(
    std::string_view key, const Digest& scene, std::span<const std::byte> record) noexcept;
} // namespace omega::runtime::checkpoint
