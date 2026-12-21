#pragma once

#include <algorithm>
#include <cstdint>

namespace omega::app
{
// Presentation state only. Multiple HUD refreshes during a simulation tick
// must not advance the fade or change the outcome of a checkpoint replay.
class WaypointTransition final
{
public:
    [[nodiscard]] std::uint8_t Step(
        std::uint32_t guard, std::uint32_t now_ms, bool below) noexcept
    {
        constexpr std::uint32_t duration_ms = 128U;
        if (guard == 0U || guard != guard_ || now_ms < last_ms_)
        {
            progress_ms_ = below ? duration_ms : 0U;
        }
        else
        {
            const auto dt = std::min(now_ms - last_ms_, duration_ms);
            if (below)
                progress_ms_ = std::min(duration_ms, progress_ms_ + dt);
            else
                progress_ms_ -= std::min(progress_ms_, dt);
        }
        guard_ = guard;
        last_ms_ = now_ms;
        return static_cast<std::uint8_t>((progress_ms_ * 255U + duration_ms / 2U) / duration_ms);
    }

private:
    std::uint32_t guard_ = 0U;
    std::uint32_t last_ms_ = 0U;
    std::uint32_t progress_ms_ = 0U;
};
} // namespace omega::app
