// compose animation's EnterExitTransitionConfigTest (androidHostTest), ported. Kotlin compares
// specs passed through by identity and builds equal tweens by value: identity here too, and a
// tween is compared by its duration and samples. Lambdas are compared by what they return.
#include "Check.h"

#include "kiln/animation/Spec.h"
#include "kiln/foundation/AnimatedVisibility.h"
#include "kiln/foundation/SharedTransition.h"

using namespace kiln;
using namespace kiln::foundation;
using ui::Color;

namespace {
    // tween(duration, delay) == spec, by behaviour.
    bool IsTween(const anim::SpecPtr& spec, int durationMillis, int delayMillis = 0) {
        if (!spec) return false;
        const auto want = anim::Tween(durationMillis, delayMillis);
        const anim::Vec from{ 0, 0, 0, 0 }, to{ 1, 0, 0, 0 }, v0{};
        if (spec->DurationNanos(from, to, v0, 1) != want->DurationNanos(from, to, v0, 1)) return false;
        for (std::int64_t ms = 0; ms <= durationMillis + delayMillis; ms += 10)
            if (std::abs(spec->ValueAt(ms * 1'000'000, from, to, v0, 1)[0] - want->ValueAt(ms * 1'000'000, from, to, v0, 1)[0]) > 1e-6f) return false;
        return true;
    }
}

TEST(EnterExitConfigFadeIn) {
    const auto spec = anim::Tween(300);
    const auto config = FadeIn(spec, 0.5f).config;
    CHECK(config.fade.has_value());
    CHECK_EQ(config.fade->alpha, 0.5f);
    CHECK(config.fade->spec == spec);
    CHECK(!config.slide && !config.changeSize && !config.scale && !config.veil);
}

TEST(EnterExitConfigFadeOut) {
    const auto spec = anim::Spring();
    const auto config = FadeOut(spec, 0.2f).config;
    CHECK(config.fade.has_value());
    CHECK_EQ(config.fade->alpha, 0.2f);
    CHECK(config.fade->spec == spec);
}

TEST(EnterExitConfigSlideIn) {
    const auto spec = anim::Tween();
    const auto config = SlideIn([](IntSize s) { return IntOffset{ s.width / 2, 0 }; }, spec).config;
    CHECK(config.slide.has_value());
    CHECK(config.slide->spec == spec);
    CHECK(config.slide->offset(IntSize{ 100, 40 }) == (IntOffset{ 50, 0 }));
}

TEST(EnterExitConfigSlideOut) {
    const auto spec = anim::Spring();
    const auto config = SlideOut([](IntSize s) { return IntOffset{ 0, s.height / 2 }; }, spec).config;
    CHECK(config.slide.has_value());
    CHECK(config.slide->spec == spec);
    CHECK(config.slide->offset(IntSize{ 100, 40 }) == (IntOffset{ 0, 20 }));
}

TEST(EnterExitConfigChangeSize) {
    const auto spec = anim::Spring();
    const auto config = ExpandIn(spec, Alignment::BottomEnd(), false, [](IntSize s) { return IntSize{ s.width / 4, s.height / 4 }; }).config;
    CHECK(config.changeSize.has_value());
    CHECK(config.changeSize->alignment == Alignment::BottomEnd());
    CHECK(config.changeSize->size(IntSize{ 100, 40 }) == (IntSize{ 25, 10 }));
    CHECK(config.changeSize->spec == spec);
    CHECK(!config.changeSize->clip);
}

TEST(EnterExitConfigShrink) {
    const auto spec = anim::Tween();
    const auto config = ShrinkOut(spec, Alignment::Center(), true, [](IntSize) { return IntSize{ 0, 0 }; }).config;
    CHECK(config.changeSize.has_value());
    CHECK(config.changeSize->alignment == Alignment::Center());
    CHECK(config.changeSize->size(IntSize{ 100, 40 }) == (IntSize{ 0, 0 }));
    CHECK(config.changeSize->spec == spec);
    CHECK(config.changeSize->clip);
}

TEST(EnterExitConfigScale) {
    const auto spec = anim::Tween();
    const auto config = ScaleIn(spec, 0.8f, 0.1f, 0.2f).config;
    CHECK(config.scale.has_value());
    CHECK_EQ(config.scale->scale, 0.8f);
    CHECK_EQ(config.scale->originX, 0.1f);
    CHECK_EQ(config.scale->originY, 0.2f);
    CHECK(config.scale->spec == spec);
}

TEST(EnterExitConfigScaleOut) {
    const auto spec = anim::Spring();
    const auto config = ScaleOut(spec, 0.5f).config;   // TransformOrigin.Center
    CHECK(config.scale.has_value());
    CHECK_EQ(config.scale->scale, 0.5f);
    CHECK_EQ(config.scale->originX, 0.5f);
    CHECK_EQ(config.scale->originY, 0.5f);
    CHECK(config.scale->spec == spec);
}

TEST(EnterExitConfigVeil) {
    const auto spec = anim::Tween();
    const auto config = UnveilIn(spec, Color::Red(), false).config;
    CHECK(config.veil.has_value());
    CHECK(config.veil->initialColor == Color::Red());
    CHECK(config.veil->targetColor == Color::Red().WithAlpha(0));
    CHECK(config.veil->spec == spec);
    CHECK(!config.veil->matchParentSize);
}

TEST(EnterExitConfigVeilOut) {
    const auto spec = anim::Spring();
    const auto config = VeilOut(spec, Color::Blue(), true).config;
    CHECK(config.veil.has_value());
    CHECK(config.veil->initialColor == Color::Blue().WithAlpha(0));
    CHECK(config.veil->targetColor == Color::Blue());
    CHECK(config.veil->spec == spec);
    CHECK(config.veil->matchParentSize);
}

TEST(EnterExitConfigCombined) {
    const auto fadeSpec = anim::Tween(100);
    const auto scaleSpec = anim::Spring();
    const auto config = (FadeIn(fadeSpec) + ScaleIn(scaleSpec)).config;
    CHECK(config.fade.has_value() && config.scale.has_value());
    CHECK(config.fade->spec == fadeSpec);
    CHECK(config.scale->spec == scaleSpec);
    CHECK(!config.slide);
}

TEST(EnterExitConfigSizeTransformDefault) {
    const SizeTransform sizeTransform;
    const auto spec1 = sizeTransform.CreateAnimationSpec(IntSize{ 0, 0 }, IntSize{ 100, 100 });
    const auto spec2 = sizeTransform.CreateAnimationSpec(IntSize{ 10, 10 }, IntSize{ 50, 50 });
    CHECK(spec1 == spec2);
    CHECK(spec1 == AnimatedContentDefaults::SizeAnimationSpec());
}

TEST(EnterExitConfigContentTransformDefaultSizeTransform) {
    // Both use the default SizeTransform (its spec is AnimatedContentDefaults' one).
    const ContentTransform transform1{ FadeIn(), FadeOut() }, transform2{ FadeIn(), FadeOut() };
    CHECK(transform1.sizeTransform && transform2.sizeTransform);
    CHECK(transform1.sizeTransform->clip == transform2.sizeTransform->clip);
    CHECK(transform1.sizeTransform->CreateAnimationSpec({}, IntSize{ 1, 1 }) == transform2.sizeTransform->CreateAnimationSpec({}, IntSize{ 1, 1 }));
}

TEST(EnterExitConfigAnimatedContentDefaults) {
    const ContentTransform contentTransform = AnimatedContentDefaults::ContentTransform();
    const auto& enter = contentTransform.enter.config;
    CHECK(enter.fade.has_value());
    CHECK_EQ(enter.fade->alpha, 0.0f);
    CHECK(IsTween(enter.fade->spec, 220, 90));
    CHECK(enter.scale.has_value());
    CHECK_EQ(enter.scale->scale, 0.92f);
    CHECK(IsTween(enter.scale->spec, 220, 90));
    const auto& exit = contentTransform.exit.config;
    CHECK(exit.fade.has_value());
    CHECK_EQ(exit.fade->alpha, 0.0f);
    CHECK(IsTween(exit.fade->spec, 90));
    const SizeTransform sizeTransform = AnimatedContentDefaults::SizeTransform();
    CHECK(contentTransform.sizeTransform.has_value());
    const auto sizeSpec = AnimatedContentDefaults::SizeAnimationSpec();
    CHECK(sizeSpec != nullptr);
    CHECK(sizeSpec == sizeTransform.CreateAnimationSpec({}, IntSize{ 100, 100 }));
    CHECK(sizeSpec == contentTransform.sizeTransform->CreateAnimationSpec({}, IntSize{ 100, 100 }));
    // ContentTransform's default SizeTransform is AnimatedContentDefaults'.
    const ContentTransform custom{ contentTransform.enter, contentTransform.exit };
    CHECK(custom.sizeTransform && custom.sizeTransform->CreateAnimationSpec({}, IntSize{ 3, 4 }) == sizeSpec);
}

TEST(EnterExitConfigSharedTransitionDefaults) {
    const auto enter = SharedTransitionDefaults::EnterTransition().config;
    CHECK(enter.fade.has_value());
    CHECK_EQ(enter.fade->alpha, 0.0f);
    const auto exit = SharedTransitionDefaults::ExitTransition().config;
    CHECK(exit.fade.has_value());
    CHECK_EQ(exit.fade->alpha, 0.0f);
    (void)SharedTransitionDefaults::ResizeMode();
}
