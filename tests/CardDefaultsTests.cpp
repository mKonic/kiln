#include "Check.h"
#include "kiln/material3/Card.h"
#include "kiln/material3/MaterialTheme.h"
#include "kiln/runtime/Composition.h"

using namespace kiln::material3;
using kiln::ui::Color;
using kiln::ui::Dp;

TEST(CardElevationFactoriesKeepTokenDefaultsAndAcceptSixOverrides) {
    using Optional = std::optional<Dp>;
    using Override = CardElevation (*)(Optional, Optional, Optional, Optional, Optional, Optional);
    const struct {
        CardElevation (*defaults)();
        Override customize;
        bool outlined;
    } factories[] = {
        { CardDefaults::cardElevation, CardDefaults::cardElevation, false },
        { CardDefaults::elevatedCardElevation, CardDefaults::elevatedCardElevation, false },
        { CardDefaults::outlinedCardElevation, CardDefaults::outlinedCardElevation, true },
    };
    for (const auto& f : factories) {
        const auto original = f.defaults();
        CHECK(f.customize({}, {}, {}, {}, {}, {}) == original);
        const Dp rest(12);
        const auto partial = f.customize(rest, {}, {}, {}, {}, {});
        CHECK(partial.defaultElevation == rest);
        CHECK(partial.pressedElevation == (f.outlined ? rest : original.pressedElevation));
        CHECK(partial.focusedElevation == (f.outlined ? rest : original.focusedElevation));
        CHECK(partial.hoveredElevation == (f.outlined ? rest : original.hoveredElevation));
        CHECK(partial.draggedElevation == original.draggedElevation);
        CHECK(partial.disabledElevation == original.disabledElevation);
        const CardElevation all{ rest, Dp(11), Dp(10), Dp(9), Dp(8), Dp(0) };
        CHECK(f.customize(rest, Dp(11), Dp(10), Dp(9), Dp(8), Dp(0)) == all);
    }
}

TEST(OutlinedCardColorDefaultsDeriveDisabledContentFromContainer) {
    kiln::ui::Owner owner;
    kiln::rt::Composition composition(owner.Root(), kiln::rt::Dispatcher::Main());
    composition.SetContent([] {
        MaterialTheme([] {
            const auto& theme = MaterialTheme::colorScheme();
            const Color customContent(0xffc02471u);
            const auto filled = CardDefaults::cardColors(theme.primary, customContent);
            const auto elevated = CardDefaults::elevatedCardColors(theme.primary, customContent);
            const auto outlined = CardDefaults::outlinedCardColors(theme.primary, customContent);
            CHECK(filled.contentColor == customContent && filled.disabledContentColor == customContent.WithAlpha(0.38f));
            CHECK(elevated.contentColor == customContent && elevated.disabledContentColor == customContent.WithAlpha(0.38f));
            CHECK(outlined.contentColor == customContent && outlined.disabledContentColor == theme.onPrimary.WithAlpha(0.38f));
        });
    });
    composition.Recompose();
}
