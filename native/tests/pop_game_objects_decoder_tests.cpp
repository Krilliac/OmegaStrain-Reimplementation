#include "omega/retail/pop_game_objects_decoder.h"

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

    if (failures != 0)
    {
        std::cerr << failures << " POP game-object decoder test(s) failed\n";
        return 1;
    }
    std::cout << "POP game-object decoder tests passed\n";
    return 0;
}
