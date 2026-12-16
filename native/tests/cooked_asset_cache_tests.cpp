#include "omega/asset/cooked_asset_container.h"
#include "omega/runtime/cooked_asset_cache.h"
#include "omega/runtime/cooked_sandbox_loader.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace
{
using namespace omega::asset;
using namespace omega::runtime;

int g_failures = 0;

void Expect(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

struct ScopedTempDirectory final
{
    std::filesystem::path path;

    explicit ScopedTempDirectory(const std::string_view prefix)
    {
        const auto stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        path = std::filesystem::temp_directory_path() /
            (std::string(prefix) + "_" + std::to_string(stamp));
        std::error_code ec;
        std::filesystem::create_directories(path, ec);
    }

    ~ScopedTempDirectory()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    ScopedTempDirectory(const ScopedTempDirectory&) = delete;
    ScopedTempDirectory& operator=(const ScopedTempDirectory&) = delete;
};

[[nodiscard]] SpatialMeshIR MakeSampleSpatialMesh(const float offset_x = 0.0F)
{
    SpatialMeshIR mesh{};
    mesh.vertices = {
        Float3IR{-2.0F + offset_x, 0.0F, -1.5F},
        Float3IR{2.0F + offset_x, 0.0F, -1.5F},
        Float3IR{0.0F + offset_x, 3.5F, 1.25F},
    };
    mesh.triangles = {
        SpatialTriangleIR{.vertex_indices = {0U, 1U, 2U}},
    };
    mesh.leaf_triangle_references = {0U};

    SpatialLeafIR leaf{};
    leaf.bounds = Bounds3IR{
        .minimum = Float3IR{-2.0F + offset_x, 0.0F, -1.5F},
        .maximum = Float3IR{2.0F + offset_x, 3.5F, 1.25F},
    };
    leaf.first_triangle_reference = 0U;
    leaf.triangle_reference_count = 1U;

    mesh.leaves = {leaf};
    mesh.root = SpatialElementRefIR{
        .kind = SpatialElementKind::Leaf,
        .index = 0U,
    };
    return mesh;
}

[[nodiscard]] MaterialCatalogIR MakeSampleMaterialCatalog(const std::string_view prefix = "mat")
{
    MaterialCatalogIR catalog{};
    catalog.names = {
        std::string(prefix) + "_albedo",
        std::string(prefix) + "_detail",
    };
    catalog.materials = {
        MaterialCatalogEntryIR{.name_indices = {0U, 0U, 0U}, .name_count = 1U},
        MaterialCatalogEntryIR{.name_indices = {0U, 1U, 0U}, .name_count = 2U},
    };
    return catalog;
}

[[nodiscard]] TextureStorageIR MakeSampleTextureStorage(const std::byte first_pixel = std::byte{0x11U})
{
    TextureStorageIR texture{};
    texture.width = 2U;
    texture.height = 2U;
    texture.sample_encoding = TextureSampleEncoding::Indexed8;

    TextureStoragePlaneIR plane{};
    plane.width = 2U;
    plane.height = 2U;
    plane.element_encoding = TextureTransferElementEncoding::Packed8;
    plane.bytes = {first_pixel, std::byte{0x22U}, std::byte{0x33U}, std::byte{0x44U}};

    TexturePaletteStorageIR palette{};
    palette.width = 2U;
    palette.height = 1U;
    palette.entries = {
        std::array<std::byte, 4>{std::byte{0x10U}, std::byte{0x20U}, std::byte{0x30U}, std::byte{0xFFU}},
        std::array<std::byte, 4>{std::byte{0xAAU}, std::byte{0xBBU}, std::byte{0xCCU}, std::byte{0xFFU}},
    };

    TextureStorageBlockIR block{};
    block.planes = {plane};
    block.palette = palette;
    texture.blocks = {block};
    return texture;
}

[[nodiscard]] MonoPcm16IR MakeSampleMonoPcm16(const std::uint32_t sample_rate_hz = 22050U)
{
    MonoPcm16IR pcm{};
    pcm.sample_rate_hz = sample_rate_hz;
    pcm.samples = {
        static_cast<std::int16_t>(-1024),
        static_cast<std::int16_t>(0),
        static_cast<std::int16_t>(1024),
        static_cast<std::int16_t>(2048),
    };
    pcm.source_frames = {
        AudioSourceFrameIR{.sample_offset = 0U, .source_flags = 0x00U},
        AudioSourceFrameIR{.sample_offset = 4U, .source_flags = 0x01U},
    };
    return pcm;
}

[[nodiscard]] ModelIR MakeSampleModel(const std::string_view root_name = "root_joint")
{
    ModelIR model{};
    model.mesh.positions = {
        Float3IR{0.0F, 0.0F, 0.0F},
        Float3IR{1.0F, 0.0F, 0.0F},
        Float3IR{0.0F, 2.0F, 0.5F},
    };
    model.mesh.triangle_indices = {0U, 1U, 2U};

    SkeletonIR skeleton{};
    JointIR root{};
    root.name = std::string(root_name);
    root.parent_index = std::nullopt;
    root.local_bind_transform = kIdentityMatrix4x4IR;

    JointIR child{};
    child.name = "child_joint";
    child.parent_index = 0U;
    child.local_bind_transform = kIdentityMatrix4x4IR;

    skeleton.joints = {root, child};
    model.skeleton = skeleton;
    model.skin_influences = std::vector<SkinInfluenceIR>{
        SkinInfluenceIR{
            .joint_indices = {0U, 0U, 0U, 0U},
            .weights = {1.0F, 0.0F, 0.0F, 0.0F},
            .used_influences = 1U,
        },
        SkinInfluenceIR{
            .joint_indices = {0U, 1U, 0U, 0U},
            .weights = {0.5F, 0.5F, 0.0F, 0.0F},
            .used_influences = 2U,
        },
        SkinInfluenceIR{
            .joint_indices = {0U, 0U, 0U, 0U},
            .weights = {0.0F, 0.0F, 0.0F, 0.0F},
            .used_influences = 0U,
        },
    };
    return model;
}

[[nodiscard]] CookedAssetPackage MakeFiveKindPackage()
{
    CookedAssetPackage pkg{};
    // Intentionally unsorted to verify O(log N) canonical sorting inside snapshot.
    pkg.chunks = {
        CookedAssetChunk{.key = "models/hero", .payload = MakeSampleModel("hero_root")},
        CookedAssetChunk{.key = "audio/confirm", .payload = MakeSampleMonoPcm16(22050U)},
        CookedAssetChunk{.key = "textures/panel", .payload = MakeSampleTextureStorage(std::byte{0x11U})},
        CookedAssetChunk{.key = "materials/core", .payload = MakeSampleMaterialCatalog("core")},
        CookedAssetChunk{.key = "world/cell_01", .payload = MakeSampleSpatialMesh(0.0F)},
        // Same key across a different chunk kind must coexist cleanly.
        CookedAssetChunk{.key = "shared/item", .payload = MakeSampleSpatialMesh(5.0F)},
        CookedAssetChunk{.key = "shared/item", .payload = MakeSampleMonoPcm16(44100U)},
    };
    return pkg;
}

void TestDependencyGraphValidationAndLimits()
{
    {
        CookedDependencyGraphLimits bad{};
        bad.maximum_nodes = 0U;
        const auto res = CookedDependencyGraph::Create(bad);
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidConfiguration,
               "DAG rejects zero maximum_nodes");
    }
    {
        CookedDependencyGraphLimits bad{};
        bad.maximum_nodes = kCookedDependencyGraphHardLimits.maximum_nodes + 1U;
        const auto res = CookedDependencyGraph::Create(bad);
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidConfiguration,
               "DAG rejects widened maximum_nodes");
    }
    {
        CookedDependencyGraphLimits bad{};
        bad.maximum_edges = kCookedDependencyGraphHardLimits.maximum_edges + 1U;
        const auto res = CookedDependencyGraph::Create(bad);
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidConfiguration,
               "DAG rejects widened maximum_edges");
    }
    {
        CookedDependencyGraphLimits bad{};
        bad.maximum_key_bytes = kCookedDependencyGraphHardLimits.maximum_key_bytes + 1U;
        const auto res = CookedDependencyGraph::Create(bad);
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidConfiguration,
               "DAG rejects widened maximum_key_bytes");
    }

    auto graph_res = CookedDependencyGraph::Create(CookedDependencyGraphLimits{
        .maximum_nodes = 3U,
        .maximum_edges = 2U,
        .maximum_key_bytes = 32U,
    });
    Expect(graph_res.has_value(), "DAG Create with valid tightened limits succeeds");
    if (!graph_res.has_value())
        return;

    auto graph = std::move(*graph_res);

    // Invalid keys & cast enum rejection
    const auto bad_kind = static_cast<CookedChunkKind>(99U);
    Expect(!graph.AddNode(CookedAssetId{.kind = bad_kind, .key = "valid/key"}).has_value(),
           "DAG rejects out-of-range CookedChunkKind");
    Expect(!graph.AddNode(CookedAssetId{.kind = CookedChunkKind::Model, .key = ""}).has_value(),
           "DAG rejects empty key");
    Expect(!graph.AddNode(CookedAssetId{.kind = CookedChunkKind::Model, .key = "/leading"}).has_value(),
           "DAG rejects leading slash key");
    Expect(!graph.AddNode(CookedAssetId{.kind = CookedChunkKind::Model, .key = "a/../b"}).has_value(),
           "DAG rejects traversal segment key");
    Expect(!graph.AddNode(CookedAssetId{.kind = CookedChunkKind::Model, .key = "a//b"}).has_value(),
           "DAG rejects double slash key");
    Expect(!graph.AddNode(CookedAssetId{.kind = CookedChunkKind::Model, .key = "bad space"}).has_value(),
           "DAG rejects whitespace key");
    Expect(!graph.AddNode(CookedAssetId{
               .kind = CookedChunkKind::Model,
               .key = std::string(33U, 'a'),
           }).has_value(),
           "DAG rejects key exceeding configured maximum_key_bytes");

    const CookedAssetId n1{.kind = CookedChunkKind::TextureStorage, .key = "shared/a"};
    const CookedAssetId n2{.kind = CookedChunkKind::MaterialCatalog, .key = "shared/a"};
    const CookedAssetId n3{.kind = CookedChunkKind::Model, .key = "models/b"};
    const CookedAssetId n4{.kind = CookedChunkKind::SpatialMesh, .key = "world/c"};

    Expect(graph.AddNode(n1).has_value(), "DAG adds first node");
    const auto dup = graph.AddNode(n1);
    Expect(!dup.has_value() && dup.error().code == CookedCacheErrorCode::DuplicateNode,
           "DAG rejects duplicate (kind, key) node");
    Expect(graph.AddNode(n2).has_value(), "DAG allows same key with different kind");
    Expect(graph.AddNode(n3).has_value(), "DAG adds third node up to budget");
    const auto over_nodes = graph.AddNode(n4);
    Expect(!over_nodes.has_value() && over_nodes.error().code == CookedCacheErrorCode::BudgetExceeded,
           "DAG rejects node exceeding maximum_nodes");

    Expect(graph.AddDependency(n2, n1).has_value(), "DAG adds first edge");
    const auto dup_edge = graph.AddDependency(n2, n1);
    Expect(!dup_edge.has_value() && dup_edge.error().code == CookedCacheErrorCode::DuplicateEdge,
           "DAG rejects duplicate edge");
    Expect(graph.AddDependency(n3, n2).has_value(), "DAG adds second edge up to budget");
    const auto over_edges = graph.AddDependency(n3, n1);
    Expect(!over_edges.has_value() && over_edges.error().code == CookedCacheErrorCode::BudgetExceeded,
           "DAG rejects edge exceeding maximum_edges");

    // Move semantics
    CookedDependencyGraph moved = std::move(graph);
    Expect(graph.NodeCount() == 0U && graph.EdgeCount() == 0U,
           "Moved-from DAG is empty");
    Expect(moved.NodeCount() == 3U && moved.EdgeCount() == 2U,
           "Moved-to DAG preserves nodes and edges");
}

void TestDependencyGraphTopologicalOrderAndErrors()
{
    const CookedAssetId tex_a{.kind = CookedChunkKind::TextureStorage, .key = "tex/a"};
    const CookedAssetId tex_b{.kind = CookedChunkKind::TextureStorage, .key = "tex/b"};
    const CookedAssetId mat_m{.kind = CookedChunkKind::MaterialCatalog, .key = "mat/m"};
    const CookedAssetId audio_s{.kind = CookedChunkKind::MonoPcm16, .key = "audio/s"};
    const CookedAssetId model_h{.kind = CookedChunkKind::Model, .key = "model/h"};
    const CookedAssetId mesh_w{.kind = CookedChunkKind::SpatialMesh, .key = "world/w"};

    // Build identical graph in two opposite insertion orders and compare load order.
    auto g1_res = CookedDependencyGraph::Create();
    auto g2_res = CookedDependencyGraph::Create();
    Expect(g1_res.has_value() && g2_res.has_value(), "Create two DAGs");
    if (!g1_res.has_value() || !g2_res.has_value())
        return;

    auto g1 = std::move(*g1_res);
    auto g2 = std::move(*g2_res);

    const std::vector<CookedAssetId> nodes_fwd = {tex_a, tex_b, mat_m, audio_s, model_h, mesh_w};
    for (const auto& n : nodes_fwd)
        Expect(g1.AddNode(n).has_value(), "g1 AddNode");
    for (auto it = nodes_fwd.rbegin(); it != nodes_fwd.rend(); ++it)
        Expect(g2.AddNode(*it).has_value(), "g2 AddNode reverse");

    // Dependencies:
    // mat_m depends on tex_a, tex_b
    // model_h depends on mat_m
    // mesh_w depends on mat_m, audio_s
    const std::vector<std::pair<CookedAssetId, CookedAssetId>> edges = {
        {mat_m, tex_a},
        {mat_m, tex_b},
        {model_h, mat_m},
        {mesh_w, mat_m},
        {mesh_w, audio_s},
    };
    for (const auto& [dep, req] : edges)
        Expect(g1.AddDependency(dep, req).has_value(), "g1 AddDependency");
    for (auto it = edges.rbegin(); it != edges.rend(); ++it)
        Expect(g2.AddDependency(it->first, it->second).has_value(), "g2 AddDependency reverse");

    const auto order1 = g1.ComputeLoadOrder();
    const auto order2 = g2.ComputeLoadOrder();
    Expect(order1.has_value() && order2.has_value(), "Acyclic DAG computes load order");
    if (order1.has_value() && order2.has_value())
    {
        Expect(*order1 == *order2, "Topological load order is deterministic independent of insertion order");

        // Exact expected lexicographical Kahn order:
        // Initial zero-indegree set: {tex_a(3), tex_b(3), audio_s(4)}
        // Pop tex_a -> pop tex_b -> unlocks mat_m(2) -> pop mat_m(2) -> unlocks model_h(5)
        // Ready set: {audio_s(4), model_h(5)} -> pop audio_s(4) -> unlocks mesh_w(1)
        // Ready set: {mesh_w(1), model_h(5)} -> pop mesh_w(1) -> pop model_h(5)
        const std::vector<CookedAssetId> expected = {
            tex_a, tex_b, mat_m, audio_s, mesh_w, model_h,
        };
        Expect(*order1 == expected, "Topological load order matches exact dependency-first lexicographical order");
    }

    // Missing dependency target
    {
        auto g = *CookedDependencyGraph::Create();
        Expect(g.AddNode(model_h).has_value(), "add model_h");
        Expect(g.AddDependency(model_h, mat_m).has_value(), "add edge to missing mat_m");
        const auto res = g.ComputeLoadOrder();
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::MissingDependency,
               "Missing dependency target fails with MissingDependency");
    }

    // Missing dependent source
    {
        auto g = *CookedDependencyGraph::Create();
        Expect(g.AddNode(mat_m).has_value(), "add mat_m");
        Expect(g.AddDependency(model_h, mat_m).has_value(), "add edge from missing model_h");
        const auto res = g.ComputeLoadOrder();
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::MissingDependency,
               "Missing dependent source fails with MissingDependency");
    }

    // Self-loop cycle
    {
        auto g = *CookedDependencyGraph::Create();
        Expect(g.AddNode(tex_a).has_value(), "add tex_a");
        Expect(g.AddDependency(tex_a, tex_a).has_value(), "add self-loop");
        const auto res = g.ComputeLoadOrder();
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::CycleDetected,
               "Self-loop fails with CycleDetected");
    }

    // 2-node cycle
    {
        auto g = *CookedDependencyGraph::Create();
        Expect(g.AddNode(tex_a).has_value(), "add tex_a");
        Expect(g.AddNode(tex_b).has_value(), "add tex_b");
        Expect(g.AddDependency(tex_a, tex_b).has_value(), "tex_a -> tex_b");
        Expect(g.AddDependency(tex_b, tex_a).has_value(), "tex_b -> tex_a");
        const auto res = g.ComputeLoadOrder();
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::CycleDetected,
               "2-node cycle fails with CycleDetected");
    }

    // 3-node cycle alongside an independent acyclic node
    {
        auto g = *CookedDependencyGraph::Create();
        Expect(g.AddNode(audio_s).has_value(), "add independent audio_s");
        Expect(g.AddNode(tex_a).has_value(), "add tex_a");
        Expect(g.AddNode(mat_m).has_value(), "add mat_m");
        Expect(g.AddNode(model_h).has_value(), "add model_h");
        Expect(g.AddDependency(tex_a, mat_m).has_value(), "tex_a -> mat_m");
        Expect(g.AddDependency(mat_m, model_h).has_value(), "mat_m -> model_h");
        Expect(g.AddDependency(model_h, tex_a).has_value(), "model_h -> tex_a");
        const auto res = g.ComputeLoadOrder();
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::CycleDetected,
               "3-node cycle fails with CycleDetected");
    }
}

void TestCacheConfigAndEmptyState()
{
    {
        CookedAssetCacheConfig bad{};
        bad.maximum_generations = 0U;
        const auto res = CookedAssetCache::Create(bad);
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidConfiguration,
               "Cache rejects zero maximum_generations");
    }
    {
        CookedAssetCacheConfig bad{};
        bad.maximum_generations = kCookedCacheHardMaxGenerations + 1U;
        const auto res = CookedAssetCache::Create(bad);
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidConfiguration,
               "Cache rejects widened maximum_generations");
    }
    {
        CookedAssetCacheConfig bad{};
        bad.maximum_total_chunks = kCookedCacheHardMaxTotalChunks + 1U;
        const auto res = CookedAssetCache::Create(bad);
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidConfiguration,
               "Cache rejects widened maximum_total_chunks");
    }
    {
        CookedAssetCacheConfig bad{};
        bad.maximum_total_bytes = kCookedCacheHardMaxTotalBytes + 1U;
        const auto res = CookedAssetCache::Create(bad);
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidConfiguration,
               "Cache rejects widened maximum_total_bytes");
    }
    {
        CookedAssetCacheConfig bad{};
        bad.container_limits.maximum_chunks = CookedContainerLimits{}.maximum_chunks + 1U;
        const auto res = CookedAssetCache::Create(bad);
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidConfiguration,
               "Cache rejects widened container_limits");
    }
    {
        CookedAssetCacheConfig bad{};
        bad.container_limits.maximum_package_bytes = kCookedContainerHeaderBytes - 1U;
        bad.container_limits.maximum_payload_bytes = kCookedContainerHeaderBytes - 1U;
        const auto res = CookedAssetCache::Create(bad);
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidConfiguration,
               "Cache rejects maximum_package_bytes below kCookedContainerHeaderBytes");
    }
    {
        CookedAssetCacheConfig bad{};
        bad.container_limits.maximum_package_bytes = 1024U;
        bad.container_limits.maximum_payload_bytes = 2048U;
        const auto res = CookedAssetCache::Create(bad);
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidConfiguration,
               "Cache rejects maximum_payload_bytes exceeding maximum_package_bytes");
    }
    {
        CookedAssetCacheConfig exact_min{};
        exact_min.container_limits.maximum_package_bytes = kCookedContainerHeaderBytes;
        exact_min.container_limits.maximum_payload_bytes = kCookedContainerHeaderBytes;
        const auto res = CookedAssetCache::Create(exact_min);
        Expect(res.has_value(),
               "Cache accepts exact kCookedContainerHeaderBytes lower bound");
    }

    auto cache_res = CookedAssetCache::Create();
    Expect(cache_res.has_value(), "Default CookedAssetCache::Create succeeds");
    if (!cache_res.has_value())
        return;

    auto cache = std::move(*cache_res);
    Expect(cache.ActiveGeneration() == 0U, "Empty cache active generation is 0");
    Expect(cache.ActiveSnapshot() == nullptr, "Empty cache active snapshot is null");
    Expect(cache.RetainedGenerationCount() == 0U, "Empty cache has 0 retained generations");
    Expect(cache.RetainedChunkCount() == 0U, "Empty cache has 0 retained chunks");
    Expect(cache.RetainedBytes() == 0U, "Empty cache has 0 retained bytes");
    Expect(cache.FindSpatialMesh("world/cell_01") == nullptr, "Empty cache lookup returns nullptr");
    Expect(cache.RetireOldGenerations() == 0U, "Empty cache RetireOldGenerations returns 0");
}

void TestInitialPublishAndTypedLookupsAllFiveKinds()
{
    auto cache = *CookedAssetCache::Create();
    const auto pkg = MakeFiveKindPackage();

    const auto gen = cache.PublishPackage(pkg);
    Expect(gen.has_value() && *gen == 1U, "Initial PublishPackage returns generation 1");
    Expect(cache.ActiveGeneration() == 1U, "ActiveGeneration is 1");
    Expect(cache.RetainedGenerationCount() == 1U, "RetainedGenerationCount is 1");
    Expect(cache.RetainedChunkCount() == pkg.chunks.size(), "RetainedChunkCount matches package");
    Expect(cache.RetainedBytes() > 0U, "RetainedBytes is positive");

    const auto snap = cache.ActiveSnapshot();
    Expect(snap != nullptr, "ActiveSnapshot is non-null");
    if (snap == nullptr)
        return;

    Expect(snap->generation() == 1U, "Snapshot generation is 1");
    Expect(snap->ChunkCount() == pkg.chunks.size(), "Snapshot chunk count matches");

    const auto mesh = cache.FindSpatialMesh("world/cell_01");
    Expect(mesh != nullptr && *mesh == MakeSampleSpatialMesh(0.0F),
           "FindSpatialMesh returns exact SpatialMeshIR");

    const auto materials = cache.FindMaterialCatalog("materials/core");
    Expect(materials != nullptr && *materials == MakeSampleMaterialCatalog("core"),
           "FindMaterialCatalog returns exact MaterialCatalogIR");

    const auto texture = cache.FindTextureStorage("textures/panel");
    Expect(texture != nullptr && *texture == MakeSampleTextureStorage(std::byte{0x11U}),
           "FindTextureStorage returns exact TextureStorageIR");

    const auto audio = cache.FindMonoPcm16("audio/confirm");
    Expect(audio != nullptr && *audio == MakeSampleMonoPcm16(22050U),
           "FindMonoPcm16 returns exact MonoPcm16IR");

    const auto model = cache.FindModel("models/hero");
    Expect(model != nullptr && *model == MakeSampleModel("hero_root"),
           "FindModel returns exact ModelIR");

    // Same key across distinct chunk kinds
    const auto shared_mesh = cache.FindSpatialMesh("shared/item");
    const auto shared_audio = cache.FindMonoPcm16("shared/item");
    Expect(shared_mesh != nullptr && *shared_mesh == MakeSampleSpatialMesh(5.0F),
           "Shared key SpatialMesh lookup succeeds");
    Expect(shared_audio != nullptr && *shared_audio == MakeSampleMonoPcm16(44100U),
           "Shared key MonoPcm16 lookup succeeds");
    Expect(cache.FindModel("shared/item") == nullptr,
           "Shared key wrong kind returns nullptr");
    Expect(cache.Find(static_cast<CookedChunkKind>(77U), "world/cell_01") == nullptr,
           "Out-of-range CookedChunkKind Find returns nullptr");
    Expect(cache.FindSpatialMesh("world/missing") == nullptr,
           "Missing key returns nullptr");
}

void TestHotReloadGenerationsAndRetirement()
{
    auto cache = *CookedAssetCache::Create();
    const auto gen1 = cache.PublishPackage(MakeFiveKindPackage());
    Expect(gen1.has_value() && *gen1 == 1U, "Publish gen 1");

    // Hold immutable handles to gen 1 snapshot and individual typed chunks.
    const auto snap1 = cache.ActiveSnapshot();
    const auto mesh1 = cache.FindSpatialMesh("world/cell_01");
    const auto audio1 = cache.FindMonoPcm16("audio/confirm");
    Expect(snap1 != nullptr && mesh1 != nullptr && audio1 != nullptr,
           "Captured gen 1 handles are non-null");

    // Build generation 2: updated mesh, removed audio/confirm, added new texture.
    CookedAssetPackage pkg2{};
    pkg2.chunks = {
        CookedAssetChunk{.key = "world/cell_01", .payload = MakeSampleSpatialMesh(42.0F)},
        CookedAssetChunk{.key = "textures/reloaded", .payload = MakeSampleTextureStorage(std::byte{0x99U})},
    };
    const auto gen2 = cache.PublishPackage(std::move(pkg2));
    Expect(gen2.has_value() && *gen2 == 2U, "Hot reload PublishPackage returns generation 2");
    Expect(cache.ActiveGeneration() == 2U, "ActiveGeneration advanced to 2");
    Expect(cache.RetainedGenerationCount() == 2U, "Both gen 1 and gen 2 retained before retirement");

    const auto snap2 = cache.ActiveSnapshot();
    Expect(snap2 != nullptr && snap2->generation() == 2U, "ActiveSnapshot is generation 2");
    const auto mesh2 = cache.FindSpatialMesh("world/cell_01");
    Expect(mesh2 != nullptr && *mesh2 == MakeSampleSpatialMesh(42.0F),
           "Active cache serves updated gen 2 mesh");
    Expect(cache.FindMonoPcm16("audio/confirm") == nullptr,
           "Removed chunk absent from gen 2");
    const auto tex2 = cache.FindTextureStorage("textures/reloaded");
    Expect(tex2 != nullptr && *tex2 == MakeSampleTextureStorage(std::byte{0x99U}),
           "Added chunk visible in gen 2");

    // Retire gen 1 from cache budget accounting; held shared_ptrs MUST remain valid.
    const std::size_t retired = cache.RetireOldGenerations();
    Expect(retired == 1U, "RetireOldGenerations retired exactly 1 old generation");
    Expect(cache.RetainedGenerationCount() == 1U, "Only active generation remains retained");
    Expect(cache.RetainedChunkCount() == 2U, "RetainedChunkCount reflects only gen 2");
    Expect(snap2 != nullptr && cache.RetainedBytes() == snap2->logical_bytes(),
           "RetainedBytes reflects only gen 2");
    Expect(cache.RetireOldGenerations() == 0U, "Second RetireOldGenerations is a no-op");

    // Verify previously captured gen 1 snapshot and chunk pointers are completely intact.
    Expect(snap1->generation() == 1U, "Held gen 1 snapshot still reports generation 1");
    const auto mesh1_from_snap = snap1->FindSpatialMesh("world/cell_01");
    Expect(mesh1_from_snap != nullptr && *mesh1_from_snap == MakeSampleSpatialMesh(0.0F),
           "Held gen 1 snapshot still serves exact gen 1 mesh after retirement");
    Expect(*mesh1 == MakeSampleSpatialMesh(0.0F),
           "Held gen 1 typed SpatialMeshIR shared_ptr remains valid after retirement");
    Expect(*audio1 == MakeSampleMonoPcm16(22050U),
           "Held gen 1 typed MonoPcm16IR shared_ptr remains valid after retirement");
}

void TestTransactionalFailurePreservesLiveGeneration()
{
    CookedAssetCacheConfig config{};
    config.maximum_generations = 2U;
    config.maximum_total_chunks = 10U;
    config.maximum_total_bytes = 65536U;

    auto cache = *CookedAssetCache::Create(config);
    const auto gen1 = cache.PublishPackage(MakeFiveKindPackage());
    Expect(gen1.has_value() && *gen1 == 1U, "Initial publish succeeds");

    const auto live_snap = cache.ActiveSnapshot();
    const std::uint64_t live_chunks = cache.RetainedChunkCount();
    const std::uint64_t live_bytes = cache.RetainedBytes();

    const auto assert_live_untouched = [&](const std::string_view context) {
        Expect(cache.ActiveGeneration() == 1U, context);
        Expect(cache.ActiveSnapshot() == live_snap, context);
        Expect(cache.RetainedGenerationCount() == 1U, context);
        Expect(cache.RetainedChunkCount() == live_chunks, context);
        Expect(cache.RetainedBytes() == live_bytes, context);
    };

    // 1. Duplicate (kind, key)
    {
        CookedAssetPackage bad{};
        bad.chunks = {
            CookedAssetChunk{.key = "world/dup", .payload = MakeSampleSpatialMesh()},
            CookedAssetChunk{.key = "world/dup", .payload = MakeSampleSpatialMesh()},
        };
        const auto res = cache.PublishPackage(std::move(bad));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::DuplicateChunkKey,
               "Duplicate chunk key rejected");
        assert_live_untouched("Live gen untouched after duplicate key");
    }

    // 2. Invalid asset key
    {
        CookedAssetPackage bad{};
        bad.chunks = {
            CookedAssetChunk{.key = "../escape", .payload = MakeSampleSpatialMesh()},
        };
        const auto res = cache.PublishPackage(std::move(bad));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidAssetId,
               "Invalid asset key rejected");
        assert_live_untouched("Live gen untouched after invalid key");
    }

    // 3. Non-finite float in SpatialMeshIR
    {
        SpatialMeshIR nan_mesh = MakeSampleSpatialMesh();
        nan_mesh.vertices[0].x = std::numeric_limits<float>::quiet_NaN();
        CookedAssetPackage bad{};
        bad.chunks = {CookedAssetChunk{.key = "world/nan", .payload = std::move(nan_mesh)}};
        const auto res = cache.PublishPackage(std::move(bad));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidSemanticData,
               "Non-finite SpatialMeshIR rejected");
        assert_live_untouched("Live gen untouched after NaN mesh");
    }

    // 4. Out-of-bounds triangle index in SpatialMeshIR
    {
        SpatialMeshIR oob_mesh = MakeSampleSpatialMesh();
        oob_mesh.triangles[0].vertex_indices[2] = 99U;
        CookedAssetPackage bad{};
        bad.chunks = {CookedAssetChunk{.key = "world/oob", .payload = std::move(oob_mesh)}};
        const auto res = cache.PublishPackage(std::move(bad));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidSemanticData,
               "Out-of-bounds SpatialMeshIR rejected");
        assert_live_untouched("Live gen untouched after OOB mesh");
    }

    // 5. Invalid MaterialCatalogIR
    {
        MaterialCatalogIR bad_mat = MakeSampleMaterialCatalog();
        bad_mat.materials[0].name_count = 4U;
        CookedAssetPackage bad{};
        bad.chunks = {CookedAssetChunk{.key = "materials/bad", .payload = std::move(bad_mat)}};
        const auto res = cache.PublishPackage(std::move(bad));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidSemanticData,
               "Invalid MaterialCatalogIR rejected");
        assert_live_untouched("Live gen untouched after invalid material catalog");
    }

    // 6. Invalid TextureStorageIR (out-of-range sample/transfer encoding)
    {
        TextureStorageIR bad_tex = MakeSampleTextureStorage();
        bad_tex.blocks[0].planes[0].element_encoding =
            static_cast<TextureTransferElementEncoding>(99U);
        CookedAssetPackage bad{};
        bad.chunks = {CookedAssetChunk{.key = "textures/bad", .payload = std::move(bad_tex)}};
        const auto res = cache.PublishPackage(std::move(bad));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidSemanticData,
               "Invalid TextureStorageIR rejected");
        assert_live_untouched("Live gen untouched after invalid texture");
    }

    // 7. Invalid MonoPcm16IR (source frame sample_offset out of range)
    {
        MonoPcm16IR bad_pcm = MakeSampleMonoPcm16(22050U);
        bad_pcm.source_frames[1].sample_offset = 999U;
        CookedAssetPackage bad{};
        bad.chunks = {CookedAssetChunk{.key = "audio/bad", .payload = std::move(bad_pcm)}};
        const auto res = cache.PublishPackage(std::move(bad));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidSemanticData,
               "Invalid MonoPcm16IR rejected");
        assert_live_untouched("Live gen untouched after invalid audio");
    }

    // 8. Invalid ModelIR (cyclic / forward parent_index)
    {
        ModelIR bad_model = MakeSampleModel();
        bad_model.skeleton->joints[0].parent_index = 1U;
        CookedAssetPackage bad{};
        bad.chunks = {CookedAssetChunk{.key = "models/bad", .payload = std::move(bad_model)}};
        const auto res = cache.PublishPackage(std::move(bad));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidSemanticData,
               "Invalid ModelIR rejected");
        assert_live_untouched("Live gen untouched after invalid model");
    }

    // 9. Budget exceeded: maximum_total_chunks (7 retained + 4 new = 11 > 10)
    {
        CookedAssetPackage over_chunks{};
        over_chunks.chunks = {
            CookedAssetChunk{.key = "audio/c1", .payload = MakeSampleMonoPcm16()},
            CookedAssetChunk{.key = "audio/c2", .payload = MakeSampleMonoPcm16()},
            CookedAssetChunk{.key = "audio/c3", .payload = MakeSampleMonoPcm16()},
            CookedAssetChunk{.key = "audio/c4", .payload = MakeSampleMonoPcm16()},
        };
        const auto res = cache.PublishPackage(std::move(over_chunks));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::BudgetExceeded,
               "Exceeding maximum_total_chunks fails with BudgetExceeded");
        assert_live_untouched("Live gen untouched after chunk budget failure");
    }

    // 10. Budget exceeded: maximum_generations (2 allowed; 3rd fails until retired)
    {
        CookedAssetPackage small_pkg{};
        small_pkg.chunks = {
            CookedAssetChunk{.key = "audio/gen2", .payload = MakeSampleMonoPcm16()},
        };
        const auto gen2 = cache.PublishPackage(std::move(small_pkg));
        Expect(gen2.has_value() && *gen2 == 2U, "Second generation fits within maximum_generations=2");

        CookedAssetPackage third_pkg{};
        third_pkg.chunks = {
            CookedAssetChunk{.key = "audio/gen3", .payload = MakeSampleMonoPcm16()},
        };
        const auto blocked = cache.PublishPackage(third_pkg);
        Expect(!blocked.has_value() && blocked.error().code == CookedCacheErrorCode::BudgetExceeded,
               "Third generation blocked by maximum_generations=2");
        Expect(cache.ActiveGeneration() == 2U, "ActiveGeneration stays 2 after generation budget block");

        Expect(cache.RetireOldGenerations() == 1U, "RetireOldGenerations frees generation slot");
        const auto gen3 = cache.PublishPackage(std::move(third_pkg));
        Expect(gen3.has_value() && *gen3 == 3U, "Publish succeeds after retiring old generations");
    }

    // 11. Budget exceeded: maximum_total_bytes
    {
        CookedAssetCacheConfig tight_bytes{};
        tight_bytes.maximum_total_bytes = 64U;
        auto tight_cache = *CookedAssetCache::Create(tight_bytes);
        const auto res = tight_cache.PublishPackage(MakeFiveKindPackage());
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::BudgetExceeded,
               "Exceeding maximum_total_bytes fails with BudgetExceeded");
        Expect(tight_cache.ActiveGeneration() == 0U && tight_cache.ActiveSnapshot() == nullptr,
               "Empty cache stays empty on byte budget failure");
    }

    // 12. Single-generation cache (maximum_generations == 1) distinguishes error message
    {
        CookedAssetCacheConfig single_gen{};
        single_gen.maximum_generations = 1U;
        auto single_cache = *CookedAssetCache::Create(single_gen);
        CookedAssetPackage p1{};
        p1.chunks = {CookedAssetChunk{.key = "audio/only", .payload = MakeSampleMonoPcm16()}};
        Expect(single_cache.PublishPackage(p1).has_value(), "Single-generation cache publishes gen 1");
        Expect(single_cache.RetireOldGenerations() == 0U, "Single-generation retire drops nothing");
        const auto second = single_cache.PublishPackage(p1);
        Expect(!second.has_value() && second.error().code == CookedCacheErrorCode::BudgetExceeded,
               "Single-generation cache rejects second publish with BudgetExceeded");
        Expect(second.error().message.find("retire old generations") == std::string_view::npos,
               "Single-generation cache error does not falsely advise retiring old generations");
    }

    // 13. ModelIR exceeding string/element budget reports BudgetExceeded (not InvalidSemanticData)
    {
        CookedAssetCacheConfig tight_model{};
        tight_model.container_limits.maximum_string_bytes = 16U;
        auto model_cache = *CookedAssetCache::Create(tight_model);
        ModelIR long_joint_model = MakeSampleModel("joint_name_exceeding_sixteen_bytes");
        CookedAssetPackage pkg{};
        pkg.chunks = {CookedAssetChunk{.key = "models/long", .payload = std::move(long_joint_model)}};
        const auto res = model_cache.PublishPackage(std::move(pkg));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::BudgetExceeded,
               "ModelIR exceeding maximum_string_bytes reports BudgetExceeded");
    }
    {
        // Valid ModelIR exceeding DecodeLimits default 1<<20 item cap (positions + indices > 1,048,576)
        // must succeed when within OOCOOK01 container_limits (4M per vector) and cache byte budget.
        constexpr std::size_t kVertexCount = 524289U;
        ModelIR large_model{};
        large_model.mesh.positions.assign(kVertexCount, Float3IR{0.0F, 1.0F, 0.0F});
        large_model.mesh.triangle_indices.assign(524292U, 0U);
        CookedAssetPackage pkg{};
        pkg.chunks = {CookedAssetChunk{.key = "models/large", .payload = std::move(large_model)}};
        auto large_cache = *CookedAssetCache::Create();
        const auto gen = large_cache.PublishPackage(std::move(pkg));
        Expect(gen.has_value() && *gen == 1U,
               "Valid ModelIR exceeding DecodeLimits default 1<<20 items succeeds within OOCOOK01 ceilings");
        const auto found = large_cache.FindModel("models/large");
        Expect(found != nullptr && found->mesh.positions.size() == kVertexCount,
               "Large ModelIR lookup succeeds after publish");
    }
}

void TestPublishFileAtomicHotReloadAndCorruptionSafety()
{
    ScopedTempDirectory temp_dir("omega_cooked_cache_test");
    const std::filesystem::path pkg_path = temp_dir.path / "scene_pack.oocook";

    auto cache = *CookedAssetCache::Create();

    // Write and publish generation 1 from file.
    const auto pkg1 = MakeFiveKindPackage();
    const auto write1 = WriteCookedPackageAtomic(pkg_path, pkg1);
    Expect(write1.has_value(), "WriteCookedPackageAtomic v1 succeeds");

    const auto gen1 = cache.PublishFile(pkg_path);
    Expect(gen1.has_value() && *gen1 == 1U, "PublishFile v1 returns generation 1");
    const auto snap1 = cache.ActiveSnapshot();
    Expect(snap1 != nullptr, "PublishFile v1 snapshot non-null");
    const auto model1 = cache.FindModel("models/hero");
    Expect(model1 != nullptr && *model1 == MakeSampleModel("hero_root"),
           "PublishFile v1 round-trips ModelIR");

    // Atomic file overwrite with generation 2 and hot reload via PublishFile.
    CookedAssetPackage pkg2{};
    pkg2.chunks = {
        CookedAssetChunk{.key = "models/hero", .payload = MakeSampleModel("hero_v2_root")},
        CookedAssetChunk{.key = "world/cell_01", .payload = MakeSampleSpatialMesh(12.5F)},
    };
    const auto write2 = WriteCookedPackageAtomic(pkg_path, pkg2);
    Expect(write2.has_value(), "WriteCookedPackageAtomic v2 succeeds");

    const auto gen2 = cache.PublishFile(pkg_path);
    Expect(gen2.has_value() && *gen2 == 2U, "PublishFile v2 returns generation 2");
    const auto snap2 = cache.ActiveSnapshot();
    const auto model2 = cache.FindModel("models/hero");
    Expect(model2 != nullptr && *model2 == MakeSampleModel("hero_v2_root"),
           "PublishFile v2 serves reloaded ModelIR");
    Expect(snap1->FindModel("models/hero") != nullptr &&
               *snap1->FindModel("models/hero") == MakeSampleModel("hero_root"),
           "Prior snapshot from PublishFile v1 remains valid after file hot reload");

    // Flip 1 bit in the file on disk -> PublishFile must fail closed and preserve gen 2.
    {
        std::fstream file(pkg_path, std::ios::binary | std::ios::in | std::ios::out);
        Expect(file.is_open(), "Open cooked file for corruption test");
        file.seekg(0, std::ios::end);
        const auto size = static_cast<std::streamoff>(file.tellg());
        Expect(size > static_cast<std::streamoff>(kCookedContainerHeaderBytes),
               "Cooked file has payload bytes");
        const std::streamoff flip_pos = size - static_cast<std::streamoff>(1);
        file.seekg(flip_pos);
        char byte_val = 0;
        file.read(&byte_val, 1);
        byte_val = static_cast<char>(static_cast<unsigned char>(byte_val) ^ 0x01U);
        file.seekp(flip_pos);
        file.write(&byte_val, 1);
        file.flush();
    }

    const auto corrupted = cache.PublishFile(pkg_path);
    Expect(!corrupted.has_value() && corrupted.error().code == CookedCacheErrorCode::ContainerError,
           "Corrupted OOCOOK01 file fails with ContainerError");
    Expect(corrupted.error().message.find("scene_pack") == std::string_view::npos,
           "ContainerError message is identity-free (contains no file path)");
    Expect(cache.ActiveGeneration() == 2U && cache.ActiveSnapshot() == snap2,
           "Live gen 2 untouched after corrupted PublishFile");
    const auto still_model2 = cache.FindModel("models/hero");
    Expect(still_model2 != nullptr && *still_model2 == MakeSampleModel("hero_v2_root"),
           "Live gen 2 data intact after corrupted PublishFile");

    // Missing file path fails closed without leaking path in error message.
    const auto missing = cache.PublishFile(temp_dir.path / "does_not_exist.oocook");
    Expect(!missing.has_value() && missing.error().code == CookedCacheErrorCode::ContainerError,
           "Missing cooked file fails with ContainerError");
    Expect(missing.error().message.find("does_not_exist") == std::string_view::npos,
           "Missing file error message is identity-free");
    Expect(cache.ActiveGeneration() == 2U, "Live gen 2 untouched after missing file PublishFile");
}

void TestCacheMoveSemantics()
{
    auto cache_a = *CookedAssetCache::Create();
    const auto gen = cache_a.PublishPackage(MakeFiveKindPackage());
    Expect(gen.has_value() && *gen == 1U, "Publish before move");

    CookedAssetCache cache_b = std::move(cache_a);
    Expect(cache_a.ActiveGeneration() == 0U && cache_a.ActiveSnapshot() == nullptr &&
               cache_a.RetainedGenerationCount() == 0U && cache_a.RetainedChunkCount() == 0U &&
               cache_a.RetainedBytes() == 0U,
           "Move-constructed-from cache is completely zeroed");
    Expect(cache_b.ActiveGeneration() == 1U && cache_b.FindModel("models/hero") != nullptr,
           "Move-constructed-to cache retains active generation and lookups");

    auto cache_c = *CookedAssetCache::Create();
    cache_c = std::move(cache_b);
    Expect(cache_b.ActiveGeneration() == 0U && cache_b.RetainedBytes() == 0U,
           "Move-assigned-from cache is zeroed");
    Expect(cache_c.ActiveGeneration() == 1U && cache_c.FindSpatialMesh("world/cell_01") != nullptr,
           "Move-assigned-to cache retains active generation and lookups");
}

[[nodiscard]] CookedAnimationClipIR MakeCacheTestClip(
    const std::string_view name, const float duration, const bool looping)
{
    CookedAnimationClipIR clip{};
    clip.clip_name = std::string(name);
    clip.duration_seconds = duration;
    clip.looping = looping;
    clip.joint_count = 3U;
    clip.tracks = {
        CookedAnimationTrackIR{
            .joint_index = 0U,
            .keyframes = {
                CookedAnimationKeyframeIR{
                    .time_seconds = 0.0F,
                    .translation = {0.0F, 0.0F, 0.0F},
                    .rotation_xyzw = {0.0F, 0.0F, 0.0F, 1.0F},
                    .scale = {1.0F, 1.0F, 1.0F},
                },
                CookedAnimationKeyframeIR{
                    .time_seconds = duration,
                    .translation = {0.0F, 1.0F, 0.0F},
                    .rotation_xyzw = {0.0F, 0.0F, 0.0F, 1.0F},
                    .scale = {1.0F, 1.0F, 1.0F},
                },
            },
        },
    };
    return clip;
}

void TestAnimationClipHotReloadAndRollback()
{
    auto cache = *CookedAssetCache::Create();

    // Publish generation 1 with two animation clips.
    CookedAssetPackage pkg1{};
    pkg1.chunks = {
        CookedAssetChunk{
            .key = "anim/idle",
            .payload = MakeCacheTestClip("humanoid_idle", 2.0F, true),
        },
        CookedAssetChunk{
            .key = "anim/walk",
            .payload = MakeCacheTestClip("humanoid_walk", 1.0F, true),
        },
    };
    const auto gen1 = cache.PublishPackage(std::move(pkg1));
    Expect(gen1.has_value() && *gen1 == 1U, "AnimationClip gen 1 publishes cleanly");

    const auto snap1 = cache.ActiveSnapshot();
    const auto walk1_by_key = cache.FindAnimationClip("anim/walk");
    const auto walk1_by_name = cache.FindAnimationClipByName("humanoid_walk");
    const auto idle1_by_name = cache.FindAnimationClipByName("humanoid_idle");
    Expect(walk1_by_key != nullptr && walk1_by_name != nullptr &&
               walk1_by_key.get() == walk1_by_name.get() &&
               *walk1_by_key == MakeCacheTestClip("humanoid_walk", 1.0F, true),
           "FindAnimationClip and FindAnimationClipByName resolve identical immutable clip");
    Expect(idle1_by_name != nullptr &&
               *idle1_by_name == MakeCacheTestClip("humanoid_idle", 2.0F, true),
           "FindAnimationClipByName resolves idle clip");
    Expect(cache.FindAnimationClipByName("missing_clip") == nullptr,
           "FindAnimationClipByName returns nullptr for unknown clip name");

    // Hot-reload generation 2 via atomic OOCOOK01 file on disk.
    ScopedTempDirectory temp_dir("omega_cooked_anim_cache_test");
    const std::filesystem::path pkg_path = temp_dir.path / "clips.oocook";
    CookedAssetPackage pkg2{};
    pkg2.chunks = {
        CookedAssetChunk{
            .key = "anim/walk",
            .payload = MakeCacheTestClip("humanoid_walk", 0.75F, true),
        },
    };
    Expect(WriteCookedPackageAtomic(pkg_path, pkg2).has_value(),
           "WriteCookedPackageAtomic with AnimationClip succeeds");
    const auto gen2 = cache.PublishFile(pkg_path);
    Expect(gen2.has_value() && *gen2 == 2U, "PublishFile hot-reloads AnimationClip gen 2");

    const auto walk2 = cache.FindAnimationClipByName("humanoid_walk");
    Expect(walk2 != nullptr && walk2->duration_seconds == 0.75F,
           "Active cache serves gen 2 AnimationClip after hot reload");
    Expect(cache.FindAnimationClipByName("humanoid_idle") == nullptr,
           "Removed clip absent from gen 2");

    Expect(cache.RetireOldGenerations() == 1U, "RetireOldGenerations reclaims gen 1");
    Expect(snap1->FindAnimationClipByName("humanoid_walk") != nullptr &&
               walk1_by_name->duration_seconds == 1.0F,
           "Held gen 1 AnimationClip snapshot & shared_ptr stay valid after retirement");

    const auto live_snap = cache.ActiveSnapshot();
    const std::uint64_t live_chunks = cache.RetainedChunkCount();
    const std::uint64_t live_bytes = cache.RetainedBytes();

    // Transactional rollback on malformed AnimationClip updates (zero quat, NaN, out-of-order,
    // joint OOB, empty keyframes) must leave live gen 2 100% untouched.
    auto expect_malformed_rollback = [&](CookedAnimationClipIR bad_clip, const std::string_view label) {
        CookedAssetPackage bad_pkg{};
        bad_pkg.chunks = {CookedAssetChunk{.key = "anim/bad", .payload = std::move(bad_clip)}};
        const auto res = cache.PublishPackage(std::move(bad_pkg));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidSemanticData, label);
        Expect(cache.ActiveGeneration() == 2U && cache.ActiveSnapshot() == live_snap &&
                   cache.RetainedChunkCount() == live_chunks &&
                   cache.RetainedBytes() == live_bytes,
               label);
    };

    {
        auto bad = MakeCacheTestClip("bad_q", 1.0F, false);
        bad.tracks[0U].keyframes[0U].rotation_xyzw = {0.0F, 0.0F, 0.0F, 0.0F};
        expect_malformed_rollback(std::move(bad), "Cache rolls back zero-quaternion AnimationClip");
    }
    {
        auto bad = MakeCacheTestClip("bad_nan", 1.0F, false);
        bad.tracks[0U].keyframes[0U].scale[0U] = std::numeric_limits<float>::quiet_NaN();
        expect_malformed_rollback(std::move(bad), "Cache rolls back NaN-scale AnimationClip");
    }
    {
        auto bad = MakeCacheTestClip("bad_order", 1.0F, false);
        bad.tracks[0U].keyframes[0U].time_seconds = 0.8F;
        bad.tracks[0U].keyframes[1U].time_seconds = 0.4F;
        expect_malformed_rollback(std::move(bad), "Cache rolls back out-of-order AnimationClip");
    }
    {
        auto bad = MakeCacheTestClip("bad_joint", 1.0F, false);
        bad.tracks[0U].joint_index = 3U; // >= joint_count (3)
        expect_malformed_rollback(std::move(bad), "Cache rolls back joint OOB AnimationClip");
    }
    {
        auto bad = MakeCacheTestClip("bad_empty_kf", 1.0F, false);
        bad.tracks[0U].keyframes.clear();
        expect_malformed_rollback(std::move(bad), "Cache rolls back empty-keyframes AnimationClip");
    }
}

[[nodiscard]] CookedSceneManifestIR MakeCacheTestManifest(const float spawn_y)
{
    CookedSceneManifestIR manifest{};
    manifest.has_spawn = true;
    manifest.spawn = Float3IR{0.0F, spawn_y, 0.0F};
    manifest.triggers = {
        CookedSceneTriggerIR{.name = "trig/zone_a", .position = Float3IR{2.0F, 3.0F, 0.0F}, .radius = 2.0F},
    };
    manifest.covers = {
        CookedSceneCoverIR{
            .id = "cov/wall_1",
            .minimum = Float3IR{-2.0F, 0.0F, 0.0F},
            .maximum = Float3IR{2.0F, 0.5F, 1.1F},
            .height = CookedCoverHeight::Low,
        },
    };
    manifest.objectives = {
        CookedSceneObjectiveIR{
            .id = "obj/reach",
            .kind = CookedObjectiveKind::Reach,
            .required = true,
            .phase = 1U,
            .prerequisite_id = "",
            .time_limit_seconds = 0.0F,
        },
    };
    manifest.patrols = {
        CookedScenePatrolIR{
            .npc_id = "npc/guard_1",
            .speed = 2.5F,
            .waypoints = {Float3IR{-3.0F, 4.0F, 0.0F}, Float3IR{3.0F, 4.0F, 0.0F}},
        },
    };
    return manifest;
}

void TestSceneManifestHotReloadRollbackAndSandboxLoader()
{
    auto cache = *CookedAssetCache::Create();

    CookedAssetPackage pkg1{};
    pkg1.chunks = {
        CookedAssetChunk{.key = "scene/mesh/floor", .payload = MakeSampleSpatialMesh(0.0F)},
        CookedAssetChunk{.key = "scene/manifest", .payload = MakeCacheTestManifest(-4.0F)},
    };

    // Verify LoadCookedSandboxSceneFromPackage extracts scene_manifest when present
    // and leaves it nullopt when absent.
    const auto loaded_with = LoadCookedSandboxSceneFromPackage(pkg1);
    Expect(loaded_with.has_value() && loaded_with->scene_manifest.has_value() &&
               *loaded_with->scene_manifest == MakeCacheTestManifest(-4.0F),
           "LoadCookedSandboxSceneFromPackage extracts CookedSceneManifestIR cleanly");

    CookedAssetPackage pkg_no_manifest{};
    pkg_no_manifest.chunks = {
        CookedAssetChunk{.key = "scene/mesh/floor", .payload = MakeSampleSpatialMesh(0.0F)},
    };
    const auto loaded_without = LoadCookedSandboxSceneFromPackage(pkg_no_manifest);
    Expect(loaded_without.has_value() && !loaded_without->scene_manifest.has_value(),
           "LoadCookedSandboxSceneFromPackage stays backward-compatible without manifest");

    // Publish gen 1 into CookedAssetCache, then hot-reload gen 2 via file and test rollback.
    const auto gen1 = cache.PublishPackage(std::move(pkg1));
    Expect(gen1.has_value() && *gen1 == 1U, "SceneManifest gen 1 publishes cleanly");
    const auto snap1 = cache.ActiveSnapshot();
    const auto manifest1 = cache.FindSceneManifest();
    Expect(manifest1 != nullptr && manifest1->spawn.y == -4.0F,
           "FindSceneManifest resolves gen 1 manifest");

    ScopedTempDirectory temp_dir("omega_cooked_manifest_cache_test");
    const std::filesystem::path pkg_path = temp_dir.path / "scene_v2.oocook";
    CookedAssetPackage pkg2{};
    pkg2.chunks = {
        CookedAssetChunk{.key = "scene/mesh/floor", .payload = MakeSampleSpatialMesh(1.0F)},
        CookedAssetChunk{.key = "scene/manifest", .payload = MakeCacheTestManifest(-9.0F)},
    };
    Expect(WriteCookedPackageAtomic(pkg_path, pkg2).has_value(),
           "WriteCookedPackageAtomic with SceneManifest succeeds");
    const auto gen2 = cache.PublishFile(pkg_path);
    Expect(gen2.has_value() && *gen2 == 2U, "PublishFile hot-reloads SceneManifest gen 2");

    const auto manifest2 = cache.FindSceneManifest();
    Expect(manifest2 != nullptr && manifest2->spawn.y == -9.0F,
           "FindSceneManifest returns gen 2 manifest");
    Expect(cache.RetireOldGenerations() == 1U, "RetireOldGenerations reclaims gen 1");
    Expect(snap1->FindSceneManifest() != nullptr && manifest1->spawn.y == -4.0F,
           "Held gen 1 SceneManifest stays valid after retirement");

    const auto live_snap = cache.ActiveSnapshot();
    const std::uint64_t live_chunks = cache.RetainedChunkCount();
    const std::uint64_t live_bytes = cache.RetainedBytes();

    // Malformed manifest updates roll back transactionally.
    {
        auto bad = MakeCacheTestManifest(0.0F);
        bad.objectives = {
            CookedSceneObjectiveIR{.id = "a", .kind = CookedObjectiveKind::Reach, .required = true, .phase = 1U, .prerequisite_id = "b"},
            CookedSceneObjectiveIR{.id = "b", .kind = CookedObjectiveKind::Reach, .required = true, .phase = 1U, .prerequisite_id = "a"},
        };
        CookedAssetPackage bad_pkg{};
        bad_pkg.chunks = {CookedAssetChunk{.key = "scene/manifest", .payload = std::move(bad)}};
        const auto res = cache.PublishPackage(std::move(bad_pkg));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidSemanticData,
               "Cache rolls back cyclic SceneManifest");
        Expect(cache.ActiveGeneration() == 2U && cache.ActiveSnapshot() == live_snap &&
                   cache.RetainedChunkCount() == live_chunks && cache.RetainedBytes() == live_bytes,
               "Live gen 2 untouched after cyclic SceneManifest rejection");
    }
    {
        auto bad = MakeCacheTestManifest(0.0F);
        bad.spawn.x = std::numeric_limits<float>::quiet_NaN();
        CookedAssetPackage bad_pkg{};
        bad_pkg.chunks = {CookedAssetChunk{.key = "scene/manifest", .payload = std::move(bad)}};
        const auto res = cache.PublishPackage(std::move(bad_pkg));
        Expect(!res.has_value() && res.error().code == CookedCacheErrorCode::InvalidSemanticData,
               "Cache rolls back NaN-spawn SceneManifest");
        Expect(cache.ActiveGeneration() == 2U && cache.ActiveSnapshot() == live_snap,
               "Live gen 2 untouched after NaN SceneManifest rejection");
    }
}
} // namespace

int main()
{
    TestDependencyGraphValidationAndLimits();
    TestDependencyGraphTopologicalOrderAndErrors();
    TestCacheConfigAndEmptyState();
    TestInitialPublishAndTypedLookupsAllFiveKinds();
    TestHotReloadGenerationsAndRetirement();
    TestTransactionalFailurePreservesLiveGeneration();
    TestPublishFileAtomicHotReloadAndCorruptionSafety();
    TestCacheMoveSemantics();
    TestAnimationClipHotReloadAndRollback();
    TestSceneManifestHotReloadRollbackAndSandboxLoader();

    if (g_failures != 0)
    {
        std::cerr << "cooked_asset_cache_tests FAILED with " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "cooked_asset_cache_tests PASSED\n";
    return 0;
}
