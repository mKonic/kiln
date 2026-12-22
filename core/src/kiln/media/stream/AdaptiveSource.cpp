#include "kiln/media/stream/AdaptiveSource.h"


#include <algorithm>
#include <chrono>
#include <regex>
#include <string_view>

namespace kiln::media::stream {

    namespace {
        std::string Lower(std::string_view s) {
            std::string out(s);
            for (char& c : out) c = char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
            return out;
        }
        // The URI's path without query or fragment, lower case.
        std::string PathOf(const std::string& uri) {
            std::string_view s = uri;
            if (auto q = s.find_first_of("?#"); q != std::string_view::npos) s = s.substr(0, q);
            return Lower(s);
        }
        bool EndsWith(std::string_view s, std::string_view suffix) { return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix; }
    }

    // --- fetching ------------------------------------------------------------------------------
    namespace {
        net::HttpRequest RangeRequest(const std::string& url, std::int64_t offset, std::int64_t length) {
            net::HttpRequest request;
            request.url = url;
            if (offset != 0 || length != kLengthUnset)
                request.headers.Set("Range", "bytes=" + std::to_string(offset) + "-" + (length != kLengthUnset ? std::to_string(offset + length - 1) : std::string()));
            return request;
        }
    }

    // The final response (any status), its bytes reported to the bandwidth meter.
    net::HttpResponse SegmentFetcher::Request(net::HttpRequest current, net::HttpCall& c) {
        if (!m_Engine) throw net::HttpError(net::HttpError::Kind::NoEngine, "kiln: no HTTP engine");
        TransferListener* listener = m_Meter ? m_Meter->GetTransferListener() : nullptr;
        std::int64_t reported = 0;
        c.progressSink = [&](std::int64_t received, std::int64_t) {
            if (listener && received > reported) listener->OnBytesTransferred(true, int(received - reported));
            reported = std::max(reported, received);
        };
        struct EndTransfer {
            TransferListener* listener;
            net::HttpCall& call;
            bool started = false;
            ~EndTransfer() {
                call.progressSink = nullptr;
                if (listener && started) listener->OnTransferEnd(true);
            }
        } end{ listener, c };
        int prior = 0;
        for (int followUps = 0;;) {
            if (c.Cancelled()) throw net::HttpError(net::HttpError::Kind::Cancelled, "cancelled");
            if (listener && !end.started) {
                listener->OnTransferStart(true);
                end.started = true;
            }
            net::HttpResponse response = m_Engine->Execute(current, c);
            std::optional<net::HttpRequest> next = net::detail::FollowUp(current, response, prior);
            if (!next) {
                // Bytes the engine did not report as progress still count.
                if (listener && std::int64_t(response.body.size()) > reported) listener->OnBytesTransferred(true, int(response.body.size() - std::size_t(reported)));
                if (response.url.empty()) response.url = current.url;
                return response;
            }
            if (++followUps > 20) throw net::HttpError(net::HttpError::Kind::TooManyRedirects, "Too many follow-up requests: " + std::to_string(followUps));
            prior = response.status;
            current = std::move(*next);
        }
    }

    std::vector<std::uint8_t> SegmentFetcher::Get(const std::string& url, std::int64_t offset, std::int64_t length, net::HttpCall* call, std::string* finalUrl) {
        net::HttpCall ownCall;
        const net::HttpResponse response = Request(RangeRequest(url, offset, length), call ? *call : ownCall);
        if (!response.Ok()) throw HttpStatusError(response.status, url);
        if (finalUrl) *finalUrl = response.url;
        std::vector<std::uint8_t> bytes(response.body.begin(), response.body.end());
        // A server that ignores Range sends the whole resource (200 instead of 206).
        if (response.status == 200 && (offset != 0 || length != kLengthUnset) && !response.headers.Contains("Content-Range")) {
            if (std::int64_t(bytes.size()) < offset) throw HttpStatusError(416, url);
            const std::int64_t n = length == kLengthUnset ? std::int64_t(bytes.size()) - offset : std::min<std::int64_t>(length, std::int64_t(bytes.size()) - offset);
            bytes = std::vector<std::uint8_t>(bytes.begin() + offset, bytes.begin() + offset + n);
        }
        return bytes;
    }

    void SegmentFetcher::Stream(const std::string& url, std::int64_t offset, std::int64_t length, const Sink& sink, net::HttpCall* call) {
        net::HttpCall ownCall;
        net::HttpCall& c = call ? *call : ownCall;
        net::HttpRequest request = RangeRequest(url, offset, length);
        request.headers.Set("Accept-Encoding", "identity");   // a range is of the bytes as sent
        const bool ranged = request.headers.Contains("Range");
        std::int64_t position = 0, delivered = 0;
        // A server that ignores Range sends the whole resource (200 instead of 206): only the
        // bytes asked for are passed on.
        auto receive = [&](int status, std::int64_t total, std::span<const std::uint8_t> bytes) {
            if (ranged && status == 200) {
                const std::int64_t skip = std::clamp<std::int64_t>(offset - position, 0, std::int64_t(bytes.size()));
                position += std::int64_t(bytes.size());
                bytes = bytes.subspan(std::size_t(skip));
                total = total < 0 ? -1 : std::max<std::int64_t>(total - offset, 0);
            }
            if (length != kLengthUnset) {
                total = length;
                bytes = bytes.first(std::size_t(std::min<std::int64_t>(std::int64_t(bytes.size()), length - delivered)));
            }
            delivered += std::int64_t(bytes.size());
            if (!bytes.empty()) sink(bytes, total);
        };
        bool streamed = false;
        struct Reset {
            net::HttpCall& call;
            ~Reset() { call.bodySink = {}; }
        } reset{ c };
        c.bodySink = [&](int status, std::int64_t total, std::span<const std::uint8_t> bytes) {
            streamed = true;
            receive(status, total, bytes);
            return !c.Cancelled();
        };
        const net::HttpResponse response = Request(std::move(request), c);
        if (!response.Ok()) {
            // Asked for what follows the last byte (DefaultHttpDataSource.open): there is nothing.
            if (response.status == 416 && length == kLengthUnset)
                if (const auto range = response.headers.Get("Content-Range"); range && *range == "bytes */" + std::to_string(offset)) return;
            throw HttpStatusError(response.status, url);
        }
        // An engine that gathers the body all the same.
        if (!streamed && !response.body.empty())
            receive(response.status, std::int64_t(response.body.size()), std::span(reinterpret_cast<const std::uint8_t*>(response.body.data()), response.body.size()));
        if (ranged && response.status == 200 && std::max<std::int64_t>(position, 0) < offset) throw HttpStatusError(416, url);
    }

    // --- AdaptiveSource ------------------------------------------------------------------------
    AdaptiveSource::AdaptiveSource(Protocol protocol, std::shared_ptr<SegmentFetcher> fetcher, std::function<std::int64_t()> nowUnixTimeMs)
        : m_Protocol(protocol), m_Fetcher(std::move(fetcher)), m_NowUnixTimeMs(std::move(nowUnixTimeMs)) {}

    std::int64_t AdaptiveSource::NowUnixTimeMs() const {
        if (m_NowUnixTimeMs) return m_NowUnixTimeMs();
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }
    std::int64_t AdaptiveSource::NowElapsedMs() const {
        if (m_NowUnixTimeMs) return m_NowUnixTimeMs();
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    std::vector<std::uint8_t> AdaptiveSource::Key(const std::string& url, net::HttpCall* call) {
        {
            std::lock_guard lock(m_KeyMutex);
            if (auto it = m_Keys.find(url); it != m_Keys.end()) return it->second;
        }
        std::vector<std::uint8_t> key = m_Fetcher->Get(url, 0, kLengthUnset, call);
        if (key.size() != 16) throw ParserException("an AES-128 key is not 16 bytes: " + url);
        std::lock_guard lock(m_KeyMutex);
        // Upstream's cache holds the last keys (FullSegmentEncryptionKeyCache, 4 entries).
        if (m_Keys.size() >= 4) m_Keys.erase(m_Keys.begin());
        m_Keys[url] = key;
        return key;
    }

    SegmentContainer InferHlsContainer(const std::string& url) {
        const std::string path = PathOf(url);
        for (const char* e : { ".aac", ".ac3", ".ec3", ".eac3", ".ac4", ".mp3", ".adts" })
            if (EndsWith(path, e)) return SegmentContainer::PackedAudio;
        for (const char* e : { ".vtt", ".webvtt" })
            if (EndsWith(path, e)) return SegmentContainer::WebVtt;
        for (const char* e : { ".mp4", ".m4s", ".m4a", ".m4v", ".mp4a", ".mp4v", ".cmfv", ".cmfa", ".cmft", ".fmp4", ".cmf" })
            if (EndsWith(path, e) || path.find(std::string(e) + "_") != std::string::npos) return SegmentContainer::Mp4;
        if (EndsWith(path, ".webm")) return SegmentContainer::WebM;
        return SegmentContainer::Ts;   // .ts and anything else, as DefaultHlsExtractorFactory's fallback
    }

    std::optional<AdaptiveSource::Protocol> AdaptiveSource::InferProtocol(const std::string& uri, const std::string& mimeType) {
        const std::string mime = Lower(mimeType);
        if (mime == "application/x-mpegurl" || mime == "application/vnd.apple.mpegurl") return Protocol::Hls;
        if (mime == "application/dash+xml") return Protocol::Dash;
        if (mime == "application/vnd.ms-sstr+xml") return Protocol::SmoothStreaming;
        // The URI's path (Uri.getPath): after the authority, without the query or fragment.
        std::string_view path = uri;
        if (auto q = path.find_first_of("?#"); q != std::string_view::npos) path = path.substr(0, q);
        if (auto scheme = path.find("://"); scheme != std::string_view::npos) {
            const auto slash = path.find('/', scheme + 3);
            path = slash == std::string_view::npos ? std::string_view() : path.substr(slash);
        }
        const std::string lower = Lower(path);
        const std::string last = lower.substr(lower.rfind('/') == std::string::npos ? 0 : lower.rfind('/') + 1);
        if (auto dot = last.rfind('.'); dot != std::string::npos) {
            const std::string extension = last.substr(dot + 1);
            if (extension == "m3u8" || extension == "m3u") return Protocol::Hls;
            if (extension == "mpd") return Protocol::Dash;
            if (extension == "ism" || extension == "isml") return Protocol::SmoothStreaming;
        }
        // ISM_PATH_PATTERN: (?:.*\.)?isml?(?:/(manifest(.*))?)?
        static const std::regex ism(R"((?:.*\.)?isml?(?:/(manifest(.*))?)?)", std::regex::icase);
        std::smatch match;
        const std::string whole(path);
        if (std::regex_match(whole, match, ism)) {
            if (match[2].matched) {
                const std::string extensions = match[2].str();
                if (extensions.find("format=mpd-time-csf") != std::string::npos) return Protocol::Dash;
                if (extensions.find("format=m3u8-aapl") != std::string::npos) return Protocol::Hls;
            }
            return Protocol::SmoothStreaming;
        }
        return std::nullopt;
    }

}
