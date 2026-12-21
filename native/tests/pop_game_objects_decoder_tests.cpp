#include "omega/retail/pop_game_objects_decoder.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

void CheckLimitExceeded(const omega::asset::DecodeResult<omega::retail::PopGameObjectsIR>& result,
                        const std::string_view message)
{
    Check(!result && result.error().code == omega::asset::DecodeErrorCode::LimitExceeded, message);
}

void AppendU32(std::vector<std::byte>& bytes, const std::uint32_t value)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
        bytes.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}

void AppendF32(std::vector<std::byte>& bytes, const float value)
{
    std::uint32_t bits = 0U;
    std::memcpy(&bits, &value, 4U);
    AppendU32(bytes, bits);
}

void AppendTag(std::vector<std::byte>& bytes, const std::string_view tag)
{
    for (const char character : tag)
        bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(character)));
}

void AppendCStr(std::vector<std::byte>& bytes, const std::string_view value)
{
    AppendTag(bytes, value);
    bytes.push_back(std::byte{0});
}

// Appends one NPC record at the current end of `body`: record tag + id + model name +
// three parameter words + position + a short orientation tail. `record_start` aligns
// from the beginning of the record so the decoder resolves the position offset cleanly.
void AppendNpcRecord(std::vector<std::byte>& body, const std::uint32_t record_tag,
    const std::uint32_t id, const std::string_view model, const float x, const float y,
    const float z)
{
    const std::size_t record_start = body.size();
    AppendU32(body, record_tag); // section record tag
    AppendU32(body, id);
    AppendCStr(body, model);
    while (((body.size() - record_start) % 4U) != 0U) // align4 from record start
        body.push_back(std::byte{0});
    AppendU32(body, 0xFFFFFF00U); // flags
    AppendU32(body, 200U);        // param
    AppendU32(body, 100U);        // param
    AppendF32(body, x);
    AppendF32(body, y);
    AppendF32(body, z);
    for (int i = 0; i < 4; ++i) // orientation tail
        AppendF32(body, i == 3 ? 1.0F : 0.0F);
}

void AppendNpcRecord(std::vector<std::byte>& body, const std::uint32_t id,
    const std::string_view model, const float x, const float y, const float z)
{
    AppendNpcRecord(body, 12U, id, model, x, y, z);
}

// Appends one full-length NPC record carrying a 36-byte (9-float) 3x3 basis matrix
// immediately after pos[3], followed by three trailing u32 words.
void AppendNpcRecordWithBasis(std::vector<std::byte>& body, const std::uint32_t record_tag,
    const std::uint32_t id, const std::string_view model, const float x, const float y,
    const float z, const std::array<float, 9U>& basis_3x3)
{
    const std::size_t record_start = body.size();
    AppendU32(body, record_tag);
    AppendU32(body, id);
    AppendCStr(body, model);
    while (((body.size() - record_start) % 4U) != 0U)
        body.push_back(std::byte{0});
    AppendU32(body, 0xFFFFFF00U); // flags
    AppendU32(body, 200U);        // param
    AppendU32(body, 100U);        // param
    AppendF32(body, x);
    AppendF32(body, y);
    AppendF32(body, z);
    for (const float v : basis_3x3)
        AppendF32(body, v);
    AppendU32(body, 0xFFFFFFFFU);
    AppendU32(body, 0xFFFFFFFFU);
    AppendU32(body, 0xFFFFFFFFU);
}

[[nodiscard]] std::vector<std::byte> BuildSyntheticPop(
    const std::vector<std::byte>& npc_body, const std::uint32_t npc_count,
    const std::uint32_t nod_count, const std::uint32_t box_count)
{
    std::vector<std::byte> pop;
    AppendU32(pop, 70U);            // header word
    AppendTag(pop, "TER:");
    AppendU32(pop, 0U);
    AppendTag(pop, "NPC:");
    AppendU32(pop, npc_count);
    pop.insert(pop.end(), npc_body.begin(), npc_body.end());
    AppendTag(pop, "WPN:");
    AppendU32(pop, 0U);
    AppendTag(pop, "NOD:");
    AppendU32(pop, nod_count);
    AppendTag(pop, "BOX:");
    AppendU32(pop, box_count);
    return pop;
}

// Appends one NOD nav-node record: record tag + id + two fields + position(3 f32) +
// a 6-word transform + link_count + (neighbor,weight) pairs -- the fixed layout
// the decoder walks (link_count lands at record+52).
void AppendNodRecord(std::vector<std::byte>& body, const std::uint32_t record_tag,
    const std::uint32_t id, const float x, const float y, const float z,
    const std::vector<std::pair<std::uint32_t, std::uint32_t>>& links)
{
    AppendU32(body, record_tag); // section record tag
    AppendU32(body, id);
    AppendU32(body, 0U); // field_a
    AppendU32(body, 0U); // field_b
    AppendF32(body, x);  // position at record+16
    AppendF32(body, y);
    AppendF32(body, z);
    for (int i = 0; i < 6; ++i) // 6-word transform -> link_count at record+52
        AppendF32(body, 0.0F);
    AppendU32(body, static_cast<std::uint32_t>(links.size()));
    for (const auto& link : links)
    {
        AppendU32(body, link.first);  // neighbor index
        AppendU32(body, link.second); // weight
    }
}

void AppendNodRecord(std::vector<std::byte>& body, const std::uint32_t id,
    const float x, const float y, const float z,
    const std::vector<std::pair<std::uint32_t, std::uint32_t>>& links)
{
    AppendNodRecord(body, 12U, id, x, y, z, links);
}

// A POP whose NOD: section carries `nod_body` and is terminated by GEN: (the
// section the decoder walks the NOD body up to).
[[nodiscard]] std::vector<std::byte> BuildSyntheticPopWithNav(
    const std::vector<std::byte>& nod_body, const std::uint32_t nod_count)
{
    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendTag(pop, "TER:");
    AppendU32(pop, 0U);
    AppendTag(pop, "NPC:");
    AppendU32(pop, 0U);
    AppendTag(pop, "WPN:");
    AppendU32(pop, 0U);
    AppendTag(pop, "NOD:");
    AppendU32(pop, nod_count);
    pop.insert(pop.end(), nod_body.begin(), nod_body.end());
    AppendTag(pop, "GEN:");
    AppendU32(pop, 0U);
    AppendTag(pop, "BOX:");
    AppendU32(pop, 0U);
    return pop;
}

[[nodiscard]] std::vector<std::byte> BuildSyntheticPopWithObjects(
    const std::vector<std::byte>& npc_body, const std::uint32_t npc_count,
    const std::vector<std::byte>& nod_body, const std::uint32_t nod_count,
    const std::uint32_t box_count)
{
    std::vector<std::byte> pop;
    AppendU32(pop, 70U);
    AppendTag(pop, "TER:");
    AppendU32(pop, 0U);
    AppendTag(pop, "NPC:");
    AppendU32(pop, npc_count);
    pop.insert(pop.end(), npc_body.begin(), npc_body.end());
    AppendTag(pop, "WPN:");
    AppendU32(pop, 0U);
    AppendTag(pop, "NOD:");
    AppendU32(pop, nod_count);
    pop.insert(pop.end(), nod_body.begin(), nod_body.end());
    AppendTag(pop, "GEN:");
    AppendU32(pop, 0U);
    AppendTag(pop, "BOX:");
    AppendU32(pop, box_count);
    return pop;
}

template <typename SetLimit>
void CheckLimitBoundary(const std::span<const std::byte> pop, const std::uint64_t exact,
                        SetLimit set_limit, const std::string_view label)
{
    auto limits = omega::asset::DecodeLimits{};
    set_limit(limits, 0U);
    CheckLimitExceeded(omega::retail::DecodePopGameObjects(pop, limits),
                       std::string(label) + " zero limit fails closed");

    limits = omega::asset::DecodeLimits{};
    set_limit(limits, exact - 1U);
    CheckLimitExceeded(omega::retail::DecodePopGameObjects(pop, limits),
                       std::string(label) + " tight limit fails closed");

    limits = omega::asset::DecodeLimits{};
    set_limit(limits, exact);
    Check(omega::retail::DecodePopGameObjects(pop, limits).has_value(),
          std::string(label) + " exact limit succeeds");

    limits = omega::asset::DecodeLimits{};
    set_limit(limits, exact + 1U);
    Check(omega::retail::DecodePopGameObjects(pop, limits).has_value(),
          std::string(label) + " plus-one limit succeeds");
}
} // namespace

int main()
{
    using omega::retail::DecodePopGameObjects;

    // Two clean records + the section counts.
    {
        std::vector<std::byte> body;
        AppendNpcRecord(body, 0x0801U, "alpha_actor.mdl", 10.0F, 20.0F, 30.0F);
        AppendNpcRecord(body, 0x0802U, "beta_actor.mdl", -5.0F, -6.0F, -7.0F);
        const auto pop = BuildSyntheticPop(body, 2U, 32U, 3U);
        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded.has_value(), "synthetic POP decodes");
        if (decoded)
        {
            Check(decoded->npc_section_count == 2U, "NPC: declared count read");
            Check(decoded->nav_node_count == 32U, "NOD: declared count read");
            Check(decoded->hotbox_count == 3U, "BOX: declared count read");
            Check(decoded->npc_spawns.size() == 2U, "two NPC spawns extracted");
            if (decoded->npc_spawns.size() == 2U)
            {
                const auto& a = decoded->npc_spawns[0];
                Check(a.id == 0x0801U && a.model == "alpha_actor.mdl" &&
                          a.position.x == 10.0F && a.position.y == 20.0F &&
                          a.position.z == 30.0F,
                    "first spawn id/model/position");
                const auto& b = decoded->npc_spawns[1];
                // All three components: leaving .y unchecked would let a
                // dropped or mis-strided second-record Y pass.
                Check(b.id == 0x0802U && b.model == "beta_actor.mdl" &&
                          b.position.x == -5.0F && b.position.y == -6.0F &&
                          b.position.z == -7.0F,
                    "second spawn id/model/position");
            }
        }
    }

    // A nameless class=12 record (no model name) is skipped, not counted.
    {
        std::vector<std::byte> body;
        AppendU32(body, 12U); // class
        AppendU32(body, 0x0900U); // id
        AppendU32(body, 0U); // where a name would be: a NUL byte -> no name
        AppendF32(body, 1.0F);
        AppendNpcRecord(body, 0x0901U, "guard.skl", 3.0F, 4.0F, 5.0F);
        const auto pop = BuildSyntheticPop(body, 2U, 0U, 0U);
        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded && decoded->npc_spawns.size() == 1U,
            "nameless record skipped; the named one still decodes");
        if (decoded && decoded->npc_spawns.size() == 1U)
            Check(decoded->npc_spawns[0].model == "guard.skl",
                "the surviving spawn is the named record");
    }

    // Empty / no-NPC-section input yields an empty roster, not an error.
    {
        const std::vector<std::byte> empty;
        const auto decoded = DecodePopGameObjects(empty);
        Check(decoded.has_value() && decoded->npc_spawns.empty(),
            "empty input is a valid empty roster");
    }

    // A record whose position is non-finite is skipped fail-soft.
    {
        std::vector<std::byte> body;
        const float infinity = std::numeric_limits<float>::infinity();
        AppendNpcRecord(body, 0x0A01U, "bad.skl", infinity, 0.0F, 0.0F);
        AppendNpcRecord(body, 0x0A02U, "good.skl", 1.0F, 2.0F, 3.0F);
        const auto pop = BuildSyntheticPop(body, 2U, 0U, 0U);
        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded && decoded->npc_spawns.size() == 1U &&
                  decoded->npc_spawns[0].model == "good.skl",
            "non-finite position skipped, finite one kept");
    }

    // NOD: nav nodes decode with positions + adjacency (incl. weight-0 links).
    {
        std::vector<std::byte> nod;
        AppendNodRecord(nod, 0x2001U, -2.5F, -4.25F, 0.75F,
            {{1U, 2U}, {3U, 2U}, {18U, 0U}});
        AppendNodRecord(nod, 0x2002U, 5.0F, 6.0F, 7.0F, {{0U, 1U}});
        const auto pop = BuildSyntheticPopWithNav(nod, 32U);
        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded && decoded->nav_node_count == 32U,
            "NOD: declared count still read with a body present");
        Check(decoded && decoded->nav_nodes.size() == 2U, "two nav nodes decoded");
        if (decoded && decoded->nav_nodes.size() == 2U)
        {
            const auto& n0 = decoded->nav_nodes[0];
            // All three components, as for the NPC spawns above: an x-only
            // check would let a dropped or mis-strided Y/Z pass. The fixture
            // writes these literals bit-for-bit and the decoder reads them back
            // unchanged, so the exact compares hold.
            Check(n0.id == 0x2001U && n0.position.x == -2.5F &&
                      n0.position.y == -4.25F && n0.position.z == 0.75F &&
                      n0.links.size() == 3U,
                "nav node 0 id / position / link count");
            Check(n0.links.size() == 3U && n0.links[0].neighbor == 1U &&
                      n0.links[0].weight == 2U && n0.links[2].neighbor == 18U &&
                      n0.links[2].weight == 0U,
                "nav node 0 adjacency incl. a weight-0 link");
            Check(decoded->nav_nodes[1].links.size() == 1U &&
                      decoded->nav_nodes[1].links[0].neighbor == 0U,
                "nav node 1 single link to node 0");
            // The second record's own id and position were previously unchecked,
            // so only its link survived as evidence that the walker strided onto
            // it correctly.
            const auto& n1 = decoded->nav_nodes[1];
            Check(n1.id == 0x2002U && n1.position.x == 5.0F &&
                      n1.position.y == 6.0F && n1.position.z == 7.0F,
                "nav node 1 id / position");
        }
    }

    // A NOD record with an out-of-range neighbor is skipped fail-soft.
    {
        std::vector<std::byte> nod;
        AppendNodRecord(nod, 1U, 0.0F, 0.0F, 0.0F, {{9999U, 1U}}); // >= count(10)
        AppendNodRecord(nod, 2U, 1.0F, 1.0F, 1.0F, {{0U, 1U}});
        const auto pop = BuildSyntheticPopWithNav(nod, 10U);
        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded && decoded->nav_nodes.size() == 1U &&
                  decoded->nav_nodes[0].id == 2U,
            "out-of-range-neighbor nav node skipped; the valid one is kept");
    }

    // The decoded node list never exceeds the declared count, and a zero declared count admits
    // no node or neighbor at all.
    {
        std::vector<std::byte> nod;
        AppendNodRecord(nod, 1U, 0.0F, 0.0F, 0.0F, {{1U, 1U}});
        AppendNodRecord(nod, 2U, 1.0F, 1.0F, 1.0F, {{0U, 1U}});
        const auto capped = DecodePopGameObjects(BuildSyntheticPopWithNav(nod, 2U));
        Check(capped && capped->nav_nodes.size() == 2U, "declared count admits both nodes");
        const auto one = DecodePopGameObjects(BuildSyntheticPopWithNav(nod, 1U));
        Check(one && one->nav_nodes.size() == 1U && one->nav_nodes[0].id == 2U,
            "neighbor index equal to the declared count is rejected; nodes stay within the count");
        const auto zero = DecodePopGameObjects(BuildSyntheticPopWithNav(nod, 0U));
        Check(zero && zero->nav_nodes.empty(), "a zero declared count admits no nav node");
        std::vector<std::byte> linkless;
        AppendNodRecord(linkless, 3U, 0.0F, 0.0F, 0.0F, {});
        AppendNodRecord(linkless, 4U, 0.0F, 0.0F, 0.0F, {});
        const auto bounded = DecodePopGameObjects(BuildSyntheticPopWithNav(linkless, 1U));
        Check(bounded && bounded->nav_nodes.size() == 1U,
            "link-free nodes are also capped at the declared count");
    }

    // Nav coordinates beyond the project safety bound are skipped, not decoded.
    {
        std::vector<std::byte> nod;
        AppendNodRecord(nod, 1U, 5000.0F, 0.0F, 0.0F, {});
        AppendNodRecord(nod, 2U, 1.0F, 1.0F, 1.0F, {});
        const auto decoded = DecodePopGameObjects(BuildSyntheticPopWithNav(nod, 4U));
        Check(decoded && decoded->nav_nodes.size() == 1U && decoded->nav_nodes[0].id == 2U,
            "an out-of-bound nav coordinate is skipped fail-soft");
    }

    // Caller limits can only tighten the fixed ceilings; a raised limit is clamped.
    {
        constexpr std::uint64_t kCeilingBytes = 64ULL * 1024ULL * 1024ULL;
        const std::vector<std::byte> oversized(static_cast<std::size_t>(kCeilingBytes) + 1U);
        auto limits = omega::asset::DecodeLimits{};
        limits.maximum_input_bytes = std::numeric_limits<std::uint64_t>::max();
        limits.maximum_output_bytes = std::numeric_limits<std::uint64_t>::max();
        limits.maximum_scratch_bytes = std::numeric_limits<std::uint64_t>::max();
        limits.maximum_items = std::numeric_limits<std::uint64_t>::max();
        CheckLimitExceeded(DecodePopGameObjects(oversized, limits),
            "a caller limit above the fixed input ceiling is clamped");
    }

    // DecodeLimits are one preflight contract over the complete result. The
    // fixture intentionally combines two NPCs (and their two model strings),
    // two nav nodes, and three links so separate per-vector caps cannot pass.
    {
        constexpr std::string_view first_model = "alpha.skl";
        constexpr std::string_view second_model = "baker.skl";
        std::vector<std::byte> npc;
        AppendNpcRecord(npc, 0x0B01U, first_model, 1.0F, 2.0F, 3.0F);
        AppendNpcRecord(npc, 0x0B02U, second_model, 4.0F, 5.0F, 6.0F);
        std::vector<std::byte> nod;
        AppendNodRecord(nod, 1U, 7.0F, 8.0F, 9.0F, {{0U, 1U}, {1U, 2U}});
        AppendNodRecord(nod, 2U, 10.0F, 11.0F, 12.0F, {{0U, 3U}});
        const auto pop = BuildSyntheticPopWithObjects(npc, 2U, nod, 2U, 0U);

        constexpr std::uint64_t exact_items = 2U + // NPC objects
                                              2U + // model strings
                                              2U + // nav-node objects
                                              3U;  // nav links
        constexpr std::uint64_t exact_child_bytes =
            2U * sizeof(omega::retail::PopNpcSpawn) + first_model.size() + second_model.size() +
            2U * sizeof(omega::retail::PopNavNode) + 3U * sizeof(omega::retail::PopNavLink);
        constexpr std::uint64_t exact_output_bytes =
            sizeof(omega::retail::PopGameObjectsIR) + exact_child_bytes;
        constexpr std::uint64_t exact_string_bytes =
            first_model.size() > second_model.size() ? first_model.size() : second_model.size();

        CheckLimitBoundary(
            pop, pop.size(), [](omega::asset::DecodeLimits& limits, const std::uint64_t value)
            { limits.maximum_input_bytes = value; }, "input-byte");
        CheckLimitBoundary(
            pop, exact_output_bytes,
            [](omega::asset::DecodeLimits& limits, const std::uint64_t value)
            { limits.maximum_output_bytes = value; }, "output-byte");
        CheckLimitBoundary(
            pop, exact_child_bytes,
            [](omega::asset::DecodeLimits& limits, const std::uint64_t value)
            { limits.maximum_scratch_bytes = value; }, "scratch-byte");
        CheckLimitBoundary(
            pop, exact_string_bytes,
            [](omega::asset::DecodeLimits& limits, const std::uint64_t value)
            { limits.maximum_string_bytes = static_cast<std::uint32_t>(value); }, "string-byte");
        CheckLimitBoundary(
            pop, exact_items, [](omega::asset::DecodeLimits& limits, const std::uint64_t value)
            { limits.maximum_items = value; }, "combined-item");
    }

    // Root output accounting is still enforced when no semantic objects exist.
    {
        const std::vector<std::byte> empty;
        auto limits = omega::asset::DecodeLimits{};
        limits.maximum_input_bytes = 0U;
        limits.maximum_items = 0U;
        limits.maximum_scratch_bytes = 0U;
        limits.maximum_string_bytes = 0U;
        limits.maximum_output_bytes = sizeof(omega::retail::PopGameObjectsIR);
        Check(DecodePopGameObjects(empty, limits).has_value(),
              "empty POP accepts exact root output and zero remaining budgets");
        --limits.maximum_output_bytes;
        CheckLimitExceeded(DecodePopGameObjects(empty, limits),
                           "empty POP rejects a tight root output budget");
    }

    // Per-section record tags in 1..64 generalize both NPC: and NOD: decoding beyond 12U.
    {
        struct TagPair
        {
            std::uint32_t npc_tag;
            std::uint32_t nod_tag;
        };
        constexpr TagPair kNonDefaultTagPairs[] = {
            {7U, 25U},
            {25U, 7U},
            {1U, 64U},
        };
        for (const auto& pair : kNonDefaultTagPairs)
        {
            std::vector<std::byte> npc_body;
            AppendNpcRecord(npc_body, pair.npc_tag, 0x1101U, "sentry_a.mdl", 11.5F, -22.25F,
                            33.75F);
            AppendNpcRecord(npc_body, pair.npc_tag, 0x1102U, "sentry_b.mdl", -4.0F, 5.5F, -6.25F);

            std::vector<std::byte> nod_body;
            AppendNodRecord(nod_body, pair.nod_tag, 0x3001U, 12.0F, -3.5F, 8.25F,
                            {{1U, 4U}, {0U, 1U}});
            AppendNodRecord(nod_body, pair.nod_tag, 0x3002U, -9.0F, 14.5F, -1.75F, {{0U, 2U}});

            const auto pop = BuildSyntheticPopWithObjects(npc_body, 2U, nod_body, 2U, 1U);
            const auto decoded = DecodePopGameObjects(pop);
            Check(decoded.has_value(), "non-12 section record tags decode");
            if (decoded)
            {
                Check(decoded->npc_section_count == 2U && decoded->nav_node_count == 2U &&
                          decoded->hotbox_count == 1U,
                      "non-12 section counts preserved");
                Check(decoded->npc_spawns.size() == 2U, "non-12 NPC spawns count");
                if (decoded->npc_spawns.size() == 2U)
                {
                    const auto& s0 = decoded->npc_spawns[0];
                    const auto& s1 = decoded->npc_spawns[1];
                    Check(s0.id == 0x1101U && s0.model == "sentry_a.mdl" &&
                              s0.position.x == 11.5F && s0.position.y == -22.25F &&
                              s0.position.z == 33.75F,
                          "non-12 first NPC spawn exact fields");
                    Check(s1.id == 0x1102U && s1.model == "sentry_b.mdl" &&
                              s1.position.x == -4.0F && s1.position.y == 5.5F &&
                              s1.position.z == -6.25F,
                          "non-12 second NPC spawn exact fields");
                }

                Check(decoded->nav_nodes.size() == 2U, "non-12 NOD nav nodes count");
                if (decoded->nav_nodes.size() == 2U)
                {
                    const auto& n0 = decoded->nav_nodes[0];
                    const auto& n1 = decoded->nav_nodes[1];
                    Check(n0.id == 0x3001U && n0.position.x == 12.0F && n0.position.y == -3.5F &&
                              n0.position.z == 8.25F && n0.links.size() == 2U &&
                              n0.links[0].neighbor == 1U && n0.links[0].weight == 4U &&
                              n0.links[1].neighbor == 0U && n0.links[1].weight == 1U,
                          "non-12 first nav node exact fields and links");
                    Check(n1.id == 0x3002U && n1.position.x == -9.0F && n1.position.y == 14.5F &&
                              n1.position.z == -1.75F && n1.links.size() == 1U &&
                              n1.links[0].neighbor == 0U && n1.links[0].weight == 2U,
                          "non-12 second nav node exact fields and links");
                }
            }
        }
    }

    // Interleaved junk words, unrelated-tag records, and invalid matching-tag records are skipped.
    {
        std::vector<std::byte> npc_body;
        AppendNpcRecord(npc_body, 7U, 0x1201U, "lead_npc.mdl", 1.0F, 2.0F, 3.0F);
        AppendU32(npc_body, 0xCAFEBABEU);
        AppendU32(npc_body, 0x12345678U);
        AppendNpcRecord(npc_body, 12U, 0x1202U, "other_tag.mdl", 4.0F, 5.0F, 6.0F);
        AppendU32(npc_body, 7U); // matching tag word with invalid body
        AppendU32(npc_body, 0U);
        AppendU32(npc_body, 0U);
        AppendNpcRecord(npc_body, 7U, 0x1203U, "tail_npc.mdl", 7.0F, 8.0F, 9.0F);

        std::vector<std::byte> nod_body;
        AppendNodRecord(nod_body, 25U, 0x3101U, 2.0F, 3.0F, 4.0F, {{1U, 5U}});
        AppendU32(nod_body, 0xDEAD0001U);
        AppendNodRecord(nod_body, 12U, 0x3102U, 5.0F, 6.0F, 7.0F, {{0U, 2U}});
        AppendU32(nod_body, 25U); // matching tag word with invalid body
        AppendU32(nod_body, 0U);
        AppendNodRecord(nod_body, 25U, 0x3103U, 8.0F, 9.0F, 10.0F, {{0U, 3U}});

        const auto pop = BuildSyntheticPopWithObjects(npc_body, 2U, nod_body, 4U, 0U);
        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded.has_value(), "mixed-tag sections decode cleanly");
        if (decoded)
        {
            Check(decoded->npc_spawns.size() == 2U,
                  "NPC section skips junk, unrelated tags, and invalid matching-tag records");
            if (decoded->npc_spawns.size() == 2U)
            {
                Check(decoded->npc_spawns[0].id == 0x1201U &&
                          decoded->npc_spawns[0].model == "lead_npc.mdl" &&
                          decoded->npc_spawns[1].id == 0x1203U &&
                          decoded->npc_spawns[1].model == "tail_npc.mdl",
                      "surviving NPC spawns match the section tag");
            }
            Check(decoded->nav_nodes.size() == 2U,
                  "NOD section skips junk, unrelated tags, and invalid matching-tag records");
            if (decoded->nav_nodes.size() == 2U)
            {
                Check(decoded->nav_nodes[0].id == 0x3101U &&
                          decoded->nav_nodes[0].links.size() == 1U &&
                          decoded->nav_nodes[0].links[0].neighbor == 1U &&
                          decoded->nav_nodes[0].links[0].weight == 5U &&
                          decoded->nav_nodes[1].id == 0x3103U &&
                          decoded->nav_nodes[1].links.size() == 1U &&
                          decoded->nav_nodes[1].links[0].neighbor == 0U &&
                          decoded->nav_nodes[1].links[0].weight == 3U,
                      "surviving NOD nav nodes match the section tag");
            }
        }
    }

    // Leading in-range word followed by an invalid record body falls back cleanly to 12U.
    {
        std::vector<std::byte> npc_body;
        AppendU32(npc_body, 9U);
        AppendU32(npc_body, 0U); // invalid NPC id
        AppendU32(npc_body, 0U); // NUL name
        AppendNpcRecord(npc_body, 12U, 0x1301U, "fallback_npc.mdl", 1.5F, 2.5F, 3.5F);

        std::vector<std::byte> nod_body;
        AppendU32(nod_body, 9U);
        for (int pad = 0; pad < 13; ++pad)
            AppendU32(nod_body, 0U); // invalid NOD id / zero link_count
        AppendNodRecord(nod_body, 12U, 0x3201U, -1.5F, 2.5F, -3.5F, {{0U, 7U}});

        const auto pop = BuildSyntheticPopWithObjects(npc_body, 1U, nod_body, 2U, 0U);
        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded.has_value(), "leading junk word fallback to 12U succeeds");
        if (decoded)
        {
            Check(decoded->npc_spawns.size() == 1U && decoded->npc_spawns[0].id == 0x1301U &&
                      decoded->npc_spawns[0].model == "fallback_npc.mdl" &&
                      decoded->npc_spawns[0].position.x == 1.5F &&
                      decoded->npc_spawns[0].position.y == 2.5F &&
                      decoded->npc_spawns[0].position.z == 3.5F,
                  "NPC fallback decodes following 12U record");
            Check(decoded->nav_nodes.size() == 1U && decoded->nav_nodes[0].id == 0x3201U &&
                      decoded->nav_nodes[0].position.x == -1.5F &&
                      decoded->nav_nodes[0].position.y == 2.5F &&
                      decoded->nav_nodes[0].position.z == -3.5F &&
                      decoded->nav_nodes[0].links.size() == 1U &&
                      decoded->nav_nodes[0].links[0].neighbor == 0U &&
                      decoded->nav_nodes[0].links[0].weight == 7U,
                  "NOD fallback decodes following 12U record");
        }
    }

    // Out-of-range tags (0U and 65U) at offset 0 are never adopted as a section delimiter.
    {
        constexpr std::uint32_t kOutOfRangeTags[] = {0U, 65U};
        for (const std::uint32_t bad_tag : kOutOfRangeTags)
        {
            std::vector<std::byte> npc_body;
            AppendNpcRecord(npc_body, bad_tag, 0x1401U, "rejected_npc.mdl", 1.0F, 2.0F, 3.0F);
            std::vector<std::byte> nod_body;
            AppendNodRecord(nod_body, bad_tag, 0x3301U, 1.0F, 2.0F, 3.0F, {{0U, 1U}});

            const auto pop = BuildSyntheticPopWithObjects(npc_body, 1U, nod_body, 1U, 0U);
            const auto decoded = DecodePopGameObjects(pop);
            Check(decoded.has_value() && decoded->npc_spawns.empty() &&
                      decoded->nav_nodes.empty(),
                  "out-of-range tag at offset 0 yields zero records when no 12U records follow");
        }

        std::vector<std::byte> npc_body;
        AppendNpcRecord(npc_body, 65U, 0x1402U, "ignored_npc.mdl", 1.0F, 2.0F, 3.0F);
        AppendNpcRecord(npc_body, 12U, 0x1403U, "accepted_npc.mdl", 4.0F, 5.0F, 6.0F);
        const auto pop = BuildSyntheticPop(npc_body, 2U, 0U, 0U);
        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded.has_value() && decoded->npc_spawns.size() == 1U &&
                  decoded->npc_spawns[0].id == 0x1403U &&
                  decoded->npc_spawns[0].model == "accepted_npc.mdl",
              "out-of-range leading tag falls back to 12U for subsequent records");
    }

    // Exact DecodeLimits enforcement applies identically with non-12 section tags.
    {
        constexpr std::string_view first_model = "alpha.skl";
        constexpr std::string_view second_model = "baker.skl";
        std::vector<std::byte> npc;
        AppendNpcRecord(npc, 7U, 0x1501U, first_model, 1.0F, 2.0F, 3.0F);
        AppendNpcRecord(npc, 7U, 0x1502U, second_model, 4.0F, 5.0F, 6.0F);
        std::vector<std::byte> nod;
        AppendNodRecord(nod, 25U, 1U, 7.0F, 8.0F, 9.0F, {{0U, 1U}, {1U, 2U}});
        AppendNodRecord(nod, 25U, 2U, 10.0F, 11.0F, 12.0F, {{0U, 3U}});
        const auto pop = BuildSyntheticPopWithObjects(npc, 2U, nod, 2U, 0U);

        constexpr std::uint64_t exact_items = 2U + 2U + 2U + 3U;
        constexpr std::uint64_t exact_child_bytes =
            2U * sizeof(omega::retail::PopNpcSpawn) + first_model.size() + second_model.size() +
            2U * sizeof(omega::retail::PopNavNode) + 3U * sizeof(omega::retail::PopNavLink);
        constexpr std::uint64_t exact_output_bytes =
            sizeof(omega::retail::PopGameObjectsIR) + exact_child_bytes;
        constexpr std::uint64_t exact_string_bytes =
            first_model.size() > second_model.size() ? first_model.size() : second_model.size();

        CheckLimitBoundary(
            pop, pop.size(), [](omega::asset::DecodeLimits& limits, const std::uint64_t value)
            { limits.maximum_input_bytes = value; }, "non-12 input-byte");
        CheckLimitBoundary(
            pop, exact_output_bytes,
            [](omega::asset::DecodeLimits& limits, const std::uint64_t value)
            { limits.maximum_output_bytes = value; }, "non-12 output-byte");
        CheckLimitBoundary(
            pop, exact_child_bytes,
            [](omega::asset::DecodeLimits& limits, const std::uint64_t value)
            { limits.maximum_scratch_bytes = value; }, "non-12 scratch-byte");
        CheckLimitBoundary(
            pop, exact_string_bytes,
            [](omega::asset::DecodeLimits& limits, const std::uint64_t value)
            { limits.maximum_string_bytes = static_cast<std::uint32_t>(value); },
            "non-12 string-byte");
        CheckLimitBoundary(
            pop, exact_items, [](omega::asset::DecodeLimits& limits, const std::uint64_t value)
            { limits.maximum_items = value; }, "non-12 combined-item");
    }

    // All 8 extended sections (INL:, WPN:, PLR:, PNT:, DIR:, ENV:, CAM:+NIS:, INV:)
    // decode cleanly with exact field values, section counts, and DecodeLimits enforcement.
    {
        std::vector<std::byte> pop;
        AppendU32(pop, 70U);
        AppendTag(pop, "TER:");
        AppendU32(pop, 0U);

        // INL: 1 record (36 B / 9 words: w0=id, w6..w8=pos)
        AppendTag(pop, "INL:");
        AppendU32(pop, 1U);
        AppendU32(pop, 501U); // w0 id
        AppendU32(pop, 0U);   // w1
        AppendU32(pop, 0U);   // w2
        AppendF32(pop, 1.0F); // w3
        AppendF32(pop, 2.0F); // w4
        AppendU32(pop, 0U);   // w5
        AppendF32(pop, 14.5F);  // w6 pos.x
        AppendF32(pop, -22.25F); // w7 pos.y
        AppendF32(pop, 3.75F);  // w8 pos.z

        // NPC: empty
        AppendTag(pop, "NPC:");
        AppendU32(pop, 0U);

        // WPN: 2 variable records ([count][items...])
        AppendTag(pop, "WPN:");
        AppendU32(pop, 2U);
        AppendU32(pop, 3U);
        AppendU32(pop, 10U);
        AppendU32(pop, 20U);
        AppendU32(pop, 30U);
        AppendU32(pop, 1U);
        AppendU32(pop, 99U);

        // PLR: 1 record ([w0..w3] + align4 NUL name + 48B pos + 3x3 basis)
        AppendTag(pop, "PLR:");
        AppendU32(pop, 1U);
        {
            const std::size_t rec_start = pop.size();
            AppendU32(pop, 12U);   // w0 tag
            AppendU32(pop, 7001U); // w1 id
            AppendU32(pop, 1U);    // w2
            AppendU32(pop, 0U);    // w3
            AppendCStr(pop, "OPERATIVE_START");
            while (((pop.size() - rec_start) % 4U) != 0U)
                pop.push_back(std::byte{0});
            AppendF32(pop, 100.0F); // pos.x
            AppendF32(pop, 200.0F); // pos.y
            AppendF32(pop, 4.0F);   // pos.z
            const float basis[9] = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
            for (const float v : basis)
                AppendF32(pop, v);
        }

        // SKY: empty delimiter after PLR:
        AppendTag(pop, "SKY:");
        AppendU32(pop, 0U);

        // PNT: 1 record (88 B / 22 words)
        AppendTag(pop, "PNT:");
        AppendU32(pop, 1U);
        AppendU32(pop, 301U); // w0 id
        for (int w = 1; w <= 4; ++w)
            AppendU32(pop, 0U);
        AppendF32(pop, 10.0F); // w5 pos.x
        AppendF32(pop, 20.0F); // w6 pos.y
        AppendF32(pop, 30.0F); // w7 pos.z
        AppendF32(pop, 0.8F);  // w8 r
        AppendF32(pop, 0.6F);  // w9 g
        AppendF32(pop, 0.4F);  // w10 b
        AppendF32(pop, 12.0F); // w11 inner
        AppendF32(pop, 48.0F); // w12 outer
        for (int w = 13; w <= 21; ++w)
            AppendU32(pop, 0U);

        // DIR: 1 record (44 B / 11 words)
        AppendTag(pop, "DIR:");
        AppendU32(pop, 1U);
        AppendU32(pop, 401U); // w0 id
        AppendU32(pop, 0U);   // w1
        AppendU32(pop, 0U);   // w2
        AppendF32(pop, 0.0F); // w3 dx
        AppendF32(pop, 0.6F); // w4 dy
        AppendF32(pop, 0.8F); // w5 dz (|d| == 1.0)
        AppendF32(pop, 0.9F); // w6 r
        AppendF32(pop, 0.85F); // w7 g
        AppendF32(pop, 0.75F); // w8 b
        AppendU32(pop, 0U);   // w9
        AppendF32(pop, 0.5F); // w10 intensity

        // ENV: 1 record (76 B / 19 words)
        AppendTag(pop, "ENV:");
        AppendU32(pop, 1U);
        AppendU32(pop, 501U); // w0 id
        AppendU32(pop, 7U);   // w1 flags
        AppendF32(pop, 0.25F); // w2 ambient r
        AppendF32(pop, 0.30F); // w3 ambient g
        AppendF32(pop, 0.35F); // w4 ambient b
        AppendU32(pop, 0U);    // w5
        AppendF32(pop, 0.5F);  // w6
        AppendF32(pop, 40.0F); // w7 fog_near
        AppendF32(pop, 220.0F); // w8 fog_far
        AppendF32(pop, 0.10F); // w9 fog r
        AppendF32(pop, 0.15F); // w10 fog g
        AppendF32(pop, 0.20F); // w11 fog b
        for (int w = 12; w <= 18; ++w)
            AppendU32(pop, 0U);

        // NOD: empty delimiter after ENV:
        AppendTag(pop, "NOD:");
        AppendU32(pop, 0U);

        // CAM: 1 record (56 B / 14 words) followed by embedded NIS: sub-section before INV:
        AppendTag(pop, "CAM:");
        AppendU32(pop, 1U);
        AppendU32(pop, 601U); // w0 id
        AppendU32(pop, 0U);   // w1
        for (int p = 0; p < 11; ++p)
            AppendF32(pop, static_cast<float>(p + 1));
        AppendF32(pop, std::numeric_limits<float>::quiet_NaN()); // sanitized to 0.0F
        AppendTag(pop, "NIS:");
        AppendU32(pop, 0U);

        // INV: 1 record (84 B / 21 words)
        AppendTag(pop, "INV:");
        AppendU32(pop, 1U);
        AppendU32(pop, 801U);  // w0 id
        AppendU32(pop, 0U);    // w1
        AppendF32(pop, -5.0F); // w2 pos.x
        AppendF32(pop, 15.0F); // w3 pos.y
        AppendF32(pop, 2.5F);  // w4 pos.z
        AppendU32(pop, 0U);    // w5
        AppendU32(pop, 3U);    // w6 category_word
        AppendU32(pop, 11U);   // w7 subtype_word
        for (int w = 8; w <= 20; ++w)
            AppendU32(pop, 0U);

        AppendTag(pop, "BUG:");
        AppendU32(pop, 0U);

        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded.has_value(), "extended 8-section POP decodes cleanly");
        if (decoded)
        {
            Check(decoded->inl_section_count == 1U && decoded->wpn_section_count == 2U &&
                      decoded->plr_section_count == 1U && decoded->pnt_section_count == 1U &&
                      decoded->dir_section_count == 1U && decoded->env_section_count == 1U &&
                      decoded->cam_section_count == 1U && decoded->inv_section_count == 1U,
                  "all 8 extended section counts populated accurately");
            Check(decoded->instance_links.size() == 1U &&
                      decoded->instance_links[0].id == 501U &&
                      decoded->instance_links[0].param1 == 0U &&
                      decoded->instance_links[0].param2 == 0U &&
                      decoded->instance_links[0].aabb_min ==
                          omega::asset::Float3IR{1.0F, -22.25F, 0.0F} &&
                      decoded->instance_links[0].aabb_max ==
                          omega::asset::Float3IR{14.5F, 2.0F, 3.75F} &&
                      decoded->instance_links[0].position.x == 14.5F &&
                      decoded->instance_links[0].position.y == -22.25F &&
                      decoded->instance_links[0].position.z == 3.75F,
                  "INL: record decoded with exact id, normalized AABB, and position");
            Check(decoded->weapon_loadouts.size() == 2U &&
                      decoded->weapon_loadouts[0].item_ids ==
                          std::vector<std::uint32_t>({10U, 20U, 30U}) &&
                      decoded->weapon_loadouts[1].item_ids == std::vector<std::uint32_t>({99U}),
                  "WPN: variable-length records decoded accurately");
            Check(decoded->player_spawns.size() == 1U &&
                      decoded->player_spawns[0].id == 7001U &&
                      decoded->player_spawns[0].name == "OPERATIVE_START" &&
                      decoded->player_spawns[0].position.x == 100.0F &&
                      decoded->player_spawns[0].position.y == 200.0F &&
                      decoded->player_spawns[0].position.z == 4.0F &&
                      decoded->player_spawns[0].basis_3x3[0] == 1.0F &&
                      decoded->player_spawns[0].basis_3x3[4] == 1.0F &&
                      decoded->player_spawns[0].basis_3x3[8] == 1.0F,
                  "PLR: record decoded with id, name, position, and 3x3 basis");
            Check(decoded->point_lights.size() == 1U &&
                      decoded->point_lights[0].id == 301U &&
                      decoded->point_lights[0].position.x == 10.0F &&
                      decoded->point_lights[0].color_rgb.x == 0.8F &&
                      decoded->point_lights[0].inner_radius == 12.0F &&
                      decoded->point_lights[0].outer_radius == 48.0F,
                  "PNT: record decoded with exact position, color, and radii");
            Check(decoded->directional_lights.size() == 1U &&
                      decoded->directional_lights[0].id == 401U &&
                      decoded->directional_lights[0].direction.y == 0.6F &&
                      decoded->directional_lights[0].direction.z == 0.8F &&
                      decoded->directional_lights[0].color_rgb.x == 0.9F &&
                      decoded->directional_lights[0].intensity == 0.5F,
                  "DIR: record decoded with exact direction, color, and intensity");
            Check(decoded->environments.size() == 1U &&
                      decoded->environments[0].id == 501U &&
                      decoded->environments[0].flags == 7U &&
                      decoded->environments[0].ambient_rgb.x == 0.25F &&
                      decoded->environments[0].fog_near == 40.0F &&
                      decoded->environments[0].fog_far == 220.0F &&
                      decoded->environments[0].fog_rgb.z == 0.20F,
                  "ENV: record decoded with exact ambient, fog range, and fog color");
            Check(decoded->cameras.size() == 1U && decoded->cameras[0].id == 601U &&
                      decoded->cameras[0].params[0] == 1.0F &&
                      decoded->cameras[0].params[10] == 11.0F &&
                      decoded->cameras[0].params[11] == 0.0F,
                  "CAM: record decoded before NIS: with non-finite slot sanitized to 0");
            Check(decoded->inventory_placements.size() == 1U &&
                      decoded->inventory_placements[0].id == 801U &&
                      decoded->inventory_placements[0].position.x == -5.0F &&
                      decoded->inventory_placements[0].position.y == 15.0F &&
                      decoded->inventory_placements[0].position.z == 2.5F &&
                      decoded->inventory_placements[0].category_word == 3U &&
                      decoded->inventory_placements[0].subtype_word == 11U,
                  "INV: record decoded with exact position and category/subtype words");
        }

        // Tight string limit rejects PLR: name cleanly fail-closed.
        auto tight_str = omega::asset::DecodeLimits{};
        tight_str.maximum_string_bytes = 4U;
        CheckLimitExceeded(DecodePopGameObjects(pop, tight_str),
                           "tight maximum_string_bytes rejects long PLR: name fail-closed");

        // Tight item limit rejects extended sections fail-closed.
        auto tight_items = omega::asset::DecodeLimits{};
        tight_items.maximum_items = 2U;
        CheckLimitExceeded(DecodePopGameObjects(pop, tight_items),
                           "tight maximum_items rejects extended sections fail-closed");
    }

    // Fail-soft rejection of inverted fog, zero direction vector, NaN position, and bad stride.
    {
        std::vector<std::byte> pop;
        AppendU32(pop, 70U);
        AppendTag(pop, "TER:");
        AppendU32(pop, 0U);
        // DIR: with zero direction vector -> skipped fail-soft.
        AppendTag(pop, "DIR:");
        AppendU32(pop, 1U);
        for (int w = 0; w < 11; ++w)
            AppendU32(pop, 0U);
        // ENV: with fog_near > fog_far -> skipped fail-soft.
        AppendTag(pop, "ENV:");
        AppendU32(pop, 1U);
        AppendU32(pop, 1U);
        AppendU32(pop, 0U);
        AppendF32(pop, 0.2F);
        AppendF32(pop, 0.2F);
        AppendF32(pop, 0.2F);
        AppendU32(pop, 0U);
        AppendF32(pop, 0.5F);
        AppendF32(pop, 300.0F); // fog_near > fog_far
        AppendF32(pop, 100.0F); // fog_far
        AppendF32(pop, 0.1F);
        AppendF32(pop, 0.1F);
        AppendF32(pop, 0.1F);
        for (int w = 12; w <= 18; ++w)
            AppendU32(pop, 0U);
        // INV: truncated body (remainder mismatch) -> skipped fail-soft.
        AppendTag(pop, "NOD:");
        AppendU32(pop, 0U);
        AppendTag(pop, "INV:");
        AppendU32(pop, 1U);
        AppendU32(pop, 0U);
        AppendTag(pop, "BUG:");
        AppendU32(pop, 0U);

        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded.has_value() && decoded->directional_lights.empty() &&
                  decoded->environments.empty() && decoded->inventory_placements.empty(),
              "invalid DIR zero-dir, ENV fog_near>fog_far, and truncated INV fail soft cleanly");
    }

    // SND: emitters, SKY: descriptors, and CAM: orthonormal helper accessors.
    {
        auto append_aligned_cstr = [](std::vector<std::byte>& out, const std::string_view s) {
            for (const char ch : s)
                out.push_back(static_cast<std::byte>(ch));
            out.push_back(std::byte{0});
            while ((out.size() % 4U) != 0U)
                out.push_back(std::byte{0});
        };

        std::vector<std::byte> pop;
        AppendU32(pop, 70U);
        AppendTag(pop, "TER:");
        AppendU32(pop, 0U);

        // SKY: 1 record before PNT:
        AppendTag(pop, "SKY:");
        AppendU32(pop, 1U);
        AppendU32(pop, 1U);    // tag0
        AppendU32(pop, 0x77U); // uid
        append_aligned_cstr(pop, "night_dome");
        AppendF32(pop, 12.5F);
        AppendF32(pop, -3.25F);
        AppendU32(pop, 0U);
        AppendU32(pop, 0xFFFFFF01U);

        AppendTag(pop, "PNT:");
        AppendU32(pop, 0U);

        // CAM: 1 record with orthonormal basis
        AppendTag(pop, "CAM:");
        AppendU32(pop, 1U);
        AppendU32(pop, 5U);    // cam_type/id
        AppendU32(pop, 0x88U); // uid
        // position (10, 20, 30), right (1,0,0), up (0,1,0), forward (0,0,1)
        const std::array<float, 12U> cam_vals{
            10.0F, 20.0F, 30.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        for (const float v : cam_vals)
            AppendF32(pop, v);

        // SND: 1 emitter before INL:
        AppendTag(pop, "SND:");
        AppendU32(pop, 1U);
        AppendU32(pop, 1U);     // tag0
        AppendU32(pop, 42U);    // level_id
        AppendU32(pop, 0x99U);  // uid
        append_aligned_cstr(pop, "amb_hum");
        AppendU32(pop, 0xFFFFFF00U); // separator
        AppendF32(pop, 1.0F);
        AppendF32(pop, 2.0F);
        AppendF32(pop, 3.0F);
        const std::array<float, 9U> identity3{1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        for (const float v : identity3)
            AppendF32(pop, v);
        AppendU32(pop, 2U); // link_count
        AppendU32(pop, 42U);
        AppendU32(pop, 1001U);
        AppendU32(pop, 42U);
        AppendU32(pop, 1002U);
        AppendU32(pop, 0U); // trailer 0
        AppendU32(pop, 0U); // trailer 1

        AppendTag(pop, "INL:");
        AppendU32(pop, 0U);

        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded.has_value(), "POP with SND:, SKY:, and CAM: decodes cleanly");
        if (decoded)
        {
            Check(decoded->snd_section_count == 1U && decoded->sound_emitters.size() == 1U &&
                      decoded->sound_emitters[0].id == 0x99U &&
                      decoded->sound_emitters[0].level_id == 42U &&
                      decoded->sound_emitters[0].name == "amb_hum" &&
                      decoded->sound_emitters[0].position == omega::asset::Float3IR{1.0F, 2.0F, 3.0F} &&
                      decoded->sound_emitters[0].basis_3x3 == identity3 &&
                      decoded->sound_emitters[0].links.size() == 2U &&
                      decoded->sound_emitters[0].links[1].ref_id == 1002U,
                  "SND: sound emitter decodes id, level_id, name, transform, and links");
            Check(decoded->sky_section_count == 1U && decoded->skies.size() == 1U &&
                      decoded->skies[0].id == 0x77U &&
                      decoded->skies[0].name == "night_dome" &&
                      decoded->skies[0].param0 == 12.5F &&
                      decoded->skies[0].param1 == -3.25F &&
                      decoded->skies[0].flags == 0xFFFFFF01U,
                  "SKY: descriptor decodes id, name, params, and flags");
            Check(decoded->cameras.size() == 1U &&
                      decoded->cameras[0].position() == omega::asset::Float3IR{10.0F, 20.0F, 30.0F} &&
                      decoded->cameras[0].axis_right() == omega::asset::Float3IR{1.0F, 0.0F, 0.0F} &&
                      decoded->cameras[0].axis_up() == omega::asset::Float3IR{0.0F, 1.0F, 0.0F} &&
                      decoded->cameras[0].axis_forward() == omega::asset::Float3IR{0.0F, 0.0F, 1.0F},
                  "CAM: orthonormal helper accessors expose position, right, up, and forward");
        }

        // Tight string limit rejects SND:/SKY: name fail-closed.
        auto tight_str = omega::asset::DecodeLimits{};
        tight_str.maximum_string_bytes = 3U;
        CheckLimitExceeded(DecodePopGameObjects(pop, tight_str),
                           "tight maximum_string_bytes rejects long SND:/SKY: name fail-closed");
    }

    // INL: AABB bounds, param1/param2 extraction, reversed-corner normalization, and non-finite skip.
    {
        std::vector<std::byte> pop;
        AppendU32(pop, 70U);
        AppendTag(pop, "TER:");
        AppendU32(pop, 0U);
        AppendTag(pop, "INL:");
        AppendU32(pop, 3U);

        // Record 0: ordered chest-high cover AABB with param1/param2
        AppendU32(pop, 12U);
        AppendU32(pop, 340U);
        AppendU32(pop, 560U);
        AppendF32(pop, -2.0F);
        AppendF32(pop, 4.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 1.5F);
        AppendF32(pop, 6.0F);
        AppendF32(pop, 1.25F);

        // Record 1: reversed synthetic corners normalized to aabb_min <= aabb_max while keeping position
        AppendU32(pop, 13U);
        AppendU32(pop, 7U);
        AppendU32(pop, 8U);
        AppendF32(pop, 10.0F);
        AppendF32(pop, 20.0F);
        AppendF32(pop, 5.0F);
        AppendF32(pop, 8.0F);
        AppendF32(pop, 18.0F);
        AppendF32(pop, 3.0F);

        // Record 2: non-finite aabb_min skipped fail-soft
        AppendU32(pop, 14U);
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);
        AppendF32(pop, std::numeric_limits<float>::quiet_NaN());
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 1.0F);
        AppendF32(pop, 1.0F);
        AppendF32(pop, 1.0F);

        AppendTag(pop, "NPC:");
        AppendU32(pop, 0U);

        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded.has_value(), "INL: AABB test POP decodes cleanly");
        if (decoded)
        {
            Check(decoded->inl_section_count == 3U && decoded->instance_links.size() == 2U,
                  "INL: finite AABB records decoded and non-finite record skipped fail-soft");
            if (decoded->instance_links.size() == 2U)
            {
                const auto& r0 = decoded->instance_links[0];
                Check(r0.id == 12U && r0.param1 == 340U && r0.param2 == 560U &&
                          r0.aabb_min == omega::asset::Float3IR{-2.0F, 4.0F, 0.0F} &&
                          r0.aabb_max == omega::asset::Float3IR{1.5F, 6.0F, 1.25F} &&
                          r0.position == omega::asset::Float3IR{1.5F, 6.0F, 1.25F},
                      "INL: ordered AABB and params decoded verbatim");
                const auto& r1 = decoded->instance_links[1];
                Check(r1.id == 13U && r1.param1 == 7U && r1.param2 == 8U &&
                          r1.aabb_min == omega::asset::Float3IR{8.0F, 18.0F, 3.0F} &&
                          r1.aabb_max == omega::asset::Float3IR{10.0F, 20.0F, 5.0F} &&
                          r1.position == omega::asset::Float3IR{8.0F, 18.0F, 3.0F},
                      "INL: reversed corners normalized while preserving position");
            }
        }
    }

    // GOB: zero-scan records (kinds 1..6, 0-pad before 0xFFFFFF00, kind=3 secondary_name with and
    // without 0xFFFFFF00, animated keyframes, attached_links) and ACL: PVS entries + DecodeLimits.
    {
        auto append_aligned_cstr = [](std::vector<std::byte>& out, const std::string_view s) {
            for (const char ch : s)
                out.push_back(static_cast<std::byte>(ch));
            out.push_back(std::byte{0});
            while ((out.size() % 4U) != 0U)
                out.push_back(std::byte{0});
        };
        auto append_identity_xform = [&](std::vector<std::byte>& out, const float px, const float py,
                                         const float pz) {
            AppendF32(out, px);
            AppendF32(out, py);
            AppendF32(out, pz);
            const float basis[9] = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F};
            for (const float v : basis)
                AppendF32(out, v);
        };

        std::vector<std::byte> pop;
        AppendU32(pop, 70U);
        AppendTag(pop, "TER:");
        AppendU32(pop, 0U);

        // GOB: 4 records covering kind=1 (with 0 pad), kind=2 (animated keyframes), kind=3
        // (secondary_name directly before transform, anim_flags=0, attached_links), kind=5.
        AppendTag(pop, "GOB:");
        AppendU32(pop, 4U);

        // Record 0: kind=1, extra 0 pad before 0xFFFFFF00, 1 link, 1 extra_link
        AppendU32(pop, 1U);
        AppendU32(pop, 2U);
        AppendU32(pop, 1001U);
        append_aligned_cstr(pop, "CAR_AMBULANCE.vum");
        AppendU32(pop, 0U);
        AppendU32(pop, 0xFFFFFF00U);
        append_identity_xform(pop, 10.0F, -20.0F, 2.5F);
        AppendU32(pop, 1U);
        AppendU32(pop, 2U);
        AppendU32(pop, 77U);
        AppendU32(pop, 1U);
        AppendU32(pop, 2U);
        AppendU32(pop, 88U);

        // Record 1: kind=2, anim_flags=1, 2 keyframes
        AppendU32(pop, 2U);
        AppendU32(pop, 2U);
        AppendU32(pop, 1002U);
        append_aligned_cstr(pop, "GLASS_Door.vum");
        AppendU32(pop, 0xFFFFFF00U);
        append_identity_xform(pop, -5.0F, 12.0F, 0.0F);
        AppendU32(pop, 0U); // link_count
        AppendU32(pop, 0U); // extra_count
        AppendU32(pop, 1U); // anim_flags
        AppendF32(pop, 5.0F);
        AppendF32(pop, 1.0F);
        AppendU32(pop, 2U); // keyframe_count
        AppendF32(pop, 1.0F);
        AppendF32(pop, 2.0F);
        AppendF32(pop, 3.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 1.0F);
        AppendF32(pop, 4.0F);
        AppendF32(pop, 5.0F);
        AppendF32(pop, 6.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 1.0F);
        AppendF32(pop, 0.0F);
        AppendF32(pop, 0.0F);

        // Record 2: kind=3, secondary_name directly before transform (TOKYO pattern), anim_flags=0,
        // 1 attached_link
        AppendU32(pop, 3U);
        AppendU32(pop, 2U);
        AppendU32(pop, 1003U);
        append_aligned_cstr(pop, "Elevator.vum");
        append_aligned_cstr(pop, "ScriptElevator");
        append_identity_xform(pop, 30.0F, 40.0F, 5.0F);
        AppendU32(pop, 0U); // link_count
        AppendU32(pop, 0U); // extra_count
        AppendU32(pop, 0U); // anim_flags
        AppendU32(pop, 1U); // attached_count
        AppendU32(pop, 2U);
        AppendU32(pop, 2001U);

        // Record 3: kind=5, no_vum with secondary_name + 0xFFFFFF00
        AppendU32(pop, 5U);
        AppendU32(pop, 2U);
        AppendU32(pop, 1004U);
        append_aligned_cstr(pop, "no_vum");
        append_aligned_cstr(pop, "TriggerScript");
        AppendU32(pop, 0xFFFFFF00U);
        append_identity_xform(pop, -1.0F, -2.0F, -3.0F);
        AppendU32(pop, 0U);
        AppendU32(pop, 0U);

        AppendTag(pop, "SND:");
        AppendU32(pop, 0U);

        // ACL: 2 PVS entries (entry 0: 2 pairs; entry 1: 0 pairs)
        AppendTag(pop, "ACL:");
        AppendU32(pop, 2U);
        AppendU32(pop, 4U); // 4 words = 2 pairs
        AppendU32(pop, 2U);
        AppendU32(pop, 10U);
        AppendU32(pop, 2U);
        AppendU32(pop, 25U);
        AppendU32(pop, 0U); // 0 words = 0 pairs

        AppendTag(pop, "INL:");
        AppendU32(pop, 0U);

        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded.has_value(), "POP with GOB: and ACL: decodes cleanly");
        if (decoded)
        {
            Check(decoded->gob_section_count == 4U && decoded->game_objects.size() == 4U,
                  "GOB: decoded all 4 records");
            if (decoded->game_objects.size() == 4U)
            {
                const auto& g0 = decoded->game_objects[0];
                Check(g0.kind == 1U && g0.object_id == 1001U &&
                          g0.name == "CAR_AMBULANCE.vum" && g0.secondary_name.empty() &&
                          g0.position == omega::asset::Float3IR{10.0F, -20.0F, 2.5F} &&
                          g0.links.size() == 1U && g0.links[0].ref_id == 77U &&
                          g0.extra_links.size() == 1U && g0.extra_links[0].ref_id == 88U,
                      "GOB: kind=1 decodes 0-padded separator, transform, links, and extra_links");

                const auto& g1 = decoded->game_objects[1];
                Check(g1.kind == 2U && g1.anim_flags == 1U && g1.anim_param0 == 5.0F &&
                          g1.keyframes.size() == 2U &&
                          g1.keyframes[1].position == omega::asset::Float3IR{4.0F, 5.0F, 6.0F} &&
                          g1.keyframes[1].quaternion[1] == 1.0F,
                      "GOB: kind=2 decodes anim_flags and keyframes");

                const auto& g2 = decoded->game_objects[2];
                Check(g2.kind == 3U && g2.name == "Elevator.vum" &&
                          g2.secondary_name == "ScriptElevator" &&
                          g2.position == omega::asset::Float3IR{30.0F, 40.0F, 5.0F} &&
                          g2.attached_links.size() == 1U && g2.attached_links[0].ref_id == 2001U,
                      "GOB: kind=3 decodes secondary_name without 0xFFFFFF00 and attached_links");

                const auto& g3 = decoded->game_objects[3];
                Check(g3.kind == 5U && g3.name == "no_vum" &&
                          g3.secondary_name == "TriggerScript" &&
                          g3.position == omega::asset::Float3IR{-1.0F, -2.0F, -3.0F},
                      "GOB: kind=5 decodes secondary_name with 0xFFFFFF00");
            }

            Check(decoded->acl_section_count == 2U && decoded->acl_entries.size() == 2U,
                  "ACL: decoded both PVS entries");
            if (decoded->acl_entries.size() == 2U)
            {
                Check(decoded->acl_entries[0].visible_zones.size() == 2U &&
                          decoded->acl_entries[0].visible_zones[0].level_id == 2U &&
                          decoded->acl_entries[0].visible_zones[0].zone_p2 == 10U &&
                          decoded->acl_entries[0].visible_zones[1].zone_p2 == 25U &&
                          decoded->acl_entries[1].visible_zones.empty(),
                      "ACL: visible_zones pairs decoded accurately");
            }
        }

        auto tight_str = omega::asset::DecodeLimits{};
        tight_str.maximum_string_bytes = 5U;
        CheckLimitExceeded(DecodePopGameObjects(pop, tight_str),
                           "tight maximum_string_bytes rejects long GOB: name fail-closed");

        auto tight_items = omega::asset::DecodeLimits{};
        tight_items.maximum_items = 4U;
        CheckLimitExceeded(DecodePopGameObjects(pop, tight_items),
                           "tight maximum_items rejects GOB:/ACL: records fail-closed");
    }

    // Structural player-start NPC (0x0801U) basis_3x3 decoding, compact NPC backwards compatibility,
    // garbage-tail rejection, FindPrimaryPlayerStartNpc, and IsPopParticleEmitterName.
    {
        using omega::retail::FindPrimaryPlayerStartNpc;
        using omega::retail::IsPopParticleEmitterName;
        using omega::retail::IsPopPlayerStartNpc;
        using omega::retail::kPopPlayerStartNpcId;

        Check(IsPopParticleEmitterName("vent_steam.par"),
              "IsPopParticleEmitterName matches lowercase .par");
        Check(IsPopParticleEmitterName("SMOKE_PLUME.PAR"),
              "IsPopParticleEmitterName matches uppercase .PAR");
        Check(IsPopParticleEmitterName("mist_riser.PaR"),
              "IsPopParticleEmitterName matches mixed-case .PaR");
        Check(!IsPopParticleEmitterName("OPERATIVE_START"),
              "IsPopParticleEmitterName rejects OPERATIVE_START");
        Check(!IsPopParticleEmitterName("") && !IsPopParticleEmitterName(".pa") &&
                  !IsPopParticleEmitterName("par") && !IsPopParticleEmitterName("vent.par2") &&
                  !IsPopParticleEmitterName("vent_par"),
              "IsPopParticleEmitterName rejects short and non-suffix names");

        const std::array<float, 9U> player_basis{
            0.5F, 0.8660254F, 0.0F, -0.8660254F, 0.5F, 0.0F, 0.0F, 0.0F, 1.0F};
        const std::array<float, 9U> scaled_basis{
            -12.0F, 0.0F, 0.0F, 0.0F, -12.0F, 0.0F, 0.0F, 0.0F, 12.0F};
        const std::array<float, 9U> garbage_basis{
            1.0F, 1.0F, 1.0F, 1.0F, 1.0F, 1.0F, 1.0F, 1.0F, 1.0F};

        std::vector<std::byte> npc_body;
        AppendNpcRecordWithBasis(npc_body, 12U, kPopPlayerStartNpcId, "operative_start.skl",
                                 12.5F, -7.25F, 1.0F, player_basis);
        AppendNpcRecordWithBasis(npc_body, 12U, 0x0802U, "scaled_guard.skl", -4.0F, 9.0F, 0.5F,
                                 scaled_basis);
        AppendNpcRecord(npc_body, 12U, 0x0803U, "compact_guard.skl", 3.0F, 4.0F, 5.0F);
        AppendNpcRecordWithBasis(npc_body, 12U, 0x0804U, "garbage_tail.skl", 6.0F, 7.0F, 8.0F,
                                 garbage_basis);

        const auto pop = BuildSyntheticPop(npc_body, 4U, 0U, 0U);
        const auto decoded = DecodePopGameObjects(pop);
        Check(decoded.has_value() && decoded->npc_spawns.size() == 4U,
              "NPC records with and without valid basis_3x3 decode cleanly");
        if (decoded && decoded->npc_spawns.size() == 4U)
        {
            const auto& p0 = decoded->npc_spawns[0];
            Check(p0.id == kPopPlayerStartNpcId && p0.is_player_start && IsPopPlayerStartNpc(p0) &&
                      p0.has_basis_3x3 && p0.basis_3x3 == player_basis &&
                      p0.position == omega::asset::Float3IR{12.5F, -7.25F, 1.0F},
                  "0x0801U player-start NPC sets is_player_start, has_basis_3x3, and preserves 9 floats");

            const auto* primary = FindPrimaryPlayerStartNpc(*decoded);
            Check(primary == &decoded->npc_spawns[0],
                  "FindPrimaryPlayerStartNpc returns pointer to first finite 0x0801U NPC");

            const auto& g1 = decoded->npc_spawns[1];
            Check(g1.id == 0x0802U && !g1.is_player_start && !IsPopPlayerStartNpc(g1) &&
                      g1.has_basis_3x3 && g1.basis_3x3 == scaled_basis,
                  "scaled-orthogonal NPC basis_3x3 decodes with has_basis_3x3=true");

            const auto& g2 = decoded->npc_spawns[2];
            Check(g2.id == 0x0803U && !g2.is_player_start && !g2.has_basis_3x3 &&
                      g2.basis_3x3 == std::array<float, 9U>{},
                  "compact NPC record without 36-byte basis tail decodes with has_basis_3x3=false");

            const auto& g3 = decoded->npc_spawns[3];
            Check(g3.id == 0x0804U && !g3.is_player_start && !g3.has_basis_3x3 &&
                      g3.basis_3x3 == std::array<float, 9U>{} &&
                      g3.position == omega::asset::Float3IR{6.0F, 7.0F, 8.0F},
                  "non-orthogonal garbage tail fails soft with has_basis_3x3=false");
        }

        // Absent 0x0801U returns nullptr from FindPrimaryPlayerStartNpc.
        omega::retail::PopGameObjectsIR no_player_pop{};
        no_player_pop.npc_spawns.push_back(omega::retail::PopNpcSpawn{
            .id = 0x0802U,
            .model = "patrol_guard.skl",
            .position = {1.0F, 2.0F, 3.0F},
        });
        Check(FindPrimaryPlayerStartNpc(no_player_pop) == nullptr,
              "FindPrimaryPlayerStartNpc returns nullptr when no 0x0801U record is present");
    }

    if (failures != 0)
    {
        std::cerr << failures << " POP game-object decoder test(s) failed\n";
        return 1;
    }
    std::cout << "POP game-object decoder tests passed\n";
    return 0;
}
