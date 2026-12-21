#include "kiln/paging/plain/Paging.h"

#include "kiln/paging/LazyPagingItems.h"
#include "kiln/paging/Pager.h"
#include "kiln/runtime/Channel.h"
#include "kiln/runtime/Task.h"

#include <vector>

namespace kiln::paging::plain {

    namespace {
        struct Item {
            std::int64_t value;
            kiln::Function<void()> drop;
            std::string pageKey;       // of the page it came with
            bool hasPageKey = false;
            rt::Dispatcher* home;      // drop runs there
            Item(std::int64_t v, kiln::Function<void()> d, rt::Dispatcher* h) : value(v), drop(std::move(d)), home(h) {}
            Item(const Item&) = delete;
            ~Item() {
                if (!drop) return;
                home->PostFromAnyThread([drop = std::move(drop)] { drop(); });
            }
        };
        using ItemPtr = std::shared_ptr<const Item>;
        using Page = paging::Page<std::string, ItemPtr>;
        using Result = LoadResult<std::string, ItemPtr>;
    }

    struct Load::Shared {
        LoadParams<std::string> params;
        Page page;
        rt::Dispatcher* home = &rt::Dispatcher::Main();   // the thread that loads
        rt::Channel<Result> result{ 1 };
    };

    std::optional<std::string> Load::Key() const { return m_S->params.key; }
    int Load::Size() const { return m_S->params.loadSize; }
    LoadType Load::Type() const { return m_S->params.type; }
    void Load::Add(std::int64_t item, kiln::Function<void()> drop) {
        auto i = std::make_shared<Item>(item, std::move(drop), m_S->home);
        if (const auto& key = m_S->params.key) { i->pageKey = *key; i->hasPageKey = true; }
        m_S->page.data.push_back(std::move(i));
    }
    void Load::Finish(std::optional<std::string> previousKey, std::optional<std::string> nextKey, int itemsBefore, int itemsAfter) {
        m_S->page.prevKey = std::move(previousKey);
        m_S->page.nextKey = std::move(nextKey);
        if (itemsBefore >= 0) m_S->page.itemsBefore = itemsBefore;
        if (itemsAfter >= 0) m_S->page.itemsAfter = itemsAfter;
        m_S->home->PostFromAnyThread([s = m_S] { s->result.TrySend(Result(std::move(s->page))); });
        delete this;
    }
    void Load::Fail(const std::string& message) {
        m_S->home->PostFromAnyThread([s = m_S, message] { s->result.TrySend(Result(LoadError::Of(std::runtime_error(message)))); });
        delete this;
    }

    namespace {
        class Source final : public PagingSource<std::string, ItemPtr> {
        public:
            explicit Source(kiln::Function<void(plain::Load&)> load) : m_Load(std::move(load)) {}
            rt::Task<Result> Load(Params params) override {
                auto shared = std::make_shared<plain::Load::Shared>();
                shared->params = std::move(params);
                m_Load(*new plain::Load(shared));
                std::optional<Result> r = co_await shared->result.Next();
                co_return r ? std::move(*r) : Result(LoadInvalid{});
            }
            // The page the place that shows came with.
            std::optional<std::string> GetRefreshKey(const State& state) override {
                if (!state.anchorPosition) return std::nullopt;
                const ItemPtr* item = state.ClosestItemToPosition(*state.anchorPosition);
                return item && (*item)->hasPageKey ? std::optional((*item)->pageKey) : std::nullopt;
            }
        private:
            kiln::Function<void(plain::Load&)> m_Load;
        };

        class List final : public Items {
        public:
            List(const PagingConfig& config, kiln::Function<void(plain::Load&)> load, std::optional<std::string> initialKey)
                : m_Pager(config, [load = std::move(load)] { return std::make_shared<Source>(load); }, std::move(initialKey)), flow(m_Pager.Flow()) {}
            int Count() const override { return items->ItemCount(); }
            std::int64_t Get(int index) override { return index >= 0 && index < items->ItemCount() ? Value(items->Get(index)) : 0; }
            std::int64_t Peek(int index) const override { return index >= 0 && index < items->ItemCount() ? Value(items->Peek(index)) : 0; }
            Status StatusOf(LoadType type) const override {
                const LoadState& s = Of(type);
                return s.IsLoading() ? Status::Loading : s.IsError() ? Status::Failed : s.endOfPaginationReached ? Status::Ended : Status::Idle;
            }
            std::string Error(LoadType type) const override {
                const LoadState& s = Of(type);
                if (!s.IsError()) return {};
                try { std::rethrow_exception(s.error); } catch (const std::exception& e) { return e.what(); } catch (...) { return "unknown error"; }
            }
            void Retry() override { items->Retry(); }
            void Refresh() override { items->Refresh(); }
        private:
            static std::int64_t Value(const ItemPtr* i) { return i ? (*i)->value : 0; }
            const LoadState& Of(LoadType type) const {
                const CombinedLoadStates& s = items->LoadState();
                return type == LoadType::Refresh ? s.refresh : type == LoadType::Prepend ? s.prepend : s.append;
            }
            Pager<std::string, ItemPtr> m_Pager;
        public:
            PagingDataFlow<ItemPtr> flow;
            LazyPagingItems<ItemPtr>* items = nullptr;
        };
    }

    Items& RememberItems(const PagingConfig& config, kiln::Function<void(Load&)> load, std::optional<std::string> initialKey, rt::Key input, rt::Key key) {
        auto& list = rt::Composition::Current()->Remember<std::shared_ptr<List>>(
            [&] { return std::make_shared<List>(config, std::move(load), std::move(initialKey)); }, rt::Keys(input.value), key);
        list->items = &CollectAsLazyPagingItems(list->flow, key);
        return *list;
    }

}
