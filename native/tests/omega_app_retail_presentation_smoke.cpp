#include "agent_name_view.h"
#include "opening_movie_player.h"
#include "omega_app.h"
#include "sdl_input_service.h"
#include "virtual_pad_fixture.h"

#include "omega/asset/frontend_ir.h"
#include "omega/content/front_end_screen_bundle.h"
#include "omega/content/retail_front_end_presentation_capability.h"
#include "omega/frontend/compositor_math.h"
#include "omega/runtime/config_service.h"
#include "omega/runtime/content_startup.h"
#include "omega/runtime/input_tracker.h"
#include "omega/runtime/runtime_settings.h"

#include <SDL3/SDL.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omega::content::detail
{
struct RetailFrontEndPresentationCapabilityTestAccess final
{
    // A moved-from capability makes a syntactically valid synthetic bundle fail
    // composition deterministically, without owner data or filesystem access.
    [[nodiscard]] static RetailFrontEndPresentationCapability Make(
        const bool valid = true) noexcept
    {
        RetailFrontEndPresentationCapability capability(
            RetailFrontEndPresentationCapability::ConstructionKey{});
        if (!valid)
        {
            RetailFrontEndPresentationCapability consumed(std::move(capability));
            (void)consumed;
        }
        return capability;
    }
};

struct FrontEndScreenBundleTestAccess final
{
    [[nodiscard]] static FrontEndVisualScope MakeScope(
        asset::FrontendVisualDocumentIR document,
        FrontEndVisualScope::ResourceSet resources,
        FrontEndVisualScope::TextureMap textures)
    {
        return FrontEndVisualScope(
            std::move(document), std::move(resources), std::move(textures));
    }

    [[nodiscard]] static FrontEndScreenBundle MakeBundle(
        asset::FrontendWidgetDocumentIR widget_document,
        std::string primary_scope,
        FrontEndScreenBundle::VisualScopeMap visual_scopes,
        RetailFrontEndPresentationCapability capability)
    {
        return FrontEndScreenBundle(FrontEndScreenKey::Title,
            std::move(widget_document), std::move(primary_scope),
            std::move(visual_scopes), {}, {}, {}, std::move(capability));
    }
};
} // namespace omega::content::detail

namespace omega::app::detail
{
struct OmegaAppTestAccess final
{
    [[nodiscard]] static std::expected<OmegaApp, std::string> Create(
        runtime::ConfigStore config, const runtime::RuntimeSettings& settings,
        std::unique_ptr<OpeningMoviePlayback> opening_movie_playback,
        const runtime::FrontEndPresentationMode presentation_mode)
    {
        return OmegaApp::CreateWithTextureConfigAndOpeningMoviePlayback(
            std::move(config), settings, runtime::ContentStartupState{}, nullptr,
            false, {}, std::nullopt, std::nullopt,
            std::move(opening_movie_playback), presentation_mode);
    }

    [[nodiscard]] static GpuHostSnapshot Gpu(const OmegaApp& app) noexcept
    {
        return app.host_->Snapshot();
    }

    [[nodiscard]] static bool ComposeRetailScreenPresentation(OmegaApp& app,
        const content::FrontEndScreenBundle& bundle,
        const std::uint32_t animation_tick) noexcept
    {
        bool has_animation = false;
        const auto outcome = app.ComposeRetailScreenPresentation(
            bundle, {}, animation_tick, has_animation);
        if (outcome ==
            frontend::presentation::RetailFrontEndPresentOutcome::Published)
        {
            app.retail_animation_tick_ = animation_tick;
            app.retail_screen_has_animation_ = has_animation;
            return true;
        }
        return false;
    }

    static void UpdateRetailFrontEndPresentation(OmegaApp& app,
        const frontend::presentation::RetailFrontEndNavInput& input,
        const PreviewPointerSample* pointer = nullptr,
        const std::optional<std::chrono::nanoseconds> elapsed = std::nullopt) noexcept
    {
        app.UpdateRetailFrontEndPresentation(input, pointer, elapsed);
    }

    static void ForceNextMenuComposition(OmegaApp& app) noexcept
    {
        app.retail_screen_has_animation_ = true;
    }

    static bool OpenStartChoice(OmegaApp& app)
    {
        return app.PublishCreationStart(CreationStart::Training);
    }

    static CreationStart StartChoice(const OmegaApp& app)
    {
        return app.creation_start_;
    }

    static const AgentNameEditor& NameEditor(const OmegaApp& app) noexcept
    {
        return app.creation_name_;
    }

    static bool SetTestProfile(OmegaApp& app, const runtime::InputBindingProfile& profile)
    {
        return app.sdl_input_ && app.sdl_input_->SetBindingProfile(profile);
    }

    static bool HasCreationDeployKey(const OmegaApp& app) noexcept
    {
        if (!app.input_)
            return false;
        for (const auto& binding : app.input_->bindings().bindings())
        {
            if (binding.device == runtime::InputDevice::Keyboard &&
                binding.code == SDL_SCANCODE_F4 &&
                binding.action == OmegaApp::kSandboxBriefingDeployAction)
                return true;
        }
        return false;
    }

    static void SelectVariant(OmegaApp& app, const std::uint32_t variant) noexcept
    {
        app.active_agent_variant_index_ = variant;
    }

    [[nodiscard]] static frontend::presentation::RetailFrontEndNavState RetailNav(
        const OmegaApp& app) noexcept
    {
        return app.retail_nav_;
    }

    [[nodiscard]] static std::optional<
        frontend::presentation::RetailFrontEndNavState>
    RetailComposedNav(const OmegaApp& app) noexcept
    {
        return app.retail_composed_nav_;
    }

    static void InstallRetailBundle(OmegaApp& app,
        const content::FrontEndScreenKey key,
        content::FrontEndScreenBundle bundle) noexcept
    {
        if (auto* const slot = app.RetailBundleSlotForScreen(key))
            *slot = std::move(bundle);
    }

    [[nodiscard]] static std::size_t SelectableButtonCount(
        const content::FrontEndScreenBundle& bundle)
    {
        return OmegaApp::RetailScreenSelectableButtons(bundle).size();
    }

    static void ClearRetailBundle(
        OmegaApp& app, const content::FrontEndScreenKey key) noexcept
    {
        if (auto* const slot = app.RetailBundleSlotForScreen(key))
            slot->reset();
    }

    static void BeginRetailFrontEndPresentation(OmegaApp& app,
        const std::optional<content::FrontEndScreenKey> requested,
        const bool override_requested) noexcept
    {
        app.BeginRetailFrontEndPresentation(requested, override_requested);
    }

    [[nodiscard]] static bool RetailPreviewActive(
        const OmegaApp& app) noexcept
    {
        return app.RetailPreviewActive();
    }

    static void SetFrontEndMode(
        OmegaApp& app, const FrontEndMode mode) noexcept
    {
        app.front_end_state_.mode = mode;
    }

    static void LoadRetailFrontEndBundleIfEnabled(OmegaApp& app) noexcept
    {
        app.LoadRetailFrontEndBundleIfEnabled();
    }

    [[nodiscard]] static bool RetailFrontEndBundleAttempted(
        const OmegaApp& app) noexcept
    {
        return app.retail_front_end_bundle_attempted_;
    }

    static void BreakRetailTextureInvariant(OmegaApp& app) noexcept
    {
        app.retail_front_end_texture_ = runtime::RenderTextureHandle{};
    }

    static void ForceRetailTextureUpdateFailure(OmegaApp& app) noexcept
    {
        app.retail_front_end_texture_valid_ = true;
        app.retail_front_end_texture_ = runtime::RenderTextureHandle{};
    }

    static void ForceStaleRetailTextureGeneration(OmegaApp& app) noexcept
    {
        // Keep the preview active, but make the pool reject the actual update.
        auto& generation = app.retail_front_end_texture_.generation;
        generation = generation == std::numeric_limits<std::uint64_t>::max()
            ? generation - 1U : generation + 1U;
    }

    static void RestoreRetailTextureInvariant(
        OmegaApp& app, const runtime::RenderTextureHandle texture) noexcept
    {
        app.retail_front_end_texture_ = texture;
    }

    [[nodiscard]] static std::expected<void,
        runtime::FrontEndPresentationGateError>
    AuthorizeFrontEnd(const OmegaApp& app) noexcept
    {
        return app.AuthorizeCurrentFrontEndPresentation();
    }

    [[nodiscard]] static std::span<const runtime::RenderTextureBlitCommand>
    CurrentFrontEndDrawCommands(const OmegaApp& app) noexcept
    {
        return app.CurrentFrontEndDrawList().commands();
    }

    [[nodiscard]] static const runtime::RenderMeshDrawList&
    CurrentFrontEndMeshDrawList(const OmegaApp& app) noexcept
    {
        return app.CurrentFrontEndMeshDrawList();
    }

    [[nodiscard]] static runtime::RenderTextureHandle RetailFrontEndTexture(
        const OmegaApp& app) noexcept
    {
        return app.retail_front_end_texture_;
    }

    [[nodiscard]] static std::span<const runtime::RenderTextureBlitCommand>
    RetailFrontEndDrawCommands(const OmegaApp& app) noexcept
    {
        return app.retail_front_end_draw_list_.commands();
    }

    static void ReplaceRetailFrontEndDrawList(
        OmegaApp& app, runtime::RenderDrawList draw_list) noexcept
    {
        app.retail_front_end_draw_list_ = std::move(draw_list);
    }

    static void ClearRetailFrontEndDrawList(OmegaApp& app) noexcept
    {
        app.retail_front_end_draw_list_ = runtime::RenderDrawList{};
    }

    [[nodiscard]] static bool RetailFrontEndReady(
        const OmegaApp& app) noexcept
    {
        return app.retail_front_end_ready_;
    }

    [[nodiscard]] static bool RetailScreenHasAnimation(
        const OmegaApp& app) noexcept
    {
        return app.retail_screen_has_animation_;
    }

    [[nodiscard]] static bool PcControlsOpen(const OmegaApp& app) noexcept
    {
        return app.telemetry_and_panel_state_ &&
               app.telemetry_and_panel_state_->pc_controls != nullptr;
    }

    [[nodiscard]] static const auto* Controls(const OmegaApp& app) noexcept
    {
        return app.telemetry_and_panel_state_->pc_controls.get();
    }

    static bool InstallMoviePage(OmegaApp& app)
    {
        auto& browser = app.telemetry_and_panel_state_->pc_controls->movies.emplace();
        for (unsigned i = 0U; i < 9U; ++i)
            if (!browser.Append("generated" + std::to_string(i) + ".pss", 128U))
                return false;
        browser.Step(true, true);
        return app.RefreshPcControls();
    }

    // Exercise the actual panel reducer without access to a writable profile.
    static void EditControls(OmegaApp& app, const InputPumpResult& input)
    {
        app.telemetry_and_panel_state_->resolved_input_profile_path.reset();
        app.HandlePcControls(input);
    }

    [[nodiscard]] static bool PcControlsOwnPresentation(const OmegaApp& app) noexcept
    {
        if (!PcControlsOpen(app))
            return false;
        const auto& panel = *app.telemetry_and_panel_state_->pc_controls;
        return panel.texture.valid() && !panel.draw_list.empty() &&
               app.CurrentFrontEndDrawList().commands().data() ==
                   panel.draw_list.commands().data();
    }

    static void SetRetailAnimationTick(
        OmegaApp& app, const std::uint32_t tick) noexcept
    {
        app.retail_animation_tick_ = tick;
    }

    [[nodiscard]] static std::uint32_t RetailAnimationTick(
        const OmegaApp& app) noexcept
    {
        return app.retail_animation_tick_;
    }

    [[nodiscard]] static runtime::FrameSchedulerConfig FrameConfig(
        const OmegaApp& app) noexcept
    {
        return app.frame_scheduler_->Snapshot().config;
    }

    [[nodiscard]] static std::chrono::nanoseconds RetailAnimationRemainder(
        const OmegaApp& app) noexcept
    {
        return app.retail_animation_remainder_;
    }

    static void OverrideNextRunElapsed(
        OmegaApp& app, const std::chrono::nanoseconds elapsed) noexcept
    {
        app.next_run_elapsed_override_for_testing_ = elapsed;
    }

    [[nodiscard]] static simulation::SimulationState Simulation(
        const OmegaApp& app) noexcept
    {
        return app.simulation_->Snapshot();
    }

    [[nodiscard]] static BootSequenceState BootSequence(
        const OmegaApp& app) noexcept
    {
        return app.boot_sequence_state_;
    }

    [[nodiscard]] static bool HasOpeningMoviePlayback(
        const OmegaApp& app) noexcept
    {
        return app.opening_movie_player_ != nullptr;
    }

    [[nodiscard]] static bool HasOpeningMovieTexture(
        const OmegaApp& app) noexcept
    {
        return app.opening_movie_texture_.valid();
    }
};
} // namespace omega::app::detail

namespace
{
using omega::app::GpuHostSnapshot;
using omega::app::OpeningMoviePlayback;
using omega::app::OpeningMoviePlayerError;
using omega::app::OpeningMoviePlayerStatus;
using omega::app::OpeningMoviePlayerUpdate;
using omega::app::OmegaApp;
using omega::app::detail::OmegaAppTestAccess;
using omega::asset::Float3IR;
using omega::asset::FrontendColorRgba8IR;
using omega::asset::FrontendTriangleIR;
using omega::asset::FrontendVisualNodeIR;
using omega::asset::FrontendWidgetBindingIR;
using omega::asset::FrontendWidgetIR;
using omega::asset::FrontendWidgetKind;
using omega::content::FrontEndScreenBundle;
using omega::content::FrontEndVisualScope;
using omega::content::detail::FrontEndScreenBundleTestAccess;
using omega::content::detail::RetailFrontEndPresentationCapabilityTestAccess;
using omega::frontend::kIdentityAffineTransform12;

constexpr std::uint32_t kMovieWidth = 2U;
constexpr std::uint32_t kMovieHeight = 2U;
constexpr std::uint64_t kMovieLogicalBytes =
    static_cast<std::uint64_t>(kMovieWidth) * kMovieHeight * 4U;
constexpr std::uint64_t kMovieSafetyTicks = 60'000'000U;
constexpr std::string_view kUnavailableError =
    "front-end presentation [presentation-unavailable]: retail front-end presentation is unavailable";

int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

struct GeneratedMovieObservation final
{
    std::size_t advance_calls = 0U;
    std::size_t destruction_count = 0U;
};

class GeneratedOpeningMovie final : public OpeningMoviePlayback
{
public:
    explicit GeneratedOpeningMovie(
        std::shared_ptr<GeneratedMovieObservation> observation)
        : observation_(std::move(observation))
    {
        frame_.width = kMovieWidth;
        frame_.height = kMovieHeight;
        frame_.pixels.resize(
            static_cast<std::size_t>(kMovieLogicalBytes), std::byte{0});
        for (std::size_t alpha = 3U; alpha < frame_.pixels.size(); alpha += 4U)
            frame_.pixels[alpha] = std::byte{255};
    }

    ~GeneratedOpeningMovie() noexcept override
    {
        ++observation_->destruction_count;
    }

    [[nodiscard]] std::expected<OpeningMoviePlayerUpdate,
        OpeningMoviePlayerError>
    Advance(const std::chrono::nanoseconds) override
    {
        ++observation_->advance_calls;
        const bool first_frame = observation_->advance_calls == 1U;
        return OpeningMoviePlayerUpdate{
            .status = first_frame ? OpeningMoviePlayerStatus::Playing
                                  : OpeningMoviePlayerStatus::Completed,
            .frame_updated = first_frame,
            .current_frame = &frame_,
        };
    }

    [[nodiscard]] std::expected<std::uint64_t, OpeningMoviePlayerError>
    ReadAudioFrames(const std::span<std::int16_t>) override
    {
        return 0U;
    }

    [[nodiscard]] bool audio_finished() const noexcept override
    {
        return true;
    }

    [[nodiscard]] std::uint32_t width() const noexcept override
    {
        return kMovieWidth;
    }

    [[nodiscard]] std::uint32_t height() const noexcept override
    {
        return kMovieHeight;
    }

    [[nodiscard]] std::uint64_t safety_duration_ticks() const noexcept override
    {
        return kMovieSafetyTicks;
    }

private:
    std::shared_ptr<GeneratedMovieObservation> observation_;
    omega::media::Rgba8VideoFrame frame_;
};

[[nodiscard]] omega::runtime::RuntimeSettings TestSettings()
{
    omega::runtime::RuntimeSettings settings;
    settings.jobs.worker_count = 1U;
    settings.jobs.max_pending_jobs = 8U;
    settings.frame.simulation_step = omega::runtime::kMinimumSimulationStep;
    settings.frame.max_steps_per_frame = 8U;
    settings.frame.max_frame_delta =
        omega::runtime::kMinimumSimulationStep * 8;
    settings.max_input_events_per_frame =
        omega::runtime::InputTracker::kMaxEventsPerFrameLimit;
    return settings;
}

[[nodiscard]] FrontendVisualNodeIR MakeQuad(std::string identifier,
    const float half_width, const float half_height,
    const FrontendColorRgba8IR color)
{
    return FrontendVisualNodeIR{
        .identifier = std::move(identifier),
        .transform_values = kIdentityAffineTransform12.column_vectors,
        .positions = {
            Float3IR{.x = -half_width, .y = half_height, .z = 17.0F},
            Float3IR{.x = half_width, .y = half_height, .z = 17.0F},
            Float3IR{.x = half_width, .y = -half_height, .z = 17.0F},
            Float3IR{.x = -half_width, .y = -half_height, .z = 17.0F},
        },
        .uvs = {{.u = 0.0F, .v = 0.0F}},
        .colors = {color},
        .triangles = {
            FrontendTriangleIR{
                .position_indices = {0U, 1U, 2U},
                .uv_indices = {0U, 0U, 0U},
                .color_indices = {0U, 0U, 0U},
            },
            FrontendTriangleIR{
                .position_indices = {0U, 2U, 3U},
                .uv_indices = {0U, 0U, 0U},
                .color_indices = {0U, 0U, 0U},
            },
        },
    };
}

[[nodiscard]] FrontendWidgetIR MakeWidget(std::string identifier)
{
    return FrontendWidgetIR{
        .kind = FrontendWidgetKind::Container,
        .identifier = std::move(identifier),
        .rectangle = {
            .left = -320.0F,
            .top = 224.0F,
            .width = 640.0F,
            .height = 448.0F,
        },
        .visible = true,
        .enabled = true,
        .binding = FrontendWidgetBindingIR{
            .transform_values = kIdentityAffineTransform12.column_vectors,
        },
    };
}

[[nodiscard]] FrontEndScreenBundle MakeAnimatedOpacityBundle()
{
    FrontendVisualNodeIR root = MakeQuad("ROOT_root", 320.0F, 224.0F,
        FrontendColorRgba8IR{
            .red = 16U,
            .green = 16U,
            .blue = 16U,
            .alpha = 255U,
        });
    FrontendVisualNodeIR child = MakeQuad("LOGO", 120.0F, 90.0F,
        FrontendColorRgba8IR{
            .red = 240U,
            .green = 48U,
            .blue = 48U,
            .alpha = 255U,
        });
    child.animation_tracks.push_back(omega::asset::FrontendScalarAnimationTrackIR{
        .target = omega::asset::FrontendScalarAnimationTarget::Opacity,
        .keys = {
            omega::asset::FrontendScalarAnimationKeyIR{
                .timeline_tick = 0.0F,
                .value = 1.0F,
            },
            omega::asset::FrontendScalarAnimationKeyIR{
                .timeline_tick = 20.0F,
                .value = 0.0F,
            },
        },
    });
    root.children.push_back(std::move(child));

    omega::asset::FrontendVisualDocumentIR document{.root = std::move(root)};
    auto scope = FrontEndScreenBundleTestAccess::MakeScope(std::move(document),
        FrontEndVisualScope::ResourceSet{"ROOT_root", "LOGO"}, {});
    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE", std::move(scope));

    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    root_widget.children.push_back(MakeWidget("LOGO"));
    return FrontEndScreenBundleTestAccess::MakeBundle(
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make());
}

// One composable screen with a visible button routing to CreateAgent. Moving
// only the capability creates an otherwise identical uncomposable candidate.
[[nodiscard]] FrontEndScreenBundle MakeRoutingBundle(
    const bool valid_capability, const bool hidden_button_ancestor = false,
    const bool pointer_routes = false, const bool disable_first_button = false,
    const bool creation_rows = false)
{
    FrontendVisualNodeIR root = MakeQuad("ROOT_root", 320.0F, 224.0F,
        FrontendColorRgba8IR{
            .red = 24U,
            .green = 24U,
            .blue = 24U,
            .alpha = 255U,
        });
    omega::asset::FrontendVisualDocumentIR document{.root = std::move(root)};
    auto scope = FrontEndScreenBundleTestAccess::MakeScope(std::move(document),
        FrontEndVisualScope::ResourceSet{"ROOT_root"}, {});
    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE", std::move(scope));

    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    if (pointer_routes)
    {
        // This full-screen button must acquire neither an ordinal nor a hit.
        FrontendWidgetIR hidden = MakeWidget("hidden-pointer-parent");
        hidden.visible = false;
        FrontendWidgetIR hidden_button = MakeWidget("hidden-pointer-button");
        hidden_button.kind = FrontendWidgetKind::Button;
        hidden.children.push_back(std::move(hidden_button));
        root_widget.children.push_back(std::move(hidden));
    }
    FrontendWidgetIR button = MakeWidget(creation_rows ? "gender" : "newagent");
    button.kind = FrontendWidgetKind::Button;
    button.enabled = !disable_first_button;
    if (pointer_routes)
        button.rectangle = {.left = -220.0F, .top = 100.0F,
            .width = 160.0F, .height = 80.0F};
    if (hidden_button_ancestor)
    {
        FrontendWidgetIR hidden = MakeWidget("hidden");
        hidden.visible = false;
        hidden.children.push_back(std::move(button));
        root_widget.children.push_back(std::move(hidden));
    }
    else
    {
        root_widget.children.push_back(std::move(button));
    }
    if (creation_rows)
    {
        for (const auto* id : {"randomize", "body", "head", "name"})
        {
            auto row = MakeWidget(id);
            row.kind = FrontendWidgetKind::Button;
            root_widget.children.push_back(std::move(row));
        }
    }
    else if (pointer_routes)
    {
        FrontendWidgetIR load = MakeWidget("loadagent");
        load.kind = FrontendWidgetKind::Button;
        load.rectangle = {.left = 60.0F, .top = 100.0F,
            .width = 160.0F, .height = 80.0F};
        root_widget.children.push_back(std::move(load));
    }
    return FrontEndScreenBundleTestAccess::MakeBundle(
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(valid_capability));
}

// Synthetic widget identifiers exercise local preview routing, not owner data.
[[nodiscard]] FrontEndScreenBundle MakeOptionsBundle(
    std::string identifier = "options", const bool enabled = true,
    const bool visible = true)
{
    auto visual = MakeQuad("ROOT_root", 320.0F, 224.0F,
        FrontendColorRgba8IR{.red = 24U, .green = 24U, .blue = 24U, .alpha = 255U});
    visual.animation_tracks.push_back(omega::asset::FrontendScalarAnimationTrackIR{
        .target = omega::asset::FrontendScalarAnimationTarget::Opacity,
        .keys = {{.timeline_tick = 0.0F, .value = 1.0F},
                 {.timeline_tick = 200.0F, .value = 0.5F}},
    });
    auto scope = FrontEndScreenBundleTestAccess::MakeScope(
        omega::asset::FrontendVisualDocumentIR{.root = std::move(visual)},
        FrontEndVisualScope::ResourceSet{"ROOT_root"}, {});
    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE", std::move(scope));
    auto root = MakeWidget("ROOT");
    auto unrelated = MakeWidget("unrelated");
    unrelated.kind = FrontendWidgetKind::Button;
    root.children.push_back(std::move(unrelated));
    auto options = MakeWidget(std::move(identifier));
    options.kind = FrontendWidgetKind::Button;
    options.enabled = enabled;
    options.visible = visible;
    root.children.push_back(std::move(options));
    return FrontEndScreenBundleTestAccess::MakeBundle(
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make());
}

[[nodiscard]] std::expected<OmegaApp, std::string> CreateRetailApp(
    std::unique_ptr<OpeningMoviePlayback> playback)
{
    auto config = omega::runtime::ParseConfigText("");
    if (!config)
        return std::unexpected("test config: " + config.error());
    return OmegaAppTestAccess::Create(std::move(*config), TestSettings(),
        std::move(playback),
        omega::runtime::FrontEndPresentationMode::RetailRequired);
}

[[nodiscard]] std::expected<OmegaApp, std::string> CreateDiagnosticApp(
    std::unique_ptr<OpeningMoviePlayback> playback)
{
    auto config = omega::runtime::ParseConfigText("");
    if (!config)
        return std::unexpected("test config: " + config.error());
    return OmegaAppTestAccess::Create(std::move(*config), TestSettings(),
        std::move(playback),
        omega::runtime::FrontEndPresentationMode::DeveloperDiagnostics);
}

[[nodiscard]] bool SameSimulationState(
    const omega::simulation::SimulationState& left,
    const omega::simulation::SimulationState& right) noexcept
{
    return left.completed_steps == right.completed_steps &&
           left.simulated_time == right.simulated_time &&
           left.alive_entities == right.alive_entities;
}

void CheckAnimatedRetailFrameTextureReuse()
{
    constexpr std::uint64_t logical_bytes =
        static_cast<std::uint64_t>(omega::frontend::kCanonicalRasterWidth) *
        omega::frontend::kCanonicalRasterHeight * 4U;

    {
        auto app = CreateDiagnosticApp(nullptr);
        Check(app.has_value(),
            "retail-required host starts for animated texture-reuse coverage");
        if (!app)
            return;

    const FrontEndScreenBundle bundle = MakeAnimatedOpacityBundle();
    const GpuHostSnapshot before = OmegaAppTestAccess::Gpu(*app);
    Check(!OmegaAppTestAccess::RetailFrontEndReady(*app) &&
              !OmegaAppTestAccess::RetailFrontEndTexture(*app).valid() &&
              OmegaAppTestAccess::RetailFrontEndDrawCommands(*app).empty(),
        "animated retail presentation starts without a published texture");

    Check(OmegaAppTestAccess::ComposeRetailScreenPresentation(
              *app, bundle, 0U),
        "the first animated compose reports publication");
    const GpuHostSnapshot first = OmegaAppTestAccess::Gpu(*app);
    const auto first_texture = OmegaAppTestAccess::RetailFrontEndTexture(*app);
    const auto first_commands =
        OmegaAppTestAccess::RetailFrontEndDrawCommands(*app);
    const bool first_published =
        OmegaAppTestAccess::RetailFrontEndReady(*app) &&
        OmegaAppTestAccess::RetailScreenHasAnimation(*app) &&
        first_texture.valid() && first_commands.size() == 1U &&
        first_commands.front().texture == first_texture;
    Check(first_published,
        "the first animated compose publishes one texture and draw command");
    Check(first.successful_uploads == before.successful_uploads + 1U &&
              first.successful_upload_logical_bytes ==
                  before.successful_upload_logical_bytes + logical_bytes &&
              first.successful_updates == before.successful_updates &&
              first.successful_update_logical_bytes ==
                  before.successful_update_logical_bytes &&
              first.successful_releases == before.successful_releases &&
              first.textures.slot_capacity == before.textures.slot_capacity &&
              first.textures.free_slots + 1U == before.textures.free_slots &&
              first.textures.reserved_slots == before.textures.reserved_slots &&
              first.textures.resident_slots ==
                  before.textures.resident_slots + 1U &&
              first.textures.retired_slots == before.textures.retired_slots &&
              first.textures.reserved_logical_bytes ==
                  before.textures.reserved_logical_bytes &&
              first.textures.resident_logical_bytes ==
                  before.textures.resident_logical_bytes + logical_bytes,
        "the first animated compose performs exactly one resident upload");
    if (!first_published)
        return;

    const omega::runtime::RenderTextureBlitCommand first_command =
        first_commands.front();
    omega::runtime::RenderTextureBlitCommand sentinel_command = first_command;
    sentinel_command.filter_mode =
        first_command.filter_mode == omega::runtime::RenderTextureFilterMode::Nearest
        ? omega::runtime::RenderTextureFilterMode::Linear
        : omega::runtime::RenderTextureFilterMode::Nearest;
    auto sentinel_draw_list = omega::runtime::RenderDrawList::Create(
        std::span<const omega::runtime::RenderTextureBlitCommand>{
            &sentinel_command, 1U});
    Check(sentinel_draw_list.has_value(),
        "the distinctive retail draw-list sentinel is valid");
    if (!sentinel_draw_list)
        return;
    OmegaAppTestAccess::ReplaceRetailFrontEndDrawList(
        *app, std::move(*sentinel_draw_list));

    Check(OmegaAppTestAccess::ComposeRetailScreenPresentation(
              *app, bundle, 20U),
        "the second animated compose reports publication");
    const GpuHostSnapshot second = OmegaAppTestAccess::Gpu(*app);
    const auto second_commands =
        OmegaAppTestAccess::RetailFrontEndDrawCommands(*app);
    Check(OmegaAppTestAccess::RetailFrontEndReady(*app) &&
              OmegaAppTestAccess::RetailScreenHasAnimation(*app) &&
              OmegaAppTestAccess::RetailFrontEndTexture(*app) ==
                  first_texture &&
              second_commands.size() == 1U &&
              second_commands.front() == sentinel_command,
        "the second animated compose preserves the handle and sentinel draw list");
        Check(second.successful_uploads == first.successful_uploads &&
                  second.successful_upload_logical_bytes ==
                      first.successful_upload_logical_bytes &&
                  second.successful_updates == first.successful_updates + 1U &&
                  second.successful_update_logical_bytes ==
                      first.successful_update_logical_bytes + logical_bytes &&
                  second.successful_releases == first.successful_releases &&
                  second.textures == first.textures,
            "the second animated compose updates in place without upload, release, or residency churn");
    }

    // Verify end-to-end UpdateRetailFrontEndPresentation advances animated ticks
    // in place without uploading or releasing textures.
    {
        auto live = CreateDiagnosticApp(nullptr);
        Check(live.has_value(),
            "diagnostic host starts for live animated UpdateRetailFrontEndPresentation coverage");
        if (live)
        {
            OmegaAppTestAccess::InstallRetailBundle(
                *live, omega::content::FrontEndScreenKey::Title,
                MakeAnimatedOpacityBundle());
            OmegaAppTestAccess::BeginRetailFrontEndPresentation(
                *live, std::nullopt, false);
            const auto initial_handle =
                OmegaAppTestAccess::RetailFrontEndTexture(*live);
            const GpuHostSnapshot after_begin = OmegaAppTestAccess::Gpu(*live);
            const std::uint32_t tick_before =
                OmegaAppTestAccess::RetailAnimationTick(*live);
            Check(OmegaAppTestAccess::RetailPreviewActive(*live) &&
                      OmegaAppTestAccess::RetailScreenHasAnimation(*live) &&
                      initial_handle.valid(),
                "animated Title preview publishes cleanly via BeginRetailFrontEndPresentation");

            OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
                *live, omega::frontend::presentation::RetailFrontEndNavInput{});
            OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
                *live, omega::frontend::presentation::RetailFrontEndNavInput{});
            const GpuHostSnapshot after_ticks = OmegaAppTestAccess::Gpu(*live);
            Check(OmegaAppTestAccess::RetailFrontEndTexture(*live) == initial_handle &&
                      OmegaAppTestAccess::RetailAnimationTick(*live) == tick_before + 2U &&
                      after_ticks.successful_uploads == after_begin.successful_uploads &&
                      after_ticks.successful_releases == after_begin.successful_releases &&
                      after_ticks.successful_updates == after_begin.successful_updates + 2U &&
                      after_ticks.textures == after_begin.textures,
                "repeated UpdateRetailFrontEndPresentation ticks update the resident texture in place");
        }
    }
}

void CheckElapsedRetailAnimation()
{
    using namespace std::chrono;
    auto app = CreateDiagnosticApp(nullptr);
    Check(app.has_value(), "diagnostic host starts for elapsed menu animation coverage");
    if (!app)
        return;
    OmegaAppTestAccess::InstallRetailBundle(
        *app, omega::content::FrontEndScreenKey::Title, MakeAnimatedOpacityBundle());
    OmegaAppTestAccess::BeginRetailFrontEndPresentation(*app, std::nullopt, false);
    Check(OmegaAppTestAccess::RetailPreviewActive(*app) &&
              OmegaAppTestAccess::RetailScreenHasAnimation(*app),
        "elapsed animation fixture publishes an animated menu");
    if (!OmegaAppTestAccess::RetailPreviewActive(*app))
        return;

    const auto config = OmegaAppTestAccess::FrameConfig(*app);
    const auto step = config.simulation_step;
    // Subtract the first half instead of assuming an even nanosecond step.
    const auto first_half = step / 2;
    const auto second_half = step - first_half;
    const auto initial_tick = OmegaAppTestAccess::RetailAnimationTick(*app);
    const auto initial_gpu = OmegaAppTestAccess::Gpu(*app);
    const auto texture = OmegaAppTestAccess::RetailFrontEndTexture(*app);
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, nullptr, first_half);
    Check(OmegaAppTestAccess::RetailAnimationTick(*app) == initial_tick &&
              OmegaAppTestAccess::RetailAnimationRemainder(*app) == first_half &&
              OmegaAppTestAccess::Gpu(*app).successful_updates == initial_gpu.successful_updates,
        "the first split half retains elapsed time without advancing or updating the GPU");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, nullptr, second_half);
    Check(OmegaAppTestAccess::RetailAnimationTick(*app) == initial_tick + 1U &&
              OmegaAppTestAccess::RetailAnimationRemainder(*app) == nanoseconds::zero() &&
              OmegaAppTestAccess::Gpu(*app).successful_updates == initial_gpu.successful_updates + 1U,
        "two precisely split halves advance one animation tick and publish once");

    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, nullptr, step * 3);
    const auto after_three = OmegaAppTestAccess::Gpu(*app);
    Check(OmegaAppTestAccess::RetailAnimationTick(*app) == initial_tick + 4U &&
              OmegaAppTestAccess::RetailAnimationRemainder(*app) == nanoseconds::zero() &&
              after_three.successful_updates == initial_gpu.successful_updates + 2U,
        "a three-step elapsed interval advances three animation ticks with one publication");

    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, nullptr, first_half);
    const auto before_nonpositive = OmegaAppTestAccess::Gpu(*app);
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, nullptr, nanoseconds::zero());
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, nullptr, nanoseconds{-1});
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, nullptr, nanoseconds::min());
    Check(OmegaAppTestAccess::RetailAnimationTick(*app) == initial_tick + 4U &&
              OmegaAppTestAccess::RetailAnimationRemainder(*app) == first_half &&
              OmegaAppTestAccess::Gpu(*app).successful_updates == before_nonpositive.successful_updates,
        "zero and negative elapsed preserve a pending half-step without publication");

    OmegaAppTestAccess::ForceStaleRetailTextureGeneration(*app);
    Check(OmegaAppTestAccess::RetailPreviewActive(*app),
        "a stale nonzero texture generation reaches the GPU publication path");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, {}, nullptr, step + second_half);
    OmegaAppTestAccess::RestoreRetailTextureInvariant(*app, texture);
    Check(OmegaAppTestAccess::RetailAnimationTick(*app) == initial_tick + 4U &&
              OmegaAppTestAccess::RetailAnimationRemainder(*app) == first_half &&
              OmegaAppTestAccess::Gpu(*app).successful_updates == before_nonpositive.successful_updates,
        "failed GPU publication preserves the tick and the preexisting elapsed remainder");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, nullptr, second_half);
    Check(OmegaAppTestAccess::RetailAnimationTick(*app) == initial_tick + 5U &&
              OmegaAppTestAccess::RetailAnimationRemainder(*app) == nanoseconds::zero() &&
              OmegaAppTestAccess::Gpu(*app).successful_updates == before_nonpositive.successful_updates + 1U,
        "recovery completes the preserved half-step without retaining rejected elapsed time");

    const auto before_clamp = OmegaAppTestAccess::Gpu(*app);
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, nullptr, nanoseconds::max());
    const auto clamped_ticks = static_cast<std::uint32_t>(config.max_frame_delta / step);
    Check(OmegaAppTestAccess::RetailAnimationTick(*app) == initial_tick + 5U + clamped_ticks &&
              OmegaAppTestAccess::RetailAnimationRemainder(*app) == config.max_frame_delta % step &&
              OmegaAppTestAccess::Gpu(*app).successful_updates == before_clamp.successful_updates + 1U,
        "maximum elapsed clamps to the scheduler frame limit and publishes once");

    OmegaAppTestAccess::SetRetailAnimationTick(*app, std::numeric_limits<std::uint32_t>::max() - 1U);
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, nullptr, step * 3);
    Check(OmegaAppTestAccess::RetailAnimationTick(*app) == std::numeric_limits<std::uint32_t>::max(),
        "a multi-step animation interval saturates at UINT32_MAX without wrapping");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, nullptr, step);
    Check(OmegaAppTestAccess::RetailAnimationTick(*app) == std::numeric_limits<std::uint32_t>::max(),
        "further elapsed time keeps the saturated animation tick");
    const auto final_gpu = OmegaAppTestAccess::Gpu(*app);
    Check(OmegaAppTestAccess::RetailFrontEndTexture(*app) == texture &&
              final_gpu.successful_uploads == initial_gpu.successful_uploads &&
              final_gpu.successful_releases == initial_gpu.successful_releases &&
              final_gpu.textures == initial_gpu.textures,
        "elapsed animation retains the resident texture without uploads or releases");
}

void CheckRunPropagatesRetailAnimationElapsed()
{
    auto app = CreateDiagnosticApp(nullptr);
    Check(app.has_value(), "diagnostic host starts for Run menu elapsed propagation");
    if (!app)
        return;
    OmegaAppTestAccess::InstallRetailBundle(
        *app, omega::content::FrontEndScreenKey::Title, MakeAnimatedOpacityBundle());
    OmegaAppTestAccess::BeginRetailFrontEndPresentation(*app, std::nullopt, false);
    const auto initial_tick = OmegaAppTestAccess::RetailAnimationTick(*app);
    const auto step = OmegaAppTestAccess::FrameConfig(*app).simulation_step;
    OmegaAppTestAccess::OverrideNextRunElapsed(*app, step * 3);
    const auto run = app->Run(1);
    Check(run && run->rendered_frames == 1 &&
              OmegaAppTestAccess::RetailAnimationTick(*app) == initial_tick + 3U &&
              OmegaAppTestAccess::RetailAnimationRemainder(*app) == std::chrono::nanoseconds::zero(),
        "Run propagates its measured elapsed override to the animated menu");
}

// Every edge goes through SDL and Run; a fixed elapsed override makes modal
// animation assertions independent of GPU timing. No save command is injected.
void PumpOptionsKey(OmegaApp& app, const SDL_Scancode key, const bool pressed)
{
    SDL_Event event{};
    event.type = pressed ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.scancode = key;
    event.key.down = pressed;
    Check(SDL_PushEvent(&event), "Options keyboard event enqueues");
    OmegaAppTestAccess::OverrideNextRunElapsed(
        app, OmegaAppTestAccess::FrameConfig(app).simulation_step);
    const auto run = app.Run(1);
    Check(run && run->rendered_frames == 1U && !run->quit_requested,
        "Options keyboard frame renders without quitting");
}

// The Options fixtures own a real, visible window, and Run drains the whole SDL
// queue. Real cursor motion over that window would hover-select on an idle
// frame, and a real focus loss would clear the pending command, so
// keyboard-only scenarios disable those OS event types for their duration.
// SDL_SetEventEnabled(type, false) also discards already-queued events of that
// type. Construct after the app (SDL_Quit resets the enabled set) so the prior
// state is restored before the app shuts SDL down.
// Ownership: none; holds only the prior enabled flags. Not copyable or movable.
// Thread affinity: the SDL event thread (the test's main thread).
class ScopedOsPointerAndFocusEventsDisabled final
{
public:
    enum class Motion : bool
    {
        Disabled,
        Enabled,
    };

    explicit ScopedOsPointerAndFocusEventsDisabled(
        const Motion motion = Motion::Disabled) noexcept
    {
        for (std::size_t index = 0U; index < kTypes.size(); ++index)
        {
            was_enabled_[index] = SDL_EventEnabled(kTypes[index]);
            if (kTypes[index] != static_cast<Uint32>(SDL_EVENT_MOUSE_MOTION) ||
                motion == Motion::Disabled)
                SDL_SetEventEnabled(kTypes[index], false);
        }
    }

    ~ScopedOsPointerAndFocusEventsDisabled() noexcept
    {
        for (std::size_t index = 0U; index < kTypes.size(); ++index)
            SDL_SetEventEnabled(kTypes[index], was_enabled_[index]);
    }

    ScopedOsPointerAndFocusEventsDisabled(
        const ScopedOsPointerAndFocusEventsDisabled&) = delete;
    ScopedOsPointerAndFocusEventsDisabled& operator=(
        const ScopedOsPointerAndFocusEventsDisabled&) = delete;

private:
    static constexpr std::array<Uint32, 5U> kTypes{
        SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_BUTTON_DOWN,
        SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_WHEEL,
        SDL_EVENT_WINDOW_FOCUS_LOST};
    std::array<bool, 5U> was_enabled_{};
};

enum class OsMotionDelivery
{
    NoWindow,
    Dropped,
    Queued,
};

// Delivers pointer motion over the center of the app window the way SDL's own
// mouse sender does: it consults SDL_EventEnabled and only then queues.
// SDL_PushEvent itself does not apply that gate, so pushing unconditionally
// would bypass the guard above and prove nothing about real OS motion. The
// real cursor is never moved.
[[nodiscard]] OsMotionDelivery DeliverOsStyleMotionOverWindowCenter() noexcept
{
    int window_count = 0;
    SDL_Window** const windows = SDL_GetWindows(&window_count);
    if (windows == nullptr)
        return OsMotionDelivery::NoWindow;
    SDL_WindowID target = 0U;
    int width = 0;
    int height = 0;
    for (int index = 0; index < window_count && target == 0U; ++index)
    {
        const SDL_WindowID id =
            windows[index] != nullptr ? SDL_GetWindowID(windows[index]) : 0U;
        if (id != 0U && SDL_GetWindowSize(windows[index], &width, &height) &&
            width > 0 && height > 0)
        {
            target = id;
        }
    }
    SDL_free(windows);
    if (target == 0U)
        return OsMotionDelivery::NoWindow;
    if (!SDL_EventEnabled(SDL_EVENT_MOUSE_MOTION))
        return OsMotionDelivery::Dropped;
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.windowID = target;
    event.motion.x = static_cast<float>(width) * 0.5F;
    event.motion.y = static_cast<float>(height) * 0.5F;
    return SDL_PushEvent(&event) ? OsMotionDelivery::Queued
                                 : OsMotionDelivery::NoWindow;
}

void RunOptionsIdleFrame(OmegaApp& app)
{
    OmegaAppTestAccess::OverrideNextRunElapsed(
        app, OmegaAppTestAccess::FrameConfig(app).simulation_step);
    const auto run = app.Run(1);
    Check(run && run->rendered_frames == 1U && !run->quit_requested,
        "Options idle frame renders without quitting");
}

void CheckPreviewOptionsModal()
{
    using omega::content::FrontEndScreenKey;
    using omega::frontend::presentation::RetailFrontEndNavState;
    for (const auto close_key : {SDL_SCANCODE_ESCAPE, SDL_SCANCODE_F2})
    {
        auto app = CreateDiagnosticApp(nullptr);
        Check(app.has_value(), "diagnostic host starts for Options modal coverage");
        if (!app)
            return;
        const ScopedOsPointerAndFocusEventsDisabled os_events_disabled;
        OmegaAppTestAccess::InstallRetailBundle(
            *app, FrontEndScreenKey::Title, MakeOptionsBundle());
        OmegaAppTestAccess::BeginRetailFrontEndPresentation(*app, std::nullopt, false);
        Check(OmegaAppTestAccess::RetailPreviewActive(*app) &&
                  OmegaAppTestAccess::RetailScreenHasAnimation(*app) &&
                  !app->sandbox_3d_active(),
            "animated synthetic Title publishes without a sandbox");
        PumpOptionsKey(*app, SDL_SCANCODE_F2, true);
        PumpOptionsKey(*app, SDL_SCANCODE_F2, false);
        Check(!OmegaAppTestAccess::PcControlsOpen(*app),
            "F2 alone does not open Options from the preview menu");
        PumpOptionsKey(*app, SDL_SCANCODE_RETURN, true);
        PumpOptionsKey(*app, SDL_SCANCODE_RETURN, false);
        Check(!OmegaAppTestAccess::PcControlsOpen(*app),
            "Enter on an unrelated Title button does not open Options");
        PumpOptionsKey(*app, SDL_SCANCODE_DOWN, true);
        PumpOptionsKey(*app, SDL_SCANCODE_DOWN, false);
        const RetailFrontEndNavState selected{.screen = FrontEndScreenKey::Title,
            .selected = 1U};
        Check(OmegaAppTestAccess::RetailNav(*app) == selected,
            "SDL navigation selects the explicit options widget");
        Check(DeliverOsStyleMotionOverWindowCenter() == OsMotionDelivery::Dropped,
            "pointer motion over the window is dropped while keyboard-only coverage runs");
        RunOptionsIdleFrame(*app);
        Check(OmegaAppTestAccess::RetailNav(*app) == selected &&
                  OmegaAppTestAccess::RetailComposedNav(*app) == selected,
            "an idle frame after dropped pointer motion keeps the keyboard-selected options widget");
        PumpOptionsKey(*app, SDL_SCANCODE_RETURN, true);
        Check(OmegaAppTestAccess::PcControlsOwnPresentation(*app) &&
                  !app->sandbox_3d_active(),
            "Enter on enabled Title options opens the existing PC panel without a sandbox");
        const auto modal_tick = OmegaAppTestAccess::RetailAnimationTick(*app);
        const auto modal_remainder = OmegaAppTestAccess::RetailAnimationRemainder(*app);
        const auto simulation = OmegaAppTestAccess::Simulation(*app);
        PumpOptionsKey(*app, SDL_SCANCODE_RETURN, false);
        PumpOptionsKey(*app, SDL_SCANCODE_DOWN, true);
        PumpOptionsKey(*app, SDL_SCANCODE_DOWN, false);
        Check(OmegaAppTestAccess::PcControlsOwnPresentation(*app) &&
                  OmegaAppTestAccess::RetailNav(*app) == selected &&
                  OmegaAppTestAccess::RetailComposedNav(*app) == selected &&
                  OmegaAppTestAccess::RetailAnimationTick(*app) == modal_tick &&
                  OmegaAppTestAccess::RetailAnimationRemainder(*app) == modal_remainder &&
                  SameSimulationState(OmegaAppTestAccess::Simulation(*app), simulation),
            "modal keys leave published Title navigation, animation and simulation frozen");
        PumpOptionsKey(*app, close_key, true);
        Check(!OmegaAppTestAccess::PcControlsOpen(*app) &&
                  OmegaAppTestAccess::RetailPreviewActive(*app) &&
                  OmegaAppTestAccess::RetailNav(*app) == selected &&
                  OmegaAppTestAccess::RetailComposedNav(*app) == selected,
            "Escape or F2 closes Options to the same published Title selection");
        PumpOptionsKey(*app, close_key, false);
        OmegaAppTestAccess::OverrideNextRunElapsed(
            *app, OmegaAppTestAccess::FrameConfig(*app).simulation_step);
        const auto idle = app->Run(1);
        Check(idle && !idle->quit_requested &&
                  !OmegaAppTestAccess::PcControlsOpen(*app) &&
                  OmegaAppTestAccess::RetailNav(*app) == selected &&
                  OmegaAppTestAccess::RetailAnimationTick(*app) > modal_tick,
            "close and release edges do not leak or reopen; Title animation resumes");
    }
}

// Control for the guard above: with pointer motion left enabled, the same
// delivery reaches the app and the idle frame hover-selects, so the keyboard
// scenarios are not passing because the pointer feature is off everywhere.
void CheckPreviewPointerMotionStillHoverSelects()
{
    using omega::content::FrontEndScreenKey;
    using omega::frontend::presentation::RetailFrontEndNavState;
    auto app = CreateDiagnosticApp(nullptr);
    Check(app.has_value(), "diagnostic host starts for the pointer motion control");
    if (!app)
        return;
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::Title, MakeOptionsBundle());
    OmegaAppTestAccess::BeginRetailFrontEndPresentation(*app, std::nullopt, false);
    {
        const ScopedOsPointerAndFocusEventsDisabled os_events_disabled;
        PumpOptionsKey(*app, SDL_SCANCODE_DOWN, true);
        PumpOptionsKey(*app, SDL_SCANCODE_DOWN, false);
        const RetailFrontEndNavState keyboard{.screen = FrontEndScreenKey::Title,
            .selected = 1U};
        Check(OmegaAppTestAccess::RetailNav(*app) == keyboard,
            "pointer motion control starts on the keyboard-selected options widget");
    }
    // Buttons, wheel and focus loss stay disabled; only motion is live. Both
    // synthetic Title buttons cover the frame, so any in-window motion hits 0.
    const ScopedOsPointerAndFocusEventsDisabled motion_only(
        ScopedOsPointerAndFocusEventsDisabled::Motion::Enabled);
    Check(DeliverOsStyleMotionOverWindowCenter() == OsMotionDelivery::Queued,
        "pointer motion over the window enqueues while pointer events are enabled");
    RunOptionsIdleFrame(*app);
    const RetailFrontEndNavState hovered{.screen = FrontEndScreenKey::Title,
        .selected = 0U};
    Check(OmegaAppTestAccess::RetailNav(*app) == hovered &&
              OmegaAppTestAccess::RetailComposedNav(*app) == hovered,
        "enabled pointer motion still hover-selects the button under it on an idle frame");
}

void CheckPreviewOptionsPointer()
{
    using omega::app::ControlsCommand;
    using omega::app::InputPumpResult;
    using omega::app::PcControlRegion;
    using omega::app::PreviewPointerSample;
    using omega::content::FrontEndScreenKey;
    auto app = CreateDiagnosticApp(nullptr);
    Check(app.has_value(), "host for the PC editor pointer fixture starts");
    if (!app)
        return;
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::Title, MakeOptionsBundle());
    OmegaAppTestAccess::BeginRetailFrontEndPresentation(*app, std::nullopt, false);
    InputPumpResult command{};
    command.controls_command = ControlsCommand::Open;
    OmegaAppTestAccess::EditControls(*app, command);
    const auto before = app->active_input_binding_profile();
    const auto panel = [&] { return OmegaAppTestAccess::Controls(*app); };
    // The 640x448 editor occupies x=[0,1280), y=[64,960) in this window.
    const auto point = [&](std::uint32_t x, std::uint32_t y, bool press = true) {
        constexpr auto edge = omega::runtime::kNormalizedInputExtent;
        InputPumpResult event{};
        event.controls_pointer = PreviewPointerSample{
            .position = {.x = x * edge / 1280U, .y = y * edge / 1024U},
            .width_pixels = 1280U, .height_pixels = 1024U, .pressed = press};
        OmegaAppTestAccess::EditControls(*app, event);
    };
    point(740U, 300U);
    Check(panel() && panel()->selected == 8U && !panel()->capturing,
        "clicking a right-column action selects it without starting capture");
    point(80U, 300U, false);
    Check(panel() && panel()->selected == 8U && panel()->hover.region == PcControlRegion::Row &&
              panel()->hover.action == 0U, "hover does not retarget Clear");
    const auto updates = OmegaAppTestAccess::Gpu(*app).successful_updates;
    point(81U, 300U, false);
    Check(OmegaAppTestAccess::Gpu(*app).successful_updates == updates,
        "motion within the same region does not upload another texture");
    point(500U, 30U);
    Check(panel() && panel()->selected == 8U && !panel()->secondary &&
              panel()->hover.region == PcControlRegion::None,
        "pressing the letterbox leaves the selected action and slot unchanged");
    point(540U, 155U);
    point(440U, 750U);
    Check(panel() && panel()->selected == 7U && panel()->secondary && panel()->capturing,
        "slot and keycap clicks arm the requested secondary");
    command.controls_command = ControlsCommand::Bind;
    command.captured_binding = omega::runtime::NeutralControlBinding::Mouse(
        omega::runtime::NeutralMouseButton::Middle);
    OmegaAppTestAccess::EditControls(*app, command);
    auto draft = before;
    draft.actions[static_cast<std::size_t>(omega::runtime::LogicalInputAction::Jump)].secondary =
        command.captured_binding;
    point(1140U, 830U);
    Check(panel() && panel()->draft == draft && panel()->status.starts_with("SAVE FAILED") &&
              app->active_input_binding_profile() == before,
        "a failed mouse save leaves the draft intact and the active profile unchanged");
    point(80U, 300U, false);
    point(940U, 830U);
    Check(panel() && panel()->selected == 7U && panel()->draft == before,
        "Clear removes the chosen secondary after moving across another action");
    point(1000U, 155U);
    Check(!panel() && OmegaAppTestAccess::RetailPreviewActive(*app),
        "Close releases the editor and keeps the live preview");
}

void CheckMovieBrowserReturn(const bool timeout)
{
    using omega::app::ControlsCommand;
    using omega::content::FrontEndScreenKey;
    using Access = OmegaAppTestAccess;
    auto observation = std::make_shared<GeneratedMovieObservation>();
    auto app = CreateDiagnosticApp(std::make_unique<GeneratedOpeningMovie>(observation));
    Check(app.has_value(), "test host starts with a generated movie");
    if (!app)
        return;
    const ScopedOsPointerAndFocusEventsDisabled os_events_disabled;
    Access::InstallRetailBundle(*app, FrontEndScreenKey::Title, MakeOptionsBundle());
    Access::BeginRetailFrontEndPresentation(*app, std::nullopt, false);

    // Inject only the suspended page and two-frame generated player. The
    // normal run loop must keep the page alive and release just the movie.
    const auto edit = [&](const ControlsCommand command) {
        omega::app::InputPumpResult event{};
        event.controls_command = command;
        Access::EditControls(*app, event);
    };
    edit(ControlsCommand::Open);
    edit(ControlsCommand::Clear);
    const auto panel = [&] { return Access::Controls(*app); };
    Check(panel() && !panel()->movies_available, "no mount keeps movie selection unavailable");
    if (!panel())
        return;
    const auto draft = panel()->draft;
    const auto active = app->active_input_binding_profile();
    Check(draft != active, "a binding edit remains pending");
    edit(ControlsCommand::Movies);
    Check(!panel()->movies, "unavailable movie command cannot replace the editor");
    if (!Access::InstallMoviePage(*app))
    {
        Check(false, "synthetic movie page must publish");
        return;
    }
    const auto before = Access::Gpu(*app);
    const auto navigation = Access::RetailNav(*app);
    const auto simulation = Access::Simulation(*app);
    if (timeout)
    {
        Access::OverrideNextRunElapsed(*app, std::chrono::microseconds{kMovieSafetyTicks});
        const auto result = app->Run(1);
        Check(result && observation->advance_calls == 1U &&
                  !Access::HasOpeningMovieTexture(*app) &&
                  Access::PcControlsOwnPresentation(*app) && panel() && panel()->movies &&
                  panel()->movies->status == "PLAYBACK INTERRUPTED" && panel()->draft == draft,
            "a movie safety timeout returns to the draft without claiming playback completed");
        return;
    }
    const auto movie = app->Run(1);
    Check(movie && Access::HasOpeningMoviePlayback(*app) && panel() && panel()->movies &&
              panel()->movies->selected == 8U && panel()->draft == draft,
        "a playing movie suspends the selected page and pending controls");
    const auto finished = app->Run(1);
    const auto returned = Access::Gpu(*app);
    Check(finished && !Access::HasOpeningMoviePlayback(*app) &&
              !Access::HasOpeningMovieTexture(*app) && observation->destruction_count == 1U &&
              returned.successful_releases == before.successful_releases + 1U &&
              returned.successful_uploads == before.successful_uploads &&
              Access::PcControlsOwnPresentation(*app) && panel() && panel()->movies &&
              panel()->movies->status == "PLAYBACK FINISHED" && panel()->movies->selected == 8U,
        "natural completion releases the movie and returns to the same selected row");
    if (!panel() || !panel()->movies)
        return;

    const auto press = [&](const SDL_Scancode key) {
        PumpOptionsKey(*app, key, true);
        PumpOptionsKey(*app, key, false);
    };
    press(SDL_SCANCODE_RETURN);
    Check(panel() && panel()->movies && panel()->movies->status == "CANNOT PLAY SELECTED MOVIE" &&
              !Access::HasOpeningMovieTexture(*app) && !Access::HasOpeningMoviePlayback(*app),
        "a missing mount leaves the browser available for recovery");
    press(SDL_SCANCODE_LEFT);
    Check(panel() && panel()->movies && panel()->movies->selected == 0U &&
              panel()->movies->status.empty(), "navigation clears playback errors");
    press(SDL_SCANCODE_ESCAPE);
    Check(panel() && !panel()->movies && panel()->draft == draft &&
              app->active_input_binding_profile() == active &&
              Access::RetailNav(*app) == navigation &&
              SameSimulationState(Access::Simulation(*app), simulation),
        "leaving the browser keeps edits and does not advance simulation or select a title action");
    press(SDL_SCANCODE_ESCAPE);
    Check(!panel() && Access::RetailPreviewActive(*app) && Access::RetailNav(*app) == navigation,
        "a separate close edge is needed to return to the title");
}

void CheckPreviewOptionsRoutingBoundary()
{
    using omega::content::FrontEndScreenKey;
    struct Scenario
    {
        std::string_view identifier;
        bool enabled;
        bool visible;
        FrontEndScreenKey screen;
    };
    auto app = CreateDiagnosticApp(nullptr);
    Check(app.has_value(), "diagnostic host starts for Options routing boundary");
    if (!app)
        return;
    const ScopedOsPointerAndFocusEventsDisabled os_events_disabled;
    for (const auto& scenario : {
             Scenario{"unrelated-options", true, true, FrontEndScreenKey::Title},
             Scenario{"", true, true, FrontEndScreenKey::Title},
             Scenario{"options", false, true, FrontEndScreenKey::Title},
             Scenario{"options", true, false, FrontEndScreenKey::Title},
             Scenario{"options", true, true, FrontEndScreenKey::CreateAgent}})
    {
        OmegaAppTestAccess::InstallRetailBundle(*app, scenario.screen,
            MakeOptionsBundle(std::string(scenario.identifier), scenario.enabled,
                scenario.visible));
        OmegaAppTestAccess::BeginRetailFrontEndPresentation(
            *app, scenario.screen, true);
        Check(OmegaAppTestAccess::RetailPreviewActive(*app) &&
                  OmegaAppTestAccess::RetailNav(*app).screen == scenario.screen,
            "negative Options fixture publishes the requested screen");
        PumpOptionsKey(*app, SDL_SCANCODE_DOWN, true);
        PumpOptionsKey(*app, SDL_SCANCODE_DOWN, false);
        const auto before = OmegaAppTestAccess::RetailNav(*app);
        PumpOptionsKey(*app, SDL_SCANCODE_RETURN, true);
        PumpOptionsKey(*app, SDL_SCANCODE_RETURN, false);
        Check(!OmegaAppTestAccess::PcControlsOpen(*app) &&
                  OmegaAppTestAccess::RetailNav(*app) == before,
            "unrelated, empty, disabled, hidden and subpage widgets cannot open Options");
    }
}

void CheckNamePointerAndContrast()
{
    using namespace omega::app;
    AgentNameEditor editor;
    editor.Begin();
    AgentNameInput batch;
    CollectNameClick(batch, 27, 153);
    CollectNameClick(batch, 53, 153); // gap between keys
    CollectNameClick(batch, 300, 270); // space
    CollectNameClick(batch, 302, 353); // apply
    editor.Apply(batch);
    Check(!editor.open && editor.accepted.View() == "A" && batch.count == 3U,
        "name keys use half-open bounds and Apply trims trailing space");
    editor.Begin();
    batch = {};
    CollectNameClick(batch, 75, 351);
    editor.Apply(batch);
    Check(editor.draft.View().empty(), "name pointer deletes the last character");
    batch = {};
    CollectNameClick(batch, 166, 354);
    editor.Apply(batch);
    Check(!editor.open && editor.accepted.View() == "A", "name pointer cancels deletion");
    editor.Begin();
    std::vector<std::uint8_t> regular(640U * 448U * 4U);
    auto contrast = regular;
    DrawAgentName(regular, editor, false);
    DrawAgentName(contrast, editor, true);
    Check(regular != contrast && regular[(180U * 640U + 450U) * 4U + 3U] == 0U &&
              contrast[(180U * 640U + 450U) * 4U + 3U] == 0U,
        "contrast mode changes the editor but leaves the preview clear");
}

void CheckStartingLevels()
{
    using namespace omega::app;
    using Choice = CreationStart;
    const std::array<std::string, 4U> levels{"BELARUS1", "MINSK", "TORONTO1", "TRAINING"};
    const auto all = std::span{levels};
    Check(NewAgentLevel(all, Choice::Closed) == "TRAINING" &&
              NewAgentLevel(all, Choice::Training) == "TRAINING" &&
              NewAgentLevel(all, Choice::Campaign) == "TORONTO1",
        "new-agent choices are independent of alphabetical discovery order");
    Check(NewAgentLevel(all.first(3), Choice::Closed) == "TORONTO1" &&
              NewAgentLevel(all.last(1), Choice::Closed) == "TRAINING" &&
              NewAgentLevel(all.first(2), Choice::Closed) == "BELARUS1" &&
              NewAgentLevel({}, Choice::Closed).empty() &&
              NewAgentLevel(all.first(3), Choice::Training).empty() &&
              NewAgentLevel(all.last(1), Choice::Campaign).empty(),
        "partial mounts have a fallback but explicit choices never redirect");
    Check(CreationStartHit(28, 159) == Choice::Training &&
              CreationStartHit(315, 278) == Choice::Campaign &&
              CreationStartHit(50, 320) == Choice::Closed &&
              !CreationStartHit(315, 213) && !CreationStartHit(316, 278),
        "offline choice hit boxes match the three displayed rows");
}

void CheckCreationGamepad(const bool keyboard_legend)
{
    using omega::content::FrontEndScreenKey;
    using omega::content::PackAgentVariant;
    namespace rt = omega::runtime;
    omega::test::VirtualPadFixture pad;
    auto config = rt::ParseConfigText("input.gamepad_enabled=true\n");
    Check(pad.initialized && pad.id != 0U && config, "creation virtual pad initializes");
    if (!pad.id || !config)
        return;
    auto settings = TestSettings();
    settings.gamepad_enabled = true;
    settings.graphics.pc_adapted_text = keyboard_legend;
    auto app = OmegaAppTestAccess::Create(std::move(*config), settings, nullptr,
        rt::FrontEndPresentationMode::DeveloperDiagnostics);
    Check(app && SDL_GetGamepadFromID(pad.id) != nullptr, "creation app owns the virtual pad");
    if (!app || !SDL_GetGamepadFromID(pad.id))
        return;
    const ScopedOsPointerAndFocusEventsDisabled no_os_input;
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    Check(OmegaAppTestAccess::SetTestProfile(*app, rt::DefaultInputBindingProfile()),
        "creation uses the default in-memory input profile");
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::Title, MakeRoutingBundle(true));
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::CreateAgent, MakeRoutingBundle(true, false, true, false, true));
    OmegaAppTestAccess::BeginRetailFrontEndPresentation(*app, FrontEndScreenKey::CreateAgent, true);
    const auto button = [&](SDL_GamepadButton code, bool down) {
        SDL_Event e{};
        e.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
        e.gbutton.which = pad.id;
        e.gbutton.button = static_cast<Uint8>(code);
        e.gbutton.down = down;
        Check(SDL_PushEvent(&e), "virtual gamepad event enqueues");
    };
    const auto step = [&]() {
        OmegaAppTestAccess::OverrideNextRunElapsed(
            *app, OmegaAppTestAccess::FrameConfig(*app).simulation_step);
        const auto run = app->Run(1);
        Check(run && run->rendered_frames == 1 && !run->quit_requested,
            "controller frame renders without quitting");
    };
    const auto tap = [&](SDL_GamepadButton a, SDL_GamepadButton b = SDL_GAMEPAD_BUTTON_INVALID) {
        button(a, true);
        if (b != SDL_GAMEPAD_BUTTON_INVALID)
            button(b, true);
        step();
        button(a, false);
        if (b != SDL_GAMEPAD_BUTTON_INVALID)
            button(b, false);
        step();
    };
    const auto at = [&](std::uint32_t row, std::uint32_t body, std::uint32_t head) {
        const auto nav = OmegaAppTestAccess::RetailNav(*app);
        return nav.screen == FrontEndScreenKey::CreateAgent && nav.selected == row &&
            app->active_agent_variant_index() == PackAgentVariant(body, head);
    };
    constexpr auto lb = SDL_GAMEPAD_BUTTON_LEFT_SHOULDER;
    constexpr auto rb = SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
    constexpr auto down = SDL_GAMEPAD_BUTTON_DPAD_DOWN;
    constexpr auto up = SDL_GAMEPAD_BUTTON_DPAD_UP;
    tap(rb);
    Check(at(0, 1, 0), "RB on Gender changes only the starting preset");
    tap(lb);
    Check(at(0, 0, 0), "LB on Gender toggles back");
    tap(lb, rb);
    Check(at(0, 0, 0), "opposing shoulder presses cancel");
    tap(down, rb);
    Check(at(1, 0, 0), "navigation wins over a simultaneous shoulder press");
    tap(rb);
    Check(at(1, 5, 7), "RB on Randomize steps both native selections");
    tap(lb);
    Check(at(1, 0, 0), "LB on Randomize reverses the native step");
    tap(down);
    tap(lb);
    Check(at(2, 11, 0), "LB on Body wraps backward and preserves the head");
    tap(rb, SDL_GAMEPAD_BUTTON_SOUTH);
    Check(at(2, 0, 0), "accept and a shoulder together apply the row once");
    tap(down);
    tap(lb);
    Check(at(3, 0, 11), "LB on Head wraps backward and preserves the body");
    button(rb, true);
    step();
    step();
    button(rb, false);
    step();
    Check(at(3, 0, 0), "holding RB steps the head once");
    tap(down);
    tap(lb);
    tap(rb);
    Check(at(4, 0, 0), "shoulders on Name leave appearance unchanged");
    const auto& name = OmegaAppTestAccess::NameEditor(*app);
    const auto before_name = OmegaAppTestAccess::RetailFrontEndTexture(*app);
    tap(SDL_GAMEPAD_BUTTON_SOUTH);
    Check(name.open && name.draft.View().empty(), "Name opens an empty draft");
    OmegaAppTestAccess::InstallRetailBundle(*app, FrontEndScreenKey::CreateAgent,
        MakeRoutingBundle(false, false, true, false, true));
    tap(SDL_GAMEPAD_BUTTON_SOUTH);
    Check(name.open && name.draft.View().empty(),
        "unpublished name input does not mutate the visible draft");
    OmegaAppTestAccess::InstallRetailBundle(*app, FrontEndScreenKey::CreateAgent,
        MakeRoutingBundle(true, false, true, false, true));
    tap(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    tap(SDL_GAMEPAD_BUTTON_SOUTH);
    tap(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    tap(SDL_GAMEPAD_BUTTON_SOUTH);
    Check(name.draft.View() == "BA" && name.accepted.View().empty(),
        "controller types into the draft only");
    tap(SDL_GAMEPAD_BUTTON_WEST);
    tap(SDL_GAMEPAD_BUTTON_START);
    Check(!name.open && at(4, 0, 0) && name.accepted.View() == "B",
        "controller delete and Start confirm without leaving the editor row");
    const auto keys = [&](std::initializer_list<SDL_Scancode> list) {
        for (auto code : list)
        {
            for (bool pressed : {true, false})
            {
                SDL_Event e{};
                e.type = pressed ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
                e.key.scancode = code;
                e.key.down = pressed;
                Check(SDL_PushEvent(&e), "name key enqueues");
            }
        }
        step();
    };
    tap(SDL_GAMEPAD_BUTTON_SOUTH);
    keys({SDL_SCANCODE_Q, SDL_SCANCODE_E, SDL_SCANCODE_H, SDL_SCANCODE_F4});
    Check(name.draft.View() == "BQEH" && at(4, 0, 0),
        "batched typing consumes shortcut letters and suppresses deployment");
    keys({SDL_SCANCODE_ESCAPE});
    Check(!name.open && name.accepted.View() == "B" && at(4, 0, 0),
        "Escape restores the previous name without leaving creation");
    tap(SDL_GAMEPAD_BUTTON_SOUTH);
    keys({SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_SPACE, SDL_SCANCODE_E, SDL_SCANCODE_C,
        SDL_SCANCODE_H, SDL_SCANCODE_O, SDL_SCANCODE_MINUS, SDL_SCANCODE_4,
        SDL_SCANCODE_SPACE, SDL_SCANCODE_RETURN, SDL_SCANCODE_E});
    Check(!name.open && name.accepted.View() == "ECHO-4" && at(4, 0, 0),
        "confirm trims spaces and ignores remaining input in that pump");
    tap(SDL_GAMEPAD_BUTTON_SOUTH);
    for (int i = 0; i < 5; ++i)
        keys({SDL_SCANCODE_A, SDL_SCANCODE_A, SDL_SCANCODE_A, SDL_SCANCODE_A});
    Check(name.draft.size == 24U && name.accepted.View() == "ECHO-4",
        "draft is bounded by PC slot capacity");
    tap(SDL_GAMEPAD_BUTTON_EAST);
    Check(!name.open && name.accepted.View() == "ECHO-4" &&
              OmegaAppTestAccess::RetailFrontEndTexture(*app) == before_name,
        "controller cancel preserves the name and reuses the preview texture");
    using Choice = omega::app::CreationStart;
    Check(OmegaAppTestAccess::OpenStartChoice(*app) &&
              OmegaAppTestAccess::StartChoice(*app) == Choice::Training,
        "offline start opens on Training");
    tap(down);
    tap(lb);
    keys({SDL_SCANCODE_Q, SDL_SCANCODE_H});
    Check(at(4, 0, 0) && OmegaAppTestAccess::StartChoice(*app) == Choice::Campaign &&
              name.accepted.View() == "ECHO-4",
        "mission selection does not edit the underlying agent");
    OmegaAppTestAccess::InstallRetailBundle(*app, FrontEndScreenKey::CreateAgent,
        MakeRoutingBundle(false, false, true, false, true));
    tap(up);
    Check(OmegaAppTestAccess::StartChoice(*app) == Choice::Campaign,
        "a rejected selection frame preserves the published mission");
    OmegaAppTestAccess::InstallRetailBundle(*app, FrontEndScreenKey::CreateAgent,
        MakeRoutingBundle(true, false, true, false, true));
    tap(up);
    Check(OmegaAppTestAccess::StartChoice(*app) == Choice::Training,
        "D-pad Up returns to Training");
    tap(SDL_GAMEPAD_BUTTON_EAST);
    Check(at(4, 0, 0) && name.accepted.View() == "ECHO-4" &&
              OmegaAppTestAccess::StartChoice(*app) == Choice::Closed &&
              OmegaAppTestAccess::RetailFrontEndTexture(*app) == before_name,
        "Back restores the same draft and reuses the menu texture");
    tap(up);
    tap(up);
    Check(at(2, 0, 0), "D-pad navigation returns to Body");
    auto profile = rt::DefaultInputBindingProfile();
    const auto bound = rt::RebindAction(profile, rt::LogicalInputAction::MoveBack,
        rt::BindingSlot::Secondary,
        rt::NeutralControlBinding::Gamepad(rt::NeutralGamepadButton::LeftShoulder));
    Check(bound && OmegaAppTestAccess::SetTestProfile(*app, profile),
        "remap LB to navigation in memory");
    tap(lb);
    Check(at(3, 0, 0), "remapped LB navigates without a second appearance action");
    tap(rb);
    Check(at(3, 0, 1), "unassigned RB still adjusts the selected head");
    // Keep the live menu but substitute an unpublishable candidate. The
    // shoulder step must not advance the model under the previous frame.
    OmegaAppTestAccess::InstallRetailBundle(*app, FrontEndScreenKey::CreateAgent,
        MakeRoutingBundle(false, false, true, false, true));
    OmegaAppTestAccess::ForceNextMenuComposition(*app);
    tap(rb);
    Check(at(3, 0, 1) && OmegaAppTestAccess::RetailPreviewActive(*app),
        "a refused menu upload leaves the head and focus unchanged");
    OmegaAppTestAccess::InstallRetailBundle(*app, FrontEndScreenKey::CreateAgent,
        MakeRoutingBundle(true, false, true, false, true));
    tap(rb);
    Check(at(3, 0, 2), "a new edge after recovery commits exactly once");
    tap(rb, SDL_GAMEPAD_BUTTON_EAST);
    Check(OmegaAppTestAccess::RetailNav(*app).screen == FrontEndScreenKey::Title &&
              name.accepted.View().empty() &&
              app->active_agent_variant_index() == PackAgentVariant(0U, 2U),
        "Back and a shoulder together leave the directly opened editor without another edit");
}

void CheckCreationKeysBeforeDeployment()
{
    using omega::content::FrontEndScreenKey;
    auto app = CreateDiagnosticApp(nullptr);
    Check(app.has_value(), "fresh diagnostic menu starts for keyboard checks");
    if (!app)
        return;
    const ScopedOsPointerAndFocusEventsDisabled no_os_input;
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::Title, MakeRoutingBundle(true));
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::CreateAgent, MakeRoutingBundle(true, false, true, false, true));
    OmegaAppTestAccess::BeginRetailFrontEndPresentation(*app, FrontEndScreenKey::CreateAgent, true);
    const auto tap = [&](SDL_Scancode key) {
        PumpOptionsKey(*app, key, true);
        PumpOptionsKey(*app, key, false);
    };
    Check(!OmegaAppTestAccess::HasCreationDeployKey(*app),
        "constructing the menu does not extend the base input table");
    // The local preview upgrades input before its first SDL pump.
    tap(SDL_SCANCODE_E);
    Check(OmegaAppTestAccess::HasCreationDeployKey(*app) &&
              app->active_agent_variant_index() == omega::content::PackAgentVariant(1U, 0U) &&
              OmegaAppTestAccess::RetailNav(*app).screen == FrontEndScreenKey::CreateAgent,
        "the first E press changes body and F4 is available before any level has been played");
    tap(SDL_SCANCODE_D);
    Check(OmegaAppTestAccess::RetailNav(*app).selected == 0U,
        "rotation does not advance the Create Agent row");
    tap(SDL_SCANCODE_S);
    Check(OmegaAppTestAccess::RetailNav(*app).selected == 1U,
        "S advances the Create Agent row");
    tap(SDL_SCANCODE_A);
    Check(OmegaAppTestAccess::RetailNav(*app).selected == 1U,
        "rotating left keeps the second row selected");
    tap(SDL_SCANCODE_W);
    Check(OmegaAppTestAccess::RetailNav(*app).selected == 0U,
        "W moves back up the Create Agent rows");
    tap(SDL_SCANCODE_H);
    tap(SDL_SCANCODE_Q);
    Check(app->active_agent_variant_index() == omega::content::PackAgentVariant(0U, 1U),
        "H cycles the head and Q restores the body before deployment");
    tap(SDL_SCANCODE_RETURN);
    Check(app->active_agent_variant_index() == omega::content::PackAgentVariant(1U, 1U) &&
              OmegaAppTestAccess::RetailNav(*app).screen == FrontEndScreenKey::CreateAgent,
        "Enter on Gender changes preset without leaving the editor or dropping the head choice");
    tap(SDL_SCANCODE_RETURN);
    Check(app->active_agent_variant_index() == omega::content::PackAgentVariant(0U, 1U),
        "Enter on Gender cycles back to the first preset");
}

void CheckRetailNavigationCommitsOnlyAfterPublication()
{
    using omega::content::FrontEndScreenKey;
    using omega::frontend::presentation::RetailFrontEndNavInput;

    const FrontEndScreenBundle hidden_route =
        MakeRoutingBundle(true, true);
    Check(OmegaAppTestAccess::SelectableButtonCount(hidden_route) == 0U,
        "a visible button below a hidden parent gets no selection ordinal");

    auto app = CreateDiagnosticApp(nullptr);
    Check(app.has_value(),
        "diagnostic host starts for transactional navigation coverage");
    if (!app)
        return;

    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::Title, MakeRoutingBundle(true));
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::CreateAgent, MakeRoutingBundle(false));
    OmegaAppTestAccess::BeginRetailFrontEndPresentation(
        *app, std::nullopt, false);

    const bool title_live = OmegaAppTestAccess::RetailPreviewActive(*app) &&
        OmegaAppTestAccess::RetailNav(*app).screen == FrontEndScreenKey::Title &&
        OmegaAppTestAccess::RetailComposedNav(*app).has_value() &&
        *OmegaAppTestAccess::RetailComposedNav(*app) ==
            OmegaAppTestAccess::RetailNav(*app);
    Check(title_live,
        "the Title becomes active only after navigation and publication agree");
    if (!title_live)
        return;

    const auto title_texture =
        OmegaAppTestAccess::RetailFrontEndTexture(*app);
    const auto title_commands =
        OmegaAppTestAccess::RetailFrontEndDrawCommands(*app);
    Check(title_commands.size() == 1U,
        "the live Title owns one decoded-preview draw command");
    const auto title_command = title_commands.empty()
        ? omega::runtime::RenderTextureBlitCommand{}
        : title_commands.front();
    const auto previous = omega::content::PackAgentVariant(1U, 3U);
    const auto edited = omega::content::PackAgentVariant(4U, 2U);
    OmegaAppTestAccess::SelectVariant(*app, previous);

    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.accept = true});
    const auto after_refused =
        OmegaAppTestAccess::RetailFrontEndDrawCommands(*app);
    Check(OmegaAppTestAccess::RetailNav(*app).screen ==
              FrontEndScreenKey::Title &&
          OmegaAppTestAccess::RetailComposedNav(*app).has_value() &&
          OmegaAppTestAccess::RetailComposedNav(*app)->screen ==
              FrontEndScreenKey::Title &&
          OmegaAppTestAccess::RetailFrontEndTexture(*app) == title_texture &&
          after_refused.size() == 1U &&
          after_refused.front() == title_command &&
          OmegaAppTestAccess::RetailPreviewActive(*app),
        "an uncomposable destination preserves the Title pixels and navigation");
    Check(app->active_agent_variant_index() == previous,
        "a refused New Agent request preserves the previous selection");

    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::CreateAgent, MakeRoutingBundle(true));
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.accept = true});
    Check(OmegaAppTestAccess::RetailNav(*app).screen ==
              FrontEndScreenKey::CreateAgent &&
          OmegaAppTestAccess::RetailComposedNav(*app).has_value() &&
          *OmegaAppTestAccess::RetailComposedNav(*app) ==
              OmegaAppTestAccess::RetailNav(*app) &&
          OmegaAppTestAccess::RetailPreviewActive(*app),
        "the same destination commits once its pixels publish");
    Check(app->active_agent_variant_index() == 0U,
        "New Agent starts with a fresh appearance after a previous selection");
    OmegaAppTestAccess::SelectVariant(*app, edited);
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, RetailFrontEndNavInput{});
    Check(app->active_agent_variant_index() == edited,
        "remaining in Create Agent keeps the edited appearance");

    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.back = true});
    Check(OmegaAppTestAccess::RetailNav(*app).screen ==
              FrontEndScreenKey::Title &&
          OmegaAppTestAccess::RetailPreviewActive(*app),
        "Back commits only with the republished Title");
    Check(app->active_agent_variant_index() == previous,
        "Back discards the draft and restores the selection active before New Agent");

    OmegaAppTestAccess::ClearRetailBundle(
        *app, FrontEndScreenKey::CreateAgent);
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.accept = true, .back = true});
    Check(OmegaAppTestAccess::RetailNav(*app).screen ==
              FrontEndScreenKey::Title,
        "Back priority prevents an Accept bundle probe");
}

void CheckRetailPointerNavigation()
{
    using omega::app::PreviewPointerSample;
    using omega::content::FrontEndScreenKey;
    using omega::frontend::presentation::RetailFrontEndNavInput;
    using omega::frontend::presentation::RetailFrontEndNavState;

    auto app = CreateDiagnosticApp(nullptr);
    Check(app.has_value(),
        "diagnostic host starts for native preview pointer coverage");
    if (!app)
        return;

    auto title = MakeRoutingBundle(true, false, true);
    Check(OmegaAppTestAccess::SelectableButtonCount(title) == 2U,
        "pointer fixture excludes the hidden ancestor's full-screen button");
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::Title, std::move(title));
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::CreateAgent, MakeRoutingBundle(true));
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::LoadAgent, MakeRoutingBundle(true));
    OmegaAppTestAccess::BeginRetailFrontEndPresentation(
        *app, std::nullopt, false);

    const auto check_nav = [&](const FrontEndScreenKey screen,
                               const std::uint32_t selected,
                               const std::string_view message) {
        const RetailFrontEndNavState expected{.screen = screen,
            .selected = selected};
        Check(OmegaAppTestAccess::RetailNav(*app) == expected &&
                  OmegaAppTestAccess::RetailComposedNav(*app) == expected &&
                  OmegaAppTestAccess::RetailPreviewActive(*app),
            message);
    };
    check_nav(FrontEndScreenKey::Title, 0U,
        "pointer fixture starts with the first Title route published");
    if (!OmegaAppTestAccess::RetailPreviewActive(*app))
        return;

    // Synthetic geometry: 640x448 Contain in 1280x1024 gives a 1280x896
    // image at (0,64). Button centers are (360,392) and (920,392).
    // All samples below are exact fractions of the normalized input extent.
    constexpr auto extent = omega::runtime::kNormalizedInputExtent;
    const PreviewPointerSample first{
        .position = {.x = extent * 9U / 32U, .y = extent * 49U / 128U},
        .width_pixels = 1280U, .height_pixels = 1024U};
    const PreviewPointerSample second{
        .position = {.x = extent * 23U / 32U, .y = extent * 49U / 128U},
        .width_pixels = 1280U, .height_pixels = 1024U};
    auto click_first = first;
    click_first.pressed = true;
    auto click_second = second;
    click_second.pressed = true;

    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, &second);
    check_nav(FrontEndScreenKey::Title, 1U,
        "native hover inverse-maps the fitted image and publishes the second selection");

    for (const auto y : {extent / 32U, extent * 31U / 32U,
             extent * 3U / 4U})
    {
        const PreviewPointerSample miss{
            .position = {.x = extent / 2U, .y = y},
            .width_pixels = 1280U, .height_pixels = 1024U, .pressed = true};
        OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, &miss);
        check_nav(FrontEndScreenKey::Title, 1U,
            "top/bottom gutter and empty-image clicks never accept the highlighted route");
    }
    auto boundary_miss = click_second;
    boundary_miss.position.x = extent * 27U / 32U; // x=1080: right edge.
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, {}, &boundary_miss);
    check_nav(FrontEndScreenKey::Title, 1U,
        "the second button's exclusive right edge is an inert click");
    boundary_miss = click_second;
    boundary_miss.position.y = extent * 59U / 128U; // y=472: bottom edge.
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, {}, &boundary_miss);
    check_nav(FrontEndScreenKey::Title, 1U,
        "the second button's exclusive bottom edge is an inert click");
    auto invalid_extent = click_first;
    invalid_extent.width_pixels = 0U;
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, {}, &invalid_extent);
    check_nav(FrontEndScreenKey::Title, 1U,
        "a zero-width pointer sample leaves selection and screen unchanged");
    invalid_extent = click_first;
    invalid_extent.height_pixels = 0U;
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, {}, &invalid_extent);
    check_nav(FrontEndScreenKey::Title, 1U,
        "a zero-height pointer sample leaves selection and screen unchanged");

    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.previous = true}, &second);
    check_nav(FrontEndScreenKey::Title, 0U,
        "keyboard previous takes priority over a conflicting second-button hover");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.next = true}, &click_first);
    check_nav(FrontEndScreenKey::Title, 1U,
        "keyboard next takes priority over a conflicting first-button click");

    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, &click_first);
    check_nav(FrontEndScreenKey::CreateAgent, 0U,
        "clicking the first button follows its route rather than the hovered second route");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.back = true});
    check_nav(FrontEndScreenKey::Title, 0U,
        "Back republishes Title before the next pointer route");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, &click_second);
    check_nav(FrontEndScreenKey::LoadAgent, 0U,
        "a direct second-button click selects and routes in the same frame");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.back = true});

    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::LoadAgent, MakeRoutingBundle(false));
    const auto texture = OmegaAppTestAccess::RetailFrontEndTexture(*app);
    const auto commands = OmegaAppTestAccess::RetailFrontEndDrawCommands(*app);
    if (commands.size() != 1U)
    {
        Check(false, "pointer failure fixture has one published draw command");
        return;
    }
    const auto command = commands.front();
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, &click_second);
    check_nav(FrontEndScreenKey::Title, 0U,
        "a refused pointer destination preserves the entire prior navigation state");
    const auto refused_commands =
        OmegaAppTestAccess::RetailFrontEndDrawCommands(*app);
    Check(OmegaAppTestAccess::RetailFrontEndTexture(*app) == texture &&
              refused_commands.size() == 1U && refused_commands.front() == command,
        "a refused pointer destination preserves the published texture and draw command");

    OmegaAppTestAccess::ForceRetailTextureUpdateFailure(*app);
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, &second);
    // Restore the owned resident handle before observing/tearing down the app.
    OmegaAppTestAccess::RestoreRetailTextureInvariant(*app, texture);
    check_nav(FrontEndScreenKey::Title, 0U,
        "a rejected hover publication preserves selection and composed navigation");
    const auto failed_commands =
        OmegaAppTestAccess::RetailFrontEndDrawCommands(*app);
    Check(failed_commands.size() == 1U && failed_commands.front() == command,
        "a rejected hover publication preserves the prior draw command");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, &second);
    check_nav(FrontEndScreenKey::Title, 1U,
        "the same hover commits once texture publication succeeds");
}

void CheckDisabledRetailButtons()
{
    using omega::app::PreviewPointerSample;
    using omega::content::FrontEndScreenKey;
    using omega::frontend::presentation::RetailFrontEndNavInput;
    using omega::frontend::presentation::RetailFrontEndNavState;

    auto title = MakeRoutingBundle(true, false, true, true);
    Check(OmegaAppTestAccess::SelectableButtonCount(title) == 1U,
        "a visible disabled first button consumes no selection ordinal");
    auto disabled_only = MakeRoutingBundle(true, false, false, true);
    Check(OmegaAppTestAccess::SelectableButtonCount(disabled_only) == 0U,
        "a screen containing only a disabled button has no keyboard targets");

    auto app = CreateDiagnosticApp(nullptr);
    Check(app.has_value(), "diagnostic host starts for disabled-button coverage");
    if (!app)
        return;
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::Title, std::move(title));
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::CreateAgent, MakeRoutingBundle(true));
    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::LoadAgent, MakeRoutingBundle(true));
    OmegaAppTestAccess::BeginRetailFrontEndPresentation(*app, std::nullopt, false);
    const auto check_nav = [&](const FrontEndScreenKey screen,
                               const std::string_view message) {
        const RetailFrontEndNavState expected{.screen = screen, .selected = 0U};
        Check(OmegaAppTestAccess::RetailNav(*app) == expected &&
                  OmegaAppTestAccess::RetailComposedNav(*app) == expected &&
                  OmegaAppTestAccess::RetailPreviewActive(*app),
            message);
    };
    check_nav(FrontEndScreenKey::Title,
        "the enabled route after a disabled button starts at ordinal zero");

    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.next = true});
    check_nav(FrontEndScreenKey::Title,
        "keyboard next cannot select an additional disabled-button ordinal");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.previous = true});
    check_nav(FrontEndScreenKey::Title,
        "keyboard previous keeps the sole enabled route at ordinal zero");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.accept = true});
    check_nav(FrontEndScreenKey::LoadAgent,
        "keyboard accept at ordinal zero skips the disabled CreateAgent route");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.back = true});

    // Same synthetic geometry as CheckRetailPointerNavigation: the first
    // button is disabled, and the second button remains enabled.
    constexpr auto extent = omega::runtime::kNormalizedInputExtent;
    PreviewPointerSample disabled{
        .position = {.x = extent * 9U / 32U, .y = extent * 49U / 128U},
        .width_pixels = 1280U, .height_pixels = 1024U};
    PreviewPointerSample enabled{
        .position = {.x = extent * 23U / 32U, .y = extent * 49U / 128U},
        .width_pixels = 1280U, .height_pixels = 1024U};
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, &enabled);
    check_nav(FrontEndScreenKey::Title,
        "hovering the enabled second button uses the compacted ordinal zero");
    const auto before_disabled_hover = OmegaAppTestAccess::Gpu(*app);
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, &disabled);
    check_nav(FrontEndScreenKey::Title,
        "hovering a disabled button preserves the enabled selection");
    Check(OmegaAppTestAccess::Gpu(*app).successful_updates ==
              before_disabled_hover.successful_updates,
        "a disabled-button hover publishes no focus change");
    disabled.pressed = true;
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, &disabled);
    check_nav(FrontEndScreenKey::Title,
        "clicking the disabled button cannot activate its CreateAgent route");
    enabled.pressed = true;
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, &enabled);
    check_nav(FrontEndScreenKey::LoadAgent,
        "the enabled neighbor still accepts a direct pointer click");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.back = true});

    OmegaAppTestAccess::InstallRetailBundle(
        *app, FrontEndScreenKey::Title, std::move(disabled_only));
    OmegaAppTestAccess::BeginRetailFrontEndPresentation(*app, std::nullopt, false);
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.next = true});
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(
        *app, RetailFrontEndNavInput{.accept = true});
    check_nav(FrontEndScreenKey::Title,
        "keyboard accept remains inert when every button is disabled");
    OmegaAppTestAccess::UpdateRetailFrontEndPresentation(*app, {}, &disabled);
    check_nav(FrontEndScreenKey::Title,
        "pointer accept remains inert when every button is disabled");
}

void CheckStartScreenOverrideIsTransactional()
{
    using omega::content::FrontEndScreenKey;

    // Each app owns process-global SDL lifetime. End one complete app scope
    // before constructing the next scenario so SDL_Quit cannot invalidate a
    // still-live peer's audio stream during teardown.
    {
        auto refused = CreateDiagnosticApp(nullptr);
        Check(refused.has_value(),
            "diagnostic host starts for refused startup override coverage");
        if (!refused)
            return;
        OmegaAppTestAccess::InstallRetailBundle(
            *refused, FrontEndScreenKey::Title, MakeRoutingBundle(true));
        OmegaAppTestAccess::InstallRetailBundle(
            *refused, FrontEndScreenKey::CreateAgent, MakeRoutingBundle(false));
        OmegaAppTestAccess::BeginRetailFrontEndPresentation(
            *refused, FrontEndScreenKey::CreateAgent, true);
        Check(OmegaAppTestAccess::RetailNav(*refused).screen ==
                  FrontEndScreenKey::Title &&
              OmegaAppTestAccess::RetailComposedNav(*refused).has_value() &&
              OmegaAppTestAccess::RetailComposedNav(*refused)->screen ==
                  FrontEndScreenKey::Title &&
              OmegaAppTestAccess::RetailPreviewActive(*refused),
            "an uncomposable startup override falls back to a published Title");
    }

    {
        auto adopted = CreateDiagnosticApp(nullptr);
        Check(adopted.has_value(),
            "diagnostic host starts for accepted startup override coverage");
        if (!adopted)
            return;
        OmegaAppTestAccess::InstallRetailBundle(
            *adopted, FrontEndScreenKey::Title, MakeRoutingBundle(true));
        OmegaAppTestAccess::InstallRetailBundle(
            *adopted, FrontEndScreenKey::CreateAgent, MakeRoutingBundle(true));
        OmegaAppTestAccess::BeginRetailFrontEndPresentation(
            *adopted, FrontEndScreenKey::CreateAgent, true);
        Check(OmegaAppTestAccess::RetailNav(*adopted).screen ==
                  FrontEndScreenKey::CreateAgent &&
              OmegaAppTestAccess::RetailPreviewActive(*adopted),
            "a startup override commits when its frame publishes");
    }

    {
        auto unpublishable = CreateDiagnosticApp(nullptr);
        Check(unpublishable.has_value(),
            "diagnostic host starts for unpublishable startup coverage");
        if (!unpublishable)
            return;
        OmegaAppTestAccess::InstallRetailBundle(
            *unpublishable, FrontEndScreenKey::Title, MakeRoutingBundle(true));
        OmegaAppTestAccess::InstallRetailBundle(
            *unpublishable, FrontEndScreenKey::CreateAgent,
            MakeRoutingBundle(true));
        OmegaAppTestAccess::ForceRetailTextureUpdateFailure(*unpublishable);
        OmegaAppTestAccess::BeginRetailFrontEndPresentation(
            *unpublishable, FrontEndScreenKey::CreateAgent, true);
        Check(OmegaAppTestAccess::RetailNav(*unpublishable).screen ==
                  FrontEndScreenKey::Title &&
              !OmegaAppTestAccess::RetailComposedNav(*unpublishable).has_value() &&
              !OmegaAppTestAccess::RetailPreviewActive(*unpublishable) &&
              OmegaAppTestAccess::CurrentFrontEndDrawCommands(*unpublishable).data() !=
                  OmegaAppTestAccess::RetailFrontEndDrawCommands(*unpublishable).data(),
            "an unpublishable override leaves Title navigation on project developer UI");
    }

    {
        auto unknown = CreateDiagnosticApp(nullptr);
        Check(unknown.has_value(),
            "diagnostic host starts for unknown startup override coverage");
        if (!unknown)
            return;
        OmegaAppTestAccess::InstallRetailBundle(
            *unknown, FrontEndScreenKey::Title, MakeRoutingBundle(true));
        OmegaAppTestAccess::BeginRetailFrontEndPresentation(
            *unknown, std::nullopt, true);
        Check(OmegaAppTestAccess::RetailNav(*unknown).screen ==
                  FrontEndScreenKey::Title &&
              OmegaAppTestAccess::RetailPreviewActive(*unknown),
            "an unknown startup override falls back to the Title without guessing");
    }

    {
        auto saturated = CreateDiagnosticApp(nullptr);
        Check(saturated.has_value(),
            "diagnostic host starts for saturated preview tick coverage");
        if (!saturated)
            return;
        OmegaAppTestAccess::InstallRetailBundle(
            *saturated, FrontEndScreenKey::Title, MakeRoutingBundle(true));
        OmegaAppTestAccess::SetRetailAnimationTick(
            *saturated, std::numeric_limits<std::uint32_t>::max());
        OmegaAppTestAccess::BeginRetailFrontEndPresentation(
            *saturated, std::nullopt, false);
        Check(OmegaAppTestAccess::RetailPreviewActive(*saturated) &&
                  OmegaAppTestAccess::RetailAnimationTick(*saturated) ==
                      std::numeric_limits<std::uint32_t>::max(),
            "a saturated preview tick does not wrap during startup publication");
    }
}

void CheckPreviewProvenanceAndActivationBoundary()
{
    using omega::content::FrontEndScreenKey;
    using omega::runtime::FrontEndPresentationGateErrorCode;

    {
        auto retail = CreateRetailApp(nullptr);
        Check(retail.has_value(),
            "retail-required host starts for preview provenance coverage");
        if (!retail)
            return;
        OmegaAppTestAccess::InstallRetailBundle(
            *retail, FrontEndScreenKey::Title, MakeRoutingBundle(true));
        OmegaAppTestAccess::BeginRetailFrontEndPresentation(
            *retail, std::nullopt, false);
        const auto retail_gate = OmegaAppTestAccess::AuthorizeFrontEnd(*retail);
        Check(!retail_gate &&
                  retail_gate.error().code ==
                      FrontEndPresentationGateErrorCode::PresentationUnavailable &&
                  !OmegaAppTestAccess::RetailFrontEndReady(*retail) &&
                  !OmegaAppTestAccess::RetailFrontEndTexture(*retail).valid() &&
                  OmegaAppTestAccess::RetailFrontEndDrawCommands(*retail).empty() &&
                  !OmegaAppTestAccess::RetailPreviewActive(*retail) &&
                  !OmegaAppTestAccess::CurrentFrontEndDrawCommands(*retail).empty(),
            "RetailRequired helper calls cannot load, compose, or publish preview pixels");
    }

    {
        auto developer = CreateDiagnosticApp(nullptr);
        Check(developer.has_value(),
            "diagnostic host starts for preview activation coverage");
        if (!developer)
            return;
        OmegaAppTestAccess::InstallRetailBundle(
            *developer, FrontEndScreenKey::Title, MakeRoutingBundle(true));
        OmegaAppTestAccess::BeginRetailFrontEndPresentation(
            *developer, std::nullopt, false);
        const auto preview_commands =
            OmegaAppTestAccess::RetailFrontEndDrawCommands(*developer);
        Check(OmegaAppTestAccess::AuthorizeFrontEnd(*developer).has_value() &&
                  OmegaAppTestAccess::RetailPreviewActive(*developer) &&
                  OmegaAppTestAccess::CurrentFrontEndDrawCommands(*developer).data() ==
                      preview_commands.data() &&
                  OmegaAppTestAccess::CurrentFrontEndMeshDrawList(*developer).empty(),
            "developer preview is authorized on project provenance and owns both draw lanes");

        OmegaAppTestAccess::SetFrontEndMode(
            *developer, omega::app::FrontEndMode::DiagnosticPlay);
        OmegaAppTestAccess::LoadRetailFrontEndBundleIfEnabled(*developer);
        Check(!OmegaAppTestAccess::RetailPreviewActive(*developer) &&
                  !OmegaAppTestAccess::RetailFrontEndBundleAttempted(*developer) &&
                  OmegaAppTestAccess::CurrentFrontEndDrawCommands(*developer).data() !=
                      preview_commands.data(),
            "DiagnosticPlay owns presentation and defers optional discovery even "
            "when a coherent retail preview is resident");
        OmegaAppTestAccess::SetFrontEndMode(
            *developer, omega::app::FrontEndMode::Title);
        Check(OmegaAppTestAccess::RetailPreviewActive(*developer) &&
                  OmegaAppTestAccess::CurrentFrontEndDrawCommands(*developer).data() ==
                      preview_commands.data(),
            "leaving DiagnosticPlay allows the unchanged resident preview to reactivate at Title");

        const auto published_texture =
            OmegaAppTestAccess::RetailFrontEndTexture(*developer);
        OmegaAppTestAccess::BreakRetailTextureInvariant(*developer);
        Check(!OmegaAppTestAccess::RetailPreviewActive(*developer) &&
                  OmegaAppTestAccess::CurrentFrontEndDrawCommands(*developer).data() !=
                      preview_commands.data(),
            "an invalid preview texture restores the project developer UI");
        OmegaAppTestAccess::RestoreRetailTextureInvariant(
            *developer, published_texture);

        auto restored_draw_list =
            omega::runtime::RenderDrawList::Create(preview_commands);
        Check(restored_draw_list.has_value(),
            "the published preview draw-list fixture can be restored");
        OmegaAppTestAccess::ClearRetailFrontEndDrawList(*developer);
        Check(!OmegaAppTestAccess::RetailPreviewActive(*developer),
            "an empty preview draw list cannot suppress the project developer UI");
        if (restored_draw_list)
            OmegaAppTestAccess::ReplaceRetailFrontEndDrawList(
                *developer, std::move(*restored_draw_list));
        Check(OmegaAppTestAccess::RetailPreviewActive(*developer),
            "restoring the complete publication invariant reactivates the preview");
    }

    {
        auto failed = CreateDiagnosticApp(nullptr);
        Check(failed.has_value(),
            "diagnostic host starts for failed preview coverage");
        if (!failed)
            return;
        OmegaAppTestAccess::InstallRetailBundle(
            *failed, FrontEndScreenKey::Title, MakeRoutingBundle(false));
        OmegaAppTestAccess::BeginRetailFrontEndPresentation(
            *failed, std::nullopt, false);
        Check(OmegaAppTestAccess::AuthorizeFrontEnd(*failed).has_value() &&
                  !OmegaAppTestAccess::RetailPreviewActive(*failed) &&
                  OmegaAppTestAccess::CurrentFrontEndDrawCommands(*failed).data() !=
                      OmegaAppTestAccess::RetailFrontEndDrawCommands(*failed).data(),
            "a failed preview stays on the authorized project developer UI");
    }
}

void CheckBoundaryWithoutMovie()
{
    auto app = CreateRetailApp(nullptr);
    Check(app.has_value(), "retail-required host starts without a movie");
    if (!app)
        return;

    const GpuHostSnapshot before_gpu = OmegaAppTestAccess::Gpu(*app);
    const auto before_simulation = OmegaAppTestAccess::Simulation(*app);
    const auto rejected = app->Run(1);
    const GpuHostSnapshot after_gpu = OmegaAppTestAccess::Gpu(*app);
    Check(!rejected && rejected.error() == kUnavailableError,
        "normal mode fails closed with a fixed identity-free error");
    Check(after_gpu.frame_submissions == before_gpu.frame_submissions &&
              after_gpu.blit_submissions == before_gpu.blit_submissions &&
              after_gpu.successful_blit_draws ==
                  before_gpu.successful_blit_draws,
        "normal mode submits no project-authored front-end draw list");
    Check(SameSimulationState(
              OmegaAppTestAccess::Simulation(*app), before_simulation),
        "normal mode advances no project-authored simulation");
}

void CheckBoundaryAfterMovie()
{
    auto observation = std::make_shared<GeneratedMovieObservation>();
    auto app = CreateRetailApp(
        std::make_unique<GeneratedOpeningMovie>(observation));
    Check(app.has_value(),
        "retail-required host retains generated opening playback");
    if (!app)
        return;
    const ScopedOsPointerAndFocusEventsDisabled os_events_disabled;

    const GpuHostSnapshot before_gpu = OmegaAppTestAccess::Gpu(*app);
    const auto before_simulation = OmegaAppTestAccess::Simulation(*app);
    const auto movie_frame = app->Run(1);
    const GpuHostSnapshot after_movie = OmegaAppTestAccess::Gpu(*app);
    Check(movie_frame && movie_frame->rendered_frames == 1 &&
              movie_frame->input_frames == 1U &&
              movie_frame->executed_simulation_steps == 0U,
        "the opening-movie seam renders before retail UI is available");
    Check(after_movie.frame_submissions == before_gpu.frame_submissions + 1U &&
              after_movie.blit_submissions == before_gpu.blit_submissions + 1U &&
              after_movie.successful_blit_draws ==
                  before_gpu.successful_blit_draws + 1U,
        "the first submitted frame contains only the opening movie draw");

    const auto rejected = app->Run(1);
    const GpuHostSnapshot after_rejection = OmegaAppTestAccess::Gpu(*app);
    Check(!rejected && rejected.error() == kUnavailableError,
        "movie completion fails closed before diagnostic front-end submission");
    Check(after_rejection.frame_submissions == after_movie.frame_submissions &&
              after_rejection.blit_submissions == after_movie.blit_submissions &&
              after_rejection.successful_blit_draws ==
                  after_movie.successful_blit_draws,
        "the completion frame submits no project-authored menu pixels");
    Check(observation->advance_calls == 2U &&
              observation->destruction_count == 1U &&
              !OmegaAppTestAccess::HasOpeningMoviePlayback(*app) &&
              !OmegaAppTestAccess::HasOpeningMovieTexture(*app) &&
              OmegaAppTestAccess::BootSequence(*app).phase ==
                  omega::app::BootSequencePhase::Completed,
        "movie ownership completes and releases before the retail boundary reports unavailable");
    Check(SameSimulationState(
              OmegaAppTestAccess::Simulation(*app), before_simulation),
        "movie and rejected transition frames advance no project-authored simulation");
}
} // namespace

int main(int argc, char** argv)
{
    const std::string_view group = argc == 2 ? argv[1] : "";
    if (argc > 2 || (argc == 2 && group != "--preview" && group != "--options"))
        return EXIT_FAILURE;
    if (group.empty() || group == "--preview")
    {
        CheckAnimatedRetailFrameTextureReuse();
        CheckElapsedRetailAnimation();
        CheckRunPropagatesRetailAnimationElapsed();
        CheckRetailNavigationCommitsOnlyAfterPublication();
        CheckCreationKeysBeforeDeployment();
        CheckNamePointerAndContrast();
        CheckStartingLevels();
        CheckCreationGamepad(false);
        CheckCreationGamepad(true);
        CheckRetailPointerNavigation();
        CheckDisabledRetailButtons();
        CheckStartScreenOverrideIsTransactional();
        CheckPreviewProvenanceAndActivationBoundary();
        CheckBoundaryWithoutMovie();
        CheckBoundaryAfterMovie();
    }
    if (group.empty() || group == "--options")
    {
        CheckPreviewOptionsModal();
        CheckPreviewPointerMotionStillHoverSelects();
        CheckPreviewOptionsPointer();
        CheckMovieBrowserReturn(false);
        CheckMovieBrowserReturn(true);
        CheckPreviewOptionsRoutingBoundary();
    }

    if (failures != 0)
    {
        std::cerr << failures << " retail-presentation smoke check(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "omega_app_retail_presentation_smoke: all checks passed\n";
    return EXIT_SUCCESS;
}
