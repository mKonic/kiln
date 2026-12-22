// One screen, written in kiln++ (KilnppWords.cpp) and in Rust (rust/src/words.rs), that must do the same in
// both: words, numbers and dates in a language, the colours of a picture, paths looked into, and transfers.
#pragma once

#include "WindowScreen.h"
#include "kiln/Trace.h"
#include "kiln/net/Http.h"
#include "kiln/ui/PlatformServices.h"

inline void CheckWordsScreen(void (*content)()) {
    using std::string;
    using namespace kiln;
    struct Engine final : net::HttpEngine {
        std::optional<net::HttpRequest> asked;
        net::HttpResponse Execute(const net::HttpRequest& r, net::HttpCall& call) override {
            if (r.url == "https://nowhere") throw net::HttpError(net::HttpError::Kind::UnknownHost, "no such place");
            asked = r;
            call.Progress(3, 6);
            net::HttpResponse a;
            a.status = 201;
            a.url = r.url + "/new";
            a.body = "stored";
            a.headers = { { "Link", "one" }, { "Link", "two" } };
            return a;
        }
    };
    const auto before = net::GetHttpEngine();
    const auto engine = std::make_shared<Engine>();
    net::SetHttpEngine(engine);
    static std::vector<string> traced;
    traced.clear();
    trace::SetTracer({ .begin = [](const char*) {}, .end = [] {}, .asyncBegin = [](const char* n, std::int32_t c) { traced.push_back(string("+") + n + std::to_string(c)); },
                       .asyncEnd = [](const char* n, std::int32_t c) { traced.push_back(string("-") + n + std::to_string(c)); } });
    {
        kiln::test::ComposeUiTest rule;
        rule.SetContent([&] {
            auto& c = *rt::Composition::Current();
            c.Provide(ui::LocalLocaleList, std::optional(std::vector<string>{ "de-AT", "fr-CA" }), [&] { foundation::Column({}, [&] { content(); }); });
        });
        rule.WaitForIdle();
        const auto text = [&](const char* tag) { return rule.OnNodeWithTag(tag).FetchSemanticsNode().config.text.front(); };
        const auto becomes = [&](const char* tag, const string& want) {
            for (int i = 0; i < 2000 && text(tag) != want; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                rule.WaitForIdle();
            }
            CHECK_EQ(text(tag), want);
        };
        CHECK_EQ(text("languages"), string("zh Hans CN zh-Hans-CN, best 2, none -1, same yes no"));
        CHECK_EQ(text("letters"), string("ADA LOVELACE, ada lovelace, Ada, aDA, ADA in capitals"));
        CHECK_EQ(text("numbers"), string("Ada has 1,234 notes at 2.50 | 1.234.567 3.142 ,."));
        CHECK_EQ(text("dates"), string("29/02/2024 day 4 of 29, leap, Thursday T, parsed yes no"));
        CHECK_EQ(text("colours"), string("red first, black on it, half: blue only"));
        becomes("aside", "2 colours");
        CHECK_EQ(text("tones"), string("240 1 0.5, back yes, 21, seen 0xff7f7f7f"));
        CHECK_EQ(text("paths"), string("2 parts, clockwise then not, 4 steps, line to 10 0, inside yes no"));
        CHECK(text("svg").find("M") != string::npos && text("svg").find("10") != string::npos);
        CHECK_EQ(text("form"), string("a+b name=Ada+L&age=36"));
        CHECK_EQ(text("network"), string("connected"));
        CHECK_EQ(text("sent"), string(""));
        rule.OnNodeWithTag("send").PerformClick();
        becomes("sent", "201 ok https://example.com/notes/new stored one two");
        CHECK(engine->asked && engine->asked->method == "POST" && engine->asked->body == "hello" && engine->asked->headers.Get("Accept") == "text/plain");
        CHECK_EQ(text("progress"), string("3 of 6"));
        rule.OnNodeWithTag("fail").PerformClick();
        becomes("sent", "0 not ok no such place");
        rule.OnNodeWithTag("stop").PerformClick();
        for (int i = 0; i < 20; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); rule.WaitForIdle(); }
        CHECK_EQ(text("sent"), string("0 not ok no such place"));
        CHECK(traced == (std::vector<string>{ "+send1", "-send1" }));
    }
    trace::SetTracer({});
    net::SetHttpEngine(before);
}
