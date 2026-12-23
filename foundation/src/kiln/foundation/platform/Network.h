#pragma once

// The network, for languages other than C++ (kiln_platform.h). C++ apps use net/Http.h.

#include <kiln/Function.h>

#include "kiln/Internal.h"
#include "kiln/net/Http.h"

#include <cstdint>
#include <cstdio>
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
        // Their values, in the same order.
        std::vector<std::string> HeaderValues() const {
            std::vector<std::string> out;
            for (const auto& f : m_R.headers.Fields()) out.push_back(f.second);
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

    // A request for an engine of the app's own, and where its answer goes. Only valid in the callback.
    class HttpExchange {
    public:
        KILN_INTERNAL HttpExchange(const net::HttpRequest& request, net::HttpCall& call) : m_Request(request), m_Call(call) {}
        HttpExchange(const HttpExchange&) = delete;
        KILN_INTERNAL ~HttpExchange();
        std::string Url() const { return m_Request.url; }
        std::string Method() const { return m_Request.method; }
        // Every header to send, in order.
        std::vector<std::string> HeaderNames() const;
        // Their values, in the same order.
        std::vector<std::string> HeaderValues() const;
        // Every value of the header.
        std::vector<std::string> Header(const std::string& name) const { return m_Request.headers.All(name); }
        // What to send. For a big file, read BodyFile in parts instead: it is empty when the body is no file.
        std::vector<std::uint8_t> BodyBytes();
        std::string BodyFile() const { return m_Request.bodyFile; }
        int ConnectTimeoutMillis() const { return m_Request.connectTimeoutMs; }     // 0: no limit
        int ReadTimeoutMillis() const { return m_Request.readTimeoutMs; }
        // Nobody waits for the answer any more: return.
        bool IsCancelled() const { return m_Call.Cancelled(); }

        // The answer: its headers first, then its status, then its body in as many parts as it comes in,
        // already decoded (not gzip).
        void AddHeader(const std::string& name, const std::string& value) { m_Response.headers.Add(name, value); }
        void Respond(int status, const std::string& statusText = {});
        // False when no more is wanted: return.
        bool WriteBody(const std::vector<std::uint8_t>& bytes);
        // There is none. `problem` is one of HttpResponse's words.
        void Fail(const std::string& problem, const std::string& message);
        KILN_INTERNAL net::HttpResponse Take();
    private:
        const net::HttpRequest& m_Request;
        net::HttpCall& m_Call;
        net::HttpResponse m_Response;
        std::FILE* m_Out = nullptr;
        std::vector<std::uint8_t> m_File;
        std::int64_t m_Received = 0, m_Length = -1;
        std::string m_Problem, m_Message;
    };
    // Kiln's requests, pictures and media from the web go through `engine` from now on; none gives the
    // platform's back. It is called on background threads, for several requests at once, and returns when the
    // answer is complete. It makes one exchange: redirects come back as they are, and kiln follows them.
    void SetHttpEngine(kiln::Function<void(HttpExchange& exchange)> engine);

    // Drops what a request with `resume` kept for this file.
    void ForgetPartialHttp(const std::string& file);

    // As a value after the ? of a link: "a b" is "a+b".
    std::string UrlEncode(const std::string& value);
    // As a form sends them: "name=Ada&age=36".
    std::string FormBody(const std::vector<HttpField>& fields);

}
