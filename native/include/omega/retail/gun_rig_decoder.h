#pragma once

#include "omega/asset/decode.h"
#include "omega/asset/geometry_ir.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace omega::retail
{
// PROVISIONAL / STRUCTURAL CANDIDATE DECODER.
// Decodes retail .GUN fixed-stride rig/joint tables (N * 32-byte joint records + 16-byte trailer)
// into owned project IRs. Assigns no verified retail ballistics, weapon attachment, or gameplay
// semantics.

inline constexpr std::size_t kGunRigRecordBytes = 32U;
inline constexpr std::size_t kGunRigTrailerBytes = 16U;
inline constexpr std::uint32_t kGunRigMinimumJoints = 1U;
inline constexpr std::uint32_t kGunRigMaximumJoints = 64U;

struct GunRigJointIR
{
    std::array<float, 4> rotation_xyzw{};
    asset::Float3IR offset{};
    std::uint32_t parent_index = 0U;

    bool operator==(const GunRigJointIR&) const = default;
};

struct GunRigIR
{
    std::vector<GunRigJointIR> joints;
    std::uint32_t terminal_index = 0U;

    bool operator==(const GunRigIR&) const = default;
};

// [any worker thread; reentrant] Decodes a binary .GUN fixed-stride rig table:
// N * 32-byte joint records ([float32[4] unit quaternion, float32[3] offset, uint32 parent_index])
// followed by a 16-byte trailer ([float32[3] zero vector, uint32 terminal_index]). Rejects
// unaligned/truncated inputs, non-finite values, non-unit quaternions, out-of-range indices,
// non-zero trailer vectors, and caller DecodeLimits breaches.
[[nodiscard]] asset::DecodeResult<GunRigIR> DecodeGunRig(
    std::span<const std::byte> gun_bytes, asset::DecodeLimits limits = {});

// [any thread; reentrant] Computes the finite 3D bounding-box / offset extent across rig.joints.
// Returns 0.0F on an empty rig or if any joint offset coordinate is non-finite.
[[nodiscard]] float ComputeGunRigBarrelSpan(const GunRigIR& rig) noexcept;
} // namespace omega::retail
