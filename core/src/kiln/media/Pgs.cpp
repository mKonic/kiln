#include "kiln/media/Pgs.h"

#include "kiln/media/internal/SubtitleBitmap.h"

#include <algorithm>
#include <optional>

namespace kiln::media {

    namespace {
        using Bytes = detail::SubtitleBytes;
        using detail::Rgba;
        using detail::BigEndianU16;

        constexpr int kPalette = 0x14, kPicture = 0x15, kIdentifier = 0x16, kEnd = 0x80;

        std::uint8_t Channel(double value) { return static_cast<std::uint8_t>(std::clamp(static_cast<int>(value), 0, 255)); }

        // The PGS escape code describes a short or long run (optional palette index), or an
        // end-of-line marker. Media3 flattens the lines, so the marker consumes no pixels.
        template<class Run>
        bool ReadRuns(Bytes data, std::size_t pixels, const Run& run) {
            for (std::size_t i = 0; i < pixels;) {
                if (data.empty()) return false;
                int index = data.front();
                data = data.subspan(1);
                std::size_t count = 1;
                if (index == 0) {
                    if (data.empty()) return false;
                    const int flags = data.front();
                    data = data.subspan(1);
                    if (flags == 0) continue;
                    count = flags & 0x3f;
                    if (flags & 0x40) {
                        if (data.empty()) return false;
                        count = (count << 8) | data.front();
                        data = data.subspan(1);
                    }
                    if (flags & 0x80) {
                        if (data.empty()) return false;
                        index = data.front();
                        data = data.subspan(1);
                    }
                }
                if (count > pixels - i) return false;
                run(i, count, index);
                i += count;
            }
            return true;
        }

        struct CueBuilder {
            std::array<Rgba, 256> colors{};
            std::vector<std::uint8_t> picture;
            std::size_t pictureLength = 0;
            int planeWidth = 0, planeHeight = 0, x = 0, y = 0;
            int width = 0, height = 0;
            bool colorsSet = false;

            void SetPalette(Bytes data) {
                if (data.size() % 5 != 2) return;
                colors.fill({});
                for (std::size_t i = 2; i < data.size(); i += 5) {
                    const int y = data[i + 1], cr = data[i + 2] - 128, cb = data[i + 3] - 128;
                    colors[data[i]] = { Channel(y + 1.40200 * cr), Channel(y - 0.34414 * cb - 0.71414 * cr),
                                        Channel(y + 1.77200 * cb), data[i + 4] };
                }
                colorsSet = true;
            }

            void AddPicture(Bytes data) {
                if (data.size() < 4) return;
                const bool first = (data[3] & 0x80) != 0;
                data = data.subspan(4); // object ID, version and sequence flags
                if (first) {
                    if (data.size() < 7) return;
                    const int length = (data[0] << 16) | BigEndianU16(data,1);
                    if (length < 4) return;
                    pictureLength = length - 4;
                    width = BigEndianU16(data,3);
                    height = BigEndianU16(data,5);
                    picture.clear();
                    data = data.subspan(7);
                }
                data = data.first(std::min(data.size(), pictureLength - picture.size()));
                picture.insert(picture.end(), data.begin(), data.end());
            }

            void SetIdentifier(Bytes data) {
                if (data.size() < 19) return;
                planeWidth = BigEndianU16(data,0);
                planeHeight = BigEndianU16(data,2);
                x = BigEndianU16(data,15);
                y = BigEndianU16(data,17);
            }

            std::optional<Cue> Build() const {
                if (!planeWidth || !planeHeight || !width || !height || !colorsSet ||
                    picture.empty() || picture.size() != pictureLength) return std::nullopt;
                const std::size_t pixels = std::size_t(width) * height;
                if (pixels > std::numeric_limits<int>::max() / sizeof(Rgba)) return std::nullopt;
                // Validate the runs before allocating the raster; a bad dimension must not
                // by itself cause a large allocation, and no run may read or write past the sample.
                if (!ReadRuns(picture, pixels, [](auto...) {})) return std::nullopt;
                std::vector<Rgba> rgba(pixels);
                ReadRuns(picture, pixels, [&](std::size_t start, std::size_t count, int index) {
                    std::fill_n(rgba.begin() + start, count, colors[index]);
                });
                return detail::MakeBitmapCue(rgba, width, height, x, y, planeWidth, planeHeight);
            }
        };
    }

    void PgsParser::Parse(std::span<const std::uint8_t> data, const SubtitleOutputOptions&,
                          const kiln::Function<void(CuesWithTiming)>& output) {
        std::vector<std::uint8_t> inflated;
        if (detail::MaybeInflate(data, inflated)) data = inflated;
        CueBuilder builder;
        std::vector<Cue> cues;
        while (data.size() >= 3) {
            const int type = data.front();
            const std::size_t length = BigEndianU16(data,1);
            data = data.subspan(3);
            if (length > data.size()) break;
            const Bytes segment = data.first(length);
            data = data.subspan(length);
            switch (type) {
                case kPalette: builder.SetPalette(segment); break;
                case kPicture: builder.AddPicture(segment); break;
                case kIdentifier: builder.SetIdentifier(segment); break;
                case kEnd:
                    if (auto cue = builder.Build()) cues.push_back(std::move(*cue));
                    builder = {};
                    break;
            }
        }
        output(CuesWithTiming(std::move(cues), kTimeUnset, kTimeUnset));
    }

}
