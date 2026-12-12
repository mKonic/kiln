// Based on Media3 Cea708Decoder, Copyright (C) 2016 The Android Open Source Project.
// SPDX-License-Identifier: Apache-2.0

#include "kiln/media/Cea708.h"

#include "kiln/media/internal/CeaQueue.h"
#include "kiln/media/internal/SubtitleText.h"

#include <algorithm>
#include <array>
#include <deque>

namespace kiln::media {

    namespace {
        using detail::Span;
        using detail::Spannable;
        constexpr std::uint32_t kWhite = 0xffffffff, kBlack = 0xff000000, kTransparent = 0;
        constexpr int kMaxRows = 15;
        constexpr std::uint32_t Color(std::uint8_t code) {
            // Media3 uses the CEA minimum color list. Flash is treated as solid.
            constexpr std::uint32_t alpha[] = { 255, 255, 127, 0 };
            return (alpha[code >> 6] << 24) | ((code & 0x20) ? 0xff0000 : 0) |
                   ((code & 0x08) ? 0x00ff00 : 0) | ((code & 0x02) ? 0x0000ff : 0);
        }
        constexpr char16_t G2(int c) {
            switch (c) {
                case 0x20: return 0x0020; case 0x21: return 0x00a0; case 0x25: return 0x2026;
                case 0x2a: return 0x0160; case 0x2c: return 0x0152; case 0x30: return 0x2588;
                case 0x31: return 0x2018; case 0x32: return 0x2019; case 0x33: return 0x201c;
                case 0x34: return 0x201d; case 0x35: return 0x2022; case 0x39: return 0x2122;
                case 0x3a: return 0x0161; case 0x3c: return 0x0153; case 0x3d: return 0x2120;
                case 0x3f: return 0x0178; case 0x76: return 0x215b; case 0x77: return 0x215c;
                case 0x78: return 0x215d; case 0x79: return 0x215e; case 0x7a: return 0x2502;
                case 0x7b: return 0x2510; case 0x7c: return 0x2514; case 0x7d: return 0x2500;
                case 0x7e: return 0x2518; case 0x7f: return 0x250c;
                default: return 0;
            }
        }

        struct Window {
            bool defined = false, visible = false, relative = false;
            int priority = 4, y = 0, x = 0, anchor = 0, rows = kMaxRows, justification = 0;
            int windowStyle = 0, penStyle = 0, currentRow = 0;
            std::uint32_t fill = kBlack, foreground = kWhite, background = kBlack;
            int italicStart = -1, underlineStart = -1, foregroundStart = -1, backgroundStart = -1;
            Spannable text;
            std::deque<Spannable> rolled;

            void Clear() {
                italicStart = underlineStart = foregroundStart = backgroundStart = -1;
                currentRow = 0;
                text = {};
                rolled.clear();
            }
            static void Close(Spannable& line, Span effect, int start) {
                if (start >= 0 && start < line.Length()) line.SetSpan(std::move(effect), start, line.Length());
            }
            static Span Italic() { return { .kind = Span::Kind::Style, .style = Span::kStyleItalic }; }
            static Span Underline() { return { .kind = Span::Kind::Underline }; }
            static Span Foreground(std::uint32_t c) { return { .kind = Span::Kind::Foreground, .color = c }; }
            static Span Background(std::uint32_t c) { return { .kind = Span::Kind::Background, .color = c }; }
            void PenAttributes(bool italic, bool underlined) {
                const auto toggle = [&](bool enabled, int& start, Span effect) {
                    if (enabled && start < 0) start = text.Length();
                    else if (!enabled && start >= 0) { Close(text, std::move(effect), start); start = -1; }
                };
                toggle(italic, italicStart, Italic());
                toggle(underlined, underlineStart, Underline());
            }
            void PenColors(std::uint32_t fg, std::uint32_t bg) {
                if (foreground != fg) Close(text, Foreground(foreground), foregroundStart);
                if (fg != kWhite) { foregroundStart = text.Length(); foreground = fg; }
                if (background != bg) Close(text, Background(background), backgroundStart);
                if (bg != kBlack) { backgroundStart = text.Length(); background = bg; }
            }
            Spannable Line() const {
                auto line = text;
                Close(line, Italic(), italicStart);
                Close(line, Underline(), underlineStart);
                Close(line, Foreground(foreground), foregroundStart);
                Close(line, Background(background), backgroundStart);
                return line;
            }
            void TrimRows() {
                while (rolled.size() >= std::size_t(std::min(rows, kMaxRows))) rolled.pop_front();
            }
            void Newline() {
                rolled.push_back(Line());
                text = {};
                for (int* start : { &italicStart, &underlineStart, &foregroundStart, &backgroundStart })
                    if (*start >= 0) *start = 0;
                TrimRows();
                currentRow = int(rolled.size());
            }
            void Backspace() {
                const int end = text.Length();
                if (end == 0) return;
                text.Delete(end - 1, end);
                for (int* start : { &italicStart, &underlineStart, &foregroundStart, &backgroundStart })
                    if (*start == end) --*start;
            }
            void Define(std::span<const std::uint8_t> p) {
                defined = true;
                visible = p[0] & 0x20;
                priority = p[0] & 7;
                relative = p[1] & 0x80;
                y = p[1] & 0x7f;
                x = p[2];
                anchor = p[3] >> 4;
                // CTA-708-E requires row/column locks regardless of the signaled flags.
                rows = (p[3] & 0xf) + 1;
                TrimRows();
                const int ws = (p[5] >> 3) & 7, ps = p[5] & 7;
                if (ws && ws != windowStyle) {
                    windowStyle = ws;
                    fill = ws == 2 || ws == 5 ? kTransparent : kBlack;
                    justification = ws == 6 ? 2 : 0;
                }
                if (ps && ps != penStyle) {
                    penStyle = ps;
                    PenAttributes(false, false);
                    PenColors(kWhite, ps >= 6 ? kTransparent : kBlack);
                }
            }
            std::optional<Cue> Build() const {
                if (!defined || !visible || (rolled.empty() && text.text.empty())) return std::nullopt;
                Spannable result;
                for (const auto& line : rolled) { result.Append(line); result.text += u'\n'; }
                result.Append(Line());
                const auto alignment = justification == 1 ? Cue::Alignment::Opposite :
                                       justification == 2 ? Cue::Alignment::Center : Cue::Alignment::Normal;
                return Cue{ .text = detail::ToAnnotatedString(result), .textAlignment = alignment,
                            .line = y / (relative ? 99.f : 74.f) * 0.9f + 0.05f,
                            .lineType = Cue::kLineTypeFraction, .lineAnchor = std::min(anchor / 3, 2),
                            .position = x / (relative ? 99.f : 209.f) * 0.9f + 0.05f,
                            .positionAnchor = anchor % 3,
                            .windowColorSet = fill != kBlack, .windowColor = fill };
            }
        };

        int C1Size(int command) {
            if (command >= 0x98) return 6; // DefineWindow
            if (command >= 0x88 && command <= 0x8d) return 1; // window masks and Delay
            switch (command) {
                case 0x90: case 0x92: return 2;
                case 0x91: return 3;
                case 0x97: return 4;
                default: return 0;
            }
        }
    }

    struct Cea708Decoder::Impl {
        int service;
        detail::CeaQueue queue;
        std::array<Window, 8> windows;
        int currentWindow = 0, previousSequence = -1;
        std::array<std::uint8_t, 127> packet{};
        std::size_t received = 0, expected = 0;

        std::vector<Cue> Display() const {
            std::array<int, 8> order{ 0, 1, 2, 3, 4, 5, 6, 7 };
            std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return windows[a].priority > windows[b].priority; });
            std::vector<Cue> result;
            for (int i : order)
                if (auto cue = windows[i].Build()) result.push_back(std::move(*cue));
            return result;
        }
        void C1(int command, std::span<const std::uint8_t> args) {
            if (command <= 0x87) { currentWindow = command - 0x80; return; }
            if (command >= 0x98) {
                currentWindow = command - 0x98;
                windows[currentWindow].Define(args);
                return;
            }
            if (command >= 0x88 && command <= 0x8c) {
                for (int i = 0; i < 8; ++i) {
                    if (!(args[0] & (1 << i))) continue;
                    auto& w = windows[i];
                    switch (command) {
                        case 0x88: w.Clear(); break;
                        case 0x89: w.visible = true; break;
                        case 0x8a: w.visible = false; break;
                        case 0x8b: w.visible = !w.visible; break;
                        case 0x8c: w = {}; break;
                    }
                }
                return;
            }
            if (command == 0x8f) { windows = {}; return; }
            auto& w = windows[currentWindow];
            if (!w.defined) return;
            // Media3 approximates pen location with a newline on row changes, and
            // does not implement delay, window borders or alternate print directions.
            switch (command) {
                case 0x90: w.PenAttributes(args[1] & 0x80, args[1] & 0x40); break;
                case 0x91: w.PenColors(Color(args[0]), Color(args[1])); break;
                case 0x92:
                    if (w.currentRow != (args[0] & 0xf)) w.Newline();
                    w.currentRow = args[0] & 0xf;
                    break;
                case 0x97:
                    w.fill = Color(args[0]);
                    w.justification = args[2] & 3;
                    break;
            }
        }
        void ProcessBlock(std::span<const std::uint8_t> block, bool& update, std::optional<std::vector<Cue>>& change) {
            const auto pop = [&] { int byte = block.front(); block = block.subspan(1); return byte; };
            while (!block.empty()) {
                int command = pop();
                if (command == 0x10) { // EXT1
                    if (block.empty()) break;
                    const int c = pop();
                    int skip = 0;
                    if (c < 0x20) skip = c / 8;
                    else if (c < 0x80) {
                        if (char16_t character = G2(c)) windows[currentWindow].text.text += character;
                        update = true;
                    } else if (c < 0x90) skip = c < 0x88 ? 4 : 5;
                    else if (c < 0xa0) {
                        if (block.empty()) break;
                        skip = pop() & 0x3f;
                    } else {
                        windows[currentWindow].text.text += c == 0xa0 ? u'㏄' : u'_';
                        update = true;
                    }
                    if (std::size_t(skip) > block.size()) break;
                    block = block.subspan(skip);
                } else if (command < 0x20) {
                    auto& w = windows[currentWindow];
                    if (command == 0x03) change = Display(); // ETX
                    else if (command == 0x08) w.Backspace();
                    else if (command == 0x0c) windows = {};
                    else if (command == 0x0d) w.Newline();
                    else if (command >= 0x11) {
                        const std::size_t skip = command >= 0x18 ? 2 : 1;
                        if (skip > block.size()) break;
                        block = block.subspan(skip);
                    }
                } else if (command >= 0x80 && command < 0xa0) {
                    const auto size = std::size_t(C1Size(command));
                    if (size > block.size()) break;
                    C1(command, block.first(size));
                    block = block.subspan(size);
                    update = true;
                } else {
                    windows[currentWindow].text.text += command == 0x7f ? u'♫' : char16_t(command);
                    update = true;
                }
            }
        }
        void Finish(std::optional<std::vector<Cue>>& change) {
            if (!expected) return;
            auto bytes = std::span(packet).first(received);
            expected = received = 0;
            bool update = false;
            while (!bytes.empty()) {
                int number = bytes.front() >> 5;
                const std::size_t size = bytes.front() & 0x1f;
                bytes = bytes.subspan(1);
                if (number == 7) {
                    if (bytes.empty()) break;
                    number = bytes.front() & 0x3f;
                    bytes = bytes.subspan(1);
                }
                if (size == 0) break;
                const auto present = std::min(size, bytes.size());
                if (number == service) ProcessBlock(bytes.first(present), update, change);
                bytes = bytes.subspan(present);
            }
            if (update) change = Display();
        }
        std::optional<std::vector<Cue>> Decode(std::span<const std::uint8_t> bytes) {
            std::optional<std::vector<Cue>> change;
            for (; bytes.size() >= 3; bytes = bytes.subspan(3)) {
                if ((bytes[0] & 6) != 6) continue;
                if (bytes[0] & 1) {
                    Finish(change); // A new start also closes a partially received packet.
                    const int seq = bytes[1] >> 6;
                    if (previousSequence >= 0 && seq != (previousSequence + 1) % 4) windows = {};
                    previousSequence = seq;
                    const int pairs = bytes[1] & 0x3f;
                    expected = 2 * (pairs ? pairs : 64) - 1;
                    packet[received++] = bytes[2];
                } else if (expected) {
                    packet[received++] = bytes[1];
                    packet[received++] = bytes[2];
                }
                if (expected && received == expected) Finish(change);
            }
            return change;
        }
    };

    Cea708Decoder::Cea708Decoder(int channel) : m_Impl(std::make_unique<Impl>(Impl{ channel == -1 ? 1 : channel })) {}
    Cea708Decoder::~Cea708Decoder() = default;
    void Cea708Decoder::Queue(std::int64_t timeUs, std::span<const std::uint8_t> data) { m_Impl->queue.Queue(timeUs, data); }
    void Cea708Decoder::QueueEndOfStream(std::int64_t timeUs) { m_Impl->queue.QueueEndOfStream(timeUs); }
    std::optional<CeaDecoderOutput> Cea708Decoder::Dequeue(std::int64_t timeUs) {
        return m_Impl->queue.Dequeue(timeUs, [&](auto sample) { return m_Impl->Decode(sample); });
    }
    void Cea708Decoder::Reset() {
        m_Impl = std::make_unique<Impl>(Impl{ .service = m_Impl->service, .previousSequence = m_Impl->previousSequence });
    }

}
