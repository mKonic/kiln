#include "kiln/net/Http.h"
#include "kiln/PlatformPart.h"

#include "kiln/runtime/TaskDispatchers.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <limits>
#include <set>

namespace kiln::net {

    namespace {
        bool SameName(std::string_view a, std::string_view b) {
            return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
        }
        std::mutex g_EngineMutex;
        struct Engines { std::shared_ptr<HttpEngine> app, platform; };
        Engines& All() {
            static auto* e = new Engines;
            return *e;
        }
    }

    std::optional<std::string> Headers::Get(std::string_view name) const {
        for (const auto& [n, v] : m_Fields) if (SameName(n, name)) return v;
        return std::nullopt;
    }
    std::vector<std::string> Headers::All(std::string_view name) const {
        std::vector<std::string> out;
        for (const auto& [n, v] : m_Fields) if (SameName(n, name)) out.push_back(v);
        return out;
    }
    void Headers::Set(std::string name, std::string value) {
        Remove(name);
        m_Fields.emplace_back(std::move(name), std::move(value));
    }
    void Headers::Remove(std::string_view name) {
        std::erase_if(m_Fields, [&](const auto& f) { return SameName(f.first, name); });
    }

    void HttpCall::Cancel() {
        m_Cancelled = true;
        std::lock_guard lock(m_Mutex);   // the engine clears the hook under it before its state goes
        if (m_Abort) m_Abort();
    }
    void HttpCall::SetAbort(kiln::Function<void()> abort) {
        std::lock_guard lock(m_Mutex);
        m_Abort = std::move(abort);
    }
    bool HttpCall::Progress(std::int64_t received, std::int64_t total) {
        if (Cancelled()) return false;
        if (progressSink) progressSink(received, total);
        return true;
    }

    std::shared_ptr<HttpEngine> PlatformHttpEngine();   // HttpCurl.cpp on the desktop

    void SetHttpEngine(std::shared_ptr<HttpEngine> engine) {
        KILN_PLATFORM_PART(http);
        std::lock_guard lock(g_EngineMutex);
        // The platform's, as GetHttpEngine gave it, is none of the app's.
        All().app = engine == All().platform ? nullptr : std::move(engine);
    }
    void InstallPlatformHttpEngine(std::shared_ptr<HttpEngine> engine) {
        KILN_PLATFORM_PART(http);
        std::lock_guard lock(g_EngineMutex);
        All().platform = std::move(engine);
    }
    std::shared_ptr<HttpEngine> GetHttpEngine() {
        KILN_PLATFORM_PART(http);
        std::lock_guard lock(g_EngineMutex);
        auto& [app, platform] = All();
        if (app) return app;
        if (!platform) platform = PlatformHttpEngine();
        return platform;
    }
#if defined(__ANDROID__)
    std::shared_ptr<HttpEngine> PlatformHttpEngine() { return nullptr; }   // installed by the host
#endif

    namespace detail {
        namespace {
            struct UrlParts {
                std::string_view scheme, authority, path, query, fragment;
                bool hasAuthority = false, hasQuery = false, hasFragment = false;
            };
            UrlParts Split(std::string_view u) {
                UrlParts p;
                if (const auto hash = u.find('#'); hash != std::string_view::npos) {
                    p.fragment = u.substr(hash + 1);
                    p.hasFragment = true;
                    u = u.substr(0, hash);
                }
                if (const auto q = u.find('?'); q != std::string_view::npos) {
                    p.query = u.substr(q + 1);
                    p.hasQuery = true;
                    u = u.substr(0, q);
                }
                const auto colon = u.find(':');
                if (colon != std::string_view::npos && colon > 0 && std::isalpha(static_cast<unsigned char>(u[0])) &&
                    u.substr(0, colon).find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-.") == std::string_view::npos) {
                    p.scheme = u.substr(0, colon);
                    u = u.substr(colon + 1);
                }
                if (u.starts_with("//")) {
                    u = u.substr(2);
                    const auto slash = u.find('/');
                    p.authority = u.substr(0, slash);
                    p.hasAuthority = true;
                    u = slash == std::string_view::npos ? std::string_view{} : u.substr(slash);
                }
                p.path = u;
                return p;
            }
            std::string Lower(std::string_view s) {
                std::string out(s);
                for (char& c : out) c = char(std::tolower(static_cast<unsigned char>(c)));
                return out;
            }
            // RFC 3986 5.2.4.
            std::string RemoveDotSegments(std::string_view in) {
                std::string out;
                while (!in.empty()) {
                    if (in.starts_with("../")) in.remove_prefix(3);
                    else if (in.starts_with("./")) in.remove_prefix(2);
                    else if (in.starts_with("/./")) in.remove_prefix(2);
                    else if (in == "/.") in = "/";
                    else if (in.starts_with("/../") || in == "/..") {
                        in = in.size() == 3 ? std::string_view("/") : in.substr(3);
                        const auto last = out.rfind('/');
                        out.erase(last == std::string::npos ? 0 : last);
                    } else if (in == "." || in == "..") in = {};
                    else {
                        const auto next = in.find('/', 1);
                        out += in.substr(0, next);
                        in = next == std::string_view::npos ? std::string_view{} : in.substr(next);
                    }
                }
                return out;
            }
            // Host and port, as HttpUrl.canReuseConnectionFor compares them (with the scheme).
            std::string Origin(std::string_view url) {
                const UrlParts p = Split(url);
                const std::string scheme = Lower(p.scheme);
                std::string_view hostPort = p.authority;
                if (const auto at = hostPort.rfind('@'); at != std::string_view::npos) hostPort.remove_prefix(at + 1);
                std::string_view host = hostPort, port;
                const auto close = hostPort.rfind(']');
                if (const auto colon = hostPort.rfind(':'); colon != std::string_view::npos && (close == std::string_view::npos || colon > close)) {
                    host = hostPort.substr(0, colon);
                    port = hostPort.substr(colon + 1);
                }
                if (port.empty()) port = scheme == "https" ? "443" : "80";
                return scheme + "://" + Lower(host) + ":" + std::string(port);
            }
            int RetryAfter(const HttpResponse& response, int defaultDelay) {
                const auto header = response.headers.Get("Retry-After");
                if (!header) return defaultDelay;
                if (header->empty() || header->find_first_not_of("0123456789") != std::string::npos) return std::numeric_limits<int>::max();
                try { return std::stoi(*header); } catch (...) { return std::numeric_limits<int>::max(); }
            }
        }

        std::string ResolveUrl(std::string_view base, std::string_view reference) {
            const UrlParts b = Split(base), r = Split(reference);
            std::string scheme, authority, path, query;
            bool hasAuthority, hasQuery;
            if (!r.scheme.empty()) {
                scheme = Lower(r.scheme);
                authority = r.authority; hasAuthority = r.hasAuthority;
                path = RemoveDotSegments(r.path);
                query = r.query; hasQuery = r.hasQuery;
            } else {
                scheme = Lower(b.scheme);
                if (r.hasAuthority) {
                    authority = r.authority; hasAuthority = true;
                    path = RemoveDotSegments(r.path);
                    query = r.query; hasQuery = r.hasQuery;
                } else {
                    authority = b.authority; hasAuthority = b.hasAuthority;
                    if (r.path.empty()) {
                        path = b.path;
                        if (r.hasQuery) { query = r.query; hasQuery = true; }
                        else { query = b.query; hasQuery = b.hasQuery; }
                    } else {
                        if (r.path.starts_with('/')) path = RemoveDotSegments(r.path);
                        else {
                            // Merge (5.2.3).
                            std::string merged;
                            if (b.hasAuthority && b.path.empty()) merged = "/" + std::string(r.path);
                            else {
                                const auto slash = b.path.rfind('/');
                                merged = std::string(slash == std::string_view::npos ? std::string_view{} : b.path.substr(0, slash + 1)) + std::string(r.path);
                            }
                            path = RemoveDotSegments(merged);
                        }
                        query = r.query; hasQuery = r.hasQuery;
                    }
                }
            }
            if ((scheme != "http" && scheme != "https") || !hasAuthority || authority.empty()) return {};
            if (path.empty()) path = "/";
            std::string out = scheme + "://" + authority + path;
            if (hasQuery) out += "?" + query;
            if (r.hasFragment) out += "#" + std::string(r.fragment);
            return out;
        }

        std::optional<HttpRequest> FollowUp(const HttpRequest& request, const HttpResponse& response, int prior) {
            const int code = response.status;
            const std::string& method = request.method;
            switch (code) {
                case 300: case 301: case 302: case 303: case 307: case 308: {
                    if (!request.followRedirects) return std::nullopt;
                    const auto location = response.headers.Get("Location");
                    if (!location) return std::nullopt;
                    std::string url = ResolveUrl(request.url, *location);   // unsupported schemes stay unfollowed
                    if (url.empty()) return std::nullopt;
                    HttpRequest next = request;
                    if (method != "GET" && method != "HEAD") {
                        const bool toGet = code == 303 ? method != "PROPFIND"
                                         : code == 307 || code == 308 ? false
                                         : method != "PROPFIND" && method != "QUERY";
                        if (toGet) {
                            next.method = "GET";
                            next.body.clear();
                            next.bodyFile.clear();
                            next.headers.Remove("Transfer-Encoding");
                            next.headers.Remove("Content-Length");
                            next.headers.Remove("Content-Type");
                        }
                    }
                    // Across hosts the authentication goes.
                    if (Origin(request.url) != Origin(url)) next.headers.Remove("Authorization");
                    next.url = std::move(url);
                    return next;
                }
                case 408:
                    if (prior == 408 || RetryAfter(response, 0) > 0) return std::nullopt;
                    return request;
                case 503:
                    if (prior == 503 || RetryAfter(response, std::numeric_limits<int>::max()) != 0) return std::nullopt;
                    return request;
                default:
                    return std::nullopt;
            }
        }

        namespace {
            // The latest progress, handed to the task's dispatcher at most once per pending post.
            struct ProgressRelay {
                std::atomic<std::int64_t> received{ 0 }, total{ -1 };
                std::atomic<bool> posted{ false };
                kiln::Function<void(std::int64_t, std::int64_t)> sink;
            };
        }

        namespace {
            std::string PartOf(const std::string& file) { return file + ".part"; }
            std::string TagOf(const std::string& file) { return file + ".part.tag"; }

            // A download that goes on where it broke. The file is written here, whatever the engine.
            class PartialDownload {
            public:
                // Waits for one of the same file: a download that was cancelled may still be writing.
                PartialDownload(std::string file, const HttpCall& call) : m_File(std::move(file)) {
                    std::unique_lock lock(Mutex());
                    while (Going().contains(m_File)) {
                        if (call.Cancelled()) throw HttpError(HttpError::Kind::Cancelled, "cancelled");
                        Ended().wait_for(lock, std::chrono::milliseconds(100));
                    }
                    Going().insert(m_File);
                }
                ~PartialDownload() {
                    Close();
                    { std::lock_guard lock(Mutex()); Going().erase(m_File); }
                    Ended().notify_all();
                }
                PartialDownload(const PartialDownload&) = delete;
                PartialDownload& operator=(const PartialDownload&) = delete;

                // Asks for what is missing, when there is something and a way to tell it is the same file's.
                void Ask(HttpRequest& request) {
                    Close();
                    request.responseFile.clear();
                    // Bytes that are decoded on the way cannot be counted.
                    request.headers.Set("Accept-Encoding", "identity");
                    request.headers.Remove("Range");
                    request.headers.Remove("If-Range");
                    m_Have = m_Base = 0;
                    m_WriteFailed = false;
                    std::string tag;
                    if (FILE* f = std::fopen(TagOf(m_File).c_str(), "rb")) {
                        char b[1024];
                        tag.assign(b, std::fread(b, 1, sizeof b, f));
                        std::fclose(f);
                    }
                    if (FILE* f = tag.empty() ? nullptr : std::fopen(PartOf(m_File).c_str(), "rb")) {
                        fseeko(f, 0, SEEK_END);
                        m_Have = std::int64_t(ftello(f));
                        std::fclose(f);
                    }
                    if (m_Have <= 0) return;
                    request.headers.Set("Range", "bytes=" + std::to_string(m_Have) + "-");
                    request.headers.Set("If-Range", tag);
                }
                void Watch(HttpCall& call) {
                    call.responseSink = [this](int status, const Headers& headers) { Answered(status, headers); };
                    call.bodySink = [this](int status, std::int64_t, std::span<const std::uint8_t> bytes) {
                        if (!m_Out) Answered(status, {});       // an engine that does not tell
                        if (!m_Out) return false;
                        if (std::fwrite(bytes.data(), 1, bytes.size(), m_Out) == bytes.size()) return true;
                        m_WriteFailed = true;
                        return false;
                    };
                }
                static void Unwatch(HttpCall& call) { call.responseSink = {}; call.bodySink = {}; }
                // What was there before this answer.
                std::int64_t Base() const { return m_Base; }
                // False: what is there does not fit the server's file; ask once more, for all of it.
                bool Take(HttpResponse& response) {
                    const bool closed = Close();
                    if (m_WriteFailed || !closed) throw HttpError(HttpError::Kind::Io, "cannot write " + PartOf(m_File));
                    if (response.status == 416 && m_Have > 0) {
                        // Nothing is missing, when it is as long as the server's.
                        const std::string range = response.headers.Get("Content-Range").value_or("");
                        if (range != "bytes */" + std::to_string(m_Have)) { ForgetPartialDownload(m_File); return false; }
                        response.status = 200;
                        response.statusText = "OK";
                        response.body.clear();
                    } else if (response.Ok()) {
                        if (m_Misfit) { ForgetPartialDownload(m_File); return false; }
                    } else {
                        return true;
                    }
                    if (std::rename(PartOf(m_File).c_str(), m_File.c_str()) != 0) throw HttpError(HttpError::Kind::Io, "cannot write " + m_File);
                    std::remove(TagOf(m_File).c_str());
                    return true;
                }
                void Failed() {
                    const bool closed = Close();
                    if (m_WriteFailed || !closed) throw HttpError(HttpError::Kind::Io, "cannot write " + PartOf(m_File));
                }

            private:
                static std::mutex& Mutex() { static std::mutex m; return m; }
                static std::condition_variable& Ended() { static std::condition_variable c; return c; }
                static std::set<std::string>& Going() { static std::set<std::string> all; return all; }

                void Answered(int status, const Headers& headers) {
                    if (status < 200 || status > 299) return;
                    Close();
                    m_Misfit = false;
                    if (status == 206) {
                        const std::string range = headers.Get("Content-Range").value_or("");
                        if (m_Have <= 0 || (!range.empty() && !range.starts_with("bytes " + std::to_string(m_Have) + "-"))) { m_Misfit = true; return; }
                        m_Base = m_Have;
                        m_Out = std::fopen(PartOf(m_File).c_str(), "ab");
                    } else {
                        m_Base = 0;
                        // Before the file is, so that the two never belong to different answers.
                        std::remove(PartOf(m_File).c_str());
                        std::remove(TagOf(m_File).c_str());
                        // If-Range takes no weak ETag (RFC 9110).
                        std::string tag = headers.Get("ETag").value_or("");
                        if (tag.empty() || tag.starts_with("W/")) tag = headers.Get("Last-Modified").value_or("");
                        if (FILE* f = tag.empty() ? nullptr : std::fopen(TagOf(m_File).c_str(), "wb")) {
                            std::fwrite(tag.data(), 1, tag.size(), f);
                            std::fclose(f);
                        }
                        m_Out = std::fopen(PartOf(m_File).c_str(), "wb");
                    }
                    m_WriteFailed = !m_Out;
                }
                bool Close() { return !m_Out || std::fclose(std::exchange(m_Out, nullptr)) == 0; }

                std::string m_File;
                std::int64_t m_Have = 0;
                std::atomic<std::int64_t> m_Base{ 0 };
                FILE* m_Out = nullptr;
                bool m_WriteFailed = false, m_Misfit = false;
            };
        }

        void StartFetch(HttpRequest request, std::shared_ptr<FetchState> state, std::shared_ptr<rt::JobState> job, std::coroutine_handle<> h) {
            rt::Dispatcher* home = job && job->dispatcher ? job->dispatcher : &rt::Dispatcher::Main();
            std::weak_ptr<rt::JobState> weak = job;
            if (job) job->unregister = [state] {
                state->abandoned = true;
                state->call->Cancel();
            };
            if (request.onProgress) {
                auto relay = std::make_shared<ProgressRelay>();
                relay->sink = std::move(request.onProgress);
                request.onProgress = nullptr;
                state->call->progressSink = [relay, home, state](std::int64_t received, std::int64_t total) {
                    relay->received = received;
                    relay->total = total;
                    if (relay->posted.exchange(true)) return;
                    home->PostFromAnyThread([relay, state] {
                        relay->posted = false;
                        if (!state->abandoned) relay->sink(relay->received, relay->total);
                    });
                };
            }
            std::shared_ptr<HttpEngine> engine = GetHttpEngine();
            rt::TaskDispatchers::Platform().IO().Execute([request = std::move(request), state, engine, home, weak, h]() mutable {
                try {
                    if (!engine) throw HttpError(HttpError::Kind::NoEngine, "kiln: no HTTP engine");
                    if (state->call->Cancelled()) throw HttpError(HttpError::Kind::Cancelled, "cancelled");
                    // The engine makes one exchange; redirects and retries are followed here, the
                    // same on every platform.
                    HttpRequest current = request;
                    current.onProgress = nullptr;
                    int prior = 0;
                    std::optional<PartialDownload> partial;
                    struct Unwatch {
                        HttpCall& call;
                        ~Unwatch() { PartialDownload::Unwatch(call); }
                    };
                    std::optional<Unwatch> unwatch;
                    if (request.resumeDownload && !request.responseFile.empty() && request.method == "GET") {
                        partial.emplace(request.responseFile, *state->call);
                        unwatch.emplace(*state->call);
                        partial->Ask(current);
                        partial->Watch(*state->call);
                        if (state->call->progressSink)
                            state->call->progressSink = [told = std::move(state->call->progressSink), &partial](std::int64_t received, std::int64_t total) {
                                told(received + partial->Base(), total < 0 ? total : total + partial->Base());
                            };
                    }
                    bool again = false;
                    for (int followUps = 0;;) {
                        HttpResponse response;
                        try {
                            response = engine->Execute(current, *state->call);
                        } catch (const HttpError&) {
                            if (partial) partial->Failed();     // the file's failure explains it better
                            throw;
                        }
                        if (partial && !partial->Take(response)) {
                            if (std::exchange(again, true)) throw HttpError(HttpError::Kind::Io, "the server answers with another part than was asked for");
                            current = request;
                            current.onProgress = nullptr;
                            partial->Ask(current);
                            continue;
                        }
                        std::optional<HttpRequest> next = FollowUp(current, response, prior);
                        if (!next) {
                            state->response.emplace(std::move(response));
                            break;
                        }
                        if (++followUps > 20) throw HttpError(HttpError::Kind::TooManyRedirects, "Too many follow-up requests: " + std::to_string(followUps));
                        if (state->call->Cancelled()) throw HttpError(HttpError::Kind::Cancelled, "cancelled");
                        prior = response.status;
                        current = std::move(*next);
                    }
                } catch (...) {
                    state->error = std::current_exception();
                    if (!request.responseFile.empty() && !request.resumeDownload) std::remove(request.responseFile.c_str());
                }
                state->call->SetAbort(nullptr);
                state->call->progressSink = nullptr;   // it holds the state: the engine is done with it
                home->PostFromAnyThread([state, weak, h] {
                    if (state->abandoned) return;
                    auto j = weak.lock();
                    if (j) {
                        if (j->cancelled) return;
                        j->unregister = nullptr;
                    }
                    rt::ResumeJob(j, h);
                });
            });
        }
    }

    void ForgetPartialDownload(const std::string& file) {
        std::remove(detail::PartOf(file).c_str());
        std::remove(detail::TagOf(file).c_str());
    }

    rt::MutableStateFlow<NetworkState>& Connectivity() {
        KILN_PLATFORM_PART(http);
        static auto* state = new rt::MutableStateFlow<NetworkState>(NetworkState{});
        return *state;
    }

    std::string UrlEncode(std::string_view value) {
        static const char* hex = "0123456789ABCDEF";
        std::string out;
        for (const unsigned char c : value) {
            if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += char(c);
            else if (c == ' ') out += '+';
            else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
        }
        return out;
    }
    std::string FormBody(const std::vector<std::pair<std::string, std::string>>& fields) {
        std::string out;
        for (const auto& [name, value] : fields) {
            if (!out.empty()) out += '&';
            out += UrlEncode(name) + "=" + UrlEncode(value);
        }
        return out;
    }

}
