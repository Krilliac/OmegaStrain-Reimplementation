#pragma once

#include "front_end.h"

namespace omega::app
{
enum class PcAgentPage { Profiles, Characters, Confirm, Unavailable };

// Owned value snapshot; copy/move preserve independent IDs and label cells.
// No thread affinity; callers synchronize mutation of shared instances.
struct PcAgentMenu
{
    PcAgentPage page = PcAgentPage::Profiles;
    std::uint32_t profile_slot = 0U;
    std::uint32_t character_slot = 0U;
    std::optional<profiles::ProfileId> owner{};
    FrontEndCharacterStartupModel characters{};
    // Set by the app only after validating this character's stored checkpoint.
    std::optional<FrontEndLabel> resume_level{};

    friend constexpr bool operator==(const PcAgentMenu &, const PcAgentMenu &) noexcept = default;
};

// Owned fixed rows, with ordinary independent value copy/move semantics.
// No thread affinity. Label borrows this object's storage until mutation or
// destruction; no string view is stored or transferred during copy/move.
struct PcAgentRows
{
    std::uint32_t count = 0U;
    std::array<std::array<char, 32U>, 3U> cells{};
    std::array<std::uint8_t, 3U> lengths{};

    [[nodiscard]] std::string_view Label(const std::size_t index) const noexcept
    {
        if (count > cells.size() || index >= count || index >= cells.size() ||
            lengths[index] > cells[index].size())
            return {};
        return {cells[index].data(), lengths[index]};
    }
};

// [any thread; reentrant] Borrows immutable snapshots only for this call and
// returns owned rows. No allocation, I/O, logging, or identity assignment.
// Bounded scalar scans touch at most six 24-cell labels and an eight-cell level;
// no SIMD assumptions. Resume validation adds no allocation or external lookup.
// Concurrent input mutation requires caller synchronization. All indices and
// lengths are checked before access, including malformed externally built data.
[[nodiscard]] inline PcAgentRows ProjectPcAgentRows(
    const PcAgentMenu &menu, const FrontEndStartupModel &profiles) noexcept
{
    PcAgentRows rows{};
    const auto valid = [](const auto &entries, const std::size_t total,
                          const std::size_t visible, const std::size_t maximum) noexcept
    {
        const auto expected = total < entries.size() ? total : entries.size();
        if (total > maximum || visible != expected)
            return false;
        for (std::size_t i = 0U; i < visible; ++i)
        {
            const auto &entry = entries[i];
            if (!entry.id || entry.label.length == 0U || entry.label.length > entry.label.cells.size())
                return false;
            if (i != 0U && !(*entries[i - 1U].id < *entry.id))
                return false;
            for (std::size_t j = 0U; j < entry.label.length; ++j)
            {
                const auto cell = static_cast<unsigned char>(entry.label.cells[j]);
                if (cell < 0x20U || cell > 0x7eU)
                    return false;
            }
        }
        return true;
    };
    // The only prefixes passed here are fixed literals no longer than 15 cells.
    // Reserve ellipsis cells before copying, so all output remains in bounds.
    const auto append = [&rows](const std::string_view prefix, const FrontEndLabel *label = nullptr) noexcept
    {
        auto &row = rows.cells[rows.count];
        std::size_t length = 0U;
        for (const char cell : prefix)
            row[length++] = cell;
        if (label != nullptr)
        {
            const bool ellipsis = label->truncated || length + label->length > row.size();
            const auto available = row.size() - length - (ellipsis ? 3U : 0U);
            const auto copied = label->length < available ? label->length : available;
            for (std::size_t i = 0U; i < copied; ++i)
                row[length++] = label->cells[i];
            if (ellipsis)
                for (std::size_t i = 0U; i < 3U; ++i)
                    row[length++] = '.';
        }
        rows.lengths[rows.count++] = static_cast<std::uint8_t>(length);
    };

    if (menu.page == PcAgentPage::Unavailable)
    {
        append("ERROR - BACK");
        return rows;
    }
    if (menu.resume_level)
    {
        const auto &level = *menu.resume_level;
        if (menu.page != PcAgentPage::Confirm || level.truncated || level.length == 0U ||
            level.length > 8U || level.length > level.cells.size())
            return {};
        for (std::size_t i = 0U; i < level.length; ++i)
        {
            const auto cell = static_cast<unsigned char>(level.cells[i]);
            if (!((cell >= 0x41U && cell <= 0x5aU) || (cell >= 0x30U && cell <= 0x39U)))
                return {};
        }
    }
    if (!valid(profiles.profiles, profiles.total_profiles, profiles.visible_profiles, kFrontEndMaximumProfiles))
        return {};
    if (menu.page == PcAgentPage::Profiles)
    {
        constexpr std::array<std::string_view, 3U> prefixes{"PC 1 ", "PC 2 ", "PC 3 "};
        for (std::size_t i = 0U; i < profiles.visible_profiles; ++i)
            append(prefixes[i], &profiles.profiles[i].label);
        if (profiles.total_profiles == 0U)
            append("PC CREATE AGENT");
        return rows;
    }
    if (menu.page != PcAgentPage::Characters && menu.page != PcAgentPage::Confirm)
        return {};
    const auto &characters = menu.characters;
    if (!valid(characters.characters, characters.total_characters, characters.visible_characters,
               kFrontEndMaximumCharacters))
        return {};

    const bool empty_profile = profiles.total_profiles == 0U && menu.profile_slot == 0U && !menu.owner &&
                               characters.total_characters == 0U;
    const bool selected_owner = menu.profile_slot < profiles.visible_profiles && menu.owner &&
                               profiles.profiles[menu.profile_slot].id == menu.owner;
    if (menu.page == PcAgentPage::Characters)
    {
        if (!selected_owner)
            return {};
        constexpr std::array<std::string_view, 3U> prefixes{"AGENT 1 ", "AGENT 2 ", "AGENT 3 "};
        for (std::size_t i = 0U; i < characters.visible_characters; ++i)
            append(prefixes[i], &characters.characters[i].label);
        if (characters.total_characters == 0U)
            append("PC CREATE AGENT");
        return rows;
    }
    if ((empty_profile || (selected_owner && characters.total_characters == 0U)) && menu.character_slot == 0U)
    {
        if (menu.resume_level)
            return {};
        append("BACK");
        append("CREATE AND PLAY");
        return rows;
    }
    if (!selected_owner || menu.character_slot >= characters.visible_characters)
        return {};
    append("BACK");
    append("PLAY ", &characters.characters[menu.character_slot].label);
    if (menu.resume_level)
        append("CONTINUE ", &*menu.resume_level);
    return rows;
}
} // namespace omega::app
