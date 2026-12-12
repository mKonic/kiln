#include "kiln/media/Dvb.h"

#include "kiln/media/internal/SubtitleBitmap.h"

#include <algorithm>
#include <map>
#include <stdexcept>

namespace kiln::media {

    namespace {
        using Bytes = detail::SubtitleBytes;
        using detail::BigEndianU16;
        using detail::Rgba;

        constexpr int kPage = 0x10, kRegion = 0x11, kClut = 0x12, kObject = 0x13, kDisplay = 0x14;
        constexpr int kNormalPage = 0;
        constexpr int kDepth4 = 2, kDepth8 = 3;

        // Each segment (and each object's field) has its own limit. A malformed segment
        // cannot take bytes from the next one or replace a previously valid definition.
        class Bits {
        public:
            explicit Bits(Bytes bytes) : m_Bytes(bytes) {}
            bool Empty() const { return m_Pos == m_Bytes.size() * 8; }
            int Read(unsigned n) {
                Need(n);
                int value = 0;
                while (n) {
                    const unsigned available = 8 - (m_Pos % 8);
                    const unsigned take = std::min(n, available);
                    value = (value << take) | ((m_Bytes[m_Pos / 8] >> (available - take)) & ((1 << take) - 1));
                    m_Pos += take;
                    n -= take;
                }
                return value;
            }
            void Skip(std::size_t n) { Need(n); m_Pos += n; }
            void Align() { Skip((8 - (m_Pos % 8)) % 8); }
            Bytes TakeBytes(std::size_t n) {
                const auto start = m_Pos / 8;
                Skip(n * 8);
                return m_Bytes.subspan(start, n);
            }
        private:
            void Need(std::size_t n) const {
                if (n > m_Bytes.size() * 8 - m_Pos) throw std::out_of_range("incomplete DVB subtitle segment");
            }
            Bytes m_Bytes;
            std::size_t m_Pos = 0;
        };

        struct Position { int x, y; };
        struct Page {
            int version, state;
            std::map<int, Position> regions;
        };
        struct Region {
            int id, width, height, depth, clut;
            int fill2, fill4, fill8;
            bool fill;
            std::map<int, Position> objects;
        };
        struct Display {
            // These are the maximum addresses, one less than the bitmap dimensions.
            int width = 719, height = 575;
            int xMin = 0, xMax = 719, yMin = 0, yMax = 575;
        };
        struct Clut {
            std::array<Rgba, 4> two;
            std::array<Rgba, 16> four;
            std::array<Rgba, 256> eight;
            std::span<const Rgba> Colors(int depth) const {
                if (depth == kDepth8) return eight;
                if (depth == kDepth4) return four;
                return two;
            }
        };
        struct Object {
            int id;
            bool nonModifying;
            std::vector<std::uint8_t> top, bottom;
        };

        std::uint8_t Mul255(int color, int alpha) { return static_cast<std::uint8_t>((color * alpha + 127) / 255); }
        Rgba Premultiply(Rgba color) {
            for (int i = 0; i < 3; ++i) color[i] = Mul255(color[i], color[3]);
            return color;
        }

        Clut DefaultClut() {
            Clut clut{};
            clut.two = { Rgba{ 0, 0, 0, 0 }, Rgba{ 255, 255, 255, 255 }, Rgba{ 0, 0, 0, 255 }, Rgba{ 127, 127, 127, 255 } };
            for (int i = 1; i < 16; ++i) {
                const std::uint8_t channel = i < 8 ? 255 : 127;
                clut.four[i] = { std::uint8_t(i & 1 ? channel : 0), std::uint8_t(i & 2 ? channel : 0),
                                 std::uint8_t(i & 4 ? channel : 0), 255 };
            }
            for (int i = 0; i < 256; ++i) {
                int base = 0, low = 0x55, high = 0xaa, alpha = 255;
                if (i < 8) { low = 255; high = 0; alpha = 0x3f; }
                else switch (i & 0x88) {
                    case 0x08: alpha = 0x7f; break;
                    case 0x80: base = 127; [[fallthrough]];
                    case 0x88: low = 0x2b; high = 0x55; break;
                    default: break;
                }
                Rgba color{ 0, 0, 0, std::uint8_t(alpha) };
                for (int c = 0; c < 3; ++c)
                    color[c] = std::uint8_t(base + ((i & (1 << c)) ? low : 0) + ((i & (16 << c)) ? high : 0));
                clut.eight[i] = Premultiply(color);
            }
            return clut;
        }

        Display ReadDisplay(Bits& bits) {
            bits.Skip(4);
            const bool window = bits.Read(1);
            bits.Skip(3);
            const int width = bits.Read(16), height = bits.Read(16);
            if (!window) return { width, height, 0, width, 0, height };
            return { width, height, bits.Read(16), bits.Read(16), bits.Read(16), bits.Read(16) };
        }

        Page ReadPage(Bits& bits) {
            bits.Skip(8); // page timeout, unused by Media3's sample parser
            Page page{ bits.Read(4), bits.Read(2) };
            bits.Skip(2);
            while (!bits.Empty()) {
                const int id = bits.Read(8);
                bits.Skip(8);
                page.regions[id] = { bits.Read(16), bits.Read(16) };
            }
            return page;
        }

        Region ReadRegion(Bits& bits) {
            Region region{};
            region.id = bits.Read(8);
            bits.Skip(4);
            region.fill = bits.Read(1);
            bits.Skip(3);
            region.width = bits.Read(16);
            region.height = bits.Read(16);
            bits.Skip(3); // level of compatibility
            region.depth = bits.Read(3);
            bits.Skip(2);
            region.clut = bits.Read(8);
            region.fill8 = bits.Read(8);
            region.fill4 = bits.Read(4);
            region.fill2 = bits.Read(2);
            bits.Skip(2);
            while (!bits.Empty()) {
                const int id = bits.Read(16), type = bits.Read(2);
                bits.Skip(2); // provider
                const int x = bits.Read(12);
                bits.Skip(4);
                region.objects[id] = { x, bits.Read(12) };
                if (type == 1 || type == 2) bits.Skip(16); // foreground/background for character objects
            }
            return region;
        }

        Clut ReadClut(Bits& bits, const Clut& defaults) {
            bits.Skip(8); // version/reserved, after ID
            Clut clut = defaults;
            while (!bits.Empty()) {
                const std::size_t index = bits.Read(8);
                const int flags = bits.Read(8);
                std::span<Rgba> entries = flags & 0x80 ? std::span<Rgba>(clut.two) :
                                          flags & 0x40 ? std::span<Rgba>(clut.four) : std::span<Rgba>(clut.eight);
                const bool fullRange = flags & 1;
                const int y = fullRange ? bits.Read(8) : bits.Read(6) << 2;
                const int cr = fullRange ? bits.Read(8) : bits.Read(4) << 4;
                const int cb = fullRange ? bits.Read(8) : bits.Read(4) << 4;
                const int t = fullRange ? bits.Read(8) : bits.Read(2) << 6;
                if (index < entries.size()) entries[index] = y == 0 ? Rgba{} : Premultiply(detail::YCrCbToRgba(y, cr, cb, 255 - t));
            }
            return clut;
        }

        Object ReadObject(Bits& bits) {
            Object object{};
            object.id = bits.Read(16);
            bits.Skip(4);
            const int coding = bits.Read(2);
            object.nonModifying = bits.Read(1);
            bits.Skip(1);
            if (coding == 0) {
                const int topLength = bits.Read(16), bottomLength = bits.Read(16);
                const auto top = bits.TakeBytes(topLength), bottom = bits.TakeBytes(bottomLength);
                object.top.assign(top.begin(), top.end());
                object.bottom.assign(bottom.begin(), bottom.end());
            } else if (coding == 1) {
                const auto count = bits.Read(8);
                bits.Skip(count * 16); // Media3 skips the character codes
            }
            return object;
        }

        struct Run { int length = 0, color = 0; bool end = false; };
        Run Read2BitRun(Bits& bits) {
            if (const int color = bits.Read(2)) return { 1, color };
            if (bits.Read(1)) return { 3 + bits.Read(3), bits.Read(2) };
            if (bits.Read(1)) return { 1 };
            switch (bits.Read(2)) {
                case 1: return { 2 };
                case 2: return { 12 + bits.Read(4), bits.Read(2) };
                case 3: return { 29 + bits.Read(8), bits.Read(2) };
                default: return { .end = true };
            }
        }
        Run Read4BitRun(Bits& bits) {
            if (const int color = bits.Read(4)) return { 1, color };
            if (!bits.Read(1)) {
                if (const int run = bits.Read(3)) return { 2 + run };
                return { .end = true };
            }
            if (!bits.Read(1)) return { 4 + bits.Read(2), bits.Read(4) };
            switch (bits.Read(2)) {
                case 0: return { 1 };
                case 1: return { 2 };
                case 2: return { 9 + bits.Read(4), bits.Read(4) };
                default: return { 25 + bits.Read(8), bits.Read(4) };
            }
        }
        Run Read8BitRun(Bits& bits) {
            if (const int color = bits.Read(8)) return { 1, color };
            const bool hasColor = bits.Read(1);
            const int count = bits.Read(7);
            if (hasColor) return { count, bits.Read(8) };
            return { count, 0, count == 0 };
        }

        // The upstream paints SRC into a clipped canvas, then fills DST_OVER. Painting into
        // the region in local coordinates avoids allocating and clearing an entire display plane.
        struct Raster {
            int stride, clipRight, clipBottom;
            std::vector<Rgba> pixels;

            void Paint(int x, int y, int count, Rgba color) {
                if (y >= clipBottom || x >= clipRight) return;
                std::fill_n(pixels.begin() + std::size_t(y) * stride + x, std::min(count, clipRight - x), color);
            }
            void FillBehind(Rgba color) {
                for (int y = 0; y < clipBottom; ++y)
                    for (int x = 0; x < clipRight; ++x) {
                        auto& p = pixels[std::size_t(y) * stride + x];
                        const int transparency = 255 - p[3];
                        for (int i = 0; i < 4; ++i) p[i] += Mul255(color[i], transparency);
                    }
            }
        };

        void PaintField(Bytes field, int depth, Position origin, std::span<const Rgba> colors, Raster& raster) {
            std::array<std::uint8_t, 4> map2To4{ 0, 7, 8, 15 }, map2To8{ 0, 0x77, 0x88, 0xff };
            std::array<std::uint8_t, 16> map4To8{};
            for (unsigned i = 0; i < map4To8.size(); ++i) map4To8[i] = i * 0x11;
            Bits bits(field);
            auto [x, y] = origin;
            auto paint = [&](Run (*read)(Bits&), std::span<const std::uint8_t> map) {
                for (Run run = read(bits); !run.end; run = read(bits)) {
                    const std::size_t index = map.empty() ? run.color : map[run.color];
                    if (run.length && index < colors.size()) raster.Paint(x, y, run.length, colors[index]);
                    x += run.length;
                }
                bits.Align();
            };
            try {
                while (!bits.Empty()) switch (bits.Read(8)) {
                    case 0x10:
                        paint(Read2BitRun, depth == kDepth8 ? std::span<const std::uint8_t>(map2To8) :
                                           depth == kDepth4 ? std::span<const std::uint8_t>(map2To4) : std::span<const std::uint8_t>{});
                        break;
                    case 0x11: paint(Read4BitRun, depth == kDepth8 ? std::span<const std::uint8_t>(map4To8) : std::span<const std::uint8_t>{}); break;
                    case 0x12: paint(Read8BitRun, {}); break;
                    case 0x20: for (auto& entry : map2To4) entry = bits.Read(4); break;
                    case 0x21: for (auto& entry : map2To8) entry = bits.Read(8); break;
                    case 0x22: for (auto& entry : map4To8) entry = bits.Read(8); break;
                    case 0xf0: x = origin.x; y += 2; break;
                    default: break;
                }
            } catch (const std::out_of_range&) {
                // The remaining, truncated pixels in this field cannot be painted.
            }
        }

        template<class T>
        const T* Find(const std::map<int, T>& values, int id) {
            auto found = values.find(id);
            return found == values.end() ? nullptr : &found->second;
        }
    }

    struct DvbParser::Service {
        int pageId = -1, ancillaryId = -1;
        Display display;
        std::optional<Page> page;
        std::map<int, Region> regions;
        std::map<int, Clut> cluts, ancillaryCluts;
        std::map<int, Object> objects, ancillaryObjects;
        static const Clut kDefaultClut;

        void Segment(int type, int id, Bytes data) {
            const bool primary = id == pageId;
            if (!primary && id != ancillaryId) return;
            Bits bits(data);
            switch (type) {
                case kDisplay:
                    if (primary) display = ReadDisplay(bits);
                    break;
                case kPage: {
                    if (!primary) break;
                    auto next = ReadPage(bits);
                    if (next.state != kNormalPage) {
                        page = std::move(next);
                        regions.clear();
                        cluts.clear();
                        objects.clear();
                    } else if (page && page->version != next.version) {
                        page = std::move(next);
                    }
                    break;
                }
                case kRegion: {
                    if (!primary || !page) break;
                    auto next = ReadRegion(bits);
                    if (page->state == kNormalPage)
                        if (const Region* old = Find(regions, next.id))
                            for (const auto& [object, pos] : old->objects) next.objects.insert_or_assign(object, pos);
                    regions.insert_or_assign(next.id, std::move(next));
                    break;
                }
                case kClut: {
                    const int clutId = bits.Read(8);
                    auto clut = ReadClut(bits, kDefaultClut);
                    (primary ? cluts : ancillaryCluts).insert_or_assign(clutId, std::move(clut));
                    break;
                }
                case kObject: {
                    auto object = ReadObject(bits);
                    (primary ? objects : ancillaryObjects).insert_or_assign(object.id, std::move(object));
                    break;
                }
            }
        }

        std::vector<Cue> Cues() const {
            std::vector<Cue> result;
            if (!page || display.width == 0 || display.height == 0) return result;
            for (const auto& [id, pos] : page->regions) {
                const Region* region = Find(regions, id);
                const int x = pos.x + display.xMin, y = pos.y + display.yMin;
                if (!region || !region->width || !region->height ||
                    x + region->width > display.width + 1 || y + region->height > display.height + 1) continue;
                const std::size_t count = std::size_t(region->width) * region->height;
                if (count > std::numeric_limits<int>::max() / sizeof(Rgba)) continue;
                const Clut* clut = Find(cluts, region->clut);
                if (!clut) clut = Find(ancillaryCluts, region->clut);
                if (!clut) clut = &kDefaultClut;
                const auto colors = clut->Colors(region->depth);
                Raster raster{ region->width, std::clamp(display.xMax - x, 0, region->width),
                               std::clamp(display.yMax - y, 0, region->height), std::vector<Rgba>(count) };
                for (const auto& [objectId, origin] : region->objects) {
                    const Object* object = Find(objects, objectId);
                    if (!object) object = Find(ancillaryObjects, objectId);
                    if (!object || object->nonModifying) continue;
                    PaintField(object->top, region->depth, origin, colors, raster);
                    const auto& bottom = object->bottom.empty() ? object->top : object->bottom;
                    PaintField(bottom, region->depth, { origin.x, origin.y + 1 }, colors, raster);
                }
                if (region->fill) {
                    const int code = region->depth == kDepth8 ? region->fill8 : region->depth == kDepth4 ? region->fill4 : region->fill2;
                    raster.FillBehind(colors[code]);
                }
                result.push_back(detail::MakeBitmapCue(raster.pixels, region->width, region->height, x, y, display.width, display.height, true));
            }
            return result;
        }
    };

    const Clut DvbParser::Service::kDefaultClut = DefaultClut();

    DvbParser::DvbParser(const std::vector<std::vector<std::uint8_t>>& init) : m_Service(std::make_unique<Service>()) {
        if (init.empty() || init.front().size() < 4) throw std::invalid_argument("DVB subtitle parser requires composition and ancillary page IDs");
        m_Service->pageId = BigEndianU16(init.front(), 0);
        m_Service->ancillaryId = BigEndianU16(init.front(), 2);
    }
    DvbParser::~DvbParser() = default;

    void DvbParser::Reset() {
        *m_Service = Service{ .pageId = m_Service->pageId, .ancillaryId = m_Service->ancillaryId };
    }

    void DvbParser::Parse(std::span<const std::uint8_t> data, const SubtitleOutputOptions&,
                          const kiln::Function<void(CuesWithTiming)>& output) {
        while (data.size() >= 6 && data[0] == 0x0f) {
            const int type = data[1], page = BigEndianU16(data, 2);
            const std::size_t length = BigEndianU16(data, 4);
            data = data.subspan(6);
            if (length > data.size()) break;
            try {
                m_Service->Segment(type, page, data.first(length));
            } catch (const std::out_of_range&) {
                // The segment is incomplete; the next segment begins at its declared end.
            }
            data = data.subspan(length);
        }
        output(CuesWithTiming(m_Service->Cues(), kTimeUnset, kTimeUnset));
    }

}
