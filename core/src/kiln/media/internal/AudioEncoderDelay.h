#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace kiln::media::detail {
    // AudioEncoderPrimingDelayQuirk / AudioEncoderDelayCompensator: the platform's AAC encoder puts
    // 2048 samples of priming before the sound and doesn't say so in its timestamps, so recorded
    // sound plays some 43 ms late. Output times go back by that, unless the encoder already did it.
    class AudioEncoderDelay {
    public:
        // For the encoder by this name making AAC-LC; one that needs nothing changes no time.
        AudioEncoderDelay(std::string_view codecName, int sampleRate)
            : m_SampleRate(sampleRate),
              m_DelayUs(codecName == "c2.android.aac.encoder" || codecName == "OMX.google.aac.encoder" ? Us(kFdkDelayFrames, sampleRate) : 0),
              m_Affected(m_DelayUs > 0) {}

        // The time of sound given to the encoder (the first is kept).
        void Input(std::int64_t timeUs) {
            if (!m_FirstInputUs && timeUs >= 0) m_FirstInputUs = timeUs;
        }
        // The output format reports its delay ("encoder-delay", frames); the caller takes it out of
        // the format, since the times account for it now. False: leave the format alone.
        bool Reported(int frames, std::optional<int> sampleRate = std::nullopt) {
            if (!m_Affected) return false;
            m_DelayUs = Us(frames, sampleRate.value_or(m_SampleRate));
            return true;
        }
        std::int64_t Output(std::int64_t timeUs) {
            if (m_DelayUs <= 0) return timeUs;
            if (!m_Checked) {
                m_Checked = true;
                // Already earlier by about the delay: a platform where this is fixed.
                if (m_FirstInputUs) {
                    const std::int64_t shift = *m_FirstInputUs - timeUs;
                    if (shift >= m_DelayUs / 2 && shift <= m_DelayUs * 2) m_DelayUs = 0;
                }
            }
            return timeUs - m_DelayUs;
        }

    private:
        static constexpr int kFdkDelayFrames = 2048;
        static std::int64_t Us(int frames, int rate) { return frames > 0 && rate > 0 ? std::int64_t(frames) * 1'000'000 / rate : 0; }
        int m_SampleRate;
        std::int64_t m_DelayUs;
        bool m_Affected, m_Checked = false;
        std::optional<std::int64_t> m_FirstInputUs;
    };
}
