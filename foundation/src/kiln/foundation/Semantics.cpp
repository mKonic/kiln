#include <algorithm>
#include <kiln/Function.h>
#include "kiln/foundation/Semantics.h"

#include "kiln/runtime/Composition.h"

namespace kiln::foundation {

    namespace {
        using Properties = kiln::Function<void(SemanticsConfiguration&)>;
        using PropertyBlock = rt::State<Properties, rt::NeverEqual>;
        struct SemParams {
            std::shared_ptr<PropertyBlock> properties;
            bool merge, clear;
            bool operator==(const SemParams&) const = default;
        };
        struct SemNode final : ui::ModifierNode, ui::SemanticsModifier {
            SemParams params;
            SemanticsConfiguration config;
            explicit SemNode(SemParams p) : params(std::move(p)) {}
            ui::SemanticsModifier* AsSemantics() override { return this; }
            void OnAttach() override { Refresh(); }
            void OnParamsChanged() { if (IsAttached()) Refresh(); }
            void OnObservedReadsChanged() override { if (Refresh()) InvalidateSemantics(); }
            void ApplySemantics(SemanticsConfiguration& c) override { c = config; }

            // LayoutNode.calculateSemanticsConfiguration / observeSemanticsReads. The block
            // and its state reads belong to semantics, not to the scope emitting the modifier.
            bool Refresh() {
                SemanticsConfiguration next;
                ObserveReads([&] { params.properties->Get()(next); });
                next.mergeDescendants |= params.merge;
                next.clearAndSet |= params.clear;
                const bool changed = !config.Equivalent(next);
                config = std::move(next);   // even equivalent actions can have new captures
                return changed;
            }
        };

        Modifier Make(Modifier m, Properties fn, bool merge, bool clear) {
            // A recomposition can replace the block (and hence its read set) without
            // changing any property. Only a changed configuration invalidates accessibility.
            std::shared_ptr<PropertyBlock> block;
            if (auto* c = rt::Composition::Current()) {
                auto& slot = c->Remember<std::shared_ptr<PropertyBlock>>([] { return std::shared_ptr<PropertyBlock>{}; });
                if (slot) slot->Set(std::move(fn));
                else slot = std::make_shared<PropertyBlock>(std::move(fn));
                block = slot;
            } else block = std::make_shared<PropertyBlock>(std::move(fn));
            return m.With<SemNode>(SemParams{ std::move(block), merge, clear });
        }
    }

    Modifier Semantics(Modifier m, kiln::Function<void(SemanticsConfiguration&)> p, bool merge) { return Make(std::move(m), std::move(p), merge, false); }
    Modifier ClearAndSetSemantics(Modifier m, kiln::Function<void(SemanticsConfiguration&)> p) { return Make(std::move(m), std::move(p), false, true); }

    Modifier ProgressSemantics(Modifier m, float value, float start, float end, int steps) {
        return Semantics(std::move(m), [value, start, end, steps](SemanticsConfiguration& c) {
            c.progressBarRangeInfo = ui::ProgressBarRangeInfo{ std::clamp(value, start, end), start, end, steps };
        }, true);
    }
    Modifier ProgressSemantics(Modifier m) {
        return Semantics(std::move(m), [](SemanticsConfiguration& c) { c.progressBarRangeInfo = ui::ProgressBarRangeInfo::Indeterminate(); }, true);
    }

}
