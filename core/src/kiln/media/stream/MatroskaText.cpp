#include "kiln/media/stream/MatroskaText.h"

#include "kiln/media/Dvb.h"
#include "kiln/media/Pgs.h"
#include "kiln/media/Ssa.h"
#include "kiln/media/Subrip.h"
#include "kiln/media/Vobsub.h"
#include "kiln/media/Webvtt.h"
#include "kiln/media/stream/StreamUtil.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <stdexcept>

namespace kiln::media::stream {

    namespace {
        using Bytes = std::span<const std::uint8_t>;
        using ByteVector = std::vector<std::uint8_t>;
        using Wide = __int128_t;

        constexpr std::uint32_t kDocType = 0x4282, kSegment = 0x18538067;
        constexpr std::uint32_t kInfo = 0x1549a966, kTracks = 0x1654ae6b, kCluster = 0x1f43b675, kSeekHead = 0x114d9b74;
        constexpr std::uint32_t kTimeScale = 0x2ad7b1, kClusterTime = 0xe7, kSimpleBlock = 0xa3, kBlockGroup = 0xa0;
        constexpr std::uint32_t kBlock = 0xa1, kBlockDuration = 0x9b, kTrackEntry = 0xae;

        bool LevelOne(std::uint32_t id) {
            return id == kCluster || id == kInfo || id == kTracks || id == kSeekHead || id == 0x1c53bb6b ||
                   id == 0x1043a770 || id == 0x1941a469 || id == 0x1254c367;
        }

        struct Vint { std::uint64_t value; std::size_t length; };
        Vint ReadVint(Bytes data, bool mask, std::size_t maxLength = 8) {
            if (data.empty() || !data.front()) throw std::invalid_argument("invalid EBML varint");
            const unsigned marker = 0x80u >> std::countl_zero(data.front());
            const auto length = std::size_t(std::countl_zero(data.front())) + 1;
            if (length > maxLength || length > data.size()) throw std::invalid_argument("truncated EBML varint");
            std::uint64_t result = mask ? (data.front() & (marker - 1)) : data.front();
            for (std::size_t i = 1; i < length; ++i) result = (result << 8) | data[i];
            return { result, length };
        }

        struct Element {
            std::uint32_t id;
            std::uint64_t begin, end;
            bool unknown = false;
            std::uint64_t Size() const { return end - begin; }
        };

        // A small window amortizes header reads near one another, but does not scan past the
        // end of a large video block merely to find its next element. Payload reads are exact.
        class Input {
        public:
            Input(std::uint64_t size, MatroskaTextExtractor::ReadAt readAt, bool prefetchHeaders)
                : m_Size(size), m_ReadAt(std::move(readAt)), m_PrefetchHeaders(prefetchHeaders) {}
            std::uint64_t Size() const { return m_Size; }
            void Read(std::uint64_t at, std::span<std::uint8_t> dest) {
                if (at > m_Size || dest.size() > m_Size - at) throw std::invalid_argument("truncated EBML payload");
                while (!dest.empty()) {
                    const auto n = m_ReadAt(at, dest);
                    if (!n || n > dest.size()) throw std::invalid_argument("can't read Matroska source");
                    at += n;
                    dest = dest.subspan(n);
                }
            }
            Bytes Header(std::uint64_t at, std::size_t n) {
                if (at > m_Size || n > m_Size - at) throw std::invalid_argument("truncated EBML header");
                if (at < m_WindowStart || at - m_WindowStart > m_WindowSize || n > m_WindowSize - (at - m_WindowStart)) {
                    const auto count = m_PrefetchHeaders ? std::min<std::uint64_t>(m_Window.size(), m_Size - at) : n;
                    m_WindowSize = 0;
                    Read(at, std::span(m_Window).first(count));
                    m_WindowStart = at;
                    m_WindowSize = count;
                }
                return Bytes(m_Window).subspan(std::size_t(at - m_WindowStart), n);
            }
            Element ReadElement(std::uint64_t at, std::uint64_t end) {
                auto n = std::min<std::uint64_t>(12, end - at);
                if (!m_PrefetchHeaders) {
                    if (!n) throw std::invalid_argument("truncated EBML element");
                    const auto idLen = std::uint64_t(1 + std::countl_zero(Header(at, 1).front()));
                    if (idLen > 4 || idLen >= n) throw std::invalid_argument("invalid EBML element ID");
                    const auto sizeLen = std::uint64_t(1 + std::countl_zero(Header(at + idLen, 1).front()));
                    if (sizeLen > 8 || sizeLen > n - idLen) throw std::invalid_argument("invalid EBML element size");
                    n = idLen + sizeLen;
                }
                const auto header = Header(at, n);
                const auto id = ReadVint(header, false, 4);
                const auto bytes = ReadVint(header.subspan(id.length), true);
                const auto begin = at + id.length + bytes.length;
                if (bytes.value == (std::uint64_t(1) << (7 * bytes.length)) - 1)
                    return { std::uint32_t(id.value), begin, end, true };
                if (bytes.value > end - begin) throw std::invalid_argument("invalid EBML element length");
                return { std::uint32_t(id.value), begin, begin + bytes.value };
            }
            std::uint64_t UInt(Element e) {
                if (e.Size() > 8) throw std::invalid_argument("invalid EBML integer size");
                std::uint64_t value = 0;
                for (auto b : Header(e.begin, std::size_t(e.Size()))) value = value << 8 | b;
                return value;
            }
            ByteVector Binary(Element e) {
                ByteVector bytes(static_cast<std::size_t>(e.Size()));
                Read(e.begin, bytes);
                return bytes;
            }
            std::string String(Element e) {
                auto bytes = Binary(e);
                while (!bytes.empty() && bytes.back() == 0) bytes.pop_back();
                return { bytes.begin(), bytes.end() };
            }
        private:
            std::uint64_t m_Size;
            MatroskaTextExtractor::ReadAt m_ReadAt;
            const bool m_PrefetchHeaders;
            std::array<std::uint8_t, 4096> m_Window;
            std::uint64_t m_WindowStart = 0;
            std::size_t m_WindowSize = 0;
        };

        template<class Visit>
        void Children(Input& in, Element outer, const Visit& visit) {
            for (auto pos = outer.begin; pos < outer.end;) {
                const auto e = in.ReadElement(pos, outer.end);
                if (e.unknown) throw std::invalid_argument("unknown size for Matroska child element");
                visit(e);
                pos = e.end;
            }
        }

        std::int64_t ScaleTime(Wide ticks, std::uint64_t scale) {
            if (ticks > INT64_MAX || ticks < INT64_MIN || scale > INT64_MAX) throw std::invalid_argument("invalid Matroska timestamp");
            const auto time = ticks * scale / 1000;
            if (time > INT64_MAX || time <= kTimeUnset) throw std::invalid_argument("Matroska timestamp out of range");
            return static_cast<std::int64_t>(time);
        }

        // Media3 supplies the parser a per-sample document with relative times when the source
        // block is text (bitmap samples instead use container timing directly).
        std::string Timecode(std::int64_t us, char separator, int digits) {
            const auto hours = us / 3'600'000'000LL;
            const auto minutes = (us / 60'000'000) % 60;
            const auto seconds = (us / 1'000'000) % 60;
            const auto fraction = (us % 1'000'000) / (digits == 2 ? 10'000 : 1000);
            std::array<char, 64> buffer{};
            std::snprintf(buffer.data(), buffer.size(), "%0*lld:%02lld:%02lld%c%0*lld", digits == 2 ? 1 : 2,
                static_cast<long long>(hours), static_cast<long long>(minutes), static_cast<long long>(seconds),
                separator, digits, static_cast<long long>(fraction));
            return buffer.data();
        }

        enum class Codec { Unknown, Srt, Ssa, Vtt, Pgs, Vobsub, Dvb };
        struct CodecInfo { Codec codec = Codec::Unknown; std::uint64_t defaultNs = 0; ByteVector strippedHeader; };

        std::unique_ptr<SubtitleParser> MakeParser(const MatroskaTextTrack& track, Codec codec) {
            switch (codec) {
                case Codec::Srt: return std::make_unique<SubripParser>();
                case Codec::Ssa: return std::make_unique<SsaParser>(track.format.initializationData);
                case Codec::Vtt: return std::make_unique<WebvttParser>();
                case Codec::Pgs: return std::make_unique<PgsParser>();
                case Codec::Vobsub: return std::make_unique<VobsubParser>(track.format.initializationData);
                case Codec::Dvb: return std::make_unique<DvbParser>(track.format.initializationData);
                default: return nullptr;
            }
        }

        bool TextContents(Codec codec) { return codec == Codec::Srt || codec == Codec::Ssa || codec == Codec::Vtt; }
        std::string TextPrefix(Codec codec, std::int64_t duration) {
            if (codec == Codec::Srt) return "1\n00:00:00,000 --> " + Timecode(duration, ',', 3) + "\n";
            if (codec == Codec::Ssa) return "Dialogue: 0:00:00:00," + Timecode(duration, ':', 2) + ",";
            return "WEBVTT\n\n00:00:00.000 --> " + Timecode(duration, '.', 3) + "\n";
        }
    }

    struct MatroskaTextExtractor::Impl {
        Input input;
        std::vector<MatroskaTextTrack> tracks;
        std::vector<CodecInfo> codecs;
        std::uint64_t scale = 1'000'000, segmentEnd = 0, clusterStart = 0;
        std::uint64_t cursor = 0, clusterEnd = 0, clusterTime = 0;
        bool unknownCluster = false;
        std::size_t selected = 0;
        std::unique_ptr<SubtitleParser> parser;

        void ReadTrack(Element entry) {
            std::uint64_t trackType = 0;
            std::optional<Element> privateData, encodings;
            std::string codecId, language = "eng";
            MatroskaTextTrack track;
            CodecInfo info;
            bool defaultTrack = true, forced = false, enabled = true;
            Children(input, entry, [&](Element child) {
                switch (child.id) {
                    case 0xd7: track.number = input.UInt(child); break;
                    case 0x83: trackType = input.UInt(child); break;
                    case 0x88: defaultTrack = input.UInt(child) == 1; break;
                    case 0x55aa: forced = input.UInt(child) == 1; break;
                    case 0xb9: enabled = input.UInt(child) == 1; break;
                    case 0x23e383: info.defaultNs = input.UInt(child); break;
                    case 0x86: codecId = input.String(child); break;
                    case 0x63a2: privateData = child; break;
                    case 0x22b59c: language = input.String(child); break;
                    case 0x536e: track.format.label = input.String(child); break;
                    case 0x6d80: encodings = child; break;
                }
            });
            if (trackType != 17 || !track.number) return;
            using namespace MimeTypes;
            track.format.id = std::to_string(track.number);
            if (language != "und") track.format.language = NormalizeLanguageCode(language);
            track.format.containerMimeType = "video/x-matroska";
            track.format.selectionFlags = (defaultTrack ? kSelectionFlagDefault : 0) | (forced ? kSelectionFlagForced : 0);
            track.format.roleFlags = kRoleFlagSubtitle;
            auto set = [&](Codec codec, const char* mime, CueReplacementBehavior mode = CueReplacementBehavior::Merge) {
                info.codec = codec;
                track.format.sampleMimeType = mime;
                track.format.cueReplacementBehavior = mode;
                track.supported = enabled;
            };
            if (codecId == "S_TEXT/UTF8") set(Codec::Srt, APPLICATION_SUBRIP);
            else if (codecId == "S_TEXT/ASS" || codecId == "S_TEXT/SSA") set(Codec::Ssa, "text/x-ssa");
            else if (codecId == "S_TEXT/WEBVTT" || codecId == "D_WEBVTT/SUBTITLES") set(Codec::Vtt, TEXT_VTT);
            else if (codecId == "S_HDMV/PGS") set(Codec::Pgs, APPLICATION_PGS, CueReplacementBehavior::Replace);
            else if (codecId == "S_VOBSUB") set(Codec::Vobsub, APPLICATION_VOBSUB, CueReplacementBehavior::Replace);
            else if (codecId == "S_DVBSUB") set(Codec::Dvb, APPLICATION_DVBSUBS, CueReplacementBehavior::Replace);
            else track.format.codecs = std::move(codecId);
            if (info.codec == Codec::Ssa || info.codec == Codec::Dvb || info.codec == Codec::Vobsub) {
                if (!privateData || privateData->Size() == 0 || (info.codec == Codec::Dvb && privateData->Size() < 4)) track.supported = false;
                else {
                    if (info.codec == Codec::Ssa) {
                        constexpr std::string_view format = "Format: Start, End, ReadOrder, Layer, Style, Name, MarginL, MarginR, MarginV, Effect, Text";
                        track.format.initializationData.emplace_back(format.begin(), format.end());
                    }
                    auto data = input.Binary(*privateData);
                    if (info.codec == Codec::Dvb) data.resize(4);
                    track.format.initializationData.push_back(std::move(data));
                }
            }
            if (encodings) {
                // Media3 restores header-stripped blocks (algorithm 3). A missing CompAlgo
                // defaults to zlib; PGS and VobSub already inflate those samples themselves.
                // Protected and other encoded subtitle tracks are listed but not decoded.
                int count = 0;
                Children(input, *encodings, [&](Element encoding) {
                    if (encoding.id != 0x6240) return;
                    ++count;
                    bool compressionSupported = false;
                    Children(input, encoding, [&](Element field) {
                        if (field.id == 0x5035 || (field.id == 0x5031 && input.UInt(field) != 0) ||
                            (field.id == 0x5032 && input.UInt(field) != 1)) track.supported = false;
                        if (field.id == 0x5034) {
                            std::uint64_t algorithm = 0;
                            std::optional<Element> settings;
                            Children(input, field, [&](Element compression) {
                                if (compression.id == 0x4254) algorithm = input.UInt(compression);
                                else if (compression.id == 0x4255) settings = compression;
                            });
                            compressionSupported = algorithm == 3 || (algorithm == 0 && (info.codec == Codec::Pgs || info.codec == Codec::Vobsub));
                            if (algorithm == 3 && settings) info.strippedHeader = input.Binary(*settings);
                        }
                    });
                    if (!compressionSupported) track.supported = false;
                });
                if (count != 1) track.supported = false;
            }
            tracks.push_back(std::move(track));
            codecs.push_back(std::move(info));
        }

        bool ReadHeader() {
            if (input.Size() < 5) return false;
            const auto magic = input.Header(0, 4);
            constexpr std::array<std::uint8_t, 4> signature{ 0x1a, 0x45, 0xdf, 0xa3 };
            if (!std::ranges::equal(magic, signature)) return false;
            const auto ebml = input.ReadElement(0, input.Size());
            if (ebml.unknown) return false;
            bool isMatroska = false;
            Children(input, ebml, [&](Element field) {
                if (field.id == kDocType) {
                    const auto name = input.String(field);
                    isMatroska = name == "matroska" || name == "webm";
                }
            });
            if (!isMatroska) return false;
            std::optional<Element> segment;
            for (auto pos = ebml.end; pos < input.Size();) {
                auto box = input.ReadElement(pos, input.Size());
                if (box.id == kSegment) { segment = box; break; }
                pos = box.end;
            }
            if (!segment) return false;
            segmentEnd = segment->end;
            clusterStart = segmentEnd;
            bool readInfo = false, readTracks = false;
            auto metadata = [&](Element e) {
                if (e.id == kInfo && !readInfo) {
                    Children(input, e, [&](Element child) {
                        if (child.id == kTimeScale) scale = input.UInt(child);
                    });
                    readInfo = true;
                }
                if (e.id == kTracks && !readTracks) {
                    Children(input, e, [&](Element child) { if (child.id == kTrackEntry) ReadTrack(child); });
                    readTracks = true;
                }
            };
            for (auto pos = segment->begin; pos < segmentEnd;) {
                const auto e = input.ReadElement(pos, segmentEnd);
                metadata(e);
                if (e.id == kSeekHead) Children(input, e, [&](Element seek) {
                    if (seek.id != 0x4dbb) return;
                    std::uint64_t id = 0;
                    std::optional<std::uint64_t> offset;
                    Children(input, seek, [&](Element field) {
                        if (field.id == 0x53ab) id = input.UInt(field);
                        else if (field.id == 0x53ac) offset = input.UInt(field);
                    });
                    if (offset && *offset < segment->Size() && (id == kInfo || id == kTracks)) {
                        const auto referenced = input.ReadElement(segment->begin + *offset, segmentEnd);
                        if (referenced.id == id) metadata(referenced);
                    }
                });
                if (e.id == kCluster) {
                    clusterStart = std::min(clusterStart, pos);
                    if ((readInfo && readTracks) || e.unknown) break;
                }
                pos = e.end;
            }
            if (!scale) throw std::invalid_argument("zero Matroska timestamp scale");
            return true;
        }

        void Sample(Bytes frame, std::int64_t time, std::int64_t duration, const kiln::Function<void(CuesWithTiming)>& output) {
            const auto& codec = codecs[selected];
            if (TextContents(codec.codec) && (duration == kTimeUnset || duration <= 0)) return;
            ByteVector buffer;
            if (TextContents(codec.codec)) {
                const auto prefix = TextPrefix(codec.codec, duration);
                buffer.insert(buffer.end(), prefix.begin(), prefix.end());
            }
            if (!buffer.empty() || !codec.strippedHeader.empty()) {
                buffer.insert(buffer.end(), codec.strippedHeader.begin(), codec.strippedHeader.end());
                buffer.insert(buffer.end(), frame.begin(), frame.end());
                frame = buffer;
            }
            if (TextContents(codec.codec)) frame = frame.first(std::size_t(std::find(frame.begin(), frame.end(), 0) - frame.begin()));
            parser->Parse(frame, SubtitleOutputOptions::AllCues(), [&](CuesWithTiming cues) {
                const Wide start = Wide(time) + (cues.startTimeUs == kTimeUnset ? 0 : cues.startTimeUs);
                const Wide end = start + (cues.durationUs == kTimeUnset ? 0 : cues.durationUs);
                if (start <= kTimeUnset || start > INT64_MAX || end <= kTimeUnset || end > INT64_MAX) return;
                output(CuesWithTiming(std::move(cues.cues), std::int64_t(start), cues.durationUs));
            });
        }

        void ReadBlock(Element block, std::int64_t duration, const kiln::Function<void(CuesWithTiming)>& output) {
            const auto number = ReadVint(input.Header(block.begin, std::min<std::uint64_t>(8, block.Size())), true);
            if (number.value != tracks[selected].number) return; // Do not read video or audio samples.
            const auto data = input.Binary(block);
            Bytes frame = Bytes(data).subspan(number.length);
            if (frame.size() < 3) return;
            const auto relative = std::bit_cast<std::int16_t>(std::uint16_t((frame[0] << 8) | frame[1]));
            const auto time = ScaleTime(Wide(clusterTime) + relative, scale);
            const int lacing = (frame[2] & 6) >> 1;
            frame = frame.subspan(3);
            if (!lacing) { Sample(frame, time, duration, output); return; }
            if (frame.empty() || TextContents(codecs[selected].codec)) return;
            const std::size_t count = std::size_t(frame.front()) + 1;
            frame = frame.subspan(1);
            std::array<std::size_t, 256> sizes{};
            if (lacing == 2) {
                if (frame.size() % count != 0) return;
                std::fill_n(sizes.begin(), count, frame.size() / count);
            } else {
                std::size_t total = 0;
                for (std::size_t i = 0; i + 1 < count; ++i) {
                    if (lacing == 1) {
                        for (;;) {
                            if (frame.empty()) return;
                            const auto b = frame.front();
                            frame = frame.subspan(1);
                            sizes[i] += b;
                            if (b != 255) break;
                        }
                    } else {
                        const auto n = ReadVint(frame, true);
                        frame = frame.subspan(n.length);
                        const Wide value = i == 0 ? n.value : Wide(sizes[i - 1]) + n.value - ((Wide(1) << (7 * n.length - 1)) - 1);
                        if (value < 0 || value > frame.size()) return;
                        sizes[i] = std::size_t(value);
                    }
                    if (total > frame.size() || sizes[i] > frame.size() - total) return;
                    total += sizes[i];
                }
                sizes[count - 1] = frame.size() - total;
            }
            for (std::size_t i = 0; i < count; ++i) {
                const Wide sampleTime = Wide(time) + Wide(i) * codecs[selected].defaultNs / 1000;
                if (sampleTime > INT64_MAX) return;
                Sample(frame.first(sizes[i]), std::int64_t(sampleTime), kTimeUnset, output);
                frame = frame.subspan(sizes[i]);
            }
        }

        bool Scan(std::size_t budget, const kiln::Function<void(CuesWithTiming)>& output) {
            while (budget-- && cursor < segmentEnd) {
                if (clusterEnd <= cursor) {
                    const auto e = input.ReadElement(cursor, segmentEnd);
                    if (e.id != kCluster) { cursor = e.end; continue; }
                    cursor = e.begin;
                    clusterEnd = e.end;
                    unknownCluster = e.unknown;
                    clusterTime = 0;
                    continue;
                }
                const auto e = input.ReadElement(cursor, clusterEnd);
                if (unknownCluster && LevelOne(e.id)) { clusterEnd = cursor; continue; }
                cursor = e.end;
                if (e.id == kClusterTime) clusterTime = input.UInt(e);
                else if (e.id == kSimpleBlock || e.id == kBlockGroup) {
                    try {
                        if (e.id == kSimpleBlock) ReadBlock(e, kTimeUnset, output);
                        else {
                            std::optional<Element> block;
                            std::int64_t duration = kTimeUnset;
                            Children(input, e, [&](Element child) {
                                if (child.id == kBlock) block = child;
                                else if (child.id == kBlockDuration) duration = ScaleTime(input.UInt(child), scale);
                            });
                            if (block) ReadBlock(*block, duration, output);
                        }
                    } catch (const std::invalid_argument&) {
                        // One malformed subtitle block does not prevent reading the following one.
                    }
                }
            }
            return cursor < segmentEnd;
        }
    };

    MatroskaTextExtractor::MatroskaTextExtractor(std::unique_ptr<Impl> impl) : m_Impl(std::move(impl)) {}
    MatroskaTextExtractor::~MatroskaTextExtractor() = default;

    std::unique_ptr<MatroskaTextExtractor> MatroskaTextExtractor::Open(std::uint64_t size, ReadAt readAt, bool prefetchHeaders) {
        auto impl = std::make_unique<Impl>(Impl{ .input = Input(size, std::move(readAt), prefetchHeaders) });
        if (!impl->ReadHeader()) return nullptr;
        return std::unique_ptr<MatroskaTextExtractor>(new MatroskaTextExtractor(std::move(impl)));
    }

    const std::vector<MatroskaTextTrack>& MatroskaTextExtractor::Tracks() const { return m_Impl->tracks; }

    bool MatroskaTextExtractor::Select(std::uint64_t number) {
        m_Impl->parser.reset();
        for (std::size_t i = 0; i < m_Impl->tracks.size(); ++i) {
            const auto& track = m_Impl->tracks[i];
            if (track.number != number || !track.supported) continue;
            m_Impl->selected = i;
            m_Impl->cursor = m_Impl->clusterStart;
            m_Impl->clusterEnd = 0;
            m_Impl->parser = MakeParser(track, m_Impl->codecs[i].codec);
            return bool(m_Impl->parser);
        }
        return false;
    }

    bool MatroskaTextExtractor::Scan(std::size_t budget, const kiln::Function<void(CuesWithTiming)>& output) {
        return m_Impl->parser && m_Impl->Scan(budget, output);
    }

    bool MatroskaTextExtractor::ScanThrough(std::size_t budget, std::int64_t now, std::int64_t& through,
                                            std::vector<CuesWithTiming>& output) {
        if (!m_Impl->parser) return false;
        const bool replacement = m_Impl->tracks[m_Impl->selected].format.cueReplacementBehavior == CueReplacementBehavior::Replace;
        const auto collect = [&](CuesWithTiming cue) {
            through = std::max(through, cue.startTimeUs);
            if (replacement && cue.startTimeUs <= now && !output.empty() && output.back().startTimeUs <= cue.startTimeUs)
                output.back() = std::move(cue);
            else if (replacement || cue.endTimeUs > now)
                output.push_back(std::move(cue));
        };
        for (std::size_t i = 0; i < budget && through <= now; ++i)
            if (!m_Impl->Scan(1, collect)) return false;
        return true;
    }

}
