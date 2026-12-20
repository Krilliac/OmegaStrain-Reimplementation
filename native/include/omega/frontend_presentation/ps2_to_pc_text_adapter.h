#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace omega::frontend::presentation
{
inline constexpr std::size_t kMaxPs2ToPcTextBytes = 4096U;

struct PcTextAdaptationOptions
{
    std::string_view pause_label = "ESC";
    std::string_view map_label = "TAB";
    std::string_view accept_label = "ENTER";
    std::string_view back_label = "ESC";
    std::string_view action_label = "E";
    std::string_view crouch_label = "CTRL";
};

// [any thread; pure] Clean-room runtime adapter that rewrites generic
// PlayStation 2 hardware, storage, and controller phrases into PC equivalents
// at display time. Contains zero game-proprietary text and never mutates
// decoded string tables. Output is strictly bounded to kMaxPs2ToPcTextBytes.
[[nodiscard]] std::string AdaptPs2TextForPc(
    std::string_view input,
    const PcTextAdaptationOptions& options = {});
} // namespace omega::frontend::presentation
