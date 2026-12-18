#include "enhanced_tactical_hud_view.h"
#include "pc_mp_lobby_view.h"
#include "pc_pause_menu_view.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using omega::app::kMpLobbyHeight;
using omega::app::kMpLobbyWidth;
using omega::app::PcMpLobbyHitAt;
using omega::app::PcMpLobbyRegion;
using omega::app::PcMpLobbyRenderData;
using omega::app::RasterizePcMpLobby;
using omega::multiplayer::HostMode;
using omega::multiplayer::MpDisconnectReason;
using omega::multiplayer::MpLobbyPhase;
using omega::multiplayer::MpLobbySlotView;
using omega::multiplayer::MpMenuState;
using omega::multiplayer::MpRejectReason;
using omega::multiplayer::MpSanitizedName;
using omega::multiplayer::MpScreen;
using omega::multiplayer::MpSessionError;
using omega::multiplayer::MpSessionRole;
using omega::multiplayer::MpSessionState;
using omega::multiplayer::MpTextFieldKind;
using omega::multiplayer::MpTextInsert;

constexpr std::size_t kFrameBytes =
    static_cast<std::size_t>(kMpLobbyWidth) * kMpLobbyHeight * 4U;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] std::array<std::uint8_t, 7U> TestGlyph(const char ch) noexcept
{
    if (ch == ' ')
        return {};
    const auto bits = static_cast<std::uint8_t>((static_cast<unsigned>(ch) & 0x1FU) | 0x11U);
    return {0x1FU, bits, 0x11U, bits, 0x11U, bits, 0x1FU};
}

[[nodiscard]] std::array<std::uint8_t, 4U> PixelAt(
    const std::span<const std::byte> frame, const std::uint32_t x, const std::uint32_t y) noexcept
{
    const std::size_t offset = (static_cast<std::size_t>(y) * kMpLobbyWidth + x) * 4U;
    return {
        std::to_integer<std::uint8_t>(frame[offset + 0U]),
        std::to_integer<std::uint8_t>(frame[offset + 1U]),
        std::to_integer<std::uint8_t>(frame[offset + 2U]),
        std::to_integer<std::uint8_t>(frame[offset + 3U]),
    };
}

[[nodiscard]] bool AllOpaque(const std::span<const std::byte> frame) noexcept
{
    for (std::size_t i = 3U; i < kFrameBytes; i += 4U)
    {
        if (frame[i] != std::byte{255U})
            return false;
    }
    return true;
}

void TestHitTestingMenuAndLobbyScreens()
{
    // Out-of-bounds coordinates always return None.
    const int imin = std::numeric_limits<int>::min();
    const int imax = std::numeric_limits<int>::max();
    for (const int bad : {imin, -1, 640, 1000, imax})
    {
        Check(PcMpLobbyHitAt(bad, 120, false, MpScreen::Root) == PcMpLobbyRegion::None &&
                  PcMpLobbyHitAt(100, bad, false, MpScreen::Root) == PcMpLobbyRegion::None &&
                  PcMpLobbyHitAt(bad, 340, true, MpScreen::Root) == PcMpLobbyRegion::None &&
                  PcMpLobbyHitAt(100, bad, true, MpScreen::Root) == PcMpLobbyRegion::None,
            "out-of-bounds coordinates return PcMpLobbyRegion::None");
    }

    // Close button half-open edges in both menu and live lobby modes.
    for (const bool in_session : {false, true})
    {
        Check(PcMpLobbyHitAt(430, 34, in_session, MpScreen::Root) == PcMpLobbyRegion::CloseButton &&
                  PcMpLobbyHitAt(615, 61, in_session, MpScreen::Root) ==
                      PcMpLobbyRegion::CloseButton &&
                  PcMpLobbyHitAt(429, 34, in_session, MpScreen::Root) == PcMpLobbyRegion::None &&
                  PcMpLobbyHitAt(616, 34, in_session, MpScreen::Root) == PcMpLobbyRegion::None &&
                  PcMpLobbyHitAt(430, 33, in_session, MpScreen::Root) == PcMpLobbyRegion::None &&
                  PcMpLobbyHitAt(430, 62, in_session, MpScreen::Root) == PcMpLobbyRegion::None,
            "CloseButton enforces exact half-open boundaries");
    }

    // Root & HostGame have 4 rows; DirectConnect & ServerList have 3 rows.
    for (const MpScreen screen : {MpScreen::Root, MpScreen::HostGame})
    {
        Check(PcMpLobbyHitAt(24, 112, false, screen) == PcMpLobbyRegion::Row0 &&
                  PcMpLobbyHitAt(615, 149, false, screen) == PcMpLobbyRegion::Row0 &&
                  PcMpLobbyHitAt(100, 155, false, screen) == PcMpLobbyRegion::None &&
                  PcMpLobbyHitAt(100, 160, false, screen) == PcMpLobbyRegion::Row1 &&
                  PcMpLobbyHitAt(100, 208, false, screen) == PcMpLobbyRegion::Row2 &&
                  PcMpLobbyHitAt(100, 256, false, screen) == PcMpLobbyRegion::Row3 &&
                  PcMpLobbyHitAt(100, 340, false, screen) == PcMpLobbyRegion::None,
            "4-row menu screens hit Row0..Row3 with gaps and ignore lobby buttons");
    }
    for (const MpScreen screen : {MpScreen::DirectConnect, MpScreen::ServerList})
    {
        Check(PcMpLobbyHitAt(100, 120, false, screen) == PcMpLobbyRegion::Row0 &&
                  PcMpLobbyHitAt(100, 170, false, screen) == PcMpLobbyRegion::Row1 &&
                  PcMpLobbyHitAt(100, 220, false, screen) == PcMpLobbyRegion::Row2 &&
                  PcMpLobbyHitAt(100, 260, false, screen) == PcMpLobbyRegion::None,
            "3-row menu screens hit Row0..Row2 and leave Row3 inactive");
    }

    // Unknown screen enum fails safe to Root layout without UB.
    const auto unknown_screen = static_cast<MpScreen>(99U);
    Check(PcMpLobbyHitAt(100, 120, false, unknown_screen) == PcMpLobbyRegion::Row0,
        "unknown MpScreen enum safely falls back to Root row layout");

    // Live lobby mode hits Ready/Start/Leave buttons with gaps and ignores menu rows.
    Check(PcMpLobbyHitAt(24, 332, true, MpScreen::Root) == PcMpLobbyRegion::ReadyButton &&
              PcMpLobbyHitAt(207, 361, true, MpScreen::Root) == PcMpLobbyRegion::ReadyButton &&
              PcMpLobbyHitAt(215, 345, true, MpScreen::Root) == PcMpLobbyRegion::None &&
              PcMpLobbyHitAt(228, 332, true, MpScreen::Root) == PcMpLobbyRegion::StartButton &&
              PcMpLobbyHitAt(411, 361, true, MpScreen::Root) == PcMpLobbyRegion::StartButton &&
              PcMpLobbyHitAt(420, 345, true, MpScreen::Root) == PcMpLobbyRegion::None &&
              PcMpLobbyHitAt(432, 332, true, MpScreen::Root) == PcMpLobbyRegion::LeaveButton &&
              PcMpLobbyHitAt(615, 361, true, MpScreen::Root) == PcMpLobbyRegion::LeaveButton &&
              PcMpLobbyHitAt(100, 120, true, MpScreen::Root) == PcMpLobbyRegion::None,
        "live lobby mode hits Ready/Start/Leave buttons and ignores menu rows");
}

void TestRasterizeMenuEditingAndHighContrast()
{
    // Undersized buffer is left completely untouched.
    std::vector<std::byte> short_buf(kFrameBytes - 1U, std::byte{0x5AU});
    PcMpLobbyRenderData data{};
    RasterizePcMpLobby(short_buf, data, TestGlyph);
    Check(std::all_of(short_buf.begin(), short_buf.end(),
              [](const std::byte b) { return b == std::byte{0x5AU}; }),
        "undersized RGBA8 buffer is left completely untouched");

    // Full buffer + 8-byte sentinel tail: opaque, deterministic, tail untouched.
    std::vector<std::byte> root_frame(kFrameBytes + 8U, std::byte{0xA5U});
    RasterizePcMpLobby(root_frame, data, TestGlyph);
    Check(AllOpaque(root_frame) &&
              std::all_of(root_frame.begin() + static_cast<std::ptrdiff_t>(kFrameBytes),
                  root_frame.end(), [](const std::byte b) { return b == std::byte{0xA5U}; }),
        "Root menu raster writes full opaque 640x448 frame and preserves trailing bytes");

    std::vector<std::byte> root_repeat(kFrameBytes + 8U, std::byte{0x00U});
    RasterizePcMpLobby(root_repeat, data, TestGlyph);
    Check(std::equal(root_frame.begin(),
              root_frame.begin() + static_cast<std::ptrdiff_t>(kFrameBytes), root_repeat.begin()),
        "menu rasterization is bit-exact deterministic");

    // Distinct screens produce distinct frames.
    PcMpLobbyRenderData host_data{};
    host_data.menu.screen = MpScreen::HostGame;
    host_data.menu.host_mode = HostMode::Dedicated;
    host_data.menu.selection = 1U;
    for (const char ch : std::string_view("AlphaSquad"))
        MpTextInsert(host_data.menu.server_name, ch, MpTextFieldKind::Name);
    std::vector<std::byte> host_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(host_frame, host_data, TestGlyph);

    PcMpLobbyRenderData direct_data{};
    direct_data.menu.screen = MpScreen::DirectConnect;
    direct_data.menu.selection = 0U;
    for (const char ch : std::string_view("127.0.0.1:33333"))
        MpTextInsert(direct_data.menu.connection_target, ch, MpTextFieldKind::ConnectionTarget);
    std::vector<std::byte> direct_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(direct_frame, direct_data, TestGlyph);

    PcMpLobbyRenderData list_data{};
    list_data.menu.screen = MpScreen::ServerList;
    list_data.status_line = "NO LAN SERVERS FOUND";
    std::vector<std::byte> list_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(list_frame, list_data, TestGlyph);

    Check(host_frame != direct_frame && direct_frame != list_frame &&
              !std::equal(host_frame.begin(), host_frame.end(), root_frame.begin()),
        "HostGame, DirectConnect, ServerList, and Root render distinct frames");

    // Text editing draws amber border around the focused text-field row.
    PcMpLobbyRenderData edit_data = host_data;
    edit_data.menu.editing = true;
    std::vector<std::byte> edit_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(edit_frame, edit_data, TestGlyph);
    const auto border_px = PixelAt(edit_frame, 300U, 160U); // Row1 top border
    Check(edit_frame != host_frame && border_px == std::array<std::uint8_t, 4U>{255U, 204U, 123U, 255U},
        "editing a text field draws the amber focus border around the active row");

    // High-contrast palette uses pure black background and pure yellow accents.
    PcMpLobbyRenderData hc_data = data;
    hc_data.high_contrast = true;
    std::vector<std::byte> hc_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(hc_frame, hc_data, TestGlyph);
    const auto hc_bg = PixelAt(hc_frame, 4U, 400U);
    const auto hc_accent = PixelAt(hc_frame, 25U, 25U);
    Check(hc_bg == std::array<std::uint8_t, 4U>{0U, 0U, 0U, 255U} &&
              hc_accent == std::array<std::uint8_t, 4U>{255U, 255U, 0U, 255U} &&
              !std::equal(hc_frame.begin(), hc_frame.end(), root_frame.begin()),
        "high-contrast mode uses WCAG AAA black background and yellow accent palette");
}

void TestRasterizeLiveLobbyStates()
{
    PcMpLobbyRenderData lobby_data{};
    lobby_data.in_session = true;
    lobby_data.is_host = true;
    lobby_data.bound_port = 33333U;
    lobby_data.lobby.active = true;
    lobby_data.lobby.role = MpSessionRole::Host;
    lobby_data.lobby.state = MpSessionState::Lobby;
    lobby_data.lobby.phase = MpLobbyPhase::Lobby;
    lobby_data.lobby.session_id = 42U;
    lobby_data.lobby.connected_count = 2U;
    lobby_data.lobby.local_slot = 0U;
    lobby_data.lobby.can_start_match = false;
    lobby_data.lobby.slots[0U] = MpLobbySlotView{
        .slot_index = 0U,
        .occupied = true,
        .ready = true,
        .is_host = true,
        .player_name = *MpSanitizedName::From("HostLead"),
    };
    lobby_data.lobby.slots[1U] = MpLobbySlotView{
        .slot_index = 1U,
        .occupied = true,
        .ready = false,
        .is_host = false,
        .player_name = *MpSanitizedName::From("PeerTwo"),
    };

    std::vector<std::byte> waiting_frame(kFrameBytes + 8U, std::byte{0xC3U});
    RasterizePcMpLobby(waiting_frame, lobby_data, TestGlyph);
    Check(AllOpaque(waiting_frame) &&
              std::all_of(waiting_frame.begin() + static_cast<std::ptrdiff_t>(kFrameBytes),
                  waiting_frame.end(), [](const std::byte b) { return b == std::byte{0xC3U}; }),
        "live lobby raster writes full opaque frame and preserves trailing bytes");

    // Enabling can_start_match + hover updates the Start and Ready button pixels.
    PcMpLobbyRenderData ready_data = lobby_data;
    ready_data.lobby.slots[1U].ready = true;
    ready_data.lobby.can_start_match = true;
    ready_data.hovered = PcMpLobbyRegion::StartButton;
    std::vector<std::byte> ready_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(ready_frame, ready_data, TestGlyph);
    Check(!std::equal(ready_frame.begin(), ready_frame.end(), waiting_frame.begin()),
        "enabling can_start_match and button hover changes rendered lobby pixels");

    // Error / reject / disconnect footer variants render cleanly and distinctly.
    PcMpLobbyRenderData reject_data = lobby_data;
    reject_data.lobby.last_reject_reason = MpRejectReason::LobbyFull;
    std::vector<std::byte> reject_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(reject_frame, reject_data, TestGlyph);

    PcMpLobbyRenderData dc_data = lobby_data;
    dc_data.lobby.last_disconnect_reason = MpDisconnectReason::HeartbeatTimeout;
    std::vector<std::byte> dc_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(dc_frame, dc_data, TestGlyph);

    PcMpLobbyRenderData err_data = lobby_data;
    err_data.lobby.last_error_code = MpSessionError::PlayersNotReady;
    std::vector<std::byte> err_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(err_frame, err_data, TestGlyph);

    Check(reject_frame != dc_frame && dc_frame != err_frame && AllOpaque(reject_frame) &&
              AllOpaque(dc_frame) && AllOpaque(err_frame),
        "reject, disconnect, and session-error footer states render distinctly and opaquely");
}

void TestRasterizeDiscoveredServerList()
{
    PcMpLobbyRenderData empty_list{};
    empty_list.menu.screen = MpScreen::ServerList;
    std::vector<std::byte> empty_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(empty_frame, empty_list, TestGlyph);

    const std::array<omega::app::PcMpDiscoveredServerEntry, 2U> servers{{
        {.name = "ALPHA", .address = "127.0.0.1:41001", .players = 1U, .max_players = 4U, .in_match = false},
        {.name = "BRAVO", .address = "127.0.0.1:41002", .players = 2U, .max_players = 4U, .in_match = true},
    }};
    PcMpLobbyRenderData populated = empty_list;
    populated.discovered_servers = servers;
    populated.selected_server_index = 0U;
    std::vector<std::byte> pop0_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(pop0_frame, populated, TestGlyph);

    populated.selected_server_index = 1U;
    std::vector<std::byte> pop1_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(pop1_frame, populated, TestGlyph);

    populated.high_contrast = true;
    std::vector<std::byte> pop_hc_frame(kFrameBytes, std::byte{0U});
    RasterizePcMpLobby(pop_hc_frame, populated, TestGlyph);

    Check(pop0_frame != empty_frame && pop1_frame != pop0_frame &&
              pop_hc_frame != pop1_frame && AllOpaque(pop0_frame) &&
              AllOpaque(pop1_frame) && AllOpaque(pop_hc_frame),
        "discovered ServerList renders entries, selection changes, and high-contrast distinctly");
}

[[nodiscard]] std::array<std::uint8_t, 4U> PixelAtU8(
    const std::span<const std::uint8_t> frame, const std::uint32_t width,
    const std::uint32_t x, const std::uint32_t y) noexcept
{
    const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4U;
    return {
        frame[offset + 0U],
        frame[offset + 1U],
        frame[offset + 2U],
        frame[offset + 3U],
    };
}

[[nodiscard]] bool AllOpaqueU8(
    const std::span<const std::uint8_t> frame, const std::size_t byte_count) noexcept
{
    for (std::size_t i = 3U; i < byte_count; i += 4U)
    {
        if (frame[i] != 255U)
            return false;
    }
    return true;
}

[[nodiscard]] constexpr bool RectsOverlap(
    const omega::app::EnhancedHudSubRect a, const omega::app::EnhancedHudSubRect b) noexcept
{
    return a.x < b.x + b.width && b.x < a.x + a.width &&
           a.y < b.y + b.height && b.y < a.y + a.height;
}

[[nodiscard]] constexpr bool PointInRect(
    const omega::app::EnhancedHudSubRect r, const std::uint32_t x, const std::uint32_t y) noexcept
{
    return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

void TestPcPauseMenuMainMissionSelectAndHighContrast()
{
    using namespace omega::app;
    constexpr std::uint32_t kW = kPcPauseMenuWidth;
    constexpr std::uint32_t kH = kPcPauseMenuHeight;
    constexpr std::size_t kBytes = static_cast<std::size_t>(kW) * kH * 4U;

    PcPauseMenuViewData data{};
    data.active_level_code = "TORONTO1";
    data.graphics_preset_label = "ENHANCED PC";
    data.movies_available = false;

    // Undersized buffer and zero dimensions are left completely untouched.
    std::vector<std::uint8_t> short_buf(kBytes - 1U, 0x5AU);
    RasterizePcPauseMenuRgba8(short_buf, kW, kH, data, TestGlyph);
    Check(std::all_of(short_buf.begin(), short_buf.end(),
              [](const std::uint8_t b) { return b == 0x5AU; }),
        "pause menu leaves undersized buffer untouched");

    std::vector<std::uint8_t> zero_buf(64U, 0x3CU);
    RasterizePcPauseMenuRgba8(zero_buf, 0U, kH, data, TestGlyph);
    RasterizePcPauseMenuRgba8(zero_buf, kW, 0U, data, TestGlyph);
    Check(std::all_of(zero_buf.begin(), zero_buf.end(),
              [](const std::uint8_t b) { return b == 0x3CU; }),
        "pause menu ignores zero width/height without writing");

    // Main mode: full opaque 640x448 frame, sentinel tail untouched, deterministic.
    std::vector<std::uint8_t> main0(kBytes + 8U, 0xA5U);
    RasterizePcPauseMenuRgba8(main0, kW, kH, data, TestGlyph);
    Check(AllOpaqueU8(main0, kBytes) &&
              std::all_of(main0.begin() + static_cast<std::ptrdiff_t>(kBytes), main0.end(),
                  [](const std::uint8_t b) { return b == 0xA5U; }),
        "pause menu Main mode writes opaque frame and preserves trailing sentinel bytes");

    std::vector<std::uint8_t> main0_repeat(kBytes, 0U);
    RasterizePcPauseMenuRgba8(main0_repeat, kW, kH, data, TestGlyph);
    Check(std::equal(main0.begin(), main0.begin() + static_cast<std::ptrdiff_t>(kBytes),
              main0_repeat.begin()),
        "pause menu Main mode rasterization is deterministic");

    // Selection change, out-of-bounds clamp, and movies_available toggle update pixels.
    data.selected_main_index = static_cast<std::size_t>(PcPauseMenuOption::ControlsGraphics);
    std::vector<std::uint8_t> main_sel3(kBytes, 0U);
    RasterizePcPauseMenuRgba8(main_sel3, kW, kH, data, TestGlyph);
    data.movies_available = true;
    std::vector<std::uint8_t> main_movies(kBytes, 0U);
    RasterizePcPauseMenuRgba8(main_movies, kW, kH, data, TestGlyph);
    data.selected_main_index = 99U; // Clamps safely to Quit
    std::vector<std::uint8_t> main_clamped(kBytes, 0U);
    RasterizePcPauseMenuRgba8(main_clamped, kW, kH, data, TestGlyph);
    Check(main_sel3 != main0_repeat && main_movies != main_sel3 &&
              main_clamped != main_movies && AllOpaqueU8(main_clamped, kBytes),
        "pause menu selection, movies availability, and out-of-range clamp render cleanly");

    // High-contrast Main mode uses pure black background and yellow frame.
    data.selected_main_index = 0U;
    data.high_contrast = true;
    std::vector<std::uint8_t> main_hc(kBytes, 0U);
    RasterizePcPauseMenuRgba8(main_hc, kW, kH, data, TestGlyph);
    Check(PixelAtU8(main_hc, kW, 4U, 4U) == std::array<std::uint8_t, 4U>{0U, 0U, 0U, 255U} &&
              PixelAtU8(main_hc, kW, 12U, 12U) ==
                  std::array<std::uint8_t, 4U>{255U, 255U, 0U, 255U} &&
              main_hc != main0_repeat,
        "pause menu high-contrast uses black background and yellow frame");

    // MissionSelect mode: empty list, then 18-level scrollable list.
    PcPauseMenuViewData ms_empty{};
    ms_empty.mode = PcPauseMenuMode::MissionSelect;
    ms_empty.active_level_code = "TORONTO1";
    std::vector<std::uint8_t> ms_empty_frame(kBytes, 0U);
    RasterizePcPauseMenuRgba8(ms_empty_frame, kW, kH, ms_empty, TestGlyph);
    Check(AllOpaqueU8(ms_empty_frame, kBytes),
        "pause menu MissionSelect handles empty mission span cleanly");

    std::vector<PcPauseMissionEntry> missions;
    missions.reserve(18U);
    for (std::uint32_t i = 0U; i < 18U; ++i)
    {
        PcPauseMissionEntry entry;
        entry.code = "MISSION" + std::to_string(i + 1U);
        entry.completed = (i < 5U);
        entry.best_time_ms = (i < 4U) ? (60'000U + i * 12'000U) : 0U;
        missions.push_back(std::move(entry));
    }

    PcPauseMenuViewData ms_data{};
    ms_data.mode = PcPauseMenuMode::MissionSelect;
    ms_data.active_level_code = "MISSION1";
    ms_data.graphics_preset_label = "ENHANCED PC";
    ms_data.missions = missions;

    ms_data.selected_mission_index = 0U;
    std::vector<std::uint8_t> ms_top(kBytes, 0U);
    RasterizePcPauseMenuRgba8(ms_top, kW, kH, ms_data, TestGlyph);

    ms_data.selected_mission_index = 9U;
    std::vector<std::uint8_t> ms_mid(kBytes, 0U);
    RasterizePcPauseMenuRgba8(ms_mid, kW, kH, ms_data, TestGlyph);

    ms_data.selected_mission_index = 17U;
    std::vector<std::uint8_t> ms_bot(kBytes, 0U);
    RasterizePcPauseMenuRgba8(ms_bot, kW, kH, ms_data, TestGlyph);

    ms_data.selected_mission_index = 999U; // Clamps cleanly to 17
    std::vector<std::uint8_t> ms_bot_clamped(kBytes, 0U);
    RasterizePcPauseMenuRgba8(ms_bot_clamped, kW, kH, ms_data, TestGlyph);

    Check(AllOpaqueU8(ms_top, kBytes) && AllOpaqueU8(ms_mid, kBytes) &&
              AllOpaqueU8(ms_bot, kBytes) && ms_top != ms_mid && ms_mid != ms_bot &&
              ms_bot == ms_bot_clamped && ms_top != ms_empty_frame,
        "18-level MissionSelect scrolls cleanly across top/mid/bottom and clamps OOB index");

    ms_data.high_contrast = true;
    std::vector<std::uint8_t> ms_hc(kBytes, 0U);
    RasterizePcPauseMenuRgba8(ms_hc, kW, kH, ms_data, TestGlyph);
    Check(PixelAtU8(ms_hc, kW, 4U, 4U) == std::array<std::uint8_t, 4U>{0U, 0U, 0U, 255U} &&
              ms_hc != ms_bot,
        "MissionSelect high-contrast mode renders black background and distinct palette");
}

void TestEnhancedTacticalHudSubRectsAndStates()
{
    using namespace omega::app;
    constexpr std::uint32_t kW = kEnhancedHudWidth;
    constexpr std::uint32_t kH = kEnhancedHudHeight;
    constexpr std::size_t kBytes = static_cast<std::size_t>(kW) * kH * 4U;

    static_assert(kEnhancedHudSubRectCount == 5U);
    static_assert(kEnhancedHudSubRects.size() == 5U);
    static_assert(!RectsOverlap(kEnhancedHudSubRects[0U], kEnhancedHudSubRects[1U]));
    static_assert(!RectsOverlap(kEnhancedHudSubRects[0U], kEnhancedHudSubRects[2U]));
    static_assert(!RectsOverlap(kEnhancedHudSubRects[1U], kEnhancedHudSubRects[2U]));
    static_assert(!RectsOverlap(kEnhancedHudSubRects[0U], kEnhancedHudSubRects[3U]));
    static_assert(!RectsOverlap(kEnhancedHudSubRects[0U], kEnhancedHudSubRects[4U]));
    static_assert(!RectsOverlap(kEnhancedHudSubRects[1U], kEnhancedHudSubRects[3U]));
    static_assert(!RectsOverlap(kEnhancedHudSubRects[1U], kEnhancedHudSubRects[4U]));
    static_assert(!RectsOverlap(kEnhancedHudSubRects[2U], kEnhancedHudSubRects[3U]));
    static_assert(!RectsOverlap(kEnhancedHudSubRects[2U], kEnhancedHudSubRects[4U]));

    for (const EnhancedHudSubRect r : kEnhancedHudSubRects)
    {
        Check(r.width > 0U && r.height > 0U && r.x + r.width <= kW && r.y + r.height <= kH,
            "every enhanced HUD sub-rect is non-empty and within 640x448 bounds");
    }

    EnhancedTacticalHudData data{};
    data.level_code = "TORONTO1";
    data.health_percent = 100U;
    data.ammo_in_mag = 24U;
    data.ammo_reserve = 96U;
    data.weapon_slot = 0U;
    data.weapon_label = "RIFLE";
    data.objectives_completed = 1U;
    data.objectives_total = 3U;
    data.objective_distance_meters = 42U;
    data.objective_bearing_arrow = '^';
    data.has_objective_target = true;
    data.awareness_level = 0U;

    // Undersized buffer and zero dimensions are left untouched.
    std::vector<std::uint8_t> short_buf(kBytes - 1U, 0x5AU);
    RasterizeEnhancedHudPanelRgba8(short_buf, kW, kH, data, TestGlyph);
    Check(std::all_of(short_buf.begin(), short_buf.end(),
              [](const std::uint8_t b) { return b == 0x5AU; }),
        "enhanced HUD leaves undersized buffer untouched");

    // Strict sub-rect isolation proof: pixels outside the 5 sub-rects remain 0x5A,
    // while every pixel inside all 5 sub-rects is opaque (alpha=255).
    std::vector<std::uint8_t> frame(kBytes + 8U, 0x5AU);
    RasterizeEnhancedHudPanelRgba8(frame, kW, kH, data, TestGlyph);
    bool outside_untouched = true;
    bool inside_opaque = true;
    for (std::uint32_t y = 0U; y < kH; ++y)
    {
        for (std::uint32_t x = 0U; x < kW; ++x)
        {
            bool inside = false;
            for (const EnhancedHudSubRect r : kEnhancedHudSubRects)
            {
                if (PointInRect(r, x, y))
                {
                    inside = true;
                    break;
                }
            }
            const auto px = PixelAtU8(frame, kW, x, y);
            if (inside)
            {
                if (px[3U] != 255U)
                    inside_opaque = false;
            }
            else
            {
                if (px != std::array<std::uint8_t, 4U>{0x5AU, 0x5AU, 0x5AU, 0x5AU})
                    outside_untouched = false;
            }
        }
    }
    const bool tail_untouched = std::all_of(
        frame.begin() + static_cast<std::ptrdiff_t>(kBytes), frame.end(),
        [](const std::uint8_t b) { return b == 0x5AU; });
    Check(outside_untouched && inside_opaque && tail_untouched,
        "enhanced HUD writes strictly inside the 5 sub-rects with opaque pixels and preserves exterior");

    // Health bar fill & color progression (100% green -> 50% amber -> 15% crimson -> 0% empty).
    // Segment 0 interior pixel at (14 + 9 + 4 + 4, 386 + 19 + 4) = (31, 409);
    // Segment 9 interior pixel at (14 + 9 + 4 + 9*18 + 4, 409) = (193, 409).
    const auto hp100_seg0 = PixelAtU8(frame, kW, 31U, 409U);
    const auto hp100_seg9 = PixelAtU8(frame, kW, 193U, 409U);
    Check(hp100_seg0[1U] > hp100_seg0[0U] && hp100_seg9 == hp100_seg0,
        "100% health lights all 10 health bar segments in green");

    data.health_percent = 50U;
    std::vector<std::uint8_t> hp50(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(hp50, kW, kH, data, TestGlyph);
    const auto hp50_seg0 = PixelAtU8(hp50, kW, 31U, 409U);
    const auto hp50_seg9 = PixelAtU8(hp50, kW, 193U, 409U);
    Check(hp50_seg0[0U] > 200U && hp50_seg0[1U] > 150U && hp50_seg9[0U] < 40U,
        "50% health renders amber on lower segments and leaves upper segments unlit");

    data.health_percent = 15U;
    std::vector<std::uint8_t> hp15(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(hp15, kW, kH, data, TestGlyph);
    const auto hp15_seg0 = PixelAtU8(hp15, kW, 31U, 409U);
    const auto hp15_seg5 = PixelAtU8(hp15, kW, 121U, 409U);
    Check(hp15_seg0[0U] > 200U && hp15_seg0[1U] < 100U && hp15_seg5[0U] < 40U,
        "15% health renders crimson on lower segments and leaves mid segments unlit");

    // Awareness colors on left accent stripe of [1] at (15, 410).
    const auto hidden_stripe = PixelAtU8(frame, kW, 15U, 410U);
    data.awareness_level = 1U;
    std::vector<std::uint8_t> search_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(search_frame, kW, kH, data, TestGlyph);
    const auto search_stripe = PixelAtU8(search_frame, kW, 15U, 410U);
    data.awareness_level = 2U;
    std::vector<std::uint8_t> alert_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(alert_frame, kW, kH, data, TestGlyph);
    const auto alert_stripe = PixelAtU8(alert_frame, kW, 15U, 410U);
    Check(hidden_stripe[1U] > hidden_stripe[0U] &&
              search_stripe[0U] > 200U && search_stripe[1U] > 150U &&
              alert_stripe[0U] > 200U && alert_stripe[1U] < 100U,
        "awareness levels 0/1/2 render distinct green/amber/crimson stealth accents");

    // Reticle states: normal vs aiming vs hit-marker on horizontal/vertical reticle bars [3]/[4].
    const auto normal_outer = PixelAtU8(frame, kW, 311U, 223U);
    const auto normal_inner = PixelAtU8(frame, kW, 315U, 223U);
    const auto normal_center = PixelAtU8(frame, kW, 319U, 223U);

    EnhancedTacticalHudData aim_data = data;
    aim_data.aiming = true;
    aim_data.hit_marker_active = false;
    aim_data.in_cover = true;
    aim_data.flashlight_on = true;
    aim_data.weapon_slot = 1U;
    std::vector<std::uint8_t> aim_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(aim_frame, kW, kH, aim_data, TestGlyph);
    const auto aim_outer = PixelAtU8(aim_frame, kW, 311U, 223U);
    const auto aim_inner = PixelAtU8(aim_frame, kW, 315U, 223U);

    EnhancedTacticalHudData hit_data = aim_data;
    hit_data.hit_marker_active = true;
    std::vector<std::uint8_t> hit_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(hit_frame, kW, kH, hit_data, TestGlyph);
    const auto hit_outer = PixelAtU8(hit_frame, kW, 311U, 223U);
    const auto hit_vert = PixelAtU8(hit_frame, kW, 319U, 215U);
    const auto hit_center = PixelAtU8(hit_frame, kW, 319U, 223U);

    Check(normal_center == std::array<std::uint8_t, 4U>{255U, 255U, 255U, 255U} &&
              hit_center == std::array<std::uint8_t, 4U>{255U, 255U, 255U, 255U} &&
              normal_outer[2U] > 200U && normal_inner[0U] < 40U &&
              aim_outer[0U] > 200U && aim_outer[1U] > 180U && aim_inner == aim_outer &&
              hit_outer[0U] > 200U && hit_outer[1U] < 80U && hit_vert == hit_outer,
        "reticle transitions cleanly between normal (wide gap), aiming (tight amber), and hit-marker (crimson)");

    // High-contrast mode uses black card background and yellow border.
    EnhancedTacticalHudData hc_data = data;
    hc_data.high_contrast = true;
    hc_data.has_objective_target = false;
    hc_data.ammo_in_mag = 0U;
    std::vector<std::uint8_t> hc_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(hc_frame, kW, kH, hc_data, TestGlyph);
    const auto hc_border = PixelAtU8(hc_frame, kW, 96U, 8U);
    const auto hc_bg = PixelAtU8(hc_frame, kW, 98U, 12U);
    Check(hc_border == std::array<std::uint8_t, 4U>{255U, 255U, 0U, 255U} &&
              hc_bg == std::array<std::uint8_t, 4U>{0U, 0U, 0U, 255U},
        "enhanced HUD high-contrast mode renders black cards with yellow borders");
}
} // namespace

int main()
{
    TestHitTestingMenuAndLobbyScreens();
    TestRasterizeMenuEditingAndHighContrast();
    TestRasterizeLiveLobbyStates();
    TestRasterizeDiscoveredServerList();
    TestPcPauseMenuMainMissionSelectAndHighContrast();
    TestEnhancedTacticalHudSubRectsAndStates();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " PC MP lobby view test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_pc_mp_lobby_view_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
