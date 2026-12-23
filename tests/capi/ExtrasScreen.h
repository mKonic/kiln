// One screen, written in kiln++ (KilnppExtras.cpp) and in Rust (rust/src/extras.rs), that must do the same in
// both: links and list marks with looks of their own, styles between two others and sizes in em, what screen
// readers and autofill are told, pictures kept apart, an app's own clipboard, feedback and text toolbar,
// readings of a sensor, an answer that comes in pieces, and a web
// engine of its own.
#pragma once

#include "DetailScreen.h"
#include "kiln/net/Http.h"
#include "kiln/ui/ContentResolver.h"
#include "kiln/ui/Sensors.h"

#include <span>

inline void CheckExtrasScreen(void (*content)()) {
    using std::string;
    using namespace kiln;
    struct Engine final : net::HttpEngine {
        net::HttpResponse Execute(const net::HttpRequest& r, net::HttpCall& call) override {
            if (r.url == "https://refused") throw net::HttpError(net::HttpError::Kind::Connect, "refused");
            const std::uint8_t bytes[] = { 'a', 0, 'b', 255 };
            CHECK(call.bodySink && call.bodySink(200, 4, std::span(bytes).first(1)) && call.bodySink(200, 4, std::span(bytes).subspan(1)));
            net::HttpResponse a;
            a.status = 200;
            a.url = r.url;
            a.headers = { { "Server", "one" }, { "Age", "2" } };
            return a;
        }
    };
    struct Documents final : ui::ContentResolver {
        int OpenFileDescriptor(std::string_view, std::string_view) const override { return -1; }
        std::optional<ui::ContentInfo> Query(std::string_view) const override { return std::nullopt; }
        bool TakePersistableUriPermission(std::string_view, bool, bool) const override { return true; }
        bool ReleasePersistableUriPermission(std::string_view, bool, bool) const override { return true; }
        std::vector<string> PersistedUriPermissions() const override { return { "content://one", "content://two" }; }
    };
    ui::SetContentResolver(std::make_shared<Documents>());
    const auto before = net::GetHttpEngine();
    net::InstallPlatformHttpEngine(std::make_shared<Engine>());
    kiln::Function<void(const ui::SensorEvent&)> feel;
    int stopped = 0;
    ui::SetSensorHost({ .has = [](ui::SensorType) { return true; },
                        .start = [&](ui::SensorType, int, kiln::Function<void(const ui::SensorEvent&)> f) { feel = std::move(f); return 5; },
                        .stop = [&](int id) { stopped = id; } });
    {
        kiln::test::MonospaceText letters;
        kiln::test::ComposeUiTestOptions options;
        options.text = &letters;
        kiln::test::ComposeUiTest rule(options);
        rule.SetContent([content] { content(); });
        rule.WaitForIdle();
        const auto node = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode(); };
        const auto said = [&](const char* tag) { return node(tag).config.text.front(); };
        const auto click = [&](const char* tag) { rule.OnNodeWithTag(tag).PerformClick(); rule.WaitForIdle(); };
        const auto wide = [&](const char* tag) { const auto b = rule.OnNodeWithTag(tag).GetUnclippedBoundsInRoot(); return b.right - b.left; };

        CHECK_EQ(said("links"), string("more is a link, the item is a paragraph of its own: true"));
        click("more");
        CHECK_EQ(said("links"), string("went to more"));
        // Half way from 10 to 20 sp, and so many times the usual 14 sp, are 15 sp.
        CHECK_EQ(wide("half way"), wide("fifteen"));
        CHECK_EQ(wide("in em"), wide("fifteen"));

        const auto config = node("told").config;
        CHECK_EQ(config.accessibilityClassName.value_or(""), string("android.widget.Button"));
        CHECK(config.testTagsAsResourceId == true && config.isPasswordObfuscated == false && config.textEntryKey);
        CHECK(config.imeAction == 3 && config.inputText == string("typed") && config.textCompositionRange == std::pair(1, 2));
        CHECK(config.backgroundColor && config.backgroundColor() == ui::Color(0xFF00FF00u) && config.shape);
        CHECK(config.textSubstitution == string("Hallo") && config.isShowingTextSubstitution == false);
        CHECK(config.contentDataType == ui::autofill::kTypeDate && config.fillableData && config.fillableData->dateMillis == 86'400'000);
        CHECK(config.setTextSubstitution("Salut") && config.showTextSubstitution(true) && config.clearTextSubstitution());
        ui::FillableData list;
        list.kind = ui::FillableData::Kind::List;
        list.listIndex = 4;
        CHECK(config.onFillData(list));
        rule.WaitForIdle();
        CHECK_EQ(said("heard"), string("set Salut, shown true, cleared, filled 4"));

        CHECK_EQ(said("kept"), string("made true, again false, room 1000, without a name: other"));
        CHECK_EQ(said("documents"), string("content://one content://two "));
        CHECK_EQ(said("preview"), string("true, outside false"));
        click("use");
        // The tap makes the first click sound itself.
        CHECK_EQ(said("use"), string("clicked, felt, clicked, copied hello, has hello, menu at 1 2 can copy true cut false, did copy, hidden"));

        click("feel");
        ui::SensorEvent e;
        e.values = { 1, 2, 3 };
        e.valueCount = 3;
        e.accuracy = 2;
        e.timestampNanos = 77;
        feel(e);
        rule.WaitForIdle();
        CHECK_EQ(said("feel"), string("3 values, last 3, accuracy 2 at 77"));
        CHECK_EQ(stopped, 5);

        const auto becomes = [&](const char* tag, const string& want) {
            for (int i = 0; i < 2000 && said(tag) != want; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                rule.WaitForIdle();
            }
            CHECK_EQ(said(tag), want);
        };
        click("stream");
        becomes("stream", "97 0 98 255 | 200 Server Age, body 0");
        click("refused");
        becomes("refused", "Connect: refused");
        click("own");
        becomes("own", "200 Fine, 3 bytes of https://own/new, Tls: bad, Connect: refused");
    }
    ui::SetSensorHost({});
    ui::SetContentResolver(nullptr);
    net::InstallPlatformHttpEngine(before);
}
