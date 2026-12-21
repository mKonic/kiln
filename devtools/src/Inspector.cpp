#include "Model.h"
#include "Views.h"

#include <kiln/foundation/Compose.h>
#include <kiln/foundation/Gestures.h>
#include <kiln/foundation/Lazy.h>
#include <kiln/foundation/Layouts.h>
#include <kiln/foundation/Scroll.h>
#include <kiln/material3/Button.h>
#include <kiln/material3/Chip.h>
#include <kiln/material3/Divider.h>
#include <kiln/material3/MaterialTheme.h>
#include <kiln/material3/Text.h>

#include <cmath>
#include <format>
#include <unordered_set>

using namespace kiln::foundation;
using namespace kiln::material3;
using namespace kiln::ui;

namespace devtools {

    namespace {
        struct Row_ {
            const Part* part;
            int depth;       // among the rows shown
            bool parent;     // it has rows below it
            bool compact;    // of a long tree
        };

        // The parts to list: the app's own, or all of them, without what is under a closed one.
        std::vector<Row_> Rows(const Tree& tree, bool all, const std::unordered_set<std::string>& closed) {
            std::vector<Row_> rows;
            std::vector<int> shown(tree.size(), -1);   // the row a part is, or is under
            std::vector<bool> hidden(tree.size()), within(tree.size());   // within: a call of the app's
            for (std::size_t i = 0; i < tree.size(); ++i) {
                const Part& p = tree[i];
                const int above = p.parent < 0 ? -1 : shown[std::size_t(p.parent)];
                const bool under = p.parent >= 0 && (hidden[std::size_t(p.parent)] || closed.contains(tree[std::size_t(p.parent)].id));
                hidden[i] = under;
                shown[i] = above;
                within[i] = p.own || (p.parent >= 0 && within[std::size_t(p.parent)]);
                if (!p.own && !(all && within[i])) continue;
                if (above >= 0) rows[std::size_t(above)].parent = true;
                if (under) continue;
                shown[i] = int(rows.size());
                rows.push_back({ &p, above < 0 ? 0 : rows[std::size_t(above)].depth + 1, false, all });
            }
            return rows;
        }

        // A part in kiln belongs to the call of the app's that it is for.
        const Part* OwnerOf(const Tree& tree, const std::string& id) {
            for (const Part& p : tree)
                if (p.id == id) {
                    const Part* at = &p;
                    while (!at->own && at->parent >= 0) at = &tree[std::size_t(at->parent)];
                    return at->own ? at : &p;
                }
            return nullptr;
        }

        void Line(const Row_& row, bool selected, bool closed, const kiln::Function<void()>& toggle) {
            const auto& colors = MaterialTheme::colorScheme();
            const Part& p = *row.part;
            Modifier m = Height(FillMax(Modifier{}, Axis::Horizontal), 28_dp);
            if (selected) m = Background(m, colors.secondaryContainer);
            Row(Padding(Clickable(m, [id = p.id] { TheModel().Select(id); }), PaddingValues{ Dp(8 + (row.compact ? 8.0f : 16.0f) * float(std::min(row.depth, 40))), 0_dp, 12_dp, 0_dp }), Arrangement::SpacedBy(8_dp),
                AlignmentV::CenterVertically(), [&, p] {
                const TextOptions one{ .maxLines = 1, .style = MaterialTheme::typography().bodyMedium };
                TextOptions quiet = one;
                quiet.color = colors.onSurfaceVariant;
                Box(row.parent ? Clickable(SizeMod(Modifier{}, 16_dp, 24_dp), toggle) : SizeMod(Modifier{}, 16_dp, 24_dp), Alignment::Center(), false, [&] {
                    if (row.parent) Text(closed ? "+" : "−", {}, quiet);
                });
                TextOptions name = one;
                name.color = p.own ? colors.primary : colors.onSurfaceVariant;
                Text(p.name, {}, name);
                TextOptions text = one;
                text.overflow = kiln::text::TextOverflow::Ellipsis;
                Text(p.text.empty() ? "" : "\"" + p.text + "\"", Weight(Modifier{}, 1), text);
                Text(p.own ? p.place : p.place.substr(p.place.rfind('/') + 1), {}, quiet);
            });
        }

        void Fact(const std::string& name, const std::string& value) {
            Column(Modifier{}, [&] {
                Text(name, {}, { .color = MaterialTheme::colorScheme().onSurfaceVariant, .style = MaterialTheme::typography().labelMedium });
                Text(value, {}, { .style = MaterialTheme::typography().bodyLarge });
            });
        }

        std::string Dps(float v) { return std::format("{}", std::round(v * 10) / 10); }

        void Details(const Part& p) {
            Column(Padding(VerticalScroll(FillMax(Modifier{}, Axis::Vertical), RememberScrollState()), 16_dp), Arrangement::SpacedBy(16_dp), AlignmentH::Start(), [&, p] {
                Text(p.name, {}, { .style = MaterialTheme::typography().titleLarge });
                if (!p.text.empty()) Fact("Text", p.text);
                if (p.bounds) {
                    Fact("Size", Dps(p.bounds->right - p.bounds->left) + " × " + Dps(p.bounds->bottom - p.bounds->top) + " dp");
                    Fact("Position", Dps(p.bounds->left) + ", " + Dps(p.bounds->top) + " dp");
                }
                Fact("Composed", p.runs == 1 ? "once" : std::to_string(p.runs) + " times");
                if (!p.path.empty()) {
                    Fact("Code", p.place);
                    OutlinedButton([p] { TheModel().Open(p); }, {}, {}, [] { Text("Open in editor"); });
                }
            });
        }
    }

    void Inspector() {
        Model& m = TheModel();
        auto& all = RememberState(false);
        auto& closed = RememberState(std::unordered_set<std::string>{});
        auto& list = RememberLazyListState();
        const auto tree = m.tree.Get();
        const Part* selected = nullptr;
        if (!m.selected.Get().empty()) {
            if (all.Get()) { for (const Part& p : *tree) if (p.id == m.selected.Get()) selected = &p; }
            else selected = OwnerOf(*tree, m.selected.Get());
        }
        auto rows = std::make_shared<const std::vector<Row_>>(Rows(*tree, all.Get(), closed.Get()));
        // What was picked in the app comes into view.
        kiln::rt::Composition::Current()->SideEffect(kiln::rt::Keys(m.selected.Get()), [&list, rows, selected] {
            for (std::size_t i = 0; i < rows->size(); ++i) {
                if ((*rows)[i].part != selected) continue;
                const auto visible = list.LayoutInfo().visibleItemsInfo;
                if (visible.empty() || int(i) <= visible.front().index || int(i) >= visible.back().index) list.RequestScrollToItem(std::max(0, int(i) - 5));
            }
        });
        Row(FillMax(Modifier{}, Axis::Both), [&] {
            Column(FillMax(Weight(Modifier{}, 1), Axis::Vertical), [&] {
                Row(Padding(Modifier{}, 12_dp, 8_dp), Arrangement::SpacedBy(8_dp), AlignmentV::CenterVertically(), [&] {
                    FilterChip(m.picking.Get(), [&m] { m.Pick(!m.picking.Peek()); }, [&m] { Text(m.picking.Get() ? "Tap something in the app" : "Select in app"); });
                    FilterChip(all.Get(), [&all] { all.Set(!all.Peek()); }, [] { Text("Kiln's parts too"); });
                });
                HorizontalDivider();
                LazyColumn(FillMax(Weight(Modifier{}, 1), Axis::Horizontal), list, [&](LazyListScope& s) {
                    s.Items(int(rows->size()), [tree, rows, selected, &closed](int i) {
                        const Row_& row = (*rows)[std::size_t(i)];
                        const std::string id = row.part->id;
                        Line(row, row.part == selected, closed.Get().contains(id), [&closed, id] {
                            auto next = closed.Peek();
                            if (!next.erase(id)) next.insert(id);
                            closed.Set(next);
                        });
                    }, [rows](int i) { return kiln::rt::Key((*rows)[std::size_t(i)].part->id); });
                });
            });
            VerticalDivider();
            Box(FillMax(Width(Modifier{}, 300_dp), Axis::Vertical), Alignment::TopStart(), false, [&] {
                if (selected) Details(*selected);
                else Text("Select a part to see its size, its code and how often it was composed.", Padding(Modifier{}, 16_dp),
                          { .color = MaterialTheme::colorScheme().onSurfaceVariant });
            });
        });
    }
}
