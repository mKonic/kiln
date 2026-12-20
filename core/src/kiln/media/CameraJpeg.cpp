#include "kiln/media/CameraJpeg.h"

#include "kiln/graphics/Exif.h"
#include "kiln/media/CameraEffect.h"
#include "kiln/media/internal/CameraAnalysisTransform.h"

#include <algorithm>
#include <stdexcept>

namespace kiln::media::detail {
    namespace {
        struct Metadata {
            std::vector<std::uint8_t> exif;
            std::vector<std::uint8_t> picture;   // the JPEG without them
        };
        Metadata SplitExif(std::span<const std::uint8_t> jpeg, bool keepPicture = true, std::size_t* exifAfterMpf = nullptr) {
            if (jpeg.size() < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) throw std::runtime_error("The picture is not a JPEG.");
            constexpr std::uint8_t kExif[]{ 'E', 'x', 'i', 'f', 0, 0 };
            Metadata out;
            if (keepPicture) out.picture.assign(jpeg.begin(), jpeg.begin() + 2);
            bool afterMpf = false;
            std::size_t at = 2;
            while (at + 4 <= jpeg.size() && jpeg[at] == 0xFF && ((jpeg[at + 1] & 0xF0) == 0xE0 || jpeg[at + 1] == 0xFE)) {
                const std::size_t end = at + 2 + (std::size_t(jpeg[at + 2]) << 8 | jpeg[at + 3]);
                if (end > jpeg.size() || end < at + 4) break;
                const auto segment = jpeg.subspan(at, end - at);
                const bool exif = segment[1] == 0xE1 && segment.size() >= 10 && std::equal(std::begin(kExif), std::end(kExif), segment.begin() + 4);
                constexpr std::uint8_t kMpf[]{'M', 'P', 'F', 0};
                afterMpf |= segment[1] == 0xe2 && segment.size() >= 8 && std::equal(std::begin(kMpf), std::end(kMpf), segment.begin() + 4);
                if (exif && afterMpf && exifAfterMpf) *exifAfterMpf += segment.size();
                if (exif || keepPicture) {
                    auto& into = exif ? out.exif : out.picture;
                    into.insert(into.end(), segment.begin(), segment.end());
                }
                at = end;
            }
            if (keepPicture) out.picture.insert(out.picture.end(), jpeg.begin() + std::ptrdiff_t(at), jpeg.end());
            return out;
        }
    }

    namespace {
        void SizeExif(std::span<std::uint8_t> tiff, ui::IntSize size) {
            if (tiff.size() < 8 || !((tiff[0] == 'I' && tiff[1] == 'I') || (tiff[0] == 'M' && tiff[1] == 'M'))) return;
            const bool little = tiff[0] == 'I';
            auto read = [&](std::size_t pos, unsigned n) -> std::uint32_t {
                std::uint32_t word = 0;
                for (unsigned i = 0; i < n; ++i) word = (word << 8) | tiff[pos + (little ? n - i - 1 : i)];
                return word;
            };
            auto write = [&](std::size_t pos, unsigned n, std::uint32_t word) {
                for (unsigned i = 0; i < n; ++i) tiff[pos + (little ? i : n - i - 1)] = std::uint8_t(word >> (i * 8));
            };
            if (read(2, 2) != 42) return;
            std::size_t exifSubIfd = 0;
            auto update = [&](std::size_t pos, bool primary) {
                if (pos < 8 || pos > tiff.size() - 2) return;
                const auto count = read(pos, 2);
                if (count > (tiff.size() - pos - 2) / 12) return;
                for (std::size_t i = 0; i < count; ++i) {
                    const auto entry = pos + 2 + i * 12;
                    const auto tag = read(entry, 2), type = read(entry + 2, 2);
                    if (read(entry + 4, 4) != 1) continue;
                    if (primary && tag == 0x8769 && type == 4) exifSubIfd = read(entry + 8, 4);
                    const int dimension = tag == 0x0100 || tag == 0xa002 ? size.width
                        : tag == 0x0101 || tag == 0xa003 ? size.height : 0;
                    if (dimension > 0 && (type == 4 || (type == 3 && dimension <= 65535)))
                        write(entry + 8, type == 4 ? 4 : 2, std::uint32_t(dimension));
                }
                const auto next = pos + 2 + std::size_t(count) * 12;
                if (primary && tiff.size() - next >= 4) write(next, 4, 0); // thumbnail IFD describes the old view
            };
            update(read(4, 4), true);
            update(exifSubIfd, false);
        }
    }

    namespace {
        std::optional<ui::IntSize> JpegRasterSize(std::span<const std::uint8_t> bytes) {
            if (bytes.size() < 2 || bytes[0] != 0xff || bytes[1] != 0xd8) return std::nullopt;
            for (std::size_t at = 2; at < bytes.size();) {
                if (bytes[at++] != 0xff) return std::nullopt;
                while (at < bytes.size() && bytes[at] == 0xff) ++at;
                if (bytes.size() - at < 3) break;
                const auto marker = bytes[at++];
                if (marker == 0xda || marker == 0xd9 || marker == 0) break;
                if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) continue;
                const auto length = (std::size_t(bytes[at]) << 8) | bytes[at + 1];
                if (length < 2 || length > bytes.size() - at) break;
                if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) {
                    if (length < 8) break;
                    const ui::IntSize size{int(bytes[at + 5]) * 256 + bytes[at + 6], int(bytes[at + 3]) * 256 + bytes[at + 4]};
                    if (size.width > 0 && size.height > 0) return size;
                    break;
                }
                at += length;
            }
            return std::nullopt;
        }

        std::optional<CameraJpegViewPort> MapJpegCrop(std::span<const std::uint8_t> jpeg, ui::IntRect crop,
                ui::IntSize sensor, ui::IntSize actual, int requestedRotation) {
            const auto exif = gfx::FindExifOrientation(jpeg);
            const auto quarter = AnalysisQuarterTurn(requestedRotation);
            if (quarter < 0) return std::nullopt;
            const auto matches = [&](int angle) {
                return actual == (angle % 180 == 0 ? sensor : ui::IntSize{sensor.height, sensor.width});
            };
            int remaining = exif ? exif->rotationDegrees : quarter;
            // When the tag is present, its orientation is the transform after the HAL's baked
            // rotation. Geometry also catches inconsistent OEM tags; never invent a crop for it.
            int baked = AnalysisQuarterTurn(quarter - remaining);
            if (!exif && !matches(baked) && matches(quarter)) { baked = quarter; remaining = 0; }
            if (!matches(baked)) return std::nullopt;
            crop = RotateAnalysisCrop(crop, sensor, baked);
            if (crop.Empty() || crop.left < 0 || crop.top < 0 || crop.right > actual.width || crop.bottom > actual.height)
                return std::nullopt;
            return CameraJpegViewPort{crop, remaining};
        }
    }

    std::optional<ui::IntSize> CameraJpegRasterSize(std::span<const std::uint8_t> jpeg) { return JpegRasterSize(jpeg); }

    std::optional<CameraJpegViewPort> MapCameraJpegViewPort(std::span<const std::uint8_t> jpeg, ui::IntRect crop,
            ui::IntSize sensor, int requestedRotation) {
        if (const auto raster = JpegRasterSize(jpeg)) return MapJpegCrop(jpeg, crop, sensor, *raster, requestedRotation);
        return std::nullopt;
    }

    std::optional<int> CameraSavedJpegOrientation(std::span<const std::uint8_t> jpeg, ui::IntSize sensor,
            int rotation, bool horizontal, bool vertical) {
        auto orientation = gfx::FindExifOrientation(jpeg);
        if (!orientation) {
            if (const auto mapped = MapCameraJpegViewPort(jpeg, {0,0,sensor.width,sensor.height}, sensor, rotation))
                orientation = gfx::ExifOrientation{false, mapped->rotationDegrees};
        }
        if (!orientation) return std::nullopt;
        auto o = *orientation;
        if (horizontal) { o.flipped = !o.flipped; o.rotationDegrees = (360 - o.rotationDegrees) % 360; }
        if (vertical) { o.flipped = !o.flipped; o.rotationDegrees = (540 - o.rotationDegrees) % 360; }
        for (int tag = 1; tag <= 8; ++tag)
            if (gfx::OrientationFromTag(tag) == o) return tag;
        return std::nullopt;
    }

    namespace {
        // MP-entry offsets are TIFF-relative. Prepending EXIF moves the TIFF base and the
        // auxiliary JPEGs together; removing EXIF after MPF also changes their relative offsets.
        bool ResizeMpfForExif(std::span<std::uint8_t> jpeg, std::int64_t primaryDelta, std::size_t removedAfterMpf) {
            constexpr std::uint8_t magic[]{'M', 'P', 'F', 0};
            for (std::size_t at = 2; jpeg.size() - at >= 4 && jpeg[at] == 0xff;) {
                const auto marker = jpeg[at + 1];
                if (marker == 0xda || marker == 0xd9) break;
                const auto length = (std::size_t(jpeg[at + 2]) << 8) | jpeg[at + 3];
                if (length < 2 || length > jpeg.size() - at - 2) break;
                if (marker != 0xe2 || length < 14 || !std::equal(std::begin(magic), std::end(magic), jpeg.begin() + at + 4)) {
                    at += length + 2;
                    continue;
                }
                const auto base = at + 8;
                const auto tiff = jpeg.subspan(base, length - 6);
                const bool little = tiff[0] == 'I' && tiff[1] == 'I';
                if (!little && !(tiff[0] == 'M' && tiff[1] == 'M')) return false;
                const auto read = [&](std::size_t pos, unsigned n) {
                    std::uint32_t v = 0;
                    for (unsigned i = 0; i < n; ++i) v = (v << 8) | tiff[pos + (little ? n-i-1 : i)];
                    return v;
                };
                if (read(2,2) != 42) return false;
                const std::size_t dir = read(4,4);
                if (dir < 8 || dir > tiff.size() - 2) return false;
                const auto count = read(dir,2);
                if (count > (tiff.size() - dir - 2) / 12) return false;
                for (std::size_t i = 0; i < count; ++i) {
                    const auto tag = dir + 2 + 12 * i;
                    if (read(tag,2) != 0xb002) continue;
                    const std::size_t bytes = read(tag + 4,4), entries = read(tag + 8,4);
                    if (read(tag + 2,2) != 7 || bytes < 32 || bytes % 16 != 0 ||
                        entries < 8 || entries > tiff.size() || bytes > tiff.size() - entries) return false;
                    const std::size_t primary = read(entries + 4,4);
                    const auto newPrimary = std::int64_t(primary) + primaryDelta;
                    if (read(entries + 8,4) != 0 || primary < base || newPrimary <= 0 || newPrimary > UINT32_MAX) return false;
                    const auto write = [&](std::size_t pos, std::uint32_t word) {
                        for (unsigned j = 0; j < 4; ++j) tiff[pos + (little ? j : 3-j)] = std::uint8_t(word >> (8*j));
                    };
                    for (std::size_t entry = entries + 16; entry < entries + bytes; entry += 16) {
                        const std::size_t offset = read(entry + 8,4), size = read(entry + 4,4);
                        if (offset <= removedAfterMpf || offset > jpeg.size() - base || size < 2 ||
                            size > jpeg.size() - base - offset || primary > base + offset ||
                            jpeg[base + offset] != 0xff || jpeg[base + offset + 1] != 0xd8) return false;
                        write(entry + 8, std::uint32_t(offset - removedAfterMpf));
                    }
                    write(entries + 4, std::uint32_t(newPrimary));
                    return true;
                }
                return false;
            }
            return false;
        }

        void MoveCroppedExif(std::vector<std::uint8_t> exif, std::vector<std::uint8_t>& encoded, ui::IntSize size) {
            if (encoded.size() < 2 || encoded[0] != 0xff || encoded[1] != 0xd8)
                throw std::runtime_error("The JPEG viewport could not encode its picture.");
            for (std::size_t at = 0; at + 10 <= exif.size();) {
                const std::size_t length = (std::size_t(exif[at + 2]) << 8) | exif[at + 3];
                if (length < 8 || length > exif.size() - at - 2) break;
                SizeExif(std::span(exif).subspan(at + 10, length - 8), size);
                at += length + 2;
            }
            encoded.insert(encoded.begin() + 2, exif.begin(), exif.end());
        }
    }

    std::vector<std::uint8_t> FinishCroppedCameraJpeg(std::span<const std::uint8_t> source,
            std::vector<std::uint8_t> encoded, ui::IntSize size, bool retainGainMap) {
        if (JpegRasterSize(encoded) != size)
            throw std::runtime_error("The cropped JPEG was encoded at a different size.");
        auto exif = SplitExif(source, false).exif;
        std::size_t lateExif = 0;
        const auto oldExifSize = exif.empty() ? 0u : SplitExif(encoded, false, &lateExif).exif.size();
        if (retainGainMap && !ResizeMpfForExif(encoded, std::int64_t(exif.size()) - std::int64_t(oldExifSize), lateExif))
            throw std::runtime_error("The cropped JPEG did not retain a usable gain map.");
        if (!exif.empty()) {
            if (oldExifSize) encoded = SplitExif(encoded).picture;
            MoveCroppedExif(std::move(exif), encoded, size);
        }
        return encoded;
    }

    std::vector<std::uint8_t> ReplaceCameraJpegExif(std::vector<std::uint8_t> original,
            std::span<const std::uint8_t> rewritten, bool gainMap) {
        auto exif = SplitExif(rewritten, false).exif;
        if (exif.empty()) throw std::runtime_error("The rewritten JPEG has no EXIF metadata.");
        std::size_t lateExif = 0;
        const auto oldExifSize = SplitExif(original, false, &lateExif).exif.size();
        if (gainMap && !ResizeMpfForExif(original, std::int64_t(exif.size()) - std::int64_t(oldExifSize), lateExif))
            throw std::runtime_error("The saved JPEG did not retain a usable gain map.");
        if (oldExifSize) original = SplitExif(original).picture;
        original.insert(original.begin() + 2, exif.begin(), exif.end());
        return original;
    }

    std::vector<std::uint8_t> CropCameraJpeg(std::span<const std::uint8_t> jpeg, ui::IntRect crop, ui::IntSize sensor,
            int rotation, const kiln::Function<std::vector<std::uint8_t>(const gfx::ImageBitmap&)>& encode) {
        auto parts = SplitExif(jpeg);
        const auto image = gfx::ImageBitmap::Decode(parts.picture);
        if (!image) throw std::runtime_error("The JPEG viewport could not decode its picture.");
        const ui::IntSize actual{image.Width(), image.Height()};
        const auto mapped = MapJpegCrop(jpeg, crop, sensor, actual, rotation);
        if (!mapped) throw std::runtime_error("The JPEG geometry did not match the viewport's captured buffer.");
        crop = mapped->crop;
        std::vector<std::uint8_t> pixels(std::size_t(crop.Width()) * crop.Height() * 4);
        for (int y = 0; y < crop.Height(); ++y)
            std::copy_n(image.Pixels() + (std::size_t(crop.top + y) * actual.width + crop.left) * 4,
                        std::size_t(crop.Width()) * 4, pixels.data() + std::size_t(y) * crop.Width() * 4);
        const auto cropped = gfx::ImageBitmap::FromPixels(crop.Width(), crop.Height(), pixels, true);
        auto encoded = encode ? encode(cropped) : std::vector<std::uint8_t>{};
        MoveCroppedExif(std::move(parts.exif), encoded, crop.GetSize());
        return encoded;
    }

    std::vector<std::uint8_t> ProcessJpeg(std::span<const std::uint8_t> jpeg, ImageProcessor& processor, int rotationDegrees,
                                          const kiln::Function<std::vector<std::uint8_t>(const gfx::ImageBitmap&)>& encode) {
        // Decoded without its EXIF data, whose orientation a decoder would otherwise apply.
        const auto parts = SplitExif(jpeg);
        const auto image = gfx::ImageBitmap::Decode(parts.picture);
        if (!image) throw std::runtime_error("The picture cannot be decoded.");
        const auto processed = processor.Process(image, rotationDegrees);
        if (!processed) throw std::runtime_error("The effect returned no picture.");
        auto out = encode ? encode(processed) : std::vector<std::uint8_t>{};
        if (out.size() < 2) throw std::runtime_error("The processed picture cannot be encoded.");
        out.insert(out.begin() + 2, parts.exif.begin(), parts.exif.end());
        return out;
    }
}
