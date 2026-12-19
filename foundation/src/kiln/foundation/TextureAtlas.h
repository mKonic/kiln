#pragma once

// TextureAtlas (ui-graphics TextureAtlas.kt, ui-text TextureAtlasText.kt, ui TextureAtlasHelper.kt):
// many small drawings packed into one image, each a sprite known by its index. Particles draw
// from one.

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/text/TextMeasurer.h"
#include "kiln/graphics/Image.h"
#include "kiln/ui/Draw.h"

#include <memory>
#include <vector>

namespace kiln::ui { class Owner; }

namespace kiln::foundation {

    class TextureAtlasScope;

    class TextureAtlas {
    public:
        // An image packed already: every sprite's pixels in it (left and top inside, right and
        // bottom outside). Throws std::invalid_argument when there are none, or one is empty or
        // reaches outside the image.
        TextureAtlas(gfx::ImageBitmap image, const std::vector<ui::IntRect>& spriteBounds);

        const gfx::ImageBitmap& Image() const { return m_Data->image; }
        int SpriteCount() const { return int(m_Data->bounds.size()); }
        // Where a sprite is in the image; throws std::invalid_argument past the last one.
        const ui::IntRect& GetSpriteBounds(int spriteIndex) const;
        int GetSpriteLeft(int spriteIndex) const { return GetSpriteBounds(spriteIndex).left; }
        int GetSpriteTop(int spriteIndex) const { return GetSpriteBounds(spriteIndex).top; }
        int GetSpriteRight(int spriteIndex) const { return GetSpriteBounds(spriteIndex).right; }
        int GetSpriteBottom(int spriteIndex) const { return GetSpriteBounds(spriteIndex).bottom; }
        ui::IntOffset GetSpriteOffset(int spriteIndex) const { const ui::IntRect& r = GetSpriteBounds(spriteIndex); return { r.left, r.top }; }
        ui::IntSize GetSpriteSize(int spriteIndex) const { return GetSpriteBounds(spriteIndex).GetSize(); }
        // False when the window had no renderer to draw the sprites with (before its surface
        // exists, or while it is gone): the sprites have their places but are transparent.
        bool IsRendered() const { return m_Data->rendered; }
        bool operator==(const TextureAtlas& o) const {
            return m_Data == o.m_Data || (m_Data->image == o.m_Data->image && m_Data->bounds == o.m_Data->bounds);
        }

    private:
        friend TextureAtlas BuildTextureAtlas(const ui::Owner&, ui::Density, ui::LayoutDirection, const kiln::Function<void(TextureAtlasScope&)>&);
        struct Data { gfx::ImageBitmap image; std::vector<ui::IntRect> bounds; bool rendered = true; };
        explicit TextureAtlas(Data data) : m_Data(std::make_shared<const Data>(std::move(data))) {}
        std::shared_ptr<const Data> m_Data;
    };

    // Adds sprites, numbered from 0 in the order added. Valid only inside the block it is given
    // to (and not while a sprite draws): std::logic_error otherwise.
    class TextureAtlasScope {
    public:
        const ui::Density& GetDensity() const { EnsureNotConsumed(); return m_Density; }
        ui::LayoutDirection GetLayoutDirection() const { EnsureNotConsumed(); return m_Direction; }
        // A sprite drawn by `onDraw`, after the block returns, clipped to its size. One larger
        // than 1024 px is scaled down to it, its density with it. Throws std::invalid_argument
        // unless the size is finite and positive.
        void AddSprite(ui::DpSize size, kiln::Function<void(ui::DrawScope&)> onDraw);
        void AddSprite(kiln::Function<void(ui::DrawScope&)> onDraw) { AddSprite({ ui::Dp(64), ui::Dp(64) }, std::move(onDraw)); }
        // An image at its own pixel size, or stretched to `size`.
        void AddImage(gfx::ImageBitmap image, ui::DpSize size = ui::DpSize::Unspecified());
        // Text (an emoji, say) at its measured size, 48 dp unless the style has a size; with
        // `size`, centred in it at 80% of its smaller side. White unless the style has a colour.
        void AddText(TextMeasurer& measurer, const std::string& text, const TextStyle& style = {}, ui::DpSize size = ui::DpSize::Unspecified());

    private:
        friend TextureAtlas BuildTextureAtlas(const ui::Owner&, ui::Density, ui::LayoutDirection, const kiln::Function<void(TextureAtlasScope&)>&);
        struct Sprite {
            ui::IntSize size;
            ui::Density density;
            kiln::Function<void(ui::DrawScope&)> draw;
        };
        TextureAtlasScope(ui::Density density, ui::LayoutDirection direction) : m_Density(density), m_Direction(direction) {}
        void AddEntry(float widthPx, float heightPx, kiln::Function<void(ui::DrawScope&)> onDraw);
        void EnsureNotConsumed() const;
        ui::Density m_Density;
        ui::LayoutDirection m_Direction;
        std::vector<Sprite> m_Sprites;
        bool m_Consumed = false;
    };

    // buildTextureAtlas: draws the sprites with the owner's renderer, on the UI thread. Throws
    // std::invalid_argument without a sprite, or when they don't fit in 4096 x 4096 px.
    TextureAtlas BuildTextureAtlas(const ui::Owner& owner, ui::Density density, ui::LayoutDirection layoutDirection,
                                   const kiln::Function<void(TextureAtlasScope&)>& block);
    // rememberTextureAtlas: built again when the density, the layout direction or `keys` change
    // (pass what the block captures), and once the window can draw if it could not yet.
    const TextureAtlas& RememberTextureAtlas(const kiln::Function<void(TextureAtlasScope&)>& block, rt::Keys keys = {}, rt::Key key = {});

}
