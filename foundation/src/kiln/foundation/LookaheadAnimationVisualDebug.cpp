#include "kiln/foundation/detail/LookaheadAnimationVisualDebugHelper.h"
#include "kiln/foundation/text/TextMeasurer.h"
#include "kiln/graphics/PathEffect.h"

#include <array>
#include <cmath>
#include <unordered_map>

namespace kiln::foundation {
    namespace {
        using ui::Color;
        using ui::DrawScope;
        using ui::Offset;
        using ui::Rect;
        using ui::Size;
        constexpr LookaheadAnimationVisualDebugConfig Disabled{ .isEnabled = false };

        Color ChooseColor(std::uint64_t key) {
            static constexpr std::array palette{ Color(0xFFEA4335), Color(0xFFF29027), Color(0xFFD148DB), Color(0xFF4285F4), Color(0xFF3AB8BA) };
            thread_local std::unordered_map<std::uint64_t, Color> colors;
            return colors.try_emplace(key, palette[colors.size() % palette.size()]).first->second;
        }
        Offset Center(Rect r) { return { (r.left + r.right) / 2, (r.top + r.bottom) / 2 }; }
        void Border(DrawScope& d, Size size, Color color, float width) {
            gfx::Path path;
            path.AddRect({ 0, 0, size.width, size.height });
            gfx::Stroke stroke{ .width = width };
            d.DrawPath(path, color, &stroke);
        }
        void Highlight(DrawScope& d, Size size, Color color, float width) {
            Border(d, size, Color::White(), 2 * width);
            Border(d, size, color, width);
        }
        Offset Perimeter(Size s, float distance) {
            if (distance <= s.width) return { distance, 0 };
            if (distance <= s.width + s.height) return { s.width, distance - s.width };
            if (distance <= 2 * s.width + s.height) return { 2 * s.width + s.height - distance, s.height };
            return { 0, 2 * (s.width + s.height) - distance };
        }
    }

    void LookaheadAnimationVisualDebugging(kiln::Function<void()> content, LookaheadAnimationVisualDebugConfig config, rt::Key key) {
        rt::Composition::Current()->Provide(LocalLookaheadAnimationVisualDebugConfig, config.isEnabled ? std::optional(config) : std::nullopt,
                                            std::move(content), key);
    }
    void CustomizedLookaheadAnimationVisualDebugging(Color color, kiln::Function<void()> content, rt::Key key) {
        auto& c = *rt::Composition::Current();
        auto config = c.Read(LocalLookaheadAnimationVisualDebugConfig);
        if (config) config->activeElementColor = color;
        c.Provide(LocalLookaheadAnimationVisualDebugConfig, config, std::move(content), key);
    }

    namespace detail {
        const LookaheadAnimationVisualDebugConfig& VisualDebugConfig(const ui::ModifierNode& node) {
            const auto& config = rt::Composition::ReadFrom(node.Owner() ? node.Owner()->ContentScope() : nullptr, LocalLookaheadAnimationVisualDebugConfig);
            return config ? *config : Disabled;
        }

        void DrawProgressIndicator(DrawScope& d, Size size, std::int64_t startNanos) {
            // The transition already drives frames. Sample its clock at replay, including when
            // the root display list is reused. No two extra infinite animations while idle.
            d.Record([size, startNanos, density = d.density](DrawScope& scope) {
                const auto elapsed = std::max<std::int64_t>(0, rt::Dispatcher::Main().LastFrameTimeNanos() - startNanos);
                const float restart = float(elapsed % 1'000'000'000) / 1'000'000'000.f;
                const float reverse = 1 - std::abs(2 * restart - 1);
                const Offset at = Perimeter(size, 2 * (size.width + size.height) * restart);
                const auto gradient = gfx::Brush::RadialGradient({ Color(0xFFEA4335), Color(0xFF4285F4), Color(0xFF34A853),
                                                                  Color(0xFFFBBC04), Color(0xFFEA4335) }, at, 2000);
                gfx::Path path;
                path.AddRect({ 0, 0, size.width, size.height });
                gfx::Stroke stroke{ .width = density * (4 + 8 * reverse) };
                scope.DrawPath(path, gradient, &stroke);
            });
        }

        void LookaheadAnimationVisualDebugHelper::CalculatePath(const anim::SpecPtr& spec, Rect from, Rect to, anim::Vec velocity) {
            m_Path.Reset();
            const Offset start = Center(from);
            m_Delta = Center(to) - start;
            if (!spec || anim::detail::HasStraightPath(spec)) {
                m_Path.MoveTo(0, 0);
                m_Path.LineTo(m_Delta.x, m_Delta.y);
                return;
            }
            const anim::Vec a{ from.left, from.top, from.right, from.bottom }, b{ to.left, to.top, to.right, to.bottom };
            const auto duration = spec->DurationNanos(a, b, velocity, 4);
            m_Path.MoveTo(m_Delta.x, m_Delta.y);
            // Sample backwards so the dashes stay anchored to the destination.
            constexpr int steps = 400;
            for (int i = 1; i < steps; ++i) {
                const auto t = std::int64_t(double(duration) * (1.0 - double(i) / steps));
                const auto p = spec->ValueAt(t, a, b, velocity, 4);
                m_Path.LineTo((p[0] + p[2]) / 2 - start.x, (p[1] + p[3]) / 2 - start.y);
            }
            m_Path.LineTo(0, 0);
        }

        std::string MatchLabel(std::string_view key, int matches) {
            return std::string(key) + ": " + (matches > 9 ? "> 9" : std::to_string(matches)) + "️⃣ matches";
        }
        void LookaheadAnimationVisualDebugHelper::Label(DrawScope& d, const ui::ModifierNode& node, Color color, std::string_view label, bool mismatch) {
            auto* backend = node.Owner()->GetOwner()->Text();
            if (!backend) return;
            if (!m_Measurer || m_Measurer->Backend() != backend) m_Measurer = std::make_shared<TextMeasurer>(backend, d, d.Direction());
            text::TextStyle style(mismatch ? 22.f : 18.f, mismatch ? Color::White() : color);
            style.span.background = mismatch ? color.WithAlpha(.8f) : Color::White().WithAlpha(.6f);
            if (mismatch) style.span.fontWeight = text::FontWeight::Bold();
            const auto layout = m_Measurer->Measure(std::string(label), style, text::TextOverflow::Clip, true, INT_MAX, {}, d.Direction(), ui::Density(d));
            DrawText(d, layout, Color::Unspecified(), { 10, 10 });
        }
        void LookaheadAnimationVisualDebugHelper::DrawInactive(DrawScope& d, const ui::ModifierNode& node, Size size, std::string_view label) {
            const auto& cfg = VisualDebugConfig(node);
            if (cfg.inactiveElementColor == Color::Transparent()) return;
            Highlight(d, size, cfg.inactiveElementColor, d.ToPx(ui::Dp(2.5f)));
            if (cfg.showKeyLabels) Label(d, node, cfg.inactiveElementColor, label);
        }
        void LookaheadAnimationVisualDebugHelper::DrawMismatch(DrawScope& d, const ui::ModifierNode& node, Size size, std::string_view label, int matches) {
            const auto& cfg = VisualDebugConfig(node);
            const Color color = matches ? cfg.multipleMatchesColor : cfg.unmatchedElementColor;
            const float width = d.ToPx(ui::Dp(2.5f)) * (matches ? 3 : 1);
            Highlight(d, size, color, width);
            if (!matches && width > 0) {
                d.Save();
                d.ClipRect({ 0, 0, size.width, size.height });
                for (float x = -size.height; x < size.width; x += 4 * width)
                    d.DrawLine(color.WithAlpha(.3f), { x, size.height }, { x + size.height, 0 }, width);
                d.Restore();
            }
            if (cfg.showKeyLabels) Label(d, node, color, MatchLabel(label, matches), true);
        }
        void LookaheadAnimationVisualDebugHelper::DrawActive(DrawScope& d, const ui::ModifierNode& node, Rect current, Rect target,
                                                            std::uint64_t key, std::string_view label) {
            const auto& cfg = VisualDebugConfig(node);
            Color color = cfg.activeElementColor;
            if (!cfg.showActiveElementVisualizations || color == Color::Transparent()) return;
            const float width = d.ToPx(ui::Dp(2.5f));
            const Offset delta{ target.left - current.left, target.top - current.top };
            static const auto dash = gfx::PathEffect::Dash({ 20, 10 });
            auto draw = [&](Color c, float w, float radius) {
                Border(d, current.GetSize(), c, w);
                d.Save();
                d.Translate(delta);
                Border(d, target.GetSize(), c, w);
                d.Translate(Offset{ target.Width() / 2, target.Height() / 2 } - m_Delta);
                gfx::Stroke stroke{ .width = w, .pathEffect = dash };
                d.DrawPath(m_Path, c, &stroke);
                d.Restore();
                const Offset center{ current.Width() / 2, current.Height() / 2 };
                gfx::Path diamond;
                diamond.MoveTo(center.x, center.y - radius);
                diamond.LineTo(center.x + radius, center.y);
                diamond.LineTo(center.x, center.y + radius);
                diamond.LineTo(center.x - radius, center.y);
                diamond.Close();
                d.DrawPath(diamond, c);
            };
            if (!color.Specified()) {
                draw(Color::White(), 2 * width, 3.5f * width);
                color = ChooseColor(key);
            }
            draw(color, width, 3 * width);
            if (cfg.showKeyLabels) {
                Label(d, node, color, label);
                d.Save();
                d.Translate(delta);
                Label(d, node, color, label);
                d.Restore();
            }
        }
    }
}
