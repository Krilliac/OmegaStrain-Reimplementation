#include "omega/asset/cooked_asset_container.h"
#include "omega/asset/project_scene_source.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace
{
using namespace omega::asset;

int g_failures = 0;

void Expect(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] Float3IR Sub(const Float3IR& a, const Float3IR& b) noexcept
{
    return Float3IR{a.x - b.x, a.y - b.y, a.z - b.z};
}

[[nodiscard]] Float3IR Cross(const Float3IR& a, const Float3IR& b) noexcept
{
    return Float3IR{
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

[[nodiscard]] float Dot(const Float3IR& a, const Float3IR& b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

void TestFullMultiRoomSceneRoundTripAndDeterminism()
{
    const std::string_view scene_text =
        "# SDK-6 Clean-Room Multi-Room Test Scene\n"
        "\n"
        "OOSCENE1\n"
        "\n"
        "# Floors and elevated platform\n"
        "floor room_a/floor -12.0 -10.0 12.0 10.0 0.0\n"
        "floor room_b/deck 12.0 -6.0 24.0 6.0 2.5 # inline comment\n"
        "\n"
        "# Walkable ramp connecting room_a to room_b\n"
        "ramp bridge/north_ramp 8.0 -2.0 12.0 2.0 0.0 2.5\n"
        "\n"
        "# Solid walls and cover crate\n"
        "box wall/west -12.5 -10.0 0.0 -12.0 10.0 4.0\n"
        "box cover/crate_01 -1.0 -1.0 0.0 1.0 1.0 1.5\n"
        "\n"
        "# Gameplay markers\n"
        "spawn 0.0 -6.0 0.0\n"
        "trigger obj/terminal_a 16.0 0.0 2.5 2.0\n"
        "trigger obj/extract -8.0 6.0 0.0 3.0\n"
        "waypoint -4.0 0.0 0.0\n"
        "waypoint 10.0 0.0 1.25\n"
        "waypoint 18.0 0.0 2.5\n"
        "\n"
        "# Deterministic synthesized audio cues\n"
        "tone cues/fire 48000 440.0 50\n"
        "tone cues/objective 22050 880.5 100\n";

    // Also build a CRLF equivalent to verify line-ending invariance.
    std::string scene_crlf;
    for (const char ch : scene_text)
    {
        if (ch == '\n')
            scene_crlf.push_back('\r');
        scene_crlf.push_back(ch);
    }

    const auto parsed_lf = ParseProjectSceneSource(scene_text);
    const auto parsed_crlf = ParseProjectSceneSource(scene_crlf);
    Expect(parsed_lf.has_value() && parsed_crlf.has_value(),
           "Valid multi-room OOSCENE1 parses cleanly in LF and CRLF");
    if (!parsed_lf.has_value() || !parsed_crlf.has_value())
        return;

    Expect(*parsed_lf == *parsed_crlf, "LF and CRLF parses produce identical ProjectSceneSource");
    Expect(parsed_lf->floors.size() == 2U, "Parsed 2 floors");
    Expect(parsed_lf->ramps.size() == 1U, "Parsed 1 ramp");
    Expect(parsed_lf->boxes.size() == 2U, "Parsed 2 boxes");
    Expect(parsed_lf->spawn.has_value() && *parsed_lf->spawn == Float3IR{0.0F, -6.0F, 0.0F},
           "Parsed spawn position");
    Expect(parsed_lf->triggers.size() == 2U, "Parsed 2 triggers");
    Expect(parsed_lf->waypoints.size() == 3U, "Parsed 3 waypoints");
    Expect(parsed_lf->tones.size() == 2U, "Parsed 2 tones");

    const auto pkg1 = CompileProjectSceneToCookedPackage(*parsed_lf);
    const auto pkg2 = CompileProjectSceneToCookedPackage(*parsed_crlf);
    Expect(pkg1.has_value() && pkg2.has_value(), "CompileProjectSceneToCookedPackage succeeds");
    if (!pkg1.has_value() || !pkg2.has_value())
        return;

    Expect(*pkg1 == *pkg2, "Compiled packages are identical");
    // 2 floors + 1 ramp + 2 boxes = 5 SpatialMesh chunks; 2 tones = 2 MonoPcm16 chunks; 1 SceneManifest chunk.
    Expect(pkg1->chunks.size() == 8U, "Compiled package has exact 8 chunks including scene/manifest");

    // Verify exact OOCOOK01 serialization bit-determinism and lossless round-trip.
    const auto bytes1 = SerializeCookedPackage(*pkg1);
    const auto bytes2 = SerializeCookedPackage(*pkg2);
    Expect(bytes1.has_value() && bytes2.has_value(), "SerializeCookedPackage succeeds");
    if (!bytes1.has_value() || !bytes2.has_value())
        return;

    Expect(*bytes1 == *bytes2, "OOCOOK01 serialized bytes are bit-identical");
    Expect(ComputeCookedSha256(*bytes1) == ComputeCookedSha256(*bytes2),
           "OOCOOK01 SHA-256 digests are bit-identical");

    const auto decoded = DeserializeCookedPackage(*bytes1);
    Expect(decoded.has_value(), "DeserializeCookedPackage validates compiled OOCOOK01 cleanly");
    if (!decoded.has_value())
        return;

    Expect(*decoded == *pkg1, "Deserialized OOCOOK01 matches compiled CookedAssetPackage exactly");

    // Verify geometry geometry/winding invariants and synthesized audio samples.
    bool saw_crate = false;
    bool saw_floor = false;
    bool saw_ramp = false;
    bool saw_fire_tone = false;
    for (const CookedAssetChunk& chunk : decoded->chunks)
    {
        if (chunk.key == "scene/mesh/cover/crate_01")
        {
            saw_crate = true;
            const auto* mesh = std::get_if<SpatialMeshIR>(&chunk.payload);
            Expect(mesh != nullptr, "crate_01 is SpatialMeshIR");
            if (mesh != nullptr)
            {
                Expect(mesh->vertices.size() == 8U && mesh->triangles.size() == 12U,
                       "box has 8 vertices and 12 triangles");
                const Float3IR center{0.0F, 0.0F, 0.75F};
                for (const SpatialTriangleIR& tri : mesh->triangles)
                {
                    const Float3IR& v0 = mesh->vertices[tri.vertex_indices[0U]];
                    const Float3IR& v1 = mesh->vertices[tri.vertex_indices[1U]];
                    const Float3IR& v2 = mesh->vertices[tri.vertex_indices[2U]];
                    const Float3IR normal = Cross(Sub(v1, v0), Sub(v2, v0));
                    const Float3IR tri_center{
                        (v0.x + v1.x + v2.x) / 3.0F,
                        (v0.y + v1.y + v2.y) / 3.0F,
                        (v0.z + v1.z + v2.z) / 3.0F,
                    };
                    Expect(Dot(normal, Sub(tri_center, center)) > 0.0F,
                           "Every box triangle points strictly outward");
                }
            }
        }
        else if (chunk.key == "scene/mesh/room_a/floor")
        {
            saw_floor = true;
            const auto* mesh = std::get_if<SpatialMeshIR>(&chunk.payload);
            Expect(mesh != nullptr && mesh->vertices.size() == 4U && mesh->triangles.size() == 2U,
                   "floor has 4 vertices and 2 triangles");
            if (mesh != nullptr)
            {
                for (const SpatialTriangleIR& tri : mesh->triangles)
                {
                    const Float3IR& v0 = mesh->vertices[tri.vertex_indices[0U]];
                    const Float3IR& v1 = mesh->vertices[tri.vertex_indices[1U]];
                    const Float3IR& v2 = mesh->vertices[tri.vertex_indices[2U]];
                    Expect(Cross(Sub(v1, v0), Sub(v2, v0)).z > 0.0F,
                           "Floor triangle normal points +Z upward");
                }
            }
        }
        else if (chunk.key == "scene/mesh/bridge/north_ramp")
        {
            saw_ramp = true;
            const auto* mesh = std::get_if<SpatialMeshIR>(&chunk.payload);
            Expect(mesh != nullptr && mesh->vertices.size() == 4U && mesh->triangles.size() == 2U,
                   "ramp has 4 vertices and 2 triangles");
            if (mesh != nullptr)
            {
                for (const SpatialTriangleIR& tri : mesh->triangles)
                {
                    const Float3IR& v0 = mesh->vertices[tri.vertex_indices[0U]];
                    const Float3IR& v1 = mesh->vertices[tri.vertex_indices[1U]];
                    const Float3IR& v2 = mesh->vertices[tri.vertex_indices[2U]];
                    Expect(Cross(Sub(v1, v0), Sub(v2, v0)).z > 0.0F,
                           "Ramp triangle normal has positive +Z upward component");
                }
            }
        }
        else if (chunk.key == "scene/audio/cues/fire")
        {
            saw_fire_tone = true;
            const auto* pcm = std::get_if<MonoPcm16IR>(&chunk.payload);
            Expect(pcm != nullptr, "cues/fire is MonoPcm16IR");
            if (pcm != nullptr)
            {
                Expect(pcm->sample_rate_hz == 48000U, "cues/fire sample rate is 48000 Hz");
                Expect(pcm->samples.size() == 2400U, "cues/fire 50ms @ 48kHz has 2400 samples");
                bool has_nonzero = false;
                for (const std::int16_t s : pcm->samples)
                {
                    if (s != 0)
                    {
                        has_nonzero = true;
                        break;
                    }
                }
                Expect(has_nonzero, "Synthesized tone contains non-zero sine samples");
            }
        }
    }
    Expect(saw_crate && saw_floor && saw_ramp && saw_fire_tone,
           "Observed crate, floor, ramp, and tone chunks in decoded OOCOOK01");
}

void TestParseErrorConditionsAndExactLineNumbers()
{
    // 1. Missing or wrong header
    {
        const auto res = ParseProjectSceneSource("# only comments\n\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::MissingOrInvalidHeader &&
                   res.error().line_number == 1U,
               "Empty/comment-only source fails with MissingOrInvalidHeader at line 1");
    }
    {
        const auto res = ParseProjectSceneSource("\n# comment\nOOSCENE2\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::MissingOrInvalidHeader &&
                   res.error().line_number == 3U,
               "Wrong header version fails at exact line 3");
    }

    // 2. Non-ASCII byte (even inside a comment!) and DEL 0x7F and bare CR / NUL
    {
        std::string src = "OOSCENE1\n# comment\nfloor ok 0 0 1 1 0\n# bad \xC3\xA9\n";
        const auto res = ParseProjectSceneSource(src);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidCharacter &&
                   res.error().line_number == 4U,
               "Non-ASCII UTF-8 byte fails at exact line 4");
    }
    {
        std::string src = "OOSCENE1\nfloor a 0 0 1 1 0\nbox b 0 0 0 1 1 1";
        src.push_back('\x7F');
        const auto res = ParseProjectSceneSource(src);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidCharacter &&
                   res.error().line_number == 3U,
               "DEL 0x7F byte fails with InvalidCharacter at exact line 3");
    }
    {
        std::string src = "OOSCENE1\nfloor a 0 0 1 1 0\r";
        const auto res = ParseProjectSceneSource(src);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidCharacter &&
                   res.error().line_number == 2U,
               "Lone CR without LF fails with InvalidCharacter at exact line 2");
    }

    // 3. Unknown directive & wrong argument count
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\n\nsphere bad 0 0 0 1\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::UnknownDirective &&
                   res.error().line_number == 3U,
               "Unknown directive fails at exact line 3");
        Expect(res.error().message.find("sphere") == std::string_view::npos,
               "Error message is identity-free (does not echo unknown token)");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nbox short 0 0 0 1 1\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidArgumentCount &&
                   res.error().line_number == 2U,
               "Wrong arg count fails at exact line 2");
    }

    // 4. NaN / Inf / float overflow / malformed number
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nspawn 0.0 nan 0.0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::NonFiniteValue &&
                   res.error().line_number == 2U,
               "NaN coordinate fails with NonFiniteValue at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\n\n\nwaypoint 0.0 inf 0.0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::NonFiniteValue &&
                   res.error().line_number == 4U,
               "Inf coordinate fails with NonFiniteValue at line 4");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nspawn 1e500 0 0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidNumber &&
                   res.error().line_number == 2U,
               "Overflowing float fails with InvalidNumber at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nspawn 2000000.0 0 0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidBounds &&
                   res.error().line_number == 2U,
               "Coordinate exceeding 1e6 magnitude bound fails with InvalidBounds at line 2");
    }

    // 5. Inverted and zero-thickness bounds
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nbox inverted 2 0 0 1 2 2\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidBounds &&
                   res.error().line_number == 2U,
               "Inverted box bounds (min_x > max_x) fail at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nbox flat 0 0 1 1 1 1\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidBounds &&
                   res.error().line_number == 2U,
               "Zero-thickness box bounds (min_z == max_z) fail at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nfloor bad 5 0 5 2 0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidBounds &&
                   res.error().line_number == 2U,
               "Degenerate floor bounds fail at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\ntrigger bad 0 0 0 0.0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidBounds &&
                   res.error().line_number == 2U,
               "Non-positive trigger radius fails at line 2");
    }

    // 6. Invalid names & duplicate names (including cross-geometry collisions!) & duplicate spawn
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nbox ../escape 0 0 0 1 1 1\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidName &&
                   res.error().line_number == 2U,
               "Traversal segment name rejected with InvalidName at line 2");
    }
    {
        const auto res = ParseProjectSceneSource(
            "OOSCENE1\nfloor dup 0 0 2 2 0\nbox dup 0 0 0 1 1 1\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::DuplicateName &&
                   res.error().line_number == 3U,
               "Duplicate name across floor and box rejected at exact line 3");
    }
    {
        const auto res = ParseProjectSceneSource(
            "OOSCENE1\ntone ping 48000 440 50\ntone ping 48000 880 50\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::DuplicateName &&
                   res.error().line_number == 3U,
               "Duplicate tone name rejected at exact line 3");
    }
    {
        const auto res = ParseProjectSceneSource(
            "OOSCENE1\nspawn 0 0 0\nspawn 1 1 1\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::DuplicateSpawn &&
                   res.error().line_number == 3U,
               "Duplicate spawn rejected at exact line 3");
    }

    // 7. Tone parameter validation (sample rate, Nyquist, duration, sample budget)
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\ntone bad_rate 1000 440 50\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidNumber &&
                   res.error().line_number == 2U,
               "Out-of-range tone sample rate fails at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\ntone alias 8000 4001.0 50\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidBounds &&
                   res.error().line_number == 2U,
               "Tone frequency above Nyquist fails at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\ntone zero_ms 48000 440 0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidNumber &&
                   res.error().line_number == 2U,
               "Zero-duration tone fails at line 2");
    }
    {
        ProjectSceneLimits tight{};
        tight.maximum_tone_samples = 100U;
        const auto res = ParseProjectSceneSource("OOSCENE1\ntone big 48000 440 100\n", tight);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::BudgetExceeded &&
                   res.error().line_number == 2U,
               "Tone exceeding maximum_tone_samples fails with BudgetExceeded at line 2");
    }
}

void TestLimitsAndCompilerHardening()
{
    // Invalid / widened parse limits
    {
        ProjectSceneLimits bad{};
        bad.maximum_source_bytes = kProjectSceneHardLimits.maximum_source_bytes + 1U;
        const auto res = ParseProjectSceneSource("OOSCENE1\n", bad);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidLimits,
               "Parse rejects widened maximum_source_bytes");
    }
    {
        ProjectSceneLimits bad{};
        bad.maximum_entities = 0U;
        const auto res = ParseProjectSceneSource("OOSCENE1\n", bad);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidLimits,
               "Parse rejects zero maximum_entities");
    }

    // Oversized source / line budget / entity budget
    {
        ProjectSceneLimits tight{};
        tight.maximum_source_bytes = 8U;
        const auto res = ParseProjectSceneSource("OOSCENE1\nspawn 0 0 0\n", tight);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::SourceTooLarge,
               "Source exceeding maximum_source_bytes fails with SourceTooLarge");
    }
    {
        ProjectSceneLimits tight{};
        tight.maximum_lines = 2U;
        const auto res = ParseProjectSceneSource("OOSCENE1\nspawn 0 0 0\nwaypoint 1 1 1\n", tight);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::BudgetExceeded &&
                   res.error().line_number == 3U,
               "Source exceeding maximum_lines fails at exact line 3");
    }
    {
        ProjectSceneLimits tight{};
        tight.maximum_entities = 1U;
        const auto res = ParseProjectSceneSource("OOSCENE1\nspawn 0 0 0\nwaypoint 1 1 1\n", tight);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::BudgetExceeded &&
                   res.error().line_number == 3U,
               "Source exceeding maximum_entities fails at exact line 3");
    }

    // Compiler validation against programmatic (non-parsed) bad ProjectSceneSource & bad limits
    {
        ProjectSceneSource empty{};
        CookedContainerLimits bad{};
        bad.maximum_package_bytes = kCookedContainerHeaderBytes - 1U;
        bad.maximum_payload_bytes = kCookedContainerHeaderBytes - 1U;
        const auto res = CompileProjectSceneToCookedPackage(empty, bad);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidLimits,
               "Compiler rejects invalid CookedContainerLimits");
    }
    {
        ProjectSceneSource bad_scene{};
        bad_scene.boxes.push_back(ProjectSceneBox{
            .name = "bad_box",
            .minimum = Float3IR{0.0F, 0.0F, std::numeric_limits<float>::quiet_NaN()},
            .maximum = Float3IR{1.0F, 1.0F, 1.0F},
        });
        const auto res = CompileProjectSceneToCookedPackage(bad_scene);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::NonFiniteValue,
               "Compiler rejects programmatic NaN box");
    }
    {
        ProjectSceneSource bad_scene{};
        bad_scene.floors.push_back(ProjectSceneFloor{
            .name = "a", .min_x = 0.0F, .min_y = 0.0F, .max_x = 1.0F, .max_y = 1.0F, .z = 0.0F});
        bad_scene.ramps.push_back(ProjectSceneRamp{
            .name = "a", .min_x = 0.0F, .min_y = 0.0F, .max_x = 1.0F, .max_y = 1.0F, .z0 = 0.0F, .z1 = 1.0F});
        const auto res = CompileProjectSceneToCookedPackage(bad_scene);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::DuplicateName,
               "Compiler rejects programmatic duplicate geometry name");
    }
    {
        ProjectSceneSource scene{};
        scene.tones.push_back(ProjectSceneTone{
            .name = "long_cue",
            .sample_rate_hz = 48000U,
            .frequency_hz = 440.0F,
            .duration_ms = 500U,
        });
        CookedContainerLimits tight{};
        tight.maximum_package_bytes = 1024U;
        tight.maximum_payload_bytes = 1024U;
        const auto res = CompileProjectSceneToCookedPackage(scene, tight);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::BudgetExceeded,
               "Compiler enforces container_limits.maximum_payload_bytes on synthesized tones");
    }
}

void TestTacticalCoverObjectivesAndPatrolsRoundTrip()
{
    const std::string_view scene_text =
        "OOSCENE1\n"
        "floor atrium -10 -10 10 10 0\n"
        "cover wall_low -4 -2 0 -1 -1.5 1.1 low\n"
        "cover pillar_hi 2 1 0 4 3 3.0 high\n"
        "spawn 0 -8 0.1\n"
        "objective phase1_entry reach 1 1 -\n"
        "objective phase1_console interact 1 1 phase1_entry 60.5\n"
        "objective bonus_intel interact 0 2 phase1_console -0.0\n"
        "objective phase2_clear neutralize 1 2 phase1_console\n"
        "objective phase3_hold survive 1 3 phase2_clear 15.0\n"
        "patrol guard_alpha 2.5 -5,-4,0.1 5,-4,0.1 5,4,-0.0\n"
        "patrol guard_beta 1.75 0,6,0.1\n"
        "tone cue_ping 22050 660 120\n";

    std::string scene_crlf;
    for (const char ch : scene_text)
    {
        if (ch == '\n')
            scene_crlf.push_back('\r');
        scene_crlf.push_back(ch);
    }

    const auto parsed_lf = ParseProjectSceneSource(scene_text);
    const auto parsed_crlf = ParseProjectSceneSource(scene_crlf);
    Expect(parsed_lf.has_value() && parsed_crlf.has_value(),
           "Tactical OOSCENE1 with cover/objective/patrol parses cleanly in LF and CRLF");
    if (!parsed_lf.has_value() || !parsed_crlf.has_value())
        return;

    Expect(*parsed_lf == *parsed_crlf, "Tactical LF and CRLF parses are identical");
    Expect(parsed_lf->covers.size() == 2U, "Parsed 2 cover specs");
    if (parsed_lf->covers.size() == 2U)
    {
        Expect(parsed_lf->covers[0U].id == "wall_low" &&
                   parsed_lf->covers[0U].height == SceneCoverHeight::Low,
               "First cover is low height with exact id");
        Expect(parsed_lf->covers[1U].id == "pillar_hi" &&
                   parsed_lf->covers[1U].height == SceneCoverHeight::High,
               "Second cover is high height with exact id");
    }

    Expect(parsed_lf->objectives.size() == 5U, "Parsed 5 objective specs");
    if (parsed_lf->objectives.size() == 5U)
    {
        Expect(parsed_lf->objectives[0U].id == "phase1_entry" &&
                   parsed_lf->objectives[0U].kind == SceneObjectiveKind::Reach &&
                   parsed_lf->objectives[0U].required && parsed_lf->objectives[0U].phase == 1U &&
                   parsed_lf->objectives[0U].prerequisite_id.empty() &&
                   parsed_lf->objectives[0U].time_limit_seconds == 0.0F,
               "Root reach objective parsed accurately");
        Expect(parsed_lf->objectives[1U].kind == SceneObjectiveKind::Interact &&
                   parsed_lf->objectives[1U].prerequisite_id == "phase1_entry" &&
                   parsed_lf->objectives[1U].time_limit_seconds == 60.5F,
               "Timed interact objective parsed accurately");
        Expect(!parsed_lf->objectives[2U].required &&
                   parsed_lf->objectives[2U].phase == 2U &&
                   !std::signbit(parsed_lf->objectives[2U].time_limit_seconds),
               "Optional objective parsed accurately and canonicalizes -0.0");
        Expect(parsed_lf->objectives[3U].kind == SceneObjectiveKind::Neutralize &&
                   parsed_lf->objectives[3U].required,
               "Neutralize objective parsed accurately");
        Expect(parsed_lf->objectives[4U].kind == SceneObjectiveKind::Survive &&
                   parsed_lf->objectives[4U].phase == 3U &&
                   parsed_lf->objectives[4U].prerequisite_id == "phase2_clear" &&
                   parsed_lf->objectives[4U].time_limit_seconds == 15.0F,
               "Survive objective parsed accurately");
    }

    Expect(parsed_lf->patrols.size() == 2U, "Parsed 2 patrol specs");
    if (parsed_lf->patrols.size() == 2U)
    {
        Expect(parsed_lf->patrols[0U].npc_id == "guard_alpha" &&
                   parsed_lf->patrols[0U].speed == 2.5F &&
                   parsed_lf->patrols[0U].waypoints.size() == 3U &&
                   !std::signbit(parsed_lf->patrols[0U].waypoints[2U].z),
               "Multi-waypoint patrol parsed with canonical zero");
        Expect(parsed_lf->patrols[1U].npc_id == "guard_beta" &&
                   parsed_lf->patrols[1U].speed == 1.75F &&
                   parsed_lf->patrols[1U].waypoints.size() == 1U,
               "Single-waypoint patrol parsed accurately");
    }

    const auto pkg = CompileProjectSceneToCookedPackage(*parsed_lf);
    Expect(pkg.has_value(), "Tactical scene compiles cleanly to OOCOOK01 package");
    if (!pkg.has_value())
        return;

    // 1 floor + 2 covers = 3 SpatialMeshIR chunks; 1 tone = 1 MonoPcm16IR chunk; 1 SceneManifest chunk.
    Expect(pkg->chunks.size() == 5U,
           "Compiled package contains floor, 2 cover meshes, 1 tone, and 1 scene/manifest");

    const auto bytes = SerializeCookedPackage(*pkg);
    Expect(bytes.has_value(), "Tactical cooked package serializes cleanly");
    if (!bytes.has_value())
        return;
    const auto decoded = DeserializeCookedPackage(*bytes);
    Expect(decoded.has_value() && *decoded == *pkg,
           "Tactical cooked package round-trips identically through OOCOOK01");

    bool saw_low_cover = false;
    bool saw_high_cover = false;
    bool saw_manifest = false;
    for (const CookedAssetChunk& chunk : decoded->chunks)
    {
        if (chunk.key == "scene/manifest")
        {
            const auto* manifest = std::get_if<CookedSceneManifestIR>(&chunk.payload);
            Expect(manifest != nullptr, "scene/manifest chunk holds CookedSceneManifestIR");
            if (manifest != nullptr)
            {
                Expect(manifest->has_spawn && manifest->covers.size() == 2U &&
                           manifest->objectives.size() == 5U && manifest->patrols.size() == 2U &&
                           manifest->triggers.empty(),
                       "Cooked scene/manifest preserves spawn, covers, objectives, and patrols");
            }
            saw_manifest = true;
        }
        else if (chunk.key == "scene/mesh/wall_low" || chunk.key == "scene/mesh/pillar_hi")
        {
            const auto* mesh = std::get_if<SpatialMeshIR>(&chunk.payload);
            Expect(mesh != nullptr && mesh->vertices.size() == 8U && mesh->triangles.size() == 12U,
                   "Cover chunk compiles into 8-vertex, 12-triangle outward SpatialMeshIR");
            if (mesh != nullptr)
            {
                const Float3IR center =
                    chunk.key == "scene/mesh/wall_low"
                        ? Float3IR{-2.5F, -1.75F, 0.55F}
                        : Float3IR{3.0F, 2.0F, 1.5F};
                for (const SpatialTriangleIR& tri : mesh->triangles)
                {
                    const Float3IR& v0 = mesh->vertices[tri.vertex_indices[0U]];
                    const Float3IR& v1 = mesh->vertices[tri.vertex_indices[1U]];
                    const Float3IR& v2 = mesh->vertices[tri.vertex_indices[2U]];
                    const Float3IR normal = Cross(Sub(v1, v0), Sub(v2, v0));
                    const Float3IR tri_center{
                        (v0.x + v1.x + v2.x) / 3.0F,
                        (v0.y + v1.y + v2.y) / 3.0F,
                        (v0.z + v1.z + v2.z) / 3.0F,
                    };
                    Expect(Dot(normal, Sub(tri_center, center)) > 0.0F,
                           "Cover mesh triangle faces strictly outward");
                }
            }
            if (chunk.key == "scene/mesh/wall_low")
                saw_low_cover = true;
            else
                saw_high_cover = true;
        }
    }
    Expect(saw_low_cover && saw_high_cover && saw_manifest,
           "Both low/high cover meshes and scene/manifest emitted to OOCOOK01");

    // Geometry-only scene (no gameplay metadata) omits scene/manifest cleanly.
    const auto geom_only_parsed = ParseProjectSceneSource("OOSCENE1\nfloor f 0 0 4 4 0\n");
    Expect(geom_only_parsed.has_value(), "Geometry-only scene parses");
    if (geom_only_parsed.has_value())
    {
        const auto geom_pkg = CompileProjectSceneToCookedPackage(*geom_only_parsed);
        Expect(geom_pkg.has_value() && geom_pkg->chunks.size() == 1U,
               "Geometry-only scene emits only spatial mesh without scene/manifest");
    }
}

void TestTacticalDirectiveErrorsAndCompilerHardening()
{
    // 1. Cover errors
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\ncover c1 0 0 0 1 1 1\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidArgumentCount &&
                   res.error().line_number == 2U,
               "Cover missing height fails with InvalidArgumentCount at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\ncover c1 0 0 0 1 1 1 medium\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidDirectiveValue &&
                   res.error().line_number == 2U,
               "Cover with unknown height fails with InvalidDirectiveValue at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\ncover c1 2 0 0 1 1 1 low\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidBounds &&
                   res.error().line_number == 2U,
               "Inverted cover bounds fail with InvalidBounds at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\ncover c1 0 nan 0 1 1 1 high\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::NonFiniteValue &&
                   res.error().line_number == 2U,
               "NaN cover coordinate fails with NonFiniteValue at line 2");
    }
    {
        const auto res = ParseProjectSceneSource(
            "OOSCENE1\nbox shared 0 0 0 1 1 1\ncover shared 2 0 0 3 1 1 low\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::DuplicateName &&
                   res.error().line_number == 3U,
               "Cover colliding with box mesh name fails with DuplicateName at line 3");
    }

    // 2. Objective errors
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nobjective o1 reach 1 1\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidArgumentCount &&
                   res.error().line_number == 2U,
               "Objective missing prereq fails with InvalidArgumentCount at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nobjective o1 escort 1 1 -\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidDirectiveValue &&
                   res.error().line_number == 2U,
               "Objective unknown kind fails with InvalidDirectiveValue at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nobjective o1 reach 2 1 -\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidDirectiveValue &&
                   res.error().line_number == 2U,
               "Objective invalid required flag fails with InvalidDirectiveValue at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nobjective o1 reach 1 0 -\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidBounds &&
                   res.error().line_number == 2U,
               "Objective phase 0 fails with InvalidBounds at line 2");
    }
    {
        const auto res = ParseProjectSceneSource(
            "OOSCENE1\nobjective o1 reach 1 1 -\nobjective o1 interact 1 2 o1\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::DuplicateName &&
                   res.error().line_number == 3U,
               "Duplicate objective id fails with DuplicateName at line 3");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nobjective o1 reach 1 1 missing_id\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidReference &&
                   res.error().line_number == 2U,
               "Unknown objective prereq fails with InvalidReference at line 2");
    }
    {
        const auto res = ParseProjectSceneSource(
            "OOSCENE1\nobjective o2 interact 1 2 o1\nobjective o1 reach 1 1 -\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidReference &&
                   res.error().line_number == 2U,
               "Forward-missing objective prereq fails with InvalidReference at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nobjective o1 reach 1 1 o1\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidReference &&
                   res.error().line_number == 2U,
               "Self-dependent objective fails with InvalidReference at line 2");
    }
    {
        const auto res = ParseProjectSceneSource(
            "OOSCENE1\nobjective opt1 interact 0 1 -\nobjective req2 reach 1 2 opt1\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidReference &&
                   res.error().line_number == 3U,
               "Required objective depending on optional prerequisite rejected at line 3");
    }
    {
        const auto res = ParseProjectSceneSource(
            "OOSCENE1\nobjective p2 reach 1 2 -\nobjective p1 interact 1 1 p2\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidReference &&
                   res.error().line_number == 3U,
               "Phase-inverted objective prerequisite rejected at line 3");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nobjective o1 reach 1 1 - nan\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::NonFiniteValue &&
                   res.error().line_number == 2U,
               "Non-finite objective time limit fails with NonFiniteValue at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nobjective o1 reach 1 1 - -10.0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidBounds &&
                   res.error().line_number == 2U,
               "Negative objective time limit fails with InvalidBounds at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\nobjective o1 survive 1 1 -\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidBounds &&
                   res.error().line_number == 2U,
               "Survive objective without positive time limit fails with InvalidBounds at line 2");
    }
    {
        std::string many_objs = "OOSCENE1\n";
        for (std::uint32_t i = 0U; i <= kProjectSceneMaxObjectives; ++i)
        {
            many_objs += "objective obj_";
            many_objs += std::to_string(i);
            many_objs += " reach 1 1 -\n";
        }
        const auto res = ParseProjectSceneSource(many_objs);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::BudgetExceeded &&
                   res.error().line_number == kProjectSceneMaxObjectives + 2U,
               "33rd objective fails with BudgetExceeded at exact line");
    }

    // 3. Patrol errors
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\npatrol g1 2.0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidArgumentCount &&
                   res.error().line_number == 2U,
               "Patrol with zero waypoints fails with InvalidArgumentCount at line 2");
    }
    {
        const auto res = ParseProjectSceneSource(
            "OOSCENE1\npatrol g1 2.0 0,0,0\npatrol g1 3.0 1,1,0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::DuplicateName &&
                   res.error().line_number == 3U,
               "Duplicate patrol npc_id fails with DuplicateName at line 3");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\npatrol g1 0.0 0,0,0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidBounds &&
                   res.error().line_number == 2U,
               "Zero patrol speed fails with InvalidBounds at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\npatrol g1 nan 0,0,0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::NonFiniteValue &&
                   res.error().line_number == 2U,
               "NaN patrol speed fails with NonFiniteValue at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\npatrol g1 101.0 0,0,0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidBounds &&
                   res.error().line_number == 2U,
               "Patrol speed above ceiling fails with InvalidBounds at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\npatrol g1 2.0 1,2\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidNumber &&
                   res.error().line_number == 2U,
               "Malformed 2-element patrol waypoint fails with InvalidNumber at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\npatrol g1 2.0 1,2,3,4\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidNumber &&
                   res.error().line_number == 2U,
               "4-element patrol waypoint fails with InvalidNumber at line 2");
    }
    {
        const auto res = ParseProjectSceneSource("OOSCENE1\npatrol g1 2.0 0,inf,0\n");
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::NonFiniteValue &&
                   res.error().line_number == 2U,
               "Non-finite patrol waypoint fails with NonFiniteValue at line 2");
    }
    {
        std::string long_patrol = "OOSCENE1\npatrol g1 2.0";
        for (std::uint32_t i = 0U; i <= kProjectSceneMaxPatrolWaypoints; ++i)
        {
            long_patrol += " ";
            long_patrol += std::to_string(i);
            long_patrol += ",0,0";
        }
        long_patrol += "\n";
        const auto res = ParseProjectSceneSource(long_patrol);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::BudgetExceeded &&
                   res.error().line_number == 2U,
               "Patrol exceeding 32 waypoints fails with BudgetExceeded at line 2");
    }

    // 4. Programmatic compiler hardening (cycles, enum bounds, empty patrol)
    {
        ProjectSceneSource cyclic{};
        cyclic.objectives.push_back(SceneObjectiveSpec{
            .id = "a", .kind = SceneObjectiveKind::Reach, .required = true, .phase = 1U,
            .prerequisite_id = "b", .time_limit_seconds = 0.0F});
        cyclic.objectives.push_back(SceneObjectiveSpec{
            .id = "b", .kind = SceneObjectiveKind::Interact, .required = true, .phase = 1U,
            .prerequisite_id = "a", .time_limit_seconds = 0.0F});
        const auto res = CompileProjectSceneToCookedPackage(cyclic);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidReference,
               "Compiler rejects programmatic objective prerequisite cycle");
    }
    {
        ProjectSceneSource bad_cover{};
        bad_cover.covers.push_back(SceneCoverSpec{
            .id = "c_bad",
            .minimum = Float3IR{0.0F, 0.0F, 0.0F},
            .maximum = Float3IR{1.0F, 1.0F, 1.0F},
            .height = static_cast<SceneCoverHeight>(99U),
        });
        const auto res = CompileProjectSceneToCookedPackage(bad_cover);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidDirectiveValue,
               "Compiler rejects out-of-range SceneCoverHeight enum");
    }
    {
        ProjectSceneSource bad_obj{};
        bad_obj.objectives.push_back(SceneObjectiveSpec{
            .id = "o_bad",
            .kind = static_cast<SceneObjectiveKind>(99U),
            .required = true,
            .phase = 1U,
        });
        const auto res = CompileProjectSceneToCookedPackage(bad_obj);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidDirectiveValue,
               "Compiler rejects out-of-range SceneObjectiveKind enum");
    }
    {
        ProjectSceneSource empty_patrol{};
        empty_patrol.patrols.push_back(ScenePatrolSpec{
            .npc_id = "guard_empty",
            .speed = 2.0F,
            .waypoints = {},
        });
        const auto res = CompileProjectSceneToCookedPackage(empty_patrol);
        Expect(!res.has_value() && res.error().code == ProjectSceneErrorCode::InvalidArgumentCount,
               "Compiler rejects programmatic patrol with zero waypoints");
    }
    Expect(ProjectSceneErrorCodeName(ProjectSceneErrorCode::InvalidDirectiveValue) ==
               "invalid_directive_value" &&
               ProjectSceneErrorCodeName(ProjectSceneErrorCode::InvalidReference) ==
                   "invalid_reference",
           "New ProjectSceneErrorCodeName tokens are stable");
}
} // namespace

int main()
{
    TestFullMultiRoomSceneRoundTripAndDeterminism();
    TestParseErrorConditionsAndExactLineNumbers();
    TestLimitsAndCompilerHardening();
    TestTacticalCoverObjectivesAndPatrolsRoundTrip();
    TestTacticalDirectiveErrorsAndCompilerHardening();

    if (g_failures != 0)
    {
        std::cerr << "project_scene_source_tests FAILED with " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "project_scene_source_tests PASSED\n";
    return 0;
}
