#include "enhanced_tactical_hud_view.h"
#include "pc_mp_lobby_view.h"
#include "pc_pause_menu_view.h"
#include "waypoint_transition.h"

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

    // Main mode: translucent IPCA deep-navy glass (alpha=216 outer), sentinel tail untouched,
    // deterministic across repeat invocations.
    std::vector<std::uint8_t> main0(kBytes + 8U, 0xA5U);
    RasterizePcPauseMenuRgba8(main0, kW, kH, data, TestGlyph);
    const auto outer_glass = PixelAtU8(main0, kW, 4U, 4U);
    Check(outer_glass[3U] == 216U && outer_glass[2U] > outer_glass[0U] &&
              std::all_of(main0.begin() + static_cast<std::ptrdiff_t>(kBytes), main0.end(),
                  [](const std::uint8_t b) { return b == 0xA5U; }),
        "pause menu Main mode renders translucent IPCA navy glass and preserves trailing bytes");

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
              main_clamped != main_movies,
        "pause menu selection, movies availability, and out-of-range clamp render cleanly");

    // High-contrast Main mode uses pure black translucent backdrop and bright yellow accents.
    data.selected_main_index = 0U;
    data.high_contrast = true;
    std::vector<std::uint8_t> main_hc(kBytes, 0U);
    RasterizePcPauseMenuRgba8(main_hc, kW, kH, data, TestGlyph);
    const auto hc_outer = PixelAtU8(main_hc, kW, 4U, 4U);
    const auto hc_rule = PixelAtU8(main_hc, kW, 100U, 15U);
    Check(hc_outer == std::array<std::uint8_t, 4U>{0U, 0U, 0U, 240U} &&
              hc_rule[0U] == 255U && hc_rule[1U] == 255U && hc_rule[2U] == 0U &&
              main_hc != main0_repeat,
        "pause menu high-contrast uses black glass backdrop and yellow accents");

    // MissionSelect mode: empty list, then 18 clean-room level locations with scrolling.
    PcPauseMenuViewData ms_empty{};
    ms_empty.mode = PcPauseMenuMode::MissionSelect;
    ms_empty.active_level_code = "TORONTO1";
    std::vector<std::uint8_t> ms_empty_frame(kBytes, 0U);
    RasterizePcPauseMenuRgba8(ms_empty_frame, kW, kH, ms_empty, TestGlyph);
    Check(PixelAtU8(ms_empty_frame, kW, 4U, 4U)[3U] == 216U,
        "pause menu MissionSelect handles empty mission span cleanly");

    constexpr std::array<std::string_view, 18U> kLevelCodes{{
        "TORONTO1", "TORONTO2", "MINSK", "BELARUS1", "BELARUS2", "BELARUS3",
        "ITALY", "TOKYO", "YEMEN1", "YEMEN2", "CHECHNYA1", "CHECHNYA2",
        "MYANMAR1", "MYANMAR2", "MYANMAR3", "UKRAINE1", "UKRAINE2", "CARTHAGE",
    }};
    std::vector<PcPauseMissionEntry> missions;
    missions.reserve(kLevelCodes.size());
    for (std::size_t i = 0U; i < kLevelCodes.size(); ++i)
    {
        PcPauseMissionEntry entry;
        entry.code = std::string(kLevelCodes[i]);
        entry.completed = (i < 5U);
        entry.best_time_ms = (i < 4U) ? (60'000U + static_cast<std::uint32_t>(i) * 12'000U) : 0U;
        missions.push_back(std::move(entry));
    }

    PcPauseMenuViewData ms_data{};
    ms_data.mode = PcPauseMenuMode::MissionSelect;
    ms_data.active_level_code = "TORONTO1";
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

    Check(ms_top != ms_mid && ms_mid != ms_bot && ms_bot == ms_bot_clamped &&
              ms_top != ms_empty_frame,
        "18-level IPCA MissionSelect scrolls cleanly across top/mid/bottom and clamps OOB index");

    ms_data.high_contrast = true;
    std::vector<std::uint8_t> ms_hc(kBytes, 0U);
    RasterizePcPauseMenuRgba8(ms_hc, kW, kH, ms_data, TestGlyph);
    Check(PixelAtU8(ms_hc, kW, 4U, 4U) == std::array<std::uint8_t, 4U>{0U, 0U, 0U, 240U} &&
              ms_hc != ms_bot,
        "MissionSelect high-contrast mode renders black glass backdrop and distinct palette");
}

void TestEnhancedRadarCrowding()
{
    using namespace omega::app;
    EnhancedTacticalHudData data{};
    const auto render = [&]() {
        std::vector<std::uint8_t> pixels(kEnhancedHudWidth * kEnhancedHudHeight * 4U);
        RasterizeEnhancedHudPanelRgba8(pixels, kEnhancedHudWidth, kEnhancedHudHeight, data, TestGlyph);
        return pixels;
    };
    data.radar_blips.fill({.right_meters = 90.0F});
    data.radar_blip_count = 1U;
    const auto single = render();
    data.radar_blip_count = 2U;
    const auto pair = render();
    data.has_objective_target = true;
    data.objective_bearing_radians = 1.57079633F;
    const auto shared = render();
    bool count_visible = true;
    for (std::uint32_t y = 370U; y <= 377U; ++y)
        for (std::uint32_t x = 114U; x <= 120U; ++x)
            count_visible = count_visible && PixelAtU8(shared, kEnhancedHudWidth, x, y) ==
                PixelAtU8(pair, kEnhancedHudWidth, x, y);
    const auto orange = PixelAtU8(shared, kEnhancedHudWidth, 103U, 374U);
    Check(count_visible && orange[0] > 240U && orange[1] >= 140U && orange[2] < 60U,
        "a same-bearing objective moves inward without covering the radar count");
    data.has_objective_target = false;
    data.objective_bearing_radians = 0.0F;
    data.radar_blips[1U].forward_meters = 4.0F;
    Check(render() == pair, "nearby out-of-range contacts share one stable count");
    data.radar_blips[1U].forward_meters = 22.0F;
    Check(render() == pair, "adjacent count badges reserve their full diameter on the rim");
    data.radar_blips[1U].forward_meters = 40.0F;
    Check(render() != pair, "separate rim bearings keep individual markers");
    data.radar_blips[1U] = {.right_meters = 90.0F, .kind = 2U};
    const auto mixed = render();
    data.radar_blips[0U].kind = 2U;
    Check(mixed != pair && render() == mixed, "the highest alert controls a mixed badge");
    data.radar_blips[0U].kind = 0U;
    data.radar_blips[1U].forward_meters = std::numeric_limits<float>::quiet_NaN();
    Check(render() == single, "invalid radar contacts do not contribute to counts");
    data.radar_blips.fill({.right_meters = 90.0F});
    data.radar_blips[1U].right_meters = 44.0F;
    Check(render() != pair, "an in-range contact keeps its own marker near the rim");
    data.radar_blips[1U] = data.radar_blips[0U];
    data.vanilla_style = true;
    const auto vanilla = render();
    data.radar_blips[1U].forward_meters = 8.0F;
    Check(render() != vanilla, "classic presentation retains separate contact bearings");
    data.vanilla_style = false;
    data.radar_blips[1U] = data.radar_blips[0U];
    data.radar_blip_count = data.radar_blips.size();
    const auto full = render();
    data.radar_blip_count = std::numeric_limits<std::size_t>::max();
    Check(render() == full && full != pair, "radar count is capped at the contact array size");
    // A count is taller than a single triangle. Verify visible ink above its tip.
    bool above_tip = false;
    for (std::uint32_t x = 112U; x <= 122U; ++x)
    {
        if (PixelAtU8(pair, kEnhancedHudWidth, x, 369U) !=
            PixelAtU8(single, kEnhancedHudWidth, x, 369U))
            above_tip = true;
    }
    Check(above_tip, "overlapping rim triangles are replaced by a visible count badge");
}

void TestEnhancedTacticalHudSubRectsAndStates()
{
    using namespace omega::app;
    constexpr std::uint32_t kW = kEnhancedHudWidth;
    constexpr std::uint32_t kH = kEnhancedHudHeight;
    constexpr std::size_t kBytes = static_cast<std::size_t>(kW) * kH * 4U;

    static_assert(kEnhancedHudSubRectCount == 5U);
    static_assert(kEnhancedHudSubRects.size() == 5U);

    EnhancedTacticalHudData data{};
    data.level_code = "TORONTO1";
    data.health_percent = 100U;
    data.armor_percent = 100U;
    data.danger_level = 0.0F;
    data.ammo_in_mag = 30U;
    data.ammo_reserve = 220U;
    data.weapon_slot = 0U;
    data.weapon_label = "PRIMARY";
    data.objectives_completed = 1U;
    data.objectives_total = 3U;
    data.objective_distance_meters = 42U;
    data.objective_bearing_radians = 0.0F;
    data.has_objective_target = true;
    data.objective_banner_active = false;
    data.awareness_level = 0U;
    data.in_cover = false;
    data.flashlight_on = false;
    data.aiming = false;
    data.target_locked = false;
    data.hit_marker_active = false;
    data.radar_blips[0U] = {.right_meters = 12.0F, .forward_meters = 18.0F, .kind = 0U};
    data.radar_blips[1U] = {.right_meters = -10.0F, .forward_meters = 8.0F, .kind = 2U};
    data.radar_blips[2U] = {.right_meters = 5.0F, .forward_meters = -14.0F, .kind = 3U};
    data.radar_blip_count = 3U;

    // Undersized buffer and zero dimensions are left untouched.
    std::vector<std::uint8_t> short_buf(kBytes - 1U, 0x5AU);
    RasterizeEnhancedHudPanelRgba8(short_buf, kW, kH, data, TestGlyph);
    Check(std::all_of(short_buf.begin(), short_buf.end(),
              [](const std::uint8_t b) { return b == 0x5AU; }),
        "authentic HUD leaves undersized buffer untouched");

    // Idle gameplay render: transparent exterior (alpha==0 around circular radar, top of screen,
    // and center reticle zone) while trailing sentinel bytes remain untouched.
    std::vector<std::uint8_t> idle_frame(kBytes + 8U, 0x5AU);
    RasterizeEnhancedHudPanelRgba8(idle_frame, kW, kH, data, TestGlyph);
    const bool tail_untouched = std::all_of(
        idle_frame.begin() + static_cast<std::ptrdiff_t>(kBytes), idle_frame.end(),
        [](const std::uint8_t b) { return b == 0x5AU; });

    // Circular radar exterior corners MUST be 100% transparent (ZERO rectangular box!).
    const bool radar_corners_transparent =
        PixelAtU8(idle_frame, kW, 4U, 444U)[3U] == 0U &&
        PixelAtU8(idle_frame, kW, 4U, 314U)[3U] == 0U &&
        PixelAtU8(idle_frame, kW, 140U, 314U)[3U] == 0U &&
        PixelAtU8(idle_frame, kW, 140U, 444U)[3U] == 0U &&
        PixelAtU8(idle_frame, kW, 74U, 374U)[3U] > 0U &&
        PixelAtU8(idle_frame, kW, 22U, 374U)[2U] > 180U; // glowing blue left rim at cx-r=22

    // Top band is 100% transparent when objective_banner_active == false.
    bool top_clear = true;
    for (std::uint32_t y = 0U; y < 50U && top_clear; ++y)
    {
        for (std::uint32_t x = 0U; x < kW; ++x)
        {
            if (PixelAtU8(idle_frame, kW, x, y)[3U] != 0U)
            {
                top_clear = false;
                break;
            }
        }
    }

    // Center viewport is 100% transparent when !aiming && !target_locked && !hit_marker_active.
    bool center_clear = true;
    for (std::uint32_t y = 200U; y < 248U && center_clear; ++y)
    {
        for (std::uint32_t x = 296U; x < 344U; ++x)
        {
            if (PixelAtU8(idle_frame, kW, x, y)[3U] != 0U)
            {
                center_clear = false;
                break;
            }
        }
    }
    Check(tail_untouched && radar_corners_transparent && top_clear && center_clear,
        "authentic HUD has circular alpha=0 radar exterior, clear top band, and clear center when idle");

    // Upper Blue Armor bar (466..572, y=384..395) and Lower Crimson Health bar (456..572, y=399..410).
    const auto armor_full_px = PixelAtU8(idle_frame, kW, 520U, 389U);
    const auto health_full_px = PixelAtU8(idle_frame, kW, 520U, 404U);
    Check(armor_full_px[2U] > armor_full_px[0U] + 50U && armor_full_px[3U] > 200U &&
              health_full_px[0U] > health_full_px[2U] + 80U && health_full_px[3U] > 200U,
        "bottom-right cluster renders Blue Armor bar above Crimson Health bar");

    // Depleting Armor & Health to 0 clears both fills back to dark track.
    EnhancedTacticalHudData empty_bars = data;
    empty_bars.armor_percent = 0U;
    empty_bars.health_percent = 0U;
    std::vector<std::uint8_t> empty_bar_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(empty_bar_frame, kW, kH, empty_bars, TestGlyph);
    const auto armor_empty_px = PixelAtU8(empty_bar_frame, kW, 520U, 389U);
    const auto health_empty_px = PixelAtU8(empty_bar_frame, kW, 520U, 404U);
    Check(armor_empty_px[2U] < 60U && health_empty_px[0U] < 40U,
        "zero armor and health empty both angled parallelogram bars cleanly");

    // Danger glow escalation shifts C-arc right rim (630, 380) from electric blue to crimson-orange.
    const auto calm_arc_px = PixelAtU8(idle_frame, kW, 630U, 380U);
    EnhancedTacticalHudData danger_data = data;
    danger_data.danger_level = 1.0F;
    danger_data.awareness_level = 2U;
    std::vector<std::uint8_t> danger_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(danger_frame, kW, kH, danger_data, TestGlyph);
    const auto danger_arc_px = PixelAtU8(danger_frame, kW, 630U, 380U);
    Check(calm_arc_px[2U] > calm_arc_px[0U] + 80U &&
              danger_arc_px[0U] > danger_arc_px[2U] + 80U,
        "danger meter shifts bottom-right C-arc glow from electric blue to crimson-orange");

    // Flashlight icon ON vs OFF emits glowing beam rays at (585, 421).
    const auto fl_off_ray = PixelAtU8(idle_frame, kW, 585U, 421U);
    EnhancedTacticalHudData fl_data = data;
    fl_data.flashlight_on = true;
    fl_data.in_cover = true;
    fl_data.objective_banner_active = true;
    std::vector<std::uint8_t> fl_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(fl_frame, kW, kH, fl_data, TestGlyph);
    const auto fl_on_ray = PixelAtU8(fl_frame, kW, 585U, 421U);
    const auto banner_px = PixelAtU8(fl_frame, kW, 20U, 24U);
    Check(fl_on_ray[2U] > fl_off_ray[2U] + 100U && fl_on_ray[3U] > 200U &&
              banner_px[3U] > 180U,
        "flashlight ON renders glowing cyan beam rays and objective_banner_active shows top callout");

    // Context-sensitive reticle (aiming), target-lock brackets, and hit-marker ticks.
    EnhancedTacticalHudData combat_data = data;
    combat_data.aiming = true;
    combat_data.target_locked = true;
    combat_data.target_lock_x = 240U;
    combat_data.target_lock_y = 180U;
    combat_data.target_health_percent = 60U;
    combat_data.hit_marker_active = true;
    combat_data.weapon_slot = 1U;
    std::vector<std::uint8_t> combat_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(combat_frame, kW, kH, combat_data, TestGlyph);
    const auto aim_tick = PixelAtU8(combat_frame, kW, 312U, 224U);
    const auto lock_corner = PixelAtU8(combat_frame, kW, 224U, 164U);
    const auto hit_diag = PixelAtU8(combat_frame, kW, 313U, 217U);
    Check(aim_tick[3U] > 150U && lock_corner[3U] > 150U &&
              hit_diag[0U] > 180U && hit_diag[3U] > 150U,
        "aiming reticle, target-lock brackets, and crimson hit-marker render when active");

    // High-contrast mode preserves transparent exterior (alpha==0) and high-contrast yellow accents.
    EnhancedTacticalHudData hc_data = data;
    hc_data.high_contrast = true;
    std::vector<std::uint8_t> hc_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(hc_frame, kW, kH, hc_data, TestGlyph);
    const auto hc_ext = PixelAtU8(hc_frame, kW, 4U, 444U);
    const auto hc_rim = PixelAtU8(hc_frame, kW, 22U, 374U);
    Check(hc_ext[3U] == 0U && hc_rim[0U] > 200U && hc_rim[1U] > 200U && hc_rim[2U] < 30U,
        "authentic HUD high-contrast preserves alpha=0 exterior with high-contrast yellow rings");

    // Wave 31: stage-specific objective banner + bonus badge and projected/edge-clamped objective diamond.
    EnhancedTacticalHudData stage_data = fl_data;
    stage_data.objectives_completed = 2U;
    stage_data.objectives_total = 4U;
    stage_data.objective_stage_label = "INTEL RELAY";
    stage_data.bonus_completed = 1U;
    stage_data.bonus_total = 1U;
    std::vector<std::uint8_t> stage_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(stage_frame, kW, kH, stage_data, TestGlyph);
    const auto bonus_pill_px = PixelAtU8(stage_frame, kW, 355U, 26U);
    Check(stage_frame != fl_frame && bonus_pill_px[3U] > 180U &&
              PixelAtU8(stage_frame, kW, 450U, 24U)[3U] == 0U,
        "stage banner expands cleanly with stage label and bonus badge while keeping right top transparent");

    EnhancedTacticalHudData proj_on = data;
    proj_on.has_projected_objective = true;
    proj_on.projected_objective_clamped = false;
    proj_on.projected_objective_x = 320.0F;
    proj_on.projected_objective_y = 180.0F;
    std::vector<std::uint8_t> proj_on_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(proj_on_frame, kW, kH, proj_on, TestGlyph);
    const auto diamond_center = PixelAtU8(proj_on_frame, kW, 320U, 180U);
    Check(diamond_center[0U] > 200U && diamond_center[3U] > 200U &&
              PixelAtU8(proj_on_frame, kW, 320U, 20U)[3U] == 0U,
        "on-screen projected objective renders glowing amber diamond without touching top band");

    using enhanced_tactical_hud_detail::SetObjectiveRange;
    auto height = proj_on;
    SetObjectiveRange(height, 6.0F, 18.0F, true);
    Check(height.objective_distance_meters == 19U &&
              height.objective_elevation == ObjectiveElevation::Above,
        "guard range accounts for the storey above the player");
    SetObjectiveRange(height, 0.0F, -18.0F, true);
    Check(height.objective_distance_meters == 18U &&
              height.objective_elevation == ObjectiveElevation::Below,
        "a guard directly below cannot read as zero range");
    SetObjectiveRange(height, 12.0F, 18.0F, false);
    Check(height.objective_distance_meters == 12U &&
              height.objective_elevation == ObjectiveElevation::Level,
        "zone distance remains horizontal and clears the guard cue");
    height.vanilla_style = true;
    SetObjectiveRange(height, 12.0F, 18.0F, true);
    Check(height.objective_distance_meters == 12U &&
              height.objective_elevation == ObjectiveElevation::Level,
        "disc readout retains its horizontal distance");
    height.vanilla_style = false;
    for (float dz : {-5.99F, 0.0F, 5.99F, std::numeric_limits<float>::quiet_NaN()})
    {
        SetObjectiveRange(height, 10.0F, dz, true);
        Check(height.objective_elevation == ObjectiveElevation::Level,
            "small or invalid height differences do not add a cue");
    }
    for (bool hc : {false, true})
    {
        height.high_contrast = hc;
        std::vector<std::uint8_t> above(kBytes), below(kBytes);
        SetObjectiveRange(height, 8.0F, 6.0F, true);
        RasterizeEnhancedHudPanelRgba8(above, kW, kH, height, TestGlyph);
        SetObjectiveRange(height, 8.0F, -6.0F, true);
        RasterizeEnhancedHudPanelRgba8(below, kW, kH, height, TestGlyph);
        Check(height.objective_distance_meters == 10U &&
                  height.objective_elevation == ObjectiveElevation::Below && above != below &&
                  std::equal(above.begin(), above.begin() + 191U * kW * 4U, below.begin()) &&
                  std::equal(above.begin() + 205U * kW * 4U, above.end(),
                      below.begin() + 205U * kW * 4U),
            "opposite elevations at equal range change only the distance pill");
    }

    EnhancedTacticalHudData proj_clamped = data;
    proj_clamped.has_projected_objective = true;
    proj_clamped.projected_objective_clamped = true;
    proj_clamped.projected_objective_x = 1200.0F;
    proj_clamped.projected_objective_y = -80.0F;
    std::vector<std::uint8_t> proj_clamped_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(proj_clamped_frame, kW, kH, proj_clamped, TestGlyph);
    const auto clamped_center = PixelAtU8(proj_clamped_frame, kW, 604U, 58U);
    Check(clamped_center[0U] > 200U && clamped_center[3U] > 200U &&
              proj_clamped_frame != proj_on_frame &&
              PixelAtU8(proj_clamped_frame, kW, 604U, 20U)[3U] == 0U,
        "off-screen projected objective clamps cleanly to [36..604]x[58..304] with edge chevron");

    EnhancedTacticalHudData proj_bottom = data;
    proj_bottom.has_projected_objective = true;
    proj_bottom.projected_objective_clamped = true;
    proj_bottom.projected_objective_x = 1200.0F;
    proj_bottom.projected_objective_y = 900.0F;
    std::vector<std::uint8_t> proj_bottom_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(proj_bottom_frame, kW, kH, proj_bottom, TestGlyph);
    const auto clamped_bottom = PixelAtU8(proj_bottom_frame, kW, 604U, 304U);
    Check(clamped_bottom[0U] > 200U && clamped_bottom[3U] > 200U &&
              PixelAtU8(proj_bottom_frame, kW, 604U, 332U) == PixelAtU8(idle_frame, kW, 604U, 332U),
        "bottom-right off-screen objective clamps to y=304 without overlapping lower HUD rings");

    // The bottom center limit is for the diamond, not its distance label.
    // Keep every radar contact and weapon pixel intact, including in high contrast.
    for (const bool hc : {false, true})
    {
        auto lower = data;
        lower.in_cover = true;
        lower.high_contrast = hc;
        lower.objective_distance_meters = 9999U;
        std::vector<std::uint8_t> fixed(kBytes);
        RasterizeEnhancedHudPanelRgba8(fixed, kW, kH, lower, TestGlyph);
        lower.has_projected_objective = true;
        lower.projected_objective_clamped = true;
        lower.projected_objective_y = 304.0F;
        for (const auto elevation : {ObjectiveElevation::Level, ObjectiveElevation::Below})
        for (const auto x : {74U, 91U, 120U, 576U, 604U})
        {
            lower.objective_elevation = elevation;
            lower.projected_objective_x = static_cast<float>(x);
            std::vector<std::uint8_t> frame(kBytes);
            RasterizeEnhancedHudPanelRgba8(frame, kW, kH, lower, TestGlyph);
            const auto center = PixelAtU8(frame, kW, x, 304U);
            Check(center[0] > 200U && center[3] > 200U &&
                      PixelAtU8(frame, kW, x, 286U)[3] > 150U,
                "Lower diamond stays on its bearing with the distance above");
            constexpr std::size_t start = 316U * kW * 4U;
            Check(std::equal(frame.begin() + start, frame.end(), fixed.begin() + start),
                "Lower waypoint leaves radar, cover badge and weapon cluster unchanged");
        }
    }

    // The label can move away from a partially visible NPC. Its edge
    // chevron must stay at the same position and bearing.
    auto edge = proj_on;
    edge.projected_objective_x = 604.0F;
    edge.projected_objective_y = 230.0F;
    edge.projected_objective_clamped = true;
    std::vector<std::uint8_t> at_edge(kBytes), lifted(kBytes);
    RasterizeEnhancedHudPanelRgba8(at_edge, kW, kH, edge, TestGlyph);
    edge.objective_edge_y = edge.projected_objective_y;
    edge.projected_objective_y = 148.0F;
    RasterizeEnhancedHudPanelRgba8(lifted, kW, kH, edge, TestGlyph);
    bool arrow_preserved = true;
    for (std::uint32_t y = 220U; y < 241U; ++y)
        for (std::uint32_t x = 616U; x < 624U; ++x)
            arrow_preserved = arrow_preserved &&
                PixelAtU8(at_edge, kW, x, y) == PixelAtU8(lifted, kW, x, y);
    Check(arrow_preserved && PixelAtU8(lifted, kW, 617U, 230U)[3] > 150U &&
              PixelAtU8(lifted, kW, 604U, 148U)[0] > 200U,
        "a displaced NPC waypoint retains the direction cue at the original screen edge");

    WaypointTransition transfer;
    Check(transfer.Step(7U, 1000U, false) == 0U &&
              transfer.Step(7U, 1032U, true) == 64U &&
              transfer.Step(7U, 1032U, true) == 64U &&
              transfer.Step(7U, 1048U, false) == 32U &&
              transfer.Step(7U, 1144U, true) == 223U &&
              transfer.Step(7U, 1160U, true) == 255U &&
              transfer.Step(7U, 1320U, true) == 255U,
        "a held view settles at one cue, with reversible progress and no repeated-tick advance");
    Check(transfer.Step(8U, 1336U, false) == 0U &&
              transfer.Step(8U, 200U, true) == 255U &&
              transfer.Step(8U, 328U, false) == 0U,
        "a new target or a rewind resets the handoff to the current view");
    edge.projected_objective_x = 320.0F;
    edge.projected_objective_y = 100.0F;
    edge.objective_edge_y = 304.0F;
    std::vector<std::uint8_t> transition(kBytes);
    RasterizeEnhancedHudPanelRgba8(lifted, kW, kH, edge, TestGlyph);
    edge.objective_edge_blend = 255U;
    RasterizeEnhancedHudPanelRgba8(at_edge, kW, kH, edge, TestGlyph);
    const auto arrow = PixelAtU8(lifted, kW, 320U, 316U);
    constexpr std::size_t mid_begin = 148U * kW * 4U;
    constexpr std::size_t mid_end = 260U * kW * 4U;
    for (const auto phase : {64U, 128U, 191U})
    {
        edge.objective_edge_blend = static_cast<std::uint8_t>(phase);
        RasterizeEnhancedHudPanelRgba8(transition, kW, kH, edge, TestGlyph);
        const auto& full = phase < 128U ? lifted : at_edge;
        const auto faded = [&](std::uint32_t y) {
            return PixelAtU8(transition, kW, 320U, y)[3] < PixelAtU8(full, kW, 320U, y)[3];
        };
        Check(faded(phase < 128U ? 100U : 304U) && faded(phase < 128U ? 117U : 286U) &&
                  PixelAtU8(transition, kW, 320U, phase < 128U ? 304U : 100U) ==
                      PixelAtU8(full, kW, 320U, phase < 128U ? 304U : 100U),
            "only one of the two anchors draws a fading diamond and distance pill");
        Check(arrow[3] > 150U && PixelAtU8(transition, kW, 320U, 316U) == arrow &&
                  std::equal(lifted.begin() + mid_begin, lifted.begin() + mid_end,
                      transition.begin() + mid_begin),
            "the edge arrow stays solid and the transition never draws through the reticle");
    }
    edge.objective_edge_y.reset();
    edge.projected_objective_y = 304.0F;
    RasterizeEnhancedHudPanelRgba8(transition, kW, kH, edge, TestGlyph);
    Check(transition == at_edge, "a fully transferred marker matches the normal lower cue");

    using enhanced_tactical_hud_detail::WaypointYAbovePlayer;
    using enhanced_tactical_hud_detail::WaypointYAboveActor;
    const float above_guard = WaypointYAboveActor(232.0F, 190.0F);
    Check(above_guard == 159.0F && WaypointYAboveActor(120, 190) == 120.0F &&
              WaypointYAboveActor(110, 64) == 62.0F &&
              WaypointYAboveActor(160, std::numeric_limits<float>::quiet_NaN()) == 160.0F,
        "a guard waypoint clears the label without lowering it or moving into the banner");
    const auto across_guard = [above_guard](float x) {
        return WaypointYAbovePlayer(x, above_guard, 94, 111, 320, 260, true);
    };
    Check(across_guard(320) == 80.0F && across_guard(560) == above_guard &&
              across_guard(342) == across_guard(320) &&
              across_guard(386) - across_guard(342) == 22.0F &&
              across_guard(28) - across_guard(72) == 22.0F,
        "guard label releases gradually on either side of the player at a fast pan");
    const auto over_head = [](const float x, const float y) {
        return WaypointYAbovePlayer(x, y, 184.0F, 151.0F, 254.0F, 249.0F);
    };
    Check(over_head(245.0F, 209.0F) == 120.0F &&
              over_head(245.0F, 126.0F) == 120.0F,
        "An overlapping head clears both the diamond and a label-only collision");
    Check(over_head(245.0F, 106.0F) == 106.0F &&
              over_head(312.0F, 209.0F) == 209.0F &&
              over_head(245.0F, 304.0F) == 304.0F,
        "Unobstructed projections keep their original height");
    Check(over_head(286.0F, 209.0F) > over_head(280.0F, 209.0F) &&
              over_head(286.0F, 209.0F) < over_head(296.0F, 209.0F),
        "Panning past the shoulder gradually releases the vertical offset");
    Check(WaypointYAbovePlayer(245, 100, 180, 70, 260, 145) == 62.0F &&
              WaypointYAbovePlayer(245, 100, 0, 0, 0, 0) == 100.0F,
        "Displacement respects the banner and skips empty bounds");

    // Non-finite projected coordinates fail soft without mutating idle clear zones.
    EnhancedTacticalHudData proj_nan = data;
    proj_nan.has_projected_objective = true;
    proj_nan.projected_objective_x = std::numeric_limits<float>::quiet_NaN();
    proj_nan.projected_objective_y = std::numeric_limits<float>::infinity();
    std::vector<std::uint8_t> proj_nan_frame(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(proj_nan_frame, kW, kH, proj_nan, TestGlyph);
    Check(std::equal(idle_frame.begin(), idle_frame.begin() + static_cast<std::ptrdiff_t>(kBytes),
              proj_nan_frame.begin()),
        "non-finite projected objective coordinates are safely ignored");
}
} // namespace

int main()
{
    TestHitTestingMenuAndLobbyScreens();
    TestRasterizeMenuEditingAndHighContrast();
    TestRasterizeLiveLobbyStates();
    TestRasterizeDiscoveredServerList();
    TestPcPauseMenuMainMissionSelectAndHighContrast();
    TestEnhancedRadarCrowding();
    TestEnhancedTacticalHudSubRectsAndStates();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " PC MP lobby view test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_pc_mp_lobby_view_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
