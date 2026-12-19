#include "kiln/foundation/Particles.h"

#include "kiln/animation/Animation.h"
#include "kiln/runtime/Channel.h"
#include "kiln/runtime/Task.h"
#include "kiln/ui/LayoutNode.h"

#include <climits>
#include <cmath>
#include <format>
#include <numbers>
#include <stdexcept>

namespace kiln::foundation {

    namespace detail {
        using ui::Offset;
        using ui::Size;

        int ParticleBufferCapacity(int required, int maxParticles) {
            if (required > 1 << 30) return maxParticles;
            int capacity = required <= 64 ? 64 : required <= 128 ? 128 : 1024;
            while (capacity < required) capacity *= 2;
            return std::min(capacity, maxParticles);
        }

        void CheckParticlesPerSecond(float value) {
            if (!(value >= 0) || !std::isfinite(value)) throw std::invalid_argument(std::format("particlesPerSecond must be a finite value >= 0, but was {}", value));
        }

        // The quads of one draw, in runs of what 16-bit indices reach. A recording keeps the one it
        // drew, so the next frame's goes into a buffer nothing holds.
        struct ParticleMesh {
            static constexpr std::size_t kMaxQuads = 8192;
            using Batches = std::vector<gfx::Vertices>;
            bool dirty = true;
            std::optional<TextureAtlas> atlas;
            gfx::Brush brush;
            std::shared_ptr<Batches> current, spare;

            void Build(const ParticlesCore& state, const TextureAtlas& a) {
                if (!atlas || !(*atlas == a)) {
                    atlas = a;
                    brush = gfx::Brush::ImageShader(a.Image());
                    dirty = true;
                }
                if (!dirty) return;
                dirty = false;
                if (current.use_count() > 1) std::swap(current, spare);
                if (!current || current.use_count() > 1) current = std::make_shared<Batches>();
                Batches& batches = *current;
                std::size_t quads = 0;
                const int sprites = a.SpriteCount();
                for (int i = 0, n = state.PeekActiveCount(); i < n; ++i) {
                    const Particle& p = state.Buffer()[std::size_t(i)];
                    if (p.spriteIndex < 0 || p.spriteIndex >= sprites || p.width == 0 || p.height == 0) continue;
                    const std::size_t batch = quads / kMaxQuads;
                    if (quads % kMaxQuads == 0) {
                        if (batches.size() <= batch) batches.emplace_back();
                        gfx::Vertices& v = batches[batch];
                        v.positions.clear();
                        v.textureCoordinates.clear();
                        v.colors.clear();
                    }
                    Append(batches[batch], p, a.GetSpriteBounds(p.spriteIndex));
                    ++quads;
                }
                batches.resize((quads + kMaxQuads - 1) / kMaxQuads);
                for (gfx::Vertices& v : batches) {
                    const std::size_t want = v.positions.size() / 4 * 6;
                    if (v.indices.size() > want) v.indices.resize(want);
                    for (std::size_t q = v.indices.size() / 6; q < want / 6; ++q)
                        for (int corner : { 0, 1, 2, 0, 2, 3 }) v.indices.push_back(std::uint16_t(q * 4 + std::size_t(corner)));
                }
            }

            static void Append(gfx::Vertices& v, const Particle& p, const ui::IntRect& sprite) {
                ui::Color color = p.color;
                if (p.alpha < 1) {
                    const auto a = std::uint32_t(float(color.argb >> 24) * std::max(p.alpha, 0.0f) + 0.5f);
                    color = ui::Color((a << 24) | (color.argb & 0xFFFFFFu));
                }
                v.colors.insert(v.colors.end(), 4, color);
                float left = float(sprite.left), top = float(sprite.top), right = float(sprite.right), bottom = float(sprite.bottom);
                if (p.width < 0) std::swap(left, right);
                if (p.height < 0) std::swap(top, bottom);
                v.textureCoordinates.insert(v.textureCoordinates.end(), { { left, top }, { right, top }, { right, bottom }, { left, bottom } });
                const float hw = std::abs(p.width) * 0.5f, hh = std::abs(p.height) * 0.5f, x = p.centerX, y = p.centerY;
                if (p.rotationDegrees == 0) {
                    v.positions.insert(v.positions.end(), { { x - hw, y - hh }, { x + hw, y - hh }, { x + hw, y + hh }, { x - hw, y + hh } });
                    return;
                }
                const float angle = p.rotationDegrees * (std::numbers::pi_v<float> / 180), c = std::cos(angle), s = std::sin(angle);
                const float wc = hw * c, ws = hw * s, hc = hh * c, hs = hh * s;
                v.positions.insert(v.positions.end(), { { x - wc + hs, y - ws - hc }, { x + wc + hs, y + ws - hc }, { x + wc - hs, y + ws + hc },
                                                        { x - wc - hs, y - ws + hc } });
            }
        };

        namespace { constexpr std::int64_t kNoTime = INT64_MIN, kMaxDelta = 100'000'000; }

        class SimulateParticlesNode : public ui::ModifierNode, public ui::LayoutAwareModifier {
        public:
            ParticlesParams params;
            explicit SimulateParticlesNode(ParticlesParams p) : params(std::move(p)), m_State(params.state), m_WasEmitting(IsEmitting()) {}
            ~SimulateParticlesNode() override { Leave(); }
            ui::LayoutAwareModifier* AsLayoutAware() override { return this; }

            void OnAttach() override {
                m_Attached = true;
                m_State = params.state;
                m_State->AttachNode(this);
            }
            void OnDetach() override {
                m_Attached = false;
                Leave();
            }
            void OnRemeasured(ui::IntSize size) override {
                m_Size = size;
                if (IsActive()) m_State->SetContainerSize({ float(size.width), float(size.height) });
            }
            void OnDensityChange() override { if (IsActive()) m_State->SetDensity(ui::RequireDensity(*this)); }

            virtual void OnParamsChanged() {
                const bool sameState = m_State == params.state, wasEmitting = std::exchange(m_WasEmitting, IsEmitting());
                if (!sameState) {
                    Leave();
                    m_State = params.state;
                    if (m_Attached) m_State->AttachNode(this);
                }
                if (!IsEmitting()) m_Pending = 0;
                // Frames already running pick the new emitter up without starting their timing over.
                else if (sameState && !wasEmitting && m_State->PeekActiveCount() == 0) Start();
            }

            virtual void OnActiveNodeChanged() {
                if (!IsActive()) { Stop(); return; }
                m_State->SetDensity(ui::RequireDensity(*this));
                m_State->SetContainerSize({ float(m_Size.width), float(m_Size.height) });
                Start();
            }
            virtual void OnParticlesChanged() {}
            void OnStateDestroyed() { Stop(); m_State = nullptr; }

        protected:
            bool IsActive() const { return m_State && m_State->IsActiveNode(this); }
            ParticlesCore* m_State;

        private:
            struct Wake final : rt::Subscriber, std::enable_shared_from_this<Wake> {
                rt::Channel<bool> changed{ 1 };
                // From the dispatcher, not from inside the apply (as SnapshotFlow does).
                void OnStateChanged() override {
                    rt::Dispatcher::Main().Post([weak = weak_from_this()] { if (auto w = weak.lock()) w->changed.TrySend(true); });
                }
            };

            bool IsEmitting() const { return params.emit && params.particlesPerSecond > 0; }
            void Leave() {
                Stop();
                if (ParticlesCore* state = std::exchange(m_State, nullptr)) state->DetachNode(this);
            }
            void Start() {
                Stop();
                if (m_Attached && IsActive()) m_Job = rt::Launch(rt::Dispatcher::Main(), Run());
            }
            void Stop() {
                m_Job = {};
                m_Pending = 0;
                m_LastFrame = kNoTime;
            }
            rt::Task<> Run() {
                const auto hasWork = [this] { return m_State->ActiveCount() > 0 || (IsEmitting() && anim::DurationScaleState().Get() > 0); };
                for (;;) {
                    // Nothing to move: no frames until a spawn, or animations coming back on for the
                    // emitter. A new emitter starts this over.
                    if (auto wake = std::make_shared<Wake>(); true) {
                        for (bool first = true;; first = false) {
                            bool work = false;
                            rt::Observation::Track(*wake, [&] { work = hasWork(); });
                            if (work) break;
                            if (first) m_LastFrame = kNoTime;
                            co_await wake->changed.Next();
                        }
                    }
                    Step(co_await anim::WithInfiniteAnimationFrameNanos());
                }
            }
            void Step(std::int64_t frame) {
                const float scale = anim::DurationScale();
                if (scale <= 0) {
                    m_Pending = 0;
                    m_LastFrame = kNoTime;
                    m_State->Clear();
                    return;
                }
                const std::int64_t last = std::exchange(m_LastFrame, frame);
                if (last == kNoTime) return;   // the first frame only sets the clock
                const auto delta = std::int64_t(std::clamp(double(frame - last) / double(scale), 0.0, double(kMaxDelta)));
                const auto update = params.update;
                (*update)(delta);
                if (!IsEmitting()) return;
                m_Pending = std::min(m_Pending + params.particlesPerSecond * (float(delta) / 1e9f), float(m_State->MaxParticles()));
                if (const int count = int(m_Pending); count > 0) {
                    m_Pending -= float(count);
                    const auto emit = params.emit;
                    (*emit)(count);
                }
            }

            rt::Job m_Job;
            ui::IntSize m_Size;
            float m_Pending = 0;
            std::int64_t m_LastFrame = kNoTime;
            bool m_Attached = false, m_WasEmitting;
        };

        namespace {
            class ParticlesNode final : public SimulateParticlesNode, public ui::DrawModifier {
            public:
                using SimulateParticlesNode::SimulateParticlesNode;
                ui::DrawModifier* AsDraw() override { return this; }
                void Draw(ui::ContentDrawScope& s) override {
                    s.DrawContent();
                    // Every change of the particles invalidates this node, so no reads are observed.
                    if (IsActive() && m_State->IsMotionEnabled()) rt::Observation::Untracked([&] { m_State->Draw(s, *params.atlas, params.blend); });
                }
                // The node that loses the particles must drop them, the one that gets them draw them.
                void OnActiveNodeChanged() override { SimulateParticlesNode::OnActiveNodeChanged(); InvalidateDraw(); }
                void OnParticlesChanged() override { InvalidateDraw(); }
                void OnParamsChanged() override {
                    SimulateParticlesNode::OnParamsChanged();
                    const bool same = m_Atlas == params.atlas && m_Blend == params.blend;
                    m_Atlas = params.atlas;
                    m_Blend = params.blend;
                    if (!same && m_State && m_State->PeekActiveCount() > 0) InvalidateDraw();
                }

            private:
                std::optional<TextureAtlas> m_Atlas = params.atlas;
                gfx::BlendMode m_Blend = params.blend;
            };
        }

        ui::Modifier ParticlesModifier(ui::Modifier m, ParticlesParams params) {
            return params.atlas ? m.With<ParticlesNode>(std::move(params)) : m.With<SimulateParticlesNode>(std::move(params));
        }

        ParticlesCore::ParticlesCore(int maxParticles) : m_Max(maxParticles) {
            if (maxParticles < 1) throw std::invalid_argument(std::format("maxParticles ({}) must be >= 1", maxParticles));
        }
        ParticlesCore::~ParticlesCore() {
            for (SimulateParticlesNode* node : m_Nodes) node->OnStateDestroyed();
        }

        void ParticlesCore::CheckIdle(const char* action) const {
            if (m_Spawning) throw std::logic_error(std::format("Cannot call {}() inside a spawn callback.", action));
            if (m_Updating) throw std::logic_error(std::format("Cannot call {}() inside an update callback.", action));
        }

        void ParticlesCore::Clear() {
            CheckIdle("Clear");
            if (PeekActiveCount() == 0) return;
            SetActiveCount(0);
            InvalidateDraw();
        }

        bool ParticlesCore::IsMotionEnabled() const { return m_Nodes.empty() || anim::DurationScale() > 0; }

        void ParticlesCore::AttachNode(SimulateParticlesNode* node) {
            SimulateParticlesNode* previous = m_Nodes.empty() ? nullptr : m_Nodes.back();
            if (previous == node) return;
            std::erase(m_Nodes, node);
            m_Nodes.push_back(node);
            if (previous) previous->OnActiveNodeChanged();
            node->OnActiveNodeChanged();
        }

        void ParticlesCore::DetachNode(SimulateParticlesNode* node) {
            const bool wasActive = IsActiveNode(node);
            std::erase(m_Nodes, node);
            if (!wasActive) return;
            if (!m_Nodes.empty()) { m_Nodes.back()->OnActiveNodeChanged(); return; }
            m_Mesh.reset();
            SetContainerSize({});
            SetDensity({});
        }

        void ParticlesCore::SetContainerSize(Size size) {
            if (m_SpawnScope.containerSize == size) return;
            m_SpawnScope.containerSize = m_UpdateScope.containerSize = size;
            m_ContainerSize.Set(size);
        }
        void ParticlesCore::SetDensity(const ui::Density& density) {
            static_cast<ui::Density&>(m_SpawnScope) = density;
            static_cast<ui::Density&>(m_UpdateScope) = density;
        }

        void ParticlesCore::ObserveDraw() const {
            m_DrawObserved = true;
            (void)m_DrawVersion.Get();
        }
        void ParticlesCore::InvalidateDraw() {
            if (m_Mesh) m_Mesh->dirty = true;
            if (!m_Nodes.empty()) m_Nodes.back()->OnParticlesChanged();
            if (std::exchange(m_DrawObserved, false)) m_DrawVersion.Set(m_DrawVersion.Peek() + 1);
        }

        void ParticlesCore::Draw(ui::DrawScope& scope, const TextureAtlas& atlas, gfx::BlendMode blendMode) {
            if (PeekActiveCount() == 0) return;
            if (!m_Mesh) m_Mesh = std::make_unique<ParticleMesh>();
            m_Mesh->Build(*this, atlas);
            if (m_Mesh->current->empty()) return;
            scope.Record([batches = std::shared_ptr<const ParticleMesh::Batches>(m_Mesh->current), brush = m_Mesh->brush, blendMode](ui::DrawScope& d) {
                for (const gfx::Vertices& v : *batches) d.DrawVertices(v, brush, 1, nullptr, blendMode);
            });
        }
    }

    void DrawParticles(ui::DrawScope& scope, detail::ParticlesCore& state, const TextureAtlas& atlas, gfx::BlendMode blendMode) {
        state.ObserveDraw();
        if (state.IsMotionEnabled()) rt::Observation::Untracked([&] { state.Draw(scope, atlas, blendMode); });
    }

}
