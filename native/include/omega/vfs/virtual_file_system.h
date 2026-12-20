#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace omega::vfs
{
inline constexpr std::uint64_t kDefaultMaximumReadBytes = 512ULL * 1024ULL * 1024ULL;
inline constexpr std::size_t kDefaultMaximumListEntries = 65'536U;

struct VfsFileEntry
{
    std::string game_path;
    std::uint64_t byte_size = 0U;
};

enum class VfsListingFailure : std::uint8_t
{
    InvalidPrefix,
    Source,
    EntryLimit,
    Unavailable,
};

struct VfsListingError
{
    VfsListingFailure code;
    std::string message;
};

// Game paths are ASCII, slash-separated, relative, and case-insensitive.
[[nodiscard]] std::expected<std::string, std::string> NormalizeGamePath(std::string_view path);

class VirtualFileSystem final
{
public:
    // [game thread] Owns all mounts exclusively; non-hot-reloadable after Freeze().
    VirtualFileSystem();
    // [game thread, after all readers have joined]
    ~VirtualFileSystem();
    // [game thread, before Freeze()] The moved-from object may only be destroyed or assigned.
    VirtualFileSystem(VirtualFileSystem&&) noexcept;
    VirtualFileSystem& operator=(VirtualFileSystem&&) noexcept;
    VirtualFileSystem(const VirtualFileSystem&) = delete;
    VirtualFileSystem& operator=(const VirtualFileSystem&) = delete;

    // [game thread, before mount freeze] Newer mounts override older mounts.
    [[nodiscard]] std::expected<void, std::string> MountDirectory(
        const std::filesystem::path& root);

    // [game thread, before mount freeze] Indexes one read-only, 2048-byte-sector ISO9660 image.
    // Only the primary volume descriptor is used; Joliet, Rock Ridge, and multi-extent files are
    // intentionally unsupported. Newer mounts override older mounts.
    [[nodiscard]] std::expected<void, std::string> MountIso9660(
        const std::filesystem::path& image_path);

    // [game thread, before mount freeze] Exposes archive entries below virtual_root.
    [[nodiscard]] std::expected<void, std::string> MountHog(
        std::string_view virtual_root, const std::filesystem::path& archive_path);

    // [game thread, before mount freeze] Indexes one HOG already exposed by the current mount
    // stack. The archive directory and later member payloads are fetched through bounded random
    // access, so an ISO-backed HOG is never materialized as one value. Newer mounts override
    // older mounts when resolving archive_game_path.
    [[nodiscard]] std::expected<void, std::string> MountHogFromGameFile(
        std::string_view virtual_root, std::string_view archive_game_path);

    // [game thread] Publishes the immutable mount table. Idempotent.
    void Freeze() noexcept;
    [[nodiscard]] bool frozen() const noexcept;

    // [any thread after Freeze(); thread-safe] Reads an independently owned, bounded payload.
    [[nodiscard]] std::expected<std::vector<std::byte>, std::string> Read(
        std::string_view game_path,
        std::uint64_t maximum_bytes = kDefaultMaximumReadBytes) const;

    // [any thread after Freeze(); thread-safe] Streams a bounded byte slice directly from the
    // winning mount (e.g. an ISO9660 file or ISO-backed HOG member) without materializing the full
    // payload in memory.
    [[nodiscard]] std::expected<void, std::string> ReadRange(
        std::string_view game_path, std::uint64_t offset, std::span<std::byte> output) const;

    // [any thread after Freeze(); thread-safe] Returns immutable indexed size metadata while
    // revalidating the backing source identity where the mount supports it.
    [[nodiscard]] std::expected<std::uint64_t, std::string> FileSize(
        std::string_view game_path) const;

    // [any thread after Freeze(); thread-safe] Returns lexicographically sorted, top-mount-
    // deduplicated file entries matching an empty prefix (all files) or a normalized directory/file
    // path prefix on segment boundaries.
    [[nodiscard]] std::expected<std::vector<VfsFileEntry>, std::string> ListFileEntries(
        std::string_view prefix = {},
        std::size_t maximum_entries = kDefaultMaximumListEntries) const;

    // Same frozen listing, with a typed cause for callers that must distinguish
    // an entry cap from a changed backing file without parsing diagnostic text.
    [[nodiscard]] std::expected<std::vector<VfsFileEntry>, VfsListingError> ListFileEntriesChecked(
        std::string_view prefix, std::size_t maximum_entries) const;

    // [any thread after Freeze(); thread-safe] Convenience wrapper returning sorted normalized game
    // paths matching prefix.
    [[nodiscard]] std::expected<std::vector<std::string>, std::string> ListFiles(
        std::string_view prefix = {},
        std::size_t maximum_entries = kDefaultMaximumListEntries) const;

    // [any thread after Freeze(); thread-safe]
    [[nodiscard]] bool Contains(std::string_view game_path) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace omega::vfs
