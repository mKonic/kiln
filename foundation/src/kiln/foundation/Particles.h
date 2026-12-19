#pragma once

// Particles (foundation particles/Particles.kt, ParticlesState.kt, Particle.kt, ParticlesRenderer.kt):
// many small sprites moved by a block every frame and drawn in one go: confetti, sparks, snow.

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/TextureAtlas.h"
#include "kiln/runtime/State.h"
#include "kiln/ui/Draw.h"
#include <kiln/Function.h>

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace kiln::foundation {

    // One particle, as its block sees it (the reference is good only during the call): a quad of
    // width x height px around the centre. A negative width or height mirrors the sprite. `color`
    // multiplies the sprite's.
    struct Particle {
        float centerX = 0, centerY = 0, width = 0, height = 0;
        float rotationDegrees = 0;
        float alpha = 1;
        ui::Color color = ui::Color::White();
        int spriteIndex = 0;   // in the atlas; one it doesn't have draws nothing
    };

    // What spawns and updates are told about where the particles are: the size of the layout they
    // are drawn in, and its density.
    struct ParticleSpawnScope : ui::Density {
        ui::Size containerSize;
        int spawnIndex = 0, spawnCount = 0;   // which of this spawn's particles it is
    };
    class ParticleUpdateScope : public ui::Density {
    public:
        ui::Size containerSize;
        std::int64_t deltaTimeNanos = 0;
        float DeltaTimeSeconds() const { return float(double(deltaTimeNanos) / 1e9); }
        // Removes the particle being updated once its block returns.
        void Deactivate() { m_Deactivated = true; }

    private:
        template<typename T> friend class ParticlesState;
        bool m_Deactivated = false;
    };

    // A spawn or update block: (scope, particle, customData), or (scope, particle).
    template<typename Scope, typename T>
    class ParticleBlock {
    public:
        template<typename F> requires(!std::same_as<std::remove_cvref_t<F>, ParticleBlock> && std::invocable<std::decay_t<F>&, Scope&, Particle&, T&>)
        ParticleBlock(F&& block) : m_Block(std::forward<F>(block)) {}
        template<typename F> requires(!std::same_as<std::remove_cvref_t<F>, ParticleBlock> && std::invocable<std::decay_t<F>&, Scope&, Particle&>)
        ParticleBlock(F&& block) : m_Block([f = std::forward<F>(block)](Scope& s, Particle& p, T&) mutable { f(s, p); }) {}
        void operator()(Scope& scope, Particle& particle, T& customData) const { m_Block(scope, particle, customData); }

    private:
        kiln::Function<void(Scope&, Particle&, T&)> m_Block;
    };
    template<typename T = std::monostate> using ParticleSpawn = ParticleBlock<ParticleSpawnScope, T>;
    template<typename T = std::monostate> using ParticleUpdate = ParticleBlock<ParticleUpdateScope, T>;

    namespace detail {
        class SimulateParticlesNode;
        struct ParticleMesh;
        // The room for `required` particles: 64, 128, 1024 and doubling, never past the most.
        int ParticleBufferCapacity(int required, int maxParticles);

        class ParticlesCore {
        public:
            explicit ParticlesCore(int maxParticles);
            ~ParticlesCore();
            ParticlesCore(const ParticlesCore&) = delete;
            ParticlesCore& operator=(const ParticlesCore&) = delete;

            int MaxParticles() const { return m_Max; }
            // Both observed.
            int ActiveCount() const { return m_ActiveCount.Get(); }
            ui::Size ContainerSize() const { return m_ContainerSize.Get(); }
            void Clear();

            const std::vector<Particle>& Buffer() const { return m_Particles; }
            int PeekActiveCount() const { return m_ActiveCount.Peek(); }
            bool IsMotionEnabled() const;
            bool IsActiveNode(const SimulateParticlesNode* node) const { return !m_Nodes.empty() && m_Nodes.back() == node; }
            void AttachNode(SimulateParticlesNode* node);
            void DetachNode(SimulateParticlesNode* node);
            void SetContainerSize(ui::Size size);
            void SetDensity(const ui::Density& density);
            void ObserveDraw() const;
            void Draw(ui::DrawScope& scope, const TextureAtlas& atlas, gfx::BlendMode blendMode);

        protected:
            struct Running { bool& flag; explicit Running(bool& f) : flag(f) { flag = true; } ~Running() { flag = false; } };
            void CheckIdle(const char* action) const;
            void SetActiveCount(int count) { m_ActiveCount.Set(count); }
            void InvalidateDraw();

            const int m_Max;
            std::vector<Particle> m_Particles;   // the active ones first
            ParticleSpawnScope m_SpawnScope;
            ParticleUpdateScope m_UpdateScope;
            bool m_Spawning = false, m_Updating = false;

        private:
            rt::State<int> m_ActiveCount{ 0 };
            rt::State<ui::Size> m_ContainerSize{ ui::Size{} };
            rt::State<std::uint32_t> m_DrawVersion{ 0 };
            mutable bool m_DrawObserved = false;
            std::vector<SimulateParticlesNode*> m_Nodes;   // the last one simulates
            std::unique_ptr<ParticleMesh> m_Mesh;
        };

        struct ParticlesParams {
            ParticlesCore* state = nullptr;
            std::shared_ptr<const kiln::Function<void(std::int64_t)>> update;
            float particlesPerSecond = 0;
            std::shared_ptr<const kiln::Function<void(int)>> emit;
            std::optional<TextureAtlas> atlas;
            gfx::BlendMode blend = gfx::BlendMode::SrcOver;
            bool operator==(const ParticlesParams&) const = default;
        };
        ui::Modifier ParticlesModifier(ui::Modifier m, ParticlesParams params);
        void CheckParticlesPerSecond(float value);
    }

    // ParticlesState: the particles of an effect, up to `maxParticles`, each with a T of its own
    // (its velocity, its age). The T's are made by `customData` as room is needed and reused by
    // later particles, so a spawn must set every field it relies on. Main thread only; it can't
    // be changed from inside a spawn or update block (std::logic_error).
    template<typename T = std::monostate>
    class ParticlesState : public detail::ParticlesCore {
    public:
        explicit ParticlesState(int maxParticles) requires std::default_initializable<T> : ParticlesState(maxParticles, [] { return T{}; }) {}
        ParticlesState(int maxParticles, kiln::Function<T()> customData) : ParticlesCore(maxParticles), m_Factory(std::move(customData)) {}

        // Adds up to `count` particles (as many as there is room for) and returns how many;
        // `block` sets each one up, starting from a Particle's defaults.
        int Spawn(int count, const ParticleSpawn<T>& block) {
            if (count < 0) throw std::invalid_argument("particleCount must be >= 0");
            CheckIdle("Spawn");
            const int active = PeekActiveCount(), spawned = std::min(count, m_Max - active);
            if (spawned == 0) return 0;
            Running running(m_Spawning);
            Reserve(active + spawned);
            std::fill_n(m_Particles.begin() + active, spawned, Particle{});
            m_SpawnScope.spawnCount = spawned;
            for (int i = 0; i < spawned; ++i) {
                m_SpawnScope.spawnIndex = i;
                block(m_SpawnScope, m_Particles[std::size_t(active + i)], m_Custom[std::size_t(active + i)]);
            }
            SetActiveCount(active + spawned);
            InvalidateDraw();
            return spawned;
        }

        // Runs `block` on every particle. The ones that stay keep their order. Particles() and
        // SimulateParticles() call this each frame.
        void Update(std::int64_t deltaTimeNanos, const ParticleUpdate<T>& block) {
            if (deltaTimeNanos < 0) throw std::invalid_argument("deltaTimeNanos must be >= 0");
            CheckIdle("Update");
            const int active = PeekActiveCount();
            if (active <= 0) return;
            Running running(m_Updating);
            Compaction compaction{ *this, active };   // also when the block throws
            m_UpdateScope.deltaTimeNanos = deltaTimeNanos;
            for (int i = 0; i < active; ++i) {
                m_UpdateScope.m_Deactivated = false;
                block(m_UpdateScope, m_Particles[std::size_t(i)], m_Custom[std::size_t(i)]);
                if (m_UpdateScope.m_Deactivated) compaction.Remove(i);
            }
        }

    private:
        // Moves runs of surviving particles together, and their unused data after them.
        struct Compaction {
            ParticlesState& s;
            int active, kept = 0, runStart = 0;
            void Keep(int end) {
                if (kept != runStart) {
                    std::move(s.m_Particles.begin() + runStart, s.m_Particles.begin() + end, s.m_Particles.begin() + kept);
                    std::move(s.m_Custom.begin() + runStart, s.m_Custom.begin() + end, s.m_Custom.begin() + kept);
                }
                kept += end - runStart;
            }
            void Remove(int i) {
                s.m_Recycled.push_back(std::move(s.m_Custom[std::size_t(i)]));
                Keep(i);
                runStart = i + 1;
            }
            ~Compaction() {
                Keep(active);
                std::ranges::move(s.m_Recycled, s.m_Custom.begin() + kept);
                s.m_Recycled.clear();
                if (kept != active) s.SetActiveCount(kept);
                s.InvalidateDraw();
            }
        };
        void Reserve(int required) {
            if (std::size_t(required) <= m_Custom.size()) return;
            const auto capacity = std::size_t(detail::ParticleBufferCapacity(required, m_Max));
            m_Particles.resize(capacity);
            m_Custom.reserve(capacity);
            m_Recycled.reserve(capacity);
            while (m_Custom.size() < capacity) m_Custom.push_back(m_Factory());
        }
        kiln::Function<T()> m_Factory;
        std::vector<T> m_Custom, m_Recycled;
    };

    // ParticleEmitter: a steady stream of new particles, `particlesPerSecond` of them (finite and
    // >= 0; 0 pauses it).
    template<typename T = std::monostate>
    struct ParticleEmitter {
        ParticleEmitter(float particlesPerSecond, ParticleSpawn<T> onSpawn) : particlesPerSecond(particlesPerSecond), onSpawn(std::move(onSpawn)) {
            detail::CheckParticlesPerSecond(particlesPerSecond);
        }
        float particlesPerSecond;
        ParticleSpawn<T> onSpawn;
    };

    namespace detail {
        template<typename T>
        ParticlesParams MakeParticlesParams(ParticlesState<T>& state, ParticleUpdate<T> onUpdate, std::optional<ParticleEmitter<T>> emitter) {
            ParticlesParams p;
            p.state = &state;
            p.update = std::make_shared<const kiln::Function<void(std::int64_t)>>([&state, u = std::move(onUpdate)](std::int64_t dt) { state.Update(dt, u); });
            if (emitter) {
                p.particlesPerSecond = emitter->particlesPerSecond;
                p.emit = std::make_shared<const kiln::Function<void(int)>>([&state, spawn = std::move(emitter->onSpawn)](int n) { state.Spawn(n, spawn); });
            }
            return p;
        }
    }

    // Modifier.particles: updates the particles every frame while there are any (or an emitter
    // makes them) and draws them over the content. The frames stop when there is nothing to move;
    // with the device's animations off the particles are cleared. One state in several places
    // moves and draws in the last one attached. Keep the state alive while a modifier uses it.
    template<typename T>
    ui::Modifier Particles(ui::Modifier m, ParticlesState<T>& state, const TextureAtlas& atlas, std::type_identity_t<ParticleUpdate<T>> onUpdate,
                           std::type_identity_t<std::optional<ParticleEmitter<T>>> emitter = std::nullopt, gfx::BlendMode blendMode = gfx::BlendMode::SrcOver) {
        auto p = detail::MakeParticlesParams<T>(state, std::move(onUpdate), std::move(emitter));
        p.atlas = atlas;
        p.blend = blendMode;
        return detail::ParticlesModifier(std::move(m), std::move(p));
    }
    // Modifier.simulateParticles: only the updates, for DrawParticles to draw.
    template<typename T>
    ui::Modifier SimulateParticles(ui::Modifier m, ParticlesState<T>& state, std::type_identity_t<ParticleUpdate<T>> onUpdate,
                                   std::type_identity_t<std::optional<ParticleEmitter<T>>> emitter = std::nullopt) {
        return detail::ParticlesModifier(std::move(m), detail::MakeParticlesParams<T>(state, std::move(onUpdate), std::move(emitter)));
    }
    // DrawScope.drawParticles: draws them where it is called, again whenever they change.
    void DrawParticles(ui::DrawScope& scope, detail::ParticlesCore& state, const TextureAtlas& atlas, gfx::BlendMode blendMode = gfx::BlendMode::SrcOver);

}
