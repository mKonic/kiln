#include "kiln/media/internal/SubtitleBitmap.h"

#include <algorithm>
#include <zlib.h>

namespace kiln::media::detail {

    bool MaybeInflate(SubtitleBytes input, std::vector<std::uint8_t>& output, std::size_t maxBytes) {
        if (input.empty() || input.front() != 0x78 || input.size() > std::numeric_limits<uInt>::max()) return false;
        struct Inflater {
            z_stream stream{};
            bool ready = inflateInit(&stream) == Z_OK;
            ~Inflater() { if (ready) inflateEnd(&stream); }
        } inflater;
        if (!inflater.ready) return false;
        auto& z = inflater.stream;
        z.next_in = const_cast<Bytef*>(input.data()); // zlib does not write the input
        z.avail_in = static_cast<uInt>(input.size());
        std::array<std::uint8_t, 8192> chunk;
        output.clear();
        for (;;) {
            z.next_out = chunk.data();
            z.avail_out = chunk.size();
            const int result = inflate(&z, Z_NO_FLUSH);
            if (result != Z_OK && result != Z_STREAM_END) return false;
            const std::size_t written = chunk.size() - z.avail_out;
            if (written > maxBytes - output.size()) return false;
            output.insert(output.end(), chunk.begin(), chunk.begin() + written);
            if (result == Z_STREAM_END) return true;
        }
    }

    Rgba YCrCbToRgba(int y, int cr, int cb, std::uint8_t alpha) {
        const auto channel = [](double v) { return static_cast<std::uint8_t>(std::clamp(static_cast<int>(v), 0, 255)); };
        cr -= 128;
        cb -= 128;
        return { channel(y + 1.40200 * cr), channel(y - 0.34414 * cb - 0.71414 * cr),
                 channel(y + 1.77200 * cb), alpha };
    }

    Cue MakeBitmapCue(std::span<const Rgba> rgba, int width, int height, int x, int y, int planeWidth, int planeHeight,
                      bool premultiplied) {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(rgba.data());
        Cue cue;
        cue.bitmap = gfx::ImageBitmap::FromPixels(width, height, { bytes, rgba.size_bytes() }, premultiplied);
        cue.position = float(x) / planeWidth;
        cue.positionAnchor = Cue::kAnchorTypeStart;
        cue.line = float(y) / planeHeight;
        cue.lineType = Cue::kLineTypeFraction;
        cue.lineAnchor = Cue::kAnchorTypeStart;
        cue.size = float(width) / planeWidth;
        cue.bitmapHeight = float(height) / planeHeight;
        return cue;
    }

}
