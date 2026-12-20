#pragma once

#include <cstddef>

namespace kiln::media::detail {
    struct RecordingCodecInputStep {
        enum class State { Retry, Queued, Stopped };
        State state;
        std::size_t bytes = 0;
    };

    // An empty end-of-stream packet is still an input buffer submission. Do not consume
    // it on a dequeue timeout. The submitter owns retry limits and maps codec errors to Stopped.
    template<typename Submit>
    bool QueueRecordingCodecInput(std::size_t size, bool end, Submit&& submit) {
        using State = RecordingCodecInputStep::State;
        if (!size && !end) return true;
        std::size_t offset = 0;
        for (;;) {
            const auto step = submit(offset, size - offset, end);
            switch (step.state) {
                case State::Retry: continue;
                case State::Stopped: return false;
                case State::Queued:
                    if (step.bytes > size - offset || (!step.bytes && offset < size)) return false;
                    offset += step.bytes;
                    if (offset == size) return true;
                    break;
            }
        }
    }
}
