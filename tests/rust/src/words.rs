//! The screen of capi/WordsScreen.h in Rust.
use kiln::*;

fn yes(v: bool) -> &'static str { if v { "yes" } else { "no" } }
fn name(c: sys::kiln_color) -> &'static str { match c as u32 & 0xfff8f8f8 { 0xfff80000 => "red", 0xff0000f8 => "blue", 0xff000000 => "black", _ => "other" } }   // a palette keeps 5 bits

fn screen() {
    let chinese = language_of_with("zh-Hans-CN");
    text(format!("{} {} {} {}, best {}, none {}, same {} {}", chinese.code(), chinese.script(), chinese.region(), chinese.tag(), language_best(&["en", "fr", "de"]), language_best(&["ja"]),
        yes(language_is_same("zh-Hans-CN", "zh-Hans")), yes(language_is_same("zh-Hant", "zh-Hans")))).test_tag("languages");
    let styled = AnnotatedString::from_html("Ada <b>in</b> capitals", TextStyle::new()).change_case(sys::kiln_case_change::KILN_CASE_UPPER, "en").text();
    text(format!("{}, {}, {}, {}, {}", text_upper_case_with("Ada Lovelace", "en"), text_lower_case_with("Ada Lovelace", "en"), text_capitalize_with("ada", "en"), text_decapitalize_with("ADA", "en"),
        if styled == "ADA IN CAPITALS" { "ADA in capitals" } else { &styled })).test_tag("letters");
    text(format!("{} | {} {} {}{}", format_text_in("en", "%s has %,d notes at %.2f", &["Ada".into(), 1234.into(), 2.5.into()]), text_format_i64_with(1234567, "de"), text_format_f64_with(3.14159, 3, "en"),
        decimal_separator_with("de"), grouping_separator_with("de"))).test_tag("numbers");
    let day = date_ms(2024, 2, 29);
    let date = date_of(day);
    text(format!("{} day {} of {}{}, {} {}, parsed {} {}", date_format_pattern_with(day, "dd/MM/yyyy", "en-US"), date_day_of_week(day), date_days_in_month(date.year, date.month),
        if date_is_leap_year(date.year) { ", leap" } else { "" }, date_weekday_names_with(false, "en-US")[3], date_weekday_names_with(true, "en-US")[3],
        yes(date_parse_with("29/02/2024", "dd/MM/yyyy", "en-US") == Some(day)), yes(date_parse_with("soon", "dd/MM/yyyy", "en-US").is_some()))).test_tag("dates");

    column().content(|| {
        // Red above, blue below.
        let px: Vec<u32> = (0..400).map(|i| if i < 260 { 0xffff0000 } else { 0xff0000ff }).collect();
        thread_local! { static PICTURE: std::cell::OnceCell<ImageBitmap> = const { std::cell::OnceCell::new() }; }
        let image = PICTURE.with(|p| p.get_or_init(|| ImageBitmap::from_pixels(20, 20, &px).unwrap()).clone());
        let all = image_colors_of(&image);
        let lower = image_colors_of_with(&image, ImageColorsOptions::new().top(14).right(20).bottom(20).filter(|c| c != argb(0xff00ff00)));
        let first = all.dominant();
        text(format!("{} first, {} on it, half: {}{}", name(all.at(first)), name(all.title_color(first) | 0xff000000), name(lower.at(lower.dominant())), if lower.count() == 1 { " only" } else { "" })).test_tag("colours");
        let aside = remember_state(String::new());
        on_image_colors(&image, ImageColorsOptions::new(), move |c| aside.set(format!("{} colours", c.count())));
        text(aside.get()).test_tag("aside");
        let blue = color_to_hsl(argb(0xff0000ff));
        text(format!("{} {} {}, back {}, {}, seen {:#010x}", blue.hue, blue.saturation, blue.lightness,
            yes(color_from_hsl(Hsl::new().hue(blue.hue).saturation(blue.saturation).lightness(blue.lightness)) == argb(0xff0000ff)), color_contrast(argb(0xff000000), argb(0xffffffff)), color_over(argb(0x80000000), argb(0xffffffff)) as u32)).test_tag("tones");
    });

    let (mut path, mut second, mut back) = (Path::new(), Path::new(), Path::new());
    path_add_svg(&mut path, "M0 0 L10 0 L10 10 Z M20 20 L20 30 L30 30 Z");
    path_part_at(&path, 0, &mut second);
    path_reverse(&second, &mut back);
    let steps = path_steps_of(&second);
    let end = steps.point_at(1, steps.point_count(1) - 1);
    let area = remember_path_area();
    area.set(&second);
    let way = |p: &Path| if path_is_clockwise(p) { "clockwise" } else { "not" };
    text(format!("{} parts, {} then {}, {} steps, {} to {} {}, inside {} {}", path_part_count(&path), way(&second), way(&back), steps.count(),
        if steps.kind(1) == sys::kiln_path_segment_type::KILN_PATH_SEGMENT_TYPE_LINE { "line" } else { "other" }, end.x, end.y, yes(area.contains((8, 2))), yes(area.contains((2, 8))))).test_tag("paths");
    text(path_to_svg(&second)).test_tag("svg");

    column().content(|| {
        text(format!("{} {}", http_url_encode("a b"), http_form_body([HttpField::new().name("name").value("Ada L"), HttpField::new().name("age").value("36")]))).test_tag("form");
        text(if current_network().connected { "connected" } else { "alone" }).test_tag("network");
        let sent = remember_state(String::new());
        let progress = remember_state(String::new());
        text(sent.get()).test_tag("sent");
        text(progress.get()).test_tag("progress");
        let start = move |url: &str| {
            if trace_is_enabled() && url == "https://example.com/notes" { trace_async_begin("send", 1) }
            http_start_with(HttpRequest::new().url(url).method("POST").body("hello").headers([HttpField::new().name("Accept").value("text/plain")]), move |a| {
                let mut s = if a.is_ok() { format!("{} ok {} {}", a.status(), a.url(), a.body()) } else { format!("{} not ok {}", a.status(), a.error()) };
                for l in a.header("Link") { s += " "; s += &l; }
                sent.set(s);
                if a.is_ok() { trace_async_end("send", 1) }
            }, move |received: i64, total: i64| progress.set(format!("{received} of {total}")))
        };
        text("send").test_tag("send").on_click(move || { start("https://example.com/notes"); });
        text("fail").test_tag("fail").on_click(move || { start("https://nowhere"); });
        text("stop").test_tag("stop").on_click(move || http_stop(start("https://example.com/other")));
    });
}

#[no_mangle]
pub extern "C" fn rust_words_screen() { screen(); }
