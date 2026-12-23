// The screen of ExtrasScreen.h in kiln++.
#include <kiln/kiln_platform.hpp>
#include <kiln/kilnpp.hpp>

#include <memory>
#include <string>


namespace {
    std::string yes(bool v) { return v ? "true" : "false"; }

    void words() {
        auto went = kpp::remember_state(std::string());
        const auto more = kpp::annotated_string_linked(kpp::TextBuilder().text("more").build(), kpp::TextLink().target("more").style(kpp::TextStyle().bold()).focused(kpp::TextStyle().italic())
            .hovered(kpp::TextStyle().color(KILN_ARGB(0xFF0000FF))).pressed(kpp::TextStyle().color(KILN_ARGB(0xFFFF0000))).on_click([=](const char* target) { went.set(std::string("went to ") + target); }));
        const auto item = kpp::annotated_string_bulleted(kpp::TextBuilder().text("item").build(), kpp::TextBullet().shape(kpp::shapes::rounded(1)).width(kpp::em(0.5f)).height(4).padding(kpp::em(0.5f)).indentation(kpp::em(2)));
        const auto own = std::make_shared<bool>(false);
        kpp::annotated_string_each_style(item, [own](const kiln_text_style*, bool of_paragraph, kiln_text_range r) { *own = of_paragraph && r.end == 4; });
        const auto found = std::make_shared<std::string>();
        kpp::annotated_string_each_link(more, [found](const char* target, bool is_url, kiln_text_range) { *found = std::string(target) + (is_url ? " is an address" : " is a link"); });
        kpp::text(went.get().empty() ? *found + ", the item is a paragraph of its own: " + yes(*own) : went.get()).test_tag("links");
        kpp::text(more).test_tag("more");
        kpp::text(item);

        const std::string line = "as wide as it is";
        kpp::text(line).test_tag("half way").style(kpp::text_style_mix(kpp::TextStyle().font_size(10), kpp::TextStyle().font_size(20), 0.5f));
        kpp::text(line).test_tag("fifteen").style(kpp::TextStyle().font_size(15));
        // The size around it is the default one, 14 sp.
        kpp::text(line).test_tag("in em").style(kpp::text_style_add_details(kpp::TextStyle(), kpp::TextStyleDetails().font_size(kpp::em(15 / 14.0f)).letter_spacing(kpp::em(0.1f)).line_height(kpp::em(1.5f))));
    }

    void told() {
        auto heard = kpp::remember_state(std::string());
        const auto add = [=](const std::string& s) { heard.set(heard.get().empty() ? s : heard.get() + ", " + s); return true; };
        kpp::spacer().size(10, 10).test_tag("told").semantics(kpp::SemanticsProperties().class_name("android.widget.Button").test_tags_as_resource_id(true).password_hidden(false).is_key(true)
            .ime_action(3).input_text("typed").text_composition({ 1, 2 }).background_color(KILN_ARGB(0xFF00FF00)).shape(kpp::shapes::rounded(2))
            .substitution("Hallo").substitution_shown(false).fill_value(kpp::FillValue().kind(KILN_FILL_KIND_DATE).date_ms(86'400'000))
            .on_set_substitution([=](const char* s) { return add(std::string("set ") + s); }).on_show_substitution([=](bool show) { return add("shown " + yes(show)); })
            .on_clear_substitution([=] { return add("cleared"); }).on_fill([=](const kiln_fill_value* v) { return v->kind == KILN_FILL_KIND_LIST && add("filled " + std::to_string(v->index)); }));
        kpp::text(heard.get()).test_tag("heard");
        std::string documents;
        for (const auto& uri : kpp::content_kept_uris()) documents += uri + " ";
        kpp::text(documents).test_tag("documents");
    }

    void kept() {
        // The name is taken for good, so each screen has its own.
        static const bool made = kpp::image_store_set_up("small kilnpp", kpp::ImageStore().memory_bytes(1000).keep_in_memory(true).find_shown(false));
        const bool again = kpp::image_store_set_up("small kilnpp");
        const auto sizes = kpp::image_store_sizes("small kilnpp");
        kpp::text("made " + yes(made) + ", again " + yes(again) + ", room " + std::to_string(sizes.max_memory_bytes) + ", without a name: "
                  + (kpp::image_store_sizes().max_memory_bytes == 1000 ? "the same" : "other")).test_tag("kept");
    }

    void services() {
        const auto log = kpp::remember<std::shared_ptr<std::string>>([] { return std::make_shared<std::string>(); });
        const auto copied = kpp::remember<std::shared_ptr<std::string>>([] { return std::make_shared<std::string>(); });
        const auto add = [log](const std::string& s) { *log += (log->empty() ? "" : ", ") + s; };
        const bool outside = kpp::preview_is_active();
        kpp::with_preview(true).content([=] { kpp::text(yes(kpp::preview_is_active()) + ", outside " + yes(outside)).test_tag("preview"); });
        kpp::with_cursor_blinking(false).content([=] {
            kpp::with_feedback_by([=](kiln_haptic_feedback_type type) { if (type == KILN_HAPTIC_FEEDBACK_TYPE_CONFIRM) add("felt"); }).content([=] {
                kpp::with_click_sound_by([=] { add("clicked"); }).content([=] {
                    kpp::with_clipboard_by([=](const char* text) { *copied = text; add("copied " + *copied); }, [=] { return *copied; }).content([=] {
                        kpp::with_text_toolbar_by([=](kiln_rect at, kpp::TextToolbarMenu menu) {
                            add("menu at " + std::to_string(int(at.left)) + " " + std::to_string(int(at.top)) + " can copy " + yes(menu.has(KILN_TEXT_TOOLBAR_ENTRY_COPY)) + " cut "
                                + yes(menu.has(KILN_TEXT_TOOLBAR_ENTRY_CUT)));
                            menu.choose(KILN_TEXT_TOOLBAR_ENTRY_COPY);
                        }, [=] { add("hidden"); }).content([=] {
                            const auto screen = kpp::remember_screen();
                            auto said = kpp::remember_state(std::string("use"));
                            kpp::spacer().size(20, 20).test_tag("use").semantics(kpp::SemanticsProperties().text(said.get())).on_click([=] {
                                screen.feel(KILN_HAPTIC_FEEDBACK_TYPE_CONFIRM);
                                screen.play_click_sound();
                                screen.copy("hello");
                                add((screen.can_paste() ? "has " : "no ") + screen.paste().text().value_or("nothing"));
                                screen.show_text_toolbar({ 1, 2, 3, 4 }, kpp::TextToolbarEntries().on_copy([=] { add("did copy"); }));
                                screen.hide_text_toolbar();
                                said.set(*log);
                            });
                        });
                    });
                });
            });
        });
    }

    void arrives() {
        auto felt = kpp::remember_state(std::string("feel")), streamed = kpp::remember_state(std::string("stream")), refused = kpp::remember_state(std::string("refused"));
        kpp::text(felt.get()).test_tag("feel").on_click([=] {
            const auto id = std::make_shared<int64_t>(0);
            *id = kpp::sensor_start(KILN_SENSOR_TYPE_ACCELEROMETER, 1000, [=](kpp::SensorReading r) {
                const auto values = r.values();
                felt.set(std::to_string(values.size()) + " values, last " + std::to_string(int(values.back())) + ", accuracy " + std::to_string(r.accuracy()) + " at " + std::to_string(r.time_ns()));
                kpp::sensor_stop(*id);
            });
        });
        kpp::text(streamed.get()).test_tag("stream").on_click([=] {
            const auto bytes = std::make_shared<std::string>();
            kpp::http_stream(kpp::HttpRequest().url("https://pieces"), [=](kpp::HttpPiece p) { for (const auto b : p.bytes()) *bytes += std::to_string(int(b)) + " "; },
                [=](kpp::HttpResponse a) {
                    std::string names;
                    for (const auto& n : a.header_names()) names += " " + n;
                    streamed.set(*bytes + "| " + std::to_string(a.status()) + names + ", body " + std::to_string(a.body_bytes().size()));
                });
        });
        kpp::text(refused.get()).test_tag("refused").on_click([=] {
            kpp::http_stream(kpp::HttpRequest().url("https://refused"), [](kpp::HttpPiece) {}, [=](kpp::HttpResponse a) { refused.set(a.problem() + ": " + a.error()); });
        });
        auto own = kpp::remember_state(std::string("own"));
        kpp::text(own.get()).test_tag("own").on_click([=] {
            kpp::http_set_engine([](kpp::HttpExchange x) {
                if (x.url() == "https://own/old") {
                    x.add_header("Location", "/new");
                    x.respond(302);
                } else if (x.url() == "https://own/new" && x.method() == "GET" && x.header("Accept") == std::vector<std::string>{ "one" }) {
                    x.respond(200, "Fine");
                    if (x.write_body({ 'a', 0 })) x.write_body({ 'c' });
                } else {
                    x.fail("Tls", "bad");
                }
            });
            kpp::http_start(kpp::HttpRequest().url("https://own/old").headers({ kpp::HttpField().name("Accept").value("one") }), [=](kpp::HttpResponse a) {
                const std::string got = std::to_string(a.status()) + " " + a.status_text() + ", " + std::to_string(a.body_bytes().size()) + " bytes of " + a.url() + ", ";
                kpp::http_start(kpp::HttpRequest().url("https://bad"), [=](kpp::HttpResponse b) {
                    const std::string both = got + b.problem() + ": " + b.error() + ", ";
                    kpp::http_set_engine({});
                    kpp::http_start(kpp::HttpRequest().url("https://refused"), [=](kpp::HttpResponse c) { own.set(both + c.problem() + ": " + c.error()); });
                });
            });
        });
    }
}

void kpp_extras_screen() {
    kpp::column().content([] {
        words();
        told();
        kept();
        services();
        arrives();
    });
}
