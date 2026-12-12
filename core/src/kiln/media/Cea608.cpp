// Based on Media3 Cea608Decoder, Copyright (C) 2016 The Android Open Source Project.
// SPDX-License-Identifier: Apache-2.0

#include "kiln/media/Cea608.h"

#include "kiln/media/internal/CeaQueue.h"
#include "kiln/media/internal/SubtitleText.h"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <deque>
#include <stdexcept>

namespace kiln::media {

    namespace {
        using detail::Span;
        using detail::Spannable;
        enum class Mode { Unknown, RollUp, PopOn, PaintOn };
        constexpr int kBaseRow = 15, kColumns = 32, kStyleItalics = 7, kStyleUnchanged = 8;
        constexpr int kRows[] = { 11, 1, 3, 12, 14, 5, 7, 9 };
        constexpr std::uint32_t kWhite = 0xffffffff;
        constexpr std::uint32_t kColors[] = { kWhite, 0xff00ff00, 0xff0000ff, 0xff00ffff, 0xffff0000, 0xffffff00, 0xffff00ff };

        // The four Media3 / ANSI-CTA-608 character tables.
        constexpr char16_t kBasic[] = {
            0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0xE1, 0x2B,
            0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37,
            0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43,
            0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F,
            0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B,
            0xE9, 0x5D, 0xED, 0xF3, 0xFA, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67,
            0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F, 0x70, 0x71, 0x72, 0x73,
            0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0xE7, 0xF7, 0xD1, 0xF1, 0x25A0,
        };
        constexpr char16_t kSpecial[] = {
            0xAE, 0xB0, 0xBD, 0xBF, 0x2122, 0xA2, 0xA3, 0x266A, 0xE0, 0x20, 0xE8, 0xE2,
            0xEA, 0xEE, 0xF4, 0xFB,
        };
        constexpr char16_t kEsFr[] = {
            0xC1, 0xC9, 0xD3, 0xDA, 0xDC, 0xFC, 0x2018, 0xA1, 0x2A, 0x27, 0x2014, 0xA9,
            0x2120, 0x2022, 0x201C, 0x201D, 0xC0, 0xC2, 0xC7, 0xC8, 0xCA, 0xCB, 0xEB, 0xCE,
            0xCF, 0xEF, 0xD4, 0xD9, 0xF9, 0xDB, 0xAB, 0xBB,
        };
        constexpr char16_t kPtDe[] = {
            0xC3, 0xE3, 0xCD, 0xCC, 0xEC, 0xD2, 0xF2, 0xD5, 0xF5, 0x7B, 0x7D, 0x5C,
            0x5E, 0x5F, 0x7C, 0x7E, 0xC4, 0xE4, 0xD6, 0xF6, 0xDF, 0xA5, 0xA4, 0x2502,
            0xC5, 0xE5, 0xD8, 0xF8, 0x250C, 0x2510, 0x2514, 0x2518,
        };

        struct Builder {
            struct Style { int kind; bool underline; int at; };
            Mode mode;
            int rows, row = kBaseRow, indent = 0, tab = 0;
            std::vector<Style> styles;
            std::deque<Spannable> rolled;
            std::u16string text;

            bool Empty() const { return styles.empty() && rolled.empty() && text.empty(); }
            void Add(char16_t c) { if (text.size() < kColumns) text += c; }
            void SetStyle(int kind, bool underline) { styles.push_back({ kind, underline, int(text.size()) }); }
            void Backspace() {
                if (text.empty()) return;
                const int oldLength = int(text.size());
                text.pop_back();
                for (auto i = styles.rbegin(); i != styles.rend() && i->at == oldLength; ++i) --i->at;
            }
            Spannable Line() const {
                Spannable result{ text };
                int underlineStart = -1, italicStart = -1, colorStart = 0;
                std::uint32_t color = kWhite, nextColor = kWhite;
                bool nextItalic = false;
                const auto effect = [&](Span span, int start, int end) {
                    if (start >= 0 && start < end) result.SetSpan(std::move(span), start, end);
                };
                const auto underline = Span{ .kind = Span::Kind::Underline };
                const auto italics = Span{ .kind = Span::Kind::Style, .style = Span::kStyleItalic };
                auto setColor = [&](int end) {
                    if (color != kWhite) effect({ .kind = Span::Kind::Foreground, .color = color }, colorStart, end);
                };
                for (std::size_t i = 0; i < styles.size(); ++i) {
                    const auto& style = styles[i];
                    if (style.kind != kStyleUnchanged) {
                        nextItalic = style.kind == kStyleItalics;
                        if (!nextItalic) nextColor = kColors[style.kind];
                    }
                    if (style.at == (i + 1 < styles.size() ? styles[i + 1].at : int(text.size()))) continue;
                    auto toggle = [&](bool active, int& start, Span span) {
                        if (active && start < 0) start = style.at;
                        if (!active && start >= 0) { effect(span, start, style.at); start = -1; }
                    };
                    toggle(style.underline, underlineStart, underline);
                    toggle(nextItalic, italicStart, italics);
                    if (nextColor != color) { setColor(style.at); colorStart = style.at; color = nextColor; }
                }
                effect(underline, underlineStart, int(text.size()));
                effect(italics, italicStart, int(text.size()));
                setColor(int(text.size()));
                return result;
            }
            void RollUp() {
                rolled.push_back(Line());
                text.clear();
                styles.clear();
                while (int(rolled.size()) >= std::min(rows, row)) rolled.pop_front();
            }
            std::optional<Cue> Build(int forcedAnchor = Cue::kTypeUnset) const {
                Spannable all;
                for (const auto& prior : rolled) { all.Append(prior); all.text += u'\n'; }
                all.Append(Line());
                if (all.text.empty()) return std::nullopt;
                const int left = indent + tab, right = kColumns - left - all.Length();
                const int delta = left - right;
                int anchor = forcedAnchor;
                if (anchor == Cue::kTypeUnset) {
                    if (mode == Mode::PopOn && (std::abs(delta) < 3 || right < 0)) anchor = Cue::kAnchorTypeMiddle;
                    else if (mode == Mode::PopOn && delta > 0) anchor = Cue::kAnchorTypeEnd;
                    else anchor = Cue::kAnchorTypeStart;
                }
                const float x = anchor == Cue::kAnchorTypeMiddle ? 0.5f :
                    ((anchor == Cue::kAnchorTypeEnd ? kColumns - right : left) / float(kColumns)) * 0.8f + 0.1f;
                return Cue{ .text = detail::ToAnnotatedString(all), .textAlignment = Cue::Alignment::Normal,
                            .line = float(row > kBaseRow / 2 ? row - kBaseRow - 2 : mode == Mode::RollUp ? row - (rows - 1) : row),
                            .lineType = Cue::kLineTypeNumber, .position = x, .positionAnchor = anchor };
            }
        };

        bool IsMiscPrefix(int cc1) { return (cc1 & 0xf6) == 0x14; }
        bool OddParity(std::uint8_t b) { return std::popcount(b) % 2 != 0; }
    }

    struct Cea608Decoder::Impl {
        const int field, channel;
        const bool mp4;
        const std::int64_t timeoutUs;
        detail::CeaQueue queue;
        Mode mode = Mode::Unknown;
        int rows = 4, currentChannel = 0;
        bool captionService = true, valid = false;
        std::optional<std::pair<int, int>> repeat;
        std::int64_t lastCueUpdateUs = kTimeUnset;
        std::vector<Builder> builders{ Builder{ mode, rows } };

        void ResetBuilders() { builders.assign(1, Builder{ mode, rows }); }
        std::vector<Cue> Display() const {
            int anchor = Cue::kAnchorTypeEnd;
            std::vector<std::pair<Cue, std::size_t>> built;
            for (std::size_t i = 0; i < builders.size(); ++i)
                if (auto cue = builders[i].Build()) {
                    anchor = std::min(anchor, cue->positionAnchor);
                    built.emplace_back(std::move(*cue), i);
                }
            std::vector<Cue> result;
            for (auto& [cue, i] : built)
                result.push_back(cue.positionAnchor == anchor ? std::move(cue) : *builders[i].Build(anchor));
            return result;
        }
        void SetMode(Mode next, std::optional<std::vector<Cue>>& change) {
            const Mode old = mode;
            if (next == old) return;
            mode = next;
            if (mode == Mode::PaintOn) {
                for (auto& b : builders) b.mode = mode;
            } else {
                ResetBuilders();
                if (old == Mode::PaintOn || mode == Mode::RollUp || mode == Mode::Unknown) change.emplace();
            }
        }
        void Control(int data, std::optional<std::vector<Cue>>& change) {
            switch (data) {
                case 0x25: case 0x26: case 0x27:
                    SetMode(Mode::RollUp, change);
                    rows = builders.back().rows = data - 0x23;
                    return;
                case 0x20: SetMode(Mode::PopOn, change); return;
                case 0x29: SetMode(Mode::PaintOn, change); return;
            }
            if (mode == Mode::Unknown) return;
            switch (data) {
                case 0x21: builders.back().Backspace(); break;
                case 0x2c:
                    change.emplace();
                    if (mode == Mode::RollUp || mode == Mode::PaintOn) ResetBuilders();
                    break;
                case 0x2d: if (mode == Mode::RollUp && !builders.back().Empty()) builders.back().RollUp(); break;
                case 0x2e: ResetBuilders(); break;
                case 0x2f: change = Display(); ResetBuilders(); break;
            }
        }
        void Preamble(int cc1, int cc2) {
            const int row = kRows[cc1 & 7] + ((cc2 & 0x20) != 0);
            if (row != builders.back().row && mode != Mode::RollUp && !builders.back().Empty())
                builders.push_back(Builder{ mode, rows });
            Builder& b = builders.back();
            b.row = row;
            const bool cursor = cc2 & 0x10;
            const int value = (cc2 >> 1) & 7;
            b.SetStyle(cursor ? kStyleUnchanged : value, (cc2 & 1) != 0);
            if (cursor) b.indent = value * 4;
        }
        std::optional<std::vector<Cue>> Decode(std::span<const std::uint8_t> bytes, std::int64_t positionUs) {
            std::optional<std::vector<Cue>> change;
            const std::size_t packetSize = mp4 ? 2 : 3;
            bool processed = false;
            while (bytes.size() >= packetSize) {
                const int header = mp4 ? 0xfc : bytes[0];
                const auto b1 = bytes[packetSize - 2], b2 = bytes[packetSize - 1];
                bytes = bytes.subspan(packetSize);
                if ((header & 2) || (header & 1) != field) continue;
                const int a = b1 & 0x7f, b = b2 & 0x7f;
                if (!a && !b) continue;
                const bool oldValid = valid;
                valid = (header & 4) && OddParity(b1) && OddParity(b2);
                if (valid && (a & 0xf0) == 0x10) {
                    if (repeat == std::pair(a, b)) { repeat.reset(); continue; }
                    repeat = std::pair(a, b);
                } else repeat.reset();
                if (!valid) {
                    if (oldValid) { ResetBuilders(); processed = true; }
                    continue;
                }
                if (a >= 1 && a <= 15) captionService = false; // XDS
                else if (IsMiscPrefix(a)) {
                    if (b == 0x2a || b == 0x2b) captionService = false;
                    else if (b == 0x2f || b == 0x20 || b == 0x29 || (b >= 0x25 && b <= 0x27)) captionService = true;
                }
                if (!captionService) continue;
                const bool control = (a & 0xe0) == 0;
                if (control) currentChannel = (a >> 3) & 1;
                if (currentChannel != channel) continue;
                auto& builder = builders.back();
                if (!control) {
                    builder.Add(kBasic[a - 0x20]);
                    if (b & 0xe0) builder.Add(kBasic[b - 0x20]);
                } else if ((a & 0xf7) == 0x11 && (b & 0xf0) == 0x30) {
                    builder.Add(kSpecial[b & 0xf]);
                } else if ((a & 0xf6) == 0x12 && (b & 0xe0) == 0x20) {
                    builder.Backspace();
                    builder.Add((a & 1 ? kPtDe : kEsFr)[b & 0x1f]);
                } else if ((a & 0xf7) == 0x11 && (b & 0xf0) == 0x20) {
                    builder.Add(u' ');
                    builder.SetStyle((b >> 1) & 7, (b & 1) != 0);
                } else if ((a & 0xf0) == 0x10 && (b & 0xc0) == 0x40) {
                    Preamble(a, b);
                } else if ((a & 0xf7) == 0x17 && b >= 0x21 && b <= 0x23) {
                    builder.tab = b - 0x20;
                } else if (IsMiscPrefix(a) && (b & 0xf0) == 0x20) {
                    Control(b, change);
                }
                processed = true;
            }
            if (processed && (mode == Mode::RollUp || mode == Mode::PaintOn)) {
                change = Display();
                lastCueUpdateUs = positionUs;
            }
            return change;
        }
    };

    Cea608Decoder::Cea608Decoder(int channel, bool mp4, std::int64_t timeoutMs) {
        if (timeoutMs != kTimeUnset && (timeoutMs < kMinDataChannelTimeoutMs || timeoutMs > INT64_MAX / 1000))
            throw std::invalid_argument("invalid CEA-608 timeout");
        if (channel < 1 || channel > 4) channel = 1;
        m_Impl = std::make_unique<Impl>(Impl{ (channel - 1) / 2, (channel - 1) % 2, mp4,
                                              timeoutMs == kTimeUnset ? kTimeUnset : timeoutMs * 1000 });
    }
    Cea608Decoder::~Cea608Decoder() = default;

    void Cea608Decoder::Queue(std::int64_t timeUs, std::span<const std::uint8_t> bytes) {
        m_Impl->queue.Queue(timeUs, bytes);
    }
    void Cea608Decoder::QueueEndOfStream(std::int64_t timeUs) { m_Impl->queue.QueueEndOfStream(timeUs); }

    std::optional<CeaDecoderOutput> Cea608Decoder::Dequeue(std::int64_t playbackPositionUs) {
        auto& state = *m_Impl;
        if (auto out = state.queue.Dequeue(playbackPositionUs, [&](auto sample) { return state.Decode(sample, playbackPositionUs); }))
            return out;
        if (state.timeoutUs != kTimeUnset && state.lastCueUpdateUs != kTimeUnset &&
            playbackPositionUs >= state.lastCueUpdateUs &&
            std::uint64_t(playbackPositionUs) - std::uint64_t(state.lastCueUpdateUs) >= std::uint64_t(state.timeoutUs)) {
            state.lastCueUpdateUs = kTimeUnset;
            return CeaDecoderOutput{ CuesWithTiming({}, playbackPositionUs, kTimeUnset) };
        }
        return std::nullopt;
    }

    void Cea608Decoder::Reset() {
        const auto& s = *m_Impl;
        m_Impl = std::make_unique<Impl>(Impl{ s.field, s.channel, s.mp4, s.timeoutUs });
    }

}
