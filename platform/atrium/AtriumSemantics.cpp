#include "AtriumSemantics.h"

#include "kiln/ui/Semantics.h"

#include <algorithm>
#include <cmath>
#include <set>

// Compared field by field by Shown's ==.
static bool operator==(const AtRect& a, const AtRect& b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

namespace kiln::atrium {

    namespace {
        AtRole RoleOf(const ui::SemanticsConfiguration& c) {
            if (c.setText) return AT_ROLE_FIELD;
            switch (c.role) {
                case ui::Role::Button: case ui::Role::DropdownList: return AT_ROLE_BUTTON;
                case ui::Role::Checkbox: case ui::Role::Switch: case ui::Role::RadioButton: return AT_ROLE_TOGGLE;
                case ui::Role::Tab: return AT_ROLE_TAB;
                case ui::Role::Image: return AT_ROLE_ICON;
                default: break;
            }
            if (c.toggleableState) return AT_ROLE_TOGGLE;
            if (c.heading) return AT_ROLE_HEADING;
            return c.onClick ? AT_ROLE_ROW : AT_ROLE_TEXT;
        }
        std::string LabelOf(const ui::SemanticsConfiguration& c) {
            std::string out;
            for (const auto* list : { &c.contentDescription, &c.text })
                for (const auto& s : *list)
                    if (!s.empty()) out += (out.empty() ? "" : ", ") + s;
            if (out.empty() && c.hintText) out = *c.hintText;
            if (out.empty() && c.setText && c.testTag) out = *c.testTag;
            return out;
        }
    }

    bool SemanticsLayers::Update(ui::Owner& owner) {
        bool sent = false;
        std::set<int> seen;
        ui::ForEachUncoveredSemanticsNode(owner, [&](const ui::SemanticsNode& n) {
            const auto& c = n.config;
            if (n.id == -1 || c.hideFromAccessibility || c.invisibleToUser || c.linkTestMarker) return;
            const ui::Rect& box = n.boundsInRoot;
            Shown now;
            now.label = LabelOf(c);
            if (box.Width() <= 0 || box.Height() <= 0 || (now.label.empty() && !c.setText && !c.setProgress && !c.onClick)) return;
            now.frame = { box.left / m_Scale, box.top / m_Scale, box.Width() / m_Scale, box.Height() / m_Scale };
            now.role = RoleOf(c);
            if (c.password) now.value = "";
            else if (c.editableText) now.value = *c.editableText;
            else if (c.stateDescription) now.value = *c.stateDescription;
            else if (const auto& r = c.progressBarRangeInfo; r && !r->indeterminate && r->end > r->start)
                now.value = std::to_string(std::lround((r->current - r->start) / (r->end - r->start) * 100)) + "%";
            if (c.error) now.hint = *c.error;
            else if (c.onClickLabel) now.hint = *c.onClickLabel;
            if (c.selected.value_or(false)) now.traits |= AT_TRAIT_SELECTED;
            if (c.disabled) now.traits |= AT_TRAIT_DISABLED;
            if (c.setProgress) now.traits |= AT_TRAIT_ADJUSTABLE;
            if (c.toggleableState.value_or(0) == 1) now.traits |= AT_TRAIT_CHECKED;
            if (c.role == ui::Role::Image) now.traits |= AT_TRAIT_IMAGE;
            for (const auto& a : c.customActions) now.actions.push_back(a.label);
            seen.insert(n.id);
            Shown& was = m_Shown[n.id];
            const bool isNew = was.layer == 0;
            now.layer = isNew ? at_layer_create(m_Surface, m_Parent) : was.layer;
            if (now == was) return;
            if (isNew || !(now.frame == was.frame)) at_layer_frame(m_Surface, now.layer, now.frame);
            if (isNew || now.role != was.role || now.label != was.label) at_layer_label(m_Surface, now.layer, now.role, now.label.c_str());
            std::vector<const char*> actions;
            for (const auto& a : now.actions) actions.push_back(a.c_str());
            at_layer_accessibility(m_Surface, now.layer, now.value.c_str(), now.hint.c_str(), now.traits, actions.data(), actions.size());
            was = std::move(now);
            sent = true;
        });
        for (auto it = m_Shown.begin(); it != m_Shown.end();) {
            if (seen.contains(it->first)) { ++it; continue; }
            at_layer_destroy(m_Surface, it->second.layer);
            it = m_Shown.erase(it);
            sent = true;
        }
        return sent;
    }

    void SemanticsLayers::Act(ui::Owner& owner, std::uint32_t layer, std::int32_t action) {
        const auto it = std::find_if(m_Shown.begin(), m_Shown.end(), [&](const auto& s) { return s.second.layer == layer; });
        if (it == m_Shown.end()) return;
        // Taken out first: what it does may change the tree.
        std::optional<ui::SemanticsConfiguration> found;
        ui::ForEachUncoveredSemanticsNode(owner, [&](const ui::SemanticsNode& n) { if (n.id == it->first) found = n.config; });
        if (!found || found->disabled) return;
        const auto& c = *found;
        if (action >= 0) {
            if (std::size_t(action) < c.customActions.size() && c.customActions[std::size_t(action)].action) c.customActions[std::size_t(action)].action();
        } else if (action == AT_ACTION_ACTIVATE) {
            if (c.onClick) c.onClick();
            else if (c.requestFocus) c.requestFocus();
        } else if ((action == AT_ACTION_INCREMENT || action == AT_ACTION_DECREMENT) && c.setProgress && c.progressBarRangeInfo) {
            const auto& r = *c.progressBarRangeInfo;
            const float step = (r.end - r.start) / float(r.steps > 0 ? r.steps + 1 : 20);   // AccessibilityNodeInfo's 5%
            c.setProgress(std::clamp(r.current + (action == AT_ACTION_INCREMENT ? step : -step), r.start, r.end));
        } else if (action == AT_ACTION_ESCAPE && c.dismiss) c.dismiss();
    }

}
