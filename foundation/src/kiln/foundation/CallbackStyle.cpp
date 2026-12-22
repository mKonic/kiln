#include "kiln/foundation/CallbackStyle.h"

#include <map>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace kiln::foundation {

    namespace {
        // Properties, states and nested styles are known by their address: one for each name, for good.
        template<typename T, typename Make> T& Named(const std::string& name, Make&& make) {
            static std::mutex mutex;
            static auto& all = *new std::map<std::string, std::unique_ptr<T>>;
            const std::lock_guard lock(mutex);
            auto& one = all[name];
            if (!one) one = make();
            return *one;
        }
        template<typename T>
        StyleSlot& Property(const std::string& name, bool inherited, kiln::Function<T()> defaultValue,
                            kiln::Function<T(const T&, const T&, float)> interpolate = &DefaultStyleInterpolate<T>) {
            auto& slot = Named<StyleSlot>(name, [&] {
                return std::make_unique<StyleSlot>(inherited ? StyleLocalOf<T>(name, std::move(defaultValue), std::move(interpolate))
                                                             : StylePropertyOf<T>(name, std::move(defaultValue), std::move(interpolate)));
            });
            slot.template As<T>();   // the same name for something else is a mistake
            return slot;
        }
        const StyleStateKey<bool>& OnKey(const std::string& name) {
            return Named<StyleStateKey<bool>>(name, [] { return std::make_unique<StyleStateKey<bool>>(false); });
        }
        const StyleStateKey<float>& NumberKey(const std::string& name) {
            return Named<StyleStateKey<float>>(name, [] { return std::make_unique<StyleStateKey<float>>(0.0f); });
        }
        const NestedStyleKey& NestedKey(const std::string& name) {
            return Named<NestedStyleKey>(name, [&] { return std::make_unique<NestedStyleKey>(name); });
        }

        foundation::Fill ToFill(const StyleFill& f) { return f.brush ? foundation::Fill(*f.brush) : f.color.Specified() ? foundation::Fill(f.color) : foundation::Fill(); }
        foundation::Breadth ToBreadth(const StyleBreadth& b) {
            return b.distance.Specified() ? foundation::Breadth(b.distance) : !std::isnan(b.fraction) ? foundation::Breadth(b.fraction) : foundation::Breadth();
        }
        foundation::Shadows ToShadows(std::vector<gfx::shadow::Shadow> s) {
            return s.empty() ? foundation::Shadows() : s.size() == 1 ? foundation::Shadows(std::move(s[0])) : foundation::Shadows(std::move(s));
        }
    }

    // --- Properties -------------------------------------------------------------------------------

    const StylePropertyBase& StyleSlot::Any() const {
        return std::visit([](const auto& p) -> const StylePropertyBase& { return *p; }, m_Of);
    }

    StyleSlot& StyleNumberProperty(const std::string& name, float defaultValue, bool inherited) {
        return Property<float>(name, inherited, [defaultValue] { return defaultValue; });
    }
    StyleSlot& StyleNumberPropertyBy(const std::string& name, float defaultValue, bool inherited, kiln::Function<float(float, float, float)> interpolate) {
        kiln::Function<float(const float&, const float&, float)> lerp = &DefaultStyleInterpolate<float>;
        if (interpolate) lerp = [f = std::move(interpolate)](const float& a, const float& b, float t) { return f(a, b, t); };
        return Property<float>(name, inherited, [defaultValue] { return defaultValue; }, std::move(lerp));
    }
    StyleSlot& StyleColorProperty(const std::string& name, ui::Color defaultValue, bool inherited) {
        return Property<ui::Color>(name, inherited, [defaultValue] { return defaultValue; });
    }
    StyleSlot& StyleFillProperty(const std::string& name, bool inherited) { return Property<Fill>(name, inherited, [] { return Fill(); }); }
    StyleSlot& StyleShapeProperty(const std::string& name, bool inherited) { return Property<ShapePtr>(name, inherited, [] { return RectangleShape(); }); }
    StyleSlot& StyleShadowsProperty(const std::string& name, bool inherited) { return Property<Shadows>(name, inherited, [] { return Shadows(); }); }
    StyleSlot& StyleBreadthProperty(const std::string& name, bool inherited) { return Property<Breadth>(name, inherited, [] { return Breadth(); }); }
    StyleSlot& StyleTextProperty(const std::string& name, bool inherited) { return Property<text::TextStyle>(name, inherited, [] { return text::TextStyle(); }); }
    StyleSlot& StyleFlagProperty(const std::string& name, bool defaultValue, bool inherited) {
        return Property<bool>(name, inherited, [defaultValue] { return defaultValue; });
    }

    // --- State ------------------------------------------------------------------------------------

    bool ElementStyleState::IsOn(const std::string& custom) const { return m_S->Get(OnKey(custom)); }
    float ElementStyleState::Number(const std::string& custom) const { return m_S->Get(NumberKey(custom)); }
    void ElementStyleState::SetOn(const std::string& custom, bool on) {
        if (m_S->Get(OnKey(custom)) != on) m_S->Set(OnKey(custom), on);
    }
    void ElementStyleState::SetNumber(const std::string& custom, float value) {
        if (m_S->Get(NumberKey(custom)) != value) m_S->Set(NumberKey(custom), value);
    }
    ElementStyleState& RememberElementStyleState(std::shared_ptr<MutableInteractionSource> source, rt::Key key) {
        const rt::Keys of(source.get());
        return rt::Composition::Current()->RememberNew<ElementStyleState>(of, key, std::make_shared<MutableStyleState>(std::move(source)));
    }

    // --- Styles -----------------------------------------------------------------------------------

    void StyleValuesScope::Number(const StyleSlot& p, float v) { m_S->Provide(p.As<float>(), v); }
    void StyleValuesScope::Color(const StyleSlot& p, ui::Color v) { m_S->Provide(p.As<ui::Color>(), v); }
    void StyleValuesScope::Fill(const StyleSlot& p, const StyleFill& v) { m_S->Provide(p.As<foundation::Fill>(), ToFill(v)); }
    void StyleValuesScope::Shape(const StyleSlot& p, ShapePtr v) { m_S->Provide(p.As<ShapePtr>(), v ? std::move(v) : RectangleShape()); }
    void StyleValuesScope::Shadow(const StyleSlot& p, const gfx::shadow::Shadow& v) { m_S->Provide(p.As<foundation::Shadows>(), foundation::Shadows(v)); }
    void StyleValuesScope::Shadows(const StyleSlot& p, std::vector<gfx::shadow::Shadow> v) { m_S->Provide(p.As<foundation::Shadows>(), ToShadows(std::move(v))); }
    void StyleValuesScope::Breadth(const StyleSlot& p, const StyleBreadth& v) { m_S->Provide(p.As<foundation::Breadth>(), ToBreadth(v)); }
    void StyleValuesScope::Text(const StyleSlot& p, const text::TextStyle& v) { m_S->Provide(p.As<text::TextStyle>(), v); }
    void StyleValuesScope::Flag(const StyleSlot& p, bool v) { m_S->Provide(p.As<bool>(), v); }
    void StyleValuesScope::On(const std::string& custom, const kiln::Function<void()>& block) { State(*m_S, OnKey(custom), block); }
    float StyleValuesScope::StateNumber(const std::string& custom) const { return m_S->State().Get(NumberKey(custom)); }
    void StyleValuesScope::AnimateThereAndBack(const kiln::Function<void()>& block, anim::SpecPtr there, anim::SpecPtr back) {
        const auto& spring = AnimateStyleScope::DefaultSpec();
        m_S->Animate(there ? there : spring, back ? back : spring, block);
    }
    void StyleValuesScope::ProvideNested(const std::string& name, const StylePtr& style) {
        m_S->ProvideNestedStyle(NestedKey(name), style ? *style : CommonStyle());
    }
    void StyleValuesScope::ApplyNested(const std::string& name) { m_S->ApplyNestedStyle(NestedKey(name)); }

    StylePtr StyleOf(kiln::Function<void(StyleValuesScope&)> block) {
        if (!block) return std::make_shared<const CommonStyle>();
        return std::make_shared<const CommonStyle>([f = std::move(block)](CommonStyleScope& s) { StyleValuesScope v(s); f(v); });
    }
    StylePtr StyleThen(const StylePtr& style, const StylePtr& next) {
        if (!style) return next;
        if (!next) return style;
        return std::make_shared<const CommonStyle>(style->Then(*next));
    }

    bool ResolvedStyle::Has(const StyleSlot& p) const { return m_R->Resolve([&](const StyleResolverScope& s) { return s.IsSet(p.Any()); }); }
    StyleFill ResolvedStyle::Fill(const StyleSlot& p) const {
        const auto f = Read<foundation::Fill>(p);
        StyleFill out;
        if (f.kind == foundation::Fill::Kind::Color) out.color = f.color;
        if (f.kind == foundation::Fill::Kind::Brush) out.brush = f.brush;
        return out;
    }
    int ResolvedStyle::ShadowCount(const StyleSlot& p) const { return int(Read<foundation::Shadows>(p).shadows.size()); }
    gfx::shadow::Shadow ResolvedStyle::Shadow(const StyleSlot& p, int index) const {
        const auto all = Read<foundation::Shadows>(p).shadows;
        if (index < 0 || std::size_t(index) >= all.size()) throw std::out_of_range("The style property \"" + p.Name() + "\" has no such shadow");
        return all[std::size_t(index)];
    }
    StyleBreadth ResolvedStyle::Breadth(const StyleSlot& p) const {
        const auto b = Read<foundation::Breadth>(p);
        StyleBreadth out;
        if (b.IsDistance()) out.distance = b.distance;
        if (b.IsFraction()) out.fraction = b.fraction;
        return out;
    }

    ResolvedStyle& RememberResolvedStyle(const StylePtr& style, rt::Key key) {
        auto& kept = rt::Composition::Current()->RememberNew<ResolvedStyle>({}, key, std::make_shared<StyleResolver>(CommonStyle()));
        kept.Get()->SetStyle(style ? *style : CommonStyle());
        return kept;
    }
    ResolvedStyle& RememberResolvedStyle(const StylePtr& style, ElementStyleState& state, rt::Key key) {
        auto& kept = rt::Composition::Current()->RememberNew<ResolvedStyle>(rt::Keys(&state), key, std::make_shared<StyleResolver>(CommonStyle(), state.Get()));
        kept.Get()->SetStyle(style ? *style : CommonStyle());
        return kept;
    }
    Modifier StyledBy(Modifier m, ResolvedStyle& style) { return StyleResolverMod(std::move(m), style.Get()); }

    // --- Using the values ---------------------------------------------------------------------------

    void BoundsScope::Width(const StyleBreadth& v) { m_S->width = ToBreadth(v); }
    void BoundsScope::Height(const StyleBreadth& v) { m_S->height = ToBreadth(v); }
    Modifier PlacementBy(Modifier m, kiln::Function<void(BoundsScope&)> block) {
        return Placement(std::move(m), [f = std::move(block)](PlacementModifierScope& s) { BoundsScope p(s); f(p); });
    }

    void LookScope::Background(const StyleFill& v) { m_S->background = ToFill(v); }
    void LookScope::Foreground(const StyleFill& v) { m_S->foreground = ToFill(v); }
    void LookScope::Border(ui::Dp width, const StyleFill& v) {
        m_S->borderWidth = width;
        m_S->border = ToFill(v);
    }
    namespace {
        void Add(foundation::Shadows& to, const gfx::shadow::Shadow& v) {
            auto all = to.shadows;
            all.push_back(v);
            to = ToShadows(std::move(all));
        }
    }
    void LookScope::DropShadow(const gfx::shadow::Shadow& v) { Add(m_S->dropShadow, v); }
    void LookScope::InnerShadow(const gfx::shadow::Shadow& v) { Add(m_S->innerShadow, v); }
    void LookScope::DropShadows(const ResolvedStyle& style, const StyleSlot& p) {
        for (int i = 0, n = style.ShadowCount(p); i < n; ++i) DropShadow(style.Shadow(p, i));
    }
    void LookScope::InnerShadows(const ResolvedStyle& style, const StyleSlot& p) {
        for (int i = 0, n = style.ShadowCount(p); i < n; ++i) InnerShadow(style.Shadow(p, i));
    }
    Modifier AppearanceBy(Modifier m, kiln::Function<void(LookScope&)> block) {
        return Appearance(std::move(m), [f = std::move(block)](AppearanceScope& s) { LookScope l(s); f(l); });
    }

}
