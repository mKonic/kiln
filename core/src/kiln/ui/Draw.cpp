#include "kiln/ui/Draw.h"
#include "kiln/ui/DrawInspection.h"
#include "kiln/text/HighContrastText.h"
#include <kiln/Function.h>

#include <cstring>

#include "kiln/PathCache.h"
#include "kiln/Gradients.h"
#include "kiln/Filters.h"
#include "kiln/ImageCache.h"
#include "kiln/graphics/Image.h"
#include "kiln/graphics/Brush.h"
#include "kiln/graphics/Path.h"
#include "kiln/graphics/PathEffect.h"
#include "kiln/graphics/Shape.h"

#include <cmath>

#include "kiln/QuadRenderer.h"
#include "kiln/TextBackend.h"

#include <algorithm>
#include <optional>
#include <unordered_map>

namespace kiln::ui {

    namespace {
        // A copy of an optional argument, for a recorded command.
        template<typename T> std::optional<T> Opt(const T* p) { return p ? std::optional<T>(*p) : std::nullopt; }
        Rgba ToRgba(Color c) { return Rgba::FromArgb(c.argb); }
    }

    namespace {
        Rgba Scaled(Rgba c, float a) { return { c.r * a, c.g * a, c.b * a, c.a * a }; }
    }

    namespace {
        gfx::Matrix Mul(const gfx::Matrix& x, const gfx::Matrix& y) {   // x * y (y applied first)
            return { x.a * y.a + x.c * y.b, x.b * y.a + x.d * y.b, x.a * y.c + x.c * y.d, x.b * y.c + x.d * y.d,
                     x.a * y.e + x.c * y.f + x.e, x.b * y.e + x.d * y.f + x.f };
        }
        gfx::Matrix Inverse(const gfx::Matrix& m) {
            const float det = m.a * m.d - m.b * m.c;
            if (std::abs(det) < 1e-12f) return {};
            const float i = 1 / det;
            return { m.d * i, -m.b * i, -m.c * i, m.a * i, (m.c * m.f - m.d * m.e) * i, (m.b * m.e - m.a * m.f) * i };
        }
        QuadRenderer::Transform ToQuad(const gfx::Matrix& m) { return { m.a, m.b, m.c, m.d, m.e, m.f }; }
    }

    void DrawScope::Concat(const gfx::Matrix& t) {
        auto cmd = RecordDrawCommand([&] { return [t](DrawScope& d) { d.Concat(t); }; });
        m_State.m = Mul(m_State.m, t);
    }

    void DrawScope::BeginRecording(DisplayList& list) {
        m_Recordings.push_back({ m_Recording, m_State, std::move(m_Stack), m_RecordedSize });
        m_Recording = &list;
        m_RecordedSize.reset();
        m_State = State{};
        m_Stack.clear();
    }

    void DrawScope::EndRecording() {
        if (m_Recordings.empty()) return;
        Recording r = std::move(m_Recordings.back());
        m_Recordings.pop_back();
        m_Recording = r.list;
        m_State = r.state;
        m_Stack = std::move(r.stack);
        m_RecordedSize = r.size;
    }

    void DrawScope::Record(kiln::Function<void(DrawScope&)> op) {
        if (m_Recording) {
            m_Recording->push_back(std::move(op));
            m_RecordedSize.reset();   // it may draw content, which sets its own
        } else op(*this);
    }

    void DrawScope::CaptureFrame(const DisplayList& live, DisplayList& frame) {
        frame.clear();
        BeginRecording(frame);
        DisplayList* outer = m_Capture;
        m_Capture = &frame;
        Replay(live);
        m_Capture = outer;
        EndRecording();
    }

    void DrawScope::Replay(const DisplayList& list) {
        if (m_Recording && !IsCapturingFrame()) {
            // Replayed when the enclosing recording replays, not inlined now: commands that draw
            // live content (a node's children) then run against the real target.
            auto copy = std::make_shared<const DisplayList>(list);
            m_Recording->push_back([copy](DrawScope& d) { d.Replay(*copy); });
            return;
        }
        const Size size = m_Size;
        Save();
        for (const auto& op : list) op(*this);
        Restore();
        m_Size = size;
    }
    std::optional<Rect> DrawScope::MeasureInk(const DisplayList& list) {
        if (!m_Target.quads || m_Recording) return std::nullopt;
        m_Target.quads->BeginMeasure();
        Replay(list);
        const kiln::RectF ink = m_Target.quads->EndMeasure();
        if (ink.w <= 0 || ink.h <= 0) return Rect{ 0, 0, 0, 0 };
        // Device -> local through the inverse of the current (affine) transform.
        const gfx::Matrix& m = m_State.m;
        const float det = m.a * m.d - m.b * m.c;
        if (std::abs(det) < 1e-12f) return std::nullopt;
        const float ia = m.d / det, ib = -m.b / det, ic = -m.c / det, id = m.a / det;
        const float ie = -(ia * m.e + ic * m.f), iff = -(ib * m.e + id * m.f);
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        for (float x : { ink.x, ink.x + ink.w })
            for (float y : { ink.y, ink.y + ink.h }) {
                const float lx = ia * x + ic * y + ie, ly = ib * x + id * y + iff;
                x0 = std::min(x0, lx); y0 = std::min(y0, ly); x1 = std::max(x1, lx); y1 = std::max(y1, ly);
            }
        return Rect{ x0, y0, x1, y1 };
    }

    void DrawScope::Translate(Offset o) { Concat(gfx::Matrix::Translate(o.x, o.y)); }

    void DrawScope::Scale(float sx, float sy, Offset pivot) {
        Concat(gfx::Matrix::Translate(pivot.x, pivot.y));
        Concat(gfx::Matrix::Scale(sx, sy));
        Concat(gfx::Matrix::Translate(-pivot.x, -pivot.y));
    }

    void DrawScope::Rotate(float degrees, Offset pivot) {
        const float r = degrees * 3.14159265358979f / 180.0f, c = std::cos(r), s = std::sin(r);
        Concat(gfx::Matrix::Translate(pivot.x, pivot.y));
        Concat({ c, s, -s, c, 0, 0 });
        Concat(gfx::Matrix::Translate(-pivot.x, -pivot.y));
    }

    void DrawScope::ApplyTransform() {
        if (!m_Target.quads) return;
        m_Target.quads->SetTransform(ToQuad(m_State.m));
        m_Target.quads->SetBlendMode(int(m_State.blend));
    }

    void DrawScope::ApplyBlend(gfx::BlendMode mode) { if (m_Target.quads) m_Target.quads->SetBlendMode(int(mode)); }

    namespace {
        // Signed distance to a rect rounded per corner (negative inside).
        float RoundedRectSdf(Offset p, const Rect& r, const ClipRadii& radii) {
            const float hx = std::max(0.0f, r.Width() / 2), hy = std::max(0.0f, r.Height() / 2);
            const float x = p.x - (r.left + r.right) / 2, y = p.y - (r.top + r.bottom) / 2;
            const float rr = std::min(x < 0 ? (y < 0 ? radii[0] : radii[3]) : (y < 0 ? radii[1] : radii[2]), std::min(hx, hy));
            const float qx = std::abs(x) - hx + rr, qy = std::abs(y) - hy + rr;
            return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - rr;
        }
        bool InsideRounded(Offset p, const Rect& r, const ClipRadii& radii) { return RoundedRectSdf(p, r, radii) <= 0.01f; }
        bool SameMatrix(const gfx::Matrix& x, const gfx::Matrix& y) {
            auto eq = [](float u, float v) { return std::abs(u - v) <= 1e-4f * std::max(1.0f, std::max(std::abs(u), std::abs(v))); };
            return eq(x.a, y.a) && eq(x.b, y.b) && eq(x.c, y.c) && eq(x.d, y.d) && eq(x.e, y.e) && eq(x.f, y.f);
        }
        // Every corner of rect `r` (space `from`, mapped by `toOther`) is inside the rounded rect.
        bool RectInside(const Rect& r, const gfx::Matrix& toOther, const Rect& o, const ClipRadii& radii) {
            for (const Offset q : { Offset{ r.left, r.top }, Offset{ r.right, r.top }, Offset{ r.right, r.bottom }, Offset{ r.left, r.bottom } })
                if (!InsideRounded(toOther.Map(q), o, radii)) return false;
            return true;
        }
    }

    bool IntersectRoundedRects(const Rect& a, const ClipRadii& ra, const Rect& b, const ClipRadii& rb, Rect& out, ClipRadii& radii) {
        out = a.Intersect(b);
        radii = {};
        if (out.Empty()) return true;
        const float halfA = std::min(a.Width(), a.Height()) / 2, halfB = std::min(b.Width(), b.Height()) / 2;
        for (int k = 0; k < 4; ++k) {
            const bool right = k == 1 || k == 2, bottom = k >= 2;
            const Offset p{ right ? out.right : out.left, bottom ? out.bottom : out.top };
            const bool ownA = (right ? a.right : a.left) == p.x && (bottom ? a.bottom : a.top) == p.y;
            const bool ownB = (right ? b.right : b.left) == p.x && (bottom ? b.bottom : b.top) == p.y;
            const float rA = std::min(ra[k], halfA), rB = std::min(rb[k], halfB);
            if (ownA && ownB) {
                // The larger rounding lies inside the smaller one.
                radii[k] = std::max(rA, rB);
            } else if (ownA || ownB) {
                // One rect's corner, whose arc must lie inside the other rounded rect.
                const float r = ownA ? rA : rB;
                const Rect& o = ownA ? b : a;
                const ClipRadii& oRadii = ownA ? rb : ra;
                const float sx = right ? -r : r, sy = bottom ? -r : r;
                if (!InsideRounded(p, o, oRadii) || !InsideRounded({ p.x + sx, p.y }, o, oRadii) || !InsideRounded({ p.x, p.y + sy }, o, oRadii))
                    return false;
                radii[k] = r;
            } else {
                // Straight edges of each crossing: square, unless a rounded corner cuts in.
                if (!InsideRounded(p, a, ra) || !InsideRounded(p, b, rb)) return false;
            }
        }
        // Each side's two corners fit along it (the clip shader rounds each corner in its own box).
        const float w = out.Width() + 0.01f, h = out.Height() + 0.01f;
        return radii[0] + radii[1] <= w && radii[3] + radii[2] <= w && radii[0] + radii[3] <= h && radii[1] + radii[2] <= h;
    }

    void DrawScope::ClipRect(Rect local, float radius) {
        auto cmd = RecordDrawCommand([&] { return [local, radius](DrawScope& d) { d.ClipRect(local, radius); }; });
        if (cmd) return;
        ClipRounded(local, { radius, radius, radius, radius });
    }

    void DrawScope::ClipRoundRect(const gfx::RoundRect& rr) {
        auto cmd = RecordDrawCommand([&] { return [rr](DrawScope& d) { d.ClipRoundRect(rr); }; });
        if (cmd) return;
        const bool circular = rr.topLeft.x == rr.topLeft.y && rr.topRight.x == rr.topRight.y && rr.bottomRight.x == rr.bottomRight.y &&
                              rr.bottomLeft.x == rr.bottomLeft.y;
        if (circular) { ClipRounded(rr.rect, { rr.topLeft.x, rr.topRight.x, rr.bottomRight.x, rr.bottomLeft.x }); return; }
        gfx::Path path;   // elliptical corners: a masked layer
        path.AddRoundRect(rr);
        BeginLayerImpl(rr.rect, 1, &path, true);
    }

    void DrawScope::ClipRounded(Rect local, const ClipRadii& localRadii) {
        const gfx::Matrix& m = m_State.m;
        // The new clip in its own space: device pixels when axis-aligned, else local.
        Rect r = local;
        ClipRadii radii = localRadii;
        gfx::Matrix inv;
        if (AxisAligned()) {
            const Offset p0 = m.Map({ local.left, local.top }), p1 = m.Map({ local.right, local.bottom });
            r = { std::min(p0.x, p1.x), std::min(p0.y, p1.y), std::max(p0.x, p1.x), std::max(p0.y, p1.y) };
            const float sc = std::min(std::abs(m.a), std::abs(m.d));
            for (float& v : radii) v *= sc;
            // Corners in device order (top-left, top-right, bottom-right, bottom-left) under a flip.
            if (m.a < 0) { std::swap(radii[0], radii[1]); std::swap(radii[3], radii[2]); }
            if (m.d < 0) { std::swap(radii[0], radii[3]); std::swap(radii[1], radii[2]); }
        } else {
            inv = Inverse(m);
        }
        auto set = [&](const Rect& cr, const ClipRadii& cradii, const gfx::Matrix& cinv) {
            m_State.clip = true;
            m_State.clipRect = cr;
            m_State.clipRadii = cradii;
            m_State.clipInverse = cinv;
            ApplyClip();
        };
        if (!m_State.clip) { set(r, radii, inv); return; }
        const State& old = m_State;
        if (SameMatrix(inv, old.clipInverse)) {
            Rect out;
            ClipRadii outRadii;
            if (IntersectRoundedRects(old.clipRect, old.clipRadii, r, radii, out, outRadii)) { set(out, outRadii, inv); return; }
        } else {
            // Different spaces combine only when one contains the other.
            if (RectInside(old.clipRect, Mul(inv, Inverse(old.clipInverse)), r, radii)) return;
            if (RectInside(r, Mul(old.clipInverse, Inverse(inv)), old.clipRect, old.clipRadii)) { set(r, radii, inv); return; }
        }
        // A plain device rect on either side: the rounded one stays the clip and the rect clips
        // too, unless one is already there.
        const bool noOuter = old.clipOuter.left <= -1e8f && old.clipOuter.right >= 1e8f && old.clipOuter.top <= -1e8f && old.clipOuter.bottom >= 1e8f;
        const auto plainDevice = [](const Rect&, const ClipRadii& cr, const gfx::Matrix& ci) {
            return cr[0] == 0 && cr[1] == 0 && cr[2] == 0 && cr[3] == 0 && SameMatrix(ci, {});
        };
        if (plainDevice(r, radii, inv)) {
            m_State.clipOuter = old.clipOuter.Intersect(r);
            ApplyClip();
            return;
        }
        if (noOuter && plainDevice(old.clipRect, old.clipRadii, old.clipInverse)) {
            const Rect outer = old.clipRect;
            set(r, radii, inv);
            m_State.clipOuter = outer;
            ApplyClip();
            return;
        }
        // Otherwise content renders into a layer masked to the new clip, which is composited
        // under the old one.
        gfx::Path path;
        path.AddRoundRect({ local, { localRadii[0], localRadii[0] }, { localRadii[1], localRadii[1] }, { localRadii[2], localRadii[2] },
                            { localRadii[3], localRadii[3] } });
        BeginLayerImpl(local, 1, &path, true);
    }

    void DrawScope::Restore() {
        auto cmd = RecordDrawCommand([] { return [](DrawScope& d) { d.Restore(); }; });
        if (cmd) {
            if (!m_Stack.empty()) { m_State = m_Stack.back(); m_Stack.pop_back(); }
            return;
        }
        if (m_Stack.empty()) return;
        while (!m_Layers.empty() && m_Layers.back().forClip && m_State.clipLayers > m_Stack.back().clipLayers) EndLayerPlain(0, 0);
        m_State = m_Stack.back();
        m_Stack.pop_back();
        ApplyClip();
    }

    void DrawScope::Finish() { if (m_Recording) return; while (!m_Layers.empty()) EndLayerPlain(0, 0); }

    void DrawScope::ApplyClip() {
        if (!m_Target.quads) return;
        QuadRenderer::Clip c;
        c.enabled = m_State.clip;
        c.x0 = m_State.clipRect.left; c.y0 = m_State.clipRect.top;
        c.x1 = m_State.clipRect.right; c.y1 = m_State.clipRect.bottom;
        for (int i = 0; i < 4; ++i) c.radii[i] = m_State.clipRadii[i];
        c.inverse = ToQuad(m_State.clipInverse);
        c.outer[0] = m_State.clipOuter.left; c.outer[1] = m_State.clipOuter.top;
        c.outer[2] = m_State.clipOuter.right; c.outer[3] = m_State.clipOuter.bottom;
        m_Target.quads->SetClip(c);
    }

    void DrawScope::DrawRect(Color color, Offset p, Size s) {
        auto cmd = RecordDrawCommand([&] { return [=](DrawScope& d) { d.DrawRect(color, p, s); }; });
        if (cmd) return;
        if (!m_Target.quads) {
            if (auto* probe = detail::DrawInspection::current) probe->Rectangle(m_State.m, { p.x, p.y, p.x + s.width, p.y + s.height }, color);
            return;
        }
        if (color.Alpha() * m_State.alpha <= 0) return;
        ApplyTransform();
        m_Target.quads->FillRect({ p.x, p.y, s.width, s.height }, Scaled(ToRgba(color), m_State.alpha));
    }

    void DrawScope::DrawRoundRect(Color color, Offset p, Size s, float r) {
        auto cmd = RecordDrawCommand([&] { return [=](DrawScope& d) { d.DrawRoundRect(color, p, s, r); }; });
        if (cmd) return;
        if (!m_Target.quads) {
            if (auto* probe = detail::DrawInspection::current) probe->RoundRectangle(m_State.m, { p.x, p.y, p.x + s.width, p.y + s.height }, color);
            return;
        }   // a headless draw (tests): nothing to record
        if (color.Alpha() * m_State.alpha <= 0) return;
        ApplyTransform();
        m_Target.quads->FillRect({ p.x, p.y, s.width, s.height }, Scaled(ToRgba(color), m_State.alpha), r);
    }

    void DrawScope::DrawParagraph(const ParagraphData& para, Offset p, Color color) { DrawParagraph(para, p, color, {}); }

    void DrawScope::DrawParagraph(const ParagraphData& para, Offset p, Color color, std::span<const Color> runColors) {
        auto cmd = RecordDrawCommand([&] {
            auto copy = std::make_shared<ParagraphData>(para);
            copy->handle = 0;   // the copy only draws
            std::vector<Color> colors(runColors.begin(), runColors.end());
            return [copy, p, color, colors = std::move(colors)](DrawScope& d) { d.DrawParagraph(*copy, p, color, colors); };
        });
        if (cmd) return;
        if (!m_Target.quads) {
            if (auto* probe = detail::DrawInspection::current) probe->Paragraph(m_State.m, { p.x, p.y, p.x + para.width, p.y + para.height });
            return;
        }
        // The glyphs' own bounds: ink can leave the paragraph's box.
        Rect ink{ 1e30f, 1e30f, -1e30f, -1e30f };
        for (const GlyphQuad& g : para.glyphs)
            ink = { std::min(ink.left, g.rect.x), std::min(ink.top, g.rect.y), std::max(ink.right, g.rect.x + g.rect.w), std::max(ink.bottom, g.rect.y + g.rect.h) };
        if (para.glyphs.empty() || QuickReject(ink.Translate(p), 8)) return;   // 8: whole-pixel placement and high-contrast outlines
        ApplyTransform();
        // TextMotion.Static (no subpixel positioning): Skia puts each glyph on a whole device
        // pixel. Under a translation that is a whole-pixel shift of the glyph's quad; scaled or
        // rotated text is drawn where it falls.
        const gfx::Matrix& m = m_State.m;
        const bool snap = m.a == 1 && m.d == 1 && m.b == 0 && m.c == 0;
        // High-contrast text (DrawTextFunctor): every glyph's outline first, then the fills.
        const bool contrast = m_Target.highContrastText;
        // Outlines the backend rasterized (stroked glyphs); without them, dilate the fills.
        const bool hasOutlines = contrast && std::any_of(para.glyphs.begin(), para.glyphs.end(), [](const GlyphQuad& g) { return g.outline; });
        for (int pass = contrast ? 0 : 1; pass < 2; ++pass) {
            for (const GlyphQuad& g : para.glyphs) {
                if (g.outline && (pass == 1 || !contrast)) continue;
                if (pass == 0 && hasOutlines && !g.outline) continue;
                float x = p.x + g.rect.x, y = p.y + g.rect.y;
                if (snap) {
                    x = std::floor(x + m.e + 0.5f) - m.e;
                    y = std::floor(y + m.f + 0.5f) - m.f;
                }
                Color c = color;
                if (g.run >= 0 && std::size_t(g.run) < runColors.size() && runColors[std::size_t(g.run)].Specified()) c = runColors[std::size_t(g.run)];
                if (!c.Specified() || c.Alpha() * m_State.alpha <= 0) continue;
                const AtlasPage* page = m_Target.page ? m_Target.page(g.page) : nullptr;
                if (!page) continue;
                if (g.color) {
                    // Colour glyphs (emoji) draw as they are, once.
                    if (pass == 0) continue;
                    const Rgba tint = Scaled(ToRgba(c), m_State.alpha);
                    m_Target.quads->DrawAtlas({ x, y, g.rect.w, g.rect.h }, g.uv, *page, Rgba{ tint.a, tint.a, tint.a, tint.a }, QuadRenderer::Mode::Color);
                    continue;
                }
                if (g.outline) {
                    m_Target.quads->DrawGlyph({ x, y, g.rect.w, g.rect.h }, g.uv, *page, Scaled(ToRgba(text::HighContrastOutlineColor(c)), m_State.alpha), para.maskGamma);
                    continue;
                }
                if (pass == 1) {
                    const Color fill = contrast ? text::HighContrastInnerColor(c) : c;
                    m_Target.quads->DrawGlyph({ x, y, g.rect.w, g.rect.h }, g.uv, *page, Scaled(ToRgba(fill), m_State.alpha), para.maskGamma);
                    continue;
                }
                // A backend without outline glyphs (the desktop host): a stroke-and-fill of width
                // w with round joins adds a disc of radius w / 2 around the glyph, so the
                // coverage mask is drawn at offsets on two rings and the centre.
                const float size = g.run >= 0 && std::size_t(g.run) < para.runSizes.size() ? para.runSizes[std::size_t(g.run)] : 14.0f;
                const float r = text::HighContrastBorderWidth(size) / 2;
                const Rgba outline = Scaled(ToRgba(text::HighContrastOutlineColor(c)), m_State.alpha);
                constexpr int kOuter = 16, kInner = 8;
                for (int i = 0; i <= kOuter + kInner; ++i) {
                    float dx = 0, dy = 0;
                    if (i < kOuter) { const float t = 6.2831853f * float(i) / kOuter; dx = r * std::cos(t); dy = r * std::sin(t); }
                    else if (i < kOuter + kInner) { const float t = 6.2831853f * (float(i - kOuter) + 0.5f) / kInner; dx = r / 2 * std::cos(t); dy = r / 2 * std::sin(t); }
                    m_Target.quads->DrawGlyph({ x + dx, y + dy, g.rect.w, g.rect.h }, g.uv, *page, outline, para.maskGamma);
                }
            }
        }
    }

    void DrawScope::DrawPath(const gfx::Path& path, Color color, const gfx::Stroke* stroke) {
        auto cmd = RecordDrawCommand([&] { return [path, color, st = Opt(stroke)](DrawScope& d) { d.DrawPath(path, color, st ? &*st : nullptr); }; });
        if (cmd) return;
        if (!m_Target.quads) {
            if (auto* probe = detail::DrawInspection::current) probe->Path(m_State.m, path, gfx::Brush::SolidColor(color), stroke);
            return;
        }
        if (color.Alpha() * m_State.alpha <= 0) return;
        PathCoverage(path, stroke, Scaled(ToRgba(color), m_State.alpha), nullptr);
    }

    bool DrawScope::QuickReject(Rect local, float outset) const {
        if (!m_Target.quads || m_Target.quads->Measuring()) return false;
        Rect device{ 1e30f, 1e30f, -1e30f, -1e30f };
        for (const Offset q : { Offset{ local.left, local.top }, Offset{ local.right, local.top }, Offset{ local.left, local.bottom },
                                Offset{ local.right, local.bottom } }) {
            const Offset d = m_State.m.Map(q);
            if (!std::isfinite(d.x) || !std::isfinite(d.y)) return false;
            device = { std::min(device.left, d.x), std::min(device.top, d.y), std::max(device.right, d.x), std::max(device.bottom, d.y) };
        }
        Rect visible = FlatViewport();
        // A layer's effect can bring in what is past the edge (a blur).
        for (const auto& l : m_Layers)
            if (l.active) visible = { std::min(visible.left, l.device.left), std::min(visible.top, l.device.top),
                                      std::max(visible.right, l.device.right), std::max(visible.bottom, l.device.bottom) };
        if (m_State.clip) {
            const gfx::Matrix& i = m_State.clipInverse;
            if (i.a == 1 && i.b == 0 && i.c == 0 && i.d == 1) visible = visible.Intersect(m_State.clipRect.Translate({ -i.e, -i.f }));
            visible = visible.Intersect(m_State.clipOuter);
        }
        return visible.Empty() || device.Inflate(outset).Intersect(visible).Empty();
    }

    const void* DrawScope::PathMask(const gfx::Path& path, const gfx::Stroke* stroke, float& outX, float& outY, const Rect* deviceVisible) {
        if (!m_Target.quads || !m_Target.paths || path.IsEmpty()) return nullptr;
        // Integer part of the translation is applied when drawing; the mask is built for the
        // scale and the quarter-pixel fraction so moving by whole pixels reuses it.
        const gfx::Matrix& cur = m_State.m;
        const float ox = std::floor(cur.e), oy = std::floor(cur.f);
        const float fx = std::round((cur.e - ox) * 4) / 4, fy = std::round((cur.f - oy) * 4) / 4;
        const gfx::Matrix m{ cur.a, cur.b, cur.c, cur.d, fx, fy };
        // Visible region relative to the integer origin; a mask clipped by it is position-keyed.
        // (A rotated clip is applied by the shader; only device-space clips shrink the mask.)
        ui::Rect visible = deviceVisible ? deviceVisible->Translate({ -ox, -oy })
                                        : FlatViewport().Translate({ -ox, -oy });
        if (m_State.clip && m_State.clipInverse.b == 0 && m_State.clipInverse.c == 0 && m_State.clipInverse.a == 1 && m_State.clipInverse.d == 1)
            visible = visible.Intersect(m_State.clipRect.Translate({ -ox, -oy }));
        if (m_State.clip) visible = visible.Intersect(m_State.clipOuter.Translate({ -ox, -oy }));
        if (visible.Empty()) return nullptr;

        std::uint64_t key = path.Hash();
        auto mix = [&key](const void* data, std::size_t n) {
            const auto* b = static_cast<const std::uint8_t*>(data);
            for (std::size_t i = 0; i < n; ++i) { key ^= b[i]; key *= 1099511628211ull; }
        };
        const float params[6] = { m.a, m.b, m.c, m.d, fx, fy };
        mix(params, sizeof(params));
        if (stroke) {
            const float sp[2] = { stroke->width, stroke->miter };
            const std::uint8_t cj[2] = { std::uint8_t(stroke->cap), std::uint8_t(stroke->join) };
            mix(sp, sizeof(sp));
            mix(cj, sizeof(cj));
            if (stroke->pathEffect) { const std::uint64_t e = stroke->pathEffect->Hash(); mix(&e, sizeof(e)); }
            key ^= 0x5354524Bull;
        }
        const ui::Rect bounds = path.Bounds();
        float pad = stroke ? std::max(stroke->width, 1.0f) * std::max(stroke->miter, 1.0f) : 1.0f;
        if (stroke && stroke->pathEffect) pad += stroke->pathEffect->Outset() * std::max(1.0f, m.MaxScale());
        ui::Rect device{ 1e30f, 1e30f, -1e30f, -1e30f };
        for (const Offset q : { Offset{ bounds.left, bounds.top }, Offset{ bounds.right, bounds.top },
                                Offset{ bounds.left, bounds.bottom }, Offset{ bounds.right, bounds.bottom } }) {
            const Offset d = m.Map(q);
            device = { std::min(device.left, d.x - pad), std::min(device.top, d.y - pad), std::max(device.right, d.x + pad), std::max(device.bottom, d.y + pad) };
        }
        bool clipped = device.left < visible.left || device.top < visible.top ||
                       device.right > visible.right || device.bottom > visible.bottom;
        // A mask that fits an atlas page is built whole, so a scrolled path half under the
        // clip (or the screen edge) keeps hitting the cache; the quad's clip cuts what is drawn.
        // Only larger ones are cut to what is visible, and keyed by position.
        if (clipped && device.Width() <= float(PathCache::kPageSize - 4) && device.Height() <= float(PathCache::kPageSize - 4)) {
            visible = { std::floor(device.left) - 1, std::floor(device.top) - 1, std::ceil(device.right) + 1, std::ceil(device.bottom) + 1 };
            clipped = false;
        }
        if (clipped) {
            const float pos[6] = { ox, oy, visible.left, visible.top, visible.right, visible.bottom };
            mix(pos, sizeof(pos));
        }

        const PathCache::Entry* e = m_Target.paths->Find(key);
        if (!e) {
            const std::vector<gfx::Polyline> polys = stroke ? gfx::StrokeToPolygons(path, *stroke, m) : path.Flatten(m);
            const gfx::Mask mask = gfx::Rasterize(polys, stroke ? gfx::FillType::NonZero : path.fillType, visible);
            if (mask.width <= 0) return nullptr;
            e = m_Target.paths->Insert(key, mask, 0, 0);
            if (!e) return nullptr;
        }
        outX = ox;
        outY = oy;
        return e;
    }

    void DrawScope::PathCoverage(const gfx::Path& path, const gfx::Stroke* stroke, Rgba tint, const void* paint, int filterRow) {
        if (!m_Target.quads) return;   // a headless draw (tests): nothing to record
        float outset = 1;
        if (stroke) {
            outset += std::max(stroke->width, 1.0f) * std::max(stroke->miter, 1.0f) * std::max(1.0f, m_State.m.MaxScale());
            if (stroke->pathEffect) outset += stroke->pathEffect->Outset() * std::max(1.0f, m_State.m.MaxScale());
        }
        if (path.IsEmpty() || QuickReject(path.Bounds(), outset)) return;   // before it is rasterized
        float ox = 0, oy = 0;
        const auto* e = static_cast<const PathCache::Entry*>(PathMask(path, stroke, ox, oy));
        if (!e) return;
        ApplyClip();
        ApplyBlend(m_State.blend);
        m_Target.quads->SetTransform({});   // masks are in device pixels
        m_Target.quads->DrawAtlas({ ox + float(e->x), oy + float(e->y), float(e->w), float(e->h) }, e->uv, *e->page,
                                  tint, QuadRenderer::Mode::TintedCoverage, static_cast<const QuadRenderer::Paint*>(paint), filterRow);
    }


    bool DrawScope::MakePaint(const gfx::Brush& b, float alpha, void* out, Color& solid, float& outAlpha) {
        outAlpha = alpha * m_State.alpha;
        if (b.kind == gfx::Brush::Kind::Solid || b.colors.size() < 2 || !m_Target.gradients) {
            solid = b.colors.empty() ? Color::Transparent() : b.colors[0];
            return false;
        }
        auto& p = *static_cast<QuadRenderer::Paint*>(out);
        float g[4];
        b.Resolve(m_Size, g);
        auto dev = [&](float x, float y) { return m_State.m.Map({ x, y }); };
        switch (b.kind) {
            case gfx::Brush::Kind::Linear: {
                const Offset a = dev(g[0], g[1]), c = dev(g[2], g[3]);
                p.kind = QuadRenderer::Paint::Kind::Linear;
                p.geometry[0] = a.x; p.geometry[1] = a.y; p.geometry[2] = c.x; p.geometry[3] = c.y;
                break;
            }
            case gfx::Brush::Kind::Radial: case gfx::Brush::Kind::Sweep: {
                const Offset c = dev(g[0], g[1]);
                p.kind = b.kind == gfx::Brush::Kind::Radial ? QuadRenderer::Paint::Kind::Radial : QuadRenderer::Paint::Kind::Sweep;
                p.geometry[0] = c.x; p.geometry[1] = c.y; p.geometry[2] = g[2] * std::sqrt(std::abs(m_State.m.a * m_State.m.d - m_State.m.b * m_State.m.c)); p.geometry[3] = 0;
                break;
            }
            default: break;
        }
        p.tile = std::uint8_t(b.tile);
        p.rampV = m_Target.gradients->RowFor(b);
        return true;
    }

    void DrawScope::DrawRect(const gfx::Brush& b, Offset topLeft, Size size, float alpha) {
        auto cmd = RecordDrawCommand([&] { return [=](DrawScope& d) { d.DrawRect(b, topLeft, size, alpha); }; });
        if (cmd) return;
        if (b.IsLayered()) {
            const Rect r{ topLeft.x, topLeft.y, topLeft.x + size.width, topLeft.y + size.height };
            FillLayered([&] { DrawRect(Color(0xFFFFFFFFu), topLeft, size); }, r, b, alpha, nullptr);
            return;
        }
        DrawRoundRect(b, topLeft, size, 0, alpha);
    }

    void DrawScope::DrawRoundRect(const gfx::Brush& brush, const gfx::RoundRect& rr, float alpha) {
        auto cmd = RecordDrawCommand([&] { return [brush, rr, alpha](DrawScope& d) { d.DrawRoundRect(brush, rr, alpha); }; });
        if (cmd) return;
        const gfx::Matrix& m = m_State.m;
        const bool circular = rr.topLeft.x == rr.topLeft.y && rr.topRight.x == rr.topRight.y && rr.bottomRight.x == rr.bottomRight.y &&
                              rr.bottomLeft.x == rr.bottomLeft.y;
        // Decided at replay: the clip it combines with is the one there.
        if (circular && m.b == 0 && m.c == 0 && m.a > 0 && m.d > 0) {
            const Offset p0 = m.Map({ rr.rect.left, rr.rect.top }), p1 = m.Map({ rr.rect.right, rr.rect.bottom });
            const Rect r{ p0.x, p0.y, p1.x, p1.y };
            const float sc = std::min(m.a, m.d);
            const ClipRadii radii{ rr.topLeft.x * sc, rr.topRight.x * sc, rr.bottomRight.x * sc, rr.bottomLeft.x * sc };
            Rect out = r;
            ClipRadii outRadii = radii;
            Rect outer = m_State.clipOuter;
            bool analytic = true;
            if (m_State.clip) {
                const bool sameSpace = SameMatrix(m_State.clipInverse, {});
                analytic = sameSpace && IntersectRoundedRects(m_State.clipRect, m_State.clipRadii, r, radii, out, outRadii);
                // A plain device rect (the window, a list's bounds) clips as the outer rect, as in
                // ClipRect, when it cuts into a rounded corner.
                const bool plain = sameSpace && m_State.clipRadii == ClipRadii{};
                const bool noOuter = outer.left <= -1e8f && outer.right >= 1e8f && outer.top <= -1e8f && outer.bottom >= 1e8f;
                if (!analytic && plain && noOuter) {
                    out = r;
                    outRadii = radii;
                    outer = m_State.clipRect;
                    analytic = true;
                }
            }
            if (analytic) {
                const State saved = m_State;
                m_State.clip = true;
                m_State.clipRect = out;
                m_State.clipRadii = outRadii;
                m_State.clipInverse = {};
                m_State.clipOuter = outer;
                ApplyClip();
                DrawRect(brush, { rr.rect.left, rr.rect.top }, { rr.rect.Width(), rr.rect.Height() }, alpha);
                m_State = saved;
                ApplyClip();
                return;
            }
        }
        gfx::Path path;
        path.AddRoundRect(rr);
        DrawPath(path, brush, nullptr, alpha);
    }

    void DrawScope::DrawRoundRect(const gfx::Brush& b, Offset p, Size size, float r, float alpha) {
        auto cmd = RecordDrawCommand([&] { return [=](DrawScope& d) { d.DrawRoundRect(b, p, size, r, alpha); }; });
        if (cmd) return;
        if (b.IsLayered()) {
            const Rect bounds{ p.x, p.y, p.x + size.width, p.y + size.height };
            FillLayered([&] { DrawRoundRect(Color(0xFFFFFFFFu), p, size, r); }, bounds, b, alpha, nullptr);
            return;
        }
        if (!m_Target.quads) {
            if (auto* probe = detail::DrawInspection::current) probe->BrushRectangle(m_State.m, { p.x, p.y, p.x + size.width, p.y + size.height }, b, alpha);
            return;
        }
        QuadRenderer::Paint paint;
        Color solid;
        float a;
        if (!MakePaint(b, alpha, &paint, solid, a)) {
            if (solid.Alpha() * a <= 0) return;
            ApplyTransform();
            m_Target.quads->FillRect({ p.x, p.y, size.width, size.height }, Scaled(ToRgba(solid), a), r);
            return;
        }
        if (a <= 0) return;
        ApplyTransform();
        m_Target.quads->FillRect({ p.x, p.y, size.width, size.height }, { a, a, a, a }, r, &paint);
    }

    int DrawScope::FilterRow(const gfx::ColorFilter* f) {
        return f && m_Target.filters ? m_Target.filters->RowFor(*f) : -1;
    }

    void DrawScope::FillLayered(const kiln::Function<void()>& coverage, Rect bounds, const gfx::Brush& brush, float alpha, const gfx::ColorFilter* filter) {
        if (bounds.right <= bounds.left || bounds.bottom <= bounds.top) return;
        BeginLayer(bounds, alpha, nullptr, gfx::BlendMode::SrcOver, filter);
        coverage();
        Save();
        SetBlendMode(gfx::BlendMode::SrcIn);
        PaintBrush(bounds, brush);
        Restore();
        EndLayer();
    }

    void DrawScope::PaintBrush(Rect bounds, const gfx::Brush& brush) {
        switch (brush.kind) {
            case gfx::Brush::Kind::Shader:
                if (brush.shader && *brush.shader) PaintBrush(bounds, (*brush.shader)(m_Size));
                return;
            case gfx::Brush::Kind::Composite: {
                // CompositeShader: dst, then src blended onto it, as one image.
                BeginLayer(bounds, 1);
                if (brush.dst) PaintBrush(bounds, *brush.dst);
                Save();
                SetBlendMode(brush.blend);
                if (brush.src) PaintBrush(bounds, *brush.src);
                Restore();
                EndLayer();
                return;
            }
            case gfx::Brush::Kind::Image:
                PaintImageTiles(bounds, brush);
                return;
            default:
                DrawRect(brush, { bounds.left, bounds.top }, { bounds.Width(), bounds.Height() });
                return;
        }
    }

    namespace {
        // One axis of an image shader across [lo, hi): pieces of the image (src span, in image
        // pixels) placed over spans of the axis, flipped for the mirrored tiles.
        struct TileSpan { float dst0, dst1, src0, src1; bool flip; };
        std::vector<TileSpan> TileSpans(gfx::TileMode mode, float lo, float hi, float n) {
            std::vector<TileSpan> out;
            if (n <= 0 || hi <= lo) return out;
            switch (mode) {
                case gfx::TileMode::Decal:
                    if (hi > 0 && lo < n) out.push_back({ 0, n, 0, n, false });
                    break;
                case gfx::TileMode::Clamp:
                    // The edge pixels stretch past the image.
                    if (lo < 0) out.push_back({ lo, 0, 0, 1, false });
                    if (hi > 0 && lo < n) out.push_back({ 0, n, 0, n, false });
                    if (hi > n) out.push_back({ n, hi, n - 1, n, false });
                    break;
                case gfx::TileMode::Repeated:
                case gfx::TileMode::Mirror:
                    for (long i = long(std::floor(lo / n)); float(i) * n < hi; ++i)
                        out.push_back({ float(i) * n, float(i + 1) * n, 0, n, mode == gfx::TileMode::Mirror && (i & 1) != 0 });
                    break;
            }
            return out;
        }
        // A small image repeated (mirrored as the tile modes say) into one at least `min` px on
        // each side, so filling a large area takes few quads.
        gfx::ImageBitmap Enlarge(const gfx::ImageBitmap& img, gfx::TileMode mx, gfx::TileMode my, int repX, int repY) {
            const int w = img.Width(), h = img.Height();
            const int W = w * repX, H = h * repY;
            std::vector<std::uint8_t> out(std::size_t(W) * std::size_t(H) * 4);
            const std::uint8_t* px = img.Pixels();
            for (int y = 0; y < H; ++y) {
                const int ty = y / h;
                int sy = y % h;
                if (my == gfx::TileMode::Mirror && (ty & 1)) sy = h - 1 - sy;
                for (int x = 0; x < W; ++x) {
                    const int tx = x / w;
                    int sx = x % w;
                    if (mx == gfx::TileMode::Mirror && (tx & 1)) sx = w - 1 - sx;
                    std::memcpy(&out[(std::size_t(y) * std::size_t(W) + std::size_t(x)) * 4], px + (std::size_t(sy) * std::size_t(w) + std::size_t(sx)) * 4, 4);
                }
            }
            return gfx::ImageBitmap::FromPixels(W, H, out, true);
        }
    }

    void DrawScope::PaintImageTiles(Rect bounds, const gfx::Brush& brush) {
        gfx::ImageBitmap image = brush.image;
        if (!image) return;
        float w = float(image.Width()), h = float(image.Height());
        // Many small tiles: enlarge the repeated image first (an even count keeps mirroring right).
        auto reps = [](gfx::TileMode m, float extent, float n) {
            if (m != gfx::TileMode::Repeated && m != gfx::TileMode::Mirror) return 1;
            const float tiles = extent / n;
            if (tiles <= 16) return 1;
            int r = int(std::ceil(tiles / 16));
            return std::min(r + (r & 1), std::max(1, 1024 / int(n)));
        };
        const int rx = reps(brush.tile, bounds.Width(), w), ry = reps(brush.tileY, bounds.Height(), h);
        if (rx > 1 || ry > 1) {
            image = Enlarge(image, brush.tile, brush.tileY, rx, ry);
            w *= float(rx);
            h *= float(ry);
        }
        for (const TileSpan& sx : TileSpans(brush.tile, bounds.left, bounds.right, w)) {
            for (const TileSpan& sy : TileSpans(brush.tileY, bounds.top, bounds.bottom, h)) {
                const Rect src{ sx.src0, sy.src0, sx.src1, sy.src1 };
                if (!sx.flip && !sy.flip) {
                    DrawImage(image, src, { sx.dst0, sy.dst0 }, { sx.dst1 - sx.dst0, sy.dst1 - sy.dst0 }, 1);
                    continue;
                }
                Save();
                const Offset centre{ (sx.dst0 + sx.dst1) / 2, (sy.dst0 + sy.dst1) / 2 };
                Scale(sx.flip ? -1.0f : 1.0f, sy.flip ? -1.0f : 1.0f, centre);
                DrawImage(image, src, { sx.dst0, sy.dst0 }, { sx.dst1 - sx.dst0, sy.dst1 - sy.dst0 }, 1);
                Restore();
            }
        }
    }

    namespace {
        // A draw with a blend mode other than SrcOver runs between a Save / Restore.
        template<typename F>
        void WithBlend(DrawScope& d, gfx::BlendMode mode, F&& draw) {
            if (mode == gfx::BlendMode::SrcOver) { draw(); return; }
            d.Save();
            d.SetBlendMode(mode);
            draw();
            d.Restore();
        }
        gfx::Stroke LineStroke(float width, gfx::StrokeCap cap, std::shared_ptr<const gfx::PathEffect> effect) {
            gfx::Stroke s;
            s.width = width;
            s.cap = cap;
            s.pathEffect = std::move(effect);
            return s;
        }
    }

    void DrawScope::DrawPath(const gfx::Path& path, const gfx::Brush& brush, float alpha, const DrawStyle& style, const gfx::ColorFilter* colorFilter,
                             gfx::BlendMode blendMode) {
        WithBlend(*this, blendMode, [&] { DrawPath(path, brush, style.stroke ? &*style.stroke : nullptr, alpha, colorFilter); });
    }

    void DrawScope::DrawLine(const gfx::Brush& brush, Offset start, Offset end, float strokeWidth, gfx::StrokeCap cap,
                             std::shared_ptr<const gfx::PathEffect> pathEffect, float alpha, const gfx::ColorFilter* colorFilter, gfx::BlendMode blendMode) {
        gfx::Path p;
        p.MoveTo(start.x, start.y);
        p.LineTo(end.x, end.y);
        DrawPath(p, brush, alpha, DrawStyle::Stroke(LineStroke(strokeWidth, cap, std::move(pathEffect))), colorFilter, blendMode);
    }

    void DrawScope::DrawCircle(const gfx::Brush& brush, float radius, std::optional<Offset> center, float alpha, const DrawStyle& style,
                               const gfx::ColorFilter* colorFilter, gfx::BlendMode blendMode) {
        const float r = radius < 0 ? m_Size.MinDimension() / 2 : radius;
        const Offset c = center.value_or(Offset{ m_Size.width / 2, m_Size.height / 2 });
        gfx::Path p;
        p.AddOval({ c.x - r, c.y - r, c.x + r, c.y + r });
        DrawPath(p, brush, alpha, style, colorFilter, blendMode);
    }

    void DrawScope::DrawOval(const gfx::Brush& brush, Offset topLeft, std::optional<Size> size, float alpha, const DrawStyle& style,
                             const gfx::ColorFilter* colorFilter, gfx::BlendMode blendMode) {
        const Size s = size.value_or(Size{ m_Size.width - topLeft.x, m_Size.height - topLeft.y });
        gfx::Path p;
        p.AddOval({ topLeft.x, topLeft.y, topLeft.x + s.width, topLeft.y + s.height });
        DrawPath(p, brush, alpha, style, colorFilter, blendMode);
    }

    void DrawScope::DrawArc(const gfx::Brush& brush, float startAngle, float sweepAngle, bool useCenter, Offset topLeft, std::optional<Size> size,
                            float alpha, const DrawStyle& style, const gfx::ColorFilter* colorFilter, gfx::BlendMode blendMode) {
        const Size s = size.value_or(Size{ m_Size.width - topLeft.x, m_Size.height - topLeft.y });
        const Rect oval{ topLeft.x, topLeft.y, topLeft.x + s.width, topLeft.y + s.height };
        gfx::Path p;
        if (useCenter) {
            // Canvas.drawArc with useCenter: a wedge from the centre.
            p.MoveTo((oval.left + oval.right) / 2, (oval.top + oval.bottom) / 2);
            p.ArcTo(oval, startAngle, sweepAngle, false);
            p.Close();
        } else {
            p.AddArc(oval, startAngle, sweepAngle);
        }
        DrawPath(p, brush, alpha, style, colorFilter, blendMode);
    }

    void DrawScope::DrawPoints(const std::vector<Offset>& points, PointMode mode, const gfx::Brush& brush, float strokeWidth, gfx::StrokeCap cap,
                               std::shared_ptr<const gfx::PathEffect> pathEffect, float alpha, const gfx::ColorFilter* colorFilter,
                               gfx::BlendMode blendMode) {
        if (points.empty()) return;
        // Each point and each line is drawn by itself (SkDrawBase::drawDevicePoints): a polygon has
        // the caps at every corner, no joins, and what is see-through adds up where two meet. An
        // opaque colour looks the same drawn at once.
        const bool atOnce = alpha >= 1 && !colorFilter && blendMode == gfx::BlendMode::SrcOver &&
                            brush.kind == gfx::Brush::Kind::Solid && !brush.colors.empty() && brush.colors.front().Alpha() >= 1;
        const bool dots = mode == PointMode::Points && cap == gfx::StrokeCap::Butt;   // squares of the stroke width
        const DrawStyle style = dots ? DrawStyle::Fill() : DrawStyle::Stroke(LineStroke(strokeWidth, cap, std::move(pathEffect)));
        gfx::Path p;
        const auto line = [&](Offset from, Offset to) {
            if (dots) {
                const float h = std::max(strokeWidth, 1.0f) / 2;
                p.AddRect({ from.x - h, from.y - h, from.x + h, from.y + h });
            } else {
                p.MoveTo(from.x, from.y);
                p.LineTo(to.x, to.y);
            }
            if (atOnce) return;
            DrawPath(p, brush, alpha, style, colorFilter, blendMode);
            p = {};
        };
        const std::size_t step = mode == PointMode::Lines ? 2 : 1, ahead = mode == PointMode::Points ? 0 : 1;
        // A point is a line to itself: the cap draws the dot.
        for (std::size_t i = 0; i + ahead < points.size(); i += step) line(points[i], points[i + ahead]);
        if (atOnce) DrawPath(p, brush, alpha, style, colorFilter, blendMode);
    }

    void DrawScope::DrawRect(const gfx::Brush& brush, Offset topLeft, std::optional<Size> size, float alpha, const DrawStyle& style,
                             const gfx::ColorFilter* colorFilter, gfx::BlendMode blendMode) {
        const Size s = size.value_or(Size{ m_Size.width - topLeft.x, m_Size.height - topLeft.y });
        if (!style.stroke && !colorFilter) {
            WithBlend(*this, blendMode, [&] { DrawRect(brush, topLeft, s, alpha); });
            return;
        }
        gfx::Path p;
        p.AddRect({ topLeft.x, topLeft.y, topLeft.x + s.width, topLeft.y + s.height });
        DrawPath(p, brush, alpha, style, colorFilter, blendMode);
    }

    void DrawScope::DrawRoundRect(const gfx::Brush& brush, Offset topLeft, std::optional<Size> size, Offset cornerRadius, float alpha,
                                  const DrawStyle& style, const gfx::ColorFilter* colorFilter, gfx::BlendMode blendMode) {
        const Size s = size.value_or(Size{ m_Size.width - topLeft.x, m_Size.height - topLeft.y });
        if (!style.stroke && !colorFilter && cornerRadius.x == cornerRadius.y) {
            WithBlend(*this, blendMode, [&] { DrawRoundRect(brush, topLeft, s, cornerRadius.x, alpha); });
            return;
        }
        gfx::Path p;
        const Rect r{ topLeft.x, topLeft.y, topLeft.x + s.width, topLeft.y + s.height };
        p.AddRoundRect({ r, cornerRadius, cornerRadius, cornerRadius, cornerRadius });
        DrawPath(p, brush, alpha, style, colorFilter, blendMode);
    }

    void DrawScope::DrawImage(const gfx::ImageBitmap& image, Offset topLeft, float alpha) {
        const float w = float(image.Width()), h = float(image.Height());
        DrawImage(image, { 0, 0, w, h }, topLeft, { w, h }, alpha);
    }

    void DrawScope::ClipPath(const gfx::Path& path, ClipOp op) {
        auto cmd = RecordDrawCommand([&] { return [path, op](DrawScope& d) { d.ClipPath(path, op); }; });
        if (cmd) return;
        if (op == ClipOp::Intersect) {
            BeginLayerImpl(path.Bounds(), 1, &path, true);
            return;
        }
        // Difference: a mask of everything around the path, out to well past the scope.
        constexpr float kFar = 1e4f;
        const Rect far{ -kFar, -kFar, m_Size.width + kFar, m_Size.height + kFar };
        gfx::Path around;
        around.AddRect(far);
        gfx::Path mask;
        if (!mask.Op(around, path, gfx::PathOperation::Difference)) return;
        BeginLayerImpl(far, 1, &mask, true);
    }

    void DrawScope::DrawPath(const gfx::Path& path, const gfx::Brush& b, const gfx::Stroke* stroke, float alpha, const gfx::ColorFilter* filter) {
        auto cmd = RecordDrawCommand([&] { return [path, b, st = Opt(stroke), alpha, f = Opt(filter)](DrawScope& d) { d.DrawPath(path, b, st ? &*st : nullptr, alpha, f ? &*f : nullptr); }; });
        if (cmd) return;
        if (!m_Target.quads) {
            if (auto* probe = detail::DrawInspection::current) probe->Path(m_State.m, path, b, stroke);
            return;
        }
        if (b.IsLayered()) {
            Rect bounds = path.Bounds();
            if (stroke) {
                const float grow = std::max(stroke->width, 1.0f) * std::max(stroke->miter, 1.0f);
                bounds = { bounds.left - grow, bounds.top - grow, bounds.right + grow, bounds.bottom + grow };
            }
            FillLayered([&] { DrawPath(path, Color(0xFFFFFFFFu), stroke); }, bounds, b, alpha, filter);
            return;
        }
        QuadRenderer::Paint paint;
        Color solid;
        float a;
        if (!MakePaint(b, alpha, &paint, solid, a)) {
            if (solid.Alpha() * a <= 0) return;
            PathCoverage(path, stroke, Scaled(ToRgba(solid), a), nullptr, FilterRow(filter));
            return;
        }
        if (a <= 0) return;
        PathCoverage(path, stroke, { a, a, a, a }, &paint, FilterRow(filter));
    }

    void DrawScope::DrawImage(const gfx::ImageBitmap& image, Rect src, Offset dst, Size size, float alpha, const gfx::ColorFilter* filter,
                              gfx::FilterQuality quality) {
        auto cmd = RecordDrawCommand([&] { return [image, src, dst, size, alpha, f = Opt(filter), quality](DrawScope& d) { d.DrawImage(image, src, dst, size, alpha, f ? &*f : nullptr, quality); }; });
        if (cmd) return;
        if (!m_Target.quads) {
            if (auto* probe = detail::DrawInspection::current; probe && image)
                probe->Image(m_State.m, { dst.x, dst.y, dst.x + size.width, dst.y + size.height }, image, quality);
            return;
        }
        if (!m_Target.images || !image) return;
        const float a = alpha * m_State.alpha;
        if (a <= 0) return;
        const AtlasPage* page = m_Target.images->PageFor(image);
        if (!page) return;
        const float iw = float(image.Width()), ih = float(image.Height());
        ApplyTransform();
        m_Target.quads->DrawAtlas({ dst.x, dst.y, size.width, size.height },
                                  { src.left / iw, src.top / ih, src.Width() / iw, src.Height() / ih }, *page,
                                  { a, a, a, a }, QuadRenderer::Mode::Color, nullptr, FilterRow(filter), quality == gfx::FilterQuality::None);
    }

    void DrawScope::DrawExternalFrame(const AtlasPage& page, Offset dst, Size size, float alpha, bool opaque) {
        auto cmd = RecordDrawCommand([&] { return [p = &page, dst, size, alpha, opaque](DrawScope& d) { d.DrawExternalFrame(*p, dst, size, alpha, opaque); }; });
        if (cmd) return;
        if (!m_Target.quads) return;
        const float a = alpha * m_State.alpha;
        if (a <= 0) return;
        ApplyTransform();
        m_Target.quads->DrawExternal({ dst.x, dst.y, size.width, size.height }, { 0, 0, 1, 1 }, page, a, opaque);
    }

    void DrawScope::DrawMaskShader(const gfx::ImageBitmap& mask, const gfx::Brush& brush, Offset origin, float alpha,
                                   const gfx::ColorFilter* filter) {
        auto cmd = RecordDrawCommand([&] { return [mask, brush, origin, alpha, f = Opt(filter)](DrawScope& d) { d.DrawMaskShader(mask, brush, origin, alpha, f ? &*f : nullptr); }; });
        if (cmd) return;
        if (brush.IsLayered()) {
            const Rect bounds{ origin.x, origin.y, origin.x + float(mask.Width()), origin.y + float(mask.Height()) };
            FillLayered([&] { DrawMaskShader(mask, gfx::Brush::SolidColor(Color(0xFFFFFFFFu)), origin, 1); }, bounds, brush, alpha, filter);
            return;
        }
        if (!m_Target.quads || !m_Target.images || !mask) return;
        const AtlasPage* page = m_Target.images->PageFor(mask);
        if (!page) return;
        QuadRenderer::Paint paint;
        Color solid;
        float a;
        const bool gradient = MakePaint(brush, alpha, &paint, solid, a);
        if (a <= 0) return;
        ApplyTransform();
        m_Target.quads->DrawAtlas({ origin.x, origin.y, float(mask.Width()), float(mask.Height()) }, { 0, 0, 1, 1 }, *page,
                                  gradient ? Rgba{ a, a, a, a } : Scaled(ToRgba(solid), a),
                                  QuadRenderer::Mode::MaskShader, gradient ? &paint : nullptr, FilterRow(filter));
    }

    void DrawScope::DrawRipple(const Ripple& r) {
        auto cmd = RecordDrawCommand([&] { return [r](DrawScope& d) { d.DrawRipple(r); }; });
        if (cmd) return;
        if (!m_Target.quads || !m_Target.filters || m_State.alpha <= 0 || !(r.radius > 0)) return;
        // AnimatedRippleDrawable::draw, in its float arithmetic (in_noisePhase = phase * 0.001).
        constexpr float kPi = 3.1415926535897932384626f, kRight = kPi * 0.0078125f, kLeft = kPi * -0.0078125f, kScale = 1.5f;
        const float cx1 = float(0.01 * std::cos(kScale * 0.55)), cy1 = float(0.01 * std::sin(kScale * 0.55));
        const float cx2 = float(-0.0066 * std::cos(kScale * 0.45)), cy2 = float(-0.0066 * std::sin(kScale * 0.45));
        const float cx3 = float(-0.0066 * std::cos(kScale * 0.35)), cy3 = float(-0.0066 * std::sin(kScale * 0.35));
        const float phase = r.turbulencePhase;
        const float rotation1 = float(phase * kRight + 1.7 * kPi);
        const float rotation2 = float(phase * kLeft + 2 * kPi);
        const float rotation3 = float(phase * kRight + 2.75 * kPi);
        const float data[12] = {
            float(kScale * 0.5 + phase * cx1), float(kScale * 0.5 + phase * cy1),
            float(kScale * 0.2 + phase * cx2), float(kScale * 0.2 + phase * cy2),
            float(kScale + phase * cx3), float(kScale + phase * cy3),
            std::cos(rotation1), std::sin(rotation1),
            std::cos(rotation2), std::sin(rotation2),
            std::cos(rotation3), std::sin(rotation3),
        };
        const int row = m_Target.filters->RowForData(data, std::size(data));
        if (row < 0) return;
        ApplyTransform();
        QuadRenderer::Ripple q;
        q.originX = r.origin.x; q.originY = r.origin.y;
        q.touchX = r.touch.x; q.touchY = r.touch.y;
        q.radius = r.radius;
        q.progress = r.progress;
        q.maxRadius = r.maxRadius;
        q.width = r.resolution.width; q.height = r.resolution.height;
        q.noisePhase = float(double(phase) * 0.001);
        // layout(color) uniforms: straight sRGB components.
        q.color = { ((r.color.argb >> 16) & 0xff) / 255.0f, ((r.color.argb >> 8) & 0xff) / 255.0f, (r.color.argb & 0xff) / 255.0f, r.color.Alpha() };
        q.sparkleAlpha = r.sparkleColor.Alpha();
        q.alpha = m_State.alpha;
        q.dataRow = row;
        m_Target.quads->DrawRipple(q);
    }

    void DrawScope::DrawLighting(Rect rect, std::vector<float> uniforms) {
        auto cmd = RecordDrawCommand([&] { return [rect, uniforms](DrawScope& d) { d.DrawLighting(rect, uniforms); }; });
        if (cmd) return;
        if (auto* probe = detail::DrawInspection::current) probe->Lighting(m_State.m, rect, uniforms);
        constexpr std::size_t kRow = 24;
        if (!m_Target.quads || !m_Target.filters || m_State.alpha <= 0 || uniforms.size() < 2 * kRow || uniforms.size() % kRow) return;
        uniforms[kRow + 2] = m_State.alpha;
        const int row = m_Target.filters->RowsForData(uniforms.data(), int(uniforms.size() / kRow));
        if (row < 0) return;
        ApplyTransform();
        QuadRenderer::Lighting l;
        l.x = rect.left; l.y = rect.top; l.width = rect.Width(); l.height = rect.Height();
        l.dataRow = row;
        m_Target.quads->DrawLighting(l);
    }

    void DrawScope::DrawVertices(const gfx::Vertices& v, Color color, float alpha) { DrawVertices(v, gfx::Brush::SolidColor(color), alpha); }

    void DrawScope::DrawVertices(const gfx::Vertices& v, const gfx::Brush& brush, float alpha, const gfx::ColorFilter* filter, gfx::BlendMode blendMode) {
        if (blendMode != gfx::BlendMode::SrcOver) { WithBlend(*this, blendMode, [&] { DrawVertices(v, brush, alpha, filter); }); return; }
        auto cmd = RecordDrawCommand([&] { return [v, brush, alpha, f = Opt(filter), blendMode](DrawScope& d) { d.DrawVertices(v, brush, alpha, f ? &*f : nullptr, blendMode); }; });
        if (cmd) return;
        if (!m_Target.quads) {
            if (auto* probe = detail::DrawInspection::current) probe->Vertices(m_State.m, v, brush, m_State.blend);
            return;
        }
        const float a = alpha * m_State.alpha;
        if (a <= 0 || v.positions.empty()) return;
        Rect bounds{ 1e30f, 1e30f, -1e30f, -1e30f };
        for (const Offset q : v.positions)
            bounds = { std::min(bounds.left, q.x), std::min(bounds.top, q.y), std::max(bounds.right, q.x), std::max(bounds.bottom, q.y) };
        if (QuickReject(bounds, 1)) return;
        gfx::Brush shader = brush;
        if (shader.kind == gfx::Brush::Kind::Shader) {
            if (!shader.shader || !*shader.shader) return;
            shader = (*shader.shader)(m_Size);
        }
        const bool gradient = (shader.kind == gfx::Brush::Kind::Linear || shader.kind == gfx::Brush::Kind::Radial ||
                               shader.kind == gfx::Brush::Kind::Sweep) && shader.colors.size() >= 2;
        const bool isShader = gradient || shader.kind == gfx::Brush::Kind::Image || shader.kind == gfx::Brush::Kind::Composite;
        // hwui drops the shader without texture coordinates; Compose's ShaderBrush paints black.
        const Color paintColor = isShader ? Color(0xff000000) : shader.colors.empty() ? Color::Transparent() : shader.colors[0];
        QuadRenderer::TrianglePaint tp;
        QuadRenderer::Paint gp;
        if (!v.textureCoordinates.empty()) {
            if (gradient && m_Target.gradients) {
                float g[4];
                shader.Resolve(m_Size, g);
                gp.kind = shader.kind == gfx::Brush::Kind::Linear ? QuadRenderer::Paint::Kind::Linear
                        : shader.kind == gfx::Brush::Kind::Radial ? QuadRenderer::Paint::Kind::Radial : QuadRenderer::Paint::Kind::Sweep;
                std::copy(g, g + 4, gp.geometry);
                gp.tile = std::uint8_t(shader.tile);
                gp.rampV = m_Target.gradients->RowFor(shader);
                tp.paint = &gp;
            } else if (shader.kind == gfx::Brush::Kind::Image && shader.image && m_Target.images) {
                if ((tp.image = m_Target.images->PageFor(shader.image))) {
                    tp.imageWidth = float(shader.image.Width());
                    tp.imageHeight = float(shader.image.Height());
                    tp.tileX = std::uint8_t(shader.tile);
                    tp.tileY = std::uint8_t(shader.tileY);
                }
            }
        }
        const bool shaded = tp.paint || tp.image;
        const std::vector<std::uint32_t> list = v.TriangleList();
        std::vector<QuadRenderer::Vertex> out;
        out.reserve(list.size());
        const gfx::Matrix& m = m_State.m;
        auto at = [](const auto& values, std::uint32_t i) { return values[std::min<std::size_t>(i, values.size() - 1)]; };
        for (std::uint32_t i : list) {
            if (i >= v.positions.size()) return;
            const Offset p = m.Map(v.positions[i]);
            // With a shader: SkBlendMode::kModulate of the shader (source) and the vertex colour
            // (destination); without: kDst, the vertex colour.
            const Color base = !v.colors.empty() ? at(v.colors, i) : shaded ? Color(0xFFFFFFFFu) : paintColor;
            const Rgba c = Scaled(ToRgba(base), a);
            QuadRenderer::Vertex q{ p.x, p.y, c.r, c.g, c.b, c.a };
            if (shaded) {
                const Offset t = at(v.textureCoordinates, i);
                q.sx = t.x;
                q.sy = t.y;
                q.mode = 3;
            }
            out.push_back(q);
        }
        ApplyClip();
        tp.filterRow = FilterRow(filter);
        m_Target.quads->DrawTriangles(out.data(), out.size(), tp, int(m_State.blend));
    }

    namespace {
        // HWUI multiplyAlpha: SkColorSetA(color, alpha * SkColorGetA(color)).
        Color ShadowMultiplyAlpha(Color c, float alpha) {
            const std::uint32_t a = std::uint32_t(alpha * float((c.argb >> 24) & 0xff));
            return Color(((a & 0xff) << 24) | (c.argb & 0xFFFFFFu));
        }
        // SkRRect's view of the outline: a rect, a circle, a simple circular round rect, or none
        // of these (another shape the analytic path cannot draw).
        struct ShadowRRect { Rect rect; float radius = 0; bool isRect = false, isOval = false, ok = false; };
        ShadowRRect ClassifyOutline(const gfx::Outline& o) {
            ShadowRRect r;
            if (const auto* rect = std::get_if<Rect>(&o.value)) {
                r.rect = *rect;
                r.isRect = r.ok = true;
                return r;
            }
            const auto* rr = std::get_if<gfx::RoundRect>(&o.value);
            if (!rr) return r;
            r.rect = rr->rect;
            const Offset rad = rr->topLeft;
            const bool equal = rr->topRight == rad && rr->bottomRight == rad && rr->bottomLeft == rad;
            if (!equal) return r;
            float xr = rad.x, yr = rad.y;
            // SkRRect::setRectXY: radii scaled down to fit, square corners for a zero radius.
            const float w = r.rect.Width(), h = r.rect.Height();
            if (w < xr + xr || h < yr + yr) {
                const float scale = std::min(w / (xr + xr), h / (yr + yr));
                xr = std::min(xr * scale, w / 2);
                yr = std::min(yr * scale, h / 2);
            }
            if (xr <= 0 || yr <= 0) {
                r.isRect = r.ok = true;
                return r;
            }
            if (std::fabs(xr - yr) > 1.0f / 4096) return r;   // IsNearlySimpleCircular
            r.radius = xr;
            r.isOval = xr >= w / 2 && yr >= h / 2;
            // drawFastShadow handles ovals only when they are circles.
            r.ok = !r.isOval || std::fabs(w - h) <= 1.0f / 4096;
            return r;
        }
    }

    namespace {
        // The outline a blurred shadow fills (SkPaint::kStrokeAndFill_Style: the union filled
        // once, not two translucent draws). Empty when the union fails.
        gfx::Path BlurredShadowOutline(const gfx::PathShadow& shadow) {
            if (shadow.strokeWidth <= 0) return shadow.blurPath;
            gfx::Stroke stroke;
            stroke.width = shadow.strokeWidth;
            gfx::Path edge;
            for (const gfx::Polyline& c : gfx::StrokeToPolygons(shadow.blurPath, stroke, {})) {
                if (c.points.empty()) continue;
                edge.MoveTo(c.points[0].x, c.points[0].y);
                for (std::size_t i = 1; i < c.points.size(); ++i) edge.LineTo(c.points[i].x, c.points[i].y);
                edge.Close();
            }
            gfx::Path filled;
            if (!filled.Op(shadow.blurPath, edge, gfx::PathOperation::Union)) return {};
            return filled;
        }

        // Blurred shadow outlines by caster (its path, the matrix without its translation, the
        // height and the light). On a flat plane a caster that moves by t moves its ambient
        // outline by t and its spot outline by scale * t without changing either, so a scrolled
        // caster reuses the outline, and through it the mask in the path cache.
        struct BlurredShadowEntry { gfx::Path outline; float sigma = 0, e = 0, f = 0, scale = 1; };
        std::unordered_map<std::uint64_t, BlurredShadowEntry>& BlurredShadows() {
            static std::unordered_map<std::uint64_t, BlurredShadowEntry> cache;
            return cache;
        }
        // SkShadowUtils' CachedTessellations for the meshes: an ambient mesh is made without the
        // translation and then moved (MakePathShadow), so it serves the caster anywhere under the
        // same matrix; a spot mesh is made with the light where it is, so it serves the caster
        // where it was (its key holds the translation and the light).
        struct MeshShadowEntry { std::vector<gfx::ShadowMeshVertex> triangles; float e = 0, f = 0; };
        std::unordered_map<std::uint64_t, MeshShadowEntry>& MeshShadows() {
            static std::unordered_map<std::uint64_t, MeshShadowEntry> cache;
            return cache;
        }
    }

    void DrawScope::DrawShadow(const gfx::Outline& outline, float elevation, Color ambientColor, Color spotColor, float casterAlpha,
                               const gfx::ShadowProjection* projection) {
        auto cmd = RecordDrawCommand([&] { return [outline, elevation, ambientColor, spotColor, casterAlpha, pr = Opt(projection)](DrawScope& d) { d.DrawShadow(outline, elevation, ambientColor, spotColor, casterAlpha, pr ? &*pr : nullptr); }; });
        if (cmd) return;
        if (!m_Target.quads || !std::isfinite(elevation) || elevation <= 0 || !std::isfinite(casterAlpha)) return;
        const gfx::ShadowLight& light = m_Target.shadowLight;
        // EndReorderBarrierDrawable::drawShadow
        if (casterAlpha <= 0.0f) return;
        const float ambientAlpha = (light.ambientAlpha / 255.f) * casterAlpha;
        const float spotAlpha = (light.spotAlpha / 255.f) * casterAlpha;
        const Color ambient = ShadowMultiplyAlpha(ambientColor, ambientAlpha);
        const Color spot = ShadowMultiplyAlpha(spotColor, spotAlpha);
        const bool transparent = casterAlpha < 1.0f;
        const float occluderHeight = elevation;   // zParams (0, 0, z)

        // SurfaceDrawContext::drawFastShadow: rects, circles and simple circular round rects under
        // a similarity that keeps rects axis-aligned.
        const gfx::Matrix& m = m_State.m;
        const bool rectStaysRect = (m.b == 0 && m.c == 0) || (m.a == 0 && m.d == 0);
        const float sx2 = m.a * m.a + m.b * m.b, sy2 = m.c * m.c + m.d * m.d;
        const bool similarity = std::fabs(sx2 - sy2) <= 1e-4f * std::max(sx2, 1.0f) && std::fabs(m.a * m.c + m.b * m.d) <= 1e-4f * std::max(sx2, 1.0f);
        const ShadowRRect rr = ClassifyOutline(outline);
        if (projection || !rectStaysRect || !similarity || !rr.ok) {
            gfx::ShadowProjection dev;
            if (projection) dev = *projection;
            else dev.zPlane = { 0, 0, elevation };
            const auto h = dev.matrix;
            // Current affine transform * the optional local homography.
            for (int j = 0; j < 3; ++j) {
                dev.matrix[j] = m.a * h[j] + m.c * h[3 + j] + m.e * h[6 + j];
                dev.matrix[3 + j] = m.b * h[j] + m.d * h[3 + j] + m.f * h[6 + j];
            }
            gfx::Path path;
            // Outline.setRoundRect's native SkPath is clockwise (unlike Compose Path's default).
            if (const auto* r = std::get_if<Rect>(&outline.value)) path.AddRect(*r, gfx::Path::Direction::Clockwise);
            else if (const auto* r = std::get_if<gfx::RoundRect>(&outline.value)) path.AddRoundRect(*r, gfx::Path::Direction::Clockwise);
            else path = std::get<gfx::Path>(outline.value);
            auto draw = [&](Color color, const gfx::ShadowLight* source) {
                if (color.Alpha() <= 0) return;
                // Without a projection the plane is flat and the matrix affine: see BlurredShadows.
                std::uint64_t key = 0;
                if (!projection) {
                    key = path.Hash();
                    const float params[8] = { m.a, m.b, m.c, m.d, elevation, transparent ? 1.0f : 0.0f, source ? source->z : -1.0f, source ? source->radius : -1.0f };
                    const auto* b = reinterpret_cast<const std::uint8_t*>(params);
                    for (std::size_t i = 0; i < sizeof(params); ++i) { key ^= b[i]; key *= 1099511628211ull; }
                    if (const auto it = BlurredShadows().find(key); it != BlurredShadows().end()) {
                        const BlurredShadowEntry& c = it->second;
                        DrawBlurredShadowPath(c.outline, c.sigma, { c.scale * (m.e - c.e), c.scale * (m.f - c.f) }, color);
                        return;
                    }
                }
                const Rgba c = Scaled(ToRgba(color), m_State.alpha);
                auto drawMesh = [&](const std::vector<gfx::ShadowMeshVertex>& triangles, float dx, float dy) {
                    std::vector<QuadRenderer::Vertex> out;
                    out.reserve(triangles.size());
                    for (const gfx::ShadowMeshVertex& v : triangles)
                        out.push_back({ v.position.x + dx, v.position.y + dy, c.r, c.g, c.b, c.a, v.coverage, 0, 0, 2.0f });
                    if (out.empty()) return;
                    ApplyClip();
                    m_Target.quads->DrawTriangles(out.data(), out.size());
                };
                std::uint64_t meshKey = 0;
                if (key) {
                    meshKey = key ^ 0x9e3779b97f4a7c15ull;
                    if (source) {
                        const float at[4] = { m.e, m.f, source->x, source->y };
                        const auto* b = reinterpret_cast<const std::uint8_t*>(at);
                        for (std::size_t i = 0; i < sizeof(at); ++i) { meshKey ^= b[i]; meshKey *= 1099511628211ull; }
                    }
                    if (const auto it = MeshShadows().find(meshKey); it != MeshShadows().end()) {
                        drawMesh(it->second.triangles, m.e - it->second.e, m.f - it->second.f);
                        return;
                    }
                }
                const gfx::PathShadow shadow = gfx::MakePathShadow(path, dev, source, transparent);
                if (shadow.blurred) {
                    BlurredShadowEntry entry{ BlurredShadowOutline(shadow), shadow.sigma, m.e, m.f, 1 };
                    if (source) {
                        float radius = 0;
                        Offset translate;
                        gfx::ShadowMetrics::GetSpotParams(elevation, source->x, source->y, source->z, source->radius, &radius, &entry.scale, &translate);
                    }
                    DrawBlurredShadowPath(entry.outline, entry.sigma, {}, color);
                    if (key) {
                        if (BlurredShadows().size() >= 256) BlurredShadows().clear();
                        BlurredShadows().emplace(key, std::move(entry));
                    }
                    return;
                }
                drawMesh(shadow.triangles, 0, 0);
                if (meshKey) {
                    if (MeshShadows().size() >= 256) MeshShadows().clear();
                    MeshShadows().emplace(meshKey, MeshShadowEntry{ shadow.triangles, m.e, m.f });
                }
            };
            draw(ambient, nullptr);
            draw(spot, &light);
            return;
        }
        if (rr.rect.Empty() || !std::isfinite(sx2) || sx2 == 0) return;
        const float stateAlpha = m_State.alpha;

        // The light in device space; 1/scale of the matrix.
        const Offset devLight{ light.x, light.y };
        const bool scaleTranslate = m.b == 0 && m.c == 0;
        const float devToSrcScale = scaleTranslate ? 1.0f / std::fabs(m.a) : 1.0f / std::sqrt(m.a * m.a + m.c * m.c);
        auto mapRect = [&](Rect r) {
            const Offset p0 = m.Map({ r.left, r.top }), p1 = m.Map({ r.right, r.bottom });
            return Rect{ std::min(p0.x, p1.x), std::min(p0.y, p1.y), std::max(p0.x, p1.x), std::max(p0.y, p1.y) };
        };
        const float matrixFactor = std::fabs(m.a + m.c);   // viewMatrix[kMScaleX] + viewMatrix[kMSkewX]
        std::vector<gfx::ShadowVertex> verts;
        auto emit = [&](Color color, Rect srcRect, float srcRadius, bool oval, float blurWidth, float insetWidth) {
            // ShadowRRectOp::Make
            const float scaledRadius = std::fabs(srcRadius * matrixFactor);
            const float scaledInsetWidth = std::fabs(insetWidth * matrixFactor);
            if (scaledInsetWidth <= 0) return;
            const Rgba c = Scaled(ToRgba(color), stateAlpha);
            const float rgba[4] = { c.r, c.g, c.b, c.a };
            gfx::AppendShadowRRect(verts, rgba, mapRect(srcRect), scaledRadius, oval, blurWidth, scaledInsetWidth);
        };

        if (((ambient.argb >> 24) & 0xff) > 0) {
            float devSpaceInsetWidth = gfx::ShadowMetrics::AmbientBlurRadius(occluderHeight);
            const float umbraRecipAlpha = gfx::ShadowMetrics::AmbientRecipAlpha(occluderHeight);
            const float devSpaceAmbientBlur = devSpaceInsetWidth * umbraRecipAlpha;
            // Outset to the border of the penumbra.
            const float ambientPathOutset = devSpaceInsetWidth * devToSrcScale;
            const Rect outsetRect{ rr.rect.left - ambientPathOutset, rr.rect.top - ambientPathOutset, rr.rect.right + ambientPathOutset,
                                   rr.rect.bottom + ambientPathOutset };
            const float outsetRad = rr.isOval ? outsetRect.Width() / 2 : rr.radius + ambientPathOutset;
            if (transparent) devSpaceInsetWidth = outsetRect.Width();   // a large inset forces a fill
            emit(ambient, outsetRect, outsetRad, rr.isOval, devSpaceAmbientBlur, devSpaceInsetWidth);
        }

        if (((spot.argb >> 24) & 0xff) > 0) {
            float devSpaceSpotBlur, spotScale;
            Offset spotOffset;
            gfx::ShadowMetrics::GetSpotParams(occluderHeight, devLight.x, devLight.y, light.z, light.radius, &devSpaceSpotBlur, &spotScale, &spotOffset);
            const float srcSpaceSpotBlur = devSpaceSpotBlur * devToSrcScale;
            // The translate under the scale, mapped back into source space.
            spotOffset.x += spotScale * m.e;
            spotOffset.y += spotScale * m.f;
            const float det = m.a * m.d - m.b * m.c;
            if (det == 0) return;
            {
                // ctmInverse->mapPoint(spotOffset)
                const float x = spotOffset.x - m.e, y = spotOffset.y - m.f;
                spotOffset = { (m.d * x - m.c * y) / det, (-m.b * x + m.a * y) / det };
            }
            // The transformed shadow rrect (scale about the origin, then the offset).
            const Rect shadowRect{ rr.rect.left * spotScale + spotOffset.x, rr.rect.top * spotScale + spotOffset.y,
                                   rr.rect.right * spotScale + spotOffset.x, rr.rect.bottom * spotScale + spotOffset.y };
            const float spotRadius = rr.isRect ? 0.0f : (rr.isOval ? shadowRect.Width() / 2 : rr.radius * spotScale);
            const float blurOutset = srcSpaceSpotBlur;
            float insetWidth = blurOutset;
            if (transparent) {
                insetWidth += shadowRect.Width();
            } else {
                float maxOffset;
                if (rr.isRect) {
                    maxOffset = std::max(std::max(std::fabs(shadowRect.left - rr.rect.left), std::fabs(shadowRect.top - rr.rect.top)),
                                         std::max(std::fabs(shadowRect.right - rr.rect.right), std::fabs(shadowRect.bottom - rr.rect.bottom)));
                } else {
                    const float dr = spotRadius - rr.radius;
                    const Offset ul{ shadowRect.left - rr.rect.left + dr, shadowRect.top - rr.rect.top + dr };
                    const Offset lr{ shadowRect.right - rr.rect.right - dr, shadowRect.bottom - rr.rect.bottom - dr };
                    maxOffset = std::sqrt(std::max(ul.x * ul.x + ul.y * ul.y, lr.x * lr.x + lr.y * lr.y)) + dr;
                }
                insetWidth += std::max(blurOutset, maxOffset);
            }
            const Rect outsetRect{ shadowRect.left - blurOutset, shadowRect.top - blurOutset, shadowRect.right + blurOutset,
                                   shadowRect.bottom + blurOutset };
            const float outsetRad = rr.isOval ? outsetRect.Width() / 2 : spotRadius + blurOutset;
            emit(spot, outsetRect, outsetRad, rr.isOval, 2.0f * devSpaceSpotBlur, insetWidth);
        }

        if (verts.empty()) return;
        std::vector<QuadRenderer::Vertex> out;
        out.reserve(verts.size());
        for (const gfx::ShadowVertex& v : verts) out.push_back({ v.x, v.y, v.r, v.g, v.b, v.a, v.px, v.py, v.pz, 1.0f });
        ApplyClip();
        m_Target.quads->DrawTriangles(out.data(), out.size());
    }

    void DrawScope::DrawBlurredShadowPath(const gfx::Path& outline, float sigma, Offset shift, Color color) {
        if (!m_Target.paths || !m_Target.quads || m_State.alpha <= 0 || outline.IsEmpty()) return;
        const gfx::Path& path = outline;
        const float pad = std::ceil(3 * sigma) + 1;
        const Rect bounds = path.Bounds().Translate(shift);
        // Keep sources just outside the viewport and clip: they can blur into visible pixels.
        // The enclosing clip applies only when the finished shadow is composited.
        Rect d{ std::floor(bounds.left - pad), std::floor(bounds.top - pad),
                std::ceil(bounds.right + pad), std::ceil(bounds.bottom + pad) };
        d = d.Intersect(FlatViewport().Inflate(pad));
        if (d.Empty()) return;
        const State saved = m_State;
        m_State.m = gfx::Matrix::Translate(shift.x, shift.y);
        m_State.clip = false;
        float ox = 0, oy = 0;
        const auto* mask = static_cast<const PathCache::Entry*>(PathMask(path, nullptr, ox, oy, &d));
        m_State = saved;
        if (!mask) return;
        QuadRenderer& q = *m_Target.quads;
        q.SetTransform({});
        q.SetClip({});
        q.SetBlendMode(int(gfx::BlendMode::SrcOver));
        const int x = int(d.left), y = int(d.top), w = int(d.Width()), h = int(d.Height());
        q.BeginLayer(x, y, w, h);
        q.DrawAtlas({ ox + float(mask->x), oy + float(mask->y), float(mask->w), float(mask->h) }, mask->uv, *mask->page,
                    { 1, 1, 1, 1 }, QuadRenderer::Mode::TintedCoverage);
        auto image = q.EndLayer();
        const kiln::RectF rect{ d.left, d.top, d.Width(), d.Height() };
        auto uv = [&] { return kiln::RectF{ 0, 0, d.Width() / image.page->Width(), d.Height() / image.page->Height() }; };
        for (int pass = 0; pass < 2 && image.page && sigma > 0; ++pass) {
            q.BeginLayer(x, y, w, h);
            q.DrawBlur(rect, uv(), *image.page, 1, pass == 0 ? 1.0f / image.page->Width() : 0,
                       pass == 1 ? 1.0f / image.page->Height() : 0, sigma, true);
            image = q.EndLayer();
        }
        ApplyClip();
        ApplyBlend(m_State.blend);
        if (image.page) q.DrawAtlas(rect, uv(), *image.page, Scaled(ToRgba(color), m_State.alpha), QuadRenderer::Mode::TintedCoverage);
    }

    void DrawScope::BeginLayer(Rect bounds, float alpha, const gfx::Path* clipPath, gfx::BlendMode blend, const gfx::ColorFilter* colorFilter) {
        auto cmd = RecordDrawCommand([&] { return [bounds, alpha, cp = Opt(clipPath), blend, f = Opt(colorFilter)](DrawScope& d) { d.BeginLayer(bounds, alpha, cp ? &*cp : nullptr, blend, f ? &*f : nullptr); }; });
        if (cmd) return;
        if (!m_Target.quads && detail::DrawInspection::current) detail::DrawInspection::current->Layer(m_State.m, bounds, alpha);
        BeginLayerImpl(bounds, alpha, clipPath, false, blend, colorFilter);
    }

    Rect DrawScope::WindowBounds() const { return { 0, 0, m_Target.viewportWidth, m_Target.viewportHeight }; }

    Rect DrawScope::FlatViewport() const {
        for (auto i = m_Layers.rbegin(); i != m_Layers.rend(); ++i)
            if (i->active && i->projection) return i->device;
        return WindowBounds();
    }

    namespace {
        Rect AffineLayerBounds(const gfx::Matrix& m, Rect bounds) {
            if (bounds.Empty() || !bounds.IsFinite()) return {};
            const std::array corners{ m.Map({ bounds.left, bounds.top }), m.Map({ bounds.right, bounds.top }),
                m.Map({ bounds.left, bounds.bottom }), m.Map({ bounds.right, bounds.bottom }) };
            return detail::FlatPolygonBounds(corners);
        }
        Rect RoundOut(Rect r) {
            return { std::floor(r.left), std::floor(r.top), std::ceil(r.right), std::ceil(r.bottom) };
        }
    }

    Rect DrawScope::LayerDeviceRect(Rect bounds, const detail::LayerProjection* projection) const {
        const Rect flat = AffineLayerBounds(m_State.m, bounds);
        if (flat.Empty() || !flat.IsFinite()) return {};
        Rect aperture = FlatViewport();
        if (m_State.clip && SameMatrix(m_State.clipInverse, {})) aperture = aperture.Intersect(RoundOut(m_State.clipRect));
        if (m_State.clip) aperture = aperture.Intersect(RoundOut(m_State.clipOuter));
        if (!projection) return RoundOut(flat).Intersect(aperture);
        const Rect visible = detail::FlatPolygonBounds(detail::VisibleFlatPolygon(*projection, flat, aperture));
        return visible.Empty() ? Rect{} : RoundOut(visible.Inflate(1).Intersect(flat));
    }

    void DrawScope::BeginLayerImpl(Rect bounds, float alpha, const gfx::Path* clipPath, bool forClip, gfx::BlendMode blend,
                                   const gfx::ColorFilter* colorFilter, const std::array<float, 9>* projective) {
        // A clip's layer composites at full alpha; its content keeps drawing with the current one.
        // It also carries the enclosing blend mode to its composite.
        Layer l{ m_State, forClip ? 1.0f : alpha * m_State.alpha, {}, false, nullptr, forClip,
                 forClip ? m_State.blend : blend, colorFilter ? std::make_shared<gfx::ColorFilter>(*colorFilter) : nullptr,
                 projective ? detail::DeviceProjection(m_State.m, *projective) : std::nullopt };
        if (clipPath) {
            l.clip = std::make_shared<gfx::Path>(*clipPath);
            bounds = bounds.Intersect(clipPath->Bounds());
        }
        const Rect d = LayerDeviceRect(bounds, l.projection ? &*l.projection : nullptr);
        const auto coordinateFits = [](float v) { return double(v) >= INT32_MIN && double(v) <= INT32_MAX; };
        if (m_Target.quads && d.IsFinite() && coordinateFits(d.left) && coordinateFits(d.top) &&
            m_Target.quads->CanAllocateLayer(d.Width(), d.Height()) && l.alpha > 0 && m_State.alpha > 0 && (!projective || l.projection)) {
            l.device = d;
            l.active = true;
            m_Target.quads->BeginLayer(int(d.left), int(d.top), int(d.Width()), int(d.Height()));
        }
        m_Layers.push_back(l);
        // Content draws opaque into the layer, clipped to its bounds; the enclosing clip applies
        // when the layer is composited.
        m_State.alpha = l.active ? (forClip ? l.saved.alpha : 1.0f) : 0.0f;
        m_State.clip = false;
        m_State.blend = gfx::BlendMode::SrcOver;
        if (forClip) ++m_State.clipLayers;
        ClipRect(bounds);
    }

    void DrawScope::BeginLayerProjective(Rect bounds, float alpha, const std::array<float, 9>& h, const gfx::Path* clipPath,
                                         gfx::BlendMode blend, const gfx::ColorFilter* colorFilter) {
        auto cmd = RecordDrawCommand([&] {
            return [bounds, alpha, h, cp = Opt(clipPath), blend, f = Opt(colorFilter)](DrawScope& d) {
                d.BeginLayerProjective(bounds, alpha, h, cp ? &*cp : nullptr, blend, f ? &*f : nullptr);
            };
        });
        if (cmd) return;
        if (!m_Target.quads && detail::DrawInspection::current) detail::DrawInspection::current->Layer(m_State.m, bounds, alpha);
        BeginLayerImpl(bounds, alpha, clipPath, false, blend, colorFilter, &h);
    }

    namespace {
        Offset CenterOf(Rect r) { return { r.left + r.Width() / 2, r.top + r.Height() / 2 }; }

        std::optional<QuadRenderer::Transform> AnchoredProjection(const detail::LayerProjection& m, Offset anchor) {
            // The vertex shader's homogeneous constant is 1. Put the origin at a known
            // point in front of the camera, rather than at the window's unrelated origin.
            const double w = detail::ProjectionDepth(m, anchor);
            const auto mapped = detail::ProjectPoint(m, anchor);
            if (!mapped) return std::nullopt;
            return QuadRenderer::Transform{ float(m[0] / w), float(m[3] / w), float(m[1] / w), float(m[4] / w), mapped->x, mapped->y,
                                            float(m[6] / w), float(m[7] / w) };
        }

        Offset VisibleProjectionAnchor(const detail::LayerProjection& map, Rect bounds, Offset preferred) {
            if (detail::ProjectionDepth(map, preferred) > 1e-6) return preferred;
            // The visible polygon's device rectangle may still contain a corner behind the
            // camera. Rebase the shader at its front-most corner, and let it clip w <= 0.
            return { map[6] >= 0 ? bounds.right : bounds.left, map[7] >= 0 ? bounds.bottom : bounds.top };
        }

        void DrawBackdropPage(QuadRenderer& q, const AtlasPage& page, Rect source, const detail::LayerProjection* map = nullptr,
                              Offset anchor = {}, float alpha = 1) {
            QuadRenderer::Transform transform;
            if (map) {
                anchor = VisibleProjectionAnchor(*map, source, anchor);
                const auto t = AnchoredProjection(*map, anchor);
                if (!t) return;
                transform = *t;
            } else {
                anchor = {};
            }
            q.SetTransform(transform);
            q.DrawAtlas({ source.left - anchor.x, source.top - anchor.y, source.Width(), source.Height() },
                        { 0, 0, source.Width() / float(page.Width()), source.Height() / float(page.Height()) }, page,
                        { alpha, alpha, alpha, alpha },
                        QuadRenderer::Mode::Color);
            q.SetTransform({});
        }
    }

    void DrawScope::EndLayerProjective() {
        auto cmd = RecordDrawCommand([&] { return [](DrawScope& d) { d.EndLayerProjective(); }; });
        if (cmd) return;
        EndClipLayers();
        if (m_Layers.empty()) return;
        Layer l = m_Layers.back();
        m_Layers.pop_back();
        MaskLayer(l);
        m_State = l.saved;
        ApplyClip();
        if (!l.active) return;
        const QuadRenderer::LayerResult r = m_Target.quads->EndLayer();
        if (!r.page || !l.projection) return;
        const Offset anchor = VisibleProjectionAnchor(*l.projection, l.device, CenterOf(l.device));
        const auto transform = AnchoredProjection(*l.projection, anchor);
        if (!transform) return;
        const float u = l.device.Width() / float(r.page->Width()), v = l.device.Height() / float(r.page->Height());
        m_Target.quads->SetTransform(*transform);
        CompositeLayer(l, { l.device.left - anchor.x, l.device.top - anchor.y, l.device.Width(), l.device.Height() }, { 0, 0, u, v }, *r.page);
        m_Target.quads->SetTransform({});
    }

    void DrawScope::MaskLayer(const Layer& l) {
        if (l.active && l.clip) {
            // Mask the layer to the path: dst *= coverage, under the layer's own transform.
            State inner = m_State;
            m_State = l.saved;
            m_State.clip = false;
            ApplyClip();
            float ox = 0, oy = 0;
            if (const auto* e = static_cast<const PathCache::Entry*>(PathMask(*l.clip, nullptr, ox, oy, &l.device))) {
                m_Target.quads->SetTransform({});
                m_Target.quads->DrawMask({ ox + float(e->x), oy + float(e->y), float(e->w), float(e->h) }, e->uv, *e->page);
            }
            m_State = inner;
        }
    }

    bool DrawScope::GaussianBlur(const AtlasPage*& page, int x, int y, int& cw, int& ch, float sx, float sy, bool decal, float maxSigma) {
        QuadRenderer& q = *m_Target.quads;
        auto uvNow = [&] { return kiln::RectF{ 0, 0, float(cw) / float(page->Width()), float(ch) / float(page->Height()) }; };
        if (sx > maxSigma || sy > maxSigma) {
            const int tw = sx > maxSigma ? std::max(int(std::floor(float(cw) * maxSigma / sx)), 1) : cw;
            const int th = sy > maxSigma ? std::max(int(std::floor(float(ch) * maxSigma / sy)), 1) : ch;
            sx *= float(tw) / float(cw);
            sy *= float(th) / float(ch);
            // One bilinear step at a time, never below half, as RescaleMode::kRepeatedLinear.
            while (cw != tw || ch != th) {
                const int nw = std::max(tw, (cw + 1) / 2), nh = std::max(th, (ch + 1) / 2);
                const kiln::RectF uv = uvNow();
                q.BeginLayer(x, y, nw, nh);
                q.DrawAtlas({ float(x), float(y), float(nw), float(nh) }, uv, *page, { 1, 1, 1, 1 }, QuadRenderer::Mode::Color);
                page = q.EndLayer().page;
                cw = nw; ch = nh;
                if (!page) return false;
            }
        }
        for (int pass = 0; pass < 2; ++pass) {
            const float sigma = pass == 0 ? sx : sy;
            if (sigma <= 0) continue;
            const kiln::RectF uv = uvNow();
            q.BeginLayer(x, y, cw, ch);
            const float su = pass == 0 ? 1.0f / float(page->Width()) : 0, sv = pass == 0 ? 0 : 1.0f / float(page->Height());
            q.DrawBlur({ float(x), float(y), float(cw), float(ch) }, uv, *page, 1, su, sv, sigma, decal);
            page = q.EndLayer().page;
            if (!page) return false;
        }
        return true;
    }

    void DrawScope::EndLayerEffects(const std::vector<LayerBlur>& blurs, Offset offset) {
        auto cmd = RecordDrawCommand([&] { return [blurs, offset](DrawScope& d) { d.EndLayerEffects(blurs, offset); }; });
        if (cmd) return;
        EndClipLayers();
        if (m_Layers.empty()) return;
        Layer l = m_Layers.back();
        m_Layers.pop_back();
        MaskLayer(l);
        m_State = l.saved;
        if (!l.active) { ApplyClip(); return; }
        QuadRenderer& q = *m_Target.quads;
        QuadRenderer::LayerResult r = q.EndLayer();
        if (!r.page) { ApplyClip(); return; }
        const gfx::Matrix& m = l.saved.m;
        const kiln::RectF rect{ l.device.left, l.device.top, l.device.Width(), l.device.Height() };
        const int x = int(l.device.left), y = int(l.device.top), w = int(l.device.Width()), h = int(l.device.Height());
        // Each blur is a horizontal then a vertical pass, into layers over the same device
        // pixels, unclipped. Sigmas are local; the passes run in device pixels. Past Skia's
        // kMaxLinearBlurSigma (4 texels) the image is first scaled down (repeated bilinear
        // halving) so the sigma fits, blurred there, and scaled back up when composited
        // (GrBlurUtils GaussianBlur's rescale). cw x ch: the image's texels now.
        int cw = w, ch = h;
        auto uvNow = [&](const QuadRenderer::LayerResult& lr) {
            return kiln::RectF{ 0, 0, float(cw) / float(lr.page->Width()), float(ch) / float(lr.page->Height()) };
        };
        q.SetTransform({});
        q.SetClip({});
        // Back to the layer's own pixels, for what is measured in them.
        auto fullSize = [&] {
            if (cw == w && ch == h) return true;
            q.BeginLayer(x, y, w, h);
            q.DrawAtlas(rect, uvNow(r), *r.page, { 1, 1, 1, 1 }, QuadRenderer::Mode::Color);
            r = q.EndLayer();
            cw = w; ch = h;
            return r.page != nullptr;
        };
        for (const LayerBlur& b : blurs) {
            // BlurShaders.MaxGrainAmplitude; the shader takes the cell's size and it as one number.
            const float grain = b.grain > 0 ? float(std::max(b.grainCell, 1)) + std::min(b.grain, 1.0f) * 0.1767767f : 0.0f;
            if (b.intensity) {
                if (!fullSize()) { ApplyClip(); return; }
                r = { ProgressiveBlur(r.page, l.device, b, grain), {} };
                if (!r.page) { ApplyClip(); return; }
                continue;
            }
            // Sigmas in the image's current texels.
            float sx = b.sigmaX * std::hypot(m.a, m.b) * float(cw) / float(w), sy = b.sigmaY * std::hypot(m.c, m.d) * float(ch) / float(h);
            if (!GaussianBlur(r.page, x, y, cw, ch, sx, sy, b.decal)) { ApplyClip(); return; }
            if (grain > 0 && (sx > 0 || sy > 0)) {
                const kiln::RectF uv = uvNow(r);
                q.BeginLayer(x, y, w, h);
                q.DrawGrain(rect, uv, *r.page, grain);
                r = q.EndLayer();
                cw = w; ch = h;
                if (!r.page) { ApplyClip(); return; }
            }
        }
        ApplyClip();
        // An offset commutes with the blurs (the image's edges move with it).
        const Offset d{ m.a * offset.x + m.c * offset.y, m.b * offset.x + m.d * offset.y };
        q.SetTransform({ 1, 0, 0, 1, d.x, d.y });
        CompositeLayer(l, rect, uvNow(r), *r.page);   // scaled back up, bilinear
        q.SetTransform({});
    }

    // A progressive blur of `image`, the layer over `device`, under the state the layer began in.
    const AtlasPage* DrawScope::ProgressiveBlur(const AtlasPage* image, Rect device, const LayerBlur& b, float grain) {
        QuadRenderer::LayerResult r{ image, {} };
        QuadRenderer& q = *m_Target.quads;
        const kiln::RectF rect{ device.left, device.top, device.Width(), device.Height() };
        const int x = int(device.left), y = int(device.top), w = int(device.Width()), h = int(device.Height());
        // An image or composite intensity is painted into a layer over the same pixels, whose
        // alpha the passes read; a gradient is evaluated in the passes, in device space.
        const AtlasPage* mask = nullptr;
        if (b.intensity->IsLayered()) {
            Save();
            m_State.alpha = 1;
            m_State.blend = gfx::BlendMode::SrcOver;
            q.BeginLayer(x, y, w, h);
            Rect local{ 1e30f, 1e30f, -1e30f, -1e30f };
            const gfx::Matrix inv = Inverse(m_State.m);
            for (const Offset c : { Offset{ device.left, device.top }, Offset{ device.right, device.top },
                                    Offset{ device.left, device.bottom }, Offset{ device.right, device.bottom } }) {
                const Offset p = inv.Map(c);
                local = { std::min(local.left, p.x), std::min(local.top, p.y), std::max(local.right, p.x), std::max(local.bottom, p.y) };
            }
            PaintBrush(local, *b.intensity);
            mask = q.EndLayer().page;
            Restore();
            if (!mask) return nullptr;
        }
        QuadRenderer::Paint paint;
        Color solid;
        float unused;
        if (mask) {
            paint.kind = QuadRenderer::Paint::Kind::Color;
        } else if (!MakePaint(*b.intensity, 1, &paint, solid, unused)) {
            paint.kind = QuadRenderer::Paint::Kind::Linear;   // constant intensity: a flat ramp
            const gfx::Brush flat = gfx::Brush::LinearGradient({ solid, solid }, { 0, 0 }, { 1, 0 });
            MakePaint(flat, 1, &paint, solid, unused);
        }
        const gfx::Matrix& m = m_State.m;
        auto uvOf = [&](const QuadRenderer::LayerResult& lr) {
            return kiln::RectF{ 0, 0, rect.w / float(lr.page->Width()), rect.h / float(lr.page->Height()) };
        };
        q.SetTransform({});
        q.SetClip({});
        // Horizontal then vertical, as Compose chains its two runtime-shader passes.
        for (int pass = 0; pass < 2; ++pass) {
            const float scale = pass == 0 ? std::hypot(m.a, m.b) : std::hypot(m.c, m.d);
            q.BeginLayer(x, y, w, h);
            const float su = pass == 0 ? 1.0f / float(r.page->Width()) : 0, sv = pass == 0 ? 0 : 1.0f / float(r.page->Height());
            q.DrawProgressiveBlur(rect, uvOf(r), *r.page, su, sv, std::min(b.maxRadius * scale, 150.0f), b.decal, paint, mask, pass == 1 ? grain : 0);
            r = q.EndLayer();
            if (!r.page) return nullptr;
        }
        return r.page;
    }

    bool DrawScope::TraceDraws() const { return m_Target.quads && !m_Target.quads->Measuring(); }

    void DrawScope::BeginModulateAlpha(float alpha) {
        if (m_Recording) {
            m_Recording->emplace_back([alpha](DrawScope& d) { d.BeginModulateAlpha(alpha); });
        } else if (TraceDraws()) {
            if (!m_AlphaTrace) {
                auto& q = *m_Target.quads;
                m_AlphaTrace = AlphaTrace{ m_State, m_Layers, q.MarkTargetPrefix(), q.OpenTargets() - 1 };
            }
            auto& trace = *m_AlphaTrace;
            const auto id = ++trace.nextId;
            trace.spine.push_back(id);
            trace.commands.emplace_back([alpha, id](DrawScope& d) { d.ReplayModulateAlpha(alpha, id); });
        }
        m_Stack.push_back(m_State);
        m_State.alpha *= alpha;
    }

    void DrawScope::EndModulateAlpha() {
        if (m_Recording) {
            m_Recording->emplace_back([](DrawScope& d) { d.EndModulateAlpha(); });
            if (!m_Stack.empty()) { m_State = m_Stack.back(); m_Stack.pop_back(); }
            return;
        }
        if (m_ReplayAlphaTrace) {
            if (m_ReplayAlphaGroups.back()) EndLayerPlain(0, 0);
            m_ReplayAlphaGroups.pop_back();
        } else if (m_AlphaTrace && TraceDraws()) {
            m_AlphaTrace->spine.pop_back();
            if (m_AlphaTrace->spine.empty()) m_AlphaTrace.reset();
            else m_AlphaTrace->commands.emplace_back([](DrawScope& d) { d.EndModulateAlpha(); });
            // Replay the paired restore from EndModulateAlpha itself.
            const bool saved = std::exchange(m_InDrawCommand, true);
            Restore();
            m_InDrawCommand = saved;
            return;
        }
        Restore();
    }

    void DrawScope::SetLayerBackdropAlpha(float alpha) {
        auto cmd = RecordDrawCommand([&] { return [alpha](DrawScope& d) { d.SetLayerBackdropAlpha(alpha); }; });
        if (cmd || m_Layers.empty()) return;
        m_Layers.back().backdropAlpha = std::round(std::clamp(alpha, 0.f, 1.f) * 255) / 255;
    }

    void DrawScope::ReplayModulateAlpha(float alpha, std::size_t id) {
        m_Stack.push_back(m_State);
        const auto& spine = m_ReplayAlphaTrace->spine;
        const bool group = std::ranges::find(spine, id) != spine.end();
        m_ReplayAlphaGroups.push_back(group);
        if (!group) { m_State.alpha *= alpha; return; }
        // saveLayerAlpha(null): no bounds from the graphics layer, only the current aperture.
        Rect target = WindowBounds();
        for (const auto& layer : m_Layers) if (layer.active) target = layer.device;
        const State saved = m_State;
        m_State.m = {};
        const float a = std::round(std::clamp(alpha, 0.f, 1.f) * 255) / 255;
        BeginLayerImpl(target, a, nullptr, false);
        m_Layers.back().saved = saved;
        m_Layers.back().alpha = m_Layers.back().backdropAlpha = a;
        m_State.m = saved.m;
        if (m_Layers.back().active) m_State.alpha = saved.alpha;
        m_State.blend = saved.blend;
    }

    void DrawScope::CaptureModulatedBackdrop(Backdrop& b, const std::array<float, 9>* projection) {
        auto& q = *m_Target.quads;
        const auto& trace = *m_AlphaTrace;
        const auto base = q.OpenTargets();
        // The replay begins inside a fresh transparent alpha group. Keep a tiny scratch root
        // even if the group is clipped away, so no replay command touches the visible target.
        // The ancestor prefix is copied only over the sampled aperture by CaptureBackdropSource.
        q.BeginLayer(0, 0, 1, 1);
        DrawScope replay(*this, m_Dir, m_Target);
        replay.m_State = trace.initial;
        replay.m_Layers = trace.layers;
        replay.m_ReplayAlphaTrace = &trace;
        for (const auto& command : trace.commands) command(replay);
        // Copy the changed targets, inlining the simulated spine, before discarding it.
        replay.CaptureBackdropSource(b, projection, trace.level, base);
        while (q.OpenTargets() > base) q.EndLayer();
        ApplyTransform();
        ApplyClip();
        ApplyBlend(m_State.blend);
    }

    void DrawScope::CaptureBackdrop(Rect bounds, const std::array<float, 9>* projection, int shrink) {
        if (m_Recording) {
            m_Recording->push_back([bounds, h = Opt(projection), shrink](DrawScope& d) { d.CaptureBackdrop(bounds, h ? &*h : nullptr, shrink); });
            return;
        }
        Backdrop& b = m_Backdrops.emplace_back();
        b.bounds = bounds;
        b.shrink = shrink;
        if (TraceDraws() && m_State.alpha > 0) {
            if (m_AlphaTrace) CaptureModulatedBackdrop(b, projection);
            else CaptureBackdropSource(b, projection, 0, 0);
        }
        if (m_AlphaTrace && TraceDraws()) {
            // An earlier backdrop keeps its actual capture. Never recursively replay its capture.
            m_AlphaTrace->commands.emplace_back([b](DrawScope& d) { d.m_Backdrops.push_back(b); });
        }
    }

    void DrawScope::CaptureBackdropSource(Backdrop& b, const std::array<float, 9>* projection,
                                          std::size_t splitLevel, std::size_t scratchBase) {
        QuadRenderer& q = *m_Target.quads;
        b.device = AffineLayerBounds(m_State.m, b.bounds);
        if (b.device.Empty() || !b.device.IsFinite()) return;

        struct Level {
            const Layer* layer = nullptr;
            const AtlasPage* page = nullptr;
            Rect rect;
            Offset anchor;
        };
        std::vector<Level> levels(1);  // the window, followed by active layers
        for (const Layer& l : m_Layers) if (l.active) levels.push_back({ .layer = &l });
        if (splitLevel >= levels.size() || levels.size() - splitLevel + scratchBase != q.OpenTargets()) return;
        auto map = projection ? detail::DeviceProjection(m_State.m, *projection) : detail::IdentityProjection;
        if (!map) return;
        // Start in the target's flat space. An open perspective target is still drawn flat;
        // only after crossing that layer's boundary do its ancestors see the projected pixels.
        bool needsProjection = projection != nullptr;
        for (std::size_t i = levels.size(); i-- > 0;) {
            Level& level = levels[i];
            const Rect limit = level.layer ? level.layer->device : WindowBounds();
            if (!needsProjection) level.rect = RoundOut(b.device).Intersect(limit);
            else {
                const auto visible = detail::VisibleFlatPolygon(*map, b.device, limit);
                if (!visible.empty()) {
                    Offset center{};
                    std::vector<Offset> footprint;
                    footprint.reserve(visible.size());
                    for (const Offset v : visible) {
                        if (const auto p = detail::ProjectPoint(*map, v)) footprint.push_back(*p);
                        center = center + v;
                    }
                    if (const auto anchor = detail::ProjectPoint(*map, center / float(visible.size()))) {
                        level.anchor = *anchor;
                        const auto r = detail::FlatPolygonBounds(footprint);
                        if (!r.Empty()) level.rect = RoundOut(r.Inflate(1)).Intersect(limit);
                    }
                }
            }
            if (level.layer && level.layer->projection) {
                *map = detail::MultiplyProjection(*level.layer->projection, *map);
                needsProjection = true;
            }
        }
        if (levels.size() > 1 || needsProjection || m_ReplayAlphaTrace) b.shrink = 1;   // levels meet at full size
        const auto inverse = detail::InvertProjection(*map);
        if (!inverse) return;
        if (needsProjection) b.inverse = *inverse;
        for (std::size_t i = 0; i < levels.size(); ++i) {
            Level& level = levels[i];
            const Rect r = level.rect;
            const bool prefix = m_ReplayAlphaTrace && i == splitLevel;
            const auto index = i < splitLevel || prefix ? i : i - splitLevel + scratchBase;
            if (!r.Empty()) level.page = q.CopyTarget(index, int(r.left), int(r.top), int(r.Width()), int(r.Height()),
                                                       prefix ? std::optional{m_ReplayAlphaTrace->prefix} : std::nullopt, b.shrink);
        }

        // Inline the ancestor spine. Keep bounds and clips, and the capture-only ModulateAlpha
        // groups. Omit normal group alpha, color filters, and blend: the real composites will
        // apply them once. A delayed path clip masks the whole subtree, not just the earlier runs.
        const State saved = m_State;
        ApplyBlend(gfx::BlendMode::SrcOver);
        for (std::size_t i = levels.size(); i-- > 0;) {
            Level& level = levels[i];
            if (!level.page) continue;  // neither this layer nor its children can draw outside its extent
            const Level* child = i + 1 < levels.size() && levels[i + 1].page ? &levels[i + 1] : nullptr;
            if (!child && !(level.layer && level.layer->clip)) continue;
            q.SetClip({});
            const Rect r = level.rect;
            q.BeginLayer(int(r.left), int(r.top), int(r.Width()), int(r.Height()));
            DrawBackdropPage(q, *level.page, r);
            if (child) {
                m_State = child->layer->saved;
                ApplyClip();
                DrawBackdropPage(q, *child->page, child->rect, child->layer->projection ? &*child->layer->projection : nullptr,
                                 child->anchor, child->layer->backdropAlpha);
            }
            if (level.layer) MaskLayer(*level.layer);
            level.page = q.EndLayer().page;
        }
        m_State = saved;
        ApplyClip();
        ApplyBlend(m_State.blend);
        b.page = levels[0].page;
        b.source = levels[0].rect;
        b.anchor = levels[0].anchor;
    }

    void DrawScope::DrawBackdrop(const std::vector<LayerBlur>& blurs, Offset offset) {
        auto cmd = RecordDrawCommand([&] { return [blurs, offset](DrawScope& d) { d.DrawBackdrop(blurs, offset); }; });
        if (cmd) return;
        if (m_Backdrops.empty()) return;
        const Backdrop b = std::move(m_Backdrops.back());
        m_Backdrops.pop_back();
        if (!m_Target.quads) {
            if (auto* probe = detail::DrawInspection::current) probe->Backdrop(m_State.m, b.bounds, blurs, offset);
            return;
        }
        // Decal blurs fade out past what was captured. The output clip is restored on composite;
        // it must not trim the pixels the blur samples around the boundary.
        Rect around = b.bounds;
        for (const LayerBlur& blur : blurs)
            if (blur.decal && !blur.intensity)
                around = { around.left - 3 * blur.sigmaX, around.top - 3 * blur.sigmaY, around.right + 3 * blur.sigmaX, around.bottom + 3 * blur.sigmaY };
        if (m_Target.quads->Measuring()) {
            // The capture is not materialized during ink measurement, but its output can
            // extend past the earlier draws, especially inside an unclipped projected layer.
            DrawRect(Color::Black(), { around.left + offset.x, around.top + offset.y }, { around.Width(), around.Height() });
            return;
        }
        if (!b.page) return;
        const State saved = m_State;
        m_State.clip = false;
        BeginLayer(around, 1);
        m_Layers.back().saved = saved;
        if (m_Layers.back().active) {
            // Clip the reprojected source to the flat capture extent before filtering.
            m_State.clip = false;
            if (b.inverse || !AxisAligned()) ClipRect(b.bounds);
            ApplyClip();
            ApplyBlend(gfx::BlendMode::SrcOver);
            DrawBackdropPage(*m_Target.quads, *b.page, b.source, b.inverse ? &*b.inverse : nullptr, b.anchor);
        }
        EndLayerEffects(blurs, offset);
    }

    namespace {
        Rect Join(Rect a, Rect b) { return { std::min(a.left, b.left), std::min(a.top, b.top), std::max(a.right, b.right), std::max(a.bottom, b.bottom) }; }
        float Area(Rect r) { return std::max(r.Width(), 0.0f) * std::max(r.Height(), 0.0f); }
        // How far from a piece's edge its shadow (exp(-3 d^2)) can be seen, and its rim.
        float GlassReach(const GlassOptics& o) {
            float reach = 1.25f * std::max(o.shadowRadius, 0.0f) + std::abs(o.shadowOffset) + o.rimWidth + 1;
            if (o.material)
                for (const auto& s : o.material->shadows)
                    if (!s.inner) reach = std::max(reach, (std::hypot(s.x, s.y) + s.spread + 1.5f * s.blur) * o.dp + 1);
            return reach;
        }
    }

    float GlassLayers::Shown(float b) const {
        for (const Fill& f : fills) {
            float to = f.grey;
            switch (f.blend) {
                case Blend::Darken: to = std::min(b, f.grey); break;
                case Blend::Multiply: to = b * f.grey; break;
                case Blend::Lighten: to = std::max(b, f.grey); break;
                case Blend::Screen: to = b + f.grey - b * f.grey; break;
                case Blend::PlusDarker: to = std::max(b + f.grey - 1, 0.0f); break;
                case Blend::PlusLighter: to = std::min(b + f.grey, 1.0f); break;
                case Blend::Normal: case Blend::Luminosity: break;   // of a grey: the fill's
            }
            b += (to - b) * f.alpha;
        }
        return b;
    }

    std::vector<std::vector<GlassPiece>> GlassClusters(std::vector<GlassPiece> pieces, float merge) {
        // The smooth minimum joins two outlines closer than half its distance, and bends them a
        // little up to all of it.
        std::vector<std::vector<GlassPiece>> out;
        while (!pieces.empty()) {
            auto& cluster = out.emplace_back();
            cluster.push_back(std::move(pieces.front()));
            pieces.erase(pieces.begin());
            for (std::size_t i = 0; i < cluster.size(); ++i)
                for (auto it = pieces.begin(); it != pieces.end() && cluster.size() < kMaxGlassPieces;) {
                    const Rect a = cluster[i].rect, b = it->rect;
                    const float dx = std::max({ a.left - b.right, b.left - a.right, 0.0f }), dy = std::max({ a.top - b.bottom, b.top - a.bottom, 0.0f });
                    if (std::hypot(dx, dy) < merge) { cluster.push_back(std::move(*it)); it = pieces.erase(it); }
                    else ++it;
                }
        }
        return out;
    }

    void DrawScope::DrawGlass(std::vector<GlassPiece> pieces, const GlassOptics& optics) {
        std::erase_if(pieces, [](const GlassPiece& p) { return p.presence <= 0 || p.rect.Empty() || !p.rect.IsFinite(); });
        if (pieces.empty()) return;
        // One image of what is behind serves pieces near each other, while it is not too much
        // larger than theirs together.
        struct Group { Rect bounds; std::vector<std::vector<GlassPiece>> clusters; };
        std::vector<Group> groups;
        // Each image costs a few render passes whatever its size, which phones feel: about as
        // much as a quarter of the window.
        const float passes = 0.25f * m_Target.viewportWidth * m_Target.viewportHeight;
        for (auto& cluster : GlassClusters(std::move(pieces), optics.merge)) {
            Rect bounds = cluster[0].rect;
            for (const auto& p : cluster) bounds = Join(bounds, p.rect);
            bounds = bounds.Inflate(2 * optics.blurSigma + 1);
            groups.push_back({ bounds, {} });
            groups.back().clusters.push_back(std::move(cluster));
        }
        for (bool joined = true; joined;) {
            joined = false;
            for (std::size_t i = 0; i < groups.size() && !joined; ++i)
                for (std::size_t j = i + 1; j < groups.size() && !joined; ++j) {
                    const Rect both = Join(groups[i].bounds, groups[j].bounds);
                    if (Area(both) > Area(groups[i].bounds) + Area(groups[j].bounds) + passes) continue;
                    groups[i].bounds = both;
                    for (auto& c : groups[j].clusters) groups[i].clusters.push_back(std::move(c));
                    groups.erase(groups.begin() + std::ptrdiff_t(j));
                    joined = true;
                }
        }
        const float sigma = optics.blurSigma * std::min(std::hypot(m_State.m.a, m_State.m.b), std::hypot(m_State.m.c, m_State.m.d));
        const int shrink = sigma >= 12 ? 4 : sigma >= 5 ? 2 : 1;   // leaves a blur wide enough to hide it
        for (const Group& g : groups) CaptureBackdrop(g.bounds, nullptr, shrink);   // all before any piece draws
        for (auto it = groups.rbegin(); it != groups.rend(); ++it) DrawGlassBackdrop(it->clusters, optics);
    }

    void DrawScope::DrawGlassBackdrop(const std::vector<std::vector<GlassPiece>>& clusters, const GlassOptics& o) {
        auto cmd = RecordDrawCommand([&] { return [clusters, o](DrawScope& d) { d.DrawGlassBackdrop(clusters, o); }; });
        if (cmd) return;
        if (m_Backdrops.empty()) return;
        const Backdrop b = std::move(m_Backdrops.back());
        m_Backdrops.pop_back();
        const float reach = GlassReach(o);
        const auto boundsOf = [&](const std::vector<GlassPiece>& c) {
            Rect r = c[0].rect;
            for (const auto& p : c) r = Join(r, p.rect);
            return r.Inflate(reach);
        };
        if (!m_Target.quads) {
            if (auto* probe = detail::DrawInspection::current)
                for (const auto& c : clusters) probe->Glass(m_State.m, c, o);
            return;
        }
        if (m_Target.quads->Measuring()) {
            for (const auto& c : clusters) { const Rect r = boundsOf(c); DrawRect(Color::Black(), { r.left, r.top }, { r.Width(), r.Height() }); }
            return;
        }
        if (!b.page || !m_Target.filters || m_State.alpha <= 0) return;
        QuadRenderer& q = *m_Target.quads;
        const gfx::Matrix& m = m_State.m;
        const AtlasPage* image = b.page;
        Rect source = b.source;
        q.SetTransform({});
        q.SetClip({});
        ApplyBlend(gfx::BlendMode::SrcOver);
        if (b.inverse) {
            // Behind a perspective layer: back to the layer's own flat pixels first.
            source = RoundOut(b.device).Intersect(FlatViewport());
            if (source.Empty() || !q.CanAllocateLayer(source.Width(), source.Height())) { ApplyClip(); ApplyBlend(m_State.blend); return; }
            q.BeginLayer(int(source.left), int(source.top), int(source.Width()), int(source.Height()));
            DrawBackdropPage(q, *b.page, b.source, &*b.inverse, b.anchor);
            image = q.EndLayer().page;
        }
        // The page's last column and row may reach past the source by less than a texel.
        const int shrink = b.shrink;
        int cw = (int(source.Width()) + shrink - 1) / shrink, ch = (int(source.Height()) + shrink - 1) / shrink;
        source.right = source.left + float(cw * shrink);
        source.bottom = source.top + float(ch * shrink);
        const bool blurred = o.blurSigma * std::hypot(m.a, m.b) >= 0.5f || o.blurSigma * std::hypot(m.c, m.d) >= 0.5f;   // less cannot be seen
        if (!image) return;
        if (blurred && !GaussianBlur(image, int(source.left), int(source.top), cw, ch, o.blurSigma * std::hypot(m.a, m.b) / float(shrink),
                                         o.blurSigma * std::hypot(m.c, m.d) / float(shrink), false, 3)) { ApplyClip(); ApplyBlend(m_State.blend); return; }
        ApplyClip();
        ApplyBlend(m_State.blend);
        ApplyTransform();
        constexpr std::size_t kRow = FilterTable::kCols * 4;
        int materialRow = -1;
        if (o.material) {
            // A texel per fill (grey, alpha, blend mode), then two per shadow (the same and whether
            // it is inside; offset, sigma, spread).
            std::vector<float> u;
            for (const auto& f : o.material->fills) u.insert(u.end(), { f.grey, f.alpha, float(f.blend), 0 });
            for (const auto& s : o.material->shadows)
                u.insert(u.end(), { s.grey, s.alpha, float(s.blend), s.inner ? 1.0f : 0.0f, s.x * o.dp, s.y * o.dp, s.blur * 0.5f * o.dp, s.spread * o.dp });
            const std::size_t rows = (u.size() + kRow - 1) / kRow;
            u.resize(rows * kRow, 0.0f);
            materialRow = m_Target.filters->RowsForData(u.data(), int(rows));
            if (materialRow < 0) return;
        }
        const auto channel = [](Color c, int shift) { return float((c.argb >> shift) & 0xff) / 255.0f; };
        for (const auto& c : clusters) {
            std::vector<float> u((1 + c.size()) * kRow, 0.0f);
            const float head[] = { float(c.size()), std::max(o.merge, 0.0f), std::max(o.rimWidth, 1e-3f), m_State.alpha,
                                   o.lensDepth, o.lensBend, o.dispersion, o.saturation,
                                   o.darkest, o.lightest, o.rimLight, o.edgeShade,
                                   o.lightX, o.lightY, o.shadowAlpha, o.shadowRadius,
                                   o.shadowOffset, o.solidity, float(materialRow), o.smoothing,
                                   channel(o.solid, 16), channel(o.solid, 8), channel(o.solid, 0),
                                   o.material ? float(o.material->fills.size()) + float(o.material->shadows.size()) / 64.0f : 0.0f };
            std::copy(std::begin(head), std::end(head), u.begin());
            for (std::size_t i = 0; i < c.size(); ++i) {
                const GlassPiece& p = c[i];
                const float row[] = { p.rect.left, p.rect.top, p.rect.right, p.rect.bottom,
                                      p.radii[0], p.radii[1], p.radii[2], p.radii[3],
                                      channel(p.tint, 16), channel(p.tint, 8), channel(p.tint, 0), p.tint.Alpha(),
                                      p.press.x, p.press.y, p.glow, std::max(p.glowRadius, 1.0f), p.presence };
                std::copy(std::begin(row), std::end(row), u.begin() + std::ptrdiff_t((1 + i) * kRow));
            }
            const int row = m_Target.filters->RowsForData(u.data(), int(1 + c.size()));
            if (row < 0) return;   // more glass than a frame's table holds
            for (const GlassPiece& p : c) {
                if (!p.probe) continue;
                Rect on{ INFINITY, INFINITY, -INFINITY, -INFINITY };
                for (const Offset at : { Offset{ p.rect.left, p.rect.top }, { p.rect.right, p.rect.top }, { p.rect.left, p.rect.bottom }, { p.rect.right, p.rect.bottom } }) {
                    const float x = m.a * at.x + m.c * at.y + m.e, y = m.b * at.x + m.d * at.y + m.f;
                    on = { std::min(on.left, x), std::min(on.top, y), std::max(on.right, x), std::max(on.bottom, y) };
                }
                on = on.Intersect(source);
                if (on.Empty()) continue;
                const float u = float(cw) / source.Width() / float(image->Width()), v = float(ch) / source.Height() / float(image->Height());
                q.AskBrightness(*image, { (on.left - source.left) * u, (on.top - source.top) * v, (on.right - source.left) * u, (on.bottom - source.top) * v }, *p.probe);
                p.probe->Asked(o);
            }
            const Rect r = boundsOf(c);
            q.DrawGlass({ .rect = { r.left, r.top, r.Width(), r.Height() }, .source = { source.left, source.top, source.Width(), source.Height() },
                          .width = float(cw), .height = float(ch), .dataRow = row }, *image);
        }
    }

    void DrawScope::EndLayer(float stretchX, float stretchY) {
        auto cmd = RecordDrawCommand([&] { return [=](DrawScope& d) { d.EndLayer(stretchX, stretchY); }; });
        if (cmd) return;
        EndClipLayers();
        EndLayerPlain(stretchX, stretchY);
    }

    void DrawScope::EndLayerPlain(float stretchX, float stretchY) {
        if (m_Layers.empty()) return;
        Layer l = m_Layers.back();
        m_Layers.pop_back();
        MaskLayer(l);
        m_State = l.saved;
        ApplyClip();
        if (!l.active) return;
        const QuadRenderer::LayerResult r = m_Target.quads->EndLayer();
        if (!r.page) return;
        const float a = l.alpha;
        const float u = l.device.Width() / float(r.page->Width()), v = l.device.Height() / float(r.page->Height());
        m_Target.quads->SetTransform({});
        if (stretchX != 0 || stretchY != 0)
            m_Target.quads->DrawStretched({ l.device.left, l.device.top, l.device.Width(), l.device.Height() }, { 0, 0, u, v }, *r.page, a, stretchX, stretchY);
        else
            CompositeLayer(l, { l.device.left, l.device.top, l.device.Width(), l.device.Height() }, { 0, 0, u, v }, *r.page);
    }

    void DrawScope::CompositeLayer(const Layer& l, const kiln::RectF& rect, const kiln::RectF& uv, const AtlasPage& page) {
        const float a = l.alpha;
        ApplyBlend(l.blend);
        m_Target.quads->DrawAtlas(rect, uv, page, { a, a, a, a }, QuadRenderer::Mode::Color, nullptr, FilterRow(l.filter.get()));
        ApplyBlend(m_State.blend);
    }

}
