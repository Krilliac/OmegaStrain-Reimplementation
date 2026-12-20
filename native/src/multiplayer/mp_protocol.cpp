#include "omega/multiplayer/mp_protocol.h"

#include <algorithm>
#include <new>

namespace omega::multiplayer
{
namespace
{
[[nodiscard]] constexpr bool IsPrintableAscii(const unsigned char byte) noexcept
{
    return byte >= 0x20U && byte <= 0x7EU;
}

[[nodiscard]] constexpr unsigned char AsciiLower(const unsigned char byte) noexcept
{
    if (byte >= static_cast<unsigned char>('A') &&
        byte <= static_cast<unsigned char>('Z'))
    {
        return static_cast<unsigned char>(byte + ('a' - 'A'));
    }
    return byte;
}

[[nodiscard]] bool ValidateNameText(const std::string_view text) noexcept
{
    if (text.empty() || text.size() > kMpMaxNameLength)
        return false;
    bool has_visible = false;
    for (const char ch : text)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (!IsPrintableAscii(byte))
            return false;
        if (byte != 0x20U)
            has_visible = true;
    }
    return has_visible;
}

[[nodiscard]] constexpr bool IsValidRejectReason(const std::uint8_t raw) noexcept
{
    return raw >= static_cast<std::uint8_t>(MpRejectReason::LobbyFull) &&
           raw <= static_cast<std::uint8_t>(MpRejectReason::ProtocolError);
}

[[nodiscard]] constexpr bool IsValidLobbyPhase(const std::uint8_t raw) noexcept
{
    return raw == static_cast<std::uint8_t>(MpLobbyPhase::Lobby) ||
           raw == static_cast<std::uint8_t>(MpLobbyPhase::InMatch);
}

[[nodiscard]] constexpr bool IsValidDisconnectReason(const std::uint8_t raw) noexcept
{
    return raw >= static_cast<std::uint8_t>(MpDisconnectReason::Requested) &&
           raw <= static_cast<std::uint8_t>(MpDisconnectReason::ProtocolViolation);
}

[[nodiscard]] constexpr std::array<std::uint32_t, 256U> BuildCrc32Table() noexcept
{
    std::array<std::uint32_t, 256U> table{};
    for (std::uint32_t i = 0U; i < 256U; ++i)
    {
        std::uint32_t value = i;
        for (std::uint32_t bit = 0U; bit < 8U; ++bit)
        {
            value = (value & 1U) != 0U ? (0xEDB88320U ^ (value >> 1U))
                                       : (value >> 1U);
        }
        table[i] = value;
    }
    return table;
}

inline constexpr std::array<std::uint32_t, 256U> kCrc32Table = BuildCrc32Table();

[[nodiscard]] std::uint32_t UpdateCrc32(
    std::uint32_t crc, const std::span<const std::byte> data) noexcept
{
    for (const std::byte b : data)
    {
        const auto index = static_cast<std::uint8_t>(
            (crc ^ static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b))) &
            0xFFU);
        crc = kCrc32Table[index] ^ (crc >> 8U);
    }
    return crc;
}

class WireWriter final
{
public:
    explicit WireWriter(std::vector<std::byte>& out) noexcept : out_(out) {}

    [[nodiscard]] bool WriteU8(const std::uint8_t value)
    {
        if (out_.size() >= kMpMaxPacketBytes)
            return false;
        out_.push_back(std::byte{value});
        return true;
    }

    [[nodiscard]] bool WriteBool(const bool value)
    {
        return WriteU8(value ? 1U : 0U);
    }

    [[nodiscard]] bool WriteU16(const std::uint16_t value)
    {
        if (kMpMaxPacketBytes - out_.size() < 2U)
            return false;
        out_.push_back(std::byte{static_cast<std::uint8_t>(value & 0xFFU)});
        out_.push_back(
            std::byte{static_cast<std::uint8_t>((value >> 8U) & 0xFFU)});
        return true;
    }

    [[nodiscard]] bool WriteI16(const std::int16_t value)
    {
        return WriteU16(static_cast<std::uint16_t>(value));
    }

    [[nodiscard]] bool WriteU32(const std::uint32_t value)
    {
        if (kMpMaxPacketBytes - out_.size() < 4U)
            return false;
        out_.push_back(std::byte{static_cast<std::uint8_t>(value & 0xFFU)});
        out_.push_back(
            std::byte{static_cast<std::uint8_t>((value >> 8U) & 0xFFU)});
        out_.push_back(
            std::byte{static_cast<std::uint8_t>((value >> 16U) & 0xFFU)});
        out_.push_back(
            std::byte{static_cast<std::uint8_t>((value >> 24U) & 0xFFU)});
        return true;
    }

    [[nodiscard]] bool WriteName(
        const MpSanitizedName& name, const bool allow_empty)
    {
        const std::string_view text = name.view();
        if (text.empty())
        {
            if (!allow_empty)
                return false;
            return WriteU8(0U);
        }
        if (!ValidateNameText(text))
            return false;
        if (!WriteU8(static_cast<std::uint8_t>(text.size())))
            return false;
        if (kMpMaxPacketBytes - out_.size() < text.size())
            return false;
        for (const char ch : text)
            out_.push_back(std::byte{static_cast<unsigned char>(ch)});
        return true;
    }

private:
    std::vector<std::byte>& out_;
};

class WireReader final
{
public:
    explicit WireReader(const std::span<const std::byte> input) noexcept
        : input_(input)
    {
    }

    [[nodiscard]] std::size_t remaining() const noexcept
    {
        return input_.size() - offset_;
    }

    [[nodiscard]] std::expected<std::uint8_t, MpProtocolError> ReadU8() noexcept
    {
        if (remaining() < 1U)
            return std::unexpected(MpProtocolError::TruncatedPayload);
        return std::to_integer<std::uint8_t>(input_[offset_++]);
    }

    [[nodiscard]] std::expected<bool, MpProtocolError> ReadBool() noexcept
    {
        const auto raw = ReadU8();
        if (!raw)
            return std::unexpected(raw.error());
        if (*raw > 1U)
            return std::unexpected(MpProtocolError::InvalidBooleanByte);
        return *raw == 1U;
    }

    [[nodiscard]] std::expected<std::uint16_t, MpProtocolError> ReadU16() noexcept
    {
        if (remaining() < 2U)
            return std::unexpected(MpProtocolError::TruncatedPayload);
        const auto b0 = static_cast<std::uint16_t>(
            std::to_integer<std::uint8_t>(input_[offset_]));
        const auto b1 = static_cast<std::uint16_t>(
            std::to_integer<std::uint8_t>(input_[offset_ + 1U]));
        offset_ += 2U;
        return static_cast<std::uint16_t>(b0 | (b1 << 8U));
    }

    [[nodiscard]] std::expected<std::int16_t, MpProtocolError> ReadI16() noexcept
    {
        const auto raw = ReadU16();
        if (!raw)
            return std::unexpected(raw.error());
        return static_cast<std::int16_t>(*raw);
    }

    [[nodiscard]] std::expected<std::uint32_t, MpProtocolError> ReadU32() noexcept
    {
        if (remaining() < 4U)
            return std::unexpected(MpProtocolError::TruncatedPayload);
        const auto b0 = static_cast<std::uint32_t>(
            std::to_integer<std::uint8_t>(input_[offset_]));
        const auto b1 = static_cast<std::uint32_t>(
            std::to_integer<std::uint8_t>(input_[offset_ + 1U]));
        const auto b2 = static_cast<std::uint32_t>(
            std::to_integer<std::uint8_t>(input_[offset_ + 2U]));
        const auto b3 = static_cast<std::uint32_t>(
            std::to_integer<std::uint8_t>(input_[offset_ + 3U]));
        offset_ += 4U;
        return b0 | (b1 << 8U) | (b2 << 16U) | (b3 << 24U);
    }

    [[nodiscard]] std::expected<MpSanitizedName, MpProtocolError> ReadName(
        const bool allow_empty) noexcept
    {
        const auto len = ReadU8();
        if (!len)
            return std::unexpected(len.error());
        if (*len > kMpMaxNameLength)
            return std::unexpected(MpProtocolError::InvalidName);
        if (remaining() < *len)
            return std::unexpected(MpProtocolError::TruncatedPayload);
        if (*len == 0U)
        {
            if (!allow_empty)
                return std::unexpected(MpProtocolError::InvalidName);
            return MpSanitizedName{};
        }
        std::array<char, kMpMaxNameLength> buffer{};
        for (std::size_t i = 0U; i < *len; ++i)
        {
            buffer[i] = static_cast<char>(
                std::to_integer<unsigned char>(input_[offset_ + i]));
        }
        offset_ += *len;
        return MpSanitizedName::From(std::string_view(buffer.data(), *len));
    }

private:
    std::span<const std::byte> input_;
    std::size_t offset_ = 0U;
};

[[nodiscard]] std::uint16_t ReadHeaderU16(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    const auto b0 = static_cast<std::uint16_t>(
        std::to_integer<std::uint8_t>(bytes[offset]));
    const auto b1 = static_cast<std::uint16_t>(
        std::to_integer<std::uint8_t>(bytes[offset + 1U]));
    return static_cast<std::uint16_t>(b0 | (b1 << 8U));
}

[[nodiscard]] std::uint32_t ReadHeaderU32(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    const auto b0 = static_cast<std::uint32_t>(
        std::to_integer<std::uint8_t>(bytes[offset]));
    const auto b1 = static_cast<std::uint32_t>(
        std::to_integer<std::uint8_t>(bytes[offset + 1U]));
    const auto b2 = static_cast<std::uint32_t>(
        std::to_integer<std::uint8_t>(bytes[offset + 2U]));
    const auto b3 = static_cast<std::uint32_t>(
        std::to_integer<std::uint8_t>(bytes[offset + 3U]));
    return b0 | (b1 << 8U) | (b2 << 16U) | (b3 << 24U);
}

void PatchHeaderU32(
    std::vector<std::byte>& bytes, const std::size_t offset,
    const std::uint32_t value) noexcept
{
    bytes[offset] = std::byte{static_cast<std::uint8_t>(value & 0xFFU)};
    bytes[offset + 1U] =
        std::byte{static_cast<std::uint8_t>((value >> 8U) & 0xFFU)};
    bytes[offset + 2U] =
        std::byte{static_cast<std::uint8_t>((value >> 16U) & 0xFFU)};
    bytes[offset + 3U] =
        std::byte{static_cast<std::uint8_t>((value >> 24U) & 0xFFU)};
}

[[nodiscard]] std::expected<void, MpProtocolError> EncodePayload(
    const MpMessagePayload& payload, WireWriter& writer)
{
    return std::visit(
        [&writer](const auto& msg) -> std::expected<void, MpProtocolError> {
            using T = std::decay_t<decltype(msg)>;
            if constexpr (std::is_same_v<T, MpHelloMessage>)
            {
                if (!msg.player_name.IsValidNonEmpty())
                    return std::unexpected(MpProtocolError::InvalidName);
                if (!writer.WriteName(msg.player_name, false) ||
                    !writer.WriteU32(msg.client_nonce))
                {
                    return std::unexpected(MpProtocolError::PacketTooLarge);
                }
                return {};
            }
            else if constexpr (std::is_same_v<T, MpWelcomeMessage>)
            {
                if (msg.assigned_slot >= kMpMaxSquadSlots)
                    return std::unexpected(MpProtocolError::InvalidSlotIndex);
                if (msg.session_id == 0U)
                    return std::unexpected(MpProtocolError::InvalidSessionId);
                if (!msg.lobby_name.IsValidNonEmpty())
                    return std::unexpected(MpProtocolError::InvalidName);
                if (!writer.WriteU8(msg.assigned_slot) ||
                    !writer.WriteU32(msg.session_id) ||
                    !writer.WriteU32(msg.echoed_nonce) ||
                    !writer.WriteName(msg.lobby_name, false))
                {
                    return std::unexpected(MpProtocolError::PacketTooLarge);
                }
                return {};
            }
            else if constexpr (std::is_same_v<T, MpRejectMessage>)
            {
                const auto raw_reason = static_cast<std::uint8_t>(msg.reason);
                if (!IsValidRejectReason(raw_reason))
                    return std::unexpected(MpProtocolError::InvalidEnumValue);
                if (!writer.WriteU8(raw_reason))
                    return std::unexpected(MpProtocolError::PacketTooLarge);
                return {};
            }
            else if constexpr (std::is_same_v<T, MpLobbySnapshotMessage>)
            {
                if (msg.session_id == 0U)
                    return std::unexpected(MpProtocolError::InvalidSessionId);
                const auto raw_phase = static_cast<std::uint8_t>(msg.phase);
                if (!IsValidLobbyPhase(raw_phase))
                    return std::unexpected(MpProtocolError::InvalidEnumValue);
                if (!msg.lobby_name.IsValidNonEmpty())
                    return std::unexpected(MpProtocolError::InvalidName);
                if (msg.slot_count == 0U || msg.slot_count > kMpMaxSquadSlots)
                {
                    return std::unexpected(
                        MpProtocolError::InvalidSnapshotLayout);
                }
                if (!writer.WriteU32(msg.session_id) ||
                    !writer.WriteU8(raw_phase) ||
                    !writer.WriteName(msg.lobby_name, false) ||
                    !writer.WriteU8(msg.slot_count))
                {
                    return std::unexpected(MpProtocolError::PacketTooLarge);
                }
                for (std::uint8_t i = 0U; i < msg.slot_count; ++i)
                {
                    const auto& slot = msg.slots[i];
                    if (slot.slot_index != i)
                    {
                        return std::unexpected(
                            MpProtocolError::InvalidSnapshotLayout);
                    }
                    if (!slot.occupied)
                    {
                        if (slot.ready || slot.is_host ||
                            !slot.player_name.empty())
                        {
                            return std::unexpected(
                                MpProtocolError::InvalidSnapshotLayout);
                        }
                    }
                    else if (!slot.player_name.IsValidNonEmpty())
                    {
                        return std::unexpected(MpProtocolError::InvalidName);
                    }
                    if (!writer.WriteU8(slot.slot_index) ||
                        !writer.WriteBool(slot.occupied) ||
                        !writer.WriteBool(slot.ready) ||
                        !writer.WriteBool(slot.is_host) ||
                        !writer.WriteName(slot.player_name, !slot.occupied))
                    {
                        return std::unexpected(MpProtocolError::PacketTooLarge);
                    }
                }
                return {};
            }
            else if constexpr (std::is_same_v<T, MpSetReadyMessage>)
            {
                if (msg.session_id == 0U)
                    return std::unexpected(MpProtocolError::InvalidSessionId);
                if (msg.slot_index >= kMpMaxSquadSlots)
                    return std::unexpected(MpProtocolError::InvalidSlotIndex);
                if (!writer.WriteU32(msg.session_id) ||
                    !writer.WriteU8(msg.slot_index) ||
                    !writer.WriteBool(msg.ready))
                {
                    return std::unexpected(MpProtocolError::PacketTooLarge);
                }
                return {};
            }
            else if constexpr (std::is_same_v<T, MpStartMatchMessage>)
            {
                if (msg.session_id == 0U)
                    return std::unexpected(MpProtocolError::InvalidSessionId);
                if (msg.tick_rate_hz < kMpMinTickRateHz ||
                    msg.tick_rate_hz > kMpMaxTickRateHz)
                {
                    return std::unexpected(MpProtocolError::InvalidTickRate);
                }
                if (!writer.WriteU32(msg.session_id) ||
                    !writer.WriteU32(msg.match_seed) ||
                    !writer.WriteU16(msg.tick_rate_hz))
                {
                    return std::unexpected(MpProtocolError::PacketTooLarge);
                }
                return {};
            }
            else if constexpr (std::is_same_v<T, MpInputTickMessage>)
            {
                if (msg.session_id == 0U)
                    return std::unexpected(MpProtocolError::InvalidSessionId);
                if (msg.slot_index >= kMpMaxSquadSlots)
                    return std::unexpected(MpProtocolError::InvalidSlotIndex);
                if (!writer.WriteU32(msg.session_id) ||
                    !writer.WriteU8(msg.slot_index) ||
                    !writer.WriteU32(msg.sim_tick) ||
                    !writer.WriteU16(msg.action_bits) ||
                    !writer.WriteI16(msg.move_x_q12) ||
                    !writer.WriteI16(msg.move_y_q12) ||
                    !writer.WriteI16(msg.aim_yaw_q12) ||
                    !writer.WriteI16(msg.aim_pitch_q12))
                {
                    return std::unexpected(MpProtocolError::PacketTooLarge);
                }
                return {};
            }
            else if constexpr (std::is_same_v<T, MpHeartbeatMessage>)
            {
                if (msg.session_id == 0U)
                    return std::unexpected(MpProtocolError::InvalidSessionId);
                if (msg.slot_index >= kMpMaxSquadSlots)
                    return std::unexpected(MpProtocolError::InvalidSlotIndex);
                if (!writer.WriteU32(msg.session_id) ||
                    !writer.WriteU8(msg.slot_index) ||
                    !writer.WriteU32(msg.ping_token))
                {
                    return std::unexpected(MpProtocolError::PacketTooLarge);
                }
                return {};
            }
            else
            {
                static_assert(std::is_same_v<T, MpDisconnectMessage>);
                if (msg.session_id == 0U)
                    return std::unexpected(MpProtocolError::InvalidSessionId);
                if (msg.slot_index >= kMpMaxSquadSlots)
                    return std::unexpected(MpProtocolError::InvalidSlotIndex);
                const auto raw_reason = static_cast<std::uint8_t>(msg.reason);
                if (!IsValidDisconnectReason(raw_reason))
                    return std::unexpected(MpProtocolError::InvalidEnumValue);
                if (!writer.WriteU32(msg.session_id) ||
                    !writer.WriteU8(msg.slot_index) ||
                    !writer.WriteU8(raw_reason))
                {
                    return std::unexpected(MpProtocolError::PacketTooLarge);
                }
                return {};
            }
        },
        payload);
}

[[nodiscard]] std::expected<MpMessagePayload, MpProtocolError> DecodePayload(
    const MpMessageType type, WireReader& reader) noexcept
{
    switch (type)
    {
    case MpMessageType::Hello:
    {
        const auto name = reader.ReadName(false);
        if (!name)
            return std::unexpected(name.error());
        const auto nonce = reader.ReadU32();
        if (!nonce)
            return std::unexpected(nonce.error());
        return MpHelloMessage{.player_name = *name, .client_nonce = *nonce};
    }
    case MpMessageType::Welcome:
    {
        const auto slot = reader.ReadU8();
        if (!slot)
            return std::unexpected(slot.error());
        if (*slot >= kMpMaxSquadSlots)
            return std::unexpected(MpProtocolError::InvalidSlotIndex);
        const auto session_id = reader.ReadU32();
        if (!session_id)
            return std::unexpected(session_id.error());
        if (*session_id == 0U)
            return std::unexpected(MpProtocolError::InvalidSessionId);
        const auto nonce = reader.ReadU32();
        if (!nonce)
            return std::unexpected(nonce.error());
        const auto lobby_name = reader.ReadName(false);
        if (!lobby_name)
            return std::unexpected(lobby_name.error());
        return MpWelcomeMessage{
            .assigned_slot = *slot,
            .session_id = *session_id,
            .echoed_nonce = *nonce,
            .lobby_name = *lobby_name,
        };
    }
    case MpMessageType::Reject:
    {
        const auto raw_reason = reader.ReadU8();
        if (!raw_reason)
            return std::unexpected(raw_reason.error());
        if (!IsValidRejectReason(*raw_reason))
            return std::unexpected(MpProtocolError::InvalidEnumValue);
        return MpRejectMessage{
            .reason = static_cast<MpRejectReason>(*raw_reason),
        };
    }
    case MpMessageType::LobbySnapshot:
    {
        const auto session_id = reader.ReadU32();
        if (!session_id)
            return std::unexpected(session_id.error());
        if (*session_id == 0U)
            return std::unexpected(MpProtocolError::InvalidSessionId);
        const auto raw_phase = reader.ReadU8();
        if (!raw_phase)
            return std::unexpected(raw_phase.error());
        if (!IsValidLobbyPhase(*raw_phase))
            return std::unexpected(MpProtocolError::InvalidEnumValue);
        const auto lobby_name = reader.ReadName(false);
        if (!lobby_name)
            return std::unexpected(lobby_name.error());
        const auto slot_count = reader.ReadU8();
        if (!slot_count)
            return std::unexpected(slot_count.error());
        if (*slot_count == 0U || *slot_count > kMpMaxSquadSlots)
            return std::unexpected(MpProtocolError::InvalidSnapshotLayout);

        MpLobbySnapshotMessage snapshot{};
        snapshot.session_id = *session_id;
        snapshot.phase = static_cast<MpLobbyPhase>(*raw_phase);
        snapshot.lobby_name = *lobby_name;
        snapshot.slot_count = *slot_count;
        for (std::uint8_t i = 0U; i < *slot_count; ++i)
        {
            const auto slot_index = reader.ReadU8();
            if (!slot_index)
                return std::unexpected(slot_index.error());
            if (*slot_index != i)
                return std::unexpected(MpProtocolError::InvalidSnapshotLayout);
            const auto occupied = reader.ReadBool();
            if (!occupied)
                return std::unexpected(occupied.error());
            const auto ready = reader.ReadBool();
            if (!ready)
                return std::unexpected(ready.error());
            const auto is_host = reader.ReadBool();
            if (!is_host)
                return std::unexpected(is_host.error());
            const auto name = reader.ReadName(!*occupied);
            if (!name)
                return std::unexpected(name.error());
            if (!*occupied && (*ready || *is_host || !name->empty()))
                return std::unexpected(MpProtocolError::InvalidSnapshotLayout);
            snapshot.slots[i] = MpLobbySlotInfo{
                .slot_index = *slot_index,
                .occupied = *occupied,
                .ready = *ready,
                .is_host = *is_host,
                .player_name = *name,
            };
        }
        return snapshot;
    }
    case MpMessageType::SetReady:
    {
        const auto session_id = reader.ReadU32();
        if (!session_id)
            return std::unexpected(session_id.error());
        if (*session_id == 0U)
            return std::unexpected(MpProtocolError::InvalidSessionId);
        const auto slot = reader.ReadU8();
        if (!slot)
            return std::unexpected(slot.error());
        if (*slot >= kMpMaxSquadSlots)
            return std::unexpected(MpProtocolError::InvalidSlotIndex);
        const auto ready = reader.ReadBool();
        if (!ready)
            return std::unexpected(ready.error());
        return MpSetReadyMessage{
            .session_id = *session_id,
            .slot_index = *slot,
            .ready = *ready,
        };
    }
    case MpMessageType::StartMatch:
    {
        const auto session_id = reader.ReadU32();
        if (!session_id)
            return std::unexpected(session_id.error());
        if (*session_id == 0U)
            return std::unexpected(MpProtocolError::InvalidSessionId);
        const auto seed = reader.ReadU32();
        if (!seed)
            return std::unexpected(seed.error());
        const auto tick_rate = reader.ReadU16();
        if (!tick_rate)
            return std::unexpected(tick_rate.error());
        if (*tick_rate < kMpMinTickRateHz || *tick_rate > kMpMaxTickRateHz)
            return std::unexpected(MpProtocolError::InvalidTickRate);
        return MpStartMatchMessage{
            .session_id = *session_id,
            .match_seed = *seed,
            .tick_rate_hz = *tick_rate,
        };
    }
    case MpMessageType::InputTick:
    {
        const auto session_id = reader.ReadU32();
        if (!session_id)
            return std::unexpected(session_id.error());
        if (*session_id == 0U)
            return std::unexpected(MpProtocolError::InvalidSessionId);
        const auto slot = reader.ReadU8();
        if (!slot)
            return std::unexpected(slot.error());
        if (*slot >= kMpMaxSquadSlots)
            return std::unexpected(MpProtocolError::InvalidSlotIndex);
        const auto sim_tick = reader.ReadU32();
        if (!sim_tick)
            return std::unexpected(sim_tick.error());
        const auto action_bits = reader.ReadU16();
        if (!action_bits)
            return std::unexpected(action_bits.error());
        const auto move_x = reader.ReadI16();
        if (!move_x)
            return std::unexpected(move_x.error());
        const auto move_y = reader.ReadI16();
        if (!move_y)
            return std::unexpected(move_y.error());
        const auto aim_yaw = reader.ReadI16();
        if (!aim_yaw)
            return std::unexpected(aim_yaw.error());
        const auto aim_pitch = reader.ReadI16();
        if (!aim_pitch)
            return std::unexpected(aim_pitch.error());
        return MpInputTickMessage{
            .session_id = *session_id,
            .slot_index = *slot,
            .sim_tick = *sim_tick,
            .action_bits = *action_bits,
            .move_x_q12 = *move_x,
            .move_y_q12 = *move_y,
            .aim_yaw_q12 = *aim_yaw,
            .aim_pitch_q12 = *aim_pitch,
        };
    }
    case MpMessageType::Heartbeat:
    {
        const auto session_id = reader.ReadU32();
        if (!session_id)
            return std::unexpected(session_id.error());
        if (*session_id == 0U)
            return std::unexpected(MpProtocolError::InvalidSessionId);
        const auto slot = reader.ReadU8();
        if (!slot)
            return std::unexpected(slot.error());
        if (*slot >= kMpMaxSquadSlots)
            return std::unexpected(MpProtocolError::InvalidSlotIndex);
        const auto token = reader.ReadU32();
        if (!token)
            return std::unexpected(token.error());
        return MpHeartbeatMessage{
            .session_id = *session_id,
            .slot_index = *slot,
            .ping_token = *token,
        };
    }
    case MpMessageType::Disconnect:
    {
        const auto session_id = reader.ReadU32();
        if (!session_id)
            return std::unexpected(session_id.error());
        if (*session_id == 0U)
            return std::unexpected(MpProtocolError::InvalidSessionId);
        const auto slot = reader.ReadU8();
        if (!slot)
            return std::unexpected(slot.error());
        if (*slot >= kMpMaxSquadSlots)
            return std::unexpected(MpProtocolError::InvalidSlotIndex);
        const auto raw_reason = reader.ReadU8();
        if (!raw_reason)
            return std::unexpected(raw_reason.error());
        if (!IsValidDisconnectReason(*raw_reason))
            return std::unexpected(MpProtocolError::InvalidEnumValue);
        return MpDisconnectMessage{
            .session_id = *session_id,
            .slot_index = *slot,
            .reason = static_cast<MpDisconnectReason>(*raw_reason),
        };
    }
    }
    return std::unexpected(MpProtocolError::UnknownMessageType);
}
} // namespace

std::expected<MpSanitizedName, MpProtocolError> MpSanitizedName::From(
    const std::string_view text) noexcept
{
    if (!ValidateNameText(text))
        return std::unexpected(MpProtocolError::InvalidName);
    MpSanitizedName out{};
    std::copy_n(text.data(), text.size(), out.chars_.data());
    out.length_ = static_cast<std::uint8_t>(text.size());
    return out;
}

bool MpSanitizedName::IsValidNonEmpty() const noexcept
{
    return length_ <= kMpMaxNameLength && ValidateNameText(view());
}

MpMessageType MessageTypeOf(const MpMessagePayload& payload) noexcept
{
    return std::visit(
        [](const auto& msg) noexcept -> MpMessageType {
            using T = std::decay_t<decltype(msg)>;
            if constexpr (std::is_same_v<T, MpHelloMessage>)
                return MpMessageType::Hello;
            else if constexpr (std::is_same_v<T, MpWelcomeMessage>)
                return MpMessageType::Welcome;
            else if constexpr (std::is_same_v<T, MpRejectMessage>)
                return MpMessageType::Reject;
            else if constexpr (std::is_same_v<T, MpLobbySnapshotMessage>)
                return MpMessageType::LobbySnapshot;
            else if constexpr (std::is_same_v<T, MpSetReadyMessage>)
                return MpMessageType::SetReady;
            else if constexpr (std::is_same_v<T, MpStartMatchMessage>)
                return MpMessageType::StartMatch;
            else if constexpr (std::is_same_v<T, MpInputTickMessage>)
                return MpMessageType::InputTick;
            else if constexpr (std::is_same_v<T, MpHeartbeatMessage>)
                return MpMessageType::Heartbeat;
            else
                return MpMessageType::Disconnect;
        },
        payload);
}

std::uint32_t ComputeMpCrc32(const std::span<const std::byte> data) noexcept
{
    return UpdateCrc32(0xFFFFFFFFU, data) ^ 0xFFFFFFFFU;
}

std::expected<std::vector<std::byte>, MpProtocolError> EncodeMpPacket(
    const MpPacket& packet) noexcept
{
    try
    {
        std::vector<std::byte> wire;
        wire.reserve(64U);

        for (const std::byte b : kMpProtocolMagic)
            wire.push_back(b);

        WireWriter writer(wire);
        if (!writer.WriteU16(kMpProtocolVersion) ||
            !writer.WriteU8(
                static_cast<std::uint8_t>(MessageTypeOf(packet.payload))) ||
            !writer.WriteU8(0U) || !writer.WriteU32(packet.sequence) ||
            !writer.WriteU32(0U) || !writer.WriteU32(0U))
        {
            return std::unexpected(MpProtocolError::PacketTooLarge);
        }

        const auto encoded = EncodePayload(packet.payload, writer);
        if (!encoded)
            return std::unexpected(encoded.error());

        if (wire.size() > kMpMaxPacketBytes)
            return std::unexpected(MpProtocolError::PacketTooLarge);

        const auto payload_size =
            static_cast<std::uint32_t>(wire.size() - kMpPacketHeaderBytes);
        PatchHeaderU32(wire, 16U, payload_size);

        std::uint32_t crc = 0xFFFFFFFFU;
        crc = UpdateCrc32(
            crc, std::span<const std::byte>(wire.data(), 20U));
        crc = UpdateCrc32(crc,
            std::span<const std::byte>(
                wire.data() + kMpPacketHeaderBytes, payload_size));
        PatchHeaderU32(wire, 20U, crc ^ 0xFFFFFFFFU);

        return wire;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MpProtocolError::AllocationFailed);
    }
}

std::expected<MpPacket, MpProtocolError> DecodeMpPacket(
    const std::span<const std::byte> wire_bytes) noexcept
{
    if (wire_bytes.size() < kMpPacketHeaderBytes)
        return std::unexpected(MpProtocolError::PacketTooSmall);
    if (wire_bytes.size() > kMpMaxPacketBytes)
        return std::unexpected(MpProtocolError::PacketTooLarge);

    for (std::size_t i = 0U; i < kMpProtocolMagic.size(); ++i)
    {
        if (wire_bytes[i] != kMpProtocolMagic[i])
            return std::unexpected(MpProtocolError::BadMagic);
    }

    const std::uint16_t version = ReadHeaderU16(wire_bytes, 8U);
    if (version != kMpProtocolVersion)
        return std::unexpected(MpProtocolError::UnsupportedVersion);

    const std::uint8_t raw_type = std::to_integer<std::uint8_t>(wire_bytes[10U]);
    const std::uint8_t flags = std::to_integer<std::uint8_t>(wire_bytes[11U]);
    if (flags != 0U)
        return std::unexpected(MpProtocolError::NonZeroFlags);

    const std::uint32_t sequence = ReadHeaderU32(wire_bytes, 12U);
    const std::uint32_t declared_payload_len = ReadHeaderU32(wire_bytes, 16U);
    const std::uint32_t expected_crc = ReadHeaderU32(wire_bytes, 20U);

    const std::size_t actual_payload_len =
        wire_bytes.size() - kMpPacketHeaderBytes;
    if (declared_payload_len != actual_payload_len)
        return std::unexpected(MpProtocolError::LengthMismatch);

    // Verify CRC-32 over header prefix [0..19] + payload BEFORE payload decode.
    std::uint32_t crc = 0xFFFFFFFFU;
    crc = UpdateCrc32(crc, wire_bytes.subspan(0U, 20U));
    crc = UpdateCrc32(
        crc, wire_bytes.subspan(kMpPacketHeaderBytes, actual_payload_len));
    if ((crc ^ 0xFFFFFFFFU) != expected_crc)
        return std::unexpected(MpProtocolError::ChecksumMismatch);

    if (raw_type < static_cast<std::uint8_t>(MpMessageType::Hello) ||
        raw_type > static_cast<std::uint8_t>(MpMessageType::Disconnect))
    {
        return std::unexpected(MpProtocolError::UnknownMessageType);
    }

    WireReader reader(
        wire_bytes.subspan(kMpPacketHeaderBytes, actual_payload_len));
    auto payload =
        DecodePayload(static_cast<MpMessageType>(raw_type), reader);
    if (!payload)
        return std::unexpected(payload.error());
    if (reader.remaining() != 0U)
        return std::unexpected(MpProtocolError::TrailingBytes);

    return MpPacket{
        .sequence = sequence,
        .payload = std::move(*payload),
    };
}

bool MpNamesEqualCaseInsensitive(
    const std::string_view lhs, const std::string_view rhs) noexcept
{
    if (lhs.size() != rhs.size())
        return false;
    for (std::size_t i = 0U; i < lhs.size(); ++i)
    {
        if (AsciiLower(static_cast<unsigned char>(lhs[i])) !=
            AsciiLower(static_cast<unsigned char>(rhs[i])))
        {
            return false;
        }
    }
    return true;
}
} // namespace omega::multiplayer
