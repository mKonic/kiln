#pragma once

// A fragmented MP4 segment read while it downloads (FragmentedMp4Extractor.read on a growing
// input): bytes pass through as they arrive, except that a fragment's header (moof) is held until
// it is whole, so that a reader never waits inside one and its sample table can be read here.

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace kiln::media::stream {

    class Mp4SegmentFeed {
    public:
        // `init`: the initialization segment (the tracks' time scales and default samples).
        // `sourceOffset`: where the segment starts in its resource. `fragmentTrackId`: written
        // over the fragments' track ids when not 0 (Smooth Streaming's may differ from the init's).
        // `headerSize`: the size of the first fragment's header was promised to the reader (see
        // PadFragment); it is padded to that, and what comes before it is left out. 0: it was not.
        Mp4SegmentFeed(std::span<const std::uint8_t> init, std::int64_t sourceOffset, std::uint32_t fragmentTrackId = 0, std::size_t headerSize = 0);

        // The next bytes of the segment.
        void Append(std::span<const std::uint8_t> bytes);
        // The segment is over: whatever was held is let through as it is.
        void Finish();
        // The bytes ready for the reader since the last call.
        std::vector<std::uint8_t> Take();

        // Downloaded so far: where a broken download goes on.
        std::int64_t Received() const { return m_Received; }
        // The promise cannot be kept (the header is larger, or the segment starts another way):
        // nothing was passed on, and the segment has to start a piece of its own.
        bool BrokePromise() const { return m_BrokePromise; }
        // In a segment of `total` bytes: how many more bytes it passes on until its end, once it is
        // known to end with the media data that is passing through.
        std::optional<std::int64_t> RemainingData(std::int64_t total) const;
        // A whole fragment header came through.
        bool HasFragment() const { return m_FirstMoof.has_value(); }
        const std::vector<std::uint8_t>& FirstFragment() const { return *m_FirstMoof; }
        // How much media, from the segment's start, has all its samples downloaded on every track
        // (0 while unknown).
        std::int64_t LoadedDurationUs() const;

    private:
        struct Track {
            std::uint32_t timescale = 0, duration = 0, size = 0;   // trex's defaults
        };
        // A track's samples: the byte (of the segment) each ends at, and the time it ends at.
        struct Samples {
            std::vector<std::pair<std::int64_t, std::int64_t>> ends;
            std::int64_t ticks = 0;
            std::uint32_t timescale = 0;
        };
        void Drain(bool finish);
        void ReadFragment(std::int64_t at, std::span<const std::uint8_t> moof);

        const std::int64_t m_SourceOffset;
        const std::uint32_t m_FragmentTrackId;
        std::map<std::uint32_t, Track> m_Tracks;
        std::map<std::uint32_t, Samples> m_Samples;
        std::vector<std::uint8_t> m_Held, m_Ready;
        std::int64_t m_Received = 0;
        std::int64_t m_HeldAt = 0;   // where m_Held starts
        std::int64_t m_BoxEnd = 0;   // the end of the top-level box that is passing through
        bool m_InData = false;       // it is an mdat
        std::size_t m_HeaderSize;
        bool m_BrokePromise = false;
        std::optional<std::vector<std::uint8_t>> m_FirstMoof;
    };

    // The fragment header (moof) made `size` bytes with free boxes, the data it refers to moved
    // along; nullopt when it does not fit. The platform's MP4 extractor looks for the header after
    // a fragment's data before it gives out the fragment's first sample (MPEG4Source::parseChunk),
    // and its data source reads a block of 2 KB for that: with the size agreed beforehand, and
    // free space first, the block is known before the next segment is.
    std::optional<std::vector<std::uint8_t>> PadFragment(std::span<const std::uint8_t> moof, std::size_t size);
    // How many of its bytes are the same for every header of that size, and those bytes:
    // [from, from + out.size()) of them.
    inline constexpr std::size_t kFragmentLead = 8192;
    void ReadFragmentLead(std::size_t size, std::size_t from, std::span<std::uint8_t> out);

}
