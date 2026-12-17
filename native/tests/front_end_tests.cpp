#include "front_end.h"
#include "pc_agent_menu.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{
using omega::app::FrontEndCapabilities;
using omega::app::FrontEndCommand;
using omega::app::FrontEndCommandType;
using omega::app::FrontEndInputEdges;
using omega::app::FrontEndLabel;
using omega::app::FrontEndMainRow;
using omega::app::FrontEndMode;
using omega::app::FrontEndModelError;
using omega::app::FrontEndProfileSlot;
using omega::app::FrontEndReduction;
using omega::app::FrontEndStartupModel;
using omega::app::FrontEndState;
using omega::profiles::ProfileId;
using omega::profiles::ProfileMetadata;
using omega::profiles::ProfileSummary;
using omega::runtime::ContentStartupStage;
using omega::runtime::DebugImage;

using Color = std::array<std::byte, 4U>;

constexpr Color kBackgroundColor{std::byte{8U}, std::byte{12U}, std::byte{24U}, std::byte{255U}};
constexpr Color kCyanColor{std::byte{112U}, std::byte{220U}, std::byte{255U}, std::byte{255U}};
constexpr Color kSlateColor{std::byte{28U}, std::byte{38U}, std::byte{58U}, std::byte{255U}};
constexpr Color kAmberColor{std::byte{255U}, std::byte{196U}, std::byte{64U}, std::byte{255U}};

int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

[[nodiscard]] ProfileSummary Summary(const std::uint16_t ordinal, std::string name)
{
    std::array<std::uint8_t, 16U> bytes{};
    bytes[14] = static_cast<std::uint8_t>((ordinal >> 8U) & 0xffU);
    bytes[15] = static_cast<std::uint8_t>(ordinal & 0xffU);
    return ProfileSummary{
        .id = ProfileId::FromBytes(bytes),
        .metadata =
            ProfileMetadata{
                .display_name = std::move(name),
                .created_unix_milliseconds = ordinal,
                .modified_unix_milliseconds = ordinal,
            },
        .metadata_revision = ordinal,
    };
}

[[nodiscard]] std::string LabelText(const FrontEndLabel &label)
{
    return std::string(label.cells.data(), label.length);
}

[[nodiscard]] std::uint64_t Fnv1a64(const std::span<const std::byte> bytes) noexcept
{
    std::uint64_t result = 0xcbf29ce484222325ULL;
    for (const std::byte value : bytes)
    {
        result ^= std::to_integer<std::uint8_t>(value);
        result *= 0x100000001b3ULL;
    }
    return result;
}

[[nodiscard]] Color PixelAt(const DebugImage &image, const std::uint32_t x, const std::uint32_t y)
{
    const std::size_t offset = (static_cast<std::size_t>(y) * image.width + x) * 4U;
    return Color{
        image.rgba8_pixels[offset],
        image.rgba8_pixels[offset + 1U],
        image.rgba8_pixels[offset + 2U],
        image.rgba8_pixels[offset + 3U],
    };
}

[[nodiscard]] bool IsOpaqueCard(const DebugImage &image)
{
    if (image.width != omega::app::kFrontEndImageWidth || image.height != omega::app::kFrontEndImageHeight ||
        image.rgba8_pixels.size() != static_cast<std::size_t>(image.width) * image.height * 4U)
    {
        return false;
    }
    for (std::size_t offset = 3U; offset < image.rgba8_pixels.size(); offset += 4U)
    {
        if (image.rgba8_pixels[offset] != std::byte{255U})
            return false;
    }
    return true;
}

void CheckModelContract()
{
    static_assert(noexcept(omega::app::MakeFrontEndStartupModel(std::declval<std::span<const ProfileSummary>>())));
    static_assert(omega::app::kFrontEndMaximumProfiles == 1'024U);
    static_assert(omega::app::kFrontEndVisibleProfiles == 3U);
    static_assert(omega::app::kFrontEndLabelCells == 24U);
    static_assert(sizeof(FrontEndModelError) == 1U);
    static_assert(std::is_trivially_copyable_v<FrontEndStartupModel>);

    Check(omega::app::FrontEndModelErrorMessage(FrontEndModelError::TooManyProfiles) ==
                  "front-end profile snapshot exceeds the fixed profile limit" &&
              omega::app::FrontEndModelErrorMessage(FrontEndModelError::UnsortedProfiles) ==
                  "front-end profile snapshot is not strictly ID-sorted" &&
              omega::app::FrontEndModelErrorMessage(static_cast<FrontEndModelError>(0xffU)) ==
                  "front-end profile snapshot exceeds the fixed profile limit",
          "the bounded model errors use fixed complete messages and a fixed "
          "fallback");

    const auto empty = omega::app::MakeFrontEndStartupModel({});
    Check(empty && *empty == FrontEndStartupModel{},
          "an empty profile catalog produces the exact zero model without an "
          "implicit profile");

    std::vector<ProfileSummary> summaries;
    summaries.push_back(Summary(1U, "alpha Z9-._/?"));
    summaries.push_back(Summary(2U, std::string("Jos") + "\xc3\xa9" + " " + "\xf0\x9f\x98\x80"));
    summaries.push_back(Summary(3U, "ABCDEFGHIJKLMNOPQRSTUVWX"));
    summaries.push_back(Summary(4U, "ABCDEFGHIJKLMNOPQRSTUVWXY"));
    const std::array original_names{
        summaries[0].metadata.display_name,
        summaries[1].metadata.display_name,
        summaries[2].metadata.display_name,
        summaries[3].metadata.display_name,
    };
    const auto projected = omega::app::MakeFrontEndStartupModel(summaries);
    Check(projected && projected->total_profiles == 4U && projected->visible_profiles == 3U &&
              projected->profiles[0].id == summaries[0].id && projected->profiles[1].id == summaries[1].id &&
              projected->profiles[2].id == summaries[2].id &&
              LabelText(projected->profiles[0].label) == "ALPHA Z9-._/?" &&
              LabelText(projected->profiles[1].label) == "JOS? ?" &&
              LabelText(projected->profiles[2].label) == "ABCDEFGHIJKLMNOPQRSTUVWX" &&
              !projected->profiles[0].label.truncated && !projected->profiles[1].label.truncated &&
              !projected->profiles[2].label.truncated &&
              summaries[0].metadata.display_name == original_names[0] &&
              summaries[1].metadata.display_name == original_names[1] &&
              summaries[2].metadata.display_name == original_names[2] &&
              summaries[3].metadata.display_name == original_names[3],
          "projection uppercases supported ASCII, maps unsupported scalars once, "
          "preserves 24 cells, and never mutates metadata");
    if (projected)
    {
        const FrontEndStartupModel owned = *projected;
        summaries[0].metadata.display_name.assign("MUTATED");
        summaries.clear();
        Check(LabelText(owned.profiles[0].label) == "ALPHA Z9-._/?" &&
                  owned.profiles[0].id == ProfileId::FromBytes(
                                               {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                                0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U}) &&
                  owned.total_profiles == 4U && owned.visible_profiles == 3U,
              "the startup model owns fixed IDs and cells after source strings "
              "and summaries are destroyed");
    }

    std::vector<ProfileSummary> malformed;
    malformed.push_back(Summary(1U, std::string{"A"} + "\x80" + "B"));
    malformed.push_back(
        Summary(2U, std::string{"C"} + std::string("\xe2\x82", 2U)));
    malformed.push_back(Summary(3U, std::string{"D"} + "\xe2" + "X"));
    const auto malformed_result = omega::app::MakeFrontEndStartupModel(malformed);
    Check(malformed_result &&
              LabelText(malformed_result->profiles[0].label) == "A?B" &&
              LabelText(malformed_result->profiles[1].label) == "C??" &&
              LabelText(malformed_result->profiles[2].label) == "D?X" &&
              !malformed_result->profiles[0].label.truncated &&
              !malformed_result->profiles[1].label.truncated &&
              !malformed_result->profiles[2].label.truncated,
        "standalone continuation, incomplete scalar, and invalid continuation sequences fail closed one consumed byte at a time");

    std::vector<ProfileSummary> truncation;
    truncation.push_back(Summary(1U, "ABCDEFGHIJKLMNOPQRSTUVWXY"));
    const auto truncated = omega::app::MakeFrontEndStartupModel(truncation);
    Check(truncated && truncated->profiles[0].label.length == 24U &&
              LabelText(truncated->profiles[0].label) == "ABCDEFGHIJKLMNOPQRSTUVWX" &&
              truncated->profiles[0].label.truncated,
          "a 25-scalar name truncates to 24 complete fixed cells and marks the "
          "projection");

    std::vector<ProfileSummary> duplicate;
    duplicate.push_back(Summary(1U, "FIRST"));
    duplicate.push_back(Summary(1U, "DUPLICATE"));
    const auto duplicate_result = omega::app::MakeFrontEndStartupModel(duplicate);
    Check(!duplicate_result && duplicate_result.error() == FrontEndModelError::UnsortedProfiles,
          "duplicate profile IDs fail the strict ascending-order contract");
    std::ranges::reverse(duplicate);
    const auto descending_result = omega::app::MakeFrontEndStartupModel(duplicate);
    Check(!descending_result && descending_result.error() == FrontEndModelError::UnsortedProfiles,
          "nonascending profile IDs fail before projection");

    std::vector<ProfileSummary> maximum;
    maximum.reserve(omega::app::kFrontEndMaximumProfiles + 1U);
    for (std::uint16_t index = 0U; index < omega::app::kFrontEndMaximumProfiles; ++index)
    {
        maximum.push_back(Summary(index, "PROFILE"));
    }
    const auto maximum_result = omega::app::MakeFrontEndStartupModel(maximum);
    Check(maximum_result && maximum_result->total_profiles == 1'024U && maximum_result->visible_profiles == 3U,
          "the exact maximum catalog produces a bounded three-label snapshot");
    maximum.push_back(Summary(1'024U, "TOO MANY"));
    const auto over_limit = omega::app::MakeFrontEndStartupModel(maximum);
    Check(!over_limit && over_limit.error() == FrontEndModelError::TooManyProfiles,
          "the first over-limit catalog fails before any projection");
}

void CheckStartupStatePlannerContract()
{
    constexpr FrontEndState kTitle = omega::app::InitialFrontEndState();
    constexpr FrontEndCapabilities kAllPersistenceCapabilities{
        .can_create_first_profile = true,
        .can_start_diagnostic_campaign = true,
        .requires_active_profile_for_diagnostic_play = true,
        .supports_character_selection = true,
        .can_create_first_character = true,
        .requires_active_character_for_diagnostic_play = true,
    };
    static_assert(noexcept(omega::app::PlanProjectFrontEndStartupState(0U, 0U, {})));
    static_assert(omega::app::PlanProjectFrontEndStartupState(0U, 0U, {}) == kTitle);
    static_assert(omega::app::PlanProjectFrontEndStartupState(1'024U, 3U, kAllPersistenceCapabilities) == kTitle);
    static_assert(omega::app::PlanProjectFrontEndStartupState(65'535U, 0xffU, kAllPersistenceCapabilities) == kTitle);

    bool every_catalog_shape_starts_at_title = true;
    constexpr std::array<std::uint16_t, 7U> totals{0U, 1U, 3U, 4U, 1'024U, 1'025U, 65'535U};
    for (const std::uint16_t total_profiles : totals)
    {
        for (std::uint16_t visible_value = 0U; visible_value <= 0xffU; ++visible_value)
        {
            const auto visible_profiles = static_cast<std::uint8_t>(visible_value);
            every_catalog_shape_starts_at_title = every_catalog_shape_starts_at_title &&
                                                   omega::app::PlanProjectFrontEndStartupState(
                                                       total_profiles, visible_profiles, {}) == kTitle &&
                                                   omega::app::PlanProjectFrontEndStartupState(
                                                       total_profiles, visible_profiles,
                                                       kAllPersistenceCapabilities) == kTitle;
        }
    }
    Check(every_catalog_shape_starts_at_title,
          "catalog contents and capabilities never bypass the canonical Title screen");
}

void CheckReducerAndViewContract()
{
    static_assert(omega::app::kFrontEndPrimaryAction == 6U);
    static_assert(omega::app::kFrontEndPreviousAction == 2U);
    static_assert(omega::app::kFrontEndNextAction == 3U);
    static_assert(omega::app::kFrontEndCancelAction == 7U);
    static_assert(omega::app::kFrontEndTitleRowCount == 3U);
    static_assert(omega::app::kFrontEndMainRowCount == 4U);
    static_assert(omega::app::kFrontEndFirstProfileDisplayName == "PROFILE 1");
    static_assert(static_cast<std::uint8_t>(FrontEndCommandType::None) == 0U);
    static_assert(static_cast<std::uint8_t>(FrontEndCommandType::ConfirmProfileOwner) == 1U);
    static_assert(FrontEndCommandType::ConfirmProfileOwner == FrontEndCommandType::SetActiveProfile);
    static_assert(static_cast<std::uint8_t>(FrontEndCommandType::CreateProfileOwner) == 2U);
    static_assert(FrontEndCommandType::CreateProfileOwner == FrontEndCommandType::CreateFirstProfile);
    static_assert(static_cast<std::uint8_t>(FrontEndCommandType::StartCampaign) == 3U);
    static_assert(FrontEndCommandType::StartCampaign == FrontEndCommandType::StartDiagnosticCampaign);
    static_assert(static_cast<std::uint8_t>(FrontEndCommandType::RequestQuit) == 6U);
    static_assert(FrontEndMode::Title == FrontEndMode::Main);
    static_assert(FrontEndMode::AgentSelection == FrontEndMode::Characters);
    static_assert(FrontEndMode::Gameplay == FrontEndMode::DiagnosticPlay);
    static_assert(FrontEndMainRow::CreateAgent == FrontEndMainRow::StartDiagnostic);
    static_assert(FrontEndMainRow::LoadAgent == FrontEndMainRow::Profiles);
    static_assert(FrontEndMainRow::Quit == FrontEndMainRow::Controls);
    static_assert(static_cast<std::uint8_t>(FrontEndMode::BriefingRoom) == 6U);
    static_assert(static_cast<std::uint8_t>(FrontEndMode::AgentCreation) == 7U);
    static_assert(std::is_trivially_copyable_v<FrontEndCapabilities>);
    static_assert(noexcept(omega::app::ReduceFrontEnd({}, {}, 0U)));
    static_assert(noexcept(omega::app::FrontEndAllowsSimulation({})));
    static_assert(noexcept(omega::app::BuildFrontEndView(
        std::declval<FrontEndState>(), ContentStartupStage::NoContent,
        std::declval<const FrontEndStartupModel &>())));

    constexpr FrontEndState kTitle{
        .mode = FrontEndMode::Title,
        .selected_main_row = FrontEndMainRow::CreateAgent,
    };
    Check(omega::app::InitialFrontEndState() == kTitle && FrontEndState{} == kTitle,
          "default and explicit startup are the same canonical Title state");

    constexpr FrontEndCapabilities routes{
        .can_create_first_profile = true,
        .supports_character_selection = true,
    };
    const FrontEndReduction load_row = omega::app::ReduceFrontEnd(
        kTitle, FrontEndInputEdges{.next_pressed = true}, 0U, routes);
    const FrontEndReduction quit_row = omega::app::ReduceFrontEnd(
        load_row.state, FrontEndInputEdges{.next_pressed = true}, 0U, routes);
    const FrontEndReduction clamped_quit = omega::app::ReduceFrontEnd(
        quit_row.state, FrontEndInputEdges{.next_pressed = true}, 0U, routes);
    Check(load_row.state.selected_main_row == FrontEndMainRow::LoadAgent &&
              quit_row.state.selected_main_row == FrontEndMainRow::Quit &&
              clamped_quit.state == quit_row.state,
          "Title navigation exposes and clamps to exactly Create Agent, Load Agent, and Quit");

    const FrontEndReduction quit = omega::app::ReduceFrontEnd(
        quit_row.state, FrontEndInputEdges{.primary_pressed = true}, 0U, routes);
    Check(quit == FrontEndReduction{
                      .state = quit_row.state,
                      .command = FrontEndCommand{.type = FrontEndCommandType::RequestQuit},
                  },
          "Quit publishes one explicit request without inventing a terminal state");
    Check(omega::app::ReduceFrontEnd(
              quit_row.state,
              FrontEndInputEdges{.primary_pressed = true, .cancel_pressed = true},
              0U, routes) == FrontEndReduction{.state = quit_row.state},
          "Title cancel outranks Quit and publishes no command");

    const FrontEndReduction create_owner = omega::app::ReduceFrontEnd(
        kTitle, FrontEndInputEdges{.primary_pressed = true}, 0U, routes);
    Check(create_owner == FrontEndReduction{
                              .state = FrontEndState{
                                  .mode = FrontEndMode::AgentCreation,
                                  .selected_main_row = FrontEndMainRow::CreateAgent,
                              },
                              .command = FrontEndCommand{
                                  .type = FrontEndCommandType::CreateProfileOwner,
                              },
                          },
          "Create Agent enters its explicit route and creates an owner only after confirmation");
    Check(omega::app::ReduceFrontEnd(create_owner.state, {}, 0U, routes) ==
              FrontEndReduction{.state = create_owner.state},
          "the creation route never republishes a persistence command without a new edge");

    const FrontEndReduction confirm_create_owner = omega::app::ReduceFrontEnd(
        kTitle, FrontEndInputEdges{.primary_pressed = true}, 1U, routes, false);
    Check(confirm_create_owner.state.mode == FrontEndMode::AgentCreation &&
              confirm_create_owner.command.type == FrontEndCommandType::ConfirmProfileOwner,
          "an existing owner is confirmed by the Create Agent input before its route is published");

    const FrontEndState title_load{
        .mode = FrontEndMode::Title,
        .selected_main_row = FrontEndMainRow::LoadAgent,
    };
    Check(omega::app::ReduceFrontEnd(
              title_load, FrontEndInputEdges{.primary_pressed = true}, 0U, routes) ==
              FrontEndReduction{.state = title_load},
          "Load Agent is inert when no owner catalog exists");
    const FrontEndReduction load = omega::app::ReduceFrontEnd(
        title_load, FrontEndInputEdges{.primary_pressed = true}, 1U, routes, false);
    Check(load == FrontEndReduction{
                      .state = FrontEndState{
                          .mode = FrontEndMode::AgentSelection,
                          .selected_main_row = FrontEndMainRow::LoadAgent,
                      },
                      .command = FrontEndCommand{
                          .type = FrontEndCommandType::ConfirmProfileOwner,
                      },
                  },
          "Load Agent confirms its internal owner before publishing agent selection");

    const FrontEndState invalid_title{
        .mode = FrontEndMode::Title,
        .selected_main_row = FrontEndMainRow::AssetTopology,
    };
    Check(!omega::app::IsValidFrontEndState(invalid_title) &&
              omega::app::NormalizeFrontEndState(invalid_title) == kTitle &&
              omega::app::ReduceFrontEnd(
                  invalid_title, FrontEndInputEdges{.primary_pressed = true}, 1U, routes) ==
                  FrontEndReduction{.state = kTitle},
          "an invalid diagnostic Title row normalizes before input and cannot publish a command");

    FrontEndStartupModel model{
        .total_profiles = 4U,
        .visible_profiles = 3U,
    };
    model.profiles[0].label.cells[0] = 'A';
    model.profiles[0].label.length = 1U;
    const auto valid_view = omega::app::BuildFrontEndView(
        title_load,
        ContentStartupStage::LevelContent, model);
    Check(valid_view ==
              omega::app::FrontEndView{
                  .mode = FrontEndMode::Title,
                  .selected_main_row = FrontEndMainRow::LoadAgent,
                  .selected_profile_slot = FrontEndProfileSlot::First,
                  .content_stage = ContentStartupStage::LevelContent,
                  .profiles = model,
              },
          "the view copies valid state, content classification, and the complete "
          "fixed model");
    model.profiles[0].label.cells[0] = 'Z';
    Check(valid_view.profiles.profiles[0].label.cells[0] == 'A', "a front-end view owns its model copy");

    const auto invalid_view = omega::app::BuildFrontEndView(
        FrontEndState{
            .mode = static_cast<FrontEndMode>(0xffU),
            .selected_main_row = static_cast<FrontEndMainRow>(0xffU),
        },
        static_cast<ContentStartupStage>(0xffU), model);
    Check(invalid_view.mode == FrontEndMode::Title &&
              invalid_view.selected_main_row == FrontEndMainRow::CreateAgent &&
              invalid_view.content_stage == ContentStartupStage::NoContent && invalid_view.profiles == model,
          "an invalid view request fails closed without discarding its immutable "
          "profile snapshot");
}

void CheckExplicitProfileOwnerSelection()
{
    constexpr FrontEndCapabilities routes{
        .can_create_first_profile = true,
        .can_start_diagnostic_campaign = true,
        .requires_active_profile_for_diagnostic_play = true,
        .supports_character_selection = true,
        .requires_active_character_for_diagnostic_play = true,
    };
    for (const auto row : {FrontEndMainRow::CreateAgent, FrontEndMainRow::LoadAgent})
    {
        const FrontEndState title{.mode = FrontEndMode::Title, .selected_main_row = row};
        for (const bool active : {false, true})
        {
            for (const std::uint8_t visible : std::array<std::uint8_t, 3U>{2U, 3U, 255U})
            {
                FrontEndState staging = title;
                staging.mode = FrontEndMode::ProfileOwnerStaging;
                const auto entered = omega::app::ReduceFrontEnd(
                    title, {.primary_pressed = true}, visible, routes, active, 3U, true);
                Check(entered == FrontEndReduction{.state = staging} &&
                          !omega::app::FrontEndAllowsSimulation(entered.state, routes, active, true),
                      "multi-owner Title input stages explicitly without a command, even for an active owner");
                Check(omega::app::ReduceFrontEnd(staging, {}, visible, routes, active) ==
                          FrontEndReduction{.state = staging} &&
                          omega::app::ReduceFrontEnd(staging, {.previous_pressed = true}, visible, routes, active) ==
                          FrontEndReduction{.state = staging},
                      "owner staging is inert without input and clamps previous at the first slot");
                for (unsigned index = 0U; index < 4U; ++index)
                {
                    const auto next = omega::app::ReduceFrontEnd(
                        staging, {.next_pressed = true}, visible, routes, active);
                    Check(next.command == FrontEndCommand{} &&
                              next.state.mode == FrontEndMode::ProfileOwnerStaging,
                          "owner navigation publishes no command and stays modal");
                    staging = next.state;
                }
                const auto last_slot = visible == 2U ? FrontEndProfileSlot::Second : FrontEndProfileSlot::Third;
                Check(staging.selected_profile_slot == last_slot,
                      "owner navigation clamps to the visible count and the three-slot bound");
                const auto previous = omega::app::ReduceFrontEnd(
                    staging, {.previous_pressed = true}, visible, routes, active);
                Check(previous.command == FrontEndCommand{} &&
                          static_cast<unsigned>(previous.state.selected_profile_slot) + 1U ==
                              static_cast<unsigned>(last_slot),
                      "previous owner navigation returns exactly one visible slot");
                const auto canceled = omega::app::ReduceFrontEnd(
                    staging, {.primary_pressed = true, .cancel_pressed = true}, visible, routes, active);
                Check(canceled == FrontEndReduction{.state = title},
                      "owner cancel outranks confirm and restores the requested Title row without a command");
                FrontEndState destination = staging;
                destination.mode = row == FrontEndMainRow::CreateAgent
                                       ? FrontEndMode::AgentCreation : FrontEndMode::AgentSelection;
                const auto confirmed = omega::app::ReduceFrontEnd(
                    staging, {.primary_pressed = true}, visible, routes, active);
                Check(confirmed == FrontEndReduction{
                          .state = destination,
                          .command = {.type = FrontEndCommandType::ConfirmProfileOwner, .profile_slot = last_slot}} &&
                          !omega::app::FrontEndAllowsSimulation(confirmed.state, routes, true, true),
                      "only explicit owner confirmation publishes the selected slot and requested agent route");
            }
            const auto single = omega::app::ReduceFrontEnd(
                title, {.primary_pressed = true}, 1U, routes, active);
            Check(single.state.mode == (row == FrontEndMainRow::CreateAgent
                                            ? FrontEndMode::AgentCreation : FrontEndMode::AgentSelection) &&
                      single.command.type == (active ? FrontEndCommandType::None
                                                      : FrontEndCommandType::ConfirmProfileOwner),
                  "single-owner Title routing retains its direct confirmation behavior");
        }
        auto closed = routes;
        closed.supports_character_selection = false;
        Check(omega::app::ReduceFrontEnd(title, {.primary_pressed = true}, 2U, closed) ==
                  FrontEndReduction{.state = title},
              "multiple owners cannot bypass disabled character selection");
    }
    const FrontEndState quit{.mode = FrontEndMode::Title, .selected_main_row = FrontEndMainRow::Quit};
    Check(omega::app::ReduceFrontEnd(quit, {.primary_pressed = true}, 3U, routes) ==
              FrontEndReduction{.state = quit, .command = {.type = FrontEndCommandType::RequestQuit}},
          "multiple owners leave Title Quit unchanged");
}

void CheckActiveProfileGateContract()
{
    const std::array summaries{Summary(1U, "ALPHA"), Summary(2U, "BETA"), Summary(3U, "GAMMA"),
                               Summary(4U, "DELTA")};
    const auto built = omega::app::MakeFrontEndStartupModel(summaries);
    Check(built.has_value(), "the gate fixture builds a four-profile bounded model");
    if (!built)
        return;
    const FrontEndStartupModel model = *built;

    const std::optional<ProfileId> first = summaries[0].id;
    const std::optional<ProfileId> second = summaries[1].id;
    const std::optional<ProfileId> third = summaries[2].id;
    const std::optional<ProfileId> beyond_visible = summaries[3].id;
    const std::optional<ProfileId> uncatalogued = Summary(9U, "OMEGA").id;

    Check(omega::app::FrontEndConfirmedProfileSlot(model, first) == FrontEndProfileSlot::First &&
              omega::app::FrontEndConfirmedProfileSlot(model, second) == FrontEndProfileSlot::Second &&
              omega::app::FrontEndConfirmedProfileSlot(model, third) == FrontEndProfileSlot::Third,
          "every visible position resolves the identifier the model actually holds");
    Check(!omega::app::FrontEndConfirmedProfileSlot(model, std::nullopt) &&
              !omega::app::FrontEndConfirmedProfileSlot(model, beyond_visible) &&
              !omega::app::FrontEndConfirmedProfileSlot(model, uncatalogued),
          "an absent, invisible, or uncatalogued identifier resolves to no position");

    FrontEndStartupModel shrunk = model;
    shrunk.visible_profiles = 1U;
    Check(omega::app::FrontEndConfirmedProfileSlot(shrunk, first) == FrontEndProfileSlot::First &&
              !omega::app::FrontEndConfirmedProfileSlot(shrunk, second) &&
              !omega::app::FrontEndConfirmedProfileSlot(shrunk, third),
          "a position outside the current visible count is stale and resolves to nothing");

    FrontEndStartupModel emptied = model;
    emptied.total_profiles = 0U;
    Check(!omega::app::FrontEndConfirmedProfileSlot(emptied, first) &&
              !omega::app::FrontEndConfirmedProfileSlot(emptied, second),
          "a zero total count leaves every retained position stale");

    FrontEndStartupModel unpopulated = model;
    unpopulated.profiles[1].id.reset();
    Check(!omega::app::FrontEndConfirmedProfileSlot(unpopulated, second) &&
              omega::app::FrontEndConfirmedProfileSlot(unpopulated, third) == FrontEndProfileSlot::Third,
          "an unpopulated position resolves nothing without disturbing its neighbours");

    FrontEndStartupModel adversarial = model;
    adversarial.visible_profiles = 0xffU;
    adversarial.total_profiles = 0xffffU;
    Check(omega::app::FrontEndConfirmedProfileSlot(adversarial, third) == FrontEndProfileSlot::Third &&
              !omega::app::FrontEndConfirmedProfileSlot(adversarial, beyond_visible),
          "adversarial counts cannot resolve past the three fixed positions");

    constexpr FrontEndCapabilities gate_enabled{
        .can_start_diagnostic_campaign = true,
        .requires_active_profile_for_diagnostic_play = true,
        .supports_character_selection = true,
        .requires_active_character_for_diagnostic_play = true,
    };
    Check(!omega::app::FrontEndSatisfiesGameplayGate(gate_enabled, false, true) &&
              !omega::app::FrontEndSatisfiesGameplayGate(gate_enabled, true, false) &&
              omega::app::FrontEndSatisfiesGameplayGate(gate_enabled, true, true) &&
              omega::app::FrontEndSatisfiesDiagnosticPlayGate(gate_enabled, true, true),
          "Gameplay requires both confirmed identities and retains the replay compatibility spelling");
    Check(omega::app::FrontEndHasConfirmedActiveProfile(model, second) &&
              !omega::app::FrontEndHasConfirmedActiveProfile(model, beyond_visible) &&
              !omega::app::FrontEndHasConfirmedActiveProfile(model, std::nullopt),
          "the only gate input is a confirmed identifier the model still resolves");

    constexpr FrontEndState gameplay{
        .mode = FrontEndMode::Gameplay,
        .selected_main_row = FrontEndMainRow::LoadAgent,
        .selected_profile_slot = FrontEndProfileSlot::First,
    };
    Check(!omega::app::FrontEndAllowsSimulation(gameplay, gate_enabled, false, true) &&
              !omega::app::FrontEndAllowsSimulation(gameplay, gate_enabled, true, false) &&
              omega::app::FrontEndAllowsSimulation(gameplay, gate_enabled, true, true),
          "simulation is available only in Gameplay with both confirmations");
    Check(omega::app::ReduceFrontEnd(gameplay, {}, 3U, gate_enabled, false, 3U, true) ==
              FrontEndReduction{.state = omega::app::InitialFrontEndState()} &&
              omega::app::ReduceFrontEnd(gameplay, {}, 3U, gate_enabled, true, 3U, false) ==
                  FrontEndReduction{.state = omega::app::InitialFrontEndState()},
          "loss of either bounded identity fails Gameplay closed before input");

    const auto one_profile = omega::app::MakeFrontEndStartupModel(std::span{summaries}.first(1U));
    Check(one_profile && !omega::app::FrontEndHasConfirmedActiveProfile(*one_profile, std::nullopt) &&
              omega::app::FrontEndHasConfirmedActiveProfile(*one_profile, first),
          "the post-create model still requires an explicit confirmation before it "
          "can satisfy the gate");

    const FrontEndState title_load{
        .mode = FrontEndMode::Title,
        .selected_main_row = FrontEndMainRow::LoadAgent,
    };
    const auto active_view = omega::app::BuildFrontEndView(title_load, ContentStartupStage::NoContent, model, second);
    Check(active_view.active_profile_slot == FrontEndProfileSlot::Second && active_view.profiles == model,
          "the view publishes the position its own model resolves for the confirmed "
          "identifier");
    Check(!omega::app::BuildFrontEndView(title_load, ContentStartupStage::NoContent, model, beyond_visible)
               .active_profile_slot &&
              !omega::app::BuildFrontEndView(title_load, ContentStartupStage::NoContent, shrunk, second)
                   .active_profile_slot &&
              !omega::app::BuildFrontEndView(title_load, ContentStartupStage::NoContent, model)
                   .active_profile_slot,
          "an unresolvable identifier and the default request both leave the active "
          "row unmarked");
    Check(omega::app::BuildFrontEndView(
              FrontEndState{
                  .mode = static_cast<FrontEndMode>(0xffU),
                  .selected_main_row = static_cast<FrontEndMainRow>(0xffU),
              },
              ContentStartupStage::NoContent, model, third)
                  .active_profile_slot == FrontEndProfileSlot::Third,
          "an invalid state fails closed without discarding the resolved active row");
}

void CheckRasterContract()
{
    FrontEndStartupModel one_profile{
        .total_profiles = 1U,
        .visible_profiles = 1U,
    };
    one_profile.profiles[0].label.length =
        static_cast<std::uint8_t>(omega::app::kFrontEndFirstProfileDisplayName.size());
    std::ranges::copy(omega::app::kFrontEndFirstProfileDisplayName,
                      one_profile.profiles[0].label.cells.begin());

    FrontEndStartupModel profiles{
        .total_profiles = 5U,
        .visible_profiles = 3U,
    };
    constexpr std::array<std::string_view, 3U> labels{"ALPHA", "JOS?", "ABCDEFGHIJKLMNOPQRSTUVWX"};
    for (std::size_t index = 0U; index < labels.size(); ++index)
    {
        profiles.profiles[index].label.length = static_cast<std::uint8_t>(labels[index].size());
        std::ranges::copy(labels[index], profiles.profiles[index].label.cells.begin());
    }
    profiles.profiles[2].label.truncated = true;

    const DebugImage main_none = omega::app::BuildProjectFrontEndMainImage(ContentStartupStage::NoContent, 0U);
    const DebugImage main_count_one =
        omega::app::BuildProjectFrontEndMainImage(ContentStartupStage::NoContent, 1U);
    const DebugImage main_data = omega::app::BuildProjectFrontEndMainImage(ContentStartupStage::DataMounted, 3U);
    const DebugImage main_level = omega::app::BuildProjectFrontEndMainImage(ContentStartupStage::LevelContent, 1'024U);
    const DebugImage empty_profiles = omega::app::BuildProjectFrontEndProfilesImage({});
    const DebugImage capability_disabled_empty = omega::app::BuildProjectFrontEndProfilesImage(
        {}, FrontEndCapabilities{.can_create_first_profile = false});
    const DebugImage creatable_empty = omega::app::BuildProjectFrontEndProfilesImage(
        {}, FrontEndCapabilities{.can_create_first_profile = true});
    const DebugImage one_profile_card = omega::app::BuildProjectFrontEndProfilesImage(one_profile);
    const DebugImage populated_profiles = omega::app::BuildProjectFrontEndProfilesImage(profiles);
    const DebugImage diagnostic = omega::app::BuildProjectFrontEndDiagnosticPlayImage();
    const DebugImage controls = omega::app::BuildProjectFrontEndControlsImage();

    const std::array<const DebugImage *, 11U> cards{
        &main_none,
        &main_count_one,
        &main_data,
        &main_level,
        &empty_profiles,
        &capability_disabled_empty,
        &creatable_empty,
        &one_profile_card,
        &populated_profiles,
        &diagnostic,
        &controls,
    };
    Check(std::ranges::all_of(cards, [](const DebugImage *image) { return IsOpaqueCard(*image); }),
          "all project front-end cards are tightly packed opaque 128x72 RGBA8 "
          "images");
    Check(PixelAt(main_none, 0U, 0U) == kCyanColor && PixelAt(main_none, 4U, 4U) == kBackgroundColor &&
              PixelAt(main_none, 8U, 8U) == kSlateColor && PixelAt(main_none, 40U, 12U) == kAmberColor &&
              PixelAt(main_none, 8U, 28U) == kCyanColor && PixelAt(main_none, 13U, 28U) == kSlateColor &&
              PixelAt(main_none, 8U, 58U) == kCyanColor && PixelAt(main_none, 13U, 58U) == kSlateColor,
          "main-card probes cover the opaque frame, header, and all four-row "
          "geometry");
    Check(PixelAt(main_none, 48U, 11U) == kCyanColor &&
              PixelAt(main_none, 49U, 11U) == kCyanColor &&
              PixelAt(main_none, 50U, 11U) == kBackgroundColor &&
              PixelAt(main_none, 16U, 29U) == kSlateColor &&
              PixelAt(main_none, 17U, 29U) == kCyanColor &&
              PixelAt(main_none, 18U, 29U) == kCyanColor &&
              PixelAt(main_none, 20U, 29U) == kCyanColor &&
              PixelAt(main_none, 16U, 39U) == kCyanColor &&
              PixelAt(main_none, 17U, 39U) == kSlateColor &&
              PixelAt(main_none, 16U, 49U) == kSlateColor &&
              PixelAt(main_none, 17U, 49U) == kCyanColor &&
              PixelAt(main_none, 18U, 49U) == kSlateColor &&
              PixelAt(main_none, 16U, 59U) == kCyanColor,
        "PC diagnostic title labels match Create Agent, Load Agent, Quit and the Enter hint");
    for (std::uint32_t y = 10U; y < 16U; ++y)
        for (std::uint32_t x = 36U; x < 44U; ++x)
            Check(PixelAt(main_none, x, y) == kAmberColor,
                "the title cursor samples a solid swatch without text");
    Check(PixelAt(main_none, 41U, 23U) == kCyanColor &&
              PixelAt(main_data, 41U, 22U) == kCyanColor &&
              PixelAt(main_level, 42U, 23U) == kBackgroundColor,
        "content-stage probes independently distinguish NONE, DATA, and LEVEL labels");
    Check(PixelAt(main_none, 104U, 22U) == kCyanColor &&
              PixelAt(main_count_one, 104U, 22U) == kBackgroundColor &&
              PixelAt(main_count_one, 105U, 22U) == kCyanColor,
          "the count-one probe independently distinguishes the fixed one-digit profile count");
    Check(PixelAt(empty_profiles, 8U, 24U) == kSlateColor &&
              PixelAt(empty_profiles, 28U, 38U) == kCyanColor &&
              PixelAt(empty_profiles, 8U, 59U) == kSlateColor &&
              PixelAt(creatable_empty, 17U, 32U) == kCyanColor &&
              PixelAt(creatable_empty, 16U, 42U) == kCyanColor &&
              PixelAt(one_profile_card, 16U, 28U) == kCyanColor &&
              PixelAt(populated_profiles, 17U, 28U) == kCyanColor &&
              PixelAt(populated_profiles, 113U, 48U) == kCyanColor,
          "profile-card probes cover legacy-empty, creatable-empty, one-profile, "
          "populated, and scalar-safe truncation paths");
    Check(capability_disabled_empty.rgba8_pixels == empty_profiles.rgba8_pixels,
          "an explicitly disabled creation capability preserves every legacy empty-card byte");
    Check(PixelAt(diagnostic, 8U, 34U) == kSlateColor &&
              PixelAt(diagnostic, 36U, 40U) == kCyanColor &&
              PixelAt(controls, 8U, 24U) == kSlateColor &&
              PixelAt(controls, 12U, 25U) == kCyanColor,
        "diagnostic and controls probes cover their distinct project-authored panels and labels");
    Check(PixelAt(diagnostic, 16U, 59U) == kCyanColor &&
              PixelAt(diagnostic, 17U, 59U) == kSlateColor &&
              PixelAt(diagnostic, 18U, 59U) == kCyanColor &&
              PixelAt(diagnostic, 87U, 59U) == kCyanColor &&
              PixelAt(controls, 17U, 25U) == kCyanColor &&
              PixelAt(controls, 18U, 25U) == kSlateColor &&
              PixelAt(controls, 14U, 46U) == kCyanColor &&
              PixelAt(controls, 18U, 55U) == kCyanColor &&
              PixelAt(controls, 13U, 62U) == kCyanColor &&
              PixelAt(controls, 14U, 62U) == kCyanColor,
        "keyboard-first card probes distinguish menu, quit, movement, select/fire, back, and target legends");

    const std::array hashes{
        Fnv1a64(main_none.pixels()),      Fnv1a64(main_data.pixels()),          Fnv1a64(main_level.pixels()),
        Fnv1a64(empty_profiles.pixels()), Fnv1a64(populated_profiles.pixels()), Fnv1a64(diagnostic.pixels()),
        Fnv1a64(controls.pixels()),
    };
    std::cout << "front-end card FNV-1a-64:";
    for (const std::uint64_t hash : hashes)
    {
        std::cout << " 0x" << std::hex << std::setfill('0') << std::setw(16) << hash;
    }
    std::cout << std::dec << '\n';
    // Frozen only after a candidate run's seven exact 36,864-byte RGBA dumps
    // were checked by a separate Python FNV-1a implementation, SHA-256, four-
    // color histograms, and the independently selected semantic probes above.
    constexpr std::array<std::uint64_t, 7U> expected_hashes{
        0x52c80b71aa2e3c8eULL,
        0x0a9173126b10c9e2ULL,
        0xe290183d108e6062ULL,
        0x3efa36fde006b3d9ULL,
        0x01faa841a73d4a09ULL,
        0x35ba044580a8be52ULL,
        0x11fbb806ab0dd626ULL,
    };
    Check(hashes == expected_hashes, "all complete project front-end cards match "
                                     "their independently frozen hashes");

    const std::array new_hashes{
        Fnv1a64(main_count_one.pixels()),
        Fnv1a64(creatable_empty.pixels()),
        Fnv1a64(one_profile_card.pixels()),
    };
    std::cout << "first-profile card FNV-1a-64:";
    for (const std::uint64_t hash : new_hashes)
    {
        std::cout << " 0x" << std::hex << std::setfill('0') << std::setw(16) << hash;
    }
    std::cout << std::dec << '\n';
    constexpr std::array<std::uint64_t, 3U> expected_new_hashes{
        0xd6f1506c759dac6aULL,
        0x4dad9660e5cdc452ULL,
        0x5a7a2ea8b0344542ULL,
    };
    Check(new_hashes == expected_new_hashes,
          "count-one, creatable-empty, and one-profile cards match their independently frozen hashes");

    const auto topology_first = omega::app::BuildProjectFrontEndAssetTopologyImage();
    const auto topology_second = omega::app::BuildProjectFrontEndAssetTopologyImage();
    Check(topology_first && topology_second && topology_first->width == 96U && topology_first->height == 32U &&
              topology_first->rgba8_pixels.size() == 12'288U &&
              topology_first->rgba8_pixels == topology_second->rgba8_pixels &&
              topology_first->rgba8_pixels.data() != topology_second->rgba8_pixels.data() &&
              Fnv1a64(topology_first->pixels()) == 0xb56c8db088c5a9feULL,
          "the existing project topology card remains deterministic and "
          "independently owned");

    const DebugImage second_empty = omega::app::BuildProjectFrontEndProfilesImage({});
    Check(second_empty.rgba8_pixels == empty_profiles.rgba8_pixels &&
              second_empty.rgba8_pixels.data() != empty_profiles.rgba8_pixels.data(),
          "repeated profile-card builds own distinct byte-identical storage");
}

void CheckPcAgentRowsContract()
{
    using omega::app::PcAgentMenu;
    using omega::app::PcAgentPage;
    using omega::app::ProjectPcAgentRows;
    static_assert(noexcept(ProjectPcAgentRows(PcAgentMenu{}, FrontEndStartupModel{})));
    static_assert(std::is_trivially_copyable_v<omega::app::PcAgentRows>);
    const auto labels_are = [](const auto &rows, const std::initializer_list<std::string_view> expected)
    {
        if (rows.count != expected.size())
            return false;
        std::size_t index = 0U;
        for (const auto label : expected)
            if (rows.Label(index++) != label)
                return false;
        return rows.Label(index).empty();
    };
    const std::array summaries{Summary(10U, "ALPHA"), Summary(20U, "BRAVO"),
                               Summary(30U, "CHARLIE"), Summary(40U, "HIDDEN")};
    const auto projected = omega::app::MakeFrontEndStartupModel(summaries);
    Check(projected.has_value(), "PC row fixture has an ID-sorted profile projection");
    if (!projected)
        return;
    auto profiles = *projected;
    PcAgentMenu menu{};
    Check(labels_are(ProjectPcAgentRows(menu, profiles), {"PC 1 ALPHA", "PC 2 BRAVO", "PC 3 CHARLIE"}),
          "PC rows preserve catalog order and expose only the three visible profile ordinals");
    Check(labels_are(ProjectPcAgentRows(menu, {}), {"PC CREATE AGENT"}),
          "a fresh install offers creation without inventing a profile");

    menu.page = PcAgentPage::Characters;
    for (std::uint32_t owner_slot = 0U; owner_slot < 3U; ++owner_slot)
    {
        menu.profile_slot = owner_slot;
        menu.owner = profiles.profiles[owner_slot].id;
        menu.characters.total_characters = 4U;
        menu.characters.visible_characters = 3U;
        for (std::size_t i = 0U; i < 3U; ++i)
        {
            auto bytes = summaries[i].id.bytes();
            bytes[0] = static_cast<std::uint8_t>(owner_slot);
            menu.characters.characters[i].id = omega::profiles::CharacterId::FromBytes(bytes);
            menu.characters.characters[i].label = profiles.profiles[i].label;
            menu.characters.characters[i].label.cells[0] = static_cast<char>('X' + owner_slot);
        }
        const auto before = menu;
        const auto rows = ProjectPcAgentRows(menu, profiles);
        const char owner_initial = static_cast<char>('X' + owner_slot);
        Check(rows.count == 3U && rows.Label(0U) == std::string("AGENT 1 ") + owner_initial + "LPHA" &&
                  rows.Label(1U) == std::string("AGENT 2 ") + owner_initial + "RAVO" &&
                  rows.Label(2U) == std::string("AGENT 3 ") + owner_initial + "HARLIE" && menu == before,
              "each selected owner projects its supplied character snapshot without changing IDs or ordinals");
    }
    menu.character_slot = 2U;
    menu.page = PcAgentPage::Confirm;
    Check(labels_are(ProjectPcAgentRows(menu, profiles), {"BACK", "PLAY ZHARLIE"}),
          "play confirmation puts Back first and names the exact selected character ordinal");
    auto copied_menu = menu;
    menu.characters.characters[2].label.cells[0] = 'Q';
    Check(copied_menu.characters.characters[2].label.cells[0] == 'Z' && copied_menu.owner == menu.owner &&
              copied_menu.character_slot == 2U,
          "menu copies independently own labels while preserving owner and selection IDs");
    auto rows = ProjectPcAgentRows(copied_menu, profiles);
    auto copied_rows = rows;
    rows.cells[1][5] = 'Q';
    Check(copied_rows.Label(1U) == "PLAY ZHARLIE" && copied_rows.Label(1U).data() != rows.Label(1U).data(),
          "row copies borrow their own cell storage independently of the source rows");
    auto moved_rows = std::move(copied_rows);
    Check(moved_rows.Label(1U) == "PLAY ZHARLIE", "moving rows preserves the selected row label");

    for (const auto page : {PcAgentPage::Characters, PcAgentPage::Confirm})
    {
        menu = copied_menu;
        menu.page = page;
        menu.owner = profiles.profiles[0].id;
        Check(ProjectPcAgentRows(menu, profiles).count == 0U, "mismatched profile ownership fails closed");
        menu.owner.reset();
        Check(ProjectPcAgentRows(menu, profiles).count == 0U, "missing selected ownership fails closed");
        menu.owner = copied_menu.owner;
        for (const auto slot : {3U, 4U, std::numeric_limits<std::uint32_t>::max()})
        {
            menu.profile_slot = slot;
            Check(ProjectPcAgentRows(menu, profiles).count == 0U,
                  "hidden and out-of-range owner ordinals never clamp to another profile");
        }
    }
    menu = copied_menu;
    for (const auto slot : {3U, 4U, std::numeric_limits<std::uint32_t>::max()})
    {
        menu.character_slot = slot;
        Check(ProjectPcAgentRows(menu, profiles).count == 0U,
              "hidden and out-of-range character ordinals never move to another character");
    }
    menu.characters = {};
    menu.character_slot = 0U;
    Check(labels_are(ProjectPcAgentRows(menu, profiles), {"BACK", "CREATE AND PLAY"}),
          "an owned empty character catalog confirms creation with Back first");
    menu.page = PcAgentPage::Characters;
    Check(labels_are(ProjectPcAgentRows(menu, profiles), {"PC CREATE AGENT"}),
          "an existing owner with no characters offers agent creation");
    menu = {};
    menu.page = PcAgentPage::Confirm;
    Check(labels_are(ProjectPcAgentRows(menu, {}), {"BACK", "CREATE AND PLAY"}),
          "fresh-install creation confirmation puts Back first");
    menu.character_slot = 1U;
    Check(ProjectPcAgentRows(menu, {}).count == 0U, "empty creation accepts only ordinal zero");

    profiles.profiles[0].label.cells.fill('A');
    profiles.profiles[0].label.length = 24U;
    menu = {};
    Check(ProjectPcAgentRows(menu, profiles).Label(0U) == "PC 1 AAAAAAAAAAAAAAAAAAAAAAAA",
          "an exact 24-cell profile label is retained without ellipsis");
    profiles.profiles[0].label.truncated = true;
    auto long_rows = ProjectPcAgentRows(menu, profiles);
    Check(long_rows.Label(0U) == "PC 1 AAAAAAAAAAAAAAAAAAAAAAAA..." && long_rows.lengths[0] == 32U,
          "profile truncation uses the exact 32-cell row boundary including ellipsis");
    menu = copied_menu;
    menu.page = PcAgentPage::Characters;
    menu.characters.characters[0].label = profiles.profiles[0].label;
    long_rows = ProjectPcAgentRows(menu, profiles);
    Check(long_rows.Label(0U) == "AGENT 1 AAAAAAAAAAAAAAAAAAAAA..." && long_rows.lengths[0] == 32U,
          "character prefixes reserve ellipsis space before copying a truncated label");
    menu.characters.characters[0].label.truncated = false;
    Check(ProjectPcAgentRows(menu, profiles).Label(0U) == "AGENT 1 AAAAAAAAAAAAAAAAAAAAAAAA",
          "an exact fitting character row needs no ellipsis");
    menu.page = PcAgentPage::Confirm;
    menu.character_slot = 0U;
    menu.characters.characters[0].label.truncated = true;
    Check(ProjectPcAgentRows(menu, profiles).Label(1U) == "PLAY AAAAAAAAAAAAAAAAAAAAAAAA...",
          "play confirmation preserves the truncation indicator");

    // Both snapshot types must reject the same externally malformed shapes.
    const auto rejects = [&menu, &profiles](const auto corrupt)
    {
        auto bad_profiles = profiles;
        corrupt(bad_profiles.profiles, bad_profiles.total_profiles, bad_profiles.visible_profiles);
        auto bad_menu = menu;
        corrupt(bad_menu.characters.characters, bad_menu.characters.total_characters,
                bad_menu.characters.visible_characters);
        return ProjectPcAgentRows(menu, bad_profiles).count == 0U &&
               ProjectPcAgentRows(bad_menu, profiles).count == 0U;
    };
    Check(rejects([](auto &, auto &total, auto &) { total = 1'025U; }),
          "profile and character counts above the snapshot maximum fail closed");
    Check(rejects([](auto &, auto &, auto &visible) { visible = 4U; }) &&
              rejects([](auto &, auto &, auto &visible) { visible = 2U; }) &&
              rejects([](auto &, auto &total, auto &) { total = 0U; }),
          "oversized, short, and empty-total visible counts fail closed");
    Check(rejects([](auto &entries, auto &, auto &) { entries[0].id.reset(); }) &&
              rejects([](auto &entries, auto &, auto &) { entries[1].id = entries[0].id; }) &&
              rejects([](auto &entries, auto &, auto &) { std::swap(entries[0].id, entries[1].id); }),
          "missing, duplicate, and descending snapshot IDs fail closed without renumbering");
    for (const std::uint8_t length : {std::uint8_t{0U}, std::uint8_t{25U}, std::uint8_t{255U}})
        Check(rejects([length](auto &entries, auto &, auto &) { entries[0].label.length = length; }),
              "empty and oversized label lengths fail closed before reading cells");
    for (const auto cell : std::array<unsigned char, 4U>{0U, 0x1fU, 0x7fU, 0xffU})
        Check(rejects([cell](auto &entries, auto &, auto &) { entries[0].label.cells[0] = static_cast<char>(cell); }),
              "control and non-ASCII snapshot cells fail closed");
    menu.page = static_cast<PcAgentPage>(255U);
    Check(ProjectPcAgentRows(menu, profiles).count == 0U, "unknown menu pages return no actionable rows");
    menu.page = PcAgentPage::Unavailable;
    profiles.visible_profiles = 255U;
    Check(labels_are(ProjectPcAgentRows(menu, profiles), {"ERROR - BACK"}),
          "the unavailable page retains only its fixed Back row even for invalid snapshots");
    omega::app::PcAgentRows malformed_rows{};
    malformed_rows.count = 1U;
    malformed_rows.lengths[0] = 33U;
    Check(malformed_rows.Label(0U).empty(), "row borrowing rejects oversized lengths");
    malformed_rows.lengths[0] = 32U;
    Check(malformed_rows.Label(0U).size() == 32U && malformed_rows.Label(1U).empty() &&
              malformed_rows.Label(std::numeric_limits<std::size_t>::max()).empty(),
          "row borrowing accepts the exact cell extent and rejects indices outside count");
    malformed_rows.count = 4U;
    Check(malformed_rows.Label(0U).empty(), "row borrowing rejects a malformed row count");
}

void CheckInputAliasProjection()
{
    constexpr FrontEndInputEdges direct{
        .primary_pressed = false,
        .previous_pressed = true,
        .next_pressed = false,
        .cancel_pressed = false,
    };
    Check(omega::app::ResolveFrontEndInputEdges(FrontEndMode::Main, direct,
              true, true, true, true) ==
              FrontEndInputEdges{
                  .primary_pressed = true,
                  .previous_pressed = true,
                  .next_pressed = true,
                  .cancel_pressed = true,
              },
        "modal input projection maps left/right and contextual fire/target aliases");
    Check(omega::app::ResolveFrontEndInputEdges(
              FrontEndMode::DiagnosticPlay, direct, true, true, true, true) ==
              FrontEndInputEdges{
                  .primary_pressed = false,
                  .previous_pressed = true,
                  .next_pressed = true,
                  .cancel_pressed = false,
              },
        "DiagnosticPlay input projection keeps fire and target out of menu edges");
    Check(omega::app::ResolveFrontEndInputEdges(FrontEndMode::DiagnosticPlay,
              FrontEndInputEdges{
                  .primary_pressed = true,
                  .cancel_pressed = true,
              },
              false, false, false, false) ==
              FrontEndInputEdges{
                  .primary_pressed = true,
                  .cancel_pressed = true,
              },
        "direct confirm and cancel edges remain available in DiagnosticPlay");
}

void CheckBriefingAndInteractiveControlsCards()
{
    const omega::profiles::CampaignSummary empty_summary{};
    const omega::profiles::CampaignSummary active_summary{
        .total_missions_recorded = 3U,
        .completed_missions = 2U,
        .unlocked_missions = 1U,
        .total_objectives_completed = 7U,
        .total_checkpoints_reached = 7U,
        .total_best_score = 12'345U,
        .total_play_milliseconds = 180'000U,
        .total_play_seconds = 180U,
    };
    const omega::profiles::CampaignSummary extreme_summary{
        .total_missions_recorded = std::numeric_limits<std::uint32_t>::max(),
        .completed_missions = std::numeric_limits<std::uint32_t>::max(),
        .unlocked_missions = std::numeric_limits<std::uint32_t>::max(),
        .total_objectives_completed = std::numeric_limits<std::uint32_t>::max(),
        .total_checkpoints_reached = std::numeric_limits<std::uint32_t>::max(),
        .total_best_score = std::numeric_limits<std::uint64_t>::max(),
        .total_play_milliseconds = std::numeric_limits<std::uint64_t>::max(),
        .total_play_seconds = std::numeric_limits<std::uint64_t>::max(),
    };

    const DebugImage briefing_unlocked = omega::app::BuildProjectFrontEndBriefingSummaryImage(
        active_summary, "TRAINING COURTYARD", true);
    const DebugImage briefing_unlocked_repeat = omega::app::BuildProjectFrontEndBriefingSummaryImage(
        active_summary, "TRAINING COURTYARD", true);
    const DebugImage briefing_locked = omega::app::BuildProjectFrontEndBriefingSummaryImage(
        active_summary, "TRAINING COURTYARD", false);
    const DebugImage briefing_empty_progress = omega::app::BuildProjectFrontEndBriefingSummaryImage(
        empty_summary, "TRAINING COURTYARD", true);
    const DebugImage briefing_empty_label = omega::app::BuildProjectFrontEndBriefingSummaryImage(
        active_summary, "", true);
    const DebugImage briefing_long_label = omega::app::BuildProjectFrontEndBriefingSummaryImage(
        extreme_summary, "TRAINING COURTYARD EXTRA LONG SCENE LABEL OVER 24 CHARS", false);
    const std::string hostile_utf8 =
        std::string("Jos") + "\xc3\xa9" + " " + "\xf0\x9f\x98\x80" + " " + "\x80\xe2\x82" + "END";
    const DebugImage briefing_utf8_label = omega::app::BuildProjectFrontEndBriefingSummaryImage(
        active_summary, hostile_utf8, true);

    const std::array<const DebugImage *, 7U> briefing_cards{
        &briefing_unlocked,
        &briefing_unlocked_repeat,
        &briefing_locked,
        &briefing_empty_progress,
        &briefing_empty_label,
        &briefing_long_label,
        &briefing_utf8_label,
    };
    Check(std::ranges::all_of(briefing_cards, [](const DebugImage *image) { return IsOpaqueCard(*image); }),
          "all briefing summary cards are tightly packed opaque 128x72 RGBA8 images");
    Check(briefing_unlocked.rgba8_pixels == briefing_unlocked_repeat.rgba8_pixels &&
              briefing_unlocked.rgba8_pixels.data() != briefing_unlocked_repeat.rgba8_pixels.data(),
          "briefing summary cards are deterministic with independently owned buffers");
    Check(PixelAt(briefing_unlocked, 0U, 0U) == kCyanColor &&
              PixelAt(briefing_unlocked, 4U, 4U) == kBackgroundColor &&
              PixelAt(briefing_unlocked, 9U, 45U) == kAmberColor &&
              PixelAt(briefing_unlocked, 85U, 62U) == kAmberColor &&
              PixelAt(briefing_locked, 9U, 45U) == kCyanColor &&
              PixelAt(briefing_locked, 85U, 62U) == kBackgroundColor &&
              briefing_unlocked.rgba8_pixels != briefing_locked.rgba8_pixels,
          "briefing summary card probes distinguish READY (unlocked) vs LOCKED states");
    Check(briefing_unlocked.rgba8_pixels != briefing_empty_progress.rgba8_pixels &&
              briefing_unlocked.rgba8_pixels != briefing_empty_label.rgba8_pixels,
          "briefing summary card reflects campaign progress and scene label changes");
    Check(PixelAt(briefing_unlocked, 113U, 47U) == kSlateColor &&
              PixelAt(briefing_long_label, 113U, 47U) == kCyanColor &&
              PixelAt(briefing_long_label, 115U, 49U) == kCyanColor,
          "briefing summary card renders truncation indicator '>' only for over-24-cell labels");

    const omega::runtime::InputBindingProfile defaults = omega::runtime::DefaultInputBindingProfile();
    const DebugImage controls_row0_saved =
        omega::app::BuildProjectFrontEndInteractiveControlsImage(defaults, 0U, false);
    const DebugImage controls_row0_saved_repeat =
        omega::app::BuildProjectFrontEndInteractiveControlsImage(defaults, 0U, false);
    const DebugImage controls_row0_dirty =
        omega::app::BuildProjectFrontEndInteractiveControlsImage(defaults, 0U, true);
    const DebugImage controls_row1_saved =
        omega::app::BuildProjectFrontEndInteractiveControlsImage(defaults, 1U, false);
    const DebugImage controls_row5_saved =
        omega::app::BuildProjectFrontEndInteractiveControlsImage(defaults, 5U, false);
    const DebugImage controls_last_saved = omega::app::BuildProjectFrontEndInteractiveControlsImage(
        defaults, omega::runtime::kLogicalInputActionCount - 1U, false);
    const DebugImage controls_oob_clamped =
        omega::app::BuildProjectFrontEndInteractiveControlsImage(defaults, 999U, false);

    omega::runtime::InputBindingProfile rebound = defaults;
    rebound.actions[0].primary = omega::runtime::NeutralControlBinding::Key(omega::runtime::NeutralKeyCode::LeftShift);
    rebound.actions[1].primary = omega::runtime::NeutralControlBinding::Mouse(omega::runtime::NeutralMouseButton::X2);
    rebound.actions[2].primary =
        omega::runtime::NeutralControlBinding::Gamepad(omega::runtime::NeutralGamepadButton::South);
    rebound.actions[3].primary = omega::runtime::NeutralControlBinding::Unbound();
    rebound.actions[4].primary = omega::runtime::NeutralControlBinding{
        .device = omega::runtime::NeutralControlDevice::Keyboard,
        .code = 9999U,
    };
    const DebugImage controls_rebound_top =
        omega::app::BuildProjectFrontEndInteractiveControlsImage(rebound, 1U, true);
    const DebugImage controls_rebound_invalid =
        omega::app::BuildProjectFrontEndInteractiveControlsImage(rebound, 4U, false);

    const std::array<const DebugImage *, 9U> interactive_controls_cards{
        &controls_row0_saved,
        &controls_row0_saved_repeat,
        &controls_row0_dirty,
        &controls_row1_saved,
        &controls_row5_saved,
        &controls_last_saved,
        &controls_oob_clamped,
        &controls_rebound_top,
        &controls_rebound_invalid,
    };
    Check(std::ranges::all_of(interactive_controls_cards, [](const DebugImage *image) { return IsOpaqueCard(*image); }),
          "all interactive controls cards are tightly packed opaque 128x72 RGBA8 images");
    Check(controls_row0_saved.rgba8_pixels == controls_row0_saved_repeat.rgba8_pixels &&
              controls_row0_saved.rgba8_pixels.data() != controls_row0_saved_repeat.rgba8_pixels.data(),
          "interactive controls cards are deterministic with independently owned buffers");
    Check(PixelAt(controls_row0_saved, 9U, 60U) == kCyanColor &&
              PixelAt(controls_row0_dirty, 9U, 60U) == kAmberColor &&
              controls_row0_saved.rgba8_pixels != controls_row0_dirty.rgba8_pixels,
          "interactive controls card distinguishes SAVED vs UNSAVED dirty status bar");
    Check(PixelAt(controls_row0_saved, 9U, 27U) == kAmberColor &&
              PixelAt(controls_row0_saved, 60U, 32U) == kAmberColor &&
              PixelAt(controls_row0_saved, 9U, 38U) == kCyanColor &&
              PixelAt(controls_row1_saved, 9U, 27U) == kCyanColor &&
              PixelAt(controls_row1_saved, 9U, 38U) == kAmberColor &&
              PixelAt(controls_row1_saved, 60U, 43U) == kAmberColor &&
              PixelAt(controls_last_saved, 9U, 49U) == kAmberColor &&
              PixelAt(controls_last_saved, 60U, 54U) == kAmberColor,
          "interactive controls card amber highlight tracks top, centered, and bottom scrolling rows");
    Check(controls_row1_saved.rgba8_pixels != controls_row5_saved.rgba8_pixels &&
              controls_row5_saved.rgba8_pixels != controls_last_saved.rgba8_pixels &&
              controls_oob_clamped.rgba8_pixels == controls_last_saved.rgba8_pixels,
          "interactive controls card scrolls across actions and clamps out-of-range selection safely");
    Check(controls_rebound_top.rgba8_pixels != controls_row1_saved.rgba8_pixels,
          "interactive controls card reflects rebound primary bindings");
}
} // namespace

int main()
{
    CheckModelContract();
    CheckStartupStatePlannerContract();
    CheckReducerAndViewContract();
    CheckExplicitProfileOwnerSelection();
    CheckActiveProfileGateContract();
    CheckRasterContract();
    CheckPcAgentRowsContract();
    CheckInputAliasProjection();
    CheckBriefingAndInteractiveControlsCards();

    if (failures != 0)
    {
        std::cerr << failures << " front-end test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "front-end tests passed\n";
    return EXIT_SUCCESS;
}
