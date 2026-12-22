#include "kiln/paging/plain/Paging.h"

#include "kiln/paging/LazyPagingItems.h"
#include "kiln/paging/Pager.h"
#include "kiln/paging/RemoteMediator.h"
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

    struct RemoteLoad::Shared {
        LoadType type = LoadType::Refresh;
        ItemPtr first, last;
        rt::Dispatcher* home = &rt::Dispatcher::Main();
        rt::Channel<paging::MediatorResult> result{ 1 };
    };
    LoadType RemoteLoad::Type() const { return m_S->type; }
    std::int64_t RemoteLoad::First() const { return m_S->first ? m_S->first->value : 0; }
    std::int64_t RemoteLoad::Last() const { return m_S->last ? m_S->last->value : 0; }
    void RemoteLoad::Finish(bool endReached) {
        m_S->home->PostFromAnyThread([s = m_S, endReached] { s->result.TrySend(paging::MediatorResult::Succeeded(endReached)); });
        delete this;
    }
    void RemoteLoad::Fail(const std::string& message) {
        m_S->home->PostFromAnyThread([s = m_S, message] { s->result.TrySend(paging::MediatorResult::Failed(std::runtime_error(message))); });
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

        using Factory = InvalidatingPagingSourceFactory<std::string, ItemPtr>;

        class Remote final : public RemoteMediator<std::string, ItemPtr> {
        public:
            Remote(std::shared_ptr<Factory> sources, kiln::Function<void(RemoteLoad&)> load, bool refreshFirst)
                : m_Sources(std::move(sources)), m_Load(std::move(load)), m_RefreshFirst(refreshFirst) {}
            rt::Task<paging::MediatorResult> Load(LoadType type, PagingState<std::string, ItemPtr> state) override {
                auto shared = std::make_shared<RemoteLoad::Shared>();
                shared->type = type;
                if (const auto* i = state.FirstItemOrNull()) shared->first = *i;
                if (const auto* i = state.LastItemOrNull()) shared->last = *i;
                m_Load(*new RemoteLoad(shared));
                std::optional<paging::MediatorResult> r = co_await shared->result.Next();
                if (!r) co_return paging::MediatorResult::Failed(std::runtime_error("the load was dropped"));
                if (std::holds_alternative<paging::MediatorResult::Success>(r->value)) m_Sources->Invalidate();
                co_return std::move(*r);
            }
            rt::Task<paging::InitializeAction> Initialize() override {
                co_return m_RefreshFirst ? paging::InitializeAction::LaunchInitialRefresh : paging::InitializeAction::SkipInitialRefresh;
            }
        private:
            std::shared_ptr<Factory> m_Sources;
            kiln::Function<void(RemoteLoad&)> m_Load;
            bool m_RefreshFirst;
        };

        class List final : public Items {
        public:
            List(const PagingConfig& config, kiln::Function<void(plain::Load&)> load, kiln::Function<void(RemoteLoad&)> remote, bool refreshFirst,
                 std::optional<std::string> initialKey)
                : m_Sources(std::make_shared<Factory>([load = std::move(load)] { return std::make_shared<Source>(load); })),
                  m_Pager(config, [f = m_Sources] { return (*f)(); }, std::move(initialKey),
                          remote ? std::make_shared<Remote>(m_Sources, std::move(remote), refreshFirst) : nullptr),
                  flow(m_Pager.Flow()) {}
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
            void Reload() override { m_Sources->Invalidate(); }
        private:
            static std::int64_t Value(const ItemPtr* i) { return i ? (*i)->value : 0; }
            const LoadState& Of(LoadType type) const {
                const CombinedLoadStates& s = items->LoadState();
                return type == LoadType::Refresh ? s.refresh : type == LoadType::Prepend ? s.prepend : s.append;
            }
            std::shared_ptr<Factory> m_Sources;
            Pager<std::string, ItemPtr> m_Pager;
        public:
            PagingDataFlow<ItemPtr> flow;
            LazyPagingItems<ItemPtr>* items = nullptr;
        };
    }

    Items& RememberItems(const PagingConfig& config, kiln::Function<void(Load&)> load, std::optional<std::string> initialKey, rt::Key input, rt::Key key) {
        return RememberRemoteItems(config, std::move(load), {}, false, std::move(initialKey), input, key);
    }
    Items& RememberRemoteItems(const PagingConfig& config, kiln::Function<void(Load&)> load, kiln::Function<void(RemoteLoad&)> remote, bool refreshFirst,
                               std::optional<std::string> initialKey, rt::Key input, rt::Key key) {
        auto& list = rt::Composition::Current()->Remember<std::shared_ptr<List>>(
            [&] { return std::make_shared<List>(config, std::move(load), std::move(remote), refreshFirst, std::move(initialKey)); }, rt::Keys(input.value), key);
        list->items = &CollectAsLazyPagingItems(list->flow, key);
        return *list;
    }

}
