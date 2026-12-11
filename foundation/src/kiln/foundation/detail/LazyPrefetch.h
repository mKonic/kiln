#pragma once

#include "kiln/ui/LayoutNode.h"
#include "kiln/ui/PrefetchScheduler.h"

#include <iterator>

namespace kiln::foundation::detail {

    class LazyPrefetchRequest : public ui::PrefetchRequest {
    public:
        virtual void Cancel() = 0;
        virtual void MarkAsUrgent() = 0;
    };

    struct LazyPrefetchTarget {
        using Requests = std::vector<std::shared_ptr<LazyPrefetchRequest>>;
        kiln::Function<Requests(ui::LayoutNode&, int)> collect;
        kiln::Function<int()> idealCount;
    };

    struct LazyPrefetchNode final : ui::ModifierNode {
        std::shared_ptr<const LazyPrefetchTarget> params;
        explicit LazyPrefetchNode(std::shared_ptr<const LazyPrefetchTarget> target) : params(std::move(target)) {}
        void OnParamsChanged() {}
    };

    // NestedPrefetchController: discover the nearest lazy layouts inside a precomposed slot,
    // ask each for its requests, and run those requests on the parent's remaining budget.
    class NestedLazyPrefetch {
    public:
        bool Run(ui::LayoutNode* holder, ui::PrefetchRequestScope& scope, int count, bool urgent) {
            if (m_Cancelled) return false;
            if (!m_Discovered) {
                if (scope.AvailableTimeNanos() <= 0) return true;
                if (holder) Find(*holder);
                m_Discovered = true;
            }
            for (;;) {
                for (; m_NextRequest < m_Requests.size(); ++m_NextRequest) {
                    auto request = m_Requests[m_NextRequest];
                    if (urgent) request->MarkAsUrgent();
                    const bool more = request->Execute(scope);
                    if (m_Cancelled) return false;
                    if (more) return true;
                }
                if (m_NextTarget == m_Targets.size()) return false;
                if (scope.AvailableTimeNanos() <= 0) return true;
                const auto& target = m_Targets[m_NextTarget++];
                if (!target.alive.expired() && target.source->collect) {
                    auto requests = target.source->collect(*target.node, count);
                    if (m_Cancelled) return false;
                    m_Requests.insert(m_Requests.end(), std::make_move_iterator(requests.begin()), std::make_move_iterator(requests.end()));
                }
            }
        }

        void Cancel() {
            m_Cancelled = true;
            auto requests = std::exchange(m_Requests, {});
            for (const auto& request : requests) request->Cancel();
        }

        int IdealCount() const {
            int ideal = -1;
            for (const auto& target : m_Targets) {
                if (target.alive.expired() || !target.source->idealCount) continue;
                const int count = target.source->idealCount();
                if (count >= 0) ideal = ideal < 0 ? count : std::min(ideal, count);
            }
            return ideal;
        }
        void UpdateCount(int& count) const {
            const int ideal = IdealCount();
            if (ideal >= 0) count = count < 0 ? ideal : int((3LL * count + ideal) / 4);
        }

    private:
        void Find(const ui::LayoutNode& node) {
            for (auto* child : node.Children()) {
                bool nested = false;
                for (const auto* modifier : child->ModifierNodes()) {
                    const auto* marker = dynamic_cast<const LazyPrefetchNode*>(modifier);
                    if (!marker) continue;
                    m_Targets.push_back({ marker->params, child, child->AliveToken() });
                    nested = true;
                    break;
                }
                if (!nested) Find(*child);
            }
        }

        struct Target {
            std::shared_ptr<const LazyPrefetchTarget> source;
            ui::LayoutNode* node;
            std::weak_ptr<const char> alive;
        };
        std::vector<Target> m_Targets;
        LazyPrefetchTarget::Requests m_Requests;
        std::size_t m_NextTarget = 0, m_NextRequest = 0;
        bool m_Discovered = false, m_Cancelled = false;
    };

}
