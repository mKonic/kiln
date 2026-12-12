// Sample table and c608 handling based on Media3's BoxParser and Mp4Extractor.
// SPDX-License-Identifier: Apache-2.0

#include "kiln/media/stream/Mp4CaptionReader.h"

#include "kiln/media/stream/StreamUtil.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <stdexcept>

namespace kiln::media::stream {

    namespace {
        using Wide = __int128_t;
        using Bytes = std::span<const std::uint8_t>;
        constexpr std::uint32_t Tag(std::string_view s) {
            return (std::uint32_t(s[0]) << 24) | (std::uint32_t(s[1]) << 16) | (std::uint32_t(s[2]) << 8) | std::uint32_t(s[3]);
        }
        std::uint32_t Be32(Bytes bytes) {
            return (std::uint32_t(bytes[0]) << 24) | (std::uint32_t(bytes[1]) << 16) | (std::uint32_t(bytes[2]) << 8) | bytes[3];
        }
        std::uint64_t Be64(Bytes bytes) { return (std::uint64_t(Be32(bytes)) << 32) | Be32(bytes.subspan(4)); }
        std::int64_t Time(Wide value) {
            if (value <= kTimeUnset || value > INT64_MAX) throw std::invalid_argument("MP4 caption timestamp out of range");
            return std::int64_t(value);
        }
        struct Box {
            std::uint32_t type = 0;
            std::uint64_t body = 0, end = 0, start = 0;
            explicit operator bool() const { return type != 0; }
        };
        void ReadExactly(const Mp4CaptionReadAt& read, std::uint64_t pos, std::span<std::uint8_t> bytes) {
            while (!bytes.empty()) {
                const auto n = read(pos, bytes.data(), bytes.size());
                if (n == 0 || n > bytes.size()) throw std::invalid_argument("truncated MP4 read");
                pos += n;
                bytes = bytes.subspan(n);
            }
        }
        Box ReadBox(const Mp4CaptionReadAt& read, std::uint64_t pos, std::uint64_t end, bool allowEof = false) {
            std::array<std::uint8_t, 8> bytes;
            if (end < pos || end - pos < bytes.size()) throw std::invalid_argument("truncated MP4 header");
            if (allowEof) {
                const auto first = read(pos, bytes.data(), bytes.size());
                if (!first) return {};
                if (first > bytes.size()) throw std::invalid_argument("invalid MP4 source read");
                ReadExactly(read, pos + first, std::span(bytes).subspan(first));
            } else ReadExactly(read, pos, bytes);
            std::uint64_t size = Be32(bytes), header = 8;
            const auto tag = Be32(Bytes(bytes).subspan(4));
            if (size == 1) {
                if (end - pos < 16) throw std::invalid_argument("truncated MP4 extended size");
                ReadExactly(read, pos + 8, bytes);
                size = Be64(bytes);
                header = 16;
            } else if (size == 0) size = end - pos;
            if (size < header || size > end - pos) throw std::invalid_argument("invalid MP4 box boundary");
            return { tag, pos + header, pos + size, pos };
        }
        Box Child(const Mp4CaptionReadAt& read, Box parent, std::uint32_t type) {
            for (auto pos = parent.body; parent.end - pos >= 8;) {
                const auto b = ReadBox(read, pos, parent.end);
                if (b.type == type) return b;
                pos = b.end;
            }
            return {};
        }
        class Table {
        public:
            Table(const Mp4CaptionReadAt& read, Box box) : m_Read(read), m_Pos(box.body), m_End(box.end) {}
            void Skip(std::uint64_t n) {
                if (n > m_End - m_Pos) throw std::invalid_argument("truncated MP4 table");
                m_Pos += n;
            }
            std::uint8_t U8() { return Take(1)[0]; }
            std::uint16_t U16() { const auto b = Take(2); return (std::uint16_t(b[0]) << 8) | b[1]; }
            std::uint32_t U32() { return Be32(Take(4)); }
            std::int32_t I32() { return std::bit_cast<std::int32_t>(U32()); }
            std::uint64_t U64() { return Be64(Take(8)); }
            std::int64_t I64() { return std::bit_cast<std::int64_t>(U64()); }
            std::uint64_t Left() const { return m_End - m_Pos; }
        private:
            Bytes Take(std::size_t n) {
                if (n > m_End - m_Pos) throw std::invalid_argument("truncated MP4 table");
                if (m_Pos < m_CacheStart || m_Pos + n > m_CacheEnd) {
                    m_CacheStart = m_Pos;
                    m_CacheEnd = std::min(m_End - m_Pos, std::uint64_t(m_Cache.size())) + m_Pos;
                    ReadExactly(m_Read, m_Pos, std::span(m_Cache).first(m_CacheEnd - m_CacheStart));
                }
                const auto b = Bytes(m_Cache).subspan(m_Pos - m_CacheStart, n);
                m_Pos += n;
                return b;
            }
            const Mp4CaptionReadAt& m_Read;
            std::uint64_t m_Pos, m_End, m_CacheStart = 0, m_CacheEnd = 0;
            std::array<std::uint8_t, 4096> m_Cache;
        };
        struct SampleSizes {
            Table table;
            std::uint32_t fixed = 0, compact = 0, count;
            std::optional<std::uint8_t> nibble;
            SampleSizes(const Mp4CaptionReadAt& r, Box box) : table(r, box) {
                table.Skip(4);
                if (box.type == Tag("stsz")) fixed = table.U32();
                else {
                    compact = table.U32() & 0xff;
                    if (compact != 4 && compact != 8 && compact != 16) throw std::invalid_argument("invalid compact sample size");
                }
                count = table.U32();
            }
            std::uint32_t Next() {
                if (fixed) return fixed;
                if (compact == 8) return table.U8();
                if (compact == 16) return table.U16();
                if (compact != 4) return table.U32();
                if (nibble) { const auto value = *nibble; nibble.reset(); return value; }
                const auto b = table.U8();
                nibble = b & 0xf;
                return b >> 4;
            }
        };
        struct TimeRuns {
            Table table;
            std::uint32_t runs = 0, remaining = 0;
            std::int32_t value = 0;
            bool missing;
            TimeRuns(const Mp4CaptionReadAt& r, Box b) : table(r, b), missing(!b) {
                if (b) { table.Skip(4); runs = table.U32(); }
            }
            std::int32_t Next() {
                if (missing) return 0;
                while (remaining == 0) {
                    if (!runs) throw std::invalid_argument("MP4 time table ended early");
                    --runs;
                    remaining = table.U32();
                    value = table.I32(); // Media3 accepts signed offsets even in version 0.
                }
                --remaining;
                return value;
            }
        };
        struct ChunkRun { std::uint32_t first, count, description; };
        ChunkRun NextChunkRun(Table& t) { return { t.U32(), t.U32(), t.U32() }; }
        struct MediaHeader { std::uint32_t timescale; std::string language; };
        MediaHeader ReadHeader(const Mp4CaptionReadAt& read, Box box, bool mdhd) {
            Table t(read, box);
            const bool longHeader = t.U32() >> 24 == 1;
            t.Skip(longHeader ? 16 : 8);
            MediaHeader out{ .timescale = t.U32() };
            if (mdhd) {
                t.Skip(longHeader ? 8 : 4);
                const int lang = t.U16();
                for (int shift : { 10, 5, 0 }) out.language += char(0x60 + ((lang >> shift) & 31));
                if (out.language == "und" || out.language.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos)
                    out.language.clear();
                else out.language = NormalizeLanguageCode(out.language);
            }
            return out;
        }
        bool InMdat(std::span<const Box> media, std::uint64_t pos, std::uint64_t size) {
            auto i = std::upper_bound(media.begin(), media.end(), pos, [](auto offset, const Box& b) { return offset < b.body; });
            if (i == media.begin()) return false;
            --i;
            return i->end >= pos && size <= i->end - pos;
        }

        struct Edit { std::uint64_t duration; std::int64_t from; };
        std::vector<Edit> ReadEdits(const Mp4CaptionReadAt& read, Box track, std::uint32_t movieScale) {
            const auto elst = Child(read, Child(read, track, Tag("edts")), Tag("elst"));
            if (!elst || !movieScale) return {};
            Table edit(read, elst);
            const bool ver1 = edit.U32() >> 24 == 1;
            const auto count = edit.U32();
            if (count > edit.Left() / (ver1 ? 20 : 12)) throw std::invalid_argument("truncated MP4 edit list");
            std::vector<Edit> result;
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto duration = ver1 ? edit.U64() : edit.U32();
                const auto from = ver1 ? edit.I64() : edit.I32();
                if (edit.U32() != 0x10000 || from < -1) throw std::invalid_argument("unsupported MP4 edit rate");
                result.push_back({ duration, from });
            }
            return result;
        }
        bool NeedsFullTimeline(std::span<const Edit> edits, std::uint32_t movieScale, std::uint32_t mediaScale) {
            Wide end = 0;
            for (const auto& e : edits) {
                if (e.from < 0) continue;
                const Wide from = Wide(e.from) * movieScale;
                if (from < end) return true;
                end = from + Wide(e.duration) * mediaScale;
            }
            return false;
        }

        // A zero-duration single edit shifts the timeline; normal edits select and
        // concatenate ranges, with media time -1 inserting an empty span.
        std::vector<Mp4CaptionSample> ApplyEdits(std::span<const Edit> edits, std::uint32_t movieScale,
                                                 std::uint32_t mediaScale, std::vector<Mp4CaptionSample> samples) {
            std::ranges::stable_sort(samples, {}, &Mp4CaptionSample::timeUs); // still in mdhd units
            if (edits.empty() || (edits.size() == 1 && edits[0].from >= 0 && edits[0].duration == 0)) {
                const auto from = edits.empty() ? 0 : edits[0].from;
                for (auto& sample : samples) sample.timeUs = Time((Wide(sample.timeUs) - from) * 1'000'000 / mediaScale);
                return samples;
            }
            std::vector<Mp4CaptionSample> result;
            Wide onMovie = 0;
            for (auto [duration, from] : edits) {
                if (from >= 0) {
                    for (auto s = std::ranges::lower_bound(samples, from, {}, &Mp4CaptionSample::timeUs); s != samples.end(); ++s) {
                        const Wide relative = Wide(s->timeUs) - from;
                        if (relative * movieScale >= Wide(duration) * mediaScale) break;
                        auto sample = *s;
                        sample.timeUs = Time(onMovie * 1'000'000 / movieScale + relative * 1'000'000 / mediaScale);
                        result.push_back(sample);
                    }
                }
                onMovie += duration;
            }
            return result;
        }

        std::vector<Mp4CaptionSample> ReadStaticSamples(const Mp4CaptionReadAt& read, Box stbl,
                                                        const kiln::Function<bool(std::uint64_t, std::uint32_t)>& inMdat,
                                                        std::size_t descriptions, std::uint64_t length, Wide& time) {
            auto sizeBox = Child(read, stbl, Tag("stsz"));
            if (!sizeBox) sizeBox = Child(read, stbl, Tag("stz2"));
            if (!sizeBox) return {};
            SampleSizes sizes(read, sizeBox);
            if (!sizes.count) return {};
            if (sizes.count > length / 8) throw std::invalid_argument("invalid MP4 sample count");
            auto offsetBox = Child(read, stbl, Tag("stco"));
            if (!offsetBox) offsetBox = Child(read, stbl, Tag("co64"));
            const bool wideOffsets = offsetBox.type == Tag("co64");
            Table offsets(read, offsetBox);
            offsets.Skip(4);
            const auto chunkCount = offsets.U32();
            Table maps(read, Child(read, stbl, Tag("stsc")));
            maps.Skip(4);
            auto mappingCount = maps.U32();
            if (!mappingCount || !chunkCount) return {};
            auto next = NextChunkRun(maps);
            if (next.first != 1) return {};
            ChunkRun run{};
            const auto stts = Child(read, stbl, Tag("stts"));
            if (!stts) return {};
            TimeRuns durations(read, stts), composition(read, Child(read, stbl, Tag("ctts")));
            std::uint64_t consumed = 0;
            std::vector<Mp4CaptionSample> result;
            for (std::uint64_t chunk = 1; chunk <= chunkCount && consumed < sizes.count; ++chunk) {
                if (chunk == next.first) {
                    run = next;
                    if (--mappingCount) {
                        next = NextChunkRun(maps);
                        if (next.first <= chunk) throw std::invalid_argument("unordered MP4 chunk runs");
                    } else next = {};
                }
                if (run.description == 0 || run.description >= descriptions) throw std::invalid_argument("unknown MP4 description");
                auto position = wideOffsets ? offsets.U64() : offsets.U32();
                for (std::uint32_t i = 0; i < run.count && consumed < sizes.count; ++i, ++consumed) {
                    const auto size = sizes.Next();
                    const auto pts = Time(time + composition.Next());
                    time += durations.Next();
                    if (position > length || size > length - position) throw std::invalid_argument("MP4 sample outside source");
                    if (size >= 8 && inMdat(position, size)) result.push_back({ pts, position, size });
                    position += size;
                }
            }
            return result;
        }

        struct FragmentDefaults { std::uint32_t entry = 1, duration = 0, size = 0; };
        FragmentDefaults ReadFragmentDefaults(const Mp4CaptionReadAt& read, Box movie, std::uint32_t id) {
            const auto mvex = Child(read, movie, Tag("mvex"));
            for (auto pos = mvex.body; mvex.end - pos >= 8;) {
                const auto box = ReadBox(read, pos, mvex.end);
                pos = box.end;
                if (box.type != Tag("trex")) continue;
                Table t(read, box);
                t.Skip(4);
                if (t.U32() == id) return { t.U32(), t.U32(), t.U32() };
            }
            return {};
        }

        // Match FragmentedMp4Extractor's moof-relative default and explicit tfhd/trun
        // offsets. Index the clear caption runs without reading their mdat payloads.
        using SampleRange = kiln::Function<bool(std::uint64_t, std::uint64_t)>;
        using FollowingMdat = kiln::Function<std::optional<std::uint64_t>(std::uint64_t)>;
        void ReadFragmentSamples(const Mp4CaptionReadAt& read, Box moof,
                                 const SampleRange& inMdat, const FollowingMdat& followingMdat,
                                 std::uint32_t id, std::size_t descriptions, FragmentDefaults defaults, Wide& decodeTime,
                                 std::vector<Mp4CaptionSample>& samples, std::int64_t mediaOffset = 0) {
            for (auto pos = moof.body; moof.end - pos >= 8;) {
                const auto traf = ReadBox(read, pos, moof.end);
                pos = traf.end;
                if (traf.type != Tag("traf")) continue;
                const auto header = Child(read, traf, Tag("tfhd"));
                if (!header) continue;
                Table tfhd(read, header);
                const auto flags = tfhd.U32();
                if (tfhd.U32() != id) continue;
                if (Child(read, traf, Tag("senc")) || Child(read, traf, Tag("saiz")) || Child(read, traf, Tag("saio"))) continue;
                const Wide base = flags & 1 ? Wide(tfhd.U64()) - mediaOffset : moof.start;
                auto tf = defaults;
                if (flags & 2) tf.entry = tfhd.U32();
                if (flags & 8) tf.duration = tfhd.U32();
                if (flags & 0x10) tf.size = tfhd.U32();
                if (!tf.entry || tf.entry >= descriptions) continue;
                if (const auto dt = Child(read, traf, Tag("tfdt"))) {
                    Table tfdt(read, dt);
                    decodeTime = tfdt.U32() >> 24 == 1 ? tfdt.U64() : tfdt.U32();
                }
                Wide offset = base;
                bool first = true;
                for (auto runPos = traf.body; traf.end - runPos >= 8;) {
                    const auto run = ReadBox(read, runPos, traf.end);
                    runPos = run.end;
                    if (run.type != Tag("trun")) continue;
                    Table trun(read, run);
                    const auto runFlags = trun.U32();
                    const auto count = trun.U32();
                    if (runFlags & 1) offset = Wide(base) + trun.I32();
                    if (runFlags & 4) trun.Skip(4);
                    if (!count) continue;
                    if (first && !(runFlags & 1) && offset == moof.start) {
                        const auto next = followingMdat(moof.end);
                        if (!next) break;
                        offset = *next;
                    }
                    first = false;
                    const bool duration = runFlags & 0x100, size = runFlags & 0x200;
                    const bool sampleFlags = runFlags & 0x400, composition = runFlags & 0x800;
                    const std::uint32_t fields = 4 * (unsigned(duration) + size + sampleFlags + composition);
                    if (fields && count > trun.Left() / fields) throw std::invalid_argument("truncated MP4 fragment samples");
                    if (!fields && !tf.size) { decodeTime += Wide(tf.duration) * count; continue; }
                    if ((!size && tf.size) && (offset < 0 || offset > UINT64_MAX ||
                        !inMdat(std::uint64_t(offset), std::uint64_t(tf.size) * count)))
                        throw std::invalid_argument("MP4 fragment run outside mdat");
                    for (std::uint32_t i = 0; i < count; ++i) {
                        const auto delta = duration ? trun.U32() : tf.duration;
                        const auto length = size ? trun.U32() : tf.size;
                        if (sampleFlags) trun.Skip(4);
                        const auto pts = Time(decodeTime + (composition ? trun.I32() : 0));
                        if (length) {
                            if (offset < 0 || offset > UINT64_MAX || !inMdat(std::uint64_t(offset), length))
                                throw std::invalid_argument("MP4 fragment sample outside mdat");
                            if (length >= 8) samples.push_back({ pts, std::uint64_t(offset), length });
                        }
                        offset += length;
                        decodeTime += delta;
                    }
                }
            }
        }

        struct CaptionTrackBox {
            Box track, stbl;
            MediaHeader header;
            std::uint32_t id;
            std::size_t descriptions;
        };
        std::optional<CaptionTrackBox> ReadTrackBox(const Mp4CaptionReadAt& read, Box track) {
            const auto mdia = Child(read, track, Tag("mdia"));
            const auto stbl = Child(read, Child(read, mdia, Tag("minf")), Tag("stbl"));
            const auto stsd = Child(read, stbl, Tag("stsd"));
            if (!stsd || stsd.end - stsd.body < 8) return {};
            Table descriptions(read, stsd);
            descriptions.Skip(4);
            const auto count = descriptions.U32();
            if (!count || count > (stsd.end - stsd.body - 8) / 16) return {};
            auto pos = stsd.body + 8;
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto entry = ReadBox(read, pos, stsd.end);
                pos = entry.end;
                if (entry.type != Tag("c608") || entry.end - entry.body < 8) return {};
                Table header(read, entry);
                header.Skip(6);
                if (header.U16() != 1) return {}; // Only self-contained sample descriptions.
            }
            if (pos != stsd.end) return {};
            auto header = ReadHeader(read, Child(read, mdia, Tag("mdhd")), true);
            if (!header.timescale) return {};
            Table tkhd(read, Child(read, track, Tag("tkhd")));
            const bool ver1 = tkhd.U32() >> 24 == 1;
            tkhd.Skip(ver1 ? 16 : 8);
            const auto id = tkhd.U32();
            if (!id) return {};
            return CaptionTrackBox{ track, stbl, std::move(header), id, std::size_t(count) + 1 };
        }
        std::vector<CaptionTrackBox> ReadCaptionTrackBoxes(const Mp4CaptionReadAt& read, Box movie) {
            std::vector<CaptionTrackBox> result;
            for (auto pos = movie.body; movie.end - pos >= 8;) {
                const auto box = ReadBox(read, pos, movie.end);
                pos = box.end;
                if (box.type != Tag("trak")) continue;
                try {
                    if (auto track = ReadTrackBox(read, box)) result.push_back(std::move(*track));
                } catch (const std::invalid_argument&) {
                    // An invalid track does not prevent discovery of other caption tracks.
                }
            }
            return result;
        }

        struct MediaBoxes {
            const Mp4CaptionReadAt& read;
            std::uint64_t length, next = 0;
            std::vector<Box> media, fragments;

            bool Advance() {
                if (length - next < 8) return false;
                const auto box = ReadBox(read, next, length, length == UINT64_MAX);
                if (!box) { next = length; return false; }
                next = box.end;
                if (box.type == Tag("mdat")) media.push_back(box);
                else if (box.type == Tag("moof")) fragments.push_back(box);
                return true;
            }
            bool Contains(std::uint64_t at, std::uint64_t size) {
                // For ordinary fast-start MP4, the first mdat header proves the
                // range. Do not skip the entire file just to inspect its tail.
                while (next <= at && Advance()) {}
                return InMdat(media, at, size);
            }
            std::optional<std::uint64_t> Following(std::uint64_t at) {
                for (;;) {
                    const auto nextMedia = std::lower_bound(media.begin(), media.end(), at,
                        [](const Box& box, auto start) { return box.body < start; });
                    if (nextMedia != media.end()) return nextMedia->body;
                    if (!Advance()) return {};
                }
            }
        };

        Mp4CaptionTrack FormatTrack(const CaptionTrackBox& track) {
            Mp4CaptionTrack result;
            result.format.id = std::to_string(track.id);
            result.format.sampleMimeType = MimeTypes::APPLICATION_MP4CEA608;
            result.format.containerMimeType = MimeTypes::VIDEO_MP4;
            result.format.language = track.header.language;
            result.format.cueReplacementBehavior = CueReplacementBehavior::Replace;
            result.trackBoxTypeOffset = track.track.start + 4;
            return result;
        }
        std::optional<Mp4CaptionTrack> ReadTrack(const Mp4CaptionReadAt& read, const CaptionTrackBox& track, Box movie,
                                                 MediaBoxes& boxes, bool fragmented, std::uint32_t movieScale) {
            Wide time = 0;
            auto samples = ReadStaticSamples(read, track.stbl, [&](auto at, auto size) { return boxes.Contains(at, size); },
                                             track.descriptions, boxes.length, time);
            if (fragmented || samples.empty()) {
                while (boxes.Advance()) {}
                const auto defaults = ReadFragmentDefaults(read, movie, track.id);
                for (auto fragment : boxes.fragments)
                    ReadFragmentSamples(read, fragment, [&](auto at, auto n) { return boxes.Contains(at, n); },
                        [&](auto at) { return boxes.Following(at); }, track.id, track.descriptions, defaults, time, samples);
            }
            if (samples.empty()) return {};
            auto result = FormatTrack(track);
            result.samples = ApplyEdits(ReadEdits(read, track.track, movieScale), movieScale, track.header.timescale, std::move(samples));
            return result.samples.empty() ? std::nullopt : std::optional(std::move(result));
        }
    }


    std::vector<std::uint64_t> ReadMp4CaptionBoxTypes(std::uint64_t length, const Mp4CaptionReadAt& readAt) {
        std::vector<std::uint64_t> result;
        if (!readAt) return result;
        try {
            const auto movie = Child(readAt, Box{ .end = length }, Tag("moov"));
            for (const auto& track : ReadCaptionTrackBoxes(readAt, movie)) result.push_back(track.track.start + 4);
        } catch (const std::invalid_argument&) {}
        return result;
    }

    std::vector<Mp4CaptionTrack> ReadMp4CaptionTracks(std::uint64_t length, const Mp4CaptionReadAt& readAt) {
        std::vector<Mp4CaptionTrack> result;
        if (!readAt) return result;
        try {
            const auto movie = Child(readAt, Box{ .end = length }, Tag("moov"));
            const auto tracks = ReadCaptionTrackBoxes(readAt, movie);
            if (tracks.empty()) return result;
            MediaBoxes boxes{ .read = readAt, .length = length };
            const bool fragmented = bool(Child(readAt, movie, Tag("mvex")));
            const auto mvhd = Child(readAt, movie, Tag("mvhd"));
            const auto movieScale = mvhd ? ReadHeader(readAt, mvhd, false).timescale : 0;
            for (const auto& trackBox : tracks) {
                try {
                    if (auto track = ReadTrack(readAt, trackBox, movie, boxes, fragmented, movieScale))
                        result.push_back(std::move(*track));
                } catch (const std::invalid_argument&) {
                    // One malformed caption track doesn't prevent A/V or other caption tracks.
                }
            }
        } catch (const std::invalid_argument&) {}
        return result;
    }

    struct Mp4CaptionIndex::Impl {
        struct Timing {
            std::uint32_t id, mediaScale;
            std::size_t descriptions;
            FragmentDefaults defaults;
            std::vector<Edit> edits;
            Wide decodeTime = 0;
            std::int64_t through = kTimeUnset;
            std::uint64_t revision = 0;
        };
        Impl(std::uint64_t size, Mp4CaptionReadAt reader)
            : read(std::move(reader)), boxes{ .read = read, .length = size } {}
        Mp4CaptionReadAt read;
        MediaBoxes boxes;
        std::uint32_t movieScale = 0;
        std::size_t nextFragment = 0;
        bool done = false;
        std::vector<Timing> times;
        std::vector<Mp4CaptionTrack> tracks;
    };

    Mp4CaptionIndex::Mp4CaptionIndex(std::unique_ptr<Impl> impl) : m_Impl(std::move(impl)) {}
    Mp4CaptionIndex::~Mp4CaptionIndex() = default;

    std::unique_ptr<Mp4CaptionIndex> Mp4CaptionIndex::Open(std::uint64_t length, Mp4CaptionReadAt readAt) {
        if (!readAt) return {};
        auto p = std::make_unique<Impl>(length, std::move(readAt));
        try {
            const auto movie = Child(p->read, Box{ .end = length }, Tag("moov"));
            const auto boxes = ReadCaptionTrackBoxes(p->read, movie);
            if (boxes.empty()) return {};
            if (!Child(p->read, movie, Tag("mvex"))) {
                p->tracks = ReadMp4CaptionTracks(length, p->read);
                p->done = true;
            } else {
                const auto mvhd = Child(p->read, movie, Tag("mvhd"));
                p->movieScale = mvhd ? ReadHeader(p->read, mvhd, false).timescale : 0;
                for (const auto& track : boxes) {
                    try {
                        auto edits = ReadEdits(p->read, track.track, p->movieScale);
                        if (NeedsFullTimeline(edits, p->movieScale, track.header.timescale)) {
                            // Repeated or reordered edit ranges require knowing the full sample list.
                            p->tracks = ReadMp4CaptionTracks(length, p->read);
                            p->times.clear();
                            p->done = true;
                            break;
                        }
                        Impl::Timing t{ track.id, track.header.timescale, track.descriptions,
                            ReadFragmentDefaults(p->read, movie, track.id), std::move(edits) };
                        auto result = FormatTrack(track);
                        result.samples = ReadStaticSamples(p->read, track.stbl, [&](auto at, auto n) { return p->boxes.Contains(at, n); },
                                                           track.descriptions, length, t.decodeTime);
                        result.samples = ApplyEdits(t.edits, p->movieScale, t.mediaScale, std::move(result.samples));
                        if (!result.samples.empty()) t.through = result.samples.back().timeUs;
                        p->tracks.push_back(std::move(result));
                        p->times.push_back(std::move(t));
                    } catch (const std::invalid_argument&) {}
                }
                if (p->boxes.next == 0) p->boxes.next = movie.end;
            }
        } catch (const std::invalid_argument&) { return {}; }
        if (p->tracks.empty()) return {};
        return std::unique_ptr<Mp4CaptionIndex>(new Mp4CaptionIndex(std::move(p)));
    }

    const std::vector<Mp4CaptionTrack>& Mp4CaptionIndex::Tracks() const { return m_Impl->tracks; }
    bool Mp4CaptionIndex::NeedsMore(std::size_t track, std::int64_t positionUs) const {
        return !m_Impl->done && m_Impl->times[track].through <= positionUs;
    }

    std::uint64_t Mp4CaptionIndex::Revision(std::size_t track) const {
        return m_Impl->done && m_Impl->times.empty() ? 0 : m_Impl->times[track].revision;
    }

    void Mp4CaptionIndex::ReadNextFragment() {
        auto& p = *m_Impl;
        if (p.done) return;
        while (p.nextFragment >= p.boxes.fragments.size()) {
            if (!p.boxes.Advance()) { p.done = true; return; }
        }
        const auto fragment = p.boxes.fragments[p.nextFragment++];
        for (std::size_t i = 0; i < p.tracks.size(); ++i) {
            auto& t = p.times[i];
            try {
                // Keep malformed or encrypted fragments isolated from other tracks.
                auto decodeTime = t.decodeTime;
                std::vector<Mp4CaptionSample> fresh;
                ReadFragmentSamples(p.read, fragment, [&](auto at, auto n) { return p.boxes.Contains(at, n); },
                    [&](auto at) { return p.boxes.Following(at); }, t.id, t.descriptions, t.defaults, decodeTime, fresh);
                const auto end = Time(decodeTime);
                const auto priorTime = t.decodeTime;
                const auto coverage = ApplyEdits(t.edits, p.movieScale, t.mediaScale, { Mp4CaptionSample{ end, 0, 0 } });
                fresh = ApplyEdits(t.edits, p.movieScale, t.mediaScale, std::move(fresh));
                auto& samples = p.tracks[i].samples;
                const bool reordered = !samples.empty() && !fresh.empty() && samples.back().timeUs > fresh.front().timeUs;
                samples.insert(samples.end(), fresh.begin(), fresh.end());
                if (reordered) {
                    std::ranges::stable_sort(samples, {}, &Mp4CaptionSample::timeUs);
                    ++t.revision;
                }
                t.decodeTime = decodeTime;
                if (!samples.empty()) t.through = std::max(t.through, samples.back().timeUs);
                if (!coverage.empty() && decodeTime > priorTime) t.through = std::max(t.through, coverage.front().timeUs);
            } catch (const std::invalid_argument&) {}
        }
    }


    struct Mp4CaptionSegmentReader::Impl {
        struct Track {
            std::uint32_t id, scale;
            std::size_t descriptions;
            FragmentDefaults defaults;
            std::vector<Edit> edits;
            Wide time = 0;
        };
        std::uint32_t movieScale = 0;
        std::vector<Track> tracks;
        std::vector<Mp4CaptionTrack> headers;
    };

    namespace {
        Mp4CaptionReadAt ReadBuffer(Bytes source) {
            return [source](auto at, void* out, auto n) {
                if (at >= source.size()) return std::size_t(0);
                const auto size = std::min(n, source.size() - std::size_t(at));
                std::memcpy(out, source.data() + at, size);
                return size;
            };
        }
    }

    Mp4CaptionSegmentReader::Mp4CaptionSegmentReader(std::unique_ptr<Impl> impl) : m_Impl(std::move(impl)) {}
    Mp4CaptionSegmentReader::~Mp4CaptionSegmentReader() = default;

    std::unique_ptr<Mp4CaptionSegmentReader> Mp4CaptionSegmentReader::Open(std::span<const std::uint8_t> init) {
        auto p = std::make_unique<Impl>();
        const auto read = ReadBuffer(init);
        try {
            const auto movie = Child(read, Box{ .end = init.size() }, Tag("moov"));
            const auto mvhd = Child(read, movie, Tag("mvhd"));
            p->movieScale = mvhd ? ReadHeader(read, mvhd, false).timescale : 0;
            for (const auto& track : ReadCaptionTrackBoxes(read, movie)) {
                try {
                    Impl::Track t{ track.id, track.header.timescale, track.descriptions,
                        ReadFragmentDefaults(read, movie, track.id), ReadEdits(read, track.track, p->movieScale) };
                    p->tracks.push_back(std::move(t));
                    p->headers.push_back(FormatTrack(track));
                } catch (const std::invalid_argument&) {}
            }
        } catch (const std::invalid_argument&) { return {}; }
        if (p->tracks.empty()) return {};
        return std::unique_ptr<Mp4CaptionSegmentReader>(new Mp4CaptionSegmentReader(std::move(p)));
    }

    const std::vector<Mp4CaptionTrack>& Mp4CaptionSegmentReader::Headers() const { return m_Impl->headers; }

    std::vector<Mp4CaptionPacket> Mp4CaptionSegmentReader::Read(std::span<const std::uint8_t> media, std::int64_t offset,
                                                             std::int64_t timeOffsetUs) {
        const auto read = ReadBuffer(media);
        MediaBoxes boxes{ .read = read, .length = media.size() };
        std::vector<Mp4CaptionPacket> result;
        try {
            while (boxes.Advance()) {}
            for (std::size_t i = 0; i < m_Impl->tracks.size(); ++i) {
                auto& t = m_Impl->tracks[i];
                try {
                    std::vector<Mp4CaptionSample> samples;
                    auto time = t.time;
                    for (auto fragment : boxes.fragments) {
                        ReadFragmentSamples(read, fragment, [&](auto at, auto n) { return boxes.Contains(at, n); },
                            [&](auto at) { return boxes.Following(at); }, t.id, t.descriptions, t.defaults, time, samples, offset);
                    }
                    samples = ApplyEdits(t.edits, m_Impl->movieScale, t.scale, std::move(samples));
                    t.time = time;
                    for (auto sample : samples) {
                        const auto data = Mp4CaptionPairs(media.subspan(sample.fileOffset, sample.size));
                        if (!data.empty()) result.push_back({ i, Time(Wide(sample.timeUs) + timeOffsetUs), { data.begin(), data.end() } });
                    }
                } catch (const std::invalid_argument&) {}
            }
            std::ranges::stable_sort(result, {}, &Mp4CaptionPacket::timeUs);
        } catch (const std::invalid_argument&) {}
        return result;
    }

    std::span<const std::uint8_t> Mp4CaptionPairs(Bytes sample) {
        if (sample.size() < 8 || Be32(sample.subspan(4)) != Tag("cdat")) return {};
        const auto length = Be32(sample);
        if (length < 8 || length > sample.size()) return {};
        return sample.subspan(8, length - 8);
    }

}
