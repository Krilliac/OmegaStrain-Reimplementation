#pragma once

#include "omega/asset/audio_ir.h"
#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/material_catalog_ir.h"
#include "omega/asset/model_ir.h"
#include "omega/asset/spatial_mesh_ir.h"
#include "omega/asset/texture_storage_ir.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace omega::asset
{
// SDK-7 Standard Interchange Exporters.
//
// Project-owned, deterministic, bounded exporters from canonical semantic IRs to standard
// interchange containers (glTF 2.0 binary .glb, RIFF/WAVE 16-bit mono PCM, and PNG RGBA8)
// plus self-verifying structural/round-trip validators. Pure C++23 standard library only
// (no external codecs, no OS/filesystem I/O, no retail compatibility claims).

// Fixed, unraiseable exporter safety ceilings. Caller ExportLimits may tighten these values
// but can never widen them.
inline constexpr std::uint64_t kInterchangeHardMaxOutputBytes = 128ULL * 1024ULL * 1024ULL;
inline constexpr std::uint32_t kInterchangeHardMaxVertices = 2'000'000U;
inline constexpr std::uint32_t kInterchangeHardMaxTriangles = 2'000'000U;
inline constexpr std::uint32_t kInterchangeHardMaxAudioSamples = 64'000'000U;
inline constexpr std::uint32_t kInterchangeHardMaxImageDimension = 8192U;

// Fixed, unraiseable GLB importer safety ceilings. Caller GlbImportLimits may
// tighten these values but can never widen them.
inline constexpr std::uint64_t kGlbImportHardMaxBytes = 32ULL * 1024ULL * 1024ULL;
inline constexpr std::uint32_t kGlbImportHardMaxVertices = 65'535U;
inline constexpr std::uint32_t kGlbImportHardMaxTriangles = 131'072U;
inline constexpr float kGlbImportHardMaxCoordinateAbs = 1.0e6F;
inline constexpr std::uint32_t kGlbImportHardMaxPrimitives = 256U;
inline constexpr std::uint32_t kGlbImportHardMaxTextureDimension = 4096U;
inline constexpr std::uint32_t kGlbSkinnedHardMaxJoints = 256U;
inline constexpr std::uint32_t kGlbSkinnedHardMaxAnimations = 32U;
inline constexpr std::uint32_t kGlbSkinnedHardMaxKeyframesPerTrack = 4096U;

struct GlbImportLimits final
{
    std::uint64_t maximum_glb_bytes = kGlbImportHardMaxBytes;
    std::uint32_t maximum_vertices = kGlbImportHardMaxVertices;
    std::uint32_t maximum_triangles = kGlbImportHardMaxTriangles;
    float maximum_coordinate_abs = kGlbImportHardMaxCoordinateAbs;
    std::uint32_t maximum_primitives = kGlbImportHardMaxPrimitives;
    std::uint32_t maximum_image_dimension = kGlbImportHardMaxTextureDimension;

    [[nodiscard]] bool operator==(const GlbImportLimits&) const = default;
};

struct ExportLimits final
{
    std::uint64_t maximum_output_bytes = kInterchangeHardMaxOutputBytes;
    std::uint32_t maximum_vertices = kInterchangeHardMaxVertices;
    std::uint32_t maximum_triangles = kInterchangeHardMaxTriangles;
    std::uint32_t maximum_audio_samples = kInterchangeHardMaxAudioSamples;
    std::uint32_t maximum_image_dimension = kInterchangeHardMaxImageDimension;

    [[nodiscard]] bool operator==(const ExportLimits&) const = default;
};

enum class InterchangeExportErrorCode : std::uint8_t
{
    EmptyInput = 0U,
    InvalidGeometry,
    InvalidAudio,
    InvalidImage,
    NonFiniteValue,
    LimitExceeded,
    Overflow,
    MalformedContainer,
    ChecksumMismatch,
    AllocationFailed,
};

struct InterchangeExportError final
{
    InterchangeExportErrorCode code = InterchangeExportErrorCode::InvalidGeometry;
    std::string message;

    [[nodiscard]] bool operator==(const InterchangeExportError&) const = default;
};

template <typename Value>
using InterchangeResult = std::expected<Value, InterchangeExportError>;

[[nodiscard]] std::string_view InterchangeExportErrorCodeName(
    InterchangeExportErrorCode code) noexcept;

// Validated structural summary of a self-contained glTF 2.0 .glb binary.
struct GlbContainerSummary final
{
    std::uint32_t version = 0U;
    std::uint32_t total_bytes = 0U;
    std::uint32_t json_chunk_bytes = 0U;
    std::uint32_t bin_chunk_bytes = 0U;

    [[nodiscard]] bool operator==(const GlbContainerSummary&) const = default;
};

// Validated structural summary of a PNG container.
struct PngContainerSummary final
{
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::uint8_t bit_depth = 0U;
    std::uint8_t color_type = 0U;
    std::uint64_t idat_payload_bytes = 0U;

    [[nodiscard]] bool operator==(const PngContainerSummary&) const = default;
};

// Input payload for exporting a triangle mesh with explicit per-vertex UVs and
// an optional embedded RGBA8 texture (PNG-encoded inside the GLB BIN chunk).
struct TexturedMeshExportInput final
{
    std::span<const Float3IR> positions;
    // Required: must match positions.size() (one finite (u, v) per vertex).
    std::span<const std::array<float, 2>> uvs;
    // Required: non-empty triangle list (multiple of 3), all < positions.size().
    std::span<const std::uint32_t> indices;
    // Optional embedded RGBA8 texture: either all three are empty/0 (UV-only
    // mesh) or texture_width > 0, texture_height > 0, and
    // rgba8_pixels.size() == texture_width * texture_height * 4.
    std::span<const std::uint8_t> rgba8_pixels;
    std::uint32_t texture_width = 0U;
    std::uint32_t texture_height = 0U;
};

// Validated structural summary of a self-contained textured glTF 2.0 .glb binary.
struct TexturedGlbContainerSummary final
{
    GlbContainerSummary container{};
    std::uint32_t vertex_count = 0U;
    std::uint32_t index_count = 0U;
    bool has_texcoord_0 = false;
    bool has_embedded_png = false;
    PngContainerSummary embedded_png{};

    [[nodiscard]] bool operator==(const TexturedGlbContainerSummary&) const = default;
};

// Fully owned result of importing a multi-mesh/multi-primitive glTF 2.0 .glb
// container with optional per-vertex TEXCOORD_0 UVs, clean-room deterministic
// material catalog, and decoded embedded stored-block RGBA8 PNG texture.
struct ImportedTexturedGlbModel final
{
    SpatialMeshIR spatial_mesh;
    std::vector<std::array<float, 2>> uvs;
    std::optional<MaterialCatalogIR> material_catalog;
    std::optional<TextureStorageIR> embedded_texture;
    std::uint32_t mesh_count = 0U;
    std::uint32_t primitive_count = 0U;
    bool has_texcoord_0 = false;
    bool has_embedded_texture = false;

    [[nodiscard]] bool operator==(const ImportedTexturedGlbModel&) const = default;
};

// Input payload for exporting a skinned skeletal ModelIR and optional keyframe
// animation clips into a self-contained glTF 2.0 binary (.glb).
struct SkinnedModelGlbInput final
{
    ModelIR model;
    std::vector<CookedAnimationClipIR> animations;

    [[nodiscard]] bool operator==(const SkinnedModelGlbInput&) const = default;
};

// Fully owned result of importing a skeletal/skinned glTF 2.0 binary (.glb),
// including RenderMeshIR geometry, optional SkeletonIR + per-vertex
// SkinInfluenceIR table, and bounded TRS CookedAnimationClipIR clips.
struct ImportedSkinnedGlbModel final
{
    ModelIR model;
    std::vector<CookedAnimationClipIR> animations;
    bool has_skin = false;

    [[nodiscard]] bool operator==(const ImportedSkinnedGlbModel&) const = default;
};

// [any thread; reentrant] Exports a canonical SpatialMeshIR into a self-contained glTF 2.0
// binary (.glb) with finite POSITION bounds and flat triangle indices. Zero external URIs.
// Rejects empty meshes, non-finite coordinates, out-of-range vertex indices, and budget
// overflows.
[[nodiscard]] InterchangeResult<std::vector<std::byte>> ExportSpatialMeshToGlb(
    const SpatialMeshIR& mesh, const ExportLimits& limits = {}) noexcept;

// [any thread; reentrant] Exports a canonical ModelIR's RenderMeshIR into a self-contained
// glTF 2.0 binary (.glb) with finite POSITION bounds and flat triangle indices. Zero external
// URIs. Rejects empty meshes, incomplete triangles (index count not divisible by 3), non-finite
// coordinates, out-of-range vertex indices, and budget overflows.
[[nodiscard]] InterchangeResult<std::vector<std::byte>> ExportModelToGlb(
    const ModelIR& model, const ExportLimits& limits = {}) noexcept;

// [any thread; reentrant] Exports a triangle mesh with finite POSITION (VEC3),
// finite TEXCOORD_0 (VEC2), and INDICES (SCALAR) into a self-contained glTF 2.0
// binary (.glb). When RGBA8 texture pixels are supplied, encodes them via
// ExportRgba8ToPng directly inside the BIN chunk and wires glTF 2.0 images,
// textures, samplers, and materials[0].pbrMetallicRoughness.baseColorTexture.
// Zero external URIs. Rejects empty geometry, mismatched UV counts, non-finite
// positions/UVs, out-of-range indices, partial texture specifications, and
// budget/size overflows.
[[nodiscard]] InterchangeResult<std::vector<std::byte>> ExportTexturedMeshToGlb(
    const TexturedMeshExportInput& input, const ExportLimits& limits = {}) noexcept;

// [any thread; reentrant] Validates glTF 2.0 .glb container framing: 12-byte header (magic
// 0x46546C67, version 2, exact total length), 4-byte-aligned JSON chunk (0x4E4F534A) containing
// asset.version "2.0" and no external URI reference, and optional 4-byte-aligned BIN chunk
// (0x004E4942) with exact length.
[[nodiscard]] InterchangeResult<GlbContainerSummary> ValidateGlbContainer(
    std::span<const std::byte> glb_bytes) noexcept;

// [any thread; reentrant] Validates a self-contained textured glTF 2.0 .glb container:
// verifies GLB header and 4-byte-aligned JSON/BIN framing, zero external URIs,
// valid POSITION (VEC3), TEXCOORD_0 (VEC2), and INDICES (SCALAR) accessors with
// finite float payloads and in-range triangle indices, and when an embedded
// image/png bufferView is declared, verifies the slice passes ValidatePngContainer.
[[nodiscard]] InterchangeResult<TexturedGlbContainerSummary> ValidateTexturedGlbContainer(
    std::span<const std::byte> glb_bytes, const ExportLimits& limits = {}) noexcept;

// [any thread; reentrant] Imports a self-contained glTF 2.0 binary (.glb) across
// all meshes and primitives (meshes[*].primitives[*], bounded by
// limits.maximum_primitives) into a single merged canonical SpatialMeshIR
// (vertices, re-indexed triangles, single-leaf AABB bounds, and leaf triangle
// references). Supports TRIANGLES mode (4), POSITION (VEC3 FLOAT), INDICES
// (SCALAR UNSIGNED_SHORT or UNSIGNED_INT, count divisible by 3, no byteStride),
// and optional TEXCOORD_0 (VEC2 FLOAT, validated for finiteness if present).
// Rejects external URIs, truncated or unaligned chunks, non-triangle primitive
// modes, byteStride on INDICES, non-finite or out-of-range coordinates,
// out-of-range vertex indices, and oversized combined counts prior to allocating
// merged mesh buffers.
[[nodiscard]] InterchangeResult<SpatialMeshIR> ImportSpatialMeshFromGlb(
    std::span<const std::byte> glb_bytes,
    const GlbImportLimits& limits = {}) noexcept;

// [any thread; reentrant] Imports a self-contained multi-mesh/multi-primitive
// glTF 2.0 binary (.glb) into an owned ImportedTexturedGlbModel: merged
// SpatialMeshIR, per-vertex TEXCOORD_0 UVs (when provided by every primitive),
// clean-room deterministic MaterialCatalogIR (when materials or images are
// declared, never host paths), and decoded embedded stored-block RGBA8 PNG
// TextureStorageIR (Packed32, 1 block, 1 plane). Rejects external URIs,
// out-of-bounds image bufferViews, corrupt PNG CRC-32/Adler-32/framing,
// non-triangle primitive modes, and oversized budgets prior to allocation.
[[nodiscard]] InterchangeResult<ImportedTexturedGlbModel> ImportTexturedModelFromGlb(
    std::span<const std::byte> glb_bytes,
    const GlbImportLimits& limits = {}) noexcept;

// [any thread; reentrant] Exports a canonical ModelIR (geometry, optional
// SkeletonIR hierarchy, optional per-vertex SkinInfluenceIR table) and optional
// CookedAnimationClipIR clips into a self-contained glTF 2.0 binary (.glb) with
// nodes, skins (joints + inverseBindMatrices), JOINTS_0/WEIGHTS_0 attributes,
// and TRS animations. Zero external URIs. Rejects invalid hierarchies, singular
// bind matrices, out-of-range joint indices, unnormalized quaternions, non-finite
// values, and budget overflows.
[[nodiscard]] InterchangeResult<std::vector<std::byte>> ExportSkinnedModelToGlb(
    const SkinnedModelGlbInput& input, const ExportLimits& limits = {}) noexcept;

// [any thread; reentrant] Imports a self-contained glTF 2.0 binary (.glb) with
// optional skin (nodes hierarchy + skins[0] + JOINTS_0/WEIGHTS_0 +
// inverseBindMatrices) and bounded TRS animations into an owned
// ImportedSkinnedGlbModel. Rejects cyclic node graphs, out-of-range joint
// indices, unnormalized quaternions, non-finite weights/matrices, external URIs,
// and budget overruns.
[[nodiscard]] InterchangeResult<ImportedSkinnedGlbModel> ImportSkinnedModelFromGlb(
    std::span<const std::byte> glb_bytes,
    const GlbImportLimits& limits = {}) noexcept;

// [any thread; reentrant] Exports canonical MonoPcm16IR audio into a valid little-endian
// RIFF/WAVE 16-bit mono PCM container. Rejects zero sample rate, empty sample buffer, and
// budget/32-bit RIFF size overflows.
[[nodiscard]] InterchangeResult<std::vector<std::byte>> ExportMonoPcm16ToWav(
    const MonoPcm16IR& audio, const ExportLimits& limits = {}) noexcept;

// [any thread; reentrant] Validates a RIFF/WAVE 16-bit mono PCM container and decodes its
// sample rate and exact 16-bit signed little-endian samples. Rejects malformed headers,
// non-PCM / non-mono / non-16-bit formats, truncated/trailing bytes, and budget overruns.
[[nodiscard]] InterchangeResult<MonoPcm16IR> ValidateAndReadWavMonoPcm16(
    std::span<const std::byte> wav_bytes, const ExportLimits& limits = {}) noexcept;

// [any thread; reentrant] Exports tightly packed RGBA8 pixels (width * height * 4 bytes) into a
// valid PNG container (8-byte signature, IHDR, zlib uncompressed stored-block IDAT with exact
// Adler-32 + per-chunk IEEE CRC32, IEND). Rejects zero dimensions, mismatched buffer size, and
// budget overflows.
[[nodiscard]] InterchangeResult<std::vector<std::byte>> ExportRgba8ToPng(
    std::uint32_t width, std::uint32_t height, std::span<const std::uint8_t> rgba,
    const ExportLimits& limits = {}) noexcept;

// [any thread; reentrant] Validates PNG framing, IHDR geometry, per-chunk IEEE CRC32, zlib
// header/Adler-32 integrity for stored blocks, and IEND termination.
[[nodiscard]] InterchangeResult<PngContainerSummary> ValidatePngContainer(
    std::span<const std::byte> png_bytes, const ExportLimits& limits = {}) noexcept;
} // namespace omega::asset
