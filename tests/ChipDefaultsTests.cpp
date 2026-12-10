#include "Check.h"
#include "kiln/material3/Chip.h"

using namespace kiln::material3;
using kiln::ui::Dp;

TEST(ChipElevationFactoriesKeepTokenDefaultsAndAcceptSixOverrides) {
    using Optional = std::optional<Dp>;
    using Override = ChipElevation (*)(Optional, Optional, Optional, Optional, Optional, Optional);
    const struct {
        ChipElevation (*defaults)();
        Override customize;
        bool pressFocusHoverFollowResting;
        bool disabledFollowsResting;
    } factories[] = {
        { AssistChipDefaults::assistChipElevation, AssistChipDefaults::assistChipElevation, true, true },
        { AssistChipDefaults::elevatedAssistChipElevation, AssistChipDefaults::elevatedAssistChipElevation, false, false },
        { SuggestionChipDefaults::suggestionChipElevation, SuggestionChipDefaults::suggestionChipElevation, true, true },
        { SuggestionChipDefaults::elevatedSuggestionChipElevation, SuggestionChipDefaults::elevatedSuggestionChipElevation, false, false },
        { FilterChipDefaults::filterChipElevation, FilterChipDefaults::filterChipElevation, false, true },
        { FilterChipDefaults::elevatedFilterChipElevation, FilterChipDefaults::elevatedFilterChipElevation, false, false },
        { InputChipDefaults::inputChipElevation, InputChipDefaults::inputChipElevation, true, true },
    };
    for (const auto& f : factories) {
        const auto original = f.defaults();
        CHECK(f.customize({}, {}, {}, {}, {}, {}) == original);
        const Dp rest(12);
        const auto partial = f.customize(rest, {}, {}, {}, {}, {});
        CHECK(partial.elevation == rest);
        CHECK(partial.pressedElevation == (f.pressFocusHoverFollowResting ? rest : original.pressedElevation));
        CHECK(partial.focusedElevation == (f.pressFocusHoverFollowResting ? rest : original.focusedElevation));
        CHECK(partial.hoveredElevation == (f.pressFocusHoverFollowResting ? rest : original.hoveredElevation));
        CHECK(partial.draggedElevation == original.draggedElevation);
        CHECK(partial.disabledElevation == (f.disabledFollowsResting ? rest : original.disabledElevation));
        const ChipElevation all{ rest, Dp(11), Dp(10), Dp(9), Dp(8), Dp(0) };
        CHECK(f.customize(rest, Dp(11), Dp(10), Dp(9), Dp(8), Dp(0)) == all);
    }
}
