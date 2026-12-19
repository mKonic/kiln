// Particles: spawning and updating in place, who simulates a shared state, frame timing, the
// emitter, and the quads drawn (ParticlesStateTest.kt, ParticlesTest.kt, ParticlesRendererTest.kt).
#include "Check.h"

#include "kiln/animation/Animatable.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Draw.h"
#include "kiln/foundation/Layouts.h"
#include "kiln/foundation/Particles.h"
#include "kiln/ui/DrawInspection.h"
#include "kiln/ui/LayoutNode.h"

#include <stdexcept>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::ui;

namespace {
    template<typename E, typename F> bool Throws(F&& f) {
        try { f(); } catch (const E&) { return true; }
        return false;
    }
    struct Data { int id = -1; float velocity = 0; };
    const auto kIgnore = [](auto&, Particle&) {};

    struct DrawProbe : ui::detail::DrawInspection {
        struct Call { gfx::Vertices v; gfx::BlendMode blend; gfx::ImageBitmap image; };
        std::vector<Call> calls;
        std::vector<std::string> order;
        void Vertices(const gfx::Matrix&, const gfx::Vertices& v, const gfx::Brush& b, gfx::BlendMode blend) override {
            calls.push_back({ v, blend, b.image });
            order.push_back("particles");
        }
        void Rectangle(const gfx::Matrix&, Rect, Color) override { order.push_back("rect"); }
    };
    TextureAtlas Atlas() {
        return TextureAtlas(gfx::ImageBitmap::FromPixels(32, 16, std::vector<std::uint8_t>(32 * 16 * 4, 255)), { { 1, 2, 15, 14 }, { 17, 1, 31, 15 } });
    }

    struct Harness {
        Owner owner;
        rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };
        std::int64_t now = 1'000'000'000;
        DrawProbe probe;
        Harness() { owner.SetDensity({ 2, 1 }); }
        ~Harness() { composition.SetContent([] {}); Pump(); anim::SetDurationScale(1); }
        // In a column: the root makes its own child as large as the window.
        void Run(kiln::Function<void()> content) { composition.SetContent([c = std::move(content)] { Column(Modifier{}, c); }); Pump(); }
        void Pump() {
            for (int i = 0; i < 3; ++i) {
                rt::Dispatcher::Main().RunPending();
                rt::Composition::RecomposeAll();
                owner.MeasureAndLayout({ 400, 400 });
            }
        }
        void Frame(int millis = 16) {
            now += std::int64_t(millis) * 1'000'000;
            rt::Dispatcher::Main().RunPending();
            rt::Dispatcher::Main().RunFrame(now);
            Pump();
        }
        void Draw() {
            probe.calls.clear();
            probe.order.clear();
            auto* previous = std::exchange(ui::detail::DrawInspection::current, &probe);
            owner.Draw({});
            ui::detail::DrawInspection::current = previous;
        }
        std::size_t Quads() {
            Draw();
            std::size_t n = 0;
            for (const auto& c : probe.calls) n += c.v.positions.size() / 4;
            return n;
        }
    };
}

TEST(ParticlesStateSpawnsWithinItsCapacity) {
    CHECK(Throws<std::invalid_argument>([] { ParticlesState<> none(0); }));
    int made = 0;
    ParticlesState<Data> state(300, [&] { return Data{ made++, 0 }; });
    CHECK(made == 0 && state.ActiveCount() == 0);
    std::vector<int> indices;
    const auto spawn = [&](ParticleSpawnScope& s, Particle& p, Data& d) {
        CHECK(p.width == 0 && p.alpha == 1 && p.color == Color::White() && p.spriteIndex == 0 && s.spawnCount > 0);
        indices.push_back(s.spawnIndex);
        p = { .centerX = float(d.id), .width = 5, .alpha = 0.5f, .color = Color::Red(), .spriteIndex = 1 };
    };
    CHECK(state.Spawn(3, spawn) == 3 && made == 64 && indices == (std::vector<int>{ 0, 1, 2 }));
    CHECK(state.Spawn(62, spawn) == 62 && made == 128);
    CHECK(state.Spawn(64, spawn) == 64 && made == 300);   // 1024, but never past the most
    for (int i = 0; i < 129; ++i) CHECK(state.Buffer()[std::size_t(i)].centerX == float(i));
    CHECK(state.Spawn(1000, spawn) == 171 && state.ActiveCount() == 300);
    CHECK(state.Spawn(1, [](ParticleSpawnScope&, Particle&, Data&) { CHECK(false); }) == 0 && state.Spawn(0, spawn) == 0);
    CHECK(Throws<std::invalid_argument>([&] { state.Spawn(-1, spawn); }));
    // Cleared: the data is used again, the particles start from their defaults.
    state.Clear();
    CHECK(state.ActiveCount() == 0 && state.Spawn(300, spawn) == 300 && made == 300);
    CHECK(foundation::detail::ParticleBufferCapacity(1025, 5000) == 2048 && foundation::detail::ParticleBufferCapacity(INT_MAX, INT_MAX) == INT_MAX);
}

TEST(ParticlesStateUpdatesAndRemovesInOrder) {
    int next = 0;
    ParticlesState<Data> state(100, [&] { return Data{ next++, 0 }; });
    state.Update(5, [](ParticleUpdateScope&, Particle&, Data&) { CHECK(false); });   // nothing active
    state.Spawn(8, [](ParticleSpawnScope& s, Particle& p, Data& d) { p.centerX = float(s.spawnIndex); d.velocity = float(s.spawnIndex) * 10; });
    const auto ids = [&] {
        std::vector<int> out;
        state.Update(0, [&](ParticleUpdateScope&, Particle& p, Data& d) {
            CHECK(p.centerX == float(d.id) && d.velocity == float(d.id) * 10);
            out.push_back(d.id);
        });
        return out;
    };
    state.Update(16, [](ParticleUpdateScope& s, Particle&, Data& d) {
        CHECK(s.deltaTimeNanos == 16);
        if (d.id == 0 || d.id == 3 || d.id == 4 || d.id == 7) s.Deactivate();
    });
    CHECK(ids() == (std::vector<int>{ 1, 2, 5, 6 }));
    // A block that throws keeps what it had not removed, and no data is lost or doubled.
    CHECK(Throws<std::runtime_error>([&] {
        state.Update(0, [](ParticleUpdateScope& s, Particle&, Data& d) {
            if (d.id == 1) s.Deactivate();
            if (d.id == 5) throw std::runtime_error("");
        });
    }));
    CHECK(ids() == (std::vector<int>{ 2, 5, 6 }));
    std::vector<int> all;
    state.Clear();
    state.Spawn(64, [&](ParticleSpawnScope&, Particle&, Data& d) { all.push_back(d.id); });
    std::ranges::sort(all);
    for (int i = 0; i < 64; ++i) CHECK(all[std::size_t(i)] == i);
    CHECK(Throws<std::invalid_argument>([&] { state.Update(-1, [](ParticleUpdateScope&, Particle&, Data&) {}); }));

    // Not from inside its own blocks, and usable afterwards.
    ParticlesState<> plain(4);
    CHECK(Throws<std::logic_error>([&] { plain.Spawn(1, [&](ParticleSpawnScope&, Particle&) { plain.Clear(); }); }));
    CHECK(plain.ActiveCount() == 0 && plain.Spawn(1, kIgnore) == 1);
    CHECK(Throws<std::logic_error>([&] { plain.Update(0, [&](ParticleUpdateScope&, Particle&) { plain.Spawn(1, kIgnore); }); }));
    CHECK(Throws<std::logic_error>([&] { plain.Update(0, [&](ParticleUpdateScope&, Particle&) { plain.Update(0, kIgnore); }); }));
    CHECK(plain.ActiveCount() == 1);
}

TEST(ParticlesRunOnlyWhileThereAreSome) {
    ParticlesState<> state(10);
    Harness h;
    std::vector<std::int64_t> deltas;
    bool remove = false;
    Size container;
    float density = 0;
    h.Run([&] {
        Box(Particles(SizeMod(Modifier{}, Dp(50), Dp(20)), state, Atlas(), [&](ParticleUpdateScope& s, Particle&) {
            deltas.push_back(s.deltaTimeNanos / 1'000'000);
            container = s.containerSize;
            density = s.density;
            if (remove) s.Deactivate();
        }), Alignment::TopStart(), false, [] {});
    });
    CHECK(state.ContainerSize() == (Size{ 100, 40 }));
    h.Frame(); h.Frame();
    CHECK(deltas.empty());
    state.Spawn(1, kIgnore);
    h.Frame(500);   // applies the spawn: the frames start at the next one
    h.Frame(500);
    deltas.clear();
    h.Frame(16); h.Frame(8); h.Frame(900);
    CHECK(deltas == (std::vector<std::int64_t>{ 16, 8, 100 }));
    CHECK(container == (Size{ 100, 40 }) && density == 2);
    // Slower animations: less time passes for the particles.
    anim::SetDurationScale(2);
    h.Frame(16);
    CHECK(deltas.back() == 8);
    remove = true;
    h.Frame(16);
    const auto count = deltas.size();
    h.Frame(); h.Frame();
    CHECK(state.ActiveCount() == 0 && deltas.size() == count);
    // Animations off: particles go without an update, and are never drawn.
    anim::SetDurationScale(0);
    state.Spawn(2, [](ParticleSpawnScope&, Particle& p) { p.width = p.height = 4; });
    CHECK(h.Quads() == 0);
    h.Frame(); h.Frame(); h.Frame();
    CHECK(state.ActiveCount() == 0 && deltas.size() == count);
}

TEST(ParticleEmitterSpawnsAtItsRate) {
    for (float bad : { -1.0f, INFINITY, NAN }) CHECK(Throws<std::invalid_argument>([&] { ParticleEmitter<>(bad, kIgnore); }));
    ParticlesState<> state(20);
    Harness h;
    rt::State<float> rate{ 0 };
    h.Run([&] {
        Box(SimulateParticles(SizeMod(Modifier{}, Dp(50), Dp(50)), state, kIgnore, ParticleEmitter<>(rate.Get(), kIgnore)), Alignment::TopStart(), false, [] {});
    });
    h.Frame(); h.Frame();
    CHECK(state.ActiveCount() == 0);
    rate.Set(50);   // one each 20 ms
    h.Pump();
    h.Frame();      // sets the clock
    std::vector<int> counts;
    for (int i = 0; i < 5; ++i) { h.Frame(10); counts.push_back(state.ActiveCount()); }
    CHECK(counts == (std::vector<int>{ 0, 1, 1, 2, 2 }));
    // Off and on again with animations: it starts over by itself.
    anim::SetDurationScale(0);
    h.Frame(); h.Frame();
    CHECK(state.ActiveCount() == 0);
    anim::SetDurationScale(1);
    h.Frame(); h.Frame(); h.Frame(20);
    CHECK(state.ActiveCount() > 0);
    rate.Set(1e9f);
    h.Pump();
    h.Frame(50);
    CHECK(state.ActiveCount() == 20);
}

TEST(ParticlesSharedStateBelongsToTheLastNode) {
    ParticlesState<> a(10), b(10);
    Harness h;
    rt::State<bool> second{ false };
    rt::State<int> which{ 0 };
    int firstUpdates = 0, secondUpdates = 0;
    h.Run([&] {
        Box(Particles(SizeMod(Modifier{}, Dp(10), Dp(10)), which.Get() ? b : a, Atlas(), [&](ParticleUpdateScope&, Particle&) { ++firstUpdates; }), Alignment::TopStart(), false, [] {});
        if (second.Get()) Box(Particles(SizeMod(Modifier{}, Dp(30), Dp(30)), a, Atlas(), [&](ParticleUpdateScope&, Particle&) { ++secondUpdates; }), Alignment::TopStart(), false, [] {});
    });
    a.Spawn(1, [](ParticleSpawnScope&, Particle& p) { p.width = p.height = 4; });
    for (int i = 0; i < 4; ++i) h.Frame();
    CHECK(firstUpdates > 0 && a.ContainerSize() == (Size{ 20, 20 }) && h.Quads() == 1);
    second.Set(true);
    h.Pump();
    const int before = firstUpdates;
    for (int i = 0; i < 4; ++i) h.Frame();
    CHECK(firstUpdates == before && secondUpdates > 0 && a.ContainerSize() == (Size{ 60, 60 }) && h.Quads() == 1);
    second.Set(false);
    h.Pump();
    const int atHandover = secondUpdates;
    for (int i = 0; i < 4; ++i) h.Frame();
    CHECK(firstUpdates > before && secondUpdates == atHandover && a.ContainerSize() == (Size{ 20, 20 }));
    // Another state on the same node: the old one stops and forgets its size.
    which.Set(1);
    h.Pump();
    CHECK(a.ContainerSize() == Size{} && b.ContainerSize() == (Size{ 20, 20 }) && h.Quads() == 0);
}

TEST(ParticlesDrawOneQuadEachOverTheContent) {
    ParticlesState<> state(9000);
    Harness h;
    const TextureAtlas atlas = Atlas();
    rt::State<gfx::BlendMode> blend{ gfx::BlendMode::Plus };
    int own = 0;
    h.Run([&] {
        Box(Particles(SizeMod(Modifier{}, Dp(50), Dp(50)), state, atlas, kIgnore, std::nullopt, blend.Get()), Alignment::TopStart(), false, [&] {
            Box(DrawBehind(SizeMod(Modifier{}, Dp(5), Dp(5)), [](DrawScope& s) { s.DrawRect(Color::Red(), {}, s.GetSize()); }), Alignment::TopStart(), false, [] {});
        });
        Canvas(SizeMod(Modifier{}, Dp(5), Dp(5)), [&](DrawScope& s) { ++own; DrawParticles(s, state, atlas); });
    });
    h.Draw();
    const int idle = own;
    state.Spawn(5, [](ParticleSpawnScope& s, Particle& p) {
        p = { .centerX = 10, .centerY = 20, .width = 6, .height = 4 };
        if (s.spawnIndex == 1) p = { .centerX = 10, .centerY = 20, .width = -6, .height = 4, .rotationDegrees = 90, .alpha = 0.5f, .color = Color(0x80FF0000u), .spriteIndex = 1 };
        if (s.spawnIndex == 2) p.spriteIndex = 2;
        if (s.spawnIndex == 3) p.spriteIndex = -1;
        if (s.spawnIndex == 4) p.height = 0;
    });
    h.Pump();
    h.Draw();
    CHECK(own == idle + 1);   // DrawParticles draws again after a change
    CHECK(h.probe.calls.size() == 2 && h.probe.order.front() == "rect");
    if (h.probe.calls.size() != 2) return;
    const auto& call = h.probe.calls[0];
    CHECK(call.blend == gfx::BlendMode::Plus && call.image == atlas.Image() && h.probe.calls[1].blend == gfx::BlendMode::SrcOver);
    const gfx::Vertices& v = call.v;
    CHECK(v.positions.size() == 8 && v.textureCoordinates.size() == 8 && v.colors.size() == 8);
    CHECK(v.indices == (std::vector<std::uint16_t>{ 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7 }));
    CHECK(v.positions[0] == (Offset{ 7, 18 }) && v.positions[2] == (Offset{ 13, 22 }));
    CHECK(v.textureCoordinates[0] == (Offset{ 1, 2 }) && v.textureCoordinates[2] == (Offset{ 15, 14 }));
    // Turned a quarter: its top left is at the top right. Mirrored: it samples from the right.
    CHECK_NEAR(v.positions[4].x, 12, 1e-4);
    CHECK_NEAR(v.positions[4].y, 17, 1e-4);
    CHECK(v.textureCoordinates[4] == (Offset{ 31, 1 }) && v.textureCoordinates[5] == (Offset{ 17, 1 }));
    CHECK(v.colors[0] == Color::White() && v.colors[4] == Color(0x40FF0000u));
    blend.Set(gfx::BlendMode::Screen);
    h.Pump();
    h.Draw();
    CHECK(h.probe.calls[0].blend == gfx::BlendMode::Screen);
    state.Clear();
    h.Pump();
    CHECK(h.Quads() == 0);
    // More than 16-bit indices reach: several draws.
    state.Spawn(9000, [](ParticleSpawnScope&, Particle& p) { p.width = p.height = 1; });
    h.Pump();
    h.Draw();
    CHECK(h.probe.calls.size() == 4 && h.probe.calls[0].v.positions.size() == 8192 * 4 && h.probe.calls[1].v.positions.size() == 808 * 4);
    CHECK(h.probe.calls[1].v.indices.back() == 808 * 4 - 1);
}

TEST(ParticlesStateMayGoBeforeItsModifier) {
    Harness h;
    auto state = std::make_unique<ParticlesState<>>(4);
    h.Run([&, s = state.get()] { Box(Particles(SizeMod(Modifier{}, Dp(50), Dp(50)), *s, Atlas(), kIgnore), Alignment::TopStart(), false, [] {}); });
    state->Spawn(1, kIgnore);
    h.Frame();
    state.reset();
    h.Frame();
    CHECK(h.Quads() == 0);
}
