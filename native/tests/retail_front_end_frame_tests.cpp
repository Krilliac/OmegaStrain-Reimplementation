#include "omega/frontend_presentation/retail_front_end_frame.h"

#include "omega/frontend_presentation/retail_front_end_nav.h"

#include "omega/asset/frontend_ir.h"
#include "omega/asset/indexed_image_ir.h"
#include "omega/content/front_end_screen_bundle.h"
#include "omega/content/game_data_service.h"
#include "omega/content/retail_front_end_presentation_capability.h"
#include "omega/frontend/compositor_math.h"
#include "omega/retail/fnt_v3_decoder.h"
#include "omega/retail/retail_string_table_decoder.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Phase 3: pure retail navigation model (compile-time coverage).
namespace nav_test
{
using omega::content::FrontEndScreenKey;
using omega::frontend::presentation::PlanRetailFrontEndNavCandidate;
using omega::frontend::presentation::ResolveRetailFrontEndNavCommit;
using omega::frontend::presentation::ResolveRetailStartScreenOverride;
using omega::frontend::presentation::RetailFrontEndNavInput;
using omega::frontend::presentation::RetailFrontEndNavState;
using omega::frontend::presentation::RetailFrontEndPresentOutcome;
using omega::frontend::presentation::ShouldProbeRetailAcceptTarget;
using omega::frontend::presentation::StepRetailFrontEndNav;

// next advances the selection; previous retreats it; both clamp to [0, count).
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 0U},
                  RetailFrontEndNavInput{.next = true}, 3U, std::nullopt)
                  .selected == 1U);
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 2U},
                  RetailFrontEndNavInput{.next = true}, 3U, std::nullopt)
                  .selected == 2U);
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 1U},
                  RetailFrontEndNavInput{.previous = true}, 3U, std::nullopt)
                  .selected == 0U);
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 0U},
                  RetailFrontEndNavInput{.previous = true}, 3U, std::nullopt)
                  .selected == 0U);
// Simultaneous previous+next is neutral.
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 1U},
                  RetailFrontEndNavInput{.previous = true, .next = true}, 3U, std::nullopt)
                  .selected == 1U);
// Accept on the Title with a routed target switches screen and resets selection.
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 0U},
                  RetailFrontEndNavInput{.accept = true}, 3U,
                  FrontEndScreenKey::CreateAgent)
                  .screen == FrontEndScreenKey::CreateAgent);
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 0U},
                  RetailFrontEndNavInput{.accept = true}, 3U,
                  FrontEndScreenKey::CreateAgent)
                  .selected == 0U);
// Accept with no target (e.g. Options) stays put.
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 2U},
                  RetailFrontEndNavInput{.accept = true}, 3U, std::nullopt)
                  .screen == FrontEndScreenKey::Title);
// Back leaves a sub-screen for the Title; back on the Title stays.
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::CreateAgent, 0U},
                  RetailFrontEndNavInput{.back = true}, 1U, std::nullopt)
                  .screen == FrontEndScreenKey::Title);
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 1U},
                  RetailFrontEndNavInput{.back = true}, 3U, std::nullopt)
                  .screen == FrontEndScreenKey::Title);

// A stale selection at or past the current screen's button count clamps into range before
// anything else acts on it, and a screen with no selectable button pins the selection at zero.
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 7U},
                  RetailFrontEndNavInput{}, 3U, std::nullopt)
                  .selected == 2U);
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 7U},
                  RetailFrontEndNavInput{.next = true}, 3U, std::nullopt)
                  .selected == 2U);
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 7U},
                  RetailFrontEndNavInput{.previous = true}, 3U, std::nullopt)
                  .selected == 1U);
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::Title, 4U},
                  RetailFrontEndNavInput{.next = true}, 0U, std::nullopt)
                  .selected == 0U);
// Back recovers the Title from a sub-screen that has no selectable button.
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::CreateAgent, 3U},
                  RetailFrontEndNavInput{.back = true}, 0U, std::nullopt)
                  .screen == FrontEndScreenKey::Title);
static_assert(StepRetailFrontEndNav(RetailFrontEndNavState{FrontEndScreenKey::CreateAgent, 3U},
                  RetailFrontEndNavInput{.back = true}, 0U, std::nullopt)
                  .selected == 0U);

// --- Probe admission --------------------------------------------------------
// A bundle load is spent only on an explicit Accept that could actually route.
constexpr RetailFrontEndNavState kTitle{FrontEndScreenKey::Title, 0U};
constexpr RetailFrontEndNavState kSubScreen{FrontEndScreenKey::CreateAgent, 0U};
constexpr std::optional<FrontEndScreenKey> kTargeted{FrontEndScreenKey::CreateAgent};

static_assert(ShouldProbeRetailAcceptTarget(
    kTitle, RetailFrontEndNavInput{.accept = true}, kTargeted));
// Back outranks Accept in the step, so an Accept beside it must cost nothing.
static_assert(!ShouldProbeRetailAcceptTarget(
    kTitle, RetailFrontEndNavInput{.accept = true, .back = true}, kTargeted));
// Accept only switches screens from the Title, so an Accept elsewhere is inert.
static_assert(!ShouldProbeRetailAcceptTarget(
    kSubScreen, RetailFrontEndNavInput{.accept = true}, kTargeted));
// A button with no declared target has nothing to load.
static_assert(!ShouldProbeRetailAcceptTarget(
    kTitle, RetailFrontEndNavInput{.accept = true}, std::nullopt));
// Navigation without Accept never loads.
static_assert(!ShouldProbeRetailAcceptTarget(
    kTitle, RetailFrontEndNavInput{.next = true}, kTargeted));
static_assert(!ShouldProbeRetailAcceptTarget(kTitle, RetailFrontEndNavInput{}, kTargeted));

// --- Candidate planning -----------------------------------------------------
// A loaded destination is admitted; an unloaded one leaves the player put. Admission never
// substitutes a different screen, and a target-less button never gains one.
static_assert(PlanRetailFrontEndNavCandidate(kTitle,
                  RetailFrontEndNavInput{.accept = true}, 3U, kTargeted, true)
                  .screen == FrontEndScreenKey::CreateAgent);
static_assert(PlanRetailFrontEndNavCandidate(kTitle,
                  RetailFrontEndNavInput{.accept = true}, 3U, kTargeted, false)
                  .screen == FrontEndScreenKey::Title);
static_assert(PlanRetailFrontEndNavCandidate(
                  RetailFrontEndNavState{FrontEndScreenKey::Title, 1U},
                  RetailFrontEndNavInput{.accept = true}, 3U, kTargeted, false)
                  .selected == 1U);
static_assert(PlanRetailFrontEndNavCandidate(
                  RetailFrontEndNavState{FrontEndScreenKey::Title, 1U},
                  RetailFrontEndNavInput{.accept = true}, 3U, kTargeted, true)
                  .selected == 0U);
static_assert(PlanRetailFrontEndNavCandidate(kTitle,
                  RetailFrontEndNavInput{.accept = true}, 3U, std::nullopt, true)
                  .screen == FrontEndScreenKey::Title);
static_assert(PlanRetailFrontEndNavCandidate(kTitle, RetailFrontEndNavInput{.accept = true}, 3U,
                  FrontEndScreenKey::LoadAgent, true)
                  .screen == FrontEndScreenKey::LoadAgent);
// Back still wins over an admitted destination on the same frame.
static_assert(PlanRetailFrontEndNavCandidate(kSubScreen,
                  RetailFrontEndNavInput{.accept = true, .back = true}, 1U,
                  kTargeted, true)
                  .screen == FrontEndScreenKey::Title);

// --- The commit invariant ---------------------------------------------------
// Only Published moves navigation. Every other outcome keeps the current state.
static_assert(ResolveRetailFrontEndNavCommit(kTitle, kSubScreen,
                  RetailFrontEndPresentOutcome::Published, true)
                  .commit);
static_assert(ResolveRetailFrontEndNavCommit(kTitle, kSubScreen,
                  RetailFrontEndPresentOutcome::Published, true)
                  .nav.screen == FrontEndScreenKey::CreateAgent);
// A published candidate never warns, even though the attempt was explicit.
static_assert(!ResolveRetailFrontEndNavCommit(kTitle, kSubScreen,
                   RetailFrontEndPresentOutcome::Published, true)
                   .warn);
static_assert(!ResolveRetailFrontEndNavCommit(kTitle, kSubScreen,
                   RetailFrontEndPresentOutcome::BundleUnavailable, true)
                   .commit);
static_assert(ResolveRetailFrontEndNavCommit(kTitle, kSubScreen,
                  RetailFrontEndPresentOutcome::BundleUnavailable, true)
                  .nav.screen == FrontEndScreenKey::Title);
static_assert(!ResolveRetailFrontEndNavCommit(kTitle, kSubScreen,
                   RetailFrontEndPresentOutcome::ComposeFailed, true)
                   .commit);
static_assert(ResolveRetailFrontEndNavCommit(kTitle, kSubScreen,
                  RetailFrontEndPresentOutcome::ComposeFailed, true)
                  .nav.screen == FrontEndScreenKey::Title);
static_assert(!ResolveRetailFrontEndNavCommit(kTitle, kSubScreen,
                   RetailFrontEndPresentOutcome::PublishFailed, true)
                   .commit);
static_assert(ResolveRetailFrontEndNavCommit(kTitle, kSubScreen,
                  RetailFrontEndPresentOutcome::PublishFailed, true)
                  .nav.screen == FrontEndScreenKey::Title);
static_assert(!ResolveRetailFrontEndNavCommit(kTitle, kSubScreen,
                   RetailFrontEndPresentOutcome::NotAttempted, true)
                   .commit);
// A warning is owed to an explicit attempt only, so an animated screen that keeps failing to
// compose cannot emit a line per rendered frame.
static_assert(ResolveRetailFrontEndNavCommit(kTitle, kSubScreen,
                  RetailFrontEndPresentOutcome::ComposeFailed, true)
                  .warn);
static_assert(!ResolveRetailFrontEndNavCommit(kTitle, kSubScreen,
                   RetailFrontEndPresentOutcome::ComposeFailed, false)
                   .warn);
// A failed same-screen recompose keeps the selection it already had.
static_assert(ResolveRetailFrontEndNavCommit(
                  RetailFrontEndNavState{FrontEndScreenKey::Title, 2U},
                  RetailFrontEndNavState{FrontEndScreenKey::Title, 1U},
                  RetailFrontEndPresentOutcome::ComposeFailed, false)
                  .nav.selected == 2U);

// --- Debug start-screen override --------------------------------------------
// Exactly two spellings are supported; anything else is not guessed.
static_assert(ResolveRetailStartScreenOverride("createagent") ==
              FrontEndScreenKey::CreateAgent);
static_assert(ResolveRetailStartScreenOverride("loadagent") == FrontEndScreenKey::LoadAgent);
static_assert(!ResolveRetailStartScreenOverride("").has_value());
static_assert(!ResolveRetailStartScreenOverride("title").has_value());
static_assert(!ResolveRetailStartScreenOverride("CreateAgent").has_value());
static_assert(!ResolveRetailStartScreenOverride("createagent ").has_value());
} // namespace nav_test

// Minimal test-only construction access, mirroring the pattern in
// frontend_presentation_tests.cpp. Each test executable defines its own copy;
// there is no cross-TU ODR concern because tests link as separate binaries.
namespace omega::content::detail
{
struct RetailFrontEndPresentationCapabilityTestAccess final
{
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
        const FrontEndScreenKey key,
        asset::FrontendWidgetDocumentIR widget_document,
        std::string primary_scope,
        FrontEndScreenBundle::VisualScopeMap visual_scopes,
        RetailFrontEndPresentationCapability capability)
    {
        return FrontEndScreenBundle(key, std::move(widget_document),
            std::move(primary_scope), std::move(visual_scopes), {}, {}, {},
            std::move(capability));
    }

    [[nodiscard]] static FrontEndTextureBinding MakeTextureBinding(
        asset::IndexedImageIR image,
        const asset::IndexedImageEncoding sampling_encoding,
        const FrontEndTextureAlphaMode alpha_mode)
    {
        return FrontEndTextureBinding(
            std::move(image), sampling_encoding, alpha_mode);
    }

    [[nodiscard]] static FrontEndScreenBundle MakeBundleWithFonts(
        const FrontEndScreenKey key,
        asset::FrontendWidgetDocumentIR widget_document,
        std::string primary_scope,
        FrontEndScreenBundle::VisualScopeMap visual_scopes,
        FrontEndScreenBundle::FontMap fonts,
        FrontEndScreenBundle::TextureMap font_atlases,
        retail::RetailStringTableIR strings,
        RetailFrontEndPresentationCapability capability)
    {
        return FrontEndScreenBundle(key, std::move(widget_document),
            std::move(primary_scope), std::move(visual_scopes),
            std::move(fonts), std::move(font_atlases), std::move(strings),
            std::move(capability));
    }
};
} // namespace omega::content::detail

namespace
{
using omega::asset::Float3IR;
using omega::asset::FrontendColorRgba8IR;
using omega::asset::FrontendTriangleIR;
using omega::asset::FrontendUvIR;
using omega::asset::FrontendVisualNodeIR;
using omega::asset::FrontendWidgetBindingIR;
using omega::asset::FrontendWidgetIR;
using omega::asset::FrontendWidgetKind;
using omega::content::FrontEndScreenBundle;
using omega::content::FrontEndScreenKey;
using omega::content::FrontEndVisualScope;
using omega::content::detail::FrontEndScreenBundleTestAccess;
using omega::content::detail::RetailFrontEndPresentationCapabilityTestAccess;
using omega::frontend::kIdentityAffineTransform12;
using omega::frontend::presentation::ComposeRetailFrontEndFrame;
using omega::frontend::presentation::RetailFrontEndFrameError;
using omega::frontend::presentation::RetailFrontEndRasterLimits;

int failures = 0;

void Check(const bool condition, const std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

// A four-corner quad in interface-element space (x horizontal, y vertical,
// z the depth axis) with two triangles sharing one uv and one color. This matches
// the real retail convention: ComposeRetailFrontEndFrame applies the axis bridge
// so screen vertical comes from Y and depth from Z. Depth Z is a constant here.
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
        .rectangle = {.left = -320.0F, .top = 224.0F, .width = 640.0F, .height = 448.0F},
        .visible = true,
        .enabled = true,
        .binding = FrontendWidgetBindingIR{
            .transform_values = kIdentityAffineTransform12.column_vectors,
        },
    };
}

// Root full-screen quad (color A) plus one immediate child quad centered on the
// canvas (color B). The root widget resolves parentless -> "ROOT_root"; the
// child widget resolves by exact identifier -> "LOGO".
[[nodiscard]] FrontEndScreenBundle MakeRootPlusChildBundle(
    const FrontendColorRgba8IR root_color,
    const FrontendColorRgba8IR child_color,
    const bool valid_capability = true,
    const bool add_degenerate_triangle = false)
{
    FrontendVisualNodeIR root_visual =
        MakeQuad("ROOT_root", 320.0F, 224.0F, root_color);
    if (add_degenerate_triangle)
    {
        // A zero-area triangle (all three vertices reference position 0). Real
        // retail IE meshes carry such helper/padding triangles; the compositor
        // must skip them fail-soft, not reject the whole screen.
        root_visual.triangles.push_back(FrontendTriangleIR{
            .position_indices = {0U, 0U, 0U},
            .uv_indices = {0U, 0U, 0U},
            .color_indices = {0U, 0U, 0U},
        });
    }
    root_visual.children.push_back(
        MakeQuad("LOGO", 80.0F, 56.0F, child_color));

    omega::asset::FrontendVisualDocumentIR document{.root = std::move(root_visual)};
    auto scope = FrontEndScreenBundleTestAccess::MakeScope(
        std::move(document),
        FrontEndVisualScope::ResourceSet{"ROOT_root", "LOGO"},
        FrontEndVisualScope::TextureMap{});
    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE", std::move(scope));

    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    root_widget.children.push_back(MakeWidget("LOGO"));

    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(valid_capability));
}

// Root quad plus a centred child quad whose OPACITY track fades it from fully
// opaque at tick 0 to fully transparent at tick 20 (Phase 3b animation). At tick 0
// the opaque child covers the root in its region; at tick 20 it is transparent and
// the root shows through, so the two composed frames differ. Nodes without tracks
// are tick-invariant (verified separately with MakeRootPlusChildBundle).
[[nodiscard]] FrontEndScreenBundle MakeAnimatedOpacityBundle()
{
    FrontendVisualNodeIR root_visual = MakeQuad("ROOT_root", 320.0F, 224.0F,
        FrontendColorRgba8IR{.red = 16U, .green = 16U, .blue = 16U, .alpha = 255U});
    FrontendVisualNodeIR child = MakeQuad("LOGO", 120.0F, 90.0F,
        FrontendColorRgba8IR{.red = 240U, .green = 48U, .blue = 48U, .alpha = 255U});
    child.animation_tracks.push_back(omega::asset::FrontendScalarAnimationTrackIR{
        .target = omega::asset::FrontendScalarAnimationTarget::Opacity,
        .keys = {
            omega::asset::FrontendScalarAnimationKeyIR{
                .timeline_tick = 0.0F, .value = 1.0F},
            omega::asset::FrontendScalarAnimationKeyIR{
                .timeline_tick = 20.0F, .value = 0.0F},
        },
    });
    root_visual.children.push_back(std::move(child));

    omega::asset::FrontendVisualDocumentIR document{.root = std::move(root_visual)};
    auto scope = FrontEndScreenBundleTestAccess::MakeScope(std::move(document),
        FrontEndVisualScope::ResourceSet{"ROOT_root", "LOGO"},
        FrontEndVisualScope::TextureMap{});
    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE", std::move(scope));

    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    root_widget.children.push_back(MakeWidget("LOGO"));

    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

// ---- Widget-binding placement fixtures ------------------------------------

// A pure translation in the twelve-coefficient column-vector form used by both
// widget bindings and visual-node local transforms. Tests stay in IE space; the
// compositor applies its axis bridge exactly once at the top of the chain.
[[nodiscard]] std::array<float, 12> TranslationTransform(
    const float translate_x, const float translate_y, const float translate_z)
{
    return std::array<float, 12>{
        1.0F, 0.0F, 0.0F,
        0.0F, 1.0F, 0.0F,
        0.0F, 0.0F, 1.0F,
        translate_x, translate_y, translate_z,
    };
}

// Synthetic geometry for the project-owned alternate-plane rule; these are not
// retail-format fixtures. The asymmetric Z interval distinguishes Y/Z selection
// and the existing bridge's +1 from the alternate projection's 224-Z policy.
[[nodiscard]] FrontendVisualNodeIR MakeAlternatePlaneQuad(
    const FrontendColorRgba8IR color)
{
    auto node = MakeQuad("XZ_PANEL", 40.0F, 20.0F, color);
    node.positions = {
        Float3IR{.x = -40.0F, .y = 7.0F, .z = 20.0F},
        Float3IR{.x = 40.0F, .y = 7.0F, .z = 20.0F},
        Float3IR{.x = 40.0F, .y = 7.0F, .z = 60.0F},
        Float3IR{.x = -40.0F, .y = 7.0F, .z = 60.0F},
    };
    return node;
}

[[nodiscard]] FrontEndScreenBundle MakePlaneRuleBundle(
    std::vector<FrontendVisualNodeIR> children,
    const FrontendColorRgba8IR root_color)
{
    auto root = MakeQuad("ROOT_root", 320.0F, 224.0F, root_color);
    root.children = std::move(children);
    auto scope = FrontEndScreenBundleTestAccess::MakeScope(
        omega::asset::FrontendVisualDocumentIR{.root = std::move(root)},
        FrontEndVisualScope::ResourceSet{"ROOT_root"},
        FrontEndVisualScope::TextureMap{});
    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE", std::move(scope));
    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = MakeWidget("ROOT")},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

struct PlacedChildOptions final
{
    bool visible_child = true;
    bool second_scope = false;
    bool hidden_ancestor = false;
    bool non_finite_transform = false;
};

// Root full-screen quad plus a child whose widget binding translates its art
// away from the IE-local origin. Optional variants exercise cross-scope
// instancing and subtree suppression without any screen-specific policy.
[[nodiscard]] FrontEndScreenBundle MakePlacedChildBundle(
    const FrontendColorRgba8IR root_color,
    const FrontendColorRgba8IR child_color,
    const PlacedChildOptions options = {})
{
    FrontendVisualNodeIR root_visual =
        MakeQuad("ROOT_root", 320.0F, 224.0F, root_color);
    FrontendVisualNodeIR child_visual =
        MakeQuad("LOGO", 40.0F, 30.0F, child_color);

    FrontEndScreenBundle::VisualScopeMap scopes;
    if (options.second_scope)
    {
        FrontendVisualNodeIR shell_root{
            .identifier = "SHELL_root",
            .transform_values = kIdentityAffineTransform12.column_vectors,
        };
        shell_root.children.push_back(std::move(child_visual));
        scopes.emplace("SHELL",
            FrontEndScreenBundleTestAccess::MakeScope(
                omega::asset::FrontendVisualDocumentIR{
                    .root = std::move(shell_root)},
                FrontEndVisualScope::ResourceSet{"SHELL_root", "LOGO"},
                FrontEndVisualScope::TextureMap{}));
    }
    else
    {
        root_visual.children.push_back(std::move(child_visual));
    }
    scopes.emplace("TITLE",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = std::move(root_visual)},
            FrontEndVisualScope::ResourceSet{"ROOT_root", "LOGO"},
            FrontEndVisualScope::TextureMap{}));

    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    FrontendWidgetIR child_widget = MakeWidget("LOGO");
    child_widget.visible = options.visible_child;
    child_widget.binding = FrontendWidgetBindingIR{
        .scope_reference =
            options.second_scope ? std::string("SHELL") : std::string(),
        .transform_values = options.non_finite_transform
            ? TranslationTransform(
                  std::numeric_limits<float>::infinity(), -150.0F, 0.0F)
            : TranslationTransform(200.0F, -150.0F, 0.0F),
    };
    if (options.hidden_ancestor)
    {
        FrontendWidgetIR hidden_group = MakeWidget("HIDDEN_GROUP");
        hidden_group.visible = false;
        hidden_group.binding.reset();
        hidden_group.children.push_back(std::move(child_widget));
        root_widget.children.push_back(std::move(hidden_group));
    }
    else
    {
        root_widget.children.push_back(std::move(child_widget));
    }

    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

// Nested widget translations must compose parent * local. The child art lands
// at +100 in X, not at either the parent's +80 or the child's +20 alone.
[[nodiscard]] FrontEndScreenBundle MakeNestedTranslationBundle(
    const FrontendColorRgba8IR root_color,
    const FrontendColorRgba8IR child_color)
{
    FrontendVisualNodeIR root_visual =
        MakeQuad("ROOT_root", 320.0F, 224.0F, root_color);
    FrontendVisualNodeIR group_visual{
        .identifier = "GROUP",
        .transform_values = kIdentityAffineTransform12.column_vectors,
    };
    group_visual.children.push_back(
        MakeQuad("LOGO", 8.0F, 40.0F, child_color));
    root_visual.children.push_back(std::move(group_visual));

    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = std::move(root_visual)},
            FrontEndVisualScope::ResourceSet{"ROOT_root", "GROUP", "LOGO"},
            FrontEndVisualScope::TextureMap{}));

    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    FrontendWidgetIR group_widget = MakeWidget("GROUP");
    group_widget.binding = FrontendWidgetBindingIR{
        .transform_values = TranslationTransform(80.0F, 0.0F, 0.0F),
    };
    FrontendWidgetIR child_widget = MakeWidget("LOGO");
    child_widget.binding = FrontendWidgetBindingIR{
        .transform_values = TranslationTransform(20.0F, 0.0F, 0.0F),
    };
    group_widget.children.push_back(std::move(child_widget));
    root_widget.children.push_back(std::move(group_widget));

    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

// Two overlapping IE siblings in authored order: one claimed by a widget, then
// one unclaimed. The later unclaimed sibling must remain above the first in this
// compositor's project-owned painter order.
[[nodiscard]] FrontEndScreenBundle MakeMixedSiblingBundle(
    const FrontendColorRgba8IR root_color,
    const FrontendColorRgba8IR claimed_color,
    const FrontendColorRgba8IR unclaimed_color)
{
    FrontendVisualNodeIR root_visual =
        MakeQuad("ROOT_root", 320.0F, 224.0F, root_color);
    FrontendVisualNodeIR claimed =
        MakeQuad("CLAIMED", 60.0F, 40.0F, claimed_color);
    claimed.transform_values = TranslationTransform(-40.0F, 0.0F, 0.0F);
    FrontendVisualNodeIR unclaimed =
        MakeQuad("UNCLAIMED", 60.0F, 40.0F, unclaimed_color);
    unclaimed.transform_values = TranslationTransform(40.0F, 0.0F, 0.0F);
    root_visual.children.push_back(std::move(claimed));
    root_visual.children.push_back(std::move(unclaimed));

    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = std::move(root_visual)},
            FrontEndVisualScope::ResourceSet{"ROOT_root", "CLAIMED"},
            FrontEndVisualScope::TextureMap{}));

    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    root_widget.children.push_back(MakeWidget("CLAIMED"));

    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

// Two widgets name the same node in a shared scope and place one instance each.
[[nodiscard]] FrontEndScreenBundle MakeSharedResourceBundle(
    const FrontendColorRgba8IR root_color,
    const FrontendColorRgba8IR panel_color)
{
    FrontendVisualNodeIR shell_root{
        .identifier = "SHELL_root",
        .transform_values = kIdentityAffineTransform12.column_vectors,
    };
    shell_root.children.push_back(
        MakeQuad("PANEL", 30.0F, 20.0F, panel_color));

    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("SHELL",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = std::move(shell_root)},
            FrontEndVisualScope::ResourceSet{"PANEL"},
            FrontEndVisualScope::TextureMap{}));
    scopes.emplace("TITLE",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = MakeQuad("ROOT_root", 320.0F, 224.0F, root_color)},
            FrontEndVisualScope::ResourceSet{"ROOT_root"},
            FrontEndVisualScope::TextureMap{}));

    const auto make_instance = [](std::string identifier,
                                   const float translate_x) {
        FrontendWidgetIR instance = MakeWidget(std::move(identifier));
        instance.binding = FrontendWidgetBindingIR{
            .scope_reference = "SHELL",
            .resource_reference = "PANEL",
            .transform_values = TranslationTransform(translate_x, 0.0F, 0.0F),
        };
        return instance;
    };
    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    root_widget.children.push_back(make_instance("INSTANCE_LEFT", -150.0F));
    root_widget.children.push_back(make_instance("INSTANCE_RIGHT", 150.0F));

    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

// Project preview-policy fixtures: these are synthetic decoded IR, not claims
// about a retail format or a particular screen's authored render order.
struct SharedBackdropOptions
{
    bool interior_primary = false;
    bool late_full_overlay = false;
    bool button_after = false;
    bool button_candidate = false;
    bool nested_candidate = false;
    bool candidate_has_child = false;
    bool same_scope = false;
    bool partial = false;
    bool border_only = false;
    bool preceding_control = false;
    std::uint8_t alpha = 255U;
};

[[nodiscard]] FrontEndScreenBundle MakeSharedBackdropBundle(
    const SharedBackdropOptions options = {})
{
    constexpr FrontendColorRgba8IR primary_color{220U, 40U, 30U, 255U};
    const FrontendColorRgba8IR backdrop_color{20U, 190U, 40U, options.alpha};
    constexpr FrontendColorRgba8IR control_color{20U, 40U, 220U, 255U};
    auto primary = MakeQuad("ROOT_root", options.interior_primary ? 160.0F : 320.0F,
        options.interior_primary ? 112.0F : 224.0F, primary_color);
    FrontendVisualNodeIR shared_root{
        .identifier = "SHELL_root",
        .transform_values = kIdentityAffineTransform12.column_vectors,
    };
    FrontendVisualNodeIR backdrop{
        .identifier = "BACKDROP",
        .transform_values = kIdentityAffineTransform12.column_vectors,
    };
    // Coverage is deliberately the union of several nodes/triangles. No
    // individual strip can cover all 25 inset sample points.
    const auto strip = [&](std::string name, const float half_width,
                           const float half_height, const float x, const float y) {
        auto node = MakeQuad(std::move(name), half_width, half_height, backdrop_color);
        node.transform_values = TranslationTransform(x, y, 0.0F);
        return node;
    };
    if (options.border_only)
    {
        backdrop.children.push_back(strip("TOP", 320.0F, 30.0F, 0.0F, 194.0F));
        backdrop.children.push_back(strip("BOTTOM", 320.0F, 30.0F, 0.0F, -194.0F));
        backdrop.children.push_back(strip("LEFT", 30.0F, 164.0F, -290.0F, 0.0F));
        backdrop.children.push_back(strip("RIGHT", 30.0F, 164.0F, 290.0F, 0.0F));
    }
    else
    {
        backdrop.children.push_back(strip("LEFT", 160.0F, 224.0F, -160.0F, 0.0F));
        if (!options.partial)
        {
            backdrop.children.push_back(strip("RIGHT", 160.0F, 224.0F, 160.0F, 0.0F));
        }
    }
    if (options.same_scope)
    {
        primary.children.push_back(std::move(backdrop));
    }
    else
    {
        shared_root.children.push_back(std::move(backdrop));
    }
    shared_root.children.push_back(MakeQuad("CONTROL", 25.0F, 20.0F, control_color));
    shared_root.children.push_back(MakeQuad("OVERLAY", 320.0F, 224.0F, control_color));
    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE", FrontEndScreenBundleTestAccess::MakeScope(
        omega::asset::FrontendVisualDocumentIR{.root = std::move(primary)},
        FrontEndVisualScope::ResourceSet{"ROOT_root", "BACKDROP"}, {}));
    scopes.emplace("SHELL", FrontEndScreenBundleTestAccess::MakeScope(
        omega::asset::FrontendVisualDocumentIR{.root = std::move(shared_root)},
        FrontEndVisualScope::ResourceSet{"BACKDROP", "CONTROL", "OVERLAY"}, {}));
    auto root = MakeWidget("ROOT");
    const auto claim = [](std::string name, std::string resource) {
        auto widget = MakeWidget(std::move(name));
        widget.binding = FrontendWidgetBindingIR{
            .scope_reference = "SHELL",
            .resource_reference = std::move(resource),
            .transform_values = kIdentityAffineTransform12.column_vectors,
        };
        return widget;
    };
    if (options.preceding_control)
    {
        root.children.push_back(claim("EARLY_CONTROL", "CONTROL"));
    }
    auto candidate = claim("BACKGROUND_INSTANCE", "BACKDROP");
    if (options.same_scope)
    {
        candidate.binding->scope_reference = "TITLE";
    }
    if (options.button_candidate)
    {
        candidate.kind = FrontendWidgetKind::Button;
    }
    if (options.candidate_has_child)
    {
        candidate.children.push_back(claim("OWNED_CONTROL", "CONTROL"));
    }
    if (options.nested_candidate)
    {
        auto group = MakeWidget("GROUP_WITHOUT_ART");
        group.children.push_back(std::move(candidate));
        root.children.push_back(std::move(group));
    }
    else
    {
        root.children.push_back(std::move(candidate));
    }
    if (options.late_full_overlay)
    {
        root.children.push_back(claim("LATE_OVERLAY", "OVERLAY"));
    }
    if (options.button_after)
    {
        auto button = claim("SMALL_BUTTON", "CONTROL");
        button.kind = FrontendWidgetKind::Button;
        root.children.push_back(std::move(button));
    }
    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root)}, "TITLE",
        std::move(scopes), RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

// A moderately heavy source node instanced by many claims. The synthetic
// triangles intentionally overlap; this fixture measures bounded intermediate
// materialization, not final image complexity.
[[nodiscard]] FrontEndScreenBundle MakeHeavySharedClaimsBundle(
    const FrontendColorRgba8IR root_color,
    const FrontendColorRgba8IR panel_color,
    const std::uint32_t claim_count,
    const std::uint32_t source_triangle_count)
{
    FrontendVisualNodeIR panel =
        MakeQuad("PANEL", 30.0F, 20.0F, panel_color);
    const FrontendTriangleIR repeated_triangle = panel.triangles.front();
    panel.triangles.assign(source_triangle_count, repeated_triangle);

    FrontendVisualNodeIR shell_root{
        .identifier = "SHELL_root",
        .transform_values = kIdentityAffineTransform12.column_vectors,
    };
    shell_root.children.push_back(std::move(panel));

    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("SHELL",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = std::move(shell_root)},
            FrontEndVisualScope::ResourceSet{"PANEL"},
            FrontEndVisualScope::TextureMap{}));
    scopes.emplace("TITLE",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = MakeQuad("ROOT_root", 320.0F, 224.0F, root_color)},
            FrontEndVisualScope::ResourceSet{"ROOT_root"},
            FrontEndVisualScope::TextureMap{}));

    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    for (std::uint32_t claim_index = 0U; claim_index < claim_count;
         ++claim_index)
    {
        FrontendWidgetIR instance =
            MakeWidget("HEAVY_CLAIM_" + std::to_string(claim_index));
        instance.binding = FrontendWidgetBindingIR{
            .scope_reference = "SHELL",
            .resource_reference = "PANEL",
            .transform_values = kIdentityAffineTransform12.column_vectors,
        };
        root_widget.children.push_back(std::move(instance));
    }

    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

// A widget resolves PANEL below two non-identity visual ancestors. Its final
// transform is widget(+100) * shell-root(+30) * group(+40) * panel-local,
// matching the inspector's widget_transform * record.world_transform rule.
[[nodiscard]] FrontEndScreenBundle MakeVisualAncestorTransformBundle(
    const FrontendColorRgba8IR root_color,
    const FrontendColorRgba8IR panel_color)
{
    FrontendVisualNodeIR shell_root{
        .identifier = "SHELL_root",
        .transform_values = TranslationTransform(30.0F, 0.0F, 0.0F),
    };
    FrontendVisualNodeIR group{
        .identifier = "GROUP",
        .transform_values = TranslationTransform(40.0F, 0.0F, 0.0F),
    };
    group.children.push_back(
        MakeQuad("PANEL", 20.0F, 30.0F, panel_color));
    shell_root.children.push_back(std::move(group));

    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("SHELL",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = std::move(shell_root)},
            FrontEndVisualScope::ResourceSet{"PANEL"},
            FrontEndVisualScope::TextureMap{}));
    scopes.emplace("TITLE",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = MakeQuad("ROOT_root", 320.0F, 224.0F, root_color)},
            FrontEndVisualScope::ResourceSet{"ROOT_root"},
            FrontEndVisualScope::TextureMap{}));

    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    FrontendWidgetIR instance = MakeWidget("INSTANCE");
    instance.binding = FrontendWidgetBindingIR{
        .scope_reference = "SHELL",
        .resource_reference = "PANEL",
        .transform_values = TranslationTransform(100.0F, 0.0F, 0.0F),
    };
    root_widget.children.push_back(std::move(instance));

    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

// Two widgets instance one shared parent resource, and each nested widget claims
// the same child below it. Correct instance-aware consumption emits
// parentA,childA,parentB,childB. Global node consumption emits childB before
// parentB and lets parentB cover it at the second instance's centre.
[[nodiscard]] FrontEndScreenBundle MakeSharedNestedInstanceBundle(
    const FrontendColorRgba8IR root_color,
    const FrontendColorRgba8IR parent_color,
    const FrontendColorRgba8IR child_color)
{
    FrontendVisualNodeIR shell_root{
        .identifier = "SHELL_root",
        .transform_values = kIdentityAffineTransform12.column_vectors,
    };
    FrontendVisualNodeIR parent =
        MakeQuad("PARENT", 60.0F, 50.0F, parent_color);
    parent.children.push_back(
        MakeQuad("CHILD", 20.0F, 20.0F, child_color));
    shell_root.children.push_back(std::move(parent));

    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("SHELL",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = std::move(shell_root)},
            FrontEndVisualScope::ResourceSet{"PARENT", "CHILD"},
            FrontEndVisualScope::TextureMap{}));
    scopes.emplace("TITLE",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = MakeQuad("ROOT_root", 320.0F, 224.0F, root_color)},
            FrontEndVisualScope::ResourceSet{"ROOT_root"},
            FrontEndVisualScope::TextureMap{}));

    const auto make_instance = [](std::string identifier,
                                   const float translate_x) {
        FrontendWidgetIR parent_widget = MakeWidget(std::move(identifier));
        parent_widget.binding = FrontendWidgetBindingIR{
            .scope_reference = "SHELL",
            .resource_reference = "PARENT",
            .transform_values = TranslationTransform(translate_x, 0.0F, 0.0F),
        };
        FrontendWidgetIR child_widget =
            MakeWidget(parent_widget.identifier + "_CHILD");
        child_widget.binding = FrontendWidgetBindingIR{
            .scope_reference = "SHELL",
            .resource_reference = "CHILD",
            .transform_values = kIdentityAffineTransform12.column_vectors,
        };
        parent_widget.children.push_back(std::move(child_widget));
        return parent_widget;
    };

    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    root_widget.children.push_back(make_instance("INSTANCE_A", -120.0F));
    root_widget.children.push_back(make_instance("INSTANCE_B", 120.0F));

    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

// A widget tree beyond the compositor's explicit traversal bound. No extra IE
// art is needed: the claim pass must report the bound rather than partially
// composing a tree whose deeper ownership state was not inspected.
[[nodiscard]] FrontEndScreenBundle MakeExcessiveWidgetDepthBundle(
    const FrontendColorRgba8IR root_color)
{
    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = MakeQuad("ROOT_root", 320.0F, 224.0F, root_color)},
            FrontEndVisualScope::ResourceSet{"ROOT_root"},
            FrontEndVisualScope::TextureMap{}));

    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    FrontendWidgetIR* cursor = &root_widget;
    for (std::uint32_t depth = 0U; depth < 64U; ++depth)
    {
        FrontendWidgetIR wrapper =
            MakeWidget("DEPTH_" + std::to_string(depth));
        wrapper.binding.reset();
        cursor->children.push_back(std::move(wrapper));
        cursor = &cursor->children.back();
    }

    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

// A visual tree beyond the compositor's explicit traversal bound. Preflight
// must reject it before ResolveVisualBinding or raster submission can expose a
// partial prefix.
[[nodiscard]] FrontEndScreenBundle MakeExcessiveVisualDepthBundle(
    const FrontendColorRgba8IR root_color)
{
    FrontendVisualNodeIR root_visual =
        MakeQuad("ROOT_root", 320.0F, 224.0F, root_color);
    FrontendVisualNodeIR* cursor = &root_visual;
    for (std::uint32_t depth = 0U; depth < 64U; ++depth)
    {
        FrontendVisualNodeIR child{
            .identifier = "VISUAL_DEPTH_" + std::to_string(depth),
            .transform_values = kIdentityAffineTransform12.column_vectors,
        };
        cursor->children.push_back(std::move(child));
        cursor = &cursor->children.back();
    }

    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE",
        FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{
                .root = std::move(root_visual)},
            FrontEndVisualScope::ResourceSet{"ROOT_root"},
            FrontEndVisualScope::TextureMap{}));

    return FrontEndScreenBundleTestAccess::MakeBundle(FrontEndScreenKey::Title,
        omega::asset::FrontendWidgetDocumentIR{.root = MakeWidget("ROOT")},
        "TITLE", std::move(scopes),
        RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

[[nodiscard]] std::array<std::uint8_t, 4U> Pixel(
    const omega::frontend::presentation::OwnedRgba8Frame& frame,
    const std::uint32_t x, const std::uint32_t y)
{
    const std::size_t offset =
        (static_cast<std::size_t>(y) * frame.width + x) * 4U;
    return {frame.pixels[offset], frame.pixels[offset + 1U],
        frame.pixels[offset + 2U], frame.pixels[offset + 3U]};
}

// ---- Phase 2 GUI text-pass fixtures --------------------------------------
using omega::asset::IndexedImageEncoding;
using omega::asset::IndexedImageIR;
using omega::asset::RawGsRgba8;
using omega::content::FrontEndTextureAlphaMode;
using omega::content::FrontEndTextureBinding;
using omega::frontend::presentation::RetailFrontEndFrameDiagnostics;
using omega::retail::FntV3GlyphIR;
using omega::retail::FntV3IR;
using omega::retail::RetailStringEntryIR;
using omega::retail::RetailStringTableIR;

// One glyph per printable ASCII code (index = codepoint - 0x21), each a nonzero
// atlas UV box. Mirrors the synthetic font in frontend_text_layout_tests.
[[nodiscard]] FntV3IR MakeFont()
{
    FntV3IR font;
    font.atlas_reference = "SYNTHFNT.TDX";
    font.raw_byte_16 = 7U;
    font.raw_byte_17 = 2U;
    font.space_advance = 3;
    font.glyphs.resize(0x7EU - 0x21U + 1U);
    for (auto& glyph : font.glyphs)
    {
        glyph = FntV3GlyphIR{
            .u_left = 0.10F, .u_right = 0.20F, .v_top = 0.10F, .v_bottom = 0.30F};
    }
    return font;
}

// A 256x256 opaque white indexed atlas so any glyph UV samples a visible texel.
[[nodiscard]] FrontEndTextureBinding MakeFontAtlas()
{
    IndexedImageIR image;
    image.width = 256U;
    image.height = 256U;
    image.source_encoding = IndexedImageEncoding::Indexed8;
    image.indices.assign(
        static_cast<std::size_t>(image.width) * image.height, 1U);
    // Indexed8 requires a full 256-entry palette (sampler contract). GS channels
    // are on a 0..128 scale (128 == 1.0); index 1 (the only one used) is opaque
    // white, index 0 is transparent, the rest are unused padding.
    image.palette.assign(256U,
        RawGsRgba8{.red = 128U, .green = 128U, .blue = 128U, .alpha = 128U});
    image.palette[0U] = RawGsRgba8{.red = 0U, .green = 0U, .blue = 0U,
        .alpha = 0U};
    return FrontEndScreenBundleTestAccess::MakeTextureBinding(std::move(image),
        IndexedImageEncoding::Indexed8,
        FrontEndTextureAlphaMode::UsesPaletteAlpha);
}

// A valid IE root plus caller-authored synthetic GUI text widgets and strings.
// Missing font/atlas exercises the text pass's existing fail-soft path.
[[nodiscard]] FrontEndScreenBundle MakeGuiTextBundle(
    const FrontEndScreenKey key, std::vector<FrontendWidgetIR> widgets,
    RetailStringTableIR strings = {}, const bool provide_font = true,
    std::vector<FrontendVisualNodeIR> visuals = {})
{
    FrontendVisualNodeIR root_visual = MakeQuad("ROOT_root", 320.0F, 224.0F,
        FrontendColorRgba8IR{.red = 20U, .green = 40U, .blue = 60U,
            .alpha = 255U});
    root_visual.children = std::move(visuals);
    omega::asset::FrontendVisualDocumentIR document{
        .root = std::move(root_visual)};
    auto scope = FrontEndScreenBundleTestAccess::MakeScope(std::move(document),
        FrontEndVisualScope::ResourceSet{"ROOT_root"},
        FrontEndVisualScope::TextureMap{});
    FrontEndScreenBundle::VisualScopeMap scopes;
    scopes.emplace("TITLE", std::move(scope));

    FrontendWidgetIR root_widget = MakeWidget("ROOT");
    root_widget.children = std::move(widgets);

    FrontEndScreenBundle::FontMap fonts;
    FrontEndScreenBundle::TextureMap atlases;
    if (provide_font)
    {
        fonts.emplace("DEFAULT.FNT", MakeFont());
        atlases.emplace("SYNTHFNT.TDX", MakeFontAtlas());
    }

    return FrontEndScreenBundleTestAccess::MakeBundleWithFonts(
        key,
        omega::asset::FrontendWidgetDocumentIR{.root = std::move(root_widget)},
        "TITLE", std::move(scopes), std::move(fonts), std::move(atlases),
        std::move(strings),
        RetailFrontEndPresentationCapabilityTestAccess::Make(true));
}

[[nodiscard]] FrontendWidgetIR MakePcLabelRow(std::string identifier = "LABEL")
{
    auto row = MakeWidget(std::move(identifier));
    row.kind = FrontendWidgetKind::Button;
    row.rectangle = {
        .left = -240.0F, .top = 40.0F, .width = 480.0F, .height = 40.0F};
    row.text_reference = "";
    return row;
}

[[nodiscard]] FrontEndScreenBundle MakeTextBundle(
    const bool provide_font, std::string text = "AB")
{
    FrontendWidgetIR label = MakeWidget("LABEL");
    label.kind = FrontendWidgetKind::Text;
    label.rectangle = {
        .left = -60.0F, .top = 40.0F, .width = 120.0F, .height = 40.0F};
    // "$key" localization reference; the table stores the '$'-stripped key
    // pre-lowercased (as the decoder does), and Find lowercases the query.
    label.text_reference = "$MENU_KEY";
    RetailStringTableIR strings;
    strings.entries.push_back(
        RetailStringEntryIR{.key = "menu_key", .value = std::move(text)});

    return MakeGuiTextBundle(FrontEndScreenKey::Title, {std::move(label)},
        std::move(strings), provide_font);
}
// Project-owned display labels use synthetic text, never claimed retail bytes.
void CheckCreationControllerMarkers()
{
    const FrontendColorRgba8IR red{255U, 0U, 0U, 255U};
    const FrontendColorRgba8IR green{0U, 255U, 0U, 255U};
    const auto make_group = [&](const std::string& id, bool shoulders) {
        auto group = MakeQuad(id, 1.0F, 1.0F, green);
        group.triangles.clear();
        auto marker = MakeQuad("center", 4.0F, 4.0F, green);
        marker.texture_member = "Bracket.TDX";
        group.children.push_back(marker);
        auto right = MakeQuad("right", 4.0F, 4.0F, red);
        right.transform_values[9] = 60.0F;
        right.texture_member = shoulders ? "R1_test.tdx" : "triangle.tdx";
        group.children.push_back(right);
        if (shoulders)
        {
            auto left = MakeQuad("left", 4.0F, 4.0F, red);
            left.transform_values[9] = -60.0F;
            left.texture_member = "L1_test.tdx";
            group.children.push_back(left);
        }
        return group;
    };
    const auto fixture = [&](FrontEndScreenKey key) {
        auto root = MakeWidget("ROOT");
        auto visual = MakeQuad("ROOT_root", 320.0F, 224.0F, {0U, 0U, 64U, 255U});
        FrontEndVisualScope::ResourceSet resources{"ROOT_root"};
        visual.children.push_back(make_group("UNBOUND", true));
        for (int i = 0; i < 8; ++i)
        {
            const auto id = "ROW" + std::to_string(i);
            resources.insert(id);
            auto row = MakeWidget(id);
            row.kind = FrontendWidgetKind::Button;
            row.visible = i != 5;
            row.enabled = i != 6;
            row.rectangle = {-270.0F, 154.0F - 40.0F * static_cast<float>(i), 100.0F, 20.0F};
            row.binding->transform_values[9] = -210.0F;
            row.binding->transform_values[0] = i < 2 ? 1.0F : 0.75F;
            if (i == 7)
                row.rectangle.left = std::numeric_limits<float>::quiet_NaN();
            auto group = make_group(id, i < 2);
            if (i == 0)
            {
                // This marker has its own hidden widget. A parent focus
                // must not revive it via the unclaimed-template fallback.
                auto independent = MakeWidget("INDEPENDENT");
                independent.visible = false;
                resources.insert(independent.identifier);
                auto hidden = MakeQuad(independent.identifier, 4.0F, 4.0F, red);
                hidden.texture_member = "L1_hidden.tdx";
                hidden.transform_values[9] = 30.0F;
                row.children.push_back(std::move(independent));
                group.children.push_back(std::move(hidden));
            }
            root.children.push_back(std::move(row));
            group.transform_values[9] = -210.0F;
            visual.children.push_back(std::move(group));
        }
        auto header = MakeQuad("legend", 5.0F, 5.0F, red);
        header.texture_member = "L1_header.tdx";
        header.transform_values[9] = 180.0F;
        visual.children.push_back(header);
        FrontEndScreenBundle::VisualScopeMap scopes;
        scopes.emplace("TITLE", FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{.root = std::move(visual)},
            std::move(resources), FrontEndVisualScope::TextureMap{}));
        return FrontEndScreenBundleTestAccess::MakeBundle(key,
            omega::asset::FrontendWidgetDocumentIR{.root = std::move(root)},
            "TITLE", std::move(scopes), RetailFrontEndPresentationCapabilityTestAccess::Make(true));
    };
    const auto creation = fixture(FrontEndScreenKey::CreateAgent);
    const auto baseline = ComposeRetailFrontEndFrame(creation, {}, nullptr, "MISSING");
    Check(baseline && Pixel(*baseline, 500U, 224U)[0] == 255U &&
              Pixel(*baseline, 320U, 224U)[1] == 0U,
        "unclaimed templates stay hidden while standalone legend art remains");
    if (!baseline)
        return;
    for (std::uint32_t i = 0; i < 8U; ++i)
    {
        const auto frame = ComposeRetailFrontEndFrame(
            creation, {}, nullptr, "ROW" + std::to_string(i));
        bool matches = frame.has_value();
        if (frame)
        {
            for (std::uint32_t row = 0; row < 8U; ++row)
            {
                const auto y = 80U + 40U * row;
                const bool selected = i == row && row < 5U;
                matches &= (Pixel(*frame, 100U, y)[1] == 255U) == selected;
                matches &= (Pixel(*frame, row < 2U ? 160U : 145U, y)[0] == 255U) == selected;
                matches &= (Pixel(*frame, 40U, y)[0] == 255U) == (selected && row < 2U);
            }
            matches &= Pixel(*frame, 130U, 80U)[0] == 0U;
            if (i >= 5U)
                matches &= frame->pixels == baseline->pixels;
        }
        Check(matches, "only the selected visible and enabled row draws its own controller markers");
    }
    const auto title = fixture(FrontEndScreenKey::Title);
    const auto neutral = ComposeRetailFrontEndFrame(title);
    const auto selected = ComposeRetailFrontEndFrame(title, {}, nullptr, "ROW0");
    Check(neutral && selected && neutral->pixels == selected->pixels,
        "other screens retain authored marker placement");
}

void CheckCreationKeyboardLegend()
{
    const FrontendColorRgba8IR color{255U, 20U, 25U, 255U};
    auto shoulder = MakeQuad("left", 80.0F, 30.0F, color);
    shoulder.texture_member = "l1_test.tdx";
    auto footer = MakeQuad("ButtonSquare", 40.0F, 30.0F, color);
    auto bracket = MakeQuad("bracket", 44.0F, 28.0F, color);
    bracket.texture_member = "BRACKET.TDX";
    auto unrelated = MakeQuad("keep", 8.0F, 8.0F, color);
    unrelated.texture_member = "L10_test.tdx";
    auto caption = MakePcLabelRow();
    caption.kind = FrontendWidgetKind::Text;
    caption.text_reference = "$SAVE";
    RetailStringTableIR strings;
    strings.entries.push_back({.key = "save", .value = "Save"});
    const auto fixture = [&](FrontEndScreenKey key) {
        return MakeGuiTextBundle(key, {caption}, strings, true, {shoulder, footer, bracket, unrelated});
    };
    const auto create = fixture(FrontEndScreenKey::CreateAgent);
    RetailFrontEndFrameDiagnostics pc{}, original{}, title{};
    const auto raw = ComposeRetailFrontEndFrame(create, {}, &original, {}, 0U, {}, {}, false);
    const auto adapted = ComposeRetailFrontEndFrame(create, {}, &pc, {}, 0U, {}, {}, true);
    const auto other = ComposeRetailFrontEndFrame(
        fixture(FrontEndScreenKey::Title), {}, &title, {}, 0U, {}, {}, true);
    const auto again = ComposeRetailFrontEndFrame(create, {}, nullptr, {}, 0U, {}, {}, false);
    Check(raw && adapted && other && again && raw->pixels == again->pixels &&
              original.ie_triangles_emitted == 10U && pc.ie_triangles_emitted == 4U &&
              title.ie_triangles_emitted == original.ie_triangles_emitted,
        "only adapted creation hides shoulder and footer art, preserving other quads");
    Check(original.glyph_quads_emitted == 4U && pc.glyph_quads_emitted == 8U &&
              title.glyph_quads_emitted == 7U && pc.text_layouts_failed == 0U,
        "creation Save shows a single F4 hint and other screens retain their own binding");
}

void CheckPcProfileLabels()
{
    const std::array<std::string_view, 1U> labels{"PC A"};
    RetailStringTableIR expected_strings;
    expected_strings.entries.push_back({.key = "expected", .value = "PC A"});
    auto static_row = MakePcLabelRow();
    static_row.text_reference = "$EXPECTED";
    const auto expected = ComposeRetailFrontEndFrame(MakeGuiTextBundle(
        FrontEndScreenKey::LoadAgent, {static_row}, expected_strings));
    RetailFrontEndFrameDiagnostics diagnostics;
    const auto labeled = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {MakePcLabelRow()}),
        {}, &diagnostics, {}, 0U, {}, labels);
    Check(labeled && expected && labeled->pixels == expected->pixels,
        "PC label final display text renders exactly like the same static text");
    Check(diagnostics.pc_labels_resolved == 1U &&
              diagnostics.pc_labels_emitted == 1U &&
              diagnostics.strings_resolved == 0U && diagnostics.strings_missing == 0U &&
              diagnostics.glyph_quads_emitted == 3U,
        "PC label resolution is counted separately and preserves display spaces");

    for (const bool offscreen : {false, true})
    {
        auto hidden = MakePcLabelRow();
        if (offscreen)
            hidden.rectangle.left = 2000.0F;
        const auto result = ComposeRetailFrontEndFrame(
            MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {hidden}, {}, offscreen),
            {}, &diagnostics, {}, 0U, {}, labels);
        Check(result && diagnostics.pc_labels_resolved == 1U &&
                  diagnostics.pc_labels_emitted == 0U,
            "a resolved PC row without an on-canvas glyph cannot become an action");
    }

    const auto selected = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {MakePcLabelRow()}),
        {}, nullptr, "LABEL", 0U, {}, labels);
    const auto unmatched = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {MakePcLabelRow()}),
        {}, nullptr, "ABSENT", 0U, {}, labels);
    Check(selected && labeled && selected->pixels != labeled->pixels &&
              unmatched && unmatched->pixels == labeled->pixels,
        "PC labels retain selected-identifier highlighting");

    // Every denial must retain the ordinary frame, including an explicitly
    // supplied empty string-table key whose value is authoritative.
    for (unsigned int case_index = 0U; case_index < 7U; ++case_index)
    {
        auto row = MakePcLabelRow();
        auto key = FrontEndScreenKey::LoadAgent;
        RetailStringTableIR strings;
        switch (case_index)
        {
        case 0U:
            row.text_reference = "$KNOWN";
            strings.entries.push_back({.key = "known", .value = "AB"});
            break;
        case 1U: row.text_reference = "$UNRESOLVED"; break;
        case 2U: row.text_reference.reset(); break;
        case 3U: row.kind = FrontendWidgetKind::Text; break;
        case 4U: key = FrontEndScreenKey::Title; break;
        case 5U:
            strings.entries.push_back({.key = "", .value = "STATIC"});
            break;
        case 6U:
            strings.entries.push_back({.key = "", .value = ""});
            break;
        }
        const auto baseline = ComposeRetailFrontEndFrame(
            MakeGuiTextBundle(key, {row}, strings));
        const auto supplied = ComposeRetailFrontEndFrame(
            MakeGuiTextBundle(key, {row}, strings), {}, &diagnostics,
            {}, 0U, {}, labels);
        Check(baseline && supplied && baseline->pixels == supplied->pixels &&
                  diagnostics.pc_labels_resolved == 0U,
            "PC labels preserve static, unresolved, absent, non-Button and other-screen text");
        if (case_index == 1U)
            Check(diagnostics.strings_missing == 1U,
                "unresolved nonempty reference remains a missing static string");
        if (case_index == 0U || case_index >= 5U)
            Check(diagnostics.strings_resolved == 1U,
                "static lookup including an empty key retains its diagnostics");
    }

    const auto blank = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {MakePcLabelRow()}),
        {}, &diagnostics);
    Check(blank && diagnostics.pc_labels_resolved == 0U &&
              diagnostics.strings_missing == 1U && diagnostics.glyph_quads_emitted == 0U,
        "omitting PC labels preserves the default blank row");
    const std::array<std::string_view, 7U> invalid{
        "", std::string_view("A\0B", 3U), "A\nB", "A\tB",
        std::string_view("\x1f", 1U), std::string_view("\x7f", 1U),
        std::string_view("\x80", 1U)};
    for (const auto invalid_label : invalid)
    {
        const std::array one{invalid_label};
        const auto frame = ComposeRetailFrontEndFrame(
            MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {MakePcLabelRow()}),
            {}, &diagnostics, {}, 0U, {}, one);
        Check(frame && blank && frame->pixels == blank->pixels &&
                  diagnostics.pc_labels_resolved == 0U && diagnostics.strings_missing == 1U,
            "empty, control, embedded-NUL and non-ASCII PC labels fail soft");
    }
    const std::string oversized(33U, 'A');
    const std::array<std::string_view, 1U> too_long{oversized};
    const auto rejected = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {MakePcLabelRow()}),
        {}, &diagnostics, {}, 0U, {}, too_long);
    Check(rejected && blank && rejected->pixels == blank->pixels &&
              diagnostics.pc_labels_resolved == 0U,
        "33-byte PC labels are rejected rather than truncated into validity");
    const std::string maximum(32U, '~');
    for (const auto valid : {std::string_view("!"), std::string_view(" "),
                               std::string_view(maximum)})
    {
        auto row = MakePcLabelRow();
        row.rectangle.width = 1000.0F;
        const std::array one{valid};
        const auto frame = ComposeRetailFrontEndFrame(
            MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {row}),
            {}, &diagnostics, {}, 0U, {}, one);
        Check(frame && diagnostics.pc_labels_resolved == 1U &&
                  diagnostics.strings_missing == 0U,
            "1 and 32 bytes and both printable ASCII boundaries are accepted");
    }

    // Visible/enabled Button ordinal includes authoritative/static and absent
    // references, but excludes Text widgets, hidden subtrees and disabled rows.
    auto hidden = MakeWidget("HIDDEN");
    hidden.visible = false;
    hidden.children.push_back(MakePcLabelRow("HIDDEN_CHILD"));
    auto disabled = MakePcLabelRow("DISABLED");
    disabled.enabled = false;
    auto text = MakePcLabelRow("TEXT");
    text.kind = FrontendWidgetKind::Text;
    auto absent = MakePcLabelRow("NO_REFERENCE");
    absent.text_reference.reset();
    auto authoritative = MakePcLabelRow("STATIC");
    authoritative.text_reference = "$STATIC";
    authoritative.rectangle.top = 120.0F;
    auto parent = MakeWidget("NESTED");
    parent.children.push_back(MakePcLabelRow("NESTED_ROW"));
    auto last = MakePcLabelRow("LAST");
    last.rectangle.top = -80.0F;
    std::vector<FrontendWidgetIR> rows{
        hidden, disabled, text, absent, authoritative, parent, last};
    RetailStringTableIR row_strings;
    row_strings.entries.push_back({.key = "static", .value = "S"});
    const std::array<std::string_view, 4U> ordered_labels{
        "IGNORED_NO_REF", "IGNORED_STATIC", "PC A", "PC BBB"};
    const auto ordered = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, rows, row_strings),
        {}, &diagnostics, {}, 0U, {}, ordered_labels);
    rows[5U].children[0U].text_reference = "$FIRST";
    rows[6U].text_reference = "$SECOND";
    row_strings.entries.push_back({.key = "first", .value = "PC A"});
    row_strings.entries.push_back({.key = "second", .value = "PC BBB"});
    const auto ordered_expected = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, rows, row_strings));
    Check(ordered && ordered_expected && ordered->pixels == ordered_expected->pixels &&
              diagnostics.pc_labels_resolved == 2U && diagnostics.strings_resolved == 1U,
        "PC labels track enabled visible Button preorder through hidden and nested groups");

    // An invalid first value cannot shift the following ordinal onto its row;
    // surplus values also cannot manufacture another row.
    auto second = MakePcLabelRow("SECOND");
    second.rectangle.top = -80.0F;
    const std::array<std::string_view, 3U> sparse_labels{"", "PC A", "EXTRA"};
    const auto sparse = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {MakePcLabelRow(), second}),
        {}, &diagnostics, {}, 0U, {}, sparse_labels);
    second.text_reference = "$EXPECTED";
    const auto sparse_expected = ComposeRetailFrontEndFrame(MakeGuiTextBundle(
        FrontEndScreenKey::LoadAgent, {MakePcLabelRow(), second}, expected_strings));
    Check(sparse && sparse_expected && sparse->pixels == sparse_expected->pixels &&
              diagnostics.pc_labels_resolved == 1U && diagnostics.strings_missing == 1U,
        "invalid and surplus PC labels preserve ordinal positions");
    const auto short_span = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent,
            {MakePcLabelRow(), MakePcLabelRow("NO_VALUE")}),
        {}, &diagnostics, {}, 0U, {}, labels);
    Check(short_span && diagnostics.pc_labels_resolved == 1U &&
              diagnostics.strings_missing == 1U,
        "a shorter label span leaves the unmatched row blank");

    auto narrow = MakePcLabelRow();
    narrow.rectangle.width = 90.0F;
    const std::array<std::string_view, 1U> long_label{"ABCDEFGH"};
    const auto ellipsized = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {narrow}),
        {}, &diagnostics, {}, 0U, {}, long_label);
    narrow.text_reference = "$DOTS";
    RetailStringTableIR dots;
    dots.entries.push_back({.key = "dots", .value = "..."});
    const auto literal_dots = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {narrow}, dots));
    Check(ellipsized && literal_dots && ellipsized->pixels == literal_dots->pixels &&
              diagnostics.glyph_quads_emitted == 3U && diagnostics.pc_labels_resolved == 1U,
        "a narrow PC row lays out literal three-dot ellipsis within its rectangle");

    // A centered PC caption leaves both ends of the row clear for the
    // animated selector. Its shorter text keeps the original center point.
    auto bracketed = MakePcLabelRow();
    bracketed.rectangle.left = -120.0F;
    bracketed.rectangle.width = 240.0F;
    bracketed.text_alignment = omega::asset::FrontendTextAlignment::Center;
    const auto inset = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {bracketed}),
        {}, &diagnostics, {}, 0U, {}, long_label);
    bracketed.text_reference = "$SHORTENED";
    RetailStringTableIR shortened;
    shortened.entries.push_back({.key = "shortened", .value = "AB..."});
    const auto expected_inset = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {bracketed}, shortened));
    Check(inset && expected_inset && inset->pixels == expected_inset->pixels &&
              diagnostics.glyph_quads_emitted == 5U,
        "centered PC text leaves room for the moving selector at both edges");

    // Six 25.6-pixel cells fit inside the selector at native spacing.
    // The extra two pixels per glyph push the final digit out of the row.
    bracketed.text_reference = "";
    const std::array<std::string_view, 1U> numbered{"ABCDE3"};
    const auto complete = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {bracketed}),
        {}, &diagnostics, {}, 0U, {}, numbered);
    Check(complete && diagnostics.glyph_quads_emitted == 6U && diagnostics.pc_labels_emitted == 1U,
        "PC labels retain the distinguishing last digit when native glyph widths fit");

    const std::array<std::string_view, 1U> one_glyph{"A"};
    const auto exact = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {MakePcLabelRow()}),
        RetailFrontEndRasterLimits{.maximum_triangles = 4U},
        nullptr, {}, 0U, {}, one_glyph);
    const auto limited = ComposeRetailFrontEndFrame(
        MakeGuiTextBundle(FrontEndScreenKey::LoadAgent, {MakePcLabelRow()}),
        RetailFrontEndRasterLimits{.maximum_triangles = 3U},
        &diagnostics, {}, 0U, {}, one_glyph);
    Check(exact && !limited && limited.error() == RetailFrontEndFrameError::LimitExceeded &&
              diagnostics.glyph_quads_emitted == 0U,
        "PC glyphs obey the same exact triangle boundary and fail closed below it");
}

void CheckSharedBackdrops()
{
    // Only the leading, stand-alone cross-scope Container may be treated as a
    // backdrop. Its four triangles move together before the primary group.
    for (const bool interior : {false, true})
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto frame = ComposeRetailFrontEndFrame(MakeSharedBackdropBundle(
            SharedBackdropOptions{.interior_primary = interior}), {}, &diagnostics);
        Check(frame.has_value(), "shared backdrop with full/interior primary composes");
        if (frame)
        {
            const auto center_pixel = Pixel(*frame, 320U, 223U);
            Check(center_pixel[0U] > 180U && center_pixel[1U] < 80U,
                "primary remains visible over the leading shared backdrop");
            const auto edge = Pixel(*frame, 32U, 32U);
            Check(interior ? (edge[1U] > 150U && edge[0U] < 80U)
                           : (edge[0U] > 180U && edge[1U] < 80U),
                "backdrop fills exposed canvas while full primary stays in front");
        }
        Check(diagnostics.shared_backdrop_triangles == 4U &&
                  diagnostics.ie_triangles_emitted == 6U && diagnostics.total_triangles == 6U,
            "backdrop reordering neither duplicates nor drops IE triangles");
    }

    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto frame = ComposeRetailFrontEndFrame(MakeSharedBackdropBundle(
            SharedBackdropOptions{.button_after = true}), {}, &diagnostics);
        Check(frame.has_value(), "shared backdrop and later small button compose");
        if (frame)
        {
            const auto button = Pixel(*frame, 320U, 223U);
            const auto primary = Pixel(*frame, 400U, 223U);
            Check(button[2U] > 180U && button[0U] < 80U &&
                      primary[0U] > 180U && primary[1U] < 80U,
                "later small button stays above primary after backdrop reordering");
        }
        Check(diagnostics.shared_backdrop_triangles == 4U &&
                  diagnostics.ie_triangles_emitted == 8U,
            "only backdrop triangles count when a later button is present");
    }

    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto frame = ComposeRetailFrontEndFrame(MakeSharedBackdropBundle(
            SharedBackdropOptions{.late_full_overlay = true}), {}, &diagnostics);
        Check(frame.has_value(), "two full-canvas shared groups compose");
        if (frame)
        {
            const auto center_pixel = Pixel(*frame, 320U, 223U);
            const auto corner_pixel = Pixel(*frame, 32U, 32U);
            Check(center_pixel[2U] > 180U && corner_pixel[2U] > 180U &&
                      center_pixel[0U] < 80U && corner_pixel[0U] < 80U,
                "second full-canvas group retains its foreground painter order");
        }
        Check(diagnostics.shared_backdrop_triangles == 4U,
            "only the first leading full-canvas shared group is reordered");
    }

    // 253/255 is above .99; 252/255 is below it. These are synthetic
    // modulation-alpha boundary values for this preview policy.
    for (const std::uint8_t alpha : {std::uint8_t{253U}, std::uint8_t{252U}, std::uint8_t{64U}})
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto frame = ComposeRetailFrontEndFrame(MakeSharedBackdropBundle(
            SharedBackdropOptions{.alpha = alpha}), {}, &diagnostics);
        Check(frame.has_value(), "shared-container alpha boundary composes");
        const bool opaque_enough = alpha == 253U;
        Check(diagnostics.shared_backdrop_triangles == (opaque_enough ? 4U : 0U),
            "only strong modulation alpha qualifies as a shared backdrop");
        if (frame && alpha != 64U)
        {
            const auto center_pixel = Pixel(*frame, 320U, 223U);
            Check(opaque_enough ? center_pixel[0U] > 180U : center_pixel[1U] > 150U,
                "alpha threshold changes actual primary/backdrop paint order");
        }
    }

    for (const auto options : {
             SharedBackdropOptions{.button_candidate = true},
             SharedBackdropOptions{.nested_candidate = true},
             SharedBackdropOptions{.candidate_has_child = true},
             SharedBackdropOptions{.same_scope = true},
             SharedBackdropOptions{.partial = true},
             SharedBackdropOptions{.border_only = true},
             SharedBackdropOptions{.preceding_control = true}})
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto frame = ComposeRetailFrontEndFrame(
            MakeSharedBackdropBundle(options), {}, &diagnostics);
        Check(frame.has_value(), "ineligible shared-container fixture composes");
        Check(diagnostics.shared_backdrop_triangles == 0U,
            "partial/border coverage and ordinary claims retain authored order");
        if (frame)
        {
            const auto foreground = Pixel(*frame, 100U, 223U);
            Check(options.border_only ? foreground[0U] > 180U : foreground[1U] > 150U,
                "ineligible art retains visible foreground or uncovered interior");
        }
    }

    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto exact = ComposeRetailFrontEndFrame(MakeSharedBackdropBundle(),
            RetailFrontEndRasterLimits{.maximum_triangles = 6U}, &diagnostics);
        Check(exact.has_value() && diagnostics.shared_backdrop_triangles == 4U &&
                  diagnostics.total_triangles == 6U,
            "backdrop reordering succeeds at the exact triangle budget");
        const auto limited = ComposeRetailFrontEndFrame(MakeSharedBackdropBundle(),
            RetailFrontEndRasterLimits{.maximum_triangles = 5U}, &diagnostics);
        Check(!limited && limited.error() == RetailFrontEndFrameError::LimitExceeded &&
                  diagnostics.ie_triangles_emitted == 5U && diagnostics.total_triangles == 0U,
            "backdrop handling preserves fail-closed triangle-budget enforcement");
    }
}

void CheckFrames()
{
    const FrontendColorRgba8IR root_color{
        .red = 20U, .green = 40U, .blue = 60U, .alpha = 255U};
    const FrontendColorRgba8IR child_color{
        .red = 220U, .green = 60U, .blue = 55U, .alpha = 255U};

    // Invalid capability fails closed.
    Check(!ComposeRetailFrontEndFrame(
              MakeRootPlusChildBundle(root_color, child_color, false)) &&
              ComposeRetailFrontEndFrame(
                  MakeRootPlusChildBundle(root_color, child_color, false))
                      .error() == RetailFrontEndFrameError::InvalidRetailCapability,
        "invalid retail capability is rejected");

    const auto composed =
        ComposeRetailFrontEndFrame(MakeRootPlusChildBundle(root_color, child_color));
    Check(composed.has_value(), "root plus child composition succeeds");
    if (!composed)
        return;

    Check(composed->width == 640U && composed->height == 448U,
        "composed frame has canonical dimensions");
    Check(composed->pixels.size() ==
              static_cast<std::size_t>(640U) * 448U * 4U,
        "composed frame has canonical byte count");

    // Center pixel is covered by the child quad (screen ~ x[240,400] y[167,279]
    // after the axis bridge maps IE Y onto screen vertical).
    const auto center = Pixel(*composed, 320U, 224U);
    Check(center[0U] > 150U && center[1U] < 110U && center[2U] < 110U,
        "center pixel shows the child quad color (child drew over the root)");

    // Corner pixel is outside the child quad -> shows the root background.
    const auto corner = Pixel(*composed, 16U, 16U);
    Check(corner[0U] < 90U && corner[2U] > 30U,
        "corner pixel shows the root background color");

    // A degenerate (zero-area) triangle alongside valid geometry is skipped
    // fail-soft: composition still succeeds and the valid quads still render.
    const auto with_degenerate = ComposeRetailFrontEndFrame(
        MakeRootPlusChildBundle(root_color, child_color, true, true));
    Check(with_degenerate.has_value(),
        "a degenerate triangle is skipped rather than failing the screen");
    if (with_degenerate)
    {
        const auto degenerate_center = Pixel(*with_degenerate, 320U, 224U);
        Check(degenerate_center[0U] > 150U && degenerate_center[1U] < 110U &&
                  degenerate_center[2U] < 110U,
            "valid geometry still renders when a degenerate triangle is present");
    }

    // Whole-node plane choice recovers an XZ quad without changing an XY sibling.
    {
        auto sibling = MakeQuad("XY_SIBLING", 20.0F, 15.0F, child_color);
        sibling.transform_values = TranslationTransform(120.0F, 0.0F, 0.0F);
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto frame = ComposeRetailFrontEndFrame(
            MakePlaneRuleBundle({MakeAlternatePlaneQuad(child_color),
                                    std::move(sibling)}, root_color),
            {}, &diagnostics);
        Check(frame.has_value(), "alternate-plane quad and XY sibling compose");
        if (frame)
        {
            const std::array<std::uint8_t, 4U> foreground{220U, 60U, 55U, 255U};
            const std::array<std::uint8_t, 4U> background{20U, 40U, 60U, 255U};
            Check(Pixel(*frame, 320U, 180U) == foreground &&
                      Pixel(*frame, 280U, 180U) == foreground &&
                      Pixel(*frame, 360U, 180U) == background,
                "XZ quad uses 320+X with half-open horizontal coverage");
            Check(Pixel(*frame, 320U, 164U) == foreground &&
                      Pixel(*frame, 320U, 163U) == background &&
                      Pixel(*frame, 320U, 203U) == foreground &&
                      Pixel(*frame, 320U, 204U) == background,
                "XZ quad uses 224-Z without importing the bridge vertical offset");
            Check(Pixel(*frame, 440U, 223U) == foreground &&
                      Pixel(*frame, 440U, 180U) == background,
                "ordinary XY sibling keeps its canonical projection");
        }
        Check(diagnostics.ie_triangles_emitted == 6U &&
                  diagnostics.alternate_plane_triangles == 2U &&
                  diagnostics.triangles_skipped_degenerate == 0U,
            "only the two recovered node triangles count as alternate-plane emissions");
    }

    // Classification follows the accumulated transform, not local source axes.
    {
        FrontendVisualNodeIR parent{
            .identifier = "ROTATED_PARENT",
            // Exact +90-degree rotation about X and translation by -120 in X.
            .transform_values = {1, 0, 0, 0, 0, 1, 0, -1, 0, -120, 0, 0},
        };
        auto child = MakeQuad("ROTATED_XY", 30.0F, 40.0F, child_color);
        child.transform_values = TranslationTransform(20.0F, 0.0F, 0.0F);
        parent.children.push_back(std::move(child));
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto frame = ComposeRetailFrontEndFrame(
            MakePlaneRuleBundle({std::move(parent)}, root_color), {}, &diagnostics);
        Check(frame.has_value(), "XY child rotated into XZ through its parent composes");
        if (frame)
        {
            Check(Pixel(*frame, 220U, 200U)[0U] == 220U &&
                      Pixel(*frame, 220U, 250U)[0U] == 220U &&
                      Pixel(*frame, 320U, 200U)[0U] == 20U,
                "alternate projection retains parent rotation and child translation");
        }
        Check(diagnostics.alternate_plane_triangles == 2U &&
                  diagnostics.ie_triangles_emitted == 4U,
            "an empty parent does not count as alternate geometry");
    }

    // An edge-on subset cannot select a different plane for individual triangles
    // when another part of the same node has varying transformed Z.
    {
        auto canonical = MakeQuad("MIXED", 25.0F, 20.0F, child_color);
        canonical.transform_values = TranslationTransform(120.0F, 0.0F, 0.0F);
        const auto reference = ComposeRetailFrontEndFrame(
            MakePlaneRuleBundle({canonical}, root_color));
        auto mixed = canonical;
        const auto edge_on = MakeAlternatePlaneQuad(child_color);
        mixed.positions.insert(mixed.positions.end(),
            edge_on.positions.begin(), edge_on.positions.end());
        for (auto triangle : edge_on.triangles)
        {
            for (auto& index : triangle.position_indices)
                index = static_cast<std::uint16_t>(index + 4U);
            mixed.triangles.push_back(triangle);
        }
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto frame = ComposeRetailFrontEndFrame(
            MakePlaneRuleBundle({std::move(mixed)}, root_color), {}, &diagnostics);
        Check(frame && reference && frame->pixels == reference->pixels,
            "mixed-plane node preserves canonical triangles and does not salvage edge-on subset");
        Check(diagnostics.alternate_plane_triangles == 0U &&
                  diagnostics.ie_triangles_emitted == 4U &&
                  diagnostics.triangles_skipped_degenerate == 2U,
            "mixed-plane node skips exactly its two collapsed triangles");

        // Nonflat depth is deliberately ignored by the existing painter policy.
        canonical.positions[0U].z = -80.0F;
        canonical.positions[1U].z = 90.0F;
        canonical.positions[2U].z = 120.0F;
        const auto nonflat = ComposeRetailFrontEndFrame(
            MakePlaneRuleBundle({std::move(canonical)}, root_color), {}, &diagnostics);
        Check(nonflat && reference && nonflat->pixels == reference->pixels &&
                  diagnostics.alternate_plane_triangles == 0U,
            "nonflat node keeps existing XY projection and painter depth behavior");
    }

    // Alternate selection cannot make a true line rasterizable, or turn invalid
    // indices into emitted triangles. Diagnostics count only successful appends.
    {
        auto line = MakeAlternatePlaneQuad(child_color);
        for (auto& position : line.positions)
            position.x = position.z - 40.0F;
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto line_frame = ComposeRetailFrontEndFrame(
            MakePlaneRuleBundle({std::move(line)}, root_color), {}, &diagnostics);
        const auto reference = ComposeRetailFrontEndFrame(
            MakePlaneRuleBundle({}, root_color));
        Check(line_frame && reference && line_frame->pixels == reference->pixels &&
                  diagnostics.alternate_plane_triangles == 0U &&
                  diagnostics.triangles_skipped_degenerate == 2U,
            "a collinear XZ node remains skipped and emits no alternate triangles");

        auto malformed = MakeAlternatePlaneQuad(child_color);
        malformed.triangles[0U].position_indices[0U] = 99U;
        malformed.triangles[1U].uv_indices[0U] = 99U;
        const auto malformed_frame = ComposeRetailFrontEndFrame(
            MakePlaneRuleBundle({std::move(malformed)}, root_color), {}, &diagnostics);
        Check(malformed_frame && reference &&
                  malformed_frame->pixels == reference->pixels &&
                  diagnostics.alternate_plane_triangles == 0U &&
                  diagnostics.triangles_skipped_out_of_range == 2U,
            "alternate plane selection preserves position and UV index validation");
    }

    // Phase 2: the GUI text pass emits atlas-textured glyph quads for a Text
    // widget on top of the IE geometry.
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto text_composed =
            ComposeRetailFrontEndFrame(MakeTextBundle(true), {}, &diagnostics);
        Check(text_composed.has_value(), "text-bearing bundle composes");
        Check(diagnostics.text_widgets_seen == 1U,
            "the one Text widget is visited");
        Check(diagnostics.strings_resolved == 1U,
            "the widget string key resolves in the string table");
        Check(diagnostics.fonts_resolved == 1U,
            "the default font and its atlas resolve");
        Check(diagnostics.glyph_quads_emitted == 2U,
            "two glyph quads are laid out for the two-character label");
        Check(diagnostics.total_triangles > diagnostics.ie_triangles_emitted,
            "glyph triangles are appended after the IE geometry");
    }

    // Phase 2 fail-soft: a Text widget whose font is absent skips its glyphs but
    // never fails the screen.
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto text_composed =
            ComposeRetailFrontEndFrame(MakeTextBundle(false), {}, &diagnostics);
        Check(text_composed.has_value(),
            "a text widget with no resolvable font still composes the screen");
        Check(diagnostics.text_widgets_seen == 1U,
            "the Text widget is still visited without a font");
        Check(diagnostics.fonts_missing == 1U,
            "the missing font is counted");
        Check(diagnostics.glyph_quads_emitted == 0U,
            "no glyph quads are emitted without a font");
    }

    // One glyph contributes two triangles after the root's two. The exact
    // four-triangle boundary succeeds; one fewer fails before the glyph's
    // second append and never publishes the bounded prefix.
    {
        const auto exact = ComposeRetailFrontEndFrame(MakeTextBundle(true, "A"),
            RetailFrontEndRasterLimits{.maximum_triangles = 4U});
        Check(exact.has_value(),
            "a one-glyph frame succeeds at its exact triangle limit");

        RetailFrontEndFrameDiagnostics diagnostics;
        const auto below = ComposeRetailFrontEndFrame(
            MakeTextBundle(true, "A"),
            RetailFrontEndRasterLimits{.maximum_triangles = 3U},
            &diagnostics);
        Check(!below &&
                below.error() == RetailFrontEndFrameError::LimitExceeded,
            "a glyph append fails closed below its triangle boundary");
        Check(diagnostics.ie_triangles_emitted == 2U &&
                diagnostics.glyph_quads_emitted == 0U,
            "the incomplete glyph is not reported as emitted");
    }

    // Phase 3: naming the selected widget recolors its label, so the composed
    // frame differs from the unselected compose; an unmatched identifier does not.
    {
        const auto unselected =
            ComposeRetailFrontEndFrame(MakeTextBundle(true), {}, nullptr, {});
        const auto selected = ComposeRetailFrontEndFrame(
            MakeTextBundle(true), {}, nullptr, "LABEL");
        Check(unselected.has_value() && selected.has_value(),
            "selection-highlight composes with and without a selected widget");
        if (unselected && selected)
        {
            Check(unselected->pixels != selected->pixels,
                "highlighting the selected label changes the composed pixels");
        }
        const auto unmatched = ComposeRetailFrontEndFrame(
            MakeTextBundle(true), {}, nullptr, "NOT_A_WIDGET");
        Check(unmatched.has_value() && unselected.has_value() &&
                  unmatched->pixels == unselected->pixels,
            "an unmatched selection identifier leaves the frame unchanged");
    }

    // Phase 3b: a node carrying an OPACITY animation track composes differently at
    // different ticks (the child fades out), while a screen with no tracks is
    // tick-invariant. Diagnostics report the animated node.
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto tick0 = ComposeRetailFrontEndFrame(
            MakeAnimatedOpacityBundle(), {}, &diagnostics, {}, 0U);
        const auto tick20 = ComposeRetailFrontEndFrame(
            MakeAnimatedOpacityBundle(), {}, nullptr, {}, 20U);
        Check(tick0.has_value() && tick20.has_value(),
            "an animated screen composes at both ticks");
        Check(diagnostics.animated_nodes == 1U,
            "the compositor evaluates the one node carrying animation tracks");
        if (tick0 && tick20)
        {
            Check(tick0->pixels != tick20->pixels,
                "advancing the animation tick changes the composed pixels");
        }

        // Regression guard: a screen with no animation tracks renders identically at
        // any tick, so tick 0 (the default) reproduces the static frame exactly.
        const auto static_tick0 = ComposeRetailFrontEndFrame(
            MakeRootPlusChildBundle(
                FrontendColorRgba8IR{.red = 16U, .green = 16U, .blue = 16U,
                    .alpha = 255U},
                FrontendColorRgba8IR{.red = 240U, .green = 48U, .blue = 48U,
                    .alpha = 255U}),
            {}, nullptr, {}, 0U);
        const auto static_tick20 = ComposeRetailFrontEndFrame(
            MakeRootPlusChildBundle(
                FrontendColorRgba8IR{.red = 16U, .green = 16U, .blue = 16U,
                    .alpha = 255U},
                FrontendColorRgba8IR{.red = 240U, .green = 48U, .blue = 48U,
                    .alpha = 255U}),
            {}, nullptr, {}, 20U);
        Check(static_tick0.has_value() && static_tick20.has_value() &&
                  static_tick0->pixels == static_tick20->pixels,
            "a screen with no animation tracks is tick-invariant");
    }

    // A child widget's binding transform places the IE art it owns. Resolving
    // only the root binding would leave this child at the frame centre.
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto placed = ComposeRetailFrontEndFrame(
            MakePlacedChildBundle(root_color, child_color), {}, &diagnostics);
        Check(placed.has_value(), "a placed child widget composes");
        if (placed)
        {
            const auto at_placement = Pixel(*placed, 520U, 373U);
            Check(at_placement[0U] > 150U && at_placement[1U] < 110U &&
                      at_placement[2U] < 110U,
                "child art draws where its own binding places it");
            const auto at_centre = Pixel(*placed, 320U, 224U);
            Check(at_centre[0U] < 90U && at_centre[2U] > 30U,
                "child art does not remain at its IE-local origin");
        }
        Check(diagnostics.ie_triangles_emitted == 4U,
            "each claimed visual node is emitted exactly once");
    }

    // Hierarchical binding composition is parent * local. Applying the axis
    // bridge anywhere below the root would also flatten this child quad.
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto nested = ComposeRetailFrontEndFrame(
            MakeNestedTranslationBundle(root_color, child_color), {},
            &diagnostics);
        Check(nested.has_value(), "a nested widget translation composes");
        if (nested)
        {
            const auto at_sum = Pixel(*nested, 420U, 223U);
            Check(at_sum[0U] > 150U && at_sum[1U] < 110U &&
                      at_sum[2U] < 110U,
                "child art lands at parent plus child translation");
            const auto at_child_only = Pixel(*nested, 340U, 223U);
            Check(at_child_only[0U] < 90U && at_child_only[2U] > 30U,
                "the child-local translation is not treated as absolute");
            const auto at_parent_only = Pixel(*nested, 400U, 223U);
            Check(at_parent_only[0U] < 90U && at_parent_only[2U] > 30U,
                "the child binding is not dropped from the transform chain");
        }
        Check(diagnostics.ie_triangles_emitted == 4U,
            "the once-bridged nested claim chain emits both quads once");
    }

    // The project-owned painter order remains the authored IE sibling order when
    // claimed and unclaimed nodes are mixed.
    {
        const FrontendColorRgba8IR unclaimed_color{
            .red = 40U, .green = 200U, .blue = 70U, .alpha = 255U};
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto mixed = ComposeRetailFrontEndFrame(
            MakeMixedSiblingBundle(root_color, child_color, unclaimed_color),
            {}, &diagnostics);
        Check(mixed.has_value(), "mixed claimed and unclaimed siblings compose");
        if (mixed)
        {
            const auto overlap = Pixel(*mixed, 320U, 223U);
            Check(overlap[1U] > 150U && overlap[0U] < 110U,
                "the later authored sibling remains on top");
            const auto claimed_only = Pixel(*mixed, 260U, 223U);
            Check(claimed_only[0U] > 150U && claimed_only[1U] < 110U,
                "the claimed sibling still draws outside the overlap");
            const auto unclaimed_only = Pixel(*mixed, 380U, 223U);
            Check(unclaimed_only[1U] > 150U &&
                      unclaimed_only[0U] < 110U,
                "the unclaimed sibling draws at its inherited placement");
        }
        Check(diagnostics.ie_triangles_emitted == 6U,
            "all mixed-order quads are emitted exactly once");
    }

    // A widget can instance art from another scope at its own placement.
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto instanced = ComposeRetailFrontEndFrame(
            MakePlacedChildBundle(root_color, child_color,
                PlacedChildOptions{.second_scope = true}),
            {}, &diagnostics);
        Check(instanced.has_value(), "a cross-scope child instance composes");
        if (instanced)
        {
            const auto at_placement = Pixel(*instanced, 520U, 373U);
            Check(at_placement[0U] > 150U && at_placement[1U] < 110U &&
                      at_placement[2U] < 110U,
                "cross-scope art draws at the widget placement");
        }
        Check(diagnostics.ie_triangles_emitted == 4U,
            "the primary root and cross-scope instance emit once each");
    }

    // A descendant resource retains every non-identity visual ancestor between
    // the scope root and that resource, after its widget placement.
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto placed = ComposeRetailFrontEndFrame(
            MakeVisualAncestorTransformBundle(root_color, child_color), {},
            &diagnostics);
        Check(placed.has_value(),
            "a descendant resource with visual ancestors composes");
        if (placed)
        {
            const auto at_full_chain = Pixel(*placed, 490U, 223U);
            Check(at_full_chain[0U] > 150U &&
                      at_full_chain[1U] < 110U,
                "widget and full visual-ancestor transforms are preserved");
            const auto at_widget_only = Pixel(*placed, 420U, 223U);
            Check(at_widget_only[0U] < 90U &&
                      at_widget_only[2U] > 30U,
                "the descendant is not placed by its widget transform alone");
        }
        Check(diagnostics.ie_triangles_emitted == 4U,
            "the visual-ancestor instance and primary root emit once each");
    }

    // Several widgets may instance the same shared resource independently.
    {
        const FrontendColorRgba8IR panel_color{
            .red = 40U, .green = 200U, .blue = 70U, .alpha = 255U};
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto shared = ComposeRetailFrontEndFrame(
            MakeSharedResourceBundle(root_color, panel_color), {},
            &diagnostics);
        Check(shared.has_value(), "a shared instanced resource composes");
        if (shared)
        {
            const auto left = Pixel(*shared, 170U, 223U);
            const auto right = Pixel(*shared, 470U, 223U);
            Check(left[1U] > 150U && left[0U] < 110U,
                "the first widget draws its shared-resource instance");
            Check(right[1U] > 150U && right[0U] < 110U,
                "the second widget draws its shared-resource instance");
            const auto between = Pixel(*shared, 320U, 223U);
            Check(between[1U] < 110U && between[2U] > 30U,
                "shared-resource art does not leak between instances");
        }
        Check(diagnostics.ie_triangles_emitted == 6U,
            "one shared node claimed twice emits two instances");
    }

    // Shared instancing multiplies source geometry. The compositor must stop at
    // the caller's append budget rather than materialize all 32 * 16 triangles
    // and ask the rasterizer to reject the oversized intermediate afterwards.
    {
        const FrontendColorRgba8IR panel_color{
            .red = 40U, .green = 200U, .blue = 70U, .alpha = 255U};
        constexpr std::uint32_t triangle_limit = 257U;
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto limited = ComposeRetailFrontEndFrame(
            MakeHeavySharedClaimsBundle(
                root_color, panel_color, 32U, 16U),
            RetailFrontEndRasterLimits{
                .maximum_triangles = triangle_limit,
            },
            &diagnostics);
        Check(!limited &&
                limited.error() == RetailFrontEndFrameError::LimitExceeded,
            "many heavy shared claims fail at the compositor triangle budget");
        Check(diagnostics.ie_triangles_emitted == triangle_limit,
            "visual materialization never exceeds the caller triangle limit");
        Check(diagnostics.total_triangles == 0U,
            "an over-budget intermediate is never finalized for rasterization");
    }

    // Nested claims are consumed within their owning shared-parent instance.
    // In particular, the second child must draw after the second parent.
    {
        const FrontendColorRgba8IR parent_color{
            .red = 210U, .green = 50U, .blue = 40U, .alpha = 255U};
        const FrontendColorRgba8IR nested_child_color{
            .red = 40U, .green = 200U, .blue = 70U, .alpha = 255U};
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto shared = ComposeRetailFrontEndFrame(
            MakeSharedNestedInstanceBundle(
                root_color, parent_color, nested_child_color),
            {}, &diagnostics);
        Check(shared.has_value(), "nested shared-resource instances compose");
        if (shared)
        {
            const auto first_child = Pixel(*shared, 200U, 223U);
            const auto second_child = Pixel(*shared, 440U, 223U);
            Check(first_child[1U] > 150U && first_child[0U] < 110U,
                "the first child follows its own shared parent");
            Check(second_child[1U] > 150U && second_child[0U] < 110U,
                "the second child follows its own shared parent");
            const auto second_parent_only = Pixel(*shared, 480U, 223U);
            Check(second_parent_only[0U] > 150U &&
                      second_parent_only[1U] < 110U,
                "the second parent remains visible outside its child");
        }
        Check(diagnostics.ie_triangles_emitted == 10U,
            "root plus two parent-child instances each emit exactly once");
    }

    // Current IR visibility suppresses a widget's visual claim; it is not handed
    // back to the IE parent walk at the local origin.
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto culled = ComposeRetailFrontEndFrame(
            MakePlacedChildBundle(root_color, child_color,
                PlacedChildOptions{.visible_child = false}),
            {}, &diagnostics);
        Check(culled.has_value(), "a hidden child widget still composes");
        if (culled)
        {
            const auto at_placement = Pixel(*culled, 520U, 373U);
            const auto at_centre = Pixel(*culled, 320U, 224U);
            Check(at_placement[0U] < 90U && at_placement[2U] > 30U,
                "a hidden widget draws no art at its placement");
            Check(at_centre[0U] < 90U && at_centre[2U] > 30U,
                "hidden art does not reappear through IE containment");
        }
        Check(diagnostics.ie_triangles_emitted == 2U,
            "only the root quad remains when the child is hidden");
    }

    // A hidden ancestor propagates to every visible descendant.
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto culled = ComposeRetailFrontEndFrame(
            MakePlacedChildBundle(root_color, child_color,
                PlacedChildOptions{.hidden_ancestor = true}),
            {}, &diagnostics);
        Check(culled.has_value(),
            "a visible child under a hidden ancestor still composes");
        if (culled)
        {
            const auto at_placement = Pixel(*culled, 520U, 373U);
            const auto at_centre = Pixel(*culled, 320U, 224U);
            Check(at_placement[0U] < 90U && at_placement[2U] > 30U,
                "a hidden ancestor suppresses descendant placement");
            Check(at_centre[0U] < 90U && at_centre[2U] > 30U,
                "ancestor-hidden art does not leak through the IE walk");
        }
        Check(diagnostics.ie_triangles_emitted == 2U,
            "only the root quad remains under a hidden ancestor");
    }

    // A non-finite widget transform fails soft for that subtree. Its claim must
    // still be consumed so it cannot draw at an inherited IE position.
    {
        RetailFrontEndFrameDiagnostics diagnostics;
        const auto invalid = ComposeRetailFrontEndFrame(
            MakePlacedChildBundle(root_color, child_color,
                PlacedChildOptions{.non_finite_transform = true}),
            {}, &diagnostics);
        Check(invalid.has_value(),
            "a non-finite child transform drops only that subtree");
        if (invalid)
        {
            const auto at_centre = Pixel(*invalid, 320U, 224U);
            Check(at_centre[0U] < 90U && at_centre[2U] > 30U,
                "invalidly placed art does not leak through IE containment");
        }
        Check(diagnostics.ie_triangles_emitted == 2U,
            "only the root quad remains after an invalid child transform");
    }

    {
        using omega::frontend::presentation::RetailWidgetContainsRasterPoint;
        constexpr omega::asset::FrontendWidgetRectangleIR rect{
            .left = -300.0F, .top = 204.0F, .width = 5.0F, .height = 10.0F};
        Check(RetailWidgetContainsRasterPoint(rect, 20.0, 20.0) &&
                RetailWidgetContainsRasterPoint(rect, 24.999, 29.999) &&
                !RetailWidgetContainsRasterPoint(rect, 25.0, 22.0) &&
                !RetailWidgetContainsRasterPoint(rect, 22.0, 30.0) &&
                !RetailWidgetContainsRasterPoint(rect, 19.0, 22.0),
            "decoded rectangles use half-open canonical raster bounds");
        constexpr auto nan = std::numeric_limits<float>::quiet_NaN();
        constexpr auto inf = std::numeric_limits<float>::infinity();
        Check(!RetailWidgetContainsRasterPoint({nan, 204, 5, 10}, 22, 22) &&
                !RetailWidgetContainsRasterPoint({-300, inf, 5, 10}, 22, 22) &&
                !RetailWidgetContainsRasterPoint({-300, 204, inf, 10}, 22, 22) &&
                !RetailWidgetContainsRasterPoint({-300, 204, 5, 0}, 22, 22) &&
                !RetailWidgetContainsRasterPoint(rect, nan, 22) &&
                !RetailWidgetContainsRasterPoint({-321, 224, 8, 8}, -1, 0),
            "invalid rectangles and points outside the raster never take input");
    }

    // The ownership walk is explicitly depth-bounded and fails closed instead
    // of emitting a partially inspected widget tree.
    {
        const auto excessive =
            ComposeRetailFrontEndFrame(MakeExcessiveWidgetDepthBundle(root_color));
        Check(!excessive &&
                excessive.error() == RetailFrontEndFrameError::LimitExceeded,
            "an excessive widget depth fails closed at the traversal bound");
    }

    // Visual depth is preflighted before lookup or rendering, so no partial
    // prefix can become a published frame.
    {
        const auto excessive =
            ComposeRetailFrontEndFrame(MakeExcessiveVisualDepthBundle(root_color));
        Check(!excessive &&
                excessive.error() == RetailFrontEndFrameError::LimitExceeded,
            "an excessive visual depth fails closed before rendering");
    }
}
void CheckExtendedDiscUiCompositors()
{
    using omega::content::RetailArcadeHudBundle;
    using omega::frontend::presentation::ComposeRetailArcadeHudFrame;
    using omega::frontend::presentation::RetailArcadeHudFrameParams;
    using omega::frontend::presentation::RetailHudRadarBlip;

    RetailArcadeHudBundle hud{};
    hud.visuals.root.identifier = "iarcaden_root";

    omega::asset::FrontendVisualNodeIR weapon_panel{};
    weapon_panel.identifier = "weaponselectpanel";
    weapon_panel.transform_values = {
        1.0F, 0.0F, 0.0F,
        0.0F, 0.0F, 1.0F,
        0.0F, 1.0F, 0.0F,
        240.0F, 0.0F, -150.0F,
    };
    weapon_panel.positions = {
        {-20.0F, -20.0F, 0.0F},
        {20.0F, -20.0F, 0.0F},
        {20.0F, 20.0F, 0.0F},
        {-20.0F, 20.0F, 0.0F},
    };
    weapon_panel.uvs = {{0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}, {0.0F, 1.0F}};
    weapon_panel.colors = {{255U, 255U, 255U, 255U}};
    weapon_panel.triangles = {
        {{0U, 1U, 2U}, {0U, 1U, 2U}, {0U, 0U, 0U}},
        {{0U, 2U, 3U}, {0U, 2U, 3U}, {0U, 0U, 0U}},
    };

    omega::asset::FrontendVisualNodeIR swoosh{};
    swoosh.identifier = "pannel6";
    swoosh.transform_values = {
        1.0F, 0.0F, 0.0F,
        0.0F, 1.0F, 0.0F,
        0.0F, 0.0F, 1.0F,
        0.0F, 0.0F, 0.0F,
    };
    swoosh.positions = weapon_panel.positions;
    swoosh.uvs = weapon_panel.uvs;
    swoosh.colors = {{30U, 140U, 255U, 64U}};
    swoosh.triangles = weapon_panel.triangles;
    weapon_panel.children.push_back(std::move(swoosh));
    hud.visuals.root.children.push_back(std::move(weapon_panel));

    omega::content::LoadedWeaponMesh weapon{};
    weapon.stem = "M4_TEST";
    weapon.model.mesh.positions = {
        {-1.0F, -0.3F, -0.1F},
        {1.0F, -0.3F, -0.1F},
        {1.0F, 0.3F, 0.1F},
        {-1.0F, 0.3F, 0.1F},
    };
    weapon.model.mesh.triangle_indices = {0U, 1U, 2U, 0U, 2U, 3U};

    const std::array<RetailHudRadarBlip, 1U> blips{{
        {.right_meters = 8.0F, .forward_meters = 12.0F, .kind = 2U},
    }};
    const auto composed = ComposeRetailArcadeHudFrame(hud, RetailArcadeHudFrameParams{
        .health_percent = 80U,
        .armor_percent = 50U,
        .danger_level = 0.25F,
        .ammo_in_mag = 12U,
        .ammo_reserve = 120U,
        .player_yaw_radians = 0.5F,
        .flashlight_on = true,
        .aiming = false,
        .radar_blips = blips,
        .has_objective = true,
        .objective_bearing_radians = 0.3F,
        .active_weapon_mesh = &weapon,
    });
    Check(composed.has_value() && composed->width == 640U && composed->height == 448U &&
              composed->pixels.size() == 640U * 448U * 4U,
          "ComposeRetailArcadeHudFrame produces a valid 640x448 transparent-exterior frame");
    if (composed)
    {
        // Corner (0,0) remains transparent; Porter-Duff overlay on weaponselectpanel preserves opaque alpha=255.
        Check(composed->pixels[3U] == 0U,
              "HUD corner pixel stays transparent");
        const std::size_t panel_off =
            (static_cast<std::size_t>(364U) * 640U + 560U) * 4U;
        Check(composed->pixels[panel_off + 3U] == 255U,
              "Porter-Duff source-over preserves opaque underlying alpha under semi-transparent swoosh");
        const std::size_t wpn_off =
            (static_cast<std::size_t>(356U) * 640U + 568U) * 4U;
        Check(composed->pixels[wpn_off + 3U] >= 240U,
              "3D weapon software rasterizer draws solid silhouette into PCSX2 weapon slot");
    }

    // Wave 36: Arcade HUD dynamic flashlight (fl_on/fl_off), aiming reticle
    // (target_lock/straight_reticle), dangermeter crimson arc, allied co-op radar
    // blip draw-order priority + non-finite blip safety, and 3D weapon swap.
    {
        omega::asset::FrontendVisualNodeIR rg{};
        rg.identifier = "radargroup";
        rg.transform_values = {
            1.0F, 0.0F, 0.0F,
            0.0F, 0.0F, 1.0F,
            0.0F, 1.0F, 0.0F,
            -250.0F, 0.0F, -150.0F,
        };
        omega::asset::FrontendVisualNodeIR dm{};
        dm.identifier = "dangermeter";
        dm.transform_values = kIdentityAffineTransform12.column_vectors;
        // Mirror real IARCADEN.IE: base frame-0 vertices are collapsed (0% danger),
        // and the VERTEX track sweeps out the danger arc as danger_level rises.
        dm.positions = {{0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F},
                        {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F}};
        dm.uvs = {{0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}, {0.0F, 1.0F}};
        dm.colors = {{255U, 255U, 255U, 255U}};
        dm.triangles = {{{0U, 1U, 2U}, {0U, 1U, 2U}, {0U, 0U, 0U}},
                        {{0U, 2U, 3U}, {0U, 2U, 3U}, {0U, 0U, 0U}}};
        {
            omega::asset::FrontendVertexAnimationTrackIR dm_vt{};
            const std::array<Float3IR, 4U> end_pts{{
                {-10.0F, -10.0F, 0.0F}, {10.0F, -10.0F, 0.0F},
                {10.0F, 10.0F, 0.0F}, {-10.0F, 10.0F, 0.0F},
            }};
            for (const auto& ep : end_pts)
            {
                omega::asset::FrontendVertexAnimationSubtrackIR sub{};
                sub.keys.push_back({.timeline_tick = 0.0F, .position = {0.0F, 0.0F, 0.0F}});
                sub.keys.push_back({.timeline_tick = 22.0F, .position = ep});
                dm_vt.position_subtracks.push_back(std::move(sub));
            }
            dm.animation_tracks.push_back(std::move(dm_vt));
        }
        rg.children.push_back(std::move(dm));
        hud.visuals.root.children.push_back(std::move(rg));

        omega::asset::FrontendVisualNodeIR gi{};
        gi.identifier = "gadgeticon";
        gi.transform_values = {
            1.0F, 0.0F, 0.0F,
            0.0F, 0.0F, 1.0F,
            0.0F, 1.0F, 0.0F,
            180.0F, 0.0F, -150.0F,
        };
        auto make_quad_node = [](std::string id, const omega::asset::FrontendColorRgba8IR col,
                                 const bool xy_plane) {
            omega::asset::FrontendVisualNodeIR n{};
            n.identifier = std::move(id);
            n.transform_values = kIdentityAffineTransform12.column_vectors;
            if (xy_plane)
            {
                n.positions = {{-8.0F, -8.0F, 0.0F}, {8.0F, -8.0F, 0.0F},
                               {8.0F, 8.0F, 0.0F}, {-8.0F, 8.0F, 0.0F}};
            }
            else
            {
                n.positions = {{-8.0F, 0.0F, -8.0F}, {8.0F, 0.0F, -8.0F},
                               {8.0F, 0.0F, 8.0F}, {-8.0F, 0.0F, 8.0F}};
            }
            n.uvs = {{0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}, {0.0F, 1.0F}};
            n.colors = {col};
            n.triangles = {{{0U, 1U, 2U}, {0U, 1U, 2U}, {0U, 0U, 0U}},
                           {{0U, 2U, 3U}, {0U, 2U, 3U}, {0U, 0U, 0U}}};
            return n;
        };
        gi.children.push_back(make_quad_node("fl_on", {255U, 240U, 120U, 255U}, true));
        gi.children.push_back(make_quad_node("fl_off", {60U, 80U, 110U, 255U}, true));
        hud.visuals.root.children.push_back(std::move(gi));

        omega::asset::FrontendVisualNodeIR tl{};
        tl.identifier = "target_lock";
        tl.transform_values = kIdentityAffineTransform12.column_vectors;
        tl.children.push_back(make_quad_node("straight_reticle", {60U, 240U, 90U, 255U}, false));
        hud.visuals.root.children.push_back(std::move(tl));

        omega::content::LoadedWeaponMesh gadget{};
        gadget.stem = "GADGET_TEST";
        gadget.model.mesh.positions = {
            {-0.35F, -0.45F, -0.35F},
            {0.35F, -0.45F, -0.35F},
            {0.35F, 0.45F, 0.35F},
            {-0.35F, 0.45F, 0.35F},
        };
        gadget.model.mesh.triangle_indices = {0U, 1U, 2U, 0U, 2U, 3U};

        const std::array<RetailHudRadarBlip, 3U> overlap_blips{{
            {.right_meters = 10.0F, .forward_meters = 10.0F, .kind = 4U},
            {.right_meters = 10.0F, .forward_meters = 10.0F, .kind = 2U},
            {.right_meters = std::numeric_limits<float>::quiet_NaN(),
             .forward_meters = std::numeric_limits<float>::infinity(), .kind = 4U},
        }};
        const auto hud_calm = ComposeRetailArcadeHudFrame(hud, RetailArcadeHudFrameParams{
            .danger_level = 0.0F,
            .flashlight_on = false,
            .aiming = false,
            .radar_blips = overlap_blips,
            .active_weapon_mesh = &weapon,
        });
        const auto hud_alert = ComposeRetailArcadeHudFrame(hud, RetailArcadeHudFrameParams{
            .danger_level = 0.85F,
            .flashlight_on = true,
            .aiming = true,
            .radar_blips = overlap_blips,
            .active_weapon_mesh = &gadget,
            .has_target_lock_screen_pos = true,
            .target_lock_screen_x = 420.0F,
            .target_lock_screen_y = 190.0F,
        });
        Check(hud_calm.has_value() && hud_alert.has_value() &&
                  hud_calm->pixels != hud_alert->pixels,
              "ComposeRetailArcadeHudFrame updates pixels across danger/flashlight/aiming/weapon swap");
        if (hud_calm && hud_alert)
        {
            // Allied blip at (+10m, +10m) sits at (69.8 + 9.67, 378.5 - 9.67) ~= (79, 369)
            // and draws cyan on top of the overlapping enemy blip.
            const auto ally_px = Pixel(*hud_calm, 79U, 369U);
            const auto aim_calm = Pixel(*hud_calm, 320U, 224U);
            const auto aim_hot = Pixel(*hud_alert, 320U, 224U);
            const auto lock_calm = Pixel(*hud_calm, 420U, 190U);
            const auto lock_hot = Pixel(*hud_alert, 420U, 190U);
            const auto dm_calm = Pixel(*hud_calm, 70U, 364U);
            const auto dm_hot = Pixel(*hud_alert, 70U, 364U);
            Check(ally_px[2U] > 200U && ally_px[1U] > 180U && ally_px[3U] > 220U &&
                      aim_calm[3U] == 0U && aim_hot[1U] > 180U && aim_hot[3U] > 200U &&
                      lock_calm[3U] == 0U && lock_hot[1U] > 180U && lock_hot[3U] > 200U &&
                      dm_calm[3U] == 0U && dm_hot[0U] > 180U && dm_hot[3U] > 180U,
                  "allied co-op radar blip, VERTEX-animated crimson dangermeter, center aiming reticle, and off-center world-space target lock render cleanly");
        }
    }

    // Wave 36: Command Center dynamic mission-ring cursor halo/node & band-texture sync.
    {
        using omega::asset::IndexedImageEncoding;
        using omega::asset::IndexedImageIR;
        using omega::asset::RawGsRgba8;
        using omega::content::FrontEndTextureAlphaMode;
        using omega::frontend::presentation::ComposeRetailCommandCenterFrame;
        using omega::frontend::presentation::RetailCommandCenterFrameParams;

        const auto make_tex = [](const std::uint8_t r, const std::uint8_t g, const std::uint8_t b) {
            IndexedImageIR img{
                .width = 2U, .height = 2U,
                .source_encoding = IndexedImageEncoding::Indexed8,
                .indices = {0U, 0U, 0U, 0U},
                .palette = std::vector<RawGsRgba8>(256U,
                    RawGsRgba8{.red = r, .green = g, .blue = b, .alpha = 0x80U}),
            };
            return FrontEndScreenBundleTestAccess::MakeTextureBinding(
                std::move(img), IndexedImageEncoding::Indexed8,
                FrontEndTextureAlphaMode::UsesPaletteAlpha);
        };

        FrontEndVisualScope::TextureMap tex_map;
        tex_map.emplace("TORONTO1.TDX", make_tex(30U, 120U, 210U));
        tex_map.emplace("TOKYO.TDX", make_tex(210U, 60U, 90U));
        tex_map.emplace("IPCACENTER1_UNLOCKED.TDX", make_tex(40U, 90U, 140U));
        tex_map.emplace("BUTTON.TDX", make_tex(120U, 160U, 200U));
        tex_map.emplace("BUTTON_HIGHLIGHT.TDX", make_tex(160U, 230U, 255U));
        tex_map.emplace("IPCA_LOGO.TDX", make_tex(80U, 210U, 255U));
        tex_map.emplace("MULTI_ICON.TDX", make_tex(255U, 230U, 120U));

        FrontendVisualNodeIR cmd_root{
            .identifier = "CMDCENTR_root",
            .transform_values = kIdentityAffineTransform12.column_vectors,
        };
        FrontEndScreenBundle::VisualScopeMap scopes;
        scopes.emplace("CMDCENTR", FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{.root = std::move(cmd_root)},
            FrontEndVisualScope::ResourceSet{}, std::move(tex_map)));
        const auto cmd_bundle = FrontEndScreenBundleTestAccess::MakeBundle(
            FrontEndScreenKey::Title,
            omega::asset::FrontendWidgetDocumentIR{.root = MakeWidget("ROOT")},
            "CMDCENTR", std::move(scopes),
            RetailFrontEndPresentationCapabilityTestAccess::Make(true));

        const auto cc_m0 = ComposeRetailCommandCenterFrame(cmd_bundle, RetailCommandCenterFrameParams{
            .level_code = "TORONTO1",
            .selected_mission_index = 0U,
            .mission_count = 18U,
            .campaign_stats_line = "4/18 CLEAR  BEST 14:22",
            .agency_rank_label = "FIELD OFFICER",
        });
        const auto cc_m5 = ComposeRetailCommandCenterFrame(cmd_bundle, RetailCommandCenterFrameParams{
            .level_code = "TOKYO",
            .selected_mission_index = 5U,
            .mission_count = 18U,
            .campaign_stats_line = "4/18 CLEAR  BEST 14:22",
            .agency_rank_label = "FIELD OFFICER",
        });
        const auto cc_m17 = ComposeRetailCommandCenterFrame(cmd_bundle, RetailCommandCenterFrameParams{
            .level_code = "TORONTO1",
            .selected_mission_index = 17U,
            .mission_count = 18U,
        });
        const auto cc_m0_cleared = ComposeRetailCommandCenterFrame(cmd_bundle, RetailCommandCenterFrameParams{
            .level_code = "TORONTO1",
            .selected_mission_index = 0U,
            .mission_count = 18U,
            .campaign_stats_line = "4/18 CLEAR  BEST 14:22",
            .agency_rank_label = "FIELD OFFICER",
            .completed_mission_mask = (1U << 0U) | (1U << 2U) | (1U << 7U),
        });
        Check(cc_m0.has_value() && cc_m5.has_value() && cc_m17.has_value() &&
                  cc_m0_cleared.has_value() &&
                  cc_m0->pixels != cc_m5->pixels && cc_m0->pixels != cc_m17->pixels &&
                  cc_m0->pixels != cc_m0_cleared->pixels,
              "ComposeRetailCommandCenterFrame updates ring cursor node, band texture, and cleared-node mask across 18 levels");

        // Wave 56: Command Center agency_medals_line bit-exact empty baseline and gold left-column delta.
        FrontEndVisualScope::TextureMap font_cc_tex;
        font_cc_tex.emplace("TORONTO1.TDX", make_tex(30U, 120U, 210U));
        font_cc_tex.emplace("IPCACENTER1_UNLOCKED.TDX", make_tex(40U, 90U, 140U));
        font_cc_tex.emplace("BUTTON.TDX", make_tex(120U, 160U, 200U));
        font_cc_tex.emplace("BUTTON_HIGHLIGHT.TDX", make_tex(160U, 230U, 255U));
        font_cc_tex.emplace("IPCA_LOGO.TDX", make_tex(80U, 210U, 255U));
        font_cc_tex.emplace("MULTI_ICON.TDX", make_tex(255U, 230U, 120U));
        FrontendVisualNodeIR cmd_font_root{
            .identifier = "CMDCENTR_root",
            .transform_values = kIdentityAffineTransform12.column_vectors,
        };
        FrontEndScreenBundle::VisualScopeMap font_cc_scopes;
        font_cc_scopes.emplace("CMDCENTR", FrontEndScreenBundleTestAccess::MakeScope(
            omega::asset::FrontendVisualDocumentIR{.root = std::move(cmd_font_root)},
            FrontEndVisualScope::ResourceSet{}, std::move(font_cc_tex)));
        FrontEndScreenBundle::FontMap cc_fonts;
        FntV3IR cc_fnt = MakeFont();
        for (auto& g : cc_fnt.glyphs)
        {
            g.u_left = 0.10F;
            g.u_right = 0.13125F; // 8px glyph width on 256x256 atlas
            g.v_top = 0.10F;
            g.v_bottom = 0.1625F; // 16px glyph height matching DEFAULT.FNT row scale
        }
        cc_fonts.emplace("DEFAULT.FNT", std::move(cc_fnt));
        FrontEndScreenBundle::TextureMap cc_atlases;
        cc_atlases.emplace("SYNTHFNT.TDX", MakeFontAtlas());
        const auto cmd_font_bundle = FrontEndScreenBundleTestAccess::MakeBundleWithFonts(
            FrontEndScreenKey::Title,
            omega::asset::FrontendWidgetDocumentIR{.root = MakeWidget("ROOT")},
            "CMDCENTR", std::move(font_cc_scopes), std::move(cc_fonts), std::move(cc_atlases),
            RetailStringTableIR{},
            RetailFrontEndPresentationCapabilityTestAccess::Make(true));

        const auto cc_med_base = ComposeRetailCommandCenterFrame(cmd_font_bundle, RetailCommandCenterFrameParams{
            .level_code = "TORONTO1",
            .selected_mission_index = 0U,
            .mission_count = 18U,
            .campaign_stats_line = "04/18 CLEAR",
            .agency_rank_label = "R3 FIELD",
        });
        const auto cc_med_empty = ComposeRetailCommandCenterFrame(cmd_font_bundle, RetailCommandCenterFrameParams{
            .level_code = "TORONTO1",
            .selected_mission_index = 0U,
            .mission_count = 18U,
            .campaign_stats_line = "04/18 CLEAR",
            .agency_rank_label = "R3 FIELD",
            .agency_medals_line = "",
        });
        const auto cc_med_1 = ComposeRetailCommandCenterFrame(cmd_font_bundle, RetailCommandCenterFrameParams{
            .level_code = "TORONTO1",
            .selected_mission_index = 0U,
            .mission_count = 18U,
            .campaign_stats_line = "04/18 CLEAR",
            .agency_rank_label = "R3 FIELD",
            .agency_medals_line = "MEDALS: 1/6  [FIRST DEPLOY]",
        });
        const auto cc_med_set = ComposeRetailCommandCenterFrame(cmd_font_bundle, RetailCommandCenterFrameParams{
            .level_code = "TORONTO1",
            .selected_mission_index = 0U,
            .mission_count = 18U,
            .campaign_stats_line = "04/18 CLEAR",
            .agency_rank_label = "R3 FIELD",
            .agency_medals_line = "MEDALS: 4/6  [FIRST DEPLOY, FIELD VETERAN, SENIOR AGENT, SHARPSHOOTER]",
        });
        const auto cc_med_6 = ComposeRetailCommandCenterFrame(cmd_font_bundle, RetailCommandCenterFrameParams{
            .level_code = "TORONTO1",
            .selected_mission_index = 0U,
            .mission_count = 18U,
            .campaign_stats_line = "04/18 CLEAR",
            .agency_rank_label = "R3 FIELD",
            .agency_medals_line = "MEDALS: 6/6  [FIRST DEPLOY, FIELD VETERAN, SENIOR AGENT, CAMPAIGN CLEAR, SHARPSHOOTER, GHOST PROTOCOL]",
        });
        Check(cc_med_base.has_value() && cc_med_empty.has_value() && cc_med_1.has_value() &&
                  cc_med_set.has_value() && cc_med_6.has_value() &&
                  cc_med_base->pixels == cc_med_empty->pixels &&
                  cc_med_1->pixels != cc_med_base->pixels &&
                  cc_med_set->pixels != cc_med_base->pixels &&
                  cc_med_6->pixels != cc_med_base->pixels &&
                  cc_med_1->pixels != cc_med_set->pixels &&
                  cc_med_6->pixels != cc_med_set->pixels,
              "ComposeRetailCommandCenterFrame keeps empty agency_medals_line bit-exact and renders distinct 1-medal, partial, and 6/6 compact Hub summaries");
        if (cc_med_base && cc_med_set && cc_med_6)
        {
            const auto check_cc_strip = [&](const omega::frontend::presentation::OwnedRgba8Frame& med_frame) {
                std::size_t left_strip_diffs = 0U;
                std::size_t outside_strip_diffs = 0U;
                for (std::uint32_t y = 0U; y < 448U; ++y)
                {
                    for (std::uint32_t x = 0U; x < 640U; ++x)
                    {
                        if (Pixel(*cc_med_base, x, y) != Pixel(med_frame, x, y))
                        {
                            if (x >= 22U && x <= 204U && y >= 348U && y <= 398U)
                                ++left_strip_diffs;
                            else
                                ++outside_strip_diffs;
                        }
                    }
                }
                return left_strip_diffs > 200U && outside_strip_diffs == 0U;
            };
            const auto gold_row1 = Pixel(*cc_med_6, 26U, 356U);
            const auto gold_row2 = Pixel(*cc_med_6, 26U, 372U);
            Check(check_cc_strip(*cc_med_set) && check_cc_strip(*cc_med_6) &&
                      gold_row1[0U] > 110U && gold_row1[1U] > 95U &&
                      gold_row1[2U] < 75U && gold_row1[0U] > gold_row1[1U] &&
                      gold_row1[1U] > gold_row1[2U] && gold_row1[3U] == 255U &&
                      gold_row2[0U] > 110U && gold_row2[1U] > 95U && gold_row2[3U] == 255U,
                  "ComposeRetailCommandCenterFrame confines compact 4/6 and 6/6 gold medals strictly to open lower-left strip (x=22..204, y=348..398)");
        }
    }

    // Wave 36: Mission Summary 01 COMPLETED vs 02 FAILED tab switching.
    {
        using omega::frontend::presentation::ComposeRetailMissionSummaryFrame;
        using omega::frontend::presentation::RetailMissionSummaryFrameParams;

        auto make_summary_bundle = []() {
            FrontendVisualNodeIR root_v = MakeQuad("SUM_root", 320.0F, 224.0F,
                FrontendColorRgba8IR{10U, 24U, 42U, 255U});
            root_v.children.push_back(MakeQuad("TAB01", 60.0F, 14.0F,
                FrontendColorRgba8IR{40U, 190U, 255U, 255U}));
            root_v.children.push_back(MakeQuad("TAB02", 60.0F, 14.0F,
                FrontendColorRgba8IR{255U, 120U, 60U, 255U}));
            FrontEndScreenBundle::VisualScopeMap scopes;
            scopes.emplace("SUMMARY", FrontEndScreenBundleTestAccess::MakeScope(
                omega::asset::FrontendVisualDocumentIR{.root = std::move(root_v)},
                FrontEndVisualScope::ResourceSet{"SUM_root", "TAB01", "TAB02"}, {}));
            FrontendWidgetIR w_root = MakeWidget("ROOT");
            FrontendWidgetIR tab1 = MakeWidget("01");
            tab1.binding = FrontendWidgetBindingIR{
                .scope_reference = "SUMMARY", .resource_reference = "TAB01",
                .transform_values = TranslationTransform(-100.0F, 120.0F, 0.0F)};
            FrontendWidgetIR tab2 = MakeWidget("02");
            tab2.binding = FrontendWidgetBindingIR{
                .scope_reference = "SUMMARY", .resource_reference = "TAB02",
                .transform_values = TranslationTransform(100.0F, 120.0F, 0.0F)};
            FrontendWidgetIR list2 = MakeWidget("objective_list2");
            list2.binding.reset();
            list2.rectangle = {.left = -220.0F, .top = 60.0F, .width = 440.0F, .height = 120.0F};
            FrontendWidgetIR list3 = MakeWidget("objective_list3");
            list3.binding.reset();
            list3.rectangle = {.left = -220.0F, .top = 60.0F, .width = 440.0F, .height = 120.0F};
            w_root.children.push_back(std::move(tab1));
            w_root.children.push_back(std::move(tab2));
            w_root.children.push_back(std::move(list2));
            w_root.children.push_back(std::move(list3));
            FrontEndScreenBundle::FontMap fonts;
            fonts.emplace("DEFAULT.FNT", MakeFont());
            FrontEndScreenBundle::TextureMap atlases;
            atlases.emplace("SYNTHFNT.TDX", MakeFontAtlas());
            return FrontEndScreenBundleTestAccess::MakeBundleWithFonts(
                FrontEndScreenKey::Title,
                omega::asset::FrontendWidgetDocumentIR{.root = std::move(w_root)},
                "SUMMARY", std::move(scopes), std::move(fonts), std::move(atlases),
                RetailStringTableIR{},
                RetailFrontEndPresentationCapabilityTestAccess::Make(true));
        };
        const auto sum_bundle = make_summary_bundle();
        const std::array<std::string_view, 1U> comp_lines{"PRIMARY SECURED"};
        const std::array<std::string_view, 1U> fail_lines{"BONUS INTEL MISSED"};
        const auto f_comp = ComposeRetailMissionSummaryFrame(sum_bundle, sum_bundle,
            RetailMissionSummaryFrameParams{
                .show_failed_tab = false,
                .summary_lines = comp_lines,
                .failed_lines = fail_lines,
            });
        const auto f_fail = ComposeRetailMissionSummaryFrame(sum_bundle, sum_bundle,
            RetailMissionSummaryFrameParams{
                .show_failed_tab = true,
                .summary_lines = comp_lines,
                .failed_lines = fail_lines,
            });
        const auto f_fail_empty = ComposeRetailMissionSummaryFrame(sum_bundle, sum_bundle,
            RetailMissionSummaryFrameParams{
                .show_failed_tab = true,
                .summary_lines = comp_lines,
                .failed_lines = {},
            });
        Check(f_comp.has_value() && f_fail.has_value() && f_fail_empty.has_value() &&
                  f_comp->pixels != f_fail->pixels &&
                  f_fail_empty->pixels != f_fail->pixels &&
                  f_fail_empty->pixels != f_comp->pixels,
              "ComposeRetailMissionSummaryFrame toggles 01 COMPLETED vs 02 FAILED and renders empty-failed notice without falling back to summary_lines");

        // Wave 55: agency_medals_line empty bit-exact baseline vs non-empty distinct 640x448 render.
        const auto f_medals_empty = ComposeRetailMissionSummaryFrame(sum_bundle, sum_bundle,
            RetailMissionSummaryFrameParams{
                .show_failed_tab = false,
                .summary_lines = comp_lines,
                .failed_lines = fail_lines,
                .agency_medals_line = {},
            });
        const auto f_medals_set = ComposeRetailMissionSummaryFrame(sum_bundle, sum_bundle,
            RetailMissionSummaryFrameParams{
                .show_failed_tab = false,
                .summary_lines = comp_lines,
                .failed_lines = fail_lines,
                .agency_rank_label = "SENIOR AGENT",
                .campaign_progress_line = "CAMPAIGN 12/18",
                .agency_medals_line = "MEDALS: 3/6  [FIRST DEPLOY]",
            });
        const auto f_medals_base_with_rank = ComposeRetailMissionSummaryFrame(sum_bundle, sum_bundle,
            RetailMissionSummaryFrameParams{
                .show_failed_tab = false,
                .summary_lines = comp_lines,
                .failed_lines = fail_lines,
                .agency_rank_label = "SENIOR AGENT",
                .campaign_progress_line = "CAMPAIGN 12/18",
            });
        Check(f_medals_empty.has_value() && f_medals_set.has_value() &&
                  f_medals_base_with_rank.has_value() &&
                  f_medals_empty->pixels == f_comp->pixels &&
                  f_medals_set->width == 640U && f_medals_set->height == 448U &&
                  f_medals_set->pixels.size() == 640U * 448U * 4U &&
                  f_medals_set->pixels != f_comp->pixels &&
                  f_medals_set->pixels != f_medals_base_with_rank->pixels,
              "ComposeRetailMissionSummaryFrame preserves bit-exact baseline when agency_medals_line is empty and renders distinct 640x448 pixels when set");

        // Wave 57: Summary 2-row wrapped 6/6 agency_medals_line + widened "select" continue_prompt
        // with strict bit-exactness when continue_prompt / agency_medals_line are empty.
        {
            FrontendVisualNodeIR root_v57 = MakeQuad("SUM_root", 320.0F, 224.0F,
                FrontendColorRgba8IR{10U, 24U, 42U, 255U});
            FrontEndScreenBundle::VisualScopeMap scopes57;
            scopes57.emplace("SUMMARY", FrontEndScreenBundleTestAccess::MakeScope(
                omega::asset::FrontendVisualDocumentIR{.root = std::move(root_v57)},
                FrontEndVisualScope::ResourceSet{"SUM_root"}, {}));
            FrontendWidgetIR w_root57 = MakeWidget("ROOT");
            FrontendWidgetIR sel_w = MakeWidget("select");
            sel_w.kind = FrontendWidgetKind::Text;
            sel_w.binding.reset();
            sel_w.rectangle = {.left = -20.0F, .top = -188.0F, .width = 120.0F, .height = 20.0F};
            sel_w.text_alignment = omega::asset::FrontendTextAlignment::Left;
            sel_w.text_reference = "$SELECT_KEY";
            w_root57.children.push_back(std::move(sel_w));

            RetailStringTableIR strings57;
            strings57.entries.push_back(RetailStringEntryIR{
                .key = "select_key", .value = "ENTER: OK"});

            FrontEndScreenBundle::FontMap fonts57;
            FntV3IR fnt57 = MakeFont();
            fnt57.space_advance = 5;
            for (auto& g : fnt57.glyphs)
            {
                g.u_left = 0.10F;
                g.u_right = 0.13515625F; // 9px glyph width (+2px tracking = 11px advance -> 325px prompt)
                g.v_top = 0.10F;
                g.v_bottom = 0.1625F; // 16px glyph height
            }
            fonts57.emplace("DEFAULT.FNT", std::move(fnt57));
            FrontEndScreenBundle::TextureMap atlases57;
            atlases57.emplace("SYNTHFNT.TDX", MakeFontAtlas());
            const auto sum_w57 = FrontEndScreenBundleTestAccess::MakeBundleWithFonts(
                FrontEndScreenKey::Title,
                omega::asset::FrontendWidgetDocumentIR{.root = std::move(w_root57)},
                "SUMMARY", std::move(scopes57), std::move(fonts57), std::move(atlases57),
                std::move(strings57),
                RetailFrontEndPresentationCapabilityTestAccess::Make(true));

            const auto f57_base = ComposeRetailMissionSummaryFrame(sum_w57, sum_w57,
                RetailMissionSummaryFrameParams{
                    .agency_rank_label = "R8 DIRECTOR",
                    .campaign_progress_line = "18/18 CLEARED",
                });
            const auto f57_explicit_empty = ComposeRetailMissionSummaryFrame(sum_w57, sum_w57,
                RetailMissionSummaryFrameParams{
                    .continue_prompt = "",
                    .agency_rank_label = "R8 DIRECTOR",
                    .campaign_progress_line = "18/18 CLEARED",
                    .agency_medals_line = "",
                });
            const auto f57_wide_prompt = ComposeRetailMissionSummaryFrame(sum_w57, sum_w57,
                RetailMissionSummaryFrameParams{
                    .continue_prompt = "ENTER: CONTINUE   TAB: FAILED TAB",
                    .agency_rank_label = "R8 DIRECTOR",
                    .campaign_progress_line = "18/18 CLEARED",
                });
            const auto f57_med1 = ComposeRetailMissionSummaryFrame(sum_w57, sum_w57,
                RetailMissionSummaryFrameParams{
                    .agency_rank_label = "R8 DIRECTOR",
                    .campaign_progress_line = "18/18 CLEARED",
                    .agency_medals_line = "MEDALS: 1/6  [FIRST DEPLOY]",
                });
            const auto f57_med6 = ComposeRetailMissionSummaryFrame(sum_w57, sum_w57,
                RetailMissionSummaryFrameParams{
                    .agency_rank_label = "R8 DIRECTOR",
                    .campaign_progress_line = "18/18 CLEARED",
                    .agency_medals_line = "MEDALS: 6/6  [FIRST DEPLOY, FIELD VETERAN, SENIOR AGENT, CAMPAIGN CLEAR, SHARPSHOOTER, GHOST PROTOCOL]",
                });
            Check(f57_base.has_value() && f57_explicit_empty.has_value() &&
                      f57_wide_prompt.has_value() && f57_med1.has_value() && f57_med6.has_value() &&
                      f57_base->pixels == f57_explicit_empty->pixels,
                  "ComposeRetailMissionSummaryFrame keeps empty continue_prompt and empty agency_medals_line bit-exact");
            if (f57_base && f57_wide_prompt && f57_med1 && f57_med6)
            {
                // Widened "select" box (left=-20 -> screen x=300, width=332 -> screen x=632)
                // renders trailing "TAB" glyphs past the old x=590 (290px) boundary.
                std::size_t prompt_tail_diffs = 0U;
                for (std::uint32_t y = 410U; y < 436U; ++y)
                {
                    for (std::uint32_t x = 592U; x < 632U; ++x)
                    {
                        if (Pixel(*f57_base, x, y) != Pixel(*f57_wide_prompt, x, y))
                            ++prompt_tail_diffs;
                    }
                }
                // Wave 58: 6-medal string wraps across 3 lifted rows inside y=304..356
                // (gui top=-80, height=52), producing Row 2 (y=320..335) and Row 3 (y=336..356)
                // glyph pixels while staying strictly above y=358 (0 diffs at y>=357).
                std::size_t medals_row2_diffs = 0U;
                std::size_t medals_row3_diffs = 0U;
                std::size_t below_box_diffs = 0U;
                for (std::uint32_t y = 320U; y < 448U; ++y)
                {
                    for (std::uint32_t x = 0U; x < 640U; ++x)
                    {
                        if (Pixel(*f57_med1, x, y) != Pixel(*f57_med6, x, y))
                        {
                            if (x >= 108U && x < 532U && y < 336U)
                                ++medals_row2_diffs;
                            else if (x >= 108U && x < 532U && y <= 356U)
                                ++medals_row3_diffs;
                            else if (y >= 357U)
                                ++below_box_diffs;
                        }
                    }
                }
                Check(prompt_tail_diffs > 80U && medals_row2_diffs > 200U &&
                          medals_row3_diffs > 200U && below_box_diffs == 0U,
                      "ComposeRetailMissionSummaryFrame renders full widened continue_prompt past x=590 and wraps 6/6 medals inside y=304..356 strictly above y=358");
            }
        }
    }

    // Wave 53: ComposeRetailSubViewFrame (capabilities, limits, 640x448 compose,
    // static GUI text suppression, dynamic heading/subheading/body_lines/footer
    // with >12-line clamping, font fallback, and optional GAME base_shell_bundle layering).
    {
        using omega::frontend::presentation::ComposeRetailSubViewFrame;
        using omega::frontend::presentation::RetailSubViewFrameParams;

        auto make_sub_view_bundle = [](const bool valid_capability,
                                       const bool include_font,
                                       const bool include_static_text) {
            FrontendVisualNodeIR root_v = MakeQuad("ROOT_root", 180.0F, 120.0F,
                FrontendColorRgba8IR{18U, 30U, 54U, 255U});
            FrontEndScreenBundle::VisualScopeMap scopes;
            scopes.emplace("BRIEFING", FrontEndScreenBundleTestAccess::MakeScope(
                omega::asset::FrontendVisualDocumentIR{.root = std::move(root_v)},
                FrontEndVisualScope::ResourceSet{"ROOT_root"}, {}));

            FrontendWidgetIR w_root = MakeWidget("ROOT");
            RetailStringTableIR strings;
            if (include_static_text)
            {
                FrontendWidgetIR lbl = MakeWidget("static_lbl");
                lbl.kind = FrontendWidgetKind::Text;
                lbl.binding.reset();
                lbl.rectangle = {.left = -120.0F, .top = 20.0F, .width = 240.0F, .height = 40.0F};
                lbl.text_reference = "$STATIC_NOTE";
                w_root.children.push_back(std::move(lbl));
                strings.entries.push_back(RetailStringEntryIR{
                    .key = "static_note", .value = "STATIC BRIEFING"});
            }

            FrontEndScreenBundle::FontMap fonts;
            FrontEndScreenBundle::TextureMap atlases;
            if (include_font)
            {
                fonts.emplace("DEFAULT.FNT", MakeFont());
                atlases.emplace("SYNTHFNT.TDX", MakeFontAtlas());
            }

            return FrontEndScreenBundleTestAccess::MakeBundleWithFonts(
                FrontEndScreenKey::Title,
                omega::asset::FrontendWidgetDocumentIR{.root = std::move(w_root)},
                "BRIEFING", std::move(scopes), std::move(fonts), std::move(atlases),
                std::move(strings),
                RetailFrontEndPresentationCapabilityTestAccess::Make(valid_capability));
        };

        auto make_base_shell_bundle = [](const bool valid_capability) {
            FrontendVisualNodeIR game_root{
                .identifier = "GAME_root",
                .transform_values = kIdentityAffineTransform12.column_vectors,
            };
            FrontendVisualNodeIR bg1{
                .identifier = "background1",
                .transform_values = kIdentityAffineTransform12.column_vectors,
            };
            FrontendVisualNodeIR bg_left = MakeQuad("backgroundleft", 160.0F, 224.0F,
                FrontendColorRgba8IR{16U, 96U, 132U, 255U});
            bg_left.transform_values = TranslationTransform(-160.0F, 0.0F, 0.0F);
            FrontendVisualNodeIR topbar = MakeQuad("topbar", 320.0F, 14.0F,
                FrontendColorRgba8IR{42U, 152U, 198U, 255U});
            topbar.transform_values = TranslationTransform(0.0F, 210.0F, 0.0F);
            bg1.children.push_back(std::move(bg_left));
            bg1.children.push_back(std::move(topbar));
            game_root.children.push_back(std::move(bg1));

            FrontEndScreenBundle::VisualScopeMap scopes;
            scopes.emplace("GAME", FrontEndScreenBundleTestAccess::MakeScope(
                omega::asset::FrontendVisualDocumentIR{.root = std::move(game_root)},
                FrontEndVisualScope::ResourceSet{"GAME_root", "background1", "backgroundleft", "topbar"},
                {}));

            FrontEndScreenBundle::FontMap fonts;
            fonts.emplace("DEFAULT.FNT", MakeFont());
            FrontEndScreenBundle::TextureMap atlases;
            atlases.emplace("SYNTHFNT.TDX", MakeFontAtlas());

            return FrontEndScreenBundleTestAccess::MakeBundleWithFonts(
                FrontEndScreenKey::Title,
                omega::asset::FrontendWidgetDocumentIR{.root = MakeWidget("GAME")},
                "GAME", std::move(scopes), std::move(fonts), std::move(atlases),
                RetailStringTableIR{},
                RetailFrontEndPresentationCapabilityTestAccess::Make(valid_capability));
        };

        const auto valid_sub = make_sub_view_bundle(true, true, true);
        const auto invalid_sub = make_sub_view_bundle(false, true, true);
        const auto no_font_sub = make_sub_view_bundle(true, false, false);
        const auto valid_shell = make_base_shell_bundle(true);
        const auto invalid_shell = make_base_shell_bundle(false);

        const auto bad_sub_cap = ComposeRetailSubViewFrame(invalid_sub);
        const auto bad_shell_cap = ComposeRetailSubViewFrame(valid_sub, &invalid_shell);
        Check(!bad_sub_cap.has_value() &&
                  bad_sub_cap.error() == RetailFrontEndFrameError::InvalidRetailCapability &&
                  !bad_shell_cap.has_value() &&
                  bad_shell_cap.error() == RetailFrontEndFrameError::InvalidRetailCapability,
              "ComposeRetailSubViewFrame rejects invalid sub_view_bundle and base_shell_bundle capabilities");

        const auto zero_limit = ComposeRetailSubViewFrame(valid_sub, nullptr, {},
            RetailFrontEndRasterLimits{.maximum_triangles = 0U});
        const auto huge_limit = ComposeRetailSubViewFrame(valid_sub, nullptr, {},
            RetailFrontEndRasterLimits{
                .maximum_triangles =
                    omega::frontend::presentation::kRetailFrontEndRasterMaximumTriangles + 1U});
        const auto tight_limit = ComposeRetailSubViewFrame(valid_sub, nullptr, {},
            RetailFrontEndRasterLimits{.maximum_triangles = 1U});
        Check(!zero_limit.has_value() &&
                  zero_limit.error() == RetailFrontEndFrameError::LimitExceeded &&
                  !huge_limit.has_value() &&
                  huge_limit.error() == RetailFrontEndFrameError::LimitExceeded &&
                  !tight_limit.has_value() &&
                  tight_limit.error() == RetailFrontEndFrameError::LimitExceeded,
              "ComposeRetailSubViewFrame enforces triangle limits fail-closed");

        const auto f_with_static = ComposeRetailSubViewFrame(valid_sub, nullptr,
            RetailSubViewFrameParams{.suppress_static_gui_text = false});
        const auto f_suppressed = ComposeRetailSubViewFrame(valid_sub, nullptr,
            RetailSubViewFrameParams{.suppress_static_gui_text = true});
        Check(f_with_static.has_value() && f_suppressed.has_value() &&
                  f_with_static->width == 640U && f_with_static->height == 448U &&
                  f_with_static->pixels.size() == 640U * 448U * 4U &&
                  f_suppressed->width == 640U && f_suppressed->height == 448U &&
                  f_with_static->pixels != f_suppressed->pixels,
              "ComposeRetailSubViewFrame renders 640x448 and suppresses static GUI text when requested");

        const std::array<std::string_view, 14U> body_14{{
            "> LINE 01", "LINE 02", "LINE 03", "LINE 04",
            "LINE 05", "LINE 06", "LINE 07", "LINE 08",
            "LINE 09", "LINE 10", "LINE 11", "LINE 12 TWELFTH!",
            "LINE 13 CLAMPED!", "LINE 14 CLAMPED!",
        }};
        const auto f_dyn_11 = ComposeRetailSubViewFrame(valid_sub, nullptr,
            RetailSubViewFrameParams{
                .heading = "BRIEFING HEADER",
                .subheading = "SECTOR ALPHA",
                .body_lines = std::span<const std::string_view>(body_14.data(), 11U),
                .footer_prompt = "ESC RETURN",
                .suppress_static_gui_text = true,
            });
        const auto f_dyn_12 = ComposeRetailSubViewFrame(valid_sub, nullptr,
            RetailSubViewFrameParams{
                .heading = "BRIEFING HEADER",
                .subheading = "SECTOR ALPHA",
                .body_lines = std::span<const std::string_view>(body_14.data(), 12U),
                .footer_prompt = "ESC RETURN",
                .suppress_static_gui_text = true,
            });
        const auto f_dyn_14 = ComposeRetailSubViewFrame(valid_sub, nullptr,
            RetailSubViewFrameParams{
                .heading = "BRIEFING HEADER",
                .subheading = "SECTOR ALPHA",
                .body_lines = body_14,
                .footer_prompt = "ESC RETURN",
                .suppress_static_gui_text = true,
            });
        Check(f_dyn_11.has_value() && f_dyn_12.has_value() && f_dyn_14.has_value() &&
                  f_dyn_12->pixels != f_suppressed->pixels &&
                  f_dyn_12->pixels != f_dyn_11->pixels &&
                  f_dyn_14->pixels == f_dyn_12->pixels,
              "ComposeRetailSubViewFrame renders dynamic heading/body/footer and clamps body_lines at 12 rows");

        const auto f_layered = ComposeRetailSubViewFrame(no_font_sub, &valid_shell,
            RetailSubViewFrameParams{
                .heading = "FALLBACK FONT HEADING",
                .suppress_static_gui_text = true,
            });
        const auto f_layered_bare = ComposeRetailSubViewFrame(no_font_sub, &valid_shell,
            RetailSubViewFrameParams{.suppress_static_gui_text = true});
        const auto f_standalone_bare = ComposeRetailSubViewFrame(no_font_sub, nullptr,
            RetailSubViewFrameParams{.suppress_static_gui_text = true});
        Check(f_layered.has_value() && f_layered_bare.has_value() &&
                  f_standalone_bare.has_value() &&
                  f_layered_bare->pixels != f_standalone_bare->pixels &&
                  f_layered->pixels != f_layered_bare->pixels,
              "ComposeRetailSubViewFrame layers optional GAME base_shell_bundle behind sub-view and falls back to shell font");
        if (f_layered_bare && f_standalone_bare)
        {
            const auto outer_layered = Pixel(*f_layered_bare, 20U, 200U);
            const auto outer_standalone = Pixel(*f_standalone_bare, 20U, 200U);
            const auto center_layered = Pixel(*f_layered_bare, 320U, 224U);
            Check(outer_layered[1U] > outer_standalone[1U] + 50U &&
                      center_layered[0U] == 18U && center_layered[1U] == 30U &&
                      center_layered[2U] == 54U && center_layered[3U] == 255U,
                  "ComposeRetailSubViewFrame keeps GAME backdrop visible at margins behind sub-view center chrome");
        }
    }
}
} // namespace

int main(int argc, char** argv)
{
    const std::string_view group = argc == 2 ? argv[1] : "";
    if (argc > 2 || (argc == 2 && group != "--frames" &&
                        group != "--backdrops" && group != "--pc-labels"))
    {
        std::cerr << "Expected --frames, --backdrops, --pc-labels or no argument\n";
        return 2;
    }
    if (group.empty() || group == "--frames")
    {
        CheckFrames();
        CheckExtendedDiscUiCompositors();
    }
    if (group.empty() || group == "--backdrops")
        CheckSharedBackdrops();
    if (group.empty() || group == "--pc-labels")
    {
        CheckPcProfileLabels();
        CheckCreationKeyboardLegend();
        CheckCreationControllerMarkers();
    }

    if (failures != 0)
    {
        std::cerr << failures << " retail front-end frame test(s) failed\n";
        return 1;
    }
    std::cout << "retail front-end frame tests passed\n";
    return 0;
}
