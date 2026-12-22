// Lists that load page by page, for kiln++: kiln_paging.hpp with items of any type.
//
//   auto notes = kpp::paging::remember_list<Note>(kpp::paging::Config().page_size(30), [](kpp::paging::Page<Note> page) {
//       const int n = page.key() ? std::stoi(*page.key()) : 0;
//       fetch(n, [=](std::vector<Note> got) { page.finish(std::move(got), {}, std::to_string(n + 1)); });
//   });
//   // notes.count(), and notes.get(i): null for one that is not loaded yet.
#pragma once

#include <kiln/kiln_paging.hpp>

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kpp::paging {

    // One page to load: give its items with finish, now or later, on any thread. When every copy is
    // gone without that, the load failed.
    template<typename T>
    class Page {
    public:
        explicit Page(Load load) : m_S(std::make_shared<Shared>(load)) {}
        // The page: the initial key, or what a page before gave as its next or previous one.
        // Nothing for the first page.
        const std::optional<std::string>& key() const { return m_S->key; }
        // About how many items to give.
        int32_t size() const { return m_S->size; }
        kiln_load_type type() const { return m_S->type; }
        // The page's items, and the keys of the pages before and after it (none at an end).
        // `before` and `after`: how many items there are that are not loaded, if that is known. The
        // list shows placeholders for them.
        void finish(std::vector<T> items, std::optional<std::string> previous, std::optional<std::string> next, int32_t before = -1, int32_t after = -1) const {
            if (m_S->ended.exchange(true)) return;
            for (auto& item : items) {
                auto* p = new std::shared_ptr<const T>(std::make_shared<const T>(std::move(item)));
                m_S->load.add(int64_t(reinterpret_cast<intptr_t>(p)), [p] { delete p; });
            }
            kiln_paging_load_finish(m_S->load.get(), previous ? previous->c_str() : nullptr, next ? next->c_str() : nullptr, before, after);
        }
        void fail(const std::string& message) const { if (!m_S->ended.exchange(true)) m_S->load.fail(message); }
    private:
        struct Shared {
            explicit Shared(Load l) : load(l), size(l.size()), type(l.type()) { if (const char* k = kiln_paging_load_key(l.get())) key = k; }
            ~Shared() { if (!ended) load.fail("the load was dropped"); }
            Load load;
            std::optional<std::string> key;
            int32_t size;
            kiln_load_type type;
            std::atomic<bool> ended{ false };
        };
        std::shared_ptr<Shared> m_S;
    };

    // What a list that is stored on the device asks the network for: to start over
    // (KILN_LOAD_TYPE_REFRESH), or for more before or after what is stored. Store the answer, then call
    // finish, now or later, on any thread. When every copy is gone without that, it failed.
    template<typename T>
    class Remote {
    public:
        explicit Remote(RemoteLoad load) : m_S(std::make_shared<Shared>(load)) {}
        kiln_load_type type() const { return m_S->type; }
        // The stored items at the ends; null: none is stored.
        const std::shared_ptr<const T>& first() const { return m_S->first; }
        const std::shared_ptr<const T>& last() const { return m_S->last; }
        // end_reached: the network has no more in that direction.
        void finish(bool end_reached) const { if (!m_S->ended.exchange(true)) m_S->load.finish(end_reached); }
        void fail(const std::string& message) const { if (!m_S->ended.exchange(true)) m_S->load.fail(message); }
    private:
        static std::shared_ptr<const T> Of(int64_t p) { return p ? *reinterpret_cast<const std::shared_ptr<const T>*>(intptr_t(p)) : nullptr; }
        struct Shared {
            explicit Shared(RemoteLoad l) : load(l), type(l.type()), first(Of(l.first())), last(Of(l.last())) {}
            ~Shared() { if (!ended) load.fail("the load was dropped"); }
            RemoteLoad load;
            kiln_load_type type;
            std::shared_ptr<const T> first, last;
            std::atomic<bool> ended{ false };
        };
        std::shared_ptr<Shared> m_S;
    };

    // The loaded items. Content that reads them runs again when they change.
    template<typename T>
    class List {
    public:
        explicit List(Items items) : m_Items(items) {}
        // Loaded items, and placeholders for those known of but not loaded.
        int32_t count() const { return m_Items.count(); }
        // The item, null for a placeholder. It loads more near an end: ask for the ones that show.
        std::shared_ptr<const T> get(int32_t index) const { return Of(m_Items.get(index)); }
        // The same without loading, for keys.
        std::shared_ptr<const T> peek(int32_t index) const { return Of(m_Items.peek(index)); }
        kiln_paging_status status(kiln_load_type type) const { return m_Items.status_of(type); }
        // Why it failed.
        std::string error(kiln_load_type type) const { return m_Items.error(type); }
        // Loads again what failed.
        void retry() const { m_Items.retry(); }
        // Loads everything again, around the place that shows.
        void refresh() const { m_Items.refresh(); }
        // What the pages are made of changed: loads them again without asking the network.
        void reload() const { m_Items.reload(); }
    private:
        static std::shared_ptr<const T> Of(int64_t p) { return p ? *reinterpret_cast<const std::shared_ptr<const T>*>(intptr_t(p)) : nullptr; }
        Items m_Items;
    };

    // The list `load(Page<T>)` gives pages for, kept while the content shows; it starts over when
    // `input` changes. `initial`: the key of the page to start with.
    template<typename T, typename F>
    List<T> remember_list(Built<kiln_paging_config> config, F load, Words initial = nullptr, Key input = kpp::Key(0), Key key = {}) {
        return List<T>(remember_items(std::move(config), [load = std::move(load)](Load l) mutable { load(Page<T>(l)); }, std::move(initial), input, key));
    }
    // The same for a list that is stored on the device and comes from the network: `load` gives pages of
    // what is stored, and `remote(Remote<T>)` is asked when that ends; with refresh_first also when
    // the list opens, for what is stored may be old.
    template<typename T, typename F, typename R>
    List<T> remember_remote_list(Built<kiln_paging_config> config, F load, R remote, bool refresh_first = true, Words initial = nullptr, Key input = kpp::Key(0), Key key = {}) {
        return List<T>(remember_remote_items(std::move(config), [load = std::move(load)](Load l) mutable { load(Page<T>(l)); },
                                             [remote = std::move(remote)](RemoteLoad l) mutable { remote(Remote<T>(l)); }, refresh_first, std::move(initial), input, key));
    }

}
