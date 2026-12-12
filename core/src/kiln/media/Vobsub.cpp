#include "kiln/media/Vobsub.h"

#include "kiln/media/internal/SubtitleBitmap.h"
#include "kiln/media/internal/SubtitleText.h"

#include <algorithm>
#include <charconv>
#include <stdexcept>

namespace kiln::media {

    namespace {
        using Bytes = detail::SubtitleBytes;
        using detail::BigEndianU16;
        using detail::Rgba;

        std::string_view Trim(std::string_view s) {
            while (!s.empty() && static_cast<unsigned char>(s.front()) <= ' ') s.remove_prefix(1);
            while (!s.empty() && static_cast<unsigned char>(s.back()) <= ' ') s.remove_suffix(1);
            return s;
        }

        std::uint32_t ParseColor(std::string_view s) {
            s = Trim(s);
            if (s.empty()) return 0;
            const bool negative = s.front() == '-';
            if (negative || s.front() == '+') s.remove_prefix(1);
            if (s.empty()) return 0;
            std::uint32_t n = 0;
            const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), n, 16);
            if (ec != std::errc{} || end != s.data() + s.size() || n > (negative ? 0x80000000u : 0x7fffffffu)) return 0;
            return negative ? 0u - n : n;
        }

        enum Command : std::uint8_t {
            ForceStart = 0, Start, Stop, Colors, Alpha, Area, Offsets, End = 255,
        };

        struct SubPicture {
            std::int64_t startUs = kTimeUnset, endUs = kTimeUnset;
            int left = 0, top = 0, width = 0, height = 0;
            int field0 = -1, field1 = -1;
            bool hasColors = false;
            std::array<Rgba, 4> colors{};

            void ParseCommands(Bytes data, std::span<const std::uint32_t> palette, std::int64_t timeUs) {
                while (!data.empty()) {
                    const auto command = data.front();
                    data = data.subspan(1);
                    switch (command) {
                        case ForceStart: break; // upstream ignores this unused command
                        case Start: startUs = timeUs; break;
                        case Stop: endUs = timeUs; break;
                        case Colors:
                        case Alpha: {
                            if (data.size() < 2 || (command == Alpha && !hasColors)) return;
                            const int args = BigEndianU16(data, 0);
                            data = data.subspan(2);
                            for (int i = 0; i < 4; ++i) {
                                const std::size_t nibble = (args >> (4 * i)) & 0xf;
                                if (command == Colors) {
                                    const std::uint32_t c = palette[nibble < palette.size() ? nibble : 0];
                                    colors[i] = { std::uint8_t(c >> 16), std::uint8_t(c >> 8), std::uint8_t(c), std::uint8_t(c >> 24) };
                                } else {
                                    colors[i][3] = static_cast<std::uint8_t>(nibble * 17);
                                }
                            }
                            hasColors = true;
                            break;
                        }
                        case Area:
                            if (data.size() < 6) return;
                            left = BigEndianU16(data, 0) >> 4;
                            top = BigEndianU16(data, 3) >> 4;
                            // Coordinates in the SPU are inclusive (12 bits each).
                            width = (BigEndianU16(data, 1) & 0xfff) - left + 1;
                            height = (BigEndianU16(data, 4) & 0xfff) - top + 1;
                            data = data.subspan(6);
                            break;
                        case Offsets:
                            if (data.size() < 4) return;
                            field0 = BigEndianU16(data, 0);
                            field1 = BigEndianU16(data, 2);
                            data = data.subspan(4);
                            break;
                        case End:
                        default: return;
                    }
                }
            }

            void ParseControlTable(Bytes data, std::size_t pos, std::span<const std::uint32_t> palette) {
                while (pos <= data.size() && data.size() - pos >= 4) {
                    const std::int64_t timeUs = BigEndianU16(data, pos) * 10'000;
                    const std::size_t next = BigEndianU16(data, pos + 2);
                    if (next < pos || (next > pos && next < pos + 4)) return; // not a forward link or a terminal self-link
                    const bool hasNext = next != pos && next < data.size();
                    const std::size_t end = hasNext ? next : data.size();
                    ParseCommands(data.subspan(pos + 4, end - pos - 4), palette, timeUs);
                    if (!hasNext) return;
                    pos = next;
                }
            }

            // Even and odd rows are stored separately. A run has one to four nibbles;
            // a four-nibble value below 4 fills the rest of the row with that colour.
            template<class Run>
            bool ReadField(Bytes data, int y, const Run& run) const {
                std::size_t nibble = 0;
                for (; y < height; y += 2) {
                    for (int x = 0; x < width;) {
                        int code = 0;
                        for (int test = 1; test <= 0x40 && code < test; test <<= 2) {
                            if (nibble / 2 >= data.size()) return false;
                            const int shift = (nibble % 2 == 0) ? 4 : 0;
                            code = (code << 4) | ((data[nibble / 2] >> shift) & 0xf);
                            ++nibble;
                        }
                        const int count = code < 4 ? width - x : std::min(code >> 2, width - x);
                        run(std::size_t(y) * width + x, count, code & 3);
                        x += count;
                    }
                    nibble += nibble % 2; // next row starts at a byte boundary
                }
                return true;
            }

            void AppendCue(Bytes picture, int planeWidth, int planeHeight, std::vector<Cue>& cues) const {
                if (!hasColors || width < 2 || height < 2 || field0 < 4 || field1 < 4 ||
                    std::size_t(field0) >= picture.size() || std::size_t(field1) >= picture.size()) return;
                const Bytes even = picture.subspan(field0);
                const Bytes odd = picture.subspan(field1);
                const auto validate = [](auto...) {};
                if (!ReadField(even, 0, validate) || !ReadField(odd, 1, validate)) return;
                std::vector<Rgba> rgba(std::size_t(width) * height);
                auto paint = [&](std::size_t start, int count, int index) {
                    std::fill_n(rgba.begin() + start, count, colors[index]);
                };
                ReadField(even, 0, paint);
                ReadField(odd, 1, paint);
                cues.push_back(detail::MakeBitmapCue(rgba, width, height, left, top, planeWidth, planeHeight));
            }
        };
    }

    VobsubParser::VobsubParser(const std::vector<std::vector<std::uint8_t>>& initializationData) {
        if (initializationData.empty() || initializationData.front().empty()) return;
        const auto& bytes = initializationData.front();
        const std::string_view idx(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        for (std::string_view line : detail::SplitAll(Trim(idx), '\n')) {
            if (line.ends_with('\r')) line.remove_suffix(1);
            if (line.starts_with("palette: ")) {
                m_Palette.clear();
                for (const auto& value : detail::SplitAll(line.substr(9), ',')) m_Palette.push_back(ParseColor(value));
            } else if (line.starts_with("size: ")) {
                const auto size = detail::SplitAll(Trim(line.substr(6)), 'x');
                if (size.size() != 2) continue;
                try {
                    const int width = detail::JavaParseInt(size[0]), height = detail::JavaParseInt(size[1]);
                    m_PlaneWidth = width;
                    m_PlaneHeight = height;
                } catch (const std::invalid_argument&) {
                    // A malformed IDX line does not replace a valid size.
                }
            }
        }
    }

    void VobsubParser::Parse(std::span<const std::uint8_t> data, const SubtitleOutputOptions&,
                             const kiln::Function<void(CuesWithTiming)>& output) {
        std::vector<std::uint8_t> inflated;
        if (detail::MaybeInflate(data, inflated, UINT16_MAX)) data = inflated;
        SubPicture picture;
        std::vector<Cue> cues;
        if (data.size() >= 4 && std::size_t(BigEndianU16(data, 0)) == data.size() &&
            !m_Palette.empty() && m_PlaneWidth > 0 && m_PlaneHeight > 0) {
            const std::size_t control = BigEndianU16(data, 2);
            if (control >= 4 && control < data.size()) {
                picture.ParseControlTable(data, control, m_Palette);
                picture.AppendCue(data.first(control), m_PlaneWidth, m_PlaneHeight, cues);
            }
        }
        const auto duration = picture.startUs != kTimeUnset && picture.endUs != kTimeUnset && picture.endUs > picture.startUs
            ? picture.endUs - picture.startUs : picture.endUs;
        output(CuesWithTiming(std::move(cues), picture.startUs, duration));
    }

}
