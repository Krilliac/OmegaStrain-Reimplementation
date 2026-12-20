#pragma once

#include "ipca_ui_theme.h"
#include "vanilla_fnt_text_renderer.h"
#include "omega/multiplayer/mp_lobby_controller.h"
#include "omega/multiplayer/mp_menu.h"

#include <algorithm>
#include <array>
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
    ServerRow0,
    ServerRow1,
    ServerRow2,
    ServerRow3,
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
    bool vanilla_disc_style = false;
    VanillaBitmapFontView vanilla_font{};
    const std::uint8_t* disc_backdrop_rgba8 = nullptr;
    std::uint32_t disc_backdrop_width = 0U;
    std::uint32_t disc_backdrop_height = 0U;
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

[[nodiscard]] constexpr Rect ServerRowRect(const std::size_t index) noexcept
{
    return Rect{24U, 270U + static_cast<std::uint32_t>(index) * 24U, 592U, 21U};
}

[[nodiscard]] constexpr PcMpLobbyRegion ServerRowRegion(const std::size_t index) noexcept
{
    switch (index)
    {
    case 0U:
        return PcMpLobbyRegion::ServerRow0;
    case 1U:
        return PcMpLobbyRegion::ServerRow1;
    case 2U:
        return PcMpLobbyRegion::ServerRow2;
    case 3U:
        return PcMpLobbyRegion::ServerRow3;
    default:
        return PcMpLobbyRegion::None;
    }
}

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

inline void DrawIpcaTextFittedLobby(const ipca_ui::Rgba8Surface s,
    const std::string_view text, const float x, const float y,
    const float pixel_height, const ipca_ui::Rgba8 color,
    const float max_width, const float tracking = 0.14F,
    const bool drop_shadow = true,
    const ipca_ui::Rgba8 glow_color = {0U, 0U, 0U, 0U},
    const float min_height = 7.0F) noexcept
{
    if (!s.valid() || text.empty() || max_width <= 0.0F || pixel_height <= 0.0F)
        return;
    const float measured = ipca_ui::MeasureIpcaTextWidth(text, pixel_height, tracking);
    float eff_h = pixel_height;
    float eff_y = y;
    if (measured > max_width && measured > 1.0e-3F)
    {
        eff_h = std::max(min_height, pixel_height * (max_width / measured));
        eff_y = y + (pixel_height - eff_h) * 0.5F;
    }
    ipca_ui::DrawIpcaTextRgba8(
        s, text, x, eff_y, eff_h, color, tracking, drop_shadow, glow_color, max_width);
}
} // namespace pc_mp_lobby_detail

// [any thread; reentrant] Half-open hit testing over the 640x448 MP lobby layout.
[[nodiscard]] inline PcMpLobbyRegion PcMpLobbyHitAt(
    const int x, const int y, const bool in_session,
    const multiplayer::MpScreen screen,
    const std::size_t discovered_server_count = 0U) noexcept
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
    if (safe_screen == multiplayer::MpScreen::ServerList && discovered_server_count > 0U)
    {
        const std::size_t visible_servers = std::min<std::size_t>(discovered_server_count, 4U);
        for (std::size_t si = 0U; si < visible_servers; ++si)
        {
            if (ServerRowRect(si).Contains(x, y))
                return ServerRowRegion(si);
        }
    }
    return PcMpLobbyRegion::None;
}

// [any thread; allocation-free] Rasterizes the opaque 640x448 RGBA8 IPCA Agency
// multiplayer menu or live lobby view into `rgba8`. Trailing bytes untouched.
template <typename GlyphFn>
inline void RasterizePcMpLobby(const std::span<std::byte> rgba8,
    const PcMpLobbyRenderData& data, GlyphFn&& glyph_5x7)
{
    (void)glyph_5x7;
    using namespace pc_mp_lobby_detail;
    using namespace ipca_ui;
    const Rgba8Surface s = MakeSurface(rgba8, kMpLobbyWidth, kMpLobbyHeight);
    if (!s.valid())
        return;

    const bool hc = data.high_contrast;
    if (data.vanilla_disc_style && !hc)
    {
        const bool has_disc_backdrop =
            data.disc_backdrop_rgba8 != nullptr &&
            data.disc_backdrop_width > 0U && data.disc_backdrop_height > 0U;
        vanilla_fnt_detail::DrawPs2DiscModalBackdropRgba8(s, data.disc_backdrop_rgba8,
            data.disc_backdrop_width, data.disc_backdrop_height, 255U, false);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, 626.0F, 11.5F);
        if (!has_disc_backdrop)
            vanilla_fnt_detail::DrawPs2MetallicRule(s, 14.0F, 626.0F, 436.5F);
        vanilla_fnt_detail::DrawPs2MetallicRule(s, 22.0F, 618.0F, 71.0F);

        const Rgba8 ps2_white{238U, 246U, 255U, 255U};
        const Rgba8 ps2_ice{148U, 214U, 252U, 255U};
        const Rgba8 ps2_silver{186U, 212U, 232U, 244U};
        const Rgba8 ps2_muted{128U, 162U, 192U, 232U};
        const Rgba8 ps2_gold{248U, 214U, 96U, 255U};
        const Rgba8 ps2_green{92U, 218U, 148U, 255U};
        const Rgba8 ps2_amber{255U, 204U, 123U, 255U};
        const Rgba8 ps2_glow{54U, 152U, 238U, 108U};
        const Rgba8 ps2_hairline{122U, 160U, 194U, 110U};

        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "IPCA NETWORK // CO-OP LAN",
            28.0F, 19.0F, 8.8F, ps2_ice, true, {0U, 0U, 0U, 0U}, 380.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
            data.in_session ? "SQUAD LOBBY" : "LAN MULTIPLAYER",
            28.0F, 35.0F, 14.5F, ps2_white, true, ps2_glow, 380.0F);

        const auto draw_vbtn = [&](const Rect rect, const PcMpLobbyRegion region,
                                   const std::string_view label, const Rgba8 fg,
                                   const bool enabled) {
            const bool hov = enabled && data.hovered == region;
            FillRoundedRectAa(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
                static_cast<float>(rect.width), static_cast<float>(rect.height), 2.0F,
                hov ? Rgba8{18U, 52U, 86U, 235U} : Rgba8{7U, 20U, 34U, 224U},
                hov ? ps2_ice : (enabled ? Rgba8{120U, 162U, 198U, 220U} : Rgba8{66U, 88U, 110U, 180U}),
                hov ? 1.4F : 1.0F);
            const float tw = std::min(static_cast<float>(rect.width) - 12.0F,
                MeasureVanillaBitmapTextWidth(data.vanilla_font, label, 9.6F, 1.0F));
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, label,
                static_cast<float>(rect.x) + (static_cast<float>(rect.width) - tw) * 0.5F,
                static_cast<float>(rect.y) + (static_cast<float>(rect.height) - 9.6F) * 0.5F,
                9.6F, enabled ? fg : ps2_muted, true, {0U, 0U, 0U, 0U},
                static_cast<float>(rect.width) - 12.0F);
        };
        draw_vbtn(kCloseButton, PcMpLobbyRegion::CloseButton, "ESC CLOSE", ps2_white, true);

        if (!data.in_session)
        {
            const multiplayer::MpScreen screen =
                multiplayer::IsKnownMpScreen(data.menu.screen) ? data.menu.screen
                                                               : multiplayer::MpScreen::Root;
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, ScreenTitle(screen),
                28.0F, 84.0F, 9.5F, ps2_ice, true, {0U, 0U, 0U, 0U}, 580.0F);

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
                if (editing_row)
                {
                    FillRectBlend(s, static_cast<int>(rect.x), static_cast<int>(rect.y),
                        static_cast<int>(rect.width), static_cast<int>(rect.height),
                        Rgba8{16U, 42U, 68U, 232U});
                    FillRectBlend(s, static_cast<int>(rect.x), static_cast<int>(rect.y),
                        static_cast<int>(rect.width), 2, ps2_amber);
                    FillRectBlend(s, static_cast<int>(rect.x),
                        static_cast<int>(rect.y + rect.height - 2U),
                        static_cast<int>(rect.width), 2, ps2_amber);
                    FillRectBlend(s, static_cast<int>(rect.x), static_cast<int>(rect.y),
                        2, static_cast<int>(rect.height), ps2_amber);
                    FillRectBlend(s, static_cast<int>(rect.x + rect.width - 2U),
                        static_cast<int>(rect.y), 2, static_cast<int>(rect.height), ps2_amber);
                }
                else if (focused)
                {
                    vanilla_fnt_detail::DrawPs2SelectionBrackets(s,
                        static_cast<float>(rect.x) + 8.0F, static_cast<float>(rect.y) + 11.0F,
                        static_cast<float>(rect.width) - 16.0F, 13.0F);
                }
                else if (hovered)
                {
                    FillRoundedRectAa(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
                        static_cast<float>(rect.width), static_cast<float>(rect.height), 2.0F,
                        Rgba8{14U, 42U, 72U, 155U}, Rgba8{120U, 194U, 248U, 195U}, 1.0F);
                }
                else
                {
                    DrawLineAa(s, static_cast<float>(rect.x),
                        static_cast<float>(rect.y + rect.height),
                        static_cast<float>(rect.x + rect.width),
                        static_cast<float>(rect.y + rect.height), 0.75F, ps2_hairline);
                }

                StackText label;
                switch (screen)
                {
                case multiplayer::MpScreen::Root:
                    if (i == 0U) label.Append("HOST GAME");
                    else if (i == 1U) label.Append("DIRECT CONNECT");
                    else if (i == 2U) label.Append("SERVER LIST");
                    else label.Append("BACK");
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
                        if (editing_row) label.Append("_");
                    }
                    else if (i == 2U) label.Append("START HOST");
                    else label.Append("BACK");
                    break;
                case multiplayer::MpScreen::DirectConnect:
                    if (i == 0U)
                    {
                        label.Append("TARGET: ");
                        label.Append(data.menu.connection_target.empty()
                                         ? "127.0.0.1:0"
                                         : data.menu.connection_target.view());
                        if (editing_row) label.Append("_");
                    }
                    else if (i == 1U) label.Append("CONNECT");
                    else label.Append("BACK");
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
                    else if (i == 1U) label.Append("REFRESH LIST");
                    else label.Append("BACK");
                    break;
                }
                const Rgba8 txt_col = editing_row
                    ? ps2_amber
                    : (focused ? ps2_gold : (hovered ? ps2_white : ps2_silver));
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, label.View(),
                    static_cast<float>(rect.x) + 18.0F, static_cast<float>(rect.y) + 12.5F,
                    11.5F, txt_col, true, focused ? ps2_glow : Rgba8{0U, 0U, 0U, 0U}, 556.0F);
            }

            if (screen == multiplayer::MpScreen::ServerList && !data.discovered_servers.empty())
            {
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, "DISCOVERED LAN / LOOPBACK SERVERS",
                    28.0F, 256.0F, 8.6F, ps2_ice, true, {0U, 0U, 0U, 0U}, 580.0F);
                const std::size_t visible =
                    std::min<std::size_t>(data.discovered_servers.size(), 4U);
                const std::size_t sel = std::min(data.selected_server_index, visible - 1U);
                for (std::size_t si = 0U; si < visible; ++si)
                {
                    const auto& entry = data.discovered_servers[si];
                    const float sy = 270.0F + static_cast<float>(si) * 24.0F;
                    const bool is_sel = (si == sel);
                    const bool is_hov = !is_sel && data.hovered == ServerRowRegion(si);
                    if (is_sel)
                    {
                        vanilla_fnt_detail::DrawPs2SelectionBrackets(s, 30.0F, sy + 5.0F, 580.0F, 9.5F);
                    }
                    else if (is_hov)
                    {
                        FillRoundedRectAa(s, 24.0F, sy, 592.0F, 21.0F, 2.0F,
                            Rgba8{14U, 42U, 72U, 155U}, Rgba8{120U, 194U, 248U, 195U}, 1.0F);
                    }
                    StackText line;
                    line.Append(entry.name.empty() ? "OPENOMEGA" : entry.name);
                    line.Append("  -  ");
                    line.Append(entry.address);
                    line.Append("  -  ");
                    line.AppendU32(entry.players);
                    line.AppendChar('/');
                    line.AppendU32(entry.max_players);
                    line.Append(entry.in_match ? "  MATCH" : "  LOBBY");
                    DrawVanillaBitmapTextRgba8(s, data.vanilla_font, line.View(),
                        34.0F, sy + 5.5F, 9.0F,
                        is_sel ? ps2_gold : (is_hov ? ps2_white : ps2_silver), true,
                        {0U, 0U, 0U, 0U}, 572.0F);
                }
            }

            vanilla_fnt_detail::DrawPs2MetallicRule(s, 22.0F, 618.0F, 364.5F);
            const std::string_view footer_status = !data.status_line.empty()
                ? data.status_line
                : (data.menu.editing ? "EDITING TEXT  ENTER DONE  ESC CANCEL"
                                     : "CLEAN-ROOM UDP LOBBY  NO RETAIL ONLINE PROTOCOL");
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, footer_status,
                28.0F, 371.0F, 8.2F,
                !data.status_line.empty() || data.menu.editing ? ps2_gold : ps2_ice,
                true, {0U, 0U, 0U, 0U}, 584.0F);
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
                "[UP/DN] SELECT    [ENTER] CONFIRM    [ESC] BACK",
                28.0F, 384.0F, 7.8F, ps2_silver, false, {0U, 0U, 0U, 0U}, 584.0F);
            return;
        }

        StackText header_meta;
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
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, header_meta.View(),
            28.0F, 84.0F, 8.8F, ps2_ice, true, {0U, 0U, 0U, 0U}, 584.0F);

        bool local_ready = false;
        for (std::uint32_t i = 0U; i < multiplayer::kMpMaxSquadSlots; ++i)
        {
            const Rect rect = RowRect(i);
            const multiplayer::MpLobbySlotView& slot = data.lobby.slots[i];
            const bool is_local = slot.occupied && slot.slot_index == data.lobby.local_slot;
            if (is_local)
                local_ready = slot.ready;
            if (is_local)
            {
                vanilla_fnt_detail::DrawPs2SelectionBrackets(s,
                    static_cast<float>(rect.x) + 8.0F, static_cast<float>(rect.y) + 11.0F,
                    static_cast<float>(rect.width) - 16.0F, 13.0F);
            }
            else
            {
                DrawLineAa(s, static_cast<float>(rect.x),
                    static_cast<float>(rect.y + rect.height),
                    static_cast<float>(rect.x + rect.width),
                    static_cast<float>(rect.y + rect.height), 0.75F, ps2_hairline);
            }
            StackText row_text;
            row_text.Append("SLOT ");
            row_text.AppendU32(i + 1U);
            row_text.Append("  -  ");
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
            DrawVanillaBitmapTextRgba8(s, data.vanilla_font, row_text.View(),
                static_cast<float>(rect.x) + 18.0F, static_cast<float>(rect.y) + 12.5F,
                11.0F, is_local ? ps2_gold : (slot.occupied ? ps2_white : ps2_muted), true,
                is_local ? ps2_glow : Rgba8{0U, 0U, 0U, 0U}, 450.0F);
            if (slot.occupied)
            {
                DrawVanillaBitmapTextRgba8(s, data.vanilla_font, slot.ready ? "READY" : "WAIT",
                    static_cast<float>(rect.x) + 506.0F, static_cast<float>(rect.y) + 12.5F,
                    10.5F, slot.ready ? ps2_green : ps2_amber, true, {0U, 0U, 0U, 0U}, 84.0F);
            }
        }

        const bool ready_enabled = data.lobby.state == multiplayer::MpSessionState::Lobby;
        const bool start_enabled = data.is_host && data.lobby.can_start_match &&
                                   data.lobby.state == multiplayer::MpSessionState::Lobby;
        draw_vbtn(kReadyButton, PcMpLobbyRegion::ReadyButton,
            local_ready ? "UNREADY [R]" : "READY [R]", ps2_ice, ready_enabled);
        draw_vbtn(kStartButton, PcMpLobbyRegion::StartButton, "START [F5]", ps2_gold, start_enabled);
        draw_vbtn(kLeaveButton, PcMpLobbyRegion::LeaveButton, "LEAVE [DEL]", ps2_white, true);

        vanilla_fnt_detail::DrawPs2MetallicRule(s, 22.0F, 618.0F, 364.5F);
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
                footer = "CLEAN-ROOM UDP LOBBY  UP TO 4 SQUAD SLOTS";
        }
        const bool highlight_status = !data.status_line.empty() ||
                                      data.lobby.last_reject_reason.has_value() ||
                                      data.lobby.last_disconnect_reason.has_value() ||
                                      data.lobby.last_error_code.has_value();
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font, footer,
            28.0F, 371.0F, 8.2F, highlight_status ? ps2_gold : ps2_ice, true,
            {0U, 0U, 0U, 0U}, 584.0F);
        DrawVanillaBitmapTextRgba8(s, data.vanilla_font,
            "[R] READY    [F5] START MATCH    [DEL] LEAVE",
            28.0F, 384.0F, 7.8F, ps2_silver, false, {0U, 0U, 0U, 0U}, 584.0F);
        return;
    }
    const IpcaPalette p = IpcaPalette::Make(hc);
    const Rgba8 amber_edit{255U, 204U, 123U, 255U};

    // Opaque deep-navy IPCA Agency backdrop (alpha=255 everywhere).
    ClearSurface(s, p.backdrop_opaque);

    // Top header band (y = 0..71) with glowing electric-blue rules & left accent bar at x=24..26.
    for (int y = 0; y < 71; ++y)
    {
        const float t = static_cast<float>(y) / 71.0F;
        const Rgba8 band = hc
            ? Rgba8{0U, 0U, 0U, 255U}
            : LerpColor(Rgba8{15U, 38U, 68U, 255U}, Rgba8{9U, 19U, 33U, 255U}, t);
        FillRectBlend(s, 0, y, static_cast<int>(kMpLobbyWidth), 1, band);
    }
    FillRectBlend(s, 24, 22, 3, 34, hc ? Rgba8{255U, 255U, 0U, 255U} : p.cyan_bright);
    DrawLineAa(s, 24.0F, 5.5F, 616.0F, 5.5F, 1.4F,
        p.electric_blue, p.electric_glow, 2.0F);
    DrawLineAa(s, 24.0F, 71.0F, 616.0F, 71.0F, 1.4F, p.electric_blue, p.electric_glow, 2.0F);

    DrawIpcaTextRgba8(s, "OPENOMEGA  //  IPCA MULTIPLAYER", 38.0F, 19.0F, 9.5F, p.cyan_bright,
        0.16F, false);
    DrawIpcaTextRgba8(s, data.in_session ? "SQUAD LOBBY" : "LAN MULTIPLAYER", 36.0F, 34.0F, 18.0F,
        p.ink, 0.16F, true, WithAlpha(p.electric_blue, 95U));

    const auto draw_button = [&](const Rect rect, const PcMpLobbyRegion region,
                                 const Rgba8 base_bg, const bool enabled) {
        const bool is_hovered = enabled && data.hovered == region;
        const Rgba8 fill = !enabled
            ? (hc ? Rgba8{8U, 8U, 8U, 255U} : Rgba8{12U, 22U, 34U, 255U})
            : (is_hovered ? p.row_hover : base_bg);
        const Rgba8 border_col = !enabled
            ? p.dimmed
            : (is_hovered ? p.cyan_bright : p.electric_blue);
        FillRoundedRectAa(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
            static_cast<float>(rect.width), static_cast<float>(rect.height), 3.0F,
            fill, border_col, is_hovered ? 1.5F : 1.0F);
    };

    const Rgba8 btn_primary = hc ? Rgba8{20U, 20U, 20U, 255U} : Rgba8{20U, 48U, 78U, 255U};
    const Rgba8 btn_secondary = hc ? Rgba8{14U, 14U, 14U, 255U} : Rgba8{16U, 34U, 54U, 255U};

    draw_button(kCloseButton, PcMpLobbyRegion::CloseButton, btn_secondary, true);
    {
        const float w = MeasureIpcaTextWidth("ESC CLOSE", 11.5F, 0.14F);
        DrawIpcaTextRgba8(s, "ESC CLOSE",
            static_cast<float>(kCloseButton.x) + (static_cast<float>(kCloseButton.width) - w) * 0.5F,
            static_cast<float>(kCloseButton.y) + 8.5F, 11.5F, p.ink, 0.14F, true);
    }

    if (!data.in_session)
    {
        const multiplayer::MpScreen screen =
            multiplayer::IsKnownMpScreen(data.menu.screen) ? data.menu.screen
                                                           : multiplayer::MpScreen::Root;
        DrawIpcaTextRgba8(s, ScreenTitle(screen), 30.0F, 86.0F, 10.0F, p.cyan_bright, 0.16F, false);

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

            if (editing_row)
            {
                FillRectBlend(s, static_cast<int>(rect.x), static_cast<int>(rect.y),
                    static_cast<int>(rect.width), static_cast<int>(rect.height), p.row_selected);
                // Exact 2px crisp amber edit border (preserves editing border inspection at Row1 top).
                FillRectBlend(s, static_cast<int>(rect.x), static_cast<int>(rect.y),
                    static_cast<int>(rect.width), 2, amber_edit);
                FillRectBlend(s, static_cast<int>(rect.x),
                    static_cast<int>(rect.y + rect.height - 2U),
                    static_cast<int>(rect.width), 2, amber_edit);
                FillRectBlend(s, static_cast<int>(rect.x), static_cast<int>(rect.y),
                    2, static_cast<int>(rect.height), amber_edit);
                FillRectBlend(s, static_cast<int>(rect.x + rect.width - 2U),
                    static_cast<int>(rect.y), 2, static_cast<int>(rect.height), amber_edit);
            }
            else if (focused)
            {
                DrawIpcaSelectionBrackets(s, static_cast<float>(rect.x),
                    static_cast<float>(rect.y), static_cast<float>(rect.width),
                    static_cast<float>(rect.height), hc);
            }
            else
            {
                FillRoundedRectAa(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
                    static_cast<float>(rect.width), static_cast<float>(rect.height), 3.0F,
                    hovered ? p.row_hover : p.row_bg,
                    hovered ? (hc ? p.gold : p.cyan_bright) : WithAlpha(p.border, 175U),
                    hovered ? 1.3F : 1.0F);
            }

            StackText label;
            switch (screen)
            {
            case multiplayer::MpScreen::Root:
                if (i == 0U) label.Append("HOST GAME");
                else if (i == 1U) label.Append("DIRECT CONNECT");
                else if (i == 2U) label.Append("SERVER LIST");
                else label.Append("BACK");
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
                else if (i == 2U) label.Append("START HOST");
                else label.Append("BACK");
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
                else if (i == 1U) label.Append("CONNECT");
                else label.Append("BACK");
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
                else if (i == 1U) label.Append("REFRESH LIST");
                else label.Append("BACK");
                break;
            }
            const Rgba8 txt_col = editing_row ? amber_edit : (focused ? p.gold : p.ink);
            DrawIpcaTextFittedLobby(s, label.View(), static_cast<float>(rect.x) + 18.0F,
                static_cast<float>(rect.y) + 12.5F, 13.0F, txt_col, 556.0F, 0.15F, true,
                focused ? WithAlpha(p.electric_blue, 95U) : Rgba8{0U, 0U, 0U, 0U}, 7.0F);
        }

        if (screen == multiplayer::MpScreen::ServerList && !data.discovered_servers.empty())
        {
            DrawIpcaTextRgba8(s, "DISCOVERED LAN / LOOPBACK SERVERS", 30.0F, 256.0F, 9.0F,
                p.cyan_bright, 0.15F, false);
            const std::size_t visible =
                std::min<std::size_t>(data.discovered_servers.size(), 4U);
            const std::size_t sel = std::min(data.selected_server_index, visible - 1U);
            for (std::size_t si = 0U; si < visible; ++si)
            {
                const auto& entry = data.discovered_servers[si];
                const float sy = 270.0F + static_cast<float>(si) * 24.0F;
                const bool is_sel = (si == sel);
                const bool is_hov = !is_sel && data.hovered == ServerRowRegion(si);
                FillRoundedRectAa(s, 24.0F, sy, 592.0F, 21.0F, 2.5F,
                    is_sel ? p.row_selected : (is_hov ? p.row_hover : p.row_bg),
                    is_sel ? p.cyan_bright
                           : (is_hov ? (hc ? p.gold : p.cyan_bright) : WithAlpha(p.border, 150U)),
                    is_hov ? 1.3F : 1.0F);
                StackText line;
                line.Append(entry.name.empty() ? "OPENOMEGA" : entry.name);
                line.Append("  //  ");
                line.Append(entry.address);
                line.Append("  //  ");
                line.AppendU32(entry.players);
                line.AppendChar('/');
                line.AppendU32(entry.max_players);
                line.Append(entry.in_match ? "  MATCH" : "  LOBBY");
                DrawIpcaTextFittedLobby(s, line.View(), 34.0F, sy + 6.0F, 9.5F,
                    is_sel ? p.gold : p.ink, 572.0F, 0.13F, false, {0U, 0U, 0U, 0U}, 7.0F);
            }
        }

        DrawLineAa(s, 24.0F, 374.0F, 616.0F, 374.0F, 1.2F, p.electric_blue, p.electric_glow, 1.8F);
        const std::string_view footer_status = !data.status_line.empty()
            ? data.status_line
            : (data.menu.editing ? "EDITING TEXT  ENTER DONE  ESC CANCEL"
                                 : "LAWFUL CLEAN-ROOM UDP LOBBY  NO RETAIL ONLINE PROTOCOL");
        DrawIpcaTextRgba8(s, footer_status, 30.0F, 384.0F, 9.5F,
            !data.status_line.empty() || data.menu.editing ? p.gold : p.cyan_bright, 0.14F, false,
            {0U, 0U, 0U, 0U}, 580.0F);
        float kx = 30.0F;
        kx = DrawIpcaKeyLegendPill(s, kx, 408.0F, "UP/DN", "SELECT", hc);
        kx = DrawIpcaKeyLegendPill(s, kx, 408.0F, "ENTER", "CONFIRM", hc);
        (void)DrawIpcaKeyLegendPill(s, kx, 408.0F, "ESC", "BACK", hc);
        return;
    }

    // Live Lobby view (in_session == true).
    StackText header_meta;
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
    DrawIpcaTextRgba8(s, header_meta.View(), 28.0F, 85.0F, 9.5F, p.cyan_bright, 0.14F, false,
        {0U, 0U, 0U, 0U}, 584.0F);

    bool local_ready = false;
    for (std::uint32_t i = 0U; i < multiplayer::kMpMaxSquadSlots; ++i)
    {
        const Rect rect = RowRect(i);
        const multiplayer::MpLobbySlotView& slot = data.lobby.slots[i];
        const bool is_local = slot.occupied && slot.slot_index == data.lobby.local_slot;
        if (is_local)
            local_ready = slot.ready;

        if (is_local)
        {
            DrawIpcaSelectionBrackets(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
                static_cast<float>(rect.width), static_cast<float>(rect.height), hc);
        }
        else
        {
            FillRoundedRectAa(s, static_cast<float>(rect.x), static_cast<float>(rect.y),
                static_cast<float>(rect.width), static_cast<float>(rect.height), 3.0F, p.row_bg,
                WithAlpha(slot.occupied ? (slot.ready ? p.cyan_bright : p.amber_warn) : p.border,
                    175U),
                1.0F);
        }

        StackText row_text;
        row_text.Append("SLOT ");
        row_text.AppendU32(i + 1U);
        row_text.Append("  //  ");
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
        DrawIpcaTextFittedLobby(s, row_text.View(), static_cast<float>(rect.x) + 18.0F,
            static_cast<float>(rect.y) + 12.5F, 12.5F,
            is_local ? p.gold : (slot.occupied ? p.ink : p.muted), 450.0F, 0.14F, true,
            {0U, 0U, 0U, 0U}, 7.0F);

        if (slot.occupied)
        {
            DrawIpcaTextRgba8(s, slot.ready ? "READY" : "WAIT",
                static_cast<float>(rect.x) + 506.0F, static_cast<float>(rect.y) + 12.5F, 12.0F,
                slot.ready ? p.green_ok : p.amber_warn, 0.14F, true);
        }
    }

    const bool ready_enabled = data.lobby.state == multiplayer::MpSessionState::Lobby;
    const bool start_enabled = data.is_host && data.lobby.can_start_match &&
                               data.lobby.state == multiplayer::MpSessionState::Lobby;

    const auto draw_centered_btn_label = [&](const Rect rect, const std::string_view txt,
                                             const Rgba8 fg) noexcept {
        const float max_w = static_cast<float>(rect.width) - 12.0F;
        const float measured = MeasureIpcaTextWidth(txt, 11.5F, 0.14F);
        const float eff_h = (measured > max_w && measured > 1.0e-3F)
            ? std::max(7.5F, 11.5F * (max_w / measured))
            : 11.5F;
        const float eff_w = std::min(max_w, MeasureIpcaTextWidth(txt, eff_h, 0.14F));
        const float tx =
            static_cast<float>(rect.x) + (static_cast<float>(rect.width) - eff_w) * 0.5F;
        const float ty =
            static_cast<float>(rect.y) + (static_cast<float>(rect.height) - eff_h) * 0.5F;
        DrawIpcaTextRgba8(s, txt, tx, ty, eff_h, fg, 0.14F, true, {0U, 0U, 0U, 0U}, max_w);
    };

    draw_button(kReadyButton, PcMpLobbyRegion::ReadyButton, btn_primary, ready_enabled);
    draw_centered_btn_label(kReadyButton, local_ready ? "UNREADY [R]" : "READY [R]",
        ready_enabled ? p.cyan_bright : p.muted);

    draw_button(kStartButton, PcMpLobbyRegion::StartButton, btn_primary, start_enabled);
    draw_centered_btn_label(kStartButton, "START [F5]", start_enabled ? p.gold : p.muted);

    draw_button(kLeaveButton, PcMpLobbyRegion::LeaveButton, btn_secondary, true);
    draw_centered_btn_label(kLeaveButton, "LEAVE [DEL]", p.ink);

    DrawLineAa(s, 24.0F, 374.0F, 616.0F, 374.0F, 1.2F, p.electric_blue, p.electric_glow, 1.8F);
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
            footer = "CLEAN-ROOM UDP LOBBY  UP TO 4 SQUAD SLOTS";
    }
    const bool highlight_status = !data.status_line.empty() ||
                                  data.lobby.last_reject_reason.has_value() ||
                                  data.lobby.last_disconnect_reason.has_value() ||
                                  data.lobby.last_error_code.has_value();
    DrawIpcaTextRgba8(s, footer, 30.0F, 384.0F, 9.5F, highlight_status ? p.gold : p.cyan_bright,
        0.14F, false, {0U, 0U, 0U, 0U}, 580.0F);
    float kx = 30.0F;
    kx = DrawIpcaKeyLegendPill(s, kx, 408.0F, "R", "READY", hc);
    kx = DrawIpcaKeyLegendPill(s, kx, 408.0F, "F5", "START MATCH", hc);
    (void)DrawIpcaKeyLegendPill(s, kx, 408.0F, "DEL", "LEAVE", hc);
}
} // namespace omega::app
