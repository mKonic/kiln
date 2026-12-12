#include "kiln/ui/TestMode.h"
#include "kiln/ui/LayoutNode.h"

namespace kiln::ui {
    const std::shared_ptr<TestMode> TestMode::Default = std::make_shared<TestMode>();
    const std::shared_ptr<TestMode> TestMode::Disabled = std::make_shared<TestMode>();

    std::shared_ptr<const rt::EffectContext> TestMode::ContextOf(const ModifierNode& node) {
        if (!node.IsAttached()) throw std::logic_error("Cannot read TestMode because the modifier node is not currently attached");
        return rt::Composition::EffectContextOf(node.Owner()->ContentScope());
    }
}
