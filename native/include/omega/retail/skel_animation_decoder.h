#pragma once

#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/decode.h"
#include "omega/asset/geometry_ir.h"
#include "omega/asset/model_ir.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace omega::retail
{
// PROVISIONAL / STRUCTURAL CANDIDATE DECODERS.
// Decodes retail .SKEL bone hierarchies, .BON bone scale tables, .SKL character/model part
// manifests, and .SKA keyframe quaternion animation streams into owned project IRs. No claim of
// verified retail playback parity is made.

inline constexpr std::uint32_t kBonExpectedBoneCount = 21U;
inline constexpr std::size_t kBonPayloadBytes = kBonExpectedBoneCount * 16U;

struct SkelSkeletonData
{
    asset::SkeletonIR skeleton;
    std::vector<std::uint8_t> mirror_bones;

    bool operator==(const SkelSkeletonData&) const = default;
};

struct BonScaleTable
{
    std::vector<std::array<float, 4>> bone_scales;

    bool operator==(const BonScaleTable&) const = default;
};

struct SklPartBinding
{
    std::string skm_name;
    std::string tdx_name;

    bool operator==(const SklPartBinding&) const = default;
};

struct SklManifestIR
{
    std::string bon_stem;
    std::string preset_token;
    std::string shadow_skm;
    std::string skel_filename;
    std::vector<SklPartBinding> parts;
    std::optional<std::string> trailing_token;

    bool operator==(const SklManifestIR&) const = default;
};

struct SkaFrameIR
{
    asset::Float3IR root_translation{};
    std::vector<std::array<float, 4>> bone_rotations_xyzw;

    bool operator==(const SkaFrameIR&) const = default;
};

struct SkaAnimationIR
{
    float frame_dt_seconds = 0.0F;
    std::uint32_t active_bone_bitmask = 0U;
    std::uint32_t bone_channel_count = 0U;
    std::vector<std::uint32_t> active_bone_indices;
    std::vector<SkaFrameIR> frames;

    // Converts this decoded animation into a canonical CookedAnimationClipIR suitable for
    // cooked containers and glTF 2.0 skinned animation export.
    [[nodiscard]] asset::CookedAnimationClipIR ToCookedAnimationClipIR(
        std::string_view clip_name,
        std::uint32_t skeleton_joint_count = kBonExpectedBoneCount,
        bool looping = false) const;

    bool operator==(const SkaAnimationIR&) const = default;
};

// [any worker thread; reentrant] Decodes a binary .SKEL skeleton hierarchy:
// [u32 bone_count (1..256), 12B zero] + bone_count * 32B ([i8 parent, u8 mirror, u8, u8, u32 0,
// 6*f32 bind offset]). Rejects cyclic or non-topological parent indices, non-finite offsets, and
// caller DecodeLimits breaches.
[[nodiscard]] asset::DecodeResult<SkelSkeletonData> DecodeSkelSkeleton(
    std::span<const std::byte> skel_bytes, asset::DecodeLimits limits = {});

// [any worker thread; reentrant] Decodes a binary .BON bone-proportion scale table (21 x float4 =
// 336 bytes, with optional all-zero sector padding). Rejects truncated, non-zero-padded, or
// non-finite payloads.
[[nodiscard]] asset::DecodeResult<BonScaleTable> DecodeBonScales(
    std::span<const std::byte> bon_bytes, asset::DecodeLimits limits = {});

// [any worker thread; reentrant] Decodes a .SKL text manifest via InspectSklContainer into its
// header tokens (.BON stem, preset, shadow .SKM, .SKEL filename) and paired (.SKM, .TDX) bindings.
[[nodiscard]] asset::DecodeResult<SklManifestIR> DecodeSklManifest(
    std::span<const std::byte> skl_bytes, asset::DecodeLimits limits = {});

// [any worker thread; reentrant] Decodes a binary .SKA animation container via InspectSkaContainer
// into bounded frames of finite root translation + unit-length bone quaternions.
[[nodiscard]] asset::DecodeResult<SkaAnimationIR> DecodeSkaAnimation(
    std::span<const std::byte> ska_bytes, asset::DecodeLimits limits = {});
} // namespace omega::retail
