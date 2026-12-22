#pragma once

// The network, for languages other than C++ (kiln_platform.h). C++ apps use net/Http.h.

#include <kiln/Function.h>

#include "kiln/Internal.h"
#include "kiln/net/Http.h"

#include <cstdint>
#include <string>
#include <vector>

namespace kiln::foundation::platform {

    // The network the phone uses now; content that asks runs again when it is another. Needs
    // android.permission.ACCESS_NETWORK_STATE: without it, there seems to be one.
    net::NetworkState CurrentNetwork();

    // A name and its value: of a form, or of a header.
    struct HttpField {
        std::string name, value;
    };
    struct HttpRequest {
        std::string url;
        std::string method = "GET";
        std::vector<HttpField> headers;
        std::string body;               // text to send, or
        std::string bodyFile;           // a file to send
        std::string file;               // where the answer goes; into `body` of the answer when empty
        int connectTimeoutMillis = 10000, readTimeoutMillis = 10000;       // 0: no limit
        bool followRedirects = true;
        std::vector<std::uint8_t> bodyBytes;  // binary body instead of text, including zero bytes
        // For a file: what arrived before it broke or was stopped is kept beside it, and the same request goes on
        // from there. The file is there once it is whole.
        bool resume = false;
    };
    class HttpResponse {
    public:
        explicit HttpResponse(net::HttpResponse r, std::string error, std::string problem = {})
            : m_R(std::move(r)), m_Error(std::move(error)), m_Problem(std::move(problem)) {}
        // An answer from 200 to 299.
        bool IsOk() const { return m_Error.empty() && m_R.Ok(); }
        int Status() const { return m_R.status; }          // 0 without an answer
        std::string StatusText() const { return m_R.statusText; }
        std::string Error() const { return m_Error; }      // why there is none
        std::string Url() const { return m_R.url; }        // after redirects
        std::string Body() const { return m_R.body; }
        // The same, when it is not text.
        std::vector<std::uint8_t> BodyBytes() const { return { m_R.body.begin(), m_R.body.end() }; }
        // Why there is none, in a word: "UnknownHost", "Connect", "Timeout", "Tls", "Cleartext", "Permission",
        // "InvalidUrl", "TooManyRedirects", "Io".
        std::string Problem() const { return m_Problem; }
        // Every header, in order.
        std::vector<std::string> HeaderNames() const {
            std::vector<std::string> out;
            for (const auto& f : m_R.headers.Fields()) out.push_back(f.first);
            return out;
        }
        // Every value of the header.
        std::vector<std::string> Header(const std::string& name) const { return m_R.headers.All(name); }
    private:
        net::HttpResponse m_R;
        std::string m_Error, m_Problem;
    };
    // Goes on when the content goes. `progress` gets the bytes so far and all there will be, -1 when that is
    // not known. Gives a number for StopHttp, after which neither is called.
    std::int64_t StartHttp(const HttpRequest& request, kiln::Function<void(const HttpResponse& answer)> done,
                               kiln::Function<void(std::int64_t received, std::int64_t total)> progress = {});
    // A part of an answer, only valid in the callback that is given it.
    class HttpPiece {
    public:
        KILN_INTERNAL explicit HttpPiece(std::vector<std::uint8_t> b) : m_B(std::move(b)) {}
        HttpPiece(const HttpPiece&) = delete;
        int Size() const { return int(m_B.size()); }
        std::vector<std::uint8_t> Bytes() const { return m_B; }
        // A piece can end in the middle of a letter.
        std::string Text() const { return { m_B.begin(), m_B.end() }; }
    private:
        std::vector<std::uint8_t> m_B;
    };
    // The same, but a good answer comes in pieces as it arrives, not at its end, and then has no body. One from
    // 300 on has it as usual.
    std::int64_t StreamHttp(const HttpRequest& request, kiln::Function<void(const HttpPiece& piece)> onPiece, kiln::Function<void(const HttpResponse& answer)> done);
    void StopHttp(std::int64_t request);

    // Drops what a request with `resume` kept for this file.
    void ForgetPartialHttp(const std::string& file);

    // As a value after the ? of a link: "a b" is "a+b".
    std::string UrlEncode(const std::string& value);
    // As a form sends them: "name=Ada&age=36".
    std::string FormBody(const std::vector<HttpField>& fields);

}
