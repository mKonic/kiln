#include "kiln/foundation/platform/Network.h"

#include "kiln/runtime/Flow.h"

#include <charconv>
#include <fstream>
#include <iterator>
#include <map>
#include <utility>

namespace kiln::foundation::platform {

    net::NetworkState CurrentNetwork() { return rt::CollectAsState(net::Connectivity()).Get(); }

    namespace {
        std::map<std::int64_t, rt::Job>& Transfers() {
            static auto* all = new std::map<std::int64_t, rt::Job>;
            return *all;
        }
    }
    namespace {
        const char* ProblemOf(net::HttpError::Kind k) {
            using K = net::HttpError::Kind;
            switch (k) {
                case K::InvalidUrl: return "InvalidUrl";
                case K::UnknownHost: return "UnknownHost";
                case K::Connect: return "Connect";
                case K::Timeout: return "Timeout";
                case K::Tls: return "Tls";
                case K::Cleartext: return "Cleartext";
                case K::Permission: return "Permission";
                case K::TooManyRedirects: return "TooManyRedirects";
                default: return "Io";
            }
        }
        rt::Task<> Run(net::HttpRequest r, kiln::Function<void(const HttpResponse&)> done, std::shared_ptr<const kiln::Function<void(const HttpPiece&)>> piece) {
            net::HttpResponse answer;
            std::string error, problem;
            try {
                auto fetch = net::Fetch(std::move(r));
                // On the main thread, in order, before the end of the answer; none once it is stopped.
                if (piece) fetch.state->call->bodySink = [piece, home = &rt::Dispatcher::Main(), state = std::weak_ptr(fetch.state)](int, std::int64_t, std::span<const std::uint8_t> bytes) {
                    home->PostFromAnyThread([piece, state, copy = std::vector<std::uint8_t>(bytes.begin(), bytes.end())] {
                        if (const auto s = state.lock(); s && !s->abandoned) (*piece)(HttpPiece(copy));
                    });
                    return true;
                };
                answer = co_await fetch;
            } catch (const net::HttpError& e) {
                error = e.what();
                if (error.empty()) error = "no answer";
                problem = ProblemOf(e.kind);
            }
            // Completed jobs stay in Transfers until the next request. Release the app's
            // callbacks here, not when that job's coroutine frame is finally destroyed.
            piece.reset();
            auto notify = std::move(done);
            if (notify) notify(HttpResponse(std::move(answer), std::move(error), std::move(problem)));
        }
        std::int64_t Start(const HttpRequest& t, kiln::Function<void(const HttpResponse&)> done, kiln::Function<void(std::int64_t, std::int64_t)> progress,
                           kiln::Function<void(const HttpPiece&)> piece) {
            static std::int64_t next = 0;
            net::HttpRequest r;
            r.url = t.url;
            r.method = t.method;
            for (const auto& h : t.headers) r.headers.Add(h.name, h.value);
            if (t.bodyBytes.empty()) r.body = t.body;
            else r.body.assign(t.bodyBytes.begin(), t.bodyBytes.end());
            r.bodyFile = t.bodyFile;
            if (!piece) r.responseFile = t.file;
            r.resumeDownload = t.resume;
            r.connectTimeoutMs = t.connectTimeoutMillis;
            r.readTimeoutMs = t.readTimeoutMillis;
            r.followRedirects = t.followRedirects;
            r.onProgress = std::move(progress);
            std::erase_if(Transfers(), [](const auto& e) { return e.second.Done(); });
            const std::int64_t id = ++next;
            Transfers().emplace(id, rt::Launch(rt::Dispatcher::Main(), Run(std::move(r), std::move(done),
                piece ? std::make_shared<const kiln::Function<void(const HttpPiece&)>>(std::move(piece)) : nullptr)));
            return id;
        }
    }
    std::int64_t StartHttp(const HttpRequest& t, kiln::Function<void(const HttpResponse&)> done, kiln::Function<void(std::int64_t, std::int64_t)> progress) {
        return Start(t, std::move(done), std::move(progress), {});
    }
    std::int64_t StreamHttp(const HttpRequest& t, kiln::Function<void(const HttpPiece&)> piece, kiln::Function<void(const HttpResponse&)> done) {
        return Start(t, std::move(done), {}, std::move(piece));
    }
    void StopHttp(std::int64_t id) {
        const auto it = Transfers().find(id);
        if (it == Transfers().end()) return;
        rt::Job job = std::move(it->second);
        Transfers().erase(it);
        job.Cancel();
    }

    HttpExchange::~HttpExchange() { if (m_Out) std::fclose(m_Out); }
    std::vector<std::string> HttpExchange::HeaderNames() const {
        std::vector<std::string> out;
        for (const auto& f : m_Request.headers.Fields()) out.push_back(f.first);
        return out;
    }
    std::vector<std::string> HttpExchange::HeaderValues() const {
        std::vector<std::string> out;
        for (const auto& f : m_Request.headers.Fields()) out.push_back(f.second);
        return out;
    }
    std::vector<std::uint8_t> HttpExchange::BodyBytes() {
        if (m_Request.bodyFile.empty()) return { m_Request.body.begin(), m_Request.body.end() };
        if (m_File.empty()) {
            std::ifstream in(m_Request.bodyFile, std::ios::binary);
            if (!in) Fail("Io", "cannot read " + m_Request.bodyFile);
            m_File.assign(std::istreambuf_iterator<char>(in), {});
        }
        return m_File;
    }
    void HttpExchange::Respond(int status, const std::string& statusText) {
        m_Response.status = status;
        m_Response.statusText = statusText;
        // How long the body is, unless it came packed and is not any more.
        if (const auto encoding = m_Response.headers.Get("Content-Encoding"); encoding && *encoding != "identity") {
            m_Response.headers.Remove("Content-Encoding");
            m_Response.headers.Remove("Content-Length");
        }
        if (const auto length = m_Response.headers.Get("Content-Length")) std::from_chars(length->data(), length->data() + length->size(), m_Length);
        if (m_Call.responseSink) m_Call.responseSink(status, m_Response.headers);
        if (!m_Call.bodySink && !m_Request.responseFile.empty()) {
            m_Out = std::fopen(m_Request.responseFile.c_str(), "wb");
            if (!m_Out) Fail("Io", "cannot write " + m_Request.responseFile);
        }
    }
    bool HttpExchange::WriteBody(const std::vector<std::uint8_t>& bytes) {
        if (m_Response.status == 0 && m_Problem.empty()) Fail("Io", "the engine wrote a body before it gave a status");
        if (!m_Problem.empty() || m_Call.Cancelled()) return false;
        if (m_Call.bodySink && m_Response.Ok()) {
            bool wanted = false;
            try {
                wanted = m_Call.bodySink(m_Response.status, m_Length, bytes);
            } catch (const std::exception& e) { Fail("Io", e.what()); }
            if (!wanted) {
                Fail("Io", "stream consumer stopped");
                return false;
            }
        } else if (m_Out) {
            if (std::fwrite(bytes.data(), 1, bytes.size(), m_Out) != bytes.size()) {
                Fail("Io", "cannot write " + m_Request.responseFile);
                return false;
            }
        } else {
            m_Response.body.append(bytes.begin(), bytes.end());
        }
        return m_Call.Progress(m_Received += std::int64_t(bytes.size()), m_Length);
    }
    void HttpExchange::Fail(const std::string& problem, const std::string& message) {
        if (!m_Problem.empty()) return;     // the first says why
        m_Problem = problem.empty() ? "Io" : problem;
        m_Message = message.empty() ? "no answer" : message;
    }
    net::HttpResponse HttpExchange::Take() {
        using K = net::HttpError::Kind;
        if (m_Call.Cancelled()) throw net::HttpError(K::Cancelled, "cancelled");
        if (m_Out && std::fclose(std::exchange(m_Out, nullptr)) != 0) Fail("Io", "cannot write " + m_Request.responseFile);
        if (m_Problem.empty() && m_Response.status == 0) Fail("Io", "the engine gave no answer");
        if (!m_Problem.empty()) {
            for (const K k : { K::InvalidUrl, K::UnknownHost, K::Connect, K::Timeout, K::Tls, K::Cleartext, K::Permission, K::TooManyRedirects })
                if (m_Problem == ProblemOf(k)) throw net::HttpError(k, m_Message);
            throw net::HttpError(K::Io, m_Message);
        }
        m_Response.url = m_Request.url;
        return std::move(m_Response);
    }
    void SetHttpEngine(kiln::Function<void(HttpExchange& exchange)> engine) {
        struct Own final : net::HttpEngine {
            explicit Own(kiln::Function<void(HttpExchange&)> f) : run(std::move(f)) {}
            net::HttpResponse Execute(const net::HttpRequest& request, net::HttpCall& call) override {
                HttpExchange exchange(request, call);
                try {
                    run(exchange);
                } catch (const std::exception& e) { exchange.Fail("Io", e.what()); }
                return exchange.Take();
            }
            kiln::Function<void(HttpExchange&)> run;
        };
        net::SetHttpEngine(engine ? std::make_shared<Own>(std::move(engine)) : nullptr);
    }

    std::string UrlEncode(const std::string& value) { return net::UrlEncode(value); }
    void ForgetPartialHttp(const std::string& file) { net::ForgetPartialDownload(file); }
    std::string FormBody(const std::vector<HttpField>& fields) {
        std::vector<std::pair<std::string, std::string>> all;
        for (const auto& f : fields) all.emplace_back(f.name, f.value);
        return net::FormBody(all);
    }

}
