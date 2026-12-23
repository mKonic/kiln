#include <stdexcept>
#include <map>
#include "kiln/animation/Spec.h"
#include "kiln/animation/Spline.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

namespace kiln::anim {

    // --- SpringSimulation.updateValuesSeconds ---------------------------------------------------

    SpringMotion SpringStep(float dampingRatio, float stiffness, float last, float lastVelocity, float finalPosition, double dt) {
        const double naturalFreq = std::sqrt(double(stiffness));
        const double adjusted = last - finalPosition;
        const double dr2 = double(dampingRatio) * dampingRatio;
        const double r = -dampingRatio * naturalFreq;
        double displacement, velocity;
        if (dampingRatio > 1) {
            const double s = naturalFreq * std::sqrt(dr2 - 1);
            const double gp = r + s, gm = r - s;
            const double cb = (gm * adjusted - lastVelocity) / (gm - gp);
            const double ca = adjusted - cb;
            displacement = ca * std::exp(gm * dt) + cb * std::exp(gp * dt);
            velocity = ca * gm * std::exp(gm * dt) + cb * gp * std::exp(gp * dt);
        } else if (dampingRatio == 1.0f) {
            const double ca = adjusted, cb = lastVelocity + naturalFreq * adjusted;
            const double n = -naturalFreq * dt;
            displacement = (ca + cb * dt) * std::exp(n);
            velocity = (ca + cb * dt) * std::exp(n) * (-naturalFreq) + cb * std::exp(n);
        } else {
            const double df = naturalFreq * std::sqrt(1 - dr2);
            const double cosC = adjusted, sinC = (1 / df) * (-r * adjusted + lastVelocity);
            const double dfdt = df * dt;
            displacement = std::exp(r * dt) * (cosC * std::cos(dfdt) + sinC * std::sin(dfdt));
            velocity = displacement * r + std::exp(r * dt) * (-df * cosC * std::sin(dfdt) + df * sinC * std::cos(dfdt));
        }
        return { float(displacement + finalPosition), float(velocity) };
    }

    // --- SpringEstimation.kt --------------------------------------------------------------------

    namespace {
        bool NotFinite(double v) { return !std::isfinite(v); }
        double Newton(double x, auto fn, auto fnPrime) { return x - fn(x) / fnPrime(x); }

        double UnderDamped(double r, double imag, double p0, double v0, double delta) {
            const double c1 = p0, c2 = (v0 - r * c1) / imag;
            return std::log(delta / std::sqrt(c1 * c1 + c2 * c2)) / r;
        }
        double CriticallyDamped(double r, double p0, double v0, double delta) {
            const double c1 = p0, c2 = v0 - r * c1;
            const double t1 = std::log(std::abs(delta / c1)) / r;
            double guess = std::log(std::abs(delta / c2)), t = guess;
            for (int i = 0; i <= 5; ++i) t = guess - std::log(std::abs(t / r));
            const double t2 = t / r;
            double tCurr = NotFinite(t1) ? t2 : NotFinite(t2) ? t1 : std::max(t1, t2);
            const double tInf = -(r * c1 + c2) / (r * c2);
            const double xInf = c1 * std::exp(r * tInf) + c2 * tInf * std::exp(r * tInf);
            double signedDelta;
            if (std::isnan(tInf) || tInf <= 0.0) signedDelta = -delta;
            else if (tInf > 0.0 && -xInf < delta) { if (c2 < 0 && c1 > 0) tCurr = 0.0; signedDelta = -delta; }
            else { tCurr = -(2.0 / r) - (c1 / c2); signedDelta = delta; }
            double tDelta = std::numeric_limits<double>::max();
            for (int it = 0; tDelta > 0.001 && it < 100; ++it) {
                const double tLast = tCurr;
                tCurr = Newton(tCurr, [&](double x) { return (c1 + c2 * x) * std::exp(r * x) + signedDelta; },
                               [&](double x) { return (c2 * (r * x + 1) + c1 * r) * std::exp(r * x); });
                tDelta = std::abs(tLast - tCurr);
            }
            return tCurr;
        }
        double OverDamped(double r1, double r2, double p0, double v0, double delta) {
            const double c2 = (r1 * p0 - v0) / (r1 - r2), c1 = p0 - c2;
            const double t1 = std::log(std::abs(delta / c1)) / r1, t2 = std::log(std::abs(delta / c2)) / r2;
            double tCurr = NotFinite(t1) ? t2 : NotFinite(t2) ? t1 : std::max(t1, t2);
            const double tInf = std::log((c1 * r1) / (-c2 * r2)) / (r2 - r1);
            const double xInf = c1 * std::exp(r1 * tInf) + c2 * std::exp(r2 * tInf);
            double signedDelta;
            if (std::isnan(tInf) || tInf <= 0.0) signedDelta = -delta;
            else if (tInf > 0.0 && -xInf < delta) { if (c2 > 0.0 && c1 < 0.0) tCurr = 0.0; signedDelta = -delta; }
            else { tCurr = std::log(-(c2 * r2 * r2) / (c1 * r1 * r1)) / (r1 - r2); signedDelta = delta; }
            if (std::abs(c1 * r1 * std::exp(r1 * tCurr) + c2 * r2 * std::exp(r2 * tCurr)) < 0.0001) return tCurr;
            double tDelta = std::numeric_limits<double>::max();
            for (int it = 0; tDelta > 0.001 && it < 100; ++it) {
                const double tLast = tCurr;
                tCurr = Newton(tCurr, [&](double x) { return c1 * std::exp(r1 * x) + c2 * std::exp(r2 * x) + signedDelta; },
                               [&](double x) { return c1 * r1 * std::exp(r1 * x) + c2 * r2 * std::exp(r2 * x); });
                tDelta = std::abs(tLast - tCurr);
            }
            return tCurr;
        }
    }

    std::int64_t EstimateSpringDurationNanos(float stiffness, float dampingRatio, float initialVelocity,
                                             float initialDisplacement, float delta) {
        constexpr std::int64_t kMaxLongMillis = std::numeric_limits<std::int64_t>::max() / 1000000;
        if (dampingRatio == 0) return kMaxLongMillis * 1000000;
        const double k = stiffness, dr = dampingRatio;
        const double damping = 2.0 * dr * std::sqrt(k);
        const double partial = damping * damping - 4.0 * k;
        const double real = partial < 0 ? 0.0 : std::sqrt(partial), imag = partial < 0 ? std::sqrt(std::abs(partial)) : 0.0;
        const double r1 = (-damping + real) * 0.5, i1 = imag * 0.5, r2 = (-damping - real) * 0.5;
        const double p = initialDisplacement, v = initialVelocity;
        double seconds;
        if (p == 0.0 && v == 0.0) seconds = 0.0;
        else {
            const double v0 = p < 0 ? -v : v, p0 = std::abs(p);
            if (dr > 1.0) seconds = OverDamped(r1, r2, p0, v0, delta);
            else if (dr < 1.0) seconds = UnderDamped(r1, i1, p0, v0, delta);
            else seconds = CriticallyDamped(r1, p0, v0, delta);
        }
        return std::int64_t(seconds * 1e9);
    }

    namespace {

        class SpringSpec final : public AnimationSpec {
        public:
            SpringSpec(float d, float k, float t) : m_D(d), m_K(k), m_T(t) {}
            SpecPtr WithThreshold(float t) const { return std::make_shared<SpringSpec>(m_D, m_K, t); }
            float Threshold() const { return m_T; }
            static double Seconds(std::int64_t n) { return double(n) / 1e9; }
            Vec ValueAt(std::int64_t n, const Vec& f, const Vec& to, const Vec& v0, int dims) const override {
                Vec out{};
                for (int i = 0; i < dims; ++i) out[i] = SpringStep(m_D, m_K, f[i], v0[i], to[i], Seconds(n)).value;
                return out;
            }
            Vec VelocityAt(std::int64_t n, const Vec& f, const Vec& to, const Vec& v0, int dims) const override {
                Vec out{};
                for (int i = 0; i < dims; ++i) out[i] = SpringStep(m_D, m_K, f[i], v0[i], to[i], Seconds(n)).velocity;
                return out;
            }
            std::int64_t DurationNanos(const Vec& f, const Vec& to, const Vec& v0, int dims) const override {
                std::int64_t longest = 0;
                for (int i = 0; i < dims; ++i)
                    longest = std::max(longest, EstimateSpringDurationNanos(m_K, m_D, v0[i] / m_T, (f[i] - to[i]) / m_T, 1.0f));
                return longest;
            }
            Vec EndVelocity(const Vec&, const Vec&, const Vec&, int) const override { return {}; }
        private:
            float m_D, m_K, m_T;
        };

        class TweenSpec final : public AnimationSpec {
        public:
            TweenSpec(int d, int delay, Easing e) : m_Dur(std::int64_t(d) * 1000000), m_Delay(std::int64_t(delay) * 1000000), m_E(std::move(e)) {}
            Vec ValueAt(std::int64_t n, const Vec& f, const Vec& to, const Vec&, int dims) const override {
                const std::int64_t c = std::clamp<std::int64_t>(n - m_Delay, 0, m_Dur);
                const float raw = m_Dur == 0 ? 1.0f : float(c) / float(m_Dur);
                const float frac = m_E.Transform(raw);
                Vec out{};
                for (int i = 0; i < dims; ++i) out[i] = f[i] + (to[i] - f[i]) * frac;
                return out;
            }
            Vec VelocityAt(std::int64_t n, const Vec& f, const Vec& to, const Vec& v0, int dims) const override {
                const std::int64_t c = std::clamp<std::int64_t>(n - m_Delay, 0, m_Dur);
                if (c == 0) return v0;
                const Vec a = ValueAt(c - 1000000 + m_Delay, f, to, v0, dims), b = ValueAt(c + m_Delay, f, to, v0, dims);
                Vec out{};
                for (int i = 0; i < dims; ++i) out[i] = (b[i] - a[i]) * 1000.0f;
                return out;
            }
            std::int64_t DurationNanos(const Vec&, const Vec&, const Vec&, int) const override { return m_Delay + m_Dur; }
            const Easing& GetEasing() const { return m_E; }
        private:
            std::int64_t m_Dur, m_Delay;
            Easing m_E;
        };

        class SnapSpec final : public AnimationSpec {
        public:
            explicit SnapSpec(int delay) : m_Delay(std::int64_t(delay) * 1000000) {}
            Vec ValueAt(std::int64_t n, const Vec& f, const Vec& to, const Vec&, int) const override { return n < m_Delay ? f : to; }
            Vec VelocityAt(std::int64_t, const Vec&, const Vec&, const Vec& v0, int) const override { return v0; }
            std::int64_t DurationNanos(const Vec&, const Vec&, const Vec&, int) const override { return m_Delay; }
        private:
            std::int64_t m_Delay;
        };

        class InfiniteSpec final : public AnimationSpec {
        public:
            InfiniteSpec(SpecPtr s, RepeatMode m, std::int64_t off) : m_S(std::move(s)), m_M(m), m_Off(off) {}
            bool Infinite() const override { return true; }
            // VectorizedInfiniteRepeatableSpec: play time (plus the start offset, <= 0 clamps to 0)
            // folds into one iteration; Reverse runs odd iterations backwards in time.
            std::int64_t Fold(std::int64_t n, const Vec& f, const Vec& to, const Vec& v0, int dims) const {
                const std::int64_t d = std::max<std::int64_t>(1, m_S->DurationNanos(f, to, v0, dims));
                const std::int64_t t = n + m_Off;
                if (t <= 0) return 0;
                const std::int64_t repeats = t / d;
                if (m_M == RepeatMode::Restart || repeats % 2 == 0) return t - repeats * d;
                return (repeats + 1) * d - t;
            }
            // repetitionStartVelocity: iterations after the first start with the first one's end
            // velocity instead of the initial one.
            Vec StartVelocity(std::int64_t n, const Vec& f, const Vec& to, const Vec& v0, int dims) const {
                const std::int64_t d = m_S->DurationNanos(f, to, v0, dims);
                return n + m_Off > d ? m_S->VelocityAt(d - m_Off, f, to, v0, dims) : v0;
            }
            Vec ValueAt(std::int64_t n, const Vec& f, const Vec& to, const Vec& v0, int dims) const override {
                return m_S->ValueAt(Fold(n, f, to, v0, dims), f, to, StartVelocity(n, f, to, v0, dims), dims);
            }
            Vec VelocityAt(std::int64_t n, const Vec& f, const Vec& to, const Vec& v0, int dims) const override {
                return m_S->VelocityAt(Fold(n, f, to, v0, dims), f, to, StartVelocity(n, f, to, v0, dims), dims);
            }
            std::int64_t DurationNanos(const Vec&, const Vec&, const Vec&, int) const override { return std::numeric_limits<std::int64_t>::max(); }
        private:
            SpecPtr m_S;
            RepeatMode m_M;
            std::int64_t m_Off;
        };
    }

    SpecPtr Spring(float d, float k, float t) { return std::make_shared<SpringSpec>(d, k, t); }
    namespace {
        class Scaled final : public AnimationSpec {
        public:
            Scaled(SpecPtr inner, std::shared_ptr<const float> scale) : m_Inner(std::move(inner)), m_Scale(std::move(scale)) {}
            Vec ValueAt(std::int64_t t, const Vec& f, const Vec& to, const Vec& v0, int d) const override {
                const float s = S();
                return Div(m_Inner->ValueAt(t, Mul(f, s), Mul(to, s), Mul(v0, s), d), s);
            }
            Vec VelocityAt(std::int64_t t, const Vec& f, const Vec& to, const Vec& v0, int d) const override {
                const float s = S();
                return Div(m_Inner->VelocityAt(t, Mul(f, s), Mul(to, s), Mul(v0, s), d), s);
            }
            std::int64_t DurationNanos(const Vec& f, const Vec& to, const Vec& v0, int d) const override {
                const float s = S();
                return m_Inner->DurationNanos(Mul(f, s), Mul(to, s), Mul(v0, s), d);
            }
            bool Infinite() const override { return m_Inner->Infinite(); }
        private:
            float S() const { const float s = m_Scale ? *m_Scale : 1.0f; return s > 0 ? s : 1.0f; }
            static Vec Mul(Vec v, float s) { for (float& x : v) x *= s; return v; }
            static Vec Div(Vec v, float s) { for (float& x : v) x /= s; return v; }
            SpecPtr m_Inner;
            std::shared_ptr<const float> m_Scale;
        };
    }

    SpecPtr ScaledSpec(SpecPtr spec, std::shared_ptr<const float> scale) {
        if (!spec) return spec;
        // Keep the wrapper visible to TransitionCore: it selects the interruption
        // spec before evaluating the distance-scaled animation.
        if (const auto* aware = dynamic_cast<const InterruptionAwareSpec*>(spec.get()))
            return InterruptionAware(ScaledSpec(aware->animationSpec, scale), ScaledSpec(aware->interruptionSpec, scale));
        return std::make_shared<Scaled>(std::move(spec), std::move(scale));
    }

    bool detail::IsSpringSpec(const SpecPtr& spec) { return dynamic_cast<const SpringSpec*>(spec.get()) != nullptr; }

    std::optional<float> SpringVisibilityThreshold(const SpecPtr& spec) {
        if (const auto* spring = dynamic_cast<const SpringSpec*>(spec.get())) return spring->Threshold();
        return std::nullopt;
    }
    SpecPtr WithSpringVisibilityThreshold(SpecPtr spec, float threshold) {
        if (const auto* spring = dynamic_cast<const SpringSpec*>(spec.get())) return spring->WithThreshold(threshold);
        return spec;
    }
    namespace {
        // Keyframe timestamps are still in milliseconds. Clamp before subtracting the
        // delay so even a play time near the integer limits is safe.
        std::int64_t KeyframePlayTime(std::int64_t n, int delayMs, int durationMs) {
            const auto start = std::int64_t(delayMs) * 1000000;
            const auto end = start + std::int64_t(durationMs) * 1000000;
            return std::clamp(n, start, end) - start;
        }
        struct Timeline {
            std::vector<int> times;
            std::vector<const Keyframe*> frames;   // null at an added 0 / duration
            // Keyed by time as KeyframesSpecConfig's map: a later keyframe at the same time wins.
            Timeline(const std::vector<Keyframe>& k, int duration) {
                std::map<int, const Keyframe*> all;
                for (const Keyframe& f : k) all[f.timeMillis] = &f;
                all.try_emplace(0, nullptr);
                all.try_emplace(duration, nullptr);
                for (auto& [t, f] : all) { times.push_back(t); frames.push_back(f); }
            }
            const Keyframe* At(int ms) const {
                auto it = std::lower_bound(times.begin(), times.end(), ms);
                return it != times.end() && *it == ms ? frames[std::size_t(it - times.begin())] : nullptr;
            }
            // findEntryForTimeMillis: the segment holding `ms`.
            std::size_t Entry(int ms) const {
                auto it = std::upper_bound(times.begin(), times.end(), ms);
                const std::size_t i = std::size_t(it - times.begin());
                return i == 0 ? 0 : i - 1;
            }
            // getEasedTimeFromIndexNanos: in seconds, or as the segment's eased fraction.
            float EasedSeconds(std::size_t index, std::int64_t nanos, const Easing& fallback, bool asFraction = false) const {
                if (index + 1 >= times.size()) return float(double(nanos) / 1e9);
                const int t0 = times[index], t1 = times[index + 1];
                const std::int64_t t0n = std::int64_t(t0) * 1000000;
                if (nanos == t0n) return asFraction ? 0.0f : float(t0) / 1000.0f;
                const Easing& easing = frames[index] ? frames[index]->easing : fallback;
                const float raw = float(double(nanos - t0n) / (double(t1 - t0) * 1e6));
                const float eased = easing.Transform(raw);
                if (asFraction) return eased;
                return (float(t1 - t0) * eased + float(t0)) / 1000.0f;
            }
            // `width` columns (an arc spline's even count); those past the value's `dims` are 0, as
            // an AnimationVector reads past its size.
            std::vector<std::vector<float>> Rows(const Vec& from, const Vec& to, int dims, int width) const {
                std::vector<std::vector<float>> rows;
                for (std::size_t i = 0; i < times.size(); ++i) {
                    const Vec& v = frames[i] ? frames[i]->value : (times[i] == 0 ? from : to);
                    std::vector<float> row(std::size_t(width), 0.0f);
                    for (int c = 0; c < dims && c < width; ++c) row[std::size_t(c)] = v[std::size_t(c)];
                    rows.push_back(std::move(row));
                }
                return rows;
            }
        };

        // VectorizedKeyframesSpec: straight segments, or ArcSpline once any segment arcs.
        class KeyframesSpec final : public AnimationSpec {
        public:
            KeyframesSpec(int d, std::vector<Keyframe> k, int delay, Easing defaultEasing = Linear(), ArcMode initial = ArcMode::Linear)
                : m_DurMs(d), m_DelayMs(delay), m_Frames(std::move(k)), m_Default(std::move(defaultEasing)), m_Initial(initial),
                  m_Timeline(m_Frames, m_DurMs) {
                for (std::size_t i = 0; i < m_Timeline.times.size(); ++i)
                    if (Mode(i) != ArcMode::Linear) m_Arcs = true;
            }
            bool HasStraightPath() const { return !m_Arcs && m_Frames.empty(); }
            Vec ValueAt(std::int64_t n, const Vec& from, const Vec& to, const Vec&, int dims) const override {
                const auto play = KeyframePlayTime(n, m_DelayMs, m_DurMs);
                const auto ms = int(play / 1000000);
                if (play % 1000000 == 0) {
                    if (const Keyframe* k = m_Timeline.At(ms)) return k->value;
                }
                if (ms >= m_DurMs) return to;
                if (play <= 0) return from;
                const std::size_t index = m_Timeline.Entry(ms);
                if (m_Arcs) {
                    const float eased = m_Timeline.EasedSeconds(index, play, m_Default);
                    std::vector<float> out(static_cast<std::size_t>(Even(dims)));
                    Spline(from, to, dims).Position(eased, out);
                    Vec v{};
                    for (int i = 0; i < dims; ++i) v[std::size_t(i)] = out[std::size_t(i)];
                    return v;
                }
                const float f = m_Timeline.EasedSeconds(index, play, m_Default, true);
                const Keyframe* a = m_Timeline.frames[index];
                const Keyframe* b = m_Timeline.frames[index + 1];
                const Vec& v0 = a ? a->value : from;
                const Vec& v1 = b ? b->value : to;
                Vec out{};
                for (int i = 0; i < dims; ++i) out[i] = v0[i] + (v1[i] - v0[i]) * f;
                return out;
            }
            // Arcs: the spline's slope. Straight segments: the change over the last millisecond.
            // (Upstream subtracts the later value from the earlier one and applies the delay twice,
            // which reverses the sign; kiln reports the slope.)
            Vec VelocityAt(std::int64_t n, const Vec& from, const Vec& to, const Vec& v0, int dims) const override {
                const auto play = KeyframePlayTime(n, m_DelayMs, m_DurMs);
                if (m_Arcs) {
                    const float eased = m_Timeline.EasedSeconds(m_Timeline.Entry(int(play / 1000000)), play, m_Default);
                    std::vector<float> out(static_cast<std::size_t>(Even(dims)));
                    Spline(from, to, dims).Slope(eased, out);
                    Vec v{};
                    for (int i = 0; i < dims; ++i) v[std::size_t(i)] = out[std::size_t(i)];
                    return v;
                }
                const std::int64_t delay = std::int64_t(m_DelayMs) * 1000000;
                const Vec a = ValueAt(play - 1000000 + delay, from, to, v0, dims), b = ValueAt(play + delay, from, to, v0, dims);
                Vec out{};
                for (int i = 0; i < dims; ++i) out[i] = (b[i] - a[i]) * 1000.0f;
                return out;
            }
            std::int64_t DurationNanos(const Vec&, const Vec&, const Vec&, int) const override {
                return (std::int64_t(m_DelayMs) + m_DurMs) * 1000000;
            }
        private:
            static int Even(int dims) { return dims + dims % 2; }
            ArcMode Mode(std::size_t i) const { return m_Timeline.frames[i] ? m_Timeline.frames[i]->arcMode : m_Initial; }
            // Built for the current start and target, kept until they change.
            const detail::ArcSpline& Spline(const Vec& from, const Vec& to, int dims) const {
                if (!m_Spline || from != m_From || to != m_To || dims != m_Dims) {
                    std::vector<int> modes;
                    std::vector<float> secs;
                    for (std::size_t i = 0; i < m_Timeline.times.size(); ++i) {
                        modes.push_back(int(Mode(i)));
                        secs.push_back(float(m_Timeline.times[i]) / 1000.0f);
                    }
                    auto rows = m_Timeline.Rows(from, to, dims, Even(dims));
                    m_Spline = std::make_shared<detail::ArcSpline>(modes, secs, rows);
                    m_From = from; m_To = to; m_Dims = dims;
                }
                return *m_Spline;
            }
            int m_DurMs, m_DelayMs;
            std::vector<Keyframe> m_Frames;
            Easing m_Default;
            ArcMode m_Initial;
            Timeline m_Timeline;
            bool m_Arcs = false;
            mutable std::shared_ptr<detail::ArcSpline> m_Spline;
            mutable Vec m_From{}, m_To{};
            mutable int m_Dims = 0;
        };

        // VectorizedMonoSplineKeyframesSpec.
        class MonoSplineSpec final : public AnimationSpec {
        public:
            MonoSplineSpec(int d, std::vector<Keyframe> k, int delay, float bias)
                : m_DurMs(d), m_DelayMs(delay), m_Frames(std::move(k)), m_Bias(bias), m_Timeline(m_Frames, m_DurMs) {}
            Vec ValueAt(std::int64_t n, const Vec& from, const Vec& to, const Vec&, int dims) const override {
                const auto play = KeyframePlayTime(n, m_DelayMs, m_DurMs);
                if (play % 1000000 == 0) {
                    if (const Keyframe* k = m_Timeline.At(int(play / 1000000))) return k->value;
                }
                if (play >= std::int64_t(m_DurMs) * 1000000) return to;
                if (play <= 0) return from;
                const std::size_t index = m_Timeline.Entry(int(play / 1000000));
                std::vector<float> out(static_cast<std::size_t>(dims));
                Spline(from, to, dims).Position(m_Timeline.EasedSeconds(index, play, s_Linear), out, index);
                Vec v{};
                for (int i = 0; i < dims; ++i) v[std::size_t(i)] = out[std::size_t(i)];
                return v;
            }
            Vec VelocityAt(std::int64_t n, const Vec& from, const Vec& to, const Vec&, int dims) const override {
                const auto play = KeyframePlayTime(n, m_DelayMs, m_DurMs);
                const std::size_t index = m_Timeline.Entry(int(play / 1000000));
                std::vector<float> out(static_cast<std::size_t>(dims));
                Spline(from, to, dims).Slope(m_Timeline.EasedSeconds(index, play, s_Linear), out, index);
                Vec v{};
                for (int i = 0; i < dims; ++i) v[std::size_t(i)] = out[std::size_t(i)];
                return v;
            }
            std::int64_t DurationNanos(const Vec&, const Vec&, const Vec&, int) const override {
                return (std::int64_t(m_DelayMs) + m_DurMs) * 1000000;
            }
        private:
            const detail::MonoSpline& Spline(const Vec& from, const Vec& to, int dims) const {
                if (!m_Spline || from != m_From || to != m_To || dims != m_Dims) {
                    std::vector<float> secs;
                    for (int t : m_Timeline.times) secs.push_back(float(t) / 1000.0f);
                    m_Spline = std::make_shared<detail::MonoSpline>(secs, m_Timeline.Rows(from, to, dims, dims), m_Bias);
                    m_From = from; m_To = to; m_Dims = dims;
                }
                return *m_Spline;
            }
            static inline const Easing s_Linear = Linear();
            int m_DurMs, m_DelayMs;
            std::vector<Keyframe> m_Frames;
            float m_Bias;
            Timeline m_Timeline;
            mutable std::shared_ptr<detail::MonoSpline> m_Spline;
            mutable Vec m_From{}, m_To{};
            mutable int m_Dims = 0;
        };

        // VectorizedRepeatableSpec.
        class RepeatableSpec final : public AnimationSpec {
        public:
            RepeatableSpec(int iterations, SpecPtr s, RepeatMode m, std::int64_t off)
                : m_Iterations(iterations), m_Spec(std::move(s)), m_Mode(m), m_Offset(off) {
                if (iterations < 1) throw std::invalid_argument("Iterations count can't be less than 1");
            }
            std::int64_t Iteration(const Vec& f, const Vec& t, const Vec& v, int d) const { return m_Spec->DurationNanos(f, t, v, d); }
            std::int64_t RepetitionPlay(std::int64_t n, std::int64_t dur) const {
                const std::int64_t played = n + m_Offset;
                if (dur <= 0 || played <= 0) return 0;
                const std::int64_t repeats = std::min<std::int64_t>(played / dur, m_Iterations - 1);
                if (m_Mode == RepeatMode::Restart || repeats % 2 == 0) return played - repeats * dur;
                return (repeats + 1) * dur - played;
            }
            // As the infinite spec's (upstream's finite variant passes its arguments in the wrong
            // order; kiln uses the first iteration's end velocity for both).
            Vec StartVelocity(std::int64_t n, const Vec& f, const Vec& t, const Vec& v0, int d) const {
                const std::int64_t dur = Iteration(f, t, v0, d);
                return n + m_Offset > dur ? m_Spec->VelocityAt(dur - m_Offset, f, t, v0, d) : v0;
            }
            Vec ValueAt(std::int64_t n, const Vec& f, const Vec& t, const Vec& v0, int d) const override {
                return m_Spec->ValueAt(RepetitionPlay(n, Iteration(f, t, v0, d)), f, t, StartVelocity(n, f, t, v0, d), d);
            }
            Vec VelocityAt(std::int64_t n, const Vec& f, const Vec& t, const Vec& v0, int d) const override {
                return m_Spec->VelocityAt(RepetitionPlay(n, Iteration(f, t, v0, d)), f, t, StartVelocity(n, f, t, v0, d), d);
            }
            std::int64_t DurationNanos(const Vec& f, const Vec& t, const Vec& v0, int d) const override {
                return m_Iterations * Iteration(f, t, v0, d) - m_Offset;
            }
        private:
            int m_Iterations;
            SpecPtr m_Spec;
            RepeatMode m_Mode;
            std::int64_t m_Offset;
        };
    }

    SpecPtr Keyframes(int d, std::vector<Keyframe> k, int delay) { return std::make_shared<KeyframesSpec>(d, std::move(k), delay); }
    SpecPtr ArcAnimation(ArcMode mode, int d, int delay, Easing e) { return std::make_shared<KeyframesSpec>(d, std::vector<Keyframe>{}, delay, std::move(e), mode); }
    SpecPtr KeyframesWithSpline(int d, std::vector<Keyframe> k, int delay, float bias) {
        return std::make_shared<MonoSplineSpec>(d, std::move(k), delay, bias);
    }
    SpecPtr Repeatable(int it, SpecPtr s, RepeatMode m, std::int64_t off) { return std::make_shared<RepeatableSpec>(it, s ? std::move(s) : Tween(), m, off); }

    SpecPtr Tween(int d, int delay, Easing e) { return std::make_shared<TweenSpec>(d, delay, std::move(e)); }
    bool detail::HasStraightPath(const SpecPtr& spec) {
        if (const auto* k = dynamic_cast<const KeyframesSpec*>(spec.get())) return k->HasStraightPath();
        return dynamic_cast<const TweenSpec*>(spec.get()) || dynamic_cast<const SnapSpec*>(spec.get());
    }
    std::optional<Easing> TweenEasing(const SpecPtr& spec) {
        if (const auto* t = dynamic_cast<const TweenSpec*>(spec.get())) return t->GetEasing();
        return std::nullopt;
    }
    SpecPtr Snap(int delay) { return std::make_shared<SnapSpec>(delay); }
    namespace detail {
        namespace {
            class StartDelaySpec final : public AnimationSpec {
            public:
                StartDelaySpec(SpecPtr s, std::int64_t d) : m_S(std::move(s)), m_D(d) {}
                bool Infinite() const override { return m_S->Infinite(); }
                std::int64_t DurationNanos(const Vec& f, const Vec& t, const Vec& v0, int d) const override { return m_S->DurationNanos(f, t, v0, d) + m_D; }
                Vec ValueAt(std::int64_t n, const Vec& f, const Vec& t, const Vec& v0, int d) const override { return n < m_D ? f : m_S->ValueAt(n - m_D, f, t, v0, d); }
                Vec VelocityAt(std::int64_t n, const Vec& f, const Vec& t, const Vec& v0, int d) const override { return n < m_D ? v0 : m_S->VelocityAt(n - m_D, f, t, v0, d); }
            private:
                SpecPtr m_S;
                std::int64_t m_D;
            };
        }
        SpecPtr Delayed(SpecPtr spec, std::int64_t startDelayNanos) { return std::make_shared<StartDelaySpec>(spec ? std::move(spec) : Spring(), startDelayNanos); }
    }

    SpecPtr InfiniteRepeatable(SpecPtr s, RepeatMode m, std::int64_t off) {
        if (!s) s = Tween();
        // InfiniteRepeatableSpec's init: a duration-based spec with no time at all would never
        // advance (springs and other specs are not checked, as upstream).
        const bool durationBased = dynamic_cast<const TweenSpec*>(s.get()) || dynamic_cast<const SnapSpec*>(s.get()) ||
                                   dynamic_cast<const KeyframesSpec*>(s.get()) || dynamic_cast<const MonoSplineSpec*>(s.get());
        if (durationBased && s->DurationNanos({}, {}, {}, 1) == 0)
            throw std::invalid_argument("Animation to be infinitely repeated cannot have a 0-duration");
        return std::make_shared<InfiniteSpec>(std::move(s), m, off);
    }

}
