#include "omega/multiplayer/mp_sandbox_sync.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

namespace
{
using namespace omega::multiplayer;

int g_failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool NearlyEqual(
    const float a, const float b, const float eps = 1.0e-4F) noexcept
{
    return std::abs(a - b) <= eps;
}

void WriteU32LE(
    std::vector<std::byte>& bytes,
    const std::size_t offset,
    const std::uint32_t value)
{
    bytes[offset + 0U] = static_cast<std::byte>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::byte>((value >> 16U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::byte>((value >> 24U) & 0xFFU);
}

void RecomputePoseCrc(std::vector<std::byte>& wire)
{
    std::vector<std::byte> hashed;
    hashed.reserve(wire.size() - 4U);
    hashed.insert(hashed.end(), wire.begin(), wire.begin() + 16);
    hashed.insert(hashed.end(), wire.begin() + static_cast<std::ptrdiff_t>(kMpPoseHeaderBytes), wire.end());
    WriteU32LE(wire, 16U, ComputeMpCrc32(hashed));
}

[[nodiscard]] SandboxActorPoseFrame MakePose(
    const std::uint8_t slot,
    const std::uint32_t tick,
    const float x,
    const float y,
    const float z,
    const float yaw,
    const float anim_phase = 0.25F,
    const float hp = 100.0F,
    const std::uint8_t flags = kSandboxPoseFlagMoving,
    const std::uint32_t obj_mask = 0x03U)
{
    return SandboxActorPoseFrame{
        .peer_slot = slot,
        .tick = tick,
        .pos = {x, y, z},
        .yaw_radians = yaw,
        .anim_phase = anim_phase,
        .hp = hp,
        .flags = flags,
        .objective_mask = obj_mask,
    };
}
} // namespace

int main()
{
    // 1. Single-pose encode/decode round-trip (exact 60 bytes).
    {
        const auto pose = MakePose(
            2U, 42U, 12.5F, -4.25F, 1.75F, 1.25F, 0.75F, 87.5F,
            kSandboxPoseFlagMoving | kSandboxPoseFlagFiring, 0x05U);
        const auto wire = EncodeSandboxActorPosePacket(0x12345678U, pose);
        Check(wire.has_value(), "single pose encodes cleanly");
        if (wire)
        {
            Check(wire->size() == kMpPoseHeaderBytes + kMpPoseRecordBytes &&
                      wire->size() == 60U,
                  "single pose packet is exact 60 bytes");
            const auto decoded = DecodeSandboxActorPosePacket(*wire);
            Check(decoded.has_value() &&
                      decoded->session_id == 0x12345678U &&
                      decoded->frame == pose,
                  "single pose round-trips identically");
        }
    }

    // 2. Batch encode/decode determinism across scrambled input slot order.
    {
        const std::array<SandboxActorPoseFrame, 3U> batch_a{
            MakePose(3U, 10U, 3.0F, 0.0F, 0.0F, -1.0F),
            MakePose(0U, 10U, 0.0F, 0.0F, 0.0F, 0.5F),
            MakePose(1U, 10U, 1.0F, 2.0F, 3.0F, 2.5F),
        };
        const std::array<SandboxActorPoseFrame, 3U> batch_b{
            batch_a[1U], batch_a[2U], batch_a[0U],
        };
        const auto wire_a = EncodeSandboxActorPoseBatchPacket(77U, batch_a);
        const auto wire_b = EncodeSandboxActorPoseBatchPacket(77U, batch_b);
        Check(wire_a.has_value() && wire_b.has_value() && *wire_a == *wire_b,
              "pose batch encoding is canonical slot-sorted and bit-identical");
        if (wire_a)
        {
            Check(wire_a->size() == kMpPoseHeaderBytes + 3U * kMpPoseRecordBytes &&
                      wire_a->size() <= kMpPoseMaxPacketBytes,
                  "3-peer batch packet is exact 140 bytes (<= 1200)");
            const auto decoded = DecodeSandboxActorPoseBatchPacket(*wire_a);
            Check(decoded.has_value() &&
                      decoded->session_id == 77U &&
                      decoded->kind == MpPosePacketKind::PoseBatch &&
                      decoded->count == 3U &&
                      decoded->frames[0U].peer_slot == 0U &&
                      decoded->frames[1U].peer_slot == 1U &&
                      decoded->frames[2U].peer_slot == 3U,
                  "batch decodes in ascending canonical slot order");
            // Single-pose decoder rejects multi-entry batch.
            const auto single_res = DecodeSandboxActorPosePacket(*wire_a);
            Check(!single_res.has_value() &&
                      single_res.error() == MpSandboxSyncError::InvalidPacketKind,
                  "DecodeSandboxActorPosePacket rejects PoseBatch");
        }
    }

    // 3. 1-bit corruption, framing, reserved bytes, NaN, and bounds rejections.
    {
        const auto valid = EncodeSandboxActorPosePacket(
            99U, MakePose(1U, 5U, 1.0F, 2.0F, 3.0F, 0.25F));
        Check(valid.has_value(), "baseline pose packet encodes");
        if (valid)
        {
            // Flip 1 bit in every byte of the 60-byte packet.
            bool all_flips_rejected = true;
            for (std::size_t i = 0U; i < valid->size(); ++i)
            {
                auto mutated = *valid;
                mutated[i] ^= std::byte{0x01U};
                if (DecodeSandboxActorPoseBatchPacket(mutated).has_value())
                    all_flips_rejected = false;
            }
            Check(all_flips_rejected, "every 1-bit flip in 60-byte pose packet is rejected");

            // Bad magic.
            auto bad_magic = *valid;
            bad_magic[0U] = std::byte{'X'};
            Check(DecodeSandboxActorPoseBatchPacket(bad_magic).error() ==
                      MpSandboxSyncError::BadMagic,
                  "bad magic rejected");

            // Unsupported version.
            auto bad_ver = *valid;
            bad_ver[8U] = std::byte{2U};
            RecomputePoseCrc(bad_ver);
            Check(DecodeSandboxActorPoseBatchPacket(bad_ver).error() ==
                      MpSandboxSyncError::UnsupportedVersion,
                  "unsupported version rejected");

            // Trailing byte -> LengthMismatch.
            auto trailing = *valid;
            trailing.push_back(std::byte{0U});
            Check(DecodeSandboxActorPoseBatchPacket(trailing).error() ==
                      MpSandboxSyncError::LengthMismatch,
                  "trailing byte rejected with LengthMismatch");

            // Oversized (> 1200 bytes) -> PacketTooLarge.
            std::vector<std::byte> oversized(kMpPoseMaxPacketBytes + 1U, std::byte{0U});
            Check(DecodeSandboxActorPoseBatchPacket(oversized).error() ==
                      MpSandboxSyncError::PacketTooLarge,
                  "oversized packet rejected with PacketTooLarge");

            // Non-zero reserved byte with recomputed CRC -> NonZeroReserved.
            auto bad_res = *valid;
            bad_res[kMpPoseHeaderBytes + 2U] = std::byte{1U};
            RecomputePoseCrc(bad_res);
            Check(DecodeSandboxActorPoseBatchPacket(bad_res).error() ==
                      MpSandboxSyncError::NonZeroReserved,
                  "non-zero reserved field rejected with NonZeroReserved");

            // Reserved weapon slot 3 (0x30) alone or combined with valid flags -> InvalidFlags.
            for (const std::uint8_t bad_flag_byte :
                 {std::uint8_t{0x30U},
                  static_cast<std::uint8_t>(kSandboxPoseFlagMoving | 0x30U),
                  static_cast<std::uint8_t>(kSandboxPoseFlagAiming | 0x30U),
                  static_cast<std::uint8_t>(kSandboxPoseFlagReloading | 0x30U)})
            {
                auto bad_flags = *valid;
                bad_flags[kMpPoseHeaderBytes + 1U] = static_cast<std::byte>(bad_flag_byte);
                RecomputePoseCrc(bad_flags);
                Check(DecodeSandboxActorPoseBatchPacket(bad_flags).error() ==
                          MpSandboxSyncError::InvalidFlags,
                      "reserved weapon-slot flag rejected with InvalidFlags");
            }

            // Wave 63: kSandboxPoseFlagAiming (0x40) and kSandboxPoseFlagReloading (0x80)
            // round-trip cleanly with zero wire-size change (60 bytes) and preserve weapon slot.
            for (const std::uint8_t action_flags :
                 {kSandboxPoseFlagAiming,
                  kSandboxPoseFlagReloading,
                  static_cast<std::uint8_t>(
                      kSandboxPoseFlagMoving | kSandboxPoseFlagCrouching |
                      kSandboxPoseFlagAiming | kSandboxPoseFlagReloading |
                      PackSandboxPoseWeaponSlotFlag(kSandboxPoseWeaponSlotSidearm))})
            {
                const auto action_pose = MakePose(
                    1U, 77U, 1.5F, -3.5F, 2.0F, 0.25F, 0.5F, 85.0F, action_flags, 0x05U);
                const auto action_wire =
                    EncodeSandboxActorPosePacket(0x55AA1122U, action_pose);
                Check(action_wire.has_value() &&
                          action_wire->size() == kMpPoseHeaderBytes + kMpPoseRecordBytes,
                      "aiming/reloading pose encodes cleanly at 60-byte wire size");
                if (action_wire)
                {
                    const auto decoded_action = DecodeSandboxActorPosePacket(*action_wire);
                    Check(decoded_action.has_value() &&
                              decoded_action->frame == action_pose &&
                              decoded_action->frame.flags == action_flags,
                          "aiming/reloading pose flags round-trip identically over OOPOSE01");
                }
            }

            // Weapon slot pack/unpack + round-trip (Primary, Sidearm, Gadget) and clamp on >= 3.
            Check(PackSandboxPoseWeaponSlotFlag(kSandboxPoseWeaponSlotPrimary) == 0x00U &&
                      PackSandboxPoseWeaponSlotFlag(kSandboxPoseWeaponSlotSidearm) == 0x10U &&
                      PackSandboxPoseWeaponSlotFlag(kSandboxPoseWeaponSlotGadget) == 0x20U &&
                      PackSandboxPoseWeaponSlotFlag(3U) == 0x00U &&
                      PackSandboxPoseWeaponSlotFlag(99U) == 0x00U &&
                      UnpackSandboxPoseWeaponSlot(0x0FU) == kSandboxPoseWeaponSlotPrimary &&
                      UnpackSandboxPoseWeaponSlot(0x15U) == kSandboxPoseWeaponSlotSidearm &&
                      UnpackSandboxPoseWeaponSlot(0x2AU) == kSandboxPoseWeaponSlotGadget &&
                      UnpackSandboxPoseWeaponSlot(0x30U) == kSandboxPoseWeaponSlotPrimary,
                  "Pack/UnpackSandboxPoseWeaponSlot helpers round-trip and clamp safely");

            for (const std::uint8_t wslot : {kSandboxPoseWeaponSlotPrimary,
                                             kSandboxPoseWeaponSlotSidearm,
                                             kSandboxPoseWeaponSlotGadget})
            {
                const auto slotted_pose = MakePose(
                    2U, 55U, 4.0F, -2.0F, 1.0F, 0.5F, 0.35F, 90.0F,
                    static_cast<std::uint8_t>(
                        kSandboxPoseFlagMoving | PackSandboxPoseWeaponSlotFlag(wslot)),
                    0x07U);
                const auto slotted_wire = EncodeSandboxActorPosePacket(0x55AA1122U, slotted_pose);
                Check(slotted_wire.has_value(), "slotted pose encodes cleanly");
                if (slotted_wire)
                {
                    const auto decoded_slotted = DecodeSandboxActorPosePacket(*slotted_wire);
                    Check(decoded_slotted.has_value() &&
                              decoded_slotted->frame == slotted_pose &&
                              UnpackSandboxPoseWeaponSlot(decoded_slotted->frame.flags) == wslot,
                          "weapon slot flags round-trip identically over OOPOSE01");
                }
            }

            // Wire-injected NaN coordinate with recomputed CRC -> NonFiniteValue.
            auto wire_nan = *valid;
            const std::uint32_t nan_bits =
                std::bit_cast<std::uint32_t>(std::numeric_limits<float>::quiet_NaN());
            WriteU32LE(wire_nan, kMpPoseHeaderBytes + 8U, nan_bits);
            RecomputePoseCrc(wire_nan);
            Check(DecodeSandboxActorPoseBatchPacket(wire_nan).error() ==
                      MpSandboxSyncError::NonFiniteValue,
                  "wire-injected NaN coordinate rejected with NonFiniteValue");
        }

        // Encode-side rejections.
        auto nan_pose = MakePose(0U, 1U, std::numeric_limits<float>::quiet_NaN(), 0.0F, 0.0F, 0.0F);
        Check(EncodeSandboxActorPosePacket(1U, nan_pose).error() ==
                  MpSandboxSyncError::NonFiniteValue,
              "NaN position rejected on encode");

        auto oob_slot = MakePose(kMpMaxSquadSlots, 1U, 0.0F, 0.0F, 0.0F, 0.0F);
        Check(EncodeSandboxActorPosePacket(1U, oob_slot).error() ==
                  MpSandboxSyncError::InvalidSlotIndex,
              "slot >= 4 rejected on encode");

        auto neg_hp = MakePose(0U, 1U, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, -1.0F);
        Check(EncodeSandboxActorPosePacket(1U, neg_hp).error() ==
                  MpSandboxSyncError::OutOfRangeValue,
              "negative HP rejected on encode");

        const std::array<SandboxActorPoseFrame, 2U> dup_slots{
            MakePose(1U, 1U, 0.0F, 0.0F, 0.0F, 0.0F),
            MakePose(1U, 2U, 1.0F, 0.0F, 0.0F, 0.0F),
        };
        Check(EncodeSandboxActorPoseBatchPacket(1U, dup_slots).error() ==
                  MpSandboxSyncError::DuplicateSlot,
              "duplicate slot in batch rejected");
    }

    // 4. Shortest-arc yaw interpolation across +-pi and linear pos/hp/phase blend.
    {
        const auto a = MakePose(1U, 10U, 0.0F, 10.0F, 2.0F, 3.0F, 0.2F, 100.0F,
            static_cast<std::uint8_t>(
                kSandboxPoseFlagMoving |
                PackSandboxPoseWeaponSlotFlag(kSandboxPoseWeaponSlotSidearm)),
            0x01U);
        const auto b = MakePose(1U, 20U, 4.0F, 14.0F, 6.0F, -3.0F, 0.6F, 60.0F,
            static_cast<std::uint8_t>(
                kSandboxPoseFlagCrouching |
                PackSandboxPoseWeaponSlotFlag(kSandboxPoseWeaponSlotGadget)),
            0x03U);
        const auto mid_a = InterpolateSandboxActorPose(a, b, 0.25F);
        const auto mid = InterpolateSandboxActorPose(a, b, 0.5F);
        Check(mid_a.has_value() &&
                  UnpackSandboxPoseWeaponSlot(mid_a->flags) == kSandboxPoseWeaponSlotSidearm &&
                  mid.has_value() &&
                  UnpackSandboxPoseWeaponSlot(mid->flags) == kSandboxPoseWeaponSlotGadget,
              "interpolation preserves discrete weapon slot across midpoint");
        if (mid)
        {
            Check(NearlyEqual(mid->pos[0U], 2.0F) &&
                      NearlyEqual(mid->pos[1U], 12.0F) &&
                      NearlyEqual(mid->pos[2U], 4.0F) &&
                      NearlyEqual(mid->anim_phase, 0.4F) &&
                      NearlyEqual(mid->hp, 80.0F),
                  "position, anim_phase, and hp interpolate linearly");
            // +3.0 rad and -3.0 rad are ~0.283 rad apart across +-pi; midpoint must be at +-pi.
            Check(std::abs(mid->yaw_radians) > 3.13F,
                  "yaw interpolates along shortest arc across +-pi (not through 0)");
        }

        // Reverse direction (-3.0 -> +3.0) also wraps across +-pi.
        const auto mid_rev = InterpolateSandboxActorPose(b, a, 0.5F);
        Check(mid_rev.has_value() && std::abs(mid_rev->yaw_radians) > 3.13F,
              "reverse yaw interpolation crosses +-pi along shortest arc");

        // Reject out-of-range / NaN alpha.
        Check(!InterpolateSandboxActorPose(a, b, -0.1F).has_value() &&
                  !InterpolateSandboxActorPose(a, b, 1.1F).has_value() &&
                  !InterpolateSandboxActorPose(a, b, std::numeric_limits<float>::quiet_NaN()).has_value(),
              "invalid alpha values are rejected");

        // Wave 63: interpolation preserves discrete Aiming / Reloading pose flags across midpoint.
        const auto aim_a = MakePose(2U, 30U, 0.0F, 0.0F, 0.0F, 0.0F, 0.1F, 100.0F,
            static_cast<std::uint8_t>(kSandboxPoseFlagCrouching | kSandboxPoseFlagAiming), 0x01U);
        const auto reload_b = MakePose(2U, 40U, 2.0F, 0.0F, 0.0F, 0.5F, 0.5F, 100.0F,
            static_cast<std::uint8_t>(kSandboxPoseFlagReloading |
                PackSandboxPoseWeaponSlotFlag(kSandboxPoseWeaponSlotSidearm)),
            0x01U);
        const auto interp_before = InterpolateSandboxActorPose(aim_a, reload_b, 0.25F);
        const auto interp_after = InterpolateSandboxActorPose(aim_a, reload_b, 0.75F);
        Check(interp_before.has_value() &&
                  (interp_before->flags & kSandboxPoseFlagAiming) != 0U &&
                  (interp_before->flags & kSandboxPoseFlagReloading) == 0U &&
                  interp_after.has_value() &&
                  (interp_after->flags & kSandboxPoseFlagReloading) != 0U &&
                  (interp_after->flags & kSandboxPoseFlagAiming) == 0U &&
                  UnpackSandboxPoseWeaponSlot(interp_after->flags) ==
                      kSandboxPoseWeaponSlotSidearm,
              "interpolation preserves Aiming and Reloading pose flags across midpoint");
    }

    // 5. SandboxPeerPoseHistory monotonic push, stale drop, wraparound, and interpolation.
    {
        SandboxPeerPoseHistory history;
        Check(history.Empty() && !history.Latest().has_value(), "history starts empty");
        Check(history.Push(MakePose(1U, 10U, 0.0F, 0.0F, 0.0F, 0.0F), 100U),
              "first pose accepted");
        Check(!history.Push(MakePose(1U, 10U, 5.0F, 0.0F, 0.0F, 0.0F), 150U),
              "duplicate tick rejected");
        Check(!history.Push(MakePose(1U, 9U, 5.0F, 0.0F, 0.0F, 0.0F), 150U),
              "older tick rejected");
        Check(history.Push(MakePose(1U, 11U, 10.0F, 0.0F, 0.0F, 1.0F), 200U),
              "newer tick accepted");

        // Sample at render_time=200 with delay=50 -> sample_time=150 -> alpha=0.5 -> x=5.0, yaw=0.5.
        const auto sampled = history.SampleInterpolated(200U, 50U);
        Check(sampled.has_value() &&
                  NearlyEqual(sampled->pos[0U], 5.0F) &&
                  NearlyEqual(sampled->yaw_radians, 0.5F),
              "history interpolates smoothly at midpoint timestamp");

        // Push 12 more poses to exercise ring wraparound past capacity 8.
        for (std::uint32_t t = 12U; t < 24U; ++t)
        {
            Check(history.Push(
                      MakePose(1U, t, static_cast<float>(t), 0.0F, 0.0F, 0.0F),
                      200U + static_cast<std::uint64_t>(t - 11U) * 50U),
                  "ring wraparound push succeeds");
        }
        Check(history.Size() == kMpPoseHistoryCapacity &&
                  history.TotalAccepted() == 14U &&
                  history.Latest().has_value() &&
                  history.Latest()->tick == 23U,
              "history preserves fixed capacity and latest pose across wraparound");

        history.Clear();
        Check(history.Empty() && history.TotalAccepted() == 0U, "Clear resets history");
    }

    if (g_failures == 0)
        std::cout << "omega_mp_sandbox_sync_tests: all checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
