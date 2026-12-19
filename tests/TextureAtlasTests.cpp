// TextureAtlas: packing, sprite sizes and densities, text sprites, and remembering one
// (TextureAtlasTest.kt, TextureAtlasTextTest.kt, TextureAtlasHelperTest.kt).
#include "Check.h"
#include "FakeText.h"

#include "kiln/foundation/TextureAtlas.h"
#include "kiln/ui/LayoutNode.h"
#include "kiln/ui/Locals.h"

#include <cfloat>
#include <stdexcept>

using namespace kiln;
using namespace kiln::foundation;
using namespace kiln::ui;

namespace {
    // A window whose renderer runs the drawing without a GPU; `pixels` false: it can't draw yet.
    struct AtlasWindow {
        Owner owner;
        bool pixels = true;
        int renders = 0;
        AtlasWindow() {
            owner.SetDensity({ 1, 1 });
            owner.SetOffscreenRenderer([this](int w, int h, const kiln::Function<void(DrawScope&)>& draw) {
                if (!pixels) return std::vector<std::uint8_t>{};
                ++renders;
                owner.DrawWith({}, draw);
                return std::vector<std::uint8_t>(std::size_t(w * h * 4), 255);
            });
        }
        TextureAtlas Build(const kiln::Function<void(TextureAtlasScope&)>& block, Density density = { 1, 1 }, LayoutDirection direction = LayoutDirection::Ltr) {
            return BuildTextureAtlas(owner, density, direction, block);
        }
    };
    DpSize Dps(float w, float h) { return { Dp(w), Dp(h) }; }
    const auto kNothing = [](DrawScope&) {};
    gfx::ImageBitmap Blank(int w, int h) { return gfx::ImageBitmap::FromPixels(w, h, std::vector<std::uint8_t>(std::size_t(w * h * 4))); }
    template<typename E, typename F> bool Throws(F&& f) {
        try { f(); } catch (const E&) { return true; }
        return false;
    }
    bool ValidPacking(const TextureAtlas& a) {
        for (int i = 0; i < a.SpriteCount(); ++i) {
            const IntRect r = a.GetSpriteBounds(i).Inflate(1);
            if (r.left < 0 || r.top < 0 || r.right > a.Image().Width() || r.bottom > a.Image().Height()) return false;
            for (int j = i + 1; j < a.SpriteCount(); ++j) if (r.Overlaps(a.GetSpriteBounds(j).Inflate(1))) return false;
        }
        return true;
    }
}

TEST(TextureAtlasFromAnImageChecksItsSprites) {
    const auto image = Blank(132, 68);
    const TextureAtlas atlas(image, { { 1, 2, 65, 50 }, { 67, 4, 131, 66 } });
    CHECK(atlas.SpriteCount() == 2 && atlas.Image() == image && atlas.IsRendered());
    CHECK(atlas.GetSpriteLeft(1) == 67 && atlas.GetSpriteTop(1) == 4 && atlas.GetSpriteRight(1) == 131 && atlas.GetSpriteBottom(1) == 66);
    CHECK(atlas.GetSpriteOffset(0) == (IntOffset{ 1, 2 }) && atlas.GetSpriteSize(0) == (IntSize{ 64, 48 }));
    CHECK(atlas == TextureAtlas(image, { { 1, 2, 65, 50 }, { 67, 4, 131, 66 } }));
    CHECK(!(atlas == TextureAtlas(image, { { 1, 2, 65, 50 } })));
    CHECK(TextureAtlas(image, { { 0, 0, 132, 68 } }).SpriteCount() == 1);
    for (int i : { -1, 2 }) CHECK(Throws<std::invalid_argument>([&] { (void)atlas.GetSpriteSize(i); }));
    CHECK(Throws<std::invalid_argument>([&] { TextureAtlas(image, {}); }));
    for (IntRect r : { IntRect{ -1, 0, 9, 9 }, IntRect{ 0, -1, 9, 9 }, IntRect{ 0, 0, 133, 9 }, IntRect{ 0, 0, 9, 69 }, IntRect{ 5, 0, 5, 9 }, IntRect{ 9, 9, 5, 5 } })
        CHECK(Throws<std::invalid_argument>([&] { TextureAtlas(image, { r }); }));
}

TEST(TextureAtlasPacksSpritesOnShelves) {
    AtlasWindow w;
    const auto one = w.Build([](TextureAtlasScope& s) { s.AddSprite(kNothing); });
    CHECK(one.Image().Width() == 66 && one.Image().Height() == 66 && one.GetSpriteBounds(0) == (IntRect{ 1, 1, 65, 65 }));
    const auto same = [&](int count, float width, float height) {
        auto a = w.Build([&](TextureAtlasScope& s) { for (int i = 0; i < count; ++i) s.AddSprite(Dps(width, height), kNothing); });
        CHECK(ValidPacking(a));
        return IntSize{ a.Image().Width(), a.Image().Height() };
    };
    CHECK(same(16, 512, 16) == (IntSize{ 514, 288 }));
    CHECK(same(16, 16, 512) == (IntSize{ 288, 514 }));
    CHECK(same(180, 1024, 64) == (IntSize{ 3078, 3960 }));
    CHECK(same(40, 256, 1024) == (IntSize{ 3870, 3078 }));   // too tall at first: packed again at full width
    CHECK(same(4, 1024, 1022) == (IntSize{ 1026, 4096 }));
    // A small sprite goes back to an earlier shelf with room.
    const auto mixed = w.Build([](TextureAtlasScope& s) {
        s.AddSprite(Dps(100, 200), kNothing);
        s.AddSprite(Dps(300, 100), kNothing);
        s.AddSprite(Dps(50, 50), kNothing);
    });
    CHECK(mixed.GetSpriteOffset(0) == (IntOffset{ 1, 1 }) && mixed.GetSpriteOffset(1) == (IntOffset{ 1, 203 }) && mixed.GetSpriteOffset(2) == (IntOffset{ 103, 1 }));
    const auto equal = w.Build([](TextureAtlasScope& s) { for (float width : { 32.f, 64.f, 32.f }) s.AddSprite(Dps(width, 32), kNothing); });
    CHECK(equal.GetSpriteOffset(1) == (IntOffset{ 1, 1 }) && equal.GetSpriteOffset(0) == (IntOffset{ 1, 35 }) && equal.GetSpriteOffset(2) == (IntOffset{ 35, 35 }));
    // Too many: by area, by shelf height, and at the full width already.
    CHECK(Throws<std::invalid_argument>([&] { same(16, 1024, 1024); }));
    CHECK(Throws<std::invalid_argument>([&] {
        w.Build([](TextureAtlasScope& s) {
            s.AddSprite(Dps(1024, 1023), kNothing);
            for (int i = 0; i < 9; ++i) s.AddSprite(Dps(1024, 1022), kNothing);
        });
    }));
    CHECK(Throws<std::invalid_argument>([&] { same(16, 1023, 1021); }));
    CHECK(Throws<std::invalid_argument>([&] { w.Build([](TextureAtlasScope&) {}); }));
}

TEST(TextureAtlasSpritesDrawInOrderAtTheirDensity) {
    AtlasWindow w;
    struct Seen { int index; Size size; float density, fontScale; LayoutDirection direction; Offset origin; };
    std::vector<Seen> seen;
    bool returned = false;
    const auto probe = [&](int index) {
        return [&, index](DrawScope& s) {
            CHECK(returned);
            const gfx::Matrix& m = s.CurrentTransform();
            seen.push_back({ index, s.GetSize(), s.density, s.fontScale, s.Direction(), { m.e, m.f } });
            // What a sprite changes does not reach the next one.
            s.SetDirection(LayoutDirection::Ltr);
            s.Translate({ 500, 500 });
        };
    };
    const auto atlas = w.Build([&](TextureAtlasScope& s) {
        CHECK(s.GetDensity().density == 3 && s.GetLayoutDirection() == LayoutDirection::Rtl);
        s.AddSprite(Dps(16, 8), probe(0));
        s.AddSprite(Dps(400, 100), probe(1));   // 1200 x 300 px: scaled to 1024 px
        s.AddSprite(Dps(100, 400), probe(2));
        returned = true;
    }, { 3, 1.5f }, LayoutDirection::Rtl);
    CHECK(seen.size() == 3 && ValidPacking(atlas));
    if (seen.size() != 3) return;
    for (int i = 0; i < 3; ++i) {
        const auto& s = seen[std::size_t(i)];
        const IntOffset at = atlas.GetSpriteOffset(i);
        CHECK(s.index == i && s.direction == LayoutDirection::Rtl && s.fontScale == 1.5f);
        CHECK(s.origin == (Offset{ float(at.x), float(at.y) }) && s.size == (Size{ float(atlas.GetSpriteSize(i).width), float(atlas.GetSpriteSize(i).height) }));
    }
    CHECK(seen[0].size == (Size{ 48, 24 }) && seen[0].density == 3);
    CHECK(seen[1].size == (Size{ 1024, 256 }) && seen[2].size == (Size{ 256, 1024 }));
    CHECK_NEAR(seen[1].density * 400, 1024, 0.01);

    const auto extremes = w.Build([&](TextureAtlasScope& s) {
        s.AddSprite(Dps(0.2f, 0.2f), kNothing);
        s.AddSprite(Dps(2048, 0.2f), kNothing);
        s.AddSprite(Dps(FLT_MAX, 10), [](DrawScope& d) { CHECK(d.density > 0 && std::isfinite(d.density)); });
    }, { 2, 1 });
    CHECK(extremes.GetSpriteSize(0) == (IntSize{ 1, 1 }) && extremes.GetSpriteSize(1) == (IntSize{ 1024, 1 }) && extremes.GetSpriteSize(2) == (IntSize{ 1024, 1 }));
    for (DpSize bad : { Dps(0, 1), Dps(1, -1), Dps(INFINITY, 1), Dps(1, NAN), DpSize::Unspecified() })
        CHECK(Throws<std::invalid_argument>([&] { w.Build([&](TextureAtlasScope& s) { s.AddSprite(bad, kNothing); }); }));
}

TEST(TextureAtlasImagesAndScopeUse) {
    AtlasWindow w;
    const auto atlas = w.Build([](TextureAtlasScope& s) {
        s.AddImage(Blank(32, 16));              // its pixels, whatever the density
        s.AddImage(Blank(16, 16), Dps(20, 10));
        s.AddImage(Blank(2048, 512));
        s.AddImage(Blank(2048, 1));
    }, { 2, 1 });
    CHECK(atlas.GetSpriteSize(0) == (IntSize{ 32, 16 }) && atlas.GetSpriteSize(1) == (IntSize{ 40, 20 }));
    CHECK(atlas.GetSpriteSize(2) == (IntSize{ 1024, 256 }) && atlas.GetSpriteSize(3) == (IntSize{ 1024, 1 }));
    TextureAtlasScope* kept = nullptr;
    int refused = 0;
    w.Build([&](TextureAtlasScope& s) {
        kept = &s;
        s.AddSprite([&](DrawScope&) {
            refused += Throws<std::logic_error>([&] { kept->AddSprite(kNothing); });
            refused += Throws<std::logic_error>([&] { (void)kept->GetDensity(); });
        });
    });
    CHECK(refused == 2);
}

TEST(TextureAtlasText) {
    AtlasWindow w;
    test::FakeText text;
    TextMeasurer measurer(&text, { 1, 1 }, LayoutDirection::Ltr);
    const auto measured = [&](float sp, Density d) { return measurer.Measure("ab", TextStyle(sp), text::TextOverflow::Visible, true, INT_MAX, Constraints{}, std::nullopt, d).Size(); };
    for (Density d : { Density{ 1, 1 }, Density{ 2, 1 }, Density{ 1, 1.5f } }) {
        const auto atlas = w.Build([&](TextureAtlasScope& s) {
            s.AddText(measurer, "ab");
            s.AddText(measurer, "ab", TextStyle(20));
            s.AddText(measurer, "");
            s.AddText(measurer, "ab", {}, Dps(80, 40));
        }, d);
        CHECK(atlas.GetSpriteSize(0) == measured(d.DpToSp(Dp(48)), d));   // 48 dp, whatever the font scale
        CHECK(atlas.GetSpriteSize(1) == measured(20, d));
        CHECK(atlas.GetSpriteSize(2).width == 1);
        CHECK(atlas.GetSpriteSize(3) == (IntSize{ int(80 * d.density), int(40 * d.density) }));
    }
    CHECK(Throws<std::invalid_argument>([&] { w.Build([&](TextureAtlasScope& s) { s.AddText(measurer, "a", {}, Dps(0, 5)); }); }));
}

TEST(RememberTextureAtlasRebuildsOnKeysDensityAndTheRenderer) {
    AtlasWindow w;
    w.pixels = false;   // composed before the window has a surface
    rt::Composition comp(w.owner.Root(), rt::Dispatcher::Main());
    rt::State<int> tick{ 0 }, key{ 0 };
    rt::State<float> density{ 1 };
    int builds = 0;
    std::optional<TextureAtlas> atlas;
    comp.SetContent([&] {
        (void)tick.Get();
        comp.Provide(ui::LocalOwner, static_cast<Owner*>(&w.owner), [&] {
            comp.Provide(ui::LocalDensity, Density{ density.Get(), 1 }, [&] {
                atlas = RememberTextureAtlas([&](TextureAtlasScope& s) { ++builds; s.AddSprite(Dps(10, 10), kNothing); }, rt::Keys(key.Get()));
            });
        });
    });
    const auto settle = [&] { rt::Dispatcher::Main().RunPending(); rt::Composition::RecomposeAll(); };
    settle();
    CHECK(atlas && !atlas->IsRendered() && atlas->GetSpriteSize(0) == (IntSize{ 10, 10 }) && builds == 1);
    w.pixels = true;
    w.owner.OnRendererReady();
    settle();
    CHECK(atlas->IsRendered() && builds == 2 && w.renders == 1);
    // Drawn: neither another surface nor a recomposition builds it again.
    const TextureAtlas drawn = *atlas;
    w.owner.OnRendererReady();
    tick.Set(1);
    settle();
    CHECK(*atlas == drawn && builds == 2);
    key.Set(1);
    settle();
    CHECK(!(*atlas == drawn) && builds == 3);
    density.Set(2);
    settle();
    CHECK(atlas->GetSpriteSize(0) == (IntSize{ 20, 20 }) && builds == 4);
}
