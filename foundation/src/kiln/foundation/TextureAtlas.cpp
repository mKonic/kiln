#include "kiln/foundation/TextureAtlas.h"

#include "kiln/ui/LayoutNode.h"
#include "kiln/ui/Locals.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <format>
#include <numeric>
#include <optional>
#include <stdexcept>

namespace kiln::foundation {

    using ui::Density;
    using ui::Dp;
    using ui::DpSize;
    using ui::DrawScope;
    using ui::IntRect;
    using ui::IntSize;
    using ui::Offset;
    using ui::Size;

    namespace {
        constexpr int kMaxSprite = 1024, kMaxAtlas = 4096;
        constexpr int kSpacing = 1;   // transparent pixels around a sprite, so filtering does not reach its neighbours
        constexpr Dp kDefaultTextSize{ 48 };
        constexpr float kDefaultTextRatio = 0.8f;

        std::string TooLarge(std::size_t count) {
            return std::format("TextureAtlas for {} sprites exceeds maximum {}x{}px; reduce sprite count or sprite sizes", count, kMaxAtlas, kMaxAtlas);
        }

        // First-fit decreasing height: onto the first shelf with room, else a new one below.
        // Empty when they don't fit in height.
        std::optional<IntSize> PackShelves(const std::vector<IntSize>& sizes, const std::vector<std::size_t>& order, int maxWidth, std::vector<IntRect>& bounds) {
            struct Shelf { int top, used; };
            std::vector<Shelf> shelves;
            IntSize atlas;
            for (std::size_t i : order) {
                const int w = sizes[i].width + kSpacing * 2, h = sizes[i].height + kSpacing * 2;
                auto shelf = std::ranges::find_if(shelves, [&](const Shelf& s) { return s.used + w <= maxWidth; });
                if (shelf == shelves.end()) {
                    if (atlas.height > kMaxAtlas - h) return std::nullopt;
                    shelves.push_back({ atlas.height, 0 });
                    shelf = shelves.end() - 1;
                    atlas.height += h;
                }
                const int left = shelf->used + kSpacing, top = shelf->top + kSpacing;
                bounds[i] = { left, top, left + sizes[i].width, top + sizes[i].height };
                shelf->used += w;
                atlas.width = std::max(atlas.width, shelf->used);
            }
            return atlas;
        }

        IntSize Pack(const std::vector<IntSize>& sizes, std::vector<IntRect>& bounds) {
            std::int64_t area = 0;
            int widest = 0;
            for (const IntSize& s : sizes) {
                area += std::int64_t(s.width + kSpacing * 2) * (s.height + kSpacing * 2);
                if (area > std::int64_t(kMaxAtlas) * kMaxAtlas) throw std::invalid_argument(TooLarge(sizes.size()));
                widest = std::max(widest, s.width + kSpacing * 2);
            }
            std::vector<std::size_t> order(sizes.size());
            std::iota(order.begin(), order.end(), std::size_t(0));
            std::ranges::sort(order, [&](std::size_t a, std::size_t b) {
                if (sizes[a].height != sizes[b].height) return sizes[a].height > sizes[b].height;
                if (sizes[a].width != sizes[b].width) return sizes[a].width > sizes[b].width;
                return a < b;
            });
            const int width = std::min(std::max(widest, int(std::ceil(std::sqrt(double(area))))), kMaxAtlas);
            auto atlas = PackShelves(sizes, order, width, bounds);
            if (!atlas && width < kMaxAtlas) atlas = PackShelves(sizes, order, kMaxAtlas, bounds);
            if (!atlas) throw std::invalid_argument(TooLarge(sizes.size()));
            return *atlas;
        }

        TextStyle Resolved(TextStyle style, float defaultFontSizeSp) {
            if (!style.span.brush && !style.span.color.Specified()) style.span.color = ui::Color::White();
            style.span.fontSize = style.span.fontSize.TakeOrElse(text::Sp(defaultFontSizeSp));
            if (style.paragraph.textAlign == text::TextAlign::Unspecified) style.paragraph.textAlign = text::TextAlign::Center;
            return style;
        }
    }

    TextureAtlas::TextureAtlas(gfx::ImageBitmap image, const std::vector<IntRect>& spriteBounds) {
        if (spriteBounds.empty()) throw std::invalid_argument("spriteBounds cannot be empty");
        for (std::size_t i = 0; i < spriteBounds.size(); ++i) {
            const IntRect& r = spriteBounds[i];
            if (r.left < 0 || r.top < 0 || r.Empty() || r.right > image.Width() || r.bottom > image.Height())
                throw std::invalid_argument(std::format("Sprite {} bounds ({}, {}, {}, {}) must satisfy 0 <= left < right <= {} and 0 <= top < bottom <= {}", i,
                                                        r.left, r.top, r.right, r.bottom, image.Width(), image.Height()));
        }
        m_Data = std::make_shared<const Data>(std::move(image), spriteBounds);
    }

    const IntRect& TextureAtlas::GetSpriteBounds(int spriteIndex) const {
        if (spriteIndex < 0 || spriteIndex >= SpriteCount())
            throw std::invalid_argument(std::format("spriteIndex ({}) must be in range [0, {})", spriteIndex, SpriteCount()));
        return m_Data->bounds[std::size_t(spriteIndex)];
    }

    void TextureAtlasScope::EnsureNotConsumed() const {
        if (m_Consumed) throw std::logic_error("Cannot use TextureAtlasScope outside the BuildTextureAtlas or RememberTextureAtlas block.");
    }

    void TextureAtlasScope::AddEntry(float widthPx, float heightPx, kiln::Function<void(DrawScope&)> onDraw) {
        const float scale = std::min(1.0f, float(kMaxSprite) / std::max(widthPx, heightPx));
        const auto px = [scale](float v) { return std::clamp(ui::RoundJava(v * scale), 1, kMaxSprite); };
        Density density = m_Density;
        if (scale < 1 && density.density * scale > 0) density.density *= scale;
        m_Sprites.push_back({ { px(widthPx), px(heightPx) }, density, std::move(onDraw) });
    }

    void TextureAtlasScope::AddSprite(DpSize size, kiln::Function<void(DrawScope&)> onDraw) {
        EnsureNotConsumed();
        if (!(size.width.value > 0) || !(size.height.value > 0) || !std::isfinite(size.width.value) || !std::isfinite(size.height.value))
            throw std::invalid_argument(std::format("size ({} x {}) must have finite positive width and height", size.width.value, size.height.value));
        AddEntry(std::min(m_Density.ToPx(size.width), FLT_MAX), std::min(m_Density.ToPx(size.height), FLT_MAX), std::move(onDraw));
    }

    void TextureAtlasScope::AddImage(gfx::ImageBitmap image, DpSize size) {
        EnsureNotConsumed();
        const float w = float(image.Width()), h = float(image.Height());
        kiln::Function<void(DrawScope&)> draw = [image = std::move(image), w, h](DrawScope& s) { s.DrawImage(image, { 0, 0, w, h }, {}, s.GetSize()); };
        if (!size.Specified()) AddEntry(w, h, std::move(draw));
        else AddSprite(size, std::move(draw));
    }

    void TextureAtlasScope::AddText(TextMeasurer& measurer, const std::string& text, const TextStyle& style, DpSize size) {
        EnsureNotConsumed();
        if (size.Specified()) {
            AddSprite(size, [&measurer, text, style, direction = m_Direction](DrawScope& s) {
                const Size px = s.GetSize();
                const auto width = ui::Constraints::FixedWidth(ui::RoundJava(px.width));
                const TextLayoutResult layout = measurer.Measure(text, Resolved(style, s.PxToSp(std::min(px.width, px.height) * kDefaultTextRatio)),
                                                                 text::TextOverflow::Visible, true, INT_MAX, width, direction, static_cast<const Density&>(s));
                DrawText(s, layout, ui::Color::Unspecified(), { 0, (px.height - float(layout.Size().height)) / 2 });
            });
            return;
        }
        const TextLayoutResult layout = measurer.Measure(text, Resolved(style, m_Density.DpToSp(kDefaultTextSize)), text::TextOverflow::Visible, true, INT_MAX, {},
                                                         m_Direction, m_Density);
        const IntSize measured = layout.Size();
        if (measured.width <= 0 || measured.height <= 0) {
            AddEntry(1, 1, [](DrawScope&) {});
            return;
        }
        AddEntry(float(measured.width), float(measured.height), [layout](DrawScope& s) {
            const Size px = s.GetSize();
            const float w = float(layout.Size().width), h = float(layout.Size().height), scale = std::min(px.width / w, px.height / h);
            if (scale < 1) {
                s.Translate({ (px.width - w * scale) / 2, (px.height - h * scale) / 2 });
                s.Scale(scale, scale, {});
            }
            DrawText(s, layout);
        });
    }

    TextureAtlas BuildTextureAtlas(const ui::Owner& owner, Density density, ui::LayoutDirection layoutDirection,
                                   const kiln::Function<void(TextureAtlasScope&)>& block) {
        TextureAtlasScope scope(density, layoutDirection);
        {
            struct Consume { bool& consumed; ~Consume() { consumed = true; } } consume{ scope.m_Consumed };
            block(scope);
        }
        const auto& sprites = scope.m_Sprites;
        if (sprites.empty()) throw std::invalid_argument("TextureAtlas requires at least one sprite");
        std::vector<IntSize> sizes;
        for (const auto& s : sprites) sizes.push_back(s.size);
        TextureAtlas::Data data;
        data.bounds.resize(sprites.size());
        const IntSize size = Pack(sizes, data.bounds);
        std::vector<std::uint8_t> pixels = owner.RenderToPixels(size.width, size.height, [&](DrawScope& s) {
            for (std::size_t i = 0; i < sprites.size(); ++i) {
                const IntRect& r = data.bounds[i];
                static_cast<Density&>(s) = sprites[i].density;
                s.SetDirection(layoutDirection);
                s.SetSize({ float(r.Width()), float(r.Height()) });
                s.Save();
                s.Translate({ float(r.left), float(r.top) });
                s.ClipRect({ 0, 0, float(r.Width()), float(r.Height()) });
                sprites[i].draw(s);
                s.Restore();
            }
        });
        data.rendered = !pixels.empty();
        if (!data.rendered) pixels.resize(std::size_t(size.width) * std::size_t(size.height) * 4);
        data.image = gfx::ImageBitmap::FromPixels(size.width, size.height, pixels, true);
        return TextureAtlas(std::move(data));
    }

    const TextureAtlas& RememberTextureAtlas(const kiln::Function<void(TextureAtlasScope&)>& block, rt::Keys keys, rt::Key key) {
        rt::Composition* c = rt::Composition::Current();
        const Density density = c->Read(ui::LocalDensity);
        const ui::LayoutDirection direction = c->Read(ui::LocalLayoutDirection);
        ui::Owner* owner = c->Read(ui::LocalOwner);
        if (!owner) throw std::logic_error("RememberTextureAtlas needs a window");
        struct Holder { std::optional<TextureAtlas> atlas; int generation = 0; };
        for (std::size_t h : rt::Keys(density.density, density.fontScale, int(direction), reinterpret_cast<std::uintptr_t>(owner)).hashes) keys.hashes.push_back(h);
        Holder& holder = c->RememberNew<Holder>(std::move(keys), key);
        const auto build = [&](int generation) {
            holder.atlas = BuildTextureAtlas(*owner, density, direction, block);
            holder.generation = generation;
        };
        if (!holder.atlas) build(0);
        // Reading the generation composes this again when the window can draw.
        if (!holder.atlas->IsRendered())
            if (const int generation = owner->RendererGeneration(); generation != holder.generation) build(generation);
        return *holder.atlas;
    }

}
