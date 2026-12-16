#include "omega/runtime/animation_clip.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::runtime
{
namespace
{
constexpr float kSmallAngleCosThreshold = 0.9995F;

[[nodiscard]] AnimationClipError MakeError(
    const AnimationClipErrorCode code, const std::string_view message) noexcept
{
    try
    {
        return AnimationClipError{
            .code = code,
            .message = std::string(message),
        };
    }
    catch (...)
    {
        return AnimationClipError{
            .code = code,
            .message = {},
        };
    }
}

[[nodiscard]] bool IsFiniteVec3(const asset::Float3IR& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] bool IsFiniteQuat(const Quaternion& q) noexcept
{
    return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}

[[nodiscard]] bool IsUnitQuat(const Quaternion& q) noexcept
{
    if (!IsFiniteQuat(q))
        return false;
    const double norm_sq = static_cast<double>(q.x) * q.x + static_cast<double>(q.y) * q.y +
                           static_cast<double>(q.z) * q.z + static_cast<double>(q.w) * q.w;
    if (!std::isfinite(norm_sq))
        return false;
    const double norm = std::sqrt(norm_sq);
    return std::fabs(norm - 1.0) <= static_cast<double>(kMaxQuaternionNormDeviation);
}

[[nodiscard]] AnimationClipResult<void> ValidateTrs(const JointTrsTransform& trs) noexcept
{
    if (!IsFiniteVec3(trs.translation) || !IsFiniteVec3(trs.scale) || !IsFiniteQuat(trs.rotation))
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::NonFiniteValue,
            "joint TRS transform contains a non-finite value"));
    }
    if (!IsUnitQuat(trs.rotation))
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::NonUnitQuaternion,
            "joint rotation quaternion must be unit length"));
    }
    return {};
}

[[nodiscard]] asset::Float3IR LerpVec3(
    const asset::Float3IR& a, const asset::Float3IR& b, const float alpha) noexcept
{
    const float inv = 1.0F - alpha;
    return asset::Float3IR{
        .x = a.x * inv + b.x * alpha,
        .y = a.y * inv + b.y * alpha,
        .z = a.z * inv + b.z * alpha,
    };
}

[[nodiscard]] AnimationClipResult<JointTrsTransform> BlendTrs(
    const JointTrsTransform& a, const JointTrsTransform& b, const float alpha) noexcept
{
    if (const auto ok = ValidateTrs(a); !ok)
        return std::unexpected(ok.error());
    if (const auto ok = ValidateTrs(b); !ok)
        return std::unexpected(ok.error());

    const auto rot = SlerpQuaternion(a.rotation, b.rotation, alpha);
    if (!rot)
        return std::unexpected(rot.error());

    const asset::Float3IR translation = LerpVec3(a.translation, b.translation, alpha);
    const asset::Float3IR scale = LerpVec3(a.scale, b.scale, alpha);
    if (!IsFiniteVec3(translation) || !IsFiniteVec3(scale))
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::NonFiniteValue,
            "blended joint translation or scale overflowed"));
    }
    return JointTrsTransform{
        .translation = translation,
        .rotation = *rot,
        .scale = scale,
    };
}

[[nodiscard]] AnimationClipResult<JointTrsTransform> SampleTrack(
    const AnimationJointTrack& track, const float eval_time) noexcept
{
    const auto& keys = track.keyframes;
    if (keys.size() == 1U || eval_time <= keys.front().time_seconds)
        return keys.front().transform;
    if (eval_time >= keys.back().time_seconds)
        return keys.back().transform;

    // Binary search for first keyframe with time > eval_time.
    const auto upper = std::upper_bound(keys.begin(), keys.end(), eval_time,
        [](const float t, const AnimationKeyframe& key) { return t < key.time_seconds; });
    if (upper == keys.begin())
        return keys.front().transform;
    if (upper == keys.end())
        return keys.back().transform;

    const AnimationKeyframe& k0 = *(upper - 1);
    const AnimationKeyframe& k1 = *upper;
    const float span = k1.time_seconds - k0.time_seconds;
    if (!(span > 0.0F) || !std::isfinite(span))
        return k0.transform;
    const float alpha = std::clamp((eval_time - k0.time_seconds) / span, 0.0F, 1.0F);
    return BlendTrs(k0.transform, k1.transform, alpha);
}

[[nodiscard]] float ResolveEvalTime(
    const float time_seconds, const float duration_seconds, const bool looping) noexcept
{
    if (duration_seconds <= 0.0F)
        return 0.0F;
    if (!looping)
        return std::clamp(time_seconds, 0.0F, duration_seconds);
    const double t = static_cast<double>(time_seconds);
    const double d = static_cast<double>(duration_seconds);
    double wrapped = t - std::floor(t / d) * d;
    if (wrapped < 0.0 || wrapped >= d)
        wrapped = 0.0;
    float result = static_cast<float>(wrapped);
    if (!std::isfinite(result) || result < 0.0F || result >= duration_seconds)
        result = 0.0F;
    return result;
}
} // namespace

std::string_view AnimationClipErrorCodeName(const AnimationClipErrorCode code) noexcept
{
    switch (code)
    {
    case AnimationClipErrorCode::InvalidSkeleton:
        return "invalid-skeleton";
    case AnimationClipErrorCode::InvalidDuration:
        return "invalid-duration";
    case AnimationClipErrorCode::InvalidTrack:
        return "invalid-track";
    case AnimationClipErrorCode::DuplicateJointTrack:
        return "duplicate-joint-track";
    case AnimationClipErrorCode::EmptyKeyframes:
        return "empty-keyframes";
    case AnimationClipErrorCode::NonMonotonicTimestamp:
        return "non-monotonic-timestamp";
    case AnimationClipErrorCode::TimestampOutOfRange:
        return "timestamp-out-of-range";
    case AnimationClipErrorCode::NonFiniteValue:
        return "non-finite-value";
    case AnimationClipErrorCode::NonUnitQuaternion:
        return "non-unit-quaternion";
    case AnimationClipErrorCode::LimitExceeded:
        return "limit-exceeded";
    case AnimationClipErrorCode::InvalidTime:
        return "invalid-time";
    case AnimationClipErrorCode::InvalidBlendAlpha:
        return "invalid-blend-alpha";
    case AnimationClipErrorCode::PoseSizeMismatch:
        return "pose-size-mismatch";
    case AnimationClipErrorCode::AllocationFailed:
        return "allocation-failed";
    }
    return "unknown";
}

AnimationClipResult<void> ValidateAnimationClip(
    const AnimationClip& clip, const asset::SkeletonIR& skeleton) noexcept
{
    if (skeleton.joints.empty() || skeleton.joints.size() > asset::kMaximumSkeletonJoints)
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::InvalidSkeleton,
            "skeleton must have between 1 and kMaximumSkeletonJoints joints"));
    }
    if (!std::isfinite(clip.duration_seconds) || clip.duration_seconds < 0.0F ||
        clip.duration_seconds > kMaxAnimationDurationSeconds)
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::InvalidDuration,
            "animation clip duration must be finite and within bounds"));
    }
    if (clip.tracks.size() > kMaxAnimationTracks)
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::LimitExceeded,
            "animation clip track count exceeds hard ceiling"));
    }

    std::array<bool, asset::kMaximumSkeletonJoints> seen_joint{};
    for (const AnimationJointTrack& track : clip.tracks)
    {
        if (track.joint_index >= skeleton.joints.size())
        {
            return std::unexpected(MakeError(AnimationClipErrorCode::InvalidTrack,
                "animation track joint index is out of skeleton range"));
        }
        if (seen_joint[track.joint_index])
        {
            return std::unexpected(MakeError(AnimationClipErrorCode::DuplicateJointTrack,
                "animation clip contains duplicate joint track"));
        }
        seen_joint[track.joint_index] = true;

        if (track.keyframes.empty())
        {
            return std::unexpected(MakeError(AnimationClipErrorCode::EmptyKeyframes,
                "animation track must contain at least one keyframe"));
        }
        if (track.keyframes.size() > kMaxAnimationKeyframesPerTrack)
        {
            return std::unexpected(MakeError(AnimationClipErrorCode::LimitExceeded,
                "animation track keyframe count exceeds hard ceiling"));
        }

        float previous_time = -1.0F;
        for (std::size_t key_idx = 0U; key_idx < track.keyframes.size(); ++key_idx)
        {
            const AnimationKeyframe& key = track.keyframes[key_idx];
            if (!std::isfinite(key.time_seconds))
            {
                return std::unexpected(MakeError(AnimationClipErrorCode::NonFiniteValue,
                    "animation keyframe timestamp is not finite"));
            }
            if (key.time_seconds < 0.0F || key.time_seconds > clip.duration_seconds)
            {
                return std::unexpected(MakeError(AnimationClipErrorCode::TimestampOutOfRange,
                    "animation keyframe timestamp is outside [0, duration_seconds]"));
            }
            if (key_idx > 0U && !(key.time_seconds > previous_time))
            {
                return std::unexpected(MakeError(AnimationClipErrorCode::NonMonotonicTimestamp,
                    "animation keyframe timestamps must be strictly increasing"));
            }
            previous_time = key.time_seconds;

            if (const auto ok = ValidateTrs(key.transform); !ok)
                return std::unexpected(ok.error());
        }
    }
    return {};
}

AnimationClipResult<Quaternion> SlerpQuaternion(
    const Quaternion a, Quaternion b, const float alpha) noexcept
{
    if (!std::isfinite(alpha) || alpha < 0.0F || alpha > 1.0F)
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::InvalidBlendAlpha,
            "slerp alpha must be finite and in [0, 1]"));
    }
    if (!IsUnitQuat(a) || !IsUnitQuat(b))
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::NonUnitQuaternion,
            "slerp inputs must be finite unit quaternions"));
    }

    double dot = static_cast<double>(a.x) * b.x + static_cast<double>(a.y) * b.y +
                 static_cast<double>(a.z) * b.z + static_cast<double>(a.w) * b.w;
    if (dot < 0.0)
    {
        // Shortest-arc hemisphere flip.
        b = Quaternion{.x = -b.x, .y = -b.y, .z = -b.z, .w = -b.w};
        dot = -dot;
    }
    dot = std::clamp(dot, 0.0, 1.0);

    const double t = static_cast<double>(alpha);
    double w0 = 0.0;
    double w1 = 0.0;
    if (dot > static_cast<double>(kSmallAngleCosThreshold))
    {
        // Small-angle NLERP fallback avoids division by near-zero sin(theta).
        w0 = 1.0 - t;
        w1 = t;
    }
    else
    {
        const double theta = std::acos(dot);
        const double sin_theta = std::sin(theta);
        w0 = std::sin((1.0 - t) * theta) / sin_theta;
        w1 = std::sin(t * theta) / sin_theta;
    }

    double rx = w0 * a.x + w1 * b.x;
    double ry = w0 * a.y + w1 * b.y;
    double rz = w0 * a.z + w1 * b.z;
    double rw = w0 * a.w + w1 * b.w;
    const double len = std::sqrt(rx * rx + ry * ry + rz * rz + rw * rw);
    if (!(len > 0.0) || !std::isfinite(len))
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::NonFiniteValue,
            "slerp result normalization failed"));
    }
    rx /= len;
    ry /= len;
    rz /= len;
    rw /= len;
    return Quaternion{
        .x = static_cast<float>(rx),
        .y = static_cast<float>(ry),
        .z = static_cast<float>(rz),
        .w = static_cast<float>(rw),
    };
}

AnimationClipResult<asset::Matrix4x4IR> TrsToMatrix4x4(
    const JointTrsTransform& transform) noexcept
{
    if (const auto ok = ValidateTrs(transform); !ok)
        return std::unexpected(ok.error());

    const float x = transform.rotation.x;
    const float y = transform.rotation.y;
    const float z = transform.rotation.z;
    const float w = transform.rotation.w;

    const float xx = x * x;
    const float yy = y * y;
    const float zz = z * z;
    const float xy = x * y;
    const float xz = x * z;
    const float yz = y * z;
    const float wx = w * x;
    const float wy = w * y;
    const float wz = w * z;

    const float sx = transform.scale.x;
    const float sy = transform.scale.y;
    const float sz = transform.scale.z;

    const asset::Matrix4x4IR m{
        .row_major = {
            (1.0F - 2.0F * (yy + zz)) * sx, (2.0F * (xy - wz)) * sy, (2.0F * (xz + wy)) * sz,
            transform.translation.x,
            (2.0F * (xy + wz)) * sx, (1.0F - 2.0F * (xx + zz)) * sy, (2.0F * (yz - wx)) * sz,
            transform.translation.y,
            (2.0F * (xz - wy)) * sx, (2.0F * (yz + wx)) * sy, (1.0F - 2.0F * (xx + yy)) * sz,
            transform.translation.z,
            0.0F, 0.0F, 0.0F, 1.0F,
        },
    };
    for (const float v : m.row_major)
    {
        if (!std::isfinite(v))
        {
            return std::unexpected(MakeError(AnimationClipErrorCode::NonFiniteValue,
                "composed TRS matrix contains non-finite value"));
        }
    }
    return m;
}

AnimationClipResult<asset::PoseIR> ToPoseIR(const SkeletonTrsPose& pose) noexcept
{
    if (pose.joint_transforms.size() > asset::kMaximumSkeletonJoints)
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::LimitExceeded,
            "skeleton pose exceeds kMaximumSkeletonJoints"));
    }
    try
    {
        asset::PoseIR out;
        out.joint_local_transforms.reserve(pose.joint_transforms.size());
        for (const JointTrsTransform& trs : pose.joint_transforms)
        {
            const auto mat = TrsToMatrix4x4(trs);
            if (!mat)
                return std::unexpected(mat.error());
            out.joint_local_transforms.push_back(*mat);
        }
        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::AllocationFailed,
            "pose IR conversion allocation failed"));
    }
}

AnimationClipResult<SkeletonTrsPose> SampleAnimationClip(const AnimationClip& clip,
    const asset::SkeletonIR& skeleton, const float time_seconds, const bool looping) noexcept
{
    if (!std::isfinite(time_seconds))
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::InvalidTime,
            "animation sample time must be finite"));
    }
    if (const auto ok = ValidateAnimationClip(clip, skeleton); !ok)
        return std::unexpected(ok.error());

    const float eval_time = ResolveEvalTime(time_seconds, clip.duration_seconds, looping);
    try
    {
        SkeletonTrsPose out;
        out.joint_transforms.resize(skeleton.joints.size());
        for (const AnimationJointTrack& track : clip.tracks)
        {
            const auto sampled = SampleTrack(track, eval_time);
            if (!sampled)
                return std::unexpected(sampled.error());
            out.joint_transforms[track.joint_index] = *sampled;
        }
        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::AllocationFailed,
            "animation sampling allocation failed"));
    }
}

AnimationClipResult<asset::PoseIR> SampleAnimationClipPoseIR(const AnimationClip& clip,
    const asset::SkeletonIR& skeleton, const float time_seconds, const bool looping) noexcept
{
    if (!std::isfinite(time_seconds))
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::InvalidTime,
            "animation sample time must be finite"));
    }
    if (const auto ok = ValidateAnimationClip(clip, skeleton); !ok)
        return std::unexpected(ok.error());

    const float eval_time = ResolveEvalTime(time_seconds, clip.duration_seconds, looping);
    try
    {
        asset::PoseIR out;
        out.joint_local_transforms.reserve(skeleton.joints.size());
        for (const asset::JointIR& joint : skeleton.joints)
        {
            for (const float entry : joint.local_bind_transform.row_major)
            {
                if (!std::isfinite(entry))
                {
                    return std::unexpected(MakeError(
                        AnimationClipErrorCode::InvalidSkeleton,
                        "skeleton joint local_bind_transform contains non-finite value"));
                }
            }
            out.joint_local_transforms.push_back(joint.local_bind_transform);
        }

        for (const AnimationJointTrack& track : clip.tracks)
        {
            const auto sampled = SampleTrack(track, eval_time);
            if (!sampled)
                return std::unexpected(sampled.error());
            const auto mat = TrsToMatrix4x4(*sampled);
            if (!mat)
                return std::unexpected(mat.error());
            out.joint_local_transforms[track.joint_index] = *mat;
        }
        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::AllocationFailed,
            "animation pose IR sampling allocation failed"));
    }
}

AnimationClipResult<SkeletonTrsPose> BlendSkeletonPoses(
    const SkeletonTrsPose& pose_a, const SkeletonTrsPose& pose_b, const float alpha) noexcept
{
    if (!std::isfinite(alpha) || alpha < 0.0F || alpha > 1.0F)
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::InvalidBlendAlpha,
            "blend alpha must be finite and in [0, 1]"));
    }
    if (pose_a.joint_transforms.size() != pose_b.joint_transforms.size())
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::PoseSizeMismatch,
            "blended poses must have identical joint counts"));
    }
    if (pose_a.joint_transforms.size() > asset::kMaximumSkeletonJoints)
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::LimitExceeded,
            "pose joint count exceeds kMaximumSkeletonJoints"));
    }

    try
    {
        SkeletonTrsPose out;
        out.joint_transforms.reserve(pose_a.joint_transforms.size());
        for (std::size_t i = 0U; i < pose_a.joint_transforms.size(); ++i)
        {
            const auto blended = BlendTrs(
                pose_a.joint_transforms[i], pose_b.joint_transforms[i], alpha);
            if (!blended)
                return std::unexpected(blended.error());
            out.joint_transforms.push_back(*blended);
        }
        return out;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(MakeError(AnimationClipErrorCode::AllocationFailed,
            "pose blending allocation failed"));
    }
}
} // namespace omega::runtime
