// The screen of PlatformScreen.h in kiln++.
#include <kiln/kiln_platform.hpp>

#include <cmath>
#include <string>

namespace platform = kpp::platform;

void kpp_platform_screen(const char* path) {
    const auto said = kpp::remember_state(std::string());
    const auto say = [=](std::string s) { said.set(std::move(s)); };
    const std::string folder = path;
    kpp::text(said.get()).test_tag("said");
    const auto button = [](const char* name, auto on_click) { kpp::text(name, kpp::Key(name)).test_tag(name).on_click(on_click); };
    kpp::column().content([=] {
        button("start", [=] {
            const bool ok = platform::start_activity(platform::ActivityRequest().action("android.intent.action.VIEW").data("https://example.com")
                .extras({ platform::Extra().name("who").text("me"), platform::Extra().name("many").number(3) }));
            const bool nobody = platform::start_activity(platform::ActivityRequest().action("nobody"));
            say(std::string(ok ? "started" : "failed") + (nobody ? "" : ", nobody"));
        });
        const auto launcher = platform::remember_activity_launcher([=](int32_t code, kpp::Intent answer) {
            std::string s = std::to_string(code) + " " + answer.data().value_or("nothing");
            if (answer.has_extra("count")) s += " " + std::to_string(answer.extra_number("count"));
            for (const auto& n : answer.extra_strings("names")) s += " " + n;
            say(s);
        });
        button("ask back", [=] { launcher.launch(platform::ActivityRequest().action("answer")); });
        const auto picker = platform::remember_picker([=](platform::Picked p) { say(std::to_string(p.count()) + (p.count() ? " " + p.uri(p.count() - 1) : "")); });
        button("pick", [=] { picker.pick_media(platform::PickVisualMediaRequest().max_items(5)); });
        const auto permissions = platform::remember_permission_launcher([=](platform::Grants g) {
            say(std::string(g.has("android.permission.CAMERA") ? "camera" : "no camera") + (g.has_all() ? "" : ", not all"));
        });
        button("permit", [=] { permissions.ask({ "android.permission.CAMERA", "android.permission.RECORD_AUDIO" }); });

        platform::on_notification_answer("platform reply", [=](platform::NotificationAnswer a) { say(a.data() + ": " + a.reply().value_or("nothing")); });
        button("notify", [=] {
            platform::create_channel(platform::NotificationChannel().id("chat").name("Chats").importance(4));
            platform::notify(platform::Notification().id(7).channel_id("chat").title("Ada").text("Hi")
                .actions({ platform::NotificationAction().title("Reply").data("chat/42").handler("platform reply").reply(platform::RemoteInput().label("Message")) })
                .messaging(platform::MessagingStyle().user(platform::Person().name("Me"))
                    .messages({ platform::NotificationMessage().text("Hi").person(platform::Person().name("Ada")) }))
                .public_version(platform::Notification().channel_id("chat").title("New message")));
            const auto shown = platform::notifications_shown();
            say(platform::channel("chat").name() + ", shown " + std::to_string(shown.id(0)) + " in " + shown.channel_id(0));
        });
        button("shortcuts", [=] {
            platform::set_shortcuts({ platform::AppShortcut().id("new").short_label("New note").intent(platform::intent_of(platform::ActivityRequest().action("new"))) });
            const auto all = platform::shortcuts();
            say(std::to_string(all.count()) + " " + all.label(0));
        });
        button("settings", [=] {
            const auto channels = platform::channels();
            const auto groups = platform::channel_groups();
            const auto icon = platform::shortcut_icon_size();
            say(channels.at(0).name() + ", " + groups.name(0) + (groups.is_blocked(0) ? " blocked, " : ", ") + std::to_string(platform::notification_importance()) + ", "
                + platform::notification_listeners().at(0) + ", " + std::to_string(icon.width) + "x" + std::to_string(icon.height)
                + (platform::shortcuts_are_limited() ? " limited, " : ", ") + platform::file_of_uri("content://elsewhere/1").value_or("no file"));
        });
        button("icon", [=] {
            const kpp::ImageBitmap icon = platform::application_icon("com.browser"), none = platform::application_icon("com.gone");
            say(std::to_string(kiln_image_bitmap_width(icon)) + " wide, " + (none ? "some" : "none"));
        });
        button("vibrate", [=] {
            platform::vibrate_steps({ platform::VibrationStep(), platform::VibrationStep().primitive(KILN_VIBRATION_EFFECT_PRIMITIVE_PRIMITIVE_THUD).delay_millis(50) });
        });
        const auto authenticator = platform::remember_authenticator(platform::AuthenticationEvents().on_success([=](platform::Authenticated r) {
            std::string s = std::to_string(r.method()) + ":";
            for (const uint8_t b : r.output()) s += " " + std::to_string(b);
            say(s);
        }));
        button("unlock", [=] { authenticator.authenticate(platform::BiometricPromptInfo().title("Unlock"), platform::CryptoObject().key_alias("notes").input({ 1, 2, 3 })); });
        platform::on_position([=](platform::Position p) {
            const auto tenths = [](double v) { const long t = std::lround(v * 10); return std::to_string(t / 10) + "." + std::to_string(std::labs(t % 10)); };
            say(tenths(p.latitude()) + " " + tenths(p.longitude()) + " " + std::to_string(std::lround(p.accuracy().value())) + " " + p.provider());
        });
        const auto credentials = platform::remember_credential_manager();
        button("sign in", [=] {
            credentials.get(platform::CredentialsWanted().password(true).others({ platform::OtherCredentialOption().type("custom").request_data({ platform::Extra().name("id").text("x") }) }),
                            [=](platform::CredentialAnswer a) { say(a.is_ok() ? *a.user_id() + " " + *a.password() : a.error_message()); });
        });
        const auto browser = platform::remember_browser_session();
        button("browse", [=] {
            browser.may_open("https://example.com/a");
            browser.open("https://example.com/a", platform::CustomTabsOptions().show_title(true));
            say(browser.is_connected() ? "connected" : "not connected");
        });
        button("files", [=] {
            const auto at = platform::document_at(folder);
            const auto note = at.create_file("text/plain", "note");
            std::string s = "made " + note.name().value_or("nothing") + ", " + std::to_string(at.files().count()) + " file" + (at.is_folder() ? ", folder" : "");
            note.delete_();
            say(s + (at.find("note.txt") ? "" : ", gone"));
        });
    });
}
