#include "Check.h"

#include "kiln/foundation/AndroidExternalSurface.h"
#include "kiln/foundation/Layouts.h"

#include <map>

using namespace kiln;
using namespace kiln::foundation;

TEST(ExternalSurfaceFollowsItsElementAndLifecycle) {
    ui::Owner owner;
    owner.SetDensity({ 1, 1 });
    rt::Composition comp(owner.Root(), rt::Dispatcher::Main());
    std::map<int, ui::ExternalSurfaceConfig> surfaces;
    std::vector<int> released;
    ui::ExternalSurfaceHost host;
    host.create = [&](int id, const ui::ExternalSurfaceConfig& c) { surfaces[id] = c; };
    host.update = [&](int id, const ui::ExternalSurfaceConfig& c) { surfaces[id] = c; };
    host.release = [&](int id) { released.push_back(id); surfaces.erase(id); };
    owner.SetExternalSurfaceHost(host);

    rt::State<bool> shown{ true };
    rt::State<float> top{ 10 };
    int inits = 0, started = 0, changed = 0, destroyed = 0;
    bool ended = false;
    comp.SetContent([&] {
        Column(Modifier{}, [&] {
            foundation::Box(SizeMod(Modifier{}, ui::Dp(10), ui::Dp(top.Get())));
            if (shown.Get())
                AndroidExternalSurface(SizeMod(Modifier{}, ui::Dp(100), ui::Dp(50)), false, {}, AndroidExternalSurfaceZOrder::MediaOverlay, true,
                                       [&](AndroidExternalSurfaceScope& s) {
                                           ++inits;
                                           s.OnSurface([&](SurfaceCoroutineScope& scope, Surface, int w, int h) -> rt::Task<> {
                                               ++started;
                                               CHECK(w == 100 && h == 50 && scope.IsActive());
                                               scope.OnChanged([&](Surface, int, int) { ++changed; });
                                               scope.OnDestroyed([&](Surface) { ++destroyed; });
                                               struct End { bool* e; ~End() { *e = true; } } end{ &ended };
                                               co_await rt::Delay(3600 * 1000);   // until cancelled
                                           });
                                       });
        });
    });
    auto pump = [&] {
        rt::Observation::ApplyChanges();
        rt::Dispatcher::Main().RunPending();
        comp.Recompose();
        owner.MeasureAndLayout({ 300, 300 });
        rt::Dispatcher::Main().RunPending();
    };
    pump();
    CHECK(surfaces.size() == 1 && inits == 1);
    const int id = surfaces.begin()->first;
    const auto& c = surfaces.begin()->second;
    CHECK(c.bounds == (ui::IntRect{ 0, 10, 100, 60 }) && c.visible && !c.opaque && c.zOrder == 1 && c.secure && !c.embedded);

    // The host makes the surface: onSurface runs; a same-size change is not reported.
    int fakeWindow = 0;
    owner.DispatchExternalSurfaceCreated(id, ui::PlatformSurface{ &fakeWindow }, 100, 50);
    rt::Dispatcher::Main().RunPending();
    CHECK_EQ(started, 1);
    owner.DispatchExternalSurfaceChanged(id, ui::PlatformSurface{ &fakeWindow }, 100, 50);
    owner.DispatchExternalSurfaceChanged(id, ui::PlatformSurface{ &fakeWindow }, 120, 50);
    CHECK_EQ(changed, 1);

    // Moving the element moves the surface.
    top.Set(20);
    pump();
    CHECK(surfaces[id].bounds == (ui::IntRect{ 0, 20, 100, 70 }));

    // Leaving: destroyed (the task cancelled) and released; onInit ran once.
    shown.Set(false);
    pump();
    CHECK(destroyed == 1 && ended && released == std::vector<int>{ id } && surfaces.empty() && inits == 1);
}

namespace {
    // A host that keeps child surfaces, counting the packages it shows and releases.
    struct ChildHostHarness {
        ui::Owner owner;
        rt::Composition comp{ owner.Root(), rt::Dispatcher::Main() };
        struct Child { int zOrder; ui::IntSize fixed; ui::IntRect bounds; bool visible = false; void* shown = nullptr; };
        std::map<int, Child> children;
        std::vector<void*> released;
        int token = 0, display = 0;
        ChildHostHarness() {
            owner.SetDensity({ 1, 1 });
            ui::InteropViewHost host;
            host.place = [this](int id, ui::IntRect r, bool visible) { children[id].bounds = r; children[id].visible = visible; };
            host.release = [this](int id) { children.erase(id); };
            host.childSurface.create = [this](int id, int z, ui::IntSize fixed) { children[id] = { z, fixed, {} }; Attach(true); };
            host.childSurface.configure = [this](int id, int z, ui::IntSize fixed) { children[id].zOrder = z; children[id].fixed = fixed; };
            host.childSurface.info = [this](int) {
                ui::ChildSurfaceInfo i;
                i.hostToken = std::shared_ptr<void>(&token, [](void*) {});
                i.display = std::shared_ptr<void>(&display, [](void*) {});
                return std::optional(i);
            };
            host.childSurface.show = [this](int id, void* p) {
                if (children[id].shown) released.push_back(children[id].shown);
                children[id].shown = p;
            };
            host.childSurface.releasePackage = [this](void* p) { released.push_back(p); };
            owner.SetInteropViewHost(std::move(host));
        }
        ~ChildHostHarness() { comp.SetContent([] {}); Pump(); }
        void Attach(bool attached) { for (auto& [id, c] : children) if (auto* client = owner.InteropViewClientOf(id)) client->OnWindowAttached(attached); }
        void Pump() {
            for (int i = 0; i < 2; ++i) {
                rt::Observation::ApplyChanges();
                rt::Dispatcher::Main().RunPending();
                comp.Recompose();
                owner.MeasureAndLayout({ 300, 300 });
                rt::Dispatcher::Main().RunPending();
            }
        }
        Child& Only() { return children.begin()->second; }
    };
}

TEST(ChildSurfaceHostSessionFollowsItsElement) {
    ChildHostHarness h;
    int a = 0, b = 0, late = 0;   // packages
    rt::State<bool> shown{ true };
    rt::State<float> width{ 0 };
    rt::State<ui::IntSize> fixed{ {} };
    int started = 0;
    std::vector<ui::IntSize> sizes;
    std::vector<std::string> order;
    ChildSurfaceHostScope* scope = nullptr;
    h.comp.SetContent([&] {
        Column(Modifier{}, [&] {
            if (!shown.Get()) return;
            AndroidExternalSurface(SizeMod(Modifier{}, ui::Dp(width.Get()), ui::Dp(40)), true, fixed.Get(), AndroidExternalSurfaceZOrder::OnTop, false,
                                   [&](AndroidExternalSurfaceHostScope& s) {
                                       s.OnChildSurfaceHost([&](ChildSurfaceHostScope& host) -> rt::Task<> {
                                           ++started;
                                           scope = &host;
                                           CHECK(host.HostToken() == &h.token && host.Display() == &h.display && !host.InputTransferToken() && host.IsActive());
                                           sizes.push_back(host.Size());
                                           host.OnSizeChanged([&](ui::IntSize s) { sizes.push_back(s); });
                                           host.SetChildSurfacePackage(&a);
                                           struct End {
                                               std::vector<std::string>& order;
                                               ChildHostHarness& h;
                                               ChildSurfaceHostScope& host;
                                               int& late;
                                               // The package went first; one set now goes too.
                                               ~End() {
                                                   order.push_back(h.released.empty() ? "early" : "released first");
                                                   CHECK(!host.IsActive());
                                                   host.SetChildSurfacePackage(&late);
                                               }
                                           } end{ order, h, host, late };
                                           co_await rt::Delay(3600 * 1000);
                                       });
                                   });
        });
    });
    h.Pump();
    CHECK(started == 0 && h.children.size() == 1 && h.Only().zOrder == 2);   // no size yet
    width.Set(100);
    h.Pump();
    CHECK(started == 1 && sizes == (std::vector<ui::IntSize>{ { 100, 40 } }) && h.Only().shown == &a && h.Only().bounds == (ui::IntRect{ 0, 0, 100, 40 }));
    // The size follows the element, then surfaceSize while it is set. Nothing starts over.
    width.Set(120);
    h.Pump();
    fixed.Set({ 60, 30 });
    h.Pump();
    width.Set(90);
    h.Pump();
    CHECK(sizes == (std::vector<ui::IntSize>{ { 100, 40 }, { 120, 40 }, { 60, 30 } }) && started == 1 && h.Only().fixed == (ui::IntSize{ 60, 30 }));
    scope->SetChildSurfacePackage(&b);
    CHECK(h.Only().shown == &b && h.released == (std::vector<void*>{ &a }));
    // Another window: the session ends with the old one and a new one starts.
    h.Attach(false);
    CHECK(h.Only().shown == nullptr && h.released == (std::vector<void*>{ &a, &b, &late }) && order == (std::vector<std::string>{ "released first" }));
    h.Attach(true);
    h.Pump();
    CHECK(started == 2 && h.Only().shown == &a);
    shown.Set(false);
    h.Pump();
    CHECK(h.children.empty() && order.size() == 2 && h.released == (std::vector<void*>{ &a, &b, &late, &a, &late }));
}

TEST(ChildSurfaceHostKeepsThePackageWhenItsTaskReturns) {
    ChildHostHarness h;
    int a = 0, changes = 0, started = 0;
    rt::State<float> width{ 50 };
    bool alsoSurface = false;
    h.comp.SetContent([&] {
        Column(Modifier{}, [&] {
            AndroidExternalSurface(SizeMod(Modifier{}, ui::Dp(width.Get()), ui::Dp(40)), true, {}, AndroidExternalSurfaceZOrder::Behind, false,
                                   [&](AndroidExternalSurfaceHostScope& s) {
                                       s.OnSurface([&](SurfaceCoroutineScope&, Surface, int, int) -> rt::Task<> { alsoSurface = true; co_return; });
                                       s.OnChildSurfaceHost([&](ChildSurfaceHostScope& host) -> rt::Task<> {
                                           ++started;
                                           host.OnSizeChanged([&](ui::IntSize) { ++changes; });
                                           host.SetChildSurfacePackage(&a);
                                           co_return;
                                       });
                                   });
        });
    });
    h.Pump();
    CHECK(started == 1 && h.Only().shown == &a && h.released.empty());
    width.Set(70);
    h.Pump();
    CHECK(changes == 1 && started == 1 && h.Only().shown == &a);
    int window = 0;
    h.owner.DispatchExternalSurfaceCreated(1, ui::PlatformSurface{ &window }, 70, 40);
    h.Pump();
    CHECK(alsoSurface && h.Only().shown == &a);
}
