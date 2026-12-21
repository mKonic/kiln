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

}
