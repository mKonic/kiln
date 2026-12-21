// The debug connection: the kiln program's line into a running debug app. Linked whole into
// debug apps, it listens on a socket that only the device's shell (adb) or, on a desktop, the
// same user can reach.
//
// Each message is its length (4 bytes, little-endian) and its bytes. A request is a method, a
// newline and its argument; the answer is one message: "ok" or "error", a newline and the answer.
#include <kiln/connect/Inspect.h>
#include <kiln/connect/Patch.h>

#include <kiln/App.h>
#include <kiln/Debug.h>

#include <atomic>
#include <cinttypes>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <ctime>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

extern "C" void kiln_main(kiln_app* app);

namespace kiln::connect {

    namespace {
        std::mutex g_Mutex;
        App* g_App = nullptr;   // guarded by g_Mutex

        // Runs fn on the app's thread and waits for its answer.
        std::string OnMain(std::function<std::string(App&)> fn) {
            struct Call { std::mutex mutex; std::condition_variable done; bool finished = false; std::string answer; };
            auto call = std::make_shared<Call>();
            {
                std::lock_guard lock(g_Mutex);
                if (!g_App) return "error\nthe app has no window yet";
                g_App->Dispatcher().PostFromAnyThread([call, fn = std::move(fn)] {
                    std::string answer = "error\nthe app has no window";
                    if (g_App) answer = fn(*g_App);   // this thread alone changes it
                    std::lock_guard lock(call->mutex);
                    call->answer = std::move(answer);
                    call->finished = true;
                    call->done.notify_all();
                });
            }
            std::unique_lock lock(call->mutex);
            if (!call->done.wait_for(lock, std::chrono::seconds(10), [&] { return call->finished; })) return "error\nthe app did not answer in time";
            return call->answer;
        }

        std::string Hex(std::uint64_t v) {
            char text[24];
            std::snprintf(text, sizeof text, "%" PRIx64, v);
            return text;
        }

#ifdef __ANDROID__
        std::string ProcessName() {
            char name[96] = {};
            if (std::FILE* f = std::fopen("/proc/self/cmdline", "re")) {
                (void)std::fread(name, 1, sizeof name - 1, f);
                std::fclose(f);
            }
            return name;
        }
        std::string DataFolder() { return "/data/user/" + std::to_string(getuid() / 100000) + "/" + ProcessName(); }
        // Installing an APK empties the code cache, but not the cache.
        std::string LibraryFile(std::string_view name) {
            const std::string folder = DataFolder() + "/code_cache/kiln";
            mkdir(folder.c_str(), 0700);
            return folder + "/lib" + std::string(name) + ".so";
        }
        std::string StateFile() { return DataFolder() + "/cache/kiln.state"; }
#else
        const char* Socket() { return std::getenv("KILN_CONNECT"); }
        std::string StateFile() { return std::string(Socket()) + ".state"; }
#endif

        // Read-only once whole: Android loads no library that could still change.
        bool WriteFile(const std::string& path, std::string_view bytes) {
            const std::string part = path + ".part";
            unlink(part.c_str());
            std::FILE* f = std::fopen(part.c_str(), "wbe");
            if (!f) return false;
            const bool whole = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
            return std::fclose(f) == 0 && whole && chmod(part.c_str(), 0400) == 0 && std::rename(part.c_str(), path.c_str()) == 0;
        }

        // What "save" left just before the app was started again.
        void RestoreState(App& app) {
            const std::string path = StateFile();
            struct stat about{};
            if (stat(path.c_str(), &about) != 0) return;
            std::vector<std::uint8_t> bytes(std::size_t(about.st_size));
            std::FILE* f = std::fopen(path.c_str(), "rbe");
            const bool whole = f && std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size();
            if (f) std::fclose(f);
            unlink(path.c_str());
            if (whole && std::time(nullptr) - about.st_mtime < 300) app.RestoreState(bytes);
        }

        std::string Answer(std::string_view method, std::string_view argument) {
            if (method == "hello") {
                const auto room = Room();
                const auto at = [](auto* p) { return Hex(reinterpret_cast<std::uint64_t>(p)); };
                return "ok\n" + at(&kiln_main) + " " + at(room.data()) + " " + at(room.data() + room.size());
            }
            if (method == "resolve") return "ok\n" + Resolve(argument);
            if (method == "patch") {
                return OnMain([patch = std::string(argument)](App& app) {
                    std::string wrong = Apply({ reinterpret_cast<const std::uint8_t*>(patch.data()), patch.size() });
                    app.RequestFrame();
                    return wrong.empty() ? std::string("ok\n") : "error\n" + wrong;
                });
            }
            if (method == "save") {
                return OnMain([moves = std::string(argument)](App& app) {
                    const auto state = SaveState(app, { reinterpret_cast<const std::uint8_t*>(moves.data()), moves.size() });
                    return std::string(WriteFile(StateFile(), { reinterpret_cast<const char*>(state.data()), state.size() }) ? "ok\n" : "error\nthe state could not be written");
                });
            }
#ifdef __ANDROID__
            if (method == "library") {
                // KilnLibrary loads it at the next start.
                const auto end = std::min(argument.find('\n'), argument.size());
                const std::string file = LibraryFile(argument.substr(0, end));
                return WriteFile(file, argument.substr(std::min(end + 1, argument.size()))) ? "ok\n" : "error\nthe library could not be written";
            }
#endif
            if (method == "tree") return OnMain([](App& app) { return "ok\n" + Tree(app); });
            if (method == "hashes") return "ok\n" + Hashes(argument);
            if (method == "frames") return "ok\n" + Frames(argument);
            if (method == "log") return "ok\n" + Log(argument);
            if (method == "trace") {
                return OnMain([on = argument == "on"](App& app) {
                    Trace(on);
                    app.RequestFrame();
                    return std::string("ok\n");
                });
            }
            if (method == "select") return OnMain([id = std::string(argument)](App& app) { return Select(app, id), std::string("ok\n"); });
            if (method == "pick") return OnMain([on = argument == "on"](App&) { return Pick(on), std::string("ok\n"); });
            if (method == "picked") return OnMain([](App&) { return "ok\n" + Picked(); });
            return "error\nno method " + std::string(method);
        }

        bool ReadAll(int fd, void* to, std::size_t size) {
            for (auto* p = static_cast<char*>(to); size > 0;) {
                const ssize_t n = TEMP_FAILURE_RETRY(read(fd, p, size));
                if (n <= 0) return false;
                p += n;
                size -= std::size_t(n);
            }
            return true;
        }
        bool WriteAll(int fd, const void* from, std::size_t size) {
            for (auto* p = static_cast<const char*>(from); size > 0;) {
                const ssize_t n = TEMP_FAILURE_RETRY(send(fd, p, size, MSG_NOSIGNAL));
                if (n <= 0) return false;
                p += n;
                size -= std::size_t(n);
            }
            return true;
        }

        void Serve(int fd) {
            std::uint32_t size = 0;
            while (ReadAll(fd, &size, sizeof size) && size <= (256u << 20)) {
                std::string request(size, '\0');
                if (!ReadAll(fd, request.data(), size)) break;
                const std::string_view all = request;
                const std::size_t end = std::min(all.find('\n'), all.size());
                const std::string answer = Answer(all.substr(0, end), all.substr(std::min(end + 1, all.size())));
                size = std::uint32_t(answer.size());
                if (!WriteAll(fd, &size, sizeof size) || !WriteAll(fd, answer.data(), answer.size())) break;
            }
            close(fd);
        }

        // Another app may not connect: over adb the shell does, on a desktop the same user.
        bool Allowed(int fd) {
            ucred peer{};
            socklen_t size = sizeof peer;
            if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) != 0) return false;
#ifdef __ANDROID__
            constexpr uid_t kShell = 2000;
            return peer.uid == kShell || peer.uid == 0;
#else
            return peer.uid == getuid();
#endif
        }

        // Android: the abstract name kiln.<process name>. Desktop: the file KILN_CONNECT names,
        // which the kiln program sets for the app it starts.
        void Listen() {
            sockaddr_un address{};
            address.sun_family = AF_UNIX;
#ifdef __ANDROID__
            const int length = std::snprintf(address.sun_path + 1, sizeof address.sun_path - 1, "kiln.%s", ProcessName().c_str());
            const auto size = socklen_t(offsetof(sockaddr_un, sun_path) + 1 + std::size_t(length));
#else
            const char* path = Socket();
            if (!path || std::strlen(path) >= sizeof address.sun_path) return;
            std::strcpy(address.sun_path, path);
            unlink(path);
            const auto size = socklen_t(sizeof address);
#endif
            const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (fd < 0) return;
            if (bind(fd, reinterpret_cast<sockaddr*>(&address), size) != 0 || listen(fd, 4) != 0) {
                close(fd);
                return;
            }
            std::thread([fd] {
                for (;;) {
                    const int client = TEMP_FAILURE_RETRY(accept4(fd, nullptr, nullptr, SOCK_CLOEXEC));
                    if (client < 0) return;
                    if (Allowed(client)) std::thread(Serve, client).detach();
                    else close(client);
                }
            }).detach();
        }

        constexpr debug::AppHooks kHooks{
            .created = [](App& app) {
                std::lock_guard lock(g_Mutex);
                static const bool listening = (Listen(), true);
                (void)listening;
                g_App = &app;
#ifndef __ANDROID__
                if (!Socket()) return;
                KeepLog();
#endif
                RestoreState(app);
            },
            .destroyed = [](App& app) {
                std::lock_guard lock(g_Mutex);
                if (g_App == &app) g_App = nullptr;
            },
            .frame = FrameEnded,
            .draw = DrawOver,
            .pointer = Pointer,
        };
        const bool g_Installed = (debug::SetHooks(&kHooks), true);
    }
}
