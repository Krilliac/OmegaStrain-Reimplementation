#pragma once

#include "omega/multiplayer/mp_lobby_controller.h"
#include "omega/multiplayer/mp_menu.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace omega::app
{
inline constexpr std::uint32_t kMpLobbyWidth = 640U;
inline constexpr std::uint32_t kMpLobbyHeight = 448U;

enum class PcMpLobbyRegion : std::uint8_t
{
    None = 0U,
    Row0,
    Row1,
    Row2,
    Row3,
    ReadyButton,
    StartButton,
    LeaveButton,
    CloseButton,
};

struct PcMpDiscoveredServerEntry
{
    std::string_view name{};
    std::string_view address{};
    std::uint8_t players = 0U;
    std::uint8_t max_players = 4U;
    bool in_match = false;
};

struct PcMpLobbyRenderData
{
    multiplayer::MpMenuState menu{};
    bool in_session = false;
    bool is_host = false;
    std::uint16_t bound_port = 0U;
    multiplayer::MpLobbyViewModel lobby{};
    std::string_view status_line{};
    bool high_contrast = false;
    PcMpLobbyRegion hovered = PcMpLobbyRegion::None;
    std::span<const PcMpDiscoveredServerEntry> discovered_servers{};
    std::size_t selected_server_index = 0U;
};

namespace pc_mp_lobby_detail
{
struct Rect final
{
    std::uint32_t x = 0U;
    std::uint32_t y = 0U;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;

    [[nodiscard]] constexpr bool Contains(const int px, const int py) const noexcept
    {
        if (px < 0 || py < 0)
            return false;
        const auto ux = static_cast<std::uint32_t>(px);
        const auto uy = static_cast<std::uint32_t>(py);
        return ux >= x && uy >= y && ux < x + width && uy < y + height;
    }
};

using Color = std::array<std::uint8_t, 4U>;

inline constexpr Color kInk{229U, 240U, 246U, 255U};
inline constexpr Color kMuted{137U, 163U, 183U, 255U};
inline constexpr Color kIce{126U, 219U, 235U, 255U};
inline constexpr Color kAmber{255U, 204U, 123U, 255U};

inline constexpr Rect kCloseButton{430U, 34U, 186U, 28U};
inline constexpr Rect kReadyButton{24U, 332U, 184U, 30U};
inline constexpr Rect kStartButton{228U, 332U, 184U, 30U};
inline constexpr Rect kLeaveButton{432U, 332U, 184U, 30U};

[[nodiscard]] constexpr Rect RowRect(const std::uint32_t index) noexcept
{
    return Rect{24U, 112U + index * 48U, 592U, 38U};
}

[[nodiscard]] constexpr PcMpLobbyRegion RowRegion(const std::uint32_t index) noexcept
{
    switch (index)
    {
    case 0U:
        return PcMpLobbyRegion::Row0;
    case 1U:
        return PcMpLobbyRegion::Row1;
    case 2U:
        return PcMpLobbyRegion::Row2;
    case 3U:
        return PcMpLobbyRegion::Row3;
    default:
        return PcMpLobbyRegion::None;
    }
}

inline void FillRect(const std::span<std::byte> pixels, const std::uint32_t x,
    const std::uint32_t y, const std::uint32_t width, const std::uint32_t height,
    const Color color) noexcept
{
    if (x >= kMpLobbyWidth || y >= kMpLobbyHeight)
        return;
    const std::uint32_t end_x = x + std::min(width, kMpLobbyWidth - x);
    const std::uint32_t end_y = y + std::min(height, kMpLobbyHeight - y);
    for (std::uint32_t py = y; py < end_y; ++py)
    {
        for (std::uint32_t px = x; px < end_x; ++px)
        {
            const std::size_t offset =
                (static_cast<std::size_t>(py) * kMpLobbyWidth + px) * 4U;
            for (std::size_t c = 0U; c < 4U; ++c)
                pixels[offset + c] = static_cast<std::byte>(color[c]);
        }
    }
}

inline void StrokeRect(const std::span<std::byte> pixels, const Rect rect,
    const std::uint32_t thickness, const Color color) noexcept
{
    if (rect.width == 0U || rect.height == 0U || thickness == 0U)
        return;
    const std::uint32_t t = std::min(thickness, std::min(rect.width, rect.height));
    FillRect(pixels, rect.x, rect.y, rect.width, t, color);
    FillRect(pixels, rect.x, rect.y + rect.height - t, rect.width, t, color);
    FillRect(pixels, rect.x, rect.y, t, rect.height, color);
    FillRect(pixels, rect.x + rect.width - t, rect.y, t, rect.height, color);
}

template <typename GlyphFn>
inline void DrawText(const std::span<std::byte> pixels, const std::string_view text,
    const std::uint32_t x, const std::uint32_t y, const Color color, const std::uint32_t scale,
    const std::size_t max_chars, GlyphFn&& glyph) noexcept
{
    std::uint32_t cursor = x;
    for (char ch : text.substr(0U, max_chars))
    {
        if (cursor >= kMpLobbyWidth || 5U * scale > kMpLobbyWidth - cursor)
            break;
        if (ch >= 'a' && ch <= 'z')
            ch = static_cast<char>(ch - ('a' - 'A'));
        const auto rows = glyph(ch);
        for (std::uint32_t gy = 0U; gy < 7U; ++gy)
        {
            for (std::uint32_t gx = 0U; gx < 5U; ++gx)
            {
                if ((rows[gy] & (1U << (4U - gx))) != 0U)
                {
                    FillRect(pixels, cursor + gx * scale, y + gy * scale, scale, scale, color);
                }
            }
        }
        cursor += 6U * scale;
    }
}

struct StackLine final
{
    std::array<char, 96U> buf{};
    std::size_t len = 0U;

    void Append(const std::string_view sv) noexcept
    {
        const std::size_t avail = buf.size() - len;
        const std::size_t count = std::min(avail, sv.size());
        for (std::size_t i = 0U; i < count; ++i)
            buf[len + i] = sv[i];
        len += count;
    }

    void AppendU32(const std::uint32_t value) noexcept
    {
        std::array<char, 16U> tmp{};
        const auto [ptr, ec] = std::to_chars(tmp.data(), tmp.data() + tmp.size(), value);
        if (ec == std::errc{})
            Append(std::string_view(tmp.data(), static_cast<std::size_t>(ptr - tmp.data())));
    }

    [[nodiscard]] std::string_view View() const noexcept
    {
        return std::string_view(buf.data(), len);
    }
};

[[nodiscard]] constexpr std::string_view SessionStateLabel(
    const multiplayer::MpSessionState state) noexcept
{
    switch (state)
    {
    case multiplayer::MpSessionState::Disconnected:
        return "DISCONNECTED";
    case multiplayer::MpSessionState::Connecting:
        return "CONNECTING";
    case multiplayer::MpSessionState::Lobby:
        return "LOBBY";
    case multiplayer::MpSessionState::InMatch:
        return "IN MATCH";
    }
    return "UNKNOWN";
}

[[nodiscard]] constexpr std::string_view LobbyPhaseLabel(
    const multiplayer::MpLobbyPhase phase) noexcept
{
    switch (phase)
    {
    case multiplayer::MpLobbyPhase::Lobby:
        return "LOBBY";
    case multiplayer::MpLobbyPhase::InMatch:
        return "ACTIVE";
    }
    return "UNKNOWN";
}

[[nodiscard]] constexpr std::string_view RejectReasonLabel(
    const multiplayer::MpRejectReason reason) noexcept
{
    switch (reason)
    {
    case multiplayer::MpRejectReason::LobbyFull:
        return "REJECT LOBBY FULL";
    case multiplayer::MpRejectReason::DuplicateName:
        return "REJECT DUPLICATE NAME";
    case multiplayer::MpRejectReason::MatchAlreadyStarted:
        return "REJECT ALREADY IN MATCH";
    case multiplayer::MpRejectReason::InvalidName:
        return "REJECT INVALID NAME";
    case multiplayer::MpRejectReason::VersionMismatch:
        return "REJECT VERSION MISMATCH";
    case multiplayer::MpRejectReason::ProtocolError:
        return "REJECT PROTOCOL ERROR";
    }
    return "REJECT UNKNOWN";
}

[[nodiscard]] constexpr std::string_view DisconnectReasonLabel(
    const multiplayer::MpDisconnectReason reason) noexcept
{
    switch (reason)
    {
    case multiplayer::MpDisconnectReason::Requested:
        return "DISCONNECTED REQUESTED";
    case multiplayer::MpDisconnectReason::HostShutdown:
        return "DISCONNECTED HOST SHUTDOWN";
    case multiplayer::MpDisconnectReason::HeartbeatTimeout:
        return "DISCONNECTED TIMED OUT";
    case multiplayer::MpDisconnectReason::ProtocolViolation:
        return "DISCONNECTED PROTOCOL ERROR";
    }
    return "DISCONNECTED";
}

[[nodiscard]] constexpr std::string_view ScreenTitle(const multiplayer::MpScreen screen) noexcept
{
    switch (screen)
    {
    case multiplayer::MpScreen::Root:
        return "MULTIPLAYER MENU";
    case multiplayer::MpScreen::HostGame:
        return "HOST LOCAL UDP SESSION";
    case multiplayer::MpScreen::DirectConnect:
        return "DIRECT CONNECT HOST:PORT";
    case multiplayer::MpScreen::ServerList:
        return "LOCAL SERVER LIST";
    }
    return "MULTIPLAYER MENU";
}
} // namespace pc_mp_lobby_detail

// [any thread; reentrant] Half-open hit testing over the 640x448 MP lobby layout.
[[nodiscard]] inline PcMpLobbyRegion PcMpLobbyHitAt(
    const int x, const int y, const bool in_session,
    const multiplayer::MpScreen screen) noexcept
{
    using namespace pc_mp_lobby_detail;
    if (x < 0 || y < 0 || x >= static_cast<int>(kMpLobbyWidth) ||
        y >= static_cast<int>(kMpLobbyHeight))
    {
        return PcMpLobbyRegion::None;
    }

    if (kCloseButton.Contains(x, y))
        return PcMpLobbyRegion::CloseButton;

    if (in_session)
    {
        if (kReadyButton.Contains(x, y))
            return PcMpLobbyRegion::ReadyButton;
        if (kStartButton.Contains(x, y))
            return PcMpLobbyRegion::StartButton;
        if (kLeaveButton.Contains(x, y))
            return PcMpLobbyRegion::LeaveButton;
        return PcMpLobbyRegion::None;
    }

    const multiplayer::MpScreen safe_screen =
        multiplayer::IsKnownMpScreen(screen) ? screen : multiplayer::MpScreen::Root;
    const std::uint32_t row_count =
        std::min<std::uint32_t>(multiplayer::MpScreenRowCount(safe_screen), 4U);
    for (std::uint32_t i = 0U; i < row_count; ++i)
    {
        if (RowRect(i).Contains(x, y))
            return RowRegion(i);
    }
    return PcMpLobbyRegion::None;
}

// [any thread; allocation-free] Rasterizes the 640x448 RGBA8 multiplayer menu
// or live lobby view into `rgba8`. Leaves trailing bytes beyond 640x448*4 untouched.
template <typename GlyphFn>
inline void RasterizePcMpLobby(const std::span<std::byte> rgba8,
    const PcMpLobbyRenderData& data, GlyphFn&& glyph_5x7)
{
    using namespace pc_mp_lobby_detail;
    constexpr std::size_t kRequiredBytes =
        static_cast<std::size_t>(kMpLobbyWidth) * kMpLobbyHeight * 4U;
    if (rgba8.size() < kRequiredBytes)
        return;

    const bool hc = data.high_contrast;
    const Color ink = hc ? Color{255U, 255U, 255U, 255U} : kInk;
    const Color muted = hc ? Color{255U, 255U, 255U, 255U} : kMuted;
    const Color ice = hc ? Color{255U, 255U, 0U, 255U} : kIce;
    const Color amber = hc ? Color{255U, 255U, 0U, 255U} : kAmber;
    const Color bg = hc ? Color{0U, 0U, 0U, 255U} : Color{9U, 16U, 25U, 255U};
    const Color btn_hover = hc ? Color{40U, 40U, 40U, 255U} : Color{44U, 84U, 104U, 255U};
    const Color btn_primary = hc ? Color{20U, 20U, 20U, 255U} : Color{27U, 53U, 70U, 255U};
    const Color btn_secondary = hc ? Color{16U, 16U, 16U, 255U} : Color{22U, 40U, 55U, 255U};
    const Color btn_disabled = hc ? Color{8U, 8U, 8U, 255U} : Color{14U, 24U, 34U, 255U};
    const Color rule_col = hc ? Color{220U, 220U, 220U, 255U} : Color{44U, 68U, 87U, 255U};

    const auto draw_button = [&](const Rect rect, const PcMpLobbyRegion region,
                                 const Color base_bg, const bool enabled) {
        const bool is_hovered = enabled && data.hovered == region;
        FillRect(rgba8, rect.x, rect.y, rect.width, rect.height,
            enabled ? (is_hovered ? btn_hover : base_bg) : btn_disabled);
        if (is_hovered)
            FillRect(rgba8, rect.x, rect.y + rect.height - 2U, rect.width, 2U, ice);
    };

    // Background and quiet top header band.
    FillRect(rgba8, 0U, 0U, kMpLobbyWidth, kMpLobbyHeight, bg);
    for (std::uint32_t y = 0U; y < 72U; ++y)
    {
        const auto blue = static_cast<std::uint8_t>(39U - y / 8U);
        FillRect(rgba8, 0U, y, kMpLobbyWidth, 1U,
            hc ? Color{0U, 0U, 0U, 255U} : Color{14U, 27U, blue, 255U});
    }
    FillRect(rgba8, 24U, 22U, 3U, 34U, ice);
    DrawText(rgba8, "OPENOMEGA  /  MULTIPLAYER", 38U, 21U, ice, 1U, 32U, glyph_5x7);
    DrawText(rgba8, data.in_session ? "MP LOBBY" : "MP MENU", 36U, 35U, ink, 3U, 16U, glyph_5x7);

    draw_button(kCloseButton, PcMpLobbyRegion::CloseButton, btn_secondary, true);
    DrawText(rgba8, "ESC CLOSE", kCloseButton.x + 39U, kCloseButton.y + 7U, ink, 2U, 12U,
        glyph_5x7);
    FillRect(rgba8, 24U, 71U, 592U, 1U, rule_col);

    if (!data.in_session)
    {
        const multiplayer::MpScreen screen =
            multiplayer::IsKnownMpScreen(data.menu.screen) ? data.menu.screen
                                                           : multiplayer::MpScreen::Root;
        DrawText(rgba8, ScreenTitle(screen), 30U, 86U, muted, 1U, 48U, glyph_5x7);

        const std::uint32_t row_count =
            std::min<std::uint32_t>(multiplayer::MpScreenRowCount(screen), 4U);
        const std::uint32_t selected =
            row_count > 0U ? std::min<std::uint32_t>(data.menu.selection, row_count - 1U) : 0U;

        for (std::uint32_t i = 0U; i < row_count; ++i)
        {
            const Rect rect = RowRect(i);
            const bool focused = i == selected;
            const bool hovered = data.hovered == RowRegion(i);
            const bool is_text_row =
                multiplayer::MpRowIsTextField(screen, static_cast<std::uint8_t>(i));
            const bool editing_row = focused && is_text_row && data.menu.editing;

            const Color row_bg = hc
                ? (focused ? Color{24U, 24U, 24U, 255U}
                           : (hovered ? Color{16U, 16U, 16U, 255U} : Color{0U, 0U, 0U, 255U}))
                : (focused ? Color{27U, 53U, 70U, 255U}
                           : (hovered ? Color{21U, 41U, 55U, 255U} : Color{15U, 27U, 39U, 255U}));
            FillRect(rgba8, rect.x, rect.y, rect.width, rect.height, row_bg);
            FillRect(rgba8, rect.x, rect.y, 3U, rect.height,
                editing_row ? amber : (focused ? ice : rule_col));

            if (editing_row)
            {
                StrokeRect(rgba8, rect, 2U, amber);
            }
            else if (focused)
            {
                const Color focus_edge =
                    hc ? Color{255U, 255U, 0U, 255U} : Color{55U, 89U, 108U, 255U};
                FillRect(rgba8, rect.x + 3U, rect.y, rect.width - 3U, 1U, focus_edge);
                FillRect(
                    rgba8, rect.x + 3U, rect.y + rect.height - 1U, rect.width - 3U, 1U, focus_edge);
            }

            StackLine label;
            switch (screen)
            {
            case multiplayer::MpScreen::Root:
                if (i == 0U)
                    label.Append("HOST GAME");
                else if (i == 1U)
                    label.Append("DIRECT CONNECT");
                else if (i == 2U)
                    label.Append("SERVER LIST");
                else
                    label.Append("BACK");
                break;
            case multiplayer::MpScreen::HostGame:
                if (i == 0U)
                {
                    label.Append("HOST MODE: ");
                    label.Append(multiplayer::HostModeName(data.menu.host_mode));
                }
                else if (i == 1U)
                {
                    label.Append("LOBBY NAME: ");
                    label.Append(data.menu.server_name.empty() ? "OPENOMEGACOOP"
                                                               : data.menu.server_name.view());
                    if (editing_row)
                        label.Append("_");
                }
                else if (i == 2U)
                {
                    label.Append("START HOST");
                }
                else
                {
                    label.Append("BACK");
                }
                break;
            case multiplayer::MpScreen::DirectConnect:
                if (i == 0U)
                {
                    label.Append("TARGET: ");
                    label.Append(data.menu.connection_target.empty()
                                     ? "127.0.0.1:0"
                                     : data.menu.connection_target.view());
                    if (editing_row)
                        label.Append("_");
                }
                else if (i == 1U)
                {
                    label.Append("CONNECT");
                }
                else
                {
                    label.Append("BACK");
                }
                break;
            case multiplayer::MpScreen::ServerList:
                if (i == 0U)
                {
                    label.Append("JOIN SELECTED");
                    if (!data.discovered_servers.empty())
                    {
                        const std::size_t idx = std::min(
                            data.selected_server_index, data.discovered_servers.size() - 1U);
                        label.Append(": ");
                        label.Append(data.discovered_servers[idx].name.empty()
                                         ? data.discovered_servers[idx].address
                                         : data.discovered_servers[idx].name);
                    }
                }
                else if (i == 1U)
                {
                    label.Append("REFRESH LIST");
                }
                else
                {
                    label.Append("BACK");
                }
                break;
            }
            DrawText(rgba8, label.View(), rect.x + 14U, rect.y + 12U,
                editing_row ? amber : (focused ? ink : muted), 2U, 46U, glyph_5x7);
        }

        if (screen == multiplayer::MpScreen::ServerList && !data.discovered_servers.empty())
        {
            DrawText(rgba8, "DISCOVERED LAN / LOOPBACK SERVERS", 30U, 256U, muted, 1U, 48U,
                glyph_5x7);
            const std::size_t visible =
                std::min<std::size_t>(data.discovered_servers.size(), 4U);
            const std::size_t sel = std::min(data.selected_server_index, visible - 1U);
            for (std::size_t s = 0U; s < visible; ++s)
            {
                const auto& entry = data.discovered_servers[s];
                const std::uint32_t sy = 270U + static_cast<std::uint32_t>(s) * 24U;
                const bool is_sel = (s == sel);
                const Color srv_bg = hc
                    ? (is_sel ? Color{24U, 24U, 24U, 255U} : Color{0U, 0U, 0U, 255U})
                    : (is_sel ? Color{27U, 53U, 70U, 255U} : Color{15U, 27U, 39U, 255U});
                FillRect(rgba8, 24U, sy, 592U, 21U, srv_bg);
                FillRect(rgba8, 24U, sy, 3U, 21U, is_sel ? ice : rule_col);
                StackLine line;
                line.Append(entry.name.empty() ? "OPENOMEGA" : entry.name);
                line.Append("  ");
                line.Append(entry.address);
                line.Append("  ");
                line.AppendU32(entry.players);
                line.Append("/");
                line.AppendU32(entry.max_players);
                line.Append(entry.in_match ? "  MATCH" : "  LOBBY");
                DrawText(rgba8, line.View(), 34U, sy + 7U, is_sel ? ink : muted, 1U, 92U,
                    glyph_5x7);
            }
        }

        // Footer bar.
        FillRect(rgba8, 24U, 374U, 592U, 1U, rule_col);
        const std::string_view footer_status = !data.status_line.empty()
            ? data.status_line
            : (data.menu.editing ? "EDITING TEXT  ENTER DONE  ESC CANCEL"
                                 : "UP/DOWN SELECT  ENTER CONFIRM  ESC BACK");
        DrawText(rgba8, footer_status, 30U, 392U,
            !data.status_line.empty() || data.menu.editing ? amber : ice, 1U, 90U, glyph_5x7);
        DrawText(rgba8, "LAWFUL CLEAN-ROOM UDP LOBBY  NO RETAIL ONLINE PROTOCOL", 30U, 418U, muted,
            1U, 90U, glyph_5x7);
        return;
    }

    // Live Lobby view (in_session == true).
    StackLine header_meta;
    header_meta.Append(data.is_host ? "HOST  |  " : "CLIENT  |  ");
    header_meta.Append(SessionStateLabel(data.lobby.state));
    header_meta.Append(" / ");
    header_meta.Append(LobbyPhaseLabel(data.lobby.phase));
    header_meta.Append("  |  SID ");
    header_meta.AppendU32(data.lobby.session_id);
    header_meta.Append("  |  PORT ");
    header_meta.AppendU32(data.bound_port);
    header_meta.Append("  |  SQUAD ");
    header_meta.AppendU32(data.lobby.connected_count);
    header_meta.Append("/4");
    DrawText(rgba8, header_meta.View(), 28U, 86U, ice, 1U, 94U, glyph_5x7);

    bool local_ready = false;
    for (std::uint32_t i = 0U; i < multiplayer::kMpMaxSquadSlots; ++i)
    {
        const Rect rect = RowRect(i);
        const multiplayer::MpLobbySlotView& slot = data.lobby.slots[i];
        const bool is_local = slot.occupied && slot.slot_index == data.lobby.local_slot;
        if (is_local)
            local_ready = slot.ready;

        const Color row_bg = hc
            ? (is_local ? Color{24U, 24U, 24U, 255U} : Color{0U, 0U, 0U, 255U})
            : (is_local ? Color{27U, 53U, 70U, 255U} : Color{15U, 27U, 39U, 255U});
        FillRect(rgba8, rect.x, rect.y, rect.width, rect.height, row_bg);
        FillRect(rgba8, rect.x, rect.y, 3U, rect.height,
            slot.occupied ? (slot.ready ? ice : amber) : rule_col);

        StackLine row_text;
        row_text.Append("SLOT ");
        row_text.AppendU32(i + 1U);
        row_text.Append("  ");
        if (slot.occupied)
        {
            const std::string_view name = slot.player_name.view();
            row_text.Append(name.empty() ? "OPERATIVE" : name);
            if (slot.is_host)
                row_text.Append(" [HOST]");
        }
        else
        {
            row_text.Append("OPEN SLOT");
        }
        DrawText(rgba8, row_text.View(), rect.x + 14U, rect.y + 12U,
            slot.occupied ? ink : muted, 2U, 32U, glyph_5x7);

        if (slot.occupied)
        {
            DrawText(rgba8, slot.ready ? "READY" : "WAIT", rect.x + 486U, rect.y + 12U,
                slot.ready ? ice : amber, 2U, 8U, glyph_5x7);
        }
    }

    const bool ready_enabled = data.lobby.state == multiplayer::MpSessionState::Lobby;
    const bool start_enabled = data.is_host && data.lobby.can_start_match &&
                               data.lobby.state == multiplayer::MpSessionState::Lobby;

    draw_button(kReadyButton, PcMpLobbyRegion::ReadyButton, btn_primary, ready_enabled);
    DrawText(rgba8, local_ready ? "UNREADY [R]" : "READY [R]", kReadyButton.x + 26U,
        kReadyButton.y + 8U, ready_enabled ? ice : muted, 2U, 12U, glyph_5x7);

    draw_button(kStartButton, PcMpLobbyRegion::StartButton, btn_primary, start_enabled);
    DrawText(rgba8, "START [F5]", kStartButton.x + 32U, kStartButton.y + 8U,
        start_enabled ? amber : muted, 2U, 12U, glyph_5x7);

    draw_button(kLeaveButton, PcMpLobbyRegion::LeaveButton, btn_secondary, true);
    DrawText(rgba8, "LEAVE [DEL]", kLeaveButton.x + 26U, kLeaveButton.y + 8U, ink, 2U, 12U,
        glyph_5x7);

    // Status footer.
    FillRect(rgba8, 24U, 374U, 592U, 1U, rule_col);
    std::string_view footer = data.status_line;
    if (footer.empty())
    {
        if (data.lobby.last_reject_reason)
            footer = RejectReasonLabel(*data.lobby.last_reject_reason);
        else if (data.lobby.last_disconnect_reason)
            footer = DisconnectReasonLabel(*data.lobby.last_disconnect_reason);
        else if (data.lobby.last_error_code)
            footer = multiplayer::MpSessionErrorName(*data.lobby.last_error_code);
        else
            footer = "R READY   F5 START MATCH   DEL LEAVE LOBBY";
    }
    const bool highlight_status = !data.status_line.empty() ||
                                  data.lobby.last_reject_reason.has_value() ||
                                  data.lobby.last_disconnect_reason.has_value() ||
                                  data.lobby.last_error_code.has_value();
    DrawText(rgba8, footer, 30U, 392U, highlight_status ? amber : ice, 1U, 94U, glyph_5x7);
    DrawText(rgba8, "CLEAN-ROOM UDP LOBBY  UP TO 4 SQUAD SLOTS", 30U, 418U, muted, 1U, 94U,
        glyph_5x7);
}
} // namespace omega::app
