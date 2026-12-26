#include "GlassDemo.h"

#include <kiln/foundation/Compose.h>
#include <kiln/foundation/Draw.h>
#include <kiln/foundation/Gestures.h>
#include <kiln/foundation/Insets.h>
#include <kiln/foundation/Scroll.h>
#include <kiln/foundation/Shapes.h>
#include <kiln/foundation/text/BasicText.h>
#include <kiln/glass/Parts.h>

#include <cmath>
#include <string>

namespace kiln::gallery {

    using namespace kiln::foundation;
    using namespace kiln::ui;
    using namespace kiln::glass;

    namespace {
        const char* const kTitles[] = { "Harbour at dawn", "Paper lanterns", "Salt flats", "Night market", "Kelp forest", "Red dunes", "Old observatory", "First snow" };
        const std::uint32_t kPairs[][2] = { { 0xFFFF7A59u, 0xFF6A3DE8u }, { 0xFFFFC145u, 0xFFE8385Bu }, { 0xFFE9F5F9u, 0xFF6FB7D6u }, { 0xFF101428u, 0xFFFF4FA3u },
                                            { 0xFF0B6E6Eu, 0xFF9BE15Du }, { 0xFFB5341Bu, 0xFFFFB36Bu }, { 0xFF1B1F3Bu, 0xFF4C6FFFu }, { 0xFFFFFFFFu, 0xFFB8C6DBu } };

        void Card(int i) {
            const auto& pair = kPairs[i % 8];
            Box(Padding(Height(FillMax(Modifier{}, Axis::Horizontal), 168_dp), 12_dp, 6_dp), Alignment::TopStart(), false, [&] {
                Canvas(FillMax(Modifier{}, Axis::Both), [pair, i](DrawScope& d) {
                    const Size s = d.GetSize();
                    const float u = d.ToPx(1_dp);
                    d.DrawRoundRect(gfx::Brush::LinearGradient({ Color(pair[0]), Color(pair[1]) }, { 0, 0 }, { s.width, s.height }), { 0, 0 }, s, 22 * u);
                    d.Save();
                    d.ClipRect({ 0, 0, s.width, s.height }, 22 * u);
                    for (int k = 0; k < 9; ++k)
                        d.DrawRect(Color(k % 2 ? 0x30FFFFFFu : 0x28000000u), { s.width * (0.45f + 0.065f * float(k)), 0 }, { 9 * u, s.height });
                    d.DrawCircle(Color(0xC0FFFFFFu), (18 + float(i % 4) * 7) * u, Offset{ s.width * (0.25f + 0.13f * float(i % 5)), s.height * 0.62f });
                    d.Restore();
                });
                const bool pale = i % 8 == 2 || i % 8 == 7;
                Column(Padding(Modifier{}, 18_dp), Arrangement::Top(), AlignmentH::Start(), [&] {
                    BasicText(kTitles[i % 8], {}, { 24, Color(pale ? 0xFF14202Bu : 0xFFFFFFFFu) });
                    BasicText("Twelve photographs, one long walk, and the notes made on the way back.", FillMax(Modifier{}, Axis::Horizontal),
                              { 14, Color(pale ? 0xFF33424Fu : 0xE6FFFFFFu) });
                });
            });
        }
        void Label(const std::string& text, Color color, float size = 15) { BasicText(text, {}, { size, color }); }
    }

    void GlassDemo(bool plain, bool layered) {
        auto& scroll = RememberScrollState();
        auto& strength = RememberState(0.0f);
        auto& dark = RememberState(false);
        auto& drag = RememberState(Offset{});
        GlassTheme(layered ? GlassLook::Of(GlassMaterial::Small) : GlassLook::Clear(), dark.Get(), strength.Get(), [&] {
            Box(Background(FillMax(Modifier{}, Axis::Both), Color(dark.Get() ? 0xFF000000u : 0xFFF2F2F7u)), Alignment::TopStart(), false, [&] {
                Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), scroll), Arrangement::Top(), AlignmentH::Start(), [&] {
                    for (int i = 0; i < 24; ++i) Card(i);
                });
                if (!plain) Box(GlassGroup(SafeDrawingPadding(FillMax(Modifier{}, Axis::Both)), 14_dp), Alignment::TopStart(), false, [&] {
                    const Color ink = GlassContentColor();
                    Row(Padding(FillMax(Modifier{}, Axis::Horizontal), 16_dp, 8_dp), Arrangement::SpaceBetween(), AlignmentV::CenterVertically(), [&] {
                        const auto round = [&](const char* text, kiln::Function<void()> onClick) {
                            const auto source = RememberInteractionSource(text);
                            ClickableOptions o;
                            o.interactionSource = source;
                            o.useLocalIndication = false;
                            Box(Clickable(Glass(SizeMod(Modifier{}, 48_dp, 48_dp), GlassStyle{}.Interactive(), CornerShape::Pill(), source),
                                          std::move(onClick), o), Alignment::Center(), false, [&] { Label(text, ink, 18); });
                        };
                        round("−", [&] { strength.Set(std::max(0.0f, strength.Peek() - 0.25f)); });
                        round("◐", [&] { dark.Set(!dark.Peek()); });
                        round("+", [&] { strength.Set(std::min(1.0f, strength.Peek() + 0.25f)); });
                    });
                    Box(Glass(SizeMod(OffsetMod(Modifier{}, 40_dp, 250_dp), 280_dp, 190_dp), GlassStyle{}, CornerShape::Rounded(34_dp)),
                        Alignment::Center(), false, [&] { Label("A large piece of glass", ink, 17); });
                    Box(Glass(SizeMod(OffsetMod(Modifier{}, 40_dp, 470_dp), 150_dp, 56_dp), GlassStyle{}), Alignment::Center(), false,
                        [&] { Label("Drag me →", ink); });
                    Box(PointerInput(Glass(SizeMod(OffsetMod(Modifier{}, kiln::Function<IntOffset(const Density&)>([&drag](const Density& d) {
                                         return IntOffset{ int(d.ToPx(230_dp) + drag.Get().x), int(d.ToPx(466_dp) + drag.Get().y) };
                                     })), 64_dp, 64_dp), GlassStyle{}.Interactive()), {}, [&drag](PointerInputScope& s) -> rt::Task<> {
                            co_await DetectDragGestures(s, std::nullopt, { .onDrag = [&drag](const PointerInputChange&, Offset by) { drag.Set(drag.Peek() + by); } });
                        }), Alignment::Center(), false, [&] { Label("●", ink, 20); });
                    Row(Padding(AlignInBox(FillMax(Modifier{}, Axis::Horizontal), Alignment::BottomCenter()), 20_dp, 12_dp), Arrangement::SpaceBetween(),
                        AlignmentV::CenterVertically(), [&] {
                            Box(Glass(SizeMod(Modifier{}, 230_dp, 60_dp)), Alignment::Center(), false, [&] { Label("Clear", ink); });
                            const GlassStyle tinted = GlassStyle{}.Tint(Color(0xFF0A6CFFu)).Interactive();
                            Box(Glass(SizeMod(Modifier{}, 60_dp, 60_dp), tinted), Alignment::Center(), false, [&] { Label("＋", GlassContentColor(tinted), 24); });
                        });
                    Box(Glass(SizeMod(OffsetMod(Modifier{}, 40_dp, 560_dp), 200_dp, 56_dp), GlassStyle{}.Look(GlassLook::Drop()).Interactive()), Alignment::Center(), false,
                        [&] { Label("Drop", GlassContentColor(GlassStyle{}.Look(GlassLook::Drop()))); });
                });
            });
        });
    }

    namespace {
        void Look(const char* name, float top, GlassLook look) {
            const GlassStyle style = GlassStyle{}.Look(look);
            const Color ink = GlassContentColor(style);
            const auto piece = [&](Dp x, Dp y, Dp w, Dp h, float corner, const char* text, rt::Key key) {
                auto& drag = RememberState(Offset{}, key);
                auto m = SizeMod(OffsetMod(Modifier{}, kiln::Function<IntOffset(const Density&)>([&drag, x, y](const Density& d) {
                                     return IntOffset{ int(d.ToPx(x) + drag.Get().x), int(d.ToPx(y) + drag.Get().y) };
                                 })), w, h);
                m = Glass(std::move(m), style, CornerShape::Rounded(Dp(corner)));
                m = PointerInput(std::move(m), {}, [&drag](PointerInputScope& s) -> rt::Task<> {
                    co_await DetectDragGestures(s, std::nullopt, { .onDrag = [&drag](const PointerInputChange&, Offset by) { drag.Set(drag.Peek() + by); } });
                });
                Box(m, Alignment::Center(), false, [&] { Label(text, ink); }, key);
            };
            piece(24_dp, Dp(top), 210_dp, 150_dp, 40, name, 1);
            piece(262_dp, Dp(top), 72_dp, 72_dp, 36, "●", 2);
            piece(250_dp, Dp(top + 92), 130_dp, 52_dp, 26, "Pill", 3);
        }
    }

    void GlassLooks() {
        auto& scroll = RememberScrollState();
        Box(Background(FillMax(Modifier{}, Axis::Both), Color(0xFFF2F2F7u)), Alignment::TopStart(), false, [&] {
            Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), scroll), Arrangement::Top(), AlignmentH::Start(), [&] {
                for (int i = 0; i < 24; ++i) Card(i);
            });
            Look("Clear", 70, GlassLook::Clear());
            Look("Drop", 290, GlassLook::Drop());
            Look("Soft", 510, GlassLook::Soft());
        });
    }

    void GlassMaterials() {
        auto& scroll = RememberScrollState();
        auto& dark = RememberState(false);
        GlassTheme(GlassLook::Of(GlassMaterial::Small), dark.Get(), 0, [&] {
            Box(Background(FillMax(Modifier{}, Axis::Both), Color(dark.Get() ? 0xFF000000u : 0xFFF2F2F7u)), Alignment::TopStart(), false, [&] {
                Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), scroll), Arrangement::Top(), AlignmentH::Start(), [&] {
                    for (int i = 0; i < 24; ++i) Card(i);
                });
                Look("Small", 70, GlassLook::Of(GlassMaterial::Small));
                Look("Medium", 240, GlassLook::Of(GlassMaterial::Medium));
                Look("Large", 410, GlassLook::Of(GlassMaterial::Large));
                Look("Clear", 580, GlassLook::Of(GlassMaterial::Clear));
                Box(Padding(AlignInBox(Modifier{}, Alignment::BottomCenter()), 0_dp, 40_dp), Alignment::Center(), false,
                    [&] { GlassButton([&dark] { dark.Set(!dark.Peek()); }, [] { GlassText("Light or dark"); }); });
            });
        });
    }

    void GlassParts() {
        auto& scroll = RememberScrollState();
        auto& tab = RememberState(0);
        auto& on = RememberState(true);
        auto& volume = RememberState(0.4f);
        auto& menu = RememberState(false);
        auto& sheet = RememberState(false);
        static const auto symbol = [](const char* text) { return [text](Color c) { BasicText(text, {}, { 20, c }); }; };
        Box(Background(FillMax(Modifier{}, Axis::Both), Color(0xFFF2F2F7u)), Alignment::TopStart(), false, [&] {
            Column(VerticalScroll(FillMax(Modifier{}, Axis::Both), scroll), Arrangement::Top(), AlignmentH::Start(), [&] {
                for (int i = 0; i < 24; ++i) Card(i);
            });
            Column(SafeDrawingPadding(FillMax(Modifier{}, Axis::Horizontal)), Arrangement::SpacedBy(16_dp), AlignmentH::Start(), [&] {
                GlassToolbar([&] {
                    GlassButton([] {}, [] { GlassText("←", 20); }, {}, { .label = "Back" });
                    GlassButtonGroup([] {
                        GlassButton([] {}, [] { GlassText("☆", 20); }, {}, { .label = "Star" });
                        GlassButton([] {}, [] { GlassText("⤓", 20); }, {}, { .label = "Save" });
                    });
                    GlassMenu(menu.Get(), [&menu] { menu.Set(false); }, [&menu] { GlassButton([&menu] { menu.Set(true); }, [] { GlassText("⋯", 20); }, {}, { .label = "More" }); }, [] {
                        GlassMenuItem("Share", [] {});
                        GlassMenuItem("Rename", [] {});
                        GlassMenuItem("Duplicate", [] {});
                        GlassMenuItem("Delete", [] {}, {}, true);
                    });
                });
                Row(Padding(FillMax(Modifier{}, Axis::Horizontal), 24_dp, 60_dp), Arrangement::SpacedBy(20_dp), AlignmentV::CenterVertically(), [&] {
                    GlassSwitch(on.Get(), [&on](bool v) { on.Set(v); });
                    GlassSlider(volume.Get(), [&volume](float v) { volume.Set(v); }, Weight(Modifier{}, 1));
                });
                Row(Padding(Modifier{}, 24_dp, 0_dp), Arrangement::SpacedBy(12_dp), AlignmentV::CenterVertically(), [&] {
                    GlassButton([&sheet] { sheet.Set(true); }, [] { GlassText("Open a sheet", 16, true); }, {}, { .style = GlassStyle{}.Tint(Color(0xFF0A6CFFu)).Interactive() });
                    GlassButton([] {}, [] { GlassText("Not now"); });
                });
            });
            GlassTabBar(tab.Get(), [&tab](int i) { tab.Set(i); }, { { "Home", symbol("⌂") }, { "Search", symbol("⌕") }, { "Library", symbol("▤") }, { "Profile", symbol("☺") } },
                        Padding(NavigationBarsPadding(FillMax(AlignInBox(Modifier{}, Alignment::BottomCenter()), Axis::Horizontal)), 20_dp, 10_dp));
            GlassSheet(sheet.Get(), [&sheet] { sheet.Set(false); }, [&] {
                GlassText("A sheet of glass", 20, true);
                Spacer(Height(Modifier{}, 220_dp));
                GlassButton([&sheet] { sheet.Set(false); }, [] { GlassText("Done", 16, true); });
            });
        });
    }

}
