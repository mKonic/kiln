#include "kiln/glass/Materials.h"

namespace kiln::glass {

    using M = ui::GlassLayers;
    using B = M::Blend;

    // From Atrium OS's design tokens.
    const ui::GlassLayers* MaterialOf(GlassMaterial material, bool dark) {
        static const M kSmall{ 6.0f, 2.0f, 0.8f, 0.4f,
            { { B::Luminosity, 0.9733f, 0.2f }, { B::Normal, 0.0f, 0.25f }, { B::Normal, 1.0f, 0.25f }, { B::PlusLighter, 0.2667f, 0.6f } },
            {
                { false, 0.0f, 8.0f, 15.0f, 0.0f, 0.0f, 0.02f, B::Normal },
                { false, 0.0f, 0.0f, 0.0f, 0.5f, 0.86f, 1.0f, B::PlusDarker },
                { false, -1.25f, 0.0f, 0.0f, -0.75f, 0.8588f, 1.0f, B::PlusDarker },
                { false, 1.25f, 0.0f, 0.0f, -0.75f, 0.8588f, 1.0f, B::PlusDarker },
                { true, -20.0f, 0.0f, 20.0f, -30.0f, 0.851f, 1.0f, B::PlusDarker },
                { true, 20.0f, 0.0f, 20.0f, -30.0f, 0.85f, 1.0f, B::PlusDarker },
                { true, 0.0f, -4.0f, 0.5f, -4.0f, 0.4f, 1.0f, B::PlusLighter },
                { true, 0.0f, 4.0f, 0.5f, -4.0f, 0.4f, 1.0f, B::PlusLighter },
                { true, 0.0f, -1.0f, 0.0f, 0.0f, 0.09f, 1.0f, B::PlusLighter },
                { true, 0.0f, 1.0f, 0.0f, 0.0f, 0.0902f, 1.0f, B::PlusLighter },
                { true, 0.0f, 40.0f, 30.0f, -40.0f, 0.9f, 1.0f, B::PlusDarker },
                { true, 0.0f, -40.0f, 10.0f, -40.0f, 0.1569f, 1.0f, B::PlusLighter },
                { true, 0.0f, 40.0f, 10.0f, -40.0f, 0.1567f, 1.0f, B::PlusLighter },
            } };
        static const M kSmallDark{ 6.0f, 1.0f, 0.8f, 0.4f,
            { { B::Screen, 0.0f, 1.0f }, { B::Normal, 0.6f, 0.17f } },
            {
                { true, 20.0f, 0.0f, 20.0f, -30.0f, 0.698f, 1.0f, B::PlusDarker },
                { true, -20.0f, 0.0f, 20.0f, -30.0f, 0.699f, 1.0f, B::PlusDarker },
                { true, 0.0f, -4.0f, 0.5f, -4.0f, 0.4f, 1.0f, B::PlusLighter },
                { true, 0.0f, 4.0f, 0.5f, -4.0f, 0.4f, 1.0f, B::PlusLighter },
                { true, 0.0f, -1.0f, 0.0f, 0.0f, 0.09f, 1.0f, B::PlusLighter },
                { true, 0.0f, 1.0f, 0.0f, 0.0f, 0.0902f, 1.0f, B::PlusLighter },
                { true, 0.0f, -40.0f, 10.0f, -40.0f, 0.102f, 1.0f, B::PlusLighter },
                { true, 0.0f, 40.0f, 10.0f, -40.0f, 0.1f, 1.0f, B::PlusLighter },
                { false, 0.0f, 8.0f, 15.0f, 0.0f, 0.0f, 0.04f, B::Normal },
                { false, 0.0f, 0.0f, 0.0f, 0.5f, 0.749f, 1.0f, B::PlusDarker },
                { false, -1.25f, 0.0f, 0.0f, -0.75f, 0.749f, 1.0f, B::PlusDarker },
                { false, 1.25f, 0.0f, 0.0f, -0.75f, 0.749f, 1.0f, B::PlusDarker },
            } };
        static const M kMedium{ 15.0f, 1.4f, 0.9f, 0.3f,
            { { B::Lighten, 0.8f, 0.7f }, { B::Darken, 0.749f, 0.1f } },
            {
                { true, 0.0f, -4.0f, 2.0f, -4.0f, 0.1529f, 1.0f, B::PlusLighter },
                { true, 0.0f, 4.0f, 8.0f, -4.0f, 0.1529f, 1.0f, B::PlusLighter },
                { true, 0.0f, -1.0f, 1.5f, -0.5f, 0.1529f, 1.0f, B::PlusLighter },
                { true, 0.0f, 1.0f, 1.5f, -0.5f, 0.1529f, 1.0f, B::PlusLighter },
                { true, 0.0f, 2.0f, 0.25f, -1.2f, 1.0f, 1.0f, B::Normal },
                { false, 0.0f, 18.0f, 46.0f, 0.0f, 0.0f, 0.25f, B::Normal },
                { false, 0.0f, 0.0f, 0.3f, 0.3f, 0.8588f, 1.0f, B::PlusDarker },
                { false, -1.25f, 0.0f, 0.0f, -0.75f, 0.8588f, 1.0f, B::PlusDarker },
                { false, 1.25f, 0.0f, 0.0f, -0.75f, 0.8588f, 1.0f, B::PlusDarker },
            } };
        static const M kMediumDark{ 30.0f, 1.2f, 0.9f, 0.3f,
            { { B::Normal, 0.102f, 0.3f }, { B::Luminosity, 0.102f, 0.3f }, { B::Lighten, 0.102f, 1.0f } },
            {
                { true, 0.0f, -4.0f, 8.0f, -4.0f, 0.1333f, 1.0f, B::PlusLighter },
                { true, 0.0f, 4.0f, 8.0f, -4.0f, 0.1333f, 1.0f, B::PlusLighter },
                { true, 0.0f, -1.0f, 1.5f, -0.5f, 0.25f, 1.0f, B::PlusLighter },
                { true, 0.0f, 1.0f, 1.5f, -0.5f, 0.251f, 1.0f, B::PlusLighter },
                { true, 0.0f, 2.0f, 0.2f, -1.2f, 1.0f, 0.2f, B::Normal },
                { false, 0.0f, 18.0f, 48.0f, 0.0f, 0.0f, 0.45f, B::Normal },
                { false, 0.0f, 0.0f, 0.3f, 0.3f, 0.651f, 1.0f, B::PlusDarker },
                { false, -1.25f, 0.0f, 0.0f, -0.75f, 0.651f, 1.0f, B::PlusDarker },
                { false, 1.25f, 0.0f, 0.0f, -0.75f, 0.65f, 1.0f, B::PlusDarker },
            } };
        static const M kLarge{ 30.0f, 1.4f, 0.9f, 0.3f,
            { { B::Lighten, 1.0f, 0.7f }, { B::Darken, 0.749f, 0.1f } },
            {
                { true, 0.0f, -4.0f, 2.0f, -4.0f, 0.1529f, 1.0f, B::PlusLighter },
                { true, 0.0f, 4.0f, 8.0f, -4.0f, 0.1529f, 1.0f, B::PlusLighter },
                { true, 0.0f, -1.0f, 1.5f, -0.5f, 0.1529f, 1.0f, B::PlusLighter },
                { true, 0.0f, 1.0f, 1.5f, -0.5f, 0.1529f, 1.0f, B::PlusLighter },
                { true, 0.0f, 2.0f, 0.25f, -1.2f, 1.0f, 1.0f, B::Normal },
                { false, 0.0f, 18.0f, 46.0f, 0.0f, 0.0f, 0.25f, B::Normal },
                { false, 0.0f, 0.0f, 0.3f, 0.3f, 0.8588f, 1.0f, B::PlusDarker },
                { false, -1.25f, 0.0f, 0.0f, -0.75f, 0.749f, 1.0f, B::PlusDarker },
                { false, 1.25f, 0.0f, 0.0f, -0.75f, 0.749f, 1.0f, B::PlusDarker },
            } };
        static const M kLargeDark{ 30.0f, 1.2f, 0.9f, 0.3f,
            { { B::Normal, 0.102f, 0.5f }, { B::Luminosity, 0.102f, 0.9f }, { B::Lighten, 0.102f, 1.0f } },
            {
                { true, 0.0f, -4.0f, 8.0f, -4.0f, 0.1333f, 1.0f, B::PlusLighter },
                { true, 0.0f, 4.0f, 8.0f, -4.0f, 0.1333f, 1.0f, B::PlusLighter },
                { true, 0.0f, -1.0f, 1.5f, -0.5f, 0.251f, 1.0f, B::PlusLighter },
                { true, 0.0f, 1.0f, 1.5f, -0.5f, 0.251f, 1.0f, B::PlusLighter },
                { true, 0.0f, 2.0f, 0.2f, -1.2f, 1.0f, 0.2f, B::Normal },
                { false, 0.0f, 18.0f, 48.0f, 0.0f, 0.0f, 0.45f, B::Normal },
                { false, 0.0f, 0.0f, 0.3f, 0.3f, 0.0f, 0.5f, B::Normal },
                { false, -1.25f, 0.0f, 0.0f, -0.75f, 0.749f, 1.0f, B::PlusDarker },
                { false, 1.25f, 0.0f, 0.0f, -0.75f, 0.749f, 1.0f, B::PlusDarker },
            } };
        static const M kClear{ 3.0f, 1.0f, 0.5f, 0.2f,
            { { B::Luminosity, 0.9733f, 0.12f } },
            {
                { false, 0.0f, 8.0f, 15.0f, 0.0f, 0.0f, 0.02f, B::Normal },
                { false, 0.0f, 0.0f, 0.0f, 0.5f, 0.85f, 1.0f, B::PlusDarker },
                { false, -1.25f, 0.0f, 0.0f, -0.75f, 0.8f, 1.0f, B::PlusDarker },
                { false, 1.25f, 0.0f, 0.0f, -0.75f, 0.8f, 1.0f, B::PlusDarker },
                { true, -20.0f, 0.0f, 20.0f, -30.0f, 0.851f, 1.0f, B::PlusDarker },
                { true, 20.0f, 0.0f, 20.0f, -30.0f, 0.85f, 1.0f, B::PlusDarker },
                { true, 0.0f, -4.0f, 0.5f, -4.0f, 0.4f, 1.0f, B::PlusLighter },
                { true, 0.0f, 4.0f, 0.5f, -4.0f, 0.4f, 1.0f, B::PlusLighter },
                { true, 0.0f, 40.0f, 30.0f, -40.0f, 0.9f, 1.0f, B::PlusDarker },
                { true, 0.0f, -1.0f, 0.0f, 0.0f, 0.2f, 1.0f, B::PlusLighter },
                { true, 0.0f, 1.0f, 0.0f, 0.0f, 0.2f, 1.0f, B::PlusLighter },
                { true, 0.0f, -40.0f, 20.0f, -40.0f, 0.251f, 1.0f, B::PlusLighter },
                { true, 0.0f, 40.0f, 20.0f, -40.0f, 0.25f, 1.0f, B::PlusLighter },
            } };
        switch (material) {
            case GlassMaterial::Small: return dark ? &kSmallDark : &kSmall;
            case GlassMaterial::Medium: return dark ? &kMediumDark : &kMedium;
            case GlassMaterial::Large: return dark ? &kLargeDark : &kLarge;
            case GlassMaterial::Clear: return &kClear;
            case GlassMaterial::None: break;
        }
        return nullptr;
    }

}
