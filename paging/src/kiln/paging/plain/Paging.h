#pragma once

// Paging as callbacks, for languages other than C++ (kiln_paging.h, kpp::paging, kiln::paging):
// a list that loads page by page while it is scrolled. Pages have text keys, and an item is a
// number that may be a pointer. C++ apps use Pager.h and LazyPagingItems.h.

#include "kiln/LongLived.h"
#include "kiln/paging/LoadState.h"
#include "kiln/runtime/Composition.h"

#include <kiln/Function.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace kiln::paging::plain {

    // One page to load. Add its items, then call Finish, or Fail, once: now or later, on any
    // thread. It is freed then.
    class Load : public LongLived {
    public:
        // The page: the initial key, or what a page before gave as its next or previous one;
        // none is the first page.
        std::optional<std::string> Key() const;
        // About how many items to give.
        int Size() const;
        LoadType Type() const;
        // An item: not 0. `drop` runs on the main thread when the list no longer has it.
        void Add(std::int64_t item, kiln::Function<void()> drop = {});
        // The keys of the pages before and after this one, none at an end of the list; and how
        // many items are there that are not loaded, when known (-1: not).
        void Finish(std::optional<std::string> previousKey, std::optional<std::string> nextKey, int itemsBefore = -1, int itemsAfter = -1);
        void Fail(const std::string& message);
        // internal
        struct Shared;
        explicit Load(std::shared_ptr<Shared> s) : m_S(std::move(s)) {}
    private:
        std::shared_ptr<Shared> m_S;
    };

    // What a list that is stored on the device asks the network for: to start over (Refresh), or for
    // more before or after what is stored. Store the answer, then call Finish, or Fail, once: now or
    // later, on any thread. It is freed then.
    class RemoteLoad : public LongLived {
    public:
        LoadType Type() const;
        // The stored items at the ends, to ask for what comes before or after them; 0: none is stored.
        // They are valid until Finish or Fail.
        std::int64_t First() const;
        std::int64_t Last() const;
        // endReached: the network has no more in that direction. The list then shows what was stored.
        void Finish(bool endReached);
        void Fail(const std::string& message);
        // internal
        struct Shared;
        explicit RemoteLoad(std::shared_ptr<Shared> s) : m_S(std::move(s)) {}
    private:
        std::shared_ptr<Shared> m_S;
    };

    enum class Status : std::uint8_t { Idle, Loading, Failed, Ended };   // Ended: nothing more there

    // The loaded list. Content that reads it runs again when it changes.
    class Items {
    public:
        virtual ~Items() = default;
        // Loaded items, and placeholders for those known of but not loaded.
        virtual int Count() const = 0;
        // The item at `index`, 0 for a placeholder. It loads more near an end: ask for the ones
        // that show.
        virtual std::int64_t Get(int index) = 0;
        // The same without loading, for keys.
        virtual std::int64_t Peek(int index) const = 0;
        // The first load or a refresh, and the pages before and after what is loaded.
        virtual Status StatusOf(LoadType type) const = 0;
        // Why it failed.
        virtual std::string Error(LoadType type) const = 0;
        // Loads again: what failed; or everything, around the place that shows.
        virtual void Retry() = 0;
        virtual void Refresh() = 0;
        // What the pages are made of changed: loads them again around the place that shows, without
        // asking the network.
        virtual void Reload() = 0;
    };

    // The list `load` gives pages for, kept while the content shows. It starts over when `input`
    // changes.
    Items& RememberItems(const PagingConfig& config, kiln::Function<void(Load&)> load, std::optional<std::string> initialKey = std::nullopt,
                         rt::Key input = {}, rt::Key key = {});
    // The same for a list that is stored on the device and comes from the network: `load` gives pages of
    // what is stored, and `remote` is asked when that ends. refreshFirst: also when the list opens, for
    // what is stored may be old.
    Items& RememberRemoteItems(const PagingConfig& config, kiln::Function<void(Load&)> load, kiln::Function<void(RemoteLoad&)> remote,
                               bool refreshFirst = true, std::optional<std::string> initialKey = std::nullopt, rt::Key input = {}, rt::Key key = {});

}
