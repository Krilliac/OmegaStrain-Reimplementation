#include "sandbox_checkpoint.h"
#include "omega/content/retail_level_table.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {
namespace app = omega::app;
namespace gp = omega::gameplay;
namespace persist = omega::persistence;
int failures = 0;

void Check(bool value, std::string_view message) {
    if (!value) { ++failures; std::cerr << "FAILED: " << message << '\n'; }
}
void Require(bool value, std::string_view message) {
    if (!value) throw std::runtime_error(std::string(message));
}
template<class T>
void Error(const std::expected<T, app::SandboxCheckpointError>& result,
           app::SandboxCheckpointError expected, std::string_view message) {
    Check(!result && result.error() == expected, message);
}

gp::MissionGraphRuntime Graph(std::uint32_t target = 101U) {
    std::array<gp::MissionObjectiveNode, 2U> nodes{};
    nodes[0].id = 1U;
    nodes[0].target_id = target;
    nodes[0].checkpoint_bit = std::uint8_t{0U};
    nodes[1].id = 2U;
    nodes[1].kind = gp::MissionObjectiveKind::SurviveTimer;
    nodes[1].time_limit_seconds = 20.0F;
    nodes[1].prerequisite_ids[0] = 1U;
    nodes[1].prerequisite_count = 1U;
    auto graph = gp::MissionGraphRuntime::Create(nodes);
    Require(graph.has_value(), "synthetic mission graph validates");
    return *graph;
}

struct Fixture {
    gp::MissionGraphRuntime graph = Graph();
    app::SandboxCheckpoint initial{};
    gp::CharacterControllerParams player_params{};
    gp::WeaponParams weapon_params{};
    std::array<gp::CollisionTriangle, 1U> collision{};
    std::array<gp::CoverSegment, 1U> cover{};
    app::SandboxSceneId scene{};

    Fixture() {
        initial.mission_checkpoint = graph.CaptureCheckpoint();
        initial.player_state.position = {1.0F, 2.0F, 4.0F};
        initial.trigger_count = 1U;
        initial.triggers[0].zone_id = 101U;
        initial.triggers[0].position = {5.0F, 6.0F, 4.0F};
        initial.triggers[0].radius = 3.0F;
        initial.npc_count = 1U;
        initial.npcs[0].character.position = {20.0F, 10.0F, 4.0F};
        initial.npcs[0].patrol_waypoint_count = 2U;
        initial.npcs[0].patrol_waypoints[0] = {20.0F, 10.0F, 4.0F};
        initial.npcs[0].patrol_waypoints[1] = {30.0F, 10.0F, 4.0F};
        initial.loadout.count = 1U;
        initial.loadout.items[0] = {{7U, gp::LoadoutSlot::Primary, 12U, 72U, 0U, 8.0F}, 12U, 60U, 0U};
        initial.loadout.equipped_by_slot[0] = std::uint16_t{7U};
        collision[0] = {{0.0F, 0.0F, 0.0F}, {50.0F, 0.0F, 0.0F}, {0.0F, 50.0F, 0.0F}};
        cover[0].id = 5U;
        cover[0].start = {0.0F, 0.0F, 0.0F};
        cover[0].end = {10.0F, 0.0F, 0.0F};
        cover[0].outward_normal = {0.0F, 1.0F, 0.0F};
        const auto digest = app::ComputeSandboxSceneId(Description());
        Require(digest.has_value(), "synthetic scene computes identity");
        scene = *digest;
    }
    app::SandboxSceneDescription Description() const {
        return {"MINSK", initial, player_params, weapon_params, collision, cover,
                false, false, false};
    }
    app::SandboxCheckpointContext Context(const app::SandboxCheckpoint& live,
        app::SandboxCheckpointOwner owner = {}) const {
        return {"MINSK", std::move(owner), scene, live, graph, cover};
    }
    app::SandboxCheckpoint Dynamic() const {
        auto state = initial;
        auto progressed = graph;
        Require(progressed.NotifyZoneReached(101U) == 1U, "reach advances mission");
        (void)progressed.Step(1.25F);
        state.mission_checkpoint = progressed.CaptureCheckpoint();
        state.camera_mode = app::Sandbox3DCameraMode::FreeFly;
        state.free_fly_pose = {{9.0F, 8.0F, 7.0F}, 0.5F, -0.25F};
        state.player_yaw = 0.75F;
        state.follow_pitch_offset = -0.1F;
        state.player_crouching = true;
        state.player_aiming = true;
        state.camera_stance_height_offset = -1.0F;
        state.camera_sprint_distance_offset = 0.5F;
        state.camera_air_height_offset = 0.25F;
        state.camera_aim_blend = 0.6F;
        state.player_anim_time = 2.0F;
        state.player_walk_blend = 0.3F;
        state.player_crouch_blend = 0.7F;
        state.player_aim_blend = 0.4F;
        state.player_state = {{3.0F, 5.0F, 6.0F}, {1.0F, -1.0F, 0.5F}, false};
        state.player_health = {63.0F, true};
        state.player_weapon = {0.1F, 0.2F};
        state.loadout.items[0].magazine_ammo = 5U;
        state.loadout.items[0].reserve_ammo = 42U;
        state.player_in_cover = true;
        state.active_cover_segment_index = 0U;
        state.triggers[0].fired = true;
        auto& npc = state.npcs[0];
        npc.character = {{24.0F, 11.0F, 4.0F}, {2.0F, 0.0F, 0.0F}, true};
        npc.facing = {1.0F, 0.0F, 0.0F};
        npc.awareness = {gp::NpcState::Chasing, {3.0F, 5.0F, 6.0F}, true, 0.5F};
        npc.weapon = {0.7F, 0.4F};
        npc.health = {37.0F, true};
        npc.current_waypoint = 1U;
        npc.sees_player = true;
        npc.anim_time = 3.0F;
        npc.walk_blend = 0.8F;
        return state;
    }
};

// Exact comparisons name the contract fields; no object-representation/padding comparisons.
void SameDynamic(const app::SandboxCheckpoint& actual, const app::SandboxCheckpoint& expected) {
#define FIELD(name) Check(actual.name == expected.name, "restored " #name)
    FIELD(mission_checkpoint); FIELD(camera_mode); FIELD(free_fly_pose);
    FIELD(player_yaw); FIELD(follow_pitch_offset); FIELD(player_crouching);
    FIELD(player_sprinting); FIELD(player_aiming); FIELD(camera_stance_height_offset);
    FIELD(camera_sprint_distance_offset); FIELD(camera_air_height_offset); FIELD(camera_aim_blend);
    FIELD(player_anim_time); FIELD(player_walk_blend); FIELD(player_crouch_blend); FIELD(player_aim_blend);
    FIELD(player_state); FIELD(player_health); FIELD(player_weapon); FIELD(loadout);
    FIELD(player_in_cover); FIELD(active_cover_segment_index); FIELD(active_cover_height);
    FIELD(trigger_count); FIELD(npc_count);
#undef FIELD
    for (std::size_t i = 0U; i < expected.trigger_count; ++i)
        Check(actual.triggers[i].fired == expected.triggers[i].fired, "restored trigger fired");
    for (std::size_t i = 0U; i < expected.npc_count; ++i) {
        const auto& a = actual.npcs[i]; const auto& e = expected.npcs[i];
        Check(a.character == e.character && a.facing == e.facing && a.awareness == e.awareness &&
              a.weapon == e.weapon && a.health == e.health && a.current_waypoint == e.current_waypoint &&
              a.sees_player == e.sees_player && a.anim_time == e.anim_time && a.walk_blend == e.walk_blend,
              "restored all NPC dynamic fields");
    }
}

void TestSceneIdentity() {
    Fixture f;
    Fixture equivalent;
    Check(f.scene == equivalent.scene, "equivalent independently owned scene values hash equally");
    f.collision[0].a.x = -0.0F;
    Check(app::ComputeSandboxSceneId(f.Description()) == f.scene, "negative zero has canonical scene identity");
    f.initial.triggers[0].visual_floor_z = 9.0F;
    f.initial.free_fly_pose.position = {7.0F, 8.0F, 9.0F};
    auto visual = f.Description(); visual.visual = true;
    Check(app::ComputeSandboxSceneId(visual) == f.scene, "presentation and camera do not change scene identity");
    f.initial = equivalent.initial;
    const auto differs = [&f](const app::SandboxSceneDescription& description, std::string_view label) {
        const auto result = app::ComputeSandboxSceneId(description);
        Check(result && *result != f.scene, label);
    };
    f.collision[0].b.x += 1.0F;
    differs(f.Description(), "collision coordinate binds identity");
    f.collision = equivalent.collision;
    f.cover[0].end.x += 1.0F;
    differs(f.Description(), "cover endpoint binds identity");
    f.cover = equivalent.cover;
    f.initial.triggers[0].radius += 1.0F;
    differs(f.Description(), "trigger geometry binds identity");
    f.initial = equivalent.initial;
    ++f.initial.triggers[0].zone_id;
    differs(f.Description(), "trigger zone binds identity");
    f.initial = equivalent.initial;
    f.initial.npcs[0].patrol_waypoints[1].x += 1.0F;
    differs(f.Description(), "NPC patrol binds identity");
    f.initial = equivalent.initial;
    f.initial.npcs[0].weapon_params.damage += 1.0F;
    differs(f.Description(), "NPC weapon tuning binds identity");
    f.initial = equivalent.initial;
    f.player_params.radius += 1.0F;
    differs(f.Description(), "player controller binds identity");
    f.player_params = equivalent.player_params;
    f.weapon_params.damage += 1.0F;
    differs(f.Description(), "player weapon tuning binds identity");
    f.weapon_params = equivalent.weapon_params;
    f.initial.npc_count = static_cast<std::uint32_t>(f.initial.npcs.size() + 1U);
    Check(!app::ComputeSandboxSceneId(f.Description()), "scene rejects oversized NPC count");
    f.initial = equivalent.initial;
    f.initial.trigger_count = static_cast<std::uint32_t>(f.initial.triggers.size() + 1U);
    Check(!app::ComputeSandboxSceneId(f.Description()), "scene rejects oversized trigger count");
    f.initial = equivalent.initial;
    f.collision[0].b.x = std::numeric_limits<float>::infinity();
    Check(!app::ComputeSandboxSceneId(f.Description()), "scene rejects nonfinite collision");
}

void TestSceneIdentityAcrossHashBlocks() {
    Fixture f;
    // Each canonical triangle contributes nine four-byte floats. The last
    // triangle lies beyond 64 KiB even before the scene header is counted.
    std::vector<gp::CollisionTriangle> collision(2048U, f.collision[0]);
    auto description = f.Description();
    description.collision = collision;
    const auto original = app::ComputeSandboxSceneId(description);
    Require(original.has_value(), "multi-block scene hashes");
    Check(app::ComputeSandboxSceneId(description) == original, "multi-block scene hash is deterministic");
    collision.back().c.z += 1.0F;
    const auto changed = app::ComputeSandboxSceneId(description);
    Check(changed && changed != original, "geometry after 64 KiB changes scene identity");
    collision.back() = f.collision[0];
    Check(app::ComputeSandboxSceneId(description) == original, "restored geometry restores multi-block identity");
}

void TestRoundtripAndRejectedPayloads() {
    Fixture f;
    const auto dynamic = f.Dynamic();
    const auto encoded = app::EncodeSandboxCheckpoint(f.Context(dynamic));
    Require(encoded.has_value(), "nontrivial dynamic state encodes");
    Check(!encoded->empty() && encoded->size() <= app::kMaxCheckpointPayloadBytes, "payload bounded");
    const auto original_graph = f.graph.CaptureCheckpoint();
    const auto decoded = app::DecodeSandboxCheckpoint(f.Context(f.initial), *encoded);
    Require(decoded.has_value(), "nontrivial dynamic state decodes");
    SameDynamic(*decoded, dynamic);
    Check(decoded->npcs[0].patrol_waypoints == f.initial.npcs[0].patrol_waypoints &&
          decoded->npcs[0].vision == f.initial.npcs[0].vision &&
          decoded->triggers[0].position == f.initial.triggers[0].position,
          "decode retains caller-owned static scene values");
    const auto reencoded = app::EncodeSandboxCheckpoint(f.Context(*decoded));
    Check(reencoded && *reencoded == *encoded, "roundtrip encoding deterministic");
    const app::SandboxCheckpointOwner synthetic_owner{
        omega::profiles::ProfileId::FromBytes({1U}), omega::profiles::CharacterId::FromBytes({2U})};
    const auto owned_payload = app::EncodeSandboxCheckpoint(f.Context(dynamic, synthetic_owner));
    Check(owned_payload && *owned_payload == *encoded, "owner identity belongs to outer record only");
    auto terminal = dynamic;
    auto terminal_graph = f.graph;
    terminal_graph.NotifyPlayerDefeated();
    terminal.mission_checkpoint = terminal_graph.CaptureCheckpoint();
    terminal.player_health = {0.0F, false};
    terminal.npcs[0].health = {0.0F, false};
    terminal.player_in_cover = false;
    terminal.active_cover_segment_index.reset();
    terminal.player_crouching = false;
    terminal.player_aiming = false;
    terminal.player_sprinting = true;
    terminal.camera_mode = app::Sandbox3DCameraMode::ThirdPersonFollow;
    const auto terminal_bytes = app::EncodeSandboxCheckpoint(f.Context(terminal));
    Require(terminal_bytes.has_value(), "terminal/dead/no-cover state encodes");
    const auto terminal_decoded = app::DecodeSandboxCheckpoint(f.Context(f.initial), *terminal_bytes);
    Require(terminal_decoded.has_value(), "terminal/dead/no-cover state decodes");
    SameDynamic(*terminal_decoded, terminal);
    const auto reject = [&f](const std::vector<std::byte>& bytes, std::string_view message) {
        Error(app::DecodeSandboxCheckpoint(f.Context(f.initial), bytes),
              app::SandboxCheckpointError::InvalidRecord, message);
    };
    // Capture the writer's real bytes; every strict prefix is truncated, including empty.
    for (std::size_t size = 0U; size < encoded->size(); ++size) {
        const auto prefix = std::span<const std::byte>(*encoded).first(size);
        Check(!app::DecodeSandboxCheckpoint(f.Context(f.initial), prefix), "every truncated prefix rejected");
    }
    auto appended = *encoded; appended.push_back(std::byte{0});
    reject(appended, "trailing bytes rejected");
    reject(std::vector<std::byte>(app::kMaxCheckpointPayloadBytes + 1U), "oversized payload rejected");
    // Discover the bool byte by changing exactly one public field through the real writer.
    auto toggled = dynamic; toggled.player_crouching = !dynamic.player_crouching;
    const auto other = app::EncodeSandboxCheckpoint(f.Context(toggled));
    Require(other && other->size() == encoded->size(), "bool toggle preserves payload shape");
    std::size_t changes = 0U;
    auto bad_bool = *encoded;
    for (std::size_t i = 0U; i < encoded->size(); ++i) {
        if ((*encoded)[i] != (*other)[i]) { ++changes; bad_bool[i] = std::byte{2}; }
    }
    Require(changes == 1U, "writer isolates one canonical bool byte");
    reject(bad_bool, "noncanonical bool rejected");
    // Writer::Value(float) specifies little-endian IEEE bits. Discover this
    // scalar's position from two actual writer captures, never a fixed offset.
    auto float_a = dynamic; auto float_b = dynamic;
    float_a.player_yaw = std::bit_cast<float>(std::uint32_t{0x3F123456U});
    float_b.player_yaw = std::bit_cast<float>(std::uint32_t{0x3E654321U});
    const auto bytes_a = app::EncodeSandboxCheckpoint(f.Context(float_a));
    const auto bytes_b = app::EncodeSandboxCheckpoint(f.Context(float_b));
    Require(bytes_a && bytes_b && bytes_a->size() == bytes_b->size(), "finite float probes encode");
    std::vector<std::size_t> float_changes;
    for (std::size_t i = 0U; i < bytes_a->size(); ++i)
        if ((*bytes_a)[i] != (*bytes_b)[i]) float_changes.push_back(i);
    Require(float_changes.size() == sizeof(float) && float_changes.back() - float_changes.front() == 3U,
            "real captures isolate float's four serialized bytes");
    for (const float invalid : {std::numeric_limits<float>::infinity(),
                                std::numeric_limits<float>::quiet_NaN()}) {
        auto corrupted = *bytes_a;
        const auto bits = std::bit_cast<std::uint32_t>(invalid);
        for (std::size_t i = 0U; i < sizeof(float); ++i)
            corrupted[float_changes[i]] = static_cast<std::byte>((bits >> (8U * i)) & 0xFFU);
        reject(corrupted, "nonfinite float payload rejected");
    }
    // Count locations are the first difference in real writer captures with
    // one extra final element; no field byte offsets are assumed.
    const auto reject_count = [&f, &encoded, &reject](app::SandboxCheckpoint expanded,
                                                               std::string_view label) {
        const auto expanded_bytes = app::EncodeSandboxCheckpoint(f.Context(expanded));
        Require(expanded_bytes.has_value(), "larger-count synthetic fixture encodes");
        const auto common_size = std::min(encoded->size(), expanded_bytes->size());
        std::size_t index = 0U;
        while (index < common_size && (*encoded)[index] == (*expanded_bytes)[index]) ++index;
        Require(index < common_size, "count differs in writer capture");
        auto corrupted = *encoded;
        corrupted[index] = std::byte{255};
        reject(corrupted, label);
    };
    auto expanded = dynamic;
    expanded.npc_count = 2U; expanded.npcs[1] = dynamic.npcs[0];
    reject_count(expanded, "NPC count beyond capacity rejected on decode");
    expanded = dynamic;
    expanded.trigger_count = 2U; expanded.triggers[1] = dynamic.triggers[0];
    expanded.triggers[1].zone_id = 102U;
    reject_count(expanded, "trigger count beyond capacity rejected on decode");
    expanded = dynamic;
    expanded.loadout.count = 2U; expanded.loadout.items[1] = dynamic.loadout.items[0];
    expanded.loadout.items[1].spec.item_id = 8U;
    reject_count(expanded, "inventory count beyond capacity rejected on decode");
    auto wrong_graph = Graph(999U);
    const app::SandboxCheckpointContext mismatch{"MINSK", {}, f.scene, f.initial, wrong_graph, f.cover};
    Check(!app::DecodeSandboxCheckpoint(mismatch, *encoded), "mission topology mismatch rejected");
    SameDynamic(f.initial, Fixture{}.initial);
    Check(f.graph.CaptureCheckpoint() == original_graph, "decode success and failures do not mutate graph");
}

void TestEncodeValidation() {
    Fixture f;
    auto state = f.Dynamic();
    const auto reject = [&f](const app::SandboxCheckpoint& value, std::string_view label) {
        Error(app::EncodeSandboxCheckpoint(f.Context(value)), app::SandboxCheckpointError::InvalidState, label);
    };
    state.npc_count = static_cast<std::uint32_t>(state.npcs.size() + 1U);
    reject(state, "oversized NPC count rejected before indexing");
    state = f.Dynamic(); state.trigger_count = static_cast<std::uint32_t>(state.triggers.size() + 1U);
    reject(state, "oversized trigger count rejected before indexing");
    state = f.Dynamic(); state.npcs[0].patrol_waypoint_count = 9U;
    reject(state, "oversized NPC patrol count rejected");
    state = f.Dynamic(); state.npcs[0].current_waypoint = 2U;
    reject(state, "out-of-range NPC waypoint rejected");
    state = f.Dynamic(); state.loadout.count = static_cast<std::uint8_t>(gp::kMaxInventoryItems + 1U);
    reject(state, "oversized inventory count rejected");
    state = f.Dynamic(); state.active_cover_segment_index = 1U;
    reject(state, "out-of-range cover index rejected");
    state = f.Dynamic(); state.player_in_cover = false;
    reject(state, "a stale index cannot survive leaving cover");
    state = f.Dynamic(); state.free_fly_pose.pitch = 1.6F;
    reject(state, "a saved free camera respects the live pitch bound");
    state = f.Dynamic(); state.player_yaw = std::numeric_limits<float>::infinity();
    reject(state, "nonfinite player yaw rejected");
    state = f.Dynamic(); state.npcs[0].awareness.timer = std::numeric_limits<float>::quiet_NaN();
    reject(state, "nonfinite NPC timer rejected");
    state = f.Dynamic(); state.mission_checkpoint.mission_elapsed_seconds = std::numeric_limits<double>::infinity();
    reject(state, "nonfinite mission timer rejected");
    state = f.Dynamic(); state.loadout.items[0].magazine_ammo = 13U;
    reject(state, "ammo above authored magazine capacity rejected");
    state = f.initial; state.npc_count = 0U; state.trigger_count = 0U;
    const auto empty = app::EncodeSandboxCheckpoint(f.Context(state));
    Require(empty.has_value(), "empty dynamic actor arrays encode");
    const auto empty_decoded = app::DecodeSandboxCheckpoint(f.Context(state), *empty);
    Require(empty_decoded.has_value(), "empty dynamic actor arrays decode");
    SameDynamic(*empty_decoded, state);
    state = f.initial;
    state.npc_count = static_cast<std::uint32_t>(state.npcs.size());
    for (auto& npc : state.npcs) npc = f.initial.npcs[0];
    state.trigger_count = static_cast<std::uint32_t>(state.triggers.size());
    for (std::size_t i = 0U; i < state.triggers.size(); ++i) {
        state.triggers[i] = f.initial.triggers[0];
        state.triggers[i].zone_id = 101U + static_cast<std::uint32_t>(i);
    }
    state.loadout.count = static_cast<std::uint8_t>(state.loadout.items.size());
    for (std::size_t i = 0U; i < state.loadout.items.size(); ++i) {
        state.loadout.items[i] = f.initial.loadout.items[0];
        state.loadout.items[i].spec.item_id = static_cast<std::uint16_t>(7U + i);
    }
    const auto maximum = app::EncodeSandboxCheckpoint(f.Context(state));
    Require(maximum.has_value(), "maximum NPC, trigger and inventory capacities encode");
    Check(maximum->size() <= app::kMaxCheckpointPayloadBytes, "maximum-capacity payload stays bounded");
    const auto maximum_decoded = app::DecodeSandboxCheckpoint(f.Context(state), *maximum);
    Require(maximum_decoded.has_value(), "maximum-capacity payload decodes");
    SameDynamic(*maximum_decoded, state);
}

class TempDirectory {
public:
    TempDirectory() {
        static std::atomic<std::uint64_t> sequence{0U};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto parent = std::filesystem::temp_directory_path();
        for (unsigned int attempt = 0U; attempt < 32U; ++attempt) {
            const auto candidate = parent / ("openomega-checkpoint-tests-" + std::to_string(stamp) +
                                            "-" + std::to_string(sequence.fetch_add(1U)));
            std::error_code error;
            if (std::filesystem::create_directory(candidate, error)) { root_ = candidate; return; }
            Require(!error, "unique test directory can be created");
        }
        throw std::runtime_error("unique test directory attempts exhausted");
    }
    ~TempDirectory() {
        if (root_.empty()) return;
        std::error_code error;
        std::filesystem::remove_all(root_, error);
        Check(!error, "owned synthetic directory removed");
    }
    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;
    const std::filesystem::path& path() const { return root_; }
private:
    std::filesystem::path root_;
};

void TestAutomaticStartCompatibility() {
    Fixture old_start, new_start;
    new_start.initial.player_state.position.y += 16.0F;
    new_start.initial.triggers[0].position.y += 16.0F;
    new_start.initial.triggers[0].visual_floor_z = 2.5F;
    const auto id = app::ComputeSandboxSceneId(new_start.Description());
    Require(id && *id != old_start.scene, "separate automatic starts have distinct scene IDs");
    new_start.scene = *id;
    TempDirectory temp;
    auto db = persist::SaveDatabase::Open({temp.path(), {}});
    Require(db.has_value(), "two-start checkpoint database opens");
    const auto old = old_start.Dynamic();
    Require(app::WriteSandboxCheckpoint(*db, old_start.Context(old)).has_value(), "write first start");
    const auto saved = db->generation();
    auto current = new_start.Context(new_start.initial);
    current.alternate_start = app::SandboxStartLayout{old_start.scene, old_start.initial.triggers[0]};
    const auto earlier = app::ReadSandboxCheckpoint(*db, current);
    Require(earlier && *earlier, "exact earlier start is accepted");
    SameDynamic(**earlier, old);
    Check((**earlier).restored_scene == old_start.scene &&
          (**earlier).triggers[0].position.y == old.triggers[0].position.y &&
          (**earlier).triggers[0].visual_floor_z == old.triggers[0].visual_floor_z &&
          (**earlier).triggers[0].fired, "earlier geometry keeps the saved fired state");
    const auto bytes = app::EncodeSandboxCheckpoint(old_start.Context(old));
    Require(bytes.has_value(), "original layout encodes");
    const auto payload = app::DecodeSandboxCheckpoint(old_start.Context(**earlier), *bytes);
    Check(payload && !payload->restored_scene,
          "payload decoding alone never inherits a scene identity from the live state");
    Error(app::WriteSandboxCheckpoint(*db, new_start.Context(**earlier)),
          app::SandboxCheckpointError::Incompatible, "a restored record cannot be relabeled");
    auto wrong = current;
    ++wrong.alternate_start->marker.zone_id;
    Error(app::ReadSandboxCheckpoint(*db, wrong), app::SandboxCheckpointError::Incompatible,
          "a different marker cannot substitute for the primary zone");
    wrong.alternate_start = current.alternate_start;
    wrong.alternate_start->scene[0] ^= std::byte{1};
    Error(app::ReadSandboxCheckpoint(*db, wrong), app::SandboxCheckpointError::Incompatible,
          "an unrelated scene still fails both checks");
    Error(app::WriteSandboxCheckpoint(*db, wrong), app::SandboxCheckpointError::Incompatible,
          "unknown scene cannot overwrite earlier record");
    Check(db->generation() == saved, "preview and rejection preserve the database");
    Require(app::WriteSandboxCheckpoint(*db, current).has_value(), "explicit save replaces compatible record");
    auto prior = old_start.Context(old);
    prior.alternate_start = app::SandboxStartLayout{*id, new_start.initial.triggers[0]};
    const auto later = app::ReadSandboxCheckpoint(*db, prior);
    Require(later && *later, "reverse direction also selects the exact layout");
    Check((**later).restored_scene == *id && !(**later).triggers[0].fired &&
          (**later).triggers[0].position.y == new_start.initial.triggers[0].position.y &&
          (**later).triggers[0].visual_floor_z == 2.5F, "newer geometry and fired state agree");
}

void TestDatabaseCheckpointLifecycle() {
    Fixture f;
    TempDirectory temp;
    const auto dynamic = f.Dynamic();
    const app::SandboxCheckpointOwner owner{
        omega::profiles::ProfileId::FromBytes({1U}), omega::profiles::CharacterId::FromBytes({2U})};
    const app::SandboxCheckpointOwner owner2{
        omega::profiles::ProfileId::FromBytes({1U}), omega::profiles::CharacterId::FromBytes({3U})};
    std::uint64_t saved_generation = 0U;
    {
        auto opened = persist::SaveDatabase::Open({temp.path(), {}});
        Require(opened.has_value(), "synthetic save database opens");
        auto& database = *opened;
        const auto invalid_context = [&database, &f](app::SandboxCheckpointContext context) {
            Error(app::ReadSandboxCheckpoint(database, context), app::SandboxCheckpointError::InvalidState,
                  "invalid ownership or level cannot read");
            Error(app::WriteSandboxCheckpoint(database, context), app::SandboxCheckpointError::InvalidState,
                  "invalid ownership or level cannot write");
            Check(database.generation() == 0U && database.record_count() == 0U,
                  "invalid context creates no records");
            SameDynamic(context.live, f.initial);
        };
        auto partial_profile = f.Context(f.initial);
        partial_profile.owner.profile = owner.profile;
        invalid_context(partial_profile);
        auto partial_character = f.Context(f.initial);
        partial_character.owner.character = owner.character;
        invalid_context(partial_character);
        auto unknown = f.Context(f.initial); unknown.level = "UNKNOWN";
        invalid_context(unknown);
        const auto absent = app::ReadSandboxCheckpoint(database, f.Context(f.initial));
        Check(absent && !absent->has_value() && database.generation() == 0U,
              "absent read returns empty without writing");
        Require(app::WriteSandboxCheckpoint(database, f.Context(dynamic)).has_value(), "guest checkpoint writes");
        const auto generation = database.generation();
        Require(app::WriteSandboxCheckpoint(database, f.Context(dynamic)).has_value(), "identical guest save succeeds");
        Check(database.generation() == generation, "identical checkpoint is a generation no-op");
        Require(app::WriteSandboxCheckpoint(database, f.Context(f.initial, owner)).has_value(), "confirmed owner writes same level");
        Require(app::WriteSandboxCheckpoint(database, f.Context(f.initial, owner2)).has_value(), "second character writes same level");
        Check(database.record_count() == 3U, "guest and two owner slots stay separate at same level");
        const auto guest = app::ReadSandboxCheckpoint(database, f.Context(f.initial));
        Require(guest && guest->has_value(), "guest record found");
        SameDynamic(**guest, dynamic);
        const auto owned = app::ReadSandboxCheckpoint(database, f.Context(dynamic, owner));
        Require(owned && owned->has_value(), "owner record found");
        SameDynamic(**owned, f.initial);
        auto incompatible = f.Context(f.initial); incompatible.scene[0] ^= std::byte{1};
        const auto prior_generation = database.generation();
        Error(app::ReadSandboxCheckpoint(database, incompatible), app::SandboxCheckpointError::Incompatible,
              "different scene cannot read existing record");
        Error(app::WriteSandboxCheckpoint(database, incompatible), app::SandboxCheckpointError::Incompatible,
              "different scene cannot overwrite existing record");
        Check(database.generation() == prior_generation, "incompatible operations preserve generation");
        const auto still_guest = app::ReadSandboxCheckpoint(database, f.Context(f.initial));
        Require(still_guest && still_guest->has_value(), "incompatible write preserves readable guest");
        SameDynamic(**still_guest, dynamic);
        saved_generation = database.generation();
    }
    {
        auto reopened = persist::SaveDatabase::Open({temp.path(), {}});
        Require(reopened.has_value(), "database reopens after owner releases lock");
        auto& database = *reopened;
        Check(database.generation() == saved_generation && database.record_count() == 3U,
              "reopen preserves generation and scoped records");
        const auto guest = app::ReadSandboxCheckpoint(database, f.Context(f.initial));
        Require(guest && guest->has_value(), "reopened guest checkpoint decodes");
        SameDynamic(**guest, dynamic);
        const auto listing = database.List();
        Require(listing.has_value(), "database listing provides checkpoint key");
        const auto found = std::find_if(listing->begin(), listing->end(), [](const auto& info) {
            return info.key == "viewer/checkpoints/guest/minsk";
        });
        Require(found != listing->end(), "guest slot key follows documented contract");
        const auto record = database.Read(found->key);
        Require(record && record->has_value(), "raw synthetic guest record found");
        const std::array mutation{persist::SaveMutation::Put(found->key, found->schema_version + 1U, (**record).value)};
        Require(database.Commit(mutation).has_value(), "unsupported schema injected through database API");
        const auto invalid_generation = database.generation();
        Error(app::ReadSandboxCheckpoint(database, f.Context(f.initial)), app::SandboxCheckpointError::InvalidRecord,
              "unsupported record schema rejected");
        Error(app::WriteSandboxCheckpoint(database, f.Context(dynamic)), app::SandboxCheckpointError::InvalidRecord,
              "unsupported record schema cannot be overwritten");
        const auto unchanged = database.Read(found->key);
        Check(database.generation() == invalid_generation && unchanged && unchanged->has_value() &&
              (**unchanged).value == (**record).value && (**unchanged).schema_version == found->schema_version + 1U,
              "schema failures preserve stored value and generation");
        const auto owner_after = app::ReadSandboxCheckpoint(database, f.Context(dynamic, owner));
        Require(owner_after && owner_after->has_value(), "bad guest record leaves owner readable");
        SameDynamic(**owner_after, f.initial);
    }
}
void TestDamagedCheckpointGuards() {
    Fixture f;
    const auto dynamic = f.Dynamic();
    auto other_level = f.Context(f.initial);
    other_level.level = omega::content::RetailLevelCodeAt(0U);
    Require(other_level.level != "MINSK" && !other_level.level.empty(), "second level is distinct and supported");
    std::string other_key = "viewer/checkpoints/guest/";
    for (const char c : other_level.level)
        other_key.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c);
    constexpr std::string_view original_key = "viewer/checkpoints/guest/minsk";
    for (const bool copied_scope : {false, true}) {
        TempDirectory temp;
        auto opened = persist::SaveDatabase::Open({temp.path(), {}});
        Require(opened.has_value(), "guard fixture database opens");
        Require(app::WriteSandboxCheckpoint(*opened, f.Context(dynamic)).has_value(), "guard fixture checkpoint writes");
        const auto original = opened->Read(original_key);
        Require(original && original->has_value(), "guard fixture raw checkpoint exists");
        auto damaged = **original;
        if (copied_scope) damaged.key = other_key;
        else {
            Require(!damaged.value.empty(), "stored checkpoint has checksum bytes");
            damaged.value.back() ^= std::byte{1};
        }
        // Preserve the actual schema and writer-produced bytes; this changes
        // only the checksum or outer key, with no invented format constants.
        const std::array mutation{persist::SaveMutation::Put(damaged.key, damaged.schema_version, damaged.value)};
        Require(opened->Commit(mutation).has_value(), "synthetic damaged record commits");
        const auto generation = opened->generation();
        const auto damaged_revision = opened->Read(damaged.key);
        Require(damaged_revision && damaged_revision->has_value(), "damaged raw record remains accessible");
        const auto context = copied_scope ? other_level : f.Context(f.initial);
        const auto expected = copied_scope ? app::SandboxCheckpointError::Incompatible :
                                            app::SandboxCheckpointError::InvalidRecord;
        const auto check_guard = [&] {
            Error(app::ReadSandboxCheckpoint(*opened, context), expected, "damaged or copied checkpoint cannot restore");
            Error(app::WriteSandboxCheckpoint(*opened, context), expected, "damaged or copied checkpoint cannot be overwritten");
            auto with_previous = context;
            with_previous.alternate_start = app::SandboxStartLayout{f.scene, f.initial.triggers[0]};
            with_previous.scene[0] ^= std::byte{1};
            Error(app::ReadSandboxCheckpoint(*opened, with_previous), expected,
                  "an exact alternate scene cannot restore a damaged or copied record");
            Error(app::WriteSandboxCheckpoint(*opened, with_previous), expected,
                  "alternate scene validation cannot replace damaged or copied records");
            const auto retained = opened->Read(damaged.key);
            Check(opened->generation() == generation && retained && retained->has_value() &&
                  (**retained).value == damaged.value && (**retained).schema_version == damaged.schema_version &&
                  (**retained).revision == (**damaged_revision).revision,
                  "guard refusal preserves raw bytes, schema, revision and generation");
            if (copied_scope) {
                const auto source = opened->Read(original_key);
                Check(source && source->has_value() && (**source).value == (**original).value &&
                      (**source).revision == (**original).revision, "copied record leaves original bytes and revision intact");
                const auto restored = app::ReadSandboxCheckpoint(*opened, f.Context(f.initial));
                Require(restored && restored->has_value(), "original checkpoint still restores after copied-key refusal");
                SameDynamic(**restored, dynamic);
            }
        };
        check_guard();
        opened = std::unexpected(persist::SaveDatabaseError{});
        opened = persist::SaveDatabase::Open({temp.path(), {}});
        Require(opened.has_value(), "damaged-record database reopens");
        check_guard();
    }
}

void TestCheckpointStorageLimits() {
    Fixture f;
    const auto dynamic = f.Dynamic();
    auto other_level = f.Context(dynamic);
    other_level.level = omega::content::RetailLevelCodeAt(0U);
    for (const bool logical_quota : {false, true}) {
        TempDirectory temp;
        auto opened = persist::SaveDatabase::Open({temp.path(), {}});
        Require(opened.has_value(), "quota fixture opens");
        Require(app::WriteSandboxCheckpoint(*opened, f.Context(dynamic)).has_value(), "quota fixture checkpoint writes");
        const auto original = opened->Read("viewer/checkpoints/guest/minsk");
        Require(original && original->has_value(), "quota fixture raw checkpoint exists");
        const auto generation = opened->generation();
        persist::SaveDatabaseLimits limits;
        if (logical_quota) {
            limits.max_value_bytes = (**original).value.size();
            limits.max_logical_value_bytes = (**original).value.size();
        } else limits.max_records = 1U;
        opened = std::unexpected(persist::SaveDatabaseError{});
        opened = persist::SaveDatabase::Open({temp.path(), limits});
        Require(opened.has_value(), "database reopens at exact occupied storage limit");
        Error(app::WriteSandboxCheckpoint(*opened, other_level), app::SandboxCheckpointError::Storage,
              "checkpoint addition refuses exhausted capacity or logical quota");
        const auto retained = opened->Read("viewer/checkpoints/guest/minsk");
        Check(opened->generation() == generation && opened->record_count() == 1U &&
              opened->logical_value_bytes() == (**original).value.size() && retained && retained->has_value() &&
              (**retained).value == (**original).value && (**retained).revision == (**original).revision,
              "storage refusal preserves generation, occupancy and original record");
        opened = std::unexpected(persist::SaveDatabaseError{});
        opened = persist::SaveDatabase::Open({temp.path(), limits});
        Require(opened.has_value(), "database reopens after storage refusal");
        Check(opened->generation() == generation && opened->record_count() == 1U,
              "storage refusal publishes no durable generation or additional record");
        const auto restored = app::ReadSandboxCheckpoint(*opened, f.Context(f.initial));
        Require(restored && restored->has_value(), "original checkpoint restores after refused write and reopen");
        SameDynamic(**restored, dynamic);
        const auto absent = app::ReadSandboxCheckpoint(*opened, other_level);
        Check(absent && !absent->has_value(), "refused second-level checkpoint remains absent");
    }
}
} // namespace

int main() {
    try {
        TestSceneIdentity();
        TestSceneIdentityAcrossHashBlocks();
        TestRoundtripAndRejectedPayloads();
        TestEncodeValidation();
        TestDatabaseCheckpointLifecycle();
        TestAutomaticStartCompatibility();
        TestDamagedCheckpointGuards();
        TestCheckpointStorageLimits();
    } catch (const std::exception& error) {
        ++failures; std::cerr << "FAILED test setup: " << error.what() << '\n';
    }
    if (failures != 0) { std::cerr << failures << " checkpoint test failures\n"; return 1; }
    std::cout << "sandbox checkpoint tests passed\n";
    return 0;
}
