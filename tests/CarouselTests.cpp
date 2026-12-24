#include "Check.h"

// Carousel: the keyline model (ports of Compose's androidHostTest carousel tests).

#include "kiln/material3/Carousel.h"
#include "kiln/material3/internal/CarouselKeylines.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/Draw.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Shapes.h"
#include "kiln/foundation/text/BasicText.h"
#include "kiln/ui/DrawInspection.h"

#include <cmath>
#include <map>

using namespace kiln;
using namespace kiln::material3;
using namespace kiln::material3::internal::carousel;

TEST(CarouselSaverRestoresItemFractionAndCountWithoutAComposition) {
    auto saver = CarouselState::Saver();
    for (float fraction : { -0.5f, 0.25f, 0.5f }) {
        auto state = std::make_shared<CarouselState>(3, fraction, [] { return 17; });
        auto saved = saver.save(state);
        CHECK(saved == rt::SavedValue(rt::SavedValue::List{ 3, fraction, 17 }));
        state.reset();
        auto restored = saver.restore(saved);
        CHECK(restored && *restored);
        if (!restored || !*restored) continue;
        CHECK_EQ((*restored)->CurrentItem(), 3);
        CHECK_EQ((*restored)->PagerState().CurrentPageOffsetFraction(), fraction);
        CHECK_EQ((*restored)->PagerState().PageCount(), 17);
    }
    CHECK(!saver.restore(rt::SavedValue::List{ 2, 0.25f }));
    CHECK(!saver.restore(rt::SavedValue::List{ 2, 0.51f, 17 }));
    CHECK(!saver.restore(rt::SavedValue::List{ 2, NAN, 17 }));
    CHECK(!saver.restore(rt::SavedValue::List{ 2, 0.0f, "invalid" }));
    CHECK(!saver.restore(rt::SavedValue::List{ 2, 0.0f, INT64_MAX }));
}

TEST(RememberedCarouselUpdatesItsItemCountProviderWithoutReplacingState) {
    ui::Owner owner;
    rt::Dispatcher dispatcher;
    rt::Composition composition(owner.Root(), dispatcher);
    std::shared_ptr<CarouselState> current;
    rt::State<int> itemCount{ 4 };
    composition.SetContent([&] {
        const int count = itemCount.Get();
        current = RememberCarouselState(0, [count] { return count; });
    });
    composition.Recompose();
    auto first = current;
    CHECK(current && current->PagerState().PageCount() == 4);
    itemCount.Set(15);
    rt::Observation::ApplyChanges();
    composition.Recompose();
    CHECK(current == first);
    CHECK(current && current->PagerState().PageCount() == 15);
}

TEST(PagerRejectsInvalidOffsetsForInitialAndProgrammaticScrolling) {
    using foundation::PagerState;
    rt::Dispatcher dispatcher;
    PagerState state(0, 0, [] { return 10; });
    for (float fraction : { -0.51f, 0.51f, NAN, INFINITY }) {
        CHECK_THROWS(PagerState(0, fraction, [] { return 10; }));
        CHECK_THROWS(state.ScrollToPage(1, fraction));
        CHECK_THROWS(rt::Launch(dispatcher, state.AnimateScrollToPage(1, fraction)));
        CHECK(!state.IsScrollInProgress());
    }
    state.ScrollToPage(1, -0.5f);
    state.ScrollToPage(1, 0.5f);
}

namespace {
    bool Feq(float a, float b, float eps = 0.001f) { return std::abs(a - b) <= eps; }

    std::vector<float> Offsets(const KeylineList& l) {
        std::vector<float> v;
        for (const auto& k : l.Items()) v.push_back(k.offset);
        return v;
    }
    std::vector<float> Unadjusted(const KeylineList& l) {
        std::vector<float> v;
        for (const auto& k : l.Items()) v.push_back(k.unadjustedOffset);
        return v;
    }
    bool AllNear(const std::vector<float>& a, const std::vector<float>& b, float eps = 0.01f) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i) if (!Feq(a[i], b[i], eps)) return false;
        return true;
    }
    bool KeylineNear(const Keyline& a, const Keyline& b, float eps = 0.01f) {
        return Feq(a.size, b.size, eps) && Feq(a.offset, b.offset, eps) && Feq(a.unadjustedOffset, b.unadjustedOffset, eps) &&
               a.isFocal == b.isFocal && a.isAnchor == b.isAnchor && a.isPivot == b.isPivot && Feq(a.cutoff, b.cutoff, eps);
    }
    bool ListNear(const KeylineList& a, const KeylineList& b) {
        if (a.Size() != b.Size()) return false;
        for (int i = 0; i < a.Size(); ++i) if (!KeylineNear(a[i], b[i])) return false;
        return true;
    }

    constexpr float MinSmall = 40, MaxSmall = 56;
    KeylineList MultiBrowse(float carousel, float preferred, float spacing, int count) {
        return MultiBrowseKeylineList(1, carousel, preferred, spacing, count, MinSmall, MaxSmall);
    }
    KeylineList Hero(float carousel, std::optional<float> preferred, float spacing, int count) {
        return HeroKeylineList(1, carousel, preferred, spacing, count, true, MinSmall, MaxSmall);
    }
    Strategy Make(KeylineList k, float space, float spacing = 0, float before = 0, float after = 0) {
        return Strategy(std::move(k), space, spacing, before, after);
    }

    // StrategyTest's companion.
    constexpr float L = 100, S = 20, M = (L + S) / 2, XS = 5;
    KeylineList CenterAligned() {   // [xs | s s m l l m s s | xs]
        return KeylineListOf(S * 2 + M + L * 2 + M + S * 2, 0, CarouselAlignment::Center,
                             { { XS, true }, { S }, { S }, { M }, { L }, { L }, { M }, { S }, { S }, { XS, true } });
    }
    KeylineList StartAligned() {   // [xs | l m s | xs]
        return KeylineListOf(L + M + S, 0, CarouselAlignment::Start, { { XS, true }, { L }, { M }, { S }, { XS, true } });
    }
}

// --- ArrangementTest ------------------------------------------------------------------------------

TEST(CarouselArrangementFitsByResizingSmallThenMediumItems) {
    const auto find = [](float space, float targetSmall, int small, int medium, int large) {
        const float targetLarge = targetSmall * 3, targetMedium = (targetLarge + targetSmall) / 2;
        return Arrangement::FindLowestCostArrangement(space, 0, targetSmall, 40, 56, { small }, targetMedium, { medium }, targetLarge, { large });
    };
    {   // 1L1M1S: no adjustments.
        const float s = 56, l = s * 3, m = (l + s) / 2;
        const auto a = find(l + m + s, s, 1, 1, 1);
        CHECK(a && a->largeSize == l && a->mediumSize == m && a->smallSize == s);
    }
    {   // Smaller space: the small item shrinks.
        const float s = 56, l = s * 3, m = (l + s) / 2;
        const auto a = find(l + m + s - 10, s, 1, 1, 1);
        CHECK(a && a->largeSize == l && std::lround(a->mediumSize) == std::lround(m) && a->smallSize == s - 10);
    }
    {   // Larger: it grows.
        const float s = 40, l = s * 3, m = (l + s) / 2;
        const auto a = find(l + m + s + 10, s, 1, 1, 1);
        CHECK(a && a->largeSize == l && std::lround(a->mediumSize) == std::lround(m) && a->smallSize == s + 10);
    }
    {   // Small at its minimum: the medium shrinks.
        const float s = 40, l = s * 3, m = (l + s) / 2, adj = m * 0.05f;
        const auto a = find(l + m + s - adj, s, 1, 1, 1);
        CHECK(a && a->largeSize == l && std::lround(a->mediumSize) == std::lround(m - adj) && a->smallSize == s);
    }
    {   // Small at its maximum: the medium grows.
        const float s = 56, l = s * 3, m = (l + s) / 2, adj = m * 0.05f;
        const auto a = find(l + m + s + adj, s, 1, 1, 1);
        CHECK(a && a->largeSize == l && std::lround(a->mediumSize) == std::lround(m + adj) && a->smallSize == s);
    }
    {   // 1L1M2S.
        const float s = 40, l = s * 3, m = (l + s) / 2;
        const auto a = find(l + m + s * 2 + 20, s, 2, 1, 1);
        CHECK(a && a->largeSize == l && std::lround(a->mediumSize) == std::lround(m) && a->smallSize == s + 10);
        const float s2 = 56, l2 = s2 * 3, m2 = (l2 + s2) / 2;
        const auto b = find(l2 + m2 + s2 * 2 - 20, s2, 2, 1, 1);
        CHECK(b && b->largeSize == l2 && std::lround(b->mediumSize) == std::lround(m2) && b->smallSize == s2 - 10);
    }
    {   // 2L2M2S.
        const float s = 56, l = s * 3, m = (l + s) / 2, adj = m * 0.05f;
        const auto a = find(l * 2 + m * 2 + s * 2 + adj * 2, s, 2, 2, 2);
        CHECK(a && a->largeSize == l && std::lround(a->mediumSize) == std::lround(m + adj) && a->smallSize == s);
        const float s2 = 40, l2 = s2 * 3, m2 = (l2 + s2) / 2, adj2 = m2 * 0.05f;
        const auto b = find(l2 * 2 + m2 * 2 + s2 * 2 - adj2 * 2, s2, 2, 2, 2);
        CHECK(b && b->largeSize == l2 && std::lround(b->mediumSize) == std::lround(m2 - adj2) && b->smallSize == s2);
    }
}

// --- MultiBrowseTest ------------------------------------------------------------------------------

TEST(CarouselMultiBrowseKeylines) {
    // Enough room: the large size is kept.
    CHECK(Make(MultiBrowse(500, 120, 0, 10), 500).ItemMainAxisSize() == 120);
    {   // Larger than the container: [xSmall-Large-Small-xSmall].
        const Strategy s = Make(MultiBrowse(100, 200, 0, 10), 100);
        const KeylineList& k = s.defaultKeylines;
        CHECK(s.ItemMainAxisSize() <= 100);
        CHECK(k.Size() == 4 && k[0].unadjustedOffset < 0 && k[k.LastIndex()].unadjustedOffset > 100);
        CHECK(k[1].isFocal && k[2].size == MinSmall);
    }
    {   // No room for small items.
        const Strategy s = Make(MultiBrowse(MinSmall, 200, 0, 10), MinSmall);
        CHECK(s.ItemMainAxisSize() == MinSmall);
        CHECK(s.defaultKeylines.FirstFocal() == s.defaultKeylines.FirstNonAnchor());
        CHECK(s.defaultKeylines.LastFocal() == s.defaultKeylines.LastNonAnchor());
    }
    CHECK(MultiBrowse(0, 200, 0, 10).Empty());
    CHECK(MultiBrowse(-10, 200, 0, 10).Empty());
    {   // [xSmall-Large-Large-Medium-Small-xSmall], the medium between large and small.
        const float size = 200 * 2 + MaxSmall * 2;
        const KeylineList k = Make(MultiBrowse(size, 200, 0, 10), size).defaultKeylines;
        CHECK(k.Size() == 6 && k[1].isFocal && k[2].isFocal && k[3].size < k[2].size && k[4].size < k[3].size);
        // Three items: [xSmall-Large-Large-Small-xSmall].
        const KeylineList k3 = Make(MultiBrowse(size, 200, 0, 3), size).defaultKeylines;
        CHECK(k3.Size() == 5 && k3[1].isFocal && k3[2].isFocal && k3[3].size < k3[2].size);
    }
    {   // Item spacing.
        const KeylineList k = MultiBrowse(380, 186, 8, 10);
        const Strategy s = Make(k, 380, 8);
        CHECK(k.FirstFocal().size == 186 && k.FirstFocal().offset == 186.0f / 2);
        CHECK(k.LastNonAnchor().offset + k.LastNonAnchor().size / 2 == 380);
        CHECK(s.ItemMainAxisSize() == 186);
        CHECK(s.defaultKeylines[3].size == 56 && s.defaultKeylines[3].offset == 380 - 56.0f / 2);
        const float maxScroll = 186.0f * 10 + 8.0f * 10 - 380;
        CHECK(AllNear(Unadjusted(s.KeylineListForScrollOffset(0, maxScroll)), { -101, 93, 287, 481, 675 }));
    }
}

// --- UncontainedTest ------------------------------------------------------------------------------

TEST(CarouselUncontainedKeylines) {
    constexpr float Anchor = AnchorSizeDp;
    for (float itemSize : { 500.0f, 600.0f }) {   // the full width, or more: [xSmall-large-xSmall]
        const float carousel = itemSize == 500 ? 500 : 400;
        const KeylineList k = Make(UncontainedKeylineList(1, carousel, itemSize, 0), carousel).defaultKeylines;
        CHECK(k.Size() == 3 && k[0].offset == -Anchor / 2 && k[1].size == carousel && k[2].offset == carousel + Anchor / 2);
    }
    {   // 501 in 1000: two large items, the second cut off.
        const KeylineList k = UncontainedKeylineList(1, 1000, 501, 0);
        CHECK(k.Size() == 4 && Feq(k[0].offset, -125.25f) && k[1].size == 501 && k[2].size == 501);
        CHECK(k[3].size == Anchor && k[3].offset == 501 * 2 + Anchor / 2);
    }
    {   // 125 in 400: a medium item a third cut off.
        const KeylineList k = UncontainedKeylineList(1, 400, 125, 0);
        CHECK(k.Size() == 6 && k[1].size == 125 && k[2].size == 125 && k[3].size == 125);
        CHECK(k[4].size == 25 * 1.5f && k[4].offset == 393.75f);
        CHECK(k[0].size == 18.75f && k[0].offset == -9.375f);
        CHECK(k[5].size == Anchor && k[5].offset == 125 * 3 + 25 * 1.5f + Anchor / 2);
    }
    {   // 105 in 400: the medium item at 120% of the remaining space.
        const KeylineList k = UncontainedKeylineList(1, 400, 105, 0);
        CHECK(k.Size() == 6 && k[1].size == 105 && k[3].size == 105);
        CHECK(Feq(k[4].size, 85 * 1.2f) && Feq(k[0].size, 85 * 1.2f * 0.5f) && k[5].size == Anchor);
        CHECK(Feq(k[0].offset, -(85 * 1.2f * 0.5f) / 2) && Feq(k[5].offset, 105 * 3 + 85 * 1.2f + Anchor / 2));
    }
    CHECK(UncontainedKeylineList(1, -10, 100, 0).Empty());
}

// --- CenteredHeroTest -----------------------------------------------------------------------------

TEST(CarouselCenteredHeroKeylines) {
    CHECK(Make(Hero(180, std::nullopt, 0, 6), 180).ItemMainAxisSize() == 100);
    {   // Fewer than three items: start-aligned.
        const Strategy s = Make(Hero(180, std::nullopt, 0, 2), 180);
        CHECK(s.ItemMainAxisSize() > 100 && s.defaultKeylines.firstFocalIndex == 1);
    }
    CHECK(Make(Hero(120, std::nullopt, 0, 1), 120).ItemMainAxisSize() == 120);   // one item: full screen
    CHECK(Make(Hero(120, std::nullopt, 0, 6), 120).ItemMainAxisSize() == 120);   // below the threshold
    const float size = 300 * 3 + 40 * 2;
    for (auto [spacing, count] : { std::pair{ 0.0f, 7 }, std::pair{ 12.0f, 7 }, std::pair{ 12.0f, 10 } }) {
        // The small items sit flush with the container's edges.
        const KeylineList k = Make(Hero(size, 300, spacing, count), size, spacing).defaultKeylines;
        CHECK(Feq(k.FirstNonAnchor().offset, 20) && Feq(k.LastNonAnchor().offset, size - 20));
    }
    CHECK(Hero(-10, 100, 0, 5).Empty());
}

// --- StrategyTest ---------------------------------------------------------------------------------

TEST(CarouselStrategyShiftsKeylines) {
    {   // Start aligned: shifts at the end.
        const float size = L + M + S, maxScroll = 10 * L - size;
        const Strategy s = Make(StartAligned(), size);
        CHECK(s.KeylineListForScrollOffset(0, maxScroll) == StartAligned());
        const KeylineList end = s.KeylineListForScrollOffset(maxScroll, maxScroll);
        CHECK(AllNear(Offsets(end), { -2.5f, 10, 50, 130, 182.5f }));
        CHECK(AllNear(Unadjusted(end), { 130 - 300.0f, 130 - 200.0f, 130 - 100.0f, 130, 130 + 100.0f }));
    }
    {   // A cut-off focal item shifts the end with its cut-off.
        const float size = L + M + M, cutoff = 50;
        const KeylineList def = KeylineListOf(size, 0, CarouselAlignment::Start, { { XS, true }, { L + cutoff }, { M }, { M }, { XS, true } });
        const Strategy s = Make(def, size);
        const KeylineList& end = s.endKeylineSteps.back();
        CHECK(def.LastNonAnchor().cutoff == cutoff && def.FirstNonAnchor().offset - def.FirstNonAnchor().size / 2 == 0);
        CHECK(end.FirstNonAnchor().cutoff == cutoff && end.FirstNonAnchor().offset - end.FirstNonAnchor().size / 2 == -cutoff);
        CHECK(end.LastNonAnchor().offset + end.LastNonAnchor().size / 2 == size);
        // End aligned: the start shifts.
        const KeylineList defEnd = KeylineListOf(size, 0, CarouselAlignment::End, { { XS, true }, { M }, { M }, { L + cutoff }, { XS, true } });
        const Strategy se = Make(defEnd, size);
        const KeylineList& start = se.startKeylineSteps.back();
        CHECK(defEnd.FirstNonAnchor().cutoff == cutoff && defEnd.LastNonAnchor().offset + defEnd.LastNonAnchor().size / 2 == size);
        CHECK(start.LastNonAnchor().cutoff == cutoff && start.FirstNonAnchor().offset - start.FirstNonAnchor().size / 2 == 0);
        CHECK(start.LastNonAnchor().offset + start.LastNonAnchor().size / 2 == size + cutoff);
    }
    {   // Overlapping shift ranges go from the last start step straight to the last end step.
        const float size = L + S, maxScroll = L * 2 - size;
        const KeylineList def = KeylineListOf(size, 0, CarouselAlignment::Start, { { XS, true }, { L }, { S }, { XS, true } });
        const Strategy s = Make(def, size, 0, 24, 48);
        const KeylineList start = s.KeylineListForScrollOffset(0, maxScroll);
        CHECK(Feq(start.FirstFocal().offset, 24 + start.FirstFocal().size / 2));
        const KeylineList end = s.KeylineListForScrollOffset(maxScroll, maxScroll);
        CHECK(Feq(end.LastFocal().offset, size - 48 - end.LastFocal().size / 2));
        CHECK(Offsets(s.KeylineListForScrollOffset(maxScroll / 2, maxScroll, true)) != Offsets(def));
    }
    {   // Negative max scroll: the defaults.
        const float size = L + M + S;
        CHECK(Make(StartAligned(), size).KeylineListForScrollOffset(0, L - size) == StartAligned());
    }
}

TEST(CarouselStrategyCenterAlignedSteps) {
    const float size = S * 2 + M + L * 2 + M + S * 2, maxScroll = 12 * L - size;
    const Strategy s = Make(CenterAligned(), size);
    using V = std::vector<KeylineSpec>;
    const std::vector<KeylineList> startSteps{
        CenterAligned(),
        KeylineListOf(size, 0, 3, S + M + L / 2, V{ { XS, true }, { S }, { M }, { L }, { L }, { M }, { S }, { S }, { S }, { XS, true } }),
        KeylineListOf(size, 0, 2, M + L / 2, V{ { XS, true }, { M }, { L }, { L }, { M }, { S }, { S }, { S }, { S }, { XS, true } }),
        KeylineListOf(size, 0, 1, L / 2, V{ { XS, true }, { L }, { L }, { M }, { M }, { S }, { S }, { S }, { S }, { XS, true } }),
    };
    const KeylineList shiftedStart = s.KeylineListForScrollOffset(0, maxScroll);
    CHECK(ListNear(shiftedStart, startSteps.back()));
    CHECK(Feq(shiftedStart.FirstFocal().offset - shiftedStart.FirstFocal().size / 2, 0));
    const float totalStart = startSteps.back().First().unadjustedOffset - startSteps.front().First().unadjustedOffset;
    for (int i = 0; i < 4; ++i) {
        const float scroll = totalStart - (startSteps[std::size_t(i)].First().unadjustedOffset - startSteps[0].First().unadjustedOffset);
        CHECK(ListNear(s.KeylineListForScrollOffset(scroll, maxScroll), startSteps[std::size_t(i)]));
    }

    const std::vector<KeylineList> endSteps{
        CenterAligned(),
        KeylineListOf(size, 0, 5, S * 3 + M + L / 2, V{ { XS, true }, { S }, { S }, { S }, { M }, { L }, { L }, { M }, { S }, { XS, true } }),
        KeylineListOf(size, 0, 6, S * 4 + M + L / 2, V{ { XS, true }, { S }, { S }, { S }, { S }, { M }, { L }, { L }, { M }, { XS, true } }),
        KeylineListOf(size, 0, 7, S * 4 + M * 2 + L / 2, V{ { XS, true }, { S }, { S }, { S }, { S }, { M }, { M }, { L }, { L }, { XS, true } }),
    };
    const KeylineList shiftedEnd = s.KeylineListForScrollOffset(maxScroll, maxScroll);
    CHECK(ListNear(shiftedEnd, endSteps.back()));
    CHECK(Feq(shiftedEnd.LastFocal().offset + shiftedEnd.LastFocal().size / 2, size));
    const float totalEnd = endSteps.front().Last().unadjustedOffset - endSteps.back().Last().unadjustedOffset;
    std::vector<float> scrolls;
    for (int i = 0; i < 4; ++i)
        scrolls.push_back(maxScroll - totalEnd - (endSteps[std::size_t(i)].Last().unadjustedOffset - endSteps[0].Last().unadjustedOffset));
    for (int i = 0; i < 4; ++i) CHECK(ListNear(s.KeylineListForScrollOffset(scrolls[std::size_t(i)], maxScroll), endSteps[std::size_t(i)]));
    // Rounding to the nearest step.
    CHECK(ListNear(s.KeylineListForScrollOffset(scrolls[0] + (scrolls[1] - scrolls[0]) * 0.75f, maxScroll, true), endSteps[1]));
    CHECK(ListNear(s.KeylineListForScrollOffset(scrolls[1] + (scrolls[2] - scrolls[1]) * 0.5f, maxScroll, true), endSteps[2]));
    CHECK(ListNear(s.KeylineListForScrollOffset(scrolls[2] + (scrolls[3] - scrolls[2]) * 0.1f, maxScroll, true), endSteps[2]));
}

TEST(CarouselStrategyEquality) {
    const auto make = [](float space) { return Make(MultiBrowse(space, L, 0, 10), space); };
    CHECK(make(500) == make(500));
    CHECK(!(make(500) == make(501)));
    CHECK(!(make(500) == Make(KeylineList{}, 500)));
}

TEST(CarouselStrategyStepsAccountForSpacingAndPadding) {
    {   // Start aligned, with item spacing.
        const Strategy s = Make(KeylineListOf(380, 8, CarouselAlignment::Start, { { 10, true }, { 186 }, { 122 }, { 56 }, { 10, true } }), 380, 8);
        CHECK(AllNear(Offsets(s.endKeylineSteps[1]), { -13, 28, 157, 319, 393 }));
        CHECK(AllNear(Unadjusted(s.endKeylineSteps[1]), { -231, -37, 157, 351, 545 }));
        CHECK(AllNear(Offsets(s.endKeylineSteps[2]), { -13, 28, 125, 287, 393 }));
        CHECK(AllNear(Unadjusted(s.endKeylineSteps[2]), { -295, -101, 93, 287, 481 }));
    }
    {   // Centre aligned, with item spacing.
        const Strategy s = Make(KeylineListOf(768, 8, CarouselAlignment::Center,
                                              { { 10, true }, { 56 }, { 122 }, { 186 }, { 186 }, { 122 }, { 56 }, { 10, true } }), 768, 8);
        CHECK(s.startKeylineSteps.size() == 3 && s.endKeylineSteps.size() == 3);
        CHECK(AllNear(Offsets(s.startKeylineSteps[1]), { -13, 61, 223, 417, 579, 676, 740, 781 }));
        CHECK(AllNear(Unadjusted(s.startKeylineSteps[1]), { -165, 29, 223, 417, 611, 805, 999, 1193 }));
        CHECK(AllNear(Offsets(s.startKeylineSteps[2]), { -13, 93, 287, 449, 579, 676, 740, 781 }));
        CHECK(AllNear(Unadjusted(s.startKeylineSteps[2]), { -101, 93, 287, 481, 675, 869, 1063, 1257 }));
        CHECK(AllNear(Offsets(s.endKeylineSteps[1]), { -13, 28, 92, 189, 351, 545, 707, 781 }));
        CHECK(AllNear(Unadjusted(s.endKeylineSteps[1]), { -425, -231, -37, 157, 351, 545, 739, 933 }));
        CHECK(AllNear(Offsets(s.endKeylineSteps[2]), { -13, 28, 92, 189, 319, 481, 675, 781 }));
        CHECK(AllNear(Unadjusted(s.endKeylineSteps[2]), { -489, -295, -101, 93, 287, 481, 675, 869 }));
    }
    {   // Centre aligned, with content padding.
        const Strategy s = Make(KeylineListOf(500, 0, CarouselAlignment::Center,
                                              { { 10, true }, { 50 }, { 100 }, { 200 }, { 100 }, { 50 }, { 10, true } }), 500, 0, 16, 24);
        const KeylineList& st = s.startKeylineSteps.back();
        const KeylineList& en = s.endKeylineSteps.back();
        CHECK(Feq(st.FirstFocal().offset - st.FirstFocal().size / 2, 16));
        CHECK(Feq(st.LastNonAnchor().offset + st.LastNonAnchor().size / 2, 500));
        CHECK(Feq(en.LastFocal().offset + en.LastFocal().size / 2, 500 - 24));
        CHECK(Feq(en.FirstNonAnchor().offset - en.FirstNonAnchor().size / 2, 0, 0.01f));
    }
    {   // Two large and a small, with padding.
        const Strategy s = Make(KeylineListOf(444, 8, CarouselAlignment::Start, { { 10, true }, { 186 }, { 186 }, { 56 }, { 10, true } }), 444, 8, 16, 16);
        CHECK(s.ItemMainAxisSize() == 186);
        const Keyline small = s.startKeylineSteps.back()[3];
        CHECK(Feq(small.offset + small.size / 2, 444));
        const KeylineList& end = s.endKeylineSteps.back();
        CHECK(Feq(end[1].size + 8 + end[2].size + 8 + end[3].size, 444 - 16));
        CHECK(Feq(end[1].offset - end[1].size / 2, 0));
    }
}

// --- KeylineSnapPositionTest ----------------------------------------------------------------------

TEST(CarouselSnapPositions) {
    const auto positions = [](const Strategy& s, int count) {
        std::vector<int> v;
        for (int i = 0; i < count; ++i) v.push_back(SnapPositionOffset(s, i, count));
        return v;
    };
    {   // Centre aligned, one focal item (l=400, m=200, s=100).
        const Strategy s = Make(KeylineListOf(1000, 0, CarouselAlignment::Center,
                                              { { 5, true }, { 100 }, { 200 }, { 400 }, { 200 }, { 100 }, { 5, true } }), 1000);
        CHECK(positions(s, 6) == (std::vector<int>{ 0, 200, 300, 300, 400, 600 }));
    }
    {   // Centre aligned, two focal items (l=100, m=40, s=10).
        const float size = 10 + 40 + 100 + 100 + 40 + 10;
        const Strategy s = Make(KeylineListOf(size, 0, CarouselAlignment::Center,
                                              { { 5, true }, { 10 }, { 40 }, { 100 }, { 100 }, { 40 }, { 10 }, { 5, true } }), size);
        CHECK(positions(s, 10) == (std::vector<int>{ 0, 40, 50, 50, 50, 50, 50, 150, 160, 200 }));
    }
    {   // Start aligned.
        const Strategy s = Make(KeylineListOf(1000, 0, CarouselAlignment::Start,
                                              { { 5, true }, { 400 }, { 200 }, { 200 }, { 100 }, { 100 }, { 5, true } }), 1000);
        CHECK(positions(s, 6) == (std::vector<int>{ 0, 0, 100, 200, 400, 600 }));
    }
    {   // Start aligned, two focal items (l=400, m=125, s=75).
        const Strategy s = Make(KeylineListOf(1000, 0, CarouselAlignment::Start,
                                              { { 5, true }, { 400 }, { 400 }, { 125 }, { 75 }, { 5, true } }), 1000);
        CHECK(positions(s, 5) == (std::vector<int>{ 0, 0, 400, 475, 600 }));
        CHECK(positions(s, s.defaultKeylines.Size() - 2) == (std::vector<int>{ 0, 400, 475, 600 }));
        CHECK(positions(s, 1) == (std::vector<int>{ 0 }));
    }
}

// --- CarouselParallaxScrollEffectTest, ...LayoutInfoProviderTest -------------------------------------

TEST(CarouselParallaxMasksAndMovesItemsAtTheEdges) {
    using material3::internal::CalculateMainAxisOffset;
    using material3::internal::CalculateMaskRect;
    using material3::internal::CalculateMaskTranslation;
    const auto ltr = ui::LayoutDirection::Ltr, rtl = ui::LayoutDirection::Rtl;
    const ui::Size item{ 200, 200 }, wide{ 400, 200 }, tall{ 200, 400 };
    const ui::Rect whole{ 0, 0, 200, 200 };
    const auto same = [](ui::Rect a, ui::Rect b) { return Feq(a.left, b.left) && Feq(a.top, b.top) && Feq(a.right, b.right) && Feq(a.bottom, b.bottom); };
    // Not laid out, no viewport, or fully inside: whole and still.
    CHECK(CalculateMaskRect(std::nullopt, item, wide, ltr) == whole && CalculateMaskTranslation(std::nullopt, item, wide, ltr) == ui::Offset{});
    CHECK(CalculateMaskRect(ui::Offset{ -50, 0 }, item, {}, ltr) == whole && CalculateMaskTranslation(ui::Offset{ -50, 0 }, item, {}, ltr) == ui::Offset{});
    CHECK(CalculateMaskRect(ui::Offset{ 10, 10 }, {}, wide, ltr) == ui::Rect{});
    CHECK(CalculateMaskRect(ui::Offset{ 50, 0 }, item, wide, ltr) == whole && CalculateMaskTranslation(ui::Offset{ 50, 0 }, item, wide, ltr) == ui::Offset{});
    // A square item's intensity is a third: a quarter past the start masks 200 * 2/3 / 4.
    const float inset = 200 * (2.0f / 3) / 4, move = 200 * (1.0f / 3) / 4;
    CHECK(same(CalculateMaskRect(ui::Offset{ -50, 0 }, item, wide, ltr), { inset, 0, 200, 200 }));
    CHECK(Feq(CalculateMaskTranslation(ui::Offset{ -50, 0 }, item, wide, ltr).x, move));
    CHECK(same(CalculateMaskRect(ui::Offset{ 250, 0 }, item, wide, ltr), { 0, 0, 200 - inset, 200 }));
    CHECK(Feq(CalculateMaskTranslation(ui::Offset{ 250, 0 }, item, wide, ltr).x, -move));
    // Offsets are from the start: right to left mirrors.
    CHECK(same(CalculateMaskRect(ui::Offset{ -50, 0 }, item, wide, rtl), { 0, 0, 200 - inset, 200 }));
    CHECK(Feq(CalculateMaskTranslation(ui::Offset{ -50, 0 }, item, wide, rtl).x, -move));
    CHECK(same(CalculateMaskRect(ui::Offset{ 250, 0 }, item, wide, rtl), { inset, 0, 200, 200 }));
    CHECK(same(CalculateMaskRect(ui::Offset{ 0, -50 }, item, tall, ltr), { 0, inset, 200, 200 }));
    CHECK(same(CalculateMaskRect(ui::Offset{ 0, 250 }, item, tall, ltr), { 0, 0, 200, 200 - inset }));
    CHECK(Feq(CalculateMaskTranslation(ui::Offset{ 0, 250 }, item, tall, rtl).y, -move));
    // Larger than the viewport: whole while it covers it, the same past either end.
    const ui::Size large{ 600, 200 };
    for (float x : { 0.f, -100.f, -200.f }) CHECK(CalculateMaskRect(ui::Offset{ x, 0 }, large, wide, ltr) == (ui::Rect{ 0, 0, 600, 200 }));
    const ui::Rect entering = CalculateMaskRect(ui::Offset{ 100, 0 }, large, wide, ltr), leaving = CalculateMaskRect(ui::Offset{ -300, 0 }, large, wide, ltr);
    CHECK(entering.left == 0 && leaving.right == 600 && leaving.left > 0 && Feq(leaving.left, 600 - entering.right));

    CHECK(CalculateMainAxisOffset(0, 200, 300, 16, false) == 16 && CalculateMainAxisOffset(0, 200, 300, 24, true) == 76);
    CHECK(CalculateMainAxisOffset(108, 100, 248, 24, true) == 16);
}

TEST(CarouselParallaxFollowsAList) {
    using namespace kiln::foundation;
    using namespace kiln::ui;
    // 100 px items in a 250 px row, then scrolled 40: the first is 40 past the start.
    for (bool rtl : { false, true }) {
        Owner owner;
        owner.SetDensity({ 1, 1 });
        rt::Composition comp(owner.Root(), rt::Dispatcher::Main());
        foundation::LazyListState state;
        const auto provider = MakeCarouselParallaxScrollEffectLayoutInfoProvider(state);
        struct Probe : ui::detail::DrawInspection {
            std::vector<float> x;
            void Rectangle(const gfx::Matrix& m, ui::Rect, Color) override { x.push_back(m.e); }
        } probe;
        comp.SetContent([&] {
            comp.Provide(ui::LocalLayoutDirection, rtl ? ui::LayoutDirection::Rtl : ui::LayoutDirection::Ltr, [&] {
                LazyRow(SizeMod({}, ui::Dp(250), ui::Dp(100)), state, [&](LazyListScope& s) {
                    s.Items(10, [&](int i) {
                        Box(DrawBehind(CarouselParallaxScrollEffect(SizeMod({}, ui::Dp(100), ui::Dp(100)), i, provider, RectangleShape()),
                                       [](DrawScope& d) { d.DrawRect(Color::Red(), {}, d.GetSize()); }));
                    });
                });
            });
        });
        const auto frame = [&] {
            rt::Dispatcher::Main().RunPending();
            rt::Composition::RecomposeAll();
            owner.MeasureAndLayout({ 250, 100 });
            probe.x.clear();
            auto* previous = std::exchange(ui::detail::DrawInspection::current, &probe);
            owner.Draw({});
            ui::detail::DrawInspection::current = previous;
        };
        frame();
        state.ConsumeScrollDelta(40);
        frame();
        CHECK(provider->GetItemOffset(0) == (ui::Offset{ -40, 0 }) && provider->GetItemOffset(2) == (ui::Offset{ 160, 0 }) && !provider->GetItemOffset(9));
        CHECK(provider->ViewportSize() == (ui::Size{ 250, 100 }));
        // Drawn moved a third of what is out of view, towards the middle.
        const float sign = rtl ? -1 : 1, first = rtl ? 150 + 40 : -40;
        CHECK(probe.x.size() >= 3 && Feq(probe.x[0], first + sign * 40 / 3) && Feq(probe.x[1], rtl ? 90 : 60));
        CHECK(Feq(probe.x[2], (rtl ? -10 : 160) - sign * 10 / 3));
    }
}

// The clip of an item is the same one while the item stays where it is, also when the content runs again:
// nothing to tell a screen reader.
TEST(ACarouselAtRestTellsScreenReadersNothing) {
    ui::Owner owner;
    rt::Dispatcher& dispatcher = rt::Dispatcher::Main();
    owner.SetDensity({ 1, 1 });
    rt::Composition composition(owner.Root(), dispatcher);
    auto& a11y = owner.Accessibility();
    a11y.SetEnabled(true);
    rt::State<int> again{ 0 };
    composition.SetContent([&] {
        const int n = again.Get();
        foundation::Box({}, ui::Alignment::TopStart(), false, [n] {
            HorizontalUncontainedCarousel(*RememberCarouselState(0, [] { return 4; }), ui::Dp(100), foundation::SizeMod({}, ui::Dp(250), ui::Dp(60)),
                                          [n](const CarouselItemScope& item, int i) { (void)n; foundation::BasicText("item " + std::to_string(i), item.MaskClip(foundation::SizeMod({}, ui::Dp(100), ui::Dp(60)), foundation::RoundedCorner(ui::Dp(8)))); });
        });
    });
    const auto check = [&] {
        again.Set(again.Peek() + 1);
        rt::Observation::ApplyChanges();
        composition.Recompose();
        owner.MeasureAndLayout({ 400, 400 });
        a11y.CheckForSemanticsChanges();
        a11y.FlushBoundsUpdates();
        return a11y.TakeEvents().size();
    };
    for (int i = 0; i < 3; ++i) check();
    CHECK(a11y.Nodes().size() > 3);
    CHECK_EQ(check(), std::size_t(0));
}

// carouselItem: the current item lies on top, those beside it below, and none is an element of its own to screen readers.
TEST(ACarouselsCurrentItemLiesOnTop) {
    ui::Owner owner;
    owner.SetDensity({ 1, 1 });
    rt::Composition composition(owner.Root(), rt::Dispatcher::Main());
    auto& a11y = owner.Accessibility();
    a11y.SetEnabled(true);
    composition.SetContent([&] {
        HorizontalUncontainedCarousel(*RememberCarouselState(0, [] { return 4; }), ui::Dp(100), foundation::Semantics(foundation::SizeMod({}, ui::Dp(250), ui::Dp(60)), [](ui::SemanticsConfiguration& c) { c.testTag = "all"; }),
                                      [](const CarouselItemScope&, int i) { foundation::BasicText("item " + std::to_string(i), foundation::SizeMod({}, ui::Dp(100), ui::Dp(60))); });
    });
    for (int i = 0; i < 3; ++i) {
        rt::Observation::ApplyChanges();
        rt::Composition::RecomposeAll();
        owner.MeasureAndLayout({ 400, 400 });
    }
    std::vector<std::string> order;
    for (const auto& [id, n] : a11y.Nodes()) {
        if (n.config.testTag != "all") continue;
        for (int c : n.children) {
            const auto& text = a11y.Nodes().at(c).config.text;
            order.push_back(text.empty() ? "nothing" : text.front());
        }
    }
    CHECK(order == (std::vector<std::string>{ "item 3", "item 2", "item 1", "item 0" }));
}

TEST(ACenteredHeroCarouselPlacesEveryItemOfItsFirstLayout) {
    ui::Owner owner;
    owner.SetDensity({ 1, 1 });
    rt::Composition composition(owner.Root(), rt::Dispatcher::Main());
    owner.Accessibility().SetEnabled(true);
    composition.SetContent([&] {
        HorizontalCenteredHeroCarousel(*RememberCarouselState(0, [] { return 6; }), foundation::SizeMod({}, ui::Dp(1080), ui::Dp(120)),
                                       [](const CarouselItemScope&, int i) { foundation::BasicText("item " + std::to_string(i), foundation::SizeMod({}, ui::Dp(30), ui::Dp(20))); });
    });
    for (int i = 0; i < 4; ++i) {
        rt::Observation::ApplyChanges();
        rt::Dispatcher::Main().RunPending();
        rt::Composition::RecomposeAll();
        owner.MeasureAndLayout({ 1080, 400 });
    }
    // The small items keep to the end, one over the other, each where its keyline puts it.
    std::map<std::string, float> left;
    for (const auto& [id, n] : owner.Accessibility().Nodes())
        if (!n.config.text.empty()) left[n.config.text.front()] = n.boundsInRoot.left;
    CHECK_EQ(left.size(), std::size_t(4));
    CHECK_EQ(left["item 0"], 0.0f);
    CHECK(left["item 1"] < 1000 && left["item 1"] < left["item 2"] && left["item 2"] < left["item 3"]);
}
