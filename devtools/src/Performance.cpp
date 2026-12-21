#include "Model.h"
#include "Views.h"

#include <kiln/foundation/Compose.h>
#include <kiln/foundation/Draw.h>
#include <kiln/foundation/Gestures.h>
#include <kiln/foundation/Lazy.h>
#include <kiln/foundation/Layouts.h>
#include <kiln/material3/Button.h>
#include <kiln/material3/Divider.h>
#include <kiln/material3/MaterialTheme.h>
#include <kiln/material3/Text.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_map>

using namespace kiln::foundation;
using namespace kiln::material3;
using namespace kiln::ui;

namespace devtools {

    namespace {
        constexpr std::array kColors{ Color(0xFF80CBC4), Color(0xFFB39DDB), Color(0xFF90CAF9), Color(0xFFFFCC80), Color(0xFFEF9A9A), Color(0xFFB0BEC5) };
        constexpr float kBudget = 1000.0f / 60, kTop = 1.25f * kBudget;   // ms: a frame at 60 Hz; the chart's top

        std::string Ms(float v) { return std::format("{:.1f} ms", v); }

        // How often each call of the app's was composed, most often first.
        struct Count { const Part* part; std::uint32_t runs; };
        std::vector<Count> Counts(const Tree& tree, const std::unordered_map<std::string, std::uint32_t>& since) {
            std::vector<Count> out;
            for (const Part& p : tree) {
                if (!p.own) continue;
                const auto before = since.find(p.id);
                const std::uint32_t runs = p.runs - (before == since.end() || before->second > p.runs ? 0 : before->second);
                if (runs) out.push_back({ &p, runs });
            }
            std::stable_sort(out.begin(), out.end(), [](const Count& a, const Count& b) { return a.runs > b.runs; });
            return out;
        }

        void Chart(kiln::rt::State<std::uint64_t>& chosen) {
            auto& width = RememberState(0.0f);   // both in pixels
            auto& step = RememberState(1.0f);
            const float bar = 8;
            Model& m = TheModel();
            // The newest frames are on the right.
            const auto frameAt = [&m, &step](float x, float w) -> const Frame* {
                const auto back = std::size_t(std::max(0.0f, (w - x) / step.Peek()));
                return back < m.frames.size() ? &m.frames[m.frames.size() - 1 - back] : nullptr;
            };
            const auto line = MaterialTheme::colorScheme().outline, mark = MaterialTheme::colorScheme().surfaceContainerHighest;
            Modifier area = PointerInput(Height(FillMax(Modifier{}, Axis::Horizontal), 180_dp), kiln::rt::Keys(0), [&width, &chosen, frameAt](PointerInputScope& scope) {
                return DetectTapGestures(scope, { .onTap = [&width, &chosen, frameAt](Offset at) {
                    if (const Frame* f = frameAt(at.x, width.Peek())) chosen.Set(f->number);
                } });
            });
            Canvas(area, [&m, &width, &step, &chosen, bar, line, mark](DrawScope& d) {
                m.framesChanged.Get();
                const float scale = d.density, w = d.GetSize().width, h = d.GetSize().height;
                width.Set(w);
                step.Set(bar * scale);
                float x = w;
                for (auto f = m.frames.rbegin(); f != m.frames.rend() && x > 0; ++f) {
                    x -= bar * scale;
                    if (f->number == chosen.Get()) d.DrawRect(mark, { x, 0 }, { bar * scale, h });
                    float y = h;
                    for (std::size_t i = 0; i < f->phases.size(); ++i) {
                        const float tall = std::min(y, f->phases[i] / kTop * h);
                        d.DrawRect(kColors[i], { x + scale, y - tall }, { (bar - 2) * scale, tall });
                        y -= tall;
                    }
                }
                d.DrawRect(line, { 0, h - kBudget / kTop * h }, { w, std::max(1.0f, scale) });
            });
        }

        void Legend(const Frame* f) {
            Column(Padding(Modifier{}, 16_dp, 8_dp), Arrangement::SpacedBy(6_dp), AlignmentH::Start(), [&] {
                Text(f ? std::format("Frame {}: {}, {} scopes composed", f->number, Ms(f->Total()), f->runs) : std::string("No frames yet"), {},
                     { .style = MaterialTheme::typography().titleMedium });
                Row(Modifier{}, Arrangement::SpacedBy(20_dp), AlignmentV::CenterVertically(), [&] {
                    for (std::size_t i = 0; i < kPhases.size(); ++i) {
                        Row(Modifier{}, Arrangement::SpacedBy(6_dp), AlignmentV::CenterVertically(), [&] {
                            Box(Background(SizeMod(Modifier{}, 10_dp, 10_dp), kColors[i], CornerShape::Rounded(2_dp)));
                            Text(std::string(kPhases[i]) + (f ? " " + Ms(f->phases[i]) : ""), {}, { .maxLines = 1, .style = MaterialTheme::typography().bodySmall });
                        });
                    }
                    if (f) Text("Waiting for the display " + Ms(f->wait), {}, { .color = MaterialTheme::colorScheme().onSurfaceVariant, .maxLines = 1, .style = MaterialTheme::typography().bodySmall });
                });
            });
        }
    }

    void Performance() {
        Model& m = TheModel();
        auto& chosen = RememberState(std::uint64_t(0));
        auto& since = RememberState(std::unordered_map<std::string, std::uint32_t>{});
        const auto tree = m.tree.Get();
        m.framesChanged.Get();
        const Frame* frame = m.frames.empty() ? nullptr : &m.frames.back();
        for (const Frame& f : m.frames)
            if (f.number == chosen.Get()) frame = &f;
        Column(FillMax(Modifier{}, Axis::Both), [&] {
            Chart(chosen);
            Legend(frame);
            Text("The line marks 16.7 ms, the time for a frame at 60 Hz. Debug builds are slower than what people get: judge speed with kiln run --release.",
                 Padding(Modifier{}, 16_dp, 0_dp), { .color = MaterialTheme::colorScheme().onSurfaceVariant, .style = MaterialTheme::typography().bodySmall });
            Row(Padding(FillMax(Modifier{}, Axis::Horizontal), 16_dp, 8_dp), Arrangement::SpaceBetween(), AlignmentV::CenterVertically(), [&] {
                Text("Composed most often", {}, { .style = MaterialTheme::typography().titleMedium });
                TextButton([&m, &since] {
                    std::unordered_map<std::string, std::uint32_t> now;
                    for (const Part& p : *m.tree.Peek()) now[p.id] = p.runs;
                    since.Set(now);
                }, {}, {}, [] { Text("Count from now"); });
            });
            HorizontalDivider();
            auto counts = std::make_shared<const std::vector<Count>>(Counts(*tree, since.Get()));
            LazyColumn(FillMax(Weight(Modifier{}, 1), Axis::Horizontal), RememberLazyListState(), [&](LazyListScope& s) {
                s.Items(int(counts->size()), [tree, counts](int i) {
                    const Count& c = (*counts)[std::size_t(i)];
                    const TextOptions one{ .maxLines = 1 };
                    Row(Padding(Clickable(Height(FillMax(Modifier{}, Axis::Horizontal), 32_dp), [p = *c.part] { TheModel().Open(p); }), 16_dp, 0_dp), Arrangement::SpacedBy(12_dp),
                        AlignmentV::CenterVertically(), [&] {
                        Text(std::to_string(c.runs) + "×", Width(Modifier{}, 56_dp), one);
                        Text(c.part->name, {}, one);
                        Text(c.part->text.empty() ? "" : "\"" + c.part->text + "\"", Weight(Modifier{}, 1), one);
                        Text(c.part->place, {}, { .color = MaterialTheme::colorScheme().onSurfaceVariant, .maxLines = 1 });
                    });
                });
            });
        });
    }
}
