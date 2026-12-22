#include "kiln/test/SilentPlayers.h"

#include "kiln/runtime/Task.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace kiln::test {

    struct SilentPlayers::Known {
        struct Sound { std::string address; std::int64_t durationMs; };
        std::vector<Sound> sounds;   // the last added first

        std::int64_t DurationMs(const std::string& uri) const {
            for (const Sound& s : sounds) {
                const bool all = s.address.ends_with('*');
                if (all ? uri.starts_with(s.address.substr(0, s.address.size() - 1)) : uri == s.address) return s.durationMs;
            }
            return -1;
        }
    };

    namespace {
        using namespace media;

        class SilentEngine final : public PlayerEngine {
        public:
            explicit SilentEngine(std::shared_ptr<const SilentPlayers::Known> known) : m_Known(std::move(known)) {}

            void Load(EngineLoad load) override {
                m_Load = std::move(load);
                m_Loaded = m_Ended = false;
                m_PositionMs = m_Load.startPositionMs == kTimeUnset ? m_Load.clipStartMs : m_Load.startPositionMs;
                Run();
            }
            void SetPlayWhenReady(bool play) override {
                Rebase();
                m_Play = play;
                Run();
            }
            void SeekTo(std::int64_t positionMs) override {
                m_PositionMs = positionMs == kTimeUnset ? m_Load.clipStartMs : positionMs;
                m_Since = Now();
                m_Ended = false;
                Run();
            }
            void SetRepeat(bool repeat) override { m_Repeat = repeat; }
            void SetVolume(float) override {}
            void SetSurface(ui::PlatformSurface) override {}
            void SetPlaybackParameters(PlaybackParameters p) override {
                Rebase();
                m_Speed = p.speed;
                Run();
            }

        private:
            static rt::Dispatcher::Clock::time_point Now() { return rt::Dispatcher::Main().Now(); }
            bool Playing() const { return m_Loaded && m_Play && !m_Ended; }
            // Moves the position on by the time since, before what it moves by changes.
            void Rebase() {
                if (Playing()) m_PositionMs = std::min(m_PositionMs + std::int64_t(double(std::chrono::duration_cast<std::chrono::milliseconds>(Now() - m_Since).count()) * m_Speed), m_EndMs);
                m_Since = Now();
            }
            // From here to the end, unless something changes.
            void Run() {
                m_Job = {};
                if (!m_Load.uri.empty()) m_Job = rt::Launch(rt::Dispatcher::Main(), Play());
            }
            rt::Task<> Play() {
                if (!m_Loaded) {
                    PlayerState s;
                    s.state = PlaybackState::Buffering;
                    s.isLoading = true;
                    Report(s);
                    co_await rt::Delay(0);
                    m_DurationMs = m_Known->DurationMs(m_Load.uri);
                    if (m_DurationMs < 0) {
                        PlayerState failed;
                        failed.playerError = PlaybackException{ .errorCode = PlaybackException::IoNetworkConnectionFailed, .message = "the test has no sound for " + m_Load.uri };
                        Report(failed);
                        co_return;
                    }
                    m_EndMs = m_Load.endPositionMs == kTimeEndOfSource ? m_DurationMs : std::min(m_Load.endPositionMs, m_DurationMs);
                    m_PositionMs = std::min(m_PositionMs, m_EndMs);
                    m_Loaded = true;
                    m_Since = Now();
                }
                for (;;) {
                    if (m_PositionMs >= m_EndMs && m_Play) {
                        if (!m_Repeat) break;
                        m_PositionMs = m_Load.clipStartMs;
                        if (onLooped) onLooped(m_Load.loadId);
                    }
                    Report(Status());
                    if (!m_Play) co_return;
                    // Now and then, as a decoder does.
                    co_await rt::Delay(std::clamp<std::int64_t>(std::int64_t(std::ceil(double(m_EndMs - m_PositionMs) / m_Speed)), 1, 500));
                    Rebase();
                }
                m_Ended = true;
                Report(Status());
            }
            PlayerState Status() const {
                PlayerState s;
                s.state = m_Ended ? PlaybackState::Ended : PlaybackState::Ready;
                s.playWhenReady = m_Play;
                s.isPlaying = Playing();
                s.positionMs = m_PositionMs;
                s.bufferedPositionMs = s.durationMs = m_DurationMs;
                s.hasAudio = true;
                return s;
            }
            void Report(const PlayerState& s) { if (onState) onState(s, m_Load.loadId); }

            std::shared_ptr<const SilentPlayers::Known> m_Known;
            EngineLoad m_Load;
            std::int64_t m_PositionMs = 0, m_DurationMs = -1, m_EndMs = 0;
            rt::Dispatcher::Clock::time_point m_Since{};
            float m_Speed = 1;
            bool m_Play = false, m_Repeat = false, m_Loaded = false, m_Ended = false;
            rt::Job m_Job;
        };
    }

    SilentPlayers::SilentPlayers() : m_Known(std::make_shared<Known>()) {
        m_Real = SetPlayerEngineFactory([known = m_Known] { return std::make_unique<SilentEngine>(known); });
    }
    SilentPlayers::~SilentPlayers() { SetPlayerEngineFactory(std::move(m_Real)); }
    void SilentPlayers::Add(std::string address, std::int64_t durationMs) {
        m_Known->sounds.insert(m_Known->sounds.begin(), { std::move(address), durationMs });
    }

}
