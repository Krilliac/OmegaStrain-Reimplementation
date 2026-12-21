#include "sdl_gpu_host.h"

#include "sdl_gpu_exception_boundary.h"
#include "sdl_platform_service.h"

#include "omega/runtime/render_draw_list.h"
#include "omega/runtime/render_mesh_draw_list.h"
#include "omega/runtime/render_mesh_pool.h"
#include "omega/runtime/render_texture_pool.h"

#include <SDL3/SDL.h>

// These six generated headers are part of the exact SDL revision pinned by CMake. They contain
// the permissively licensed testgpu position/color shader in every shader representation requested
// when this host creates its device. The build consumes them directly; no external shader payload
// or runtime compiler is required.
#include <testgpu/cube.frag.dxil.h>
#include <testgpu/cube.frag.msl.h>
#include <testgpu/cube.frag.spv.h>
#include <testgpu/cube.vert.dxil.h>
#include <testgpu/cube.vert.msl.h>
#include <testgpu/cube.vert.spv.h>

// Project-authored textured mesh shaders (DXIL only for the Windows D3D12 SDL GPU
// backend). Authored HLSL under shaders/openomega/, compiled to DXIL by
// tools/compile_shaders.ps1, and committed under sdl_shaders/ so ordinary builds
// need no shader compiler. On backends without DXIL (MSL/SPIRV), the textured
// pipeline is not created and textured draws fall back to the flat fill pipeline.
#include "sdl_shaders/mesh_textured.frag.dxil.h"
#include "sdl_shaders/mesh_textured.vert.dxil.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace omega::app
{
namespace
{
[[nodiscard]] std::string SdlError(const std::string_view operation)
{
    const char* detail = SDL_GetError();
    return std::string(operation) + ": " +
           (detail != nullptr && detail[0] != '\0' ? detail : "unknown SDL error");
}

[[nodiscard]] std::string PoolError(
    const std::string_view operation, const runtime::RenderTextureError& error)
{
    return std::string(operation) + ": " +
           std::string(runtime::RenderTextureErrorCodeName(error.code));
}

[[nodiscard]] std::string PoolError(
    const std::string_view operation, const runtime::RenderMeshError& error)
{
    return std::string(operation) + ": " +
           std::string(runtime::RenderMeshErrorCodeName(error.code));
}

constexpr std::size_t kPostAcquireErrorCapacity = 512U;
constexpr std::uint32_t kMaximumFrameReadbackWidth = 640U;
constexpr std::uint32_t kMaximumFrameReadbackHeight = 448U;
constexpr std::size_t kMaximumFrameReadbackPixelCount =
    static_cast<std::size_t>(kMaximumFrameReadbackWidth) *
    kMaximumFrameReadbackHeight;
constexpr std::size_t kMaximumFrameReadbackByteCount =
    kMaximumFrameReadbackPixelCount *
    sizeof(runtime::RenderClearColorRgba8);
constexpr std::uint32_t kMinimumScaledFrameReadbackWidth = 64U;
constexpr std::uint32_t kMinimumScaledFrameReadbackHeight = 64U;
constexpr std::uint32_t kMaximumScaledFrameReadbackWidth = 2560U;
constexpr std::uint32_t kMaximumScaledFrameReadbackHeight = 1792U;
constexpr std::size_t kMaximumScaledFrameReadbackPixelCount =
    static_cast<std::size_t>(kMaximumScaledFrameReadbackWidth) *
    kMaximumScaledFrameReadbackHeight;
constexpr std::size_t kMaximumScaledFrameReadbackByteCount =
    kMaximumScaledFrameReadbackPixelCount * 4U;
static_assert(kMaximumScaledFrameReadbackByteCount <=
              std::numeric_limits<std::uint32_t>::max());

struct ScaledRenderExtent
{
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
};

// Computes a supersampled internal extent while ensuring neither axis is ever
// clamped below the destination extent (e.g. ultrawide >2560px with height <1792px).
[[nodiscard]] constexpr ScaledRenderExtent ComputeSupersampledExtent(
    const std::uint32_t width, const std::uint32_t height,
    const std::uint32_t scale_percent) noexcept
{
    const std::uint32_t clamped_scale = std::clamp(scale_percent, 100U, 200U);
    const std::uint64_t raw_w =
        (static_cast<std::uint64_t>(width) * clamped_scale) / 100U;
    const std::uint64_t raw_h =
        (static_cast<std::uint64_t>(height) * clamped_scale) / 100U;
    const std::uint32_t capped_w = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(raw_w, kMaximumScaledFrameReadbackWidth));
    const std::uint32_t capped_h = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(raw_h, kMaximumScaledFrameReadbackHeight));
    return ScaledRenderExtent{
        .width = width <= kMaximumScaledFrameReadbackWidth ? std::max(width, capped_w) : width,
        .height = height <= kMaximumScaledFrameReadbackHeight ? std::max(height, capped_h) : height,
    };
}

static_assert(ComputeSupersampledExtent(640U, 448U, 200U).width == 1280U &&
              ComputeSupersampledExtent(640U, 448U, 200U).height == 896U);
static_assert(ComputeSupersampledExtent(1280U, 896U, 200U).width == 2560U &&
              ComputeSupersampledExtent(1280U, 896U, 200U).height == 1792U);
static_assert(ComputeSupersampledExtent(3440U, 1440U, 200U).width == 3440U &&
              ComputeSupersampledExtent(3440U, 1440U, 200U).height == 1792U);
static_assert(ComputeSupersampledExtent(3840U, 2160U, 200U).width == 3840U &&
              ComputeSupersampledExtent(3840U, 2160U, 200U).height == 2160U);

[[nodiscard]] constexpr float RenderColorChannelToFloat(
    const std::uint8_t channel) noexcept
{
    return static_cast<float>(channel) /
           static_cast<float>(std::numeric_limits<std::uint8_t>::max());
}

static_assert(RenderColorChannelToFloat(0U) == 0.0F);
static_assert(RenderColorChannelToFloat(
                  std::numeric_limits<std::uint8_t>::max()) == 1.0F);

[[nodiscard]] constexpr SDL_FColor ToSdlClearColor(
    const runtime::RenderClearColorRgba8 color) noexcept
{
    return SDL_FColor{
        .r = RenderColorChannelToFloat(color.red),
        .g = RenderColorChannelToFloat(color.green),
        .b = RenderColorChannelToFloat(color.blue),
        .a = RenderColorChannelToFloat(color.alpha),
    };
}

constexpr SDL_FColor kClearColorConversionProbe = ToSdlClearColor(
    runtime::RenderClearColorRgba8{.red = 0U, .green = 255U, .blue = 64U, .alpha = 128U});
static_assert(kClearColorConversionProbe.r == 0.0F &&
              kClearColorConversionProbe.g == 1.0F &&
              kClearColorConversionProbe.b == RenderColorChannelToFloat(64U) &&
              kClearColorConversionProbe.a == RenderColorChannelToFloat(128U));

[[nodiscard]] bool RecordClearPass(SDL_GPUCommandBuffer* commands,
    SDL_GPUTexture* texture, const SDL_FColor clear_color) noexcept
{
    SDL_GPUColorTargetInfo target{};
    target.texture = texture;
    target.clear_color = clear_color;
    target.load_op = SDL_GPU_LOADOP_CLEAR;
    target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(commands, &target, 1U, nullptr);
    if (pass == nullptr)
        return false;
    SDL_EndGPURenderPass(pass);
    return true;
}

void AppendBounded(std::string& destination, const std::string_view text) noexcept
{
    const std::size_t remaining = destination.capacity() - destination.size();
    destination.append(text.data(), std::min(remaining, text.size()));
}

void SetSdlErrorBounded(
    std::string& destination, const std::string_view operation) noexcept
{
    destination.clear();
    AppendBounded(destination, operation);
    AppendBounded(destination, ": ");
    const char* detail = SDL_GetError();
    AppendBounded(destination,
        detail != nullptr && detail[0] != '\0' ? std::string_view(detail)
                                                : std::string_view("unknown SDL error"));
}

void AppendSdlErrorBounded(
    std::string& destination, const std::string_view operation) noexcept
{
    AppendBounded(destination, "; ");
    AppendBounded(destination, operation);
    AppendBounded(destination, ": ");
    const char* detail = SDL_GetError();
    AppendBounded(destination,
        detail != nullptr && detail[0] != '\0' ? std::string_view(detail)
                                                : std::string_view("unknown SDL error"));
}

class ReservationRollbackGuard final
{
public:
    ReservationRollbackGuard(runtime::RenderTexturePool& pool,
        const runtime::RenderTextureReservation& reservation) noexcept
        : pool_(&pool), reservation_(&reservation)
    {
    }

    ~ReservationRollbackGuard()
    {
        if (pool_ != nullptr)
            static_cast<void>(pool_->Rollback(*reservation_));
    }

    ReservationRollbackGuard(const ReservationRollbackGuard&) = delete;
    ReservationRollbackGuard& operator=(const ReservationRollbackGuard&) = delete;

    void Dismiss() noexcept
    {
        pool_ = nullptr;
        reservation_ = nullptr;
    }

private:
    runtime::RenderTexturePool* pool_ = nullptr;
    const runtime::RenderTextureReservation* reservation_ = nullptr;
};

class TextureGuard final
{
public:
    TextureGuard(SDL_GPUDevice* device, SDL_GPUTexture* texture) noexcept
        : device_(device), texture_(texture)
    {
    }

    ~TextureGuard()
    {
        if (texture_ != nullptr)
            SDL_ReleaseGPUTexture(device_, texture_);
    }

    TextureGuard(const TextureGuard&) = delete;
    TextureGuard& operator=(const TextureGuard&) = delete;

    void Dismiss() noexcept { texture_ = nullptr; }

private:
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUTexture* texture_ = nullptr;
};

class BufferGuard final
{
public:
    BufferGuard(SDL_GPUDevice* device, SDL_GPUBuffer* buffer) noexcept
        : device_(device), buffer_(buffer)
    {
    }

    ~BufferGuard()
    {
        if (buffer_ != nullptr)
            SDL_ReleaseGPUBuffer(device_, buffer_);
    }

    BufferGuard(const BufferGuard&) = delete;
    BufferGuard& operator=(const BufferGuard&) = delete;

    void Dismiss() noexcept { buffer_ = nullptr; }

private:
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUBuffer* buffer_ = nullptr;
};

class ShaderGuard final
{
public:
    ShaderGuard(SDL_GPUDevice* device, SDL_GPUShader* shader) noexcept
        : device_(device), shader_(shader)
    {
    }

    ~ShaderGuard()
    {
        if (shader_ != nullptr)
            SDL_ReleaseGPUShader(device_, shader_);
    }

    ShaderGuard(const ShaderGuard&) = delete;
    ShaderGuard& operator=(const ShaderGuard&) = delete;

private:
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUShader* shader_ = nullptr;
};

class PipelineGuard final
{
public:
    PipelineGuard(SDL_GPUDevice* device, SDL_GPUGraphicsPipeline* pipeline) noexcept
        : device_(device), pipeline_(pipeline)
    {
    }

    ~PipelineGuard()
    {
        if (pipeline_ != nullptr)
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline_);
    }

    PipelineGuard(const PipelineGuard&) = delete;
    PipelineGuard& operator=(const PipelineGuard&) = delete;

    void Dismiss() noexcept { pipeline_ = nullptr; }

private:
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_ = nullptr;
};

class TransferBufferGuard final
{
public:
    TransferBufferGuard(SDL_GPUDevice* device, SDL_GPUTransferBuffer* transfer) noexcept
        : device_(device), transfer_(transfer)
    {
    }

    ~TransferBufferGuard()
    {
        if (transfer_ != nullptr)
            SDL_ReleaseGPUTransferBuffer(device_, transfer_);
    }

    TransferBufferGuard(const TransferBufferGuard&) = delete;
    TransferBufferGuard& operator=(const TransferBufferGuard&) = delete;

    void Reset(SDL_GPUTransferBuffer* transfer) noexcept
    {
        if (transfer_ != nullptr)
            SDL_ReleaseGPUTransferBuffer(device_, transfer_);
        transfer_ = transfer;
    }

    void Dismiss() noexcept { transfer_ = nullptr; }

private:
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUTransferBuffer* transfer_ = nullptr;
};

class MeshReservationRollbackGuard final
{
public:
    MeshReservationRollbackGuard(runtime::RenderMeshPool& pool,
        const runtime::RenderMeshReservation& reservation) noexcept
        : pool_(&pool), reservation_(&reservation)
    {
    }

    ~MeshReservationRollbackGuard()
    {
        if (pool_ != nullptr)
            static_cast<void>(pool_->Rollback(*reservation_));
    }

    MeshReservationRollbackGuard(const MeshReservationRollbackGuard&) = delete;
    MeshReservationRollbackGuard& operator=(const MeshReservationRollbackGuard&) = delete;

    void Dismiss() noexcept
    {
        pool_ = nullptr;
        reservation_ = nullptr;
    }

private:
    runtime::RenderMeshPool* pool_ = nullptr;
    const runtime::RenderMeshReservation* reservation_ = nullptr;
};

class FenceGuard final
{
public:
    FenceGuard(SDL_GPUDevice* device, SDL_GPUFence* fence) noexcept
        : device_(device), fence_(fence)
    {
    }

    ~FenceGuard()
    {
        if (fence_ != nullptr)
            SDL_ReleaseGPUFence(device_, fence_);
    }

    FenceGuard(const FenceGuard&) = delete;
    FenceGuard& operator=(const FenceGuard&) = delete;

private:
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUFence* fence_ = nullptr;
};

class TransferBufferMapGuard final
{
public:
    TransferBufferMapGuard(SDL_GPUDevice* device,
        SDL_GPUTransferBuffer* transfer, void* mapped) noexcept
        : device_(device), transfer_(transfer), mapped_(mapped)
    {
    }

    ~TransferBufferMapGuard()
    {
        if (mapped_ != nullptr)
            SDL_UnmapGPUTransferBuffer(device_, transfer_);
    }

    TransferBufferMapGuard(const TransferBufferMapGuard&) = delete;
    TransferBufferMapGuard& operator=(const TransferBufferMapGuard&) = delete;

private:
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUTransferBuffer* transfer_ = nullptr;
    void* mapped_ = nullptr;
};

enum class CommandBufferUnwindAction
{
    Cancel,
    Submit,
};

class CommandBufferGuard final
{
public:
    explicit CommandBufferGuard(SDL_GPUCommandBuffer* commands) noexcept
        : commands_(commands)
    {
    }

    ~CommandBufferGuard()
    {
        if (commands_ == nullptr)
            return;
        if (unwind_action_ == CommandBufferUnwindAction::Submit)
            static_cast<void>(SDL_SubmitGPUCommandBuffer(commands_));
        else
            static_cast<void>(SDL_CancelGPUCommandBuffer(commands_));
    }

    CommandBufferGuard(const CommandBufferGuard&) = delete;
    CommandBufferGuard& operator=(const CommandBufferGuard&) = delete;

    void SubmitOnUnwind() noexcept
    {
        unwind_action_ = CommandBufferUnwindAction::Submit;
    }

    [[nodiscard]] bool Cancel() noexcept
    {
        SDL_GPUCommandBuffer* commands = std::exchange(commands_, nullptr);
        return commands != nullptr && SDL_CancelGPUCommandBuffer(commands);
    }

    [[nodiscard]] bool Submit() noexcept
    {
        SDL_GPUCommandBuffer* commands = std::exchange(commands_, nullptr);
        return commands != nullptr && SDL_SubmitGPUCommandBuffer(commands);
    }

    // SDL consumes the command buffer even when fence acquisition fails. Taking it first prevents
    // the guard from attempting either cancellation or a second submission during unwinding.
    [[nodiscard]] SDL_GPUCommandBuffer* Take() noexcept
    {
        return std::exchange(commands_, nullptr);
    }

private:
    SDL_GPUCommandBuffer* commands_ = nullptr;
    CommandBufferUnwindAction unwind_action_ = CommandBufferUnwindAction::Cancel;
};

void SaturatingIncrement(std::uint64_t& value) noexcept
{
    if (value != std::numeric_limits<std::uint64_t>::max())
        ++value;
}

void SaturatingAdd(std::uint64_t& value, const std::uint64_t added) noexcept
{
    const std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();
    value = added > maximum - value ? maximum : value + added;
}

[[nodiscard]] constexpr bool IsDefaultHandle(
    const runtime::RenderTextureHandle& handle) noexcept
{
    return handle == runtime::RenderTextureHandle{};
}

[[nodiscard]] constexpr bool IsDefaultHandle(
    const runtime::RenderMeshHandle& handle) noexcept
{
    return handle == runtime::RenderMeshHandle{};
}

[[nodiscard]] bool TryMapTextureFilter(
    const runtime::RenderTextureFilterMode filter_mode,
    SDL_GPUFilter& mapped_filter) noexcept
{
    switch (filter_mode)
    {
    case runtime::RenderTextureFilterMode::Nearest:
        mapped_filter = SDL_GPU_FILTER_NEAREST;
        return true;
    case runtime::RenderTextureFilterMode::Linear:
        mapped_filter = SDL_GPU_FILTER_LINEAR;
        return true;
    default:
        return false;
    }
}

struct MeshBackendSlot
{
    SDL_GPUBuffer* positions = nullptr;
    SDL_GPUBuffer* triangle_indices = nullptr;
    // Per-vertex texture coordinates. Always created (one float2 per position), zero-filled when
    // the upload carried no UVs.
    SDL_GPUBuffer* uvs = nullptr;
    // Per-vertex RGB lighting/tint color (slot 3 on the textured pipeline). Always created (one
    // Float3IR per position), filled with uniform white {1, 1, 1} when the upload carried no
    // vertex_colors so textured draws always bind a valid slot-3 buffer safely.
    SDL_GPUBuffer* vertex_colors = nullptr;
    // Per-vertex smooth shading normals (slot 4 on the textured pipeline). Always created (one
    // Float3IR per position), zero-filled {0, 0, 0} when the upload carried no normals so the
    // textured pixel shader falls back bit-identically to derivative face normals.
    SDL_GPUBuffer* normals = nullptr;
    std::uint32_t position_count = 0U;
    std::uint32_t triangle_index_count = 0U;
    // Uploaded UV count: zero when the mesh carried none (backed by the zero-filled buffer above).
    std::uint32_t uv_count = 0U;
    TexturedMeshLighting lighting = TexturedMeshLighting::Directional;
};

struct MeshUvF
{
    float u = 0.0F;
    float v = 0.0F;
};

struct MeshColorRgbF
{
    float red = 0.0F;
    float green = 0.0F;
    float blue = 0.0F;
};

struct ResolvedAlbedo
{
    SDL_GPUTexture* texture = nullptr;
    bool has_mips = false;
};

struct ResolvedMeshDraw
{
    SDL_GPUBuffer* positions = nullptr;
    SDL_GPUBuffer* triangle_indices = nullptr;
    SDL_GPUBuffer* uvs = nullptr;
    SDL_GPUBuffer* vertex_colors = nullptr;
    SDL_GPUBuffer* normals = nullptr;
    std::uint32_t triangle_index_count = 0U;
    ResolvedAlbedo albedo{};
    TexturedMeshLighting lighting = TexturedMeshLighting::Directional;
};

struct ResolvedVertexUpdate
{
    SDL_GPUBuffer* positions_buffer = nullptr;
    SDL_GPUBuffer* uvs_buffer = nullptr;
    SDL_GPUBuffer* normals_buffer = nullptr;
    SDL_GPUBuffer* vertex_colors_buffer = nullptr;
    std::uint32_t positions_offset = 0U;
    std::uint32_t uvs_offset = 0U;
    std::uint32_t normals_offset = 0U;
    std::uint32_t vertex_colors_offset = 0U;
    std::uint32_t stream_bytes = 0U;
    std::uint32_t uv_stream_bytes = 0U;
    bool has_uvs = false;
    bool has_normals = false;
    bool has_vertex_colors = false;
};

[[nodiscard]] bool AllFloat3Finite(const std::span<const asset::Float3IR> values) noexcept
{
    for (const asset::Float3IR& value : values)
    {
        if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z))
            return false;
    }
    return true;
}

[[nodiscard]] bool AllUvFinite(const std::span<const std::array<float, 2U>> values) noexcept
{
    for (const auto& uv : values)
    {
        if (!std::isfinite(uv[0U]) || !std::isfinite(uv[1U]))
            return false;
    }
    return true;
}

static_assert(sizeof(asset::Float3IR) == sizeof(float) * 3U);
static_assert(sizeof(MeshColorRgbF) == sizeof(float) * 3U);
static_assert(sizeof(MeshUvF) == sizeof(float) * 2U);
static_assert(sizeof(MeshUvF) == sizeof(std::array<float, 2U>));

[[nodiscard]] constexpr MeshColorRgbF ToMeshColor(
    const runtime::RenderMeshColorRgba8 color) noexcept
{
    // The pinned diagnostic shader is explicitly opaque. Alpha remains renderer-neutral command
    // data until a later material/blend contract assigns it observable backend semantics.
    return MeshColorRgbF{
        .red = RenderColorChannelToFloat(color.red),
        .green = RenderColorChannelToFloat(color.green),
        .blue = RenderColorChannelToFloat(color.blue),
    };
}

[[nodiscard]] constexpr std::array<float, 16U> ToShaderMatrix(
    const asset::Matrix4x4IR& matrix) noexcept
{
    std::array<float, 16U> column_major{};
    for (std::size_t row = 0U; row < 4U; ++row)
    {
        for (std::size_t column = 0U; column < 4U; ++column)
            column_major[column * 4U + row] = matrix.row_major[row * 4U + column];
    }
    return column_major;
}

constexpr asset::Matrix4x4IR kShaderMatrixConversionInput{
    .row_major = {
        0.0F, 1.0F, 2.0F, 3.0F,
        4.0F, 5.0F, 6.0F, 7.0F,
        8.0F, 9.0F, 10.0F, 11.0F,
        12.0F, 13.0F, 14.0F, 15.0F,
    },
};
static_assert(ToShaderMatrix(kShaderMatrixConversionInput) ==
              std::array<float, 16U>{
                  0.0F, 4.0F, 8.0F, 12.0F,
                  1.0F, 5.0F, 9.0F, 13.0F,
                  2.0F, 6.0F, 10.0F, 14.0F,
                  3.0F, 7.0F, 11.0F, 15.0F,
              });

[[nodiscard]] std::expected<SDL_GPUShader*, std::string> CreateMeshShader(
    SDL_GPUDevice* device, const bool vertex)
{
    const SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(device);
    SDL_GPUShaderCreateInfo create_info{};
    if ((supported & SDL_GPU_SHADERFORMAT_DXIL) != 0U)
    {
        create_info.format = SDL_GPU_SHADERFORMAT_DXIL;
        create_info.code = vertex ? cube_vert_dxil : cube_frag_dxil;
        create_info.code_size = vertex ? cube_vert_dxil_len : cube_frag_dxil_len;
        create_info.entrypoint = "main";
    }
    else if ((supported & SDL_GPU_SHADERFORMAT_MSL) != 0U)
    {
        create_info.format = SDL_GPU_SHADERFORMAT_MSL;
        create_info.code = vertex ? cube_vert_msl : cube_frag_msl;
        create_info.code_size = vertex ? cube_vert_msl_len : cube_frag_msl_len;
        create_info.entrypoint = "main0";
    }
    else if ((supported & SDL_GPU_SHADERFORMAT_SPIRV) != 0U)
    {
        create_info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        create_info.code = vertex ? cube_vert_spv : cube_frag_spv;
        create_info.code_size = vertex ? cube_vert_spv_len : cube_frag_spv_len;
        create_info.entrypoint = "main";
    }
    else
    {
        return std::unexpected("render mesh shader format is unsupported");
    }
    create_info.stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
    create_info.num_uniform_buffers = vertex ? 1U : 0U;

    SDL_GPUShader* shader = SDL_CreateGPUShader(device, &create_info);
    if (shader == nullptr)
        return std::unexpected(SdlError(vertex ? "render mesh vertex shader create"
                                                : "render mesh fragment shader create"));
    return shader;
}

// Loads the project-authored textured mesh shader (DXIL only). Returns nullptr
// fail-soft on any backend without DXIL or on create failure so callers keep
// the flat solid-color fill pipeline.
[[nodiscard]] SDL_GPUShader* CreateTexturedMeshShader(
    SDL_GPUDevice* device, const bool vertex) noexcept
{
    const SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(device);
    if ((supported & SDL_GPU_SHADERFORMAT_DXIL) == 0U)
        return nullptr;
    SDL_GPUShaderCreateInfo create_info{};
    create_info.format = SDL_GPU_SHADERFORMAT_DXIL;
    create_info.code = vertex ? mesh_textured_vert_dxil : mesh_textured_frag_dxil;
    create_info.code_size =
        vertex ? mesh_textured_vert_dxil_len : mesh_textured_frag_dxil_len;
    create_info.entrypoint = "main";
    create_info.stage =
        vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
    create_info.num_uniform_buffers = 1U;
    create_info.num_samplers = vertex ? 0U : 1U;
    return SDL_CreateGPUShader(device, &create_info);
}

// Picks the depth-stencil format for the 3D mesh pass once at device setup so
// pipeline creation and depth-texture creation never disagree. Returns
// SDL_GPU_TEXTUREFORMAT_INVALID fail-soft when unsupported so the pass runs
// depth-less without failing startup.
[[nodiscard]] SDL_GPUTextureFormat ResolveMeshDepthFormat(SDL_GPUDevice* device) noexcept
{
    constexpr std::array candidates{
        SDL_GPU_TEXTUREFORMAT_D32_FLOAT,
        SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT,
        SDL_GPU_TEXTUREFORMAT_D16_UNORM,
    };
    for (const SDL_GPUTextureFormat candidate : candidates)
    {
        if (SDL_GPUTextureSupportsFormat(device, candidate, SDL_GPU_TEXTURETYPE_2D,
                SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET))
        {
            return candidate;
        }
    }
    return SDL_GPU_TEXTUREFORMAT_INVALID;
}

// Stencil load/store ops must only be populated for stencil-bearing formats:
// D3D12 translates a CLEAR stencil load op into D3D12_CLEAR_FLAG_STENCIL, which
// is invalid against a depth-only view.
[[nodiscard]] constexpr bool MeshDepthFormatHasStencil(
    const SDL_GPUTextureFormat format) noexcept
{
    return format == SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;
}

[[nodiscard]] SDL_GPUGraphicsPipeline* CreateMeshPipeline(SDL_GPUDevice* device,
    SDL_GPUShader* vertex_shader, SDL_GPUShader* fragment_shader,
    const SDL_GPUTextureFormat target_format, const SDL_GPUTextureFormat depth_format,
    const SDL_GPUFillMode fill_mode, const bool include_vertex_color_slot,
    const runtime::RenderMeshBlendMode blend_mode =
        runtime::RenderMeshBlendMode::OpaqueCutout) noexcept
{
    // Flat fill and wireframe pipelines declare 3 vertex input slots (0 = position, 1 = per-draw
    // color, 2 = per-vertex UV) matching SDL's pinned testgpu shader. The project-authored textured
    // pipeline declares slot 3 (per-vertex RGB tint/lighting color) and slot 4 (optional per-vertex
    // smooth shading normal) as well.
    constexpr std::array vertex_buffers{
        SDL_GPUVertexBufferDescription{
            .slot = 0U,
            .pitch = static_cast<std::uint32_t>(sizeof(asset::Float3IR)),
            .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
            .instance_step_rate = 0U,
        },
        SDL_GPUVertexBufferDescription{
            .slot = 1U,
            .pitch = static_cast<std::uint32_t>(sizeof(MeshColorRgbF)),
            .input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE,
            .instance_step_rate = 0U,
        },
        SDL_GPUVertexBufferDescription{
            .slot = 2U,
            .pitch = static_cast<std::uint32_t>(sizeof(MeshUvF)),
            .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
            .instance_step_rate = 0U,
        },
        SDL_GPUVertexBufferDescription{
            .slot = 3U,
            .pitch = static_cast<std::uint32_t>(sizeof(asset::Float3IR)),
            .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
            .instance_step_rate = 0U,
        },
        SDL_GPUVertexBufferDescription{
            .slot = 4U,
            .pitch = static_cast<std::uint32_t>(sizeof(asset::Float3IR)),
            .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
            .instance_step_rate = 0U,
        },
    };
    constexpr std::array vertex_attributes{
        SDL_GPUVertexAttribute{
            .location = 0U,
            .buffer_slot = 0U,
            .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
            .offset = 0U,
        },
        SDL_GPUVertexAttribute{
            .location = 1U,
            .buffer_slot = 1U,
            .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
            .offset = 0U,
        },
        SDL_GPUVertexAttribute{
            .location = 2U,
            .buffer_slot = 2U,
            .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
            .offset = 0U,
        },
        SDL_GPUVertexAttribute{
            .location = 3U,
            .buffer_slot = 3U,
            .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
            .offset = 0U,
        },
        SDL_GPUVertexAttribute{
            .location = 4U,
            .buffer_slot = 4U,
            .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
            .offset = 0U,
        },
    };
    const std::uint32_t vertex_slot_count = include_vertex_color_slot ? 5U : 3U;
    SDL_GPUColorTargetBlendState blend_state{};
    blend_state.color_write_mask = static_cast<SDL_GPUColorComponentFlags>(
        SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G |
        SDL_GPU_COLORCOMPONENT_B | SDL_GPU_COLORCOMPONENT_A);
    if (blend_mode == runtime::RenderMeshBlendMode::AlphaBlend)
    {
        blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        blend_state.enable_blend = true;
    }
    else if (blend_mode == runtime::RenderMeshBlendMode::Additive)
    {
        blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        blend_state.enable_blend = true;
    }
    else if (blend_mode == runtime::RenderMeshBlendMode::Subtractive)
    {
        blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend_state.color_blend_op = SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
        blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        blend_state.enable_blend = true;
    }
    const SDL_GPUColorTargetDescription color_target{
        .format = target_format,
        .blend_state = blend_state,
    };
    const bool has_depth_target = depth_format != SDL_GPU_TEXTUREFORMAT_INVALID;
    const bool write_depth =
        has_depth_target && blend_mode == runtime::RenderMeshBlendMode::OpaqueCutout;
    const SDL_GPUGraphicsPipelineCreateInfo create_info{
        .vertex_shader = vertex_shader,
        .fragment_shader = fragment_shader,
        .vertex_input_state = {
            .vertex_buffer_descriptions = vertex_buffers.data(),
            .num_vertex_buffers = vertex_slot_count,
            .vertex_attributes = vertex_attributes.data(),
            .num_vertex_attributes = vertex_slot_count,
        },
        .primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
        .rasterizer_state = {
            .fill_mode = fill_mode,
            // Hardware PS2 GS evidence: PS2 GS has no hardware backface culling and
            // measured gameplay VUM geometry emits 35,281 CW vs 36,172 CCW parity-corrected
            // sub-strip triangles. Keep cull_mode NONE and resolve occlusion via depth test.
            .cull_mode = SDL_GPU_CULLMODE_NONE,
            .front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE,
            .enable_depth_clip = true,
        },
        .multisample_state = {
            .sample_count = SDL_GPU_SAMPLECOUNT_1,
        },
        .depth_stencil_state = {
            .compare_op = SDL_GPU_COMPAREOP_LESS,
            .enable_depth_test = has_depth_target,
            .enable_depth_write = write_depth,
        },
        .target_info = {
            .color_target_descriptions = &color_target,
            .num_color_targets = 1U,
            .depth_stencil_format = depth_format,
            .has_depth_stencil_target = has_depth_target,
        },
        .props = 0,
    };
    return SDL_CreateGPUGraphicsPipeline(device, &create_info);
}

[[nodiscard]] bool RecordMeshColorUpload(SDL_GPUCommandBuffer* commands,
    SDL_GPUTransferBuffer* transfer, SDL_GPUBuffer* destination,
    const std::uint32_t byte_count) noexcept
{
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
    if (copy == nullptr)
        return false;
    const SDL_GPUTransferBufferLocation source{
        .transfer_buffer = transfer,
        .offset = 0U,
    };
    const SDL_GPUBufferRegion target{
        .buffer = destination,
        .offset = 0U,
        .size = byte_count,
    };
    SDL_UploadToGPUBuffer(copy, &source, &target, true);
    SDL_EndGPUCopyPass(copy);
    return true;
}

[[nodiscard]] bool RecordMeshPass(SDL_GPUCommandBuffer* commands,
    SDL_GPUTexture* destination, const SDL_FColor clear_color,
    const runtime::RenderSceneAtmosphere& atmosphere,
    const std::span<const runtime::RenderMeshDrawCommand> draw_commands,
    const std::span<const ResolvedMeshDraw> resolved_draws,
    SDL_GPUBuffer* color_buffer, SDL_GPUGraphicsPipeline* fill_pipeline,
    SDL_GPUGraphicsPipeline* wireframe_pipeline,
    SDL_GPUGraphicsPipeline* textured_pipeline,
    SDL_GPUGraphicsPipeline* textured_alpha_blend_pipeline,
    SDL_GPUGraphicsPipeline* textured_additive_pipeline,
    SDL_GPUGraphicsPipeline* textured_subtractive_pipeline,
    SDL_GPUSampler* sampler, SDL_GPUSampler* mip_sampler,
    SDL_GPUSampler* clamp_sampler, SDL_GPUSampler* clamp_mip_sampler,
    SDL_GPUSampler* aniso_sampler, SDL_GPUSampler* clamp_aniso_sampler,
    SDL_GPUTexture* depth_texture, const SDL_GPUTextureFormat depth_format) noexcept
{
    SDL_GPUColorTargetInfo target{};
    target.texture = destination;
    target.clear_color = clear_color;
    target.load_op = SDL_GPU_LOADOP_CLEAR;
    target.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPUDepthStencilTargetInfo depth_target{};
    depth_target.texture = depth_texture;
    depth_target.clear_depth = 1.0F;
    depth_target.load_op = SDL_GPU_LOADOP_CLEAR;
    depth_target.store_op = SDL_GPU_STOREOP_DONT_CARE;
    if (MeshDepthFormatHasStencil(depth_format))
    {
        depth_target.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
        depth_target.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    }

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(
        commands, &target, 1U, depth_texture != nullptr ? &depth_target : nullptr);
    if (pass == nullptr)
        return false;

    const auto sanitize_unit = [](const float value, const float fallback) noexcept -> float {
        return std::isfinite(value) ? std::clamp(value, 0.0F, 1.0F) : fallback;
    };
    const float fog_r = sanitize_unit(atmosphere.fog_color.x, 0.047F);
    const float fog_g = sanitize_unit(atmosphere.fog_color.y, 0.063F);
    const float fog_b = sanitize_unit(atmosphere.fog_color.z, 0.094F);
    const float cutout_threshold = sanitize_unit(atmosphere.alpha_cutout_threshold, 0.25F);
    const float fog_near =
        (std::isfinite(atmosphere.fog_near) && atmosphere.fog_near >= 0.0F)
            ? atmosphere.fog_near
            : 95.0F;
    const float raw_fog_far =
        std::isfinite(atmosphere.fog_far) ? atmosphere.fog_far : 360.0F;
    const float fog_far =
        raw_fog_far > fog_near ? raw_fog_far : (fog_near + 1.0e-4F);
    const float fog_strength = sanitize_unit(atmosphere.fog_max_strength, 0.65F);

    float light_x = 0.4F;
    float light_y = 0.9F;
    float light_z = 0.3F;
    if (std::isfinite(atmosphere.key_light_direction.x) &&
        std::isfinite(atmosphere.key_light_direction.y) &&
        std::isfinite(atmosphere.key_light_direction.z))
    {
        const float len_sq =
            atmosphere.key_light_direction.x * atmosphere.key_light_direction.x +
            atmosphere.key_light_direction.y * atmosphere.key_light_direction.y +
            atmosphere.key_light_direction.z * atmosphere.key_light_direction.z;
        if (std::isfinite(len_sq) && len_sq > 1.0e-12F)
        {
            light_x = atmosphere.key_light_direction.x;
            light_y = atmosphere.key_light_direction.y;
            light_z = atmosphere.key_light_direction.z;
        }
    }
    const float light_inv_len =
        1.0F / std::sqrt(light_x * light_x + light_y * light_y + light_z * light_z);
    light_x *= light_inv_len;
    light_y *= light_inv_len;
    light_z *= light_inv_len;

    struct FragUniforms
    {
        std::array<float, 4U> fog_color_and_cutout;
        std::array<float, 4U> fog_range_and_strength;
        std::array<float, 4U> key_light_and_flags;
        std::array<float, 4U> point_light_meta;
        std::array<std::array<float, 4U>, 4U> point_light_pos_inner;
        std::array<std::array<float, 4U>, 4U> point_light_color_outer;
        std::array<float, 4U> camera_world_pos_and_rim;
    };
    static_assert(sizeof(FragUniforms) == 208U);
    static_assert(sizeof(FragUniforms) ==
                  sizeof(FragUniforms::fog_color_and_cutout) +
                      sizeof(FragUniforms::fog_range_and_strength) +
                      sizeof(FragUniforms::key_light_and_flags) +
                      sizeof(FragUniforms::point_light_meta) +
                      sizeof(FragUniforms::point_light_pos_inner) +
                      sizeof(FragUniforms::point_light_color_outer) +
                      sizeof(FragUniforms::camera_world_pos_and_rim));
    static_assert(std::is_trivially_copyable_v<FragUniforms>);
    static_assert(std::is_standard_layout_v<FragUniforms>);
    const float enhanced_strength = sanitize_unit(atmosphere.enhanced_lighting_strength, 0.0F);
    const float filmic_strength = sanitize_unit(atmosphere.filmic_tonemap_strength, 0.0F);
    const float cam_x =
        std::isfinite(atmosphere.camera_world_position.x) ? atmosphere.camera_world_position.x : 0.0F;
    const float cam_y =
        std::isfinite(atmosphere.camera_world_position.y) ? atmosphere.camera_world_position.y : 0.0F;
    const float cam_z =
        std::isfinite(atmosphere.camera_world_position.z) ? atmosphere.camera_world_position.z : 0.0F;

    std::array<std::array<float, 4U>, 4U> point_light_pos_inner{};
    std::array<std::array<float, 4U>, 4U> point_light_color_outer{};
    std::uint32_t valid_point_lights = 0U;
    const std::uint32_t raw_point_count = std::min<std::uint32_t>(
        atmosphere.point_light_count,
        static_cast<std::uint32_t>(runtime::kMaxRenderScenePointLights));
    for (std::uint32_t i = 0U; i < raw_point_count; ++i)
    {
        const runtime::RenderScenePointLight& pl = atmosphere.point_lights[i];
        if (!std::isfinite(pl.position.x) || !std::isfinite(pl.position.y) ||
            !std::isfinite(pl.position.z) || !std::isfinite(pl.color_rgb.x) ||
            !std::isfinite(pl.color_rgb.y) || !std::isfinite(pl.color_rgb.z) ||
            !std::isfinite(pl.inner_radius) || !std::isfinite(pl.outer_radius) ||
            !(pl.outer_radius > 0.0F))
        {
            continue;
        }
        const float outer = pl.outer_radius;
        const float inner = std::clamp(pl.inner_radius, 0.0F, outer);
        const float cr = std::clamp(pl.color_rgb.x, 0.0F, 4.0F);
        const float cg = std::clamp(pl.color_rgb.y, 0.0F, 4.0F);
        const float cb = std::clamp(pl.color_rgb.z, 0.0F, 4.0F);
        point_light_pos_inner[valid_point_lights] = {
            pl.position.x, pl.position.y, pl.position.z, inner};
        point_light_color_outer[valid_point_lights] = {cr, cg, cb, outer};
        ++valid_point_lights;
    }

    FragUniforms frag_uniforms{
        .fog_color_and_cutout = {fog_r, fog_g, fog_b, cutout_threshold},
        .fog_range_and_strength = {fog_near, fog_far, fog_strength, 1.0F},
        .key_light_and_flags = {light_x, light_y, light_z, 0.0F},
        .point_light_meta = {static_cast<float>(valid_point_lights), enhanced_strength,
            filmic_strength, 1.0F},
        .point_light_pos_inner = point_light_pos_inner,
        .point_light_color_outer = point_light_color_outer,
        .camera_world_pos_and_rim = {cam_x, cam_y, cam_z, 0.0F},
    };
    SDL_GPUGraphicsPipeline* bound_pipeline = nullptr;
    bool has_pushed_frag_uniforms = false;
    FragUniforms last_frag_uniforms{};
    SDL_GPUTexture* bound_texture = nullptr;
    SDL_GPUSampler* bound_sampler = nullptr;

    for (std::size_t index = 0U; index < draw_commands.size(); ++index)
    {
        const runtime::RenderMeshDrawCommand& draw = draw_commands[index];
        const ResolvedMeshDraw& resolved = resolved_draws[index];
        const bool use_textured =
            draw.raster_mode == runtime::RenderMeshRasterMode::Fill &&
            resolved.albedo.texture != nullptr && textured_pipeline != nullptr &&
            sampler != nullptr;
        // The flat pipeline still reads just the 64 B matrix. Always send the
        // complete 112 B textured block, including zero radius/origin/yaw on ordinary draws.
        struct Uniforms
        {
            std::array<float, 16U> matrix;
            std::array<float, 4U> cutout_fade;
            std::array<float, 4U> lighting;
            std::array<float, 4U> world_origin_and_yaw;
        };
        static_assert(sizeof(Uniforms) == 112U);
        const auto& fade = draw.cutout_fade;
        const Uniforms uniforms{ToShaderMatrix(draw.object_to_clip),
            {fade.center.x, fade.center.y, fade.center.z, fade.radius},
            {resolved.lighting == TexturedMeshLighting::VertexOnly ? 1.0F : 0.0F, 0.0F,
                draw.spherical_reflection_uv ? 1.0F : 0.0F, 0.0F},
            {draw.world_origin.x, draw.world_origin.y, draw.world_origin.z,
                draw.normal_yaw_radians}};
        SDL_PushGPUVertexUniformData(commands, 0U, &uniforms,
            static_cast<std::uint32_t>(use_textured ? sizeof(uniforms) : sizeof(uniforms.matrix)));

        SDL_GPUGraphicsPipeline* selected_textured_pipeline = textured_pipeline;
        if (use_textured)
        {
            if (draw.blend_mode == runtime::RenderMeshBlendMode::AlphaBlend &&
                textured_alpha_blend_pipeline != nullptr)
            {
                selected_textured_pipeline = textured_alpha_blend_pipeline;
            }
            else if (draw.blend_mode == runtime::RenderMeshBlendMode::Additive &&
                     textured_additive_pipeline != nullptr)
            {
                selected_textured_pipeline = textured_additive_pipeline;
            }
            else if (draw.blend_mode == runtime::RenderMeshBlendMode::Subtractive &&
                     textured_subtractive_pipeline != nullptr)
            {
                selected_textured_pipeline = textured_subtractive_pipeline;
            }
        }
        SDL_GPUGraphicsPipeline* pipeline =
            use_textured ? selected_textured_pipeline
                         : (draw.raster_mode == runtime::RenderMeshRasterMode::Fill
                                   ? fill_pipeline
                                   : wireframe_pipeline);
        if (pipeline != bound_pipeline)
        {
            SDL_BindGPUGraphicsPipeline(pass, pipeline);
            bound_pipeline = pipeline;
            has_pushed_frag_uniforms = false;
            bound_texture = nullptr;
            bound_sampler = nullptr;
        }
        if (use_textured)
        {
            float blend_mode_flag = 0.0F;
            if (selected_textured_pipeline == textured_subtractive_pipeline &&
                textured_subtractive_pipeline != nullptr)
            {
                blend_mode_flag = 3.0F;
            }
            else if (selected_textured_pipeline == textured_additive_pipeline &&
                     textured_additive_pipeline != nullptr)
            {
                blend_mode_flag = 2.0F;
            }
            else if (selected_textured_pipeline == textured_alpha_blend_pipeline &&
                     textured_alpha_blend_pipeline != nullptr)
            {
                blend_mode_flag = 1.0F;
            }
            frag_uniforms.fog_color_and_cutout[3U] =
                draw.disable_alpha_cutout ? 0.0F : cutout_threshold;
            frag_uniforms.fog_range_and_strength[3U] = draw.fog_enabled ? 1.0F : 0.0F;
            frag_uniforms.key_light_and_flags[3U] = blend_mode_flag;
            frag_uniforms.point_light_meta[3U] = RenderColorChannelToFloat(draw.color.alpha);
            frag_uniforms.camera_world_pos_and_rim[3U] = draw.unlit_sky ? 1.0F : 0.0F;
            if (!has_pushed_frag_uniforms ||
                std::memcmp(&frag_uniforms, &last_frag_uniforms, sizeof(FragUniforms)) != 0)
            {
                SDL_PushGPUFragmentUniformData(commands, 0U, &frag_uniforms,
                    static_cast<std::uint32_t>(sizeof(frag_uniforms)));
                last_frag_uniforms = frag_uniforms;
                has_pushed_frag_uniforms = true;
            }

            SDL_GPUSampler* active_sampler = nullptr;
            if (draw.address_mode == runtime::RenderMeshAddressMode::Clamp)
            {
                if (atmosphere.anisotropic_filtering && clamp_aniso_sampler != nullptr)
                    active_sampler = clamp_aniso_sampler;
                else if (resolved.albedo.has_mips && clamp_mip_sampler != nullptr)
                    active_sampler = clamp_mip_sampler;
                else if (clamp_sampler != nullptr)
                    active_sampler = clamp_sampler;
                else
                    active_sampler = sampler;
            }
            else
            {
                if (atmosphere.anisotropic_filtering && aniso_sampler != nullptr)
                    active_sampler = aniso_sampler;
                else if (resolved.albedo.has_mips && mip_sampler != nullptr)
                    active_sampler = mip_sampler;
                else
                    active_sampler = sampler;
            }
            if (resolved.albedo.texture != bound_texture || active_sampler != bound_sampler)
            {
                const SDL_GPUTextureSamplerBinding texture_binding{
                    .texture = resolved.albedo.texture,
                    .sampler = active_sampler,
                };
                SDL_BindGPUFragmentSamplers(pass, 0U, &texture_binding, 1U);
                bound_texture = resolved.albedo.texture;
                bound_sampler = active_sampler;
            }
        }
        const std::array vertex_bindings{
            SDL_GPUBufferBinding{
                .buffer = resolved.positions,
                .offset = 0U,
            },
            SDL_GPUBufferBinding{
                .buffer = color_buffer,
                .offset = static_cast<std::uint32_t>(index * sizeof(MeshColorRgbF)),
            },
            SDL_GPUBufferBinding{
                .buffer = resolved.uvs,
                .offset = 0U,
            },
            SDL_GPUBufferBinding{
                .buffer = resolved.vertex_colors,
                .offset = 0U,
            },
            SDL_GPUBufferBinding{
                .buffer = resolved.normals,
                .offset = 0U,
            },
        };
        SDL_BindGPUVertexBuffers(pass, 0U, vertex_bindings.data(), use_textured ? 5U : 3U);
        const SDL_GPUBufferBinding index_binding{
            .buffer = resolved.triangle_indices,
            .offset = 0U,
        };
        SDL_BindGPUIndexBuffer(pass, &index_binding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        SDL_DrawGPUIndexedPrimitives(
            pass, resolved.triangle_index_count, 1U, 0U, 0, 0U);
    }
    SDL_EndGPURenderPass(pass);
    return true;
}

enum class FrameSubmissionKind
{
    Blit,
    Mesh,
    Clear,
    UnavailableSwapchain,
};

struct ResolvedTextureBlit
{
    SDL_GPUTexture* texture = nullptr;
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
};

struct PreparedTextureBlit
{
    SDL_GPUTexture* source = nullptr;
    runtime::RenderTextureBlitPlan plan{};
    SDL_GPUFilter filter = SDL_GPU_FILTER_NEAREST;
    bool alpha_blend = false;
};

struct OverlayAlphaContext
{
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    SDL_GPUBuffer* positions = nullptr;
    SDL_GPUBuffer* indices = nullptr;
    SDL_GPUBuffer* color = nullptr;
    SDL_GPUBuffer* vertex_colors = nullptr;
    SDL_GPUBuffer* normals = nullptr;
    SDL_GPUBuffer* uvs = nullptr;
    SDL_GPUSampler* clamp_nearest_sampler = nullptr;
    SDL_GPUSampler* clamp_linear_sampler = nullptr;
    std::uint32_t target_width = 0U;
    std::uint32_t target_height = 0U;

    [[nodiscard]] bool ready() const noexcept
    {
        return pipeline != nullptr && positions != nullptr && indices != nullptr &&
               color != nullptr && vertex_colors != nullptr && normals != nullptr &&
               uvs != nullptr && clamp_nearest_sampler != nullptr &&
               clamp_linear_sampler != nullptr && target_width > 0U && target_height > 0U;
    }
};

struct OverlayAlphaPipelineEntry
{
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
};

[[nodiscard]] bool RecordOverlayUvUpload(SDL_GPUCommandBuffer* commands,
    SDL_GPUTransferBuffer* transfer, SDL_GPUBuffer* destination,
    const std::uint32_t byte_count) noexcept
{
    if (byte_count == 0U || transfer == nullptr || destination == nullptr)
        return true;
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
    if (copy == nullptr)
        return false;
    const SDL_GPUTransferBufferLocation source{
        .transfer_buffer = transfer,
        .offset = 0U,
    };
    const SDL_GPUBufferRegion target{
        .buffer = destination,
        .offset = 0U,
        .size = byte_count,
    };
    SDL_UploadToGPUBuffer(copy, &source, &target, true);
    SDL_EndGPUCopyPass(copy);
    return true;
}

void RecordSingleOpaqueBlit(SDL_GPUCommandBuffer* commands,
    SDL_GPUTexture* destination, const PreparedTextureBlit& prepared) noexcept
{
    const runtime::RenderTextureBlitPlan& plan = prepared.plan;
    const SDL_GPUBlitInfo blit{
        .source = {
            .texture = prepared.source,
            .mip_level = 0,
            .layer_or_depth_plane = 0,
            .x = plan.source.left,
            .y = plan.source.top,
            .w = plan.source.right - plan.source.left,
            .h = plan.source.bottom - plan.source.top,
        },
        .destination = {
            .texture = destination,
            .mip_level = 0,
            .layer_or_depth_plane = 0,
            .x = plan.destination.left,
            .y = plan.destination.top,
            .w = plan.destination.right - plan.destination.left,
            .h = plan.destination.bottom - plan.destination.top,
        },
        .load_op = SDL_GPU_LOADOP_LOAD,
        .clear_color = {},
        .flip_mode = SDL_FLIP_NONE,
        .filter = prepared.filter,
        .cycle = false,
        .padding1 = 0,
        .padding2 = 0,
        .padding3 = 0,
    };
    SDL_BlitGPUTexture(commands, &blit);
}

void RecordTextureBlits(SDL_GPUCommandBuffer* commands,
    SDL_GPUTexture* destination,
    const std::span<const PreparedTextureBlit> blits,
    const OverlayAlphaContext* const alpha_ctx = nullptr) noexcept
{
    const bool alpha_ready = alpha_ctx != nullptr && alpha_ctx->ready();
    struct OverlayVertexUniforms
    {
        std::array<float, 16U> matrix;
        std::array<float, 4U> cutout_fade;
        std::array<float, 4U> lighting;
        std::array<float, 4U> world_origin_and_yaw;
    };
    static_assert(sizeof(OverlayVertexUniforms) == 112U);
    struct OverlayFragUniforms
    {
        std::array<float, 4U> fog_color_and_cutout;
        std::array<float, 4U> fog_range_and_strength;
        std::array<float, 4U> key_light_and_flags;
        std::array<float, 4U> point_light_meta;
        std::array<std::array<float, 4U>, 4U> point_light_pos_inner;
        std::array<std::array<float, 4U>, 4U> point_light_color_outer;
        std::array<float, 4U> camera_world_pos_and_rim;
    };
    static_assert(sizeof(OverlayFragUniforms) == 208U);
    constexpr OverlayFragUniforms kNeutralAlphaFragUniforms{
        .fog_color_and_cutout = {0.0F, 0.0F, 0.0F, 0.0F},
        .fog_range_and_strength = {0.0F, 1.0F, 0.0F, 0.0F},
        .key_light_and_flags = {0.0F, 0.0F, 1.0F, 1.0F},
        .point_light_meta = {0.0F, 0.0F, 0.0F, 1.0F},
        .point_light_pos_inner = {},
        .point_light_color_outer = {},
        .camera_world_pos_and_rim = {0.0F, 0.0F, 0.0F, 0.0F},
    };

    std::size_t index = 0U;
    while (index < blits.size())
    {
        if (!blits[index].alpha_blend || !alpha_ready)
        {
            RecordSingleOpaqueBlit(commands, destination, blits[index]);
            ++index;
            continue;
        }

        SDL_GPUColorTargetInfo color_target{};
        color_target.texture = destination;
        color_target.load_op = SDL_GPU_LOADOP_LOAD;
        color_target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(commands, &color_target, 1U, nullptr);
        if (pass == nullptr)
        {
            RecordSingleOpaqueBlit(commands, destination, blits[index]);
            ++index;
            continue;
        }

        SDL_BindGPUGraphicsPipeline(pass, alpha_ctx->pipeline);
        const float inv_w = 1.0F / static_cast<float>(alpha_ctx->target_width);
        const float inv_h = 1.0F / static_cast<float>(alpha_ctx->target_height);

        while (index < blits.size() && blits[index].alpha_blend)
        {
            const PreparedTextureBlit& prepared = blits[index];
            const runtime::RenderTargetRectPixels& dst = prepared.plan.destination;
            const float ndc_l = 2.0F * (static_cast<float>(dst.left) * inv_w) - 1.0F;
            const float ndc_r = 2.0F * (static_cast<float>(dst.right) * inv_w) - 1.0F;
            const float ndc_t = 1.0F - 2.0F * (static_cast<float>(dst.top) * inv_h);
            const float ndc_b = 1.0F - 2.0F * (static_cast<float>(dst.bottom) * inv_h);
            const asset::Matrix4x4IR mvp{
                .row_major = {
                    ndc_r - ndc_l, 0.0F,          0.0F, ndc_l,
                    0.0F,          ndc_b - ndc_t, 0.0F, ndc_t,
                    0.0F,          0.0F,          1.0F, 0.0F,
                    0.0F,          0.0F,          0.0F, 1.0F,
                },
            };
            const OverlayVertexUniforms vert_uniforms{
                .matrix = ToShaderMatrix(mvp),
                .cutout_fade = {0.0F, 0.0F, 0.0F, 0.0F},
                .lighting = {1.0F, 0.0F, 0.0F, 0.0F},
                .world_origin_and_yaw = {0.0F, 0.0F, 0.0F, 0.0F},
            };
            SDL_PushGPUVertexUniformData(commands, 0U, &vert_uniforms,
                static_cast<std::uint32_t>(sizeof(vert_uniforms)));
            SDL_PushGPUFragmentUniformData(commands, 0U, &kNeutralAlphaFragUniforms,
                static_cast<std::uint32_t>(sizeof(kNeutralAlphaFragUniforms)));

            SDL_GPUSampler* const sampler = prepared.filter == SDL_GPU_FILTER_LINEAR
                ? alpha_ctx->clamp_linear_sampler
                : alpha_ctx->clamp_nearest_sampler;
            const SDL_GPUTextureSamplerBinding texture_binding{
                .texture = prepared.source,
                .sampler = sampler,
            };
            SDL_BindGPUFragmentSamplers(pass, 0U, &texture_binding, 1U);

            const std::array vertex_bindings{
                SDL_GPUBufferBinding{
                    .buffer = alpha_ctx->positions,
                    .offset = 0U,
                },
                SDL_GPUBufferBinding{
                    .buffer = alpha_ctx->color,
                    .offset = 0U,
                },
                SDL_GPUBufferBinding{
                    .buffer = alpha_ctx->uvs,
                    .offset = static_cast<std::uint32_t>(index * 4U * sizeof(MeshUvF)),
                },
                SDL_GPUBufferBinding{
                    .buffer = alpha_ctx->vertex_colors,
                    .offset = 0U,
                },
                SDL_GPUBufferBinding{
                    .buffer = alpha_ctx->normals,
                    .offset = 0U,
                },
            };
            SDL_BindGPUVertexBuffers(pass, 0U, vertex_bindings.data(), 5U);
            const SDL_GPUBufferBinding index_binding{
                .buffer = alpha_ctx->indices,
                .offset = 0U,
            };
            SDL_BindGPUIndexBuffer(pass, &index_binding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            SDL_DrawGPUIndexedPrimitives(pass, 6U, 1U, 0U, 0, 0U);
            ++index;
        }
        SDL_EndGPURenderPass(pass);
    }
}

} // namespace

struct SdlGpuHost::Impl
{
    Impl(runtime::RenderTexturePool texture_pool_value,
        runtime::RenderMeshPool mesh_pool_value)
        : texture_pool(std::move(texture_pool_value)),
          texture_slots(texture_pool.Snapshot().slot_capacity, nullptr),
          mesh_pool(std::move(mesh_pool_value)),
          mesh_slots(mesh_pool.Snapshot().slot_capacity)
    {
        mesh_draw_scratch.reserve(runtime::kMaximumRenderMeshDrawsPerFrame);
        mesh_color_scratch.reserve(runtime::kMaximumRenderMeshDrawsPerFrame);
    }

    ~Impl()
    {
        if (device != nullptr)
        {
            if (headless_in_flight_fence != nullptr)
            {
                SDL_GPUFence* fence_to_wait =
                    std::exchange(headless_in_flight_fence, nullptr);
                static_cast<void>(SDL_WaitForGPUFences(device, true, &fence_to_wait, 1U));
                SDL_ReleaseGPUFence(device, fence_to_wait);
            }
            SDL_WaitForGPUIdle(device);
            for (SDL_GPUTexture*& texture : texture_slots)
            {
                if (texture != nullptr)
                {
                    SDL_ReleaseGPUTexture(device, texture);
                    texture = nullptr;
                }
            }
            for (MeshBackendSlot& mesh : mesh_slots)
            {
                if (mesh.positions != nullptr)
                    SDL_ReleaseGPUBuffer(device, mesh.positions);
                if (mesh.triangle_indices != nullptr)
                    SDL_ReleaseGPUBuffer(device, mesh.triangle_indices);
                if (mesh.uvs != nullptr)
                    SDL_ReleaseGPUBuffer(device, mesh.uvs);
                if (mesh.vertex_colors != nullptr)
                    SDL_ReleaseGPUBuffer(device, mesh.vertex_colors);
                if (mesh.normals != nullptr)
                    SDL_ReleaseGPUBuffer(device, mesh.normals);
                mesh = {};
            }
            if (mesh_color_buffer != nullptr)
            {
                SDL_ReleaseGPUBuffer(device, mesh_color_buffer);
                mesh_color_buffer = nullptr;
            }
            if (mesh_color_transfer != nullptr)
            {
                SDL_ReleaseGPUTransferBuffer(device, mesh_color_transfer);
                mesh_color_transfer = nullptr;
            }
            if (dynamic_upload_transfer != nullptr)
            {
                SDL_ReleaseGPUTransferBuffer(device, dynamic_upload_transfer);
                dynamic_upload_transfer = nullptr;
                dynamic_upload_transfer_capacity = 0U;
            }
            if (mesh_fill_pipeline != nullptr)
            {
                SDL_ReleaseGPUGraphicsPipeline(device, mesh_fill_pipeline);
                mesh_fill_pipeline = nullptr;
            }
            if (mesh_wireframe_pipeline != nullptr)
            {
                SDL_ReleaseGPUGraphicsPipeline(device, mesh_wireframe_pipeline);
                mesh_wireframe_pipeline = nullptr;
            }
            if (mesh_textured_pipeline != nullptr)
            {
                SDL_ReleaseGPUGraphicsPipeline(device, mesh_textured_pipeline);
                mesh_textured_pipeline = nullptr;
            }
            if (mesh_textured_alpha_blend_pipeline != nullptr)
            {
                SDL_ReleaseGPUGraphicsPipeline(device, mesh_textured_alpha_blend_pipeline);
                mesh_textured_alpha_blend_pipeline = nullptr;
            }
            if (mesh_textured_additive_pipeline != nullptr)
            {
                SDL_ReleaseGPUGraphicsPipeline(device, mesh_textured_additive_pipeline);
                mesh_textured_additive_pipeline = nullptr;
            }
            if (mesh_textured_subtractive_pipeline != nullptr)
            {
                SDL_ReleaseGPUGraphicsPipeline(device, mesh_textured_subtractive_pipeline);
                mesh_textured_subtractive_pipeline = nullptr;
            }
            if (mesh_sampler != nullptr)
            {
                SDL_ReleaseGPUSampler(device, mesh_sampler);
                mesh_sampler = nullptr;
            }
            if (mesh_mip_sampler != nullptr)
            {
                SDL_ReleaseGPUSampler(device, mesh_mip_sampler);
                mesh_mip_sampler = nullptr;
            }
            if (mesh_clamp_sampler != nullptr)
            {
                SDL_ReleaseGPUSampler(device, mesh_clamp_sampler);
                mesh_clamp_sampler = nullptr;
            }
            if (mesh_clamp_mip_sampler != nullptr)
            {
                SDL_ReleaseGPUSampler(device, mesh_clamp_mip_sampler);
                mesh_clamp_mip_sampler = nullptr;
            }
            if (mesh_aniso_sampler != nullptr)
            {
                SDL_ReleaseGPUSampler(device, mesh_aniso_sampler);
                mesh_aniso_sampler = nullptr;
            }
            if (mesh_clamp_aniso_sampler != nullptr)
            {
                SDL_ReleaseGPUSampler(device, mesh_clamp_aniso_sampler);
                mesh_clamp_aniso_sampler = nullptr;
            }
            if (internal_mesh_color_texture != nullptr)
            {
                SDL_ReleaseGPUTexture(device, internal_mesh_color_texture);
                internal_mesh_color_texture = nullptr;
                internal_mesh_color_format = SDL_GPU_TEXTUREFORMAT_INVALID;
                internal_mesh_color_width = 0U;
                internal_mesh_color_height = 0U;
            }
            if (mesh_depth_texture != nullptr)
            {
                SDL_ReleaseGPUTexture(device, mesh_depth_texture);
                mesh_depth_texture = nullptr;
                mesh_depth_width = 0U;
                mesh_depth_height = 0U;
            }
            for (OverlayAlphaPipelineEntry& entry : overlay_alpha_pipelines)
            {
                if (entry.pipeline != nullptr)
                {
                    SDL_ReleaseGPUGraphicsPipeline(device, entry.pipeline);
                    entry.pipeline = nullptr;
                }
                entry.format = SDL_GPU_TEXTUREFORMAT_INVALID;
            }
            if (overlay_clamp_nearest_sampler != nullptr)
            {
                SDL_ReleaseGPUSampler(device, overlay_clamp_nearest_sampler);
                overlay_clamp_nearest_sampler = nullptr;
            }
            if (overlay_clamp_linear_sampler != nullptr)
            {
                SDL_ReleaseGPUSampler(device, overlay_clamp_linear_sampler);
                overlay_clamp_linear_sampler = nullptr;
            }
            if (overlay_quad_positions != nullptr)
            {
                SDL_ReleaseGPUBuffer(device, overlay_quad_positions);
                overlay_quad_positions = nullptr;
            }
            if (overlay_quad_indices != nullptr)
            {
                SDL_ReleaseGPUBuffer(device, overlay_quad_indices);
                overlay_quad_indices = nullptr;
            }
            if (overlay_quad_color != nullptr)
            {
                SDL_ReleaseGPUBuffer(device, overlay_quad_color);
                overlay_quad_color = nullptr;
            }
            if (overlay_quad_vertex_colors != nullptr)
            {
                SDL_ReleaseGPUBuffer(device, overlay_quad_vertex_colors);
                overlay_quad_vertex_colors = nullptr;
            }
            if (overlay_quad_normals != nullptr)
            {
                SDL_ReleaseGPUBuffer(device, overlay_quad_normals);
                overlay_quad_normals = nullptr;
            }
            if (overlay_quad_uvs != nullptr)
            {
                SDL_ReleaseGPUBuffer(device, overlay_quad_uvs);
                overlay_quad_uvs = nullptr;
            }
            if (overlay_uv_transfer != nullptr)
            {
                SDL_ReleaseGPUTransferBuffer(device, overlay_uv_transfer);
                overlay_uv_transfer = nullptr;
            }
            if (headless_color_texture != nullptr)
            {
                SDL_ReleaseGPUTexture(device, headless_color_texture);
                headless_color_texture = nullptr;
            }
            if (window_claimed && window != nullptr)
                SDL_ReleaseWindowFromGPUDevice(device, window);
            SDL_DestroyGPUDevice(device);
        }
        if (window != nullptr)
        {
            if (!headless && SDL_GetWindowRelativeMouseMode(window))
                static_cast<void>(SDL_SetWindowRelativeMouseMode(window, false));
            SDL_DestroyWindow(window);
        }
        if (subsystems_initialized)
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    runtime::RenderTexturePool texture_pool;
    std::vector<SDL_GPUTexture*> texture_slots;
    runtime::RenderMeshPool mesh_pool;
    std::vector<MeshBackendSlot> mesh_slots;
    bool subsystems_initialized = false;
    bool window_claimed = false;
    bool headless = false;
    SDL_Window* window = nullptr;
    SDL_GPUDevice* device = nullptr;
    SDL_GPUTexture* headless_color_texture = nullptr;
    SDL_GPUFence* headless_in_flight_fence = nullptr;

    [[nodiscard]] std::expected<void, std::string> WaitAndReleaseHeadlessFence()
    {
        if (headless_in_flight_fence == nullptr)
            return {};
        SDL_GPUFence* fence_to_wait = std::exchange(headless_in_flight_fence, nullptr);
        const bool waited = SDL_WaitForGPUFences(device, true, &fence_to_wait, 1U);
        SDL_ReleaseGPUFence(device, fence_to_wait);
        if (!waited)
            return std::unexpected(SdlError("SDL_WaitForGPUFences(headless)"));
        return {};
    }
    SDL_GPUBuffer* mesh_color_buffer = nullptr;
    SDL_GPUTransferBuffer* mesh_color_transfer = nullptr;
    SDL_GPUTransferBuffer* dynamic_upload_transfer = nullptr;
    std::uint32_t dynamic_upload_transfer_capacity = 0U;
    SDL_GPUGraphicsPipeline* mesh_fill_pipeline = nullptr;
    SDL_GPUGraphicsPipeline* mesh_wireframe_pipeline = nullptr;
    // Textured fill pipelines and samplers (null fail-soft on backends without DXIL).
    SDL_GPUGraphicsPipeline* mesh_textured_pipeline = nullptr;
    SDL_GPUGraphicsPipeline* mesh_textured_alpha_blend_pipeline = nullptr;
    SDL_GPUGraphicsPipeline* mesh_textured_additive_pipeline = nullptr;
    SDL_GPUGraphicsPipeline* mesh_textured_subtractive_pipeline = nullptr;
    SDL_GPUSampler* mesh_sampler = nullptr;
    SDL_GPUSampler* mesh_mip_sampler = nullptr;
    SDL_GPUSampler* mesh_clamp_sampler = nullptr;
    SDL_GPUSampler* mesh_clamp_mip_sampler = nullptr;
    SDL_GPUSampler* mesh_aniso_sampler = nullptr;
    SDL_GPUSampler* mesh_clamp_aniso_sampler = nullptr;
    SDL_GPUTexture* internal_mesh_color_texture = nullptr;
    SDL_GPUTextureFormat internal_mesh_color_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    std::uint32_t internal_mesh_color_width = 0U;
    std::uint32_t internal_mesh_color_height = 0U;
    SDL_GPUTextureFormat mesh_pipeline_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    // Depth-stencil format resolved once at device setup so pipelines and depth textures agree.
    SDL_GPUTextureFormat mesh_depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUTexture* mesh_depth_texture = nullptr;
    std::uint32_t mesh_depth_width = 0U;
    std::uint32_t mesh_depth_height = 0U;
    // Internal 2D alpha-blended overlay pipelines (keyed by target texture format so
    // swapchain B8G8R8A8_UNORM and offscreen readback R8G8B8A8_UNORM coexist cleanly),
    // clamp samplers, and reusable quad buffers (outside RenderMeshPool/RenderTexturePool).
    std::array<OverlayAlphaPipelineEntry, 4U> overlay_alpha_pipelines{};
    SDL_GPUSampler* overlay_clamp_nearest_sampler = nullptr;
    SDL_GPUSampler* overlay_clamp_linear_sampler = nullptr;
    SDL_GPUBuffer* overlay_quad_positions = nullptr;
    SDL_GPUBuffer* overlay_quad_indices = nullptr;
    SDL_GPUBuffer* overlay_quad_color = nullptr;
    SDL_GPUBuffer* overlay_quad_vertex_colors = nullptr;
    SDL_GPUBuffer* overlay_quad_normals = nullptr;
    SDL_GPUBuffer* overlay_quad_uvs = nullptr;
    SDL_GPUTransferBuffer* overlay_uv_transfer = nullptr;
    std::string driver;
    std::uint64_t successful_uploads = 0U;
    std::uint64_t successful_upload_logical_bytes = 0U;
    std::uint64_t successful_updates = 0U;
    std::uint64_t successful_update_logical_bytes = 0U;
    std::uint64_t successful_releases = 0U;
    std::uint64_t frame_submissions = 0U;
    std::uint64_t blit_submissions = 0U;
    std::uint64_t successful_blit_draws = 0U;
    std::uint64_t clear_submissions = 0U;
    std::uint64_t unavailable_swapchain_submissions = 0U;
    std::uint64_t rejected_nondefault_texture_handles = 0U;
    std::uint64_t successful_mesh_uploads = 0U;
    std::uint64_t successful_mesh_upload_logical_bytes = 0U;
    std::uint64_t successful_mesh_releases = 0U;
    std::uint64_t mesh_submissions = 0U;
    std::uint64_t successful_mesh_draws = 0U;
    std::uint64_t rejected_nondefault_mesh_handles = 0U;
    // RenderFrame is main-thread-only. Successful frames retain this bounded
    // storage for the next invocation; an error moves its message to the caller,
    // and the next invocation restores the capacity before GPU acquisition.
    std::string render_frame_error_scratch;
    // Pre-reserved main/render-thread frame scratch vectors (sized once at host
    // creation to kMaximumRenderMeshDrawsPerFrame so RenderFrame and
    // ReadbackFrameRgba8 avoid both large stack frames and per-frame allocations).
    std::vector<ResolvedMeshDraw> mesh_draw_scratch;
    std::vector<MeshColorRgbF> mesh_color_scratch;
    std::vector<ResolvedVertexUpdate> mesh_vertex_update_scratch;

    // Resolves an optional mesh-draw albedo texture handle to its backend
    // texture. An invalid/stale handle returns an empty result so the draw
    // uses the flat pipeline instead of failing the frame.
    [[nodiscard]] ResolvedAlbedo ResolveTextureSlot(
        const runtime::RenderTextureHandle& handle) noexcept
    {
        if (!handle.valid())
            return {};
        auto metadata = texture_pool.Get(handle);
        if (!metadata)
            return {};
        const std::uint32_t slot_index = metadata->handle.slot_index;
        if (slot_index >= texture_slots.size())
            return {};
        return {texture_slots[slot_index], metadata->mip_count > 1U};
    }

    [[nodiscard]] std::expected<void, std::string> EnsureMeshPipelines(
        SDL_GPUTextureFormat target_format, bool need_fill, bool need_wireframe,
        bool need_color_transfer);

    [[nodiscard]] bool EnsureMeshDepthTexture(std::uint32_t width,
        std::uint32_t height, SDL_GPUTexture*& depth_texture) noexcept;

    [[nodiscard]] bool EnsureInternalMeshColorTexture(SDL_GPUTextureFormat format,
        std::uint32_t width, std::uint32_t height, SDL_GPUTexture*& color_texture) noexcept;

    [[nodiscard]] SDL_GPUTransferBuffer* EnsureDynamicUploadTransferBuffer(
        std::uint32_t required_bytes) noexcept;

    [[nodiscard]] bool PrepareOverlayAlpha(SDL_GPUTextureFormat target_format,
        std::span<const runtime::RenderTextureBlitCommand> texture_draws,
        std::span<const ResolvedTextureBlit> resolved_blits,
        std::span<const runtime::RenderSourceRectPixels> mapped_sources,
        std::uint32_t target_width, std::uint32_t target_height,
        OverlayAlphaContext& out_ctx, std::uint32_t& out_uv_bytes) noexcept;
};

bool SdlGpuHost::Impl::PrepareOverlayAlpha(const SDL_GPUTextureFormat target_format,
    const std::span<const runtime::RenderTextureBlitCommand> texture_draws,
    const std::span<const ResolvedTextureBlit> resolved_blits,
    const std::span<const runtime::RenderSourceRectPixels> mapped_sources,
    const std::uint32_t target_width, const std::uint32_t target_height,
    OverlayAlphaContext& out_ctx, std::uint32_t& out_uv_bytes) noexcept
{
    out_ctx = {};
    out_uv_bytes = 0U;
    bool any_alpha = false;
    for (const runtime::RenderTextureBlitCommand& draw : texture_draws)
    {
        if (draw.alpha_blend)
        {
            any_alpha = true;
            break;
        }
    }
    if (!any_alpha || target_format == SDL_GPU_TEXTUREFORMAT_INVALID)
        return true;

    // Locate or lazily create the format-matched alpha-blended 2D overlay pipeline.
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    for (const OverlayAlphaPipelineEntry& entry : overlay_alpha_pipelines)
    {
        if (entry.format == target_format && entry.pipeline != nullptr)
        {
            pipeline = entry.pipeline;
            break;
        }
    }
    if (pipeline == nullptr)
    {
        SDL_GPUShader* vert = CreateTexturedMeshShader(device, true);
        SDL_GPUShader* frag = CreateTexturedMeshShader(device, false);
        ShaderGuard vert_guard(device, vert);
        ShaderGuard frag_guard(device, frag);
        if (vert == nullptr || frag == nullptr)
            return true; // Fail-soft on backends without DXIL.

        pipeline = CreateMeshPipeline(device, vert, frag, target_format,
            SDL_GPU_TEXTUREFORMAT_INVALID, SDL_GPU_FILLMODE_FILL, true,
            runtime::RenderMeshBlendMode::AlphaBlend);
        if (pipeline == nullptr)
            return true;

        bool stored = false;
        for (OverlayAlphaPipelineEntry& entry : overlay_alpha_pipelines)
        {
            if (entry.pipeline == nullptr)
            {
                entry.format = target_format;
                entry.pipeline = pipeline;
                stored = true;
                break;
            }
        }
        if (!stored)
        {
            if (!SDL_WaitForGPUIdle(device))
            {
                SDL_ReleaseGPUGraphicsPipeline(device, pipeline);
                return false;
            }
            SDL_ReleaseGPUGraphicsPipeline(device, overlay_alpha_pipelines[0U].pipeline);
            overlay_alpha_pipelines[0U] = {target_format, pipeline};
        }
    }

    if (overlay_clamp_nearest_sampler == nullptr)
    {
        const SDL_GPUSamplerCreateInfo nearest_info{
            .min_filter = SDL_GPU_FILTER_NEAREST,
            .mag_filter = SDL_GPU_FILTER_NEAREST,
            .mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST,
            .address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
            .address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
            .address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
            .max_lod = 0.0F,
        };
        overlay_clamp_nearest_sampler = SDL_CreateGPUSampler(device, &nearest_info);
        if (overlay_clamp_nearest_sampler == nullptr)
            return false;
    }
    if (overlay_clamp_linear_sampler == nullptr)
    {
        const SDL_GPUSamplerCreateInfo linear_info{
            .min_filter = SDL_GPU_FILTER_LINEAR,
            .mag_filter = SDL_GPU_FILTER_LINEAR,
            .mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST,
            .address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
            .address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
            .address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
            .max_lod = 0.0F,
        };
        overlay_clamp_linear_sampler = SDL_CreateGPUSampler(device, &linear_info);
        if (overlay_clamp_linear_sampler == nullptr)
            return false;
    }

    constexpr std::uint32_t kUvBufferBytes = static_cast<std::uint32_t>(
        runtime::kMaximumRenderTextureBlitsPerFrame * 4U * sizeof(MeshUvF));
    if (overlay_quad_positions == nullptr)
    {
        constexpr std::array<asset::Float3IR, 4U> kQuadPositions{{
            {.x = 0.0F, .y = 0.0F, .z = 0.0F},
            {.x = 1.0F, .y = 0.0F, .z = 0.0F},
            {.x = 1.0F, .y = 1.0F, .z = 0.0F},
            {.x = 0.0F, .y = 1.0F, .z = 0.0F},
        }};
        constexpr std::array<std::uint32_t, 6U> kQuadIndices{{0U, 1U, 2U, 0U, 2U, 3U}};
        constexpr MeshColorRgbF kWhiteColor{.red = 1.0F, .green = 1.0F, .blue = 1.0F};
        constexpr std::array<asset::Float3IR, 4U> kQuadVertexColors{{
            {.x = 1.0F, .y = 1.0F, .z = 1.0F},
            {.x = 1.0F, .y = 1.0F, .z = 1.0F},
            {.x = 1.0F, .y = 1.0F, .z = 1.0F},
            {.x = 1.0F, .y = 1.0F, .z = 1.0F},
        }};
        constexpr std::array<asset::Float3IR, 4U> kQuadNormals{};
        constexpr std::uint32_t kPosBytes = static_cast<std::uint32_t>(sizeof(kQuadPositions));
        constexpr std::uint32_t kIdxBytes = static_cast<std::uint32_t>(sizeof(kQuadIndices));
        constexpr std::uint32_t kColBytes = static_cast<std::uint32_t>(sizeof(kWhiteColor));
        constexpr std::uint32_t kVcBytes = static_cast<std::uint32_t>(sizeof(kQuadVertexColors));
        constexpr std::uint32_t kNormBytes = static_cast<std::uint32_t>(sizeof(kQuadNormals));
        constexpr std::uint32_t kTotalStaticBytes =
            kPosBytes + kIdxBytes + kColBytes + kVcBytes + kNormBytes;

        const SDL_GPUBufferCreateInfo pos_info{
            .usage = SDL_GPU_BUFFERUSAGE_VERTEX, .size = kPosBytes, .props = 0};
        SDL_GPUBuffer* new_pos = SDL_CreateGPUBuffer(device, &pos_info);
        if (new_pos == nullptr)
            return false;
        BufferGuard pos_guard(device, new_pos);

        const SDL_GPUBufferCreateInfo idx_info{
            .usage = SDL_GPU_BUFFERUSAGE_INDEX, .size = kIdxBytes, .props = 0};
        SDL_GPUBuffer* new_idx = SDL_CreateGPUBuffer(device, &idx_info);
        if (new_idx == nullptr)
            return false;
        BufferGuard idx_guard(device, new_idx);

        const SDL_GPUBufferCreateInfo col_info{
            .usage = SDL_GPU_BUFFERUSAGE_VERTEX, .size = kColBytes, .props = 0};
        SDL_GPUBuffer* new_col = SDL_CreateGPUBuffer(device, &col_info);
        if (new_col == nullptr)
            return false;
        BufferGuard col_guard(device, new_col);

        const SDL_GPUBufferCreateInfo vc_info{
            .usage = SDL_GPU_BUFFERUSAGE_VERTEX, .size = kVcBytes, .props = 0};
        SDL_GPUBuffer* new_vc = SDL_CreateGPUBuffer(device, &vc_info);
        if (new_vc == nullptr)
            return false;
        BufferGuard vc_guard(device, new_vc);

        const SDL_GPUBufferCreateInfo norm_info{
            .usage = SDL_GPU_BUFFERUSAGE_VERTEX, .size = kNormBytes, .props = 0};
        SDL_GPUBuffer* new_norm = SDL_CreateGPUBuffer(device, &norm_info);
        if (new_norm == nullptr)
            return false;
        BufferGuard norm_guard(device, new_norm);

        const SDL_GPUBufferCreateInfo uv_info{
            .usage = SDL_GPU_BUFFERUSAGE_VERTEX, .size = kUvBufferBytes, .props = 0};
        SDL_GPUBuffer* new_uvs = SDL_CreateGPUBuffer(device, &uv_info);
        if (new_uvs == nullptr)
            return false;
        BufferGuard uv_guard(device, new_uvs);

        const SDL_GPUTransferBufferCreateInfo uv_tx_info{
            .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = kUvBufferBytes, .props = 0};
        SDL_GPUTransferBuffer* new_uv_tx = SDL_CreateGPUTransferBuffer(device, &uv_tx_info);
        if (new_uv_tx == nullptr)
            return false;
        TransferBufferGuard uv_tx_guard(device, new_uv_tx);

        const SDL_GPUTransferBufferCreateInfo static_tx_info{
            .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = kTotalStaticBytes, .props = 0};
        SDL_GPUTransferBuffer* static_tx = SDL_CreateGPUTransferBuffer(device, &static_tx_info);
        if (static_tx == nullptr)
            return false;
        TransferBufferGuard static_tx_guard(device, static_tx);

        void* mapped = SDL_MapGPUTransferBuffer(device, static_tx, false);
        if (mapped == nullptr)
            return false;
        auto* dst_bytes = static_cast<std::byte*>(mapped);
        std::memcpy(dst_bytes, kQuadPositions.data(), kPosBytes);
        std::memcpy(dst_bytes + kPosBytes, kQuadIndices.data(), kIdxBytes);
        std::memcpy(dst_bytes + kPosBytes + kIdxBytes, &kWhiteColor, kColBytes);
        std::memcpy(dst_bytes + kPosBytes + kIdxBytes + kColBytes,
            kQuadVertexColors.data(), kVcBytes);
        std::memcpy(dst_bytes + kPosBytes + kIdxBytes + kColBytes + kVcBytes,
            kQuadNormals.data(), kNormBytes);
        SDL_UnmapGPUTransferBuffer(device, static_tx);

        SDL_GPUCommandBuffer* init_cmds = SDL_AcquireGPUCommandBuffer(device);
        if (init_cmds == nullptr)
            return false;
        CommandBufferGuard init_guard(init_cmds);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(init_cmds);
        if (copy == nullptr)
            return false;
        const SDL_GPUTransferBufferLocation pos_src{.transfer_buffer = static_tx, .offset = 0U};
        const SDL_GPUBufferRegion pos_dst{.buffer = new_pos, .offset = 0U, .size = kPosBytes};
        SDL_UploadToGPUBuffer(copy, &pos_src, &pos_dst, false);
        const SDL_GPUTransferBufferLocation idx_src{
            .transfer_buffer = static_tx, .offset = kPosBytes};
        const SDL_GPUBufferRegion idx_dst{.buffer = new_idx, .offset = 0U, .size = kIdxBytes};
        SDL_UploadToGPUBuffer(copy, &idx_src, &idx_dst, false);
        const SDL_GPUTransferBufferLocation col_src{
            .transfer_buffer = static_tx, .offset = kPosBytes + kIdxBytes};
        const SDL_GPUBufferRegion col_dst{.buffer = new_col, .offset = 0U, .size = kColBytes};
        SDL_UploadToGPUBuffer(copy, &col_src, &col_dst, false);
        const SDL_GPUTransferBufferLocation vc_src{
            .transfer_buffer = static_tx, .offset = kPosBytes + kIdxBytes + kColBytes};
        const SDL_GPUBufferRegion vc_dst{.buffer = new_vc, .offset = 0U, .size = kVcBytes};
        SDL_UploadToGPUBuffer(copy, &vc_src, &vc_dst, false);
        const SDL_GPUTransferBufferLocation norm_src{
            .transfer_buffer = static_tx, .offset = kPosBytes + kIdxBytes + kColBytes + kVcBytes};
        const SDL_GPUBufferRegion norm_dst{.buffer = new_norm, .offset = 0U, .size = kNormBytes};
        SDL_UploadToGPUBuffer(copy, &norm_src, &norm_dst, false);
        SDL_EndGPUCopyPass(copy);
        if (!init_guard.Submit())
            return false;

        overlay_quad_positions = new_pos;
        overlay_quad_indices = new_idx;
        overlay_quad_color = new_col;
        overlay_quad_vertex_colors = new_vc;
        overlay_quad_normals = new_norm;
        overlay_quad_uvs = new_uvs;
        overlay_uv_transfer = new_uv_tx;
        pos_guard.Dismiss();
        idx_guard.Dismiss();
        col_guard.Dismiss();
        vc_guard.Dismiss();
        norm_guard.Dismiss();
        uv_guard.Dismiss();
        uv_tx_guard.Dismiss();
    }

    const std::uint32_t uv_bytes =
        static_cast<std::uint32_t>(texture_draws.size() * 4U * sizeof(MeshUvF));
    void* mapped_uvs = SDL_MapGPUTransferBuffer(device, overlay_uv_transfer, true);
    if (mapped_uvs == nullptr)
        return false;
    auto* uv_out = static_cast<MeshUvF*>(mapped_uvs);
    for (std::size_t i = 0U; i < texture_draws.size(); ++i)
    {
        const ResolvedTextureBlit& resolved = resolved_blits[i];
        const runtime::RenderSourceRectPixels& src = mapped_sources[i];
        const float inv_sw = resolved.width > 0U ? (1.0F / static_cast<float>(resolved.width)) : 0.0F;
        const float inv_sh = resolved.height > 0U ? (1.0F / static_cast<float>(resolved.height)) : 0.0F;
        const float u0 = static_cast<float>(src.left) * inv_sw;
        const float u1 = static_cast<float>(src.right) * inv_sw;
        const float v0 = static_cast<float>(src.top) * inv_sh;
        const float v1 = static_cast<float>(src.bottom) * inv_sh;
        uv_out[i * 4U + 0U] = MeshUvF{.u = u0, .v = v0};
        uv_out[i * 4U + 1U] = MeshUvF{.u = u1, .v = v0};
        uv_out[i * 4U + 2U] = MeshUvF{.u = u1, .v = v1};
        uv_out[i * 4U + 3U] = MeshUvF{.u = u0, .v = v1};
    }
    SDL_UnmapGPUTransferBuffer(device, overlay_uv_transfer);

    out_ctx = OverlayAlphaContext{
        .pipeline = pipeline,
        .positions = overlay_quad_positions,
        .indices = overlay_quad_indices,
        .color = overlay_quad_color,
        .vertex_colors = overlay_quad_vertex_colors,
        .normals = overlay_quad_normals,
        .uvs = overlay_quad_uvs,
        .clamp_nearest_sampler = overlay_clamp_nearest_sampler,
        .clamp_linear_sampler = overlay_clamp_linear_sampler,
        .target_width = target_width,
        .target_height = target_height,
    };
    out_uv_bytes = uv_bytes;
    return true;
}

bool SdlGpuHost::Impl::EnsureInternalMeshColorTexture(const SDL_GPUTextureFormat format,
    const std::uint32_t width, const std::uint32_t height,
    SDL_GPUTexture*& color_texture) noexcept
{
    color_texture = nullptr;
    if (format == SDL_GPU_TEXTUREFORMAT_INVALID || width == 0U || height == 0U)
        return false;
    if (internal_mesh_color_texture != nullptr && internal_mesh_color_format == format &&
        internal_mesh_color_width == width && internal_mesh_color_height == height)
    {
        color_texture = internal_mesh_color_texture;
        return true;
    }
    const SDL_GPUTextureUsageFlags usage = static_cast<SDL_GPUTextureUsageFlags>(
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (!SDL_GPUTextureSupportsFormat(device, format, SDL_GPU_TEXTURETYPE_2D, usage))
        return false;
    const SDL_GPUTextureCreateInfo info{
        .type = SDL_GPU_TEXTURETYPE_2D,
        .format = format,
        .usage = usage,
        .width = width,
        .height = height,
        .layer_count_or_depth = 1U,
        .num_levels = 1U,
        .sample_count = SDL_GPU_SAMPLECOUNT_1,
        .props = 0,
    };
    SDL_GPUTexture* created = SDL_CreateGPUTexture(device, &info);
    if (created == nullptr)
        return false;
    if (internal_mesh_color_texture != nullptr)
        SDL_ReleaseGPUTexture(device, internal_mesh_color_texture);
    internal_mesh_color_texture = created;
    internal_mesh_color_format = format;
    internal_mesh_color_width = width;
    internal_mesh_color_height = height;
    color_texture = created;
    return true;
}

bool SdlGpuHost::Impl::EnsureMeshDepthTexture(const std::uint32_t width,
    const std::uint32_t height, SDL_GPUTexture*& depth_texture) noexcept
{
    depth_texture = nullptr;
    if (mesh_depth_format == SDL_GPU_TEXTUREFORMAT_INVALID)
        return true;
    if (width == 0U || height == 0U)
        return false;

    if (mesh_depth_texture != nullptr && mesh_depth_width == width &&
        mesh_depth_height == height)
    {
        depth_texture = mesh_depth_texture;
        return true;
    }

    const SDL_GPUTextureCreateInfo depth_info{
        .type = SDL_GPU_TEXTURETYPE_2D,
        .format = mesh_depth_format,
        .usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET,
        .width = width,
        .height = height,
        .layer_count_or_depth = 1U,
        .num_levels = 1U,
        .sample_count = SDL_GPU_SAMPLECOUNT_1,
        .props = 0,
    };
    SDL_GPUTexture* created = SDL_CreateGPUTexture(device, &depth_info);
    if (created == nullptr)
        return false;

    // Create the replacement before releasing the old depth target so a failed
    // resize never leaves the host without a depth attachment.
    if (mesh_depth_texture != nullptr)
        SDL_ReleaseGPUTexture(device, mesh_depth_texture);
    mesh_depth_texture = created;
    mesh_depth_width = width;
    mesh_depth_height = height;
    depth_texture = created;
    return true;
}

SDL_GPUTransferBuffer* SdlGpuHost::Impl::EnsureDynamicUploadTransferBuffer(
    const std::uint32_t required_bytes) noexcept
{
    if (device == nullptr || required_bytes == 0U)
        return nullptr;
    if (dynamic_upload_transfer != nullptr &&
        dynamic_upload_transfer_capacity >= required_bytes)
    {
        return dynamic_upload_transfer;
    }

    constexpr std::uint64_t kMaxCapacity =
        std::numeric_limits<std::uint32_t>::max();
    std::uint64_t target_capacity = static_cast<std::uint64_t>(required_bytes);
    if (dynamic_upload_transfer_capacity > 0U)
    {
        const std::uint64_t doubled =
            static_cast<std::uint64_t>(dynamic_upload_transfer_capacity) * 2ULL;
        target_capacity = std::max(target_capacity, doubled);
    }
    std::uint32_t created_capacity = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(target_capacity, kMaxCapacity));

    SDL_GPUTransferBufferCreateInfo transfer_info{
        .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
        .size = created_capacity,
        .props = 0,
    };
    SDL_GPUTransferBuffer* created =
        SDL_CreateGPUTransferBuffer(device, &transfer_info);
    if (created == nullptr && created_capacity > required_bytes)
    {
        created_capacity = required_bytes;
        transfer_info.size = created_capacity;
        created = SDL_CreateGPUTransferBuffer(device, &transfer_info);
    }
    if (created == nullptr)
        return nullptr;

    // Create the replacement before releasing the old buffer so a failed growth leaves the
    // previous buffer intact. SDL3 GPU defers reclamation until submitted copies finish.
    if (dynamic_upload_transfer != nullptr)
        SDL_ReleaseGPUTransferBuffer(device, dynamic_upload_transfer);
    dynamic_upload_transfer = created;
    dynamic_upload_transfer_capacity = created_capacity;
    return dynamic_upload_transfer;
}

std::expected<void, std::string> SdlGpuHost::Impl::EnsureMeshPipelines(
    const SDL_GPUTextureFormat target_format, const bool need_fill,
    const bool need_wireframe, const bool need_color_transfer)
{
    if (target_format == SDL_GPU_TEXTUREFORMAT_INVALID)
        return std::unexpected("render mesh target format is invalid");

    const bool same_format = mesh_pipeline_format == target_format;
    const bool create_fill = need_fill && (!same_format || mesh_fill_pipeline == nullptr);
    const bool create_wireframe =
        need_wireframe && (!same_format || mesh_wireframe_pipeline == nullptr);
    const bool create_color_buffer = mesh_color_buffer == nullptr;
    const bool create_color_transfer =
        need_color_transfer && mesh_color_transfer == nullptr;
    if (!create_fill && !create_wireframe && !create_color_buffer &&
        !create_color_transfer)
        return {};

    constexpr std::size_t color_buffer_bytes =
        runtime::kMaximumRenderMeshDrawsPerFrame * sizeof(MeshColorRgbF);
    static_assert(color_buffer_bytes <= std::numeric_limits<std::uint32_t>::max());

    SDL_GPUBuffer* new_color_buffer = nullptr;
    if (create_color_buffer)
    {
        const SDL_GPUBufferCreateInfo color_buffer_info{
            .usage = SDL_GPU_BUFFERUSAGE_VERTEX,
            .size = static_cast<std::uint32_t>(color_buffer_bytes),
            .props = 0,
        };
        new_color_buffer = SDL_CreateGPUBuffer(device, &color_buffer_info);
        if (new_color_buffer == nullptr)
            return std::unexpected(SdlError("render mesh color buffer create"));
    }
    BufferGuard color_guard(device, new_color_buffer);

    SDL_GPUTransferBuffer* new_color_transfer = nullptr;
    if (create_color_transfer)
    {
        const SDL_GPUTransferBufferCreateInfo transfer_info{
            .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
            .size = static_cast<std::uint32_t>(color_buffer_bytes),
            .props = 0,
        };
        new_color_transfer = SDL_CreateGPUTransferBuffer(device, &transfer_info);
        if (new_color_transfer == nullptr)
        {
            return std::unexpected(
                SdlError("render mesh color transfer-buffer create"));
        }
    }
    TransferBufferGuard color_transfer_guard(device, new_color_transfer);

    SDL_GPUGraphicsPipeline* new_fill = nullptr;
    SDL_GPUGraphicsPipeline* new_wireframe = nullptr;
    if (create_fill || create_wireframe)
    {
        auto created_vertex_shader = CreateMeshShader(device, true);
        if (!created_vertex_shader)
            return std::unexpected(std::move(created_vertex_shader.error()));
        ShaderGuard vertex_guard(device, *created_vertex_shader);

        auto created_fragment_shader = CreateMeshShader(device, false);
        if (!created_fragment_shader)
            return std::unexpected(std::move(created_fragment_shader.error()));
        ShaderGuard fragment_guard(device, *created_fragment_shader);

        if (create_fill)
        {
            new_fill = CreateMeshPipeline(device, *created_vertex_shader,
                *created_fragment_shader, target_format, mesh_depth_format,
                SDL_GPU_FILLMODE_FILL, false);
            if (new_fill == nullptr)
                return std::unexpected(SdlError("render mesh fill pipeline create"));
        }
        PipelineGuard fill_guard(device, new_fill);

        if (create_wireframe)
        {
            new_wireframe = CreateMeshPipeline(device, *created_vertex_shader,
                *created_fragment_shader, target_format, mesh_depth_format,
                SDL_GPU_FILLMODE_LINE, false);
            if (new_wireframe == nullptr)
                return std::unexpected(SdlError("render mesh wireframe pipeline create"));
        }
        PipelineGuard wireframe_guard(device, new_wireframe);

        // Textured fill pipelines (DXIL only). Fail-soft: if the backend does not
        // support DXIL or creation fails, textured pipelines remain null and
        // draws fall back cleanly.
        SDL_GPUGraphicsPipeline* new_textured = nullptr;
        SDL_GPUGraphicsPipeline* new_textured_alpha_blend = nullptr;
        SDL_GPUGraphicsPipeline* new_textured_additive = nullptr;
        SDL_GPUGraphicsPipeline* new_textured_subtractive = nullptr;
        if (create_fill)
        {
            SDL_GPUShader* textured_vertex = CreateTexturedMeshShader(device, true);
            SDL_GPUShader* textured_fragment = CreateTexturedMeshShader(device, false);
            if (textured_vertex != nullptr && textured_fragment != nullptr)
            {
                new_textured = CreateMeshPipeline(device, textured_vertex,
                    textured_fragment, target_format, mesh_depth_format,
                    SDL_GPU_FILLMODE_FILL, true,
                    runtime::RenderMeshBlendMode::OpaqueCutout);
                new_textured_alpha_blend = CreateMeshPipeline(device, textured_vertex,
                    textured_fragment, target_format, mesh_depth_format,
                    SDL_GPU_FILLMODE_FILL, true,
                    runtime::RenderMeshBlendMode::AlphaBlend);
                new_textured_additive = CreateMeshPipeline(device, textured_vertex,
                    textured_fragment, target_format, mesh_depth_format,
                    SDL_GPU_FILLMODE_FILL, true,
                    runtime::RenderMeshBlendMode::Additive);
                new_textured_subtractive = CreateMeshPipeline(device, textured_vertex,
                    textured_fragment, target_format, mesh_depth_format,
                    SDL_GPU_FILLMODE_FILL, true,
                    runtime::RenderMeshBlendMode::Subtractive);
            }
            if (textured_vertex != nullptr)
                SDL_ReleaseGPUShader(device, textured_vertex);
            if (textured_fragment != nullptr)
                SDL_ReleaseGPUShader(device, textured_fragment);
        }
        PipelineGuard textured_guard(device, new_textured);
        PipelineGuard textured_alpha_blend_guard(device, new_textured_alpha_blend);
        PipelineGuard textured_additive_guard(device, new_textured_additive);
        PipelineGuard textured_subtractive_guard(device, new_textured_subtractive);

        if (mesh_sampler == nullptr)
        {
            const SDL_GPUSamplerCreateInfo sampler_info{
                .min_filter = SDL_GPU_FILTER_LINEAR,
                .mag_filter = SDL_GPU_FILTER_LINEAR,
                .mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR,
                .address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT,
                .address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT,
                .address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT,
                // A zero-initialized upper clamp forces every sample to the
                // base image. The texture view clamps partial chains again.
                .max_lod = static_cast<float>(runtime::kMaximumRenderTextureMipCount - 1U),
            };
            mesh_sampler = SDL_CreateGPUSampler(device, &sampler_info);
            auto clamp_info = sampler_info;
            clamp_info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            clamp_info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            clamp_info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            if (mesh_sampler != nullptr && mesh_clamp_sampler == nullptr)
                mesh_clamp_sampler = SDL_CreateGPUSampler(device, &clamp_info);
            // Grazing views can cover many texels along only one axis.
            // Limit filtering to supplied chains and keep the ordinary
            // trilinear sampler as a fallback if the backend declines it.
            if (mesh_sampler && driver == "direct3d12")
            {
                auto filtered = sampler_info;
                filtered.enable_anisotropy = true;
                filtered.max_anisotropy = 4.0F;
                mesh_mip_sampler = SDL_CreateGPUSampler(device, &filtered);
                auto aniso = sampler_info;
                aniso.enable_anisotropy = true;
                aniso.max_anisotropy = 8.0F;
                mesh_aniso_sampler = SDL_CreateGPUSampler(device, &aniso);
                if (mesh_clamp_sampler != nullptr)
                {
                    auto filtered_clamp = clamp_info;
                    filtered_clamp.enable_anisotropy = true;
                    filtered_clamp.max_anisotropy = 4.0F;
                    mesh_clamp_mip_sampler = SDL_CreateGPUSampler(device, &filtered_clamp);
                    auto aniso_clamp = clamp_info;
                    aniso_clamp.enable_anisotropy = true;
                    aniso_clamp.max_anisotropy = 8.0F;
                    mesh_clamp_aniso_sampler = SDL_CreateGPUSampler(device, &aniso_clamp);
                }
            }
        }

        if (!same_format && (mesh_fill_pipeline != nullptr ||
                                mesh_wireframe_pipeline != nullptr ||
                                mesh_textured_pipeline != nullptr ||
                                mesh_textured_alpha_blend_pipeline != nullptr ||
                                mesh_textured_additive_pipeline != nullptr ||
                                mesh_textured_subtractive_pipeline != nullptr))
        {
            if (!SDL_WaitForGPUIdle(device))
                return std::unexpected(SdlError("render mesh pipeline format transition idle wait"));
            if (mesh_fill_pipeline != nullptr)
                SDL_ReleaseGPUGraphicsPipeline(device, mesh_fill_pipeline);
            if (mesh_wireframe_pipeline != nullptr)
                SDL_ReleaseGPUGraphicsPipeline(device, mesh_wireframe_pipeline);
            if (mesh_textured_pipeline != nullptr)
                SDL_ReleaseGPUGraphicsPipeline(device, mesh_textured_pipeline);
            if (mesh_textured_alpha_blend_pipeline != nullptr)
                SDL_ReleaseGPUGraphicsPipeline(device, mesh_textured_alpha_blend_pipeline);
            if (mesh_textured_additive_pipeline != nullptr)
                SDL_ReleaseGPUGraphicsPipeline(device, mesh_textured_additive_pipeline);
            if (mesh_textured_subtractive_pipeline != nullptr)
                SDL_ReleaseGPUGraphicsPipeline(device, mesh_textured_subtractive_pipeline);
            mesh_fill_pipeline = nullptr;
            mesh_wireframe_pipeline = nullptr;
            mesh_textured_pipeline = nullptr;
            mesh_textured_alpha_blend_pipeline = nullptr;
            mesh_textured_additive_pipeline = nullptr;
            mesh_textured_subtractive_pipeline = nullptr;
        }

        if (new_fill != nullptr)
        {
            mesh_fill_pipeline = new_fill;
            fill_guard.Dismiss();
        }
        if (new_wireframe != nullptr)
        {
            mesh_wireframe_pipeline = new_wireframe;
            wireframe_guard.Dismiss();
        }
        if (new_textured != nullptr)
        {
            mesh_textured_pipeline = new_textured;
            textured_guard.Dismiss();
        }
        if (new_textured_alpha_blend != nullptr)
        {
            mesh_textured_alpha_blend_pipeline = new_textured_alpha_blend;
            textured_alpha_blend_guard.Dismiss();
        }
        if (new_textured_additive != nullptr)
        {
            mesh_textured_additive_pipeline = new_textured_additive;
            textured_additive_guard.Dismiss();
        }
        if (new_textured_subtractive != nullptr)
        {
            mesh_textured_subtractive_pipeline = new_textured_subtractive;
            textured_subtractive_guard.Dismiss();
        }
        mesh_pipeline_format = target_format;
    }

    if (new_color_buffer != nullptr)
    {
        mesh_color_buffer = new_color_buffer;
        color_guard.Dismiss();
    }
    if (new_color_transfer != nullptr)
    {
        mesh_color_transfer = new_color_transfer;
        color_transfer_guard.Dismiss();
    }
    return {};
}

bool ResolveHeadlessPolicy(const char* const value) noexcept
{
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

bool ReadHeadlessPolicyFromEnvironment() noexcept
{
    return ResolveHeadlessPolicy(SDL_getenv(kHeadlessEnvironmentVariable));
}

std::expected<SdlGpuHost, std::string> SdlGpuHost::Create(
    const SdlPlatformService& platform, const bool debug_device,
    const runtime::RenderTexturePoolConfig texture_config,
    const runtime::RenderMeshPoolConfig mesh_config,
    const SdlGpuWindowIdentity window_identity,
    const SdlGpuPresentationMode presentation_mode)
{
    if (!platform.ready())
        return std::unexpected("SDL platform service is not ready");
    if (window_identity != SdlGpuWindowIdentity::NativeRuntime &&
        window_identity != SdlGpuWindowIdentity::DeveloperDiagnostics)
        return std::unexpected("SDL/GPU window identity is invalid");
    if (presentation_mode != SdlGpuPresentationMode::Windowed &&
        presentation_mode != SdlGpuPresentationMode::HeadlessOffscreen)
        return std::unexpected("SDL/GPU presentation mode is invalid");

    const bool headless =
        (presentation_mode == SdlGpuPresentationMode::HeadlessOffscreen) ||
        ReadHeadlessPolicyFromEnvironment();

    auto created_pool = runtime::RenderTexturePool::Create(texture_config);
    if (!created_pool)
        return std::unexpected(PoolError("render texture pool creation", created_pool.error()));

    auto created_mesh_pool = runtime::RenderMeshPool::Create(mesh_config);
    if (!created_mesh_pool)
        return std::unexpected(PoolError("render mesh pool creation", created_mesh_pool.error()));

    std::unique_ptr<Impl> impl;
    try
    {
        impl = std::make_unique<Impl>(
            std::move(*created_pool), std::move(*created_mesh_pool));
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected("render backend table allocation failed");
    }

    impl->headless = headless;
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
        return std::unexpected(SdlError("SDL_InitSubSystem(video)"));
    impl->subsystems_initialized = true;

    const char* const window_title =
        window_identity == SdlGpuWindowIdentity::DeveloperDiagnostics
            ? "OpenOmega - DEVELOPER DIAGNOSTICS"
            : "OpenOmega - native runtime";
    const SDL_WindowFlags window_flags = headless
        ? (SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY)
        : (SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    impl->window = SDL_CreateWindow(window_title, 1280, 720, window_flags);
    if (impl->window == nullptr)
        return std::unexpected(SdlError("SDL_CreateWindow"));

    constexpr SDL_GPUShaderFormat shader_formats = static_cast<SDL_GPUShaderFormat>(
        SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL);
    impl->device = SDL_CreateGPUDevice(shader_formats, debug_device, nullptr);
    if (impl->device == nullptr)
        return std::unexpected(SdlError("SDL_CreateGPUDevice"));
    if (headless)
    {
        constexpr SDL_GPUTextureFormat kHeadlessColorFormat =
            SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        constexpr SDL_GPUTextureUsageFlags kHeadlessColorUsage =
            SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        if (!SDL_GPUTextureSupportsFormat(
                impl->device, kHeadlessColorFormat, SDL_GPU_TEXTURETYPE_2D,
                kHeadlessColorUsage))
        {
            return std::unexpected(
                "SDL GPU headless offscreen RGBA8 color target format is unsupported");
        }
        const SDL_GPUTextureCreateInfo headless_color_info{
            .type = SDL_GPU_TEXTURETYPE_2D,
            .format = kHeadlessColorFormat,
            .usage = kHeadlessColorUsage,
            .width = 1280U,
            .height = 720U,
            .layer_count_or_depth = 1U,
            .num_levels = 1U,
            .sample_count = SDL_GPU_SAMPLECOUNT_1,
            .props = 0,
        };
        impl->headless_color_texture =
            SDL_CreateGPUTexture(impl->device, &headless_color_info);
        if (impl->headless_color_texture == nullptr)
            return std::unexpected(SdlError("SDL_CreateGPUTexture(headless)"));
        impl->window_claimed = false;
    }
    else
    {
        if (!SDL_ClaimWindowForGPUDevice(impl->device, impl->window))
            return std::unexpected(SdlError("SDL_ClaimWindowForGPUDevice"));
        impl->window_claimed = true;
    }

    // Resolved once at device creation so pipelines and depth targets always agree.
    impl->mesh_depth_format = ResolveMeshDepthFormat(impl->device);

    const char* driver = SDL_GetGPUDeviceDriver(impl->device);
    impl->driver = driver != nullptr ? driver : "unknown";
    return SdlGpuHost(std::move(impl));
}

SdlGpuHost::SdlGpuHost(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl))
{
}

SdlGpuHost::~SdlGpuHost() = default;
SdlGpuHost::SdlGpuHost(SdlGpuHost&&) noexcept = default;

std::expected<runtime::RenderTextureHandle, std::string> SdlGpuHost::UploadRgba8Texture(
    const runtime::Rgba8TextureUploadView upload)
{
    try
    {
        auto reservation = impl_->texture_pool.Reserve(upload);
        if (!reservation)
            return std::unexpected(PoolError("render texture reserve", reservation.error()));
        ReservationRollbackGuard reservation_guard(impl_->texture_pool, *reservation);

        const std::uint32_t slot_index = reservation->handle.slot_index;
        if (slot_index >= impl_->texture_slots.size() ||
            impl_->texture_slots[slot_index] != nullptr)
        {
            return std::unexpected("render texture backend slot invariant failed");
        }
        // Pack the whole chain into one copy pass. D3D12 can copy directly
        // from a 512-byte-aligned offset with a 256-byte-aligned row pitch.
        // Padding is transient, never included in resident pixel accounting.
        struct PlaneCopy
        {
            std::uint32_t offset;
            std::uint32_t pitch;
        };
        std::array<PlaneCopy, runtime::kMaximumRenderTextureMipCount> copies{};
        const auto level_at = [&](std::uint32_t i) noexcept {
            return i == 0U
                ? runtime::Rgba8TextureMipView{upload.width, upload.height, upload.pixels}
                : upload.lower_levels[i - 1U];
        };
        constexpr std::uint64_t max_transfer = std::numeric_limits<std::uint32_t>::max();
        std::uint64_t transfer_bytes = 0U;
        for (std::uint32_t i = 0U; i < reservation->mip_count; ++i)
        {
            const auto image = level_at(i);
            const std::uint64_t row = 4ULL * image.width;
            const auto pitch = reservation->mip_count > 1U ? (row + 255ULL) & ~255ULL : row;
            const auto start = (transfer_bytes + 511ULL) & ~511ULL;
            if (start > max_transfer || pitch > (max_transfer - start) / image.height)
                return std::unexpected("render texture upload exceeds the SDL transfer-buffer size limit");
            copies[i] = {static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(pitch)};
            transfer_bytes = start + pitch * image.height;
        }

        const SDL_GPUTextureCreateInfo texture_info{
            .type = SDL_GPU_TEXTURETYPE_2D,
            .format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
            .usage = SDL_GPU_TEXTUREUSAGE_SAMPLER,
            .width = reservation->width,
            .height = reservation->height,
            .layer_count_or_depth = 1,
            .num_levels = reservation->mip_count,
            .sample_count = SDL_GPU_SAMPLECOUNT_1,
            .props = 0,
        };
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(impl_->device, &texture_info);
        if (texture == nullptr)
            return std::unexpected(SdlError("render texture create"));
        TextureGuard texture_guard(impl_->device, texture);

        const SDL_GPUTransferBufferCreateInfo transfer_info{
            .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
            .size = static_cast<std::uint32_t>(transfer_bytes),
            .props = 0,
        };
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(impl_->device, &transfer_info);
        if (transfer == nullptr)
            return std::unexpected(SdlError("render texture transfer-buffer create"));
        TransferBufferGuard transfer_guard(impl_->device, transfer);

        void* mapped = SDL_MapGPUTransferBuffer(impl_->device, transfer, false);
        if (mapped == nullptr)
            return std::unexpected(SdlError("render texture transfer-buffer map"));
        for (std::uint32_t i = 0U; i < reservation->mip_count; ++i)
        {
            const auto image = level_at(i);
            auto* const dst = static_cast<std::byte*>(mapped) + copies[i].offset;
            const auto row = static_cast<std::size_t>(image.width) * 4U;
            if (row == copies[i].pitch)
                std::memcpy(dst, image.pixels.data(), image.pixels.size());
            else
                for (std::size_t y = 0U; y < image.height; ++y)
                    std::memcpy(dst + y * copies[i].pitch, image.pixels.data() + y * row, row);
        }
        SDL_UnmapGPUTransferBuffer(impl_->device, transfer);

        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(impl_->device);
        if (commands == nullptr)
            return std::unexpected(SdlError("render texture command-buffer acquire"));
        CommandBufferGuard command_guard(commands);

        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        if (copy == nullptr)
        {
            std::string error = SdlError("render texture copy-pass begin");
            if (!command_guard.Cancel())
                error += "; " + SdlError("render texture command-buffer cancel");
            return std::unexpected(std::move(error));
        }

        for (std::uint32_t i = 0U; i < reservation->mip_count; ++i)
        {
            const auto image = level_at(i);
            const SDL_GPUTextureTransferInfo source{
                .transfer_buffer = transfer,
                .offset = copies[i].offset,
                .pixels_per_row = copies[i].pitch / 4U,
                .rows_per_layer = image.height,
            };
            const SDL_GPUTextureRegion destination{
                .texture = texture,
                .mip_level = i,
                .layer = 0, .x = 0, .y = 0, .z = 0,
                .w = image.width, .h = image.height, .d = 1,
            };
            SDL_UploadToGPUTexture(copy, &source, &destination, false);
        }
        SDL_EndGPUCopyPass(copy);
        if (!command_guard.Submit())
            return std::unexpected(SdlError("render texture command-buffer submit"));

        auto published = impl_->texture_pool.Publish(*reservation);
        if (!published)
        {
            std::string error = PoolError("render texture publish", published.error());
            if (auto idle = WaitForIdle(); !idle)
                error += "; " + idle.error();
            return std::unexpected(std::move(error));
        }

        impl_->texture_slots[slot_index] = texture;
        texture_guard.Dismiss();
        reservation_guard.Dismiss();
        SaturatingIncrement(impl_->successful_uploads);
        SaturatingAdd(impl_->successful_upload_logical_bytes, reservation->logical_bytes);
        return *published;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected("render texture upload error allocation failed");
    }
    catch (...)
    {
        return std::unexpected("render texture upload failed unexpectedly");
    }
}

std::expected<void, std::string> SdlGpuHost::UpdateRgba8Texture(
    const runtime::RenderTextureHandle& handle,
    const runtime::Rgba8TextureUploadView upload)
{
    try
    {
        auto metadata = impl_->texture_pool.Get(handle);
        if (!metadata)
        {
            if (!IsDefaultHandle(handle))
                SaturatingIncrement(impl_->rejected_nondefault_texture_handles);
            return std::unexpected(PoolError("render texture resolve for update", metadata.error()));
        }

        const std::uint32_t slot_index = metadata->handle.slot_index;
        if (slot_index >= impl_->texture_slots.size() ||
            impl_->texture_slots[slot_index] == nullptr)
        {
            SaturatingIncrement(impl_->rejected_nondefault_texture_handles);
            return std::unexpected("render texture backend slot invariant failed during update");
        }
        if (metadata->mip_count != 1U || !upload.lower_levels.empty() ||
            upload.width != metadata->width || upload.height != metadata->height ||
            upload.pixels.size() != metadata->logical_bytes)
        {
            return std::unexpected("render texture update view does not match resident metadata");
        }
        if (upload.pixels.size() > std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected(
                "render texture update exceeds the SDL transfer-buffer size limit");
        }

        SDL_GPUTransferBuffer* transfer = impl_->EnsureDynamicUploadTransferBuffer(
            static_cast<std::uint32_t>(upload.pixels.size()));
        if (transfer == nullptr)
        {
            return std::unexpected(
                SdlError("render texture update transfer-buffer create"));
        }

        void* mapped = SDL_MapGPUTransferBuffer(impl_->device, transfer, true);
        if (mapped == nullptr)
            return std::unexpected(SdlError("render texture update transfer-buffer map"));
        std::memcpy(mapped, upload.pixels.data(), upload.pixels.size());
        SDL_UnmapGPUTransferBuffer(impl_->device, transfer);

        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(impl_->device);
        if (commands == nullptr)
            return std::unexpected(SdlError("render texture update command-buffer acquire"));
        CommandBufferGuard command_guard(commands);

        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        if (copy == nullptr)
        {
            std::string error = SdlError("render texture update copy-pass begin");
            if (!command_guard.Cancel())
                error += "; " + SdlError("render texture update command-buffer cancel");
            return std::unexpected(std::move(error));
        }

        const SDL_GPUTextureTransferInfo source{
            .transfer_buffer = transfer,
            .offset = 0,
            .pixels_per_row = metadata->width,
            .rows_per_layer = metadata->height,
        };
        const SDL_GPUTextureRegion destination{
            .texture = impl_->texture_slots[slot_index],
            .mip_level = 0,
            .layer = 0,
            .x = 0,
            .y = 0,
            .z = 0,
            .w = metadata->width,
            .h = metadata->height,
            .d = 1,
        };
        SDL_UploadToGPUTexture(copy, &source, &destination, true);
        SDL_EndGPUCopyPass(copy);
        if (!command_guard.Submit())
            return std::unexpected(SdlError("render texture update command-buffer submit"));

        SaturatingIncrement(impl_->successful_updates);
        SaturatingAdd(impl_->successful_update_logical_bytes, metadata->logical_bytes);
        return {};
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected("render texture update error allocation failed");
    }
    catch (...)
    {
        return std::unexpected("render texture update failed unexpectedly");
    }
}

std::expected<void, std::string> SdlGpuHost::ReleaseTexture(
    const runtime::RenderTextureHandle& handle)
{
    return detail::InvokeSdlGpuExceptionBoundary(
        detail::kReleaseTextureExceptionMessages,
        [this, &handle]() -> std::expected<void, std::string>
        {
            auto metadata = impl_->texture_pool.Get(handle);
            if (!metadata)
            {
                if (!IsDefaultHandle(handle))
                    SaturatingIncrement(impl_->rejected_nondefault_texture_handles);
                return std::unexpected(
                    PoolError("render texture resolve for release", metadata.error()));
            }

            const std::uint32_t slot_index = metadata->handle.slot_index;
            if (slot_index >= impl_->texture_slots.size() ||
                impl_->texture_slots[slot_index] == nullptr)
            {
                SaturatingIncrement(impl_->rejected_nondefault_texture_handles);
                return std::unexpected(
                    "render texture backend slot invariant failed during release");
            }

            auto idle = WaitForIdle();
            if (!idle)
                return idle;

            auto released = impl_->texture_pool.Release(handle);
            if (!released)
                return std::unexpected(PoolError("render texture release", released.error()));

            SDL_ReleaseGPUTexture(impl_->device, impl_->texture_slots[slot_index]);
            impl_->texture_slots[slot_index] = nullptr;
            SaturatingIncrement(impl_->successful_releases);
            return {};
        });
}

std::expected<runtime::RenderMeshHandle, std::string> SdlGpuHost::UploadRenderMesh(
    const runtime::RenderMeshUploadView upload, const TexturedMeshLighting lighting)
{
    try
    {
        if (lighting == TexturedMeshLighting::VertexOnly && upload.vertex_colors.empty())
            return std::unexpected("vertex-only lighting requires a color stream");
        auto reservation = impl_->mesh_pool.Reserve(upload);
        if (!reservation)
            return std::unexpected(PoolError("render mesh reserve", reservation.error()));
        MeshReservationRollbackGuard reservation_guard(impl_->mesh_pool, *reservation);

        const std::uint32_t slot_index = reservation->handle.slot_index;
        if (slot_index >= impl_->mesh_slots.size())
            return std::unexpected("render mesh backend slot invariant failed");
        const MeshBackendSlot& existing = impl_->mesh_slots[slot_index];
        if (existing.positions != nullptr || existing.triangle_indices != nullptr ||
            existing.uvs != nullptr || existing.vertex_colors != nullptr ||
            existing.normals != nullptr || existing.position_count != 0U ||
            existing.triangle_index_count != 0U || existing.uv_count != 0U)
        {
            return std::unexpected("render mesh backend slot invariant failed");
        }

        constexpr std::uint64_t maximum_transfer_bytes =
            std::numeric_limits<std::uint32_t>::max();
        const std::uint64_t position_bytes =
            reservation->position_count * sizeof(asset::Float3IR);
        const std::uint64_t index_bytes =
            reservation->triangle_index_count * sizeof(std::uint32_t);
        // The slot-2 UV buffer (zero-filled when upload.uvs is empty), slot-3 vertex-color
        // buffer (uniform white {1, 1, 1} when upload.vertex_colors is empty), and slot-4 normal
        // buffer (zero-filled {0, 0, 0} when upload.normals is empty) are always sized from
        // position_count so every draw binds valid buffers matching its pipeline layout.
        const std::uint64_t uv_bytes = reservation->position_count * sizeof(MeshUvF);
        const std::uint64_t vertex_color_bytes =
            reservation->position_count * sizeof(asset::Float3IR);
        const std::uint64_t normal_bytes =
            reservation->position_count * sizeof(asset::Float3IR);
        if (position_bytes > maximum_transfer_bytes || index_bytes > maximum_transfer_bytes ||
            uv_bytes > maximum_transfer_bytes || vertex_color_bytes > maximum_transfer_bytes ||
            normal_bytes > maximum_transfer_bytes ||
            reservation->logical_bytes > maximum_transfer_bytes ||
            index_bytes > maximum_transfer_bytes - position_bytes ||
            uv_bytes > maximum_transfer_bytes - (position_bytes + index_bytes) ||
            vertex_color_bytes >
                maximum_transfer_bytes - (position_bytes + index_bytes + uv_bytes) ||
            normal_bytes > maximum_transfer_bytes -
                               (position_bytes + index_bytes + uv_bytes + vertex_color_bytes) ||
            reservation->position_count > std::numeric_limits<std::uint32_t>::max() ||
            reservation->triangle_index_count > std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected(
                "render mesh upload exceeds the SDL buffer size limit");
        }
        const std::uint64_t transfer_bytes =
            position_bytes + index_bytes + uv_bytes + vertex_color_bytes + normal_bytes;

        const SDL_GPUBufferCreateInfo position_info{
            .usage = SDL_GPU_BUFFERUSAGE_VERTEX,
            .size = static_cast<std::uint32_t>(position_bytes),
            .props = 0,
        };
        SDL_GPUBuffer* positions = SDL_CreateGPUBuffer(impl_->device, &position_info);
        if (positions == nullptr)
            return std::unexpected(SdlError("render mesh position buffer create"));
        BufferGuard position_guard(impl_->device, positions);

        const SDL_GPUBufferCreateInfo index_info{
            .usage = SDL_GPU_BUFFERUSAGE_INDEX,
            .size = static_cast<std::uint32_t>(index_bytes),
            .props = 0,
        };
        SDL_GPUBuffer* triangle_indices = SDL_CreateGPUBuffer(impl_->device, &index_info);
        if (triangle_indices == nullptr)
            return std::unexpected(SdlError("render mesh index buffer create"));
        BufferGuard index_guard(impl_->device, triangle_indices);

        const SDL_GPUBufferCreateInfo uv_info{
            .usage = SDL_GPU_BUFFERUSAGE_VERTEX,
            .size = static_cast<std::uint32_t>(uv_bytes),
            .props = 0,
        };
        SDL_GPUBuffer* uvs = SDL_CreateGPUBuffer(impl_->device, &uv_info);
        if (uvs == nullptr)
            return std::unexpected(SdlError("render mesh uv buffer create"));
        BufferGuard uv_guard(impl_->device, uvs);

        const SDL_GPUBufferCreateInfo vertex_color_info{
            .usage = SDL_GPU_BUFFERUSAGE_VERTEX,
            .size = static_cast<std::uint32_t>(vertex_color_bytes),
            .props = 0,
        };
        SDL_GPUBuffer* vertex_colors = SDL_CreateGPUBuffer(impl_->device, &vertex_color_info);
        if (vertex_colors == nullptr)
            return std::unexpected(SdlError("render mesh vertex-color buffer create"));
        BufferGuard vertex_color_guard(impl_->device, vertex_colors);

        const SDL_GPUBufferCreateInfo normal_info{
            .usage = SDL_GPU_BUFFERUSAGE_VERTEX,
            .size = static_cast<std::uint32_t>(normal_bytes),
            .props = 0,
        };
        SDL_GPUBuffer* normals = SDL_CreateGPUBuffer(impl_->device, &normal_info);
        if (normals == nullptr)
            return std::unexpected(SdlError("render mesh normal buffer create"));
        BufferGuard normal_guard(impl_->device, normals);

        const SDL_GPUTransferBufferCreateInfo transfer_info{
            .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
            .size = static_cast<std::uint32_t>(transfer_bytes),
            .props = 0,
        };
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(impl_->device, &transfer_info);
        if (transfer == nullptr)
            return std::unexpected(SdlError("render mesh transfer-buffer create"));
        TransferBufferGuard transfer_guard(impl_->device, transfer);

        void* mapped = SDL_MapGPUTransferBuffer(impl_->device, transfer, false);
        if (mapped == nullptr)
            return std::unexpected(SdlError("render mesh transfer-buffer map"));
        std::memcpy(mapped, upload.positions.data(), static_cast<std::size_t>(position_bytes));
        std::memcpy(static_cast<std::byte*>(mapped) +
                static_cast<std::size_t>(position_bytes),
            upload.triangle_indices.data(), static_cast<std::size_t>(index_bytes));
        std::byte* const uv_staging = static_cast<std::byte*>(mapped) +
            static_cast<std::size_t>(position_bytes) + static_cast<std::size_t>(index_bytes);
        if (upload.uvs.empty())
            std::memset(uv_staging, 0, static_cast<std::size_t>(uv_bytes));
        else
            std::memcpy(uv_staging, upload.uvs.data(), static_cast<std::size_t>(uv_bytes));
        std::byte* const vertex_color_staging =
            uv_staging + static_cast<std::size_t>(uv_bytes);
        if (upload.vertex_colors.empty())
        {
            constexpr asset::Float3IR kWhite{.x = 1.0F, .y = 1.0F, .z = 1.0F};
            for (std::size_t i = 0U;
                 i < static_cast<std::size_t>(reservation->position_count); ++i)
            {
                std::memcpy(vertex_color_staging + i * sizeof(asset::Float3IR), &kWhite,
                    sizeof(asset::Float3IR));
            }
        }
        else
        {
            std::memcpy(vertex_color_staging, upload.vertex_colors.data(),
                static_cast<std::size_t>(vertex_color_bytes));
        }
        std::byte* const normal_staging =
            vertex_color_staging + static_cast<std::size_t>(vertex_color_bytes);
        if (upload.normals.empty())
            std::memset(normal_staging, 0, static_cast<std::size_t>(normal_bytes));
        else
            std::memcpy(normal_staging, upload.normals.data(),
                static_cast<std::size_t>(normal_bytes));
        SDL_UnmapGPUTransferBuffer(impl_->device, transfer);

        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(impl_->device);
        if (commands == nullptr)
            return std::unexpected(SdlError("render mesh command-buffer acquire"));
        CommandBufferGuard command_guard(commands);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        if (copy == nullptr)
        {
            std::string error = SdlError("render mesh copy-pass begin");
            if (!command_guard.Cancel())
                error += "; " + SdlError("render mesh command-buffer cancel");
            return std::unexpected(std::move(error));
        }

        const SDL_GPUTransferBufferLocation position_source{
            .transfer_buffer = transfer,
            .offset = 0U,
        };
        const SDL_GPUBufferRegion position_target{
            .buffer = positions,
            .offset = 0U,
            .size = static_cast<std::uint32_t>(position_bytes),
        };
        SDL_UploadToGPUBuffer(copy, &position_source, &position_target, false);
        const SDL_GPUTransferBufferLocation index_source{
            .transfer_buffer = transfer,
            .offset = static_cast<std::uint32_t>(position_bytes),
        };
        const SDL_GPUBufferRegion index_target{
            .buffer = triangle_indices,
            .offset = 0U,
            .size = static_cast<std::uint32_t>(index_bytes),
        };
        SDL_UploadToGPUBuffer(copy, &index_source, &index_target, false);
        const SDL_GPUTransferBufferLocation uv_source{
            .transfer_buffer = transfer,
            .offset = static_cast<std::uint32_t>(position_bytes + index_bytes),
        };
        const SDL_GPUBufferRegion uv_target{
            .buffer = uvs,
            .offset = 0U,
            .size = static_cast<std::uint32_t>(uv_bytes),
        };
        SDL_UploadToGPUBuffer(copy, &uv_source, &uv_target, false);
        const SDL_GPUTransferBufferLocation vertex_color_source{
            .transfer_buffer = transfer,
            .offset = static_cast<std::uint32_t>(position_bytes + index_bytes + uv_bytes),
        };
        const SDL_GPUBufferRegion vertex_color_target{
            .buffer = vertex_colors,
            .offset = 0U,
            .size = static_cast<std::uint32_t>(vertex_color_bytes),
        };
        SDL_UploadToGPUBuffer(copy, &vertex_color_source, &vertex_color_target, false);
        const SDL_GPUTransferBufferLocation normal_source{
            .transfer_buffer = transfer,
            .offset = static_cast<std::uint32_t>(
                position_bytes + index_bytes + uv_bytes + vertex_color_bytes),
        };
        const SDL_GPUBufferRegion normal_target{
            .buffer = normals,
            .offset = 0U,
            .size = static_cast<std::uint32_t>(normal_bytes),
        };
        SDL_UploadToGPUBuffer(copy, &normal_source, &normal_target, false);
        SDL_EndGPUCopyPass(copy);
        if (!command_guard.Submit())
            return std::unexpected(SdlError("render mesh command-buffer submit"));

        auto published = impl_->mesh_pool.Publish(*reservation);
        if (!published)
        {
            std::string error = PoolError("render mesh publish", published.error());
            if (auto idle = WaitForIdle(); !idle)
                error += "; " + idle.error();
            return std::unexpected(std::move(error));
        }

        impl_->mesh_slots[slot_index] = MeshBackendSlot{
            .positions = positions,
            .triangle_indices = triangle_indices,
            .uvs = uvs,
            .vertex_colors = vertex_colors,
            .normals = normals,
            .position_count = static_cast<std::uint32_t>(reservation->position_count),
            .triangle_index_count =
                static_cast<std::uint32_t>(reservation->triangle_index_count),
            .uv_count = static_cast<std::uint32_t>(reservation->uv_count),
            .lighting = lighting,
        };
        position_guard.Dismiss();
        index_guard.Dismiss();
        uv_guard.Dismiss();
        vertex_color_guard.Dismiss();
        normal_guard.Dismiss();
        reservation_guard.Dismiss();
        SaturatingIncrement(impl_->successful_mesh_uploads);
        SaturatingAdd(
            impl_->successful_mesh_upload_logical_bytes, reservation->logical_bytes);
        return *published;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected("render mesh upload error allocation failed");
    }
    catch (...)
    {
        return std::unexpected("render mesh upload failed unexpectedly");
    }
}

std::expected<runtime::RenderMeshHandle, std::string> SdlGpuHost::UploadRenderMesh(
    const asset::RenderMeshIR& mesh)
{
    return UploadRenderMesh(runtime::RenderMeshUploadView{
        .positions = mesh.positions,
        .triangle_indices = mesh.triangle_indices,
    });
}

std::expected<void, std::string> SdlGpuHost::UpdateRenderMeshVertices(
    const RenderMeshVertexUpdate& update)
{
    return UpdateRenderMeshVerticesBatch(
        std::span<const RenderMeshVertexUpdate>{&update, 1U});
}

std::expected<void, std::string> SdlGpuHost::UpdateRenderMeshVerticesBatch(
    const std::span<const RenderMeshVertexUpdate> updates)
{
    try
    {
        if (!impl_ || impl_->device == nullptr)
            return std::unexpected("render mesh vertex update GPU host is not initialized");
        if (updates.empty())
            return {};

        auto& resolved = impl_->mesh_vertex_update_scratch;
        resolved.clear();
        resolved.reserve(updates.size());

        constexpr std::uint64_t kMaxTransferBytes =
            std::numeric_limits<std::uint32_t>::max();
        std::uint64_t total_bytes = 0U;

        // Transactionally validate every entry before touching GPU buffers or submitting commands.
        for (const RenderMeshVertexUpdate& update : updates)
        {
            auto metadata = impl_->mesh_pool.Get(update.handle);
            if (!metadata)
            {
                if (!IsDefaultHandle(update.handle))
                    SaturatingIncrement(impl_->rejected_nondefault_mesh_handles);
                return std::unexpected(
                    PoolError("render mesh resolve for vertex update", metadata.error()));
            }

            const std::uint32_t slot_index = metadata->handle.slot_index;
            if (slot_index >= impl_->mesh_slots.size())
            {
                SaturatingIncrement(impl_->rejected_nondefault_mesh_handles);
                return std::unexpected(
                    "render mesh backend slot invariant failed during vertex update");
            }
            const MeshBackendSlot& mesh = impl_->mesh_slots[slot_index];
            if (mesh.positions == nullptr || mesh.triangle_indices == nullptr ||
                mesh.uvs == nullptr || mesh.vertex_colors == nullptr ||
                mesh.normals == nullptr || mesh.position_count == 0U ||
                mesh.position_count != metadata->position_count ||
                mesh.triangle_index_count != metadata->triangle_index_count ||
                mesh.uv_count != metadata->uv_count)
            {
                SaturatingIncrement(impl_->rejected_nondefault_mesh_handles);
                return std::unexpected(
                    "render mesh backend slot invariant failed during vertex update");
            }

            for (const ResolvedVertexUpdate& prior : resolved)
            {
                if (prior.positions_buffer == mesh.positions)
                {
                    return std::unexpected(
                        "render mesh vertex update batch contains duplicate mesh handle");
                }
            }

            const std::size_t expected_count = static_cast<std::size_t>(mesh.position_count);
            if (update.positions.size() != expected_count)
            {
                return std::unexpected(
                    "render mesh vertex update position count does not match resident mesh");
            }
            if (!update.uvs.empty() && update.uvs.size() != expected_count)
            {
                return std::unexpected(
                    "render mesh vertex update uv count does not match resident mesh");
            }
            if (!update.normals.empty() && update.normals.size() != expected_count)
            {
                return std::unexpected(
                    "render mesh vertex update normal count does not match resident mesh");
            }
            if (!update.vertex_colors.empty() && update.vertex_colors.size() != expected_count)
            {
                return std::unexpected(
                    "render mesh vertex update vertex-color count does not match resident mesh");
            }
            if (!AllFloat3Finite(update.positions))
            {
                return std::unexpected(
                    "render mesh vertex update contains non-finite position");
            }
            if (!AllUvFinite(update.uvs))
            {
                return std::unexpected(
                    "render mesh vertex update contains non-finite uv");
            }
            if (!AllFloat3Finite(update.normals))
            {
                return std::unexpected(
                    "render mesh vertex update contains non-finite normal");
            }
            if (!AllFloat3Finite(update.vertex_colors))
            {
                return std::unexpected(
                    "render mesh vertex update contains non-finite vertex color");
            }

            const std::uint64_t stream_bytes_u64 =
                static_cast<std::uint64_t>(mesh.position_count) * sizeof(asset::Float3IR);
            const std::uint64_t uv_bytes_u64 = update.uvs.empty()
                ? 0ULL
                : (static_cast<std::uint64_t>(mesh.position_count) * sizeof(MeshUvF));
            if (stream_bytes_u64 == 0U || stream_bytes_u64 > kMaxTransferBytes ||
                uv_bytes_u64 > kMaxTransferBytes)
            {
                return std::unexpected(
                    "render mesh vertex update exceeds the SDL transfer-buffer size limit");
            }
            const std::uint64_t float3_stream_count =
                1ULL + (update.normals.empty() ? 0ULL : 1ULL) +
                (update.vertex_colors.empty() ? 0ULL : 1ULL);
            const std::uint64_t float3_bytes = stream_bytes_u64 * float3_stream_count;
            if (float3_bytes > kMaxTransferBytes ||
                uv_bytes_u64 > kMaxTransferBytes - float3_bytes)
            {
                return std::unexpected(
                    "render mesh vertex update batch exceeds the SDL transfer-buffer size limit");
            }
            const std::uint64_t entry_bytes = float3_bytes + uv_bytes_u64;
            if (entry_bytes > kMaxTransferBytes ||
                entry_bytes > kMaxTransferBytes - total_bytes)
            {
                return std::unexpected(
                    "render mesh vertex update batch exceeds the SDL transfer-buffer size limit");
            }

            ResolvedVertexUpdate entry{};
            entry.positions_buffer = mesh.positions;
            entry.uvs_buffer = mesh.uvs;
            entry.normals_buffer = mesh.normals;
            entry.vertex_colors_buffer = mesh.vertex_colors;
            entry.stream_bytes = static_cast<std::uint32_t>(stream_bytes_u64);
            entry.uv_stream_bytes = static_cast<std::uint32_t>(uv_bytes_u64);
            entry.positions_offset = static_cast<std::uint32_t>(total_bytes);
            total_bytes += stream_bytes_u64;
            if (!update.uvs.empty())
            {
                entry.has_uvs = true;
                entry.uvs_offset = static_cast<std::uint32_t>(total_bytes);
                total_bytes += uv_bytes_u64;
            }
            if (!update.normals.empty())
            {
                entry.has_normals = true;
                entry.normals_offset = static_cast<std::uint32_t>(total_bytes);
                total_bytes += stream_bytes_u64;
            }
            if (!update.vertex_colors.empty())
            {
                entry.has_vertex_colors = true;
                entry.vertex_colors_offset = static_cast<std::uint32_t>(total_bytes);
                total_bytes += stream_bytes_u64;
            }
            resolved.push_back(entry);
        }

        SDL_GPUTransferBuffer* transfer =
            impl_->EnsureDynamicUploadTransferBuffer(static_cast<std::uint32_t>(total_bytes));
        if (transfer == nullptr)
        {
            return std::unexpected(
                SdlError("render mesh vertex update transfer-buffer create"));
        }

        void* mapped = SDL_MapGPUTransferBuffer(impl_->device, transfer, true);
        if (mapped == nullptr)
        {
            return std::unexpected(
                SdlError("render mesh vertex update transfer-buffer map"));
        }
        auto* const staging = static_cast<std::byte*>(mapped);
        for (std::size_t index = 0U; index < updates.size(); ++index)
        {
            const RenderMeshVertexUpdate& update = updates[index];
            const ResolvedVertexUpdate& entry = resolved[index];
            const std::size_t stream_bytes = static_cast<std::size_t>(entry.stream_bytes);
            std::memcpy(staging + static_cast<std::size_t>(entry.positions_offset),
                update.positions.data(), stream_bytes);
            if (entry.has_uvs)
            {
                std::memcpy(staging + static_cast<std::size_t>(entry.uvs_offset),
                    update.uvs.data(), static_cast<std::size_t>(entry.uv_stream_bytes));
            }
            if (entry.has_normals)
            {
                std::memcpy(staging + static_cast<std::size_t>(entry.normals_offset),
                    update.normals.data(), stream_bytes);
            }
            if (entry.has_vertex_colors)
            {
                std::memcpy(staging + static_cast<std::size_t>(entry.vertex_colors_offset),
                    update.vertex_colors.data(), stream_bytes);
            }
        }
        SDL_UnmapGPUTransferBuffer(impl_->device, transfer);

        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(impl_->device);
        if (commands == nullptr)
        {
            return std::unexpected(
                SdlError("render mesh vertex update command-buffer acquire"));
        }
        CommandBufferGuard command_guard(commands);

        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        if (copy == nullptr)
        {
            std::string error = SdlError("render mesh vertex update copy-pass begin");
            if (!command_guard.Cancel())
                error += "; " + SdlError("render mesh vertex update command-buffer cancel");
            return std::unexpected(std::move(error));
        }

        for (const ResolvedVertexUpdate& entry : resolved)
        {
            const SDL_GPUTransferBufferLocation pos_src{
                .transfer_buffer = transfer,
                .offset = entry.positions_offset,
            };
            const SDL_GPUBufferRegion pos_dst{
                .buffer = entry.positions_buffer,
                .offset = 0U,
                .size = entry.stream_bytes,
            };
            SDL_UploadToGPUBuffer(copy, &pos_src, &pos_dst, true);

            if (entry.has_uvs)
            {
                const SDL_GPUTransferBufferLocation uv_src{
                    .transfer_buffer = transfer,
                    .offset = entry.uvs_offset,
                };
                const SDL_GPUBufferRegion uv_dst{
                    .buffer = entry.uvs_buffer,
                    .offset = 0U,
                    .size = entry.uv_stream_bytes,
                };
                SDL_UploadToGPUBuffer(copy, &uv_src, &uv_dst, true);
            }

            if (entry.has_normals)
            {
                const SDL_GPUTransferBufferLocation norm_src{
                    .transfer_buffer = transfer,
                    .offset = entry.normals_offset,
                };
                const SDL_GPUBufferRegion norm_dst{
                    .buffer = entry.normals_buffer,
                    .offset = 0U,
                    .size = entry.stream_bytes,
                };
                SDL_UploadToGPUBuffer(copy, &norm_src, &norm_dst, true);
            }

            if (entry.has_vertex_colors)
            {
                const SDL_GPUTransferBufferLocation vc_src{
                    .transfer_buffer = transfer,
                    .offset = entry.vertex_colors_offset,
                };
                const SDL_GPUBufferRegion vc_dst{
                    .buffer = entry.vertex_colors_buffer,
                    .offset = 0U,
                    .size = entry.stream_bytes,
                };
                SDL_UploadToGPUBuffer(copy, &vc_src, &vc_dst, true);
            }
        }

        SDL_EndGPUCopyPass(copy);
        if (!command_guard.Submit())
        {
            return std::unexpected(
                SdlError("render mesh vertex update command-buffer submit"));
        }

        return {};
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected("render mesh vertex update error allocation failed");
    }
    catch (...)
    {
        return std::unexpected("render mesh vertex update failed unexpectedly");
    }
}

std::expected<void, std::string> SdlGpuHost::ReleaseRenderMesh(
    const runtime::RenderMeshHandle& handle)
{
    return detail::InvokeSdlGpuExceptionBoundary(
        detail::kReleaseMeshExceptionMessages,
        [this, &handle]() -> std::expected<void, std::string>
        {
            auto metadata = impl_->mesh_pool.Get(handle);
            if (!metadata)
            {
                if (!IsDefaultHandle(handle))
                    SaturatingIncrement(impl_->rejected_nondefault_mesh_handles);
                return std::unexpected(
                    PoolError("render mesh resolve for release", metadata.error()));
            }

            const std::uint32_t slot_index = metadata->handle.slot_index;
            if (slot_index >= impl_->mesh_slots.size())
            {
                SaturatingIncrement(impl_->rejected_nondefault_mesh_handles);
                return std::unexpected(
                    "render mesh backend slot invariant failed during release");
            }
            const MeshBackendSlot& mesh = impl_->mesh_slots[slot_index];
            if (mesh.positions == nullptr || mesh.triangle_indices == nullptr ||
                mesh.uvs == nullptr || mesh.vertex_colors == nullptr ||
                mesh.normals == nullptr ||
                mesh.position_count != metadata->position_count ||
                mesh.triangle_index_count != metadata->triangle_index_count ||
                mesh.uv_count != metadata->uv_count)
            {
                SaturatingIncrement(impl_->rejected_nondefault_mesh_handles);
                return std::unexpected(
                    "render mesh backend slot invariant failed during release");
            }

            auto idle = WaitForIdle();
            if (!idle)
                return idle;
            auto released = impl_->mesh_pool.Release(handle);
            if (!released)
                return std::unexpected(PoolError("render mesh release", released.error()));

            SDL_ReleaseGPUBuffer(impl_->device, mesh.positions);
            SDL_ReleaseGPUBuffer(impl_->device, mesh.triangle_indices);
            SDL_ReleaseGPUBuffer(impl_->device, mesh.uvs);
            SDL_ReleaseGPUBuffer(impl_->device, mesh.vertex_colors);
            SDL_ReleaseGPUBuffer(impl_->device, mesh.normals);
            impl_->mesh_slots[slot_index] = {};
            SaturatingIncrement(impl_->successful_mesh_releases);
            return {};
        });
}

std::expected<void, std::string> SdlGpuHost::WaitForIdle()
{
    return detail::InvokeSdlGpuExceptionBoundary(detail::kWaitForIdleExceptionMessages,
        [this]() -> std::expected<void, std::string>
        {
            if (!SDL_WaitForGPUIdle(impl_->device))
                return std::unexpected(SdlError("SDL_WaitForGPUIdle"));
            if (impl_->headless_in_flight_fence != nullptr)
            {
                SDL_GPUFence* fence_to_release =
                    std::exchange(impl_->headless_in_flight_fence, nullptr);
                SDL_ReleaseGPUFence(impl_->device, fence_to_release);
            }
            return {};
        });
}

bool SdlGpuHost::HasHeadlessFenceForTesting() const noexcept
{
    return impl_->headless_in_flight_fence != nullptr;
}

std::expected<std::array<runtime::RenderClearColorRgba8, 4U>, std::string>
SdlGpuHost::ReadbackClearForTesting(const runtime::RenderFramePacket& packet)
{
    try
    {
        if (!packet.draw_list.empty())
        {
            return std::unexpected("clear readback requires an empty draw list");
        }
        if (!packet.mesh_draw_list.empty())
            return std::unexpected("clear readback requires an empty mesh draw list");

        constexpr SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        constexpr std::uint32_t width = 2U;
        constexpr std::uint32_t height = 2U;
        constexpr std::size_t pixel_count =
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        constexpr std::size_t byte_count =
            pixel_count * sizeof(runtime::RenderClearColorRgba8);
        static_assert(byte_count == 16U);
        if (!SDL_GPUTextureSupportsFormat(impl_->device, format,
                SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET))
        {
            return std::unexpected(
                "offscreen clear readback RGBA8 color target is unsupported");
        }
        if (SDL_GPUTextureFormatTexelBlockSize(format) != 4U)
        {
            return std::unexpected(
                "offscreen clear readback RGBA8 texel size is not four bytes");
        }

        const SDL_FColor clear_color = ToSdlClearColor(packet.clear_color);

        const SDL_GPUTextureCreateInfo texture_info{
            .type = SDL_GPU_TEXTURETYPE_2D,
            .format = format,
            .usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
            .width = width,
            .height = height,
            .layer_count_or_depth = 1U,
            .num_levels = 1U,
            .sample_count = SDL_GPU_SAMPLECOUNT_1,
            .props = 0,
        };
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(impl_->device, &texture_info);
        if (texture == nullptr)
            return std::unexpected(SdlError("offscreen clear target create"));
        TextureGuard texture_guard(impl_->device, texture);

        const SDL_GPUTransferBufferCreateInfo transfer_info{
            .usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
            .size = static_cast<std::uint32_t>(byte_count),
            .props = 0,
        };
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(impl_->device, &transfer_info);
        if (transfer == nullptr)
        {
            return std::unexpected(
                SdlError("offscreen clear download transfer-buffer create"));
        }
        TransferBufferGuard transfer_guard(impl_->device, transfer);

        std::string post_acquire_error;
        post_acquire_error.reserve(kPostAcquireErrorCapacity);

        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(impl_->device);
        if (commands == nullptr)
        {
            SetSdlErrorBounded(
                post_acquire_error, "offscreen clear command-buffer acquire");
            return std::unexpected(std::move(post_acquire_error));
        }
        CommandBufferGuard command_guard(commands);

        if (!RecordClearPass(commands, texture, clear_color))
        {
            SetSdlErrorBounded(post_acquire_error, "offscreen clear render-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after offscreen render-pass failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }

        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        if (copy == nullptr)
        {
            SetSdlErrorBounded(post_acquire_error, "offscreen clear copy-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after offscreen copy-pass failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }

        const SDL_GPUTextureRegion source{
            .texture = texture,
            .mip_level = 0U,
            .layer = 0U,
            .x = 0U,
            .y = 0U,
            .z = 0U,
            .w = width,
            .h = height,
            .d = 1U,
        };
        const SDL_GPUTextureTransferInfo destination{
            .transfer_buffer = transfer,
            .offset = 0U,
            .pixels_per_row = 0U,
            .rows_per_layer = 0U,
        };
        SDL_DownloadFromGPUTexture(copy, &source, &destination);
        SDL_EndGPUCopyPass(copy);

        SDL_GPUFence* fence =
            SDL_SubmitGPUCommandBufferAndAcquireFence(command_guard.Take());
        if (fence == nullptr)
        {
            SetSdlErrorBounded(post_acquire_error,
                "offscreen clear command-buffer submit and fence acquire");
            return std::unexpected(std::move(post_acquire_error));
        }
        FenceGuard fence_guard(impl_->device, fence);

        SDL_GPUFence* fence_to_wait = fence;
        if (!SDL_WaitForGPUFences(impl_->device, true, &fence_to_wait, 1U))
        {
            SetSdlErrorBounded(post_acquire_error, "offscreen clear fence wait");
            return std::unexpected(std::move(post_acquire_error));
        }

        void* mapped = SDL_MapGPUTransferBuffer(impl_->device, transfer, false);
        if (mapped == nullptr)
        {
            SetSdlErrorBounded(
                post_acquire_error, "offscreen clear download transfer-buffer map");
            return std::unexpected(std::move(post_acquire_error));
        }
        TransferBufferMapGuard map_guard(impl_->device, transfer, mapped);

        const auto* bytes = static_cast<const std::byte*>(mapped);
        std::array<runtime::RenderClearColorRgba8, pixel_count> pixels{};
        for (std::size_t index = 0U; index < pixels.size(); ++index)
        {
            const std::size_t offset = index * 4U;
            pixels[index] = runtime::RenderClearColorRgba8{
                .red = std::to_integer<std::uint8_t>(bytes[offset + 0U]),
                .green = std::to_integer<std::uint8_t>(bytes[offset + 1U]),
                .blue = std::to_integer<std::uint8_t>(bytes[offset + 2U]),
                .alpha = std::to_integer<std::uint8_t>(bytes[offset + 3U]),
            };
        }
        return pixels;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected("offscreen clear readback error allocation failed");
    }
    catch (...)
    {
        return std::unexpected("offscreen clear readback failed unexpectedly");
    }
}

std::expected<std::array<runtime::RenderClearColorRgba8, 16U>, std::string>
SdlGpuHost::ReadbackBlitsForTesting(const runtime::RenderFramePacket& packet)
{
    try
    {
        if (!packet.mesh_draw_list.empty())
            return std::unexpected("blit readback requires an empty mesh draw list");
        const std::span<const runtime::RenderTextureBlitCommand> draw_commands =
            packet.draw_list.commands();
        if (draw_commands.empty())
            return std::unexpected("blit readback requires a nonempty draw list");

        constexpr SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        constexpr std::uint32_t width = 4U;
        constexpr std::uint32_t height = 4U;
        constexpr std::size_t pixel_count =
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        constexpr std::size_t byte_count =
            pixel_count * sizeof(runtime::RenderClearColorRgba8);
        static_assert(pixel_count == 16U);
        static_assert(byte_count == 64U);

        std::array<ResolvedTextureBlit,
            runtime::kMaximumRenderTextureBlitsPerFrame> resolved_blits{};
        std::array<runtime::RenderSourceRectPixels,
            runtime::kMaximumRenderTextureBlitsPerFrame> mapped_sources{};
        std::array<SDL_GPUFilter,
            runtime::kMaximumRenderTextureBlitsPerFrame> mapped_filters{};
        std::array<PreparedTextureBlit,
            runtime::kMaximumRenderTextureBlitsPerFrame> prepared_blits{};

        // Keep the test seam counter-neutral while retaining production's complete-handle
        // preflight and backend-slot invariants before any SDL resource or command work.
        for (std::size_t index = 0U; index < draw_commands.size(); ++index)
        {
            const runtime::RenderTextureBlitCommand& draw = draw_commands[index];
            auto metadata = impl_->texture_pool.Get(draw.texture);
            if (!metadata)
            {
                return std::unexpected(
                    PoolError("offscreen blit draw texture resolve", metadata.error()));
            }

            const std::uint32_t slot_index = metadata->handle.slot_index;
            if (slot_index >= impl_->texture_slots.size() ||
                impl_->texture_slots[slot_index] == nullptr)
            {
                return std::unexpected(
                    "offscreen blit draw texture backend slot invariant failed");
            }
            resolved_blits[index] = ResolvedTextureBlit{
                .texture = impl_->texture_slots[slot_index],
                .width = metadata->width,
                .height = metadata->height,
            };
        }

        // Map the complete source/filter set only after all generations resolve.
        for (std::size_t index = 0U; index < draw_commands.size(); ++index)
        {
            const runtime::RenderTextureBlitCommand& draw = draw_commands[index];
            const ResolvedTextureBlit& resolved = resolved_blits[index];
            auto source = runtime::MapTextureSourceRect(
                draw.source, resolved.width, resolved.height);
            if (!source)
            {
                return std::unexpected(std::string(
                    "offscreen blit source rectangle mapping failed: ") +
                    std::string(source.error().message));
            }
            mapped_sources[index] = *source;

            if (!TryMapTextureFilter(draw.filter_mode, mapped_filters[index]))
                return std::unexpected("offscreen blit texture filter mode is invalid");
        }

        // The offscreen extent is fixed, so every destination can also be planned before
        // target creation or command acquisition. No accepted prefix can reach the GPU.
        for (std::size_t index = 0U; index < draw_commands.size(); ++index)
        {
            const runtime::RenderTextureBlitCommand& draw = draw_commands[index];
            auto plan = runtime::PlanTextureBlit(mapped_sources[index],
                draw.destination, draw.fit_mode, width, height);
            if (!plan)
            {
                return std::unexpected(std::string(
                    "offscreen blit texture planning failed: ") +
                    std::string(plan.error().message));
            }
            prepared_blits[index] = PreparedTextureBlit{
                .source = resolved_blits[index].texture,
                .plan = *plan,
                .filter = mapped_filters[index],
                .alpha_blend = draw.alpha_blend,
            };
        }
        const std::span<const PreparedTextureBlit> active_blits{
            prepared_blits.data(), draw_commands.size()};

        // The probe reuses the same overlay buffers as headless RenderFrame.
        if (auto waited = impl_->WaitAndReleaseHeadlessFence(); !waited)
            return std::unexpected(std::move(waited.error()));
        OverlayAlphaContext overlay_alpha_ctx{};
        std::uint32_t overlay_uv_bytes = 0U;
        if (!impl_->PrepareOverlayAlpha(format, draw_commands,
                std::span<const ResolvedTextureBlit>{resolved_blits.data(), draw_commands.size()},
                std::span<const runtime::RenderSourceRectPixels>{
                    mapped_sources.data(), draw_commands.size()},
                width, height, overlay_alpha_ctx, overlay_uv_bytes))
        {
            return std::unexpected(SdlError("offscreen blit alpha overlay prepare"));
        }

        if (!SDL_GPUTextureSupportsFormat(impl_->device, format,
                SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET))
        {
            return std::unexpected(
                "offscreen blit readback RGBA8 color target is unsupported");
        }
        if (SDL_GPUTextureFormatTexelBlockSize(format) != 4U)
        {
            return std::unexpected(
                "offscreen blit readback RGBA8 texel size is not four bytes");
        }

        const SDL_FColor clear_color = ToSdlClearColor(packet.clear_color);
        const SDL_GPUTextureCreateInfo texture_info{
            .type = SDL_GPU_TEXTURETYPE_2D,
            .format = format,
            .usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
            .width = width,
            .height = height,
            .layer_count_or_depth = 1U,
            .num_levels = 1U,
            .sample_count = SDL_GPU_SAMPLECOUNT_1,
            .props = 0,
        };
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(impl_->device, &texture_info);
        if (texture == nullptr)
            return std::unexpected(SdlError("offscreen blit target create"));
        TextureGuard texture_guard(impl_->device, texture);

        const SDL_GPUTransferBufferCreateInfo transfer_info{
            .usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
            .size = static_cast<std::uint32_t>(byte_count),
            .props = 0,
        };
        SDL_GPUTransferBuffer* transfer =
            SDL_CreateGPUTransferBuffer(impl_->device, &transfer_info);
        if (transfer == nullptr)
        {
            return std::unexpected(
                SdlError("offscreen blit download transfer-buffer create"));
        }
        TransferBufferGuard transfer_guard(impl_->device, transfer);

        std::string post_acquire_error;
        post_acquire_error.reserve(kPostAcquireErrorCapacity);

        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(impl_->device);
        if (commands == nullptr)
        {
            SetSdlErrorBounded(
                post_acquire_error, "offscreen blit command-buffer acquire");
            return std::unexpected(std::move(post_acquire_error));
        }
        CommandBufferGuard command_guard(commands);

        if (overlay_uv_bytes > 0U &&
            !RecordOverlayUvUpload(commands, impl_->overlay_uv_transfer,
                impl_->overlay_quad_uvs, overlay_uv_bytes))
        {
            SetSdlErrorBounded(post_acquire_error, "offscreen blit overlay UV copy-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after offscreen blit overlay UV upload failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }

        if (!RecordClearPass(commands, texture, clear_color))
        {
            SetSdlErrorBounded(post_acquire_error, "offscreen blit render-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after offscreen blit render-pass failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }
        RecordTextureBlits(commands, texture, active_blits, &overlay_alpha_ctx);

        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        if (copy == nullptr)
        {
            SetSdlErrorBounded(post_acquire_error, "offscreen blit copy-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after offscreen blit copy-pass failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }

        const SDL_GPUTextureRegion source{
            .texture = texture,
            .mip_level = 0U,
            .layer = 0U,
            .x = 0U,
            .y = 0U,
            .z = 0U,
            .w = width,
            .h = height,
            .d = 1U,
        };
        const SDL_GPUTextureTransferInfo destination{
            .transfer_buffer = transfer,
            .offset = 0U,
            .pixels_per_row = 0U,
            .rows_per_layer = 0U,
        };
        SDL_DownloadFromGPUTexture(copy, &source, &destination);
        SDL_EndGPUCopyPass(copy);

        SDL_GPUFence* fence =
            SDL_SubmitGPUCommandBufferAndAcquireFence(command_guard.Take());
        if (fence == nullptr)
        {
            SetSdlErrorBounded(post_acquire_error,
                "offscreen blit command-buffer submit and fence acquire");
            return std::unexpected(std::move(post_acquire_error));
        }
        FenceGuard fence_guard(impl_->device, fence);

        SDL_GPUFence* fence_to_wait = fence;
        if (!SDL_WaitForGPUFences(impl_->device, true, &fence_to_wait, 1U))
        {
            SetSdlErrorBounded(post_acquire_error, "offscreen blit fence wait");
            return std::unexpected(std::move(post_acquire_error));
        }

        void* mapped = SDL_MapGPUTransferBuffer(impl_->device, transfer, false);
        if (mapped == nullptr)
        {
            SetSdlErrorBounded(
                post_acquire_error, "offscreen blit download transfer-buffer map");
            return std::unexpected(std::move(post_acquire_error));
        }
        TransferBufferMapGuard map_guard(impl_->device, transfer, mapped);

        const auto* bytes = static_cast<const std::byte*>(mapped);
        std::array<runtime::RenderClearColorRgba8, pixel_count> pixels{};
        for (std::size_t index = 0U; index < pixels.size(); ++index)
        {
            const std::size_t offset = index * 4U;
            pixels[index] = runtime::RenderClearColorRgba8{
                .red = std::to_integer<std::uint8_t>(bytes[offset + 0U]),
                .green = std::to_integer<std::uint8_t>(bytes[offset + 1U]),
                .blue = std::to_integer<std::uint8_t>(bytes[offset + 2U]),
                .alpha = std::to_integer<std::uint8_t>(bytes[offset + 3U]),
            };
        }
        return pixels;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected("offscreen blit readback error allocation failed");
    }
    catch (...)
    {
        return std::unexpected("offscreen blit readback failed unexpectedly");
    }
}

std::expected<std::vector<runtime::RenderClearColorRgba8>, std::string>
SdlGpuHost::ReadbackFrameRgba8(const runtime::RenderFramePacket& packet,
    const std::uint32_t width, const std::uint32_t height)
{
    try
    {
        if (width == 0U || height == 0U ||
            width > kMaximumFrameReadbackWidth ||
            height > kMaximumFrameReadbackHeight)
        {
            return std::unexpected("frame readback extent is outside the hard limit");
        }
        const std::span<const runtime::RenderTextureBlitCommand> texture_draws =
            packet.draw_list.commands();
        const std::span<const runtime::RenderMeshDrawCommand> mesh_draws =
            packet.mesh_draw_list.commands();

        auto& resolved_draws = impl_->mesh_draw_scratch;
        auto& colors = impl_->mesh_color_scratch;
        resolved_draws.clear();
        colors.clear();
        bool need_fill = false;
        bool need_wireframe = false;
        for (std::size_t index = 0U; index < mesh_draws.size(); ++index)
        {
            const runtime::RenderMeshDrawCommand& draw = mesh_draws[index];
            auto metadata = impl_->mesh_pool.Get(draw.mesh);
            if (!metadata)
            {
                return std::unexpected(
                    PoolError("mesh readback draw resolve", metadata.error()));
            }
            const std::uint32_t slot_index = metadata->handle.slot_index;
            if (slot_index >= impl_->mesh_slots.size())
                return std::unexpected("mesh readback backend slot invariant failed");
            const MeshBackendSlot& mesh = impl_->mesh_slots[slot_index];
            if (mesh.positions == nullptr || mesh.triangle_indices == nullptr ||
                mesh.uvs == nullptr || mesh.vertex_colors == nullptr ||
                mesh.normals == nullptr ||
                mesh.position_count != metadata->position_count ||
                mesh.triangle_index_count != metadata->triangle_index_count ||
                mesh.uv_count != metadata->uv_count)
                return std::unexpected("mesh readback backend slot invariant failed");
            resolved_draws.push_back(ResolvedMeshDraw{
                .positions = mesh.positions,
                .triangle_indices = mesh.triangle_indices,
                .uvs = mesh.uvs,
                .vertex_colors = mesh.vertex_colors,
                .normals = mesh.normals,
                .triangle_index_count = mesh.triangle_index_count,
                .albedo = impl_->ResolveTextureSlot(draw.texture),
                .lighting = mesh.lighting,
            });
            colors.push_back(ToMeshColor(draw.color));
            switch (draw.raster_mode)
            {
            case runtime::RenderMeshRasterMode::Fill:
                need_fill = true;
                break;
            case runtime::RenderMeshRasterMode::Wireframe:
                need_wireframe = true;
                break;
            default:
                return std::unexpected("mesh readback raster mode is invalid");
            }
        }

        constexpr SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        const std::size_t pixel_count =
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        const std::size_t byte_count =
            pixel_count * sizeof(runtime::RenderClearColorRgba8);
        if (pixel_count > kMaximumFrameReadbackPixelCount ||
            byte_count > kMaximumFrameReadbackByteCount ||
            byte_count > std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected("frame readback byte count is outside the hard limit");
        }

        std::array<ResolvedTextureBlit,
            runtime::kMaximumRenderTextureBlitsPerFrame> resolved_blits{};
        std::array<runtime::RenderSourceRectPixels,
            runtime::kMaximumRenderTextureBlitsPerFrame> mapped_sources{};
        std::array<SDL_GPUFilter,
            runtime::kMaximumRenderTextureBlitsPerFrame> mapped_filters{};
        std::array<PreparedTextureBlit,
            runtime::kMaximumRenderTextureBlitsPerFrame> prepared_blits{};
        for (std::size_t index = 0U; index < texture_draws.size(); ++index)
        {
            const runtime::RenderTextureBlitCommand& draw = texture_draws[index];
            auto metadata = impl_->texture_pool.Get(draw.texture);
            if (!metadata)
            {
                return std::unexpected(
                    PoolError("mesh readback overlay resolve", metadata.error()));
            }
            const std::uint32_t slot_index = metadata->handle.slot_index;
            if (slot_index >= impl_->texture_slots.size() ||
                impl_->texture_slots[slot_index] == nullptr)
            {
                return std::unexpected(
                    "mesh readback overlay backend slot invariant failed");
            }
            resolved_blits[index] = ResolvedTextureBlit{
                .texture = impl_->texture_slots[slot_index],
                .width = metadata->width,
                .height = metadata->height,
            };
        }
        for (std::size_t index = 0U; index < texture_draws.size(); ++index)
        {
            const runtime::RenderTextureBlitCommand& draw = texture_draws[index];
            const ResolvedTextureBlit& resolved = resolved_blits[index];
            auto source = runtime::MapTextureSourceRect(
                draw.source, resolved.width, resolved.height);
            if (!source)
            {
                return std::unexpected(std::string(
                    "mesh readback overlay source rectangle mapping failed: ") +
                    std::string(source.error().message));
            }
            mapped_sources[index] = *source;
            if (!TryMapTextureFilter(draw.filter_mode, mapped_filters[index]))
                return std::unexpected("mesh readback overlay filter mode is invalid");

            auto plan = runtime::PlanTextureBlit(
                mapped_sources[index], draw.destination, draw.fit_mode, width, height);
            if (!plan)
            {
                return std::unexpected(std::string(
                    "mesh readback overlay planning failed: ") +
                    std::string(plan.error().message));
            }
            prepared_blits[index] = PreparedTextureBlit{
                .source = resolved.texture,
                .plan = *plan,
                .filter = mapped_filters[index],
                .alpha_blend = draw.alpha_blend,
            };
        }
        if (impl_->headless)
        {
            if (auto waited = impl_->WaitAndReleaseHeadlessFence(); !waited)
                return std::unexpected(std::move(waited.error()));
        }
        OverlayAlphaContext overlay_alpha_ctx{};
        std::uint32_t overlay_uv_bytes = 0U;
        if (!impl_->PrepareOverlayAlpha(format, texture_draws,
                std::span<const ResolvedTextureBlit>{resolved_blits.data(), texture_draws.size()},
                std::span<const runtime::RenderSourceRectPixels>{
                    mapped_sources.data(), texture_draws.size()},
                width, height, overlay_alpha_ctx, overlay_uv_bytes))
        {
            return std::unexpected(SdlError("mesh readback alpha overlay prepare"));
        }
        // Complete the only output-sized allocation before pipeline/resource
        // creation or command acquisition. Every post-acquisition operation is
        // then fixed-capacity and counter-neutral.
        std::vector<runtime::RenderClearColorRgba8> pixels(pixel_count);
        if (!SDL_GPUTextureSupportsFormat(impl_->device, format,
                SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET))
        {
            return std::unexpected(
                "mesh readback RGBA8 color target is unsupported");
        }
        if (SDL_GPUTextureFormatTexelBlockSize(format) != 4U)
            return std::unexpected("mesh readback RGBA8 texel size is not four bytes");
        SDL_GPUTexture* mesh_depth = nullptr;
        SDL_GPUTexture* supersample_color = nullptr;
        std::uint32_t mesh_render_width = width;
        std::uint32_t mesh_render_height = height;
        if (!mesh_draws.empty())
        {
            auto pipelines =
                impl_->EnsureMeshPipelines(
                    format, need_fill, need_wireframe, false);
            if (!pipelines)
                return std::unexpected(std::move(pipelines.error()));
            if (packet.atmosphere.internal_render_scale_percent > 100U)
            {
                const ScaledRenderExtent scaled = ComputeSupersampledExtent(
                    width, height, packet.atmosphere.internal_render_scale_percent);
                if ((scaled.width > width || scaled.height > height) &&
                    impl_->EnsureInternalMeshColorTexture(
                        format, scaled.width, scaled.height, supersample_color))
                {
                    mesh_render_width = scaled.width;
                    mesh_render_height = scaled.height;
                }
            }
            if (!impl_->EnsureMeshDepthTexture(mesh_render_width, mesh_render_height, mesh_depth))
                return std::unexpected(SdlError("mesh readback depth target create"));
        }

        const SDL_GPUTextureCreateInfo texture_info{
            .type = SDL_GPU_TEXTURETYPE_2D,
            .format = format,
            .usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
            .width = width,
            .height = height,
            .layer_count_or_depth = 1U,
            .num_levels = 1U,
            .sample_count = SDL_GPU_SAMPLECOUNT_1,
            .props = 0,
        };
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(impl_->device, &texture_info);
        if (texture == nullptr)
            return std::unexpected(SdlError("mesh readback target create"));
        TextureGuard texture_guard(impl_->device, texture);

        const SDL_GPUTransferBufferCreateInfo download_info{
            .usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
            .size = static_cast<std::uint32_t>(byte_count),
            .props = 0,
        };
        SDL_GPUTransferBuffer* download =
            SDL_CreateGPUTransferBuffer(impl_->device, &download_info);
        if (download == nullptr)
            return std::unexpected(SdlError("mesh readback download transfer-buffer create"));
        TransferBufferGuard download_guard(impl_->device, download);

        const std::size_t color_bytes =
            mesh_draws.size() * sizeof(MeshColorRgbF);
        SDL_GPUTransferBuffer* color_transfer = nullptr;
        TransferBufferGuard color_guard(impl_->device, nullptr);
        if (!mesh_draws.empty())
        {
            const SDL_GPUTransferBufferCreateInfo color_info{
                .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                .size = static_cast<std::uint32_t>(color_bytes),
                .props = 0,
            };
            color_transfer =
                SDL_CreateGPUTransferBuffer(impl_->device, &color_info);
            if (color_transfer == nullptr)
            {
                return std::unexpected(
                    SdlError("frame readback color transfer-buffer create"));
            }
            color_guard.Reset(color_transfer);
            void* color_map =
                SDL_MapGPUTransferBuffer(impl_->device, color_transfer, false);
            if (color_map == nullptr)
            {
                return std::unexpected(
                    SdlError("frame readback color transfer-buffer map"));
            }
            std::memcpy(color_map, colors.data(), color_bytes);
            SDL_UnmapGPUTransferBuffer(impl_->device, color_transfer);
        }

        std::string post_acquire_error;
        post_acquire_error.reserve(kPostAcquireErrorCapacity);
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(impl_->device);
        if (commands == nullptr)
        {
            SetSdlErrorBounded(
                post_acquire_error, "mesh readback command-buffer acquire");
            return std::unexpected(std::move(post_acquire_error));
        }
        CommandBufferGuard command_guard(commands);

        if (!mesh_draws.empty() &&
            !RecordMeshColorUpload(commands, color_transfer,
                impl_->mesh_color_buffer,
                static_cast<std::uint32_t>(color_bytes)))
        {
            SetSdlErrorBounded(
                post_acquire_error, "mesh readback color copy-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after mesh readback color upload failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }

        if (overlay_uv_bytes > 0U &&
            !RecordOverlayUvUpload(commands, impl_->overlay_uv_transfer,
                impl_->overlay_quad_uvs, overlay_uv_bytes))
        {
            SetSdlErrorBounded(
                post_acquire_error, "mesh readback overlay UV copy-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after mesh readback overlay UV upload failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }

        SDL_GPUTexture* const mesh_color_target =
            supersample_color != nullptr ? supersample_color : texture;
        const bool recorded_target = mesh_draws.empty()
            ? RecordClearPass(
                  commands, texture, ToSdlClearColor(packet.clear_color))
            : RecordMeshPass(commands, mesh_color_target,
                  ToSdlClearColor(packet.clear_color), packet.atmosphere, mesh_draws,
                  std::span<const ResolvedMeshDraw>{
                      resolved_draws.data(), mesh_draws.size()},
                  impl_->mesh_color_buffer, impl_->mesh_fill_pipeline,
                  impl_->mesh_wireframe_pipeline, impl_->mesh_textured_pipeline,
                  impl_->mesh_textured_alpha_blend_pipeline,
                  impl_->mesh_textured_additive_pipeline,
                  impl_->mesh_textured_subtractive_pipeline,
                  impl_->mesh_sampler, impl_->mesh_mip_sampler,
                  impl_->mesh_clamp_sampler, impl_->mesh_clamp_mip_sampler,
                  impl_->mesh_aniso_sampler, impl_->mesh_clamp_aniso_sampler,
                  mesh_depth, impl_->mesh_depth_format);
        if (recorded_target && supersample_color != nullptr)
        {
            const SDL_GPUBlitInfo resolve_blit{
                .source = {
                    .texture = supersample_color,
                    .mip_level = 0U,
                    .layer_or_depth_plane = 0U,
                    .x = 0U,
                    .y = 0U,
                    .w = mesh_render_width,
                    .h = mesh_render_height,
                },
                .destination = {
                    .texture = texture,
                    .mip_level = 0U,
                    .layer_or_depth_plane = 0U,
                    .x = 0U,
                    .y = 0U,
                    .w = width,
                    .h = height,
                },
                .load_op = SDL_GPU_LOADOP_DONT_CARE,
                .clear_color = {},
                .flip_mode = SDL_FLIP_NONE,
                .filter = SDL_GPU_FILTER_LINEAR,
                .cycle = false,
            };
            SDL_BlitGPUTexture(commands, &resolve_blit);
        }
        if (!recorded_target)
        {
            SetSdlErrorBounded(post_acquire_error, "mesh readback render-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after mesh readback render-pass failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }

        RecordTextureBlits(commands, texture,
            std::span<const PreparedTextureBlit>{
                prepared_blits.data(), texture_draws.size()},
            &overlay_alpha_ctx);

        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        if (copy == nullptr)
        {
            SetSdlErrorBounded(post_acquire_error, "mesh readback copy-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after mesh readback copy-pass failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }
        const SDL_GPUTextureRegion source{
            .texture = texture,
            .mip_level = 0U,
            .layer = 0U,
            .x = 0U,
            .y = 0U,
            .z = 0U,
            .w = width,
            .h = height,
            .d = 1U,
        };
        const SDL_GPUTextureTransferInfo destination{
            .transfer_buffer = download,
            .offset = 0U,
            .pixels_per_row = 0U,
            .rows_per_layer = 0U,
        };
        SDL_DownloadFromGPUTexture(copy, &source, &destination);
        SDL_EndGPUCopyPass(copy);

        SDL_GPUFence* fence =
            SDL_SubmitGPUCommandBufferAndAcquireFence(command_guard.Take());
        if (fence == nullptr)
        {
            SetSdlErrorBounded(post_acquire_error,
                "mesh readback command-buffer submit and fence acquire");
            return std::unexpected(std::move(post_acquire_error));
        }
        FenceGuard fence_guard(impl_->device, fence);
        SDL_GPUFence* fence_to_wait = fence;
        if (!SDL_WaitForGPUFences(impl_->device, true, &fence_to_wait, 1U))
        {
            SetSdlErrorBounded(post_acquire_error, "mesh readback fence wait");
            return std::unexpected(std::move(post_acquire_error));
        }

        void* mapped = SDL_MapGPUTransferBuffer(impl_->device, download, false);
        if (mapped == nullptr)
        {
            SetSdlErrorBounded(
                post_acquire_error, "mesh readback download transfer-buffer map");
            return std::unexpected(std::move(post_acquire_error));
        }
        TransferBufferMapGuard map_guard(impl_->device, download, mapped);
        const auto* bytes = static_cast<const std::byte*>(mapped);
        for (std::size_t index = 0U; index < pixels.size(); ++index)
        {
            const std::size_t offset = index * 4U;
            pixels[index] = runtime::RenderClearColorRgba8{
                .red = std::to_integer<std::uint8_t>(bytes[offset + 0U]),
                .green = std::to_integer<std::uint8_t>(bytes[offset + 1U]),
                .blue = std::to_integer<std::uint8_t>(bytes[offset + 2U]),
                .alpha = std::to_integer<std::uint8_t>(bytes[offset + 3U]),
            };
        }
        return pixels;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected("frame readback error allocation failed");
    }
    catch (...)
    {
        return std::unexpected("frame readback failed unexpectedly");
    }
}

std::expected<std::vector<runtime::RenderClearColorRgba8>, std::string>
SdlGpuHost::CaptureFrameRgba8(const runtime::RenderFramePacket& packet)
{
    return ReadbackFrameRgba8(packet, kMaximumFrameReadbackWidth,
        kMaximumFrameReadbackHeight);
}

std::expected<std::vector<std::uint8_t>, std::string>
SdlGpuHost::CaptureScaledFrameRgba8(const runtime::RenderFramePacket& packet,
    const std::uint32_t width, const std::uint32_t height) const
{
    try
    {
        if (!impl_ || impl_->device == nullptr)
            return std::unexpected("scaled frame readback GPU host is not initialized");
        if (width < kMinimumScaledFrameReadbackWidth ||
            height < kMinimumScaledFrameReadbackHeight ||
            width > kMaximumScaledFrameReadbackWidth ||
            height > kMaximumScaledFrameReadbackHeight)
        {
            return std::unexpected("scaled frame readback extent is outside allowed bounds");
        }

        const std::size_t pixel_count =
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        const std::size_t byte_count = pixel_count * 4U;
        if (pixel_count > kMaximumScaledFrameReadbackPixelCount ||
            byte_count > kMaximumScaledFrameReadbackByteCount ||
            byte_count > std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected("scaled frame readback byte count is outside allowed bounds");
        }

        const std::span<const runtime::RenderTextureBlitCommand> texture_draws =
            packet.draw_list.commands();
        const std::span<const runtime::RenderMeshDrawCommand> mesh_draws =
            packet.mesh_draw_list.commands();

        auto& resolved_draws = impl_->mesh_draw_scratch;
        auto& colors = impl_->mesh_color_scratch;
        resolved_draws.clear();
        colors.clear();
        bool need_fill = false;
        bool need_wireframe = false;
        for (std::size_t index = 0U; index < mesh_draws.size(); ++index)
        {
            const runtime::RenderMeshDrawCommand& draw = mesh_draws[index];
            auto metadata = impl_->mesh_pool.Get(draw.mesh);
            if (!metadata)
            {
                return std::unexpected(
                    PoolError("scaled frame mesh draw resolve", metadata.error()));
            }
            const std::uint32_t slot_index = metadata->handle.slot_index;
            if (slot_index >= impl_->mesh_slots.size())
                return std::unexpected("scaled frame mesh backend slot invariant failed");
            const MeshBackendSlot& mesh = impl_->mesh_slots[slot_index];
            if (mesh.positions == nullptr || mesh.triangle_indices == nullptr ||
                mesh.uvs == nullptr || mesh.vertex_colors == nullptr ||
                mesh.normals == nullptr ||
                mesh.position_count != metadata->position_count ||
                mesh.triangle_index_count != metadata->triangle_index_count ||
                mesh.uv_count != metadata->uv_count)
            {
                return std::unexpected("scaled frame mesh backend slot invariant failed");
            }
            resolved_draws.push_back(ResolvedMeshDraw{
                .positions = mesh.positions,
                .triangle_indices = mesh.triangle_indices,
                .uvs = mesh.uvs,
                .vertex_colors = mesh.vertex_colors,
                .normals = mesh.normals,
                .triangle_index_count = mesh.triangle_index_count,
                .albedo = impl_->ResolveTextureSlot(draw.texture),
                .lighting = mesh.lighting,
            });
            colors.push_back(ToMeshColor(draw.color));
            switch (draw.raster_mode)
            {
            case runtime::RenderMeshRasterMode::Fill:
                need_fill = true;
                break;
            case runtime::RenderMeshRasterMode::Wireframe:
                need_wireframe = true;
                break;
            default:
                return std::unexpected("scaled frame mesh raster mode is invalid");
            }
        }

        std::array<ResolvedTextureBlit,
            runtime::kMaximumRenderTextureBlitsPerFrame> resolved_blits{};
        std::array<runtime::RenderSourceRectPixels,
            runtime::kMaximumRenderTextureBlitsPerFrame> mapped_sources{};
        std::array<SDL_GPUFilter,
            runtime::kMaximumRenderTextureBlitsPerFrame> mapped_filters{};
        std::array<PreparedTextureBlit,
            runtime::kMaximumRenderTextureBlitsPerFrame> prepared_blits{};
        for (std::size_t index = 0U; index < texture_draws.size(); ++index)
        {
            const runtime::RenderTextureBlitCommand& draw = texture_draws[index];
            auto metadata = impl_->texture_pool.Get(draw.texture);
            if (!metadata)
            {
                return std::unexpected(
                    PoolError("scaled frame overlay resolve", metadata.error()));
            }
            const std::uint32_t slot_index = metadata->handle.slot_index;
            if (slot_index >= impl_->texture_slots.size() ||
                impl_->texture_slots[slot_index] == nullptr)
            {
                return std::unexpected(
                    "scaled frame overlay backend slot invariant failed");
            }
            resolved_blits[index] = ResolvedTextureBlit{
                .texture = impl_->texture_slots[slot_index],
                .width = metadata->width,
                .height = metadata->height,
            };
        }
        for (std::size_t index = 0U; index < texture_draws.size(); ++index)
        {
            const runtime::RenderTextureBlitCommand& draw = texture_draws[index];
            const ResolvedTextureBlit& resolved = resolved_blits[index];
            auto source = runtime::MapTextureSourceRect(
                draw.source, resolved.width, resolved.height);
            if (!source)
            {
                return std::unexpected(std::string(
                    "scaled frame overlay source rectangle mapping failed: ") +
                    std::string(source.error().message));
            }
            mapped_sources[index] = *source;
            if (!TryMapTextureFilter(draw.filter_mode, mapped_filters[index]))
                return std::unexpected("scaled frame overlay filter mode is invalid");

            auto plan = runtime::PlanTextureBlit(
                mapped_sources[index], draw.destination, draw.fit_mode, width, height);
            if (!plan)
            {
                return std::unexpected(std::string(
                    "scaled frame overlay planning failed: ") +
                    std::string(plan.error().message));
            }
            prepared_blits[index] = PreparedTextureBlit{
                .source = resolved.texture,
                .plan = *plan,
                .filter = mapped_filters[index],
                .alpha_blend = draw.alpha_blend,
            };
        }

        constexpr SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        constexpr SDL_GPUTextureUsageFlags target_usage = static_cast<SDL_GPUTextureUsageFlags>(
            SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        if (!SDL_GPUTextureSupportsFormat(impl_->device, format,
                SDL_GPU_TEXTURETYPE_2D, target_usage))
        {
            return std::unexpected(
                "scaled frame readback RGBA8 color target/sampler is unsupported");
        }
        if (SDL_GPUTextureFormatTexelBlockSize(format) != 4U)
            return std::unexpected("scaled frame readback RGBA8 texel size is not four bytes");

        // Allocate the full RGBA8 output buffer before GPU resource creation and command acquisition.
        std::vector<std::uint8_t> pixels(byte_count);

        if (impl_->headless)
        {
            if (auto waited = impl_->WaitAndReleaseHeadlessFence(); !waited)
                return std::unexpected(std::move(waited.error()));
        }

        OverlayAlphaContext overlay_alpha_ctx{};
        std::uint32_t overlay_uv_bytes = 0U;
        if (!impl_->PrepareOverlayAlpha(format, texture_draws,
                std::span<const ResolvedTextureBlit>{resolved_blits.data(), texture_draws.size()},
                std::span<const runtime::RenderSourceRectPixels>{
                    mapped_sources.data(), texture_draws.size()},
                width, height, overlay_alpha_ctx, overlay_uv_bytes))
        {
            return std::unexpected(SdlError("scaled frame readback alpha overlay prepare"));
        }

        if (!mesh_draws.empty())
        {
            auto pipelines =
                impl_->EnsureMeshPipelines(format, need_fill, need_wireframe, false);
            if (!pipelines)
                return std::unexpected(std::move(pipelines.error()));
        }

        const SDL_GPUTextureCreateInfo texture_info{
            .type = SDL_GPU_TEXTURETYPE_2D,
            .format = format,
            .usage = target_usage,
            .width = width,
            .height = height,
            .layer_count_or_depth = 1U,
            .num_levels = 1U,
            .sample_count = SDL_GPU_SAMPLECOUNT_1,
            .props = 0,
        };
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(impl_->device, &texture_info);
        if (texture == nullptr)
            return std::unexpected(SdlError("scaled frame readback target create"));
        TextureGuard texture_guard(impl_->device, texture);

        SDL_GPUTexture* supersample_color = nullptr;
        std::uint32_t mesh_render_width = width;
        std::uint32_t mesh_render_height = height;
        if (!mesh_draws.empty() && packet.atmosphere.internal_render_scale_percent > 100U)
        {
            const ScaledRenderExtent scaled = ComputeSupersampledExtent(
                width, height, packet.atmosphere.internal_render_scale_percent);
            if (scaled.width > width || scaled.height > height)
            {
                const SDL_GPUTextureCreateInfo supersample_info{
                    .type = SDL_GPU_TEXTURETYPE_2D,
                    .format = format,
                    .usage = target_usage,
                    .width = scaled.width,
                    .height = scaled.height,
                    .layer_count_or_depth = 1U,
                    .num_levels = 1U,
                    .sample_count = SDL_GPU_SAMPLECOUNT_1,
                    .props = 0,
                };
                supersample_color = SDL_CreateGPUTexture(impl_->device, &supersample_info);
                if (supersample_color != nullptr)
                {
                    mesh_render_width = scaled.width;
                    mesh_render_height = scaled.height;
                }
            }
        }
        TextureGuard supersample_guard(impl_->device, supersample_color);

        SDL_GPUTexture* temp_depth = nullptr;
        if (!mesh_draws.empty() && impl_->mesh_depth_format != SDL_GPU_TEXTUREFORMAT_INVALID)
        {
            const SDL_GPUTextureCreateInfo depth_info{
                .type = SDL_GPU_TEXTURETYPE_2D,
                .format = impl_->mesh_depth_format,
                .usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET,
                .width = mesh_render_width,
                .height = mesh_render_height,
                .layer_count_or_depth = 1U,
                .num_levels = 1U,
                .sample_count = SDL_GPU_SAMPLECOUNT_1,
                .props = 0,
            };
            temp_depth = SDL_CreateGPUTexture(impl_->device, &depth_info);
            if (temp_depth == nullptr)
                return std::unexpected(SdlError("scaled frame readback depth target create"));
        }
        TextureGuard depth_guard(impl_->device, temp_depth);

        const SDL_GPUTransferBufferCreateInfo download_info{
            .usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
            .size = static_cast<std::uint32_t>(byte_count),
            .props = 0,
        };
        SDL_GPUTransferBuffer* download =
            SDL_CreateGPUTransferBuffer(impl_->device, &download_info);
        if (download == nullptr)
        {
            return std::unexpected(
                SdlError("scaled frame readback download transfer-buffer create"));
        }
        TransferBufferGuard download_guard(impl_->device, download);

        const std::size_t color_bytes = mesh_draws.size() * sizeof(MeshColorRgbF);
        SDL_GPUTransferBuffer* color_transfer = nullptr;
        TransferBufferGuard color_guard(impl_->device, nullptr);
        if (!mesh_draws.empty())
        {
            const SDL_GPUTransferBufferCreateInfo color_info{
                .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                .size = static_cast<std::uint32_t>(color_bytes),
                .props = 0,
            };
            color_transfer = SDL_CreateGPUTransferBuffer(impl_->device, &color_info);
            if (color_transfer == nullptr)
            {
                return std::unexpected(
                    SdlError("scaled frame readback color transfer-buffer create"));
            }
            color_guard.Reset(color_transfer);
            void* color_map = SDL_MapGPUTransferBuffer(impl_->device, color_transfer, false);
            if (color_map == nullptr)
            {
                return std::unexpected(
                    SdlError("scaled frame readback color transfer-buffer map"));
            }
            std::memcpy(color_map, colors.data(), color_bytes);
            SDL_UnmapGPUTransferBuffer(impl_->device, color_transfer);
        }

        std::string post_acquire_error;
        post_acquire_error.reserve(kPostAcquireErrorCapacity);
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(impl_->device);
        if (commands == nullptr)
        {
            SetSdlErrorBounded(
                post_acquire_error, "scaled frame readback command-buffer acquire");
            return std::unexpected(std::move(post_acquire_error));
        }
        CommandBufferGuard command_guard(commands);

        if (!mesh_draws.empty() &&
            !RecordMeshColorUpload(commands, color_transfer,
                impl_->mesh_color_buffer,
                static_cast<std::uint32_t>(color_bytes)))
        {
            SetSdlErrorBounded(
                post_acquire_error, "scaled frame readback color copy-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after scaled frame color upload failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }

        if (overlay_uv_bytes > 0U &&
            !RecordOverlayUvUpload(commands, impl_->overlay_uv_transfer,
                impl_->overlay_quad_uvs, overlay_uv_bytes))
        {
            SetSdlErrorBounded(
                post_acquire_error, "scaled frame readback overlay UV copy-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after scaled frame overlay UV upload failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }

        SDL_GPUTexture* const mesh_color_target =
            supersample_color != nullptr ? supersample_color : texture;
        const bool recorded_target = mesh_draws.empty()
            ? RecordClearPass(commands, texture, ToSdlClearColor(packet.clear_color))
            : RecordMeshPass(commands, mesh_color_target,
                  ToSdlClearColor(packet.clear_color), packet.atmosphere, mesh_draws,
                  std::span<const ResolvedMeshDraw>{
                      resolved_draws.data(), mesh_draws.size()},
                  impl_->mesh_color_buffer, impl_->mesh_fill_pipeline,
                  impl_->mesh_wireframe_pipeline, impl_->mesh_textured_pipeline,
                  impl_->mesh_textured_alpha_blend_pipeline,
                  impl_->mesh_textured_additive_pipeline,
                  impl_->mesh_textured_subtractive_pipeline,
                  impl_->mesh_sampler, impl_->mesh_mip_sampler,
                  impl_->mesh_clamp_sampler, impl_->mesh_clamp_mip_sampler,
                  impl_->mesh_aniso_sampler, impl_->mesh_clamp_aniso_sampler,
                  temp_depth, impl_->mesh_depth_format);
        if (!recorded_target)
        {
            SetSdlErrorBounded(
                post_acquire_error, "scaled frame readback render-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after scaled frame render-pass failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }

        if (supersample_color != nullptr)
        {
            const SDL_GPUBlitInfo resolve_blit{
                .source = {
                    .texture = supersample_color,
                    .mip_level = 0U,
                    .layer_or_depth_plane = 0U,
                    .x = 0U,
                    .y = 0U,
                    .w = mesh_render_width,
                    .h = mesh_render_height,
                },
                .destination = {
                    .texture = texture,
                    .mip_level = 0U,
                    .layer_or_depth_plane = 0U,
                    .x = 0U,
                    .y = 0U,
                    .w = width,
                    .h = height,
                },
                .load_op = SDL_GPU_LOADOP_DONT_CARE,
                .clear_color = {},
                .flip_mode = SDL_FLIP_NONE,
                .filter = SDL_GPU_FILTER_LINEAR,
                .cycle = false,
            };
            SDL_BlitGPUTexture(commands, &resolve_blit);
        }

        RecordTextureBlits(commands, texture,
            std::span<const PreparedTextureBlit>{
                prepared_blits.data(), texture_draws.size()},
            &overlay_alpha_ctx);

        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        if (copy == nullptr)
        {
            SetSdlErrorBounded(
                post_acquire_error, "scaled frame readback copy-pass begin");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after scaled frame copy-pass failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }
        const SDL_GPUTextureRegion source{
            .texture = texture,
            .mip_level = 0U,
            .layer = 0U,
            .x = 0U,
            .y = 0U,
            .z = 0U,
            .w = width,
            .h = height,
            .d = 1U,
        };
        const SDL_GPUTextureTransferInfo destination{
            .transfer_buffer = download,
            .offset = 0U,
            .pixels_per_row = 0U,
            .rows_per_layer = 0U,
        };
        SDL_DownloadFromGPUTexture(copy, &source, &destination);
        SDL_EndGPUCopyPass(copy);

        SDL_GPUFence* fence =
            SDL_SubmitGPUCommandBufferAndAcquireFence(command_guard.Take());
        if (fence == nullptr)
        {
            SetSdlErrorBounded(post_acquire_error,
                "scaled frame readback command-buffer submit and fence acquire");
            return std::unexpected(std::move(post_acquire_error));
        }
        FenceGuard fence_guard(impl_->device, fence);
        SDL_GPUFence* fence_to_wait = fence;
        if (!SDL_WaitForGPUFences(impl_->device, true, &fence_to_wait, 1U))
        {
            SetSdlErrorBounded(post_acquire_error, "scaled frame readback fence wait");
            return std::unexpected(std::move(post_acquire_error));
        }

        void* mapped = SDL_MapGPUTransferBuffer(impl_->device, download, false);
        if (mapped == nullptr)
        {
            SetSdlErrorBounded(
                post_acquire_error, "scaled frame readback download transfer-buffer map");
            return std::unexpected(std::move(post_acquire_error));
        }
        TransferBufferMapGuard map_guard(impl_->device, download, mapped);
        std::memcpy(pixels.data(), mapped, byte_count);
        return pixels;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected("scaled frame readback error allocation failed");
    }
    catch (...)
    {
        return std::unexpected("scaled frame readback failed unexpectedly");
    }
}

std::expected<std::array<runtime::RenderClearColorRgba8, 64U>, std::string>
SdlGpuHost::ReadbackMeshesForTesting(const runtime::RenderFramePacket& packet)
{
    if (packet.mesh_draw_list.empty())
        return std::unexpected("mesh readback requires a nonempty mesh draw list");
    auto pixels = ReadbackFrameRgba8(packet, 8U, 8U);
    if (!pixels)
        return std::unexpected(std::move(pixels.error()));
    if (pixels->size() != 64U)
        return std::unexpected("mesh readback pixel count invariant failed");
    std::array<runtime::RenderClearColorRgba8, 64U> fixed_pixels{};
    std::ranges::copy(*pixels, fixed_pixels.begin());
    return fixed_pixels;
}

std::expected<void, std::string> SdlGpuHost::RenderFrame(
    const runtime::RenderFramePacket& packet)
{
    try
    {
        const std::span<const runtime::RenderTextureBlitCommand> texture_draws =
            packet.draw_list.commands();
        const std::span<const runtime::RenderMeshDrawCommand> mesh_draws =
            packet.mesh_draw_list.commands();
        std::array<ResolvedTextureBlit,
            runtime::kMaximumRenderTextureBlitsPerFrame> resolved_blits{};
        std::array<runtime::RenderSourceRectPixels,
            runtime::kMaximumRenderTextureBlitsPerFrame> mapped_sources{};
        std::array<SDL_GPUFilter,
            runtime::kMaximumRenderTextureBlitsPerFrame> mapped_filters{};
        std::array<PreparedTextureBlit,
            runtime::kMaximumRenderTextureBlitsPerFrame> prepared_blits{};
        auto& resolved_mesh_draws = impl_->mesh_draw_scratch;
        auto& mesh_colors = impl_->mesh_color_scratch;
        resolved_mesh_draws.clear();
        mesh_colors.clear();

        // Resolve both complete handle sets before interpreting any remaining command fields. A
        // stale later generation can never permit partial validation or any GPU-side prefix work.
        for (std::size_t index = 0U; index < texture_draws.size(); ++index)
        {
            const runtime::RenderTextureBlitCommand& draw = texture_draws[index];
            auto metadata = impl_->texture_pool.Get(draw.texture);
            if (!metadata)
            {
                SaturatingIncrement(impl_->rejected_nondefault_texture_handles);
                return std::unexpected(
                    PoolError("render frame draw texture resolve", metadata.error()));
            }

            const std::uint32_t slot_index = metadata->handle.slot_index;
            if (slot_index >= impl_->texture_slots.size() ||
                impl_->texture_slots[slot_index] == nullptr)
            {
                SaturatingIncrement(impl_->rejected_nondefault_texture_handles);
                return std::unexpected(
                    "render frame draw texture backend slot invariant failed");
            }
            resolved_blits[index] = ResolvedTextureBlit{
                .texture = impl_->texture_slots[slot_index],
                .width = metadata->width,
                .height = metadata->height,
            };
        }

        bool need_fill_pipeline = false;
        bool need_wireframe_pipeline = false;
        for (std::size_t index = 0U; index < mesh_draws.size(); ++index)
        {
            const runtime::RenderMeshDrawCommand& draw = mesh_draws[index];
            auto metadata = impl_->mesh_pool.Get(draw.mesh);
            if (!metadata)
            {
                SaturatingIncrement(impl_->rejected_nondefault_mesh_handles);
                return std::unexpected(
                    PoolError("render frame draw mesh resolve", metadata.error()));
            }
            const std::uint32_t slot_index = metadata->handle.slot_index;
            if (slot_index >= impl_->mesh_slots.size())
            {
                SaturatingIncrement(impl_->rejected_nondefault_mesh_handles);
                return std::unexpected(
                    "render frame draw mesh backend slot invariant failed");
            }
            const MeshBackendSlot& mesh = impl_->mesh_slots[slot_index];
            if (mesh.positions == nullptr || mesh.triangle_indices == nullptr ||
                mesh.uvs == nullptr || mesh.vertex_colors == nullptr ||
                mesh.normals == nullptr ||
                mesh.position_count != metadata->position_count ||
                mesh.triangle_index_count != metadata->triangle_index_count ||
                mesh.uv_count != metadata->uv_count)
            {
                SaturatingIncrement(impl_->rejected_nondefault_mesh_handles);
                return std::unexpected(
                    "render frame draw mesh backend slot invariant failed");
            }
            resolved_mesh_draws.push_back(ResolvedMeshDraw{
                .positions = mesh.positions,
                .triangle_indices = mesh.triangle_indices,
                .uvs = mesh.uvs,
                .vertex_colors = mesh.vertex_colors,
                .normals = mesh.normals,
                .triangle_index_count = mesh.triangle_index_count,
                .albedo = impl_->ResolveTextureSlot(draw.texture),
                .lighting = mesh.lighting,
            });
            mesh_colors.push_back(ToMeshColor(draw.color));
            switch (draw.raster_mode)
            {
            case runtime::RenderMeshRasterMode::Fill:
                need_fill_pipeline = true;
                break;
            case runtime::RenderMeshRasterMode::Wireframe:
                need_wireframe_pipeline = true;
                break;
            default:
                return std::unexpected("render frame mesh raster mode is invalid");
            }
        }

        // Convert every normalized source crop and backend filter before acquiring GPU work.
        // These fixed arrays are the only command-specific storage used after acquisition.
        for (std::size_t index = 0U; index < texture_draws.size(); ++index)
        {
            const runtime::RenderTextureBlitCommand& draw = texture_draws[index];
            const ResolvedTextureBlit& resolved = resolved_blits[index];
            auto source = runtime::MapTextureSourceRect(
                draw.source, resolved.width, resolved.height);
            if (!source)
            {
                return std::unexpected(std::string(
                    "render frame source rectangle mapping failed: ") +
                    std::string(source.error().message));
            }
            mapped_sources[index] = *source;

            if (!TryMapTextureFilter(draw.filter_mode, mapped_filters[index]))
                return std::unexpected("render frame texture filter mode is invalid");
        }

        if (impl_->headless)
        {
            if (auto waited = impl_->WaitAndReleaseHeadlessFence(); !waited)
                return waited;
        }

        const SDL_GPUTextureFormat target_format = impl_->headless
            ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM
            : SDL_GetGPUSwapchainTextureFormat(impl_->device, impl_->window);
        if (!mesh_draws.empty())
        {
            auto pipelines = impl_->EnsureMeshPipelines(
                target_format, need_fill_pipeline, need_wireframe_pipeline, true);
            if (!pipelines)
                return pipelines;

            const std::size_t color_bytes = mesh_draws.size() * sizeof(MeshColorRgbF);
            void* mapped = SDL_MapGPUTransferBuffer(
                impl_->device, impl_->mesh_color_transfer, true);
            if (mapped == nullptr)
            {
                return std::unexpected(
                    SdlError("render frame mesh color transfer-buffer map"));
            }
            std::memcpy(mapped, mesh_colors.data(), color_bytes);
            SDL_UnmapGPUTransferBuffer(
                impl_->device, impl_->mesh_color_transfer);
        }

        OverlayAlphaContext overlay_alpha_ctx{};
        std::uint32_t overlay_uv_bytes = 0U;
        if (!impl_->PrepareOverlayAlpha(target_format, texture_draws,
                std::span<const ResolvedTextureBlit>{resolved_blits.data(), texture_draws.size()},
                std::span<const runtime::RenderSourceRectPixels>{
                    mapped_sources.data(), texture_draws.size()},
                0U, 0U, overlay_alpha_ctx, overlay_uv_bytes))
        {
            return std::unexpected(SdlError("render frame alpha overlay prepare"));
        }

        // Convert the project-owned packet value before acquiring GPU work. The
        // post-acquisition path retains only this fixed SDL value.
        const SDL_FColor clear_color = ToSdlClearColor(packet.clear_color);

        // Reserve all error storage before acquiring the command buffer. The active command
        // path below uses only fixed-capacity values and bounded writes into this existing buffer.
        std::string& post_acquire_error = impl_->render_frame_error_scratch;
        post_acquire_error.clear();
        post_acquire_error.reserve(kPostAcquireErrorCapacity);

        SDL_GPUCommandBuffer* gpu_commands = SDL_AcquireGPUCommandBuffer(impl_->device);
        if (gpu_commands == nullptr)
        {
            SetSdlErrorBounded(post_acquire_error, "SDL_AcquireGPUCommandBuffer");
            return std::unexpected(std::move(post_acquire_error));
        }
        CommandBufferGuard command_guard(gpu_commands);

        SDL_GPUTexture* swapchain = nullptr;
        std::uint32_t width = 0U;
        std::uint32_t height = 0U;
        if (impl_->headless)
        {
            swapchain = impl_->headless_color_texture;
            width = 1280U;
            height = 720U;
        }
        else if (!SDL_WaitAndAcquireGPUSwapchainTexture(
                     gpu_commands, impl_->window, &swapchain, &width, &height))
        {
            SetSdlErrorBounded(
                post_acquire_error, "SDL_WaitAndAcquireGPUSwapchainTexture");
            if (!command_guard.Cancel())
            {
                AppendSdlErrorBounded(post_acquire_error,
                    "SDL_CancelGPUCommandBuffer after acquire failure");
            }
            return std::unexpected(std::move(post_acquire_error));
        }
        command_guard.SubmitOnUnwind();

        FrameSubmissionKind submission_kind = FrameSubmissionKind::UnavailableSwapchain;
        if (swapchain != nullptr && width != 0U && height != 0U)
        {
            if (texture_draws.empty() && mesh_draws.empty())
            {
                submission_kind = FrameSubmissionKind::Clear;
            }
            else
            {
                // Plan the complete frame before recording the clear or any source-order blit.
                // A planning failure therefore submits an empty acquired buffer, with no visible
                // prefix and no successful-frame counters.
                for (std::size_t index = 0U; index < texture_draws.size(); ++index)
                {
                    const runtime::RenderTextureBlitCommand& draw = texture_draws[index];
                    auto plan = runtime::PlanTextureBlit(mapped_sources[index],
                        draw.destination, draw.fit_mode, width, height);
                    if (!plan)
                    {
                        post_acquire_error.clear();
                        AppendBounded(post_acquire_error,
                            "render frame texture blit planning failed: ");
                        AppendBounded(post_acquire_error, plan.error().message);
                        if (!command_guard.Submit())
                        {
                            AppendSdlErrorBounded(post_acquire_error,
                                "command-buffer submit after blit planning failure");
                        }
                        return std::unexpected(std::move(post_acquire_error));
                    }
                    prepared_blits[index] = PreparedTextureBlit{
                        .source = resolved_blits[index].texture,
                        .plan = *plan,
                        .filter = mapped_filters[index],
                        .alpha_blend = draw.alpha_blend,
                    };
                }
                submission_kind = texture_draws.empty()
                                      ? FrameSubmissionKind::Mesh
                                      : FrameSubmissionKind::Blit;
            }

            if (overlay_uv_bytes > 0U &&
                !RecordOverlayUvUpload(gpu_commands, impl_->overlay_uv_transfer,
                    impl_->overlay_quad_uvs, overlay_uv_bytes))
            {
                SetSdlErrorBounded(post_acquire_error,
                    "render frame overlay UV copy-pass begin");
                if (!command_guard.Submit())
                {
                    AppendSdlErrorBounded(post_acquire_error,
                        "command-buffer submit after overlay UV upload failure");
                }
                return std::unexpected(std::move(post_acquire_error));
            }
            overlay_alpha_ctx.target_width = width;
            overlay_alpha_ctx.target_height = height;

            if (!mesh_draws.empty())
            {
                const std::uint32_t color_bytes = static_cast<std::uint32_t>(
                    mesh_draws.size() * sizeof(MeshColorRgbF));
                if (!RecordMeshColorUpload(gpu_commands, impl_->mesh_color_transfer,
                        impl_->mesh_color_buffer, color_bytes))
                {
                    SetSdlErrorBounded(post_acquire_error,
                        "render frame mesh color copy-pass begin");
                    if (!command_guard.Submit())
                    {
                        AppendSdlErrorBounded(post_acquire_error,
                            "command-buffer submit after mesh color upload failure");
                    }
                    return std::unexpected(std::move(post_acquire_error));
                }
            }

            SDL_GPUTexture* mesh_depth = nullptr;
            SDL_GPUTexture* supersample_color = nullptr;
            std::uint32_t mesh_render_width = width;
            std::uint32_t mesh_render_height = height;
            if (!mesh_draws.empty() && packet.atmosphere.internal_render_scale_percent > 100U)
            {
                const ScaledRenderExtent scaled = ComputeSupersampledExtent(
                    width, height, packet.atmosphere.internal_render_scale_percent);
                if ((scaled.width > width || scaled.height > height) &&
                    impl_->EnsureInternalMeshColorTexture(
                        impl_->mesh_pipeline_format, scaled.width, scaled.height, supersample_color))
                {
                    mesh_render_width = scaled.width;
                    mesh_render_height = scaled.height;
                }
            }
            if (!mesh_draws.empty() &&
                !impl_->EnsureMeshDepthTexture(mesh_render_width, mesh_render_height, mesh_depth))
            {
                SetSdlErrorBounded(
                    post_acquire_error, "render frame mesh depth target create");
                if (!command_guard.Submit())
                {
                    AppendSdlErrorBounded(post_acquire_error,
                        "command-buffer submit after mesh depth target failure");
                }
                return std::unexpected(std::move(post_acquire_error));
            }

            SDL_GPUTexture* const mesh_color_target =
                supersample_color != nullptr ? supersample_color : swapchain;
            const bool recorded_target = mesh_draws.empty()
                                             ? RecordClearPass(
                                                   gpu_commands, swapchain, clear_color)
                                             : RecordMeshPass(gpu_commands, mesh_color_target,
                                                   clear_color, packet.atmosphere, mesh_draws,
                                                   std::span<const ResolvedMeshDraw>{
                                                       resolved_mesh_draws.data(),
                                                       mesh_draws.size()},
                                                   impl_->mesh_color_buffer,
                                                   impl_->mesh_fill_pipeline,
                                                   impl_->mesh_wireframe_pipeline,
                                                   impl_->mesh_textured_pipeline,
                                                   impl_->mesh_textured_alpha_blend_pipeline,
                                                   impl_->mesh_textured_additive_pipeline,
                                                   impl_->mesh_textured_subtractive_pipeline,
                                                   impl_->mesh_sampler, impl_->mesh_mip_sampler,
                                                   impl_->mesh_clamp_sampler,
                                                   impl_->mesh_clamp_mip_sampler,
                                                   impl_->mesh_aniso_sampler,
                                                   impl_->mesh_clamp_aniso_sampler, mesh_depth,
                                                   impl_->mesh_depth_format);
            if (recorded_target && supersample_color != nullptr)
            {
                const SDL_GPUBlitInfo resolve_blit{
                    .source = {
                        .texture = supersample_color,
                        .mip_level = 0U,
                        .layer_or_depth_plane = 0U,
                        .x = 0U,
                        .y = 0U,
                        .w = mesh_render_width,
                        .h = mesh_render_height,
                    },
                    .destination = {
                        .texture = swapchain,
                        .mip_level = 0U,
                        .layer_or_depth_plane = 0U,
                        .x = 0U,
                        .y = 0U,
                        .w = width,
                        .h = height,
                    },
                    .load_op = SDL_GPU_LOADOP_DONT_CARE,
                    .clear_color = {},
                    .flip_mode = SDL_FLIP_NONE,
                    .filter = SDL_GPU_FILTER_LINEAR,
                    .cycle = false,
                };
                SDL_BlitGPUTexture(gpu_commands, &resolve_blit);
            }
            if (!recorded_target)
            {
                SetSdlErrorBounded(post_acquire_error, "SDL_BeginGPURenderPass");
                if (!command_guard.Submit())
                {
                    AppendSdlErrorBounded(post_acquire_error,
                        "command-buffer submit after render-pass failure");
                }
                return std::unexpected(std::move(post_acquire_error));
            }

            RecordTextureBlits(gpu_commands, swapchain,
                std::span<const PreparedTextureBlit>{
                    prepared_blits.data(), texture_draws.size()},
                &overlay_alpha_ctx);
        }

        if (impl_->headless)
        {
            SDL_GPUFence* const submitted_fence =
                SDL_SubmitGPUCommandBufferAndAcquireFence(command_guard.Take());
            if (submitted_fence == nullptr)
            {
                SetSdlErrorBounded(
                    post_acquire_error, "SDL_SubmitGPUCommandBufferAndAcquireFence");
                return std::unexpected(std::move(post_acquire_error));
            }
            impl_->headless_in_flight_fence = submitted_fence;
        }
        else if (!command_guard.Submit())
        {
            SetSdlErrorBounded(post_acquire_error, "SDL_SubmitGPUCommandBuffer");
            return std::unexpected(std::move(post_acquire_error));
        }

        SaturatingIncrement(impl_->frame_submissions);
        switch (submission_kind)
        {
        case FrameSubmissionKind::Blit:
            SaturatingIncrement(impl_->blit_submissions);
            SaturatingAdd(impl_->successful_blit_draws,
                static_cast<std::uint64_t>(texture_draws.size()));
            if (!mesh_draws.empty())
            {
                SaturatingIncrement(impl_->mesh_submissions);
                SaturatingAdd(impl_->successful_mesh_draws,
                    static_cast<std::uint64_t>(mesh_draws.size()));
            }
            break;
        case FrameSubmissionKind::Mesh:
            SaturatingIncrement(impl_->mesh_submissions);
            SaturatingAdd(impl_->successful_mesh_draws,
                static_cast<std::uint64_t>(mesh_draws.size()));
            break;
        case FrameSubmissionKind::Clear:
            SaturatingIncrement(impl_->clear_submissions);
            break;
        case FrameSubmissionKind::UnavailableSwapchain:
            SaturatingIncrement(impl_->unavailable_swapchain_submissions);
            break;
        }
        return {};
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected("render frame error allocation failed");
    }
    catch (...)
    {
        return std::unexpected("render frame failed unexpectedly");
    }
}

bool SdlGpuHost::SetRelativeMouseMode(const bool enabled) noexcept
{
    if (!impl_ || impl_->headless || impl_->window == nullptr)
        return false;
    return SDL_SetWindowRelativeMouseMode(impl_->window, enabled);
}

bool SdlGpuHost::RelativeMouseMode() const noexcept
{
    return impl_ && !impl_->headless && impl_->window != nullptr &&
           SDL_GetWindowRelativeMouseMode(impl_->window);
}

bool SdlGpuHost::headless() const noexcept
{
    return impl_ && impl_->headless;
}

runtime::RenderTexturePoolSnapshot SdlGpuHost::TextureSnapshot() const noexcept
{
    return impl_->texture_pool.Snapshot();
}

std::uint64_t SdlGpuHost::AvailableTextureBytes() const noexcept
{
    return impl_->texture_pool.AvailableLogicalBytes();
}

runtime::RenderMeshPoolSnapshot SdlGpuHost::MeshSnapshot() const noexcept
{
    return impl_->mesh_pool.Snapshot();
}

GpuHostSnapshot SdlGpuHost::Snapshot() const noexcept
{
    return GpuHostSnapshot{
        .textures = impl_->texture_pool.Snapshot(),
        .meshes = impl_->mesh_pool.Snapshot(),
        .successful_uploads = impl_->successful_uploads,
        .successful_upload_logical_bytes = impl_->successful_upload_logical_bytes,
        .successful_updates = impl_->successful_updates,
        .successful_update_logical_bytes = impl_->successful_update_logical_bytes,
        .successful_releases = impl_->successful_releases,
        .frame_submissions = impl_->frame_submissions,
        .blit_submissions = impl_->blit_submissions,
        .successful_blit_draws = impl_->successful_blit_draws,
        .clear_submissions = impl_->clear_submissions,
        .unavailable_swapchain_submissions = impl_->unavailable_swapchain_submissions,
        .rejected_nondefault_texture_handles =
            impl_->rejected_nondefault_texture_handles,
        .successful_mesh_uploads = impl_->successful_mesh_uploads,
        .successful_mesh_upload_logical_bytes =
            impl_->successful_mesh_upload_logical_bytes,
        .successful_mesh_releases = impl_->successful_mesh_releases,
        .mesh_submissions = impl_->mesh_submissions,
        .successful_mesh_draws = impl_->successful_mesh_draws,
        .rejected_nondefault_mesh_handles =
            impl_->rejected_nondefault_mesh_handles,
    };
}

std::string_view SdlGpuHost::driver_name() const noexcept
{
    return impl_->driver;
}
} // namespace omega::app
