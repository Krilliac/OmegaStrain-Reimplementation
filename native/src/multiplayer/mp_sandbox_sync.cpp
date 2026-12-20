#include "omega/multiplayer/mp_sandbox_sync.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>

namespace omega::multiplayer
{
namespace
{
static_assert(sizeof(float) == 4U);
static_assert(std::numeric_limits<float>::is_iec559);

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr float kPiFloat = 3.14159265358979323846F;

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

[[nodiscard]] std::uint32_t ComputePosePacketCrc32(
    const std::span<const std::byte> wire) noexcept
{
    // CRC-32 covers header prefix [0..16) concatenated with payload [20..end).
    std::array<std::byte, kMpPoseMaxPacketBytes> scratch{};
    const std::size_t payload_bytes = wire.size() - kMpPoseHeaderBytes;
    const std::size_t hashed_bytes = 16U + payload_bytes;
    for (std::size_t i = 0U; i < 16U; ++i)
        scratch[i] = wire[i];
    for (std::size_t i = 0U; i < payload_bytes; ++i)
        scratch[16U + i] = wire[kMpPoseHeaderBytes + i];
    return ComputeMpCrc32(std::span<const std::byte>(scratch.data(), hashed_bytes));
}

void EncodeRecord(std::byte* const dst, const SandboxActorPoseFrame& frame) noexcept
{
    dst[0U] = static_cast<std::byte>(frame.peer_slot);
    dst[1U] = static_cast<std::byte>(frame.flags);
    WriteU16LE(dst + 2U, 0U);
    WriteU32LE(dst + 4U, frame.tick);
    WriteF32LE(dst + 8U, frame.pos[0U]);
    WriteF32LE(dst + 12U, frame.pos[1U]);
    WriteF32LE(dst + 16U, frame.pos[2U]);
    WriteF32LE(dst + 20U, WrapSandboxYawRadians(frame.yaw_radians));
    WriteF32LE(dst + 24U, frame.anim_phase);
    WriteF32LE(dst + 28U, frame.hp);
    WriteU32LE(dst + 32U, frame.objective_mask);
    WriteU32LE(dst + 36U, 0U);
}

[[nodiscard]] std::expected<SandboxActorPoseFrame, MpSandboxSyncError> DecodeRecord(
    const std::byte* const src) noexcept
{
    const std::uint8_t slot = std::to_integer<std::uint8_t>(src[0U]);
    const std::uint8_t flags = std::to_integer<std::uint8_t>(src[1U]);
    const std::uint16_t reserved1 = ReadU16LE(src + 2U);
    const std::uint32_t tick = ReadU32LE(src + 4U);
    const float px = ReadF32LE(src + 8U);
    const float py = ReadF32LE(src + 12U);
    const float pz = ReadF32LE(src + 16U);
    const float yaw = ReadF32LE(src + 20U);
    const float anim_phase = ReadF32LE(src + 24U);
    const float hp = ReadF32LE(src + 28U);
    const std::uint32_t objective_mask = ReadU32LE(src + 32U);
    const std::uint32_t reserved2 = ReadU32LE(src + 36U);

    if (reserved1 != 0U || reserved2 != 0U)
        return std::unexpected(MpSandboxSyncError::NonZeroReserved);

    SandboxActorPoseFrame frame{
        .peer_slot = slot,
        .tick = tick,
        .pos = {px, py, pz},
        .yaw_radians = yaw,
        .anim_phase = anim_phase,
        .hp = hp,
        .flags = flags,
        .objective_mask = objective_mask,
    };
    if (const auto valid = ValidateSandboxActorPoseFrame(frame); !valid)
        return std::unexpected(valid.error());
    frame.yaw_radians = WrapSandboxYawRadians(frame.yaw_radians);
    return frame;
}

[[nodiscard]] std::expected<std::vector<std::byte>, MpSandboxSyncError> EncodePacketImpl(
    const std::uint32_t session_id,
    const MpPosePacketKind kind,
    const std::span<const SandboxActorPoseFrame> frames) noexcept
{
    if (session_id == 0U)
        return std::unexpected(MpSandboxSyncError::InvalidSessionId);
    if (frames.empty() || frames.size() > kMpMaxSquadSlots)
        return std::unexpected(MpSandboxSyncError::InvalidEntryCount);
    if (kind == MpPosePacketKind::SinglePose && frames.size() != 1U)
        return std::unexpected(MpSandboxSyncError::InvalidEntryCount);

    std::array<SandboxActorPoseFrame, kMpMaxSquadSlots> sorted{};
    std::array<bool, kMpMaxSquadSlots> seen_slots{};
    for (std::size_t i = 0U; i < frames.size(); ++i)
    {
        if (const auto valid = ValidateSandboxActorPoseFrame(frames[i]); !valid)
            return std::unexpected(valid.error());
        if (seen_slots[frames[i].peer_slot])
            return std::unexpected(MpSandboxSyncError::DuplicateSlot);
        seen_slots[frames[i].peer_slot] = true;
        sorted[i] = frames[i];
    }

    std::sort(
        sorted.begin(),
        sorted.begin() + static_cast<std::ptrdiff_t>(frames.size()),
        [](const SandboxActorPoseFrame& lhs, const SandboxActorPoseFrame& rhs)
        { return lhs.peer_slot < rhs.peer_slot; });

    const std::size_t total_bytes =
        kMpPoseHeaderBytes + frames.size() * kMpPoseRecordBytes;
    if (total_bytes > kMpPoseMaxPacketBytes)
        return std::unexpected(MpSandboxSyncError::PacketTooLarge);

    try
    {
        std::vector<std::byte> wire(total_bytes, std::byte{0U});
        for (std::size_t i = 0U; i < kMpPoseProtocolMagic.size(); ++i)
            wire[i] = kMpPoseProtocolMagic[i];
        WriteU16LE(wire.data() + 8U, kMpPoseProtocolVersion);
        wire[10U] = static_cast<std::byte>(static_cast<std::uint8_t>(kind));
        wire[11U] = static_cast<std::byte>(static_cast<std::uint8_t>(frames.size()));
        WriteU32LE(wire.data() + 12U, session_id);

        for (std::size_t i = 0U; i < frames.size(); ++i)
        {
            EncodeRecord(
                wire.data() + kMpPoseHeaderBytes + i * kMpPoseRecordBytes,
                sorted[i]);
        }

        const std::uint32_t crc = ComputePosePacketCrc32(wire);
        WriteU32LE(wire.data() + 16U, crc);
        return wire;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MpSandboxSyncError::AllocationFailed);
    }
}
} // namespace

std::expected<void, MpSandboxSyncError> ValidateSandboxActorPoseFrame(
    const SandboxActorPoseFrame& frame) noexcept
{
    if (frame.peer_slot >= kMpMaxSquadSlots)
        return std::unexpected(MpSandboxSyncError::InvalidSlotIndex);
    if constexpr (static_cast<std::uint8_t>(~kSandboxPoseFlagValidMask) != 0U)
    {
        if ((frame.flags & static_cast<std::uint8_t>(~kSandboxPoseFlagValidMask)) != 0U)
            return std::unexpected(MpSandboxSyncError::InvalidFlags);
    }
    if ((frame.flags & kSandboxPoseFlagWeaponSlotMask) == kSandboxPoseFlagWeaponSlotMask)
    {
        return std::unexpected(MpSandboxSyncError::InvalidFlags);
    }

    for (const float coord : frame.pos)
    {
        if (!std::isfinite(coord))
            return std::unexpected(MpSandboxSyncError::NonFiniteValue);
        if (std::abs(coord) > kMpPoseMaxCoordinateAbs)
            return std::unexpected(MpSandboxSyncError::OutOfRangeValue);
    }

    if (!std::isfinite(frame.yaw_radians) ||
        !std::isfinite(frame.anim_phase) ||
        !std::isfinite(frame.hp))
    {
        return std::unexpected(MpSandboxSyncError::NonFiniteValue);
    }

    if (std::abs(frame.yaw_radians) > kMpPoseMaxYawAbs ||
        frame.anim_phase < 0.0F || frame.anim_phase > kMpPoseMaxAnimPhase ||
        frame.hp < 0.0F || frame.hp > kMpPoseMaxHp)
    {
        return std::unexpected(MpSandboxSyncError::OutOfRangeValue);
    }

    return {};
}

float WrapSandboxYawRadians(const float radians) noexcept
{
    if (!std::isfinite(radians))
        return 0.0F;
    const double wrapped = std::remainder(static_cast<double>(radians), kTwoPi);
    if (!std::isfinite(wrapped))
        return 0.0F;
    return NormalizeZero(std::clamp(static_cast<float>(wrapped), -kPiFloat, kPiFloat));
}

std::expected<SandboxActorPoseFrame, MpSandboxSyncError> InterpolateSandboxActorPose(
    const SandboxActorPoseFrame& a,
    const SandboxActorPoseFrame& b,
    const float alpha) noexcept
{
    if (const auto valid_a = ValidateSandboxActorPoseFrame(a); !valid_a)
        return std::unexpected(valid_a.error());
    if (const auto valid_b = ValidateSandboxActorPoseFrame(b); !valid_b)
        return std::unexpected(valid_b.error());
    if (!std::isfinite(alpha) || alpha < 0.0F || alpha > 1.0F)
        return std::unexpected(MpSandboxSyncError::InvalidAlpha);

    const double t = static_cast<double>(alpha);
    const double one_minus_t = 1.0 - t;

    SandboxActorPoseFrame out{};
    out.peer_slot = b.peer_slot;
    out.tick = alpha < 0.5F ? a.tick : b.tick;
    out.flags = alpha < 0.5F ? a.flags : b.flags;
    out.objective_mask = alpha < 0.5F ? a.objective_mask : b.objective_mask;

    for (std::size_t axis = 0U; axis < 3U; ++axis)
    {
        const double v = one_minus_t * static_cast<double>(a.pos[axis]) +
                         t * static_cast<double>(b.pos[axis]);
        if (!std::isfinite(v))
            return std::unexpected(MpSandboxSyncError::NonFiniteValue);
        out.pos[axis] = NormalizeZero(static_cast<float>(v));
    }

    // Shortest-arc yaw interpolation across +-pi.
    const double yaw_a = static_cast<double>(WrapSandboxYawRadians(a.yaw_radians));
    const double yaw_b = static_cast<double>(WrapSandboxYawRadians(b.yaw_radians));
    const double delta_yaw = std::remainder(yaw_b - yaw_a, kTwoPi);
    const double blended_yaw = std::remainder(yaw_a + t * delta_yaw, kTwoPi);
    out.yaw_radians = WrapSandboxYawRadians(static_cast<float>(blended_yaw));

    const double blended_phase =
        one_minus_t * static_cast<double>(a.anim_phase) +
        t * static_cast<double>(b.anim_phase);
    const double blended_hp =
        one_minus_t * static_cast<double>(a.hp) +
        t * static_cast<double>(b.hp);
    out.anim_phase = NormalizeZero(std::clamp(
        static_cast<float>(blended_phase), 0.0F, kMpPoseMaxAnimPhase));
    out.hp = NormalizeZero(std::clamp(
        static_cast<float>(blended_hp), 0.0F, kMpPoseMaxHp));
    return out;
}

std::expected<std::vector<std::byte>, MpSandboxSyncError>
EncodeSandboxActorPosePacket(
    const std::uint32_t session_id,
    const SandboxActorPoseFrame& frame) noexcept
{
    const std::array<SandboxActorPoseFrame, 1U> single{frame};
    return EncodePacketImpl(session_id, MpPosePacketKind::SinglePose, single);
}

std::expected<std::vector<std::byte>, MpSandboxSyncError>
EncodeSandboxActorPoseBatchPacket(
    const std::uint32_t session_id,
    const std::span<const SandboxActorPoseFrame> frames) noexcept
{
    return EncodePacketImpl(session_id, MpPosePacketKind::PoseBatch, frames);
}

std::expected<DecodedSandboxPoseBatch, MpSandboxSyncError>
DecodeSandboxActorPoseBatchPacket(
    const std::span<const std::byte> wire_bytes) noexcept
{
    if (wire_bytes.size() < kMpPoseHeaderBytes)
        return std::unexpected(MpSandboxSyncError::PacketTooSmall);
    if (wire_bytes.size() > kMpPoseMaxPacketBytes)
        return std::unexpected(MpSandboxSyncError::PacketTooLarge);

    for (std::size_t i = 0U; i < kMpPoseProtocolMagic.size(); ++i)
    {
        if (wire_bytes[i] != kMpPoseProtocolMagic[i])
            return std::unexpected(MpSandboxSyncError::BadMagic);
    }

    const std::uint16_t version = ReadU16LE(wire_bytes.data() + 8U);
    if (version != kMpPoseProtocolVersion)
        return std::unexpected(MpSandboxSyncError::UnsupportedVersion);

    const std::uint8_t kind_byte = std::to_integer<std::uint8_t>(wire_bytes[10U]);
    MpPosePacketKind kind = MpPosePacketKind::SinglePose;
    switch (kind_byte)
    {
    case static_cast<std::uint8_t>(MpPosePacketKind::SinglePose):
        kind = MpPosePacketKind::SinglePose;
        break;
    case static_cast<std::uint8_t>(MpPosePacketKind::PoseBatch):
        kind = MpPosePacketKind::PoseBatch;
        break;
    default:
        return std::unexpected(MpSandboxSyncError::InvalidPacketKind);
    }

    const std::uint8_t count = std::to_integer<std::uint8_t>(wire_bytes[11U]);
    if (count == 0U || count > kMpMaxSquadSlots)
        return std::unexpected(MpSandboxSyncError::InvalidEntryCount);
    if (kind == MpPosePacketKind::SinglePose && count != 1U)
        return std::unexpected(MpSandboxSyncError::InvalidEntryCount);

    const std::uint32_t session_id = ReadU32LE(wire_bytes.data() + 12U);
    if (session_id == 0U)
        return std::unexpected(MpSandboxSyncError::InvalidSessionId);

    const std::size_t expected_bytes =
        kMpPoseHeaderBytes + static_cast<std::size_t>(count) * kMpPoseRecordBytes;
    if (wire_bytes.size() != expected_bytes)
        return std::unexpected(MpSandboxSyncError::LengthMismatch);

    const std::uint32_t stored_crc = ReadU32LE(wire_bytes.data() + 16U);
    const std::uint32_t computed_crc = ComputePosePacketCrc32(wire_bytes);
    if (stored_crc != computed_crc)
        return std::unexpected(MpSandboxSyncError::ChecksumMismatch);

    DecodedSandboxPoseBatch batch{};
    batch.session_id = session_id;
    batch.kind = kind;
    batch.count = count;

    std::array<bool, kMpMaxSquadSlots> seen_slots{};
    for (std::size_t i = 0U; i < count; ++i)
    {
        const auto record = DecodeRecord(
            wire_bytes.data() + kMpPoseHeaderBytes + i * kMpPoseRecordBytes);
        if (!record)
            return std::unexpected(record.error());
        if (seen_slots[record->peer_slot])
            return std::unexpected(MpSandboxSyncError::DuplicateSlot);
        seen_slots[record->peer_slot] = true;
        batch.frames[i] = *record;
    }

    return batch;
}

std::expected<DecodedSandboxPosePacket, MpSandboxSyncError>
DecodeSandboxActorPosePacket(const std::span<const std::byte> wire_bytes) noexcept
{
    const auto batch = DecodeSandboxActorPoseBatchPacket(wire_bytes);
    if (!batch)
        return std::unexpected(batch.error());
    if (batch->kind != MpPosePacketKind::SinglePose || batch->count != 1U)
        return std::unexpected(MpSandboxSyncError::InvalidPacketKind);
    return DecodedSandboxPosePacket{
        .session_id = batch->session_id,
        .frame = batch->frames[0U],
    };
}

void SandboxPeerPoseHistory::Clear() noexcept
{
    ring_ = {};
    head_ = 0U;
    count_ = 0U;
    total_accepted_ = 0U;
    last_received_ms_ = 0U;
}

bool SandboxPeerPoseHistory::Push(
    const SandboxActorPoseFrame& frame,
    const std::uint64_t received_at_ms) noexcept
{
    if (!ValidateSandboxActorPoseFrame(frame).has_value())
        return false;

    if (count_ > 0U)
    {
        const std::size_t latest_idx =
            (head_ + kMpPoseHistoryCapacity - 1U) % kMpPoseHistoryCapacity;
        const Entry& prev = ring_[latest_idx];
        if (frame.tick <= prev.frame.tick || received_at_ms < prev.received_at_ms)
            return false;
    }

    SandboxActorPoseFrame normalized = frame;
    normalized.yaw_radians = WrapSandboxYawRadians(normalized.yaw_radians);
    ring_[head_] = Entry{.frame = normalized, .received_at_ms = received_at_ms};
    head_ = (head_ + 1U) % kMpPoseHistoryCapacity;
    if (count_ < kMpPoseHistoryCapacity)
        ++count_;
    ++total_accepted_;
    last_received_ms_ = received_at_ms;
    return true;
}

std::optional<SandboxActorPoseFrame> SandboxPeerPoseHistory::Latest() const noexcept
{
    if (count_ == 0U)
        return std::nullopt;
    const std::size_t latest_idx =
        (head_ + kMpPoseHistoryCapacity - 1U) % kMpPoseHistoryCapacity;
    return ring_[latest_idx].frame;
}

std::optional<SandboxActorPoseFrame> SandboxPeerPoseHistory::SampleInterpolated(
    const std::uint64_t render_time_ms,
    const std::uint64_t interpolation_delay_ms) const noexcept
{
    if (count_ == 0U)
        return std::nullopt;
    const std::size_t latest_idx =
        (head_ + kMpPoseHistoryCapacity - 1U) % kMpPoseHistoryCapacity;
    if (count_ == 1U)
        return ring_[latest_idx].frame;

    const std::uint64_t sample_time_ms =
        render_time_ms >= interpolation_delay_ms
            ? (render_time_ms - interpolation_delay_ms)
            : 0U;

    const std::size_t oldest_idx =
        (head_ + kMpPoseHistoryCapacity - count_) % kMpPoseHistoryCapacity;
    if (sample_time_ms <= ring_[oldest_idx].received_at_ms)
        return ring_[oldest_idx].frame;
    if (sample_time_ms >= ring_[latest_idx].received_at_ms)
        return ring_[latest_idx].frame;

    for (std::size_t step = 0U; step + 1U < count_; ++step)
    {
        const std::size_t idx_a = (oldest_idx + step) % kMpPoseHistoryCapacity;
        const std::size_t idx_b = (oldest_idx + step + 1U) % kMpPoseHistoryCapacity;
        const Entry& a = ring_[idx_a];
        const Entry& b = ring_[idx_b];
        if (sample_time_ms >= a.received_at_ms && sample_time_ms <= b.received_at_ms)
        {
            const std::uint64_t span_ms = b.received_at_ms - a.received_at_ms;
            if (span_ms == 0U)
                return b.frame;
            const double ratio =
                static_cast<double>(sample_time_ms - a.received_at_ms) /
                static_cast<double>(span_ms);
            const float alpha = std::clamp(static_cast<float>(ratio), 0.0F, 1.0F);
            const auto interp = InterpolateSandboxActorPose(a.frame, b.frame, alpha);
            return interp ? std::optional<SandboxActorPoseFrame>{*interp}
                          : std::optional<SandboxActorPoseFrame>{b.frame};
        }
    }

    return ring_[latest_idx].frame;
}
} // namespace omega::multiplayer
