// The screen of WordsScreen.h in kiln++.
#include <kiln/kiln_platform.hpp>

#include <cmath>
#include <cstdio>
#include <string>

namespace platform = kpp::platform;

namespace {
    std::string number(double v) { std::string s = std::to_string(v); s.erase(s.find_last_not_of('0') + 1); if (s.back() == '.') s.pop_back(); return s; }
    std::string yes(bool v) { return v ? "yes" : "no"; }
    const char* name(uint32_t c) { c &= 0xfff8f8f8; return c == 0xfff80000 ? "red" : c == 0xff0000f8 ? "blue" : c == 0xff000000 ? "black" : "other"; }   // a palette keeps 5 bits
}

void kpp_words_screen() {
    const auto chinese = platform::language_of("zh-Hans-CN");
    kpp::text(chinese.code() + " " + chinese.script() + " " + chinese.region() + " " + chinese.tag() + ", best " + std::to_string(platform::best_language({ "en", "fr", "de" })) +
              ", none " + std::to_string(platform::best_language({ "ja" })) + ", same " + yes(platform::is_same_language("zh-Hans-CN", "zh-Hans")) + " " + yes(platform::is_same_language("zh-Hant", "zh-Hans"))).test_tag("languages");
    const auto styled = kpp::TextBuilder().text("Ada in capitals").build().change_case(KILN_CASE_UPPER, "en").text();
    kpp::text(platform::upper_case("Ada Lovelace", "en") + ", " + platform::lower_case("Ada Lovelace", "en") + ", " + platform::capitalize("ada", "en") + ", " +
              platform::decapitalize("ADA", "en") + ", " + (styled == "ADA IN CAPITALS" ? "ADA in capitals" : styled)).test_tag("letters");
    kpp::text(kpp::format_text_in("en", "%s has %,d notes at %.2f", "Ada", 1234, 2.5) + " | " + platform::format_number(1234567, "de") + " " + platform::format_real(3.14159, 3, "en") + " " +
              platform::decimal_separator("de") + platform::grouping_separator("de")).test_tag("numbers");
    const int64_t day = platform::millis_of(2024, 2, 29);
    const auto date = platform::date_of(day);
    kpp::text(platform::format_date_as(day, "dd/MM/yyyy", "en-US") + " day " + std::to_string(platform::day_of_week(day)) + " of " + std::to_string(platform::days_in_month(date.year, date.month)) +
              (platform::is_leap_year(date.year) ? ", leap, " : ", ") + platform::weekday_names(false, "en-US")[3] + " " + platform::weekday_names(true, "en-US")[3] +
              ", parsed " + yes(platform::parse_date("29/02/2024", "dd/MM/yyyy", "en-US") == day) + " " + yes(platform::parse_date("soon", "dd/MM/yyyy", "en-US").has_value())).test_tag("dates");

    // Red above, blue below.
    static const auto picture = [] {
        std::vector<uint32_t> px(400, 0xffff0000);
        std::fill(px.begin() + 260, px.end(), 0xff0000ff);
        return kpp::images::from_pixels(20, 20, px.data());
    }();
    kpp::column().content([] {
        const auto& image = picture;
        const auto all = platform::colors_of(image);
        const auto lower = platform::colors_of(image, platform::PictureColorsOptions().top(14).right(20).bottom(20).filter([](kiln_color c) { return c != KILN_ARGB(0xff00ff00); }));
        const int first = all.dominant();
        kpp::text(std::string(name(uint32_t(all.color(first)))) + " first, " + name(uint32_t(all.title_color(first)) | 0xff000000) + " on it, half: " + name(uint32_t(lower.color(lower.dominant()))) + (lower.count() == 1 ? " only" : "")).test_tag("colours");
        const auto aside = kpp::remember_state(std::string());
        platform::on_picture_colors(image, platform::PictureColorsOptions(), [=](platform::PictureColors c) { aside.set(std::to_string(c.count()) + " colours"); });
        kpp::text(aside.get()).test_tag("aside");
        const auto blue = platform::to_hsl(KILN_ARGB(0xff0000ff));
        char seen[16];
        std::snprintf(seen, sizeof seen, "0x%08x", unsigned(platform::over(KILN_ARGB(0x80000000), KILN_ARGB(0xffffffff))));
        kpp::text(number(blue.hue) + " " + number(blue.saturation) + " " + number(blue.lightness) + ", back " +
                  yes(platform::from_hsl(platform::Hsl().hue(blue.hue).saturation(blue.saturation).lightness(blue.lightness)) == KILN_ARGB(0xff0000ff)) + ", " +
                  number(platform::contrast(KILN_ARGB(0xff000000), KILN_ARGB(0xffffffff))) + ", seen " + seen).test_tag("tones");
    });

    kpp::Path path, second, back;
    platform::add_svg_to_path(path, "M0 0 L10 0 L10 10 Z M20 20 L20 30 L30 30 Z");
    const int parts = platform::path_part_count(path);
    platform::path_part(path, 0, second);
    platform::reverse_path(second, back);
    const auto steps = platform::steps_of(second);
    const auto end = steps.point(1, steps.point_count(1) - 1);
    const auto area = platform::remember_path_area();
    area.set(second);
    kpp::text(std::to_string(parts) + " parts, " + (platform::is_path_clockwise(second) ? "clockwise" : "not") + " then " + (platform::is_path_clockwise(back) ? "clockwise" : "not") + ", " +
              std::to_string(steps.count()) + " steps, " + (steps.kind(1) == KILN_PATH_SEGMENT_TYPE_LINE ? "line" : "other") + " to " + number(end.x) + " " + number(end.y) +
              ", inside " + yes(area.contains({ 8, 2 })) + " " + yes(area.contains({ 2, 8 }))).test_tag("paths");
    kpp::text(platform::path_to_svg(second)).test_tag("svg");

    kpp::column().content([] {
        kpp::text(platform::url_encode("a b") + " " + platform::form_body({ platform::Field().name("name").value("Ada L"), platform::Field().name("age").value("36") })).test_tag("form");
        kpp::text(platform::current_network().connected ? "connected" : "alone").test_tag("network");
        const auto sent = kpp::remember_state(std::string());
        const auto progress = kpp::remember_state(std::string());
        kpp::text(sent.get()).test_tag("sent");
        kpp::text(progress.get()).test_tag("progress");
        const auto start = [=](const char* url) {
            if (kpp::trace_enabled() && std::string(url) == "https://example.com/notes") kpp::trace_async_begin("send", 1);
            return platform::start_transfer(platform::Transfer().url(url).method("POST").body("hello").headers({ platform::Field().name("Accept").value("text/plain") }), [=](platform::TransferAnswer a) {
                std::string s = std::to_string(a.status()) + (a.ok() ? " ok " + a.url() + " " + a.body() : " not ok " + a.error());
                for (const auto& l : a.header("Link")) s += " " + l;
                sent.set(s);
                if (a.ok()) kpp::trace_async_end("send", 1);
            }, [=](int64_t received, int64_t total) { progress.set(std::to_string(received) + " of " + std::to_string(total)); });
        };
        kpp::text("send").test_tag("send").on_click([=] { start("https://example.com/notes"); });
        kpp::text("fail").test_tag("fail").on_click([=] { start("https://nowhere"); });
        kpp::text("stop").test_tag("stop").on_click([=] { platform::stop_transfer(start("https://example.com/other")); });
    });
}
