#include <kiln/connect/Patch.h>

#include <kiln/App.h>
#include <kiln/kiln.h>
#include <kiln/runtime/Composition.h>
#include <kiln/runtime/Saveable.h>

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <optional>
#include <stdexcept>
#include <sys/mman.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

extern "C" void __register_frame(const void*);

namespace kiln::connect {

    namespace {
        struct Mapping { std::uint64_t begin, end; bool code; };
        std::vector<Mapping> Mappings() {
            std::vector<Mapping> all;
            std::FILE* f = std::fopen("/proc/self/maps", "re");
            if (!f) return all;
            char line[512];
            while (std::fgets(line, sizeof line, f)) {
                std::uint64_t begin = 0, end = 0;
                char access[8] = {};
                if (std::sscanf(line, "%" SCNx64 "-%" SCNx64 " %7s", &begin, &end, access) == 3) all.push_back({ begin, end, access[2] == 'x' });
            }
            std::fclose(f);
            return all;
        }

        struct Reader {
            std::span<const std::uint8_t> rest;
            std::span<const std::uint8_t> Bytes(std::size_t n) {
                if (n > rest.size()) throw std::runtime_error("the patch is cut short");
                const auto out = rest.first(n);
                rest = rest.subspan(n);
                return out;
            }
            template<typename T> T Get() {
                T v;
                std::memcpy(&v, Bytes(sizeof v).data(), sizeof v);
                return v;
            }
        };

        void Protect(std::uint64_t address, std::uint64_t size, int protection) {
            const std::uint64_t page = std::uint64_t(sysconf(_SC_PAGESIZE));
            const std::uint64_t begin = address & ~(page - 1), end = (address + size + page - 1) & ~(page - 1);
            if (mprotect(reinterpret_cast<void*>(begin), end - begin, protection) != 0)
                throw std::runtime_error(std::string("the system refused the new code: ") + std::strerror(errno));
        }

        void ClearCache(std::uint64_t address, std::uint64_t size) {
            __builtin___clear_cache(reinterpret_cast<char*>(address), reinterpret_cast<char*>(address + size));
        }

        // One store, so a thread that enters the function meanwhile runs the old or the new one.
        void Jump(std::uint64_t at, std::uint64_t to) {
            const std::int64_t distance = std::int64_t(to - at);
#if defined(__aarch64__)
            if (distance >= (1 << 27) || distance < -(1 << 27)) throw std::runtime_error("the new code is too far away");
            __atomic_store_n(reinterpret_cast<std::uint32_t*>(at), 0x14000000u | (std::uint32_t(distance >> 2) & 0x03ffffffu), __ATOMIC_RELEASE);
#else
            const std::int64_t offset = distance - 5;
            if (offset != std::int32_t(offset)) throw std::runtime_error("the new code is too far away");
            std::uint64_t word;
            std::memcpy(&word, reinterpret_cast<const void*>(at), 8);
            word = (word & 0xffffff0000000000u) | (std::uint64_t(std::uint32_t(std::int32_t(offset))) << 8) | 0xe9u;
            std::memcpy(reinterpret_cast<void*>(at), &word, 8);
#endif
            ClearCache(at, 8);
        }

        struct Line { std::uint32_t to, same, rest; std::int32_t delta; };
        struct File { std::uint64_t hash, hashC; /* rt::Key's and kiln_key_at's */ std::unordered_map<std::uint32_t, Line> lines; };

        std::vector<File> Files(Reader& in) {
            std::vector<File> files(in.Get<std::uint32_t>());
            for (File& f : files) {
                const auto bytes = in.Bytes(in.Get<std::uint32_t>());
                const std::string path(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                f.hash = std::hash<std::string_view>{}(path);
                f.hashC = kiln_key_hash_text(path.c_str());
                for (auto n = in.Get<std::uint32_t>(); n > 0; --n) {
                    const auto from = in.Get<std::uint32_t>();
                    Line l;
                    l.to = in.Get<std::uint32_t>(); l.same = in.Get<std::uint32_t>(); l.rest = in.Get<std::uint32_t>(); l.delta = in.Get<std::int32_t>();
                    f.lines.emplace(from, l);
                }
            }
            return files;
        }

        std::uint64_t Moved(const std::vector<File>& files, std::uint64_t key) {
            for (const File& f : files) {
                // Another file's hash leaves high bits.
                const std::uint64_t hash = (key ^ f.hash) >> 44 ? f.hashC : f.hash, site = key ^ hash;
                if (site >> 44) continue;
                const auto line = f.lines.find(std::uint32_t(site >> 20));
                if (line == f.lines.end()) return key;
                const Line& l = line->second;
                const auto column = std::uint32_t((site & 0xfffff) >> 1);
                if (l.to == 0 || (column > l.same && column < l.rest)) return 2;   // gone
                return rt::Key::CallSite(hash, l.to, column <= l.same ? column : std::uint32_t(std::int32_t(column) + l.delta));
            }
            return key;
        }
    }

    std::span<std::uint8_t> Room() {
        // Part of the program itself, so it is as near to the app's code as that is large, and
        // takes no memory until it is used.
        alignas(65536) static std::uint8_t room[64 << 20];
        return room;
    }

    std::string Resolve(std::string_view names) {
        const auto all = Mappings();
        std::string out;
        while (!names.empty()) {
            const std::size_t end = std::min(names.find('\n'), names.size());
            const std::string name(names.substr(0, end));
            names.remove_prefix(std::min(end + 1, names.size()));
            const auto address = reinterpret_cast<std::uint64_t>(dlsym(RTLD_DEFAULT, name.c_str()));
            const auto in = std::ranges::find_if(all, [&](const Mapping& m) { return address >= m.begin && address < m.end; });
            char line[32] = "-\n";
            if (address) std::snprintf(line, sizeof line, "%c %" PRIx64 "\n", in != all.end() && in->code ? 'f' : 'd', address);
            out += line;
        }
        return out;
    }

    std::vector<std::uint8_t> SaveState(const App& app, std::span<const std::uint8_t> moves) {
        Reader in{ moves };
        const std::vector<File> files = Files(in);
        std::unordered_map<std::string, std::string> names;
        for (const auto& [from, to] : rt::Composition::MovedKeys([&](std::uint64_t key) { return Moved(files, key); }))
            if (from != to) names.emplace(rt::detail::SaveableKey(from), rt::detail::SaveableKey(to));
        const auto name = [&](const std::string& key) {
            const auto it = names.find(key);
            return it == names.end() ? key : it->second;
        };
        // A list's items and a screen's contents save theirs inside another's, under such keys too.
        const auto rename = [&](const auto& self, rt::SavedValue& value) -> void {
            if (auto* text = std::get_if<std::string>(&value.v)) *text = name(*text);
            else if (auto* list = std::get_if<rt::SavedValue::List>(&value.v)) for (auto& item : *list) self(self, item);
        };
        rt::SaveableStateRegistry::Values out;
        for (auto& [key, values] : rt::SaveableStateRegistry::Deserialize(app.SaveState())) {
            auto moved = values;
            for (auto& v : moved) rename(rename, v);
            out[name(key)] = std::move(moved);
        }
        return rt::SaveableStateRegistry::Serialize(out);
    }

    std::string Apply(std::span<const std::uint8_t> patch) try {
        Reader in{ patch };
        for (auto n = in.Get<std::uint32_t>(); n > 0; --n) {
            const auto address = in.Get<std::uint64_t>(), size = in.Get<std::uint64_t>();
            const auto access = in.Get<std::uint32_t>();   // as in the ELF header: 1 run, 2 write, 4 read
            const auto bytes = in.Bytes(in.Get<std::uint32_t>());
            Protect(address, size, PROT_READ | PROT_WRITE);
            std::memcpy(reinterpret_cast<void*>(address), bytes.data(), bytes.size());
            Protect(address, size, (access & 4 ? PROT_READ : 0) | (access & 2 ? PROT_WRITE : 0) | (access & 1 ? PROT_EXEC : 0));
            if (access & 1) ClearCache(address, size);
        }
        // Unwinding tables, so exceptions pass through the new code. The section ends with a zero.
        if (const auto frames = in.Get<std::uint64_t>(), size = in.Get<std::uint64_t>(); frames && size) {
#ifdef __ANDROID__
            // LLVM's takes one entry at a time; a CIE (id 0) is not one.
            for (std::uint64_t at = frames; at + 8 <= frames + size;) {
                std::uint32_t length, id;
                std::memcpy(&length, reinterpret_cast<const void*>(at), 4);
                std::memcpy(&id, reinterpret_cast<const void*>(at + 4), 4);
                if (length == 0) break;
                if (id != 0) __register_frame(reinterpret_cast<const void*>(at));
                at += 4 + length;
            }
#else
            __register_frame(reinterpret_cast<const void*>(frames));
#endif
        }
        std::vector<std::uint64_t> starts(in.Get<std::uint32_t>());
        for (auto& s : starts) s = in.Get<std::uint64_t>();
        struct Redirect { std::uint64_t at, to; };
        std::vector<Redirect> redirects(in.Get<std::uint32_t>());
        for (auto& r : redirects) { r.at = in.Get<std::uint64_t>(); r.to = in.Get<std::uint64_t>(); }
        const std::vector<File> files = Files(in);

        // New files' variables, as a library's are when it loads.
        for (const auto s : starts) reinterpret_cast<void (*)()>(s)();
        // The page stays executable while it is written: other threads may be running it, and
        // Android refuses to make written code executable again.
        std::ranges::sort(redirects, {}, &Redirect::at);
        for (std::size_t i = 0; i < redirects.size();) {
            std::size_t end = i + 1;
            while (end < redirects.size() && redirects[end].at - redirects[end - 1].at < 65536) ++end;
            const std::uint64_t begin = redirects[i].at, size = redirects[end - 1].at + 16 - begin;
            Protect(begin, size, PROT_READ | PROT_WRITE | PROT_EXEC);
            for (; i < end; ++i) Jump(redirects[i].at, redirects[i].to);
            Protect(begin, size, PROT_READ | PROT_EXEC);
        }
        rt::Composition::Reload([&](std::uint64_t key) { return Moved(files, key); });
        return {};
    } catch (const std::exception& e) {
        return e.what();
    }
}
