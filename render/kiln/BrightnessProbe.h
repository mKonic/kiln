#pragma once

#include <cstdint>
#include <memory>
#include <optional>

namespace kiln {

    // How bright an area behind something was when it drew. The GPU answers a frame or two after
    // it was asked (QuadRenderer::AskBrightness), and nothing waits for it.
    class BrightnessProbe {
    public:
        BrightnessProbe() = default;
        BrightnessProbe(const BrightnessProbe&) = delete;
        BrightnessProbe& operator=(const BrightnessProbe&) = delete;
        virtual ~BrightnessProbe();
        // The latest answer, 0 (black) to 1; none before the first.
        std::optional<float> Value() const;
    private:
        friend class QuadRenderer;
        struct Slots;
        std::weak_ptr<Slots> m_Slots;
        std::uint32_t m_Slot = 0;
    };

}
