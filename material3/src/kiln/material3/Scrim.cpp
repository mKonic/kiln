#include "kiln/material3/Scrim.h"
#include <kiln/Function.h>

#include "kiln/foundation/Draw.h"
#include "kiln/foundation/Gestures.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/material3/MaterialTheme.h"
#include "kiln/material3/tokens/ScrimTokens.h"

#include <algorithm>

namespace kiln::material3 {

    using namespace foundation;

    namespace ScrimDefaults {
        ui::Color color() { return Value(tokens::ScrimTokens::ContainerColor).WithAlpha(tokens::ScrimTokens::ContainerOpacity); }
    }

    namespace {
        using OnClick = kiln::Function<void()>;
        rt::Task<> Taps(PointerInputScope& s) {
            TapCallbacks tap;
            tap.onTap = [&s](ui::Offset) { const auto click = foundation::detail::NewestOf<OnClick>(s); (*click)(); };
            co_await DetectTapGestures(s, std::move(tap));
        }
    }

    void Scrim(std::optional<std::string> contentDescription, const ui::Modifier& modifier, const ScrimOptions& o) {
        const ui::Color color = o.color.value_or(ScrimDefaults::color());
        if (!color.Specified()) return;
        ui::Modifier m = FillMax(modifier, Axis::Both);
        if (o.onClick) {
            const auto onClick = o.onClick;
            m = foundation::detail::PointerInputWithNewest(std::move(m), rt::Keys(std::string("scrim")), std::make_shared<OnClick>(onClick),
                                                           [](PointerInputScope& s) { return Taps(s); });
            m = Semantics(std::move(m), [contentDescription, onClick](ui::SemanticsConfiguration& c) {
                c.traversalIndex = 1.0f;
                if (contentDescription) c.contentDescription = { *contentDescription };
                c.onClick = [onClick] { onClick(); return true; };
            }, true);
        }
        const auto alpha = o.alpha;
        Canvas(m, [color, alpha](ui::DrawScope& d) {
            const float a = std::clamp(alpha ? alpha() : 1.0f, 0.0f, 1.0f);
            d.DrawRect(color.WithAlpha(color.Alpha() * a), {}, d.GetSize());
        });
    }

}
