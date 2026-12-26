#include "kiln/glass/Materials.h"

#include "kiln/animation/Animatable.h"
#include "kiln/runtime/Task.h"
#include "kiln/ui/Configuration.h"
#include "kiln/ui/LayoutNode.h"
#include "kiln/ui/Pointer.h"

#include <algorithm>
#include <cmath>

namespace kiln::glass {

    using ui::GlassOptics;
    using ui::GlassPiece;
    using ui::Offset;
    using ui::Rect;
    using ui::Size;

    namespace {

        float Mix(float a, float b, float t) { return a + (b - a) * t; }

        float RelativeLuminance(Color c) {
            const auto linear = [](std::uint32_t v) {
                const float x = float(v & 0xff) / 255.0f;
                return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
            };
            return 0.2126f * linear(c.argb >> 16) + 0.7152f * linear(c.argb >> 8) + 0.0722f * linear(c.argb);
        }

        const char kGlassKey = 0;

        struct GlassParams {
            GlassStyle style;
            GlassLook look;
            CornerShape shape;
            bool dark = false;
            float strength = 0;
            std::shared_ptr<foundation::MutableInteractionSource> source;
            std::shared_ptr<GlassInk> ink;
            bool operator==(const GlassParams&) const = default;
        };

        struct Look {
            GlassLook look;
            bool dark;
            float strength;
            bool operator==(const Look&) const = default;
        };

        class GlassGroupNode;

        class GlassNode final : public ui::ModifierNode, public ui::DrawModifier, public ui::PointerInputModifier, public ui::TraversableNode {
        public:
            GlassParams params;
            explicit GlassNode(GlassParams p) : params(std::move(p)), m_Visible(params.style), m_Look(params.look), m_Presence(Shown() ? 1.0f : 0.0f) {}
            void OnParamsChanged() {
                if (Shown()) { m_Visible = params.style; m_Look = params.look; }   // what it leaves as when it goes
                if (const float to = Shown() ? 1.0f : 0.0f; m_Presence.Target()[0] != to)
                    m_PresenceJob = rt::Launch(rt::Dispatcher::Main(), Run(&m_Presence, anim::Vec{ to, 0, 0, 0 }, anim::Spring(1.0f, 500.0f, 0.004f)));
                if (IsAttached()) Listen();
                if (!params.style.interactive) Release();
                InvalidateDraw();
            }
            void OnAttach() override { Listen(); }
            void OnDetach() override {
                Unlisten();
                m_PressJob = {};
                m_PullJob = {};
                m_PresenceJob = {};
                m_Presence.SnapTo(Shown() ? 1.0f : 0.0f);
                m_Press.SnapTo(0.0f);
                m_Pull.SnapTo(anim::Vec{});
                m_Down = false;
            }
            ui::DrawModifier* AsDraw() override { return this; }
            ui::PointerInputModifier* AsPointerInput() override { return params.style.interactive && !params.source ? this : nullptr; }
            ui::TraversableNode* AsTraversable() override { return this; }
            const void* TraverseKey() const override { return &kGlassKey; }

            void Draw(ui::ContentDrawScope& s) override {
                const Size size = s.GetSize();
                gfx::Matrix pressed;
                const bool moved = LayerTransform(size, pressed);
                if (moved) { s.Save(); s.Concat(pressed); }
                if (Visible() && !InGroup()) {
                    const GlassPiece piece = Piece(size, s);
                    s.Record([piece, look = LookNow(), density = static_cast<const ui::Density&>(s), side = size.MinDimension()](ui::DrawScope& d) {
                        d.DrawGlass({ piece }, GlassOpticsFor(look.look, look.dark, look.strength, d.HighContrastText(), side, density));
                    });
                }
                s.DrawContent();
                if (moved) s.Restore();
            }

            // The element, glass and content, grows a few dp and leans towards the finger.
            bool LayerTransform(Size size, gfx::Matrix& out) const override {
                const float press = m_Press.Float();
                const anim::Vec pull = m_Pull.Value();
                if (!params.style.interactive || (press == 0 && pull[0] == 0 && pull[1] == 0) || size.width <= 0 || size.height <= 0) return false;
                const ui::Density d = ui::RequireDensity(*this);
                const float grow = d.ToPx(Dp(5)) * press, reach = d.ToPx(Dp(6));
                const float x = std::tanh(pull[0] / d.ToPx(Dp(60))) * reach, y = std::tanh(pull[1] / d.ToPx(Dp(60))) * reach;
                const float sx = std::min(1 + (grow + std::abs(x) - std::abs(y) * 0.5f) / size.width, 1.25f);
                const float sy = std::min(1 + (grow + std::abs(y) - std::abs(x) * 0.5f) / size.height, 1.25f);
                out = { sx, 0, 0, sy, x + (1 - sx) * size.width / 2, y + (1 - sy) * size.height / 2 };
                return true;
            }

            bool Visible() const { return m_Presence.Float() > 0; }
            Look LookNow() const { return { m_Look, params.dark, params.strength }; }

            GlassPiece Piece(Size size, const ui::Density& d) const {
                GlassPiece p;
                p.rect = { 0, 0, size.width, size.height };
                const float half = size.MinDimension() / 2;
                const auto px = [&](Dp r) { return std::clamp(params.shape.percent >= 0 ? size.MinDimension() * params.shape.percent / 100 : d.ToPx(r), 0.0f, half); };
                const bool rtl = ui::RequireLayoutDirection(*this) == ui::LayoutDirection::Rtl;
                const CornerShape& c = params.shape;
                p.radii = { px(rtl ? c.topEnd : c.topStart), px(rtl ? c.topStart : c.topEnd), px(rtl ? c.bottomStart : c.bottomEnd), px(rtl ? c.bottomEnd : c.bottomStart) };
                p.tint = m_Visible.tint.WithAlpha(m_Visible.tint.Alpha() * 0.86f);
                p.presence = std::clamp(m_Presence.Float(), 0.0f, 1.0f);
                p.press = m_At;
                p.probe = ProbeOf(params.ink);
                p.glow = std::clamp(m_Press.Float(), 0.0f, 1.0f);
                p.glowRadius = std::max(size.MinDimension() * 0.9f, d.ToPx(Dp(32)));
                return p;
            }

            void OnPointerEvent(ui::PointerEvent& e, ui::PointerEventPass pass, ui::IntSize) override {
                if (pass != ui::PointerEventPass::Main || e.changes.empty()) return;
                const auto& c = e.changes.front();
                // Positions are inside the transform; the finger's own path is steadier.
                if (c.pressed && !c.previousPressed) {
                    m_From = c.originalEventPosition;
                    Press(c.position);
                } else if (c.pressed && m_Down) {
                    m_At = c.position;
                    const Offset pull = c.originalEventPosition - m_From;
                    m_PullJob = {};
                    m_Pull.SnapTo(anim::Vec{ pull.x, pull.y, 0, 0 });
                } else if (!c.pressed && m_Down) {
                    Release();
                }
            }
            void OnCancelPointerInput() override { Release(); }

        private:
            bool Shown() const { return params.style.visible; }
            bool InGroup() const;
            void Press(Offset at) {
                m_Down = true;
                m_At = at;
                m_PressJob = rt::Launch(rt::Dispatcher::Main(), Run(&m_Press, anim::Vec{ 1, 0, 0, 0 }, anim::Spring(0.7f, 900.0f, 0.001f)));
            }
            void Release() {
                if (!m_Down) return;
                m_Down = false;
                m_PressJob = rt::Launch(rt::Dispatcher::Main(), Run(&m_Press, anim::Vec{}, anim::Spring(0.55f, 380.0f, 0.001f)));
                m_PullJob = rt::Launch(rt::Dispatcher::Main(), Run(&m_Pull, anim::Vec{}, anim::Spring(0.5f, 380.0f, 0.1f)));
            }
            static rt::Task<> Run(anim::Animatable* a, anim::Vec to, anim::SpecPtr spec) { co_await a->AnimateTo(to, std::move(spec)); }
            void Listen() {
                if (m_Listening == params.source) return;
                Unlisten();
                m_Listening = params.source;
                if (m_Listening)
                    m_Token = m_Listening->Subscribe([this](const foundation::Interaction& i) {
                        if (i.kind != foundation::Interaction::Kind::Press || !params.style.interactive) return;
                        if (i.phase == foundation::Interaction::Phase::Start) Press(i.position);
                        else Release();
                    });
            }
            void Unlisten() {
                if (m_Listening) m_Listening->Unsubscribe(m_Token);
                m_Listening = nullptr;
            }

            GlassStyle m_Visible;
            GlassLook m_Look;
            anim::Animatable m_Presence, m_Press{ 0.0f }, m_Pull{ anim::Vec{}, 2 };
            rt::Job m_PresenceJob, m_PressJob, m_PullJob;
            std::shared_ptr<foundation::MutableInteractionSource> m_Listening;
            std::uint64_t m_Token = 0;
            Offset m_At, m_From;
            bool m_Down = false;
        };

        struct GlassGroupParams {
            Dp spacing;
            bool operator==(const GlassGroupParams& o) const { return spacing.value == o.spacing.value; }
        };

        class GlassGroupNode final : public ui::ModifierNode, public ui::DrawModifier, public ui::TraversableNode {
        public:
            GlassGroupParams params;
            explicit GlassGroupNode(GlassGroupParams p) : params(p) {}
            void OnParamsChanged() { InvalidateDraw(); }
            ui::DrawModifier* AsDraw() override { return this; }
            ui::TraversableNode* AsTraversable() override { return this; }
            const void* TraverseKey() const override { return &kGlassKey; }

            void Draw(ui::ContentDrawScope& s) override {
                // Where the pieces are is read each time the frame draws: they move (scrolling,
                // animated layers) without this node drawing again.
                s.Record([this, alive = AliveToken(), density = static_cast<const ui::Density&>(s)](ui::DrawScope& d) {
                    if (!alive.expired() && IsAttached()) DrawPieces(d, density);
                });
                s.DrawContent();
            }

        private:
            // How faded the layers between this group and a piece in it are.
            float FadeOf(const ui::ModifierNode& piece) const {
                float fade = 1;
                const auto layers = [&](const ui::LayoutNode& node, const ui::ModifierNode* from, const ui::ModifierNode* to) {
                    bool inside = !from;
                    for (const ui::ModifierNode* m : node.ModifierNodes()) {
                        if (m == to) break;
                        if (inside)
                            if (auto* draw = const_cast<ui::ModifierNode*>(m)->AsDraw()) fade *= std::clamp(draw->LayerAlpha(), 0.0f, 1.0f);
                        inside |= m == from;
                    }
                };
                const ui::LayoutNode* n = piece.Owner();
                const ui::ModifierNode* to = &piece;
                for (; n && n != Owner(); n = n->Parent(), to = nullptr) layers(*n, nullptr, to);
                if (n) layers(*n, this, to);
                return fade;
            }
            void DrawPieces(ui::DrawScope& d, const ui::Density& density) {
                struct Batch { Look look; std::vector<GlassPiece> pieces; float side = 0; };
                std::vector<Batch> batches;
                const ui::LayoutCoordinates here = ui::RequireLayoutCoordinates(*this);
                ui::TraverseDescendants(*this, &kGlassKey, [&](ui::TraversableNode& t) {
                    auto* glass = dynamic_cast<GlassNode*>(&t);
                    if (!glass) return ui::TraverseDescendantsAction::SkipSubtreeAndContinueTraversal;   // a group of its own
                    if (!glass->Visible()) return ui::TraverseDescendantsAction::ContinueTraversal;
                    const ui::LayoutCoordinates there = ui::RequireLayoutCoordinates(*glass);
                    if (!there.IsAttached()) return ui::TraverseDescendantsAction::ContinueTraversal;
                    const ui::IntSize size = there.Size();
                    GlassPiece p = glass->Piece({ float(size.width), float(size.height) }, density);
                    const Rect local = p.rect;
                    p.rect = here.LocalBoundingBoxOf(there);
                    const float scale = local.Width() > 0 && local.Height() > 0 ? std::min(p.rect.Width() / local.Width(), p.rect.Height() / local.Height()) : 1;
                    for (float& r : p.radii) r *= scale;
                    p.press = here.LocalPositionOf(there, p.press);
                    p.presence *= FadeOf(*glass);
                    p.glowRadius *= scale;
                    const Look look = glass->LookNow();
                    auto it = std::find_if(batches.begin(), batches.end(), [&](const Batch& b) { return b.look == look; });
                    if (it == batches.end()) it = batches.insert(batches.end(), Batch{ look, {}, 0 });
                    it->side = std::max(it->side, std::min(p.rect.Width(), p.rect.Height()));
                    it->pieces.push_back(p);
                    return ui::TraverseDescendantsAction::ContinueTraversal;
                });
                for (Batch& b : batches) {
                    GlassOptics o = GlassOpticsFor(b.look.look, b.look.dark, b.look.strength, d.HighContrastText(), b.side, density);
                    o.merge = 2 * density.ToPx(params.spacing);
                    d.DrawGlass(std::move(b.pieces), o);
                }
            }
        };

        bool GlassNode::InGroup() const {
            bool grouped = false;
            ui::TraverseAncestors(*this, &kGlassKey, [&](ui::TraversableNode& t) {
                grouped = dynamic_cast<GlassGroupNode*>(&t) != nullptr;
                return !grouped;
            });
            return grouped;
        }

    }

    GlassLook GlassLook::Drop() {
        GlassLook l;
        l.edge = Dp(18);
        l.bend = 0.7f;
        l.lightest = 1;
        return l;
    }
    GlassLook GlassLook::Soft() {
        GlassLook l;
        l.blur = Dp(2.2f);
        return l;
    }
    GlassLook GlassLook::Frosted(bool dark) {
        GlassLook l;
        l.blur = Dp(5);
        l.saturation = 1.5f;
        // Black on the darkest light glass, and white on the lightest dark glass, stay at or
        // above a contrast of 4.5 to 1.
        l.darkest = dark ? 0.06f : 0.62f;
        l.lightest = dark ? 0.35f : 1.0f;
        l.highlight = dark ? 0.6f : 1.0f;
        l.outline = dark ? 0.3f : 0.1f;
        l.shadow = dark ? 0.24f : 0.13f;
        l.solid = dark ? Color(0xFF242426u) : Color(0xFFF7F7F8u);
        return l;
    }

    GlassOptics GlassOpticsFor(const GlassLook& look, bool dark, float strength, bool highContrast, float minSide, const ui::Density& d) {
        const float s = std::clamp(strength, 0.0f, 1.0f);
        GlassLook l = look;
        if (s > 0) {
            const GlassLook to = GlassLook::Frosted(dark);
            const float t = std::min(s * 2, 1.0f);
            l.blur = Dp(Mix(l.blur.value, std::max(l.blur.value, to.blur.value), t));
            l.saturation = Mix(l.saturation, to.saturation, t);
            l.darkest = Mix(l.darkest, to.darkest, t);
            l.lightest = Mix(l.lightest, to.lightest, t);
            l.outline = Mix(l.outline, to.outline, t);
            l.solid = to.solid;
        }
        GlassOptics o;
        o.lensDepth = std::min(minSide * 0.4f, d.ToPx(l.edge));
        o.lensBend = o.lensDepth * l.bend;
        o.dispersion = l.fringe;
        o.blurSigma = d.ToPx(l.blur);
        o.saturation = l.saturation;
        o.darkest = l.darkest;
        o.lightest = l.lightest;
        o.rimLight = l.highlight;
        o.rimWidth = d.ToPx(l.highlightWidth);
        o.edgeShade = l.outline;
        o.shadowAlpha = l.shadow;
        o.shadowRadius = d.ToPx(l.shadowRadius);
        o.shadowOffset = d.ToPx(l.shadowOffset);
        o.solid = l.solid;
        if (const ui::GlassLayers* m = MaterialOf(l.material, dark)) {
            const float t = std::min(s * 2, 1.0f);
            const GlassLook to = GlassLook::Frosted(dark);
            o.material = m;
            o.dp = d.ToPx(Dp(1));
            o.smoothing = 0.6f;
            o.lensDepth = minSide / 2 * m->depth;
            o.lensBend = o.lensDepth * m->distortion;
            o.blurSigma = d.ToPx(Dp(std::max(m->blur / 2, to.blur.value * t)));
            o.saturation = m->saturation;
            o.darkest = Mix(0, to.darkest, t);
            o.lightest = Mix(1, to.lightest, t);
            o.rimLight = o.edgeShade = o.shadowAlpha = o.shadowRadius = o.shadowOffset = 0;
            o.solid = to.solid;
        }
        const float over = std::clamp((s - 0.6f) / 0.4f, 0.0f, 1.0f);
        o.solidity = over * over * (3 - 2 * over);
        if (highContrast) {
            o.solidity = 1;
            o.solid = GlassLook::Frosted(dark).solid;
            o.rimLight = 0;
            o.edgeShade = 1;
        }
        return o;
    }

    bool IsGlassDark() {
        rt::Composition* c = rt::Composition::Current();
        if (c) if (const auto dark = c->Read(LocalGlassDark)) return *dark;
        return ui::IsSystemInDarkTheme();
    }

    void GlassTheme(GlassLook look, std::optional<bool> dark, float strength, kiln::Function<void()> content) {
        rt::Composition::Here().Provide(LocalGlassLook, look, [dark, strength, content = std::move(content)] {
            rt::Composition::Here().Provide(LocalGlassDark, dark, [strength, content] {
                rt::Composition::Here().Provide(LocalGlassStrength, strength, content);
            });
        });
    }

    Color GlassContentColor(const GlassStyle& style) {
        if (style.tint.Alpha() > 0.5f) return RelativeLuminance(style.tint) > 0.4f ? Color::Black() : Color::White();
        rt::Composition* c = rt::Composition::Current();
        const GlassLook look = style.look ? *style.look : c ? c->Read(LocalGlassLook) : GlassLook{};
        const GlassOptics o = GlassOpticsFor(look, IsGlassDark(), c ? c->Read(LocalGlassStrength) : 0, false, 1, ui::Density{});
        // Black where even the darkest it gets is light enough for it.
        if (o.solidity > 0.5f) return RelativeLuminance(o.solid) > 0.4f ? Color::Black() : Color::White();
        if (o.material && o.darkest < 0.45f) return IsGlassDark() ? Color::White() : Color::Black();
        return o.darkest >= 0.45f ? Color::Black() : Color::White();
    }

    struct GlassInk::Probe final : ui::GlassProbe {
        std::weak_ptr<GlassInk> ink;
        std::weak_ptr<Probe> self;
        float darkest = 0, lightest = 1, solidity = 0, solid = 0;
        const ui::GlassLayers* material = nullptr;
        bool asked = false, reading = false;
        rt::Job job;

        void Asked(const GlassOptics& o) override {
            material = o.material;
            darkest = o.darkest;
            lightest = o.lightest;
            solidity = o.solidity;
            solid = float((o.solid.argb >> 8) & 0xff) / 255.0f;
            asked = true;
            if (reading) return;
            reading = true;
            job = rt::Launch(rt::Dispatcher::Main(), Read(self));
        }
        // Looks once the GPU has surely answered, and again while the glass keeps drawing.
        static rt::Task<> Read(std::weak_ptr<Probe> weak) {
            for (;;) {
                if (const auto p = weak.lock()) p->asked = false;
                co_await rt::Delay(60);
                const auto p = weak.lock();
                const auto ink = p ? p->ink.lock() : nullptr;
                if (!ink) co_return;
                if (const auto behind = p->Value()) {
                    const float shown = p->material ? p->material->Shown(*behind) : *behind;
                    const float seen = Mix(p->darkest + shown * (p->lightest - p->darkest), p->solid, p->solidity);
                    // Around the middle it stays as it is, so that it does not flicker.
                    const bool white = ink->m_White.Peek();
                    if (white ? seen > 0.62f : seen < 0.52f) ink->m_White.Set(!white);
                }
                if (!p->asked) { p->reading = false; co_return; }
            }
        }
    };
    std::shared_ptr<ui::GlassProbe> ProbeOf(const std::shared_ptr<GlassInk>& ink) { return ink && !ink->m_Fixed ? ink->m_Probe : nullptr; }
    std::shared_ptr<GlassInk> RememberGlassInk(const GlassStyle& style) {
        const Color first = GlassContentColor(style);
        auto& ink = rt::Composition::Here().Remember<std::shared_ptr<GlassInk>>([&] {
            auto i = std::make_shared<GlassInk>();
            i->m_White.Set(first == Color::White());
            i->m_Probe = std::make_shared<GlassInk::Probe>();
            i->m_Probe->ink = i;
            i->m_Probe->self = i->m_Probe;
            return i;
        });
        ink->m_Fixed = style.tint.Alpha() > 0.5f ? std::optional(first) : std::nullopt;
        return ink;
    }

    Modifier Glass(Modifier m, GlassStyle style, CornerShape shape, std::shared_ptr<foundation::MutableInteractionSource> source, std::shared_ptr<GlassInk> ink) {
        rt::Composition* c = rt::Composition::Current();
        const GlassLook look = style.look ? *style.look : c ? c->Read(LocalGlassLook) : GlassLook{};
        return m.With<GlassNode>(GlassParams{ style, look, shape, IsGlassDark(), c ? c->Read(LocalGlassStrength) : 0, std::move(source), std::move(ink) });
    }
    Modifier Glass(Modifier m, GlassStyle style, CornerShape shape) { return Glass(std::move(m), style, shape, nullptr); }

    Modifier GlassGroup(Modifier m, Dp spacing) { return m.With<GlassGroupNode>(GlassGroupParams{ spacing }); }

}
