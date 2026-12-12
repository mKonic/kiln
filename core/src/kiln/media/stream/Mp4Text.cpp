#include "kiln/media/stream/Mp4Text.h"

#include "kiln/media/Ttml.h"
#include "kiln/media/Tx3g.h"
#include "kiln/media/Webvtt.h"
#include "kiln/media/stream/StreamUtil.h"

#include <algorithm>
#include <bit>
#include <map>
#include <memory>
#include <stdexcept>
#include <utility>

namespace kiln::media::stream {

    namespace {
        using Bytes = std::span<const std::uint8_t>;
        using Wide = __int128_t;

        class Reader {
        public:
            explicit Reader(Bytes bytes) : m_Bytes(bytes) {}
            Bytes Take(std::size_t count) {
                if (count > m_Bytes.size()) throw std::invalid_argument("truncated MP4 box");
                const auto bytes = m_Bytes.first(count);
                m_Bytes = m_Bytes.subspan(count);
                return bytes;
            }
            std::uint32_t U32() {
                const auto b = Take(4);
                return (std::uint32_t(b[0]) << 24) | (std::uint32_t(b[1]) << 16) | (std::uint32_t(b[2]) << 8) | b[3];
            }
            std::int32_t I32() { return std::bit_cast<std::int32_t>(U32()); }
            std::uint64_t U64() { const auto hi = U32(); return (std::uint64_t(hi) << 32) | U32(); }
            std::size_t Left() const { return m_Bytes.size(); }
        private:
            Bytes m_Bytes;
        };

        struct Box {
            std::string_view type;
            Bytes body;
            std::size_t position, headerSize;
        };
        std::vector<Box> Boxes(Bytes bytes) {
            std::vector<Box> result;
            for (std::size_t pos = 0; bytes.size() - pos >= 8;) {
                Reader r(bytes.subspan(pos));
                std::uint64_t size = r.U32();
                const auto typeBytes = r.Take(4);
                if (size == 1) size = r.U64();
                else if (size == 0) size = bytes.size() - pos;
                const std::size_t header = bytes.size() - pos - r.Left();
                if (size < header || size > bytes.size() - pos) throw std::invalid_argument("invalid MP4 box boundary");
                result.push_back({ std::string_view(reinterpret_cast<const char*>(typeBytes.data()), 4),
                                   bytes.subspan(pos + header, std::size_t(size) - header), pos, header });
                pos += std::size_t(size);
            }
            return result;
        }
        Bytes Child(Bytes parent, std::string_view type) {
            for (const auto& box : Boxes(parent)) if (box.type == type) return box.body;
            return {};
        }
        std::int64_t CheckedTime(Wide value) {
            if (value <= kTimeUnset || value > INT64_MAX) throw std::invalid_argument("MP4 timestamp out of range");
            return static_cast<std::int64_t>(value);
        }

        enum class Codec { Unknown, Wvtt, Stpp, Ttml, Tx3g };
        struct Entry {
            Codec codec = Codec::Unknown;
            std::vector<std::vector<std::uint8_t>> init;
        };
        struct Defaults {
            std::uint32_t description = 1, duration = 0, size = 0;
        };
        struct Track {
            std::uint32_t id = 0, timescale = 0;
            std::int64_t editOffset = 0;
            Defaults defaults;
            std::vector<Entry> entries;
        };

        bool Matches(Codec codec, std::string_view mime) {
            using namespace MimeTypes;
            switch (codec) {
                case Codec::Wvtt: return mime == APPLICATION_MP4VTT || mime == TEXT_VTT;
                case Codec::Stpp: case Codec::Ttml: return mime == APPLICATION_TTML;
                case Codec::Tx3g: return mime == "application/x-quicktime-tx3g" || mime == "text/3gpp-tt";
                default: return false;
            }
        }

        struct MediaHeader { std::uint32_t timescale; std::uint64_t duration; };
        MediaHeader ReadMediaHeader(Bytes bytes) {
            Reader r(bytes);
            const bool version1 = (r.U32() >> 24) == 1;
            r.Take(version1 ? 16 : 8);
            const auto timescale = r.U32();
            return { timescale, version1 ? r.U64() : r.U32() };
        }

        // FragmentedMp4Extractor supports a single edit covering the entire media timeline.
        std::int64_t EditOffset(Bytes list, MediaHeader media, std::uint32_t movieScale) {
            if (list.empty() || !movieScale || !media.timescale) return 0;
            Reader r(list);
            const bool version1 = (r.U32() >> 24) == 1;
            if (r.U32() != 1) return 0;
            const auto duration = version1 ? r.U64() : r.U32();
            const auto time = version1 ? std::bit_cast<std::int64_t>(r.U64()) : r.I32();
            if (time < 0 || r.U32() != 0x10000) return 0;
            return duration == 0 || Wide(duration) * media.timescale >= (Wide(media.duration) - time) * movieScale ? time : 0;
        }

        std::optional<Track> ReadTrack(Bytes movie, std::string_view mime) {
            if (movie.empty()) return std::nullopt;
            const auto mvhd = Child(movie, "mvhd");
            const auto movieScale = mvhd.empty() ? 0 : ReadMediaHeader(mvhd).timescale;
            std::map<std::uint32_t, Defaults> defaults;
            for (const auto& box : Boxes(Child(movie, "mvex"))) {
                if (box.type != "trex") continue;
                Reader r(box.body);
                r.Take(4);
                const auto id = r.U32();
                defaults[id] = { r.U32(), r.U32(), r.U32() };
            }
            for (const auto& box : Boxes(movie)) {
                if (box.type != "trak") continue;
                const auto mdia = Child(box.body, "mdia");
                const auto stsd = Child(Child(Child(mdia, "minf"), "stbl"), "stsd");
                if (stsd.size() < 8) continue;
                Track track;
                bool matched = false;
                for (const auto& sample : Boxes(stsd.subspan(8))) {
                    Entry entry;
                    if (sample.type == "wvtt") entry.codec = Codec::Wvtt;
                    else if (sample.type == "stpp") entry.codec = Codec::Stpp;
                    else if (sample.type == "TTML") entry.codec = Codec::Ttml;
                    else if (sample.type == "tx3g" && sample.body.size() >= 8) {
                        entry.codec = Codec::Tx3g;
                        entry.init.emplace_back(sample.body.begin() + 8, sample.body.end());
                    }
                    matched = matched || Matches(entry.codec, mime);
                    track.entries.push_back(std::move(entry));
                }
                if (!matched) continue;
                Reader header(Child(box.body, "tkhd"));
                const bool version1 = (header.U32() >> 24) == 1;
                header.Take(version1 ? 16 : 8);
                track.id = header.U32();
                const auto media = ReadMediaHeader(Child(mdia, "mdhd"));
                track.timescale = media.timescale;
                if (!track.id || !track.timescale) continue;
                track.editOffset = EditOffset(Child(Child(box.body, "edts"), "elst"), media, movieScale);
                if (auto it = defaults.find(track.id); it != defaults.end()) track.defaults = it->second;
                return track;
            }
            return std::nullopt;
        }

        std::unique_ptr<SubtitleParser> ParserFor(const Entry& entry) {
            switch (entry.codec) {
                case Codec::Wvtt: return std::make_unique<Mp4WebvttParser>();
                case Codec::Ttml: case Codec::Stpp: return std::make_unique<TtmlParser>();
                case Codec::Tx3g: return std::make_unique<Tx3gParser>(entry.init);
                default: return nullptr;
            }
        }

        struct Range { std::size_t from, to; };
        struct DecodeContext {
            const Track& track;
            Bytes media;
            std::vector<Range> payloads;
            std::vector<CuesWithTiming> out;
            Wide nextDecodeTime = 0;
            std::int64_t mediaOffset, timeOffsetUs;

            void Sample(SubtitleParser& parser, Bytes bytes, std::int64_t timeUs, bool absolute) {
                try {
                    if (bytes.empty()) {
                        if (parser.GetCueReplacementBehavior() == CueReplacementBehavior::Replace)
                            out.emplace_back(std::vector<Cue>{}, timeUs, kTimeUnset);
                        return;
                    }
                    parser.Parse(bytes, SubtitleOutputOptions::AllCues(), [&](CuesWithTiming cues) {
                        const auto start = cues.startTimeUs == kTimeUnset ? timeUs :
                            CheckedTime(Wide(absolute ? timeOffsetUs : timeUs) + cues.startTimeUs);
                        if (cues.durationUs != kTimeUnset) CheckedTime(Wide(start) + cues.durationUs);
                        out.emplace_back(std::move(cues.cues), start, cues.durationUs);
                    });
                } catch (const std::invalid_argument&) {
                    // One bad subtitle sample doesn't block the following samples or media.
                }
            }

            void Fragment(const Box& moof) {
                for (const auto& box : Boxes(moof.body)) {
                    if (box.type != "traf") continue;
                    const auto headers = Boxes(box.body);
                    if (std::any_of(headers.begin(), headers.end(), [](const Box& b) {
                        return b.type == "senc" || b.type == "saiz" || b.type == "saio";
                    })) continue;
                    Reader tfhd(Child(box.body, "tfhd"));
                    const auto flags = tfhd.U32();
                    if (tfhd.U32() != track.id) continue;
                    Wide base = moof.position;
                    if (flags & 1) base = Wide(tfhd.U64()) - mediaOffset;
                    auto defaults = track.defaults;
                    if (flags & 2) defaults.description = tfhd.U32();
                    if (flags & 8) defaults.duration = tfhd.U32();
                    if (flags & 0x10) defaults.size = tfhd.U32();
                    if (!defaults.description || defaults.description > track.entries.size()) continue;
                    const auto& entry = track.entries[defaults.description - 1];
                    auto parser = ParserFor(entry);
                    if (!parser) continue;
                    if (const auto tfdt = Child(box.body, "tfdt"); !tfdt.empty()) {
                        Reader time(tfdt);
                        nextDecodeTime = (time.U32() >> 24) == 1 ? time.U64() : time.U32();
                    }
                    // A following trun can omit its data offset when it follows the previous run.
                    Wide position = base;
                    bool firstRun = true;
                    for (const auto& run : headers) {
                        if (run.type != "trun") continue;
                        Reader r(run.body);
                        const auto flags = r.U32();
                        const auto count = r.U32();
                        if (flags & 1) position = base + r.I32();
                        if (flags & 4) r.Take(4);
                        if (count == 0) continue;
                        if (firstRun && !(flags & 1) && position == moof.position) {
                            const auto first = std::find_if(payloads.begin(), payloads.end(), [&](Range range) {
                                return range.from >= moof.position + moof.headerSize + moof.body.size();
                            });
                            if (first == payloads.end()) continue;
                            position = first->from;
                        }
                        firstRun = false;
                        const bool perDuration = flags & 0x100, perSize = flags & 0x200;
                        const bool perFlags = flags & 0x400, perComposition = flags & 0x800;
                        const unsigned fieldSize = 4 * (unsigned(perDuration) + perSize + perFlags + perComposition);
                        if (fieldSize && count > r.Left() / fieldSize) throw std::invalid_argument("truncated MP4 subtitle sample table");
                        for (std::uint32_t i = 0; i < count; ++i) {
                            const auto duration = perDuration ? r.U32() : defaults.duration;
                            const auto size = perSize ? r.U32() : defaults.size;
                            if (perFlags) r.Take(4);
                            // Match Media3: some recordings put signed values in v0 truns too.
                            const auto composition = perComposition ? r.I32() : 0;
                            const auto presentationUs = CheckedTime((nextDecodeTime + composition - track.editOffset) * 1'000'000 /
                                                                      track.timescale + timeOffsetUs);
                            if (position < 0 || position > media.size()) throw std::invalid_argument("invalid MP4 subtitle data offset");
                            const auto start = static_cast<std::size_t>(position);
                            if (size && std::none_of(payloads.begin(), payloads.end(), [&](Range range) {
                                return start >= range.from && start <= range.to && size <= range.to - start;
                            })) throw std::invalid_argument("MP4 subtitle sample outside mdat");
                            Sample(*parser, media.subspan(start, size), presentationUs, entry.codec == Codec::Stpp);
                            if (!fieldSize && !size) {
                                nextDecodeTime += Wide(duration) * count;
                                break;
                            }
                            position += size;
                            nextDecodeTime += duration;
                        }
                    }
                }
            }
        };
    }

    std::vector<CuesWithTiming> ParseMp4Text(Bytes init, Bytes media, std::int64_t mediaOffset,
                                           std::int64_t timeOffsetUs, std::string_view sampleMimeType) {
        const auto track = ReadTrack(Child(init.empty() ? media : init, "moov"), sampleMimeType);
        if (!track) return {};
        DecodeContext context{ .track = *track, .media = media, .mediaOffset = mediaOffset, .timeOffsetUs = timeOffsetUs };
        const auto boxes = Boxes(media);
        for (const auto& box : boxes) if (box.type == "mdat") {
            const auto start = box.position + box.headerSize;
            context.payloads.push_back({ start, start + box.body.size() });
        }
        for (const auto& box : boxes) if (box.type == "moof") context.Fragment(box);
        return std::move(context.out);
    }

}
