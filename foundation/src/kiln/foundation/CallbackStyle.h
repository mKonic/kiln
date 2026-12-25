#pragma once

// Styles for languages without C++'s templates (the C API, kiln++ and Rust): properties, custom
// states and nested styles go by name, and a property says what it holds. C++ design systems use
// kiln/foundation/style.
//
//   a style           a block that gives properties their values, some only while pressed, hovered ...
//   a resolved style  the values an element has at the moment, animated where the style says so

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/style/Style.h"
#include "kiln/foundation/style/StyleModifiers.h"
#include "kiln/foundation/style/StyleResolver.h"
#include "kiln/graphics/shadow/Shadow.h"
#include "kiln/text/TextStyle.h"

#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace kiln::foundation {

    // A colour or a gradient; neither: nothing.
    struct StyleFill {
        ui::Color color = ui::Color::Unspecified();
        std::optional<gfx::Brush> brush;
    };
    // A width or height: a distance, or a part of the space there is; neither: up to the element.
    struct StyleBreadth {
        ui::Dp distance = ui::Dp::Unspecified();
        float fraction = NAN;
    };

    // --- Properties -------------------------------------------------------------------------------

    // One thing a style decides. The functions below make it the first time and give the same one for the
    // same name after that, so an app can call them wherever it needs the property. inherited: the
    // elements below have the value too, until one has its own.
    class StyleSlot : public LongLived {
    public:
        using Of = std::variant<StylePropertyRef<float>, StylePropertyRef<ui::Color>, StylePropertyRef<Fill>, StylePropertyRef<ShapePtr>,
                                StylePropertyRef<Shadows>, StylePropertyRef<Breadth>, StylePropertyRef<text::TextStyle>, StylePropertyRef<bool>>;
        KILN_INTERNAL explicit StyleSlot(Of of) : m_Of(std::move(of)) {}
        KILN_INTERNAL const StylePropertyBase& Any() const;
        // Throws when the property holds something else.
        template<typename T> KILN_INTERNAL const StylePropertyRef<T>& As() const {
            if (const auto* p = std::get_if<StylePropertyRef<T>>(&m_Of)) return *p;
            throw std::logic_error("The style property \"" + Name() + "\" holds something else");
        }
        std::string Name() const { return Any().Name(); }
        bool IsInherited() const { return Any().IsLocal(); }
    private:
        Of m_Of;
    };
    // Distances in dp, sizes of text in sp, alpha ...
    StyleSlot& StyleNumberProperty(const std::string& name, float defaultValue = 0, bool inherited = false);
    // interpolate: the values between two, when it animates.
    StyleSlot& StyleNumberPropertyBy(const std::string& name, float defaultValue, bool inherited,
                                     kiln::Function<float(float from, float to, float fraction)> interpolate);
    StyleSlot& StyleColorProperty(const std::string& name, ui::Color defaultValue = ui::Color::Unspecified(), bool inherited = false);
    StyleSlot& StyleFillProperty(const std::string& name, bool inherited = false);
    StyleSlot& StyleShapeProperty(const std::string& name, bool inherited = false);     // a rectangle until set
    StyleSlot& StyleShadowsProperty(const std::string& name, bool inherited = false);
    StyleSlot& StyleBreadthProperty(const std::string& name, bool inherited = false);
    StyleSlot& StyleTextProperty(const std::string& name, bool inherited = false);
    StyleSlot& StyleFlagProperty(const std::string& name, bool defaultValue = false, bool inherited = false);

    // --- The state of an element -------------------------------------------------------------------

    // What a style may ask about its element. Pressed, hovered, focused and dragged follow the interaction
    // source;
    // the rest is the element's to set. Custom states go by name, and are false or 0 until set.
    class ElementStyleState : public LongLived {
    public:
        KILN_INTERNAL explicit ElementStyleState(std::shared_ptr<MutableStyleState> s) : m_S(std::move(s)) {}
        KILN_INTERNAL const std::shared_ptr<MutableStyleState>& Get() const { return m_S; }
        bool IsPressed() const { return m_S->IsPressed(); }
        bool IsHovered() const { return m_S->IsHovered(); }
        bool IsFocused() const { return m_S->IsFocused(); }
        bool IsDragged() const { return m_S->IsDragged(); }
        bool IsSelected() const { return m_S->IsSelected(); }
        bool IsEnabled() const { return m_S->IsEnabled(); }
        ui::ToggleableState Toggle() const { return m_S->TriStateToggle(); }
        bool IsOn(const std::string& custom) const;
        float Number(const std::string& custom) const;
        void SetPressed(bool v) { m_S->SetPressed(v); }
        void SetHovered(bool v) { m_S->SetHovered(v); }
        void SetFocused(bool v) { m_S->SetFocused(v); }
        void SetDragged(bool v) { m_S->SetDragged(v); }
        void SetSelected(bool v) { m_S->SetSelected(v); }
        void SetEnabled(bool v) { m_S->SetEnabled(v); }
        void SetChecked(bool v) { m_S->SetChecked(v); }
        void SetToggle(ui::ToggleableState v) { m_S->SetTriStateToggle(v); }
        void SetOn(const std::string& custom, bool on);
        void SetNumber(const std::string& custom, float value);
    private:
        std::shared_ptr<MutableStyleState> m_S;
    };
    ElementStyleState& RememberElementStyleState(std::shared_ptr<MutableInteractionSource> interactionSource = nullptr, rt::Key key = {});

    // --- Styles -----------------------------------------------------------------------------------

    using StylePtr = std::shared_ptr<const CommonStyle>;

    // Gives values, in a style's block and only there. The blocks in it run right away, or not at all.
    // It runs again when a state it read has changed.
    class StyleValuesScope {
    public:
        KILN_INTERNAL explicit StyleValuesScope(CommonStyleScope& s) : m_S(&s) {}
        void Number(const StyleSlot& property, float value);
        void Color(const StyleSlot& property, ui::Color value);
        void Fill(const StyleSlot& property, const StyleFill& value);
        void Shape(const StyleSlot& property, ShapePtr value);
        void Shadow(const StyleSlot& property, const gfx::shadow::Shadow& value);
        void Shadows(const StyleSlot& property, std::vector<gfx::shadow::Shadow> value);   // drawn together
        void Breadth(const StyleSlot& property, const StyleBreadth& value);
        void Text(const StyleSlot& property, const text::TextStyle& value);
        void Flag(const StyleSlot& property, bool value);

        // Only while the element is so; what is given there wins over what is given outside.
        void Pressed(const kiln::Function<void()>& block) { foundation::Pressed(*m_S, block); }
        void Hovered(const kiln::Function<void()>& block) { foundation::Hovered(*m_S, block); }
        void Focused(const kiln::Function<void()>& block) { foundation::Focused(*m_S, block); }
        void Dragged(const kiln::Function<void()>& block) { foundation::Dragged(*m_S, block); }
        void Selected(const kiln::Function<void()>& block) { foundation::Selected(*m_S, block); }
        void Disabled(const kiln::Function<void()>& block) { foundation::Disabled(*m_S, block); }
        void Checked(const kiln::Function<void()>& block) { foundation::Checked(*m_S, block); }
        void Indeterminate(const kiln::Function<void()>& block) { foundation::TriStateToggleIndeterminate(*m_S, block); }
        void Unchecked(const kiln::Function<void()>& block) { foundation::TriStateToggleOff(*m_S, block); }
        // A custom state that is on.
        void On(const std::string& custom, const kiln::Function<void()>& block);
        float StateNumber(const std::string& custom) const;

        // What is given there moves to its new values, and back when it is no longer given. No spec: a spring.
        void Animate(const kiln::Function<void()>& block, anim::SpecPtr spec = nullptr) { AnimateThereAndBack(block, spec, spec); }
        void AnimateThereAndBack(const kiln::Function<void()>& block, anim::SpecPtr there, anim::SpecPtr back);
        // What is given there wins over what was given before, states included.
        void Layer(const kiln::Function<void()>& block) { m_S->StyleLayer(block); }
        // Another style, here.
        void Apply(const StylePtr& style) { if (style) style->Apply(*m_S); }
        // A style for the elements below that ask for it, in this element's state.
        void ProvideNested(const std::string& name, const StylePtr& style);
        void ApplyNested(const std::string& name);
        float Density() const { return m_S->GetDensity().density; }
    private:
        CommonStyleScope* m_S;
    };
    StylePtr StyleOf(kiln::Function<void(StyleValuesScope&)> block);
    // Both: where both give a value, `next` wins.
    StylePtr StyleThen(const StylePtr& style, const StylePtr& next);

    // The values of the element that has StyledBy; read them in what measures and draws it, as Placement
    // and Appearance do, or in what is composed later. Observed.
    class ResolvedStyle : public LongLived {
    public:
        KILN_INTERNAL explicit ResolvedStyle(std::shared_ptr<StyleResolver> r) : m_R(std::move(r)) {}
        KILN_INTERNAL const std::shared_ptr<StyleResolver>& Get() const { return m_R; }
        // A style gives it a value; inherited ones count. Without: the default.
        bool Has(const StyleSlot& property) const;
        float Number(const StyleSlot& property) const { return Read<float>(property); }
        ui::Color Color(const StyleSlot& property) const { return Read<ui::Color>(property); }
        StyleFill Fill(const StyleSlot& property) const;
        ShapePtr Shape(const StyleSlot& property) const { return Read<ShapePtr>(property); }
        int ShadowCount(const StyleSlot& property) const;
        gfx::shadow::Shadow Shadow(const StyleSlot& property, int index = 0) const;
        StyleBreadth Breadth(const StyleSlot& property) const;
        text::TextStyle Text(const StyleSlot& property) const { return Read<text::TextStyle>(property); }
        bool Flag(const StyleSlot& property) const { return Read<bool>(property); }
    private:
        template<typename T> T Read(const StyleSlot& property) const {
            const auto& of = property.As<T>();
            return m_R->Resolve([&](const StyleResolverScope& s) { return s.Value(of); });
        }
        std::shared_ptr<StyleResolver> m_R;
    };
    ResolvedStyle& RememberResolvedStyle(const StylePtr& style, rt::Key key = {});
    // state: whose pressed, hovered ... the style follows.
    ResolvedStyle& RememberResolvedStyle(const StylePtr& style, ElementStyleState& state, rt::Key key = {});
    // The element whose style it is.
    Modifier StyledBy(Modifier m, ResolvedStyle& style);

    // --- Using the values ---------------------------------------------------------------------------

    // Where an element is and how large, decided while it is measured.
    class BoundsScope {
    public:
        KILN_INTERNAL explicit BoundsScope(PlacementModifierScope& s) : m_S(&s) {}
        // From the sides; one of a pair holds the element to that side.
        void Left(ui::Dp v) { m_S->left = v; }
        void Right(ui::Dp v) { m_S->right = v; }
        void Top(ui::Dp v) { m_S->top = v; }
        void Bottom(ui::Dp v) { m_S->bottom = v; }
        void MinWidth(ui::Dp v) { m_S->minWidth = v; }
        void MaxWidth(ui::Dp v) { m_S->maxWidth = v; }
        void MinHeight(ui::Dp v) { m_S->minHeight = v; }
        void MaxHeight(ui::Dp v) { m_S->maxHeight = v; }
        void Width(const StyleBreadth& v);
        void Height(const StyleBreadth& v);
    private:
        PlacementModifierScope* m_S;
    };
    Modifier PlacementBy(Modifier m, kiln::Function<void(BoundsScope&)> block);

    // How an element looks, decided while it is drawn.
    class LookScope {
    public:
        KILN_INTERNAL explicit LookScope(AppearanceScope& s) : m_S(&s) {}
        void Shape(ShapePtr v) { m_S->shape = std::move(v); }
        void Background(const StyleFill& v);
        void Foreground(const StyleFill& v);        // over the content
        void Border(ui::Dp width, const StyleFill& v);
        void DropShadow(const gfx::shadow::Shadow& v);      // one more
        void InnerShadow(const gfx::shadow::Shadow& v);
        // The shadows a property has.
        void DropShadows(const ResolvedStyle& style, const StyleSlot& property);
        void InnerShadows(const ResolvedStyle& style, const StyleSlot& property);
    private:
        AppearanceScope* m_S;
    };
    Modifier AppearanceBy(Modifier m, kiln::Function<void(LookScope&)> block);

}
