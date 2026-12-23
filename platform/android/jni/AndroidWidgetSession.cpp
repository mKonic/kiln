#include "AndroidWidgetSession.h"

#include "kiln/Log.h"
#include "kiln/glance/internal/WidgetSessionLifetime.h"
#include "kiln/runtime/ApplyObserver.h"
#include "kiln/runtime/Channel.h"
#include "kiln/runtime/State.h"
#include "kiln/work/Work.h"

#include <algorithm>
#include <chrono>
#include <limits>
#include <map>

namespace kiln::android {
    namespace {
        using glance::detail::WidgetComposition;
        using glance::detail::WidgetSessionLifetime;
        using Time = rt::Dispatcher::Clock::time_point;
        using Key = std::pair<std::string, int>;
        using namespace std::chrono_literals;
        constexpr auto kWorker = "dev.kiln.glance.session";
        WidgetSessionHost g_Host;

        // The job pump and an activity may coexist. Never replace the activity snapshot hook.
        struct SnapshotWake final : rt::ApplyObserver, std::enable_shared_from_this<SnapshotWake> {
            rt::Dispatcher& main = rt::Dispatcher::Main();
            bool scheduled = false;
            void OnWrite(const rt::StateObject*) noexcept override {
                if (std::exchange(scheduled, true)) return;
                try {
                    main.Post([weak = weak_from_this()] {
                        if (auto observer = weak.lock()) {
                            observer->scheduled = false;
                            rt::Observation::ApplyChanges();
                        }
                    });
                } catch (...) { scheduled = false; }
            }
            void OnApply(const std::unordered_set<rt::StateObject*>&) noexcept override {}
        };
        std::weak_ptr<SnapshotWake> g_Snapshot;
        std::shared_ptr<SnapshotWake> ObserveSnapshots() {
            if (auto active = g_Snapshot.lock()) return active;
            auto observer = std::make_shared<SnapshotWake>();
            rt::ApplyObserver::Register(observer);
            g_Snapshot = observer;
            return observer;
        }

        struct Event {
            enum Kind { Wake, Refresh, Resize, Lambda } kind = Wake;
            std::string lambda;
        };
        struct Session final : std::enable_shared_from_this<Session> {
            const Key key;
            rt::Dispatcher& main = rt::Dispatcher::Main();
            rt::Dispatcher frames;
            rt::Channel<Event> events{std::numeric_limits<std::size_t>::max()};
            WidgetSessionLifetime life;
            rt::Job timer;
            std::optional<Time> due, latestFrame, interactiveUntil;
            bool running = false, stopped = false, frameWanted = true, wakePosted = false;
            bool readingContent = false; // provider or datastore can be suspended outside the event queue
            explicit Session(Key widget) : key(std::move(widget)) {}

            void Submit(Event event) {
                if (!stopped) events.TrySend(std::move(event));
            }
            void Wake() {
                if (stopped || std::exchange(wakePosted, true)) return;
                main.Post([weak = weak_from_this()] {
                    if (auto self = weak.lock()) {
                        self->wakePosted = false;
                        self->Submit({});
                    }
                });
            }
            void StartDispatcher() {
                frames.wake = [weak = weak_from_this()] { if (auto self = weak.lock()) self->Wake(); };
                frames.requestFrame = [weak = weak_from_this()] {
                    if (auto self = weak.lock()) { self->frameWanted = true; self->Wake(); }
                };
                frames.SetRemoteWake([dispatcher = &main, weak = weak_from_this()] {
                    dispatcher->PostFromAnyThread([weak] { if (auto self = weak.lock()) self->Wake(); });
                });
            }
            Time NextFrame(Time now) const {
                const auto period = interactiveUntil && now < *interactiveUntil ? 50ms : 200ms;
                return latestFrame ? *latestFrame + period : now;
            }
            void Arm() {
                if (stopped) return;
                auto next = life.Deadline();
                const auto include = [&](std::optional<Time> candidate) {
                    if (candidate && (!next || *candidate < *next)) next = candidate;
                };
                if (!readingContent) {
                    include(frames.NextTimer());
                    if (frameWanted) include(NextFrame(main.Now()));
                }
                if (next == due && timer.Active()) return;
                timer.Cancel();
                due = next;
                if (next) timer = rt::Launch(main, [](std::weak_ptr<Session> weak, Time when) -> rt::Task<> {
                    auto delay = std::chrono::ceil<std::chrono::milliseconds>(when - rt::Dispatcher::Main().Now());
                    if (delay > 0ms) co_await rt::Delay(delay.count());
                    if (auto self = weak.lock()) {
                        self->due.reset();
                        if (self->readingContent && self->life.Expired(self->main.Now())) {
                            // The session cannot consume a Wake while its provider is suspended.
                            // Cancel the owning worker, which disposes the suspended coroutine and
                            // any retained composition. The weak identity cannot target a successor.
                            self->main.Post([weak] {
                                if (auto active = weak.lock(); active && !active->stopped && active->readingContent &&
                                    active->life.Expired(active->main.Now()))
                                    CloseWidgetSession(active->key.first, active->key.second);
                            });
                        } else self->Wake();
                    }
                }(weak_from_this(), *next));
            }
            void Stop() {
                if (std::exchange(stopped, true)) return;
                timer.Cancel();
                events.Close();
            }
        };
        std::map<Key, std::shared_ptr<Session>> g_Sessions;
        std::string UniqueName(const Key& key) { return std::string(kWorker) + ':' + std::to_string(key.second) + ':' + key.first; }

        rt::Task<work::Result> RunWidget(work::WorkContext work) {
            Key key{ work.input.GetString("widget").value_or(""), work.input.GetInt("id", 0) };
            if (key.first.empty() || key.second <= 0 || !g_Host.inputs || !g_Host.publish) co_return work::Result::Failure();
            auto& slot = g_Sessions[key];
            if (!slot) slot = std::make_shared<Session>(key);
            auto session = slot;
            if (std::exchange(session->running, true)) co_return work::Result::Success();
            struct Retire {
                std::shared_ptr<Session> self;
                ~Retire() {
                    self->Stop();
                    auto it = g_Sessions.find(self->key);
                    if (it != g_Sessions.end() && it->second == self) g_Sessions.erase(it);
                }
            } retire{ session };
            const auto* widget = glance::FindWidget(key.first);
            auto input = g_Host.inputs(key.first, key.second);
            if (!widget || !input || widget->updateStrategy == glance::WidgetUpdateStrategy::Immediate)
                co_return work::Result::Success();
            auto sizes = glance::SizesToDraw(*widget, input->launcherSizes, input->minimum);
            auto snapshots = ObserveSnapshots();
            session->StartDispatcher();
            if (g_Host.isIdle && g_Host.isIdle()) session->life.Idle(session->main.Now());
            session->readingContent = true;
            session->Arm();
            auto composition = co_await WidgetComposition::Open(key.first, { key.first, key.second, {}, std::move(input->options) },
                std::move(sizes), session->frames);
            session->readingContent = false;
            if (!composition) co_return work::Result::Failure();
            while (!session->stopped && !session->life.Expired(session->main.Now())) {
                session->frames.RunPending();
                const auto now = session->main.Now();
                if (session->frameWanted && now >= session->NextFrame(now)) {
                    session->frameWanted = false;
                    session->latestFrame = now;
                    session->frames.RunFrame(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count());
                    if (auto drawing = composition->Recompose()) {
                        if (!g_Host.publish(key.first, key.second, *drawing)) co_return work::Result::Failure();
                        if (drawing->drawing.failed) co_return work::Result::Failure();
                        composition->AcceptFrame();
                        session->life.Published(session->main.Now());
                    }
                    if (session->frames.HasFrameWaiters()) session->frameWanted = true;
                }
                session->Arm();
                auto event = co_await session->events.Next();
                if (!event || session->stopped || session->life.Expired(session->main.Now())) break;
                if (event->kind == Event::Wake) continue;
                auto eventTime = session->main.Now();
                session->life.Event(eventTime);
                session->interactiveUntil = eventTime + 5s;
                if (event->kind == Event::Lambda) {
                    if (!composition->RunLambda(event->lambda))
                        log::Warn("kiln", "widget {}: no action {} in the current composition", key.first, event->lambda);
                } else if (event->kind == Event::Refresh) {
                    session->readingContent = true;
                    session->Arm();
                    co_await composition->Refresh();
                    session->readingContent = false;
                } else if (auto next = g_Host.inputs(key.first, key.second)) {
                    if (const auto* current = glance::FindWidget(key.first))
                        composition->Resize(std::move(next->options), glance::SizesToDraw(*current, next->launcherSizes, next->minimum));
                } else break;
            }
            co_return work::Result::Success();
        }

        void Request(const std::string& name, int id, Event event) {
            const auto* widget = glance::FindWidget(name);
            if (!widget) log::Warn("kiln", "widget {}: not registered. Register it as the app's library loads", name);
            if (id <= 0 || !widget || widget->updateStrategy == glance::WidgetUpdateStrategy::Immediate) return;
            Key key{ name, id };
            if (auto it = g_Sessions.find(key); it != g_Sessions.end() && !it->second->stopped && !it->second->life.Expired(it->second->main.Now())) {
                auto session = it->second;
                session->Submit(std::move(event));
                return;
            }
            auto session = std::make_shared<Session>(key);
            g_Sessions.insert_or_assign(key, session);
            // New sessions always read current provider options and datastore state before drawing.
            if (event.kind == Event::Lambda) session->Submit(std::move(event));
            try {
                work::EnqueueUniqueWork(UniqueName(key), work::ExistingWorkPolicy::Replace,
                    work::WorkRequest{ .worker = kWorker, .input = work::WorkDataOf({ {"widget", name}, {"id", id} }) });
            } catch (...) {
                g_Sessions.erase(key);
                throw;
            }
        }
    }

    void InstallWidgetSessionHost(WidgetSessionHost host) {
        g_Host = std::move(host);
        work::RegisterWorker(kWorker, RunWidget);
    }
    void RequestWidgetSession(const std::string& name, int id, bool resize) {
        Request(name, id, { resize ? Event::Resize : Event::Refresh });
    }
    void RequestWidgetLambda(const std::string& name, int id, std::string lambda) {
        Request(name, id, { Event::Lambda, std::move(lambda) });
    }
    void CloseWidgetSession(const std::string& name, int id) {
        Key key{ name, id };
        if (auto it = g_Sessions.find(key); it != g_Sessions.end()) {
            auto session = it->second;
            g_Sessions.erase(it);
            session->Stop();
        }
        work::CancelUniqueWork(UniqueName(key));
    }
    void WidgetSessionsEnteredIdle() {
        for (const auto& [_, session] : g_Sessions) if (session->running && !session->stopped) {
            session->life.Idle(session->main.Now());
            session->Arm();
            session->Wake();
        }
    }
}
