#pragma once

#include "kiln/media/Cue.h"
#include "kiln/media/TrackSelection.h"

#include <memory>

namespace kiln::media::stream {

    // Matroska/WebM subtitle-only extraction, using a seekable source read by offset. The
    // Android platform extractor handles audio/video; it doesn't expose these subtitle tracks.
    struct MatroskaTextTrack {
        std::uint64_t number = 0;
        Format format;
        bool supported = false;
    };

    class MatroskaTextExtractor {
    public:
        using ReadAt = kiln::Function<std::size_t(std::uint64_t, std::span<std::uint8_t>)>;
        // Reads the EBML header and track table, skipping clusters and their video/audio data.
        // Returns null for a different container; invalid Matroska throws std::invalid_argument.
        // Sequential streams read element headers without read-ahead; size can
        // be UINT64_MAX if the HTTP response does not declare a content length.
        static std::unique_ptr<MatroskaTextExtractor> Open(std::uint64_t size, ReadAt readAt, bool prefetchHeaders = true);
        ~MatroskaTextExtractor();
        const std::vector<MatroskaTextTrack>& Tracks() const;
        // Selection resets the selected parser. Scan returns false at the end, or true after
        // processing up to the caller's element budget. Only selected subtitle data is decoded.
        bool Select(std::uint64_t trackNumber);
        bool Scan(std::size_t elementBudget, const kiln::Function<void(CuesWithTiming)>& output);
        // Read through the first future cue. Keep active merged cues or the most recent
        // replacement group, plus that future cue so the player can schedule its change.
        bool ScanThrough(std::size_t budget, std::int64_t positionUs, std::int64_t& throughUs, std::vector<CuesWithTiming>& output);
    private:
        struct Impl;
        explicit MatroskaTextExtractor(std::unique_ptr<Impl>);
        std::unique_ptr<Impl> m_Impl;
    };

}
