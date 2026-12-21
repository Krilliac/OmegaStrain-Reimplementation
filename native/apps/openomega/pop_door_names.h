#pragma once

#include <cstddef>
#include <string_view>

namespace omega::app::pop_objects
{
[[nodiscard]] inline bool EqualsAsciiIgnoreCase(
    const std::string_view a, const std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0U; i < a.size(); ++i)
    {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z')
            ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z')
            cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb)
            return false;
    }
    return true;
}

[[nodiscard]] inline bool IsInteractiveGlassMallDoorName(
    const std::string_view name) noexcept
{
    return EqualsAsciiIgnoreCase(name, "glass_malldoor.vum");
}
} // namespace omega::app::pop_objects
