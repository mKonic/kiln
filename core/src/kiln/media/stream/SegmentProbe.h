#pragma once

// What the segment loader reads from segment bytes itself: the PTS Android's MPEG-TS extractor
// counts its timestamps from, a packed audio segment's ID3 PRIV timestamp (HlsMediaChunk), the
// ID3 tags to drop before such a segment reaches the platform's ADTS / MP3 extractor, and an MP4
// segment index (FragmentedMp4Extractor.parseSidx, ChunkIndex) or a WebM file's Cues.

#include "kiln/media/stream/StreamUtil.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kiln::media::stream {

    // The 33-bit PTS ATSParser (without TS_TIMESTAMPS_ARE_ABSOLUTE) makes its timestamps relative
    // to: the first PES with a PTS, among the program's streams that have a queue, to complete
    // (a PES completes when the next one of its stream starts). nullopt when the bytes hold none.
    std::optional<std::int64_t> FirstTsTimestampBase(std::span<const std::uint8_t> ts);

    // "com.apple.streaming.transportStreamTimestamp": the 33-bit PTS of a packed audio segment's
    // first sample, from the ID3 tag at its start (kTimeUnset when absent).
    inline constexpr const char* PRIV_TIMESTAMP_FRAME_OWNER = "com.apple.streaming.transportStreamTimestamp";
    std::int64_t PeekId3PrivTimestamp(std::span<const std::uint8_t> data);
    // The bytes of the ID3v2 tags at the start of the data (0 when there are none).
    std::size_t Id3TagsLength(std::span<const std::uint8_t> data);

    // ChunkIndex: an MP4 file's fragments, from its sidx box.
    struct ChunkIndex {
        std::vector<int> sizes;
        std::vector<std::int64_t> offsets, durationsUs, timesUs;
        int Length() const { return int(sizes.size()); }
        std::int64_t DurationUs() const { return sizes.empty() ? 0 : durationsUs.back() + timesUs.back(); }
        // The chunk containing timeUs (the first for a time before it, the last after the end).
        int GetChunkIndex(std::int64_t timeUs) const;
    };
    // The first sidx box among the top-level boxes of the data, which begins at inputPosition in
    // its file. nullopt when there is none; throws ParserException for an indirect reference.
    std::optional<ChunkIndex> ParseSidx(std::span<const std::uint8_t> data, std::int64_t inputPosition);

    // A WebM file's clusters, from its Cues (MatroskaExtractor's MatroskaSeekMap): the cue points of
    // its first video track, or else its first track. header is the file from its start through
    // Tracks; index holds the Cues element, and may be the same bytes. nullopt when there are none.
    std::optional<ChunkIndex> ParseCues(std::span<const std::uint8_t> header, std::span<const std::uint8_t> index);

    // An audio or video track of a Matroska file whose frames are encrypted (a ContentEncryption),
    // each starting with a prefix that ParseWebmFrame reads.
    struct MatroskaProtectedTrack {
        std::uint64_t number = 0;
        bool video = false;
        std::array<std::uint8_t, 16> keyId{};
        std::size_t encodingsOffset = 0;   // of the ContentEncodings element's id in the file
    };
    // From the file's start; nullopt when that is not Matroska, or ends before the end of Tracks.
    std::optional<std::vector<MatroskaProtectedTrack>> ReadMatroskaProtectedTracks(std::span<const std::uint8_t> header);
    // ContentEncodings' id, and one without a meaning, of the same length: a reader that is given
    // it takes the track for a clear one and returns its frames as they are in the file. Android's
    // extractor reads the prefix itself otherwise, and AMediaExtractor_getSampleCryptoInfo crashes
    // on the clear frames of such a track, for which there is no IV.
    inline constexpr std::array<std::uint8_t, 2> kMatroskaMaskedEncodings{ 0x6d, 0x81 };

    // A frame of an encrypted WebM track: the signal byte, IV and partitions in front of its data.
    struct WebmFrame {
        bool encrypted = false;
        std::array<std::uint8_t, 16> iv{};
        std::size_t dataOffset = 0;
        std::vector<std::size_t> clearSizes, encryptedSizes;   // of the data, in turn
    };
    // nullopt when the frame is malformed.
    std::optional<WebmFrame> ParseWebmFrame(std::span<const std::uint8_t> frame);

    // The first fragment's decode time in microseconds (its traf's tfdt, in the timescale of that
    // track's mdhd in the initialization segment), or nullopt. What media3's fragmented MP4
    // extractor timestamps an HLS chunk by; the platform's extractor ignores tfdt.
    std::optional<std::int64_t> FirstFragmentDecodeTimeUs(std::span<const std::uint8_t> init, std::span<const std::uint8_t> segment);

    // AES-128-CBC decryption with PKCS#7 padding removed (Aes128DataSource's
    // "AES/CBC/PKCS7Padding"). Throws ParserException for a key or IV that is not 16 bytes, data
    // that is not whole blocks, or bad padding.
    std::vector<std::uint8_t> Aes128CbcDecrypt(std::span<const std::uint8_t> key, std::span<const std::uint8_t> iv, std::span<const std::uint8_t> data);
    // A segment's IV string (hex, with or without "0x"; the parser puts the media sequence number
    // there when the key has none) as 16 bytes (HlsMediaChunk.getEncryptionIvArray).
    std::vector<std::uint8_t> HlsEncryptionIv(const std::string& iv);

}
