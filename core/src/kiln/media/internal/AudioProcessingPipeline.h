#pragma once

#include "kiln/media/AudioProcessor.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

namespace kiln::media::detail {
    // AudioProcessingPipeline, with ProcessedAudioTimestampTracker for the output's times. A
    // processor may hold sound back, change its length or its format.
    class AudioProcessingPipeline {
    public:
        explicit AudioProcessingPipeline(std::vector<std::shared_ptr<AudioProcessor>> processors)
            : m_Processors(std::move(processors)), m_Outputs(m_Processors.size()) {}

        bool Operational() const { return !m_Processors.empty(); }

        std::optional<PcmFormat> Configure(const PcmFormat& input) {
            auto format = input;
            for (const auto& processor : m_Processors) {
                const auto next = processor ? processor->Configure(format) : std::nullopt;
                if (!next || next->sampleRate <= 0 || next->channels <= 0) return std::nullopt;
                format = *next;
            }
            if (format.encoding != PcmEncoding::Pcm16) return std::nullopt;
            m_Input = input;
            m_Output = format;
            return format;
        }

        // Runs a packet through, calling sink(bytes, timeUs) with whole frames of output. The
        // packet has to stay valid until this returns.
        template<class Sink>
        void Process(std::span<const std::byte> packet, std::int64_t timeUs, Sink&& sink) {
            if (const auto frames = std::int64_t(packet.size()) / m_Input.BytesPerFrame(); frames > 0) {
                if (m_Packets.size() == 500) m_Packets.pop_front();   // output is far behind its input
                m_Packets.push_back({ Us(m_FramesIn, m_Input.sampleRate), timeUs });
                m_FramesIn += frames;
            }
            for (;;) {
                Run(packet);
                auto& output = m_Outputs.back();
                if (output.empty()) break;
                const std::size_t frame = std::size_t(m_Output.BytesPerFrame());
                const auto whole = output.first(output.size() / frame * frame);   // a trailing part of a frame is dropped
                output = {};
                if (!whole.empty()) sink(whole, TakeTime(std::int64_t(whole.size() / frame)));
            }
        }

        void Flush() {
            Clear();
            for (const auto& processor : m_Processors) processor->Flush();
        }
        void Reset() {
            Clear();
            for (const auto& processor : m_Processors) processor->Reset();
        }

    private:
        static std::int64_t Us(std::int64_t frames, int rate) { return frames * 1'000'000 / rate; }

        void Clear() {
            for (auto& output : m_Outputs) output = {};
            m_Packets.clear();
            m_Current = {};
            m_HasCurrent = false;
            m_FramesIn = m_FramesOut = 0;
        }

        // Moves sound along until nothing changes; consumes from the packet.
        void Run(std::span<const std::byte>& packet) {
            for (bool progress = true; progress;) {
                progress = false;
                for (std::size_t i = 0; i < m_Processors.size(); ++i) {
                    if (!m_Outputs[i].empty()) continue;
                    auto& input = i ? m_Outputs[i - 1] : packet;
                    const auto used = std::min(m_Processors[i]->QueueInput(input), input.size());
                    input = input.subspan(used);
                    m_Outputs[i] = m_Processors[i]->GetOutput();
                    progress |= used > 0 || !m_Outputs[i].empty();
                }
            }
        }

        // The time of the output's next frames: the packet they came from, by position.
        std::int64_t TakeTime(std::int64_t frames) {
            const auto position = Us(m_FramesOut, m_Output.sampleRate);
            m_FramesOut += frames;
            while (!m_Packets.empty() && (!m_HasCurrent || m_Packets.front().positionUs <= position)) {
                m_Current = m_Packets.front();
                m_HasCurrent = true;
                m_Packets.pop_front();
            }
            return m_Current.timeUs + position - m_Current.positionUs;
        }

        struct Packet {
            std::int64_t positionUs = 0, timeUs = 0;
        };
        std::vector<std::shared_ptr<AudioProcessor>> m_Processors;
        std::vector<std::span<const std::byte>> m_Outputs;
        PcmFormat m_Input, m_Output;
        std::deque<Packet> m_Packets;
        Packet m_Current;
        bool m_HasCurrent = false;
        std::int64_t m_FramesIn = 0, m_FramesOut = 0;
    };
}
