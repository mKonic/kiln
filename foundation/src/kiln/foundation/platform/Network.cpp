#include "kiln/foundation/platform/Network.h"

#include "kiln/runtime/Flow.h"

#include <map>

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

    std::string UrlEncode(const std::string& value) { return net::UrlEncode(value); }
    void ForgetPartialHttp(const std::string& file) { net::ForgetPartialDownload(file); }
    std::string FormBody(const std::vector<HttpField>& fields) {
        std::vector<std::pair<std::string, std::string>> all;
        for (const auto& f : fields) all.emplace_back(f.name, f.value);
        return net::FormBody(all);
    }

}
