#pragma once

#include "omega/asset/decode.h"
#include "omega/asset/frontend_ir.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace omega::retail {
// Fixed decoder safety ceilings. Caller limits may tighten but cannot raise
// these bounds.
inline constexpr std::uint64_t kFrontendMaximumDecodedItems = 1ULL << 20U;
inline constexpr std::uint64_t kFrontendMaximumLogicalOutputBytes =
    64ULL * 1024ULL * 1024ULL;
inline constexpr std::uint32_t kFrontendMaximumStringBytes = 4096;
inline constexpr std::uint32_t kFrontendMaximumNestingDepth = 16;

struct DecodedGuiFrontend {
  asset::FrontendWidgetDocumentIR document;
  std::uint64_t decoded_items = 0;
  std::uint64_t logical_output_bytes = 0;
  std::uint64_t peak_scratch_bytes = 0;
  std::uint8_t trailing_zero_bytes = 0;
};

struct DecodedIeFrontend {
  asset::FrontendVisualDocumentIR document;
  std::uint64_t decoded_items = 0;
  std::uint64_t logical_output_bytes = 0;
  std::uint64_t peak_scratch_bytes = 0;
  std::uint8_t trailing_zero_bytes = 0;
};

// [any worker thread; reentrant] Converts the bounded retail GUI hierarchy used
// by the title, create-agent, and open-agent bundles into canonical owned
// widget data. The decoder supports only the four factory families and one
// decorator grammar proven for those bundles.
[[nodiscard]] asset::DecodeResult<asset::FrontendWidgetDocumentIR>
DecodeGuiFrontend(std::span<const std::byte> bytes,
                  asset::DecodeLimits limits = {},
                  bool allow_extended_ui_records = false);

[[nodiscard]] asset::DecodeResult<DecodedGuiFrontend>
DecodeGuiFrontendMeasured(std::span<const std::byte> bytes,
                          asset::DecodeLimits limits = {},
                          bool allow_extended_ui_records = false);

// [any worker thread; reentrant] Converts the paired retail IE hierarchy into
// canonical owned visual-resource data. Proven affine transforms, positions,
// UVs, quantized colors, indexed triangles, topology, and the proven ordered
// VERTEX/OPACITY/UVOFF_U/UVOFF_V animation-track families are retained.
[[nodiscard]] asset::DecodeResult<asset::FrontendVisualDocumentIR>
DecodeIeFrontend(std::span<const std::byte> bytes,
                 asset::DecodeLimits limits = {},
                 bool allow_extended_ui_records = false);

[[nodiscard]] asset::DecodeResult<DecodedIeFrontend>
DecodeIeFrontendMeasured(std::span<const std::byte> bytes,
                         asset::DecodeLimits limits = {},
                         bool allow_extended_ui_records = false);
} // namespace omega::retail
