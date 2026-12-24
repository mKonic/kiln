#include "kiln/ui/LayoutNode.h"
#include "kiln/ui/Locals.h"
#include <kiln/Function.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace kiln::ui {

    // Hit test (NodeCoordinator.hitTest, HitTestResult): each pointer modifier is tested against
    // the coordinator it sits in (the bounds of the layout modifier after it, through the layers
    // before it). Children go topmost first, and the first one hit directly wins. A modifier the
    // point is outside of joins the path only when something inside it is hit and it intercepts
    // that. For touch, a modifier smaller than the minimum touch target also counts within the
    // expanded area, inside a parent that is hit directly too; of several, the nearest one does.
    namespace {
        using Mat3 = LayoutNode::Mat3;
        constexpr Mat3 kIdentity3{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        // Root -> local through a (projective) local -> root matrix; false behind the camera.
        bool ToLocal(const Mat3& m, Offset p, Offset& out) {
            const double a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7], i = m[8];
            const double A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
            const double det = a * A + b * B + c * C;
            if (std::abs(det) < 1e-12) return false;
            const double inv[9] = { A / det, -(b * i - c * h) / det, (b * f - c * e) / det,
                                    B / det, (a * i - c * g) / det, -(a * f - c * d) / det,
                                    C / det, -(a * h - b * g) / det, (a * e - b * d) / det };
            const double w = inv[6] * p.x + inv[7] * p.y + inv[8];
            if (w <= 1e-9) return false;
            out = { float((inv[0] * p.x + inv[1] * p.y + inv[2]) / w), float((inv[3] * p.x + inv[4] * p.y + inv[5]) / w) };
            return true;
        }
        struct LocalMap {
            Mat3 m = kIdentity3;
            Offset operator()(Offset p) const { Offset o; return ToLocal(m, p, o) ? o : Offset{ INFINITY, INFINITY }; }
        };
    }

    // HitTestResult.kt: the path being built, each entry with how it was hit.
    struct Owner::HitTestResult {
        // DistanceAndFlags: below 0 is a direct hit; the lower one wins. `inLayer`: not outside a
        // clip and only within its minimum touch target.
        struct Distance {
            float value = INFINITY;
            bool inLayer = false, expanded = false;
            bool operator<(const Distance& o) const {
                if (inLayer != o.inLayer) return inLayer;
                if (std::min(value, o.value) >= 0 && expanded != o.expanded) return expanded;
                return value < o.value;
            }
        };
        std::vector<HitEntry> values;
        std::vector<Distance> distances;
        int depth = -1;

        int Last() const { return int(values.size()) - 1; }
        void Remove(int from, int to) {
            if (from >= to) return;
            values.erase(values.begin() + from, values.begin() + to);
            distances.erase(distances.begin() + from, distances.begin() + to);
        }
        Distance Best() const {
            Distance best;
            for (int i = depth + 1; i <= Last(); ++i) {
                if (distances[std::size_t(i)] < best) best = distances[std::size_t(i)];
                if (best.value < 0 && best.inLayer) break;
            }
            return best;
        }
        bool HasHit() const { const Distance d = Best(); return d.value < 0 && d.inLayer && !d.expanded; }
        void AcceptHits() { depth = Last(); }
        bool Better(float distance, bool inLayer) const { return depth == Last() || Distance{ distance, inLayer } < Best(); }

        template <class F> void Hit(const HitEntry& e, Distance d, F&& inside) {
            const int start = depth;
            Remove(depth + 1, int(values.size()));
            ++depth;
            values.push_back(e);
            distances.push_back(d);
            inside();
            depth = start;
        }
        // hitExpandedTouchBounds: shares the pointer with a sibling hit the same way.
        template <class F> void HitExpanded(const HitEntry& e, bool inLayer, F&& inside) {
            const Distance d{ 0, inLayer, true };
            if (depth == Last()) return Hit(e, d, inside);
            const Distance previous = Best();
            const int start = depth;
            if (previous.expanded) {
                depth = Last();
                Hit(e, d, inside);
                if (Best().value < 0) Remove(start + 1, depth + 1);
                depth = start;
            } else if (previous.value > 0) Hit(e, d, inside);
        }
        // speculativeHit: stays only when something inside is hit, and better than what was.
        template <class F> void Speculative(const HitEntry& e, Distance d, F&& inside) {
            if (depth == Last()) {
                Hit(e, d, inside);
                if (depth + 1 == Last() || Best().expanded) Remove(depth + 1, depth + 2);
                return;
            }
            const Distance previous = Best();
            const int start = depth;
            depth = Last();
            Hit(e, d, inside);
            const Distance now = Best();
            if (depth + 1 < Last() && now < previous) Remove(start + 1, now.expanded ? depth + 2 : depth + 1);
            else Remove(depth + 1, int(values.size()));
            depth = start;
        }
    };

    namespace {
        // shouldSharePointerInputWithSiblings: any pointer input modifier of the node shares.
        bool SharesWithSiblings(const LayoutNode& n, const LayoutNode::Mat3& parentInner) {
            std::vector<LayoutNode::HitStep> steps;
            LayoutNode::Mat3 inner;
            n.HitSteps(parentInner, steps, inner);
            for (const LayoutNode::HitStep& s : steps)
                if (s.mod && s.mod->SharePointerInputWithSiblings()) return true;
            return false;
        }
    }

    void Owner::HitTest(LayoutNode& n, const Mat3& parentInner, Offset p, PointerType type, HitTestResult& result, bool inLayer) {
        if (!n.IsPlaced() && &n != m_Root.get()) return;
        if (n.IsUserInteractionDisabled()) return;
        std::vector<LayoutNode::HitStep> steps;
        Mat3 inner;
        n.HitSteps(parentInner, steps, inner);
        const float minimum = m_Density.ToPx(m_Config.minimumTouchTargetSize);
        // distanceInMinimumTouchTarget (squared); infinite: a miss.
        const auto distanceTo = [&](Size size, Offset at) {
            if (type != PointerType::Touch || (size.width >= minimum && size.height >= minimum)) return INFINITY;
            const float dx = std::max({ 0.0f, -at.x, at.x - size.width }), dy = std::max({ 0.0f, -at.y, at.y - size.height });
            const float padX = std::max(0.0f, (minimum - size.width) / 2), padY = std::max(0.0f, (minimum - size.height) / 2);
            return dx <= padX && dy <= padY ? dx * dx + dy * dy : INFINITY;
        };
        const auto children = [&](bool within) {
            // siblingHits, in reverse draw order (zIndex, then placement order). A hit child whose
            // pointer input shares with siblings lets the ones under it be hit too.
            const int depth = result.depth;
            const std::vector<LayoutNode*> order = n.ZSortedChildren();
            for (auto it = order.rbegin(); it != order.rend(); ++it) {
                HitTest(**it, inner, p, type, result, within);
                if (!result.HasHit()) continue;
                if (!SharesWithSiblings(**it, inner)) break;
                result.AcceptHits();
            }
            result.depth = depth;
        };
        // `clipped`: the clip just missed, and by how much; its coordinator's own modifiers count
        // as that near, wherever the point is in them.
        struct Clipped { const LayoutNode::HitStep* step; float distance; };
        const auto test = [&](const auto& self, std::size_t i, bool within, std::optional<Clipped> clipped) -> void {
            if (i == steps.size()) return children(within);
            const LayoutNode::HitStep& step = steps[i];
            Offset at;
            if (!ToLocal(step.toRoot, p, at)) return;
            const bool inBounds = Rect{ 0, 0, step.size.width, step.size.height }.Contains(at);
            const float distance = distanceTo(step.size, at);
            if (!step.mod) {
                // A clipping layer hides the rest of the chain and the children outside it, except
                // what is too small to touch.
                if (inBounds && (!step.clip || step.clip->LayerClipContains(step.size, at, m_Direction, m_Density))) self(self, i + 1, within, std::nullopt);
                else if (std::isfinite(distance) && result.Better(distance, false)) self(self, i + 1, false, Clipped{ &step, distance });
                return;
            }
            const HitEntry entry{ &n, step.mod };
            const auto next = [&] { self(self, i + 1, within, clipped); };
            if (clipped && clipped->step->toRoot == step.toRoot && clipped->step->size == step.size)
                return result.Hit(entry, { clipped->distance, false }, next);
            if (inBounds) return result.Hit(entry, { -1, within }, next);
            if (type == PointerType::Stylus || type == PointerType::Eraser)
                if (const auto e = step.mod->TouchBoundsExpansion(m_Density, m_Direction))
                    if (at.x >= -(*e)[0] && at.x < step.size.width + (*e)[2] && at.y >= -(*e)[1] && at.y < step.size.height + (*e)[3])
                        return result.HitExpanded(entry, within, next);
            if (std::isfinite(distance) && result.Better(distance, within)) return result.Hit(entry, { distance, within }, next);
            if (step.mod->InterceptOutOfBoundsChildEvents()) return result.Speculative(entry, { distance, within }, next);
            next();
        };
        test(test, 0, inLayer, std::nullopt);
    }

    namespace {
        // A modifier's event space: its coordinator's local coordinates and size.
        LocalMap SpaceOf(const LayoutNode& node, const PointerInputModifier* mod, IntSize& size) {
            LocalMap map;
            Size s;
            if (node.PointerSpace(mod, map.m, s)) { size = { int(s.width), int(s.height) }; return map; }
            size = node.Size();
            const gfx::Matrix l = node.LocalToRoot();
            map.m = { l.a, l.c, l.e, l.b, l.d, l.f, 0, 0, 1 };
            return map;
        }
    }

    // The window's layers top down (see Popup.h): a pointer inside a popup reaches only that
    // popup; outside, a press asks it to dismiss (dismissOnClickOutside), a focusable popup keeps
    // the pointer from everything under it (it is touch modal), and a non-focusable one lets it
    // through (ACTION_OUTSIDE). Dismissals run after the hit test, the topmost first.
    std::vector<Owner::HitEntry> Owner::HitTestWindow(Offset p, PointerType type, bool press) {
        HitTestResult result;
        std::vector<kiln::Function<void()>> dismissals;
        bool blocked = false;
        for (auto it = m_Popups.rbegin(); it != m_Popups.rend(); ++it) {
            PopupLayer& l = **it;
            if (!l.node || !l.bounds) continue;
            const IntRect& b = *l.bounds;
            if (p.x >= b.left && p.x < b.right && p.y >= b.top && p.y < b.bottom) {
                HitTest(*l.node, kIdentity3, p, type, result, true);
                blocked = true;
                break;
            }
            if (press && l.properties.dismissOnClickOutside && l.onDismissRequest) dismissals.push_back(l.onDismissRequest);
            if (l.properties.focusable) { blocked = true; break; }
        }
        if (!blocked) HitTest(*m_ContentRoot, kIdentity3, p, type, result, true);
        for (auto& d : dismissals) d();
        return std::move(result.values);
    }

    void Owner::ProcessPointer(const RawPointerEvent& raw) {
        // PointerInputEventProcessor ignores reentrant events (including cancel). A callback
        // must not replace the hit paths or previous samples of the event being dispatched.
        if (m_ProcessingPointer) return;
        m_ProcessingPointer = true;
        struct Finish { bool& flag; ~Finish() { flag = false; } } finish{m_ProcessingPointer};
        if (raw.cancel) {
            std::unordered_set<PointerInputModifier*> seen;
            for (auto& [id, t] : m_Pointers)
                for (auto& e : t.path)
                    if (seen.insert(e.mod).second) e.mod->OnCancelPointerInput();
            m_Pointers.clear();
            return;
        }
        // AndroidComposeView: windowInfo.keyboardModifiers from every motion event.
        GlobalKeyboardModifiers().Set({ raw.metaState });

        // Hover (a mouse or stylus that is not pressed) is hit-tested on every event: handlers that
        // left the path get Exit, new ones Enter (HitPathTracker / PointerInputEventProcessor).
        std::vector<std::pair<HitEntry, std::int64_t>> exited;
        std::unordered_set<PointerInputModifier*> entered;
        for (const RawPointer& rp : raw.pointers) {
            auto it = m_Pointers.find(rp.id);
            const bool wasDown = it != m_Pointers.end() && it->second.pressed;
            if (rp.type == PointerType::Touch || rp.down || wasDown || it == m_Pointers.end()) continue;
            std::vector<HitEntry> path;
            if (raw.type != PointerEventType::Exit) path = HitTestWindow(rp.position, rp.type, false);
            auto has = [](const std::vector<HitEntry>& v, const HitEntry& e) {
                return std::any_of(v.begin(), v.end(), [&](const HitEntry& x) { return x.mod == e.mod; });
            };
            for (const HitEntry& e : it->second.path) if (!has(path, e)) exited.push_back({ e, rp.id });
            for (const HitEntry& e : path) if (!has(it->second.path, e)) entered.insert(e.mod);
            it->second.path = std::move(path);
        }

        // New presses (and hovering mice without a path) are hit-tested.
        for (const RawPointer& rp : raw.pointers) {
            auto it = m_Pointers.find(rp.id);
            const bool wasDown = it != m_Pointers.end() && it->second.pressed;
            if ((rp.down && !wasDown) || it == m_Pointers.end()) {
                const bool fresh = it == m_Pointers.end();
                std::vector<HitEntry> path = HitTestWindow(rp.position, rp.type, rp.down && !wasDown);
                Tracked& t = m_Pointers[rp.id];
                // A new pointer's previous position is its current one (no movement on the down).
                if (fresh || (rp.down && !wasDown)) {
                    t.position = rp.position;
                    t.windowOriginOnScreen = raw.windowOriginOnScreen;
                    t.uptime = raw.uptimeMillis;
                }
                t.path = std::move(path);
                t.type = rp.type;
                if (fresh && !rp.down && rp.type != PointerType::Touch)
                    for (const HitEntry& e : t.path) entered.insert(e.mod);
            }
        }

        // Compose's PointerInputChangeEventProducer stores the old sample on screen, then
        // projects it into the current window. The node transform below uses current geometry.
        auto previousInWindow = [&](const Tracked& t) {
            return t.position + (t.windowOriginOnScreen - raw.windowOriginOnScreen);
        };

        // Exit to the handlers the hover left (all three passes, that handler alone).
        for (const auto& [entry, id] : exited) {
            if (!entry.node->GetOwner()) continue;   // detached meanwhile
            PointerEvent ev;
            ev.type = PointerEventType::Exit;
            ev.buttons = raw.buttons;
            ev.keyboardModifiers = { raw.metaState };
            const Tracked& t = m_Pointers[id];
            IntSize size;
            const LocalMap toLocal = SpaceOf(*entry.node, entry.mod, size);
            PointerInputChange c;
            c.id = id;
            c.uptimeMillis = raw.uptimeMillis;
            for (const auto& r : raw.pointers) if (r.id == id) { c.position = toLocal(r.position); c.originalEventPosition = r.position; }
            c.previousPosition = toLocal(previousInWindow(t));
            c.windowOriginOnScreen = raw.windowOriginOnScreen;
            c.type = t.type;
            c.consumed = std::make_shared<bool>(false);
            ev.changes.push_back(c);
            for (PointerEventPass pass : { PointerEventPass::Initial, PointerEventPass::Main, PointerEventPass::Final })
                entry.mod->OnPointerEvent(ev, pass, size);
        }

        // Merge the paths into a tree: each distinct modifier gets the pointers whose path has it.
        struct TreeNode { HitEntry entry; std::vector<std::int64_t> pointers; std::vector<std::size_t> children; };
        std::vector<TreeNode> tree;
        std::vector<std::size_t> roots;
        std::unordered_map<std::int64_t, std::shared_ptr<bool>> consumed;
        for (const RawPointer& rp : raw.pointers) {
            consumed[rp.id] = std::make_shared<bool>(false);
            auto& path = m_Pointers[rp.id].path;
            // The parent is held by index: push_back below reallocates `tree`.
            std::size_t parent = SIZE_MAX;
            for (const HitEntry& e : path) {
                auto& level = parent == SIZE_MAX ? roots : tree[parent].children;
                std::size_t found = SIZE_MAX;
                for (std::size_t i : level) if (tree[i].entry.mod == e.mod) { found = i; break; }
                if (found == SIZE_MAX) {
                    tree.push_back({ e, {}, {} });
                    found = tree.size() - 1;
                    (parent == SIZE_MAX ? roots : tree[parent].children).push_back(found);
                }
                tree[found].pointers.push_back(rp.id);
                parent = found;
            }
        }

        auto eventFor = [&](const TreeNode& tn, IntSize& size) {
            PointerEvent ev;
            ev.type = raw.type;
            // A handler the hover just reached sees Enter.
            if (raw.type == PointerEventType::Move && entered.count(tn.entry.mod)) ev.type = PointerEventType::Enter;
            ev.buttons = raw.buttons;
            ev.keyboardModifiers = { raw.metaState };
            ev.classification = raw.classification;
            const LocalMap toLocal = SpaceOf(*tn.entry.node, tn.entry.mod, size);
            for (std::int64_t id : tn.pointers) {
                const Tracked& t = m_Pointers[id];
                const RawPointer* rp = nullptr;
                for (const auto& r : raw.pointers) if (r.id == id) rp = &r;
                PointerInputChange c;
                c.id = id;
                c.uptimeMillis = raw.uptimeMillis;
                c.position = toLocal(rp->position);
                c.originalEventPosition = rp->position;
                c.pressed = rp->down;
                c.previousUptimeMillis = t.uptime;
                c.previousPosition = toLocal(previousInWindow(t));
                c.windowOriginOnScreen = raw.windowOriginOnScreen;
                c.previousPressed = t.pressed;
                c.type = rp->type;
                c.scrollDelta = rp->scrollDelta;
                c.panOffset = rp->panOffset;
                c.scaleFactor = rp->scaleFactor;
                c.pressure = rp->pressure;
                for (const HistoricalChange& h : rp->historical) c.historical.push_back({ h.uptimeMillis, toLocal(h.position), h.panOffset, h.scaleFactor, h.position });
                c.consumed = consumed[id];
                ev.changes.push_back(c);
            }
            return ev;
        };

        // A node may be removed by an earlier handler; the entry stays valid only while the
        // modifier is still tracked by some pointer path.
        auto alive = [&](const HitEntry& e) {
            for (auto& [id, t] : m_Pointers)
                for (auto& x : t.path) if (x.mod == e.mod) return true;
            return false;
        };
        kiln::Function<void(std::size_t, PointerEventPass)> down = [&](std::size_t i, PointerEventPass pass) {
            if (alive(tree[i].entry)) {
                IntSize size;
                PointerEvent ev = eventFor(tree[i], size);
                tree[i].entry.mod->OnPointerEvent(ev, pass, size);
            }
            for (std::size_t c : tree[i].children) down(c, pass);
        };
        kiln::Function<void(std::size_t)> up = [&](std::size_t i) {
            for (std::size_t c : tree[i].children) up(c);
            if (alive(tree[i].entry)) {
                IntSize size;
                PointerEvent ev = eventFor(tree[i], size);
                tree[i].entry.mod->OnPointerEvent(ev, PointerEventPass::Main, size);
            }
        };
        for (std::size_t r : roots) down(r, PointerEventPass::Initial);
        for (std::size_t r : roots) up(r);
        for (std::size_t r : roots) down(r, PointerEventPass::Final);

        // Tap-to-clear focus, after the event was handled (so focus can move from A to B
        // first): a cursor press outside the focused node's bounds clears focus.
        if (raw.fromCursorDevice && m_AutoClearFocus == AutoClearFocusBehavior::CursorBased && m_ActiveFocus) {
            std::optional<Offset> press;
            for (const RawPointer& rp : raw.pointers) {
                auto it = m_Pointers.find(rp.id);
                if (rp.down && (it == m_Pointers.end() || !it->second.pressed)) press = rp.position;
            }
            if (press) {
                if (LayoutNode* n = NodeOf(*m_ActiveFocus)) {
                    const Rect b = n->CoordinatesOf(m_ActiveFocus).BoundsInRoot();
                    if (!(press->x >= b.left && press->x < b.right && press->y >= b.top && press->y < b.bottom)) ClearFocus();
                }
            }
        }

        // Commit this event as the previous state; drop pointers that lifted (touch) or left.
        for (const RawPointer& rp : raw.pointers) {
            Tracked& t = m_Pointers[rp.id];
            t.position = rp.position;
            t.windowOriginOnScreen = raw.windowOriginOnScreen;
            t.pressed = rp.down;
            t.uptime = raw.uptimeMillis;
        }
        for (auto it = m_Pointers.begin(); it != m_Pointers.end();) {
            bool present = false;
            for (const auto& rp : raw.pointers) if (rp.id == it->first) present = true;
            const bool release = present && !it->second.pressed && it->second.type == PointerType::Touch;
            if (!present || release) it = m_Pointers.erase(it); else ++it;
        }
    }

}

namespace kiln::ui {

    void Owner::RequestPointerIcon(const void* requester, int depth, int type) {
        for (auto& r : m_IconRequests)
            if (r.requester == requester) { r.depth = depth; r.type = type; UpdatePointerIcon(); return; }
        m_IconRequests.push_back({ requester, depth, type });
        UpdatePointerIcon();
    }

    void Owner::ReleasePointerIcon(const void* requester) {
        std::erase_if(m_IconRequests, [&](const IconRequest& r) { return r.requester == requester; });
        UpdatePointerIcon();
    }

    void Owner::UpdatePointerIcon() {
        int type = 1000, depth = -1;
        for (const auto& r : m_IconRequests)
            if (r.depth >= depth) { depth = r.depth; type = r.type; }
        if (type == m_PointerIcon) return;
        m_PointerIcon = type;
        if (m_PointerIconHost) m_PointerIconHost(type);
    }

}
