// The screen of PlatformScreen.h in kiln++.
#include <kiln/kiln_platform.hpp>

#include <cmath>
#include <memory>
#include <string>


void kpp_platform_screen(const char* path) {
    const auto said = kpp::remember_state(std::string());
    const auto say = [=](std::string s) { said.set(std::move(s)); };
    const std::string folder = path;
    kpp::text(said.get()).test_tag("said");
    const auto button = [](const char* name, auto on_click) { kpp::text(name, kpp::Key(name)).test_tag(name).on_click(on_click); };
    kpp::column().content([=] {
        button("start", [=] {
            const bool ok = kpp::activity_start(kpp::ActivityRequest().action("android.intent.action.VIEW").data("https://example.com")
                .extras({ kpp::Extra().name("who").text("me"), kpp::Extra().name("many").int_value(3) }));
            const bool nobody = kpp::activity_start(kpp::ActivityRequest().action("nobody"));
            say(std::string(ok ? "started" : "failed") + (nobody ? "" : ", nobody"));
        });
        const auto launcher = kpp::remember_activity_launcher([=](int32_t code, kpp::Intent answer) {
            std::string s = std::to_string(code) + " " + answer.data().value_or("nothing");
            if (answer.has_extra("count")) s += " " + std::to_string(answer.extra_i64("count"));
            for (const auto& n : answer.extra_texts("names")) s += " " + n;
            say(s);
        });
        button("ask back", [=] { launcher.launch(kpp::ActivityRequest().action("answer")); });
        const auto picker = kpp::remember_picker([=](kpp::Picked p) { say(std::to_string(p.count()) + (p.count() ? " " + p.at(p.count() - 1) : "")); });
        button("pick", [=] { picker.pick_media(kpp::PickVisualMediaRequest().max_items(5)); });
        const auto permissions = kpp::remember_permission_launcher([=](kpp::Grants g) {
            say(std::string(g.has("android.permission.CAMERA") ? "camera" : "no camera") + (g.has_all() ? "" : ", not all"));
        });
        button("permit", [=] { permissions.ask({ "android.permission.CAMERA", "android.permission.RECORD_AUDIO" }); });

        kpp::notification_register_handler("platform reply", [=](kpp::NotificationAnswer a) { say(a.data() + ": " + a.reply().value_or("nothing")); });
        button("notify", [=] {
            kpp::notification_channel_create(kpp::NotificationChannel().id("chat").name("Chats").importance(4));
            kpp::notification_show(kpp::Notification().id(7).channel_id("chat").title("Ada").text("Hi")
                .actions({ kpp::NotificationAction().title("Reply").data("chat/42").handler("platform reply").reply(kpp::RemoteInput().label("Message")) })
                .messaging(kpp::MessagingStyle().user(kpp::Person().name("Me"))
                    .messages({ kpp::NotificationMessage().text("Hi").person(kpp::Person().name("Ada")) }))
                .public_version(kpp::Notification().channel_id("chat").title("New message")));
            const auto shown = kpp::notifications_shown();
            say(kpp::notification_channel_find("chat").name() + ", shown " + std::to_string(shown.id(0)) + " in " + shown.channel_id(0));
        });
        button("shortcuts", [=] {
            kpp::shortcut_set_all({ kpp::Shortcut().id("new").short_label("New note").intent(kpp::intent_of(kpp::ActivityRequest().action("new"))) });
            const auto all = kpp::shortcuts();
            say(std::to_string(all.count()) + " " + all.label(0));
        });
        button("settings", [=] {
            const auto channels = kpp::notification_channels();
            const auto groups = kpp::notification_channel_groups();
            const auto icon = kpp::shortcut_icon_size();
            say(channels.at(0).name() + ", " + groups.name(0) + (groups.is_blocked(0) ? " blocked, " : ", ") + std::to_string(kpp::notification_importance()) + ", "
                + kpp::notification_listeners().at(0) + ", " + std::to_string(icon.width) + "x" + std::to_string(icon.height)
                + (kpp::shortcut_is_limited() ? " limited, " : ", ") + kpp::content_file("content://elsewhere/1").value_or("no file"));
        });
        button("icon", [=] {
            const kpp::ImageBitmap icon = kpp::application_icon("com.browser"), none = kpp::application_icon("com.gone");
            say(std::to_string(kiln_image_bitmap_width(icon)) + " wide, " + (none ? "some" : "none"));
        });
        button("vibrate", [=] {
            kpp::vibration_start_steps({ kpp::VibrationStep(), kpp::VibrationStep().primitive(KILN_VIBRATION_EFFECT_PRIMITIVE_THUD).delay_ms(50) });
            const auto pop = kpp::sound_load("asset:///pop.ogg");
            kpp::sound_start(pop, 0.5f, 1.5f);
            kpp::sound_start(pop);
            kpp::sound_unload(pop);
        });
        const auto authenticator = kpp::remember_authenticator(kpp::AuthenticationEvents().on_success([=](kpp::Authenticated r) {
            std::string s = std::to_string(r.method()) + ":";
            for (const uint8_t b : r.output()) s += " " + std::to_string(b);
            say(s);
        }));
        button("unlock", [=] { authenticator.authenticate(kpp::BiometricPrompt().title("Unlock"), kpp::CryptoObject().key_alias("notes").input({ 1, 2, 3 })); });
        kpp::on_position([=](kpp::Position p) {
            const auto tenths = [](double v) { const long t = std::lround(v * 10); return std::to_string(t / 10) + "." + std::to_string(std::labs(t % 10)); };
            say(tenths(p.latitude()) + " " + tenths(p.longitude()) + " " + std::to_string(std::lround(p.accuracy().value())) + " " + p.provider());
        });
        const auto credentials = kpp::remember_credential_manager();
        button("sign in", [=] {
            credentials.request(kpp::CredentialsWanted().password(true).others({ kpp::OtherCredentialOption().type("custom").request_data({ kpp::Extra().name("id").text("x") }) }),
                            [=](kpp::CredentialAnswer a) { say(a.is_ok() ? *a.user_id() + " " + *a.password() : a.error_message()); });
        });
        const auto browser = kpp::remember_browser_session();
        button("browse", [=] {
            browser.may_open("https://example.com/a");
            browser.open("https://example.com/a", kpp::CustomTabsOptions().show_title(true));
            say(browser.is_connected() ? "connected" : "not connected");
        });
        button("files", [=] {
            const auto at = kpp::document_at(folder);
            const auto note = at.create_file("text/plain", "note");
            std::string s = "made " + note.name().value_or("nothing") + ", " + std::to_string(at.files().count()) + " file" + (at.is_folder() ? ", folder" : "");
            note.delete_();
            say(s + (at.find("note.txt") ? "" : ", gone"));
        });
    });
}

// Settings with callbacks, passed on any number of times: what was wrong, or null.
const char* kpp_settings_are_reused() {
    using Action = kpp::PictureInPictureAction;
    using Params = kpp::PictureInPictureParams;
    const auto token = std::make_shared<int>(0);
    const auto count = [&] { return token.use_count() - 1; };
    const auto counts = [&] { return [token] { ++*token; }; };
    static int dropped, called;
    dropped = called = 0;
    { const auto unused = Params().close_action(Action().id("a").on_click(counts())); }
    if (count()) return "unused settings keep their callback";
    {
        auto action = Action().id("a").on_click(counts());
        action.on_click(counts());
        if (count() != 1) return "a callback that was replaced stays";
        auto how = Params().actions({ action, Action().id("b").on_click(counts()) }).close_action(action);
        kpp::picture_in_picture_set(how);
        kpp::picture_in_picture_set(how);
        kpp::picture_in_picture_enter(how);
        auto other = how;
        other.actions({}).title("other");
        kpp::picture_in_picture_set(other);
        kpp::picture_in_picture_set(how);
        const auto given = action.c().on_click;
        given.call(given.user);
        given.drop(given.user);
        if (*token != 1) return "a callback was not called";
    }
    kpp::picture_in_picture_set(Params());
    if (count()) return "a callback stays after its last call";
    {
        const kiln_fn raw{ [](void*) { ++called; }, nullptr, [](void*) { ++dropped; } };
        const auto how = Params().close_action(Action().id("raw").on_click(raw));
        kpp::picture_in_picture_set(how);
        kpp::picture_in_picture_set(how);
        const auto action = Action().on_click(kiln_fn{ [](void*) { ++called; }, nullptr, nullptr });
        action.c().on_click.call(action.c().on_click.user);
        if (dropped) return "a callback of C's was dropped early";
    }
    kpp::picture_in_picture_set(Params());
    return dropped != 1 ? "a callback of C's was not dropped once" : called != 1 ? "a callback of C's was not called" : nullptr;
}

// A text that is not there, for each way a callback can take it: what was wrong, or null.
const char* kpp_missing_texts_are_empty() {
    static std::string got;
    const auto gives = [](auto f, const char* s) {
        got = "?";
        kpp::Callback<kiln_fn_text> c(std::move(f));
        const auto raw = c.release();
        raw.call(raw.user, s);
        raw.drop(raw.user);
        return got;
    };
    const auto text = [](std::string s) { got = s + "."; };
    const auto ref = [](const std::string& s) { got = s + "."; };
    const auto view = [](std::string_view s) { got = std::string(s) + "."; };
    const auto pointer = [](const char* s) { got = s ? s : "null"; };
    const auto any = [](auto s) { got = s == nullptr ? "null" : std::string("") + s; };
    if (gives(text, nullptr) != "." || gives(text, "a") != "a.") return "std::string";
    if (gives(ref, nullptr) != "." || gives(ref, "a") != "a.") return "const std::string&";
    if (gives(view, nullptr) != "." || gives(view, "a") != "a.") return "std::string_view";
    if (gives(std::function<void(std::string)>(text), nullptr) != ".") return "std::function";
    if (gives(+text, nullptr) != ".") return "a function";
    if (gives(pointer, nullptr) != "null" || gives(pointer, "a") != "a") return "const char*";
    if (gives(any, nullptr) != "null" || gives(any, "a") != "a") return "auto";
    return nullptr;
}
