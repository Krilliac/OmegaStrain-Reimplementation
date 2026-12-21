#include "omega/runtime/tactical_menu_image.h"

#include "enhanced_tactical_hud_view.h"
#include "level_details_view.h"
#include "pc_controls_view.h"
#include "pc_debrief_view.h"
#include "pc_movie_view.h"
#include "pc_mp_lobby_view.h"
#include "pc_pause_menu_view.h"
#include "pc_save_slots_view.h"
#include "vanilla_fnt_text_renderer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
int failures = 0;

void Check(const bool condition, const std::string_view message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

[[nodiscard]] bool IsFullOpaqueFrame(const omega::runtime::DebugImage &image) {
  if (image.width != omega::runtime::kTacticalMenuImageWidth ||
      image.height != omega::runtime::kTacticalMenuImageHeight ||
      image.rgba8_pixels.size() !=
          static_cast<std::size_t>(omega::runtime::kTacticalMenuImageWidth) *
              omega::runtime::kTacticalMenuImageHeight * 4U)
    return false;
  for (std::size_t offset = 3U; offset < image.rgba8_pixels.size();
       offset += 4U) {
    if (image.rgba8_pixels[offset] != std::byte{255U})
      return false;
  }
  return true;
}

[[nodiscard]] std::size_t
DifferenceCount(const omega::runtime::DebugImage &left,
                const omega::runtime::DebugImage &right) {
  if (left.rgba8_pixels.size() != right.rgba8_pixels.size())
    return std::max(left.rgba8_pixels.size(), right.rgba8_pixels.size());
  std::size_t differences = 0U;
  for (std::size_t index = 0U; index < left.rgba8_pixels.size(); ++index)
    differences +=
        left.rgba8_pixels[index] != right.rgba8_pixels[index] ? 1U : 0U;
  return differences;
}

[[nodiscard]] std::size_t
CountWarmCoverageTones(const omega::runtime::DebugImage &image) {
  std::array<bool, 256> observed_red{};
  for (std::size_t offset = 0U; offset < image.rgba8_pixels.size();
       offset += 4U) {
    const std::uint8_t red =
        std::to_integer<std::uint8_t>(image.rgba8_pixels[offset]);
    const std::uint8_t green =
        std::to_integer<std::uint8_t>(image.rgba8_pixels[offset + 1U]);
    const std::uint8_t blue =
        std::to_integer<std::uint8_t>(image.rgba8_pixels[offset + 2U]);
    if (red > green && green > blue && red > 70U)
      observed_red[red] = true;
  }
  return static_cast<std::size_t>(
      std::count(observed_red.begin(), observed_red.end(), true));
}

void CheckRejected(const omega::runtime::TacticalMenuImageModel &model,
                   const std::string_view message) {
  Check(!omega::runtime::BuildTacticalMenuImage(model), message);
}

[[nodiscard]] std::array<std::uint8_t, 7U> TestBitmapGlyph(
    const char ch) noexcept {
  if (ch == ' ')
    return {};
  const auto bits =
      static_cast<std::uint8_t>((static_cast<unsigned>(ch) & 0x1FU) | 0x11U);
  return {0x1FU, bits, 0x11U, bits, 0x11U, bits, 0x1FU};
}

[[nodiscard]] std::array<std::uint8_t, 4U>
PixelAtRgba8(const std::span<const std::uint8_t> frame,
             const std::uint32_t width, const std::uint32_t x,
             const std::uint32_t y) noexcept {
  const std::size_t offset =
      (static_cast<std::size_t>(y) * width + x) * 4U;
  return {
      frame[offset + 0U],
      frame[offset + 1U],
      frame[offset + 2U],
      frame[offset + 3U],
  };
}

[[nodiscard]] std::size_t
RegionDifferenceBytes(const std::span<const std::uint8_t> left,
                      const std::span<const std::uint8_t> right,
                      const std::uint32_t width, const std::uint32_t rx,
                      const std::uint32_t ry, const std::uint32_t rw,
                      const std::uint32_t rh) noexcept {
  std::size_t diffs = 0U;
  for (std::uint32_t y = ry; y < ry + rh; ++y) {
    for (std::uint32_t x = rx; x < rx + rw; ++x) {
      const std::size_t off =
          (static_cast<std::size_t>(y) * width + x) * 4U;
      for (std::size_t c = 0U; c < 4U; ++c)
        diffs += (left[off + c] != right[off + c]) ? 1U : 0U;
    }
  }
  return diffs;
}

[[nodiscard]] std::size_t
CountDistinctPixelsInRegion(const std::span<const std::uint8_t> frame,
                            const std::uint32_t width, const std::uint32_t rx,
                            const std::uint32_t ry, const std::uint32_t rw,
                            const std::uint32_t rh) noexcept {
  const auto ref = PixelAtRgba8(frame, width, rx, ry);
  std::size_t non_ref = 0U;
  for (std::uint32_t y = ry; y < ry + rh; ++y) {
    for (std::uint32_t x = rx; x < rx + rw; ++x) {
      if (PixelAtRgba8(frame, width, x, y) != ref)
        ++non_ref;
    }
  }
  return non_ref;
}

void TestPcPauseMenuMissionDossier() {
  using namespace omega::app;
  constexpr std::uint32_t kW = kPcPauseMenuWidth;
  constexpr std::uint32_t kH = kPcPauseMenuHeight;
  constexpr std::size_t kBytes = static_cast<std::size_t>(kW) * kH * 4U;

  Check(pc_pause_menu_detail::MissionLocationLabel("TORONTO1") ==
            "TORONTO SECTOR 1" &&
            pc_pause_menu_detail::MissionLocationLabel("TORONTO2") ==
                "TORONTO SECTOR 2" &&
            pc_pause_menu_detail::MissionLocationLabel("TORONTO3") ==
                "TORONTO SECTOR 3" &&
            !pc_pause_menu_detail::MissionLocationLabel("KYRGSTAN").empty() &&
            !pc_pause_menu_detail::MissionLocationLabel("CHECHNYA").empty() &&
            !pc_pause_menu_detail::MissionLocationLabel("LORELEI").empty() &&
            !pc_pause_menu_detail::MissionLocationLabel("MYANMAR").empty() &&
            !pc_pause_menu_detail::MissionLocationLabel("ZURICH").empty() &&
            !pc_pause_menu_detail::MissionLocationLabel("MNTNEGR1").empty() &&
            !pc_pause_menu_detail::MissionLocationLabel("UKRAINE").empty() &&
            !pc_pause_menu_detail::MissionLocationLabel("TRAINING").empty(),
        "MissionLocationLabel maps TORONTO3 and canonical level codes to "
        "clean-room sector labels");

  PcPauseMenuViewData base{};
  base.active_level_code = "TORONTO3";
  base.graphics_preset_label = "ENHANCED PC";
  base.selected_main_index = 0U;
  base.dossier.available = false;

  std::vector<std::uint8_t> no_dossier(kBytes, 0U);
  RasterizePcPauseMenuRgba8(no_dossier, kW, kH, base, TestBitmapGlyph);
  const auto full_width_right_bracket = PixelAtRgba8(no_dossier, kW, 614U, 91U);
  Check(PixelAtRgba8(no_dossier, kW, 4U, 4U) ==
                std::array<std::uint8_t, 4U>{8U, 16U, 29U, 216U} &&
            full_width_right_bracket[2U] > 200U &&
            full_width_right_bracket[1U] > 180U,
        "pause menu with dossier.available==false preserves full-width Main "
        "layout and translucent navy glass");

  PcPauseMenuViewData named = base;
  named.active_title = "Westport, District 4: Transfer Station";
  std::vector<std::uint8_t> named_frame(kBytes);
  RasterizePcPauseMenuRgba8(named_frame, kW, kH, named, TestBitmapGlyph);
  Check(pc_pause_menu_detail::MissionLocationLabel(named.active_level_code,
            named.active_title) == named.active_title &&
            named.active_level_code == base.active_level_code && named_frame != no_dossier &&
            std::equal(named_frame.begin() + 70U * kW * 4U, named_frame.end(),
                       no_dossier.begin() + 70U * kW * 4U),
        "mounted title changes only the pause header and preserves the level identifier");

  PcPauseMenuViewData with_dossier = base;
  with_dossier.dossier.available = true;
  with_dossier.dossier.stage_index = 2U;
  with_dossier.dossier.stage_total = 4U;
  with_dossier.dossier.stage_label = "TRANSIT CORRIDOR";
  with_dossier.dossier.objectives_completed = 2U;
  with_dossier.dossier.objectives_total = 4U;
  with_dossier.dossier.bonus_completed = 1U;
  with_dossier.dossier.bonus_total = 1U;
  with_dossier.dossier.shots_fired = 25U;
  with_dossier.dossier.shots_hit = 21U;
  with_dossier.dossier.npcs_neutralized = 9U;
  with_dossier.dossier.npcs_total = 14U;
  with_dossier.dossier.health_percent = 84U;
  with_dossier.dossier.armor_percent = 65U;
  with_dossier.dossier.elapsed_ms = 272'000ULL;
  with_dossier.dossier.active_slot_label = "PRIMARY";
  with_dossier.dossier.weapon_class_label = "MARKSMAN";
  with_dossier.dossier.weapon_curve_from_gun = true;
  with_dossier.dossier.ammo_in_magazine = 8U;
  with_dossier.dossier.ammo_reserve = 40U;
  with_dossier.dossier.weapon_rpm = 180U;
  with_dossier.dossier.weapon_damage = 58U;
  with_dossier.dossier.weapon_range_m = 520U;
  with_dossier.dossier.agent_body_variant = 3U;
  with_dossier.dossier.agent_head_variant = 7U;
  with_dossier.dossier.agent_variant_count = 12U;
  with_dossier.dossier.coop_peer_count = 2U;
  with_dossier.dossier.coop_is_host = true;

  std::vector<std::uint8_t> dossier_frame(kBytes + 8U, 0xA5U);
  RasterizePcPauseMenuRgba8(dossier_frame, kW, kH, with_dossier,
                            TestBitmapGlyph);
  std::vector<std::uint8_t> dossier_repeat(kBytes, 0U);
  RasterizePcPauseMenuRgba8(dossier_repeat, kW, kH, with_dossier,
                            TestBitmapGlyph);

  const bool tail_untouched = std::all_of(
      dossier_frame.begin() + static_cast<std::ptrdiff_t>(kBytes),
      dossier_frame.end(), [](const std::uint8_t b) { return b == 0xA5U; });
  const bool deterministic = std::equal(
      dossier_frame.begin(),
      dossier_frame.begin() + static_cast<std::ptrdiff_t>(kBytes),
      dossier_repeat.begin());
  const auto split_left_right_bracket =
      PixelAtRgba8(dossier_repeat, kW, 278U, 91U);
  const auto gutter_ref = PixelAtRgba8(dossier_repeat, kW, 286U, 392U);
  bool gutter_clean = true;
  for (std::uint32_t y = 74U; y <= 388U; ++y) {
    if (PixelAtRgba8(dossier_repeat, kW, 286U, y) != gutter_ref) {
      gutter_clean = false;
      break;
    }
  }
  const std::size_t dossier_diff =
      RegionDifferenceBytes(no_dossier, dossier_repeat, kW, 292U, 74U, 324U, 314U);
  const auto armor_px = PixelAtRgba8(dossier_repeat, kW, 350U, 222U);
  const auto health_px = PixelAtRgba8(dossier_repeat, kW, 500U, 222U);
  Check(tail_untouched && deterministic && dossier_diff > 20'000U &&
            PixelAtRgba8(dossier_repeat, kW, 4U, 4U) ==
                std::array<std::uint8_t, 4U>{8U, 16U, 29U, 216U} &&
            split_left_right_bracket[2U] > 200U &&
            split_left_right_bracket[1U] > 180U && gutter_clean &&
            CountDistinctPixelsInRegion(dossier_repeat, kW, 304U, 104U, 300U, 46U) > 100U &&
            CountDistinctPixelsInRegion(dossier_repeat, kW, 304U, 160U, 300U, 70U) > 100U &&
            CountDistinctPixelsInRegion(dossier_repeat, kW, 304U, 238U, 300U, 62U) > 100U &&
            CountDistinctPixelsInRegion(dossier_repeat, kW, 304U, 312U, 300U, 64U) > 100U &&
            armor_px[2U] > armor_px[0U] + 50U && armor_px[3U] > 200U &&
            health_px[0U] > health_px[2U] + 80U && health_px[3U] > 200U,
        "pause menu with dossier.available==true renders split menu, clean "
        "gutter, all 4 dossier sections, and blue armor / crimson health bars");

  // Verify zero-shot accuracy (--%), bonus variants (NONE vs partial vs DONE),
  // GUN badge toggle, Co-Op status pill variants (SOLO / HOST / PEER), and
  // safe clamping of out-of-range agent variant indices.
  PcPauseMenuViewData zero_shots = with_dossier;
  zero_shots.dossier.shots_fired = 0U;
  zero_shots.dossier.shots_hit = 0U;
  zero_shots.dossier.bonus_completed = 0U;
  zero_shots.dossier.bonus_total = 0U;
  zero_shots.dossier.weapon_curve_from_gun = false;
  zero_shots.dossier.coop_peer_count = 0U;
  zero_shots.dossier.coop_is_host = false;
  std::vector<std::uint8_t> zero_shots_frame(kBytes, 0U);
  RasterizePcPauseMenuRgba8(zero_shots_frame, kW, kH, zero_shots,
                            TestBitmapGlyph);

  PcPauseMenuViewData peer_partial = zero_shots;
  peer_partial.dossier.bonus_completed = 1U;
  peer_partial.dossier.bonus_total = 2U;
  peer_partial.dossier.coop_peer_count = 1U;
  peer_partial.dossier.coop_is_host = false;
  std::vector<std::uint8_t> peer_partial_frame(kBytes, 0U);
  RasterizePcPauseMenuRgba8(peer_partial_frame, kW, kH, peer_partial,
                            TestBitmapGlyph);
  Check(zero_shots_frame != dossier_repeat &&
            peer_partial_frame != zero_shots_frame &&
            peer_partial_frame != dossier_repeat,
        "pause dossier renders distinct pixels for zero-shot accuracy, bonus "
        "states, GUN badge, and SOLO/HOST/PEER co-op pills");

  PcPauseMenuViewData oob_variant = with_dossier;
  oob_variant.dossier.agent_body_variant = 0U;
  oob_variant.dossier.agent_head_variant = 99U;
  oob_variant.dossier.agent_variant_count = 12U;
  std::vector<std::uint8_t> oob_frame(kBytes, 0U);
  RasterizePcPauseMenuRgba8(oob_frame, kW, kH, oob_variant, TestBitmapGlyph);

  PcPauseMenuViewData clamped_variant = with_dossier;
  clamped_variant.dossier.agent_body_variant = 1U;
  clamped_variant.dossier.agent_head_variant = 12U;
  clamped_variant.dossier.agent_variant_count = 12U;
  std::vector<std::uint8_t> clamped_frame(kBytes, 0U);
  RasterizePcPauseMenuRgba8(clamped_frame, kW, kH, clamped_variant,
                            TestBitmapGlyph);
  Check(oob_frame == clamped_frame,
        "pause dossier safely clamps out-of-range 1-based agent body/head "
        "variant indices");

  // Long labels must shrink cleanly inside dossier margins with zero bleed.
  PcPauseMenuViewData long_text = with_dossier;
  long_text.dossier.stage_label =
      "EXTREMELY LONG SECTOR DESIGNATION FOR OVERFLOW CHECKING";
  long_text.dossier.weapon_class_label = "LONG RANGE PRECISION CARBINE";
  std::vector<std::uint8_t> long_text_frame(kBytes, 0U);
  RasterizePcPauseMenuRgba8(long_text_frame, kW, kH, long_text,
                            TestBitmapGlyph);
  const auto long_gutter_ref = PixelAtRgba8(long_text_frame, kW, 286U, 392U);
  const auto long_right_ref = PixelAtRgba8(long_text_frame, kW, 622U, 392U);
  bool long_bounds_clean = true;
  for (std::uint32_t y = 74U; y <= 388U; ++y) {
    if (PixelAtRgba8(long_text_frame, kW, 286U, y) != long_gutter_ref ||
        PixelAtRgba8(long_text_frame, kW, 622U, y) != long_right_ref) {
      long_bounds_clean = false;
      break;
    }
  }
  Check(long_bounds_clean,
        "pause dossier keeps long stage and weapon strings strictly inside "
        "the right panel with zero gutter or margin bleed");

  // WCAG AAA high-contrast mode preserves outer/header contrast and clean split.
  PcPauseMenuViewData hc_no_dossier = base;
  hc_no_dossier.high_contrast = true;
  std::vector<std::uint8_t> hc_plain_frame(kBytes, 0U);
  RasterizePcPauseMenuRgba8(hc_plain_frame, kW, kH, hc_no_dossier,
                            TestBitmapGlyph);

  PcPauseMenuViewData hc_dossier = with_dossier;
  hc_dossier.high_contrast = true;
  std::vector<std::uint8_t> hc_dossier_frame(kBytes, 0U);
  RasterizePcPauseMenuRgba8(hc_dossier_frame, kW, kH, hc_dossier,
                            TestBitmapGlyph);
  const auto hc_outer = PixelAtRgba8(hc_dossier_frame, kW, 4U, 4U);
  const auto hc_rule = PixelAtRgba8(hc_dossier_frame, kW, 100U, 15U);
  const auto hc_armor = PixelAtRgba8(hc_dossier_frame, kW, 350U, 222U);
  const auto hc_health = PixelAtRgba8(hc_dossier_frame, kW, 500U, 222U);
  const auto hc_gutter_ref = PixelAtRgba8(hc_dossier_frame, kW, 286U, 392U);
  bool hc_gutter_clean = true;
  for (std::uint32_t y = 74U; y <= 388U; ++y) {
    if (PixelAtRgba8(hc_dossier_frame, kW, 286U, y) != hc_gutter_ref) {
      hc_gutter_clean = false;
      break;
    }
  }
  Check(hc_outer == std::array<std::uint8_t, 4U>{0U, 0U, 0U, 240U} &&
            hc_rule[0U] == 255U && hc_rule[1U] == 255U && hc_rule[2U] == 0U &&
            hc_armor[2U] > 200U && hc_armor[1U] > 180U &&
            hc_health[0U] > 200U && hc_health[2U] < 80U && hc_gutter_clean &&
            hc_dossier_frame != hc_plain_frame &&
            hc_dossier_frame != dossier_repeat,
        "pause dossier high-contrast mode preserves WCAG outer/header colors, "
        "clean gutter, and distinct contrast bars");
}

void TestEnhancedHudWeaponSilhouettesAndAlliedRadar() {
  using namespace omega::app;
  constexpr std::uint32_t kW = kEnhancedHudWidth;
  constexpr std::uint32_t kH = kEnhancedHudHeight;
  constexpr std::size_t kBytes = static_cast<std::size_t>(kW) * kH * 4U;

  EnhancedTacticalHudData base{};
  base.level_code = "TORONTO3";
  base.health_percent = 100U;
  base.armor_percent = 100U;
  base.ammo_in_mag = 30U;
  base.ammo_reserve = 180U;
  base.weapon_slot = 0U;
  base.weapon_silhouette = EnhancedHudWeaponSilhouette::Auto;

  // 1. Track B: Auto fallback matches Carbine/Sidearm/Gadget by weapon_slot,
  //    and all 5 explicit silhouettes yield distinct pixel fingerprints.
  const auto render_hud = [&](const EnhancedTacticalHudData &d) {
    std::vector<std::uint8_t> buf(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(buf, kW, kH, d, TestBitmapGlyph);
    return buf;
  };

  constexpr std::array<EnhancedHudWeaponSilhouette, 5U> kSilhouettes{{
      EnhancedHudWeaponSilhouette::Carbine,
      EnhancedHudWeaponSilhouette::Smg,
      EnhancedHudWeaponSilhouette::Marksman,
      EnhancedHudWeaponSilhouette::Sidearm,
      EnhancedHudWeaponSilhouette::Gadget,
  }};

  std::array<std::vector<std::uint8_t>, 5U> normal_frames;
  std::array<std::vector<std::uint8_t>, 5U> hc_frames;
  for (std::size_t i = 0U; i < kSilhouettes.size(); ++i) {
    EnhancedTacticalHudData d = base;
    d.weapon_silhouette = kSilhouettes[i];
    normal_frames[i] = render_hud(d);
    d.high_contrast = true;
    hc_frames[i] = render_hud(d);
  }

  EnhancedTacticalHudData auto_slot0 = base;
  auto_slot0.weapon_slot = 0U;
  auto_slot0.weapon_silhouette = EnhancedHudWeaponSilhouette::Auto;
  EnhancedTacticalHudData auto_slot1 = base;
  auto_slot1.weapon_slot = 1U;
  auto_slot1.weapon_silhouette = EnhancedHudWeaponSilhouette::Auto;
  EnhancedTacticalHudData auto_slot2 = base;
  auto_slot2.weapon_slot = 2U;
  auto_slot2.weapon_silhouette = EnhancedHudWeaponSilhouette::Auto;
  EnhancedTacticalHudData invalid_sil = base;
  invalid_sil.weapon_slot = 0U;
  invalid_sil.weapon_silhouette =
      static_cast<EnhancedHudWeaponSilhouette>(99U);

  Check(render_hud(auto_slot0) == normal_frames[0U] &&
            render_hud(auto_slot1) == normal_frames[3U] &&
            render_hud(auto_slot2) == normal_frames[4U] &&
            render_hud(invalid_sil) == normal_frames[0U],
        "EnhancedHudWeaponSilhouette::Auto (and invalid enum values) preserve "
        "weapon_slot Carbine/Sidearm/Gadget fallback");

  bool all_pairs_distinct = true;
  bool all_hc_pairs_distinct = true;
  for (std::size_t i = 0U; i < kSilhouettes.size(); ++i) {
    for (std::size_t j = i + 1U; j < kSilhouettes.size(); ++j) {
      if (RegionDifferenceBytes(normal_frames[i], normal_frames[j], kW, 542U,
                                338U, 70U, 24U) < 80U) {
        all_pairs_distinct = false;
      }
      if (RegionDifferenceBytes(hc_frames[i], hc_frames[j], kW, 542U, 338U,
                                70U, 24U) < 80U) {
        all_hc_pairs_distinct = false;
      }
    }
  }
  bool silhouettes_clear_exterior = true;
  for (std::size_t i = 0U; i < kSilhouettes.size(); ++i) {
    if (PixelAtRgba8(normal_frames[i], kW, 4U, 444U)[3U] != 0U ||
        PixelAtRgba8(normal_frames[i], kW, 320U, 24U)[3U] != 0U ||
        PixelAtRgba8(normal_frames[i], kW, 320U, 224U)[3U] != 0U) {
      silhouettes_clear_exterior = false;
    }
  }
  Check(all_pairs_distinct && all_hc_pairs_distinct &&
            silhouettes_clear_exterior,
        "all 5 HUD weapon silhouettes (Carbine/Smg/Marksman/Sidearm/Gadget) "
        "render distinct pixel fingerprints in normal and high-contrast modes "
        "without leaking outside the crescent");

  // 2. Track D: Allied Co-Op Teammate radar blip (kind == 4U).
  const auto empty_radar_frame = render_hud(base);

  EnhancedTacticalHudData ally_data = base;
  ally_data.radar_blips[0U] = {
      .right_meters = 14.0F, .forward_meters = 16.0F, .kind = 4U};
  ally_data.radar_blip_count = 1U;
  const auto ally_frame = render_hud(ally_data);
  const auto ally_center_px = PixelAtRgba8(ally_frame, kW, 88U, 358U);
  const auto ally_body_px = PixelAtRgba8(ally_frame, kW, 88U, 356U);
  const auto ally_halo_px = PixelAtRgba8(ally_frame, kW, 88U, 353U);
  const auto base_halo_px = PixelAtRgba8(empty_radar_frame, kW, 88U, 353U);
  Check(ally_center_px[1U] > 220U && ally_center_px[2U] > 240U &&
            ally_center_px[3U] > 240U && ally_body_px[0U] < 110U &&
            ally_body_px[1U] > 200U && ally_body_px[2U] > 230U &&
            ally_body_px[3U] > 240U &&
            ally_halo_px[2U] > base_halo_px[2U] + 60U,
        "kind==4 allied radar blip renders unmistakable glowing cyan diamond "
        "and halo inside the circular radar disc");

  // High-contrast allied radar blip remains distinct cyan against pure black.
  EnhancedTacticalHudData ally_hc = ally_data;
  ally_hc.high_contrast = true;
  const auto ally_hc_frame = render_hud(ally_hc);
  const auto ally_hc_body = PixelAtRgba8(ally_hc_frame, kW, 88U, 356U);
  Check(ally_hc_body[0U] < 30U && ally_hc_body[1U] > 210U &&
            ally_hc_body[2U] > 230U && ally_hc_body[3U] > 240U,
        "high-contrast kind==4 allied radar blip renders WCAG cyan inside the "
        "radar disc");

  // Out-of-range allied blip clamps cleanly to radar rim (cx + 45 = 119) while
  // keeping all exterior corners 100% transparent.
  EnhancedTacticalHudData ally_clamped = base;
  ally_clamped.radar_blips[0U] = {
      .right_meters = 200.0F, .forward_meters = 0.0F, .kind = 4U};
  ally_clamped.radar_blip_count = 1U;
  const auto ally_clamped_frame = render_hud(ally_clamped);
  const auto clamped_body = PixelAtRgba8(ally_clamped_frame, kW, 119U, 372U);
  Check(clamped_body[0U] < 110U && clamped_body[1U] > 200U &&
            clamped_body[2U] > 230U && clamped_body[3U] > 240U &&
            PixelAtRgba8(ally_clamped_frame, kW, 4U, 444U)[3U] == 0U &&
            PixelAtRgba8(ally_clamped_frame, kW, 140U, 314U)[3U] == 0U,
        "out-of-range kind==4 allied blip clamps cleanly to radar rim with "
        "transparent exterior");

  // Draw-order priority: allied blip placed BEFORE an overlapping alert enemy
  // blip still renders visibly on top in cyan.
  EnhancedTacticalHudData overlap = base;
  overlap.radar_blips[0U] = {
      .right_meters = -15.0F, .forward_meters = 10.0F, .kind = 4U};
  overlap.radar_blips[1U] = {
      .right_meters = -15.0F, .forward_meters = 10.0F, .kind = 2U};
  overlap.radar_blip_count = 2U;
  const auto overlap_frame = render_hud(overlap);
  const auto overlap_body = PixelAtRgba8(overlap_frame, kW, 59U, 362U);
  Check(overlap_body[2U] > overlap_body[0U] + 100U &&
            overlap_body[1U] > 200U && overlap_body[3U] > 240U,
        "kind==4 allied radar blip renders after enemy blips so teammates "
        "remain visible when overlapping");

  // Non-finite allied blip coordinates fail soft without altering baseline.
  EnhancedTacticalHudData nan_ally = base;
  nan_ally.radar_blips[0U] = {
      .right_meters = std::numeric_limits<float>::quiet_NaN(),
      .forward_meters = std::numeric_limits<float>::infinity(),
      .kind = 4U};
  nan_ally.radar_blip_count = 1U;
  Check(render_hud(nan_ally) == empty_radar_frame,
        "non-finite kind==4 allied radar blip coordinates are safely ignored");
}

void TestVanillaFntRendererStylesAndPage4UiStyle() {
  using namespace omega::app;

  // 1. Build a synthetic 64x16 indexed font atlas with raw PS2 GS alpha entries
  //    (0x00=transparent, 0x80=opaque white, 0x40=50% white) and 8 distinct 8x12
  //    glyph cells covering ASCII 0x21..0x5A.
  constexpr std::uint32_t kAtlasW = 64U;
  constexpr std::uint32_t kAtlasH = 16U;
  std::vector<std::uint8_t> indices(kAtlasW * kAtlasH, 0U);
  for (std::uint32_t cell = 0U; cell < 8U; ++cell) {
    const std::uint32_t x0 = cell * 8U;
    for (std::uint32_t gy = 1U; gy < 13U; ++gy) {
      for (std::uint32_t gx = 1U; gx < 7U; ++gx) {
        bool solid = false;
        bool half = false;
        switch (cell) {
        case 0U:
          solid = (gx == 1U || gx == 6U || gy == 1U || gy == 12U);
          half = (gx == 2U && gy > 2U && gy < 11U);
          break;
        case 1U:
          solid = (gx == 3U || gx == 4U || gy == 6U);
          break;
        case 2U:
          solid = (gx == 1U || gy == 1U || gy == 6U || gy == 12U);
          break;
        case 3U:
          solid = ((gx + gy) % 3U == 0U);
          break;
        case 4U:
          solid = (gx == 1U || gx == 6U || gy == 6U);
          break;
        case 5U:
          solid = (gy == 1U || gy == 12U || gx == 3U);
          break;
        case 6U:
          solid = (gx == 2U || gx == 5U || gy == 2U || gy == 11U);
          break;
        default:
          solid = (gx >= 2U && gx <= 5U && (gy == 2U || gy == 6U || gy == 10U));
          break;
        }
        if (solid)
          indices[gy * kAtlasW + (x0 + gx)] = 1U;
        else if (half)
          indices[gy * kAtlasW + (x0 + gx)] = 2U;
      }
    }
  }
  const std::array<std::uint8_t, 12U> gs_palette{{
      0U,   0U,   0U,   0x00U, // idx 0: transparent
      255U, 255U, 255U, 0x80U, // idx 1: full PS2 GS alpha -> 255
      255U, 255U, 255U, 0x40U, // idx 2: half PS2 GS alpha -> 128
  }};

  std::vector<std::uint8_t> atlas_rgba;
  Check(ExpandIndexedFontAtlasToRgba8(kAtlasW, kAtlasH, indices, gs_palette,
                                      true, atlas_rgba) &&
            atlas_rgba.size() == static_cast<std::size_t>(kAtlasW) * kAtlasH * 4U,
        "ExpandIndexedFontAtlasToRgba8 expands valid GS indexed atlas");
  Check(atlas_rgba[3U] == 0U &&
            atlas_rgba[(1U * kAtlasW + 1U) * 4U + 3U] == 255U &&
            atlas_rgba[(3U * kAtlasW + 2U) * 4U + 3U] == 128U,
        "ExpandIndexedFontAtlasToRgba8 maps PS2 GS alpha 0x00/0x40/0x80 -> "
        "0/128/255");

  // Luminance-derived alpha path (IgnoresTextureAlpha) and fail-closed guards.
  const std::array<std::uint8_t, 8U> luma_palette{{
      0U,   0U,   0U,   0x80U, // idx 0: black -> luma 0
      255U, 255U, 255U, 0x00U, // idx 1: white with zero raw alpha -> luma 255
  }};
  const std::array<std::uint8_t, 2U> luma_idx{0U, 1U};
  std::vector<std::uint8_t> luma_rgba;
  Check(ExpandIndexedFontAtlasToRgba8(2U, 1U, luma_idx, luma_palette, false,
                                      luma_rgba) &&
            luma_rgba.size() == 8U && luma_rgba[3U] == 0U &&
            luma_rgba[7U] == 255U,
        "ExpandIndexedFontAtlasToRgba8 derives luminance alpha when "
        "uses_palette_alpha==false");

  const std::vector<std::uint8_t> sentinel_rgba = atlas_rgba;
  const std::array<std::uint8_t, 2U> oob_idx{0U, 9U};
  Check(!ExpandIndexedFontAtlasToRgba8(0U, 1U, luma_idx, luma_palette, true,
                                       atlas_rgba) &&
            !ExpandIndexedFontAtlasToRgba8(2U, 1U, oob_idx, luma_palette, true,
                                           atlas_rgba) &&
            !ExpandIndexedFontAtlasToRgba8(
                2U, 1U, luma_idx, std::span<const std::uint8_t>{luma_palette}.first(3U),
                true, atlas_rgba) &&
            atlas_rgba == sentinel_rgba,
        "ExpandIndexedFontAtlasToRgba8 fails closed on invalid extents, "
        "palette stride, and out-of-range indices without mutating output");

  // Build glyph UV table covering ASCII 0x21 ('!') through 0x5A ('Z').
  std::vector<VanillaGlyphUvRect> glyphs(0x5AU - 0x21U + 1U);
  for (std::size_t i = 0U; i < glyphs.size(); ++i) {
    const std::uint32_t cell = static_cast<std::uint32_t>(i % 8U);
    glyphs[i] = VanillaGlyphUvRect{
        .u_left = static_cast<float>(cell * 8U) / static_cast<float>(kAtlasW),
        .u_right =
            static_cast<float>((cell + 1U) * 8U) / static_cast<float>(kAtlasW),
        .v_top = 0.0F,
        .v_bottom = 14.0F / static_cast<float>(kAtlasH),
    };
  }
  const VanillaBitmapFontView font_view{
      .glyphs = glyphs,
      .space_advance_px = 6.0F,
      .atlas_rgba8 = atlas_rgba,
      .atlas_width = kAtlasW,
      .atlas_height = kAtlasH,
  };
  Check(font_view.valid() && !VanillaBitmapFontView{}.valid(),
        "VanillaBitmapFontView::valid validates non-empty glyph/atlas views");

  // Direct DrawVanillaBitmapTextRgba8 check: bitmap vs fallback + max-width clamp.
  std::vector<std::uint8_t> text_bmp(128U * 32U * 4U, 0U);
  std::vector<std::uint8_t> text_fb(128U * 32U * 4U, 0U);
  DrawVanillaBitmapTextRgba8(ipca_ui::MakeSurface(text_bmp, 128U, 32U),
                             font_view, "STAGE 1/4: GATE ~", 4.0F, 8.0F, 12.0F,
                             ipca_ui::Rgba8{255U, 217U, 51U, 255U}, true,
                             ipca_ui::Rgba8{48U, 126U, 255U, 90U}, 96.0F);
  DrawVanillaBitmapTextRgba8(ipca_ui::MakeSurface(text_fb, 128U, 32U),
                             VanillaBitmapFontView{}, "STAGE 1/4: GATE ~", 4.0F,
                             8.0F, 12.0F, ipca_ui::Rgba8{255U, 217U, 51U, 255U},
                             true, ipca_ui::Rgba8{48U, 126U, 255U, 90U}, 96.0F);
  bool text_clamped = true;
  for (std::uint32_t y = 0U; y < 32U && text_clamped; ++y) {
    for (std::uint32_t x = 104U; x < 128U; ++x) {
      if (PixelAtRgba8(text_bmp, 128U, x, y)[3U] != 0U) {
        text_clamped = false;
        break;
      }
    }
  }
  Check(text_bmp != text_fb &&
            CountDistinctPixelsInRegion(text_bmp, 128U, 4U, 8U, 96U, 16U) > 40U &&
            text_clamped &&
            MeasureVanillaBitmapTextWidth(font_view, "30/120", 12.0F) > 20.0F,
        "DrawVanillaBitmapTextRgba8 renders distinct bitmap glyphs, falls back "
        "on missing codepoints, and respects max_width_px");

  // 2. EnhancedTacticalHudView: Custom IPCA vs Vanilla (fallback & FNT) vs HC.
  constexpr std::uint32_t kHudW = kEnhancedHudWidth;
  constexpr std::uint32_t kHudH = kEnhancedHudHeight;
  constexpr std::size_t kHudBytes = static_cast<std::size_t>(kHudW) * kHudH * 4U;
  auto render_hud = [&](const EnhancedTacticalHudData &d) {
    std::vector<std::uint8_t> buf(kHudBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(buf, kHudW, kHudH, d, TestBitmapGlyph);
    return buf;
  };
  EnhancedTacticalHudData hud{};
  hud.level_code = "TORONTO3";
  hud.health_percent = 88U;
  hud.armor_percent = 72U;
  hud.ammo_in_mag = 24U;
  hud.ammo_reserve = 120U;
  hud.weapon_slot = 0U;
  hud.objectives_completed = 1U;
  hud.objectives_total = 4U;
  hud.objective_stage_label = "SECTOR GATE";
  hud.bonus_completed = 1U;
  hud.bonus_total = 2U;
  hud.has_objective_target = true;
  hud.objective_distance_meters = 42U;
  hud.objective_banner_active = true;
  hud.in_cover = true;
  hud.has_projected_objective = true;
  hud.projected_objective_x = 320.0F;
  hud.projected_objective_y = 180.0F;

  const auto hud_custom = render_hud(hud);
  EnhancedTacticalHudData hud_van_unmounted = hud;
  hud_van_unmounted.vanilla_style = true;
  const auto hud_van_fb = render_hud(hud_van_unmounted);
  EnhancedTacticalHudData hud_van_fnt_data = hud_van_unmounted;
  hud_van_fnt_data.vanilla_font = font_view;
  const auto hud_van_fnt = render_hud(hud_van_fnt_data);
  EnhancedTacticalHudData hud_custom_hc_data = hud;
  hud_custom_hc_data.high_contrast = true;
  EnhancedTacticalHudData hud_van_hc_data = hud_van_fnt_data;
  hud_van_hc_data.high_contrast = true;
  Check(hud_van_fb != hud_custom && hud_van_fnt != hud_van_fb &&
            hud_van_fnt != hud_custom &&
            render_hud(hud_van_hc_data) == render_hud(hud_custom_hc_data) &&
            PixelAtRgba8(hud_van_fnt, kHudW, 4U, 444U)[3U] == 0U,
        "EnhancedTacticalHudView switches cleanly across Custom IPCA, Vanilla "
        "unmounted fallback, Vanilla FNT bitmap font, and WCAG high-contrast");

  // Wave 34 Vanilla HUD geometry & color authenticity assertions:
  // (a) Top viewport y<60 stays 100% transparent even with active objective banner & projected waypoint;
  //     objective text renders at bottom-center.
  // (b) Mirrored bottom-right weapon crescent curves along LEFT side at (532, 382) in pure sky-blue.
  // (c) Dedicated radar-right Danger Meter crescent lights up crimson at (124, 376) when danger=0.85.
  // (d) Green 4-arc circular target lock renders bright green around (320, 224).
  EnhancedTacticalHudData hud_van_danger = hud_van_fnt_data;
  hud_van_danger.danger_level = 0.85F;
  hud_van_danger.awareness_level = 2U;
  hud_van_danger.target_locked = true;
  hud_van_danger.target_lock_x = 320U;
  hud_van_danger.target_lock_y = 224U;
  const auto hud_van_danger_frame = render_hud(hud_van_danger);

  const auto top_left_px = PixelAtRgba8(hud_van_fnt, kHudW, 120U, 20U);
  const auto top_left_danger_px = PixelAtRgba8(hud_van_danger_frame, kHudW, 120U, 20U);
  const auto danger_calm_px = PixelAtRgba8(hud_van_fnt, kHudW, 124U, 376U);
  const auto danger_hot_px = PixelAtRgba8(hud_van_danger_frame, kHudW, 124U, 376U);
  const auto left_arc_px = PixelAtRgba8(hud_van_danger_frame, kHudW, 532U, 382U);
  const auto green_lock_top_px = PixelAtRgba8(hud_van_danger_frame, kHudW, 320U, 206U);
  const std::size_t bottom_obj_px =
      CountDistinctPixelsInRegion(hud_van_fnt, kHudW, 152U, 394U, 336U, 20U);
  Check(top_left_px[3U] == 0U && top_left_danger_px[3U] == 0U &&
            bottom_obj_px > 20U &&
            danger_hot_px[0U] > static_cast<std::uint32_t>(danger_hot_px[2U]) + 50U &&
            danger_hot_px[3U] > 200U &&
            danger_calm_px[0U] < 60U &&
            left_arc_px[2U] > static_cast<std::uint32_t>(left_arc_px[0U]) + 80U &&
            left_arc_px[3U] > 200U &&
            green_lock_top_px[1U] > static_cast<std::uint32_t>(green_lock_top_px[0U]) + 80U &&
            green_lock_top_px[1U] > static_cast<std::uint32_t>(green_lock_top_px[2U]) + 80U,
        "Wave 34 Vanilla HUD keeps top viewport transparent, draws bottom-center "
        "objective text, mirrors sky-blue weapon crescent left, lights crimson "
        "radar-right danger arc, and renders green 4-arc target lock");

  // 2b. Wave 34 Vanilla Command Center rasterizer: FNT vs fallback, row selection,
  //     locked toggle, safe OOB clamping, and trailing sentinel preservation.
  constexpr std::uint32_t kCcW = kVanillaCommandCenterWidth;
  constexpr std::uint32_t kCcH = kVanillaCommandCenterHeight;
  constexpr std::size_t kCcBytes = static_cast<std::size_t>(kCcW) * kCcH * 4U;
  constexpr std::size_t kTrailBytes = 16U;
  auto render_cc = [&](const VanillaCommandCenterViewData &d) {
    std::vector<std::uint8_t> buf(kCcBytes + kTrailBytes, 0xA5U);
    RasterizeVanillaCommandCenterRgba8(buf, kCcW, kCcH, d);
    return buf;
  };
  VanillaCommandCenterViewData cc_fb_data{};
  cc_fb_data.active_zone_code = "TORONTO3";
  cc_fb_data.active_zone_label = "TORONTO SECTOR 3";
  cc_fb_data.selected_row = 0U;
  cc_fb_data.zones_completed = 4U;
  cc_fb_data.zones_total = 17U;
  cc_fb_data.agent_body_variant = 2U;
  cc_fb_data.agent_head_variant = 5U;
  cc_fb_data.agent_variant_count = 12U;
  cc_fb_data.vanilla_style = true;
  const auto cc_fb = render_cc(cc_fb_data);

  VanillaCommandCenterViewData cc_fnt_data = cc_fb_data;
  cc_fnt_data.vanilla_font = font_view;
  const auto cc_fnt = render_cc(cc_fnt_data);

  VanillaCommandCenterViewData cc_row2_data = cc_fnt_data;
  cc_row2_data.selected_row = 2U;
  const auto cc_row2 = render_cc(cc_row2_data);

  VanillaCommandCenterViewData cc_locked_data = cc_fnt_data;
  cc_locked_data.selected_zone_locked = true;
  const auto cc_locked = render_cc(cc_locked_data);

  VanillaCommandCenterViewData cc_oob_data = cc_fnt_data;
  cc_oob_data.selected_row = 99U;
  cc_oob_data.agent_body_variant = 0U;
  cc_oob_data.agent_head_variant = 99U;
  VanillaCommandCenterViewData cc_clamped_data = cc_fnt_data;
  cc_clamped_data.selected_row = 5U;
  cc_clamped_data.agent_body_variant = 1U;
  cc_clamped_data.agent_head_variant = 12U;
  const auto cc_oob = render_cc(cc_oob_data);
  const auto cc_clamped = render_cc(cc_clamped_data);

  bool cc_trail_intact = true;
  for (std::size_t i = kCcBytes; i < kCcBytes + kTrailBytes; ++i) {
    if (cc_fnt[i] != 0xA5U) {
      cc_trail_intact = false;
      break;
    }
  }
  const auto cc_bg_px = PixelAtRgba8(cc_fnt, kCcW, 4U, 4U);
  Check(cc_fnt != cc_fb && cc_row2 != cc_fnt && cc_locked != cc_fnt &&
            cc_oob == cc_clamped && cc_trail_intact && cc_bg_px[3U] == 255U &&
            cc_bg_px[2U] > cc_bg_px[0U] &&
            CountDistinctPixelsInRegion(cc_fnt, kCcW, 120U, 120U, 400U, 260U) > 120U,
        "RasterizeVanillaCommandCenterRgba8 renders opaque midnight-teal hub "
        "with distinct FNT vs fallback, row selection, locked badge, OOB "
        "clamping, and untouched trailing sentinel bytes");

  // 3. PcPauseMenuView: Custom IPCA vs Vanilla (fallback & FNT) vs HC + [TAB] pill.
  constexpr std::uint32_t kPauseW = kPcPauseMenuWidth;
  constexpr std::uint32_t kPauseH = kPcPauseMenuHeight;
  constexpr std::size_t kPauseBytes =
      static_cast<std::size_t>(kPauseW) * kPauseH * 4U;
  auto render_pause = [&](const PcPauseMenuViewData &d) {
    std::vector<std::uint8_t> buf(kPauseBytes, 0U);
    RasterizePcPauseMenuRgba8(buf, kPauseW, kPauseH, d, TestBitmapGlyph);
    return buf;
  };
  PcPauseMenuViewData pause{};
  pause.active_level_code = "TORONTO3";
  pause.graphics_preset_label = "ENHANCED PC";
  pause.dossier.available = true;
  pause.dossier.stage_index = 2U;
  pause.dossier.stage_total = 4U;
  pause.dossier.stage_label = "ATRIUM RELAY";
  pause.dossier.objectives_completed = 2U;
  pause.dossier.objectives_total = 4U;
  pause.dossier.bonus_completed = 1U;
  pause.dossier.bonus_total = 1U;
  pause.dossier.shots_fired = 16U;
  pause.dossier.shots_hit = 12U;
  pause.dossier.npcs_neutralized = 5U;
  pause.dossier.npcs_total = 9U;
  pause.dossier.ammo_in_magazine = 20U;
  pause.dossier.ammo_reserve = 140U;
  pause.dossier.weapon_curve_from_gun = true;
  pause.dossier.weapon_rpm = 600U;
  pause.dossier.weapon_damage = 28U;
  pause.dossier.weapon_range_m = 360U;

  const auto pause_custom = render_pause(pause);
  PcPauseMenuViewData pause_van_unmounted = pause;
  pause_van_unmounted.vanilla_style = true;
  const auto pause_van_fb = render_pause(pause_van_unmounted);
  PcPauseMenuViewData pause_van_fnt_data = pause_van_unmounted;
  pause_van_fnt_data.vanilla_font = font_view;
  const auto pause_van_fnt = render_pause(pause_van_fnt_data);
  PcPauseMenuViewData pause_van_hc_data = pause_van_fnt_data;
  pause_van_hc_data.high_contrast = true;
  const auto pause_van_hc = render_pause(pause_van_hc_data);
  const auto pause_van_hc_outer = PixelAtRgba8(pause_van_hc, kPauseW, 4U, 4U);
  const auto pause_van_hc_rule = PixelAtRgba8(pause_van_hc, kPauseW, 100U, 15U);
  const std::size_t footer_tab_diff = RegionDifferenceBytes(
      pause_custom, pause_van_fb, kPauseW, 370U, 398U, 236U, 28U);
  Check(pause_van_fb != pause_custom && pause_van_fnt != pause_van_fb &&
            pause_van_fnt != pause_custom && footer_tab_diff > 100U &&
            pause_van_hc_outer == std::array<std::uint8_t, 4U>{0U, 0U, 0U, 240U} &&
            pause_van_hc_rule[0U] == 255U && pause_van_hc_rule[1U] == 255U &&
            pause_van_hc_rule[2U] == 0U && pause_van_hc != pause_van_fnt,
        "PcPauseMenuView switches cleanly across Custom IPCA, Vanilla fallback, "
        "Vanilla FNT, and WCAG high-contrast with distinct [TAB] footer pill");

  // 4. PcDebriefView: Custom IPCA vs Vanilla (fallback & FNT) vs HC.
  constexpr std::uint32_t kDebW = kPcDebriefWidth;
  constexpr std::uint32_t kDebH = kPcDebriefHeight;
  constexpr std::size_t kDebBytes = static_cast<std::size_t>(kDebW) * kDebH * 4U;
  auto render_debrief = [&](const PcDebriefSummary &d) {
    std::vector<std::uint8_t> buf(kDebBytes, 0U);
    RasterizePcDebriefRgba8(buf, kDebW, kDebH, d, TestBitmapGlyph);
    return buf;
  };
  PcDebriefSummary debrief{};
  debrief.level_code = "TORONTO3";
  debrief.location_label = "TORONTO SECTOR 3";
  debrief.elapsed_ms = 112'340U;
  debrief.best_time_ms = 120'000U;
  debrief.shots_fired = 24U;
  debrief.shots_hit = 22U;
  debrief.npcs_neutralized = 10U;
  debrief.total_npcs = 10U;
  debrief.objectives_completed = 4U;
  debrief.objectives_total = 4U;
  debrief.bonus_completed = 1U;
  debrief.bonus_total = 1U;
  debrief.damage_taken = 0U;
  debrief.has_next_mission = true;

  {
    omega::app::ipca_ui::StackText damage;
    omega::app::pc_debrief_detail::AppendDamagePoints(damage, 128U);
    Check(damage.View() == "128 PTS", "Debrief reports cumulative damage above 100 in points");
  }
  const auto deb_custom = render_debrief(debrief);
  PcDebriefSummary deb_van_unmounted = debrief;
  deb_van_unmounted.vanilla_style = true;
  const auto deb_van_fb = render_debrief(deb_van_unmounted);
  PcDebriefSummary deb_van_fnt_data = deb_van_unmounted;
  deb_van_fnt_data.vanilla_font = font_view;
  const auto deb_van_fnt = render_debrief(deb_van_fnt_data);
  PcDebriefSummary deb_custom_hc_data = debrief;
  deb_custom_hc_data.high_contrast = true;
  PcDebriefSummary deb_van_hc_data = deb_van_fnt_data;
  deb_van_hc_data.high_contrast = true;
  const auto deb_van_outer = PixelAtRgba8(deb_van_fnt, kDebW, 4U, 4U);
  Check(deb_van_fb != deb_custom && deb_van_fnt != deb_van_fb &&
            deb_van_fnt != deb_custom &&
            render_debrief(deb_van_hc_data) == render_debrief(deb_custom_hc_data) &&
            deb_van_outer[3U] > 0U && deb_van_outer[3U] < 255U &&
            deb_van_outer[2U] > deb_van_outer[0U],
        "PcDebriefView switches cleanly across Custom IPCA, Vanilla fallback, "
        "Vanilla FNT, and WCAG high-contrast with translucent cobalt vignette");

  // 5. PcControlsView Page 4: 8 rows including row 7 UI STYLE (y = 102 + 7*33 = 333).
  static_assert(kPcControlsPage4SettingCount == 8U);
  static_assert(PcControlsRowCountForPage(3U) == 8U);
  const auto hit_row0 = PcControlsHitAt(40.0, 102.0, false, 3U);
  const auto hit_row6 = PcControlsHitAt(40.0, 315.0, false, 3U);
  const auto hit_row7_top = PcControlsHitAt(40.0, 333.0, false, 3U);
  const auto hit_row7_bind = PcControlsHitAt(420.0, 345.0, false, 3U);
  const auto hit_row7_bot = PcControlsHitAt(40.0, 358.0, false, 3U);
  const auto hit_below_row7 = PcControlsHitAt(40.0, 366.0, false, 3U);
  const auto hit_save_btn = PcControlsHitAt(560.0, 380.0, false, 3U);
  Check(hit_row0.region == PcControlRegion::Row && hit_row0.action == 0U &&
            hit_row6.region == PcControlRegion::Row && hit_row6.action == 6U &&
            hit_row7_top.region == PcControlRegion::Row && hit_row7_top.action == 7U &&
            hit_row7_bind.region == PcControlRegion::Binding && hit_row7_bind.action == 7U &&
            hit_row7_bot.region == PcControlRegion::Row && hit_row7_bot.action == 7U &&
            hit_below_row7.region == PcControlRegion::None &&
            hit_save_btn.region == PcControlRegion::Save,
        "PcControlsView Page 4 row 7 UI STYLE hitbox sits at y=[333..359) "
        "strictly above y=366 gap and y=374 Clear/Save buttons");

  auto gfx = omega::runtime::GraphicsSettings::MakeRetailPs2();
  std::array<char, 8U> fmt_buf{};
  Check(pc_controls_detail::FormatPage4Value(7U, gfx, fmt_buf) == "CUSTOM IPCA" &&
            AdjustPcControlsPage4Setting(7U, gfx) &&
            gfx.ui_style == omega::runtime::UiThemeStyle::VanillaDisc &&
            pc_controls_detail::FormatPage4Value(7U, gfx, fmt_buf) == "VANILLA DISC",
        "Page 4 row 7 toggles UI STYLE between CUSTOM IPCA and VANILLA DISC");

  gfx.pc_adapted_text = false;
  Check(AdjustPcControlsPage4Setting(0U, gfx) &&
            gfx.preset == omega::runtime::RenderingPreset::EnhancedPc &&
            !gfx.pc_adapted_text &&
            gfx.ui_style == omega::runtime::UiThemeStyle::VanillaDisc &&
            ResetPcControlsPage4Setting(0U, gfx) &&
            gfx.preset == omega::runtime::RenderingPreset::RetailPs2 &&
            !gfx.pc_adapted_text &&
            gfx.ui_style == omega::runtime::UiThemeStyle::VanillaDisc &&
            ResetPcControlsPage4Setting(7U, gfx) &&
            gfx.ui_style == omega::runtime::UiThemeStyle::CustomIpca &&
            !AdjustPcControlsPage4Setting(8U, gfx) &&
            !ResetPcControlsPage4Setting(8U, gfx),
        "Page 4 preset toggle/reset preserves both pc_adapted_text and "
        "ui_style while row 7 reset restores CustomIpca and index 8 fails closed");

  // 6. Wave 36: VanillaDisc modal parity (Controls, SaveSlots, Movies),
  //    Debrief 01 COMPLETED vs 02 FAILED tabs, and Pause Dossier campaign rank.
  std::vector<std::uint8_t> synth_disc_bg(64U * 48U * 4U, 0U);
  for (std::size_t i = 0U; i < 64U * 48U; ++i) {
    synth_disc_bg[i * 4U + 0U] = 18U;
    synth_disc_bg[i * 4U + 1U] = 74U;
    synth_disc_bg[i * 4U + 2U] = 128U;
    synth_disc_bg[i * 4U + 3U] = 255U;
  }
  const VanillaDiscPanelStyle van_modal_fb{
      .vanilla_disc_style = true,
      .vanilla_font = font_view,
  };
  const VanillaDiscPanelStyle van_modal_disc{
      .vanilla_disc_style = true,
      .vanilla_font = font_view,
      .disc_backdrop_rgba8 = synth_disc_bg.data(),
      .disc_backdrop_width = 64U,
      .disc_backdrop_height = 48U,
  };

  // 6a. PcControlsView VanillaDisc (fallback & disc-backed) vs CustomIpca + HC preservation.
  {
    const omega::runtime::InputBindingProfile profile{};
    constexpr std::size_t kCtrlBytes = 640U * 448U * 4U;
    std::vector<std::byte> ctrl_custom(kCtrlBytes, std::byte{0U});
    std::vector<std::byte> ctrl_van(kCtrlBytes, std::byte{0U});
    std::vector<std::byte> ctrl_van_disc(kCtrlBytes, std::byte{0U});
    std::vector<std::byte> ctrl_hc(kCtrlBytes, std::byte{0U});
    std::vector<std::byte> ctrl_van_hc(kCtrlBytes, std::byte{0U});
    RasterizePcControls(ctrl_custom, profile, 0U, false, false, "READY",
                        TestBitmapGlyph, false, false, {}, false, 3U, false,
                        nullptr, &gfx);
    RasterizePcControls(ctrl_van, profile, 0U, false, false, "READY",
                        TestBitmapGlyph, false, false, {}, false, 3U, false,
                        nullptr, &gfx, van_modal_fb);
    RasterizePcControls(ctrl_van_disc, profile, 0U, false, false, "READY",
                        TestBitmapGlyph, false, false, {}, false, 3U, false,
                        nullptr, &gfx, van_modal_disc);
    RasterizePcControls(ctrl_hc, profile, 0U, false, false, "READY",
                        TestBitmapGlyph, false, false, {}, false, 3U, true,
                        nullptr, &gfx);
    RasterizePcControls(ctrl_van_hc, profile, 0U, false, false, "READY",
                        TestBitmapGlyph, false, false, {}, false, 3U, true,
                        nullptr, &gfx, van_modal_disc);
    bool all_opaque = true;
    for (std::size_t off = 3U; off < kCtrlBytes; off += 4U) {
      if (ctrl_van_disc[off] != std::byte{255U}) {
        all_opaque = false;
        break;
      }
    }
    Check(ctrl_van != ctrl_custom && ctrl_van_disc != ctrl_van &&
              ctrl_van_hc == ctrl_hc && all_opaque,
          "PcControlsView renders distinct VanillaDisc (PDA & disc-backed), "
          "stays fully opaque, and preserves WCAG high_contrast");
  }

  // 6b. PcSaveSlotsPanel VanillaDisc (fallback & disc-backed) vs CustomIpca + HC preservation.
  {
    constexpr std::size_t kSaveBytes =
        static_cast<std::size_t>(kSaveSlotsWidth) * kSaveSlotsHeight * 4U;
    std::vector<std::byte> sv_custom(kSaveBytes, std::byte{0U});
    std::vector<std::byte> sv_van(kSaveBytes, std::byte{0U});
    std::vector<std::byte> sv_van_disc(kSaveBytes, std::byte{0U});
    std::vector<std::byte> sv_hc(kSaveBytes, std::byte{0U});
    std::vector<std::byte> sv_van_hc(kSaveBytes, std::byte{0U});
    PcSaveSlotsRenderData sv_data{};
    sv_data.selected_slot = 1U;
    sv_data.status_line = "SLOT READY";
    RasterizePcSaveSlotsPanelRgba8(sv_data, sv_custom, TestBitmapGlyph);
    PcSaveSlotsRenderData sv_v = sv_data;
    sv_v.vanilla_disc_style = true;
    sv_v.vanilla_font = font_view;
    RasterizePcSaveSlotsPanelRgba8(sv_v, sv_van, TestBitmapGlyph);
    sv_v.disc_backdrop_rgba8 = synth_disc_bg.data();
    sv_v.disc_backdrop_width = 64U;
    sv_v.disc_backdrop_height = 48U;
    RasterizePcSaveSlotsPanelRgba8(sv_v, sv_van_disc, TestBitmapGlyph);
    PcSaveSlotsRenderData sv_h = sv_data;
    sv_h.high_contrast = true;
    RasterizePcSaveSlotsPanelRgba8(sv_h, sv_hc, TestBitmapGlyph);
    sv_v.high_contrast = true;
    RasterizePcSaveSlotsPanelRgba8(sv_v, sv_van_hc, TestBitmapGlyph);
    Check(sv_van != sv_custom && sv_van_disc != sv_van && sv_van_hc == sv_hc,
          "PcSaveSlotsPanel renders distinct VanillaDisc (PDA & disc-backed) "
          "and preserves WCAG high_contrast");
  }

  // 6c. PcMovieBrowser VanillaDisc (fallback & disc-backed) vs CustomIpca + opacity.
  {
    constexpr std::size_t kMovBytes = 640U * 448U * 4U;
    const std::array<PcMovieRow, 2U> mov_rows{{
        {.label = "OPENING_BRIEF", .byte_size = 4'194'304ULL},
        {.label = "SECTOR_DEBRIEF", .byte_size = 2'097'152ULL},
    }};
    std::vector<std::byte> mv_custom(kMovBytes, std::byte{0U});
    std::vector<std::byte> mv_van(kMovBytes, std::byte{0U});
    std::vector<std::byte> mv_van_disc(kMovBytes, std::byte{0U});
    std::vector<std::byte> mv_hc(kMovBytes, std::byte{0U});
    std::vector<std::byte> mv_van_hc(kMovBytes, std::byte{0U});
    RasterizePcMovies(mv_custom, mov_rows, mov_rows.size(), 0U, "READY",
                      TestBitmapGlyph, false);
    RasterizePcMovies(mv_van, mov_rows, mov_rows.size(), 0U, "READY",
                      TestBitmapGlyph, false, {}, false, van_modal_fb);
    RasterizePcMovies(mv_van_disc, mov_rows, mov_rows.size(), 0U, "READY",
                      TestBitmapGlyph, false, {}, false, van_modal_disc);
    RasterizePcMovies(mv_hc, mov_rows, mov_rows.size(), 0U, "READY",
                      TestBitmapGlyph, false, {}, false, {}, true);
    RasterizePcMovies(mv_van_hc, mov_rows, mov_rows.size(), 0U, "READY",
                      TestBitmapGlyph, false, {}, false, van_modal_disc, true);
    Check(mv_van != mv_custom && mv_van_disc != mv_van &&
              mv_hc != mv_custom && mv_hc != mv_van && mv_van_hc == mv_hc &&
              mv_van_disc[3U] == std::byte{255U} &&
              mv_hc[3U] == std::byte{255U},
          "PcMovieBrowser renders 3-way distinct opaque VanillaDisc / CustomIpca / WCAG high_contrast");
  }

  // 6d. PcDebriefView 01 COMPLETED vs 02 FAILED tab toggle & persistent campaign stats.
  {
    const std::array<std::string_view, 2U> failed_list{
        "MISSED SECONDARY INTEL",
        "ALARM TRIGGERED IN COURTYARD",
    };
    PcDebriefSummary deb_c_comp = debrief;
    deb_c_comp.agency_rank_label = "FIELD OFFICER";
    deb_c_comp.campaign_progress_line = "CAMPAIGN 6/18";
    deb_c_comp.best_time_label = "01:52.34";
    deb_c_comp.show_failed_tab = false;
    PcDebriefSummary deb_c_fail = deb_c_comp;
    deb_c_fail.show_failed_tab = true;
    deb_c_fail.failed_objectives = failed_list;

    PcDebriefSummary deb_v_comp = deb_c_comp;
    deb_v_comp.vanilla_style = true;
    deb_v_comp.vanilla_font = font_view;
    PcDebriefSummary deb_v_fail = deb_c_fail;
    deb_v_fail.vanilla_style = true;
    deb_v_fail.vanilla_font = font_view;

    Check(render_debrief(deb_c_comp) != render_debrief(deb_c_fail) &&
              render_debrief(deb_v_comp) != render_debrief(deb_v_fail) &&
              render_debrief(deb_c_comp) != deb_custom,
          "PcDebriefView toggles visually between 01 COMPLETED and 02 FAILED "
          "tabs and displays persistent agency rank/campaign stats in both styles");

    // Wave 55: empty agency_medals_line is bit-exact against baseline, and non-empty
    // renders distinct non-empty 640x448 frames across CustomIpca, WCAG high_contrast,
    // and VanillaDisc fallback.
    PcDebriefSummary deb_c_empty_med = deb_c_comp;
    deb_c_empty_med.agency_medals_line = {};
    PcDebriefSummary deb_hc_base = deb_c_comp;
    deb_hc_base.high_contrast = true;
    PcDebriefSummary deb_hc_empty_med = deb_hc_base;
    deb_hc_empty_med.agency_medals_line = {};
    PcDebriefSummary deb_v_empty_med = deb_v_comp;
    deb_v_empty_med.agency_medals_line = {};

    const auto px_c_base = render_debrief(deb_c_comp);
    const auto px_hc_base = render_debrief(deb_hc_base);
    const auto px_v_base = render_debrief(deb_v_comp);

    Check(render_debrief(deb_c_empty_med) == px_c_base &&
              render_debrief(deb_hc_empty_med) == px_hc_base &&
              render_debrief(deb_v_empty_med) == px_v_base,
          "PcDebriefView with empty agency_medals_line stays bit-exact against baselines");

    PcDebriefSummary deb_c_med = deb_c_comp;
    deb_c_med.agency_medals_line = "MEDALS: 2/6  [FIRST DEPLOY, SHARPSHOOTER]";
    PcDebriefSummary deb_hc_med = deb_hc_base;
    deb_hc_med.agency_medals_line = deb_c_med.agency_medals_line;
    PcDebriefSummary deb_v_med = deb_v_comp;
    deb_v_med.agency_medals_line = deb_c_med.agency_medals_line;

    const auto px_c_med = render_debrief(deb_c_med);
    const auto px_hc_med = render_debrief(deb_hc_med);
    const auto px_v_med = render_debrief(deb_v_med);
    Check(px_c_med.size() == static_cast<std::size_t>(kDebW) * kDebH * 4U &&
              px_c_med != px_c_base &&
              px_hc_med != px_hc_base &&
              px_v_med != px_v_base &&
              px_c_med != px_hc_med &&
              px_c_med != px_v_med,
          "PcDebriefView renders non-empty agency_medals_line distinctly across CustomIpca, WCAG high_contrast, and VanillaDisc");

    // Offline runs have no campaign record. A stale best must not change
    // the badge or replace the agent name, even when it beats the run.
    for (const bool hc : {false, true}) {
      auto offline = deb_c_med;
      offline.high_contrast = hc;
      offline.agency_rank_label = {};
      offline.campaign_progress_line = {};
      offline.offline_callsign = "ECHO-9";
      offline.best_time_ms = 0U;
      const auto unranked = render_debrief(offline);
      offline.best_time_ms = 1U;
      offline.best_time_label = "00:00.01";
      Check(render_debrief(offline) == unranked,
            "Offline debrief cannot advertise a campaign record or best time");
      offline.offline_callsign = "OTHER AGENT";
      const auto renamed = render_debrief(offline);
      Check(RegionDifferenceBytes(unranked, renamed, kDebW, 246U, 84U, 205U, 36U) > 100U,
            "Offline debrief shows the current callsign beside the elapsed time");
      offline.offline_callsign = "ECHO-9";
      offline.agency_medals_line = "MEDALS: 2/6  [SHARPSHOOTER, GHOST PROTOCOL]";
      const auto medals = render_debrief(offline);
      offline.agency_medals_line = "MEDALS: 2/6  [FIELD VETERAN, FIRST DEPLOY]";
      const auto alternate = render_debrief(offline);
      Check(RegionDifferenceBytes(medals, alternate, kDebW, 450U, 325U, 144U, 9U) > 50U &&
                RegionDifferenceBytes(medals, alternate, kDebW, 450U, 339U, 144U, 9U) > 50U &&
                RegionDifferenceBytes(medals, alternate, kDebW, 450U, 335U, 144U, 2U) == 0U,
            "Offline medal names occupy two distinct rows with a clear gap");
    }

    // Wave 56: 6-medal Debrief horizontal padding check staying cleanly inside rw - 20.0F
    // (x in [448..596], zero bleed into x=440..447 / x=597..604 corner brackets & card borders)
    // and VanillaDisc kRw - 10.0F (zero bleed into x>=597 right rule).
    constexpr std::string_view kSixMedalsLine =
        "MEDALS: 6/6  [FIRST DEPLOY, FIELD VETERAN, SENIOR AGENT, CAMPAIGN CLEAR, SHARPSHOOTER, GHOST PROTOCOL]";
    PcDebriefSummary deb_c_6med = deb_c_comp;
    deb_c_6med.agency_medals_line = kSixMedalsLine;
    PcDebriefSummary deb_hc_6med = deb_hc_base;
    deb_hc_6med.agency_medals_line = kSixMedalsLine;
    PcDebriefSummary deb_v_6med = deb_v_comp;
    deb_v_6med.agency_medals_line = kSixMedalsLine;

    const auto px_c_6med = render_debrief(deb_c_6med);
    const auto px_hc_6med = render_debrief(deb_hc_6med);
    const auto px_v_6med = render_debrief(deb_v_6med);
    Check(px_c_6med != px_c_base && px_c_6med != px_c_med &&
              px_hc_6med != px_hc_base && px_v_6med != px_v_base &&
              RegionDifferenceBytes(px_c_base, px_c_6med, kDebW, 450U, 341U, 144U, 7U) > 250U &&
              RegionDifferenceBytes(px_c_base, px_c_6med, kDebW, 450U, 348U, 144U, 7U) > 250U &&
              RegionDifferenceBytes(px_c_base, px_c_6med, kDebW, 440U, 332U, 8U, 24U) == 0U &&
              RegionDifferenceBytes(px_c_base, px_c_6med, kDebW, 597U, 332U, 8U, 24U) == 0U &&
              RegionDifferenceBytes(px_hc_base, px_hc_6med, kDebW, 440U, 332U, 8U, 24U) == 0U &&
              RegionDifferenceBytes(px_hc_base, px_hc_6med, kDebW, 597U, 332U, 8U, 24U) == 0U &&
              RegionDifferenceBytes(px_v_base, px_v_6med, kDebW, 390U, 342U, 204U, 17U) > 300U &&
              RegionDifferenceBytes(px_v_base, px_v_6med, kDebW, 597U, 330U, 24U, 30U) == 0U,
          "PcDebriefView 6-medal summary wraps onto 2 centered lines strictly inside rw - 20.0F (and kRw - 10.0F) clear of corner brackets and borders");
  }

  // 6e. PcPauseMenuView persistent campaign rank & stats in VanillaDisc and CustomIpca
  //     with clean gutter/margin bounds.
  {
    PcPauseMenuViewData p_camp = pause;
    p_camp.dossier.agency_rank_label = "INTELLIGENCE OFFICER";
    p_camp.dossier.campaign_progress_line = "CAMPAIGN 9/18";
    p_camp.dossier.best_time_label = "14:20";
    const auto p_camp_custom = render_pause(p_camp);

    PcPauseMenuViewData p_camp_van = p_camp;
    p_camp_van.vanilla_style = true;
    p_camp_van.vanilla_font = font_view;
    const auto p_camp_van_frame = render_pause(p_camp_van);

    const auto g_ref = PixelAtRgba8(p_camp_custom, kPauseW, 286U, 392U);
    bool g_clean = true;
    for (std::uint32_t y = 74U; y <= 388U; ++y) {
      if (PixelAtRgba8(p_camp_custom, kPauseW, 286U, y) != g_ref) {
        g_clean = false;
        break;
      }
    }
    Check(p_camp_custom != pause_custom &&
              p_camp_van_frame != pause_van_fnt && g_clean,
          "PcPauseMenuView renders persistent agency rank & campaign progress "
          "in both CustomIpca and VanillaDisc without gutter bleed");
  }

  // 6f. Wave 51: Co-Op Squad HUD Strip (0-mate bit-exact baseline + healthy/downed
  //     across CustomIpca, WCAG high_contrast, VanillaDisc procedural & disc-backed)
  //     and Pause Dossier live peer HP/DOWN telemetry.
  {
    EnhancedTacticalHudData hud_zero = hud;
    hud_zero.squad_mate_count = 0U;
    hud_zero.squad_mates[0U] = {.slot = 1U, .health_percent = 85U, .downed = false, .firing = true};
    Check(render_hud(hud_zero) == hud_custom,
          "EnhancedTacticalHudView squad_mate_count==0U is bit-exact identical to baseline");

    EnhancedTacticalHudData hud_van_zero = hud_van_fnt_data;
    hud_van_zero.squad_mate_count = 0U;
    Check(render_hud(hud_van_zero) == hud_van_fnt,
          "VanillaDisc EnhancedTacticalHudView squad_mate_count==0U is bit-exact identical");

    EnhancedTacticalHudData hud_sq_healthy = hud;
    hud_sq_healthy.squad_mate_count = 2U;
    hud_sq_healthy.squad_mates[0U] = {.slot = 1U, .health_percent = 92U, .downed = false, .firing = false};
    hud_sq_healthy.squad_mates[1U] = {.slot = 2U, .health_percent = 54U, .downed = false, .firing = true};

    EnhancedTacticalHudData hud_sq_downed = hud_sq_healthy;
    hud_sq_downed.squad_mates[1U] = {.slot = 2U, .health_percent = 0U, .downed = true, .firing = false};

    const auto sq_c_ok = render_hud(hud_sq_healthy);
    const auto sq_c_dn = render_hud(hud_sq_downed);
    const std::size_t sq_c_top_right_diff =
        RegionDifferenceBytes(hud_custom, sq_c_ok, kHudW, 464U, 16U, 162U, 32U);
    const std::size_t sq_c_radar_diff =
        RegionDifferenceBytes(hud_custom, sq_c_ok, kHudW, 0U, 300U, 200U, 148U);
    Check(sq_c_ok != hud_custom && sq_c_dn != sq_c_ok &&
              sq_c_top_right_diff > 400U && sq_c_radar_diff == 0U,
          "CustomIpca squad HUD strip renders distinct healthy vs downed top-right "
          "without disturbing bottom-left radar");

    EnhancedTacticalHudData hud_sq_hc_ok = hud_sq_healthy;
    hud_sq_hc_ok.high_contrast = true;
    EnhancedTacticalHudData hud_sq_hc_dn = hud_sq_downed;
    hud_sq_hc_dn.high_contrast = true;
    const auto sq_hc_ok = render_hud(hud_sq_hc_ok);
    const auto sq_hc_dn = render_hud(hud_sq_hc_dn);
    const auto hud_hc_base = render_hud(hud_custom_hc_data);
    Check(sq_hc_ok != hud_hc_base && sq_hc_dn != sq_hc_ok && sq_hc_ok != sq_c_ok,
          "WCAG high_contrast squad HUD strip renders distinct healthy vs downed pixels");

    EnhancedTacticalHudData hud_sq_van_ok = hud_sq_healthy;
    hud_sq_van_ok.vanilla_style = true;
    hud_sq_van_ok.vanilla_font = font_view;
    EnhancedTacticalHudData hud_sq_van_dn = hud_sq_downed;
    hud_sq_van_dn.vanilla_style = true;
    hud_sq_van_dn.vanilla_font = font_view;
    const auto sq_v_ok = render_hud(hud_sq_van_ok);
    const auto sq_v_dn = render_hud(hud_sq_van_dn);
    Check(sq_v_ok != hud_van_fnt && sq_v_dn != sq_v_ok &&
              RegionDifferenceBytes(hud_van_fnt, sq_v_ok, kHudW, 0U, 300U, 200U, 148U) == 0U,
          "VanillaDisc procedural squad HUD strip renders distinct healthy vs downed "
          "top-right pills without touching radar");

    // VanillaDisc disc_composed_rgba8 path: bit-exact when 0 mates, overlays top-right when >0.
    std::vector<std::uint8_t> synth_disc_hud(kHudBytes, 0U);
    for (std::uint32_t y = 340U; y < 420U; ++y) {
      for (std::uint32_t x = 20U; x < 120U; ++x) {
        const std::size_t off = (static_cast<std::size_t>(y) * kHudW + x) * 4U;
        synth_disc_hud[off + 0U] = 24U;
        synth_disc_hud[off + 1U] = 88U;
        synth_disc_hud[off + 2U] = 160U;
        synth_disc_hud[off + 3U] = 255U;
      }
    }
    EnhancedTacticalHudData hud_disc_zero = hud_van_fnt_data;
    hud_disc_zero.disc_composed_rgba8 = synth_disc_hud;
    hud_disc_zero.squad_mate_count = 0U;
    EnhancedTacticalHudData hud_disc_sq = hud_sq_van_ok;
    hud_disc_sq.disc_composed_rgba8 = synth_disc_hud;
    const auto disc_zero_out = render_hud(hud_disc_zero);
    const auto disc_sq_out = render_hud(hud_disc_sq);
    Check(disc_zero_out == synth_disc_hud && disc_sq_out != synth_disc_hud &&
              RegionDifferenceBytes(synth_disc_hud, disc_sq_out, kHudW, 20U, 340U, 100U, 80U) == 0U &&
              RegionDifferenceBytes(synth_disc_hud, disc_sq_out, kHudW, 464U, 16U, 162U, 32U) > 300U,
          "VanillaDisc disc_composed_rgba8 stays bit-exact at 0 mates and overlays "
          "top-right squad pills without disturbing disc backdrop/radar");

    // PcPauseMenuView Co-Op peer HP / DOWN telemetry across CustomIpca, HC, and VanillaDisc.
    PcPauseMenuViewData p_solo = pause;
    p_solo.dossier.coop_peer_count = 0U;
    p_solo.dossier.coop_is_host = false;
    p_solo.dossier.coop_peer_health_percents = {90U, 40U, 0U};
    p_solo.dossier.coop_peer_downed = {false, true, false};
    Check(render_pause(p_solo) == pause_custom,
          "PcPauseMenuView coop_peer_count==0U ignores peer HP arrays bit-exact");

    PcPauseMenuViewData p_coop_ok = pause;
    p_coop_ok.dossier.coop_is_host = true;
    p_coop_ok.dossier.coop_peer_count = 2U;
    p_coop_ok.dossier.coop_peer_health_percents = {92U, 64U, 0U};
    p_coop_ok.dossier.coop_peer_downed = {false, false, false};
    PcPauseMenuViewData p_coop_dn = p_coop_ok;
    p_coop_dn.dossier.coop_peer_health_percents = {92U, 0U, 0U};
    p_coop_dn.dossier.coop_peer_downed = {false, true, false};

    const auto p_c_ok = render_pause(p_coop_ok);
    const auto p_c_dn = render_pause(p_coop_dn);
    PcPauseMenuViewData p_hc_ok = p_coop_ok;
    p_hc_ok.high_contrast = true;
    PcPauseMenuViewData p_hc_dn = p_coop_dn;
    p_hc_dn.high_contrast = true;
    const auto p_h_ok = render_pause(p_hc_ok);
    const auto p_h_dn = render_pause(p_hc_dn);

    PcPauseMenuViewData p_van_ok = p_coop_ok;
    p_van_ok.vanilla_style = true;
    p_van_ok.vanilla_font = font_view;
    PcPauseMenuViewData p_van_dn = p_coop_dn;
    p_van_dn.vanilla_style = true;
    p_van_dn.vanilla_font = font_view;
    const auto p_v_ok = render_pause(p_van_ok);
    const auto p_v_dn = render_pause(p_van_dn);

    const auto p_g_ref = PixelAtRgba8(p_c_dn, kPauseW, 286U, 392U);
    const auto p_r_ref = PixelAtRgba8(p_c_dn, kPauseW, 622U, 392U);
    bool p_coop_bounds_clean = true;
    for (std::uint32_t y = 74U; y <= 388U; ++y) {
      if (PixelAtRgba8(p_c_dn, kPauseW, 286U, y) != p_g_ref ||
          PixelAtRgba8(p_c_dn, kPauseW, 622U, y) != p_r_ref) {
        p_coop_bounds_clean = false;
        break;
      }
    }
    Check(p_c_ok != pause_custom && p_c_dn != p_c_ok &&
              p_h_dn != p_h_ok && p_v_dn != p_v_ok && p_coop_bounds_clean,
          "PcPauseMenuView renders distinct live Co-Op peer HP/DOWN telemetry "
          "across CustomIpca, high_contrast, and VanillaDisc with clean bounds");
  }

  // 6g. Wave 54: PcPauseMenuView 4-tab Dossier (0=Objectives bit-exact baseline,
  //     1=Briefing, 2=Loadout with reload_ms, 3=Agency with medals) across
  //     CustomIpca, WCAG high_contrast, VanillaDisc, plus disc_composed passthrough.
  {
    const std::array<std::string_view, 2U> brief_failed{
        "MISSED SECONDARY INTEL",
        "COURTYARD ALARM TRIGGERED",
    };
    const std::array<std::string_view, 3U> medal_names{
        "FIRST DEPLOY",
        "SHARPSHOOTER",
        "GHOST PROTOCOL",
    };

    PcPauseMenuViewData base_tab = pause;
    base_tab.dossier.active_slot_label = "PRIMARY";
    base_tab.dossier.weapon_class_label = "RIFLE";
    base_tab.dossier.weapon_curve_from_gun = true;
    base_tab.dossier.weapon_reload_ms = 1350U;
    base_tab.dossier.failed_objectives = brief_failed;
    base_tab.dossier.agency_rank_label = "SENIOR AGENT";
    base_tab.dossier.campaign_progress_line = "CAMPAIGN 12/18";
    base_tab.dossier.best_time_label = "22:14";
    base_tab.dossier.agency_medals_line = "MEDALS: 3/6  [FIRST DEPLOY, SHARPSHOOTER, GHOST PROTOCOL]";
    base_tab.dossier.agency_medal_names = medal_names;

    // Default dossier_tab (0U) matches explicit 0U bit-exact in CustomIpca, HC, and VanillaDisc.
    PcPauseMenuViewData tab0_explicit = base_tab;
    tab0_explicit.dossier.dossier_tab = 0U;
    const auto c_tab0_def = render_pause(base_tab);
    const auto c_tab0_exp = render_pause(tab0_explicit);

    PcPauseMenuViewData hc_base = base_tab;
    hc_base.high_contrast = true;
    PcPauseMenuViewData hc_tab0_exp = tab0_explicit;
    hc_tab0_exp.high_contrast = true;
    const auto h_tab0_def = render_pause(hc_base);
    const auto h_tab0_exp = render_pause(hc_tab0_exp);

    PcPauseMenuViewData van_base = base_tab;
    van_base.vanilla_style = true;
    van_base.vanilla_font = font_view;
    PcPauseMenuViewData van_tab0_exp = tab0_explicit;
    van_tab0_exp.vanilla_style = true;
    van_tab0_exp.vanilla_font = font_view;
    const auto v_tab0_def = render_pause(van_base);
    const auto v_tab0_exp = render_pause(van_tab0_exp);

    Check(c_tab0_def == c_tab0_exp && h_tab0_def == h_tab0_exp &&
              v_tab0_def == v_tab0_exp,
          "PcPauseMenuView default dossier_tab==0U matches explicit 0U bit-for-bit "
          "across CustomIpca, WCAG high_contrast, and VanillaDisc");

    // Verify new fields on Tab 0 do not alter the existing bare pause_custom baseline.
    PcPauseMenuViewData bare_tab0 = pause;
    bare_tab0.dossier.weapon_reload_ms = 1350U;
    bare_tab0.dossier.agency_medals_line = base_tab.dossier.agency_medals_line;
    bare_tab0.dossier.agency_medal_names = medal_names;
    Check(render_pause(bare_tab0) == pause_custom,
          "PcPauseMenuView Tab 0 remains bit-exact identical to pre-Wave-54 baseline");

    auto render_tab_set = [&](PcPauseMenuViewData tmpl) {
      std::array<std::vector<std::uint8_t>, 4U> frames;
      for (std::uint8_t t = 0U; t < 4U; ++t) {
        tmpl.dossier.dossier_tab = t;
        frames[t] = render_pause(tmpl);
      }
      return frames;
    };

    const auto c_tabs = render_tab_set(base_tab);
    const auto h_tabs = render_tab_set(hc_base);
    const auto v_tabs = render_tab_set(van_base);

    auto tabs_all_distinct = [](const std::array<std::vector<std::uint8_t>, 4U> &f) {
      return !f[1U].empty() && !f[2U].empty() && !f[3U].empty() &&
             f[1U] != f[0U] && f[2U] != f[1U] && f[2U] != f[0U] &&
             f[3U] != f[2U] && f[3U] != f[1U] && f[3U] != f[0U];
    };

    bool tabs_bounds_clean = true;
    for (std::size_t t = 1U; t < 4U; ++t) {
      const auto g_ref = PixelAtRgba8(c_tabs[t], kPauseW, 286U, 392U);
      const auto r_ref = PixelAtRgba8(c_tabs[t], kPauseW, 622U, 392U);
      for (std::uint32_t y = 74U; y <= 388U; ++y) {
        if (PixelAtRgba8(c_tabs[t], kPauseW, 286U, y) != g_ref ||
            PixelAtRgba8(c_tabs[t], kPauseW, 622U, y) != r_ref) {
          tabs_bounds_clean = false;
          break;
        }
      }
    }

    // disc_composed_rgba8 pass-through stays bit-exact even on non-zero dossier_tab.
    std::vector<std::uint8_t> synth_pause_disc(kPauseBytes, 42U);
    PcPauseMenuViewData van_disc_tab2 = van_base;
    van_disc_tab2.dossier.dossier_tab = 2U;
    van_disc_tab2.disc_composed_rgba8 = synth_pause_disc;
    const auto van_disc_out = render_pause(van_disc_tab2);

    Check(tabs_all_distinct(c_tabs) && tabs_all_distinct(h_tabs) &&
              tabs_all_distinct(v_tabs) && h_tabs[2U] != c_tabs[2U] &&
              tabs_bounds_clean && van_disc_out == synth_pause_disc,
          "PcPauseMenuView renders distinct Briefing/Loadout/Agency dossier tabs "
          "across CustomIpca, WCAG high_contrast, and VanillaDisc with clean bounds "
          "and intact disc_composed_rgba8 passthrough");
  }

  // 6h. Wave 56: VanillaCommandCenter agency_medals_line + sub_view_tab_hint
  //     (bit-exact empty baseline and non-overlapping header-margin placement).
  {
    VanillaCommandCenterViewData cc_w56_base = cc_fnt_data;
    cc_w56_base.agency_rank_label = "R4 SENIOR AGENT";
    cc_w56_base.campaign_stats_line = "08/18 CLEARED  BEST 16:40  SCORE 6200";
    const auto cc_w56_def = render_cc(cc_w56_base);

    VanillaCommandCenterViewData cc_w56_empty = cc_w56_base;
    cc_w56_empty.agency_medals_line = "";
    cc_w56_empty.sub_view_tab_hint = "";
    const auto cc_w56_emp = render_cc(cc_w56_empty);
    Check(cc_w56_emp == cc_w56_def,
          "RasterizeVanillaCommandCenterRgba8 keeps empty agency_medals_line and sub_view_tab_hint bit-exact");

    VanillaCommandCenterViewData cc_w56_med = cc_w56_base;
    cc_w56_med.agency_medals_line =
        "MEDALS: 4/6  [FIRST DEPLOY, FIELD VETERAN, SENIOR AGENT, SHARPSHOOTER]";
    const auto cc_med_px = render_cc(cc_w56_med);

    VanillaCommandCenterViewData cc_w56_tab = cc_w56_base;
    cc_w56_tab.sub_view_tab_hint = "[A/D] VIEW: BRIEFING (2/4)";
    const auto cc_tab_px = render_cc(cc_w56_tab);

    VanillaCommandCenterViewData cc_w56_both = cc_w56_med;
    cc_w56_both.sub_view_tab_hint = cc_w56_tab.sub_view_tab_hint;
    const auto cc_both_px = render_cc(cc_w56_both);

    bool trail_ok = true;
    for (std::size_t i = kCcBytes; i < kCcBytes + kTrailBytes; ++i) {
      if (cc_both_px[i] != 0xA5U) {
        trail_ok = false;
        break;
      }
    }
    Check(trail_ok && cc_med_px != cc_w56_def && cc_tab_px != cc_w56_def &&
              cc_both_px != cc_med_px && cc_both_px != cc_tab_px &&
              RegionDifferenceBytes(cc_w56_def, cc_med_px, kCcW, 316U, 90U, 304U, 16U) > 200U &&
              RegionDifferenceBytes(cc_w56_def, cc_tab_px, kCcW, 22U, 90U, 270U, 16U) > 150U &&
              RegionDifferenceBytes(cc_w56_def, cc_both_px, kCcW, 120U, 134U, 400U, 220U) == 0U,
          "RasterizeVanillaCommandCenterRgba8 renders medals and sub_view_tab_hint cleanly without touching centered 6-row menu");

    // 6i. Wave 59: VanillaCommandCenter structured sub-view card (bit-exact empty baseline,
    //     non-overlapping header/footer preservation for 8-row Ranks / Briefing / Dossier).
    VanillaCommandCenterViewData cc_w59_empty = cc_w56_base;
    cc_w59_empty.sub_view_heading = "";
    cc_w59_empty.sub_view_subheading = "";
    cc_w59_empty.sub_view_line_count = 0U;
    Check(render_cc(cc_w59_empty) == cc_w56_def,
          "RasterizeVanillaCommandCenterRgba8 keeps empty sub-view fields bit-exact");

    VanillaCommandCenterViewData cc_w59_ranks = cc_w56_base;
    cc_w59_ranks.sub_view_heading = "AGENCY RANK LADDER";
    cc_w59_ranks.sub_view_subheading = "R4 SENIOR AGENT";
    cc_w59_ranks.sub_view_lines = {{
        "R1 RECRUIT              0/18  [EARNED]",
        "R2 FIELD AGENT          2/18  [EARNED]",
        "R3 FIELD OFFICER        5/18  [EARNED]",
        "> R4 SENIOR AGENT       8/18  [CURRENT]",
        "R5 INTELLIGENCE OFFICER 11/18 [LOCKED]",
        "R6 LEAD OPERATIVE       14/18 [LOCKED]",
        "R7 FIELD SUPERVISOR     16/18 [LOCKED]",
        "R8 IPCA DIRECTOR        18/18 [LOCKED]",
    }};
    cc_w59_ranks.sub_view_line_count = 8U;
    const auto cc_ranks_px = render_cc(cc_w59_ranks);
    bool ranks_trail_ok = true;
    for (std::size_t i = kCcBytes; i < kCcBytes + kTrailBytes; ++i) {
      if (cc_ranks_px[i] != 0xA5U) {
        ranks_trail_ok = false;
        break;
      }
    }
    Check(ranks_trail_ok && cc_ranks_px != cc_w56_def &&
              RegionDifferenceBytes(cc_w56_def, cc_ranks_px, kCcW, 22U, 112U, 596U, 276U) > 10'000U &&
              RegionDifferenceBytes(cc_w56_def, cc_ranks_px, kCcW, 0U, 0U, kCcW, 108U) == 0U &&
              RegionDifferenceBytes(cc_w56_def, cc_ranks_px, kCcW, 0U, 396U, kCcW, kCcH - 396U) == 0U,
          "RasterizeVanillaCommandCenterRgba8 renders 8-row sub-view card cleanly without touching header or footer");
  }

  // 6j. Wave 59: Pause 3:LOADOUT [PREVIEW] badge, R EQMODIFY ballistics, and tab footer hints
  //     across CustomIpca, WCAG high_contrast, and unmounted VanillaDisc.
  {
    PcPauseMenuViewData load_base = pause;
    load_base.dossier.dossier_tab = 2U;
    load_base.dossier.active_slot_label = "PRIMARY";
    load_base.dossier.weapon_class_label = "MARKSMAN";
    load_base.dossier.weapon_curve_from_gun = true;
    load_base.dossier.ammo_in_magazine = 8U;
    load_base.dossier.ammo_reserve = 40U;
    load_base.dossier.weapon_rpm = 180U;
    load_base.dossier.weapon_damage = 58U;
    load_base.dossier.weapon_range_m = 520U;
    load_base.dossier.weapon_reload_ms = 1450U;

    const auto check_loadout_style = [&](PcPauseMenuViewData tmpl,
                                         const std::string_view style_name) {
      const auto setup_live = render_pause(tmpl);

      PcPauseMenuViewData setup_preview = tmpl;
      setup_preview.dossier.is_slot_preview = true;
      setup_preview.dossier.active_slot_label = "SIDEARM";
      const auto setup_preview_px = render_pause(setup_preview);

      PcPauseMenuViewData modify_gun = tmpl;
      modify_gun.dossier.loadout_modify_subview = true;
      modify_gun.dossier.weapon_barrel_label = "MATCH LONG";
      modify_gun.dossier.weapon_spread_deg = 0.35F;
      const auto modify_gun_px = render_pause(modify_gun);

      PcPauseMenuViewData modify_def = modify_gun;
      modify_def.dossier.weapon_curve_from_gun = false;
      modify_def.dossier.weapon_barrel_label = "COMPACT";
      modify_def.dossier.weapon_spread_deg = 2.40F;
      const auto modify_def_px = render_pause(modify_def);

      PcPauseMenuViewData modify_preview = modify_gun;
      modify_preview.dossier.is_slot_preview = true;
      const auto modify_preview_px = render_pause(modify_preview);

      // Tab 0 & Tab 1 must stay bit-exact even when new Tab 2 fields are set.
      PcPauseMenuViewData t0_clean = tmpl;
      t0_clean.dossier.dossier_tab = 0U;
      PcPauseMenuViewData t0_with_new = modify_preview;
      t0_with_new.dossier.dossier_tab = 0U;
      PcPauseMenuViewData t1_clean = tmpl;
      t1_clean.dossier.dossier_tab = 1U;
      PcPauseMenuViewData t1_with_new = modify_preview;
      t1_with_new.dossier.dossier_tab = 1U;

      bool bounds_ok = true;
      if (!tmpl.vanilla_style) {
        const std::array<const std::vector<std::uint8_t> *, 3U> frames{
            &setup_preview_px, &modify_gun_px, &modify_preview_px};
        for (const auto *frame : frames) {
          const auto g_ref = PixelAtRgba8(*frame, kPauseW, 286U, 392U);
          const auto r_ref = PixelAtRgba8(*frame, kPauseW, 622U, 392U);
          for (std::uint32_t y = 74U; y <= 388U; ++y) {
            if (PixelAtRgba8(*frame, kPauseW, 286U, y) != g_ref ||
                PixelAtRgba8(*frame, kPauseW, 622U, y) != r_ref) {
              bounds_ok = false;
              break;
            }
          }
        }
      }

      // Footer hint changes between R: MODIFY (setup) and R: SETUP (modify).
      const std::size_t footer_diff =
          RegionDifferenceBytes(setup_live, modify_gun_px, kPauseW, 204U, 366U, 412U, 24U);

      Check(setup_preview_px != setup_live && modify_gun_px != setup_live &&
                modify_def_px != modify_gun_px &&
                modify_preview_px != modify_gun_px &&
                render_pause(t0_clean) == render_pause(t0_with_new) &&
                render_pause(t1_clean) == render_pause(t1_with_new) &&
                bounds_ok && footer_diff > 40U,
            std::string("PcPauseMenuView Tab 2 [PREVIEW] + EQMODIFY + footer hint parity in ") +
                std::string(style_name));
    };

    check_loadout_style(load_base, "CustomIpca");
    PcPauseMenuViewData load_hc = load_base;
    load_hc.high_contrast = true;
    check_loadout_style(load_hc, "WCAG high_contrast");
    PcPauseMenuViewData load_van = load_base;
    load_van.vanilla_style = true;
    load_van.vanilla_font = font_view;
    check_loadout_style(load_van, "VanillaDisc");
  }

  // 6k. Wave 59: VanillaDisc footer clearance (zero non-backdrop pixels in y >= 396)
  //     for Movie Browser, Save Slots, and MP Lobby + CustomIpca long-row / header safety.
  {
    constexpr std::uint32_t kPanelW = 640U;
    constexpr std::uint32_t kPanelH = 448U;
    constexpr std::size_t kPanelBytes = static_cast<std::size_t>(kPanelW) * kPanelH * 4U;

    const auto make_backdrop_ref = [&](const std::uint8_t base_alpha) {
      std::vector<std::uint8_t> ref(kPanelBytes, 0U);
      const auto surf = ipca_ui::MakeSurface(ref, kPanelW, kPanelH);
      vanilla_fnt_detail::DrawPs2DiscModalBackdropRgba8(
          surf, synth_disc_bg.data(), 64U, 48U, base_alpha, false);
      return ref;
    };

    const auto bg_ref_255 = make_backdrop_ref(255U);
    const auto bg_ref_236 = make_backdrop_ref(236U);

    // 1. Movie Browser VanillaDisc clearance (keyboard + gamepad, .FNT + fallback font).
    const std::array<PcMovieRow, 8U> full_movies{{
        {.label = "OPENING_BRIEFING_SEQ_01", .byte_size = 4'194'304ULL},
        {.label = "TORONTO_SECTOR_INSERTION", .byte_size = 2'097'152ULL},
        {.label = "MINSK_SAFEHOUSE_INTEL", .byte_size = 3'145'728ULL},
        {.label = "TOKYO_TOWER_INFILTRATION", .byte_size = 5'242'880ULL},
        {.label = "BELARUS_RAIL_EXTRACTION", .byte_size = 1'048'576ULL},
        {.label = "UKRAINE_HARBOR_APPROACH", .byte_size = 2'621'440ULL},
        {.label = "MYANMAR_RIVER_DEBRIEF", .byte_size = 1'572'864ULL},
        {.label = std::string_view("WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW"), .byte_size = 8'388'608ULL},
    }};
    VanillaDiscPanelStyle van_mov_nofont = van_modal_disc;
    van_mov_nofont.vanilla_font = {};
    for (const bool pad : {false, true}) {
      for (const VanillaDiscPanelStyle &st : {van_modal_disc, van_mov_nofont}) {
        std::vector<std::byte> buf(kPanelBytes, std::byte{0U});
        RasterizePcMovies(buf, full_movies, full_movies.size(), 2U,
                          "PLAYING BRIEFING ARCHIVE CLIP", TestBitmapGlyph, pad,
                          {}, false, st, false);
        const auto u8 = std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t *>(buf.data()), buf.size());
        Check(RegionDifferenceBytes(bg_ref_255, u8, kPanelW, 0U, 396U, kPanelW, kPanelH - 396U) == 0U,
              "PcMovieBrowser VanillaDisc keeps y >= 396 completely clear of retail backdrop glyphs");
      }
    }

    // 2. Save Slots VanillaDisc clearance (8 occupied slots, .FNT + fallback) + CustomIpca badge clamp.
    std::array<omega::persistence::PcSaveSlotSummary, omega::persistence::kMaxPcSaveSlots> slots8{};
    for (std::size_t i = 0U; i < slots8.size(); ++i) {
      slots8[i].occupied = true;
      slots8[i].label = "CAMPAIGN CHECKPOINT LONG LABEL";
      slots8[i].level_code = "TORONTO1";
      slots8[i].player_health = 92U;
      slots8[i].player_ammo = 120U;
      slots8[i].agent_name = "OMEGA_OPERATIVE";
      slots8[i].imported_from_ps2_card = (i % 2U) == 0U;
    }
    for (const bool use_fnt : {true, false}) {
      PcSaveSlotsRenderData sv{};
      sv.slots = slots8;
      sv.selected_slot = 7U;
      sv.status_line = "LONG STATUS LINE VERIFYING HEADER CLAMPING BEFORE BADGE";
      sv.active_agent_variant_index = (11U << 8U) | 11U;
      sv.vanilla_disc_style = true;
      sv.vanilla_font = use_fnt ? font_view : VanillaBitmapFontView{};
      sv.disc_backdrop_rgba8 = synth_disc_bg.data();
      sv.disc_backdrop_width = 64U;
      sv.disc_backdrop_height = 48U;
      std::vector<std::byte> sv_buf(kPanelBytes, std::byte{0U});
      RasterizePcSaveSlotsPanelRgba8(sv, sv_buf, TestBitmapGlyph);
      const auto u8 = std::span<const std::uint8_t>(
          reinterpret_cast<const std::uint8_t *>(sv_buf.data()), sv_buf.size());
      Check(RegionDifferenceBytes(bg_ref_236, u8, kPanelW, 0U, 396U, kPanelW, kPanelH - 396U) == 0U,
            "PcSaveSlotsPanel VanillaDisc keeps y >= 396 completely clear of retail backdrop glyphs");
    }
    {
      PcSaveSlotsRenderData sv_short{};
      sv_short.slots = slots8;
      sv_short.selected_slot = 0U;
      sv_short.status_line = "OK";
      sv_short.active_agent_variant_index = (11U << 8U) | 11U;
      PcSaveSlotsRenderData sv_long = sv_short;
      sv_long.status_line =
          "EXTREMELY LONG SAVE SLOT STATUS TEXT THAT MUST CLAMP BEFORE AGENT BADGE";
      std::vector<std::byte> short_px(kPanelBytes, std::byte{0U});
      std::vector<std::byte> long_px(kPanelBytes, std::byte{0U});
      RasterizePcSaveSlotsPanelRgba8(sv_short, short_px, TestBitmapGlyph);
      RasterizePcSaveSlotsPanelRgba8(sv_long, long_px, TestBitmapGlyph);
      const auto s_u8 = std::span<const std::uint8_t>(
          reinterpret_cast<const std::uint8_t *>(short_px.data()), short_px.size());
      const auto l_u8 = std::span<const std::uint8_t>(
          reinterpret_cast<const std::uint8_t *>(long_px.data()), long_px.size());
      // Badge & subtitle-right region (x=480..614, y=22..58) stays untouched by long subtitle.
      Check(RegionDifferenceBytes(s_u8, l_u8, kPanelW, 480U, 22U, 134U, 36U) == 0U &&
                PixelAtRgba8(l_u8, kPanelW, 0U, 0U) ==
                    std::array<std::uint8_t, 4U>{8U, 16U, 29U, 216U},
            "PcSaveSlotsPanel CustomIpca clamps header subtitle before AGENT badge and preserves (0,0)");
    }

    // 3. MP Lobby VanillaDisc clearance (menu + live session, .FNT + fallback).
    for (const bool in_session : {false, true}) {
      for (const bool use_fnt : {true, false}) {
        PcMpLobbyRenderData mp{};
        mp.in_session = in_session;
        mp.is_host = true;
        mp.bound_port = 33333U;
        mp.status_line = "CLEAN-ROOM UDP SESSION ACTIVE";
        mp.lobby.state = omega::multiplayer::MpSessionState::Lobby;
        mp.lobby.phase = omega::multiplayer::MpLobbyPhase::Lobby;
        mp.lobby.connected_count = 1U;
        mp.lobby.can_start_match = true;
        mp.lobby.slots[0U].occupied = true;
        mp.lobby.slots[0U].ready = true;
        mp.lobby.slots[0U].is_host = true;
        mp.vanilla_disc_style = true;
        mp.vanilla_font = use_fnt ? font_view : VanillaBitmapFontView{};
        mp.disc_backdrop_rgba8 = synth_disc_bg.data();
        mp.disc_backdrop_width = 64U;
        mp.disc_backdrop_height = 48U;
        std::vector<std::byte> mp_buf(kPanelBytes, std::byte{0U});
        RasterizePcMpLobby(mp_buf, mp, TestBitmapGlyph);
        const auto u8 = std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t *>(mp_buf.data()), mp_buf.size());
        Check(RegionDifferenceBytes(bg_ref_255, u8, kPanelW, 0U, 396U, kPanelW, kPanelH - 396U) == 0U,
              "PcMpLobbyPanel VanillaDisc keeps y >= 396 completely clear of retail backdrop glyphs");
      }
    }
  }
}

void TestWave60MouseHitAtParity() {
  using namespace omega::app;
  const float kNaN = std::numeric_limits<float>::quiet_NaN();
  const float kInf = std::numeric_limits<float>::infinity();

  // 1. PcPauseMenuHitAt: Main (CustomIpca & VanillaDisc), Dossier tabs, Tab 2 Q/E/R,
  //    ToggleUiStyle, MissionSelect scroll offset, disc_composed, and OOB/non-finite guards.
  {
    const PcPauseMenuHitLayout custom_main{
        .mode = PcPauseMenuMode::Main,
        .dossier_available = true,
        .dossier_tab = 2U,
        .vanilla_disc_layout = false,
        .disc_composed = false,
    };
    const PcPauseMenuHitResult kNone{};
    Check(PcPauseMenuHitAt(-1.0F, 100.0F, custom_main) == kNone &&
              PcPauseMenuHitAt(640.0F, 100.0F, custom_main) == kNone &&
              PcPauseMenuHitAt(100.0F, -0.5F, custom_main) == kNone &&
              PcPauseMenuHitAt(100.0F, 448.0F, custom_main) == kNone &&
              PcPauseMenuHitAt(kNaN, 100.0F, custom_main) == kNone &&
              PcPauseMenuHitAt(100.0F, kInf, custom_main) == kNone,
          "PcPauseMenuHitAt rejects out-of-bounds and non-finite coordinates");

    bool custom_opts_ok = true;
    for (std::size_t i = 0U; i < static_cast<std::size_t>(PcPauseMenuOption::Count); ++i) {
      const auto hit = PcPauseMenuHitAt(120.0F, 74.0F + static_cast<float>(i) * 39.0F + 17.0F,
                                        custom_main);
      if (hit != PcPauseMenuHitResult{PcPauseMenuHitKind::MainOption, i})
        custom_opts_ok = false;
    }
    bool custom_tabs_ok = true;
    for (std::size_t ti = 0U; ti < 4U; ++ti) {
      const auto hit = PcPauseMenuHitAt(298.0F + static_cast<float>(ti) * 79.0F + 37.5F, 88.0F,
                                        custom_main);
      if (hit != PcPauseMenuHitResult{PcPauseMenuHitKind::DossierTab, ti})
        custom_tabs_ok = false;
    }
    PcPauseMenuHitLayout custom_tab0 = custom_main;
    custom_tab0.dossier_tab = 0U;
    PcPauseMenuHitLayout custom_no_dossier = custom_main;
    custom_no_dossier.dossier_available = false;
    Check(custom_opts_ok && custom_tabs_ok &&
              PcPauseMenuHitAt(286.0F, 90.0F, custom_main) == kNone &&
              PcPauseMenuHitAt(388.0F, 376.0F, custom_main) ==
                  PcPauseMenuHitResult{PcPauseMenuHitKind::LoadoutSlotPrev, 0U} &&
              PcPauseMenuHitAt(420.0F, 376.0F, custom_main) ==
                  PcPauseMenuHitResult{PcPauseMenuHitKind::LoadoutSlotNext, 0U} &&
              PcPauseMenuHitAt(500.0F, 376.0F, custom_main) ==
                  PcPauseMenuHitResult{PcPauseMenuHitKind::LoadoutToggleModify, 0U} &&
              PcPauseMenuHitAt(500.0F, 376.0F, custom_tab0) == kNone &&
              PcPauseMenuHitAt(420.0F, 412.0F, custom_main) ==
                  PcPauseMenuHitResult{PcPauseMenuHitKind::ToggleUiStyle, 0U} &&
              PcPauseMenuHitAt(605.0F, 412.0F, custom_main) == kNone &&
              PcPauseMenuHitAt(400.0F, 90.0F, custom_no_dossier) ==
                  PcPauseMenuHitResult{PcPauseMenuHitKind::MainOption, 0U},
          "PcPauseMenuHitAt matches CustomIpca MainOptions, 4 DossierTabs, Tab 2 Q/E/R, "
          "ToggleUiStyle, and wide-row fallback when dossier is unavailable");

    const PcPauseMenuHitLayout van_main{
        .mode = PcPauseMenuMode::Main,
        .dossier_available = true,
        .dossier_tab = 2U,
        .vanilla_disc_layout = true,
        .disc_composed = false,
    };
    bool van_opts_ok = true;
    for (std::size_t i = 0U; i < static_cast<std::size_t>(PcPauseMenuOption::Count); ++i) {
      const auto hit = PcPauseMenuHitAt(100.0F, 52.0F + static_cast<float>(i) * 36.5F + 5.0F,
                                        van_main);
      if (hit != PcPauseMenuHitResult{PcPauseMenuHitKind::MainOption, i})
        van_opts_ok = false;
    }
    bool van_tabs_ok = true;
    for (std::size_t ti = 0U; ti < 4U; ++ti) {
      const auto hit = PcPauseMenuHitAt(204.0F + static_cast<float>(ti) * 104.0F + 50.0F, 54.0F,
                                        van_main);
      if (hit != PcPauseMenuHitResult{PcPauseMenuHitKind::DossierTab, ti})
        van_tabs_ok = false;
    }
    PcPauseMenuHitLayout van_disc_sub = van_main;
    van_disc_sub.disc_composed = true;
    Check(van_opts_ok && van_tabs_ok &&
              PcPauseMenuHitAt(320.0F, 380.0F, van_main) ==
                  PcPauseMenuHitResult{PcPauseMenuHitKind::LoadoutSlotPrev, 0U} &&
              PcPauseMenuHitAt(375.0F, 380.0F, van_main) ==
                  PcPauseMenuHitResult{PcPauseMenuHitKind::LoadoutSlotNext, 0U} &&
              PcPauseMenuHitAt(450.0F, 380.0F, van_main) ==
                  PcPauseMenuHitResult{PcPauseMenuHitKind::LoadoutToggleModify, 0U} &&
              PcPauseMenuHitAt(490.0F, 412.0F, van_main) ==
                  PcPauseMenuHitResult{PcPauseMenuHitKind::ToggleUiStyle, 0U} &&
              PcPauseMenuHitAt(100.0F, 57.0F, van_disc_sub) == kNone &&
              PcPauseMenuHitAt(400.0F, 400.0F, van_disc_sub) ==
                  PcPauseMenuHitResult{PcPauseMenuHitKind::LoadoutToggleModify, 0U},
          "PcPauseMenuHitAt matches VanillaDisc MainOptions, 4 DossierTabs, Tab 2 Q/E/R, "
          "ToggleUiStyle, and disc_composed full-screen sub-view gating");

    // MissionSelect scroll_offset mapping in both CustomIpca and VanillaDisc + ViewData overload.
    const PcPauseMenuHitLayout custom_ms{
        .mode = PcPauseMenuMode::MissionSelect,
        .vanilla_disc_layout = false,
        .mission_count = 18U,
        .mission_scroll_offset = 6U,
    };
    const PcPauseMenuHitLayout van_ms{
        .mode = PcPauseMenuMode::MissionSelect,
        .vanilla_disc_layout = true,
        .mission_count = 18U,
        .mission_scroll_offset = 6U,
    };
    bool ms_rows_ok = true;
    for (std::size_t row = 0U; row < pc_pause_menu_detail::kVisibleMissionRows; ++row) {
      if (PcPauseMenuHitAt(300.0F, 74.0F + static_cast<float>(row) * 31.0F + 14.0F, custom_ms) !=
          PcPauseMenuHitResult{PcPauseMenuHitKind::MissionRow, 6U + row})
        ms_rows_ok = false;
      if (PcPauseMenuHitAt(300.0F, 54.0F + static_cast<float>(row) * 33.0F + 8.0F, van_ms) !=
          PcPauseMenuHitResult{PcPauseMenuHitKind::MissionRow, 6U + row})
        ms_rows_ok = false;
    }
    std::array<PcPauseMissionEntry, 18U> ms_entries{};
    PcPauseMenuViewData ms_view{};
    ms_view.mode = PcPauseMenuMode::MissionSelect;
    ms_view.missions = ms_entries;
    ms_view.selected_mission_index = 11U; // half=5 -> scroll_offset = 11 - 5 = 6
    Check(ms_rows_ok &&
              PcPauseMenuHitAt(300.0F, 88.0F, ms_view) ==
                  PcPauseMenuHitResult{PcPauseMenuHitKind::MissionRow, 6U} &&
              PcPauseMenuHitAt(300.0F, 88.0F,
                               PcPauseMenuHitLayout{.mode = PcPauseMenuMode::MissionSelect,
                                                    .mission_count = 0U}) == kNone,
          "PcPauseMenuHitAt maps MissionSelect rows with scroll_offset in CustomIpca & VanillaDisc");
  }

  // 2. PcSaveSlotsHitAt: Slot 1..8 rows + AGENT badge in CustomIpca vs VanillaDisc + OOB guards.
  {
    const PcSaveSlotsHitResult kNone{};
    Check(PcSaveSlotsHitAt(-1.0F, 100.0F, false) == kNone &&
              PcSaveSlotsHitAt(640.0F, 100.0F, true) == kNone &&
              PcSaveSlotsHitAt(100.0F, 448.0F, false) == kNone &&
              PcSaveSlotsHitAt(kNaN, 100.0F, false) == kNone &&
              PcSaveSlotsHitAt(100.0F, kInf, true) == kNone,
          "PcSaveSlotsHitAt rejects out-of-bounds and non-finite coordinates");

    bool custom_slots_ok = true;
    bool van_slots_ok = true;
    for (std::size_t i = 0U; i < omega::persistence::kMaxPcSaveSlots; ++i) {
      if (PcSaveSlotsHitAt(320.0F, 74.0F + static_cast<float>(i) * 39.5F + 17.0F, false) !=
          PcSaveSlotsHitResult{PcSaveSlotsHitKind::SlotRow, i})
        custom_slots_ok = false;
      if (PcSaveSlotsHitAt(320.0F, 68.0F + static_cast<float>(i) * 37.0F + 15.0F, true) !=
          PcSaveSlotsHitResult{PcSaveSlotsHitKind::SlotRow, i})
        van_slots_ok = false;
    }
    Check(custom_slots_ok && van_slots_ok &&
              PcSaveSlotsHitAt(550.0F, 33.0F, false) ==
                  PcSaveSlotsHitResult{PcSaveSlotsHitKind::AgentBadge, 0U} &&
              PcSaveSlotsHitAt(550.0F, 28.0F, true) ==
                  PcSaveSlotsHitResult{PcSaveSlotsHitKind::AgentBadge, 0U} &&
              // Layout offset proof: y=365 hits Slot 7 in CustomIpca (350.5..384.5), None in VanillaDisc (ends 357).
              PcSaveSlotsHitAt(320.0F, 365.0F, false) ==
                  PcSaveSlotsHitResult{PcSaveSlotsHitKind::SlotRow, 7U} &&
              PcSaveSlotsHitAt(320.0F, 365.0F, true) == kNone &&
              PcSaveSlotsHitAt(320.0F, 405.0F, true) == kNone,
          "PcSaveSlotsHitAt matches Slot 1..8 stride offsets and AGENT badge across CustomIpca & VanillaDisc");
  }

  // 3. PcDebriefHitAt: TabSummary / TabObjectives + NextMission / ReplayMission / ReturnBriefing
  //    with has_next_mission gating in both CustomIpca and VanillaDisc + OOB guards.
  {
    const PcDebriefHitResult kNone{};
    Check(PcDebriefHitAt(-1.0F, 200.0F, true, false) == kNone &&
              PcDebriefHitAt(640.0F, 200.0F, true, true) == kNone &&
              PcDebriefHitAt(200.0F, 448.0F, false, false) == kNone &&
              PcDebriefHitAt(kNaN, 200.0F, true, false) == kNone &&
              PcDebriefHitAt(200.0F, -kInf, true, true) == kNone,
          "PcDebriefHitAt rejects out-of-bounds and non-finite coordinates");

    // CustomIpca header tabs & footer actions (with and without next mission).
    Check(PcDebriefHitAt(460.0F, 56.0F, true, false) ==
                  PcDebriefHitResult{PcDebriefHitKind::TabSummary} &&
              PcDebriefHitAt(560.0F, 56.0F, true, false) ==
                  PcDebriefHitResult{PcDebriefHitKind::TabObjectives} &&
              PcDebriefHitAt(517.0F, 56.0F, true, false) == kNone &&
              PcDebriefHitAt(175.0F, 390.0F, true, false) ==
                  PcDebriefHitResult{PcDebriefHitKind::NextMission} &&
              PcDebriefHitAt(263.0F, 390.0F, true, false) ==
                  PcDebriefHitResult{PcDebriefHitKind::ReplayMission} &&
              PcDebriefHitAt(358.0F, 390.0F, true, false) ==
                  PcDebriefHitResult{PcDebriefHitKind::ReturnBriefing} &&
              PcDebriefHitAt(190.0F, 390.0F, false, false) ==
                  PcDebriefHitResult{PcDebriefHitKind::ReturnBriefing} &&
              PcDebriefHitAt(292.0F, 390.0F, false, false) ==
                  PcDebriefHitResult{PcDebriefHitKind::ReplayMission} &&
              PcDebriefHitAt(386.0F, 390.0F, false, false) ==
                  PcDebriefHitResult{PcDebriefHitKind::ReturnBriefing},
          "PcDebriefHitAt matches CustomIpca tabs, footer actions, and has_next_mission gating");

    // VanillaDisc header tabs & centered footer actions (with and without next mission).
    Check(PcDebriefHitAt(430.0F, 78.0F, true, true) ==
                  PcDebriefHitResult{PcDebriefHitKind::TabSummary} &&
              PcDebriefHitAt(550.0F, 78.0F, true, true) ==
                  PcDebriefHitResult{PcDebriefHitKind::TabObjectives} &&
              PcDebriefHitAt(430.0F, 56.0F, true, true) == kNone &&
              PcDebriefHitAt(255.0F, 396.0F, true, true) ==
                  PcDebriefHitResult{PcDebriefHitKind::NextMission} &&
              PcDebriefHitAt(361.0F, 396.0F, true, true) ==
                  PcDebriefHitResult{PcDebriefHitKind::ReplayMission} &&
              PcDebriefHitAt(474.0F, 396.0F, true, true) ==
                  PcDebriefHitResult{PcDebriefHitKind::ReturnBriefing} &&
              PcDebriefHitAt(255.0F, 396.0F, false, true) ==
                  PcDebriefHitResult{PcDebriefHitKind::ReturnBriefing} &&
              PcDebriefHitAt(376.0F, 396.0F, false, true) ==
                  PcDebriefHitResult{PcDebriefHitKind::ReplayMission} &&
              PcDebriefHitAt(489.0F, 396.0F, false, true) ==
                  PcDebriefHitResult{PcDebriefHitKind::ReturnBriefing},
          "PcDebriefHitAt matches VanillaDisc tabs, centered footer actions, and has_next_mission gating");
  }
}

void TestWave61PauseTab0HeaderBar() {
  using namespace omega::app;
  constexpr std::uint32_t kW = kPcPauseMenuWidth;
  constexpr std::uint32_t kH = kPcPauseMenuHeight;
  constexpr std::size_t kBytes = static_cast<std::size_t>(kW) * kH * 4U;

  const auto render = [&](const PcPauseMenuViewData &d) {
    std::vector<std::uint8_t> buf(kBytes, 0U);
    RasterizePcPauseMenuRgba8(buf, kW, kH, d, TestBitmapGlyph);
    return buf;
  };

  PcPauseMenuViewData base{};
  base.active_level_code = "TORONTO1";
  base.graphics_preset_label = "ENHANCED PC";
  base.dossier.available = true;
  base.dossier.dossier_tab = 0U;
  base.dossier.stage_index = 1U;
  base.dossier.stage_total = 3U;
  base.dossier.stage_label = "PERIMETER ACCESS";
  base.dossier.objectives_completed = 1U;
  base.dossier.objectives_total = 3U;
  base.dossier.health_percent = 90U;
  base.dossier.armor_percent = 75U;

  // 1. CustomIpca & WCAG high_contrast Tab 0 renders all 4 clickable tab pills
  //    aligned 1:1 with PcPauseMenuHitAt and highlights 1:OBJ cleanly.
  for (const bool hc : {false, true}) {
    PcPauseMenuViewData t0 = base;
    t0.high_contrast = hc;
    PcPauseMenuViewData t1 = t0;
    t1.dossier.dossier_tab = 1U;
    const auto f0 = render(t0);
    const auto f1 = render(t1);

    bool all_tabs_hit_and_nonempty = true;
    for (std::uint32_t ti = 0U; ti < 4U; ++ti) {
      const std::uint32_t tx = 298U + ti * 79U;
      const auto hit = PcPauseMenuHitAt(static_cast<float>(tx) + 37.5F, 88.0F, t0);
      if (hit != PcPauseMenuHitResult{PcPauseMenuHitKind::DossierTab, ti})
        all_tabs_hit_and_nonempty = false;
      if (CountDistinctPixelsInRegion(f0, kW, tx + 2U, 80U, 71U, 16U) <= 12U)
        all_tabs_hit_and_nonempty = false;
    }

    const std::size_t tab0_active_diff =
        RegionDifferenceBytes(f0, f1, kW, 298U, 79U, 75U, 18U);
    const std::size_t tab1_active_diff =
        RegionDifferenceBytes(f0, f1, kW, 377U, 79U, 75U, 18U);
    const auto tab0_bg = PixelAtRgba8(f0, kW, 302U, 81U);
    const auto tab1_bg = PixelAtRgba8(f0, kW, 381U, 81U);
    const bool highlight_distinct = hc
        ? (tab0_bg[0U] == 255U && tab0_bg[1U] == 255U && tab0_bg[2U] == 0U &&
           tab1_bg[0U] < 40U && tab1_bg[1U] < 40U && tab1_bg[2U] < 40U)
        : (tab0_bg[2U] > tab1_bg[2U] + 25U && tab0_bg[1U] > tab1_bg[1U] + 15U);

    const auto g_ref = PixelAtRgba8(f0, kW, 286U, 392U);
    const auto r_ref = PixelAtRgba8(f0, kW, 622U, 392U);
    bool bounds_clean = true;
    for (std::uint32_t y = 74U; y <= 388U; ++y) {
      if (PixelAtRgba8(f0, kW, 286U, y) != g_ref ||
          PixelAtRgba8(f0, kW, 622U, y) != r_ref) {
        bounds_clean = false;
        break;
      }
    }

    Check(all_tabs_hit_and_nonempty && tab0_active_diff > 100U &&
              tab1_active_diff > 100U && highlight_distinct && bounds_clean,
          hc ? "Pause Tab 0 renders always-visible 4-tab bar aligned with PcPauseMenuHitAt in WCAG high_contrast"
             : "Pause Tab 0 renders always-visible 4-tab bar aligned with PcPauseMenuHitAt in CustomIpca");
  }

  // 2. Unmounted VanillaDisc Tab 0 renders the 4-tab strip at y=46..62.5 matching PcPauseMenuHitAt,
  //    while dossier.available==false preserves the standby header without tab pills.
  {
    PcPauseMenuViewData v0 = base;
    v0.vanilla_style = true;
    PcPauseMenuViewData v1 = v0;
    v1.dossier.dossier_tab = 1U;
    PcPauseMenuViewData v_standby = v0;
    v_standby.dossier.available = false;

    const auto fv0 = render(v0);
    const auto fv1 = render(v1);
    const auto fv_standby = render(v_standby);

    bool van_tabs_ok = true;
    for (std::uint32_t ti = 0U; ti < 4U; ++ti) {
      const std::uint32_t tx = 204U + ti * 104U;
      const auto hit = PcPauseMenuHitAt(static_cast<float>(tx) + 50.0F, 54.0F, v0);
      if (hit != PcPauseMenuHitResult{PcPauseMenuHitKind::DossierTab, ti})
        van_tabs_ok = false;
      if (CountDistinctPixelsInRegion(fv0, kW, tx + 2U, 47U, 96U, 15U) <= 12U)
        van_tabs_ok = false;
    }

    const std::size_t v_tab0_diff =
        RegionDifferenceBytes(fv0, fv1, kW, 204U, 46U, 100U, 17U);
    const std::size_t v_tab1_diff =
        RegionDifferenceBytes(fv0, fv1, kW, 308U, 46U, 100U, 17U);
    const std::size_t v_standby_hdr_diff =
        RegionDifferenceBytes(fv0, fv_standby, kW, 204U, 46U, 412U, 21U);
    const auto v_tab0_bg = PixelAtRgba8(fv0, kW, 208U, 48U);
    const auto v_tab1_bg = PixelAtRgba8(fv0, kW, 312U, 48U);
    Check(van_tabs_ok && v_tab0_diff > 100U && v_tab1_diff > 100U &&
              v_standby_hdr_diff > 500U &&
              v_tab0_bg[2U] > v_tab1_bg[2U] + 20U,
          "Pause Tab 0 renders always-visible 4-tab bar aligned with PcPauseMenuHitAt in unmounted VanillaDisc");
  }
}

void TestWave62HudStanceReloadReticleAndLevelDetailsVanillaParity() {
  using omega::app::EnhancedTacticalHudData;
  using omega::app::ExpandIndexedFontAtlasToRgba8;
  using omega::app::kAudioButtonHeight;
  using omega::app::kAudioButtonTop;
  using omega::app::kLevelAudioButtons;
  using omega::app::LevelAudioAction;
  using omega::app::LevelAudioHit;
  using omega::app::LevelAudioStatus;
  using omega::app::LevelDetailsData;
  using omega::app::LevelDetailsViewData;
  using omega::app::RasterizeEnhancedHudPanelRgba8;
  using omega::app::RasterizeLevelDetails;
  using omega::app::VanillaBitmapFontView;
  using omega::app::VanillaGlyphUvRect;

  constexpr std::uint32_t kW = 640U;
  constexpr std::uint32_t kH = 448U;
  constexpr std::size_t kBytes = static_cast<std::size_t>(kW) * kH * 4U;

  // Build a compact synthetic VanillaBitmapFontView covering ASCII 0x21..0x5A.
  constexpr std::uint32_t kAtlasW = 64U;
  constexpr std::uint32_t kAtlasH = 16U;
  std::vector<std::uint8_t> indices(static_cast<std::size_t>(kAtlasW) * kAtlasH, 0U);
  for (std::uint32_t cell = 0U; cell < 8U; ++cell) {
    const std::uint32_t x0 = cell * 8U;
    for (std::uint32_t gy = 1U; gy < 14U; ++gy) {
      for (std::uint32_t gx = 1U; gx < 7U; ++gx) {
        if (gx == 1U || gx == 6U || gy == 1U || gy == 13U ||
            ((gx + gy + cell) % 3U == 0U)) {
          indices[static_cast<std::size_t>(gy) * kAtlasW + (x0 + gx)] = 1U;
        }
      }
    }
  }
  const std::array<std::uint8_t, 8U> gs_palette{{
      0U,   0U,   0U,   0x00U,
      255U, 255U, 255U, 0x80U,
  }};
  std::vector<std::uint8_t> atlas_rgba;
  Check(ExpandIndexedFontAtlasToRgba8(kAtlasW, kAtlasH, indices, gs_palette, true,
                                      atlas_rgba),
        "Wave 62 synthetic VanillaBitmapFontView atlas builds cleanly");
  std::vector<VanillaGlyphUvRect> glyphs(0x5AU - 0x21U + 1U);
  for (std::size_t i = 0U; i < glyphs.size(); ++i) {
    const std::uint32_t cell = static_cast<std::uint32_t>(i % 8U);
    glyphs[i] = VanillaGlyphUvRect{
        .u_left = static_cast<float>(cell * 8U) / static_cast<float>(kAtlasW),
        .u_right = static_cast<float>((cell + 1U) * 8U) / static_cast<float>(kAtlasW),
        .v_top = 0.0F,
        .v_bottom = 14.0F / static_cast<float>(kAtlasH),
    };
  }
  const VanillaBitmapFontView font_view{
      .glyphs = glyphs,
      .space_advance_px = 6.0F,
      .atlas_rgba8 = atlas_rgba,
      .atlas_width = kAtlasW,
      .atlas_height = kAtlasH,
  };
  Check(font_view.valid(), "Wave 62 synthetic VanillaBitmapFontView is valid");

  // 1. EnhancedTacticalHudView: stance (CROUCH/COVER), reload bar, dynamic reticle spread,
  //    and VanillaDisc disc_composed_rgba8 overlay parity.
  const auto render_hud = [&](const EnhancedTacticalHudData &d) {
    std::vector<std::uint8_t> out(kBytes, 0U);
    RasterizeEnhancedHudPanelRgba8(out, kW, kH, d, TestBitmapGlyph);
    return out;
  };

  std::vector<std::uint8_t> synth_disc(kBytes, 0U);
  for (std::uint32_t y = 340U; y < 420U; ++y) {
    for (std::uint32_t x = 20U; x < 120U; ++x) {
      const std::size_t off = (static_cast<std::size_t>(y) * kW + x) * 4U;
      synth_disc[off + 0U] = 20U;
      synth_disc[off + 1U] = 80U;
      synth_disc[off + 2U] = 152U;
      synth_disc[off + 3U] = 255U;
    }
  }

  EnhancedTacticalHudData hud_base{};
  hud_base.health_percent = 88U;
  hud_base.armor_percent = 72U;
  hud_base.ammo_in_mag = 18U;
  hud_base.ammo_reserve = 120U;
  hud_base.weapon_label = "M16A2";
  hud_base.aiming = false;
  hud_base.in_cover = false;

  const auto check_hud_mode = [&](EnhancedTacticalHudData tmpl,
                                  const bool disc_backed,
                                  const std::string_view mode_name) {
    // Default new fields must match explicit zero/false defaults bit-exact.
    EnhancedTacticalHudData exp_def = tmpl;
    exp_def.crouching = false;
    exp_def.reloading = false;
    exp_def.reload_progress = 0.0F;
    exp_def.reticle_spread_px = 0.0F;
    const auto f_base = render_hud(tmpl);
    const auto f_exp_def = render_hud(exp_def);
    Check(f_base == f_exp_def && (!disc_backed || f_base == synth_disc),
          std::string("Wave 62 HUD default fields stay bit-exact in ") +
              std::string(mode_name));

    // Stance pill: CROUCH vs COVER inside y=374..393, zero bleed into y>=398 or radar/weapon corners.
    EnhancedTacticalHudData d_crouch = tmpl;
    d_crouch.crouching = true;
    d_crouch.in_cover = false;
    EnhancedTacticalHudData d_cover = d_crouch;
    d_cover.in_cover = true;
    const auto f_crouch = render_hud(d_crouch);
    const auto f_cover = render_hud(d_cover);
    const std::size_t stance_diff_base =
        RegionDifferenceBytes(f_base, f_crouch, kW, 364U, 374U, 80U, 20U);
    const std::size_t stance_diff_cover =
        RegionDifferenceBytes(f_crouch, f_cover, kW, 364U, 374U, 80U, 20U);
    const std::size_t stance_bottom_bleed =
        RegionDifferenceBytes(f_base, f_crouch, kW, 0U, 398U, kW, kH - 398U);
    const std::size_t stance_radar_bleed =
        RegionDifferenceBytes(f_base, f_crouch, kW, 0U, 300U, 140U, 148U);
    const std::size_t stance_weapon_bleed =
        RegionDifferenceBytes(f_base, f_crouch, kW, 450U, 300U, 190U, 148U);
    const bool hand_area_clear =
        RegionDifferenceBytes(f_base, f_crouch, kW, 280U, 374U, 80U, 20U) == 0U &&
        RegionDifferenceBytes(f_base, f_cover, kW, 280U, 374U, 80U, 20U) == 0U;
    Check(hand_area_clear && stance_diff_base > 300U && stance_diff_cover > 80U &&
              stance_bottom_bleed == 0U && stance_radar_bleed == 0U &&
              stance_weapon_bleed == 0U,
          std::string("Wave 62 HUD CROUCH/COVER stance pill renders cleanly above y=398 in ") +
              std::string(mode_name));

    // Live reload progress bar inside y=350..372, fills monotonically from 0.25 to 0.85.
    EnhancedTacticalHudData d_rel25 = tmpl;
    d_rel25.reloading = true;
    d_rel25.reload_progress = 0.25F;
    EnhancedTacticalHudData d_rel85 = d_rel25;
    d_rel85.reload_progress = 0.85F;
    const auto f_rel25 = render_hud(d_rel25);
    const auto f_rel85 = render_hud(d_rel85);
    const std::size_t rel_diff_base =
        RegionDifferenceBytes(f_base, f_rel25, kW, 250U, 350U, 140U, 22U);
    const std::size_t rel_diff_prog =
        RegionDifferenceBytes(f_rel25, f_rel85, kW, 250U, 360U, 140U, 10U);
    const std::size_t rel_bottom_bleed =
        RegionDifferenceBytes(f_base, f_rel85, kW, 0U, 398U, kW, kH - 398U);
    Check(rel_diff_base > 500U && rel_diff_prog > 80U && rel_bottom_bleed == 0U,
          std::string("Wave 62 HUD reload progress bar scales from 25% to 85% cleanly in ") +
              std::string(mode_name));

    // Dynamic reticle spread: spread=0 stays tight (inner=4..outer=14); spread=8 expands outward (12..22).
    EnhancedTacticalHudData d_ret0 = tmpl;
    d_ret0.aiming = true;
    d_ret0.reticle_spread_px = 0.0F;
    EnhancedTacticalHudData d_ret8 = d_ret0;
    d_ret8.reticle_spread_px = 8.0F;
    const auto f_ret0 = render_hud(d_ret0);
    const auto f_ret8 = render_hud(d_ret8);
    const auto px_outer_ret0 = PixelAtRgba8(f_ret0, kW, 301U, 224U);
    const auto px_outer_ret8 = PixelAtRgba8(f_ret8, kW, 301U, 224U);
    const std::size_t ret_diff =
        RegionDifferenceBytes(f_ret0, f_ret8, kW, 290U, 194U, 60U, 60U);
    Check(RegionDifferenceBytes(f_base, f_ret0, kW, 300U, 204U, 40U, 40U) > 100U &&
              ret_diff > 100U && px_outer_ret0[3U] == 0U && px_outer_ret8[3U] > 100U,
          std::string("Wave 62 HUD reticle expands outward with reticle_spread_px in ") +
              std::string(mode_name));

    // Hit marker renders over center reticle region (including disc_composed_rgba8 VanillaDisc).
    EnhancedTacticalHudData d_hit = d_ret0;
    d_hit.hit_marker_active = true;
    const auto f_hit = render_hud(d_hit);
    Check(RegionDifferenceBytes(f_ret0, f_hit, kW, 306U, 210U, 28U, 28U) > 100U,
          std::string("Wave 62 HUD hit marker renders cleanly in ") +
              std::string(mode_name));
  };

  check_hud_mode(hud_base, false, "CustomIpca");
  EnhancedTacticalHudData hud_hc = hud_base;
  hud_hc.high_contrast = true;
  check_hud_mode(hud_hc, false, "WCAG high_contrast");
  EnhancedTacticalHudData hud_van = hud_base;
  hud_van.vanilla_style = true;
  hud_van.vanilla_font = font_view;
  check_hud_mode(hud_van, false, "VanillaDisc procedural");
  EnhancedTacticalHudData hud_disc = hud_van;
  hud_disc.disc_composed_rgba8 = synth_disc;
  check_hud_mode(hud_disc, true, "VanillaDisc disc_composed_rgba8");

  // 2. LevelDetailsView: VanillaDisc midnight-teal PS2 PDA theme + non_sandbox_mode key hints +
  //    LevelAudioHit button alignment + WCAG high_contrast precedence.
  static_assert(std::is_same_v<LevelDetailsViewData, LevelDetailsData>,
                "LevelDetailsViewData alias matches LevelDetailsData");

  const auto render_ld = [&](const LevelDetailsData &d) {
    std::vector<std::byte> raw(kBytes, std::byte{0U});
    RasterizeLevelDetails(raw, d, TestBitmapGlyph);
    std::vector<std::uint8_t> out(kBytes, 0U);
    for (std::size_t i = 0U; i < kBytes; ++i)
      out[i] = static_cast<std::uint8_t>(raw[i]);
    return out;
  };
  const auto is_opaque_u8 = [&](const std::vector<std::uint8_t> &px) noexcept {
    if (px.size() != kBytes)
      return false;
    for (std::size_t off = 3U; off < px.size(); off += 4U) {
      if (px[off] != 255U)
        return false;
    }
    return true;
  };

  LevelDetailsData ld_base{};
  ld_base.level = "TORONTO1";
  ld_base.visual = true;
  ld_base.drawn = 18U;
  ld_base.spatial = 24U;
  ld_base.shared = 4U;
  ld_base.triangles = 14200U;
  ld_base.textures = 64U;
  ld_base.requested_textures = 64U;
  ld_base.mip_levels = 5U;
  ld_base.total_meshes = 92U;
  ld_base.audio_examined = 40U;
  ld_base.audio_eligible = 12U;
  ld_base.audio_bound = 12U;
  ld_base.preview_count = 3U;
  ld_base.preview_selected = 1U;
  ld_base.preview_status = LevelAudioStatus::Ready;
  ld_base.models_available = true;
  ld_base.skm = 11U;
  ld_base.ska = 16U;
  ld_base.skas = 6U;
  ld_base.skl = 11U;
  ld_base.manifest_objectives = true;

  LevelDetailsData ld_explicit_def = ld_base;
  ld_explicit_def.vanilla_style = false;
  ld_explicit_def.non_sandbox_mode = false;
  ld_explicit_def.vanilla_font = {};

  const auto f_ld_custom = render_ld(ld_base);
  const auto f_ld_def = render_ld(ld_explicit_def);
  Check(f_ld_custom == f_ld_def && is_opaque_u8(f_ld_custom),
        "LevelDetailsView default CustomIpca frame is opaque and bit-exact with explicit defaults");

  LevelDetailsData ld_van_nofont = ld_base;
  ld_van_nofont.vanilla_style = true;
  LevelDetailsData ld_van_fnt = ld_van_nofont;
  ld_van_fnt.vanilla_font = font_view;
  const auto f_ld_van_nofont = render_ld(ld_van_nofont);
  const auto f_ld_van_fnt = render_ld(ld_van_fnt);
  Check(is_opaque_u8(f_ld_van_nofont) && is_opaque_u8(f_ld_van_fnt) &&
            RegionDifferenceBytes(f_ld_custom, f_ld_van_nofont, kW, 0U, 0U, kW, kH) > 50000U &&
            RegionDifferenceBytes(f_ld_van_nofont, f_ld_van_fnt, kW, 0U, 0U, kW, kH) > 5000U,
        "LevelDetailsView VanillaDisc renders opaque PS2 PDA theme distinct from CustomIpca (fallback & .FNT)");

  // WCAG high_contrast takes precedence over vanilla_style and keeps (0,0) pure opaque black.
  LevelDetailsData ld_hc = ld_base;
  ld_hc.high_contrast = true;
  LevelDetailsData ld_hc_van = ld_van_fnt;
  ld_hc_van.high_contrast = true;
  const auto f_ld_hc = render_ld(ld_hc);
  const auto f_ld_hc_van = render_ld(ld_hc_van);
  Check(is_opaque_u8(f_ld_hc) && f_ld_hc == f_ld_hc_van &&
            PixelAtRgba8(f_ld_hc, kW, 0U, 0U) ==
                std::array<std::uint8_t, 4U>{0U, 0U, 0U, 255U},
        "LevelDetailsView WCAG high_contrast takes precedence over vanilla_style and preserves (0,0)");

  // non_sandbox_mode updates both sub-header cue and footer cleanly across CustomIpca, WCAG, and VanillaDisc.
  const auto check_non_sandbox = [&](LevelDetailsData tmpl,
                                     const std::string_view label) {
    LevelDetailsData d_ns = tmpl;
    d_ns.non_sandbox_mode = true;
    const auto f_sb = render_ld(tmpl);
    const auto f_ns = render_ld(d_ns);
    const std::size_t cue_diff =
        RegionDifferenceBytes(f_sb, f_ns, kW, 400U, 70U, 224U, 18U);
    const std::size_t footer_diff =
        RegionDifferenceBytes(f_sb, f_ns, kW, 16U, 412U, 608U, 30U);
    Check(cue_diff > 100U && footer_diff > 200U,
          std::string("LevelDetailsView non_sandbox_mode updates cue and footer hints in ") +
              std::string(label));
  };
  check_non_sandbox(ld_base, "CustomIpca");
  check_non_sandbox(ld_hc, "WCAG high_contrast");
  check_non_sandbox(ld_van_fnt, "VanillaDisc");

  // LevelAudioHit 1:1 parity in VanillaDisc: all 3 kLevelAudioButtons map to their exact actions
  // and render visibly distinct interactive buttons inside their exact bounds.
  bool van_audio_buttons_ok = true;
  for (const auto &btn : kLevelAudioButtons) {
    const auto hit = LevelAudioHit(
        static_cast<double>(btn.x) + static_cast<double>(btn.width) * 0.5,
        static_cast<double>(kAudioButtonTop) +
            static_cast<double>(kAudioButtonHeight) * 0.5);
    if (hit != btn.action)
      van_audio_buttons_ok = false;
    if (CountDistinctPixelsInRegion(
            f_ld_van_fnt, kW, static_cast<std::uint32_t>(btn.x + 2U),
            static_cast<std::uint32_t>(kAudioButtonTop + 2U),
            static_cast<std::uint32_t>(btn.width - 4U),
            static_cast<std::uint32_t>(kAudioButtonHeight - 4U)) <= 12U) {
      van_audio_buttons_ok = false;
    }
  }
  Check(van_audio_buttons_ok &&
            LevelAudioHit(static_cast<double>(kLevelAudioButtons[1U].x) + 10.0,
                          static_cast<double>(kAudioButtonTop) - 2.0) ==
                LevelAudioAction::None,
        "LevelDetailsView VanillaDisc aligns rendered audio preview buttons 1:1 with LevelAudioHit");
}

void TestWave63ControlsPolishAndHoverHighlights() {
  using namespace omega::app;
  constexpr std::uint32_t kW = 640U;
  constexpr std::uint32_t kH = 448U;
  constexpr std::size_t kBytes = static_cast<std::size_t>(kW) * kH * 4U;

  // Build synthetic 64x16 .FNT atlas + 64x48 disc backdrop + 640x448 disc_composed buffer.
  constexpr std::uint32_t kAtlasW = 64U;
  constexpr std::uint32_t kAtlasH = 16U;
  std::vector<std::uint8_t> indices(kAtlasW * kAtlasH, 0U);
  for (std::uint32_t cell = 0U; cell < 8U; ++cell) {
    const std::uint32_t x0 = cell * 8U;
    for (std::uint32_t gy = 2U; gy < 12U; ++gy) {
      for (std::uint32_t gx = 1U; gx < 7U; ++gx) {
        if (gx == 1U || gx == 6U || gy == 2U || gy == 11U || ((gx + gy + cell) % 3U == 0U))
          indices[gy * kAtlasW + (x0 + gx)] = 1U;
      }
    }
  }
  const std::array<std::uint8_t, 8U> gs_palette{{
      0U, 0U, 0U, 0x00U,
      255U, 255U, 255U, 0x80U,
  }};
  std::vector<std::uint8_t> atlas_rgba;
  Check(ExpandIndexedFontAtlasToRgba8(kAtlasW, kAtlasH, indices, gs_palette, true, atlas_rgba),
        "Wave 63 test expands synthetic .FNT atlas");
  std::vector<VanillaGlyphUvRect> glyphs(0x5AU - 0x21U + 1U);
  for (std::size_t i = 0U; i < glyphs.size(); ++i) {
    const std::uint32_t cell = static_cast<std::uint32_t>(i % 8U);
    glyphs[i] = VanillaGlyphUvRect{
        .u_left = static_cast<float>(cell * 8U) / static_cast<float>(kAtlasW),
        .u_right = static_cast<float>((cell + 1U) * 8U) / static_cast<float>(kAtlasW),
        .v_top = 0.0F,
        .v_bottom = 14.0F / static_cast<float>(kAtlasH),
    };
  }
  const VanillaBitmapFontView font_view{
      .glyphs = glyphs,
      .space_advance_px = 6.0F,
      .atlas_rgba8 = atlas_rgba,
      .atlas_width = kAtlasW,
      .atlas_height = kAtlasH,
  };
  std::vector<std::uint8_t> synth_disc_bg(64U * 48U * 4U, 0U);
  for (std::uint32_t y = 0U; y < 48U; ++y) {
    for (std::uint32_t x = 0U; x < 64U; ++x) {
      const std::size_t off = (static_cast<std::size_t>(y) * 64U + x) * 4U;
      synth_disc_bg[off + 0U] = 10U;
      synth_disc_bg[off + 1U] = 22U;
      synth_disc_bg[off + 2U] = 44U;
      synth_disc_bg[off + 3U] = 255U;
    }
  }
  std::vector<std::uint8_t> synth_disc_frame(kBytes, 0U);
  for (std::size_t off = 0U; off < kBytes; off += 4U) {
    synth_disc_frame[off + 0U] = 8U;
    synth_disc_frame[off + 1U] = 18U;
    synth_disc_frame[off + 2U] = 34U;
    synth_disc_frame[off + 3U] = 232U;
  }

  const auto bytes_to_u8 = [](const std::vector<std::byte> &src) {
    std::vector<std::uint8_t> out(src.size(), 0U);
    for (std::size_t i = 0U; i < src.size(); ++i)
      out[i] = static_cast<std::uint8_t>(src[i]);
    return out;
  };

  // 1. PcControlsView Wave 63 polish:
  //    (a) CustomIpca/WCAG clean margin between "ACTIONS AND EQUIPMENT" and [PAGE 1/4] (x=504..514).
  //    (b) VanillaDisc footer lifted clear of y >= 398 PS2 controller glyph band.
  //    (c) VanillaDisc row and keycap hover highlights distinct from unhovered baseline.
  {
    const omega::runtime::InputBindingProfile profile{};
    const auto render_ctrl = [&](const PcControlHit hover, const bool high_contrast,
                                 const VanillaDiscPanelStyle &vs, const bool capturing = false) {
      std::vector<std::byte> raw(kBytes, std::byte{0U});
      RasterizePcControls(raw, profile, 0U, capturing, false, "PRIMARY CONTROLS / F8 TO SAVE",
                          TestBitmapGlyph, false, false, hover, false, 0U, high_contrast,
                          nullptr, nullptr, vs);
      return bytes_to_u8(raw);
    };

    const auto ctrl_custom = render_ctrl({}, false, {});
    const auto ctrl_hc = render_ctrl({}, true, {});
    const auto custom_bg_ref = PixelAtRgba8(ctrl_custom, kW, 508U, 75U);
    const auto hc_bg_ref = PixelAtRgba8(ctrl_hc, kW, 508U, 75U);
    bool custom_margin_clean = true;
    bool hc_margin_clean = true;
    for (std::uint32_t y = 80U; y < 95U; ++y) {
      for (std::uint32_t x = 504U; x < 515U; ++x) {
        if (PixelAtRgba8(ctrl_custom, kW, x, y) != custom_bg_ref)
          custom_margin_clean = false;
        if (PixelAtRgba8(ctrl_hc, kW, x, y) != hc_bg_ref)
          hc_margin_clean = false;
      }
    }
    Check(custom_margin_clean && hc_margin_clean,
          "Wave 63 PcControlsView leaves clean margin between ACTIONS AND EQUIPMENT and [PAGE 1/4]");

    const VanillaDiscPanelStyle van_style{
        .vanilla_disc_style = true,
        .vanilla_font = font_view,
        .disc_backdrop_rgba8 = synth_disc_bg.data(),
        .disc_backdrop_width = 64U,
        .disc_backdrop_height = 48U,
    };
    const auto ctrl_van_base = render_ctrl({}, false, van_style);
    const auto ctrl_van_cap = render_ctrl({}, false, van_style, true);
    // Lower band y=400..444 must have 0 footer text differences between browsing and capturing
    // (all footer text lives strictly above y=396, clear of PS2 controller glyphs).
    const std::size_t van_lower_diff =
        RegionDifferenceBytes(ctrl_van_base, ctrl_van_cap, kW, 16U, 400U, 608U, 44U);
    const std::size_t van_lifted_footer_diff =
        RegionDifferenceBytes(ctrl_van_base, ctrl_van_cap, kW, 24U, 366U, 412U, 28U);
    Check(van_lower_diff == 0U && van_lifted_footer_diff > 100U,
          "Wave 63 PcControlsView VanillaDisc lifts footer cleanly above y>=396 PS2 controller glyphs");

    const auto ctrl_van_row = render_ctrl({PcControlRegion::Row, 2U}, false, van_style);
    const auto ctrl_van_bind = render_ctrl({PcControlRegion::Binding, 2U}, false, van_style);
    const auto row2 = pc_controls_detail::ActionRowForPage(0U, 2U);
    const auto key2 = pc_controls_detail::KeycapForPage(0U, row2);
    const std::size_t van_row_diff = RegionDifferenceBytes(
        ctrl_van_base, ctrl_van_row, kW, static_cast<std::uint32_t>(row2.x),
        static_cast<std::uint32_t>(row2.y), static_cast<std::uint32_t>(row2.width),
        static_cast<std::uint32_t>(row2.height));
    const std::size_t van_key_diff = RegionDifferenceBytes(
        ctrl_van_row, ctrl_van_bind, kW, static_cast<std::uint32_t>(key2.x),
        static_cast<std::uint32_t>(key2.y), static_cast<std::uint32_t>(key2.width),
        static_cast<std::uint32_t>(key2.height));
    Check(van_row_diff > 200U && van_key_diff > 150U,
          "Wave 63 PcControlsView VanillaDisc renders distinct row and keycap hover highlights");
  }

  // 2. PcPauseMenuView hover highlights (CustomIpca, WCAG HC, VanillaDisc procedural, disc_composed).
  {
    const auto render_pause = [&](const PcPauseMenuViewData &d) {
      std::vector<std::uint8_t> out(kBytes, 0U);
      RasterizePcPauseMenuRgba8(out, kW, kH, d, TestBitmapGlyph);
      return out;
    };
    const std::array<PcPauseMissionEntry, 4U> missions{{
        {.code = "TORONTO1", .completed = true, .best_time_ms = 210'000U},
        {.code = "TORONTO2", .completed = true, .best_time_ms = 240'000U},
        {.code = "ITALY", .completed = false, .best_time_ms = 0U},
        {.code = "MYANMAR", .completed = false, .best_time_ms = 0U},
    }};
    PcPauseMenuViewData base{};
    base.mode = PcPauseMenuMode::Main;
    base.selected_main_index = 0U;
    base.active_level_code = "ITALY";
    base.graphics_preset_label = "ENHANCED PC";
    base.movies_available = false;
    base.missions = missions;
    base.dossier.available = true;
    base.dossier.dossier_tab = 0U;
    base.dossier.objectives_completed = 1U;
    base.dossier.objectives_total = 3U;

    const auto check_pause_mode = [&](PcPauseMenuViewData tmpl, const std::string_view label) {
      PcPauseMenuViewData explicit_none = tmpl;
      explicit_none.hover = {PcPauseMenuHitKind::None, 0U};
      const auto f_base = render_pause(tmpl);
      Check(f_base == render_pause(explicit_none),
            std::string("Wave 63 Pause default hover is bit-exact in ") + std::string(label));

      // Disabled Movies hover must stay bit-exact.
      PcPauseMenuViewData d_dis = tmpl;
      d_dis.hover = {PcPauseMenuHitKind::MainOption, static_cast<std::size_t>(PcPauseMenuOption::Movies)};
      Check(render_pause(d_dis) == f_base,
            std::string("Wave 63 Pause disabled Movies hover stays bit-exact in ") + std::string(label));

      // MainOption row 2, DossierTab 2, ToggleUiStyle each change their target regions.
      PcPauseMenuViewData d_opt = tmpl;
      d_opt.hover = {PcPauseMenuHitKind::MainOption, 2U};
      PcPauseMenuViewData d_tab = tmpl;
      d_tab.hover = {PcPauseMenuHitKind::DossierTab, 2U};
      PcPauseMenuViewData d_ui = tmpl;
      d_ui.hover = {PcPauseMenuHitKind::ToggleUiStyle, 0U};
      Check(RegionDifferenceBytes(f_base, render_pause(d_opt), kW, 16U, 110U, 270U, 80U) > 200U &&
                RegionDifferenceBytes(f_base, render_pause(d_tab), kW, 200U, 44U, 420U, 58U) > 100U &&
                RegionDifferenceBytes(f_base, render_pause(d_ui), kW, 24U, 396U, 592U, 34U) > 80U,
            std::string("Wave 63 Pause renders MainOption, DossierTab, and ToggleUiStyle hovers in ") +
                std::string(label));

      // Tab 2 Loadout footer Q/E/R hover highlights.
      PcPauseMenuViewData t2 = tmpl;
      t2.dossier.dossier_tab = 2U;
      const auto f_t2 = render_pause(t2);
      PcPauseMenuViewData t2_prev = t2;
      t2_prev.hover = {PcPauseMenuHitKind::LoadoutSlotPrev, 0U};
      PcPauseMenuViewData t2_next = t2;
      t2_next.hover = {PcPauseMenuHitKind::LoadoutSlotNext, 0U};
      PcPauseMenuViewData t2_mod = t2;
      t2_mod.hover = {PcPauseMenuHitKind::LoadoutToggleModify, 0U};
      const auto f_t2_prev = render_pause(t2_prev);
      const auto f_t2_next = render_pause(t2_next);
      const auto f_t2_mod = render_pause(t2_mod);
      Check(f_t2_prev != f_t2 && f_t2_next != f_t2 && f_t2_mod != f_t2 &&
                f_t2_prev != f_t2_next && f_t2_next != f_t2_mod,
            std::string("Wave 63 Pause Tab 2 renders distinct Q/E/R hover highlights in ") +
                std::string(label));

      // MissionSelect row hover.
      PcPauseMenuViewData ms = tmpl;
      ms.mode = PcPauseMenuMode::MissionSelect;
      ms.selected_mission_index = 0U;
      const auto f_ms = render_pause(ms);
      PcPauseMenuViewData ms_hov = ms;
      ms_hov.hover = {PcPauseMenuHitKind::MissionRow, 2U};
      Check(RegionDifferenceBytes(f_ms, render_pause(ms_hov), kW, 20U, 108U, 600U, 64U) > 200U,
            std::string("Wave 63 Pause MissionSelect renders MissionRow hover in ") +
                std::string(label));
    };

    check_pause_mode(base, "CustomIpca");
    PcPauseMenuViewData hc = base;
    hc.high_contrast = true;
    check_pause_mode(hc, "WCAG high_contrast");
    PcPauseMenuViewData van = base;
    van.vanilla_style = true;
    van.vanilla_font = font_view;
    check_pause_mode(van, "VanillaDisc procedural");

    // VanillaDisc disc_composed_rgba8: None stays bit-exact; hover overlays cleanly.
    PcPauseMenuViewData disc = van;
    disc.disc_composed_rgba8 = synth_disc_frame;
    Check(render_pause(disc) == synth_disc_frame,
          "Wave 63 Pause disc_composed_rgba8 stays bit-exact when hover is None");
    PcPauseMenuViewData disc_opt = disc;
    disc_opt.hover = {PcPauseMenuHitKind::MainOption, 2U};
    PcPauseMenuViewData disc_t2 = disc;
    disc_t2.dossier.dossier_tab = 2U;
    disc_t2.hover = {PcPauseMenuHitKind::LoadoutToggleModify, 0U};
    Check(RegionDifferenceBytes(synth_disc_frame, render_pause(disc_opt), kW, 18U, 115U, 168U, 34U) > 200U &&
              RegionDifferenceBytes(synth_disc_frame, render_pause(disc_t2), kW, 354U, 372U, 116U, 52U) > 200U,
          "Wave 63 Pause disc_composed_rgba8 renders subtle hover overlays on MainOption and Tab 2 footer");
  }

  // 3. PcSaveSlotsView hover highlights (CustomIpca, WCAG HC, VanillaDisc).
  {
    const auto render_saves = [&](const PcSaveSlotsRenderData &d) {
      std::vector<std::byte> raw(kBytes, std::byte{0U});
      RasterizePcSaveSlotsPanelRgba8(d, raw, TestBitmapGlyph);
      return bytes_to_u8(raw);
    };
    PcSaveSlotsRenderData sv_base{};
    sv_base.selected_slot = 0U;
    sv_base.status_line = "SELECT SLOT";

    const auto check_saves_mode = [&](PcSaveSlotsRenderData tmpl, const std::string_view label) {
      PcSaveSlotsRenderData explicit_none = tmpl;
      explicit_none.hover = {PcSaveSlotsHitKind::None, 0U};
      const auto f_base = render_saves(tmpl);
      Check(f_base == render_saves(explicit_none),
            std::string("Wave 63 SaveSlots default hover is bit-exact in ") + std::string(label));

      PcSaveSlotsRenderData d_row = tmpl;
      d_row.hover = {PcSaveSlotsHitKind::SlotRow, 3U};
      PcSaveSlotsRenderData d_badge = tmpl;
      d_badge.hover = {PcSaveSlotsHitKind::AgentBadge, 0U};
      Check(RegionDifferenceBytes(f_base, render_saves(d_row), kW, 24U, 170U, 592U, 66U) > 200U &&
                RegionDifferenceBytes(f_base, render_saves(d_badge), kW, 430U, 16U, 190U, 34U) > 80U,
            std::string("Wave 63 SaveSlots renders SlotRow and AgentBadge hovers in ") +
                std::string(label));
    };
    check_saves_mode(sv_base, "CustomIpca");
    PcSaveSlotsRenderData sv_hc = sv_base;
    sv_hc.high_contrast = true;
    check_saves_mode(sv_hc, "WCAG high_contrast");
    PcSaveSlotsRenderData sv_van = sv_base;
    sv_van.vanilla_disc_style = true;
    sv_van.vanilla_font = font_view;
    check_saves_mode(sv_van, "VanillaDisc");
  }

  // 4. PcDebriefView hover highlights (CustomIpca, WCAG HC, VanillaDisc procedural, disc_composed).
  {
    const auto render_deb = [&](const PcDebriefSummary &d) {
      std::vector<std::uint8_t> out(kBytes, 0U);
      RasterizePcDebriefRgba8(out, kW, kH, d, TestBitmapGlyph);
      return out;
    };
    PcDebriefSummary deb_base{};
    deb_base.level_code = "ITALY";
    deb_base.location_label = "ITALIAN COMPOUND";
    deb_base.elapsed_ms = 185'000U;
    deb_base.objectives_completed = 3U;
    deb_base.objectives_total = 3U;
    deb_base.has_next_mission = true;

    const auto check_deb_mode = [&](PcDebriefSummary tmpl, const std::string_view label) {
      PcDebriefSummary explicit_none = tmpl;
      explicit_none.hover = {PcDebriefHitKind::None};
      const auto f_base = render_deb(tmpl);
      Check(f_base == render_deb(explicit_none),
            std::string("Wave 63 Debrief default hover is bit-exact in ") + std::string(label));

      PcDebriefSummary d_tab2 = tmpl;
      d_tab2.hover = {PcDebriefHitKind::TabObjectives};
      PcDebriefSummary d_next = tmpl;
      d_next.hover = {PcDebriefHitKind::NextMission};
      PcDebriefSummary d_rep = tmpl;
      d_rep.hover = {PcDebriefHitKind::ReplayMission};
      PcDebriefSummary d_ret = tmpl;
      d_ret.hover = {PcDebriefHitKind::ReturnBriefing};
      const auto f_tab2 = render_deb(d_tab2);
      const auto f_next = render_deb(d_next);
      const auto f_rep = render_deb(d_rep);
      const auto f_ret = render_deb(d_ret);
      Check(RegionDifferenceBytes(f_base, f_tab2, kW, 480U, 46U, 130U, 44U) > 60U &&
                RegionDifferenceBytes(f_base, f_next, kW, 36U, 372U, 568U, 42U) > 80U &&
                RegionDifferenceBytes(f_base, f_rep, kW, 36U, 372U, 568U, 42U) > 80U &&
                RegionDifferenceBytes(f_base, f_ret, kW, 36U, 372U, 568U, 42U) > 80U &&
                f_next != f_rep && f_rep != f_ret && f_next != f_ret,
            std::string("Wave 63 Debrief renders tab and distinct Next/Replay/ReturnBriefing footer hovers in ") +
                std::string(label));
    };
    check_deb_mode(deb_base, "CustomIpca");
    PcDebriefSummary deb_hc = deb_base;
    deb_hc.high_contrast = true;
    check_deb_mode(deb_hc, "WCAG high_contrast");
    PcDebriefSummary deb_van = deb_base;
    deb_van.vanilla_style = true;
    deb_van.vanilla_font = font_view;
    check_deb_mode(deb_van, "VanillaDisc procedural");

    PcDebriefSummary deb_disc = deb_van;
    deb_disc.disc_composed_rgba8 = synth_disc_frame;
    Check(render_deb(deb_disc) == synth_disc_frame,
          "Wave 63 Debrief disc_composed_rgba8 stays bit-exact when hover is None");
    PcDebriefSummary deb_disc_tab = deb_disc;
    deb_disc_tab.hover = {PcDebriefHitKind::TabObjectives};
    PcDebriefSummary deb_disc_rep = deb_disc;
    deb_disc_rep.hover = {PcDebriefHitKind::ReplayMission};
    Check(RegionDifferenceBytes(synth_disc_frame, render_deb(deb_disc_tab), kW, 498U, 66U, 106U, 23U) > 100U &&
              RegionDifferenceBytes(synth_disc_frame, render_deb(deb_disc_rep), kW, 36U, 382U, 568U, 28U) > 100U,
          "Wave 63 Debrief disc_composed_rgba8 renders subtle hover overlays on tab and footer");
  }

  // 5. LevelDetailsView audio button hover highlights (CustomIpca, WCAG HC, VanillaDisc).
  {
    const auto render_ld = [&](const LevelDetailsData &d) {
      std::vector<std::byte> raw(kBytes, std::byte{0U});
      RasterizeLevelDetails(raw, d, TestBitmapGlyph);
      return bytes_to_u8(raw);
    };
    LevelDetailsData ld_base{};
    ld_base.level = "ITALY";
    ld_base.visual = true;
    ld_base.preview_count = 3U;
    ld_base.preview_selected = 1U;
    ld_base.preview_status = LevelAudioStatus::Ready;
    ld_base.models_available = true;

    const auto check_ld_mode = [&](LevelDetailsData tmpl, const std::string_view label) {
      LevelDetailsData explicit_none = tmpl;
      explicit_none.hover_audio_action = LevelAudioAction::None;
      const auto f_base = render_ld(tmpl);
      Check(f_base == render_ld(explicit_none),
            std::string("Wave 63 LevelDetails default hover is bit-exact in ") + std::string(label));

      for (const auto &btn : kLevelAudioButtons) {
        LevelDetailsData d_hov = tmpl;
        d_hov.hover_audio_action = btn.action;
        const auto f_hov = render_ld(d_hov);
        const std::size_t btn_diff = RegionDifferenceBytes(
            f_base, f_hov, kW, static_cast<std::uint32_t>(btn.x),
            static_cast<std::uint32_t>(kAudioButtonTop),
            static_cast<std::uint32_t>(btn.width),
            static_cast<std::uint32_t>(kAudioButtonHeight));
        Check(btn_diff > 100U,
              std::string("Wave 63 LevelDetails renders audio button hover in ") + std::string(label));
      }

      // Disabled audio button hover stays bit-exact.
      LevelDetailsData single = tmpl;
      single.preview_count = 1U;
      single.preview_selected = 0U;
      single.preview_status = LevelAudioStatus::Unavailable;
      const auto f_single = render_ld(single);
      LevelDetailsData single_hov = single;
      single_hov.hover_audio_action = LevelAudioAction::Play;
      LevelDetailsData single_prev = single;
      single_prev.hover_audio_action = LevelAudioAction::Previous;
      Check(render_ld(single_hov) == f_single && render_ld(single_prev) == f_single,
            std::string("Wave 63 LevelDetails disabled audio button hover stays bit-exact in ") +
                std::string(label));
    };
    check_ld_mode(ld_base, "CustomIpca");
    LevelDetailsData ld_hc = ld_base;
    ld_hc.high_contrast = true;
    check_ld_mode(ld_hc, "WCAG high_contrast");
    // Verify clean separation gap between "SHORT AUDIO" and "CLIP X/Y" in CustomIpca and WCAG.
    {
      const auto f_ld_c = render_ld(ld_base);
      const auto f_ld_h = render_ld(ld_hc);
      bool c_gap_ok = true;
      bool h_gap_ok = true;
      for (std::uint32_t y = 254U; y < 263U; ++y) {
        const auto c_row_bg = PixelAtRgba8(f_ld_c, kW, 215U, y);
        const auto h_row_bg = PixelAtRgba8(f_ld_h, kW, 215U, y);
        for (std::uint32_t x = 128U; x < 138U; ++x) {
          if (PixelAtRgba8(f_ld_c, kW, x, y) != c_row_bg)
            c_gap_ok = false;
          if (PixelAtRgba8(f_ld_h, kW, x, y) != h_row_bg)
            h_gap_ok = false;
        }
      }
      Check(c_gap_ok && h_gap_ok,
            "Wave 63 LevelDetails leaves clean margin between SHORT AUDIO and CLIP X/Y");
    }
    LevelDetailsData ld_van = ld_base;
    ld_van.vanilla_style = true;
    ld_van.vanilla_font = font_view;
    check_ld_mode(ld_van, "VanillaDisc");
  }
}

void TestWave64UiHoverHitAndHudParity() {
  using namespace omega::app;
  constexpr std::uint32_t kW = 640U;
  constexpr std::uint32_t kH = 448U;
  constexpr std::size_t kBytes = static_cast<std::size_t>(kW) * kH * 4U;

  // Synthetic VanillaBitmapFontView with wide 12x8 glyph cells so .FNT width differs
  // measurably from vector-font width (verifies .FNT-aware span measurement).
  constexpr std::uint32_t kAtlasW = 192U;
  constexpr std::uint32_t kAtlasH = 64U;
  std::vector<std::uint8_t> atlas_rgba(kAtlasW * kAtlasH * 4U, 255U);
  std::vector<VanillaGlyphUvRect> wide_glyphs(95U);
  for (std::size_t i = 0U; i < wide_glyphs.size(); ++i) {
    const std::uint32_t col = static_cast<std::uint32_t>(i % 16U);
    const std::uint32_t row = static_cast<std::uint32_t>(i / 16U);
    wide_glyphs[i] = {
        .u_left = static_cast<float>(col * 12U) / static_cast<float>(kAtlasW),
        .u_right = static_cast<float>(col * 12U + 12U) / static_cast<float>(kAtlasW),
        .v_top = static_cast<float>(row * 8U) / static_cast<float>(kAtlasH),
        .v_bottom = static_cast<float>(row * 8U + 8U) / static_cast<float>(kAtlasH),
    };
  }
  const VanillaBitmapFontView wide_font{
      .glyphs = wide_glyphs,
      .space_advance_px = 6.0F,
      .atlas_rgba8 = atlas_rgba,
      .atlas_width = kAtlasW,
      .atlas_height = kAtlasH,
  };

  std::vector<std::uint8_t> synth_disc_frame(kBytes, 0U);
  for (std::size_t off = 0U; off < kBytes; off += 4U) {
    synth_disc_frame[off + 0U] = 8U;
    synth_disc_frame[off + 1U] = 18U;
    synth_disc_frame[off + 2U] = 34U;
    synth_disc_frame[off + 3U] = 232U;
  }

  const auto bytes_to_u8 = [](const std::vector<std::byte> &src) {
    std::vector<std::uint8_t> out(src.size(), 0U);
    for (std::size_t i = 0U; i < src.size(); ++i)
      out[i] = static_cast<std::uint8_t>(src[i]);
    return out;
  };

  // 1. PcDebriefHitAt gamepad & .FNT footer span parity (Wave 64 NON-BLOCKING-2).
  {
    // Backward-compatible 4-arg call matches explicit 6-arg keyboard/null-font default.
    const auto sp_kb_vec =
        pc_debrief_detail::ComputeVanillaDebriefFooterSpans(true, false, nullptr);
    const auto sp_pad_fnt =
        pc_debrief_detail::ComputeVanillaDebriefFooterSpans(true, true, &wide_font);
    Check(sp_pad_fnt.w1 > sp_kb_vec.w1 + 10.0F && sp_pad_fnt.w2 > sp_kb_vec.w2 + 10.0F,
          "Wave 64 ComputeVanillaDebriefFooterSpans measures .FNT glyph & gamepad label widths");

    Check(PcDebriefHitAt(sp_kb_vec.x2 + sp_kb_vec.w2 * 0.5F, 395.0F, true, true).kind ==
              PcDebriefHitKind::ReplayMission &&
              PcDebriefHitAt(sp_kb_vec.x2 + sp_kb_vec.w2 * 0.5F, 395.0F, true, true, false,
                             nullptr)
                      .kind == PcDebriefHitKind::ReplayMission &&
              PcDebriefHitAt(sp_pad_fnt.x1 + sp_pad_fnt.w1 * 0.5F, 395.0F, true, true, true,
                             &wide_font)
                      .kind == PcDebriefHitKind::NextMission &&
              PcDebriefHitAt(sp_pad_fnt.x2 + sp_pad_fnt.w2 * 0.5F, 395.0F, true, true, true,
                             &wide_font)
                      .kind == PcDebriefHitKind::ReplayMission &&
              PcDebriefHitAt(sp_pad_fnt.x3 + sp_pad_fnt.w3 * 0.5F, 395.0F, true, true, true,
                             &wide_font)
                      .kind == PcDebriefHitKind::ReturnBriefing,
          "Wave 64 VanillaDisc PcDebriefHitAt aligns with .FNT & gamepad footer spans");

    // CustomIpca/WCAG gamepad pill advance shifts Replay/ReturnBriefing rightward vs keyboard.
    const auto pill_adv = [](const std::string_view key, const std::string_view act) {
      constexpr float kKeyH = 8.5F;
      constexpr float kTrack = 0.14F;
      return (ipca_ui::MeasureIpcaTextWidth(key, kKeyH, kTrack) + 10.0F) + 5.0F +
             ipca_ui::MeasureIpcaTextWidth(act, kKeyH, kTrack) + 12.0F;
    };
    const float kb_x1 = 50.0F + pill_adv("L/R", "TABS");
    const float kb_x2 = kb_x1 + pill_adv("ENTER", "NEXT");
    const float kb_x3 = kb_x2 + pill_adv("R", "REPLAY");
    const float pad_x1 = 50.0F + pill_adv("L/R", "TABS");
    const float pad_x2 = pad_x1 + pill_adv("SOUTH", "NEXT");
    const float pad_x3 = pad_x2 + pill_adv("WEST", "REPLAY");
    const float pad_x4 = pad_x3 + pill_adv("EAST", "BRIEFING");
    Check(pad_x3 > kb_x3 + 12.0F &&
              PcDebriefHitAt(kb_x3 + 6.0F, 390.0F, true, false, false).kind ==
                  PcDebriefHitKind::ReturnBriefing &&
              PcDebriefHitAt(kb_x3 + 6.0F, 390.0F, true, false, true).kind ==
                  PcDebriefHitKind::ReplayMission &&
              PcDebriefHitAt(pad_x1 + 10.0F, 390.0F, true, false, true).kind ==
                  PcDebriefHitKind::NextMission &&
              PcDebriefHitAt(pad_x2 + 10.0F, 390.0F, true, false, true).kind ==
                  PcDebriefHitKind::ReplayMission &&
              PcDebriefHitAt(std::min(600.0F, (pad_x3 + pad_x4) * 0.5F), 390.0F, true, false,
                             true)
                      .kind == PcDebriefHitKind::ReturnBriefing,
          "Wave 64 CustomIpca PcDebriefHitAt accounts for wider SOUTH/WEST/EAST gamepad pills");

    // VanillaDisc procedural + disc_composed footer hover draws inside .FNT gamepad span.
    const auto render_deb = [&](const PcDebriefSummary &d) {
      std::vector<std::uint8_t> out(kBytes, 0U);
      RasterizePcDebriefRgba8(out, kW, kH, d, TestBitmapGlyph);
      return out;
    };
    PcDebriefSummary deb_pad{};
    deb_pad.level_code = "TORONTO2";
    deb_pad.vanilla_style = true;
    deb_pad.vanilla_font = wide_font;
    deb_pad.gamepad_mode = true;
    deb_pad.has_next_mission = true;
    const auto f_deb_base = render_deb(deb_pad);
    PcDebriefSummary deb_pad_hov = deb_pad;
    deb_pad_hov.hover = {PcDebriefHitKind::ReplayMission};
    const auto f_deb_hov = render_deb(deb_pad_hov);
    const std::uint32_t rx = static_cast<std::uint32_t>(std::max(0.0F, sp_pad_fnt.x2 - 6.0F));
    const std::uint32_t rw = static_cast<std::uint32_t>(sp_pad_fnt.w2 + 12.0F);
    Check(RegionDifferenceBytes(f_deb_base, f_deb_hov, kW, rx, 384U, rw, 25U) > 100U,
          "Wave 64 VanillaDisc Debrief footer hover aligns with .FNT gamepad ReplayMission span");

    PcDebriefSummary deb_disc = deb_pad;
    deb_disc.disc_composed_rgba8 = synth_disc_frame;
    PcDebriefSummary deb_disc_hov = deb_disc;
    deb_disc_hov.hover = {PcDebriefHitKind::ReplayMission};
    Check(render_deb(deb_disc) == synth_disc_frame &&
              RegionDifferenceBytes(synth_disc_frame, render_deb(deb_disc_hov), kW, rx, 382U, rw,
                                    28U) > 100U,
          "Wave 64 Debrief disc_composed stays bit-exact when None and overlays .FNT gamepad span");
  }

  // 2. PcMovieBrowser VanillaDisc row hover fill/border preserving (24, 104 + row * 28) bar.
  {
    const std::array<PcMovieRow, 3U> rows{{
        {.label = "INTRO BRIEFING", .byte_size = 12'000'000U},
        {.label = "TORONTO EXTRACTION", .byte_size = 24'500'000U},
        {.label = "CREDITS SEQUENCE", .byte_size = 8'200'000U},
    }};
    const VanillaDiscPanelStyle van_style{
        .vanilla_disc_style = true,
        .vanilla_font = wide_font,
    };
    const auto render_movies = [&](const PcMovieHit hover) {
      std::vector<std::byte> raw(kBytes, std::byte{0U});
      RasterizePcMovies(raw, rows, rows.size(), 0U, "READY", TestBitmapGlyph, false, hover,
                        false, van_style, false);
      return bytes_to_u8(raw);
    };
    const auto f_none = render_movies({});
    const auto f_explicit_none = render_movies({PcMovieRegion::None, 0U});
    const auto f_hov_row1 = render_movies({PcMovieRegion::Row, 1U});
    const auto f_hov_row0 = render_movies({PcMovieRegion::Row, 0U});

    // Row 1 sits at y=132..156 (rect.x=24, width=592, height=24). Interior x=320..500 has no text
    // for "TORONTO EXTRACTION" so hover fill+border strictly differentiates it from baseline.
    const std::size_t row1_fill_diff =
        RegionDifferenceBytes(f_none, f_hov_row1, kW, 320U, 132U, 180U, 24U);
    const std::size_t row2_bleed =
        RegionDifferenceBytes(f_none, f_hov_row1, kW, 24U, 160U, 592U, 24U);
    const auto bar_row1_px = PixelAtRgba8(f_hov_row1, kW, 24U, 104U + 28U);
    const auto bar_row0_px = PixelAtRgba8(f_hov_row1, kW, 24U, 104U);
    Check(f_none == f_explicit_none && row1_fill_diff > 400U && row2_bleed == 0U &&
              bar_row1_px == std::array<std::uint8_t, 4U>{74U, 154U, 224U, 255U} &&
              bar_row0_px == std::array<std::uint8_t, 4U>{148U, 214U, 252U, 255U} &&
              f_hov_row0 == f_none,
          "Wave 64 PcMovieBrowser VanillaDisc renders row hover fill/border while preserving "
          "(24, 104 + row * 28) 3px bar and focused-row brackets");
  }

  // 3. PcMpLobbyPanel ServerRow0..3 HitAt + VanillaDisc/CustomIpca/WCAG hover parity.
  {
    using omega::multiplayer::MpScreen;
    // 4-arg default (discovered_server_count=0) stays backward-compatible.
    Check(PcMpLobbyHitAt(100, 280, false, MpScreen::ServerList) == PcMpLobbyRegion::None &&
              PcMpLobbyHitAt(100, 280, false, MpScreen::ServerList, 3U) ==
                  PcMpLobbyRegion::ServerRow0 &&
              PcMpLobbyHitAt(100, 304, false, MpScreen::ServerList, 3U) ==
                  PcMpLobbyRegion::ServerRow1 &&
              PcMpLobbyHitAt(100, 328, false, MpScreen::ServerList, 3U) ==
                  PcMpLobbyRegion::ServerRow2 &&
              PcMpLobbyHitAt(100, 352, false, MpScreen::ServerList, 3U) ==
                  PcMpLobbyRegion::None &&
              PcMpLobbyHitAt(100, 352, false, MpScreen::ServerList, 6U) ==
                  PcMpLobbyRegion::ServerRow3 &&
              PcMpLobbyHitAt(100, 280, false, MpScreen::Root, 4U) == PcMpLobbyRegion::Row3 &&
              PcMpLobbyHitAt(100, 304, false, MpScreen::Root, 4U) == PcMpLobbyRegion::None &&
              PcMpLobbyHitAt(100, 280, false, MpScreen::DirectConnect, 4U) ==
                  PcMpLobbyRegion::None &&
              PcMpLobbyHitAt(100, 280, true, MpScreen::ServerList, 4U) == PcMpLobbyRegion::None,
          "Wave 64 PcMpLobbyHitAt resolves ServerRow0..3 on ServerList within count and keeps "
          "4-arg default & non-ServerList screens backward-compatible");

    const std::array<PcMpDiscoveredServerEntry, 2U> servers{{
        {.name = "ALPHA SQUAD", .address = "127.0.0.1:27015", .players = 1U, .max_players = 4U},
        {.name = "BRAVO CO-OP", .address = "127.0.0.1:27016", .players = 2U, .max_players = 4U},
    }};
    const auto render_lobby = [&](const PcMpLobbyRenderData &d) {
      std::vector<std::byte> raw(kBytes, std::byte{0U});
      RasterizePcMpLobby(raw, d, TestBitmapGlyph);
      return bytes_to_u8(raw);
    };

    PcMpLobbyRenderData mp_base{};
    mp_base.menu.screen = MpScreen::ServerList;
    mp_base.menu.selection = 0U;
    mp_base.discovered_servers = servers;
    mp_base.selected_server_index = 0U;

    const auto check_mp_mode = [&](PcMpLobbyRenderData tmpl, const std::string_view label) {
      PcMpLobbyRenderData exp_none = tmpl;
      exp_none.hovered = PcMpLobbyRegion::None;
      const auto f_base = render_lobby(tmpl);
      Check(f_base == render_lobby(exp_none),
            std::string("Wave 64 PcMpLobby default hovered is bit-exact in ") + std::string(label));

      PcMpLobbyRenderData d_row1 = tmpl;
      d_row1.hovered = PcMpLobbyRegion::Row1;
      const auto f_row1 = render_lobby(d_row1);
      const std::size_t row1_diff = RegionDifferenceBytes(f_base, f_row1, kW, 24U, 160U, 592U, 38U);

      PcMpLobbyRenderData d_srv1 = tmpl;
      d_srv1.hovered = PcMpLobbyRegion::ServerRow1;
      const auto f_srv1 = render_lobby(d_srv1);
      const std::size_t srv1_diff = RegionDifferenceBytes(f_base, f_srv1, kW, 24U, 294U, 592U, 21U);
      const std::size_t srv0_bleed = RegionDifferenceBytes(f_base, f_srv1, kW, 24U, 270U, 592U, 21U);

      Check(row1_diff > 500U && srv1_diff > 300U && srv0_bleed == 0U,
            std::string("Wave 64 PcMpLobby renders distinct Row1 and ServerRow1 hovers in ") +
                std::string(label));
    };
    check_mp_mode(mp_base, "CustomIpca");
    PcMpLobbyRenderData mp_hc = mp_base;
    mp_hc.high_contrast = true;
    check_mp_mode(mp_hc, "WCAG high_contrast");
    PcMpLobbyRenderData mp_van = mp_base;
    mp_van.vanilla_disc_style = true;
    mp_van.vanilla_font = wide_font;
    check_mp_mode(mp_van, "VanillaDisc");
  }

  // 4. EnhancedTacticalHudView: disc_composed target_locked overlay + empty-mag cue.
  {
    const auto render_hud = [&](const EnhancedTacticalHudData &d) {
      std::vector<std::uint8_t> out(kBytes, 0U);
      RasterizeEnhancedHudPanelRgba8(out, kW, kH, d, TestBitmapGlyph);
      return out;
    };

    EnhancedTacticalHudData hud_base{};
    hud_base.health_percent = 90U;
    hud_base.armor_percent = 80U;
    hud_base.ammo_in_mag = 18U;
    hud_base.ammo_reserve = 90U;
    hud_base.weapon_label = "M16A2";

    // (a) VanillaDisc disc_composed_rgba8 stays bit-exact when target_locked == false,
    //     and overlays green 4-arc target lock + HP bar when target_locked == true.
    EnhancedTacticalHudData hud_disc = hud_base;
    hud_disc.vanilla_style = true;
    hud_disc.vanilla_font = wide_font;
    hud_disc.disc_composed_rgba8 = synth_disc_frame;
    const auto f_disc_idle = render_hud(hud_disc);
    EnhancedTacticalHudData hud_disc_lock = hud_disc;
    hud_disc_lock.target_locked = true;
    hud_disc_lock.target_lock_x = 320U;
    hud_disc_lock.target_lock_y = 224U;
    hud_disc_lock.target_health_percent = 65U;
    const auto f_disc_lock = render_hud(hud_disc_lock);
    Check(f_disc_idle == synth_disc_frame &&
              RegionDifferenceBytes(synth_disc_frame, f_disc_lock, kW, 290U, 194U, 60U, 70U) >
                  400U &&
              RegionDifferenceBytes(synth_disc_frame, f_disc_lock, kW, 0U, 300U, 160U, 148U) == 0U,
          "Wave 64 EnhancedHud disc_composed_rgba8 stays bit-exact idle and overlays target_locked");

    // (b) Empty-mag cue ([R] RELOAD vs EMPTY) in y=352..372 only when ammo_in_mag==0 && !reloading.
    const auto check_empty_mag_mode = [&](EnhancedTacticalHudData tmpl,
                                          const std::string_view label) {
      const auto f_loaded = render_hud(tmpl);
      EnhancedTacticalHudData d_reload_cue = tmpl;
      d_reload_cue.ammo_in_mag = 0U;
      d_reload_cue.ammo_reserve = 60U;
      d_reload_cue.reloading = false;
      const auto f_reload_cue = render_hud(d_reload_cue);

      EnhancedTacticalHudData d_empty_cue = d_reload_cue;
      d_empty_cue.ammo_reserve = 0U;
      const auto f_empty_cue = render_hud(d_empty_cue);

      EnhancedTacticalHudData d_reloading = d_reload_cue;
      d_reloading.reloading = true;
      d_reloading.reload_progress = 0.5F;
      const auto f_reloading = render_hud(d_reloading);

      const std::size_t cue_diff =
          RegionDifferenceBytes(f_loaded, f_reload_cue, kW, 270U, 352U, 100U, 20U);
      const std::size_t empty_vs_reload_diff =
          RegionDifferenceBytes(f_reload_cue, f_empty_cue, kW, 270U, 352U, 100U, 20U);
      const std::size_t reloading_precedence_diff =
          RegionDifferenceBytes(f_reload_cue, f_reloading, kW, 260U, 350U, 120U, 24U);
      const std::size_t stance_bleed =
          RegionDifferenceBytes(f_loaded, f_reload_cue, kW, 270U, 375U, 100U, 18U);
      Check(cue_diff > 200U && empty_vs_reload_diff > 100U && reloading_precedence_diff > 200U &&
                stance_bleed == 0U,
            std::string("Wave 64 EnhancedHud empty-mag [R] RELOAD / EMPTY cue renders cleanly in ") +
                std::string(label));
    };
    check_empty_mag_mode(hud_base, "CustomIpca");
    EnhancedTacticalHudData hud_hc = hud_base;
    hud_hc.high_contrast = true;
    check_empty_mag_mode(hud_hc, "WCAG high_contrast");
    EnhancedTacticalHudData hud_van = hud_base;
    hud_van.vanilla_style = true;
    hud_van.vanilla_font = wide_font;
    check_empty_mag_mode(hud_van, "VanillaDisc procedural");
    check_empty_mag_mode(hud_disc, "VanillaDisc disc_composed_rgba8");
  }
}

void TestWave65BriefingRoomAndCreateAgentPillHovers() {
  using namespace omega::app;
  using omega::runtime::BuildTacticalMenuImage;
  using omega::runtime::kTacticalMenuImageWidth;
  using omega::runtime::TacticalBriefingHover;
  using omega::runtime::TacticalMenuImageModel;
  using omega::runtime::TacticalMenuScreen;

  // 1. TacticalMenuImageModel BriefingRoom hover highlights (CustomIpca, WCAG HC, Sub-View).
  {
    const auto to_u8 = [](const omega::runtime::DebugImage &img) {
      std::vector<std::uint8_t> out(img.rgba8_pixels.size(), 0U);
      for (std::size_t i = 0U; i < img.rgba8_pixels.size(); ++i)
        out[i] = static_cast<std::uint8_t>(img.rgba8_pixels[i]);
      return out;
    };

    TacticalMenuImageModel base{};
    base.screen = TacticalMenuScreen::Briefing;
    base.selected_row = 0U;
    base.mission_label = "TORONTO 1";
    base.agency_rank_label = "RANK: R5 INTELLIGENCE OFFICER";
    base.campaign_stats_line = "10/18 CLEARED  BEST 18:40";
    base.sub_view_tab_hint = "[A/D | TAB] HUB / BRIEFING / MEDALS / DOSSIER";

    // Out-of-range briefing_hover fails closed.
    TacticalMenuImageModel oob = base;
    oob.briefing_hover = static_cast<TacticalBriefingHover>(10U);
    CheckRejected(oob, "Wave 65 Briefing rejects out-of-range TacticalBriefingHover (10)");
    oob.briefing_hover = static_cast<TacticalBriefingHover>(255U);
    CheckRejected(oob, "Wave 65 Briefing rejects out-of-range TacticalBriefingHover (255)");

    const auto check_hub_mode = [&](TacticalMenuImageModel tmpl, const std::string_view label) {
      TacticalMenuImageModel exp_none = tmpl;
      exp_none.briefing_hover = TacticalBriefingHover::None;
      const auto img_base = BuildTacticalMenuImage(tmpl);
      const auto img_none = BuildTacticalMenuImage(exp_none);
      Check(img_base && img_none && IsFullOpaqueFrame(*img_base) &&
                img_base->rgba8_pixels == img_none->rgba8_pixels,
            std::string("Wave 65 Briefing default hover is bit-exact in ") + std::string(label));
      if (!img_base)
        return;
      const auto u8_base = to_u8(*img_base);

      // Non-selected Return button hover (selected_row == 0U).
      TacticalMenuImageModel m_ret = tmpl;
      m_ret.briefing_hover = TacticalBriefingHover::Return;
      const auto img_ret = BuildTacticalMenuImage(m_ret);
      Check(img_ret && IsFullOpaqueFrame(*img_ret),
            std::string("Wave 65 Briefing Return hover builds in ") + std::string(label));
      if (img_ret) {
        const auto u8_ret = to_u8(*img_ret);
        const std::size_t ret_diff =
            RegionDifferenceBytes(u8_base, u8_ret, kTacticalMenuImageWidth, 506U, 382U, 232U, 42U);
        const std::size_t dep_bleed =
            RegionDifferenceBytes(u8_base, u8_ret, kTacticalMenuImageWidth, 214U, 382U, 268U, 42U);
        Check(ret_diff > 400U && dep_bleed == 0U,
              std::string("Wave 65 Briefing Return hover highlights Return without Deploy bleed in ") +
                  std::string(label));
      }

      // Non-selected Deploy button hover (selected_row == 1U).
      TacticalMenuImageModel m_sel1 = tmpl;
      m_sel1.selected_row = 1U;
      TacticalMenuImageModel m_dep = m_sel1;
      m_dep.briefing_hover = TacticalBriefingHover::Deploy;
      const auto img_sel1 = BuildTacticalMenuImage(m_sel1);
      const auto img_dep = BuildTacticalMenuImage(m_dep);
      Check(img_sel1 && img_dep &&
                RegionDifferenceBytes(to_u8(*img_sel1), to_u8(*img_dep), kTacticalMenuImageWidth,
                                      214U, 382U, 268U, 42U) > 400U &&
                RegionDifferenceBytes(to_u8(*img_sel1), to_u8(*img_dep), kTacticalMenuImageWidth,
                                      506U, 382U, 232U, 42U) == 0U,
            std::string("Wave 65 Briefing Deploy hover highlights Deploy without Return bleed in ") +
                std::string(label));

      // PrevSector & NextSector chevron hover pills without touching globe radar.
      TacticalMenuImageModel m_prev = tmpl;
      m_prev.briefing_hover = TacticalBriefingHover::PrevSector;
      TacticalMenuImageModel m_next = tmpl;
      m_next.briefing_hover = TacticalBriefingHover::NextSector;
      const auto img_prev = BuildTacticalMenuImage(m_prev);
      const auto img_next = BuildTacticalMenuImage(m_next);
      Check(img_prev && img_next &&
                RegionDifferenceBytes(u8_base, to_u8(*img_prev), kTacticalMenuImageWidth, 78U,
                                      246U, 38U, 44U) > 250U &&
                RegionDifferenceBytes(u8_base, to_u8(*img_next), kTacticalMenuImageWidth, 666U,
                                      246U, 38U, 44U) > 250U &&
                RegionDifferenceBytes(u8_base, to_u8(*img_next), kTacticalMenuImageWidth, 738U,
                                      216U, 110U, 110U) == 0U,
            std::string("Wave 65 Briefing Prev/NextSector hover pills render cleanly in ") +
                std::string(label));

      // Tab0..Tab3 pairwise distinct highlights + ToggleRanks highlight.
      std::array<std::vector<std::uint8_t>, 4U> tab_u8{};
      constexpr std::array<TacticalBriefingHover, 4U> kTabs{{
          TacticalBriefingHover::Tab0,
          TacticalBriefingHover::Tab1,
          TacticalBriefingHover::Tab2,
          TacticalBriefingHover::Tab3,
      }};
      bool tabs_ok = true;
      for (std::size_t ti = 0U; ti < 4U; ++ti) {
        TacticalMenuImageModel mt = tmpl;
        mt.briefing_hover = kTabs[ti];
        const auto im = BuildTacticalMenuImage(mt);
        if (!im) {
          tabs_ok = false;
          continue;
        }
        tab_u8[ti] = to_u8(*im);
        const std::uint32_t qx = 524U + static_cast<std::uint32_t>(ti) * 90U;
        if (RegionDifferenceBytes(u8_base, tab_u8[ti], kTacticalMenuImageWidth, qx, 150U, 90U,
                                  26U) <= 200U) {
          tabs_ok = false;
        }
      }
      for (std::size_t a = 0U; a < 4U; ++a) {
        for (std::size_t b = a + 1U; b < 4U; ++b) {
          if (tab_u8[a] == tab_u8[b])
            tabs_ok = false;
        }
      }
      TacticalMenuImageModel m_rank = tmpl;
      m_rank.briefing_hover = TacticalBriefingHover::ToggleRanks;
      const auto img_rank = BuildTacticalMenuImage(m_rank);
      Check(tabs_ok && img_rank &&
                RegionDifferenceBytes(u8_base, to_u8(*img_rank), kTacticalMenuImageWidth, 524U,
                                      116U, 360U, 28U) > 400U,
            std::string("Wave 65 Briefing Tab0..Tab3 and ToggleRanks hovers render distinctly in ") +
                std::string(label));
    };

    check_hub_mode(base, "CustomIpca Hub");
    TacticalMenuImageModel hc_hub = base;
    hc_hub.high_contrast = true;
    check_hub_mode(hc_hub, "WCAG HC Hub");

    // Empty optional telemetry pills stay bit-exact under Tab/ToggleRanks hover.
    TacticalMenuImageModel bare = base;
    bare.agency_rank_label = {};
    bare.sub_view_tab_hint = {};
    TacticalMenuImageModel bare_tab = bare;
    bare_tab.briefing_hover = TacticalBriefingHover::Tab2;
    TacticalMenuImageModel bare_rank = bare;
    bare_rank.briefing_hover = TacticalBriefingHover::ToggleRanks;
    const auto img_bare = BuildTacticalMenuImage(bare);
    const auto img_bare_tab = BuildTacticalMenuImage(bare_tab);
    const auto img_bare_rank = BuildTacticalMenuImage(bare_rank);
    Check(img_bare && img_bare_tab && img_bare_rank &&
              img_bare->rgba8_pixels == img_bare_tab->rgba8_pixels &&
              img_bare->rgba8_pixels == img_bare_rank->rgba8_pixels,
          "Wave 65 Briefing empty rank/tab pills ignore hover bit-exact");

    // Sub-view mode supports Tab0..Tab3 and ToggleRanks hovers too.
    TacticalMenuImageModel sub = base;
    sub.sub_view_heading = "SECTOR BRIEFING // TORONTO1";
    sub.sub_view_lines = {{"STATUS: ACTIVE", "OBJECTIVES: 3"}};
    sub.sub_view_line_count = 2U;
    TacticalMenuImageModel sub_tab = sub;
    sub_tab.briefing_hover = TacticalBriefingHover::Tab1;
    TacticalMenuImageModel sub_rank = sub;
    sub_rank.briefing_hover = TacticalBriefingHover::ToggleRanks;
    const auto img_sub = BuildTacticalMenuImage(sub);
    const auto img_sub_tab = BuildTacticalMenuImage(sub_tab);
    const auto img_sub_rank = BuildTacticalMenuImage(sub_rank);
    Check(img_sub && img_sub_tab && img_sub_rank &&
              RegionDifferenceBytes(to_u8(*img_sub), to_u8(*img_sub_tab), kTacticalMenuImageWidth,
                                    614U, 150U, 90U, 26U) > 200U &&
              RegionDifferenceBytes(to_u8(*img_sub), to_u8(*img_sub_rank), kTacticalMenuImageWidth,
                                    524U, 116U, 360U, 28U) > 400U,
          "Wave 65 Briefing Sub-View renders Tab and ToggleRanks hovers");
  }

  // 2. VanillaCommandCenterViewData hover highlights (VanillaDisc, 640x448).
  {
    constexpr std::uint32_t kW = kVanillaCommandCenterWidth;
    constexpr std::uint32_t kH = kVanillaCommandCenterHeight;
    constexpr std::size_t kBytes = static_cast<std::size_t>(kW) * kH * 4U;
    constexpr std::size_t kTrail = 16U;

    const auto render_cc = [&](const VanillaCommandCenterViewData &d) {
      std::vector<std::uint8_t> out(kBytes + kTrail, 0xA5U);
      RasterizeVanillaCommandCenterRgba8(std::span<std::uint8_t>(out.data(), kBytes), kW, kH, d);
      return out;
    };

    VanillaCommandCenterViewData cc{};
    cc.active_zone_code = "TORONTO1";
    cc.active_zone_label = "TORONTO SECTOR 1";
    cc.selected_row = 0U;
    cc.zones_completed = 6U;
    cc.zones_total = 18U;
    cc.agency_rank_label = "FIELD OFFICER";
    cc.campaign_stats_line = "6/18 CLEARED";
    cc.sub_view_tab_hint = "1:HUB  2:BRIEF  3:MEDALS  4:DOSSIER";

    VanillaCommandCenterViewData cc_none = cc;
    cc_none.hover = VanillaCommandCenterHover::None;
    const auto f_base = render_cc(cc);
    const auto f_none = render_cc(cc_none);

    bool trail_ok = true;
    for (std::size_t i = kBytes; i < kBytes + kTrail; ++i) {
      if (f_base[i] != 0xA5U)
        trail_ok = false;
    }
    Check(f_base == f_none && trail_ok,
          "Wave 65 VanillaCommandCenter default hover is bit-exact with trailing sentinel intact");

    const std::span<const std::uint8_t> s_base(f_base.data(), kBytes);

    // Selected Row0 hover stays bit-exact; non-selected Row2 highlights cleanly.
    VanillaCommandCenterViewData cc_r0 = cc;
    cc_r0.hover = VanillaCommandCenterHover::Row0;
    VanillaCommandCenterViewData cc_r2 = cc;
    cc_r2.hover = VanillaCommandCenterHover::Row2;
    const auto f_r0 = render_cc(cc_r0);
    const auto f_r2 = render_cc(cc_r2);
    const std::span<const std::uint8_t> s_r2(f_r2.data(), kBytes);
    Check(f_r0 == f_base &&
              RegionDifferenceBytes(s_base, s_r2, kW, 40U, 204U, 560U, 34U) > 300U &&
              RegionDifferenceBytes(s_base, s_r2, kW, 40U, 130U, 560U, 30U) == 0U,
          "Wave 65 VanillaCommandCenter Row2 hover highlights non-selected row cleanly");

    // Tab0..Tab3 pairwise distinct highlights in [20, 300) x [88, 110).
    std::array<std::vector<std::uint8_t>, 4U> vtabs{};
    constexpr std::array<VanillaCommandCenterHover, 4U> kVTabs{{
        VanillaCommandCenterHover::Tab0,
        VanillaCommandCenterHover::Tab1,
        VanillaCommandCenterHover::Tab2,
        VanillaCommandCenterHover::Tab3,
    }};
    bool vtabs_ok = true;
    for (std::size_t ti = 0U; ti < 4U; ++ti) {
      VanillaCommandCenterViewData ct = cc;
      ct.hover = kVTabs[ti];
      vtabs[ti] = render_cc(ct);
      const std::uint32_t qx = 20U + static_cast<std::uint32_t>(ti) * 70U;
      if (RegionDifferenceBytes(s_base, std::span<const std::uint8_t>(vtabs[ti].data(), kBytes),
                                kW, qx, 88U, 70U, 22U) <= 150U) {
        vtabs_ok = false;
      }
    }
    for (std::size_t a = 0U; a < 4U; ++a) {
      for (std::size_t b = a + 1U; b < 4U; ++b) {
        if (vtabs[a] == vtabs[b])
          vtabs_ok = false;
      }
    }

    // ToggleRanks ([420, 620) x [56, 82)) and ToggleTheme ([40, 600) x [404, 430)).
    VanillaCommandCenterViewData cc_ranks = cc;
    cc_ranks.hover = VanillaCommandCenterHover::ToggleRanks;
    VanillaCommandCenterViewData cc_theme = cc;
    cc_theme.hover = VanillaCommandCenterHover::ToggleTheme;
    const auto f_ranks = render_cc(cc_ranks);
    const auto f_theme = render_cc(cc_theme);
    const std::span<const std::uint8_t> s_ranks(f_ranks.data(), kBytes);
    const std::span<const std::uint8_t> s_theme(f_theme.data(), kBytes);
    Check(vtabs_ok &&
              RegionDifferenceBytes(s_base, s_ranks, kW, 420U, 56U, 200U, 26U) > 300U &&
              RegionDifferenceBytes(s_base, s_theme, kW, 40U, 404U, 560U, 26U) > 400U &&
              RegionDifferenceBytes(s_base, s_theme, kW, 0U, 0U, kW, 396U) == 0U,
          "Wave 65 VanillaCommandCenter Tab0..Tab3, ToggleRanks, and ToggleTheme hovers render cleanly");
  }

  // 3. CreateAgent BODY / HEAD variant pill rasterizer & hover halves (264x20).
  {
    constexpr std::uint32_t kPW = 264U;
    constexpr std::uint32_t kPH = 20U;
    constexpr std::size_t kPBytes = static_cast<std::size_t>(kPW) * kPH * 4U;
    constexpr std::size_t kTrail = 12U;

    // Undersized buffer stays untouched.
    std::vector<std::uint8_t> short_buf(kPBytes - 1U, 0x5AU);
    RasterizeCreateAgentVariantPillRgba8(short_buf, kPW, kPH, "BODY 1/12  //  HEAD 1/12", false);
    Check(std::all_of(short_buf.begin(), short_buf.end(),
                      [](const std::uint8_t b) { return b == 0x5AU; }),
          "Wave 65 CreateAgent variant pill leaves undersized buffer untouched");

    const auto check_pill_mode = [&](const bool hc, const std::string_view label) {
      std::vector<std::uint8_t> p_sv(kPBytes + kTrail, 0xC3U);
      std::vector<std::uint8_t> p_num(kPBytes + kTrail, 0xC3U);
      std::vector<std::uint8_t> p_oob(kPBytes + kTrail, 0xC3U);
      std::vector<std::uint8_t> p_left(kPBytes + kTrail, 0xC3U);
      std::vector<std::uint8_t> p_right(kPBytes + kTrail, 0xC3U);

      RasterizeCreateAgentVariantPillRgba8(std::span<std::uint8_t>(p_sv.data(), kPBytes), kPW, kPH,
                                           "BODY 3/12  //  HEAD 5/12", hc);
      RasterizeCreateAgentVariantPillRgba8(std::span<std::uint8_t>(p_num.data(), kPBytes), kPW, kPH,
                                           3U, 12U, 5U, 12U, hc, -1);
      RasterizeCreateAgentVariantPillRgba8(std::span<std::uint8_t>(p_oob.data(), kPBytes), kPW, kPH,
                                           3U, 12U, 5U, 12U, hc, 99);
      RasterizeCreateAgentVariantPillRgba8(std::span<std::uint8_t>(p_left.data(), kPBytes), kPW,
                                           kPH, 3U, 12U, 5U, 12U, hc, 0);
      RasterizeCreateAgentVariantPillRgba8(std::span<std::uint8_t>(p_right.data(), kPBytes), kPW,
                                           kPH, 3U, 12U, 5U, 12U, hc, 1);

      bool trail_ok = true;
      for (std::size_t i = kPBytes; i < kPBytes + kTrail; ++i) {
        if (p_sv[i] != 0xC3U || p_left[i] != 0xC3U || p_right[i] != 0xC3U)
          trail_ok = false;
      }

      const std::span<const std::uint8_t> s_base(p_sv.data(), kPBytes);
      const std::span<const std::uint8_t> s_left(p_left.data(), kPBytes);
      const std::span<const std::uint8_t> s_right(p_right.data(), kPBytes);
      const std::size_t left_hit = RegionDifferenceBytes(s_base, s_left, kPW, 2U, 2U, 130U, 16U);
      const std::size_t left_bleed =
          RegionDifferenceBytes(s_base, s_left, kPW, 140U, 2U, 120U, 16U);
      const std::size_t right_hit =
          RegionDifferenceBytes(s_base, s_right, kPW, 132U, 2U, 130U, 16U);
      const std::size_t right_bleed =
          RegionDifferenceBytes(s_base, s_right, kPW, 10U, 2U, 114U, 16U);

      Check(trail_ok && p_sv == p_num && p_sv == p_oob && left_hit > 300U && left_bleed == 0U &&
                right_hit > 300U && right_bleed == 0U && p_left != p_right,
            std::string("Wave 65 CreateAgent BODY/HEAD pill matches both overloads, ignores OOB "
                        "hover_half, and highlights disjoint left/right halves in ") +
                std::string(label));
    };
    check_pill_mode(false, "CustomIpca");
    check_pill_mode(true, "WCAG high_contrast");
  }
}
} // namespace

int main() {
  using omega::runtime::BuildTacticalMenuImage;
  using omega::runtime::CreateAgentPresentation;
  using omega::runtime::TacticalMenuImageModel;
  using omega::runtime::TacticalMenuScreen;

  const TacticalMenuImageModel title{};
  auto first_title = BuildTacticalMenuImage(title);
  auto second_title = BuildTacticalMenuImage(title);
  Check(first_title && second_title && IsFullOpaqueFrame(*first_title),
        "title produces a fully owned opaque 960x540 RGBA frame");
  Check(first_title && second_title &&
            first_title->rgba8_pixels == second_title->rgba8_pixels,
        "title pixels are deterministic");
  Check(first_title &&
            first_title->pixels().size() == first_title->rgba8_pixels.size(),
        "the DebugImage view spans every owned byte");
  Check(first_title && CountWarmCoverageTones(*first_title) >= 4U,
        "selected vector text contains multiple supersampled amber coverage "
        "tones");

  TacticalMenuImageModel second_title_row = title;
  second_title_row.selected_row = 1U;
  auto moved_title_selection = BuildTacticalMenuImage(second_title_row);
  Check(first_title && moved_title_selection &&
            DifferenceCount(*first_title, *moved_title_selection) > 500U,
        "moving the title selection visibly changes the compact menu rows");

  TacticalMenuImageModel create_empty{
      .screen = TacticalMenuScreen::CreateAgent,
      .create_agent_presentation = CreateAgentPresentation::Empty,
  };
  auto empty_image = BuildTacticalMenuImage(create_empty);
  TacticalMenuImageModel create_ready{
      .screen = TacticalMenuScreen::CreateAgent,
      .create_agent_presentation = CreateAgentPresentation::Ready,
      .selected_row = 0U,
      .agent_name = "RAVEN-7",
  };
  auto ready_image = BuildTacticalMenuImage(create_ready);
  TacticalMenuImageModel create_confirmation = create_ready;
  create_confirmation.create_agent_presentation =
      CreateAgentPresentation::Confirmation;
  auto confirmation_image = BuildTacticalMenuImage(create_confirmation);
  Check(empty_image && ready_image && confirmation_image &&
            IsFullOpaqueFrame(*empty_image) &&
            IsFullOpaqueFrame(*ready_image) &&
            IsFullOpaqueFrame(*confirmation_image),
        "all create-agent presentations produce bounded opaque frames");
  Check(
      empty_image && ready_image && confirmation_image &&
          DifferenceCount(*empty_image, *ready_image) > 1000U &&
          DifferenceCount(*ready_image, *confirmation_image) > 1000U,
      "empty, ready, and confirmation create-agent presentations are distinct");

  std::string first_label = "RAVEN-7";
  TacticalMenuImageModel load{
      .screen = TacticalMenuScreen::LoadAgent,
      .selected_row = 1U,
      .saved_agent_labels = {first_label, "NOMAD", "ORION 3"},
      .saved_agent_count = 3U,
  };
  auto load_image = BuildTacticalMenuImage(load);
  Check(load_image && IsFullOpaqueFrame(*load_image),
        "three bounded load-agent labels render into one owned frame");
  if (load_image) {
    const auto owned_pixels = load_image->rgba8_pixels;
    first_label.assign("CHANGED");
    Check(load_image->rgba8_pixels == owned_pixels,
          "rendered pixels do not borrow caller-owned saved-agent text");
  }

  TacticalMenuImageModel empty_load{
      .screen = TacticalMenuScreen::LoadAgent,
      .selected_row = 0U,
  };
  auto empty_load_image = BuildTacticalMenuImage(empty_load);
  Check(
      empty_load_image && load_image &&
          DifferenceCount(*empty_load_image, *load_image) > 1000U,
      "an empty personnel archive is visibly distinct from three saved agents");

  TacticalMenuImageModel briefing{
      .screen = TacticalMenuScreen::Briefing,
      .selected_row = 0U,
      .mission_label = "CARTHAGE 1",
  };
  auto briefing_image = BuildTacticalMenuImage(briefing);
  Check(briefing_image && IsFullOpaqueFrame(*briefing_image),
        "the briefing entry placeholder is a bounded opaque frame");
  Check(first_title && briefing_image &&
            DifferenceCount(*first_title, *briefing_image) > 1000U,
        "title and briefing surfaces are structurally distinct");
  Check(empty_image && ready_image && confirmation_image && load_image &&
            empty_load_image && briefing_image &&
            CountWarmCoverageTones(*empty_image) >= 4U &&
            CountWarmCoverageTones(*ready_image) >= 4U &&
            CountWarmCoverageTones(*confirmation_image) >= 4U &&
            CountWarmCoverageTones(*load_image) >= 4U &&
            CountWarmCoverageTones(*empty_load_image) >= 4U &&
            CountWarmCoverageTones(*briefing_image) >= 4U,
        "all four IPCA tactical menu screens contain supersampled warm amber "
        "coverage tones");

  // Wave 56: TacticalMenuScreen::Briefing optional rank, stats, 6-medal line, and tab hint
  // (bit-exact when empty; pairwise distinct and non-overlapping when populated).
  {
    TacticalMenuImageModel briefing_empty_ext = briefing;
    briefing_empty_ext.agency_rank_label = "";
    briefing_empty_ext.campaign_stats_line = "";
    briefing_empty_ext.agency_medals_line = "";
    briefing_empty_ext.sub_view_tab_hint = "";
    const auto briefing_empty_ext_img = BuildTacticalMenuImage(briefing_empty_ext);
    Check(briefing_image && briefing_empty_ext_img &&
              briefing_empty_ext_img->rgba8_pixels == briefing_image->rgba8_pixels,
          "TacticalMenuScreen::Briefing with empty optional telemetry fields is bit-exact identical to baseline");

    TacticalMenuImageModel b_rank = briefing;
    b_rank.agency_rank_label = "RANK: R6 LEAD OPERATIVE";
    TacticalMenuImageModel b_tab = briefing;
    b_tab.sub_view_tab_hint = "[A/D | TAB] VIEW: MEDALS (3/4)";
    TacticalMenuImageModel b_stats = briefing;
    b_stats.campaign_stats_line = "12/18 CLEARED  BEST 22:14  SCORE 14500";
    TacticalMenuImageModel b_medals = briefing;
    b_medals.agency_medals_line =
        "MEDALS: 6/6  [FIRST DEPLOY, FIELD VETERAN, SENIOR AGENT, CAMPAIGN CLEAR, SHARPSHOOTER, GHOST PROTOCOL]";
    TacticalMenuImageModel b_all = briefing;
    b_all.agency_rank_label = b_rank.agency_rank_label;
    b_all.sub_view_tab_hint = b_tab.sub_view_tab_hint;
    b_all.campaign_stats_line = b_stats.campaign_stats_line;
    b_all.agency_medals_line = b_medals.agency_medals_line;

    const auto img_rank = BuildTacticalMenuImage(b_rank);
    const auto img_tab = BuildTacticalMenuImage(b_tab);
    const auto img_stats = BuildTacticalMenuImage(b_stats);
    const auto img_medals = BuildTacticalMenuImage(b_medals);
    const auto img_all = BuildTacticalMenuImage(b_all);
    Check(img_rank && img_tab && img_stats && img_medals && img_all &&
              IsFullOpaqueFrame(*img_rank) && IsFullOpaqueFrame(*img_tab) &&
              IsFullOpaqueFrame(*img_stats) && IsFullOpaqueFrame(*img_medals) &&
              IsFullOpaqueFrame(*img_all) &&
              DifferenceCount(*briefing_image, *img_rank) > 400U &&
              DifferenceCount(*briefing_image, *img_tab) > 400U &&
              DifferenceCount(*briefing_image, *img_stats) > 400U &&
              DifferenceCount(*briefing_image, *img_medals) > 800U &&
              DifferenceCount(*img_rank, *img_tab) > 400U &&
              DifferenceCount(*img_stats, *img_medals) > 800U &&
              DifferenceCount(*img_medals, *img_all) > 800U,
          "TacticalMenuScreen::Briefing renders distinct opaque WCAG-legible rank, stats, 6-medal, and tab-hint overlays");
    if (briefing_image && img_all) {
      const auto base_u8 = std::span<const std::uint8_t>(
          reinterpret_cast<const std::uint8_t *>(briefing_image->rgba8_pixels.data()),
          briefing_image->rgba8_pixels.size());
      const auto all_u8 = std::span<const std::uint8_t>(
          reinterpret_cast<const std::uint8_t *>(img_all->rgba8_pixels.data()),
          img_all->rgba8_pixels.size());
      Check(RegionDifferenceBytes(base_u8, all_u8, 960U, 106U, 240U, 598U, 56U) == 0U &&
                RegionDifferenceBytes(base_u8, all_u8, 960U, 214U, 382U, 524U, 42U) == 0U,
            "TacticalMenuScreen::Briefing telemetry pills keep mission card and action buttons untouched");
    }

    TacticalMenuImageModel bad_medals = briefing;
    bad_medals.agency_medals_line = "MEDALS\nNONPRINTABLE";
    CheckRejected(bad_medals, "briefing rejects non-printable telemetry bytes");

    const std::string overlong_medals(257U, 'M');
    bad_medals.agency_medals_line = overlong_medals;
    CheckRejected(bad_medals, "briefing rejects >256-byte telemetry lines");

    // Wave 59: TacticalMenuScreen::Briefing sub-view body rendering in CustomIpca & WCAG high_contrast.
    TacticalMenuImageModel b_default_w59 = briefing;
    b_default_w59.high_contrast = false;
    b_default_w59.sub_view_heading = "";
    b_default_w59.sub_view_subheading = "";
    b_default_w59.sub_view_line_count = 0U;
    const auto img_default_w59 = BuildTacticalMenuImage(b_default_w59);
    Check(briefing_image && img_default_w59 &&
              img_default_w59->rgba8_pixels == briefing_image->rgba8_pixels,
          "TacticalMenuScreen::Briefing with default Wave 59 sub-view & high_contrast fields stays bit-exact");

    TacticalMenuImageModel b_sub_brief = briefing;
    b_sub_brief.sub_view_tab_hint = "[A/D | TAB] VIEW: BRIEFING (2/4)";
    b_sub_brief.sub_view_heading = "SECTOR BRIEFING // TORONTO1";
    b_sub_brief.sub_view_subheading = "STATUS: DEPLOY READY";
    b_sub_brief.sub_view_lines = {{
        "SECTOR: TORONTO SECTOR 1",
        "CHECKPOINTS: 3/3 VERIFIED",
        "BEST SCORE: 14500",
        "BEST TIME: 04:12.50",
    }};
    b_sub_brief.sub_view_line_count = 4U;

    TacticalMenuImageModel b_sub_ranks = briefing;
    b_sub_ranks.sub_view_tab_hint = "[A/D | TAB] VIEW: RANKS (3/4)";
    b_sub_ranks.sub_view_heading = "AGENCY RANK LADDER (R1-R8)";
    b_sub_ranks.sub_view_subheading = "R6 LEAD OPERATIVE";
    b_sub_ranks.sub_view_lines = {{
        "R1 RECRUIT              0/18  [EARNED]",
        "R2 FIELD AGENT          2/18  [EARNED]",
        "R3 FIELD OFFICER        5/18  [EARNED]",
        "R4 SENIOR AGENT         8/18  [EARNED]",
        "R5 INTELLIGENCE OFFICER 11/18 [EARNED]",
        "> R6 LEAD OPERATIVE     14/18 [CURRENT]",
        "R7 FIELD SUPERVISOR     16/18 [LOCKED]",
        "R8 IPCA DIRECTOR        18/18 [LOCKED]",
    }};
    b_sub_ranks.sub_view_line_count = 8U;

    TacticalMenuImageModel b_sub_hc = b_sub_ranks;
    b_sub_hc.high_contrast = true;

    TacticalMenuImageModel b_hub_hc = briefing;
    b_hub_hc.high_contrast = true;

    const auto img_sub_brief = BuildTacticalMenuImage(b_sub_brief);
    const auto img_sub_ranks = BuildTacticalMenuImage(b_sub_ranks);
    const auto img_sub_hc = BuildTacticalMenuImage(b_sub_hc);
    const auto img_hub_hc = BuildTacticalMenuImage(b_hub_hc);
    Check(img_sub_brief && img_sub_ranks && img_sub_hc && img_hub_hc &&
              IsFullOpaqueFrame(*img_sub_brief) &&
              IsFullOpaqueFrame(*img_sub_ranks) &&
              IsFullOpaqueFrame(*img_sub_hc) &&
              IsFullOpaqueFrame(*img_hub_hc) &&
              DifferenceCount(*briefing_image, *img_sub_brief) > 5000U &&
              DifferenceCount(*img_sub_brief, *img_sub_ranks) > 5000U &&
              DifferenceCount(*img_sub_ranks, *img_sub_hc) > 5000U &&
              DifferenceCount(*briefing_image, *img_hub_hc) > 5000U,
          "TacticalMenuScreen::Briefing renders distinct opaque CustomIpca & WCAG sub-view cards");
    if (img_sub_hc) {
      const auto hc_u8 = std::span<const std::uint8_t>(
          reinterpret_cast<const std::uint8_t *>(img_sub_hc->rgba8_pixels.data()),
          img_sub_hc->rgba8_pixels.size());
      Check(PixelAtRgba8(hc_u8, 960U, 4U, 4U) ==
                std::array<std::uint8_t, 4U>{0U, 0U, 0U, 255U},
            "TacticalMenuScreen::Briefing high_contrast uses opaque pure-black WCAG background");
    }

    TacticalMenuImageModel bad_sub = b_sub_brief;
    bad_sub.sub_view_line_count = 11U;
    CheckRejected(bad_sub, "briefing rejects >10 sub-view lines");
    bad_sub.sub_view_line_count = 1U;
    bad_sub.sub_view_lines[0U] = "BAD\nLINE";
    CheckRejected(bad_sub, "briefing rejects non-printable sub-view line bytes");
  }

  TacticalMenuImageModel invalid = title;
  invalid.selected_row = 3U;
  CheckRejected(invalid, "title rejects a fourth selection");

  invalid = create_empty;
  invalid.selected_row = 1U;
  CheckRejected(invalid,
                "empty create-agent presentation rejects a phantom row");

  invalid = create_ready;
  invalid.agent_name = {};
  CheckRejected(invalid, "ready create-agent presentation requires a name");

  invalid = create_ready;
  invalid.agent_name = "1234567890123456789012345";
  CheckRejected(invalid, "agent names reject more than 24 bytes");

  invalid = create_ready;
  invalid.agent_name = "BAD\nNAME";
  CheckRejected(invalid, "agent names reject non-printable bytes");

  invalid = load;
  invalid.saved_agent_count = 4U;
  CheckRejected(invalid,
                "load-agent presentation rejects more than three labels");

  invalid = empty_load;
  invalid.selected_row = 1U;
  CheckRejected(invalid,
                "empty load-agent presentation exposes only its back row");

  invalid = load;
  invalid.saved_agent_labels[1] = {};
  CheckRejected(invalid, "counted saved-agent labels must not be empty");

  invalid = briefing;
  invalid.screen = static_cast<TacticalMenuScreen>(255U);
  CheckRejected(invalid, "unknown screen enum values fail closed");

  invalid = create_ready;
  invalid.create_agent_presentation =
      static_cast<CreateAgentPresentation>(255U);
  CheckRejected(invalid, "unknown create-agent enum values fail closed");

  TestPcPauseMenuMissionDossier();
  TestEnhancedHudWeaponSilhouettesAndAlliedRadar();
  TestVanillaFntRendererStylesAndPage4UiStyle();
  TestWave60MouseHitAtParity();
  TestWave61PauseTab0HeaderBar();
  TestWave62HudStanceReloadReticleAndLevelDetailsVanillaParity();
  TestWave63ControlsPolishAndHoverHighlights();
  TestWave64UiHoverHitAndHudParity();
  TestWave65BriefingRoomAndCreateAgentPillHovers();

  if (failures == 0)
    std::cout << "tactical menu image tests passed\n";
  return failures == 0 ? 0 : 1;
}
