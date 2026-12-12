// Based on Media3 CeaUtil and UserDataReader, Copyright (C) 2017–2018 The Android Open Source Project.
// SPDX-License-Identifier: Apache-2.0

#include "kiln/media/stream/CeaTransport.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <vector>

namespace kiln::media::stream {

    namespace {
        using Bytes = std::span<const std::uint8_t>;
        constexpr std::uint8_t kGa94[] = { 'G', 'A', '9', '4', 3 };

        void ReadCcData(Bytes bytes, const CeaDataOutput& output) {
            if (bytes.size() < 2 || !(bytes[0] & 0x40)) return;
            const std::size_t size = 3 * (bytes[0] & 31);
            if (size <= bytes.size() - 2) output(bytes.subspan(2, size));
        }
        std::optional<std::size_t> SeiField(Bytes& bytes) {
            std::size_t value = 0;
            while (!bytes.empty()) {
                const int next = bytes.front();
                bytes = bytes.subspan(1);
                if (value > std::numeric_limits<std::size_t>::max() - next) return {};
                value += next;
                if (next != 255) return value;
            }
            return {};
        }
        void ReadSei(Bytes bytes, const CeaDataOutput& output) {
            std::vector<std::uint8_t> unescaped;
            // Remove emulation-prevention bytes; scan SEI only, not ordinary video slices.
            int zeroCount = 0;
            for (std::size_t i = 0; i < bytes.size(); ++i) {
                const auto b = bytes[i];
                if (zeroCount == 2 && b == 3) {
                    if (unescaped.empty()) {
                        unescaped.reserve(bytes.size() - 1);
                        unescaped.insert(unescaped.end(), bytes.begin(), bytes.begin() + i);
                    }
                    zeroCount = 0;
                    continue;
                }
                if (!unescaped.empty()) unescaped.push_back(b);
                zeroCount = b == 0 ? std::min(zeroCount + 1, 2) : 0;
            }
            if (!unescaped.empty()) bytes = unescaped;
            while (bytes.size() > 1) { // one byte of rbsp trailing bits
                const auto type = SeiField(bytes);
                const auto size = SeiField(bytes);
                if (!type || !size || *size > bytes.size()) break;
                const auto payload = bytes.first(*size);
                bytes = bytes.subspan(*size);
                if (*type != 4 || payload.size() < 8 || payload[0] != 0xb5 || payload[1] != 0) continue;
                if (payload[2] == 0x31 && std::ranges::equal(payload.subspan(3, 5), kGa94))
                    ReadCcData(payload.subspan(8), output);
                else if (payload[2] == 0x2f && payload[3] == 3)
                    ReadCcData(payload.subspan(5), output); // DirecTV includes user_data_length
            }
        }
        void ReadUnit(Bytes unit, CeaVideoCodec codec, const CeaDataOutput& output) {
            if (unit.empty()) return;
            switch (codec) {
                case CeaVideoCodec::Avc:
                    if ((unit.front() & 31) == 6) ReadSei(unit.subspan(1), output);
                    break;
                case CeaVideoCodec::Hevc:
                    if (unit.size() >= 2 && ((unit.front() >> 1) & 63) == 39) ReadSei(unit.subspan(2), output);
                    break;
                case CeaVideoCodec::Mpeg2:
                    if (unit.front() == 0xb2 && unit.size() >= 6 && std::ranges::equal(unit.subspan(1, 5), kGa94))
                        ReadCcData(unit.subspan(6), output);
                    break;
            }
        }
        std::size_t StartCode(Bytes data, std::size_t position) {
            while (position < data.size() && data.size() - position >= 3) {
                if (data[position] == 0 && data[position + 1] == 0 && data[position + 2] == 1) return position;
                ++position;
            }
            return data.size();
        }
    }

    void ReadCeaVideoSample(Bytes sample, CeaVideoCodec codec, const CeaDataOutput& output, int lengthSize) {
        if (!output || lengthSize < 0 || lengthSize > 4) return;
        if (lengthSize && codec != CeaVideoCodec::Mpeg2) {
            while (sample.size() >= std::size_t(lengthSize)) {
                std::uint32_t size = 0;
                for (auto b : sample.first(lengthSize)) size = (size << 8) | b;
                sample = sample.subspan(lengthSize);
                if (size > sample.size()) return;
                ReadUnit(sample.first(size), codec, output);
                sample = sample.subspan(size);
            }
            return;
        }
        auto start = StartCode(sample, 0);
        while (start < sample.size()) {
            const auto begin = start + 3;
            start = StartCode(sample, begin);
            ReadUnit(sample.subspan(begin, start - begin), codec, output);
        }
    }

}
