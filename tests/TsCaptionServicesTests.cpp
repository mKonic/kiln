#include "Check.h"
#include "kiln/media/stream/StreamUtil.h"
#include "kiln/media/stream/TsCaptionServices.h"

#include <algorithm>

using namespace kiln::media;
using namespace kiln::media::stream;

namespace {
    using Bytes = std::vector<std::uint8_t>;
    Bytes Section(int type, const Bytes& contents) {
        const std::size_t size = contents.size() + 4;
        Bytes bytes{ std::uint8_t(type), std::uint8_t(0xb0 | (size >> 8)), std::uint8_t(size) };
        bytes.insert(bytes.end(), contents.begin(), contents.end());
        std::uint32_t crc = 0xffffffffu;
        for (auto b : bytes) {
            crc ^= std::uint32_t(b) << 24;
            for (int bit = 0; bit < 8; ++bit) crc = (crc << 1) ^ ((crc & 0x80000000u) ? 0x04c11db7u : 0);
        }
        for (int shift : { 24, 16, 8, 0 }) bytes.push_back(std::uint8_t(crc >> shift));
        return bytes;
    }
    void Pack(Bytes& out, int pid, std::span<const std::uint8_t> section) {
        for (int i = 0; !section.empty(); ++i) {
            const auto at = out.size();
            out.resize(at + 188, 0xff);
            out[at] = 0x47;
            out[at + 1] = std::uint8_t((pid >> 8) | (i == 0 ? 0x40 : 0));
            out[at + 2] = std::uint8_t(pid);
            out[at + 3] = std::uint8_t(0x10 | (i & 15));
            std::size_t pos = at + 4;
            if (i == 0) out[pos++] = 0;
            const auto count = std::min(out.size() - pos, section.size());
            std::copy_n(section.begin(), count, out.begin() + pos);
            section = section.subspan(count);
        }
    }
    Bytes Transport(const Bytes& descriptors) {
        Bytes stream{ 0x00, 0x00, 0x00 };  // leading padding
        Pack(stream, 0, Section(0, { 0, 1, 0xc1, 0, 0, 0, 1, 0xf0, 0 }));
        Bytes pmt{ 0, 1, 0xc1, 0, 0, 0xe1, 0, 0xf0, 0, 0x1b, 0xe1, 0,
                   std::uint8_t(0xf0 | (descriptors.size() >> 8)), std::uint8_t(descriptors.size()) };
        pmt.insert(pmt.end(), descriptors.begin(), descriptors.end());
        Pack(stream, 0x1000, Section(2, pmt));
        return stream;
    }
}

TEST(TsCaptionServicesParses608And708FromAPmtAcrossPackets) {
    Bytes descriptors{ 0x80, 175 };
    descriptors.resize(177, 0xff);
    const Bytes services{ 0x86, 13, 2, 'e', 'n', 'g', 0x7f, 0, 0, 's', 'p', 'a', 0x8c, 0x40, 0 };
    descriptors.insert(descriptors.end(), services.begin(), services.end());
    auto ts = Transport(descriptors);
    auto found = ReadTsCaptionServices(ts, true);
    CHECK(found && found->size() == 2);
    if (found && found->size() == 2) {
        const auto& cc = found->front();
        CHECK_EQ(cc.sampleMimeType, MimeTypes::APPLICATION_CEA608);
        CHECK_EQ(cc.accessibilityChannel, 1);
        CHECK_EQ(cc.language, "en");
        const auto& svc = found->back();
        CHECK_EQ(svc.sampleMimeType, MimeTypes::APPLICATION_CEA708);
        CHECK_EQ(svc.accessibilityChannel, 12);
        CHECK_EQ(svc.language, "es");
        CHECK_EQ(svc.initializationData, std::vector<Bytes>({ { 1 } }));
    }
    CHECK(!ReadTsCaptionServices(std::span(ts).first(ts.size() - 188), true));
    ts[3 + 188 * 2 + 3] = 0x13; // continuity counter skipped two packets
    CHECK(!ReadTsCaptionServices(ts, true));
    ts[3 + 188 * 2 + 3] = 0x11;
    ts[3 + 188 * 2 + 5] ^= 1; // CRC mismatch
    CHECK(!ReadTsCaptionServices(ts, true));
}

TEST(TsCaptionServicesFallsBackToCc1OnlyWhenRequestedAndNoDescriptor) {
    const auto ts = Transport({ 0x81, 0 });
    const auto none = ReadTsCaptionServices(ts, false);
    CHECK(none && none->empty());
    const auto fallback = ReadTsCaptionServices(ts, true);
    CHECK(fallback && fallback->size() == 1 && fallback->front().sampleMimeType == MimeTypes::APPLICATION_CEA608);
    if (fallback && !fallback->empty()) CHECK_EQ(fallback->front().accessibilityChannel, -1);
    const auto explicitNone = ReadTsCaptionServices(Transport({ 0x86, 1, 0 }), true);
    CHECK(explicitNone && explicitNone->empty());
}

TEST(TsCaptionServicesFindsProgressiveProgramAfterPartialReads) {
    auto ts = Transport({ 0x86, 7, 1, 'e', 'n', 'g', 0x7f, 0, 0 });
    ts.resize(ts.size() + 100'000); // the caller needn't read all video data
    std::size_t bytes = 0;
    const auto actual = ReadTsCaptionServices(ts.size(), [&](std::uint64_t at, std::span<std::uint8_t> buffer) {
        const auto size = std::min<std::size_t>({ buffer.size(), ts.size() - std::size_t(at), 29 });
        std::copy_n(ts.begin() + std::size_t(at), size, buffer.begin());
        bytes += size;
        return size;
    });
    CHECK(actual && actual->size() == 1);
    if (actual && actual->size() == 1) {
        CHECK_EQ(actual->front().language, "en");
        CHECK_EQ(actual->front().accessibilityChannel, 1);
    }
    CHECK(bytes < 600);
}
