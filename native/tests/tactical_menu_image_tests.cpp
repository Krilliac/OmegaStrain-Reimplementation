#include "omega/runtime/tactical_menu_image.h"

#include "enhanced_tactical_hud_view.h"
#include "pc_pause_menu_view.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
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

  if (failures == 0)
    std::cout << "tactical menu image tests passed\n";
  return failures == 0 ? 0 : 1;
}
