#pragma once

#include "kiln/ui/ExternalSurface.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <utility>

namespace kiln::android { class ProtectedVideoViewBridge; }

namespace kiln::media {
    class Player;

    namespace detail {
        // Only the Android bridge for the framework-owned secure SurfaceView can mint this
        // lease. An arbitrary PlatformSurface/window flag never grants a protected decoder output.
        class ProtectedVideoWindow {
        public:
            const std::shared_ptr<void>& Owner() const { return m_Owner; }
        private:
            friend class kiln::android::ProtectedVideoViewBridge;
            explicit ProtectedVideoWindow(std::shared_ptr<void> owner) : m_Owner(std::move(owner)) {}
            std::shared_ptr<void> m_Owner;
        };

        struct ProtectedVideoBinding {
            std::uint64_t token = 0;
            std::shared_ptr<void> lease;
        };
        ProtectedVideoBinding BindProtectedVideoView(Player& player);

        // Where an ordinary view sends its window: nowhere once the player is gone. No two players
        // have the same id, also when one takes the other's address.
        struct VideoOutput {
            std::uint64_t id = 0;
            kiln::Function<void(ui::PlatformSurface)> setSurface;
        };
        VideoOutput VideoOutputOf(Player& player);
        bool DeliverProtectedVideoWindow(std::uint64_t token, std::optional<ProtectedVideoWindow> surface);

        enum class VideoOutputKind { None, Ordinary, Protected };
        enum class VideoDecoderRoute { WaitForSurface, Ordinary, Secure, Denied };
        constexpr VideoDecoderRoute ChooseVideoDecoderRoute(bool secureRequired, VideoOutputKind output) {
            if (output == VideoOutputKind::None) return VideoDecoderRoute::WaitForSurface;
            if (!secureRequired) return VideoDecoderRoute::Ordinary;
            return output == VideoOutputKind::Protected ? VideoDecoderRoute::Secure : VideoDecoderRoute::Denied;
        }
    }
}
