// Atrium's HTTP engine: libatrium's at_http_get, which is all its SDK has.
#include "kiln/net/Http.h"

#include <atrium/net.h>

#include <cstdio>
#include <vector>

namespace kiln::net {

    namespace {
        class AtriumEngine final : public HttpEngine {
        public:
            HttpResponse Execute(const HttpRequest& request, HttpCall& call) override {
                if (request.method != "GET" || !request.body.empty() || !request.bodyFile.empty())
                    throw HttpError(HttpError::Kind::Io, "Atrium's SDK sends GET requests only");
                std::vector<std::string> lines;
                for (const auto& [name, value] : request.headers.Fields()) lines.push_back(name + ": " + value);
                std::vector<const char*> headers;
                for (const auto& line : lines) headers.push_back(line.c_str());
                headers.push_back(nullptr);
                AtHttpResponse got{};
                got.size = sizeof got;
                const bool ok = at_http_get(request.url.c_str(), headers.data(), request.readTimeoutMs, &got);
                struct Free { AtHttpResponse& r; ~Free() { at_http_response_free(&r); } } free{ got };
                if (call.Cancelled()) throw HttpError(HttpError::Kind::Cancelled, "cancelled");
                if (!ok) throw HttpError(HttpError::Kind::Connect, got.error);
                HttpResponse out;
                out.status = got.status;
                out.url = request.url;
                const std::span<const std::uint8_t> body(reinterpret_cast<const std::uint8_t*>(got.body), got.body_length);
                if (call.bodySink && out.Ok()) call.bodySink(out.status, std::int64_t(body.size()), body);
                else if (!request.responseFile.empty() && out.Ok()) {
                    FILE* f = std::fopen(request.responseFile.c_str(), "wb");
                    const bool written = f && std::fwrite(body.data(), 1, body.size(), f) == body.size();
                    if (f) std::fclose(f);
                    if (!written) throw HttpError(HttpError::Kind::Io, "cannot write " + request.responseFile);
                } else out.body.assign(got.body, got.body_length);
                return out;
            }
        };
    }

    std::shared_ptr<HttpEngine> PlatformHttpEngine() { return std::make_shared<AtriumEngine>(); }

}
