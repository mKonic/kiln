#include "kiln/material3/Carousel.h"
#include <kiln/Function.h>

#include "kiln/foundation/CallbackLayout.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Draw.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/foundation/Snapping.h"
#include "kiln/graphics/Shape.h"
#include "kiln/material3/internal/CarouselKeylines.h"
#include "kiln/ui/Locals.h"

#include <algorithm>
#include <climits>
#include <cmath>

namespace kiln::material3 {

    using namespace foundation;
    namespace kc = internal::carousel;
    using ui::Dp;

    // --- state ----------------------------------------------------------------------------------

    CarouselState::CarouselState(int currentItem, float fraction, kiln::Function<int()> itemCount)
        : m_Pager(currentItem, fraction, std::move(itemCount)) {}

    rt::Task<> CarouselState::AnimateScrollToItem(int item, anim::SpecPtr spec) {
        // The pager's animateScrollToPage already lands on the target's own snap position.
        co_await m_Pager.AnimateScrollToPage(item, 0, std::move(spec));
    }

    rt::Saver<std::shared_ptr<CarouselState>> CarouselState::Saver() {
        return rt::ListSaver<std::shared_ptr<CarouselState>>(
            [](const std::shared_ptr<CarouselState>& s) -> rt::SavedValue::List {
                if (!s) return {};
                const auto& p = s->PagerState();
                return { p.CurrentPage(), p.CurrentPageOffsetFraction(), p.PageCount() };
            },
            [](const rt::SavedValue::List& l) -> std::optional<std::shared_ptr<CarouselState>> {
                if (l.size() < 3) return std::nullopt;
                const auto* item = std::get_if<std::int64_t>(&l[0].v);
                const auto fraction = rt::SavedNumber(l[1]);
                const auto* count = std::get_if<std::int64_t>(&l[2].v);
                if (!item || *item < 0 || *item > INT_MAX || !count || *count < 0 || *count > INT_MAX ||
                    !fraction || !(*fraction >= -0.5 && *fraction <= 0.5)) return std::nullopt;
                return std::make_shared<CarouselState>(int(*item), float(*fraction), [n = int(*count)] { return n; });
            });
    }

    std::shared_ptr<CarouselState> RememberCarouselState(int initialItem, kiln::Function<int()> itemCount, rt::Key key) {
        auto& s = rt::RememberSaveable<std::shared_ptr<CarouselState>>(
            [&] { return std::make_shared<CarouselState>(initialItem, 0.0f, itemCount); }, CarouselState::Saver(), {}, key);
        s->PagerState().SetPageCountProvider(std::move(itemCount));
        return s;
    }

    void CarouselItemDrawInfo::Set(float size, float minSize, float maxSize, ui::Rect mask) {
        const auto set = [](rt::State<float>& st, float v) { if (st.Peek() != v) st.Set(v); };
        set(m_Size, size);
        set(m_MinSize, minSize);
        set(m_MaxSize, maxSize);
        set(m_MaskLeft, mask.left);
        set(m_MaskTop, mask.top);
        set(m_MaskRight, mask.right);
        set(m_MaskBottom, mask.bottom);
    }

    // --- item scope -----------------------------------------------------------------------------

    namespace {
        gfx::Outline Translated(gfx::Outline o, ui::Offset by) {
            if (auto* r = std::get_if<ui::Rect>(&o.value)) *r = r->Translate(by);
            else if (auto* rr = std::get_if<gfx::RoundRect>(&o.value)) rr->rect = rr->rect.Translate(by);
            else std::get<gfx::Path>(o.value).Translate(by);
            return o;
        }

        // rememberMaskShape: `shape` in the intersection of the mask and the drawn bounds.
        class ItemMaskShape final : public gfx::Shape {
        public:
            ItemMaskShape(std::shared_ptr<CarouselItemDrawInfo> info, ShapePtr shape) : m_Info(std::move(info)), m_Shape(std::move(shape)) {}
            gfx::Outline CreateOutline(ui::Size size, ui::LayoutDirection dir, const ui::Density& d) const override {
                const ui::Rect rect = m_Info->MaskRect().Intersect({ 0, 0, size.width, size.height });
                const ui::Size inner{ std::max(0.0f, rect.Width()), std::max(0.0f, rect.Height()) };
                return Translated(m_Shape->CreateOutline(inner, dir, d), { rect.left, rect.top });
            }
            bool Equals(const Shape& other) const override {
                const auto* o = dynamic_cast<const ItemMaskShape*>(&other);
                return o && o->m_Info == m_Info && gfx::Same(o->m_Shape, m_Shape);
            }
        private:
            std::shared_ptr<CarouselItemDrawInfo> m_Info;
            ShapePtr m_Shape;
        };

        class RectOutline final : public gfx::Shape {
        public:
            explicit RectOutline(ui::Rect r) : m_Rect(r) {}
            gfx::Outline CreateOutline(ui::Size, ui::LayoutDirection, const ui::Density&) const override { return { m_Rect }; }
            bool Equals(const Shape& other) const override {   // made anew each time the layer is read
                const auto* o = dynamic_cast<const RectOutline*>(&other);
                return o && o->m_Rect == m_Rect;
            }
        private:
            ui::Rect m_Rect;
        };
    }

    ShapePtr CarouselItemScope::MaskShape(ShapePtr shape) const { return std::make_shared<ItemMaskShape>(m_Info, std::move(shape)); }

    ui::Modifier CarouselItemScope::MaskClip(ui::Modifier m, ShapePtr shape) const {
        auto info = m_Info;
        auto mask = MaskShape(std::move(shape));
        return GraphicsLayer(std::move(m), [info, mask](GraphicsLayerParams& p) {
            (void)info->MaskRect();   // follow the mask
            p.clip = true;
            p.clipShape = mask;
        });
    }

    ui::Modifier CarouselItemScope::MaskBorder(ui::Modifier m, const BorderStroke& border, ShapePtr shape) const {
        return Border(std::move(m), border, MaskShape(std::move(shape)));
    }

    // --- the carousel ---------------------------------------------------------------------------

    namespace {
        // CarouselPageSize: the strategy for the latest available space.
        struct PageSizeHolder {
            kiln::Function<kc::KeylineList(float availableSpace, float itemSpacing)> keylineList;
            float before = 0, after = 0;
            rt::State<kc::Strategy> strategy{ kc::Strategy{} };
        };

        float CurrentScrollOffset(const PagerState& ps, const kc::Strategy& s) {
            const float step = s.ItemMainAxisSize() + s.itemSpacing;
            const int page = ps.CurrentPage();
            return float(page) * step + ps.CurrentPageOffsetFraction() * step - float(kc::SnapPositionOffset(s, page, ps.PageCount()));
        }


        float Progress(const kc::Keyline& before, const kc::Keyline& after, float unadjustedOffset) {
            if (before == after) return 1;
            return (unadjustedOffset - before.unadjustedOffset) / (after.unadjustedOffset - before.unadjustedOffset);
        }

        // Modifier.carouselItem: the strategy's item size along the axis, then masked and moved
        // to its keyline as it scrolls; the current item draws on top.
        ui::Modifier CarouselItem(ui::Modifier m, int index, PagerState* ps, std::shared_ptr<PageSizeHolder> h,
                                  std::shared_ptr<CarouselItemDrawInfo> info, bool vertical, bool rtl) {
            return LayoutMod(std::move(m), [index, ps, h, info, vertical, rtl](ui::MeasureScope& s, ui::Measurable& measurable, const ui::Constraints& c) {
                const kc::Strategy& st = h->strategy.Get();
                if (!st.isValid) return s.Layout(0, 0);   // nothing to show without a strategy
                const int main = int(std::lround(st.ItemMainAxisSize()));
                ui::Constraints ic = c;
                if (vertical) ic.minHeight = ic.maxHeight = main;
                else ic.minWidth = ic.maxWidth = main;
                ui::Placeable& p = measurable.Measure(ic);
                const float z = 1.0f / float(1 + std::abs(index - ps->CurrentPage()));
                return s.Layout(p.Width(), p.Height(), [&p, z, index, ps, h, info, vertical, rtl](ui::PlacementScope& place) {
                    const kc::Strategy& st = h->strategy.Get();
                    const float width = float(p.Width()), height = float(p.Height());
                    const float scroll = CurrentScrollOffset(*ps, st);
                    const kc::KeylineList keylines = st.KeylineListForScrollOffset(scroll, kc::MaxScrollOffset(*ps, st));
                    if (!st.isValid || keylines.Empty()) return place.Place(p, 0, 0, z);
                    const float itemSize = st.ItemMainAxisSize();
                    const float center = float(index) * (itemSize + st.itemSpacing) + itemSize / 2 - scroll;
                    const kc::Keyline& before = keylines.KeylineBefore(center);
                    const kc::Keyline& after = keylines.KeylineAfter(center);
                    const kc::Keyline k = kc::Lerp(before, after, Progress(before, after, center));
                    const bool outOfBounds = before == after;

                    const float cx = vertical ? width / 2 : itemSize / 2, cy = vertical ? itemSize / 2 : height / 2;
                    const float hw = vertical ? width / 2 : k.size / 2, hh = vertical ? k.size / 2 : height / 2;
                    const ui::Rect mask{ cx - hw, cy - hh, cx + hw, cy + hh };
                    info->Set(k.size, st.minItemSize, st.maxItemSize, mask);

                    // Pin the masked items' edges together; past the outer keylines keep moving by
                    // the masked size.
                    float translation = k.offset - center;
                    if (outOfBounds) translation += (center - k.unadjustedOffset) / k.size;
                    // A layer of the placement, not a modifier: screen readers see no element for it.
                    PlaceWithLayer(place, p, 0, 0, [mask, width, height, translation, vertical, rtl](GraphicsLayerParams& l) {
                        l.clip = mask.left != 0 || mask.top != 0 || mask.right != width || mask.bottom != height;
                        l.clipShape = std::make_shared<RectOutline>(mask);
                        if (vertical) l.translationY = translation;
                        else l.translationX = rtl ? -translation : translation;
                    }, z);
                });
            });
        }

    }

    float kc::MaxScrollOffset(const PagerState& ps, const kc::Strategy& s) {
        const float count = float(ps.PageCount());
        return std::max(0.0f, s.ItemMainAxisSize() * count + s.itemSpacing * (count - 1) - s.availableSpace);
    }

    void kc::Carousel(CarouselState& state, bool vertical, kiln::Function<kc::KeylineList(float, float)> keylineList,
                      const CarouselOptions& options, FlingBehavior defaultFling, int maxNonFocalVisibleItemCount,
                      const ui::Modifier& modifier, CarouselContent content) {
            auto& c = rt::Composition::Here();
            const bool rtl = c.Read(ui::LocalLayoutDirection) == ui::LayoutDirection::Rtl;
            const auto density = c.Read(ui::LocalDensity);
            const PaddingValues& pad = options.contentPadding;
            // calculateStart/EndPadding: logical padding follows the direction; absolute does not.
            const Dp start = pad.rtlAware || !rtl ? pad.start : pad.end, end = pad.rtlAware || !rtl ? pad.end : pad.start;
            auto& h = c.Remember<std::shared_ptr<PageSizeHolder>>([] { return std::make_shared<PageSizeHolder>(); });
            h->keylineList = std::move(keylineList);
            h->before = density.ToPx(vertical ? pad.top : start);
            h->after = density.ToPx(vertical ? pad.bottom : end);

            PagerOptions po;
            // Main-axis padding is the strategy's; only the cross axis goes to the pager.
            po.contentPadding = vertical ? PaddingValues{ pad.start, Dp{ 0 }, pad.end, Dp{ 0 }, pad.rtlAware }
                                         : PaddingValues{ Dp{ 0 }, pad.top, Dp{ 0 }, pad.bottom, pad.rtlAware };
            std::shared_ptr<PageSizeHolder> holder = h;
            po.pageSize = PageSize::Custom([holder](const ui::Density&, int available, int spacing) {
                kc::Strategy s(holder->keylineList(float(available), float(spacing)), float(available), float(spacing), holder->before, holder->after);
                if (!(holder->strategy.Peek() == s)) holder->strategy.Set(s);
                return s.isValid ? int(std::lround(s.ItemMainAxisSize())) : available;
            });
            po.pageSpacing = options.itemSpacing;
            po.beyondViewportPageCount = maxNonFocalVisibleItemCount;
            po.snapPosition = SnapPosition::Custom([holder](const SnapPosition::Item& item) {
                return kc::SnapPositionOffset(holder->strategy.Peek(), item.index, item.count);
            });
            po.flingBehavior = options.flingBehavior ? options.flingBehavior : std::move(defaultFling);
            po.userScrollEnabled = options.userScrollEnabled;

            ui::Modifier m = Semantics(modifier, [](SemanticsConfiguration& sc) { sc.role = ui::Role::Carousel; });
            PagerState* ps = &state.PagerState();
            auto page = [ps, holder, content, vertical, rtl](int index) {
                auto& comp = rt::Composition::Here();
                auto info = comp.Remember<std::shared_ptr<CarouselItemDrawInfo>>([] { return std::make_shared<CarouselItemDrawInfo>(); });
                Box(CarouselItem({}, index, ps, holder, info, vertical, rtl), ui::Alignment::TopStart(), false, [content, info, index] {
                    const CarouselItemScope scope(info);
                    content(scope, index);
                });
            };
            if (vertical) VerticalPager(m, *ps, std::move(page), std::move(po));
            else HorizontalPager(m, *ps, std::move(page), std::move(po));
    }

    namespace {

        float Px(Dp d) { return rt::Composition::Here().Read(ui::LocalDensity).ToPx(d); }
        float DensityScale() { return rt::Composition::Here().Read(ui::LocalDensity).density; }
    }

    namespace CarouselDefaults {
        FlingBehavior singleAdvanceFlingBehavior(CarouselState& state) {
            return AsFlingBehavior(singleAdvanceFlingBehavior(state, {}));
        }

        TargetedFlingBehavior singleAdvanceFlingBehavior(CarouselState& state, anim::SpecPtr snapAnimationSpec) {
            if (!snapAnimationSpec) snapAnimationSpec = anim::Spring(1.0f, anim::spring::StiffnessMediumLow);
            return PagerFlingBehavior(state.PagerState(), PagerSnapDistance::AtMost(1), nullptr, std::move(snapAnimationSpec));
        }

        FlingBehavior multiBrowseFlingBehavior(CarouselState& state) {
            return AsFlingBehavior(multiBrowseFlingBehavior(state, {}));
        }

        TargetedFlingBehavior multiBrowseFlingBehavior(CarouselState& state, std::shared_ptr<const anim::DecaySpec> decayAnimationSpec,
                                                       anim::SpecPtr snapAnimationSpec) {
            // Whatever page the decay suggests.
            if (!snapAnimationSpec) snapAnimationSpec = anim::Spring(1.0f, anim::spring::StiffnessMediumLow);
            return PagerFlingBehavior(state.PagerState(), PagerSnapDistance{ [](int, int suggested, float, int, int) { return suggested; } },
                                       std::move(decayAnimationSpec), std::move(snapAnimationSpec));
        }

        FlingBehavior noSnapFlingBehavior() { return AsFlingBehavior(targetedNoSnapFlingBehavior()); }

        TargetedFlingBehavior targetedNoSnapFlingBehavior() {
            struct NoSnap final : SnapLayoutInfoProvider {
                float CalculateSnapOffset(float) override { return 0; }
            };
            const float density = DensityScale();
            return TargetedSnapFlingBehavior(std::make_shared<NoSnap>(), [density] { return std::make_shared<anim::SplineDecay>(density); });
        }
    }

    void HorizontalMultiBrowseCarousel(CarouselState& state, Dp preferredItemWidth, const ui::Modifier& modifier, CarouselContent content,
                                       CarouselOptions options, Dp minSmallItemWidth, Dp maxSmallItemWidth) {
        const float density = DensityScale(), preferred = Px(preferredItemWidth), minSmall = Px(minSmallItemWidth), maxSmall = Px(maxSmallItemWidth);
        CarouselState* st = &state;
        // At most two medium and small items are visible besides the focal ones.
        kc::Carousel(state, false, [=](float available, float spacing) {
            return kc::MultiBrowseKeylineList(density, available, preferred, spacing, st->PagerState().PageCount(), minSmall, maxSmall);
        }, options, CarouselDefaults::singleAdvanceFlingBehavior(state), 2, modifier, std::move(content));
    }

    void HorizontalUncontainedCarousel(CarouselState& state, Dp itemWidth, const ui::Modifier& modifier, CarouselContent content,
                                       CarouselOptions options) {
        const float density = DensityScale(), width = Px(itemWidth);
        // Only the one cut-off item is masked.
        kc::Carousel(state, false, [=](float available, float spacing) {
            return kc::UncontainedKeylineList(density, available, width, spacing);
        }, options, CarouselDefaults::noSnapFlingBehavior(), 0, modifier, std::move(content));
    }

    void HorizontalCenteredHeroCarousel(CarouselState& state, const ui::Modifier& modifier, CarouselContent content, CarouselOptions options,
                                        std::optional<Dp> preferredItemWidth, Dp minSmallItemWidth, Dp maxSmallItemWidth) {
        const float density = DensityScale(), minSmall = Px(minSmallItemWidth), maxSmall = Px(maxSmallItemWidth);
        std::optional<float> preferred;
        if (preferredItemWidth && preferredItemWidth->Specified()) preferred = Px(*preferredItemWidth);
        CarouselState* st = &state;
        kc::Carousel(state, false, [=](float available, float spacing) {
            return kc::HeroKeylineList(density, available, preferred, spacing, st->PagerState().PageCount(), true, minSmall, maxSmall);
        }, options, CarouselDefaults::singleAdvanceFlingBehavior(state), 2, modifier, std::move(content));
    }

    // --- carouselParallaxScrollEffect ------------------------------------------------------------

    namespace {
        // getEffectIntensity: from the item's aspect ratio along the axis.
        float EffectIntensity(float main, float cross) {
            const float ar = main / cross;
            if (ar >= 16.0f / 9) return 0.5f;
            if (ar >= 1) return kc::Lerp(1.0f / 3, 0.5f, 1.0f, 16.0f / 9, ar);
            if (ar >= 9.0f / 16) return kc::Lerp(0.25f, 1.0f / 3, 9.0f / 16, 1.0f, ar);
            return 0.25f;
        }
        // calculateSignedMaskProgress: how far it is past the viewport's start (above 0) or end
        // (below), of its size or the viewport's.
        float MaskProgress(float offset, float size, float viewport) {
            const float start = std::min(0.0f, viewport - size), end = std::max(0.0f, viewport - size), extent = std::min(size, viewport);
            if (offset < start) return std::clamp((start - offset) / extent, 0.0f, 1.0f);
            if (offset > end) return -std::clamp((offset - end) / extent, 0.0f, 1.0f);
            return 0;
        }
        bool Empty(ui::Size s) { return !(s.width > 0) || !(s.height > 0); }
    }

    namespace internal {
        float CalculateMainAxisOffset(int itemOffset, int itemSize, int viewportSize, int beforeContentPadding, bool reverseLayout) {
            return float(reverseLayout ? viewportSize - beforeContentPadding - itemOffset - itemSize : itemOffset + beforeContentPadding);
        }

        ui::Rect CalculateMaskRect(std::optional<ui::Offset> offset, ui::Size item, ui::Size viewport, ui::LayoutDirection direction) {
            if (!offset || Empty(item) || Empty(viewport)) return { 0, 0, item.width, item.height };
            const float x = MaskProgress(offset->x, item.width, viewport.width), y = MaskProgress(offset->y, item.height, viewport.height);
            const float insetX = std::min(item.width, viewport.width) * (1 - EffectIntensity(item.width, item.height)) * std::abs(x);
            const float insetY = std::min(item.height, viewport.height) * (1 - EffectIntensity(item.height, item.width)) * std::abs(y);
            const bool atLeft = (x > 0) == (direction == ui::LayoutDirection::Ltr);
            const float left = atLeft ? insetX : 0, top = y > 0 ? insetY : 0;
            return { left, top, std::max(left, item.width - (atLeft ? 0 : insetX)), std::max(top, item.height - (y > 0 ? 0 : insetY)) };
        }

        ui::Offset CalculateMaskTranslation(std::optional<ui::Offset> offset, ui::Size item, ui::Size viewport, ui::LayoutDirection direction) {
            if (!offset || Empty(item) || Empty(viewport)) return {};
            const float x = std::min(item.width, viewport.width) * EffectIntensity(item.width, item.height) * MaskProgress(offset->x, item.width, viewport.width);
            const float y = std::min(item.height, viewport.height) * EffectIntensity(item.height, item.width) * MaskProgress(offset->y, item.height, viewport.height);
            return { direction == ui::LayoutDirection::Ltr ? x : -x, y };
        }
    }

    namespace {
        template<typename Info>
        const auto* VisibleItem(const Info& info, int index) {
            const auto it = std::ranges::find(info.visibleItemsInfo, index, [](const auto& i) { return i.index; });
            return it == info.visibleItemsInfo.end() ? nullptr : &*it;
        }
        // Only the scroll axis: a grid doesn't say where its cross axis starts.
        template<typename Info>
        ui::Offset AlongScroll(const Info& info, int offset, int size) {
            const bool horizontal = info.orientation == foundation::Orientation::Horizontal;
            const float at = internal::CalculateMainAxisOffset(offset, size, horizontal ? info.viewportSize.width : info.viewportSize.height,
                                                               info.beforeContentPadding, info.reverseLayout);
            return horizontal ? ui::Offset{ at, 0 } : ui::Offset{ 0, at };
        }
        ui::Size Float(ui::IntSize s) { return { float(s.width), float(s.height) }; }

        class ListParallaxProvider final : public CarouselParallaxScrollEffectLayoutInfoProvider {
        public:
            explicit ListParallaxProvider(LazyListState& s) : m_State(&s) {}
            ui::Size ViewportSize() const override { return Float(m_State->LayoutInfo().viewportSize); }
            std::optional<ui::Offset> GetItemOffset(int index) const override {
                const auto& info = m_State->LayoutInfo();
                const auto* item = VisibleItem(info, index);
                return item ? std::optional(AlongScroll(info, item->offset, item->size)) : std::nullopt;
            }
        private:
            LazyListState* m_State;
        };

        class GridParallaxProvider final : public CarouselParallaxScrollEffectLayoutInfoProvider {
        public:
            explicit GridParallaxProvider(LazyGridState& s) : m_State(&s) {}
            ui::Size ViewportSize() const override { return Float(m_State->LayoutInfo().viewportSize); }
            std::optional<ui::Offset> GetItemOffset(int index) const override {
                const auto& info = m_State->LayoutInfo();
                const auto* item = VisibleItem(info, index);
                if (!item) return std::nullopt;
                const bool horizontal = info.orientation == foundation::Orientation::Horizontal;
                return AlongScroll(info, horizontal ? item->offset.x : item->offset.y, horizontal ? item->size.width : item->size.height);
            }
        private:
            LazyGridState* m_State;
        };

        struct MaskParallaxParams {
            int index;
            std::shared_ptr<CarouselParallaxScrollEffectLayoutInfoProvider> provider;
            ShapePtr shape;
            std::optional<BorderStroke> border;
            bool operator==(const MaskParallaxParams&) const = default;
        };
        struct MaskParallaxNode final : ui::ModifierNode, ui::DrawModifier {
            MaskParallaxParams params;
            foundation::BorderRenderer borderRenderer;
            explicit MaskParallaxNode(MaskParallaxParams p) : params(std::move(p)) {}
            ui::DrawModifier* AsDraw() override { return this; }
            void OnParamsChanged() { InvalidateDraw(); }
            // Hit testing stays where the item is.
            void Draw(ui::ContentDrawScope& s) override {
                const ui::Size size = s.GetSize();
                if (Empty(size)) { s.DrawContent(); return; }
                const auto offset = params.provider->GetItemOffset(params.index);
                const ui::Size viewport = params.provider->ViewportSize();
                const ui::Rect rect = internal::CalculateMaskRect(offset, size, viewport, s.Direction());
                const ui::Offset shift = internal::CalculateMaskTranslation(offset, size, viewport, s.Direction());
                gfx::Outline outline{ ui::Rect{ 0, 0, size.width, size.height } };
                if (rect.Width() > 0 && rect.Height() > 0)
                    outline = Translated(params.shape->CreateOutline({ rect.Width(), rect.Height() }, s.Direction(), s), { rect.left, rect.top });
                s.Save();
                if (const auto* r = std::get_if<ui::Rect>(&outline.value)) s.ClipRect(*r);
                else if (const auto* rr = std::get_if<gfx::RoundRect>(&outline.value)) s.ClipRoundRect(*rr);
                else s.ClipPath(std::get<gfx::Path>(outline.value));
                s.Translate(shift);
                s.DrawContent();
                s.Restore();
                if (params.border) borderRenderer.DrawBorder(s, params.border->width, params.border->brush, outline);
            }
        };
    }

    std::shared_ptr<CarouselParallaxScrollEffectLayoutInfoProvider> MakeCarouselParallaxScrollEffectLayoutInfoProvider(LazyListState& state) {
        return std::make_shared<ListParallaxProvider>(state);
    }
    std::shared_ptr<CarouselParallaxScrollEffectLayoutInfoProvider> MakeCarouselParallaxScrollEffectLayoutInfoProvider(LazyGridState& state) {
        return std::make_shared<GridParallaxProvider>(state);
    }

    ui::Modifier CarouselParallaxScrollEffect(ui::Modifier m, int index, std::shared_ptr<CarouselParallaxScrollEffectLayoutInfoProvider> provider, ShapePtr shape,
                                              std::optional<BorderStroke> border) {
        return m.With<MaskParallaxNode>(MaskParallaxParams{ index, std::move(provider), std::move(shape), std::move(border) });
    }

}
