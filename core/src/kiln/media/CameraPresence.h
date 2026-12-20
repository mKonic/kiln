#pragma once

#include <kiln/Function.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace kiln::media {
    struct CameraPresenceChange {
        std::vector<std::string> added;
        std::vector<std::string> removed;
    };

    // Keep the returned subscription on the main thread. The first notification, if any,
    // contains the cameras currently present. Later events contain only changed IDs.
    // A busy camera is still present; a removed camera closes before observers are notified.
    std::shared_ptr<void> ListenForCameraPresence(kiln::Function<void(const CameraPresenceChange&)> listener);

    namespace detail {
        std::shared_ptr<void> WatchCameraRemoval(std::string id, kiln::Function<void()> removed);
    }
}
