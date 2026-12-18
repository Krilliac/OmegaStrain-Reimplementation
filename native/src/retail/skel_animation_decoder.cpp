#include "omega/retail/skel_animation_decoder.h"

#include "omega/retail/ska_container_descriptor.h"
#include "omega/retail/skl_container_descriptor.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::retail
{
namespace
{
using asset::DecodeError;
using asset::DecodeErrorCode;
using asset::DecodeLimits;
using asset::Float3IR;
using asset::JointIR;
using asset::Matrix4x4IR;

constexpr std::size_t kSkelHeaderBytes = 16U;
constexpr std::size_t kSkelBoneEntryBytes = 32U;
constexpr float kMaxBindCoordinateAbs = 1.0e5F;
constexpr float kSkaQuaternionTolerance = 0.02F;

[[nodiscard]] DecodeError MakeError(const DecodeErrorCode code, std::string message)
{
    return DecodeError{
        .code = code,
        .byte_offset = std::nullopt,
        .message = std::move(message),
    };
}

[[nodiscard]] DecodeLimits TightenLimits(const DecodeLimits requested) noexcept
{
    const DecodeLimits ceiling{};
    return DecodeLimits{
        .maximum_input_bytes = std::min(requested.maximum_input_bytes, ceiling.maximum_input_bytes),
        .maximum_output_bytes =
            std::min(requested.maximum_output_bytes, ceiling.maximum_output_bytes),
        .maximum_scratch_bytes =
            std::min(requested.maximum_scratch_bytes, ceiling.maximum_scratch_bytes),
        .maximum_items = std::min(requested.maximum_items, ceiling.maximum_items),
        .maximum_string_bytes =
            std::min(requested.maximum_string_bytes, ceiling.maximum_string_bytes),
        .maximum_nesting_depth =
            std::min(requested.maximum_nesting_depth, ceiling.maximum_nesting_depth),
    };
}

[[nodiscard]] bool CheckedAdd(
    const std::uint64_t left, const std::uint64_t right, std::uint64_t& out) noexcept
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
        return false;
    out = left + right;
    return true;
}

[[nodiscard]] bool CheckedMul(
    const std::uint64_t left, const std::uint64_t right, std::uint64_t& out) noexcept
{
    if (left != 0U && right > std::numeric_limits<std::uint64_t>::max() / left)
        return false;
    out = left * right;
    return true;
}

[[nodiscard]] std::uint32_t ReadU32(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset])) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 1U])) << 8U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 2U])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 3U])) << 24U);
}

[[nodiscard]] float ReadF32(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept
{
    return std::bit_cast<float>(ReadU32(bytes, offset));
}

[[nodiscard]] float CanonicalZero(const float v) noexcept
{
    return v == 0.0F ? 0.0F : v;
}

[[nodiscard]] std::string_view TrimAsciiWs(std::string_view sv) noexcept
{
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t'))
        sv.remove_prefix(1U);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t'))
        sv.remove_suffix(1U);
    return sv;
}

[[nodiscard]] bool EndsWithCaseInsensitive(
    const std::string_view text, const std::string_view suffix) noexcept
{
    if (text.size() < suffix.size())
        return false;
    const std::size_t start = text.size() - suffix.size();
    for (std::size_t i = 0U; i < suffix.size(); ++i)
    {
        char a = text[start + i];
        char b = suffix[i];
        if (a >= 'a' && a <= 'z')
            a = static_cast<char>(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z')
            b = static_cast<char>(b - 'a' + 'A');
        if (a != b)
            return false;
    }
    return true;
}

[[nodiscard]] bool NormalizeQuaternionUnit(
    const std::array<float, 4>& raw, std::array<float, 4>& normalized) noexcept
{
    for (const float c : raw)
    {
        if (!std::isfinite(c))
            return false;
    }
    const double len_sq = static_cast<double>(raw[0]) * static_cast<double>(raw[0]) +
                          static_cast<double>(raw[1]) * static_cast<double>(raw[1]) +
                          static_cast<double>(raw[2]) * static_cast<double>(raw[2]) +
                          static_cast<double>(raw[3]) * static_cast<double>(raw[3]);
    if (!std::isfinite(len_sq) || len_sq <= 1.0e-6)
        return false;
    const double len = std::sqrt(len_sq);
    if (std::fabs(len - 1.0) > static_cast<double>(kSkaQuaternionTolerance))
        return false;
    const double inv = 1.0 / len;
    for (std::size_t i = 0U; i < 4U; ++i)
        normalized[i] = CanonicalZero(static_cast<float>(static_cast<double>(raw[i]) * inv));
    return true;
}
} // namespace

asset::CookedAnimationClipIR SkaAnimationIR::ToCookedAnimationClipIR(
    const std::string_view clip_name, const std::uint32_t skeleton_joint_count,
    const bool looping) const
{
    asset::CookedAnimationClipIR clip{};
    clip.clip_name = clip_name.empty() ? "ska_clip" : std::string(clip_name);
    clip.looping = looping;

    const std::uint32_t joint_count = std::clamp<std::uint32_t>(
        skeleton_joint_count, 1U, asset::kMaximumSkeletonJoints);
    clip.joint_count = joint_count;

    const std::size_t clamped_frames =
        std::min<std::size_t>(frames.size(), asset::kMaximumClipKeyframes);
    const float safe_dt =
        (std::isfinite(frame_dt_seconds) && frame_dt_seconds > 0.0F && frame_dt_seconds <= 1.0F)
            ? frame_dt_seconds
            : (1.0F / 30.0F);
    const float raw_duration = clamped_frames > 1U
                                   ? static_cast<float>(clamped_frames - 1U) * safe_dt
                                   : safe_dt;
    clip.duration_seconds = std::min(raw_duration, asset::kCookedAnimationMaxDurationSeconds);

    if (clamped_frames == 0U)
        return clip;

    std::vector<bool> used_joint(joint_count, false);
    for (std::size_t ch = 0U; ch < active_bone_indices.size(); ++ch)
    {
        const std::uint32_t joint_idx = active_bone_indices[ch];
        if (joint_idx >= joint_count || used_joint[joint_idx])
            continue;
        used_joint[joint_idx] = true;

        asset::CookedAnimationTrackIR track{};
        track.joint_index = joint_idx;
        track.keyframes.reserve(clamped_frames);
        for (std::size_t f = 0U; f < clamped_frames; ++f)
        {
            const SkaFrameIR& frame = frames[f];
            asset::CookedAnimationKeyframeIR kf{};
            kf.time_seconds = std::min(
                CanonicalZero(static_cast<float>(f) * safe_dt), clip.duration_seconds);
            if (joint_idx == 0U)
            {
                kf.translation = {
                    CanonicalZero(frame.root_translation.x),
                    CanonicalZero(frame.root_translation.y),
                    CanonicalZero(frame.root_translation.z),
                };
            }
            if (ch < frame.bone_rotations_xyzw.size())
                kf.rotation_xyzw = frame.bone_rotations_xyzw[ch];
            track.keyframes.push_back(kf);
        }
        clip.tracks.push_back(std::move(track));
    }

    return clip;
}

asset::DecodeResult<SkelSkeletonData> DecodeSkelSkeleton(
    const std::span<const std::byte> skel_bytes, const DecodeLimits requested_limits)
{
    try
    {
        const DecodeLimits limits = TightenLimits(requested_limits);
        if (skel_bytes.size() > limits.maximum_input_bytes)
        {
            return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                "skel input exceeds decoder byte limit"));
        }
        if (skel_bytes.size() < kSkelHeaderBytes)
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::Truncated, "skel header is truncated"));
        }

        const std::uint32_t bone_count = ReadU32(skel_bytes, 0U);
        if (bone_count == 0U || bone_count > asset::kMaximumSkeletonJoints)
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::Malformed, "skel bone_count is zero or exceeds ceiling"));
        }
        if (ReadU32(skel_bytes, 4U) != 0U || ReadU32(skel_bytes, 8U) != 0U ||
            ReadU32(skel_bytes, 12U) != 0U)
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::Malformed, "skel header reserved words must be zero"));
        }

        std::uint64_t entry_bytes = 0U;
        std::uint64_t expected_bytes = 0U;
        if (!CheckedMul(bone_count, kSkelBoneEntryBytes, entry_bytes) ||
            !CheckedAdd(kSkelHeaderBytes, entry_bytes, expected_bytes))
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::Overflow, "skel size calculation overflows"));
        }
        if (skel_bytes.size() < expected_bytes)
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::Truncated, "skel payload is truncated"));
        }
        for (std::size_t tail = static_cast<std::size_t>(expected_bytes); tail < skel_bytes.size();
             ++tail)
        {
            if (skel_bytes[tail] != std::byte{0})
            {
                return std::unexpected(MakeError(
                    DecodeErrorCode::Malformed, "skel contains non-zero trailing bytes"));
            }
        }

        std::uint64_t est_output = sizeof(SkelSkeletonData);
        std::uint64_t joint_bytes = 0U;
        if (!CheckedMul(bone_count, sizeof(JointIR) + 8U + sizeof(std::uint8_t), joint_bytes) ||
            !CheckedAdd(est_output, joint_bytes, est_output))
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::Overflow, "skel output estimate overflows"));
        }
        if (bone_count > limits.maximum_items || est_output > limits.maximum_output_bytes)
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::LimitExceeded, "skel exceeds decoder item or output limit"));
        }

        SkelSkeletonData out{};
        out.skeleton.joints.reserve(bone_count);
        out.mirror_bones.reserve(bone_count);

        for (std::uint32_t i = 0U; i < bone_count; ++i)
        {
            const std::size_t off = kSkelHeaderBytes + static_cast<std::size_t>(i) * kSkelBoneEntryBytes;
            const auto raw_parent =
                static_cast<std::int8_t>(std::to_integer<std::uint8_t>(skel_bytes[off + 0U]));
            const std::uint8_t mirror = std::to_integer<std::uint8_t>(skel_bytes[off + 1U]);

            if (raw_parent < -1 || raw_parent >= static_cast<std::int32_t>(i))
            {
                return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                    "skel bone parent index is cyclic or out of topological order"));
            }

            std::array<float, 6> floats{};
            for (std::size_t k = 0U; k < 6U; ++k)
            {
                const float f = ReadF32(skel_bytes, off + 8U + k * 4U);
                if (!std::isfinite(f) || std::fabs(f) > kMaxBindCoordinateAbs)
                {
                    return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                        "skel bone bind transform contains non-finite or out-of-range value"));
                }
                floats[k] = CanonicalZero(f);
            }

            Matrix4x4IR local = asset::kIdentityMatrix4x4IR;
            local.row_major[3] = floats[0];
            local.row_major[7] = floats[1];
            local.row_major[11] = floats[2];

            JointIR joint{
                .name = "bone_" + std::to_string(i),
                .parent_index = raw_parent >= 0
                                    ? std::optional<std::uint32_t>{static_cast<std::uint32_t>(raw_parent)}
                                    : std::nullopt,
                .local_bind_transform = local,
            };
            out.skeleton.joints.push_back(std::move(joint));
            out.mirror_bones.push_back(mirror);
        }

        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded, "skel decode allocation failed"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(MakeError(DecodeErrorCode::Overflow, "skel decode length overflow"));
    }
}

asset::DecodeResult<BonScaleTable> DecodeBonScales(
    const std::span<const std::byte> bon_bytes, const DecodeLimits requested_limits)
{
    try
    {
        const DecodeLimits limits = TightenLimits(requested_limits);
        if (bon_bytes.size() > limits.maximum_input_bytes)
        {
            return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                "bon input exceeds decoder byte limit"));
        }
        if (bon_bytes.size() < kBonPayloadBytes)
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::Truncated, "bon payload is shorter than 336 bytes"));
        }
        if ((bon_bytes.size() % 16U) != 0U)
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::Malformed, "bon payload is not 16-byte aligned"));
        }
        for (std::size_t tail = kBonPayloadBytes; tail < bon_bytes.size(); ++tail)
        {
            if (bon_bytes[tail] != std::byte{0})
            {
                return std::unexpected(MakeError(
                    DecodeErrorCode::Malformed, "bon contains non-zero trailing padding"));
            }
        }

        const std::uint64_t output_bytes =
            sizeof(BonScaleTable) + static_cast<std::uint64_t>(kBonExpectedBoneCount) * 16U;
        if (kBonExpectedBoneCount > limits.maximum_items || output_bytes > limits.maximum_output_bytes)
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::LimitExceeded, "bon exceeds decoder item or output limit"));
        }

        BonScaleTable table{};
        table.bone_scales.reserve(kBonExpectedBoneCount);
        for (std::uint32_t i = 0U; i < kBonExpectedBoneCount; ++i)
        {
            const std::size_t off = static_cast<std::size_t>(i) * 16U;
            std::array<float, 4> vec{};
            for (std::size_t k = 0U; k < 4U; ++k)
            {
                const float f = ReadF32(bon_bytes, off + k * 4U);
                if (!std::isfinite(f) || std::fabs(f) > kMaxBindCoordinateAbs)
                {
                    return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                        "bon bone scale contains non-finite or out-of-range value"));
                }
                vec[k] = CanonicalZero(f);
            }
            table.bone_scales.push_back(vec);
        }
        return table;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded, "bon decode allocation failed"));
    }
}

asset::DecodeResult<SklManifestIR> DecodeSklManifest(
    const std::span<const std::byte> skl_bytes, const DecodeLimits requested_limits)
{
    try
    {
        const DecodeLimits limits = TightenLimits(requested_limits);
        if (skl_bytes.size() > limits.maximum_input_bytes)
        {
            return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                "skl manifest input exceeds decoder byte limit"));
        }

        const auto container = InspectSklContainer(skl_bytes, limits);
        if (!container)
            return std::unexpected(container.error());

        std::vector<std::string_view> tokens;
        tokens.reserve(container->records.size());
        for (const SklRecordDescriptor& rec : container->records)
        {
            if (rec.token_region.offset > skl_bytes.size() ||
                rec.token_region.size > skl_bytes.size() - rec.token_region.offset)
            {
                return std::unexpected(MakeError(
                    DecodeErrorCode::Truncated, "skl record region exceeds input"));
            }
            const std::string_view raw(
                reinterpret_cast<const char*>(skl_bytes.data() + rec.token_region.offset),
                static_cast<std::size_t>(rec.token_region.size));
            const std::string_view trimmed = TrimAsciiWs(raw);
            if (trimmed.empty())
                continue;
            if (trimmed.size() > limits.maximum_string_bytes)
            {
                return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                    "skl manifest token exceeds decoder string limit"));
            }
            tokens.push_back(trimmed);
        }

        if (tokens.size() < 4U || !EndsWithCaseInsensitive(tokens[3], ".SKEL"))
        {
            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                "skl manifest missing required 4-line header with .SKEL entry"));
        }

        std::uint64_t output_bytes = sizeof(SklManifestIR);
        for (const std::string_view tok : tokens)
        {
            if (!CheckedAdd(output_bytes, tok.size(), output_bytes))
            {
                return std::unexpected(MakeError(
                    DecodeErrorCode::Overflow, "skl manifest output size overflows"));
            }
        }
        const std::size_t pair_count = (tokens.size() - 4U) / 2U;
        std::uint64_t part_struct_bytes = 0U;
        if (!CheckedMul(pair_count, sizeof(SklPartBinding), part_struct_bytes) ||
            !CheckedAdd(output_bytes, part_struct_bytes, output_bytes))
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::Overflow, "skl manifest part table overflows"));
        }
        if (tokens.size() > limits.maximum_items || output_bytes > limits.maximum_output_bytes)
        {
            return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                "skl manifest exceeds decoder item or output limit"));
        }

        SklManifestIR manifest{};
        manifest.bon_stem = std::string(tokens[0]);
        manifest.preset_token = std::string(tokens[1]);
        manifest.shadow_skm = std::string(tokens[2]);
        manifest.skel_filename = std::string(tokens[3]);
        manifest.parts.reserve(pair_count);
        for (std::size_t i = 0U; i < pair_count; ++i)
        {
            manifest.parts.push_back(SklPartBinding{
                .skm_name = std::string(tokens[4U + i * 2U]),
                .tdx_name = std::string(tokens[5U + i * 2U]),
            });
        }
        if (((tokens.size() - 4U) & 1U) != 0U)
            manifest.trailing_token = std::string(tokens.back());

        return manifest;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded, "skl decode allocation failed"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(MakeError(DecodeErrorCode::Overflow, "skl decode length overflow"));
    }
}

asset::DecodeResult<SkaAnimationIR> DecodeSkaAnimation(
    const std::span<const std::byte> ska_bytes, const DecodeLimits requested_limits)
{
    try
    {
        const DecodeLimits limits = TightenLimits(requested_limits);
        if (ska_bytes.size() > limits.maximum_input_bytes)
        {
            return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                "ska animation input exceeds decoder byte limit"));
        }

        const auto container = InspectSkaContainer(ska_bytes, limits);
        if (!container)
            return std::unexpected(container.error());

        if (container->logical_extent.relation == ObservedExtentRelation::ExceedsInput)
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::Truncated, "ska counted frame region exceeds input size"));
        }
        if (container->counted_group_count == 0U ||
            container->counted_group_count > asset::kMaximumClipKeyframes ||
            container->counted_words_per_group < 4U ||
            (container->counted_words_per_group % 4U) != 0U)
        {
            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                "ska frame count or stride is invalid"));
        }

        const float dt = ReadF32(ska_bytes, 0x0CU);
        if (!std::isfinite(dt) || !(dt > 0.0F) || dt > 1.0F)
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::Malformed, "ska frame delta-time is not finite and in (0, 1]"));
        }

        const std::uint32_t mask = ReadU32(ska_bytes, 0x20U);
        std::vector<std::uint32_t> active_bones;
        for (std::uint32_t bit = 0U; bit < 32U; ++bit)
        {
            if ((mask & (std::uint32_t{1U} << bit)) != 0U)
                active_bones.push_back(bit);
        }

        const std::uint64_t words_per_frame = container->counted_words_per_group;
        std::uint32_t bone_channels = 0U;
        std::uint64_t quat_word_offset = 4U;
        if (!active_bones.empty())
        {
            const std::uint64_t needed_quat_words =
                static_cast<std::uint64_t>(active_bones.size()) * 4U;
            if (needed_quat_words + 4U > words_per_frame)
            {
                return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                    "ska active bone bitmask exceeds frame word stride"));
            }
            bone_channels = static_cast<std::uint32_t>(active_bones.size());
            quat_word_offset = words_per_frame - needed_quat_words;
        }
        else
        {
            bone_channels = static_cast<std::uint32_t>((words_per_frame - 4U) / 4U);
            if (bone_channels > asset::kMaximumSkeletonJoints)
            {
                return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                    "ska bone channel count exceeds skeleton joint ceiling"));
            }
            active_bones.reserve(bone_channels);
            for (std::uint32_t b = 0U; b < bone_channels; ++b)
                active_bones.push_back(b);
            quat_word_offset = 4U;
        }

        std::uint64_t total_items = 0U;
        std::uint64_t frame_bytes = 0U;
        std::uint64_t total_output_bytes = sizeof(SkaAnimationIR);
        const std::uint64_t per_frame_items = 1ULL + static_cast<std::uint64_t>(bone_channels);
        const std::uint64_t per_frame_output =
            sizeof(SkaFrameIR) + static_cast<std::uint64_t>(bone_channels) * 16U;
        if (!CheckedMul(container->counted_group_count, per_frame_items, total_items) ||
            !CheckedMul(container->counted_group_count, per_frame_output, frame_bytes) ||
            !CheckedAdd(total_output_bytes, frame_bytes, total_output_bytes))
        {
            return std::unexpected(MakeError(
                DecodeErrorCode::Overflow, "ska output budget calculation overflows"));
        }
        if (total_items > limits.maximum_items || total_output_bytes > limits.maximum_output_bytes)
        {
            return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                "ska animation exceeds decoder item or output limit"));
        }

        SkaAnimationIR out{};
        out.frame_dt_seconds = CanonicalZero(dt);
        out.active_bone_bitmask = mask;
        out.bone_channel_count = bone_channels;
        out.active_bone_indices = std::move(active_bones);
        out.frames.reserve(static_cast<std::size_t>(container->counted_group_count));

        const std::size_t stride_bytes = static_cast<std::size_t>(words_per_frame * 4U);
        const std::size_t quat_byte_offset = static_cast<std::size_t>(quat_word_offset * 4U);

        for (std::uint64_t g = 0U; g < container->counted_group_count; ++g)
        {
            const std::size_t base =
                static_cast<std::size_t>(container->counted_region.offset + g * stride_bytes);
            const float rx = ReadF32(ska_bytes, base + 0U);
            const float ry = ReadF32(ska_bytes, base + 4U);
            const float rz = ReadF32(ska_bytes, base + 8U);
            if (!std::isfinite(rx) || !std::isfinite(ry) || !std::isfinite(rz) ||
                std::fabs(rx) > kMaxBindCoordinateAbs || std::fabs(ry) > kMaxBindCoordinateAbs ||
                std::fabs(rz) > kMaxBindCoordinateAbs)
            {
                return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                    "ska frame root translation is non-finite or out of range"));
            }

            SkaFrameIR frame{};
            frame.root_translation = Float3IR{
                .x = CanonicalZero(rx),
                .y = CanonicalZero(ry),
                .z = CanonicalZero(rz),
            };
            frame.bone_rotations_xyzw.reserve(bone_channels);

            for (std::uint32_t q = 0U; q < bone_channels; ++q)
            {
                const std::size_t qoff = base + quat_byte_offset + static_cast<std::size_t>(q) * 16U;
                const std::array<float, 4> raw_q{
                    ReadF32(ska_bytes, qoff + 0U),
                    ReadF32(ska_bytes, qoff + 4U),
                    ReadF32(ska_bytes, qoff + 8U),
                    ReadF32(ska_bytes, qoff + 12U),
                };
                std::array<float, 4> unit_q{};
                if (!NormalizeQuaternionUnit(raw_q, unit_q))
                {
                    return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                        "ska frame bone quaternion is non-finite or unnormalized"));
                }
                frame.bone_rotations_xyzw.push_back(unit_q);
            }
            out.frames.push_back(std::move(frame));
        }

        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded, "ska decode allocation failed"));
    }
    catch (const std::length_error&)
    {
        return std::unexpected(MakeError(DecodeErrorCode::Overflow, "ska decode length overflow"));
    }
}
} // namespace omega::retail
