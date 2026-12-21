#include "kiln/media/stream/Mp4SegmentFeed.h"

#include "kiln/media/smoothstreaming/SsInitSegment.h"
#include "kiln/media/stream/StreamUtil.h"

#include <algorithm>
#include <cstring>
#include <string_view>
#include <utility>

namespace kiln::media::stream {

    namespace {
        constexpr std::int64_t kMaxFragmentHeader = 16 * 1024 * 1024;   // a larger "moof" is damage

        std::uint32_t U32(std::span<const std::uint8_t> b, std::size_t at) {
            return std::uint32_t(b[at]) << 24 | std::uint32_t(b[at + 1]) << 16 | std::uint32_t(b[at + 2]) << 8 | b[at + 3];
        }
        std::uint64_t U64(std::span<const std::uint8_t> b, std::size_t at) { return std::uint64_t(U32(b, at)) << 32 | U32(b, at + 4); }

        // The boxes directly in `data`: visit(type, body).
        template<typename F>
        void Boxes(std::span<const std::uint8_t> data, F&& visit) {
            std::size_t at = 0;
            while (at + 8 <= data.size()) {
                std::uint64_t size = U32(data, at);
                std::size_t header = 8;
                if (size == 1) {
                    if (at + 16 > data.size()) return;
                    size = U64(data, at + 8);
                    header = 16;
                } else if (size == 0) {
                    size = data.size() - at;
                }
                if (size < header || size > data.size() - at) return;
                visit(std::string_view(reinterpret_cast<const char*>(&data[at + 4]), 4), data.subspan(at + header, std::size_t(size) - header));
                at += std::size_t(size);
            }
        }
    }

    Mp4SegmentFeed::Mp4SegmentFeed(std::span<const std::uint8_t> init, std::int64_t sourceOffset, std::uint32_t fragmentTrackId, std::size_t headerSize)
        : m_SourceOffset(sourceOffset), m_FragmentTrackId(fragmentTrackId), m_HeaderSize(headerSize) {
        Boxes(init, [&](std::string_view type, std::span<const std::uint8_t> moov) {
            if (type != "moov") return;
            Boxes(moov, [&](std::string_view t, std::span<const std::uint8_t> box) {
                if (t == "trak") {
                    std::uint32_t id = 0, timescale = 0;
                    Boxes(box, [&](std::string_view b, std::span<const std::uint8_t> body) {
                        if (b == "tkhd" && body.size() >= 24) id = U32(body, body[0] == 1 ? 20 : 12);
                        if (b == "mdia")
                            Boxes(body, [&](std::string_view m, std::span<const std::uint8_t> mdhd) {
                                if (m == "mdhd" && mdhd.size() >= 24) timescale = U32(mdhd, mdhd[0] == 1 ? 20 : 12);
                            });
                    });
                    if (id) m_Tracks[id].timescale = timescale;
                } else if (t == "mvex") {
                    Boxes(box, [&](std::string_view b, std::span<const std::uint8_t> trex) {
                        if (b != "trex" || trex.size() < 24) return;
                        Track& track = m_Tracks[U32(trex, 4)];
                        track.duration = U32(trex, 12);
                        track.size = U32(trex, 16);
                    });
                }
            });
        });
    }

    void Mp4SegmentFeed::Append(std::span<const std::uint8_t> bytes) {
        m_Received += std::int64_t(bytes.size());
        if (m_BrokePromise) return;
        m_Held.insert(m_Held.end(), bytes.begin(), bytes.end());
        Drain(false);
    }

    void Mp4SegmentFeed::Finish() { Drain(true); }

    std::vector<std::uint8_t> Mp4SegmentFeed::Take() { return std::exchange(m_Ready, {}); }

    void Mp4SegmentFeed::Drain(bool finish) {
        std::size_t at = 0;
        auto pass = [&](std::int64_t n) {
            if (!m_HeaderSize || m_FirstMoof) m_Ready.insert(m_Ready.end(), m_Held.begin() + std::ptrdiff_t(at), m_Held.begin() + std::ptrdiff_t(at) + std::ptrdiff_t(n));
            at += std::size_t(n);
        };
        while (at < m_Held.size()) {
            const std::int64_t position = m_HeldAt + std::int64_t(at), left = std::int64_t(m_Held.size() - at);
            if (position < m_BoxEnd) {
                pass(std::min(left, m_BoxEnd - position));
                continue;
            }
            // A box starts here.
            if (left < 8) break;
            std::uint64_t size = U32(m_Held, at);
            if (size == 1) {
                if (left < 16) break;
                size = U64(m_Held, at + 8);
            }
            m_InData = std::memcmp(&m_Held[at + 4], "mdat", 4) == 0;
            if (m_InData && m_HeaderSize && !m_FirstMoof) m_BrokePromise = true;
            if (size < 8 || size > std::uint64_t(INT64_MAX - position)) {   // to the end (0), or not a box
                m_BoxEnd = INT64_MAX;
                size = 0;
            }
            // The platform's MP4 extractor refuses a segment index whose references do not start
            // with a stream access point (MPEG4Extractor::parseSegmentIndex), which audio segments
            // often have. A piece is never seeked within, so the index becomes a free box.
            if (std::memcmp(&m_Held[at + 4], "sidx", 4) == 0) std::memcpy(&m_Held[at + 4], "free", 4);
            if (!size) continue;
            if (std::memcmp(&m_Held[at + 4], "moof", 4) == 0 && std::int64_t(size) <= kMaxFragmentHeader) {
                if (std::uint64_t(left) < size) break;   // held until it is whole
                std::vector<std::uint8_t> moof(m_Held.begin() + std::ptrdiff_t(at), m_Held.begin() + std::ptrdiff_t(at + std::size_t(size)));
                ReadFragment(position, moof);
                if (m_FragmentTrackId) {
                    ss::SetFragmentTrackIds(moof, m_FragmentTrackId);
                    std::ranges::copy(moof, m_Held.begin() + std::ptrdiff_t(at));
                }
                if (!m_FirstMoof) {
                    if (m_HeaderSize) {
                        const auto padded = PadFragment(moof, m_HeaderSize);
                        if (!padded) {
                            m_BrokePromise = true;
                            return;
                        }
                        m_Ready = *padded;
                        at += moof.size();
                        m_BoxEnd = position + std::int64_t(size);
                        m_FirstMoof = std::move(moof);
                        continue;
                    }
                    m_FirstMoof = std::move(moof);
                }
            }
            m_BoxEnd = position + std::int64_t(size);
        }
        if (finish && m_HeaderSize && !m_FirstMoof) m_BrokePromise = true;
        if (finish && at < m_Held.size()) pass(std::int64_t(m_Held.size() - at));
        m_Held.erase(m_Held.begin(), m_Held.begin() + std::ptrdiff_t(at));
        m_HeldAt += std::int64_t(at);
    }

    // The samples of a fragment (FragmentedMp4Extractor.parseMoof): where each ends in the segment.
    void Mp4SegmentFeed::ReadFragment(std::int64_t at, std::span<const std::uint8_t> bytes) {
        Boxes(bytes, [&](std::string_view, std::span<const std::uint8_t> moof) {
            std::int64_t previousEnd = at;   // of the previous traf's data, its base without another
            Boxes(moof, [&](std::string_view t, std::span<const std::uint8_t> traf) {
                if (t != "traf") return;
                std::uint32_t id = 0;
                Track defaults;
                std::int64_t base = previousEnd, data = previousEnd;
                Boxes(traf, [&](std::string_view b, std::span<const std::uint8_t> body) {
                    if (b == "tfhd" && body.size() >= 8) {
                        const std::uint32_t flags = U32(body, 0) & 0xffffff;
                        id = U32(body, 4);
                        auto it = m_Tracks.find(m_FragmentTrackId ? m_FragmentTrackId : id);
                        if (it != m_Tracks.end()) defaults = it->second;
                        std::size_t p = 8;
                        if (flags & 0x1 && p + 8 <= body.size()) {
                            base = std::int64_t(U64(body, p)) - m_SourceOffset;
                            p += 8;
                        } else if (flags & 0x20000) {
                            base = at;
                        }
                        if (flags & 0x2) p += 4;
                        if (flags & 0x8 && p + 4 <= body.size()) {
                            defaults.duration = U32(body, p);
                            p += 4;
                        }
                        if (flags & 0x10 && p + 4 <= body.size()) defaults.size = U32(body, p);
                        data = base;
                    } else if (b == "trun" && body.size() >= 8) {
                        const std::uint32_t flags = U32(body, 0) & 0xffffff, count = U32(body, 4);
                        std::size_t p = 8;
                        if (flags & 0x1 && p + 4 <= body.size()) {
                            data = base + std::int32_t(U32(body, p));
                            p += 4;
                        }
                        if (flags & 0x4) p += 4;
                        const std::size_t fields = 4 * std::size_t(bool(flags & 0x100) + bool(flags & 0x200) + bool(flags & 0x400) + bool(flags & 0x800));
                        if (p > body.size() || (fields && count > (body.size() - p) / fields) || (!fields && std::int64_t(count) > kMaxFragmentHeader)) return;
                        Samples& samples = m_Samples[id];
                        samples.timescale = defaults.timescale;
                        for (std::uint32_t i = 0; i < count; ++i, p += fields) {
                            const std::uint32_t duration = flags & 0x100 ? U32(body, p) : defaults.duration;
                            const std::uint32_t size = flags & 0x200 ? U32(body, p + (flags & 0x100 ? 4 : 0)) : defaults.size;
                            data += size;
                            samples.ticks += duration;
                            samples.ends.emplace_back(data, samples.ticks);
                        }
                    }
                });
                previousEnd = data;
            });
        });
    }

    std::optional<std::int64_t> Mp4SegmentFeed::RemainingData(std::int64_t total) const {
        if (!m_InData || total <= 0 || m_BoxEnd != total) return std::nullopt;
        return m_BoxEnd - m_HeldAt;
    }

    void ReadFragmentLead(std::size_t size, std::size_t from, std::span<std::uint8_t> out) {
        const std::uint32_t free = std::uint32_t(kFragmentLead - 8);
        const std::uint8_t head[16] = { std::uint8_t(size >> 24), std::uint8_t(size >> 16), std::uint8_t(size >> 8), std::uint8_t(size), 'm', 'o', 'o', 'f',
                                        std::uint8_t(free >> 24), std::uint8_t(free >> 16), std::uint8_t(free >> 8), std::uint8_t(free), 'f', 'r', 'e', 'e' };
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = from + i < sizeof head ? head[from + i] : 0;
    }

    std::optional<std::vector<std::uint8_t>> PadFragment(std::span<const std::uint8_t> moof, std::size_t size) {
        constexpr std::size_t kLead = kFragmentLead - 8;   // how far the header's own boxes move
        const std::size_t length = moof.size(), end = length + kLead;
        if (length < 8 || U32(moof, 0) != length || (end != size && end + 8 > size) || size > 0x7fffffffu) return std::nullopt;
        const std::size_t shift = size - length;           // and the data
        std::vector<std::uint8_t> out(size);
        ReadFragmentLead(size, 0, std::span(out).first(kFragmentLead));
        std::ranges::copy(moof.subspan(8), out.begin() + std::ptrdiff_t(kFragmentLead));
        auto put = [&](std::size_t at, std::uint64_t v, int bytes) {
            for (int i = 0; i < bytes; ++i) out[at + std::size_t(i)] = std::uint8_t(v >> (8 * (bytes - 1 - i)));
        };
        if (end < size) {
            put(end, size - end, 4);
            std::memcpy(&out[end + 4], "free", 4);
        }
        bool fits = true;
        Boxes(moof.subspan(8), [&](std::string_view t, std::span<const std::uint8_t> traf) {
            if (t != "traf") return;
            bool relative = true, placed = false;
            Boxes(traf, [&](std::string_view b, std::span<const std::uint8_t> body) {
                const std::size_t at = std::size_t(body.data() - moof.data()) + kLead;
                if (body.size() < 8) return;
                const std::uint32_t flags = U32(body, 0) & 0xffffff;
                if (b == "tfhd") {
                    relative = !(flags & 0x1);   // offsets in the file, not from this box
                } else if (b == "trun" && relative) {
                    if (flags & 0x1 && body.size() >= 12) put(at + 8, U32(body, 8) + std::uint32_t(shift), 4);
                    else if (!placed) fits = false;   // the data would start in the header
                    placed = true;
                } else if (b == "saio" && relative) {
                    const bool wide = body[0] == 1;
                    std::size_t p = 4 + (flags & 0x1 ? 8 : 0);
                    if (p + 4 > body.size()) return;
                    const std::uint32_t count = U32(body, p);
                    p += 4;
                    for (std::uint32_t i = 0; i < count && p + (wide ? 8 : 4) <= body.size(); ++i, p += wide ? 8 : 4) {
                        const std::uint64_t offset = wide ? U64(body, p) : U32(body, p);
                        put(at + p, offset + (offset >= length ? shift : kLead), wide ? 8 : 4);   // in the data, or in the header (senc)
                    }
                }
            });
        });
        if (!fits) return std::nullopt;
        return out;
    }

    std::int64_t Mp4SegmentFeed::LoadedDurationUs() const {
        std::int64_t loaded = INT64_MAX;
        for (const auto& [id, samples] : m_Samples) {
            if (!samples.timescale) return 0;
            // The samples are in the order of their bytes.
            const auto next = std::upper_bound(samples.ends.begin(), samples.ends.end(), m_Received, [](std::int64_t at, const auto& end) { return at < end.first; });
            const std::int64_t ticks = next == samples.ends.begin() ? 0 : std::prev(next)->second;
            loaded = std::min(loaded, ScaleLargeTimestamp(ticks, 1'000'000, samples.timescale));
        }
        return loaded == INT64_MAX ? 0 : loaded;
    }

}
