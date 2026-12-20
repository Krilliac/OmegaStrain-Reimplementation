#include "omega/retail/sub_script_decoder.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::retail
{
namespace
{
using asset::DecodeError;
using asset::DecodeErrorCode;
using asset::DecodeLimits;

constexpr std::uint32_t kMaxTimestampMinutes = 999U;
constexpr std::uint32_t kMaxTimestampSeconds = 69U;
constexpr std::uint32_t kMaxTimestampFrames = 99U;

[[nodiscard]] DecodeError MakeError(
    const DecodeErrorCode code, std::string message,
    const std::optional<std::uint64_t> byte_offset = std::nullopt)
{
    return DecodeError{
        .code = code,
        .byte_offset = byte_offset,
        .message = std::move(message),
    };
}

[[nodiscard]] DecodeLimits TightenLimits(const DecodeLimits requested) noexcept
{
    const DecodeLimits ceiling{};
    return DecodeLimits{
        .maximum_input_bytes = std::min(requested.maximum_input_bytes, ceiling.maximum_input_bytes),
        .maximum_output_bytes =
            std::min(requested.maximum_output_bytes, ceiling.maximum_output_bytes),
        .maximum_scratch_bytes =
            std::min(requested.maximum_scratch_bytes, ceiling.maximum_scratch_bytes),
        .maximum_items = std::min(requested.maximum_items, ceiling.maximum_items),
        .maximum_string_bytes =
            std::min(requested.maximum_string_bytes, ceiling.maximum_string_bytes),
        .maximum_nesting_depth =
            std::min(requested.maximum_nesting_depth, ceiling.maximum_nesting_depth),
    };
}

[[nodiscard]] bool CheckedAdd(
    const std::uint64_t left, const std::uint64_t right, std::uint64_t& out) noexcept
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
        return false;
    out = left + right;
    return true;
}

[[nodiscard]] bool IsHorizontalWs(const unsigned char ch) noexcept
{
    return ch == ' ' || ch == '\t';
}

[[nodiscard]] std::string_view TrimHorizontalWs(std::string_view sv) noexcept
{
    while (!sv.empty() && IsHorizontalWs(static_cast<unsigned char>(sv.front())))
        sv.remove_prefix(1U);
    while (!sv.empty() && IsHorizontalWs(static_cast<unsigned char>(sv.back())))
        sv.remove_suffix(1U);
    return sv;
}

[[nodiscard]] bool ParseUnsignedField(
    const std::string_view field, const std::size_t min_digits, const std::size_t max_digits,
    const std::uint32_t max_value, std::uint32_t& out) noexcept
{
    if (field.size() < min_digits || field.size() > max_digits)
        return false;
    std::uint32_t value = 0U;
    for (const char ch : field)
    {
        if (ch < '0' || ch > '9')
            return false;
        value = value * 10U + static_cast<std::uint32_t>(ch - '0');
        if (value > max_value)
            return false;
    }
    out = value;
    return true;
}

[[nodiscard]] bool ParseTimestampMs(const std::string_view token, std::uint32_t& out_ms) noexcept
{
    const std::size_t first_colon = token.find(':');
    if (first_colon == std::string_view::npos)
        return false;
    const std::size_t second_colon = token.find(':', first_colon + 1U);
    if (second_colon == std::string_view::npos)
        return false;
    if (token.find(':', second_colon + 1U) != std::string_view::npos)
        return false;

    const std::string_view min_sv = token.substr(0U, first_colon);
    const std::string_view sec_sv = token.substr(first_colon + 1U, second_colon - first_colon - 1U);
    const std::string_view frm_sv = token.substr(second_colon + 1U);

    std::uint32_t minutes = 0U;
    std::uint32_t seconds = 0U;
    std::uint32_t frames = 0U;
    if (!ParseUnsignedField(min_sv, 1U, 3U, kMaxTimestampMinutes, minutes) ||
        !ParseUnsignedField(sec_sv, 1U, 3U, kMaxTimestampSeconds, seconds) ||
        !ParseUnsignedField(frm_sv, 1U, 2U, kMaxTimestampFrames, frames))
    {
        return false;
    }

    const std::uint64_t total_seconds =
        static_cast<std::uint64_t>(minutes) * 60ULL + static_cast<std::uint64_t>(seconds);
    const std::uint64_t total_ms =
        total_seconds * 1000ULL + (static_cast<std::uint64_t>(frames) * 1000ULL) / 60ULL;
    if (total_ms > std::numeric_limits<std::uint32_t>::max())
        return false;
    out_ms = static_cast<std::uint32_t>(total_ms);
    return true;
}

void AppendAsciiTransliterated(const unsigned char byte, std::string& out)
{
    if (byte >= 0x20U && byte <= 0x7EU)
    {
        out.push_back(static_cast<char>(byte));
        return;
    }
    if (byte == '\t')
    {
        out.push_back(' ');
        return;
    }
    switch (byte)
    {
    case 0x85U:
        out.append("...");
        return;
    case 0x8AU:
        out.push_back('S');
        return;
    case 0x8CU:
        out.append("OE");
        return;
    case 0x8EU:
        out.push_back('Z');
        return;
    case 0x91U:
    case 0x92U:
    case 0xB4U:
        out.push_back('\'');
        return;
    case 0x93U:
    case 0x94U:
    case 0xABU:
    case 0xBBU:
        out.push_back('"');
        return;
    case 0x95U:
    case 0x96U:
    case 0x97U:
        out.push_back('-');
        return;
    case 0x99U:
        out.append("TM");
        return;
    case 0x9AU:
        out.push_back('s');
        return;
    case 0x9CU:
        out.append("oe");
        return;
    case 0x9EU:
        out.push_back('z');
        return;
    case 0x9FU:
    case 0xDDU:
        out.push_back('Y');
        return;
    case 0xA0U:
        out.push_back(' ');
        return;
    case 0xA1U:
        out.push_back('!');
        return;
    case 0xBFU:
        out.push_back('?');
        return;
    case 0xC0U:
    case 0xC1U:
    case 0xC2U:
    case 0xC3U:
    case 0xC4U:
    case 0xC5U:
        out.push_back('A');
        return;
    case 0xC6U:
        out.append("AE");
        return;
    case 0xC7U:
        out.push_back('C');
        return;
    case 0xC8U:
    case 0xC9U:
    case 0xCAU:
    case 0xCBU:
        out.push_back('E');
        return;
    case 0xCCU:
    case 0xCDU:
    case 0xCEU:
    case 0xCFU:
        out.push_back('I');
        return;
    case 0xD0U:
        out.push_back('D');
        return;
    case 0xD1U:
        out.push_back('N');
        return;
    case 0xD2U:
    case 0xD3U:
    case 0xD4U:
    case 0xD5U:
    case 0xD6U:
    case 0xD8U:
        out.push_back('O');
        return;
    case 0xD9U:
    case 0xDAU:
    case 0xDBU:
    case 0xDCU:
        out.push_back('U');
        return;
    case 0xDFU:
        out.append("ss");
        return;
    case 0xE0U:
    case 0xE1U:
    case 0xE2U:
    case 0xE3U:
    case 0xE4U:
    case 0xE5U:
        out.push_back('a');
        return;
    case 0xE6U:
        out.append("ae");
        return;
    case 0xE7U:
        out.push_back('c');
        return;
    case 0xE8U:
    case 0xE9U:
    case 0xEAU:
    case 0xEBU:
        out.push_back('e');
        return;
    case 0xECU:
    case 0xEDU:
    case 0xEEU:
    case 0xEFU:
        out.push_back('i');
        return;
    case 0xF0U:
        out.push_back('d');
        return;
    case 0xF1U:
        out.push_back('n');
        return;
    case 0xF2U:
    case 0xF3U:
    case 0xF4U:
    case 0xF5U:
    case 0xF6U:
    case 0xF8U:
        out.push_back('o');
        return;
    case 0xF9U:
    case 0xFAU:
    case 0xFBU:
    case 0xFCU:
        out.push_back('u');
        return;
    case 0xFDU:
    case 0xFFU:
        out.push_back('y');
        return;
    default:
        return;
    }
}

[[nodiscard]] std::string SanitizeCp1252ToAscii(
    const std::string_view raw, const std::size_t max_bytes)
{
    std::string expanded;
    expanded.reserve(std::min<std::size_t>(raw.size(), max_bytes));
    for (const char ch : raw)
    {
        AppendAsciiTransliterated(static_cast<unsigned char>(ch), expanded);
    }

    std::string collapsed;
    collapsed.reserve(std::min<std::size_t>(expanded.size(), max_bytes));
    bool prev_space = true;
    for (const char ch : expanded)
    {
        if (ch == ' ')
        {
            if (!prev_space && collapsed.size() < max_bytes)
            {
                collapsed.push_back(' ');
                prev_space = true;
            }
        }
        else
        {
            if (collapsed.size() >= max_bytes)
                break;
            collapsed.push_back(ch);
            prev_space = false;
        }
    }
    while (!collapsed.empty() && collapsed.back() == ' ')
        collapsed.pop_back();
    return collapsed;
}

[[nodiscard]] std::vector<std::string_view> SplitTokens(const std::string_view line)
{
    std::vector<std::string_view> tokens;
    std::size_t i = 0U;
    while (i < line.size())
    {
        while (i < line.size() && IsHorizontalWs(static_cast<unsigned char>(line[i])))
            ++i;
        if (i >= line.size())
            break;
        const std::size_t start = i;
        while (i < line.size() && !IsHorizontalWs(static_cast<unsigned char>(line[i])))
            ++i;
        tokens.push_back(line.substr(start, i - start));
    }
    return tokens;
}

[[nodiscard]] bool IsIdentifierToken(const std::string_view token) noexcept
{
    if (token.empty() || token.size() > 32U)
        return false;
    const auto first = static_cast<unsigned char>(token.front());
    if (!((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || first == '_'))
        return false;
    for (const char ch : token)
    {
        const auto c = static_cast<unsigned char>(ch);
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-'))
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool IsUnsignedDigitsToken(const std::string_view token) noexcept
{
    if (token.empty() || token.size() > 10U)
        return false;
    for (const char ch : token)
    {
        if (ch < '0' || ch > '9')
            return false;
    }
    return true;
}

[[nodiscard]] bool IsDecimalFloatToken(const std::string_view token) noexcept
{
    if (token.empty() || token.size() > 16U)
        return false;
    std::size_t i = 0U;
    if (token[i] == '-' || token[i] == '+')
        ++i;
    if (i >= token.size())
        return false;
    bool has_digit = false;
    bool has_dot = false;
    for (; i < token.size(); ++i)
    {
        const char ch = token[i];
        if (ch >= '0' && ch <= '9')
        {
            has_digit = true;
        }
        else if (ch == '.' && !has_dot)
        {
            has_dot = true;
        }
        else
        {
            return false;
        }
    }
    return has_digit;
}

[[nodiscard]] bool IsPreambleMetadataLine(
    const std::string_view line, const std::vector<std::string_view>& tokens) noexcept
{
    if (tokens.size() < 2U || !IsIdentifierToken(tokens[0U]))
        return false;

    // Shape A: <ident> "<quoted-string>"
    const std::size_t rest_offset = static_cast<std::size_t>(tokens[1U].data() - line.data());
    const std::string_view rest = TrimHorizontalWs(line.substr(rest_offset));
    if (rest.size() >= 2U && rest.front() == '"' && rest.back() == '"')
        return true;

    // Shape B: <ident> <f0> <f1> <f2> <f3>
    if (tokens.size() == 5U && IsDecimalFloatToken(tokens[1U]) &&
        IsDecimalFloatToken(tokens[2U]) && IsDecimalFloatToken(tokens[3U]) &&
        IsDecimalFloatToken(tokens[4U]))
    {
        return true;
    }

    // Shape C: <ident> <uint>
    if (tokens.size() == 2U && IsUnsignedDigitsToken(tokens[1U]))
        return true;

    return false;
}
} // namespace

asset::DecodeResult<SubScriptIR> DecodeSubScript(
    const std::span<const std::byte> sub_bytes, const asset::DecodeLimits limits)
{
    const DecodeLimits active_limits = TightenLimits(limits);
    if (sub_bytes.size() > active_limits.maximum_input_bytes)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::LimitExceeded, ".SUB payload exceeds input byte limit"));
    }
    if (sub_bytes.empty())
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::Truncated, ".SUB payload is empty"));
    }

    // Locate trailing NUL sector padding; reject interior NULs or non-NUL bytes after NUL.
    std::size_t content_end = sub_bytes.size();
    for (std::size_t i = 0U; i < sub_bytes.size(); ++i)
    {
        if (sub_bytes[i] == std::byte{0})
        {
            content_end = i;
            break;
        }
    }
    for (std::size_t i = content_end; i < sub_bytes.size(); ++i)
    {
        if (sub_bytes[i] != std::byte{0})
        {
            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                ".SUB payload contains non-NUL byte after trailing NUL padding", i));
        }
    }
    if (content_end == 0U)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::Malformed, ".SUB payload contains only NUL bytes", 0U));
    }

    // Reject non-whitespace ASCII control bytes in active script text.
    for (std::size_t i = 0U; i < content_end; ++i)
    {
        const auto byte = std::to_integer<unsigned char>(sub_bytes[i]);
        if ((byte < 0x20U && byte != '\t' && byte != '\n' && byte != '\r') || byte == 0x7FU)
        {
            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                ".SUB payload contains disallowed ASCII control byte", i));
        }
    }

    const std::size_t max_cue_text =
        std::min<std::size_t>(kSubMaximumCueTextBytes, active_limits.maximum_string_bytes);
    const std::size_t max_speaker_tag =
        std::min<std::size_t>(kSubMaximumSpeakerTagBytes, active_limits.maximum_string_bytes);

    try
    {
        SubScriptIR result{};
        std::uint64_t output_bytes = sizeof(SubScriptIR);
        if (output_bytes > active_limits.maximum_output_bytes)
        {
            return std::unexpected(
                MakeError(DecodeErrorCode::LimitExceeded, ".SUB output exceeds output byte limit"));
        }

        std::optional<SubCueIR> active_cue;
        std::size_t active_body_lines = 0U;
        std::string active_body_joined;

        auto flush_active_cue = [&]() -> std::expected<void, DecodeError> {
            if (!active_cue)
                return {};
            active_cue->text = SanitizeCp1252ToAscii(active_body_joined, max_cue_text);
            const std::uint64_t cue_bytes =
                sizeof(SubCueIR) + active_cue->speaker_tag.size() + active_cue->text.size();
            if (!CheckedAdd(output_bytes, cue_bytes, output_bytes) ||
                output_bytes > active_limits.maximum_output_bytes)
            {
                return std::unexpected(MakeError(
                    DecodeErrorCode::LimitExceeded, ".SUB output exceeds output byte limit"));
            }
            if (result.cues.size() >= active_limits.maximum_items)
            {
                return std::unexpected(MakeError(
                    DecodeErrorCode::LimitExceeded, ".SUB cue count exceeds item limit"));
            }
            result.cues.push_back(std::move(*active_cue));
            active_cue.reset();
            active_body_lines = 0U;
            active_body_joined.clear();
            return {};
        };

        const auto* const raw_chars = reinterpret_cast<const char*>(sub_bytes.data());
        std::size_t line_start = 0U;
        if (content_end >= 3U && sub_bytes[0U] == std::byte{0xEF} &&
            sub_bytes[1U] == std::byte{0xBB} && sub_bytes[2U] == std::byte{0xBF})
        {
            line_start = 3U;
        }

        bool seen_header_marker = false;
        bool seen_first_cue = false;

        while (line_start < content_end)
        {
            std::size_t line_end = line_start;
            while (line_end < content_end && raw_chars[line_end] != '\n')
                ++line_end;
            const std::size_t next_line_start = (line_end < content_end) ? (line_end + 1U) : content_end;

            std::size_t trimmed_end = line_end;
            if (trimmed_end > line_start && raw_chars[trimmed_end - 1U] == '\r')
                --trimmed_end;

            const std::string_view raw_line(raw_chars + line_start, trimmed_end - line_start);
            const std::string_view line = TrimHorizontalWs(raw_line);

            if (line.empty())
            {
                // Blank lines may appear between cues or inside multi-line quoted cues; active
                // cues flush on `#`, `%`, the next timestamp header, or EOF.
            }
            else if (line.front() == '#')
            {
                if (const auto flushed = flush_active_cue(); !flushed)
                    return std::unexpected(flushed.error());
                seen_header_marker = true;
                if (result.comment_line_count == std::numeric_limits<std::uint32_t>::max())
                {
                    return std::unexpected(MakeError(DecodeErrorCode::LimitExceeded,
                        ".SUB comment line counter overflow", line_start));
                }
                ++result.comment_line_count;
            }
            else if (line.front() == '%')
            {
                if (const auto flushed = flush_active_cue(); !flushed)
                    return std::unexpected(flushed.error());
                seen_header_marker = true;
            }
            else
            {
                const std::vector<std::string_view> tokens = SplitTokens(line);
                std::uint32_t start_ms = 0U;
                std::uint32_t end_ms = 0U;
                const bool is_timestamp_header =
                    tokens.size() >= 2U && ParseTimestampMs(tokens[0U], start_ms) &&
                    ParseTimestampMs(tokens[1U], end_ms);

                if (is_timestamp_header)
                {
                    if (const auto flushed = flush_active_cue(); !flushed)
                        return std::unexpected(flushed.error());
                    seen_first_cue = true;

                    if (end_ms < start_ms)
                    {
                        return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                            ".SUB cue end timestamp precedes start timestamp", line_start));
                    }

                    // Accept up to two optional trailing tags: <start> <end> [tag1] [tag2]
                    // plus an optional inline quoted body starting at token 4 (ignoring any
                    // trailing inline `#` comment outside quotes).
                    std::size_t effective_tokens = tokens.size();
                    std::string_view inline_quoted_body;
                    if (tokens.size() > 4U && !tokens[4U].empty() && tokens[4U].front() == '"')
                    {
                        const std::size_t inline_offset =
                            static_cast<std::size_t>(tokens[4U].data() - line.data());
                        inline_quoted_body = TrimHorizontalWs(line.substr(inline_offset));
                        effective_tokens = 4U;
                    }
                    else
                    {
                        for (std::size_t ti = 2U; ti < tokens.size(); ++ti)
                        {
                            if (!tokens[ti].empty() && tokens[ti].front() == '#')
                            {
                                effective_tokens = ti;
                                break;
                            }
                        }
                        if (effective_tokens > 4U)
                        {
                            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                                ".SUB cue header has too many trailing tokens", line_start));
                        }
                    }

                    SubCueIR cue{};
                    cue.start_ms = start_ms;
                    cue.end_ms = end_ms;
                    if (effective_tokens >= 3U)
                    {
                        cue.speaker_tag = SanitizeCp1252ToAscii(tokens[2U], max_speaker_tag);
                    }
                    active_cue = std::move(cue);
                    active_body_lines = 0U;
                    active_body_joined.clear();
                    if (!inline_quoted_body.empty())
                    {
                        active_body_joined.append(inline_quoted_body);
                        active_body_lines = 1U;
                    }
                }
                else if (active_cue)
                {
                    if (active_body_lines >= kSubMaximumBodyLinesPerCue)
                    {
                        return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                            ".SUB cue exceeds maximum body line count", line_start));
                    }
                    if (!active_body_joined.empty())
                        active_body_joined.push_back(' ');
                    active_body_joined.append(line);
                    ++active_body_lines;
                }
                else if (!seen_first_cue && seen_header_marker &&
                         IsPreambleMetadataLine(line, tokens))
                {
                    // Skip structured 3-line preamble metadata between leading `#`/`%` markers.
                }
                else
                {
                    return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                        ".SUB non-comment line outside a cue is not a valid timestamp header",
                        line_start));
                }
            }

            line_start = next_line_start;
        }

        if (const auto flushed = flush_active_cue(); !flushed)
            return std::unexpected(flushed.error());

        if (result.cues.empty() && result.comment_line_count == 0U)
        {
            return std::unexpected(MakeError(DecodeErrorCode::Malformed,
                ".SUB payload contains no subtitle cues or comments"));
        }

        return result;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            MakeError(DecodeErrorCode::LimitExceeded, ".SUB output allocation failed"));
    }
}
} // namespace omega::retail
