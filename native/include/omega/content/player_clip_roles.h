#pragma once

#include <array>
#include <cstddef>
#include <optional>

namespace omega::content
{
// Only populated for mounted player bundles. Indices point into the decoded
// clip vector, never into the source archive or a persistent save.
enum class PlayerClipRole : std::size_t
{
    Idle, Move, Crouch, RifleAim, Downed, SidearmAim, Reload, CrouchAim, CrouchMove, Count
};

struct PlayerClipSlots final
{
    static constexpr std::size_t count = static_cast<std::size_t>(PlayerClipRole::Count);
    std::array<std::optional<std::size_t>, count> indices{};

    [[nodiscard]] std::optional<std::size_t> Find(PlayerClipRole role) const noexcept
    {
        const auto i = static_cast<std::size_t>(role);
        return i < count ? indices[i] : std::nullopt;
    }
};
} // namespace omega::content
