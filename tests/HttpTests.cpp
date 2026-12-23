// net::Fetch against a server on the loopback interface (the desktop engine), and against a
// test engine for what a real server cannot be made to do.
#include "Check.h"

#include "kiln/net/Http.h"

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

using namespace kiln;
using namespace kiln::net;

namespace {
    // One request per connection; answers by path.
    class Server {
    public:
        Server() {
            m_Listen = ::socket(AF_INET, SOCK_STREAM, 0);
            int one = 1;
            ::setsockopt(m_Listen, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            ::bind(m_Listen, reinterpret_cast<sockaddr*>(&addr), sizeof addr);
            socklen_t len = sizeof addr;
            ::getsockname(m_Listen, reinterpret_cast<sockaddr*>(&addr), &len);
            m_Port = ntohs(addr.sin_port);
            ::listen(m_Listen, 16);
            m_Thread = std::thread([this] { Run(); });
        }
        ~Server() {
            m_Stop = true;
            ::shutdown(m_Listen, SHUT_RDWR);
            ::close(m_Listen);
            m_Thread.join();
        }
        std::string Url(const std::string& path) const { return "http://127.0.0.1:" + std::to_string(m_Port) + path; }
        std::atomic<int> slowAborted{ 0 };
        std::atomic<int> edition{ 0 }, asked{ 0 };
        std::atomic<std::size_t> lastFrom{ 0 };
        std::atomic<bool> whole{ false };

    private:
        void Run() {
            while (!m_Stop) {
                const int fd = ::accept(m_Listen, nullptr, nullptr);
                if (fd < 0) break;
                Serve(fd);
                ::close(fd);
            }
        }
        static void Send(int fd, const std::string& s) {
            std::size_t done = 0;
            while (done < s.size()) {
                const ssize_t n = ::send(fd, s.data() + done, s.size() - done, MSG_NOSIGNAL);
                if (n <= 0) return;
                done += std::size_t(n);
            }
        }
        static std::string Reply(int status, const std::string& text, const std::string& body, const std::string& extra = "") {
            return "HTTP/1.1 " + std::to_string(status) + " " + text + "\r\nContent-Length: " + std::to_string(body.size()) +
                   "\r\nConnection: close\r\n" + extra + "\r\n" + body;
        }
        void Serve(int fd) {
            std::string in;
            char buf[4096];
            std::size_t headEnd = std::string::npos;
            while (headEnd == std::string::npos) {
                const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
                if (n <= 0) return;
                in.append(buf, std::size_t(n));
                headEnd = in.find("\r\n\r\n");
            }
            const std::string head = in.substr(0, headEnd);
            std::string body = in.substr(headEnd + 4);
            std::size_t length = 0;
            if (const auto at = head.find("Content-Length: "); at != std::string::npos) length = std::stoul(head.substr(at + 16));
            while (body.size() < length) {
                const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
                if (n <= 0) return;
                body.append(buf, std::size_t(n));
            }
            const std::string method = head.substr(0, head.find(' '));
            const std::string path = head.substr(method.size() + 1, head.find(' ', method.size() + 1) - method.size() - 1);
            if (path == "/hello") Send(fd, Reply(200, "OK", "hello", "Content-Type: text/plain\r\nX-Twice: a\r\nx-twice: b\r\n"));
            else if (path == "/echo") {
                std::string token;
                if (const auto at = head.find("X-Token: "); at != std::string::npos) token = head.substr(at + 9, head.find("\r\n", at) - at - 9);
                std::string type;
                if (const auto at = head.find("Content-Type: "); at != std::string::npos) type = head.substr(at + 14, head.find("\r\n", at) - at - 14);
                Send(fd, Reply(200, "OK", method + "|" + token + "|" + type + "|" + body));
            }
            else if (path == "/missing") Send(fd, Reply(404, "Not Found", "nothing here"));
            else if (path == "/redirect") Send(fd, Reply(302, "Found", "", "Location: /hello\r\n"));
            else if (path == "/loop") Send(fd, Reply(302, "Found", "", "Location: /loop\r\n"));
            else if (path == "/big") {
                const std::string big(300000, 'x');
                Send(fd, Reply(200, "OK", big));
            }
            else if (path == "/file") {
                // 300000 bytes, of which one answer brings a third; the file is another one when `edition` changes.
                ++asked;
                const std::string all(300000, char('a' + edition % 26)), tag = "\"" + std::to_string(edition) + "\"";
                std::size_t from = 0;
                if (const auto at = head.find("Range: bytes="); at != std::string::npos && head.find("If-Range: " + tag) != std::string::npos)
                    from = std::stoul(head.substr(at + 13));
                lastFrom = from;
                if (from >= all.size()) { Send(fd, Reply(416, "Range Not Satisfiable", "", "Content-Range: bytes */300000\r\n")); return; }
                Send(fd, "HTTP/1.1 " + std::string(from ? "206 Partial Content" : "200 OK") + "\r\nContent-Length: " + std::to_string(all.size() - from) +
                    "\r\n" + (from ? "Content-Range: bytes " + std::to_string(from) + "-299999/300000\r\n" : std::string()) + "ETag: " + tag + "\r\nConnection: close\r\n\r\n" +
                    all.substr(from, whole ? std::string::npos : 100000));
            }
            else if (path == "/slow") {
                // Headers, then nothing until the client goes away.
                Send(fd, "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n");
                for (int i = 0; i < 300 && !m_Stop; ++i) {
                    char c;
                    if (::recv(fd, &c, 1, MSG_DONTWAIT) == 0) { ++slowAborted; break; }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            }
            else Send(fd, Reply(500, "Server Error", ""));
        }
        int m_Listen = -1;
        int m_Port = 0;
        std::atomic<bool> m_Stop{ false };
        std::thread m_Thread;
    };

    struct Outcome {
        std::optional<HttpResponse> response;
        std::optional<HttpError::Kind> error;
        std::string message;
    };
    rt::Task<> Run(HttpRequest request, std::shared_ptr<Outcome> out) {
        try {
            out->response = co_await Fetch(std::move(request));
        } catch (const HttpError& e) {
            out->error = e.kind;
            out->message = e.what();
        }
    }
    void Pump(const rt::Job& job, int millis = 5000) {
        for (int i = 0; i < millis && !job.Done(); ++i) {
            rt::Dispatcher::Main().RunPending();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    Outcome Do(HttpRequest request) {
        auto out = std::make_shared<Outcome>();
        rt::Job job = rt::Launch(rt::Dispatcher::Main(), Run(std::move(request), out));
        Pump(job);
        CHECK(job.Done());
        return *out;
    }
}

TEST(HttpHeadersCompareNamesWithoutCase) {
    Headers h{ { "Content-Type", "text/plain" }, { "X-A", "1" } };
    h.Add("x-a", "2");
    CHECK(h.Get("content-type") == std::optional<std::string>("text/plain"));
    CHECK(h.All("X-A") == (std::vector<std::string>{ "1", "2" }));
    h.Set("X-a", "3");
    CHECK(h.All("x-a") == std::vector<std::string>{ "3" } && !h.Contains("missing"));
    CHECK(FormBody({ { "q", "a b&c" }, { "n", "é" } }) == "q=a+b%26c&n=%C3%A9");
}

// Against the loopback server: the desktop engine (libcurl). On Android the engine is the
// platform's, which only an app process has.
#if !defined(__ANDROID__)
TEST(HttpFetchGetsAResponse) {
    Server server;
    Outcome o = Do({ .url = server.Url("/hello") });
    CHECK(o.response && o.response->status == 200 && o.response->Ok());
    if (!o.response) return;
    CHECK(o.response->body == "hello" && o.response->statusText == "OK");
    CHECK(o.response->headers.Get("content-type") == std::optional<std::string>("text/plain"));
    CHECK(o.response->headers.All("X-Twice") == (std::vector<std::string>{ "a", "b" }));
    CHECK(o.response->url == server.Url("/hello"));
}

TEST(HttpFetchSendsMethodHeadersAndBody) {
    Server server;
    Outcome post = Do({ .url = server.Url("/echo"), .method = "POST", .headers = { { "X-Token", "abc" }, { "Content-Type", "application/json" } }, .body = "{\"a\":1}" });
    CHECK(post.response && post.response->body == "POST|abc|application/json|{\"a\":1}");
    Outcome put = Do({ .url = server.Url("/echo"), .method = "PUT", .body = "data" });
    CHECK(put.response && put.response->body == "PUT||application/x-www-form-urlencoded|data");
    Outcome del = Do({ .url = server.Url("/echo"), .method = "DELETE" });
    CHECK(del.response && del.response->body == "DELETE|||");
    Outcome patch = Do({ .url = server.Url("/echo"), .method = "PATCH", .body = "p" });
    CHECK(patch.response && patch.response->body == "PATCH||application/x-www-form-urlencoded|p");
    // A body from a file.
    const std::string file = "/tmp/kiln-http-upload-" + std::to_string(::getpid());
    if (FILE* f = std::fopen(file.c_str(), "wb")) { std::fputs("from a file", f); std::fclose(f); }
    Outcome upload = Do({ .url = server.Url("/echo"), .method = "PUT", .bodyFile = file });
    CHECK(upload.response && upload.response->body == "PUT||application/x-www-form-urlencoded|from a file");
    std::remove(file.c_str());
}

TEST(HttpStatusesAreResponsesAndRedirectsAreFollowed) {
    Server server;
    Outcome missing = Do({ .url = server.Url("/missing") });
    CHECK(missing.response && missing.response->status == 404 && !missing.response->Ok() && missing.response->body == "nothing here");
    CHECK(missing.response && missing.response->statusText == "Not Found");
    Outcome followed = Do({ .url = server.Url("/redirect") });
    CHECK(followed.response && followed.response->status == 200 && followed.response->body == "hello" && followed.response->url == server.Url("/hello"));
    CHECK(followed.response && !followed.response->headers.Contains("Location"));
    Outcome kept = Do({ .url = server.Url("/redirect"), .followRedirects = false });
    CHECK(kept.response && kept.response->status == 302 && kept.response->headers.Get("location") == std::optional<std::string>("/hello"));
    Outcome loop = Do({ .url = server.Url("/loop") });
    CHECK(loop.error == std::optional(HttpError::Kind::TooManyRedirects));
}

TEST(HttpFailuresThrowByKind) {
    Outcome refused = Do({ .url = "http://127.0.0.1:1/" });
    CHECK(refused.error == std::optional(HttpError::Kind::Connect) && !refused.message.empty());
    Outcome bad = Do({ .url = "notaurl://x" });
    CHECK(bad.error == std::optional(HttpError::Kind::InvalidUrl));
    Outcome unknown = Do({ .url = "http://no-such-host.invalid/" });
    CHECK(unknown.error == std::optional(HttpError::Kind::UnknownHost));
    Server server;
    Outcome slow = Do({ .url = server.Url("/slow"), .readTimeoutMs = 1000 });
    CHECK(slow.error == std::optional(HttpError::Kind::Timeout));
}

TEST(HttpDownloadWritesAFileAndReportsProgress) {
    Server server;
    const std::string file = "/tmp/kiln-http-download-" + std::to_string(::getpid());
    auto out = std::make_shared<Outcome>();
    std::int64_t last = 0, total = 0;
    int calls = 0;
    rt::Job job = rt::Launch(rt::Dispatcher::Main(), [](std::string url, std::string file, std::shared_ptr<Outcome> out, std::int64_t& last, std::int64_t& total, int& calls) -> rt::Task<> {
        out->response = co_await Download(url, file, [&](std::int64_t received, std::int64_t of) { last = received; total = of; ++calls; });
    }(server.Url("/big"), file, out, last, total, calls));
    Pump(job);
    rt::Dispatcher::Main().RunPending();
    CHECK(out->response && out->response->status == 200 && out->response->body.empty());
    CHECK(calls > 0 && last == 300000 && total == 300000);
    std::string read;
    if (FILE* f = std::fopen(file.c_str(), "rb")) { char b[65536]; std::size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) read.append(b, n); std::fclose(f); }
    CHECK(read.size() == 300000 && read.find_first_not_of('x') == std::string::npos);
    std::remove(file.c_str());
    // A failed download leaves no file.
    Outcome failed = Do({ .url = "http://127.0.0.1:1/", .responseFile = file });
    CHECK(failed.error && ::access(file.c_str(), F_OK) != 0);
}

TEST(HttpDownloadGoesOnWhereItBroke) {
    Server server;
    const std::string file = "/tmp/kiln-http-resume-" + std::to_string(::getpid());
    auto size = [](const std::string& f) { std::int64_t n = -1; if (FILE* p = std::fopen(f.c_str(), "rb")) { std::fseek(p, 0, SEEK_END); n = std::ftell(p); std::fclose(p); } return n; };
    auto only = [&](char c) { bool all = true; if (FILE* p = std::fopen(file.c_str(), "rb")) { for (int b; (b = std::fgetc(p)) != EOF;) all &= b == c; std::fclose(p); } return all; };
    std::int64_t received = 0, total = 0;
    const auto ask = [&] {
        received = total = 0;
        Outcome o = Do({ .url = server.Url("/file"), .responseFile = file, .resumeDownload = true, .onProgress = [&](std::int64_t r, std::int64_t t) { received = r; total = t; } });
        rt::Dispatcher::Main().RunPending();
        return o;
    };
    // It breaks twice, each time a third further, and the file is there when it is whole.
    CHECK(ask().error == std::optional(HttpError::Kind::Io));
    CHECK(size(file + ".part") == 100000 && size(file) == -1);
    CHECK(ask().error.has_value() && server.lastFrom == 100000 && size(file + ".part") == 200000);
    Outcome done = ask();
    CHECK(done.response && done.response->Ok() && server.lastFrom == 200000);
    CHECK(size(file) == 300000 && size(file + ".part") == -1 && size(file + ".part.tag") == -1 && only('a'));
    CHECK(received == 300000 && total == 300000);
    // Another file by then: all of it, and nothing of the old one.
    std::remove(file.c_str());
    ask();
    server.edition = 1;
    ask();
    CHECK(server.lastFrom == 0 && size(file + ".part") == 100000);
    server.whole = true;
    CHECK(ask().response.has_value() && size(file) == 300000 && only('b'));
    // All of it was there, but it was not known.
    std::remove(file.c_str());
    server.whole = false;
    ask(); ask();
    if (FILE* p = std::fopen((file + ".part").c_str(), "ab")) { std::string rest(100000, 'b'); std::fwrite(rest.data(), 1, rest.size(), p); std::fclose(p); }
    done = ask();
    CHECK(done.response && done.response->status == 200 && size(file) == 300000);
    // Longer than the server's: begun again.
    std::remove(file.c_str());
    ask();
    if (FILE* p = std::fopen((file + ".part").c_str(), "ab")) { std::string rest(300000, 'z'); std::fwrite(rest.data(), 1, rest.size(), p); std::fclose(p); }
    server.whole = true;
    server.asked = 0;
    CHECK(ask().response.has_value() && server.asked == 2 && size(file) == 300000 && only('b'));
    std::remove(file.c_str());
    // What is not wanted any more, and what cannot be had, leave nothing.
    server.whole = false;
    ask();
    ForgetPartialDownload(file);
    CHECK(size(file + ".part") == -1 && size(file + ".part.tag") == -1);
    Outcome missing = Do({ .url = server.Url("/missing"), .responseFile = file, .resumeDownload = true });
    CHECK(missing.response && missing.response->status == 404 && size(file) == -1 && size(file + ".part") == -1);
}

TEST(HttpCancellingTheTaskAbortsTheTransfer) {
    Server server;
    auto out = std::make_shared<Outcome>();
    {
        rt::Job job = rt::Launch(rt::Dispatcher::Main(), Run({ .url = server.Url("/slow"), .readTimeoutMs = 0 }, out));
        for (int i = 0; i < 100; ++i) {
            rt::Dispatcher::Main().RunPending();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(!job.Done());
    }   // the job is cancelled here
    for (int i = 0; i < 3000 && server.slowAborted == 0; ++i) {
        rt::Dispatcher::Main().RunPending();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(server.slowAborted == 1);            // the connection was closed, not left to finish
    CHECK(!out->response && !out->error);      // and the cancelled task did not resume
}
#endif

#if !defined(__ANDROID__)
// An answer in pieces: a good one through the sink, another one with its body.
TEST(HttpStreamsOnlyAGoodAnswer) {
    Server server;
    for (const bool good : { true, false }) {
        std::string pieces;
        std::optional<HttpResponse> got;
        rt::Job job = rt::Launch(rt::Dispatcher::Main(), [](std::string url, std::string* into, std::optional<HttpResponse>* out) -> rt::Task<> {
            auto fetch = Fetch({ .url = std::move(url) });
            fetch.state->call->bodySink = [into](int, std::int64_t, std::span<const std::uint8_t> bytes) { into->append(bytes.begin(), bytes.end()); return true; };
            *out = co_await fetch;
        }(server.Url(good ? "/hello" : "/missing"), &pieces, &got));
        for (int i = 0; i < 5000 && !got; ++i) {
            rt::Dispatcher::Main().RunPending();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(got && got->status == (good ? 200 : 404) && pieces == (good ? "hello" : "") && got->body == (good ? "" : "nothing here"));
    }
}
#endif

TEST(HttpEngineCanBeReplaced) {
    struct Fake final : HttpEngine {
        HttpResponse Execute(const HttpRequest& request, HttpCall&) override {
            if (request.url == "fail") throw HttpError(HttpError::Kind::Tls, "bad certificate");
            HttpResponse r;
            r.status = 201;
            r.body = request.method + " " + request.url;
            return r;
        }
    };
    auto real = GetHttpEngine();
    SetHttpEngine(std::make_shared<Fake>());
    Outcome ok = Do({ .url = "x", .method = "POST" });
    CHECK(ok.response && ok.response->status == 201 && ok.response->body == "POST x");
    Outcome fail = Do({ .url = "fail" });
    CHECK(fail.error == std::optional(HttpError::Kind::Tls) && fail.message == "bad certificate");
    SetHttpEngine(real);
}

// RFC 3986 section 5.4's examples, as HttpUrl.resolve gives them (http only).
TEST(HttpUrlsResolveAsRfc3986) {
    const std::string base = "http://a/b/c/d;p?q";
    const std::pair<const char*, const char*> cases[] = {
        { "g", "http://a/b/c/g" }, { "./g", "http://a/b/c/g" }, { "g/", "http://a/b/c/g/" }, { "/g", "http://a/g" },
        { "//g", "http://g/" }, { "?y", "http://a/b/c/d;p?y" }, { "g?y", "http://a/b/c/g?y" }, { "#s", "http://a/b/c/d;p?q#s" },
        { "g#s", "http://a/b/c/g#s" }, { ";x", "http://a/b/c/;x" }, { "", "http://a/b/c/d;p?q" }, { ".", "http://a/b/c/" },
        { "./", "http://a/b/c/" }, { "..", "http://a/b/" }, { "../g", "http://a/b/g" }, { "../..", "http://a/" },
        { "../../g", "http://a/g" }, { "../../../g", "http://a/g" }, { "/./g", "http://a/g" }, { "/../g", "http://a/g" },
        { "g.", "http://a/b/c/g." }, { "..g", "http://a/b/c/..g" }, { "./../g", "http://a/b/g" }, { "g/./h", "http://a/b/c/g/h" },
        { "g/../h", "http://a/b/c/h" }, { "HTTPS://b/x", "https://b/x" },
    };
    for (const auto& [ref, want] : cases) CHECK(net::detail::ResolveUrl(base, ref) == want);
    // Unsupported schemes are not followed.
    CHECK(net::detail::ResolveUrl(base, "ftp://a/b").empty() && net::detail::ResolveUrl(base, "mailto:x@y").empty());
}

// RetryAndFollowUpInterceptor's follow-ups (OkHttp's CallTest / RetryAndFollowUpInterceptorTest
// cases), on an engine answering from a script.
TEST(HttpFollowUpsAsOkHttp) {
    struct Scripted final : HttpEngine {
        std::vector<HttpResponse> answers;
        std::vector<HttpRequest> seen;
        HttpResponse Execute(const HttpRequest& request, HttpCall&) override {
            HttpRequest copy;
            copy.url = request.url; copy.method = request.method; copy.headers = request.headers; copy.body = request.body;
            seen.push_back(std::move(copy));
            if (answers.empty()) { HttpResponse r; r.status = 200; r.body = "done"; return r; }
            HttpResponse r = std::move(answers.front());
            answers.erase(answers.begin());
            return r;
        }
    };
    auto respond = [](int status, Headers headers = {}) { HttpResponse r; r.status = status; r.headers = std::move(headers); return r; };
    auto real = GetHttpEngine();
    auto engine = std::make_shared<Scripted>();
    SetHttpEngine(engine);
    const Headers auth{ { "Authorization", "Basic x" }, { "Content-Type", "text/plain" } };

    // POST + 302 -> GET without the body or its headers; Authorization stays on the same host.
    engine->answers = { respond(302, { { "Location", "/next" } }) };
    Outcome o = Do({ .url = "http://h/a/b", .method = "POST", .headers = auth, .body = "data" });
    CHECK(o.response && o.response->body == "done" && engine->seen.size() == 2);
    if (engine->seen.size() == 2) {
        CHECK(engine->seen[1].url == "http://h/next" && engine->seen[1].method == "GET" && engine->seen[1].body.empty());
        CHECK(!engine->seen[1].headers.Contains("Content-Type") && engine->seen[1].headers.Contains("Authorization"));
    }
    // 307 and 308 keep the method and body.
    for (int code : { 307, 308 }) {
        engine->seen.clear();
        engine->answers = { respond(code, { { "Location", "next" } }) };
        o = Do({ .url = "http://h/a/b", .method = "PUT", .headers = auth, .body = "data" });
        CHECK(engine->seen.size() == 2 && engine->seen[1].url == "http://h/a/next" && engine->seen[1].method == "PUT" && engine->seen[1].body == "data");
    }
    // PROPFIND keeps its method on a 302, QUERY on a 303 does not.
    engine->seen.clear();
    engine->answers = { respond(302, { { "Location", "/x" } }) };
    o = Do({ .url = "http://h/", .method = "PROPFIND", .body = "<x/>" });
    CHECK(engine->seen.size() == 2 && engine->seen[1].method == "PROPFIND" && engine->seen[1].body == "<x/>");
    engine->seen.clear();
    engine->answers = { respond(303, { { "Location", "/x" } }) };
    o = Do({ .url = "http://h/", .method = "QUERY", .body = "q" });
    CHECK(engine->seen.size() == 2 && engine->seen[1].method == "GET");
    // Another host, port or scheme drops Authorization.
    for (const char* to : { "http://other/x", "http://h:8080/x", "https://h/x" }) {
        engine->seen.clear();
        engine->answers = { respond(301, { { "Location", to } }) };
        o = Do({ .url = "http://h/", .headers = auth });
        CHECK(engine->seen.size() == 2 && !engine->seen[1].headers.Contains("Authorization") && engine->seen[1].url == to);
    }
    engine->seen.clear();
    engine->answers = { respond(301, { { "Location", "http://H:80/y" } }) };
    o = Do({ .url = "http://h/", .headers = auth });
    CHECK(engine->seen.size() == 2 && engine->seen[1].headers.Contains("Authorization"));
    // 300 is followed; a redirect without Location, or to another scheme, is the response.
    engine->seen.clear();
    engine->answers = { respond(300, { { "Location", "/c" } }) };
    o = Do({ .url = "http://h/" });
    CHECK(engine->seen.size() == 2 && o.response && o.response->status == 200);
    engine->answers = { respond(302) };
    o = Do({ .url = "http://h/" });
    CHECK(o.response && o.response->status == 302);
    engine->answers = { respond(302, { { "Location", "ftp://h/f" } }) };
    o = Do({ .url = "http://h/" });
    CHECK(o.response && o.response->status == 302);
    // 20 follow-ups are made, the 21st is an error.
    engine->seen.clear();
    engine->answers.assign(20, respond(302, { { "Location", "/r" } }));
    o = Do({ .url = "http://h/" });
    CHECK(o.response && o.response->status == 200 && engine->seen.size() == 21);
    engine->answers.assign(21, respond(302, { { "Location", "/r" } }));
    o = Do({ .url = "http://h/" });
    CHECK(o.error == std::optional(HttpError::Kind::TooManyRedirects) && o.message == "Too many follow-up requests: 21");
    engine->answers.clear();
    // 408 is retried once, unless Retry-After asks for a delay; 503 only with "Retry-After: 0".
    engine->seen.clear();
    engine->answers = { respond(408) };
    o = Do({ .url = "http://h/", .method = "POST", .body = "b" });
    CHECK(o.response && o.response->status == 200 && engine->seen.size() == 2 && engine->seen[1].body == "b");
    engine->answers = { respond(408), respond(408) };
    o = Do({ .url = "http://h/" });
    CHECK(o.response && o.response->status == 408);
    engine->answers = { respond(408, { { "Retry-After", "1" } }) };
    o = Do({ .url = "http://h/" });
    CHECK(o.response && o.response->status == 408);
    engine->answers = { respond(503, { { "Retry-After", "0" } }) };
    o = Do({ .url = "http://h/" });
    CHECK(o.response && o.response->status == 200);
    engine->answers = { respond(503) };
    o = Do({ .url = "http://h/" });
    CHECK(o.response && o.response->status == 503);
    engine->answers = { respond(503, { { "Retry-After", "0" } }), respond(503, { { "Retry-After", "0" } }) };
    o = Do({ .url = "http://h/" });
    CHECK(o.response && o.response->status == 503);
    // Not following keeps the redirect.
    engine->answers = { respond(302, { { "Location", "/x" } }) };
    o = Do({ .url = "http://h/", .followRedirects = false });
    CHECK(o.response && o.response->status == 302);
    engine->answers.clear();
    SetHttpEngine(real);
}

TEST(ConnectivityIsAStateFlow) {
    auto& c = Connectivity();
    const NetworkState before = c.Value();
    CHECK(before.connected && before.validated);
    std::vector<NetworkState> seen;
    rt::Job job = rt::Launch(rt::Dispatcher::Main(), c.Collect(kiln::Function<void(const NetworkState&)>([&](const NetworkState& s) { seen.push_back(s); })));
    c.SetValue({ .connected = false, .validated = false });
    rt::Dispatcher::Main().RunPending();
    c.SetValue({ .connected = true, .validated = true, .metered = true, .transport = NetworkState::Transport::Cellular });
    rt::Dispatcher::Main().RunPending();
    CHECK(seen.size() == 3 && !seen[1].connected && seen[2].metered && seen[2].transport == NetworkState::Transport::Cellular);
    c.SetValue(before);
}
