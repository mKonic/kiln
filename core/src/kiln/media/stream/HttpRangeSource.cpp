#include "kiln/media/stream/HttpRangeSource.h"

#include <algorithm>
#include <charconv>
#include <cstring>

namespace kiln::media::stream {

    namespace {
        // One cache page amortizes the small reads made by EBML and MP4 parsers.
        constexpr std::uint64_t kPageSize = 64 * 1024;
        struct ContentRange { std::uint64_t first, last, total; };
        std::optional<ContentRange> ParseContentRange(std::string_view value) {
            if (!value.starts_with("bytes ")) return {};
            value.remove_prefix(6);
            const char* p = value.data();
            const char* const end = p + value.size();
            ContentRange out{};
            for (auto [dest, delim] : { std::pair{ &out.first, '-' }, { &out.last, '/' }, { &out.total, '\0' } }) {
                auto [next, ec] = std::from_chars(p, end, *dest);
                if (ec != std::errc() || (delim ? next == end || *next != delim : next != end)) return {};
                p = delim ? next + 1 : next;
            }
            if (out.first > out.last || out.last >= out.total) return {};
            return out;
        }
        bool StrongEtag(std::string_view value) { return value.size() >= 2 && value.front() == '"' && value.back() == '"'; }
    }

    HttpRangeSource::HttpRangeSource(std::shared_ptr<net::HttpEngine> engine, std::string uri)
        : m_Engine(std::move(engine)), m_Uri(std::move(uri)) {}

    void HttpRangeSource::Cancel() {
        std::shared_ptr<net::HttpCall> call;
        {
            std::lock_guard lock(m_Mutex);
            m_Cancelled = true;
            call = m_Call;
        }
        if (call) call->Cancel();
    }

    std::uint64_t HttpRangeSource::Open() {
        {
            std::lock_guard lock(m_Mutex);
            if (m_Cancelled) return 0;
        }
        return (m_Length || Load(0)) && !m_Failed ? m_Length : 0;
    }

    std::size_t HttpRangeSource::ReadAt(std::uint64_t position, std::span<std::uint8_t> bytes) {
        if (bytes.empty() || !Open() || position >= m_Length) return 0;
        // Return the portion of the request in this page. Both container readers
        // handle partial reads, so do not queue work for bytes not yet requested.
        if ((position < m_PageStart || position - m_PageStart >= m_Page.size()) && !Load(position / kPageSize * kPageSize)) return 0;
        const auto offset = std::size_t(position - m_PageStart);
        if (offset >= m_Page.size()) return 0;
        const auto count = std::min(bytes.size(), m_Page.size() - offset);
        std::memcpy(bytes.data(), m_Page.data() + offset, count);
        return count;
    }

    bool HttpRangeSource::Load(std::uint64_t first) {
        if (m_Failed || !m_Engine || (m_Length && first >= m_Length)) return false;
        const auto count = m_Length ? std::min(kPageSize, m_Length - first) : kPageSize;
        const auto last = first + count - 1;
        net::HttpRequest request{ .url = m_Uri };
        request.headers.Set("Range", "bytes=" + std::to_string(first) + "-" + std::to_string(last));
        request.headers.Set("Accept-Encoding", "identity");
        if (!m_Validator.empty()) request.headers.Set("If-Range", m_Validator);
        auto call = std::make_shared<net::HttpCall>();
        {
            std::lock_guard lock(m_Mutex);
            if (m_Cancelled) return false;
            m_Call = call;
        }
        // Bound memory even if the server ignores Range or sends a misleading length.
        call->progressSink = [&, limit = std::int64_t(count)](std::int64_t received, std::int64_t total) {
            if (received > limit || total > limit) call->Cancel();
        };
        net::HttpResponse response;
        try {
            int priorStatus = 0;
            for (int redirects = 0;; ++redirects) {
                response = m_Engine->Execute(request, *call);
                if (call->Cancelled()) break;
                auto next = net::detail::FollowUp(request, response, priorStatus);
                if (!next || redirects == 20) break;
                priorStatus = response.status;
                request = std::move(*next);
            }
        } catch (const net::HttpError&) {}
        call->SetAbort(nullptr);
        {
            std::lock_guard lock(m_Mutex);
            m_Call.reset();
            if (m_Cancelled || call->Cancelled()) { m_Failed = true; return false; }
        }
        const auto encoding = response.headers.Get("Content-Encoding");
        const auto field = response.headers.Get("Content-Range");
        const auto range = field ? ParseContentRange(*field) : std::nullopt;
        if (response.status != 206 || (encoding && *encoding != "identity") || !range || range->first != first ||
            range->last != std::min(last, range->total - 1) || response.body.size() != range->last - first + 1 ||
            (m_Length && m_Length != range->total)) {
            m_Failed = true;
            return false;
        }
        if (m_Length) {
            if (!m_ValidatorName.empty()) {
                auto value = response.headers.Get(m_ValidatorName);
                if (value && *value != m_Validator) { m_Failed = true; return false; }
            }
        } else {
            if (auto tag = response.headers.Get("ETag"); tag && StrongEtag(*tag)) {
                m_ValidatorName = "ETag";
                m_Validator = std::move(*tag);
            } else if (auto date = response.headers.Get("Last-Modified")) {
                m_ValidatorName = "Last-Modified";
                m_Validator = std::move(*date);
            }
        }
        m_Uri = std::move(request.url);
        m_Length = range->total;
        m_PageStart = first;
        m_Page = std::move(response.body);
        return true;
    }

}
