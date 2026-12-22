// The screen of ExtrasScreen.h in kiln++.
#include <kiln/kiln_platform.hpp>
#include <kiln/kilnpp.hpp>

#include <memory>
#include <string>

namespace platform = kpp::platform;

namespace {
    std::string yes(bool v) { return v ? "true" : "false"; }

    void words() {
        auto went = kpp::remember_state(std::string());
        const auto more = kpp::linked_text(kpp::TextBuilder().text("more").build(), kpp::TextLink().target("more").style(kpp::TextStyle().bold()).focused(kpp::TextStyle().italic())
            .hovered(kpp::TextStyle().color(KILN_ARGB(0xFF0000FF))).pressed(kpp::TextStyle().color(KILN_ARGB(0xFFFF0000))).on_click([=](const char* target) { went.set(std::string("went to ") + target); }));
        const auto item = kpp::bulleted_text(kpp::TextBuilder().text("item").build(), kpp::TextBullet().shape(kpp::shapes::rounded(1)).width(kpp::em(0.5f)).height(4).padding(kpp::em(0.5f)).indentation(kpp::em(2)));
        const auto own = std::make_shared<bool>(false);
        kpp::each_text_style(item, [own](const kiln_text_style*, bool of_paragraph, kiln_text_range r) { *own = of_paragraph && r.end == 4; });
        const auto found = std::make_shared<std::string>();
        kpp::each_text_link(more, [found](const char* target, bool is_url, kiln_text_range) { *found = std::string(target) + (is_url ? " is an address" : " is a link"); });
        kpp::text(went.get().empty() ? *found + ", the item is a paragraph of its own: " + yes(*own) : went.get()).test_tag("links");
        kpp::text(more).test_tag("more");
        kpp::text(item);

        const std::string line = "as wide as it is";
        kpp::text(line).test_tag("half way").style(kpp::mixed_text_style(kpp::TextStyle().font_size(10), kpp::TextStyle().font_size(20), 0.5f));
        kpp::text(line).test_tag("fifteen").style(kpp::TextStyle().font_size(15));
        // The size around it is the default one, 14 sp.
        kpp::text(line).test_tag("in em").style(kpp::text_style_with(kpp::TextStyle(), kpp::TextStyleDetails().font_size(kpp::em(15 / 14.0f)).letter_spacing(kpp::em(0.1f)).line_height(kpp::em(1.5f))));
    }

    void told() {
        auto heard = kpp::remember_state(std::string());
        const auto add = [=](const std::string& s) { heard.set(heard.get().empty() ? s : heard.get() + ", " + s); return true; };
        kpp::spacer().size(10, 10).test_tag("told").semantics(kpp::SemanticsProperties().class_name("android.widget.Button").test_tags_as_resource_id(true).password_hidden(false).is_key(true)
            .ime_action(3).input_text("typed").text_composition({ 1, 2 }).background_color(KILN_ARGB(0xFF00FF00)).shape(kpp::shapes::rounded(2))
            .substitution("Hallo").substitution_shown(false).fill_value(kpp::FillValue().kind(KILN_FILL_KIND_DATE).date_millis(86'400'000))
            .on_set_substitution([=](const char* s) { return add(std::string("set ") + s); }).on_show_substitution([=](bool show) { return add("shown " + yes(show)); })
            .on_clear_substitution([=] { return add("cleared"); }).on_fill([=](const kiln_fill_value* v) { return v->kind == KILN_FILL_KIND_LIST && add("filled " + std::to_string(v->index)); }));
        kpp::text(heard.get()).test_tag("heard");
        std::string documents;
        for (const auto& uri : platform::kept_uris()) documents += uri + " ";
        kpp::text(documents).test_tag("documents");
    }

    void kept() {
        // The name is taken for good, so each screen has its own.
        static const bool made = kpp::keep_pictures("small kilnpp", kpp::PictureStore().memory_bytes(1000).keep_in_memory(true).find_shown(false));
        const bool again = kpp::keep_pictures("small kilnpp");
        const auto sizes = kpp::current_image_cache_sizes("small kilnpp");
        kpp::text("made " + yes(made) + ", again " + yes(again) + ", room " + std::to_string(sizes.max_memory_bytes) + ", without a name: "
                  + (kpp::current_image_cache_sizes().max_memory_bytes == 1000 ? "the same" : "other")).test_tag("kept");
    }

    void services() {
        const auto log = kpp::remember<std::shared_ptr<std::string>>([] { return std::make_shared<std::string>(); });
        const auto copied = kpp::remember<std::shared_ptr<std::string>>([] { return std::make_shared<std::string>(); });
        const auto add = [log](const std::string& s) { *log += (log->empty() ? "" : ", ") + s; };
        const bool outside = platform::is_preview();
        platform::with_preview(true).content([=] { kpp::text(yes(platform::is_preview()) + ", outside " + yes(outside)).test_tag("preview"); });
        platform::with_cursor_blinking(false).content([=] {
            platform::with_feedback_by([=](kiln_haptic_feedback_type type) { if (type == KILN_HAPTIC_FEEDBACK_TYPE_CONFIRM) add("felt"); }).content([=] {
                platform::with_click_sound_by([=] { add("clicked"); }).content([=] {
                    platform::with_clipboard_by([=](const char* text) { *copied = text; add("copied " + *copied); }, [=] { return *copied; }).content([=] {
                        platform::with_text_toolbar_by([=](kiln_rect at, platform::TextToolbarMenu menu) {
                            add("menu at " + std::to_string(int(at.left)) + " " + std::to_string(int(at.top)) + " can copy " + yes(menu.has(KILN_PLATFORM_TEXT_TOOLBAR_ENTRY_COPY)) + " cut "
                                + yes(menu.has(KILN_PLATFORM_TEXT_TOOLBAR_ENTRY_CUT)));
                            menu.choose(KILN_PLATFORM_TEXT_TOOLBAR_ENTRY_COPY);
                        }, [=] { add("hidden"); }).content([=] {
                            const auto screen = platform::remember_screen();
                            auto said = kpp::remember_state(std::string("use"));
                            kpp::spacer().size(20, 20).test_tag("use").semantics(kpp::SemanticsProperties().text(said.get())).on_click([=] {
                                screen.feel(KILN_HAPTIC_FEEDBACK_TYPE_CONFIRM);
                                screen.play_click_sound();
                                screen.copy("hello");
                                add("has " + screen.paste().text().value_or("nothing"));
                                screen.show_text_toolbar({ 1, 2, 3, 4 }, platform::TextToolbarEntries().on_copy([=] { add("did copy"); }));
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
            *id = platform::start_sensor(KILN_SENSOR_TYPE_ACCELEROMETER, 1000, [=](platform::SensorReading r) {
                const auto values = r.values();
                felt.set(std::to_string(values.size()) + " values, last " + std::to_string(int(values.back())) + ", accuracy " + std::to_string(r.accuracy()) + " at " + std::to_string(r.time_nanos()));
                platform::stop_sensor(*id);
            });
        });
        kpp::text(streamed.get()).test_tag("stream").on_click([=] {
            const auto bytes = std::make_shared<std::string>();
            platform::start_streaming(platform::Transfer().url("https://pieces"), [=](platform::TransferPiece p) { for (const auto b : p.bytes()) *bytes += std::to_string(int(b)) + " "; },
                [=](platform::TransferAnswer a) {
                    std::string names;
                    for (const auto& n : a.header_names()) names += " " + n;
                    streamed.set(*bytes + "| " + std::to_string(a.status()) + names + ", body " + std::to_string(a.body_bytes().size()));
                });
        });
        kpp::text(refused.get()).test_tag("refused").on_click([=] {
            platform::start_streaming(platform::Transfer().url("https://refused"), [](platform::TransferPiece) {}, [=](platform::TransferAnswer a) { refused.set(a.problem() + ": " + a.error()); });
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
