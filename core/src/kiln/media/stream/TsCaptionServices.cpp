// Based on Media3's SectionReader and DefaultTsPayloadReaderFactory.
// SPDX-License-Identifier: Apache-2.0

#include "kiln/media/stream/TsCaptionServices.h"

#include "kiln/media/stream/StreamUtil.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace kiln::media::stream {

    namespace {
        using Bytes = std::span<const std::uint8_t>;
        constexpr std::size_t kPacket = 188;

        // SectionReader uses MPEG-2 CRC32: non-reflected, initial all ones, no xor-out.
        bool ValidSection(Bytes section) {
            if (section.size() < 8 || !(section[1] & 0x80) || !(section[5] & 1)) return false;
            std::uint32_t crc = 0xffffffffu;
            for (auto b : section) {
                crc ^= std::uint32_t(b) << 24;
                for (int i = 0; i < 8; ++i) crc = (crc << 1) ^ ((crc & 0x80000000u) ? 0x04c11db7u : 0);
            }
            return crc == 0;
        }

        class SectionReader {
        public:
            template<class Visitor>
            void Push(Bytes payload, bool unitStart, int counter, bool discontinuity, const Visitor& visit) {
                if (discontinuity) {
                    m_Section.clear();
                    m_LastCounter = -1;
                }
                if (counter == m_LastCounter) return; // duplicated packet
                if (m_LastCounter >= 0 && counter != ((m_LastCounter + 1) & 15)) m_Section.clear();
                m_LastCounter = counter;
                if (!unitStart) {
                    if (!m_Section.empty()) Consume(payload, visit, false);
                    return;
                }
                if (payload.empty()) { m_Section.clear(); return; }
                const auto pointer = std::size_t(payload.front());
                payload = payload.subspan(1);
                if (pointer > payload.size()) { m_Section.clear(); return; }
                if (!m_Section.empty()) Consume(payload.first(pointer), visit, false);
                m_Section.clear();
                Consume(payload.subspan(pointer), visit, true);
            }

        private:
            template<class Visitor>
            void Consume(Bytes payload, const Visitor& visit, bool allowNew) {
                const auto take = [&](std::size_t n) {
                    n = std::min(n, payload.size());
                    m_Section.insert(m_Section.end(), payload.begin(), payload.begin() + n);
                    payload = payload.subspan(n);
                };
                while (!payload.empty()) {
                    if (m_Section.empty() && (!allowNew || payload.front() == 0xff)) return;
                    if (m_Section.size() < 3) take(3 - m_Section.size());
                    if (m_Section.size() < 3) return;
                    const std::size_t length = 3 + ((m_Section[1] & 15) << 8) + m_Section[2];
                    take(length - m_Section.size());
                    if (m_Section.size() < length) return;
                    if (ValidSection(m_Section)) visit(Bytes(m_Section).first(length - 4));
                    m_Section.clear();
                }
            }
            std::vector<std::uint8_t> m_Section;
            int m_LastCounter = -1;
        };

        bool Video(int streamType) {
            switch (streamType) {
                case 1: case 2: case 0x1b: case 0x24: return true;
                default: return false;
            }
        }
        std::optional<std::vector<Format>> CaptionDescriptor(Bytes bytes) {
            while (bytes.size() >= 2) {
                const int tag = bytes[0];
                const std::size_t length = bytes[1];
                bytes = bytes.subspan(2);
                if (length > bytes.size()) break;
                if (tag == 0x86 && length > 0) {
                    const int count = bytes[0] & 31;
                    if (std::size_t(1 + count * 6) > length) break;
                    std::vector<Format> formats;
                    for (int i = 0; i < count; ++i) {
                        const auto service = bytes.subspan(1 + i * 6, 6);
                        const bool digital = (service[3] & 0x80) != 0;
                        Format f;
                        f.sampleMimeType = digital ? MimeTypes::APPLICATION_CEA708 : MimeTypes::APPLICATION_CEA608;
                        f.containerMimeType = MimeTypes::VIDEO_MP2T;
                        f.accessibilityChannel = digital ? service[3] & 63 : 1;
                        f.language = NormalizeLanguageCode(std::string_view(reinterpret_cast<const char*>(service.data()), 3));
                        f.cueReplacementBehavior = CueReplacementBehavior::Replace;
                        if (digital) f.initializationData.push_back({ std::uint8_t((service[4] & 0x40) != 0) });
                        formats.push_back(std::move(f));
                    }
                    return formats;
                }
                bytes = bytes.subspan(length);
            }
            return {};
        }
        std::optional<std::vector<Format>> VideoServices(Bytes pmt, bool defaultCc1) {
            if (pmt.size() < 12 || pmt[0] != 2) return {};
            const std::size_t programInfo = ((pmt[10] & 15) << 8) | pmt[11];
            if (programInfo > pmt.size() - 12) return {};
            pmt = pmt.subspan(12 + programInfo);
            while (pmt.size() >= 5) {
                const int type = pmt[0];
                const std::size_t esLength = ((pmt[3] & 15) << 8) | pmt[4];
                pmt = pmt.subspan(5);
                if (esLength > pmt.size()) return {};
                if (Video(type)) {
                    if (auto formats = CaptionDescriptor(pmt.first(esLength))) return formats;
                    if (!defaultCc1) return std::vector<Format>{};
                    return std::vector<Format>{ Format{ .sampleMimeType = MimeTypes::APPLICATION_CEA608,
                                                        .containerMimeType = MimeTypes::VIDEO_MP2T,
                                                        .cueReplacementBehavior = CueReplacementBehavior::Replace } };
                }
                pmt = pmt.subspan(esLength);
            }
            return {};
        }
        class ProgramProbe {
        public:
            explicit ProgramProbe(bool defaultCc1) : m_DefaultCc1(defaultCc1) {}
            // First complete, current, CRC-checked PMT for the selected program.
            std::optional<std::vector<Format>> Push(Bytes packet) {
                if (packet[0] != 0x47 || (packet[1] & 0x80) || (packet[3] & 0xc0)) return {};
                const int pid = ((packet[1] & 31) << 8) | packet[2];
                if (pid != 0 && pid != m_PmtPid) return {};
                const int flags = (packet[3] >> 4) & 3;
                const bool start = packet[1] & 0x40;
                const auto offset = std::size_t(4 + ((flags & 2) ? 1 + packet[4] : 0));
                if (!(flags & 1) || offset >= kPacket) return {};
                const bool discontinuity = (flags & 2) && packet[4] && (packet[5] & 0x80);
                const auto payload = packet.subspan(offset);
                std::optional<std::vector<Format>> result;
                if (!pid) {
                    m_Pat.Push(payload, start, packet[3] & 15, discontinuity, [&](Bytes section) {
                        if (section.size() < 8 || section[0] != 0) return;
                        for (std::size_t i = 8; i + 4 <= section.size(); i += 4) {
                            if (section[i] == 0 && section[i + 1] == 0) continue;
                            const int next = ((section[i + 2] & 31) << 8) | section[i + 3];
                            if (m_PmtPid != next) m_Pmt = {};
                            m_PmtPid = next;
                            break;
                        }
                    });
                } else {
                    m_Pmt.Push(payload, start, packet[3] & 15, discontinuity, [&](Bytes section) {
                        if (!result) result = VideoServices(section, m_DefaultCc1);
                    });
                }
                return result;
            }

        private:
            SectionReader m_Pat, m_Pmt;
            int m_PmtPid = -1;
            const bool m_DefaultCc1;
        };

        std::optional<std::size_t> PacketStart(Bytes bytes) {
            for (std::size_t at = 0; at < bytes.size() && bytes.size() - at > kPacket; ++at)
                if (bytes[at] == 0x47 && bytes[at + kPacket] == 0x47) return at;
            return {};
        }
    }

    std::optional<std::vector<Format>> ReadTsCaptionServices(Bytes bytes, bool defaultCc1) {
        const auto first = PacketStart(bytes);
        if (!first) return {};
        ProgramProbe probe(defaultCc1);
        for (std::size_t at = *first; bytes.size() - at >= kPacket; at += kPacket)
            if (auto found = probe.Push(bytes.subspan(at, kPacket))) return found;
        return {};
    }

    std::optional<std::vector<Format>> ReadTsCaptionServices(std::uint64_t size, const TsReadAt& read) {
        if (!read || size < 2 * kPacket) return {};
        std::array<std::uint8_t, 32 * kPacket> storage;
        ProgramProbe probe(false);
        std::uint64_t pos = 0;
        std::size_t retained = 0;
        bool aligned = false;
        while (pos < size) {
            const auto needed = std::size_t(std::min<std::uint64_t>(storage.size() - retained, size - pos));
            const auto n = read(pos, std::span(storage).subspan(retained, needed));
            if (!n || n > needed) return {};
            pos += n;
            auto bytes = Bytes(storage).first(retained + n);
            if (!aligned) {
                if (auto at = PacketStart(bytes)) {
                    bytes = bytes.subspan(*at);
                    aligned = true;
                } else if (bytes.size() > kPacket) bytes = bytes.last(kPacket);
            }
            if (aligned) {
                while (bytes.size() >= kPacket) {
                    if (auto found = probe.Push(bytes.first(kPacket))) return found;
                    bytes = bytes.subspan(kPacket);
                }
            }
            retained = bytes.size();
            std::memmove(storage.data(), bytes.data(), retained);
        }
        return {};
    }

}
