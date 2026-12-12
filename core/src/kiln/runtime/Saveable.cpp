#include "kiln/runtime/Saveable.h"
#include <kiln/Function.h>

#include <cstring>
#include <stdexcept>
#include <string_view>

namespace kiln::rt {

    std::optional<SavedValue> SaveableStateRegistry::ConsumeRestored(const std::string& key) {
        auto it = m_Restored.find(key);
        if (it == m_Restored.end() || it->second.empty()) return std::nullopt;
        SavedValue v = std::move(it->second.front());
        it->second.erase(it->second.begin());
        if (it->second.empty()) m_Restored.erase(it);
        if (v.IsNull()) return std::nullopt;
        return v;
    }

    namespace {
        bool IsBlankKey(std::string_view key) {
            // Kotlin Char.isWhitespace on Android: ASCII space/control whitespace and
            // Unicode space, line and paragraph separators. All are BMP characters.
            while (!key.empty()) {
                const auto ch = static_cast<unsigned char>(key.front());
                if (ch == ' ' || (ch >= 9 && ch <= 13) || (ch >= 0x1c && ch <= 0x1f)) {
                    key.remove_prefix(1);
                    continue;
                }
                if (key.starts_with("\xc2\xa0")) {
                    key.remove_prefix(2); // U+00A0
                    continue;
                }
                if (key.size() >= 3) {
                    const auto second = static_cast<unsigned char>(key[1]);
                    const auto third = static_cast<unsigned char>(key[2]);
                    if ((ch == 0xe1 && second == 0x9a && third == 0x80) || // U+1680
                        (ch == 0xe2 && second == 0x80 && ((third >= 0x80 && third <= 0x8a) || third == 0xa8 || third == 0xa9 || third == 0xaf)) ||
                        (ch == 0xe2 && second == 0x81 && third == 0x9f) || // U+205F
                        (ch == 0xe3 && second == 0x80 && third == 0x80)) { // U+3000
                        key.remove_prefix(3);
                        continue;
                    }
                }
                return false;
            }
            return true;
        }
    }

    std::uint64_t SaveableStateRegistry::RegisterProvider(const std::string& key, kiln::Function<SavedValue()> provider) {
        if (IsBlankKey(key)) throw std::invalid_argument("Registered key is empty or blank");
        const std::uint64_t id = m_NextId++;
        m_Providers[key].emplace_back(id, std::move(provider));
        return id;
    }

    void SaveableStateRegistry::Unregister(const std::string& key, std::uint64_t id) {
        auto it = m_Providers.find(key);
        if (it == m_Providers.end()) return;
        std::erase_if(it->second, [id](const auto& p) { return p.first == id; });
        if (it->second.empty()) m_Providers.erase(it);
    }

    SaveableStateRegistry::Values SaveableStateRegistry::PerformSave() const {
        Values out = m_Restored;
        for (const auto& [key, list] : m_Providers) {
            if (list.size() == 1) {
                SavedValue v = list[0].second();
                // A lone null provider adds nothing. Don't discard a restore value that
                // hasn't been consumed yet (SaveableStateValue.value).
                if (!v.IsNull()) out[key] = { std::move(v) };
            } else {
                std::vector<SavedValue> values;
                values.reserve(list.size());
                for (const auto& p : list) values.push_back(p.second());   // nulls keep the order
                out[key] = std::move(values);
            }
        }
        return out;
    }

    // --- SaveableStateHolder -------------------------------------------------------------------

    std::shared_ptr<SaveableStateRegistry> SaveableStateHolder::Open(const std::string& key) {
        auto& live = m_Live[key];
        if (!live) {
            SaveableStateRegistry::Values restored;
            if (auto it = m_Saved.find(key); it != m_Saved.end()) { restored = std::move(it->second); m_Saved.erase(it); }
            live = std::make_shared<SaveableStateRegistry>(std::move(restored));
            if (m_Keys) m_Keys->Add(key);
        }
        return live;
    }

    void SaveableStateHolder::Close(const std::string& key, const SaveableStateRegistry* expected) {
        auto it = m_Live.find(key);
        if (it == m_Live.end() || (expected && it->second.get() != expected)) return;
        m_Saved[key] = it->second->PerformSave();
        m_Live.erase(it);
    }

    void SaveableStateHolder::RemoveState(const std::string& key) {
        m_Saved.erase(key);
        m_Live.erase(key);
        if (m_Keys) m_Keys->Remove(key);
    }

    const std::unordered_set<std::string>& SaveableStateHolder::Keys() const {
        if (!m_Keys) {
            std::unordered_set<std::string> keys;
            for (const auto& [key, _] : m_Saved) keys.insert(key);
            for (const auto& [key, _] : m_Live) keys.insert(key);
            m_Keys = std::make_unique<StateSet<std::string>>(std::move(keys));
        }
        return m_Keys->Get();
    }

    // Encoded as [key, [name, [values...]]...] pairs.
    SavedValue SaveableStateHolder::Save() const {
        auto encode = [](const std::string& key, const SaveableStateRegistry::Values& values) {
            SavedValue::List entries;
            for (const auto& [name, list] : values) entries.push_back(SavedValue::List{ SavedValue(name), SavedValue(SavedValue::List(list)) });
            return SavedValue(SavedValue::List{ SavedValue(key), SavedValue(std::move(entries)) });
        };
        SavedValue::List out;
        for (const auto& [key, values] : m_Saved) if (!values.empty()) out.push_back(encode(key, values));
        for (const auto& [key, reg] : m_Live) {
            auto values = reg->PerformSave();
            if (!values.empty()) out.push_back(encode(key, values));
        }
        if (out.empty()) return {};
        return SavedValue(std::move(out));
    }

    void SaveableStateHolder::Restore(const SavedValue& saved) {
        const auto* list = std::get_if<SavedValue::List>(&saved.v);
        if (!list) return;
        for (const SavedValue& e : *list) {
            const auto* pair = std::get_if<SavedValue::List>(&e.v);
            if (!pair || pair->size() != 2) continue;
            const auto* key = std::get_if<std::string>(&(*pair)[0].v);
            const auto* entries = std::get_if<SavedValue::List>(&(*pair)[1].v);
            if (!key || !entries) continue;
            SaveableStateRegistry::Values values;
            for (const SavedValue& en : *entries) {
                const auto* p = std::get_if<SavedValue::List>(&en.v);
                if (!p || p->size() != 2) continue;
                const auto* name = std::get_if<std::string>(&(*p)[0].v);
                const auto* vals = std::get_if<SavedValue::List>(&(*p)[1].v);
                if (name && vals) values[*name] = *vals;
            }
            m_Saved[*key] = std::move(values);
            if (m_Keys) m_Keys->Add(*key);
        }
    }

    SaveableStateHolder& RememberSaveableStateHolder(Key key) {
        auto& c = *Composition::Current();
        SaveableStateRegistry* registry = c.Read(LocalSaveableStateRegistry);
        const std::string k = detail::SaveableKey(c.CompositeKey(key));
        auto& holder = c.Remember<std::shared_ptr<SaveableStateHolder>>([&] {
            auto h = std::make_shared<SaveableStateHolder>();
            if (registry) if (auto s = registry->ConsumeRestored(k)) h->Restore(*s);
            return h;
        }, {}, key);
        c.DisposableEffect(Keys(registry, k), [registry, k, keep = holder] {
            if (!registry) return kiln::Function<void()>([] {});
            const std::uint64_t id = registry->RegisterProvider(k, [keep] { return keep->Save(); });
            return kiln::Function<void()>([registry, alive = registry->AliveToken(), k, id] { if (!alive.expired()) registry->Unregister(k, id); });
        }, key);
        return *holder;
    }

    // --- serialisation: a small tagged format (one blob in the Activity bundle) ----------------

    namespace {
        enum Tag : std::uint8_t { Null, False, True, Int, Float, Str, List };
        constexpr std::uint32_t kMagic = 0x4B534156;   // "KSAV"

        void PutU32(std::vector<std::uint8_t>& o, std::uint32_t v) { for (int i = 0; i < 4; ++i) o.push_back(std::uint8_t(v >> (8 * i))); }
        void PutU64(std::vector<std::uint8_t>& o, std::uint64_t v) { for (int i = 0; i < 8; ++i) o.push_back(std::uint8_t(v >> (8 * i))); }
        void PutStr(std::vector<std::uint8_t>& o, const std::string& s) { PutU32(o, std::uint32_t(s.size())); o.insert(o.end(), s.begin(), s.end()); }

        void Put(std::vector<std::uint8_t>& o, const SavedValue& v) {
            std::visit([&](const auto& x) {
                using X = std::decay_t<decltype(x)>;
                if constexpr (std::is_same_v<X, std::monostate>) o.push_back(Null);
                else if constexpr (std::is_same_v<X, bool>) o.push_back(x ? True : False);
                else if constexpr (std::is_same_v<X, std::int64_t>) { o.push_back(Int); PutU64(o, std::uint64_t(x)); }
                else if constexpr (std::is_same_v<X, double>) { o.push_back(Float); std::uint64_t b; std::memcpy(&b, &x, 8); PutU64(o, b); }
                else if constexpr (std::is_same_v<X, std::string>) { o.push_back(Str); PutStr(o, x); }
                else { o.push_back(List); PutU32(o, std::uint32_t(x.size())); for (const auto& e : x) Put(o, e); }
            }, v.v);
        }

        struct Reader {
            std::span<const std::uint8_t> b;
            std::size_t at = 0;
            bool ok = true;
            bool Need(std::size_t n) { if (at + n > b.size()) ok = false; return ok; }
            std::uint8_t U8() { return Need(1) ? b[at++] : 0; }
            std::uint32_t U32() { std::uint32_t v = 0; if (Need(4)) for (int i = 0; i < 4; ++i) v |= std::uint32_t(b[at++]) << (8 * i); return v; }
            std::uint64_t U64() { std::uint64_t v = 0; if (Need(8)) for (int i = 0; i < 8; ++i) v |= std::uint64_t(b[at++]) << (8 * i); return v; }
            std::string ReadStr() {
                const std::uint32_t n = U32();
                if (!Need(n)) return {};
                std::string s(reinterpret_cast<const char*>(b.data() + at), n);
                at += n;
                return s;
            }
            SavedValue Value(int depth = 0) {
                if (depth > 64) { ok = false; return {}; }
                switch (U8()) {
                    case Null: return {};
                    case False: return SavedValue(false);
                    case True: return SavedValue(true);
                    case Int: return SavedValue(std::int64_t(U64()));
                    case Float: { const std::uint64_t u = U64(); double d; std::memcpy(&d, &u, 8); return SavedValue(d); }
                    case Str: return SavedValue(ReadStr());
                    case List: {
                        const std::uint32_t n = U32();
                        SavedValue::List l;
                        for (std::uint32_t i = 0; i < n && ok; ++i) l.push_back(Value(depth + 1));
                        return SavedValue(std::move(l));
                    }
                    default: ok = false; return {};
                }
            }
        };
    }

    std::vector<std::uint8_t> SaveableStateRegistry::Serialize(const Values& values) {
        std::vector<std::uint8_t> o;
        PutU32(o, kMagic);
        PutU32(o, std::uint32_t(values.size()));
        for (const auto& [key, list] : values) {
            PutStr(o, key);
            PutU32(o, std::uint32_t(list.size()));
            for (const auto& v : list) Put(o, v);
        }
        return o;
    }

    SaveableStateRegistry::Values SaveableStateRegistry::Deserialize(std::span<const std::uint8_t> bytes) {
        Reader r{ bytes };
        if (bytes.empty() || r.U32() != kMagic) return {};
        Values out;
        const std::uint32_t n = r.U32();
        for (std::uint32_t i = 0; i < n && r.ok; ++i) {
            std::string key = r.ReadStr();
            const std::uint32_t m = r.U32();
            std::vector<SavedValue> list;
            for (std::uint32_t j = 0; j < m && r.ok; ++j) list.push_back(r.Value());
            out.emplace(std::move(key), std::move(list));
        }
        return r.ok ? out : Values{};
    }

    namespace detail {
        std::string SaveableKey(std::uint64_t k) {
            const char* digits = "0123456789abcdefghijklmnopqrstuvwxyz";
            std::string s;
            do { s.insert(s.begin(), digits[k % 36]); k /= 36; } while (k);
            return s;
        }
    }


    void SaveableStateProvider(SaveableStateHolder& holder, const std::string& key, kiln::Function<void()> content) {
        auto* c = Composition::Current();
        SaveableStateHolder* h = &holder;
        // A holder owned by a shared_ptr (rememberSaveableStateHolder's) may go first when the
        // content lives in a subcomposition disposed after it: then there is nothing to close.
        std::weak_ptr<SaveableStateHolder> weak = holder.weak_from_this();
        const bool shared = !weak.expired();
        // key(key) { ... }: each key's content is its own group.
        c->Child([c, h, weak, shared, key, content = std::move(content)] {
            auto& registry = c->Remember<std::shared_ptr<SaveableStateRegistry>>([&] {
                // Construct while composing, but claim the key only after disposals run.
                // If this replaces a provider in the same apply, it may still be live here.
                SaveableStateRegistry::Values restored;
                if (auto active = h->m_Live.find(key); active != h->m_Live.end())
                    restored = active->second->PerformSave();
                else if (auto saved = h->m_Saved.find(key); saved != h->m_Saved.end())
                    restored = saved->second;
                return std::make_shared<SaveableStateRegistry>(std::move(restored));
            }, Keys(h));
            // Forgotten in reverse order: save the registry before the content's
            // rememberSaveable providers unregister themselves.
            c->Provide(LocalSaveableStateRegistry, registry.get(), content);
            c->DisposableEffect(Keys(h), [h, weak, shared, key, registry] {
                auto keep = weak.lock();
                if (shared && !keep) return kiln::Function<void()>{};
                if (!h->m_Live.emplace(key, registry).second)
                    throw std::invalid_argument("SaveableStateProvider key used multiple times: " + key);
                h->m_Saved.erase(key);
                if (h->m_Keys) h->m_Keys->Add(key);
                return kiln::Function<void()>([h, weak, shared, key, registry] {
                    if (!shared) h->Close(key, registry.get());
                    else if (auto live = weak.lock()) live->Close(key, registry.get());
                });
            });
        }, Key(std::string_view(key)));
    }

}
