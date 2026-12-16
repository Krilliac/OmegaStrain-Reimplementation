#include "omega/multiplayer/mp_coop_events.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <span>
#include <vector>

namespace omega::multiplayer
{
namespace
{
static_assert(sizeof(float) == 4U);
static_assert(std::numeric_limits<float>::is_iec559);

[[nodiscard]] float NormalizeZero(const float value) noexcept
{
    return value == 0.0F ? 0.0F : value;
}

void WriteU16LE(std::byte* const dst, const std::uint16_t value) noexcept
{
    dst[0U] = static_cast<std::byte>(value & 0xFFU);
    dst[1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

void WriteU32LE(std::byte* const dst, const std::uint32_t value) noexcept
{
    dst[0U] = static_cast<std::byte>(value & 0xFFU);
    dst[1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    dst[2U] = static_cast<std::byte>((value >> 16U) & 0xFFU);
    dst[3U] = static_cast<std::byte>((value >> 24U) & 0xFFU);
}

void WriteF32LE(std::byte* const dst, const float value) noexcept
{
    WriteU32LE(dst, std::bit_cast<std::uint32_t>(NormalizeZero(value)));
}

[[nodiscard]] std::uint16_t ReadU16LE(const std::byte* const src) noexcept
{
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(src[0U])) |
        static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(src[1U])) << 8U));
}

[[nodiscard]] std::uint32_t ReadU32LE(const std::byte* const src) noexcept
{
    return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(src[0U])) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(src[1U])) << 8U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(src[2U])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(src[3U])) << 24U);
}

[[nodiscard]] float ReadF32LE(const std::byte* const src) noexcept
{
    return std::bit_cast<float>(ReadU32LE(src));
}

[[nodiscard]] constexpr bool IsValidCoopEventKindByte(const std::uint8_t raw) noexcept
{
    switch (raw)
    {
    case static_cast<std::uint8_t>(CoopEventKind::WeaponShot):
    case static_cast<std::uint8_t>(CoopEventKind::ThrowableToss):
    case static_cast<std::uint8_t>(CoopEventKind::NpcDamaged):
    case static_cast<std::uint8_t>(CoopEventKind::ObjectiveCompleted):
    case static_cast<std::uint8_t>(CoopEventKind::CheckpointSynced):
        return true;
    default:
        return false;
    }
}

[[nodiscard]] std::uint32_t ComputeCoopPacketCrc32(
    const std::span<const std::byte> wire) noexcept
{
    // CRC-32 covers header prefix [0..16) concatenated with payload [20..end).
    std::array<std::byte, kMpCoopMaxEncodedPacketBytes> scratch{};
    const std::size_t payload_bytes = wire.size() - kMpCoopHeaderBytes;
    const std::size_t hashed_bytes = 16U + payload_bytes;
    for (std::size_t i = 0U; i < 16U; ++i)
        scratch[i] = wire[i];
    for (std::size_t i = 0U; i < payload_bytes; ++i)
        scratch[16U + i] = wire[kMpCoopHeaderBytes + i];
    return ComputeMpCrc32(std::span<const std::byte>(scratch.data(), hashed_bytes));
}

void EncodeRecord(std::byte* const dst, const CoopGameplayEvent& event) noexcept
{
    dst[0U] = static_cast<std::byte>(event.peer_slot);
    dst[1U] = static_cast<std::byte>(static_cast<std::uint8_t>(event.kind));
    dst[2U] = static_cast<std::byte>(event.flags);
    dst[3U] = std::byte{0U};
    WriteU16LE(dst + 4U, event.weapon_item_id);
    WriteU16LE(dst + 6U, 0U);
    WriteU32LE(dst + 8U, event.event_seq);
    WriteU32LE(dst + 12U, event.tick);
    WriteU32LE(dst + 16U, event.target_index);
    WriteU32LE(dst + 20U, event.mask);
    WriteF32LE(dst + 24U, event.vec_a[0U]);
    WriteF32LE(dst + 28U, event.vec_a[1U]);
    WriteF32LE(dst + 32U, event.vec_a[2U]);
    WriteF32LE(dst + 36U, event.vec_b[0U]);
    WriteF32LE(dst + 40U, event.vec_b[1U]);
    WriteF32LE(dst + 44U, event.vec_b[2U]);
    WriteF32LE(dst + 48U, event.scalar_a);
    WriteF32LE(dst + 52U, event.scalar_b);
}

[[nodiscard]] std::expected<CoopGameplayEvent, MpCoopEventError> DecodeRecord(
    const std::byte* const src) noexcept
{
    const std::uint8_t peer_slot = std::to_integer<std::uint8_t>(src[0U]);
    const std::uint8_t raw_kind = std::to_integer<std::uint8_t>(src[1U]);
    const std::uint8_t flags = std::to_integer<std::uint8_t>(src[2U]);
    const std::uint8_t reserved1 = std::to_integer<std::uint8_t>(src[3U]);
    const std::uint16_t weapon_item_id = ReadU16LE(src + 4U);
    const std::uint16_t reserved2 = ReadU16LE(src + 6U);
    const std::uint32_t event_seq = ReadU32LE(src + 8U);
    const std::uint32_t tick = ReadU32LE(src + 12U);
    const std::uint32_t target_index = ReadU32LE(src + 16U);
    const std::uint32_t mask = ReadU32LE(src + 20U);
    const float ax = NormalizeZero(ReadF32LE(src + 24U));
    const float ay = NormalizeZero(ReadF32LE(src + 28U));
    const float az = NormalizeZero(ReadF32LE(src + 32U));
    const float bx = NormalizeZero(ReadF32LE(src + 36U));
    const float by = NormalizeZero(ReadF32LE(src + 40U));
    const float bz = NormalizeZero(ReadF32LE(src + 44U));
    const float scalar_a = NormalizeZero(ReadF32LE(src + 48U));
    const float scalar_b = NormalizeZero(ReadF32LE(src + 52U));

    if (reserved1 != 0U || reserved2 != 0U)
        return std::unexpected(MpCoopEventError::NonZeroReserved);
    if (!IsValidCoopEventKindByte(raw_kind))
        return std::unexpected(MpCoopEventError::InvalidEventKind);

    CoopGameplayEvent event{
        .peer_slot = peer_slot,
        .event_seq = event_seq,
        .tick = tick,
        .kind = static_cast<CoopEventKind>(raw_kind),
        .flags = flags,
        .weapon_item_id = weapon_item_id,
        .target_index = target_index,
        .mask = mask,
        .vec_a = {ax, ay, az},
        .vec_b = {bx, by, bz},
        .scalar_a = scalar_a,
        .scalar_b = scalar_b,
    };
    if (const auto valid = ValidateCoopGameplayEvent(event); !valid)
        return std::unexpected(valid.error());
    return event;
}
} // namespace

std::expected<void, MpCoopEventError> ValidateCoopGameplayEvent(
    const CoopGameplayEvent& event) noexcept
{
    if (event.peer_slot >= kMpMaxSquadSlots)
        return std::unexpected(MpCoopEventError::InvalidSlotIndex);
    if (event.event_seq == 0U)
        return std::unexpected(MpCoopEventError::InvalidSequence);

    const std::uint8_t raw_kind = static_cast<std::uint8_t>(event.kind);
    if (!IsValidCoopEventKindByte(raw_kind))
        return std::unexpected(MpCoopEventError::InvalidEventKind);

    const std::uint8_t valid_flags_mask = CoopEventValidFlagsMask(event.kind);
    if ((static_cast<std::uint32_t>(event.flags) &
         ~static_cast<std::uint32_t>(valid_flags_mask)) != 0U)
    {
        return std::unexpected(MpCoopEventError::InvalidFlags);
    }

    for (const float v : event.vec_a)
    {
        if (!std::isfinite(v))
            return std::unexpected(MpCoopEventError::NonFiniteValue);
        if (std::abs(v) > kMpCoopMaxCoordinateAbs)
            return std::unexpected(MpCoopEventError::OutOfRangeValue);
    }
    for (const float v : event.vec_b)
    {
        if (!std::isfinite(v))
            return std::unexpected(MpCoopEventError::NonFiniteValue);
        if (std::abs(v) > kMpCoopMaxCoordinateAbs)
            return std::unexpected(MpCoopEventError::OutOfRangeValue);
    }

    if (!std::isfinite(event.scalar_a) || !std::isfinite(event.scalar_b))
        return std::unexpected(MpCoopEventError::NonFiniteValue);

    const float max_scalar_a =
        (event.kind == CoopEventKind::ThrowableToss)
            ? kMpCoopMaxFuseSeconds
            : kMpCoopMaxDamageOrHp;
    if (event.scalar_a < 0.0F || event.scalar_a > max_scalar_a ||
        event.scalar_b < 0.0F || event.scalar_b > kMpCoopMaxDamageOrHp)
    {
        return std::unexpected(MpCoopEventError::OutOfRangeValue);
    }

    return {};
}

std::expected<std::vector<std::byte>, MpCoopEventError>
EncodeCoopEventBatchPacket(
    const std::uint32_t session_id,
    const std::span<const CoopGameplayEvent> events) noexcept
{
    if (session_id == 0U)
        return std::unexpected(MpCoopEventError::InvalidSessionId);
    if (events.empty() || events.size() > kMpCoopMaxEventsPerPacket)
        return std::unexpected(MpCoopEventError::InvalidEventCount);

    for (const CoopGameplayEvent& event : events)
    {
        if (const auto valid = ValidateCoopGameplayEvent(event); !valid)
            return std::unexpected(valid.error());
    }

    const std::size_t total_bytes =
        kMpCoopHeaderBytes + events.size() * kMpCoopRecordBytes;
    if (total_bytes > kMpCoopMaxPacketBytes)
        return std::unexpected(MpCoopEventError::PacketTooLarge);

    try
    {
        std::vector<std::byte> wire(total_bytes, std::byte{0U});
        for (std::size_t i = 0U; i < kMpCoopProtocolMagic.size(); ++i)
            wire[i] = kMpCoopProtocolMagic[i];
        WriteU16LE(wire.data() + 8U, kMpCoopProtocolVersion);
        wire[10U] = static_cast<std::byte>(static_cast<std::uint8_t>(events.size()));
        wire[11U] = std::byte{0U};
        WriteU32LE(wire.data() + 12U, session_id);

        for (std::size_t i = 0U; i < events.size(); ++i)
        {
            EncodeRecord(
                wire.data() + kMpCoopHeaderBytes + i * kMpCoopRecordBytes,
                events[i]);
        }

        const std::uint32_t crc = ComputeCoopPacketCrc32(wire);
        WriteU32LE(wire.data() + 16U, crc);
        return wire;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MpCoopEventError::AllocationFailed);
    }
}

std::expected<DecodedCoopEventBatch, MpCoopEventError>
DecodeCoopEventBatchPacket(const std::span<const std::byte> wire_bytes) noexcept
{
    if (wire_bytes.size() < kMpCoopHeaderBytes)
        return std::unexpected(MpCoopEventError::PacketTooSmall);
    if (wire_bytes.size() > kMpCoopMaxPacketBytes)
        return std::unexpected(MpCoopEventError::PacketTooLarge);

    for (std::size_t i = 0U; i < kMpCoopProtocolMagic.size(); ++i)
    {
        if (wire_bytes[i] != kMpCoopProtocolMagic[i])
            return std::unexpected(MpCoopEventError::BadMagic);
    }

    const std::uint16_t version = ReadU16LE(wire_bytes.data() + 8U);
    if (version != kMpCoopProtocolVersion)
        return std::unexpected(MpCoopEventError::UnsupportedVersion);

    const std::uint8_t count = std::to_integer<std::uint8_t>(wire_bytes[10U]);
    if (count == 0U || count > kMpCoopMaxEventsPerPacket)
        return std::unexpected(MpCoopEventError::InvalidEventCount);

    const std::uint8_t header_reserved = std::to_integer<std::uint8_t>(wire_bytes[11U]);
    if (header_reserved != 0U)
        return std::unexpected(MpCoopEventError::NonZeroReserved);

    const std::uint32_t session_id = ReadU32LE(wire_bytes.data() + 12U);
    if (session_id == 0U)
        return std::unexpected(MpCoopEventError::InvalidSessionId);

    const std::size_t expected_bytes =
        kMpCoopHeaderBytes + static_cast<std::size_t>(count) * kMpCoopRecordBytes;
    if (wire_bytes.size() != expected_bytes)
        return std::unexpected(MpCoopEventError::LengthMismatch);

    const std::uint32_t stored_crc = ReadU32LE(wire_bytes.data() + 16U);
    const std::uint32_t computed_crc = ComputeCoopPacketCrc32(wire_bytes);
    if (stored_crc != computed_crc)
        return std::unexpected(MpCoopEventError::ChecksumMismatch);

    DecodedCoopEventBatch batch{};
    batch.session_id = session_id;
    batch.count = count;

    for (std::size_t i = 0U; i < count; ++i)
    {
        const auto record = DecodeRecord(
            wire_bytes.data() + kMpCoopHeaderBytes + i * kMpCoopRecordBytes);
        if (!record)
            return std::unexpected(record.error());
        batch.events[i] = *record;
    }

    return batch;
}

bool CoopEventJournal::TryAccept(const CoopGameplayEvent& event) noexcept
{
    if (!ValidateCoopGameplayEvent(event).has_value())
    {
        ++total_rejected_;
        return false;
    }

    const std::uint8_t slot = event.peer_slot;
    const std::uint32_t seq = event.event_seq;
    const std::uint32_t high_water = high_water_seq_[slot];

    if (seq <= stale_floor_seq_[slot])
    {
        ++total_rejected_;
        return false;
    }

    if (high_water > 0U && seq <= high_water)
    {
        if (seq == high_water)
        {
            ++total_rejected_;
            return false;
        }
        constexpr std::uint32_t kWindow =
            static_cast<std::uint32_t>(kMpCoopJournalCapacity);
        if (high_water > kWindow && seq <= high_water - kWindow)
        {
            ++total_rejected_;
            return false;
        }
        for (const RingEntry& entry : recent_ring_)
        {
            if (entry.occupied && entry.peer_slot == slot && entry.event_seq == seq)
            {
                ++total_rejected_;
                return false;
            }
        }
    }

    RingEntry& victim = recent_ring_[ring_head_];
    if (victim.occupied && victim.peer_slot < kMpMaxSquadSlots)
    {
        stale_floor_seq_[victim.peer_slot] =
            std::max(stale_floor_seq_[victim.peer_slot], victim.event_seq);
    }

    victim = RingEntry{
        .occupied = true,
        .peer_slot = slot,
        .event_seq = seq,
    };
    ring_head_ = (ring_head_ + 1U) % kMpCoopJournalCapacity;
    if (seq > high_water_seq_[slot])
        high_water_seq_[slot] = seq;
    ++total_accepted_;
    return true;
}

void CoopEventJournal::ClearSlot(const std::uint8_t slot) noexcept
{
    if (slot >= kMpMaxSquadSlots)
        return;
    high_water_seq_[slot] = 0U;
    stale_floor_seq_[slot] = 0U;
    for (RingEntry& entry : recent_ring_)
    {
        if (entry.occupied && entry.peer_slot == slot)
            entry = RingEntry{};
    }
}

void CoopEventJournal::Clear() noexcept
{
    high_water_seq_.fill(0U);
    stale_floor_seq_.fill(0U);
    recent_ring_.fill(RingEntry{});
    ring_head_ = 0U;
    total_accepted_ = 0U;
    total_rejected_ = 0U;
}

std::uint32_t CoopEventJournal::HighWaterSeq(const std::uint8_t slot) const noexcept
{
    if (slot >= kMpMaxSquadSlots)
        return 0U;
    return high_water_seq_[slot];
}
} // namespace omega::multiplayer
