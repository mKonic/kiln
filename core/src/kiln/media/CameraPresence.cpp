#include "kiln/media/CameraPresence.h"

#include "kiln/Log.h"
#include "kiln/media/Camera.h"

#include <algorithm>
#include <deque>
#include <exception>
#include <iterator>

namespace kiln::media {
    namespace {
        using Ids = std::vector<std::string>;
        using Watch = kiln::Function<std::shared_ptr<void>(kiln::Function<void(Ids)>)>;
        struct Hub;
        struct Subscription {
            std::shared_ptr<Hub> hub;
            kiln::Function<void(const CameraPresenceChange&)> changed;
            kiln::Function<void()> removed;
            std::string cameraId;
        };

        template<class Callback, class... Args>
        void Deliver(Callback& callback, Args&&... args) {
            try { callback(std::forward<Args>(args)...); }
            catch (const std::exception& e) { kiln::log::Warn("kiln", "Camera presence listener: {}", e.what()); }
            catch (...) { kiln::log::Warn("kiln", "Camera presence listener failed."); }
        }

        struct Hub : std::enable_shared_from_this<Hub> {
            std::vector<std::weak_ptr<Subscription>> listeners;
            std::shared_ptr<void> watch;
            Ids present;
            std::deque<Ids> pending;
            bool started = false, dispatching = false, observed = false;

            void Start(const Watch& watchIds) {
                if (std::exchange(started, true)) return;
                watch = watchIds([weak = weak_from_this()](Ids ids) {
                    if (const auto self = weak.lock()) self->Update(std::move(ids));
                });
            }

            void Update(Ids ids) {
                std::erase(ids, std::string{});
                std::ranges::sort(ids);
                ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
                pending.push_back(std::move(ids));
                if (std::exchange(dispatching, true)) return;
                struct Reset { bool& flag; ~Reset() { flag = false; } } reset{dispatching};
                while (!pending.empty()) {
                    auto next = std::move(pending.front());
                    pending.pop_front();
                    const bool initial = !std::exchange(observed, true);
                    if (!initial && present == next) continue;
                    CameraPresenceChange delta;
                    std::ranges::set_difference(next, present, std::back_inserter(delta.added));
                    std::ranges::set_difference(present, next, std::back_inserter(delta.removed));
                    present = std::move(next);
                    std::erase_if(listeners, [](const auto& weak) { return weak.expired(); });
                    const auto copy = listeners;
                    // Camera state is settled first, regardless of public registration order.
                    for (const auto& weak : copy) {
                        if (const auto listener = weak.lock(); listener && listener->removed &&
                            !std::ranges::binary_search(present, listener->cameraId)) {
                            auto remove = std::exchange(listener->removed, {});
                            Deliver(remove);
                        }
                    }
                    if (delta.added.empty() && delta.removed.empty()) continue;
                    for (const auto& weak : copy)
                        if (const auto listener = weak.lock(); listener && listener->changed) Deliver(listener->changed, delta);
                }
            }
        };

        std::weak_ptr<Hub> sharedHub;

        std::shared_ptr<void> Subscribe(kiln::Function<void(const CameraPresenceChange&)> changed,
                                         std::string id, kiln::Function<void()> removed) {
            const auto watchIds = GetCameraHost().observeCameraIds;
            if (!watchIds || (!changed && !removed)) return {};
            auto hub = sharedHub.lock();
            if (!hub) sharedHub = (hub = std::make_shared<Hub>());
            auto listener = std::make_shared<Subscription>(Subscription{hub, std::move(changed), std::move(removed), std::move(id)});
            hub->listeners.push_back(listener);
            if (hub->observed) {
                if (listener->changed && !hub->present.empty()) Deliver(listener->changed, CameraPresenceChange{ .added = hub->present });
                if (listener->removed && !std::ranges::binary_search(hub->present, listener->cameraId)) {
                    auto missed = std::exchange(listener->removed, {});
                    Deliver(missed);
                }
            }
            hub->Start(watchIds);
            return listener;
        }
    }

    std::shared_ptr<void> ListenForCameraPresence(kiln::Function<void(const CameraPresenceChange&)> listener) {
        return Subscribe(std::move(listener), {}, {});
    }

    std::shared_ptr<void> detail::WatchCameraRemoval(std::string id, kiln::Function<void()> removed) {
        return Subscribe({}, std::move(id), std::move(removed));
    }
}
