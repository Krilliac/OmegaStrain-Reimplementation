#include "omega/frontend_presentation/ps2_to_pc_text_adapter.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace omega::frontend::presentation
{
namespace
{
[[nodiscard]] constexpr bool IsAsciiAlpha(const char ch) noexcept
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

[[nodiscard]] constexpr bool IsAsciiDigit(const char ch) noexcept
{
    return ch >= '0' && ch <= '9';
}

[[nodiscard]] constexpr bool IsAsciiAlphaNum(const char ch) noexcept
{
    return IsAsciiAlpha(ch) || IsAsciiDigit(ch);
}

[[nodiscard]] constexpr char ToLowerAscii(const char ch) noexcept
{
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

[[nodiscard]] constexpr char ToUpperAscii(const char ch) noexcept
{
    return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch;
}

[[nodiscard]] bool MatchCaseInsensitiveWithBoundaries(
    const std::string_view text, const std::size_t pos, const std::string_view pattern) noexcept
{
    if (pattern.empty() || pos + pattern.size() > text.size())
        return false;
    if (IsAsciiAlphaNum(pattern.front()) && pos > 0U && IsAsciiAlphaNum(text[pos - 1U]))
        return false;
    if (IsAsciiAlphaNum(pattern.back()) && pos + pattern.size() < text.size() &&
        IsAsciiAlphaNum(text[pos + pattern.size()]))
    {
        return false;
    }
    for (std::size_t i = 0U; i < pattern.size(); ++i)
    {
        if (ToLowerAscii(text[pos + i]) != pattern[i])
            return false;
    }
    return true;
}

enum class CaseStyle : std::uint8_t
{
    Verbatim = 0U,
    MatchSourceCase = 1U,
    Passthrough = 2U,
};

struct ReplacementRule
{
    std::string_view pattern; // lowercase ASCII
    std::string_view replacement;
    CaseStyle style = CaseStyle::MatchSourceCase;
};

void AppendBounded(std::string& out, const std::string_view chunk)
{
    if (out.size() >= kMaxPs2ToPcTextBytes || chunk.empty())
        return;
    const std::size_t avail = kMaxPs2ToPcTextBytes - out.size();
    out.append(chunk.substr(0U, std::min(avail, chunk.size())));
}

void AppendCaseMatched(std::string& out, const std::string_view matched_src,
                       const std::string_view replacement, const CaseStyle style)
{
    if (style == CaseStyle::Passthrough)
    {
        AppendBounded(out, matched_src);
        return;
    }
    if (style == CaseStyle::Verbatim)
    {
        AppendBounded(out, replacement);
        return;
    }

    // Inspect the leading clause (before any parenthetical suffix such as
    // "(for PlayStation 2)") so "MEMORY CARD (8MB) (for PlayStation 2)"
    // preserves its ALL-CAPS head while "Memory Card (PS2)" keeps Title Case.
    const std::size_t paren = matched_src.find('(');
    const std::string_view head =
        (paren != std::string_view::npos && paren > 0U) ? matched_src.substr(0U, paren) : matched_src;

    bool has_alpha = false;
    bool has_lower = false;
    bool has_upper = false;
    for (const char ch : head)
    {
        if (ch >= 'a' && ch <= 'z')
        {
            has_alpha = true;
            has_lower = true;
        }
        else if (ch >= 'A' && ch <= 'Z')
        {
            has_alpha = true;
            has_upper = true;
        }
    }

    if (has_alpha && has_upper && !has_lower)
    {
        for (const char ch : replacement)
        {
            if (out.size() >= kMaxPs2ToPcTextBytes)
                break;
            out.push_back(ToUpperAscii(ch));
        }
    }
    else if (has_alpha && has_lower && !has_upper)
    {
        for (const char ch : replacement)
        {
            if (out.size() >= kMaxPs2ToPcTextBytes)
                break;
            out.push_back(ToLowerAscii(ch));
        }
    }
    else
    {
        AppendBounded(out, replacement);
    }
}
} // namespace

std::string AdaptPs2TextForPc(const std::string_view input,
                              const PcTextAdaptationOptions& options)
{
    const std::string_view bounded =
        input.size() > kMaxPs2ToPcTextBytes ? input.substr(0U, kMaxPs2ToPcTextBytes) : input;
    if (bounded.empty())
        return {};

    // Longest-first order so compound phrases match before shorter substrings.
    // Passthrough guard keeps "Arrow Keys / D-Pad" idempotent across repeated calls.
    const std::array<ReplacementRule, 19U> rules{{
        {"memory card (8mb) (for playstation 2)", "PC Save", CaseStyle::MatchSourceCase},
        {"memory card (ps2)", "PC Save", CaseStyle::MatchSourceCase},
        {"memory card", "PC Save", CaseStyle::MatchSourceCase},
        {"analog controller (dualshock 2)", "Controller", CaseStyle::MatchSourceCase},
        {"dualshock 2", "Controller", CaseStyle::MatchSourceCase},
        {"playstation 2", "PC", CaseStyle::Verbatim},
        {"ps2", "PC", CaseStyle::Verbatim},
        {"arrow keys / d-pad", "", CaseStyle::Passthrough},
        {"directional buttons", "Arrow Keys / D-Pad", CaseStyle::MatchSourceCase},
        {"d-pad", "Arrow Keys / D-Pad", CaseStyle::MatchSourceCase},
        {"left analog stick", "WASD / Left Stick", CaseStyle::MatchSourceCase},
        {"right analog stick", "Mouse / Right Stick", CaseStyle::MatchSourceCase},
        {"start button", options.pause_label, CaseStyle::Verbatim},
        {"select button", options.map_label, CaseStyle::Verbatim},
        {"cross button", options.accept_label, CaseStyle::Verbatim},
        {"x button", options.accept_label, CaseStyle::Verbatim},
        {"triangle button", options.back_label, CaseStyle::Verbatim},
        {"square button", options.action_label, CaseStyle::Verbatim},
        {"circle button", options.crouch_label, CaseStyle::Verbatim},
    }};

    std::string out;
    out.reserve(bounded.size());
    std::size_t pos = 0U;
    while (pos < bounded.size() && out.size() < kMaxPs2ToPcTextBytes)
    {
        bool matched = false;
        for (const ReplacementRule& rule : rules)
        {
            if (MatchCaseInsensitiveWithBoundaries(bounded, pos, rule.pattern))
            {
                AppendCaseMatched(out, bounded.substr(pos, rule.pattern.size()),
                                  rule.replacement, rule.style);
                pos += rule.pattern.size();
                matched = true;
                break;
            }
        }
        if (!matched)
        {
            out.push_back(bounded[pos]);
            ++pos;
        }
    }

    // Exact standalone generic UI legend captions receive clean PC key hints
    // (only when no '(' is already present, guaranteeing strict idempotency
    // and leaving multi-word phrases like "SAVE GAME" or "SELECT AGENT" untouched).
    if (out.find('(') == std::string::npos)
    {
        auto is_ascii_ws = [](const char ch) noexcept {
            return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
        };
        std::size_t trim_begin = 0U;
        while (trim_begin < out.size() && is_ascii_ws(out[trim_begin]))
            ++trim_begin;
        std::size_t trim_end = out.size();
        while (trim_end > trim_begin && is_ascii_ws(out[trim_end - 1U]))
            --trim_end;
        const std::string_view trimmed(out.data() + trim_begin, trim_end - trim_begin);

        auto equals_ci = [](const std::string_view a, const std::string_view b) noexcept {
            if (a.size() != b.size())
                return false;
            for (std::size_t i = 0U; i < a.size(); ++i)
            {
                if (ToLowerAscii(a[i]) != b[i])
                    return false;
            }
            return true;
        };

        std::string_view short_label;
        std::string_view hint;
        if (equals_ci(trimmed, "navigate"))
        {
            short_label = "Nav";
            hint = "Keys";
        }
        else if (equals_ci(trimmed, "accept"))
        {
            short_label = "OK";
            hint = options.accept_label;
        }
        else if (equals_ci(trimmed, "select"))
        {
            short_label = "Use";
            hint = options.accept_label;
        }
        else if (equals_ci(trimmed, "previous"))
        {
            short_label = "Back";
            hint = options.back_label;
        }
        else if (equals_ci(trimmed, "save"))
        {
            short_label = "Save";
            hint = options.action_label;
        }
        else if (equals_ci(trimmed, "modify"))
        {
            hint = "Q/E";
        }
        else if (equals_ci(trimmed, "rotate"))
        {
            hint = "A/D";
        }

        if (!hint.empty())
        {
            const std::string prefix = out.substr(0U, trim_begin);
            const std::string suffix = out.substr(trim_end);
            out.clear();
            AppendBounded(out, prefix);
            if (!short_label.empty())
            {
                AppendBounded(out, short_label);
                AppendBounded(out, " (");
            }
            else
            {
                AppendBounded(out, "(");
            }
            AppendBounded(out, hint);
            AppendBounded(out, ")");
            AppendBounded(out, suffix);
        }
    }
    return out;
}
} // namespace omega::frontend::presentation
