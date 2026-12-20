#pragma once

#include "sdl_input_service.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace omega::app
{
struct AgentName
{
    std::array<char, 24U> bytes{};
    std::size_t size = 0U;
    [[nodiscard]] std::string_view View() const noexcept { return {bytes.data(), size}; }
    void Assign(const std::string_view text) noexcept
    {
        size = text.copy(bytes.data(), bytes.size());
    }
    bool operator==(const AgentName&) const = default;
};

struct AgentNameEditor
{
    static constexpr std::string_view keys = "ABCDEFGHIJ"
                                             "KLMNOPQRST"
                                             "UVWXYZ0123"
                                             "456789-_. ";
    static constexpr std::size_t columns = 10U;
    AgentName accepted{};
    AgentName draft{};
    std::size_t cursor = 0U;
    bool open = false;

    bool operator==(const AgentNameEditor&) const = default;

    void Begin() noexcept
    {
        draft = accepted;
        cursor = 0U;
        open = true;
    }

    void Apply(const AgentNameInput& input) noexcept
    {
        for (std::size_t i = 0; open && i < input.count && i < input.events.size(); ++i)
        {
            const auto event = input.events[i];
            switch (event.action)
            {
            case NameAction::Left:
                cursor = cursor / columns * columns + (cursor + columns - 1U) % columns;
                break;
            case NameAction::Right:
                cursor = cursor / columns * columns + (cursor + 1U) % columns;
                break;
            case NameAction::Up:
                cursor = (cursor + keys.size() - columns) % keys.size();
                break;
            case NameAction::Down:
                cursor = (cursor + columns) % keys.size();
                break;
            case NameAction::Insert:
            case NameAction::Type:
            {
                char c = event.action == NameAction::Insert ? keys[cursor] : event.character;
                if (c >= 'a' && c <= 'z')
                    c = static_cast<char>(c - 'a' + 'A');
                if (draft.size < draft.bytes.size() && keys.find(c) != std::string_view::npos &&
                    (draft.size != 0U || c != ' '))
                    draft.bytes[draft.size++] = c;
                break;
            }
            case NameAction::Erase:
                if (draft.size != 0U)
                    draft.bytes[--draft.size] = 0;
                break;
            case NameAction::Confirm:
                while (draft.size && draft.bytes[draft.size - 1U] == ' ')
                    draft.bytes[--draft.size] = 0;
                accepted = draft;
                open = false;
                break;
            case NameAction::Cancel:
                draft = accepted;
                open = false;
                break;
            }
        }
    }
};
} // namespace omega::app
