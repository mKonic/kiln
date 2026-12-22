// Home screen widgets written in kiln++ (KilnppWidgets.cpp) and in Rust (rust/src/widgets.rs): what the
// launcher gets must be, byte for byte, what the same widgets written in C++ give it.
#pragma once

#include "WordsScreen.h"
#include "kiln/glance/Glance.h"
#include "kiln/glance/GlanceComponents.h"
#include "kiln/glance/internal/WidgetComposition.h"
#include "kiln/jvm/Codec.h"
#include "kiln/ui/AppDirectories.h"

namespace widgetscreen {
    using namespace kiln;
    using namespace kiln::glance;

    template<typename T> rt::Task<> Into(rt::Task<T> task, std::optional<T>* out) { *out = co_await std::move(task); }
    inline rt::Task<> Into(rt::Task<> task, std::optional<bool>* out) { co_await std::move(task); *out = true; }
    template<typename T> auto Await(rt::Task<T> task) {
        std::optional<std::conditional_t<std::is_void_v<T>, bool, T>> out;
        rt::Job job = rt::Launch(rt::Dispatcher::Main(), Into(std::move(task), &out));
        for (int i = 0; i < 5000 && !job.Done(); ++i) {
            rt::Dispatcher::Main().RunPending();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(out.has_value());
        return std::move(*out);
    }
    inline datastore::Preferences StateOf(int id) { return Await(GetAppWidgetState(*PreferencesGlanceStateDefinition(), id)); }
    inline std::string TextOf(int id, const char* name) { return StateOf(id).Get(datastore::StringKey(name)).value_or("nothing"); }
    // What is stored changes on another thread.
    inline void Becomes(int id, const char* name, const std::string& want) {
        for (int i = 0; i < 2000 && TextOf(id, name) != want; ++i) {
            rt::Dispatcher::Main().RunPending();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK_EQ(TextOf(id, name), want);
    }

    // The widget "notes": what a list of notes with a button could be.
    inline void Notes(const WidgetContext& w) {
        const auto& theme = GlanceTheme::colors();
        const auto note = CurrentState(datastore::StringKey("note")).value_or("none");
        const auto count = CurrentState(datastore::LongKey("count")).value_or(0);
        const auto columns = w.options.Get("columns");
        Scaffold({}, [&] { TitleBar(ImageProvider::Resource("ic_note"), "Notes", theme.primary, theme.onSurface, {}, FontFamily::Serif(), [] {
            CircleIconButton(ImageProvider::Resource("ic_add"), "Add", ActionRunCallback("add"), {}, true, std::nullopt);
        }); }, [&] {
            Column(FillMaxWidth(Background(GlanceModifier{}, theme.surface)), Alignment::Center(), [&] {
                Text(w.name + " " + std::to_string(w.appWidgetId) + " " + std::to_string(int(w.size.width)) + "x" + std::to_string(int(w.size.height)) + " " + note + " " + std::to_string(count) +
                     " of " + std::to_string(columns ? std::get<std::int32_t>(*columns) : 0), {},
                     { .color = theme.primary, .fontSize = 18, .fontWeight = FontWeight::Bold, .fontStyle = FontStyle::Italic, .textAlign = TextAlign::Center,
                       .textDecoration = TextDecoration::Underline(), .fontFamily = FontFamily::Monospace() }, 1);
                Row(CornerRadius(Padding(Height(FillMaxWidth(Background(GlanceModifier{}, ColorProvider(0xFFFFFFFFu, 0xFF000000u))), 48), 12, 8, 12, 8), 16), Alignment::CenterStart(), [&] {
                    Text("plain", DefaultWeight(GlanceModifier{}));
                    Button("Bump", LambdaAction([] {}, "bump"), {}, true, std::nullopt, ButtonColors{ theme.primary, theme.onPrimary });
                    Button("Off", ActionStartActivity("app://notes", ActionParametersOf({ ActionParameters::Key<std::string>{ "from" }.to("widget"), ActionParameters::Key<std::int64_t>{ "n" }.to(7) })),
                           {}, false, std::nullopt, ButtonColors{ ColorProvider::Resource("my_color"), theme.onPrimary }, 1);
                });
                Image(ImageProvider::Bitmap({ 1, 2, 3 }), "a picture", Width(Clickable(GlanceModifier{}, ActionStartService("app.Sync", true), "my_ripple"), 40), ContentScale::Crop,
                      ColorFilter::Tint(0xFF00FF00u), 0.5f);
                LinearProgressIndicator(0.25f, {}, 0xFF112233u);
                CircularProgressIndicator();
                CheckBox(true, ActionRunCallback("add", ActionParametersOf({ ActionParameters::Key<bool>{ "fast" }.to(true), ActionParameters::Key<float>{ "by" }.to(1.5f) })), {}, "check");
                Switch(false, LambdaAction([] {}, "switch"), {}, "switch", std::nullopt, SwitchColors{ { {}, 0xFF010101u, theme.outline }, { {}, theme.primary, theme.surfaceVariant } });
                Column(SelectableGroup(GlanceModifier{}), {}, [] {
                    RadioButton(true, ActionSendBroadcast("app.PICK", "app.Receiver"), {}, true, "one");
                });
                GlanceTheme([&] { auto c = theme; c.primary = 0xFFAA0000u; return c; }(), [] {
                    FilledButton("Go", ActionStartActivity(), {}, true, ImageProvider::Resource("ic_go"), std::nullopt, 2);
                    OutlineButton("Out", GlanceTheme::colors().primary, ActionRunCallback("add"));
                    SquareIconButton(ImageProvider::Resource("ic_go"), "Go", ActionRunCallback("add"));
                });
                AndroidRemoteViews("my_layout", "my_view", {}, [] { Spacer(Size(GlanceModifier{}, 8)); });
                LazyColumn(FillMaxHeight(GlanceModifier{}), HorizontalAlignment::End, [](LazyListScope& s) {
                    s.Item([] { Text("first"); });
                    s.Item(5, [] { Text("fifth"); });
                    s.Items(2, [](int i) { return std::int64_t(100 + i); }, [](int i) { Text("item " + std::to_string(i)); });
                }, { .verticalScrollMode = {}, .activityOptions = ui::ActivityOptions{ .enterAnimation = "slide" } });
                LazyVerticalGrid(GridCells::Fixed(3), {}, [](LazyVerticalGridScope& s) { s.Items(2, [](int i) { Text(std::to_string(i)); }); });
                LazyVerticalGrid(GridCells::Adaptive(80), {}, [](LazyVerticalGridScope& s) { s.Items(1, [](int) { Text("z"); }); });
            });
        });
    }
}

inline void CheckWidgets(void (*registerAll)()) {
    using namespace widgetscreen;
    using std::string;
    const string dir = test::MakeTempDir("kiln-widgets-");
    ui::SetAppDirectories(dir + "/f", dir + "/c", dir + "/n");
    std::vector<string> calls;
    GlanceHost host;
    host.updateAll = [&](const string& w) { calls.push_back("all " + w); };
    host.update = [&](const string& w, int id) { calls.push_back("one " + w + " " + std::to_string(id)); };
    host.appWidgetIds = [](const string&) { return std::vector<int>{ 1, 2 }; };
    host.appWidgetSizes = [](int) { return std::vector<ui::Size>{ { 120, 80 }, { 200, 80 } }; };
    host.requestPin = [&](const string& w, const std::vector<std::uint8_t>& preview, const string& link) {
        calls.push_back("pin " + w + (preview.empty() ? " " : " drawn ") + link);
        return true;
    };
    host.minimumSize = [](const string&) { return ui::Size{ 100, 50 }; };
    host.setWidgetPreview = [&](const string& w, int category, const std::vector<ui::Size>&, const std::vector<std::vector<std::uint8_t>>& all) {
        const auto want = Render("cpp preview", { w, 0, { 100, 50 }, {} });
        calls.push_back("preview " + w + " " + std::to_string(category) + (all.size() == 1 && all[0] == want ? " same" : " other"));
        return true;
    };
    SetGlanceHost(std::move(host));
    registerAll();

    // The same as in C++, for each size, with what is stored for it.
    WidgetContext context{ "notes", 7, {}, {} };
    context.options.Put("columns", std::int32_t(4));
    // notes draws after it has loaded; its name is what it says of itself.
    RegisterWidget("cpp notes", { .content = [](const WidgetContext& w) { WidgetContext as = w; as.name = "notes"; Notes(as); } });
    RegisterWidget("cpp preview", { .content = [](const WidgetContext&) { Text("Notes, in category 1"); } });
    const GlanceAppWidget* notes = FindWidget("notes");
    CHECK(notes && notes->sizeMode == SizeMode::Responsive && notes->responsiveSizes == (std::vector<ui::Size>{ { 100, 100 }, { 250, 100 } }) && notes->errorUiLayout == "my_error");
    CHECK(notes->updateStrategy == WidgetUpdateStrategy::Immediate);
    const auto draws = [&] {
        const std::vector<ui::Size> sizes{ { 100, 100 }, { 250, 100 } };
        const Drawing got = Await(Draw("notes", context, sizes)), want = Await(Draw("cpp notes", context, sizes));
        CHECK(!got.failed && !want.failed && got.contents.size() == 2);
        CHECK(got.contents == want.contents);
    };
    draws();
    CHECK_EQ(TextOf(90, "loaded"), string("notes 7"));

    // An action with what the tap carries: it changes what is stored, before the widget is drawn again.
    ActionContext add{ "notes", 7, ActionParametersOf({ ActionParameters::Key<bool>{ "fast" }.to(true), ActionParameters::Key<float>{ "by" }.to(1.5f), ToggleableStateKey.to(false) }) };
    CHECK(Await(RunActionCallback("add", add)));
    CHECK_EQ(TextOf(7, "note"), string("notes 7 fast 1.5 unchecked no number"));
    CHECK_EQ(StateOf(7).Get(datastore::LongKey("count")).value_or(0), 1);
    CHECK(Await(RunActionCallback("add", add)) && StateOf(7).Get(datastore::LongKey("count")) == 2);
    draws();
    // One that finishes later.
    calls.clear();
    CHECK(Await(RunActionCallback("ask", { "notes", 7, {} })));
    CHECK_EQ(TextOf(7, "asked"), string("1 2, 120x80 200x80, placed"));
    CHECK(!calls.empty() && calls.back() == "pin notes drawn app://placed");   // after it was loaded to be drawn

    // A function of the content: which widget it is for is known in it.
    calls.clear();
    string bump;
    for (int i = 0; i < 8 && bump.empty(); ++i)
        if (Await(RunLambdaAction("notes", 7, "bump+" + std::to_string(i)))) bump = "found";
    CHECK_EQ(bump, string("found"));
    Becomes(7, "bumped", "notes 7 100");
    for (int i = 0; i < 100 && calls.empty(); ++i) { rt::Dispatcher::Main().RunPending(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    CHECK(!calls.empty() && calls.back() == "one notes 7");
    bump.clear();
    for (int i = 0; i < 12 && bump.empty(); ++i)
        if (Await(RunLambdaAction("notes", 7, "switch+" + std::to_string(i)))) bump = "found";
    Becomes(7, "bumped", "switch on");

    // Those whose state passes, all of them, and the pictures for the launcher's list.
    Await(UpdateAppWidgetState(2, [](datastore::MutablePreferences& p) { p.Set(datastore::LongKey("count"), std::int64_t(9)); }));
    calls.clear();
    CHECK(Await(RunActionCallback("refresh", { "notes", 7, {} })));
    Becomes(7, "shown", "shown");
    for (int i = 0; i < 1000 && calls.size() < 4; ++i) { rt::Dispatcher::Main().RunPending(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    std::sort(calls.begin(), calls.end());
    CHECK_EQ(calls.size(), std::size_t(4));
    CHECK_EQ(calls[0] + ", " + calls[1] + ", " + calls[2] + ", " + calls[3], string("all notes, one notes 2, one notes 7, preview notes 1 same"));

    // What cannot be drawn, and one that is removed.
    CHECK(Await(Draw("broken", { "broken", 3, {}, {} }, { { 100, 100 } })).failed);
    Becomes(90, "why", "Only counts from 1 to 5 are supported.");
    CHECK(Await(Draw("failing", { "failing", 3, {}, {} }, { { 100, 100 } })).errorLayout == "kiln_glance_error");
    CHECK(!FindWidget("failing")->stateDefinition);
    Await(Deleted("notes", 7));
    Becomes(90, "gone", "7");
    CHECK_EQ(TextOf(7, "note"), string("nothing"));
    SetGlanceHost({});
    ui::SetAppDirectories({}, {}, {});
}
