#pragma once

// HLS, DASH, SmoothStreaming and RTSP, which an app turns on by naming kiln_streaming (LIBS, or the
// `streaming` feature in Rust). The player reaches them only through here, so one that plays files
// goes without them.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace kiln::media::rtsp { class RtspSession; }

namespace kiln::media::stream {

    class AdaptiveSource;
    class SegmentFetcher;

    struct StreamingPart {
        std::shared_ptr<AdaptiveSource> (*open)(const std::string& uri, const std::string& mimeType, std::shared_ptr<SegmentFetcher> fetcher,
                                                std::function<std::int64_t()> nowUnixTimeMs);
        std::shared_ptr<rtsp::RtspSession> (*openRtsp)(const std::string& uri);
    };

    inline constexpr const char* kNoStreaming =
        "this app plays files only. For HLS, DASH, SmoothStreaming and RTSP add kiln_streaming to LIBS in CMakeLists.txt, "
        "or features = [\"streaming\"] to kiln in Cargo.toml";

}

// Weak: null in an app without kiln_streaming.
extern "C" {
    [[gnu::weak]] extern const kiln::media::stream::StreamingPart kiln_streaming;
}

namespace kiln::media::stream {
    inline const StreamingPart* Streaming() { return &kiln_streaming; }
}
