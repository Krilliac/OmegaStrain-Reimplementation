#pragma once

#include "omega/runtime/render_frame_packet.h"
#include "omega/runtime/render_mesh.h"
#include "omega/runtime/render_texture.h"

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace omega::app
{
class SdlPlatformService;
namespace detail
{
struct SdlGpuHostTestAccess;
}

// Textured fills normally receive a diagnostic key light. A mesh whose
// vertex stream already supplies lighting can request just that modulation.
enum class TexturedMeshLighting : std::uint8_t
{
    Directional,
    VertexOnly,
};

// Borrowed in-place vertex update for one resident mesh generation. All spans remain
// caller-owned and are consumed synchronously during submission; no span is retained.
// positions must match the resident mesh position count; uvs, normals, and vertex_colors are
// optional (empty preserves the existing GPU buffer contents; non-empty must match the
// resident position count). All components must be finite.
struct RenderMeshVertexUpdate
{
    runtime::RenderMeshHandle handle{};
    std::span<const asset::Float3IR> positions{};
    std::span<const std::array<float, 2U>> uvs{};
    std::span<const asset::Float3IR> normals{};
    std::span<const asset::Float3IR> vertex_colors{};
};

// Aggregate-only main/render-thread diagnostics. Counters saturate instead of wrapping and expose
// no backend pointer, pool identity, texture identity, input identity, or source metadata.
struct GpuHostSnapshot
{
    runtime::RenderTexturePoolSnapshot textures;
    runtime::RenderMeshPoolSnapshot meshes;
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

    friend constexpr bool operator==(
        const GpuHostSnapshot&, const GpuHostSnapshot&) noexcept = default;
};

static_assert(std::is_trivially_copyable_v<GpuHostSnapshot>);
static_assert(std::is_standard_layout_v<GpuHostSnapshot>);

enum class SdlGpuWindowIdentity : std::uint8_t
{
    NativeRuntime = 0U,
    DeveloperDiagnostics = 1U,
};

enum class SdlGpuPresentationMode : std::uint8_t
{
    Windowed = 0U,
    HeadlessOffscreen = 1U,
};

inline constexpr char kHeadlessEnvironmentVariable[] = "OPENOMEGA_HEADLESS";

// [any thread; pure] Exact "1" enables headless offscreen presentation; all other values disable.
[[nodiscard]] bool ResolveHeadlessPolicy(const char* value) noexcept;
// [any thread] Reads kHeadlessEnvironmentVariable via SDL_getenv and applies ResolveHeadlessPolicy.
[[nodiscard]] bool ReadHeadlessPolicyFromEnvironment() noexcept;

// Non-hot-reloadable main/render-thread owner for SDL window and GPU resources.
class SdlGpuHost final
{
public:
    // [main/render thread] Creates fixed portable metadata pools and parallel backend slot tables.
    [[nodiscard]] static std::expected<SdlGpuHost, std::string> Create(
        const SdlPlatformService& platform, bool debug_device,
        runtime::RenderTexturePoolConfig texture_config = {},
        runtime::RenderMeshPoolConfig mesh_config = {},
        SdlGpuWindowIdentity window_identity =
            SdlGpuWindowIdentity::NativeRuntime,
        SdlGpuPresentationMode presentation_mode =
            SdlGpuPresentationMode::Windowed);

    // [main/render thread]
    ~SdlGpuHost();
    SdlGpuHost(SdlGpuHost&&) noexcept;
    SdlGpuHost& operator=(SdlGpuHost&&) noexcept = delete;
    SdlGpuHost(const SdlGpuHost&) = delete;
    SdlGpuHost& operator=(const SdlGpuHost&) = delete;

    // [main/render thread] Upload one tightly packed RGBA8 base and its optional
    // lower levels as a single resident texture. All descriptors and pixels are
    // borrowed through synchronous submission. No input pointer is retained.
    [[nodiscard]] std::expected<runtime::RenderTextureHandle, std::string>
        UploadRgba8Texture(runtime::Rgba8TextureUploadView upload);

    // [main/render thread] Updates single-level textures only. Width, height, handle
    // generation, and logical byte count remain unchanged; pixels are not retained after submit.
    [[nodiscard]] std::expected<void, std::string> UpdateRgba8Texture(
        const runtime::RenderTextureHandle& handle,
        runtime::Rgba8TextureUploadView upload);

    // [main/render thread] Waits for GPU idle before releasing one exact resident generation.
    [[nodiscard]] std::expected<void, std::string> ReleaseTexture(
        const runtime::RenderTextureHandle& handle);

    // [main/render thread] Synchronously uploads one renderer-neutral indexed triangle mesh. Every
    // borrowed span remains caller-owned and is retained only through command submission. The UV
    // span is optional (see RenderMeshUploadView) and must otherwise match the position count.
    [[nodiscard]] std::expected<runtime::RenderMeshHandle, std::string> UploadRenderMesh(
        runtime::RenderMeshUploadView upload,
        TexturedMeshLighting lighting = TexturedMeshLighting::Directional);

    // [main/render thread] Thin owned-IR convenience. No parsing or source metadata crosses the
    // backend boundary; the RenderMeshIR storage is borrowed only by the synchronous upload above.
    [[nodiscard]] std::expected<runtime::RenderMeshHandle, std::string> UploadRenderMesh(
        const asset::RenderMeshIR& mesh);

    // [main/render thread] Synchronously updates vertex streams (positions, plus optional normals
    // and vertex colors) of one resident mesh in place without waiting for GPU idle or recreating
    // GPU buffers. Handle generation, pool counts, and lighting mode remain unchanged; borrowed
    // spans are not retained after submission.
    [[nodiscard]] std::expected<void, std::string> UpdateRenderMeshVertices(
        const RenderMeshVertexUpdate& update);

    // [main/render thread] Transactionally validates all entries and updates their resident vertex
    // streams in place in a single copy pass without waiting for GPU idle or recreating GPU
    // buffers. An empty span succeeds as a no-op; any validation failure leaves all meshes
    // untouched. Borrowed spans are not retained after submission.
    [[nodiscard]] std::expected<void, std::string> UpdateRenderMeshVerticesBatch(
        std::span<const RenderMeshVertexUpdate> updates);

    // [main/render thread] Waits for GPU idle before releasing one exact resident mesh generation.
    [[nodiscard]] std::expected<void, std::string> ReleaseRenderMesh(
        const runtime::RenderMeshHandle& handle);

    // [main/render thread] Checked synchronization point; failure leaves residency unchanged.
    [[nodiscard]] std::expected<void, std::string> WaitForIdle();

    // [main/render thread] Synchronously consumes one owned renderer-neutral frame packet. Every
    // draw-list handle must resolve as a currently resident generation before any GPU work begins.
    // The packet's RGBA8 clear color applies to every available target clear; both lists empty
    // preserve clear-only rendering.
    [[nodiscard]] std::expected<void, std::string> RenderFrame(
        const runtime::RenderFramePacket& packet);

    // [main/render thread] Counter-neutral synchronous offscreen replay of one
    // already-validated renderer-neutral packet into the fixed 640x448 RGBA8
    // screenshot extent. Referenced generations remain caller-retained and
    // host-resident; only the bounded owned pixel vector escapes.
    [[nodiscard]] std::expected<
        std::vector<runtime::RenderClearColorRgba8>, std::string>
    CaptureFrameRgba8(const runtime::RenderFramePacket& packet);

    // [main/render thread] Counter-neutral synchronous offscreen replay of one
    // already-validated renderer-neutral packet into a caller-requested RGBA8
    // extent within [64..2560] x [64..1792]. Referenced generations remain
    // caller-retained and host-resident; all temporary GPU targets are released
    // before return and only the bounded flat RGBA8 byte vector escapes.
    [[nodiscard]] std::expected<std::vector<std::uint8_t>, std::string>
    CaptureScaledFrameRgba8(const runtime::RenderFramePacket& packet,
        std::uint32_t width, std::uint32_t height) const;

    // [main/render thread] Enables or disables SDL relative mouse mode on the host window.
    // Returns false cleanly when headless or moved-from (no window).
    bool SetRelativeMouseMode(bool enabled) noexcept;
    [[nodiscard]] bool RelativeMouseMode() const noexcept;
    [[nodiscard]] bool headless() const noexcept;

    // [main/render thread] Aggregate-only snapshots; neither exposes a resource identity.
    [[nodiscard]] runtime::RenderTexturePoolSnapshot TextureSnapshot() const noexcept;
    [[nodiscard]] std::uint64_t AvailableTextureBytes() const noexcept;
    [[nodiscard]] runtime::RenderMeshPoolSnapshot MeshSnapshot() const noexcept;
    [[nodiscard]] GpuHostSnapshot Snapshot() const noexcept;
    [[nodiscard]] std::string_view driver_name() const noexcept;

private:
    friend struct detail::SdlGpuHostTestAccess;

    // Observe ownership without polling the GPU or exposing a backend handle.
    [[nodiscard]] bool HasHeadlessFenceForTesting() const noexcept;

    // [main/render thread, test access only] Returns four owned pixels from a temporary synthetic
    // 2x2 RGBA8 clear target. No backend resource, production counter, or residency escapes.
    [[nodiscard]] std::expected<
        std::array<runtime::RenderClearColorRgba8, 4U>, std::string>
        ReadbackClearForTesting(const runtime::RenderFramePacket& packet);

    // [main/render thread, test access only] Returns sixteen owned row-major pixels from a
    // temporary synthetic 4x4 RGBA8 target. Referenced generations remain caller-retained and
    // host-resident; no backend resource, production counter, or residency escapes.
    [[nodiscard]] std::expected<
        std::array<runtime::RenderClearColorRgba8, 16U>, std::string>
        ReadbackBlitsForTesting(const runtime::RenderFramePacket& packet);

    // [main/render thread, test access only] Returns sixty-four owned row-major pixels from a
    // temporary synthetic 8x8 RGBA8 target after the packet's indexed mesh pass and ordered texture
    // overlays. Production counters and resource residency remain unchanged.
    [[nodiscard]] std::expected<
        std::array<runtime::RenderClearColorRgba8, 64U>, std::string>
        ReadbackMeshesForTesting(const runtime::RenderFramePacket& packet);

    // Shared bounded offscreen renderer for production capture and the 8x8
    // mesh probe. Width/height must be nonzero and no larger than the fixed
    // production screenshot extent.
    [[nodiscard]] std::expected<
        std::vector<runtime::RenderClearColorRgba8>, std::string>
        ReadbackFrameRgba8(const runtime::RenderFramePacket& packet,
            std::uint32_t width, std::uint32_t height);

    struct Impl;
    explicit SdlGpuHost(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};
} // namespace omega::app
