#pragma once

#include "kiln/media/stream/HttpForwardSource.h"
#include "kiln/media/stream/HttpRangeSource.h"

namespace kiln::media::stream {

    // Prefer genuine random access, but also support the ordinary 200 response
    // that DefaultHttpDataSource reads and skips through when ranges are ignored.
    // One consumer, with cancellation allowed from another thread.
    class HttpMediaSource {
    public:
        HttpMediaSource(std::shared_ptr<net::HttpEngine> engine, std::string uri)
            : m_Range(engine, uri), m_Forward(std::move(engine), std::move(uri)) {}
        bool Open() {
            if (m_Mode != Mode::Unopened) return m_Mode != Mode::Failed;
            if (const auto size = m_Range.Open()) {
                m_RangeSize = size;
                m_Mode = Mode::Range;
            } else {
                m_Mode = m_Forward.Open() ? Mode::Forward : Mode::Failed;
            }
            return m_Mode != Mode::Failed;
        }
        bool UsesRanges() const { return m_Mode == Mode::Range; }
        std::optional<std::uint64_t> Length() const {
            if (m_Mode == Mode::Range) return m_RangeSize;
            if (m_Mode == Mode::Forward) return m_Forward.Length();
            return {};
        }
        std::size_t ReadAt(std::uint64_t at, std::span<std::uint8_t> bytes) {
            if (m_Mode == Mode::Range) return m_Range.ReadAt(at, bytes);
            if (m_Mode == Mode::Forward) return m_Forward.ReadAt(at, bytes);
            return 0;
        }
        void Cancel() {
            m_Range.Cancel();
            m_Forward.Cancel();
        }

    private:
        enum class Mode { Unopened, Range, Forward, Failed };
        HttpRangeSource m_Range;
        HttpForwardSource m_Forward;
        std::uint64_t m_RangeSize = 0;
        Mode m_Mode = Mode::Unopened;
    };

}
