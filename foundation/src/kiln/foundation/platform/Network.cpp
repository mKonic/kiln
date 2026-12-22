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
    std::int64_t StartTransfer(const Transfer& t, kiln::Function<void(const TransferAnswer&)> done, kiln::Function<void(std::int64_t, std::int64_t)> progress) {
        static std::int64_t next = 0;
        net::HttpRequest r;
        r.url = t.url;
        r.method = t.method;
        for (const auto& h : t.headers) r.headers.Add(h.name, h.value);
        r.body = t.body;
        r.bodyFile = t.bodyFile;
        r.responseFile = t.file;
        r.connectTimeoutMs = t.connectTimeoutMillis;
        r.readTimeoutMs = t.readTimeoutMillis;
        r.followRedirects = t.followRedirects;
        r.onProgress = std::move(progress);
        std::erase_if(Transfers(), [](const auto& e) { return e.second.Done(); });
        const std::int64_t id = ++next;
        Transfers().emplace(id, rt::Launch(rt::Dispatcher::Main(), [](net::HttpRequest r, kiln::Function<void(const TransferAnswer&)> done) -> rt::Task<> {
            net::HttpResponse answer;
            std::string error;
            try {
                answer = co_await net::Fetch(std::move(r));
            } catch (const net::HttpError& e) {
                error = e.what();
                if (error.empty()) error = "no answer";
            }
            if (done) done(TransferAnswer(std::move(answer), std::move(error)));
        }(std::move(r), std::move(done))));
        return id;
    }
    void StopTransfer(std::int64_t id) {
        const auto it = Transfers().find(id);
        if (it == Transfers().end()) return;
        rt::Job job = std::move(it->second);
        Transfers().erase(it);
        job.Cancel();
    }

    std::string UrlEncode(const std::string& value) { return net::UrlEncode(value); }
    std::string FormBody(const std::vector<Field>& fields) {
        std::vector<std::pair<std::string, std::string>> all;
        for (const auto& f : fields) all.emplace_back(f.name, f.value);
        return net::FormBody(all);
    }

}
