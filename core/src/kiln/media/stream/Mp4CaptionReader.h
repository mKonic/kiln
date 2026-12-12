#pragma once

#include "kiln/media/TrackSelection.h"

#include <kiln/Function.h>

#include <memory>
#include <span>

namespace kiln::media::stream {

    using Mp4CaptionReadAt = kiln::Function<std::size_t(std::uint64_t offset, void* data, std::size_t length)>;
    struct Mp4CaptionSample {
        std::int64_t timeUs;
        std::uint64_t fileOffset;
        std::uint32_t size;
    };
    struct Mp4CaptionTrack {
        Format format;
        std::vector<Mp4CaptionSample> samples;
        std::uint64_t trackBoxTypeOffset = 0;   // position of the 'trak' type, not its size
    };

    // Type-field offsets of self-contained, c608-only tracks. Reads only up to
    // the movie metadata, so a native A/V extractor can open without indexing
    // every later fragment first.
    std::vector<std::uint64_t> ReadMp4CaptionBoxTypes(std::uint64_t length, const Mp4CaptionReadAt& readAt);

    // QuickTime c608 tracks from a seekable MP4/MOV, including fragmented files.
    // Reads metadata and sample tables, not audio/video or caption payloads.
    // Pass UINT64_MAX for an HTTP response without a declared length.
    std::vector<Mp4CaptionTrack> ReadMp4CaptionTracks(std::uint64_t length, const Mp4CaptionReadAt& readAt);

    // Offset-based caption index for a growing progressive fragment stream.
    // Tracks are stable after Open. Only their sample vectors grow. All reads
    // are synchronous; remote playback drives the index on its caption worker.
    class Mp4CaptionIndex {
    public:
        static std::unique_ptr<Mp4CaptionIndex> Open(std::uint64_t length, Mp4CaptionReadAt readAt);
        ~Mp4CaptionIndex();
        const std::vector<Mp4CaptionTrack>& Tracks() const;
        bool NeedsMore(std::size_t track, std::int64_t positionUs) const;
        std::uint64_t Revision(std::size_t track) const;
        void ReadNextFragment();

    private:
        struct Impl;
        explicit Mp4CaptionIndex(std::unique_ptr<Impl> impl);
        std::unique_ptr<Impl> m_Impl;
    };

    // Media3's c608/cdat transformation. Returns the two-byte (field-one) CEA-608 pairs.
    std::span<const std::uint8_t> Mp4CaptionPairs(std::span<const std::uint8_t> sample);

}
