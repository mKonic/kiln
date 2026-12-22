// The screen of WordsScreen.h in kiln++.
#include <kiln/kiln_platform.hpp>

#include <cmath>
#include <cstdio>
#include <string>


namespace {
    std::string number(double v) { std::string s = std::to_string(v); s.erase(s.find_last_not_of('0') + 1); if (s.back() == '.') s.pop_back(); return s; }
    std::string yes(bool v) { return v ? "yes" : "no"; }
    const char* name(uint32_t c) { c &= 0xfff8f8f8; return c == 0xfff80000 ? "red" : c == 0xff0000f8 ? "blue" : c == 0xff000000 ? "black" : "other"; }   // a palette keeps 5 bits
}

void kpp_words_screen() {
    const auto chinese = kpp::language_of("zh-Hans-CN");
    kpp::text(chinese.code() + " " + chinese.script() + " " + chinese.region() + " " + chinese.tag() + ", best " + std::to_string(kpp::language_best({ "en", "fr", "de" })) +
              ", none " + std::to_string(kpp::language_best({ "ja" })) + ", same " + yes(kpp::language_is_same("zh-Hans-CN", "zh-Hans")) + " " + yes(kpp::language_is_same("zh-Hant", "zh-Hans"))).test_tag("languages");
    const auto styled = kpp::TextBuilder().text("Ada in capitals").build().change_case(KILN_CASE_UPPER, "en").text();
    kpp::text(kpp::text_upper_case("Ada Lovelace", "en") + ", " + kpp::text_lower_case("Ada Lovelace", "en") + ", " + kpp::text_capitalize("ada", "en") + ", " +
              kpp::text_decapitalize("ADA", "en") + ", " + (styled == "ADA IN CAPITALS" ? "ADA in capitals" : styled)).test_tag("letters");
    kpp::text(kpp::format_text_in("en", "%s has %,d notes at %.2f", "Ada", 1234, 2.5) + " | " + kpp::text_format_i64(1234567, "de") + " " + kpp::text_format_f64(3.14159, 3, "en") + " " +
              kpp::decimal_separator("de") + kpp::grouping_separator("de")).test_tag("numbers");
    const int64_t day = kpp::date_ms(2024, 2, 29);
    const auto date = kpp::date_of(day);
    kpp::text(kpp::date_format_pattern(day, "dd/MM/yyyy", "en-US") + " day " + std::to_string(kpp::date_day_of_week(day)) + " of " + std::to_string(kpp::date_days_in_month(date.year, date.month)) +
              (kpp::date_is_leap_year(date.year) ? ", leap, " : ", ") + kpp::date_weekday_names(false, "en-US")[3] + " " + kpp::date_weekday_names(true, "en-US")[3] +
              ", parsed " + yes(kpp::date_parse("29/02/2024", "dd/MM/yyyy", "en-US") == day) + " " + yes(kpp::date_parse("soon", "dd/MM/yyyy", "en-US").has_value())).test_tag("dates");

    // Red above, blue below.
    static const auto picture = [] {
        std::vector<uint32_t> px(400, 0xffff0000);
        std::fill(px.begin() + 260, px.end(), 0xff0000ff);
        return kpp::images::from_pixels(20, 20, px.data());
    }();
    kpp::column().content([] {
        const auto& image = picture;
        const auto all = kpp::image_colors_of(image);
        const auto lower = kpp::image_colors_of(image, kpp::ImageColorsOptions().top(14).right(20).bottom(20).filter([](kiln_color c) { return c != KILN_ARGB(0xff00ff00); }));
        const int first = all.dominant();
        kpp::text(std::string(name(uint32_t(all.at(first)))) + " first, " + name(uint32_t(all.title_color(first)) | 0xff000000) + " on it, half: " + name(uint32_t(lower.at(lower.dominant()))) + (lower.count() == 1 ? " only" : "")).test_tag("colours");
        const auto aside = kpp::remember_state(std::string());
        kpp::on_image_colors(image, kpp::ImageColorsOptions(), [=](kpp::ImageColors c) { aside.set(std::to_string(c.count()) + " colours"); });
        kpp::text(aside.get()).test_tag("aside");
        const auto blue = kpp::color_to_hsl(KILN_ARGB(0xff0000ff));
        char seen[16];
        std::snprintf(seen, sizeof seen, "0x%08x", unsigned(kpp::color_over(KILN_ARGB(0x80000000), KILN_ARGB(0xffffffff))));
        kpp::text(number(blue.hue) + " " + number(blue.saturation) + " " + number(blue.lightness) + ", back " +
                  yes(kpp::color_from_hsl(kpp::Hsl().hue(blue.hue).saturation(blue.saturation).lightness(blue.lightness)) == KILN_ARGB(0xff0000ff)) + ", " +
                  number(kpp::color_contrast(KILN_ARGB(0xff000000), KILN_ARGB(0xffffffff))) + ", seen " + seen).test_tag("tones");
    });

    kpp::Path path, second, back;
    kpp::path_add_svg(path, "M0 0 L10 0 L10 10 Z M20 20 L20 30 L30 30 Z");
    const int parts = kpp::path_part_count(path);
    kpp::path_part_at(path, 0, second);
    kpp::path_reverse(second, back);
    const auto steps = kpp::path_steps_of(second);
    const auto end = steps.point_at(1, steps.point_count(1) - 1);
    const auto area = kpp::remember_path_area();
    area.set(second);
    kpp::text(std::to_string(parts) + " parts, " + (kpp::path_is_clockwise(second) ? "clockwise" : "not") + " then " + (kpp::path_is_clockwise(back) ? "clockwise" : "not") + ", " +
              std::to_string(steps.count()) + " steps, " + (steps.kind(1) == KILN_PATH_SEGMENT_TYPE_LINE ? "line" : "other") + " to " + number(end.x) + " " + number(end.y) +
              ", inside " + yes(area.contains({ 8, 2 })) + " " + yes(area.contains({ 2, 8 }))).test_tag("paths");
    kpp::text(kpp::path_to_svg(second)).test_tag("svg");

    kpp::column().content([] {
        kpp::text(kpp::http_url_encode("a b") + " " + kpp::http_form_body({ kpp::HttpField().name("name").value("Ada L"), kpp::HttpField().name("age").value("36") })).test_tag("form");
        kpp::text(kpp::current_network().connected ? "connected" : "alone").test_tag("network");
        const auto sent = kpp::remember_state(std::string());
        const auto progress = kpp::remember_state(std::string());
        kpp::text(sent.get()).test_tag("sent");
        kpp::text(progress.get()).test_tag("progress");
        const auto start = [=](const char* url) {
            if (kpp::trace_is_enabled() && std::string(url) == "https://example.com/notes") kpp::trace_async_begin("send", 1);
            return kpp::http_start(kpp::HttpRequest().url(url).method("POST").body("hello").headers({ kpp::HttpField().name("Accept").value("text/plain") }), [=](kpp::HttpResponse a) {
                std::string s = std::to_string(a.status()) + (a.is_ok() ? " ok " + a.url() + " " + a.body() : " not ok " + a.error());
                for (const auto& l : a.header("Link")) s += " " + l;
                sent.set(s);
                if (a.is_ok()) kpp::trace_async_end("send", 1);
            }, [=](int64_t received, int64_t total) { progress.set(std::to_string(received) + " of " + std::to_string(total)); });
        };
        kpp::text("send").test_tag("send").on_click([=] { start("https://example.com/notes"); });
        kpp::text("fail").test_tag("fail").on_click([=] { start("https://nowhere"); });
        kpp::text("stop").test_tag("stop").on_click([=] { kpp::http_stop(start("https://example.com/other")); });
    });
}
