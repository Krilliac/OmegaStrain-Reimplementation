#include "pc_mp_lobby_view.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <span>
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
} // namespace

int main()
{
    TestHitTestingMenuAndLobbyScreens();
    TestRasterizeMenuEditingAndHighContrast();
    TestRasterizeLiveLobbyStates();
    TestRasterizeDiscoveredServerList();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " PC MP lobby view test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_pc_mp_lobby_view_tests: all checks passed\n";
    return EXIT_SUCCESS;
}
