#include "omega/runtime/checkpoint_format.h"

#include "omega/asset/cooked_asset_container.h"
#include "omega/content/retail_level_table.h"

#include <algorithm>

namespace omega::runtime::checkpoint
{
namespace
{
constexpr std::array kPrefix{
    std::byte{'O'}, std::byte{'O'}, std::byte{'C'}, std::byte{'P'},
    std::byte{1}, std::byte{0}};
constexpr auto kDigest = asset::kCookedContainerDigestBytes;
constexpr std::size_t kScopeAt = 8U;
constexpr std::size_t kSceneAt = kScopeAt + kDigest;
constexpr std::size_t kPayloadAt = kSceneAt + kDigest;
static_assert(kDigest == 32U && kMaxPayloadBytes <= 65535U);
static_assert(kMaxCoverSegments == 4U * asset::kCookedSceneManifestMaxCovers);

[[nodiscard]] Digest ScopeId(const std::string_view key) noexcept
{
    return Fingerprint(std::as_bytes(std::span{key.data(), key.size()}));
}
} // namespace

std::string_view CanonicalLevel(const std::string_view level) noexcept
{
    const auto index = content::FindRetailLevelIndex(level);
    return index ? content::RetailLevelCodeAt(*index) : std::string_view{};
}

Digest Fingerprint(const std::span<const std::byte> bytes) noexcept
{
    return asset::ComputeCookedSha256(bytes);
}

std::expected<std::vector<std::byte>, Error> Wrap(const std::string_view key,
    const Digest& scene, const std::span<const std::byte> payload) noexcept
{
    if (key.empty() || key.size() > 255U || payload.empty() || payload.size() > kMaxPayloadBytes)
        return std::unexpected(Error::Invalid);
    try
    {
        // Marker, version, LE16 size, key and scene digests, dynamic state,
        // then a digest of every preceding byte.
        std::vector<std::byte> bytes(kPayloadAt + payload.size() + kDigest);
        std::ranges::copy(kPrefix, bytes.begin());
        bytes[6] = static_cast<std::byte>(payload.size() & 0xFFU);
        bytes[7] = static_cast<std::byte>(payload.size() >> 8U);
        std::ranges::copy(ScopeId(key), bytes.begin() + kScopeAt);
        std::ranges::copy(scene, bytes.begin() + kSceneAt);
        std::ranges::copy(payload, bytes.begin() + kPayloadAt);
        const auto digest = Fingerprint(
            std::span<const std::byte>(bytes).first(bytes.size() - kDigest));
        std::ranges::copy(digest, bytes.end() - kDigest);
        return bytes;
    }
    catch (...)
    {
        return std::unexpected(Error::Storage);
    }
}

std::expected<std::span<const std::byte>, Error> Unwrap(const std::string_view key,
    const Digest& scene, const std::span<const std::byte> bytes) noexcept
{
    if (key.empty() || key.size() > 255U || bytes.size() < kPayloadAt + kDigest ||
        bytes.size() > kPayloadAt + kMaxPayloadBytes + kDigest ||
        !std::ranges::equal(bytes.first(kPrefix.size()), kPrefix))
        return std::unexpected(Error::Invalid);
    const auto length = std::to_integer<std::size_t>(bytes[6]) |
        (std::to_integer<std::size_t>(bytes[7]) << 8U);
    if (length == 0U || length != bytes.size() - kPayloadAt - kDigest ||
        !std::ranges::equal(bytes.last(kDigest), Fingerprint(bytes.first(bytes.size() - kDigest))))
        return std::unexpected(Error::Invalid);
    if (!std::ranges::equal(bytes.subspan(kScopeAt, kDigest), ScopeId(key)) ||
        !std::ranges::equal(bytes.subspan(kSceneAt, kDigest), scene))
        return std::unexpected(Error::Incompatible);
    return bytes.subspan(kPayloadAt, length);
}
} // namespace omega::runtime::checkpoint
