#include "omega/content/game_data_service.h"
#include "omega/retail/gun_rig_decoder.h"
#include "omega/retail/sub_script_decoder.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
using namespace omega;
using omega::asset::DecodeErrorCode;
using omega::asset::DecodeLimits;
using omega::retail::DecodeGunRig;
using omega::retail::DecodeSubScript;

int g_failures = 0;

void Expect(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << "\n";
        ++g_failures;
    }
}

void AppendU32(std::vector<std::byte>& out, const std::uint32_t v)
{
    out.push_back(static_cast<std::byte>(v & 0xFFU));
    out.push_back(static_cast<std::byte>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<std::byte>((v >> 24U) & 0xFFU));
}

void AppendF32(std::vector<std::byte>& out, const float v)
{
    AppendU32(out, std::bit_cast<std::uint32_t>(v));
}

void WriteF32At(std::vector<std::byte>& buf, const std::size_t offset, const float v)
{
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(v);
    buf[offset + 0U] = static_cast<std::byte>(bits & 0xFFU);
    buf[offset + 1U] = static_cast<std::byte>((bits >> 8U) & 0xFFU);
    buf[offset + 2U] = static_cast<std::byte>((bits >> 16U) & 0xFFU);
    buf[offset + 3U] = static_cast<std::byte>((bits >> 24U) & 0xFFU);
}

void WriteU32At(std::vector<std::byte>& buf, const std::size_t offset, const std::uint32_t v)
{
    buf[offset + 0U] = static_cast<std::byte>(v & 0xFFU);
    buf[offset + 1U] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    buf[offset + 2U] = static_cast<std::byte>((v >> 16U) & 0xFFU);
    buf[offset + 3U] = static_cast<std::byte>((v >> 24U) & 0xFFU);
}

std::vector<std::byte> MakeSyntheticGun(
    const std::uint32_t joint_count, const std::uint32_t terminal_index)
{
    std::vector<std::byte> buf;
    buf.reserve(static_cast<std::size_t>(joint_count) * 32U + 16U);
    for (std::uint32_t i = 0U; i < joint_count; ++i)
    {
        // Slightly rotated unit quaternion for odd joints, identity with -0.0f for even joints.
        if ((i % 2U) == 0U)
        {
            AppendF32(buf, -0.0F);
            AppendF32(buf, 0.0F);
            AppendF32(buf, 0.0F);
            AppendF32(buf, 1.0F);
        }
        else
        {
            AppendF32(buf, 0.0F);
            AppendF32(buf, 0.70710678F);
            AppendF32(buf, 0.0F);
            AppendF32(buf, 0.70710678F);
        }
        AppendF32(buf, static_cast<float>(i) * 0.25F);
        AppendF32(buf, -0.0F);
        AppendF32(buf, -static_cast<float>(i) * 0.1F);
        AppendU32(buf, i == 0U ? 0U : (i - 1U));
    }
    // 16-byte trailer: [0.0f, -0.0f, 0.0f, terminal_index]
    AppendF32(buf, 0.0F);
    AppendF32(buf, -0.0F);
    AppendF32(buf, 0.0F);
    AppendU32(buf, terminal_index);
    return buf;
}

std::vector<std::byte> BytesFromString(
    const std::string_view text, const std::size_t pad_to_bytes = 0U)
{
    std::vector<std::byte> out;
    out.reserve(std::max(text.size(), pad_to_bytes));
    for (const char ch : text)
        out.push_back(static_cast<std::byte>(static_cast<unsigned char>(ch)));
    while (out.size() < pad_to_bytes)
        out.push_back(std::byte{0});
    return out;
}

void TestGunRigDecoder()
{
    // Valid 368-byte (11*32 + 16) rig
    {
        const auto gun368 = MakeSyntheticGun(11U, 6U);
        Expect(gun368.size() == 368U, "368B synthetic .GUN size");
        const auto res = DecodeGunRig(gun368);
        Expect(res.has_value(), "368B .GUN decodes");
        if (res)
        {
            Expect(res->joints.size() == 11U, "368B .GUN has 11 joints");
            Expect(res->terminal_index == 6U, "368B .GUN terminal_index == 6");
            Expect(res->joints[0].rotation_xyzw[3] == 1.0F, "joint 0 identity w == 1");
            Expect(!std::signbit(res->joints[0].rotation_xyzw[0]), "joint 0 -0.0f canonicalized");
            Expect(!std::signbit(res->joints[0].offset.y), "joint 0 offset -0.0f canonicalized");
            Expect(res->joints[5].parent_index == 4U, "joint 5 parent == 4");
        }
    }

    // Valid 400-byte (12*32 + 16) rig
    {
        const auto gun400 = MakeSyntheticGun(12U, 7U);
        Expect(gun400.size() == 400U, "400B synthetic .GUN size");
        const auto res = DecodeGunRig(gun400);
        Expect(res.has_value(), "400B .GUN decodes");
        if (res)
        {
            Expect(res->joints.size() == 12U, "400B .GUN has 12 joints");
            Expect(res->terminal_index == 7U, "400B .GUN terminal_index == 7");
        }
    }

    // Truncated (< 48B) and empty
    {
        const std::vector<std::byte> empty;
        const auto r0 = DecodeGunRig(empty);
        Expect(!r0 && r0.error().code == DecodeErrorCode::Truncated,
            "empty .GUN -> Truncated");

        const std::vector<std::byte> short_buf(32U, std::byte{0});
        const auto r1 = DecodeGunRig(short_buf);
        Expect(!r1 && r1.error().code == DecodeErrorCode::Truncated,
            "32B .GUN -> Truncated");
    }

    // Unaligned sizes
    {
        auto bad_align = MakeSyntheticGun(11U, 6U);
        bad_align.push_back(std::byte{0});
        const auto r = DecodeGunRig(bad_align);
        Expect(!r && r.error().code == DecodeErrorCode::Malformed,
            "369B .GUN -> Malformed");

        auto bad_16 = MakeSyntheticGun(11U, 6U);
        bad_16.resize(368U - 16U);
        const auto r2 = DecodeGunRig(bad_16);
        Expect(!r2 && r2.error().code == DecodeErrorCode::Malformed,
            "352B .GUN -> Malformed");
    }

    // Joint count > 64
    {
        const auto too_many = MakeSyntheticGun(65U, 0U);
        const auto r = DecodeGunRig(too_many);
        Expect(!r && r.error().code == DecodeErrorCode::Malformed,
            "65-joint .GUN -> Malformed");
    }

    // Bad quaternion norm (0.5 and 1.5 and zero)
    {
        auto bad_q = MakeSyntheticGun(11U, 6U);
        WriteF32At(bad_q, 32U * 2U + 0U, 0.0F);
        WriteF32At(bad_q, 32U * 2U + 4U, 0.0F);
        WriteF32At(bad_q, 32U * 2U + 8U, 0.0F);
        WriteF32At(bad_q, 32U * 2U + 12U, 0.5F);
        const auto r = DecodeGunRig(bad_q);
        Expect(!r && r.error().code == DecodeErrorCode::Malformed,
            "norm 0.5 quat -> Malformed");

        WriteF32At(bad_q, 32U * 2U + 12U, 1.5F);
        const auto r2 = DecodeGunRig(bad_q);
        Expect(!r2 && r2.error().code == DecodeErrorCode::Malformed,
            "norm 1.5 quat -> Malformed");

        WriteF32At(bad_q, 32U * 2U + 12U, std::numeric_limits<float>::quiet_NaN());
        const auto r3 = DecodeGunRig(bad_q);
        Expect(!r3 && r3.error().code == DecodeErrorCode::Malformed,
            "NaN quat -> Malformed");
    }

    // Non-finite offset
    {
        auto bad_off = MakeSyntheticGun(11U, 6U);
        WriteF32At(bad_off, 32U * 3U + 16U, std::numeric_limits<float>::infinity());
        const auto r = DecodeGunRig(bad_off);
        Expect(!r && r.error().code == DecodeErrorCode::Malformed,
            "Inf offset -> Malformed");
    }

    // Out-of-range parent index
    {
        auto bad_parent = MakeSyntheticGun(11U, 6U);
        WriteU32At(bad_parent, 32U * 4U + 28U, 11U);
        const auto r = DecodeGunRig(bad_parent);
        Expect(!r && r.error().code == DecodeErrorCode::Malformed,
            "parent_index == N -> Malformed");
    }

    // Non-zero trailer float and out-of-range terminal_index
    {
        auto bad_trailer = MakeSyntheticGun(11U, 6U);
        WriteF32At(bad_trailer, 11U * 32U + 4U, 1.0F);
        const auto r = DecodeGunRig(bad_trailer);
        Expect(!r && r.error().code == DecodeErrorCode::Malformed,
            "non-zero trailer float -> Malformed");

        auto bad_term = MakeSyntheticGun(11U, 11U);
        const auto r2 = DecodeGunRig(bad_term);
        Expect(!r2 && r2.error().code == DecodeErrorCode::Malformed,
            "terminal_index == N -> Malformed");
    }

    // Tight DecodeLimits
    {
        const auto gun368 = MakeSyntheticGun(11U, 6U);

        DecodeLimits lim_in{};
        lim_in.maximum_input_bytes = 100U;
        const auto r_in = DecodeGunRig(gun368, lim_in);
        Expect(!r_in && r_in.error().code == DecodeErrorCode::LimitExceeded,
            ".GUN input limit exceeded");

        DecodeLimits lim_items{};
        lim_items.maximum_items = 5U;
        const auto r_items = DecodeGunRig(gun368, lim_items);
        Expect(!r_items && r_items.error().code == DecodeErrorCode::LimitExceeded,
            ".GUN item limit exceeded");

        DecodeLimits lim_out{};
        lim_out.maximum_output_bytes = 64U;
        const auto r_out = DecodeGunRig(gun368, lim_out);
        Expect(!r_out && r_out.error().code == DecodeErrorCode::LimitExceeded,
            ".GUN output limit exceeded");
    }

    // ComputeGunRigBarrelSpan
    {
        using omega::retail::ComputeGunRigBarrelSpan;
        using omega::retail::GunRigIR;
        using omega::retail::GunRigJointIR;

        Expect(ComputeGunRigBarrelSpan(GunRigIR{}) == 0.0F,
            "empty GunRigIR barrel span == 0.0F");

        GunRigIR single{};
        single.joints.push_back(GunRigJointIR{
            .rotation_xyzw = {0.0F, 0.0F, 0.0F, 1.0F},
            .offset = {1.5F, 0.0F, 0.0F},
            .parent_index = 0U,
        });
        Expect(std::fabs(ComputeGunRigBarrelSpan(single) - 1.5F) < 1.0e-5F,
            "1-joint GunRigIR barrel span equals offset norm");

        GunRigIR two_pt{};
        two_pt.joints.push_back(GunRigJointIR{
            .rotation_xyzw = {0.0F, 0.0F, 0.0F, 1.0F},
            .offset = {-0.2F, 1.0F, 0.0F},
            .parent_index = 0U,
        });
        two_pt.joints.push_back(GunRigJointIR{
            .rotation_xyzw = {0.0F, 0.0F, 0.0F, 1.0F},
            .offset = {1.0F, 2.6F, 0.0F},
            .parent_index = 0U,
        });
        // dx = 1.2, dy = 1.6, dz = 0 -> sqrt(1.44 + 2.56) = 2.0
        Expect(std::fabs(ComputeGunRigBarrelSpan(two_pt) - 2.0F) < 1.0e-5F,
            "multi-joint GunRigIR barrel span equals 3D bounding-box diagonal");

        GunRigIR non_finite = two_pt;
        non_finite.joints[1].offset.z = std::numeric_limits<float>::quiet_NaN();
        Expect(ComputeGunRigBarrelSpan(non_finite) == 0.0F,
            "non-finite GunRigIR joint offset yields 0.0F barrel span");
    }
}

void TestSubScriptDecoder()
{
    // Valid multi-cue CRLF script with comments, tags, CP1252 bytes, empty cue, and 2048B NUL pad
    {
        std::string script =
            "# Subtitle header comment\r\n"
            "# Second comment line\r\n"
            "\r\n"
            "0:01:30 0:04:00 AGENT_A RADIO\r\n"
            "Move to the\x97" "relay tower,\r\n"
            "it\x92" "s \x93" "clear\x94 for now\x85\r\n"
            "\r\n"
            "01:62:70 02:05:00 BRIEF\r\n"
            "Caf\xE9 briefing: Se\xF1or ready.\r\n"
            "\r\n"
            "02:10:00 02:12:00 SILENT_CUE\r\n"
            "\r\n"
            "02:15:00 02:20:00\r\n"
            "Line one\r\n"
            "Line two\r\n"
            "Line three\r\n"
            "Line four\r\n";

        const auto bytes = BytesFromString(script, 2048U);
        Expect(bytes.size() == 2048U, ".SUB sector-padded size == 2048");
        const auto res = DecodeSubScript(bytes);
        Expect(res.has_value(), "valid multi-cue .SUB decodes");
        if (res)
        {
            Expect(res->comment_line_count == 2U, ".SUB comment_line_count == 2");
            Expect(res->cues.size() == 4U, ".SUB cue count == 4");
            if (res->cues.size() == 4U)
            {
                Expect(res->cues[0].start_ms == 1500U, "cue 0 start_ms == 1500");
                Expect(res->cues[0].end_ms == 4000U, "cue 0 end_ms == 4000");
                Expect(res->cues[0].speaker_tag == "AGENT_A", "cue 0 speaker_tag == AGENT_A");
                Expect(res->cues[0].text == "Move to the-relay tower, it's \"clear\" for now...",
                    "cue 0 CP1252 sanitized and joined");

                // 01:62:70 -> (1*60 + 62)*1000 + (70*1000)/60 = 122000 + 1166 = 123166
                Expect(res->cues[1].start_ms == 123166U, "cue 1 extended SS=62 FF=70 timestamp");
                Expect(res->cues[1].end_ms == 125000U, "cue 1 end_ms == 125000");
                Expect(res->cues[1].speaker_tag == "BRIEF", "cue 1 speaker_tag == BRIEF");
                Expect(res->cues[1].text == "Cafe briefing: Senor ready.",
                    "cue 1 Latin-1 accented transliteration");

                Expect(res->cues[2].speaker_tag == "SILENT_CUE", "cue 2 speaker_tag");
                Expect(res->cues[2].text.empty(), "cue 2 empty body allowed");

                Expect(res->cues[3].speaker_tag.empty(), "cue 3 untagged");
                Expect(res->cues[3].text == "Line one Line two Line three Line four",
                    "cue 3 four body lines joined");
            }
        }
    }

    // Valid LF-only script + 192B text truncation cap
    {
        std::string long_body(250U, 'A');
        const std::string script = "0:00:00 0:05:00\n" + long_body + "\n";
        const auto res = DecodeSubScript(BytesFromString(script));
        Expect(res.has_value(), "LF-only long-body .SUB decodes");
        if (res && res->cues.size() == 1U)
        {
            Expect(res->cues[0].text.size() == retail::kSubMaximumCueTextBytes,
                "long cue body capped to 192 bytes");
        }
    }

    // Valid UTF-8 BOM + % directives + 3-line structured preamble + 3-digit seconds +
    // inline quoted body + blank line inside multi-line quoted cue
    {
        const std::string script =
            "\xEF\xBB\xBF#TAG\r\n"
            "#----\r\n"
            "%HDR\r\n"
            "\r\n"
            "FILE \"synthetic_track.vag\"\r\n"
            "RECT 0.10 0.20 0.80 0.90\r\n"
            "RATE 30\r\n"
            "\r\n"
            "%BODY\r\n"
            "0:015:00 0:024:30 TAG1 TAG2 \"Inline quoted subtitle text\"\r\n"
            "\r\n"
            "%SEC 2\r\n"
            "0:029:00 0:035:00 SPK FLAG\r\n"
            "\"First quoted line\"\r\n"
            "\r\n"
            "\"Second quoted line after blank\"\r\n";

        const auto res = DecodeSubScript(BytesFromString(script, 2048U));
        Expect(res.has_value(), "BOM + % directives + preamble + inline/blank-split .SUB decodes");
        if (res)
        {
            Expect(res->comment_line_count == 2U, "BOM preamble comment_line_count == 2");
            Expect(res->cues.size() == 2U, "BOM preamble script cue count == 2");
            if (res->cues.size() == 2U)
            {
                Expect(res->cues[0].start_ms == 15000U, "3-digit seconds 0:015:00 -> 15000ms");
                Expect(res->cues[0].end_ms == 24500U, "3-digit seconds 0:024:30 -> 24500ms");
                Expect(res->cues[0].speaker_tag == "TAG1", "inline cue speaker_tag == TAG1");
                Expect(res->cues[0].text == "\"Inline quoted subtitle text\"",
                    "inline quoted body captured");
                Expect(res->cues[1].start_ms == 29000U, "3-digit seconds 0:029:00 -> 29000ms");
                Expect(res->cues[1].text ==
                           "\"First quoted line\" \"Second quoted line after blank\"",
                    "blank-separated multi-line cue joined");
            }
        }
    }

    // Empty & all-NUL inputs
    {
        const std::vector<std::byte> empty;
        const auto r0 = DecodeSubScript(empty);
        Expect(!r0 && r0.error().code == DecodeErrorCode::Truncated,
            "empty .SUB -> Truncated");

        const std::vector<std::byte> zeros(64U, std::byte{0});
        const auto r1 = DecodeSubScript(zeros);
        Expect(!r1 && r1.error().code == DecodeErrorCode::Malformed,
            "all-NUL .SUB -> Malformed");
    }

    // Interior NUL rejection
    {
        auto bytes = BytesFromString("0:00:00 0:02:00\nHello\n", 128U);
        bytes[100U] = std::byte{'X'};
        const auto r = DecodeSubScript(bytes);
        Expect(!r && r.error().code == DecodeErrorCode::Malformed,
            "non-NUL after trailing NUL -> Malformed");
    }

    // Disallowed control byte rejection
    {
        const auto bytes = BytesFromString("0:00:00 0:02:00\nBad\x07" "Bell\n");
        const auto r = DecodeSubScript(bytes);
        Expect(!r && r.error().code == DecodeErrorCode::Malformed,
            "ASCII BEL control byte -> Malformed");
    }

    // Inverted timestamp interval (end < start)
    {
        const auto bytes = BytesFromString("0:10:00 0:05:00\nInverted\n");
        const auto r = DecodeSubScript(bytes);
        Expect(!r && r.error().code == DecodeErrorCode::Malformed,
            "end_ms < start_ms -> Malformed");
    }

    // Malformed timestamp / orphan body line
    {
        const auto r1 = DecodeSubScript(BytesFromString("0:99:00 1:00:00\nBad sec\n"));
        Expect(!r1 && r1.error().code == DecodeErrorCode::Malformed,
            "seconds 99 -> Malformed");

        const auto r2 = DecodeSubScript(BytesFromString("Orphan text without timestamp\n"));
        Expect(!r2 && r2.error().code == DecodeErrorCode::Malformed,
            "orphan line outside cue -> Malformed");
    }

    // Too many body lines (> 4)
    {
        const auto r = DecodeSubScript(
            BytesFromString("0:00:00 0:05:00\nL1\nL2\nL3\nL4\nL5\n"));
        Expect(!r && r.error().code == DecodeErrorCode::Malformed,
            "5 body lines -> Malformed");
    }

    // Tight DecodeLimits
    {
        const auto bytes = BytesFromString("0:00:00 0:01:00\nOne\n\n0:02:00 0:03:00\nTwo\n");

        DecodeLimits lim_in{};
        lim_in.maximum_input_bytes = 8U;
        const auto r_in = DecodeSubScript(bytes, lim_in);
        Expect(!r_in && r_in.error().code == DecodeErrorCode::LimitExceeded,
            ".SUB input limit exceeded");

        DecodeLimits lim_items{};
        lim_items.maximum_items = 1U;
        const auto r_items = DecodeSubScript(bytes, lim_items);
        Expect(!r_items && r_items.error().code == DecodeErrorCode::LimitExceeded,
            ".SUB cue item limit exceeded");

        DecodeLimits lim_out{};
        lim_out.maximum_output_bytes = 16U;
        const auto r_out = DecodeSubScript(bytes, lim_out);
        Expect(!r_out && r_out.error().code == DecodeErrorCode::LimitExceeded,
            ".SUB output byte limit exceeded");
    }
}

void TestGameDataServiceSubtitleAndWeaponBoundary()
{
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / "openomega_gun_sub_service_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    struct CleanupGuard
    {
        std::filesystem::path path;
        ~CleanupGuard()
        {
            std::error_code cleanup_ec;
            std::filesystem::remove_all(path, cleanup_ec);
        }
    } guard{root};

    auto write_text = [](const std::filesystem::path& p, const std::string_view text) -> bool {
        std::error_code dir_ec;
        std::filesystem::create_directories(p.parent_path(), dir_ec);
        std::ofstream f(p, std::ios::binary);
        if (!f)
            return false;
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
        return static_cast<bool>(f);
    };

    const bool wrote =
        write_text(root / "SYSTEM.CNF",
            "BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n") &&
        write_text(root / "SCUS_972.64", "synthetic") &&
        write_text(root / "GAMEDATA" / "TST0" / "TST0.SUB",
            "# Test level subtitle\r\n0:01:00 0:04:00 HQ\r\nSecure the perimeter.\r\n\r\n"
            "0:05:00 0:08:00 HQ\r\nProceed to extraction.\r\n");
    Expect(wrote, "synthetic GameDataService fixture created");
    if (!wrote)
        return;

    const auto service = content::GameDataService::Open({.root = root});
    Expect(service.has_value(), "GameDataService::Open succeeds on synthetic fixture");
    if (!service)
        return;

    const auto subs = service->LoadLevelSubtitles("TST0", 64U);
    Expect(subs.has_value(), "LoadLevelSubtitles succeeds");
    if (subs)
    {
        Expect(subs->size() == 2U, "LoadLevelSubtitles returned 2 cues");
        if (subs->size() == 2U)
        {
            Expect((*subs)[0].speaker_tag == "HQ", "subtitle 0 speaker_tag");
            Expect((*subs)[0].text == "Secure the perimeter.", "subtitle 0 text");
            Expect((*subs)[1].text == "Proceed to extraction.", "subtitle 1 text");
        }
    }

    const auto capped_subs = service->LoadLevelSubtitles("TST0", 1U);
    Expect(capped_subs.has_value() && capped_subs->size() == 1U,
        "LoadLevelSubtitles respects max_cues");

    const auto missing_subs = service->LoadLevelSubtitles("EMPTY", 64U);
    Expect(missing_subs.has_value() && missing_subs->empty(),
        "LoadLevelSubtitles returns empty cleanly when no .SUB present");

    const auto weapons = service->LoadWeaponPreviewMeshes("TST0", 3U);
    Expect(weapons.has_value() && weapons->empty(),
        "LoadWeaponPreviewMeshes returns empty cleanly when no weapon .SKM present");

    const auto empty_curves = service->LoadLevelWeaponCurves("EMPTY", 8U);
    Expect(empty_curves.has_value() && empty_curves->empty(),
        "LoadLevelWeaponCurves returns empty cleanly when no .GUN present");

    auto make_two_joint_gun = [](const float barrel_span) -> std::vector<std::byte> {
        std::vector<std::byte> buf;
        buf.reserve(2U * 32U + 16U);
        // Joint 0 at origin
        AppendF32(buf, 0.0F);
        AppendF32(buf, 0.0F);
        AppendF32(buf, 0.0F);
        AppendF32(buf, 1.0F);
        AppendF32(buf, 0.0F);
        AppendF32(buf, 0.0F);
        AppendF32(buf, 0.0F);
        AppendU32(buf, 0U);
        // Joint 1 at +X = barrel_span
        AppendF32(buf, 0.0F);
        AppendF32(buf, 0.0F);
        AppendF32(buf, 0.0F);
        AppendF32(buf, 1.0F);
        AppendF32(buf, barrel_span);
        AppendF32(buf, 0.0F);
        AppendF32(buf, 0.0F);
        AppendU32(buf, 0U);
        // 16-byte trailer
        AppendF32(buf, 0.0F);
        AppendF32(buf, 0.0F);
        AppendF32(buf, 0.0F);
        AppendU32(buf, 1U);
        return buf;
    };

    auto write_bytes = [](const std::filesystem::path& p,
                          const std::span<const std::byte> data) -> bool {
        std::error_code dir_ec;
        std::filesystem::create_directories(p.parent_path(), dir_ec);
        std::ofstream f(p, std::ios::binary);
        if (!f)
            return false;
        f.write(reinterpret_cast<const char*>(data.data()),
            static_cast<std::streamsize>(data.size()));
        return static_cast<bool>(f);
    };

    const bool wrote_guns =
        write_bytes(root / "GAMEDATA" / "TST0" / "A_PISTOL.GUN", make_two_joint_gun(1.40F)) &&
        write_bytes(root / "GAMEDATA" / "TST0" / "B_SMG.GUN", make_two_joint_gun(2.05F)) &&
        write_bytes(root / "GAMEDATA" / "COMMON" / "C_CARBINE.GUN", make_two_joint_gun(2.45F)) &&
        write_bytes(root / "GAMEDATA" / "COMMON" / "D_MARKSMAN.GUN", make_two_joint_gun(3.10F));
    Expect(wrote_guns, "synthetic 4-band .GUN files written");
    if (wrote_guns)
    {
        const auto gun_svc = content::GameDataService::Open({.root = root});
        Expect(gun_svc.has_value(), "GameDataService reopens with .GUN fixtures");
        if (gun_svc)
        {
            const auto curves = gun_svc->LoadLevelWeaponCurves("TST0", 8U);
            Expect(curves.has_value() && curves->size() == 4U,
                "LoadLevelWeaponCurves decodes all 4 clean-room geometry bands");
            if (curves && curves->size() == 4U)
            {
                Expect((*curves)[0].stem == "A_PISTOL" && (*curves)[0].is_sidearm &&
                           (*curves)[0].magazine_capacity == 15U &&
                           (*curves)[0].max_reserve_ammo == 120U &&
                           (*curves)[0].base_damage == 18.0F &&
                           std::fabs((*curves)[0].fire_interval_seconds - 0.24F) < 1e-5F &&
                           std::fabs((*curves)[0].spread_radians - 0.012F) < 1e-5F &&
                           (*curves)[0].effective_range == 240.0F,
                    "sidearm (< 1.85) weapon curve mapped deterministically");
                Expect((*curves)[1].stem == "B_SMG" && !(*curves)[1].is_sidearm &&
                           (*curves)[1].magazine_capacity == 32U &&
                           (*curves)[1].max_reserve_ammo == 256U &&
                           (*curves)[1].base_damage == 17.0F &&
                           std::fabs((*curves)[1].fire_interval_seconds - 0.095F) < 1e-5F &&
                           std::fabs((*curves)[1].spread_radians - 0.026F) < 1e-5F &&
                           (*curves)[1].effective_range == 230.0F,
                    "compact SMG (1.85..2.28) weapon curve mapped deterministically");
                Expect((*curves)[2].stem == "C_CARBINE" && !(*curves)[2].is_sidearm &&
                           (*curves)[2].magazine_capacity == 30U &&
                           (*curves)[2].max_reserve_ammo == 240U &&
                           (*curves)[2].base_damage == 23.0F &&
                           std::fabs((*curves)[2].fire_interval_seconds - 0.13F) < 1e-5F &&
                           std::fabs((*curves)[2].spread_radians - 0.016F) < 1e-5F &&
                           (*curves)[2].effective_range == 360.0F,
                    "carbine/assault (2.28..2.65) weapon curve mapped deterministically");
                Expect((*curves)[3].stem == "D_MARKSMAN" && !(*curves)[3].is_sidearm &&
                           (*curves)[3].magazine_capacity == 12U &&
                           (*curves)[3].max_reserve_ammo == 96U &&
                           (*curves)[3].base_damage == 36.0F &&
                           std::fabs((*curves)[3].fire_interval_seconds - 0.32F) < 1e-5F &&
                           std::fabs((*curves)[3].spread_radians - 0.005F) < 1e-5F &&
                           (*curves)[3].effective_range == 480.0F,
                    "long/marksman (> 2.65) weapon curve mapped deterministically");
            }

            // Cap max_weapons = 2 seeds both carbine (!is_sidearm) and sidearm (is_sidearm)!
            const auto capped2 = gun_svc->LoadLevelWeaponCurves("TST0", 2U);
            Expect(capped2.has_value() && capped2->size() == 2U &&
                       (*capped2)[0].is_sidearm && !(*capped2)[1].is_sidearm,
                "LoadLevelWeaponCurves max_weapons=2 seeds both sidearm and primary bands");

            const auto bad_level = gun_svc->LoadLevelWeaponCurves("../TST0", 8U);
            Expect(!bad_level &&
                       bad_level.error().code == content::GameDataErrorCode::InvalidLevelCode,
                "LoadLevelWeaponCurves rejects traversal level codes");

            // Wave 65: moved-from GameDataService consistently reports ForeignService across all
            // subtitle/weapon/audio loaders.
            auto moved_svc = content::GameDataService::Open({.root = root});
            Expect(moved_svc.has_value(), "open GameDataService for moved-from ForeignService check");
            if (moved_svc)
            {
                const content::GameDataService sink(std::move(*moved_svc));
                static_cast<void>(sink);
                const auto moved_subs = moved_svc->LoadLevelSubtitles("TST0", 8U);
                const auto moved_movie_subs = moved_svc->LoadMovieSubtitles("INTRO", 8U);
                const auto moved_wpns = moved_svc->LoadWeaponPreviewMeshes("TST0", 3U);
                const auto moved_curves = moved_svc->LoadLevelWeaponCurves("TST0", 8U);
                const auto moved_bnk = moved_svc->LoadLevelSoundBankCues("TST0", 8U);
                Expect(!moved_subs &&
                           moved_subs.error().code == content::GameDataErrorCode::ForeignService &&
                           !moved_movie_subs &&
                           moved_movie_subs.error().code ==
                               content::GameDataErrorCode::ForeignService &&
                           !moved_wpns &&
                           moved_wpns.error().code == content::GameDataErrorCode::ForeignService &&
                           !moved_curves &&
                           moved_curves.error().code ==
                               content::GameDataErrorCode::ForeignService &&
                           !moved_bnk &&
                           moved_bnk.error().code == content::GameDataErrorCode::ForeignService,
                    "moved-from GameDataService reports ForeignService across subtitle, weapon, and sound-bank loaders");
            }
        }
    }
}
} // namespace

int main()
{
    TestGunRigDecoder();
    TestSubScriptDecoder();
    TestGameDataServiceSubtitleAndWeaponBoundary();

    if (g_failures != 0)
    {
        std::cerr << "gun_sub_decoder_tests FAILED (" << g_failures << " failures)\n";
        return 1;
    }
    std::cout << "gun_sub_decoder_tests PASSED\n";
    return 0;
}
