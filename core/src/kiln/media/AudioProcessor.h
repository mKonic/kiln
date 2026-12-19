#pragma once

#include <cstddef>
#include <optional>
#include <span>

namespace kiln::media {
    enum class PcmEncoding { Pcm8, Pcm16, Pcm24, Pcm32, Float };
    struct PcmFormat {
        int sampleRate = 0, channels = 0;
        PcmEncoding encoding = PcmEncoding::Pcm16;
        constexpr int BytesPerFrame() const {
            constexpr int size[]{ 1, 2, 3, 4, 4 };
            return channels * size[int(encoding)];
        }
        bool operator==(const PcmFormat&) const = default;
    };

    // AudioProcessor: changes the sound of a recording between the microphone and the encoder.
    // Configure runs on the main thread before the recording starts, the rest on its audio thread.
    class AudioProcessor {
    public:
        virtual ~AudioProcessor() = default;
        // The format this makes of `input`, or none if it cannot take it: the recording then goes
        // on without sound. The last processor has to make Pcm16.
        virtual std::optional<PcmFormat> Configure(const PcmFormat& input) = 0;
        // Takes as much of the input as it can, possibly none, and returns how many bytes. Only
        // called once the last output has been used up; the input may be empty.
        virtual std::size_t QueueInput(std::span<const std::byte> input) = 0;
        // The output ready now, if any. It may be a part of the input, and has to stay valid until
        // the next QueueInput, Flush or Reset.
        virtual std::span<const std::byte> GetOutput() = 0;
        // Forget buffered sound: the next input doesn't follow the last.
        virtual void Flush() {}
        // The recording is over.
        virtual void Reset() {}
    };

    // PassthroughAudioProcessor: watches the sound without changing it.
    class PassthroughAudioProcessor : public AudioProcessor {
    public:
        std::optional<PcmFormat> Configure(const PcmFormat& input) final {
            if (!OnConfigure(input)) return std::nullopt;
            return input;
        }
        std::size_t QueueInput(std::span<const std::byte> input) final {
            m_Output = input;
            if (!input.empty()) OnAudio(input);
            return input.size();
        }
        std::span<const std::byte> GetOutput() final {
            const auto output = m_Output;
            m_Output = {};
            return output;
        }
        void Flush() final { m_Output = {}; OnFlush(); }
        void Reset() final { m_Output = {}; OnReset(); }

    protected:
        virtual bool OnConfigure(const PcmFormat&) { return true; }
        virtual void OnAudio(std::span<const std::byte> audio) = 0;
        virtual void OnFlush() {}
        virtual void OnReset() {}

    private:
        std::span<const std::byte> m_Output;
    };
}
