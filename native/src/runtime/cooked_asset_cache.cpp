#include "omega/runtime/cooked_asset_cache.h"

#include "omega/asset/model_ir_validate.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <new>
#include <queue>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace omega::runtime
{
namespace
{
[[nodiscard]] constexpr bool IsValidCookedChunkKind(const asset::CookedChunkKind kind) noexcept
{
    switch (kind)
    {
    case asset::CookedChunkKind::SpatialMesh:
    case asset::CookedChunkKind::MaterialCatalog:
    case asset::CookedChunkKind::TextureStorage:
    case asset::CookedChunkKind::MonoPcm16:
    case asset::CookedChunkKind::Model:
    case asset::CookedChunkKind::AnimationClip:
    case asset::CookedChunkKind::SceneManifest:
    case asset::CookedChunkKind::UiLayout:
        return true;
    }
    return false;
}

[[nodiscard]] bool IsAllowedKeyChar(const char ch) noexcept
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
           ch == '.' || ch == '_' || ch == '/' || ch == '-';
}

[[nodiscard]] bool IsValidCookedAssetKey(const std::string_view key,
                                         const std::uint32_t max_key_bytes) noexcept
{
    if (key.empty() || key.size() > static_cast<std::size_t>(max_key_bytes))
        return false;
    if (key.front() == '/' || key.back() == '/')
        return false;

    for (const char ch : key)
    {
        if (!IsAllowedKeyChar(ch))
            return false;
    }

    std::size_t seg_start = 0U;
    while (seg_start < key.size())
    {
        const std::size_t slash = key.find('/', seg_start);
        const std::size_t seg_end = slash == std::string_view::npos ? key.size() : slash;
        const std::string_view segment = key.substr(seg_start, seg_end - seg_start);
        if (segment.empty() || segment == "." || segment == "..")
            return false;
        if (slash == std::string_view::npos)
            break;
        seg_start = slash + 1U;
    }
    return true;
}

[[nodiscard]] bool CheckedAddU64(const std::uint64_t left,
                                 const std::uint64_t right,
                                 std::uint64_t& result) noexcept
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
        return false;
    result = left + right;
    return true;
}

[[nodiscard]] bool CheckedMulU64(const std::uint64_t left,
                                 const std::uint64_t right,
                                 std::uint64_t& result) noexcept
{
    if (left != 0U && right > std::numeric_limits<std::uint64_t>::max() / left)
        return false;
    result = left * right;
    return true;
}

[[nodiscard]] bool IsFiniteFloat3(const asset::Float3IR& value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

[[nodiscard]] bool IsFiniteBounds3(const asset::Bounds3IR& bounds) noexcept
{
    return IsFiniteFloat3(bounds.minimum) && IsFiniteFloat3(bounds.maximum);
}

[[nodiscard]] constexpr bool IsValidSpatialElementKind(
    const asset::SpatialElementKind kind) noexcept
{
    switch (kind)
    {
    case asset::SpatialElementKind::Node:
    case asset::SpatialElementKind::Leaf:
        return true;
    }
    return false;
}

[[nodiscard]] bool IsValidSpatialRef(const asset::SpatialElementRefIR& ref,
                                     const std::size_t node_count,
                                     const std::size_t leaf_count) noexcept
{
    if (!IsValidSpatialElementKind(ref.kind))
        return false;
    if (ref.kind == asset::SpatialElementKind::Node)
        return static_cast<std::size_t>(ref.index) < node_count;
    return static_cast<std::size_t>(ref.index) < leaf_count;
}

[[nodiscard]] constexpr bool IsValidTextureSampleEncoding(
    const asset::TextureSampleEncoding encoding) noexcept
{
    switch (encoding)
    {
    case asset::TextureSampleEncoding::Indexed4:
    case asset::TextureSampleEncoding::Indexed8:
    case asset::TextureSampleEncoding::Packed24:
    case asset::TextureSampleEncoding::Packed32:
        return true;
    }
    return false;
}

[[nodiscard]] constexpr bool IsValidTextureTransferEncoding(
    const asset::TextureTransferElementEncoding encoding) noexcept
{
    switch (encoding)
    {
    case asset::TextureTransferElementEncoding::Packed4:
    case asset::TextureTransferElementEncoding::Packed8:
    case asset::TextureTransferElementEncoding::Packed24:
    case asset::TextureTransferElementEncoding::Packed32:
        return true;
    }
    return false;
}

[[nodiscard]] bool IsValidContainerLimits(const asset::CookedContainerLimits& limits) noexcept
{
    const asset::CookedContainerLimits defaults{};
    return limits.maximum_package_bytes >= asset::kCookedContainerHeaderBytes &&
           limits.maximum_package_bytes <= defaults.maximum_package_bytes &&
           limits.maximum_chunks > 0U && limits.maximum_chunks <= defaults.maximum_chunks &&
           limits.maximum_string_bytes > 0U &&
           limits.maximum_string_bytes <= defaults.maximum_string_bytes &&
           limits.maximum_elements_per_vector > 0U &&
           limits.maximum_elements_per_vector <= defaults.maximum_elements_per_vector &&
           limits.maximum_payload_bytes > 0U &&
           limits.maximum_payload_bytes <= defaults.maximum_payload_bytes &&
           limits.maximum_payload_bytes <= limits.maximum_package_bytes;
}

[[nodiscard]] std::expected<std::uint64_t, CookedCacheError> ValidateAndMeasureChunk(
    const asset::CookedAssetChunk& chunk, const asset::CookedContainerLimits& limits)
{
    if (chunk.payload.valueless_by_exception())
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::InvalidSemanticData,
            .message = "chunk payload variant is valueless",
        });
    }

    const asset::CookedChunkKind kind = asset::CookedChunkKindOf(chunk.payload);
    if (!IsValidCookedChunkKind(kind))
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::InvalidAssetId,
            .message = "chunk kind is invalid",
        });
    }

    const std::uint32_t key_cap = std::min<std::uint32_t>(
        static_cast<std::uint32_t>(asset::kMaximumCookedAssetKeyBytes),
        limits.maximum_string_bytes);
    if (!IsValidCookedAssetKey(chunk.key, key_cap))
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::InvalidAssetId,
            .message = "chunk asset key is invalid",
        });
    }

    std::uint64_t total_bytes = sizeof(asset::CookedAssetChunk);
    if (!CheckedAddU64(total_bytes, static_cast<std::uint64_t>(chunk.key.size()), total_bytes))
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::BudgetExceeded,
            .message = "chunk byte accounting overflow",
        });
    }

    auto add_vec_bytes = [&](const std::size_t count, const std::size_t elem_size) -> bool {
        if (count > static_cast<std::size_t>(limits.maximum_elements_per_vector))
            return false;
        std::uint64_t bytes = 0U;
        if (!CheckedMulU64(static_cast<std::uint64_t>(count),
                           static_cast<std::uint64_t>(elem_size), bytes))
        {
            return false;
        }
        return CheckedAddU64(total_bytes, bytes, total_bytes);
    };

    if (const auto* mesh = std::get_if<asset::SpatialMeshIR>(&chunk.payload))
    {
        if (!add_vec_bytes(mesh->vertices.size(), sizeof(asset::Float3IR)) ||
            !add_vec_bytes(mesh->triangles.size(), sizeof(asset::SpatialTriangleIR)) ||
            !add_vec_bytes(mesh->leaf_triangle_references.size(), sizeof(std::uint32_t)) ||
            !add_vec_bytes(mesh->nodes.size(), sizeof(asset::SpatialNodeIR)) ||
            !add_vec_bytes(mesh->leaves.size(), sizeof(asset::SpatialLeafIR)))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::BudgetExceeded,
                .message = "spatial mesh exceeds vector or byte budget",
            });
        }
        for (const asset::Float3IR& v : mesh->vertices)
        {
            if (!IsFiniteFloat3(v))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "spatial mesh contains non-finite vertex",
                });
            }
        }
        for (const asset::SpatialTriangleIR& tri : mesh->triangles)
        {
            for (const std::uint32_t idx : tri.vertex_indices)
            {
                if (static_cast<std::size_t>(idx) >= mesh->vertices.size())
                {
                    return std::unexpected(CookedCacheError{
                        .code = CookedCacheErrorCode::InvalidSemanticData,
                        .message = "spatial mesh triangle index out of range",
                    });
                }
            }
        }
        for (const std::uint32_t tri_ref : mesh->leaf_triangle_references)
        {
            if (static_cast<std::size_t>(tri_ref) >= mesh->triangles.size())
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "spatial mesh leaf triangle reference out of range",
                });
            }
        }
        for (const asset::SpatialNodeIR& node : mesh->nodes)
        {
            if (!IsFiniteBounds3(node.bounds))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "spatial mesh node bounds contain non-finite value",
                });
            }
            for (const auto& child : node.children)
            {
                if (child.has_value() &&
                    !IsValidSpatialRef(*child, mesh->nodes.size(), mesh->leaves.size()))
                {
                    return std::unexpected(CookedCacheError{
                        .code = CookedCacheErrorCode::InvalidSemanticData,
                        .message = "spatial mesh node child reference out of range",
                    });
                }
            }
        }
        for (const asset::SpatialLeafIR& leaf : mesh->leaves)
        {
            if (!IsFiniteBounds3(leaf.bounds))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "spatial mesh leaf bounds contain non-finite value",
                });
            }
            const std::uint64_t end =
                static_cast<std::uint64_t>(leaf.first_triangle_reference) +
                static_cast<std::uint64_t>(leaf.triangle_reference_count);
            if (end > mesh->leaf_triangle_references.size())
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "spatial mesh leaf triangle reference range out of bounds",
                });
            }
        }
        if (mesh->root.has_value() &&
            !IsValidSpatialRef(*mesh->root, mesh->nodes.size(), mesh->leaves.size()))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::InvalidSemanticData,
                .message = "spatial mesh root reference out of range",
            });
        }
        return total_bytes;
    }

    if (const auto* catalog = std::get_if<asset::MaterialCatalogIR>(&chunk.payload))
    {
        if (!add_vec_bytes(catalog->names.size(), sizeof(std::string)) ||
            !add_vec_bytes(catalog->materials.size(), sizeof(asset::MaterialCatalogEntryIR)))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::BudgetExceeded,
                .message = "material catalog exceeds vector or byte budget",
            });
        }
        for (const std::string& name : catalog->names)
        {
            if (name.size() > static_cast<std::size_t>(limits.maximum_string_bytes) ||
                !CheckedAddU64(total_bytes, static_cast<std::uint64_t>(name.size()), total_bytes))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::BudgetExceeded,
                    .message = "material catalog name exceeds string budget",
                });
            }
        }
        for (const asset::MaterialCatalogEntryIR& mat : catalog->materials)
        {
            if (mat.name_count > mat.name_indices.size())
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "material catalog entry name_count exceeds array capacity",
                });
            }
            for (std::size_t i = 0U; i < mat.name_indices.size(); ++i)
            {
                if (i < mat.name_count)
                {
                    if (static_cast<std::size_t>(mat.name_indices[i]) >= catalog->names.size())
                    {
                        return std::unexpected(CookedCacheError{
                            .code = CookedCacheErrorCode::InvalidSemanticData,
                            .message = "material catalog entry references out-of-range name index",
                        });
                    }
                }
                else if (mat.name_indices[i] != 0U)
                {
                    return std::unexpected(CookedCacheError{
                        .code = CookedCacheErrorCode::InvalidSemanticData,
                        .message = "material catalog entry has non-zero unused name index",
                    });
                }
            }
        }
        return total_bytes;
    }

    if (const auto* tex = std::get_if<asset::TextureStorageIR>(&chunk.payload))
    {
        if (!IsValidTextureSampleEncoding(tex->sample_encoding))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::InvalidSemanticData,
                .message = "texture storage sample encoding is invalid",
            });
        }
        if (!add_vec_bytes(tex->blocks.size(), sizeof(asset::TextureStorageBlockIR)))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::BudgetExceeded,
                .message = "texture storage blocks exceed budget",
            });
        }
        for (const asset::TextureStorageBlockIR& blk : tex->blocks)
        {
            if (!add_vec_bytes(blk.planes.size(), sizeof(asset::TextureStoragePlaneIR)))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::BudgetExceeded,
                    .message = "texture storage planes exceed budget",
                });
            }
            for (const asset::TextureStoragePlaneIR& plane : blk.planes)
            {
                if (!IsValidTextureTransferEncoding(plane.element_encoding))
                {
                    return std::unexpected(CookedCacheError{
                        .code = CookedCacheErrorCode::InvalidSemanticData,
                        .message = "texture storage plane element encoding is invalid",
                    });
                }
                if (static_cast<std::uint64_t>(plane.bytes.size()) > limits.maximum_payload_bytes ||
                    !CheckedAddU64(total_bytes, static_cast<std::uint64_t>(plane.bytes.size()),
                                   total_bytes))
                {
                    return std::unexpected(CookedCacheError{
                        .code = CookedCacheErrorCode::BudgetExceeded,
                        .message = "texture storage plane bytes exceed budget",
                    });
                }
            }
            if (blk.palette.has_value())
            {
                if (!add_vec_bytes(blk.palette->entries.size(), sizeof(std::array<std::byte, 4>)))
                {
                    return std::unexpected(CookedCacheError{
                        .code = CookedCacheErrorCode::BudgetExceeded,
                        .message = "texture storage palette exceeds budget",
                    });
                }
            }
        }
        return total_bytes;
    }

    if (const auto* audio = std::get_if<asset::MonoPcm16IR>(&chunk.payload))
    {
        if (!add_vec_bytes(audio->samples.size(), sizeof(std::int16_t)) ||
            !add_vec_bytes(audio->source_frames.size(), sizeof(asset::AudioSourceFrameIR)))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::BudgetExceeded,
                .message = "audio clip exceeds sample or frame budget",
            });
        }
        for (const asset::AudioSourceFrameIR& frame : audio->source_frames)
        {
            if (frame.sample_offset > static_cast<std::uint64_t>(audio->samples.size()))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "audio source frame sample_offset out of range",
                });
            }
        }
        return total_bytes;
    }

    if (const auto* model = std::get_if<asset::ModelIR>(&chunk.payload))
    {
        if (!add_vec_bytes(model->mesh.positions.size(), sizeof(asset::Float3IR)) ||
            !add_vec_bytes(model->mesh.triangle_indices.size(), sizeof(std::uint32_t)))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::BudgetExceeded,
                .message = "model mesh geometry exceeds budget",
            });
        }
        if (model->skeleton.has_value())
        {
            if (model->skeleton->joints.size() > asset::kMaximumSkeletonJoints ||
                !add_vec_bytes(model->skeleton->joints.size(), sizeof(asset::JointIR)))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::BudgetExceeded,
                    .message = "model skeleton exceeds budget",
                });
            }
            for (const asset::JointIR& joint : model->skeleton->joints)
            {
                if (joint.name.size() > static_cast<std::size_t>(limits.maximum_string_bytes) ||
                    !CheckedAddU64(total_bytes, static_cast<std::uint64_t>(joint.name.size()),
                                   total_bytes))
                {
                    return std::unexpected(CookedCacheError{
                        .code = CookedCacheErrorCode::BudgetExceeded,
                        .message = "model joint name exceeds string budget",
                    });
                }
            }
        }
        if (model->skin_influences.has_value())
        {
            if (!add_vec_bytes(model->skin_influences->size(), sizeof(asset::SkinInfluenceIR)))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::BudgetExceeded,
                    .message = "model skin influences exceed budget",
                });
            }
        }

        asset::DecodeLimits model_limits{};
        model_limits.maximum_items =
            3ULL * static_cast<std::uint64_t>(limits.maximum_elements_per_vector) +
            static_cast<std::uint64_t>(asset::kMaximumSkeletonJoints) + 2ULL;
        model_limits.maximum_string_bytes = limits.maximum_string_bytes;
        model_limits.maximum_output_bytes = kCookedCacheHardMaxTotalBytes;

        const auto valid_model = asset::ValidateModelIR(*model, model_limits);
        if (!valid_model.has_value())
        {
            const bool is_budget_error =
                valid_model.error().code == asset::DecodeErrorCode::LimitExceeded ||
                valid_model.error().code == asset::DecodeErrorCode::Overflow;
            return std::unexpected(CookedCacheError{
                .code = is_budget_error ? CookedCacheErrorCode::BudgetExceeded
                                        : CookedCacheErrorCode::InvalidSemanticData,
                .message = is_budget_error
                               ? "model IR exceeds safety budget"
                               : "model IR failed semantic invariant validation",
            });
        }
        return total_bytes;
    }

    if (const auto* clip = std::get_if<asset::CookedAnimationClipIR>(&chunk.payload))
    {
        if (clip->clip_name.size() > static_cast<std::size_t>(limits.maximum_string_bytes) ||
            !CheckedAddU64(total_bytes, static_cast<std::uint64_t>(clip->clip_name.size()),
                           total_bytes))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::BudgetExceeded,
                .message = "animation clip name exceeds string budget",
            });
        }
        if (!std::isfinite(clip->duration_seconds) || clip->duration_seconds < 0.0F ||
            clip->duration_seconds > asset::kCookedAnimationMaxDurationSeconds)
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::InvalidSemanticData,
                .message = "animation clip duration is invalid",
            });
        }
        if (clip->joint_count > asset::kMaximumSkeletonJoints ||
            clip->joint_count > limits.maximum_elements_per_vector ||
            clip->tracks.size() > asset::kMaximumSkeletonJoints ||
            !add_vec_bytes(clip->tracks.size(), sizeof(asset::CookedAnimationTrackIR)))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::BudgetExceeded,
                .message = "animation clip joint or track count exceeds budget",
            });
        }
        if (clip->tracks.size() > clip->joint_count)
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::InvalidSemanticData,
                .message = "animation clip track count exceeds joint count",
            });
        }

        std::array<bool, asset::kMaximumSkeletonJoints> seen_joints{};
        for (const asset::CookedAnimationTrackIR& track : clip->tracks)
        {
            if (track.joint_index >= clip->joint_count || seen_joints[track.joint_index])
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "animation clip track joint_index is out of range or duplicated",
                });
            }
            seen_joints[track.joint_index] = true;

            if (track.keyframes.empty())
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "animation clip track contains no keyframes",
                });
            }
            if (track.keyframes.size() > asset::kMaximumClipKeyframes ||
                !add_vec_bytes(track.keyframes.size(), sizeof(asset::CookedAnimationKeyframeIR)))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::BudgetExceeded,
                    .message = "animation clip track keyframes exceed budget",
                });
            }

            float prev_time = 0.0F;
            for (std::size_t k = 0U; k < track.keyframes.size(); ++k)
            {
                const asset::CookedAnimationKeyframeIR& kf = track.keyframes[k];
                if (!std::isfinite(kf.time_seconds) || kf.time_seconds < 0.0F ||
                    kf.time_seconds > clip->duration_seconds ||
                    (k > 0U && kf.time_seconds < prev_time))
                {
                    return std::unexpected(CookedCacheError{
                        .code = CookedCacheErrorCode::InvalidSemanticData,
                        .message = "animation clip keyframe timestamp is invalid or non-monotonic",
                    });
                }
                prev_time = kf.time_seconds;

                for (const float v : kf.translation)
                {
                    if (!std::isfinite(v))
                    {
                        return std::unexpected(CookedCacheError{
                            .code = CookedCacheErrorCode::InvalidSemanticData,
                            .message = "animation clip keyframe translation is non-finite",
                        });
                    }
                }
                for (const float v : kf.scale)
                {
                    if (!std::isfinite(v))
                    {
                        return std::unexpected(CookedCacheError{
                            .code = CookedCacheErrorCode::InvalidSemanticData,
                            .message = "animation clip keyframe scale is non-finite",
                        });
                    }
                }
                double norm_sq = 0.0;
                for (const float v : kf.rotation_xyzw)
                {
                    if (!std::isfinite(v))
                    {
                        return std::unexpected(CookedCacheError{
                            .code = CookedCacheErrorCode::InvalidSemanticData,
                            .message = "animation clip keyframe rotation is non-finite",
                        });
                    }
                    const double vd = static_cast<double>(v);
                    norm_sq += vd * vd;
                }
                if (!(norm_sq > 0.0) || !std::isfinite(norm_sq) ||
                    std::fabs(std::sqrt(norm_sq) - 1.0) >
                        static_cast<double>(asset::kCookedAnimationMaxQuaternionNormDeviation))
                {
                    return std::unexpected(CookedCacheError{
                        .code = CookedCacheErrorCode::InvalidSemanticData,
                        .message = "animation clip keyframe rotation is not a unit quaternion",
                    });
                }
            }
        }
        return total_bytes;
    }

    if (const auto* manifest = std::get_if<asset::CookedSceneManifestIR>(&chunk.payload))
    {
        auto valid_coord = [](const float v) noexcept {
            return std::isfinite(v) && std::fabs(v) <= asset::kCookedSceneManifestMaxCoordinateAbs;
        };
        auto valid_f3 = [&](const asset::Float3IR& v) noexcept {
            return valid_coord(v.x) && valid_coord(v.y) && valid_coord(v.z);
        };
        auto insert_unique = [](std::vector<std::string_view>& sorted, const std::string_view s) {
            const auto it = std::lower_bound(sorted.begin(), sorted.end(), s);
            if (it != sorted.end() && *it == s)
                return false;
            sorted.insert(it, s);
            return true;
        };

        if (manifest->triggers.size() > asset::kCookedSceneManifestMaxTriggers ||
            manifest->covers.size() > asset::kCookedSceneManifestMaxCovers ||
            manifest->objectives.size() > asset::kCookedSceneManifestMaxObjectives ||
            manifest->patrols.size() > asset::kCookedSceneManifestMaxPatrols ||
            manifest->waypoints.size() > asset::kCookedSceneManifestMaxWaypoints ||
            !add_vec_bytes(manifest->triggers.size(), sizeof(asset::CookedSceneTriggerIR)) ||
            !add_vec_bytes(manifest->covers.size(), sizeof(asset::CookedSceneCoverIR)) ||
            !add_vec_bytes(manifest->objectives.size(), sizeof(asset::CookedSceneObjectiveIR)) ||
            !add_vec_bytes(manifest->patrols.size(), sizeof(asset::CookedScenePatrolIR)) ||
            !add_vec_bytes(manifest->waypoints.size(), sizeof(asset::Float3IR)))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::BudgetExceeded,
                .message = "scene manifest exceeds entity or byte budget",
            });
        }

        if (manifest->has_spawn && !valid_f3(manifest->spawn))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::InvalidSemanticData,
                .message = "scene manifest spawn position is invalid",
            });
        }

        std::vector<std::string_view> seen_triggers;
        seen_triggers.reserve(manifest->triggers.size());
        for (const asset::CookedSceneTriggerIR& trig : manifest->triggers)
        {
            if (!IsValidCookedAssetKey(trig.name, key_cap))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidAssetId,
                    .message = "scene manifest trigger name is invalid",
                });
            }
            if (!insert_unique(seen_triggers, trig.name) || !valid_f3(trig.position) ||
                !valid_coord(trig.radius) || !(trig.radius > 0.0F))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "scene manifest trigger is duplicated or out of bounds",
                });
            }
            if (!CheckedAddU64(total_bytes, static_cast<std::uint64_t>(trig.name.size()),
                               total_bytes))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::BudgetExceeded,
                    .message = "scene manifest byte accounting overflow",
                });
            }
        }

        std::vector<std::string_view> seen_covers;
        seen_covers.reserve(manifest->covers.size());
        for (const asset::CookedSceneCoverIR& cov : manifest->covers)
        {
            if (!IsValidCookedAssetKey(cov.id, key_cap))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidAssetId,
                    .message = "scene manifest cover id is invalid",
                });
            }
            const bool valid_height = cov.height == asset::CookedCoverHeight::Low ||
                                      cov.height == asset::CookedCoverHeight::High;
            if (!valid_height || !insert_unique(seen_covers, cov.id) ||
                !valid_f3(cov.minimum) || !valid_f3(cov.maximum) ||
                !(cov.minimum.x < cov.maximum.x && cov.minimum.y < cov.maximum.y &&
                  cov.minimum.z < cov.maximum.z))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "scene manifest cover is invalid or duplicated",
                });
            }
            if (!CheckedAddU64(total_bytes, static_cast<std::uint64_t>(cov.id.size()), total_bytes))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::BudgetExceeded,
                    .message = "scene manifest byte accounting overflow",
                });
            }
        }

        // Validate objective specs and DAG acyclicity (fixed 32-slot Kahn check).
        const std::size_t obj_n = manifest->objectives.size();
        for (std::size_t i = 0U; i < obj_n; ++i)
        {
            const asset::CookedSceneObjectiveIR& obj = manifest->objectives[i];
            if (!IsValidCookedAssetKey(obj.id, key_cap))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidAssetId,
                    .message = "scene manifest objective id is invalid",
                });
            }
            for (std::size_t j = 0U; j < i; ++j)
            {
                if (manifest->objectives[j].id == obj.id)
                {
                    return std::unexpected(CookedCacheError{
                        .code = CookedCacheErrorCode::InvalidSemanticData,
                        .message = "scene manifest contains duplicate objective id",
                    });
                }
            }
            bool valid_kind = false;
            switch (obj.kind)
            {
            case asset::CookedObjectiveKind::Reach:
            case asset::CookedObjectiveKind::Neutralize:
            case asset::CookedObjectiveKind::Survive:
            case asset::CookedObjectiveKind::Interact:
                valid_kind = true;
                break;
            }
            if (!valid_kind || obj.phase == 0U ||
                obj.phase > asset::kCookedSceneManifestMaxObjectivePhase ||
                !std::isfinite(obj.time_limit_seconds) || obj.time_limit_seconds < 0.0F ||
                obj.time_limit_seconds > asset::kCookedSceneManifestMaxObjectiveTimeLimitSeconds ||
                (obj.kind == asset::CookedObjectiveKind::Survive &&
                 !(obj.time_limit_seconds > 0.0F)))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "scene manifest objective metadata is invalid",
                });
            }
            if (!CheckedAddU64(total_bytes,
                               static_cast<std::uint64_t>(obj.id.size() + obj.prerequisite_id.size()),
                               total_bytes))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::BudgetExceeded,
                    .message = "scene manifest byte accounting overflow",
                });
            }
        }
        std::array<std::uint8_t, asset::kCookedSceneManifestMaxObjectives> in_degree{};
        std::array<std::uint32_t, asset::kCookedSceneManifestMaxObjectives> deps_mask{};
        for (std::size_t i = 0U; i < obj_n; ++i)
        {
            const asset::CookedSceneObjectiveIR& obj = manifest->objectives[i];
            if (obj.prerequisite_id.empty())
                continue;
            if (!IsValidCookedAssetKey(obj.prerequisite_id, key_cap))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidAssetId,
                    .message = "scene manifest objective prerequisite id is invalid",
                });
            }
            std::size_t prereq_idx = obj_n;
            for (std::size_t k = 0U; k < obj_n; ++k)
            {
                if (manifest->objectives[k].id == obj.prerequisite_id)
                {
                    prereq_idx = k;
                    break;
                }
            }
            if (prereq_idx == obj_n || prereq_idx == i ||
                (obj.required && !manifest->objectives[prereq_idx].required) ||
                manifest->objectives[prereq_idx].phase > obj.phase)
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "scene manifest objective prerequisite violates DAG invariants",
                });
            }
            deps_mask[prereq_idx] |= (static_cast<std::uint32_t>(1U) << static_cast<std::uint32_t>(i));
            ++in_degree[i];
        }
        std::array<std::size_t, asset::kCookedSceneManifestMaxObjectives> kahn_q{};
        std::size_t q_head = 0U;
        std::size_t q_tail = 0U;
        for (std::size_t i = 0U; i < obj_n; ++i)
        {
            if (in_degree[i] == 0U)
                kahn_q[q_tail++] = i;
        }
        std::size_t visited = 0U;
        while (q_head < q_tail)
        {
            const std::size_t curr = kahn_q[q_head++];
            ++visited;
            for (std::size_t next = 0U; next < obj_n; ++next)
            {
                if ((deps_mask[curr] & (static_cast<std::uint32_t>(1U) << static_cast<std::uint32_t>(next))) == 0U)
                    continue;
                --in_degree[next];
                if (in_degree[next] == 0U)
                    kahn_q[q_tail++] = next;
            }
        }
        if (visited != obj_n)
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::InvalidSemanticData,
                .message = "scene manifest objectives contain a dependency cycle",
            });
        }

        std::vector<std::string_view> seen_patrols;
        seen_patrols.reserve(manifest->patrols.size());
        for (const asset::CookedScenePatrolIR& patrol : manifest->patrols)
        {
            if (!IsValidCookedAssetKey(patrol.npc_id, key_cap))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidAssetId,
                    .message = "scene manifest patrol npc_id is invalid",
                });
            }
            if (!insert_unique(seen_patrols, patrol.npc_id) ||
                !std::isfinite(patrol.speed) || !(patrol.speed > 0.0F) ||
                patrol.speed > asset::kCookedSceneManifestMaxPatrolSpeed ||
                patrol.waypoints.empty())
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "scene manifest patrol entry is invalid or duplicated",
                });
            }
            if (patrol.waypoints.size() > asset::kCookedSceneManifestMaxPatrolWaypoints ||
                !add_vec_bytes(patrol.waypoints.size(), sizeof(asset::Float3IR)) ||
                !CheckedAddU64(total_bytes, static_cast<std::uint64_t>(patrol.npc_id.size()),
                               total_bytes))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::BudgetExceeded,
                    .message = "scene manifest patrol exceeds waypoint or byte budget",
                });
            }
            for (const asset::Float3IR& wp : patrol.waypoints)
            {
                if (!valid_f3(wp))
                {
                    return std::unexpected(CookedCacheError{
                        .code = CookedCacheErrorCode::InvalidSemanticData,
                        .message = "scene manifest patrol waypoint is invalid",
                    });
                }
            }
        }

        for (const asset::Float3IR& wp : manifest->waypoints)
        {
            if (!valid_f3(wp))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "scene manifest waypoint is invalid",
                });
            }
        }
        return total_bytes;
    }

    if (const auto* ui = std::get_if<asset::CookedUiLayoutIR>(&chunk.payload))
    {
        auto valid_ascii = [](const std::string_view s, const bool allow_empty) noexcept {
            if (!allow_empty && s.empty())
                return false;
            for (const char ch : s)
            {
                const auto b = static_cast<unsigned char>(ch);
                if (b < 0x20U || b > 0x7EU)
                    return false;
            }
            return true;
        };
        if (ui->layout_name.size() > static_cast<std::size_t>(limits.maximum_string_bytes))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::BudgetExceeded,
                .message = "ui layout name exceeds string budget",
            });
        }
        if (!valid_ascii(ui->layout_name, false) || ui->canvas_width == 0U ||
            ui->canvas_height == 0U ||
            ui->canvas_width > asset::kCookedUiLayoutMaxCanvasDimension ||
            ui->canvas_height > asset::kCookedUiLayoutMaxCanvasDimension)
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::InvalidSemanticData,
                .message = "ui layout header fields are invalid",
            });
        }
        const std::size_t max_elements = std::min<std::size_t>(
            asset::kCookedUiLayoutMaxElements, limits.maximum_elements_per_vector);
        if (ui->elements.size() > max_elements ||
            !add_vec_bytes(ui->elements.size(), sizeof(asset::CookedUiElementIR)) ||
            !CheckedAddU64(total_bytes, static_cast<std::uint64_t>(ui->layout_name.size()),
                           total_bytes))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::BudgetExceeded,
                .message = "ui layout exceeds element or byte budget",
            });
        }
        std::vector<std::string_view> seen_ids;
        seen_ids.reserve(ui->elements.size());
        for (const asset::CookedUiElementIR& elem : ui->elements)
        {
            if (elem.id.size() > static_cast<std::size_t>(limits.maximum_string_bytes) ||
                elem.label.size() > static_cast<std::size_t>(limits.maximum_string_bytes))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::BudgetExceeded,
                    .message = "ui layout element string exceeds budget",
                });
            }
            if (!valid_ascii(elem.id, false) || !valid_ascii(elem.label, true) ||
                !std::isfinite(elem.x) || !std::isfinite(elem.y) ||
                !std::isfinite(elem.width) || !std::isfinite(elem.height) ||
                elem.width < 0.0F || elem.height < 0.0F ||
                std::fabs(elem.x) > asset::kCookedSceneManifestMaxCoordinateAbs ||
                std::fabs(elem.y) > asset::kCookedSceneManifestMaxCoordinateAbs ||
                elem.width > asset::kCookedSceneManifestMaxCoordinateAbs ||
                elem.height > asset::kCookedSceneManifestMaxCoordinateAbs)
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "ui layout element fields are invalid",
                });
            }
            const auto it = std::lower_bound(seen_ids.begin(), seen_ids.end(), elem.id);
            if (it != seen_ids.end() && *it == elem.id)
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::InvalidSemanticData,
                    .message = "ui layout contains duplicate element id",
                });
            }
            seen_ids.insert(it, elem.id);
            if (!CheckedAddU64(total_bytes,
                               static_cast<std::uint64_t>(elem.id.size() + elem.label.size()),
                               total_bytes))
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::BudgetExceeded,
                    .message = "ui layout byte accounting overflow",
                });
            }
        }
        return total_bytes;
    }

    return std::unexpected(CookedCacheError{
        .code = CookedCacheErrorCode::InvalidSemanticData,
        .message = "unrecognized cooked chunk payload type",
    });
}
} // namespace

// ============================================================================
// CookedDependencyGraph
// ============================================================================
CookedDependencyGraph::CookedDependencyGraph(const CookedDependencyGraphLimits limits) noexcept
    : limits_(limits)
{
}

CookedDependencyGraph::CookedDependencyGraph(CookedDependencyGraph&& other) noexcept
    : limits_(other.limits_),
      nodes_(std::move(other.nodes_)),
      edges_(std::move(other.edges_))
{
    other.nodes_.clear();
    other.edges_.clear();
}

CookedDependencyGraph& CookedDependencyGraph::operator=(CookedDependencyGraph&& other) noexcept
{
    if (this == &other)
        return *this;
    limits_ = other.limits_;
    nodes_ = std::move(other.nodes_);
    edges_ = std::move(other.edges_);
    other.nodes_.clear();
    other.edges_.clear();
    return *this;
}

std::expected<CookedDependencyGraph, CookedCacheError> CookedDependencyGraph::Create(
    const CookedDependencyGraphLimits limits)
{
    if (limits.maximum_nodes == 0U ||
        limits.maximum_nodes > kCookedDependencyGraphHardLimits.maximum_nodes ||
        limits.maximum_edges == 0U ||
        limits.maximum_edges > kCookedDependencyGraphHardLimits.maximum_edges ||
        limits.maximum_key_bytes == 0U ||
        limits.maximum_key_bytes > kCookedDependencyGraphHardLimits.maximum_key_bytes)
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::InvalidConfiguration,
            .message = "dependency graph limits are outside hard ceilings",
        });
    }
    return CookedDependencyGraph(limits);
}

std::expected<void, CookedCacheError> CookedDependencyGraph::AddNode(CookedAssetId node)
{
    if (!IsValidCookedChunkKind(node.kind) ||
        !IsValidCookedAssetKey(node.key, limits_.maximum_key_bytes))
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::InvalidAssetId,
            .message = "dependency graph node has invalid kind or key",
        });
    }
    if (nodes_.size() >= static_cast<std::size_t>(limits_.maximum_nodes))
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::BudgetExceeded,
            .message = "dependency graph node budget exceeded",
        });
    }

    const auto it = std::lower_bound(nodes_.begin(), nodes_.end(), node);
    if (it != nodes_.end() && *it == node)
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::DuplicateNode,
            .message = "dependency graph already contains node",
        });
    }

    try
    {
        nodes_.insert(it, std::move(node));
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::AllocationFailed,
            .message = "allocation failed adding dependency graph node",
        });
    }
    return {};
}

std::expected<void, CookedCacheError> CookedDependencyGraph::AddDependency(
    CookedAssetId dependent, CookedAssetId dependency)
{
    if (!IsValidCookedChunkKind(dependent.kind) ||
        !IsValidCookedAssetKey(dependent.key, limits_.maximum_key_bytes) ||
        !IsValidCookedChunkKind(dependency.kind) ||
        !IsValidCookedAssetKey(dependency.key, limits_.maximum_key_bytes))
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::InvalidAssetId,
            .message = "dependency graph edge endpoint has invalid kind or key",
        });
    }
    if (edges_.size() >= static_cast<std::size_t>(limits_.maximum_edges))
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::BudgetExceeded,
            .message = "dependency graph edge budget exceeded",
        });
    }

    DependencyEdge edge{.dependent = std::move(dependent), .dependency = std::move(dependency)};
    const auto it = std::lower_bound(edges_.begin(), edges_.end(), edge);
    if (it != edges_.end() && *it == edge)
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::DuplicateEdge,
            .message = "dependency graph already contains edge",
        });
    }

    try
    {
        edges_.insert(it, std::move(edge));
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::AllocationFailed,
            .message = "allocation failed adding dependency graph edge",
        });
    }
    return {};
}

std::expected<std::vector<CookedAssetId>, CookedCacheError>
CookedDependencyGraph::ComputeLoadOrder() const
{
    try
    {
        const std::size_t node_count = nodes_.size();
        // nodes_ is strictly sorted by (kind, key), so node index == canonical lexical rank.
        std::vector<std::size_t> in_degree(node_count, 0U);
        std::vector<std::vector<std::size_t>> dependents_of(node_count);

        auto find_node_index = [this](const CookedAssetId& id) -> std::size_t {
            const auto it = std::lower_bound(nodes_.begin(), nodes_.end(), id);
            if (it == nodes_.end() || *it != id)
                return nodes_.size();
            return static_cast<std::size_t>(it - nodes_.begin());
        };

        for (const DependencyEdge& edge : edges_)
        {
            const std::size_t dep_idx = find_node_index(edge.dependent);
            const std::size_t req_idx = find_node_index(edge.dependency);
            if (dep_idx == node_count || req_idx == node_count)
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::MissingDependency,
                    .message = "dependency edge references an undeclared asset node",
                });
            }
            if (dep_idx == req_idx)
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::CycleDetected,
                    .message = "dependency graph contains a self-dependency cycle",
                });
            }
            dependents_of[req_idx].push_back(dep_idx);
            ++in_degree[dep_idx];
        }

        // Min-heap over sorted node indices yields deterministic lexicographical tie-breaking.
        std::priority_queue<std::size_t, std::vector<std::size_t>, std::greater<std::size_t>>
            ready;
        for (std::size_t idx = 0U; idx < node_count; ++idx)
        {
            if (in_degree[idx] == 0U)
                ready.push(idx);
        }

        std::vector<CookedAssetId> order;
        order.reserve(node_count);
        while (!ready.empty())
        {
            const std::size_t current = ready.top();
            ready.pop();
            order.push_back(nodes_[current]);
            for (const std::size_t dependent_idx : dependents_of[current])
            {
                --in_degree[dependent_idx];
                if (in_degree[dependent_idx] == 0U)
                    ready.push(dependent_idx);
            }
        }

        if (order.size() != node_count)
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::CycleDetected,
                .message = "dependency graph contains a cycle",
            });
        }

        return order;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::AllocationFailed,
            .message = "allocation failed computing dependency load order",
        });
    }
}

// ============================================================================
// CookedAssetSnapshot
// ============================================================================
CookedAssetSnapshot::CookedAssetSnapshot(const CookedGenerationId generation,
                                         const std::uint64_t logical_bytes,
                                         std::vector<Entry> sorted_entries) noexcept
    : generation_(generation),
      logical_bytes_(logical_bytes),
      entries_(std::move(sorted_entries))
{
}

std::shared_ptr<const asset::CookedAssetChunk> CookedAssetSnapshot::Find(
    const asset::CookedChunkKind kind, const std::string_view key) const noexcept
{
    if (!IsValidCookedChunkKind(kind) || key.empty())
        return nullptr;

    const auto it = std::lower_bound(
        entries_.begin(), entries_.end(), std::pair<asset::CookedChunkKind, std::string_view>{kind, key},
        [](const Entry& entry, const std::pair<asset::CookedChunkKind, std::string_view>& target) {
            if (entry.kind != target.first)
                return static_cast<std::uint8_t>(entry.kind) <
                       static_cast<std::uint8_t>(target.first);
            return std::string_view(entry.key) < target.second;
        });

    if (it == entries_.end() || it->kind != kind || std::string_view(it->key) != key)
        return nullptr;
    return it->chunk;
}

template <typename T>
[[nodiscard]] std::shared_ptr<const T> AliasTypedChunk(
    const std::shared_ptr<const asset::CookedAssetChunk>& chunk) noexcept
{
    if (!chunk)
        return nullptr;
    const auto* ptr = std::get_if<T>(&chunk->payload);
    if (ptr == nullptr)
        return nullptr;
    return std::shared_ptr<const T>(chunk, ptr);
}

std::shared_ptr<const asset::SpatialMeshIR> CookedAssetSnapshot::FindSpatialMesh(
    const std::string_view key) const noexcept
{
    return AliasTypedChunk<asset::SpatialMeshIR>(Find(asset::CookedChunkKind::SpatialMesh, key));
}

std::shared_ptr<const asset::MaterialCatalogIR> CookedAssetSnapshot::FindMaterialCatalog(
    const std::string_view key) const noexcept
{
    return AliasTypedChunk<asset::MaterialCatalogIR>(
        Find(asset::CookedChunkKind::MaterialCatalog, key));
}

std::shared_ptr<const asset::TextureStorageIR> CookedAssetSnapshot::FindTextureStorage(
    const std::string_view key) const noexcept
{
    return AliasTypedChunk<asset::TextureStorageIR>(
        Find(asset::CookedChunkKind::TextureStorage, key));
}

std::shared_ptr<const asset::MonoPcm16IR> CookedAssetSnapshot::FindMonoPcm16(
    const std::string_view key) const noexcept
{
    return AliasTypedChunk<asset::MonoPcm16IR>(Find(asset::CookedChunkKind::MonoPcm16, key));
}

std::shared_ptr<const asset::ModelIR> CookedAssetSnapshot::FindModel(
    const std::string_view key) const noexcept
{
    return AliasTypedChunk<asset::ModelIR>(Find(asset::CookedChunkKind::Model, key));
}

std::shared_ptr<const asset::CookedAnimationClipIR> CookedAssetSnapshot::FindAnimationClip(
    const std::string_view key) const noexcept
{
    return AliasTypedChunk<asset::CookedAnimationClipIR>(
        Find(asset::CookedChunkKind::AnimationClip, key));
}

std::shared_ptr<const asset::CookedAnimationClipIR> CookedAssetSnapshot::FindAnimationClipByName(
    const std::string_view clip_name) const noexcept
{
    const auto start = std::lower_bound(
        entries_.begin(), entries_.end(), asset::CookedChunkKind::AnimationClip,
        [](const Entry& entry, const asset::CookedChunkKind target) {
            return static_cast<std::uint8_t>(entry.kind) < static_cast<std::uint8_t>(target);
        });
    for (auto it = start;
         it != entries_.end() && it->kind == asset::CookedChunkKind::AnimationClip; ++it)
    {
        const auto* clip = std::get_if<asset::CookedAnimationClipIR>(&it->chunk->payload);
        if (clip != nullptr && std::string_view(clip->clip_name) == clip_name)
            return std::shared_ptr<const asset::CookedAnimationClipIR>(it->chunk, clip);
    }
    return nullptr;
}

std::shared_ptr<const asset::CookedSceneManifestIR> CookedAssetSnapshot::FindSceneManifest(
    const std::string_view key) const noexcept
{
    return AliasTypedChunk<asset::CookedSceneManifestIR>(
        Find(asset::CookedChunkKind::SceneManifest, key));
}

// ============================================================================
// CookedAssetCache
// ============================================================================
CookedAssetCache::CookedAssetCache(const CookedAssetCacheConfig config) noexcept
    : config_(config)
{
}

CookedAssetCache::CookedAssetCache(CookedAssetCache&& other) noexcept
    : config_(other.config_),
      active_generation_(std::exchange(other.active_generation_, 0U)),
      active_snapshot_(std::move(other.active_snapshot_)),
      retained_generations_(std::move(other.retained_generations_)),
      retained_chunk_count_(std::exchange(other.retained_chunk_count_, 0U)),
      retained_bytes_(std::exchange(other.retained_bytes_, 0U))
{
    other.active_snapshot_.reset();
    other.retained_generations_.clear();
}

CookedAssetCache& CookedAssetCache::operator=(CookedAssetCache&& other) noexcept
{
    if (this == &other)
        return *this;
    config_ = other.config_;
    active_generation_ = std::exchange(other.active_generation_, 0U);
    active_snapshot_ = std::move(other.active_snapshot_);
    retained_generations_ = std::move(other.retained_generations_);
    retained_chunk_count_ = std::exchange(other.retained_chunk_count_, 0U);
    retained_bytes_ = std::exchange(other.retained_bytes_, 0U);
    other.active_snapshot_.reset();
    other.retained_generations_.clear();
    return *this;
}

std::expected<CookedAssetCache, CookedCacheError> CookedAssetCache::Create(
    const CookedAssetCacheConfig config)
{
    if (config.maximum_generations == 0U ||
        config.maximum_generations > kCookedCacheHardMaxGenerations ||
        config.maximum_total_chunks == 0U ||
        config.maximum_total_chunks > kCookedCacheHardMaxTotalChunks ||
        config.maximum_total_bytes == 0U ||
        config.maximum_total_bytes > kCookedCacheHardMaxTotalBytes ||
        !IsValidContainerLimits(config.container_limits))
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::InvalidConfiguration,
            .message = "cooked asset cache configuration exceeds hard ceilings",
        });
    }
    return CookedAssetCache(config);
}

std::expected<CookedGenerationId, CookedCacheError> CookedAssetCache::PublishPackage(
    asset::CookedAssetPackage package)
{
    if (active_generation_ == std::numeric_limits<CookedGenerationId>::max())
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::GenerationExhausted,
            .message = "cooked asset cache generation counter exhausted",
        });
    }
    if (retained_generations_.size() >= static_cast<std::size_t>(config_.maximum_generations))
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::BudgetExceeded,
            .message =
                config_.maximum_generations == 1U
                    ? "single-generation cache does not permit publishing a second generation"
                    : "maximum retained generations budget exceeded; retire old generations first",
        });
    }

    const auto chunk_count = static_cast<std::uint64_t>(package.chunks.size());
    if (chunk_count > static_cast<std::uint64_t>(config_.container_limits.maximum_chunks))
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::BudgetExceeded,
            .message = "package chunk count exceeds container limit",
        });
    }
    std::uint64_t next_retained_chunks = 0U;
    if (!CheckedAddU64(retained_chunk_count_, chunk_count, next_retained_chunks) ||
        next_retained_chunks > static_cast<std::uint64_t>(config_.maximum_total_chunks))
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::BudgetExceeded,
            .message = "total cached chunks budget exceeded",
        });
    }

    // Validate every chunk and measure total logical bytes BEFORE constructing
    // the new immutable snapshot.
    std::uint64_t package_bytes = sizeof(CookedAssetSnapshot);
    for (const asset::CookedAssetChunk& chunk : package.chunks)
    {
        const auto measured = ValidateAndMeasureChunk(chunk, config_.container_limits);
        if (!measured.has_value())
            return std::unexpected(measured.error());
        if (!CheckedAddU64(package_bytes, *measured, package_bytes))
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::BudgetExceeded,
                .message = "package byte total overflow",
            });
        }
    }

    std::uint64_t next_retained_bytes = 0U;
    if (!CheckedAddU64(retained_bytes_, package_bytes, next_retained_bytes) ||
        next_retained_bytes > config_.maximum_total_bytes)
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::BudgetExceeded,
            .message = "total cached bytes budget exceeded",
        });
    }

    try
    {
        std::vector<CookedAssetSnapshot::Entry> entries;
        entries.reserve(package.chunks.size());
        for (asset::CookedAssetChunk& chunk : package.chunks)
        {
            const asset::CookedChunkKind kind = asset::CookedChunkKindOf(chunk.payload);
            std::string key_copy = chunk.key;
            auto shared_chunk = std::make_shared<const asset::CookedAssetChunk>(std::move(chunk));
            entries.push_back(CookedAssetSnapshot::Entry{
                .kind = kind,
                .key = std::move(key_copy),
                .chunk = std::move(shared_chunk),
            });
        }

        std::sort(entries.begin(), entries.end(),
                  [](const CookedAssetSnapshot::Entry& left,
                     const CookedAssetSnapshot::Entry& right) {
                      if (left.kind != right.kind)
                          return static_cast<std::uint8_t>(left.kind) <
                                 static_cast<std::uint8_t>(right.kind);
                      return left.key < right.key;
                  });

        for (std::size_t idx = 1U; idx < entries.size(); ++idx)
        {
            if (entries[idx - 1U].kind == entries[idx].kind &&
                entries[idx - 1U].key == entries[idx].key)
            {
                return std::unexpected(CookedCacheError{
                    .code = CookedCacheErrorCode::DuplicateChunkKey,
                    .message = "package contains duplicate (kind, key) chunk",
                });
            }
        }

        const CookedGenerationId next_generation = active_generation_ + 1U;
        auto snapshot = std::make_shared<const CookedAssetSnapshot>(
            next_generation, package_bytes, std::move(entries));

        // Reserve storage BEFORE mutating any live state (transactional swap).
        retained_generations_.reserve(retained_generations_.size() + 1U);
        retained_generations_.push_back(snapshot);
        active_snapshot_ = std::move(snapshot);
        active_generation_ = next_generation;
        retained_chunk_count_ = next_retained_chunks;
        retained_bytes_ = next_retained_bytes;
        return next_generation;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::AllocationFailed,
            .message = "allocation failed publishing cooked asset generation",
        });
    }
}

std::expected<CookedGenerationId, CookedCacheError> CookedAssetCache::PublishFile(
    const std::filesystem::path& path)
{
    try
    {
        auto read_result = asset::ReadCookedPackageFile(path, config_.container_limits);
        if (!read_result.has_value())
        {
            return std::unexpected(CookedCacheError{
                .code = CookedCacheErrorCode::ContainerError,
                .message = read_result.error().message,
            });
        }
        return PublishPackage(std::move(*read_result));
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(CookedCacheError{
            .code = CookedCacheErrorCode::AllocationFailed,
            .message = "allocation failed reading cooked asset package file",
        });
    }
}

std::size_t CookedAssetCache::RetireOldGenerations() noexcept
{
    if (!active_snapshot_)
    {
        const std::size_t dropped = retained_generations_.size();
        retained_generations_.clear();
        retained_chunk_count_ = 0U;
        retained_bytes_ = 0U;
        return dropped;
    }

    const std::size_t before = retained_generations_.size();
    std::size_t kept = 0U;
    for (std::size_t idx = 0U; idx < retained_generations_.size(); ++idx)
    {
        if (retained_generations_[idx] == active_snapshot_)
        {
            if (kept != idx)
                retained_generations_[kept] = std::move(retained_generations_[idx]);
            ++kept;
        }
    }
    retained_generations_.resize(kept);
    retained_chunk_count_ = static_cast<std::uint64_t>(active_snapshot_->ChunkCount());
    retained_bytes_ = active_snapshot_->logical_bytes();
    return before - kept;
}

std::shared_ptr<const asset::CookedAssetChunk> CookedAssetCache::Find(
    const asset::CookedChunkKind kind, const std::string_view key) const noexcept
{
    if (!active_snapshot_)
        return nullptr;
    return active_snapshot_->Find(kind, key);
}

std::shared_ptr<const asset::SpatialMeshIR> CookedAssetCache::FindSpatialMesh(
    const std::string_view key) const noexcept
{
    if (!active_snapshot_)
        return nullptr;
    return active_snapshot_->FindSpatialMesh(key);
}

std::shared_ptr<const asset::MaterialCatalogIR> CookedAssetCache::FindMaterialCatalog(
    const std::string_view key) const noexcept
{
    if (!active_snapshot_)
        return nullptr;
    return active_snapshot_->FindMaterialCatalog(key);
}

std::shared_ptr<const asset::TextureStorageIR> CookedAssetCache::FindTextureStorage(
    const std::string_view key) const noexcept
{
    if (!active_snapshot_)
        return nullptr;
    return active_snapshot_->FindTextureStorage(key);
}

std::shared_ptr<const asset::MonoPcm16IR> CookedAssetCache::FindMonoPcm16(
    const std::string_view key) const noexcept
{
    if (!active_snapshot_)
        return nullptr;
    return active_snapshot_->FindMonoPcm16(key);
}

std::shared_ptr<const asset::ModelIR> CookedAssetCache::FindModel(
    const std::string_view key) const noexcept
{
    if (!active_snapshot_)
        return nullptr;
    return active_snapshot_->FindModel(key);
}

std::shared_ptr<const asset::CookedAnimationClipIR> CookedAssetCache::FindAnimationClip(
    const std::string_view key) const noexcept
{
    if (!active_snapshot_)
        return nullptr;
    return active_snapshot_->FindAnimationClip(key);
}

std::shared_ptr<const asset::CookedAnimationClipIR> CookedAssetCache::FindAnimationClipByName(
    const std::string_view clip_name) const noexcept
{
    if (!active_snapshot_)
        return nullptr;
    return active_snapshot_->FindAnimationClipByName(clip_name);
}

std::shared_ptr<const asset::CookedSceneManifestIR> CookedAssetCache::FindSceneManifest(
    const std::string_view key) const noexcept
{
    if (!active_snapshot_)
        return nullptr;
    return active_snapshot_->FindSceneManifest(key);
}
} // namespace omega::runtime
