#include "omega/multiplayer/mp_coop_events.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <span>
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

void RecomputeCoopCrc(std::vector<std::byte>& wire)
{
    std::vector<std::byte> hashed;
    hashed.reserve(wire.size() - 4U);
    hashed.insert(hashed.end(), wire.begin(), wire.begin() + 16);
    hashed.insert(
        hashed.end(),
        wire.begin() + static_cast<std::ptrdiff_t>(kMpCoopHeaderBytes),
        wire.end());
    WriteU32LE(wire, 16U, ComputeMpCrc32(hashed));
}

[[nodiscard]] CoopGameplayEvent MakeWeaponShot(
    const std::uint8_t slot,
    const std::uint32_t seq,
    const std::uint32_t tick,
    const std::uint16_t weapon_id = 104U)
{
    return CoopGameplayEvent{
        .peer_slot = slot,
        .event_seq = seq,
        .tick = tick,
        .kind = CoopEventKind::WeaponShot,
        .flags = 0U,
        .weapon_item_id = weapon_id,
        .target_index = 0U,
        .mask = 0U,
        .vec_a = {12.5F, -4.25F, 1.75F},
        .vec_b = {0.0F, 1.0F, -0.125F},
        .scalar_a = 0.0F,
        .scalar_b = 0.0F,
    };
}

[[nodiscard]] CoopGameplayEvent MakeThrowableToss(
    const std::uint8_t slot,
    const std::uint32_t seq,
    const std::uint32_t tick,
    const float fuse_seconds = 3.5F)
{
    return CoopGameplayEvent{
        .peer_slot = slot,
        .event_seq = seq,
        .tick = tick,
        .kind = CoopEventKind::ThrowableToss,
        .flags = 0U,
        .weapon_item_id = 301U,
        .target_index = 0U,
        .mask = 0U,
        .vec_a = {2.0F, 3.0F, 1.5F},
        .vec_b = {8.5F, -2.5F, 6.0F},
        .scalar_a = fuse_seconds,
        .scalar_b = 0.0F,
    };
}

[[nodiscard]] CoopGameplayEvent MakeNpcDamaged(
    const std::uint8_t slot,
    const std::uint32_t seq,
    const std::uint32_t tick,
    const std::uint32_t target_index,
    const float damage,
    const float remaining_hp,
    const bool neutralized)
{
    return CoopGameplayEvent{
        .peer_slot = slot,
        .event_seq = seq,
        .tick = tick,
        .kind = CoopEventKind::NpcDamaged,
        .flags = neutralized
                     ? kCoopEventFlagNeutralized
                     : static_cast<std::uint8_t>(0U),
        .weapon_item_id = 104U,
        .target_index = target_index,
        .mask = 0U,
        .vec_a = {0.0F, 0.0F, 0.0F},
        .vec_b = {0.0F, 0.0F, 0.0F},
        .scalar_a = damage,
        .scalar_b = remaining_hp,
    };
}

[[nodiscard]] CoopGameplayEvent MakeObjectiveCompleted(
    const std::uint8_t slot,
    const std::uint32_t seq,
    const std::uint32_t tick,
    const std::uint32_t objective_node_id,
    const std::uint32_t shared_mask)
{
    return CoopGameplayEvent{
        .peer_slot = slot,
        .event_seq = seq,
        .tick = tick,
        .kind = CoopEventKind::ObjectiveCompleted,
        .flags = 0U,
        .weapon_item_id = 0U,
        .target_index = objective_node_id,
        .mask = shared_mask,
        .vec_a = {0.0F, 0.0F, 0.0F},
        .vec_b = {0.0F, 0.0F, 0.0F},
        .scalar_a = 0.0F,
        .scalar_b = 0.0F,
    };
}

[[nodiscard]] CoopGameplayEvent MakeCheckpointSynced(
    const std::uint8_t slot,
    const std::uint32_t seq,
    const std::uint32_t tick,
    const std::uint32_t checkpoint_mask)
{
    return CoopGameplayEvent{
        .peer_slot = slot,
        .event_seq = seq,
        .tick = tick,
        .kind = CoopEventKind::CheckpointSynced,
        .flags = 0U,
        .weapon_item_id = 0U,
        .target_index = 0U,
        .mask = checkpoint_mask,
        .vec_a = {0.0F, 0.0F, 0.0F},
        .vec_b = {0.0F, 0.0F, 0.0F},
        .scalar_a = 0.0F,
        .scalar_b = 0.0F,
    };
}
} // namespace

int main()
{
    // 1. Round-trip encode/decode for all 5 CoopEventKind variants + helper checks.
    {
        Check(CoopEventKindName(CoopEventKind::WeaponShot) == "WeaponShot" &&
                  CoopEventKindName(CoopEventKind::ThrowableToss) == "ThrowableToss" &&
                  CoopEventKindName(CoopEventKind::NpcDamaged) == "NpcDamaged" &&
                  CoopEventKindName(CoopEventKind::ObjectiveCompleted) == "ObjectiveCompleted" &&
                  CoopEventKindName(CoopEventKind::CheckpointSynced) == "CheckpointSynced",
              "CoopEventKindName returns expected names for all 5 kinds");
        Check(CoopEventValidFlagsMask(CoopEventKind::NpcDamaged) == kCoopEventFlagNeutralized &&
                  CoopEventValidFlagsMask(CoopEventKind::WeaponShot) == 0U &&
                  CoopEventValidFlagsMask(CoopEventKind::ThrowableToss) == 0U &&
                  CoopEventValidFlagsMask(CoopEventKind::ObjectiveCompleted) == 0U &&
                  CoopEventValidFlagsMask(CoopEventKind::CheckpointSynced) == 0U,
              "CoopEventValidFlagsMask enforces per-kind flag masks");
        Check(MpCoopEventErrorName(MpCoopEventError::ChecksumMismatch) == "ChecksumMismatch",
              "MpCoopEventErrorName returns non-empty error names");

        const std::array<CoopGameplayEvent, 6U> all_kinds{
            MakeWeaponShot(0U, 1U, 100U, 205U),
            MakeThrowableToss(1U, 2U, 101U, 4.25F),
            MakeNpcDamaged(2U, 3U, 102U, 17U, 35.5F, 64.5F, false),
            MakeNpcDamaged(2U, 4U, 103U, 17U, 64.5F, 0.0F, true),
            MakeObjectiveCompleted(3U, 5U, 104U, 42U, 0x05U),
            MakeCheckpointSynced(0U, 6U, 105U, 0x18U),
        };

        const auto wire = EncodeCoopEventBatchPacket(0x13572468U, all_kinds);
        Check(wire.has_value(), "all 5 CoopEventKind records encode cleanly");
        if (wire)
        {
            const std::size_t expected_size =
                kMpCoopHeaderBytes + all_kinds.size() * kMpCoopRecordBytes;
            Check(wire->size() == expected_size && expected_size == 356U,
                  "6-event batch wire size is exact 20 + 6*56 = 356 bytes");
            const auto decoded = DecodeCoopEventBatchPacket(*wire);
            Check(decoded.has_value() &&
                      decoded->session_id == 0x13572468U &&
                      decoded->count == all_kinds.size(),
                  "6-event batch decodes with matching session_id and count");
            if (decoded)
            {
                const auto span = decoded->EventsSpan();
                bool all_match = (span.size() == all_kinds.size());
                for (std::size_t i = 0U; i < all_kinds.size() && all_match; ++i)
                {
                    if (!(span[i] == all_kinds[i]))
                        all_match = false;
                }
                Check(all_match, "all 5 CoopEventKind variants round-trip identically");
            }
        }

        // Negative zero normalizes to +0.0F deterministically on wire.
        auto neg_zero = MakeWeaponShot(1U, 1U, 10U);
        neg_zero.vec_a = {-0.0F, -0.0F, -0.0F};
        neg_zero.vec_b = {-0.0F, 1.0F, -0.0F};
        neg_zero.scalar_a = -0.0F;
        neg_zero.scalar_b = -0.0F;
        auto pos_zero = neg_zero;
        pos_zero.vec_a = {0.0F, 0.0F, 0.0F};
        pos_zero.vec_b = {0.0F, 1.0F, 0.0F};
        pos_zero.scalar_a = 0.0F;
        pos_zero.scalar_b = 0.0F;
        const auto w_neg = EncodeCoopEventBatchPacket(
            55U, std::span<const CoopGameplayEvent>(&neg_zero, 1U));
        const auto w_pos = EncodeCoopEventBatchPacket(
            55U, std::span<const CoopGameplayEvent>(&pos_zero, 1U));
        Check(w_neg.has_value() && w_pos.has_value() && *w_neg == *w_pos,
              "-0.0F normalizes to +0.0F deterministically in OOCOOP01 wire output");

        // Decode-side -0.0F normalization round-trip: even if a wire packet
        // carries raw IEEE-754 -0.0F (0x80000000) with a valid CRC-32,
        // DecodeRecord normalizes all 8 float fields to canonical +0.0F bits.
        if (w_pos)
        {
            auto wire_neg_zero = *w_pos;
            const std::uint32_t neg_zero_bits = std::bit_cast<std::uint32_t>(-0.0F);
            for (std::size_t field = 0U; field < 8U; ++field)
                WriteU32LE(wire_neg_zero, kMpCoopHeaderBytes + 24U + field * 4U, neg_zero_bits);
            RecomputeCoopCrc(wire_neg_zero);

            const auto decoded_neg = DecodeCoopEventBatchPacket(wire_neg_zero);
            Check(decoded_neg.has_value() && decoded_neg->count == 1U,
                  "wire packet with raw -0.0F fields decodes cleanly");
            if (decoded_neg)
            {
                const CoopGameplayEvent& ev = decoded_neg->events[0U];
                const std::array<float, 8U> floats{
                    ev.vec_a[0U], ev.vec_a[1U], ev.vec_a[2U],
                    ev.vec_b[0U], ev.vec_b[1U], ev.vec_b[2U],
                    ev.scalar_a, ev.scalar_b,
                };
                bool all_pos_zero_bits = true;
                for (const float f : floats)
                {
                    if (std::bit_cast<std::uint32_t>(f) != 0U || std::signbit(f))
                        all_pos_zero_bits = false;
                }
                Check(all_pos_zero_bits,
                      "DecodeRecord normalizes raw wire -0.0F to canonical +0.0F bits");

                const auto reencoded = EncodeCoopEventBatchPacket(
                    55U, std::span<const CoopGameplayEvent>(&ev, 1U));
                auto all_zero_ev = pos_zero;
                all_zero_ev.vec_b = {0.0F, 0.0F, 0.0F};
                const auto canonical_wire = EncodeCoopEventBatchPacket(
                    55U, std::span<const CoopGameplayEvent>(&all_zero_ev, 1U));
                Check(reencoded.has_value() && canonical_wire.has_value() &&
                          *reencoded == *canonical_wire,
                      "decoded -0.0F event round-trips to canonical +0.0F wire bytes");
            }
        }
    }

    // 2. Max batch (16 events) fits well inside kMpMaxPacketBytes (916 <= 1200 B).
    {
        std::array<CoopGameplayEvent, kMpCoopMaxEventsPerPacket> max_batch{};
        for (std::size_t i = 0U; i < max_batch.size(); ++i)
        {
            max_batch[i] = MakeWeaponShot(
                static_cast<std::uint8_t>(i % kMpMaxSquadSlots),
                static_cast<std::uint32_t>(i + 1U),
                static_cast<std::uint32_t>(200U + i),
                static_cast<std::uint16_t>(10U + i));
        }
        const auto wire = EncodeCoopEventBatchPacket(999U, max_batch);
        Check(wire.has_value(), "max 16-event batch encodes cleanly");
        if (wire)
        {
            Check(wire->size() == kMpCoopMaxEncodedPacketBytes &&
                      wire->size() == 916U &&
                      wire->size() <= kMpMaxPacketBytes,
                  "max 16-event batch is exact 916 bytes (<= 1,200 B ceiling)");
            const auto decoded = DecodeCoopEventBatchPacket(*wire);
            Check(decoded.has_value() && decoded->count == kMpCoopMaxEventsPerPacket,
                  "max 16-event batch decodes cleanly");
            if (decoded)
            {
                bool all_match = true;
                for (std::size_t i = 0U; i < max_batch.size(); ++i)
                {
                    if (!(decoded->events[i] == max_batch[i]))
                        all_match = false;
                }
                Check(all_match, "all 16 events in max batch round-trip identically");
            }
        }
    }

    // 3. Encode-side fail-closed validation rejections.
    {
        const auto good = MakeWeaponShot(1U, 1U, 10U);
        Check(EncodeCoopEventBatchPacket(
                  0U, std::span<const CoopGameplayEvent>(&good, 1U))
                      .error() == MpCoopEventError::InvalidSessionId,
              "session_id == 0 rejected on encode");
        Check(EncodeCoopEventBatchPacket(1U, std::span<const CoopGameplayEvent>{}).error() ==
                  MpCoopEventError::InvalidEventCount,
              "empty event batch rejected on encode");

        std::array<CoopGameplayEvent, kMpCoopMaxEventsPerPacket + 1U> too_many{};
        for (std::size_t i = 0U; i < too_many.size(); ++i)
            too_many[i] = MakeWeaponShot(0U, static_cast<std::uint32_t>(i + 1U), 1U);
        Check(EncodeCoopEventBatchPacket(1U, too_many).error() ==
                  MpCoopEventError::InvalidEventCount,
              "17-event batch (> 16) rejected on encode");

        auto bad_slot = good;
        bad_slot.peer_slot = kMpMaxSquadSlots;
        Check(ValidateCoopGameplayEvent(bad_slot).error() ==
                  MpCoopEventError::InvalidSlotIndex,
              "slot >= kMpMaxSquadSlots rejected");

        auto zero_seq = good;
        zero_seq.event_seq = 0U;
        Check(ValidateCoopGameplayEvent(zero_seq).error() ==
                  MpCoopEventError::InvalidSequence,
              "event_seq == 0 rejected");

        auto bad_kind_zero = good;
        bad_kind_zero.kind = static_cast<CoopEventKind>(0U);
        Check(ValidateCoopGameplayEvent(bad_kind_zero).error() ==
                  MpCoopEventError::InvalidEventKind,
              "kind == 0 rejected");

        auto bad_kind_high = good;
        bad_kind_high.kind = static_cast<CoopEventKind>(6U);
        Check(ValidateCoopGameplayEvent(bad_kind_high).error() ==
                  MpCoopEventError::InvalidEventKind,
              "kind == 6 rejected");

        // Invalid flags per kind.
        auto shot_flag = good;
        shot_flag.flags = kCoopEventFlagNeutralized;
        Check(ValidateCoopGameplayEvent(shot_flag).error() ==
                  MpCoopEventError::InvalidFlags,
              "non-zero flags rejected on WeaponShot");

        auto toss_flag = MakeThrowableToss(1U, 1U, 10U);
        toss_flag.flags = 0x01U;
        Check(ValidateCoopGameplayEvent(toss_flag).error() ==
                  MpCoopEventError::InvalidFlags,
              "non-zero flags rejected on ThrowableToss");

        auto dmg_flag = MakeNpcDamaged(1U, 1U, 10U, 2U, 25.0F, 75.0F, false);
        dmg_flag.flags = 0x02U;
        Check(ValidateCoopGameplayEvent(dmg_flag).error() ==
                  MpCoopEventError::InvalidFlags,
              "unused flag bit 0x02 rejected on NpcDamaged");

        auto obj_flag = MakeObjectiveCompleted(1U, 1U, 10U, 1U, 0x01U);
        obj_flag.flags = 0x01U;
        Check(ValidateCoopGameplayEvent(obj_flag).error() ==
                  MpCoopEventError::InvalidFlags,
              "non-zero flags rejected on ObjectiveCompleted");

        auto cp_flag = MakeCheckpointSynced(1U, 1U, 10U, 0x01U);
        cp_flag.flags = 0x01U;
        Check(ValidateCoopGameplayEvent(cp_flag).error() ==
                  MpCoopEventError::InvalidFlags,
              "non-zero flags rejected on CheckpointSynced");

        // NaN / Inf checks.
        const float nan_f = std::numeric_limits<float>::quiet_NaN();
        const float inf_f = std::numeric_limits<float>::infinity();

        auto nan_vec_a = good;
        nan_vec_a.vec_a[1U] = nan_f;
        Check(ValidateCoopGameplayEvent(nan_vec_a).error() ==
                  MpCoopEventError::NonFiniteValue,
              "NaN vec_a rejected");

        auto inf_vec_b = good;
        inf_vec_b.vec_b[2U] = -inf_f;
        Check(ValidateCoopGameplayEvent(inf_vec_b).error() ==
                  MpCoopEventError::NonFiniteValue,
              "-Inf vec_b rejected");

        auto nan_scalar = MakeNpcDamaged(1U, 1U, 10U, 0U, nan_f, 50.0F, false);
        Check(ValidateCoopGameplayEvent(nan_scalar).error() ==
                  MpCoopEventError::NonFiniteValue,
              "NaN scalar_a rejected");

        auto inf_scalar_b = MakeNpcDamaged(1U, 1U, 10U, 0U, 10.0F, inf_f, false);
        Check(ValidateCoopGameplayEvent(inf_scalar_b).error() ==
                  MpCoopEventError::NonFiniteValue,
              "+Inf scalar_b rejected");

        // Out-of-range coordinate & scalar bounds.
        auto oob_vec_a = good;
        oob_vec_a.vec_a[0U] = kMpCoopMaxCoordinateAbs + 1.0F;
        Check(ValidateCoopGameplayEvent(oob_vec_a).error() ==
                  MpCoopEventError::OutOfRangeValue,
              "vec_a > 1e6 rejected");

        auto oob_vec_b = good;
        oob_vec_b.vec_b[0U] = -(kMpCoopMaxCoordinateAbs + 1.0F);
        Check(ValidateCoopGameplayEvent(oob_vec_b).error() ==
                  MpCoopEventError::OutOfRangeValue,
              "vec_b < -1e6 rejected");

        auto neg_fuse = MakeThrowableToss(1U, 1U, 10U, -0.1F);
        Check(ValidateCoopGameplayEvent(neg_fuse).error() ==
                  MpCoopEventError::OutOfRangeValue,
              "negative fuse_seconds rejected");

        auto big_fuse = MakeThrowableToss(1U, 1U, 10U, kMpCoopMaxFuseSeconds + 0.1F);
        Check(ValidateCoopGameplayEvent(big_fuse).error() ==
                  MpCoopEventError::OutOfRangeValue,
              "fuse_seconds > 60 rejected");

        auto big_dmg = MakeNpcDamaged(1U, 1U, 10U, 1U, kMpCoopMaxDamageOrHp + 1.0F, 0.0F, true);
        Check(ValidateCoopGameplayEvent(big_dmg).error() ==
                  MpCoopEventError::OutOfRangeValue,
              "damage > 10000 rejected");

        auto neg_hp = MakeNpcDamaged(1U, 1U, 10U, 1U, 10.0F, -1.0F, false);
        Check(ValidateCoopGameplayEvent(neg_hp).error() ==
                  MpCoopEventError::OutOfRangeValue,
              "negative remaining_hp rejected");

        auto big_hp = MakeNpcDamaged(1U, 1U, 10U, 1U, 10.0F, kMpCoopMaxDamageOrHp + 1.0F, false);
        Check(ValidateCoopGameplayEvent(big_hp).error() ==
                  MpCoopEventError::OutOfRangeValue,
              "remaining_hp > 10000 rejected");
    }

    // 4. Decode-side framing, CRC flip, reserved bytes, and wire-corruption rejections.
    {
        const auto baseline = MakeNpcDamaged(1U, 7U, 50U, 3U, 40.0F, 60.0F, false);
        const auto valid = EncodeCoopEventBatchPacket(
            42U, std::span<const CoopGameplayEvent>(&baseline, 1U));
        Check(valid.has_value() && valid->size() == kMpCoopHeaderBytes + kMpCoopRecordBytes &&
                  valid->size() == 76U,
              "single-event OOCOOP01 packet is exact 76 bytes");

        if (valid)
        {
            // Flip 1 bit in every byte of the 76-byte packet.
            bool all_flips_rejected = true;
            for (std::size_t i = 0U; i < valid->size(); ++i)
            {
                auto mutated = *valid;
                mutated[i] ^= std::byte{0x01U};
                if (DecodeCoopEventBatchPacket(mutated).has_value())
                    all_flips_rejected = false;
            }
            Check(all_flips_rejected, "every 1-bit flip across all 76 bytes is rejected");

            // Packet too small (< 20 bytes).
            std::vector<std::byte> tiny(kMpCoopHeaderBytes - 1U, std::byte{0U});
            Check(DecodeCoopEventBatchPacket(tiny).error() ==
                      MpCoopEventError::PacketTooSmall,
                  "packet < 20 bytes rejected with PacketTooSmall");

            // Oversized (> 1200 bytes).
            std::vector<std::byte> huge(kMpMaxPacketBytes + 1U, std::byte{0U});
            Check(DecodeCoopEventBatchPacket(huge).error() ==
                      MpCoopEventError::PacketTooLarge,
                  "packet > 1200 bytes rejected with PacketTooLarge");

            // Bad magic.
            auto bad_magic = *valid;
            bad_magic[0U] = std::byte{'X'};
            Check(DecodeCoopEventBatchPacket(bad_magic).error() ==
                      MpCoopEventError::BadMagic,
                  "bad magic rejected with BadMagic");

            // Wrong version (with recomputed CRC).
            auto bad_ver = *valid;
            bad_ver[8U] = std::byte{2U};
            RecomputeCoopCrc(bad_ver);
            Check(DecodeCoopEventBatchPacket(bad_ver).error() ==
                      MpCoopEventError::UnsupportedVersion,
                  "wrong version rejected with UnsupportedVersion");

            // Header count == 0 and count == 17.
            auto zero_count = *valid;
            zero_count[10U] = std::byte{0U};
            RecomputeCoopCrc(zero_count);
            Check(DecodeCoopEventBatchPacket(zero_count).error() ==
                      MpCoopEventError::InvalidEventCount,
                  "header count == 0 rejected with InvalidEventCount");

            auto over_count = *valid;
            over_count[10U] = std::byte{17U};
            RecomputeCoopCrc(over_count);
            Check(DecodeCoopEventBatchPacket(over_count).error() ==
                      MpCoopEventError::InvalidEventCount,
                  "header count == 17 rejected with InvalidEventCount");

            // Non-zero header reserved byte (offset 11, with recomputed CRC).
            auto bad_hdr_res = *valid;
            bad_hdr_res[11U] = std::byte{0x01U};
            RecomputeCoopCrc(bad_hdr_res);
            Check(DecodeCoopEventBatchPacket(bad_hdr_res).error() ==
                      MpCoopEventError::NonZeroReserved,
                  "non-zero header reserved byte rejected with NonZeroReserved");

            // Zero session_id (with recomputed CRC).
            auto zero_sid = *valid;
            WriteU32LE(zero_sid, 12U, 0U);
            RecomputeCoopCrc(zero_sid);
            Check(DecodeCoopEventBatchPacket(zero_sid).error() ==
                      MpCoopEventError::InvalidSessionId,
                  "zero session_id rejected with InvalidSessionId");

            // Trailing byte -> LengthMismatch.
            auto trailing = *valid;
            trailing.push_back(std::byte{0U});
            Check(DecodeCoopEventBatchPacket(trailing).error() ==
                      MpCoopEventError::LengthMismatch,
                  "trailing byte rejected with LengthMismatch");

            // Truncated payload -> LengthMismatch.
            auto truncated = *valid;
            truncated.pop_back();
            Check(DecodeCoopEventBatchPacket(truncated).error() ==
                      MpCoopEventError::LengthMismatch,
                  "truncated payload rejected with LengthMismatch");

            // Corrupted CRC -> ChecksumMismatch.
            auto bad_crc = *valid;
            bad_crc[16U] ^= std::byte{0x80U};
            Check(DecodeCoopEventBatchPacket(bad_crc).error() ==
                      MpCoopEventError::ChecksumMismatch,
                  "corrupted CRC rejected with ChecksumMismatch");

            // Non-zero record reserved byte (offset 20 + 3) with recomputed CRC.
            auto bad_rec_res1 = *valid;
            bad_rec_res1[kMpCoopHeaderBytes + 3U] = std::byte{0x01U};
            RecomputeCoopCrc(bad_rec_res1);
            Check(DecodeCoopEventBatchPacket(bad_rec_res1).error() ==
                      MpCoopEventError::NonZeroReserved,
                  "non-zero record reserved1 rejected with NonZeroReserved");

            // Non-zero record reserved2 u16 (offset 20 + 6) with recomputed CRC.
            auto bad_rec_res2 = *valid;
            bad_rec_res2[kMpCoopHeaderBytes + 6U] = std::byte{0x01U};
            RecomputeCoopCrc(bad_rec_res2);
            Check(DecodeCoopEventBatchPacket(bad_rec_res2).error() ==
                      MpCoopEventError::NonZeroReserved,
                  "non-zero record reserved2 rejected with NonZeroReserved");

            // Wire-injected invalid slot (>= 4) with recomputed CRC.
            auto wire_slot = *valid;
            wire_slot[kMpCoopHeaderBytes + 0U] = std::byte{kMpMaxSquadSlots};
            RecomputeCoopCrc(wire_slot);
            Check(DecodeCoopEventBatchPacket(wire_slot).error() ==
                      MpCoopEventError::InvalidSlotIndex,
                  "wire-injected slot >= 4 rejected with InvalidSlotIndex");

            // Wire-injected invalid kind (9) with recomputed CRC.
            auto wire_kind = *valid;
            wire_kind[kMpCoopHeaderBytes + 1U] = std::byte{9U};
            RecomputeCoopCrc(wire_kind);
            Check(DecodeCoopEventBatchPacket(wire_kind).error() ==
                      MpCoopEventError::InvalidEventKind,
                  "wire-injected invalid kind rejected with InvalidEventKind");

            // Wire-injected invalid flags (0x04 on NpcDamaged) with recomputed CRC.
            auto wire_flags = *valid;
            wire_flags[kMpCoopHeaderBytes + 2U] = std::byte{0x04U};
            RecomputeCoopCrc(wire_flags);
            Check(DecodeCoopEventBatchPacket(wire_flags).error() ==
                      MpCoopEventError::InvalidFlags,
                  "wire-injected invalid flags rejected with InvalidFlags");

            // Wire-injected zero event_seq (offset 20 + 8) with recomputed CRC.
            auto wire_seq0 = *valid;
            WriteU32LE(wire_seq0, kMpCoopHeaderBytes + 8U, 0U);
            RecomputeCoopCrc(wire_seq0);
            Check(DecodeCoopEventBatchPacket(wire_seq0).error() ==
                      MpCoopEventError::InvalidSequence,
                  "wire-injected zero event_seq rejected with InvalidSequence");

            // Wire-injected NaN float in vec_a[0] (offset 20 + 24) with recomputed CRC.
            auto wire_nan = *valid;
            WriteU32LE(
                wire_nan, kMpCoopHeaderBytes + 24U,
                std::bit_cast<std::uint32_t>(std::numeric_limits<float>::quiet_NaN()));
            RecomputeCoopCrc(wire_nan);
            Check(DecodeCoopEventBatchPacket(wire_nan).error() ==
                      MpCoopEventError::NonFiniteValue,
                  "wire-injected NaN rejected with NonFiniteValue");

            // Wire-injected out-of-range scalar_a (offset 20 + 48) with recomputed CRC.
            auto wire_oob = *valid;
            WriteU32LE(
                wire_oob, kMpCoopHeaderBytes + 48U,
                std::bit_cast<std::uint32_t>(25'000.0F));
            RecomputeCoopCrc(wire_oob);
            Check(DecodeCoopEventBatchPacket(wire_oob).error() ==
                      MpCoopEventError::OutOfRangeValue,
                  "wire-injected out-of-range damage rejected with OutOfRangeValue");
        }
    }

    // 5. CoopEventJournal deduplication, out-of-order window, eviction floor, and ClearSlot.
    {
        CoopEventJournal journal;
        Check(journal.TotalAccepted() == 0U && journal.TotalRejected() == 0U &&
                  journal.HighWaterSeq(1U) == 0U,
              "journal starts empty");

        // Invalid event rejected without mutating high-water.
        auto invalid = MakeWeaponShot(1U, 0U, 1U);
        Check(!journal.TryAccept(invalid) &&
                  journal.TotalAccepted() == 0U &&
                  journal.TotalRejected() == 1U &&
                  journal.HighWaterSeq(1U) == 0U,
              "journal rejects invalid event cleanly");

        // Out-of-order acceptance within window + duplicate rejection.
        Check(journal.TryAccept(MakeWeaponShot(1U, 5U, 10U)),
              "seq 5 accepted for slot 1");
        Check(journal.HighWaterSeq(1U) == 5U, "high-water updated to 5");
        Check(!journal.TryAccept(MakeWeaponShot(1U, 5U, 10U)),
              "duplicate high-water seq 5 rejected");
        Check(journal.TryAccept(MakeWeaponShot(1U, 3U, 8U)),
              "out-of-order seq 3 within window accepted once");
        Check(!journal.TryAccept(MakeWeaponShot(1U, 3U, 8U)),
              "duplicate out-of-order seq 3 rejected");
        Check(journal.TryAccept(MakeWeaponShot(1U, 4U, 9U)),
              "out-of-order seq 4 within window accepted once");
        Check(!journal.TryAccept(MakeWeaponShot(1U, 4U, 9U)),
              "duplicate out-of-order seq 4 rejected");

        // Stale sequence below 64-entry ring window rejected.
        Check(journal.TryAccept(MakeWeaponShot(1U, 100U, 100U)),
              "jump to seq 100 accepted");
        Check(!journal.TryAccept(MakeWeaponShot(1U, 36U, 36U)),
              "seq 36 (<= 100 - 64) rejected as stale");
        Check(journal.TryAccept(MakeWeaponShot(1U, 37U, 37U)),
              "seq 37 (inside 64-entry window) accepted once");
        Check(!journal.TryAccept(MakeWeaponShot(1U, 37U, 37U)),
              "duplicate seq 37 rejected");

        // Cross-slot ring pressure: slot 2 fills all 64 ring entries, evicting slot 1's entries.
        for (std::uint32_t s = 1U; s <= static_cast<std::uint32_t>(kMpCoopJournalCapacity); ++s)
        {
            Check(journal.TryAccept(MakeWeaponShot(2U, s, s)),
                  "slot 2 sequential event accepted during ring wrap");
        }
        // Evicted slot 1 events MUST remain rejected via per-slot eviction floor!
        Check(!journal.TryAccept(MakeWeaponShot(1U, 37U, 37U)),
              "evicted slot 1 seq 37 remains rejected after cross-slot ring pressure");
        Check(!journal.TryAccept(MakeWeaponShot(1U, 100U, 100U)),
              "evicted slot 1 seq 100 remains rejected after cross-slot ring pressure");
        Check(journal.TryAccept(MakeWeaponShot(1U, 101U, 101U)),
              "new slot 1 seq 101 accepted after cross-slot ring pressure");

        // ClearSlot(1) resets slot 1 for reconnect reuse while preserving slot 2 state.
        journal.ClearSlot(1U);
        Check(journal.HighWaterSeq(1U) == 0U &&
                  journal.HighWaterSeq(2U) == static_cast<std::uint32_t>(kMpCoopJournalCapacity),
              "ClearSlot resets target slot only");
        Check(journal.TryAccept(MakeWeaponShot(1U, 1U, 1U)),
              "slot 1 accepts seq 1 again after ClearSlot");
        Check(!journal.TryAccept(MakeWeaponShot(2U, 1U, 1U)) &&
                  !journal.TryAccept(MakeWeaponShot(2U, 64U, 64U)),
              "slot 2 deduplication remains intact after ClearSlot(1)");

        // Clear() resets everything.
        journal.Clear();
        Check(journal.TotalAccepted() == 0U &&
                  journal.TotalRejected() == 0U &&
                  journal.HighWaterSeq(1U) == 0U &&
                  journal.HighWaterSeq(2U) == 0U &&
                  journal.TryAccept(MakeWeaponShot(2U, 1U, 1U)),
              "Clear resets all slots and counters cleanly");
    }

    if (g_failures == 0)
        std::cout << "omega_mp_coop_events_tests: all checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
