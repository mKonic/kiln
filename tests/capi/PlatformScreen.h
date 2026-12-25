// One screen, written in kiln++ (KilnppPlatform.cpp) and in Rust (rust/src/platform.rs), that must do the
// same in both: other apps and what Android does for this one, with stand-ins for Android's side.
#pragma once

#include "InputScreen.h"
#include "kiln/graphics/Image.h"
#include "kiln/ui/Biometric.h"
#include "kiln/ui/CredentialManager.h"
#include "kiln/ui/CustomTabsClient.h"
#include "kiln/ui/Location.h"
#include "kiln/ui/Notifications.h"
#include "kiln/ui/Share.h"
#include "kiln/ui/Shortcuts.h"
#include "kiln/ui/Sounds.h"
#include "kiln/ui/Vibration.h"

#include <filesystem>

inline void CheckPlatformScreen(void (*content)(const char* folder)) {
    using std::string;
    using namespace kiln;
    std::vector<std::pair<string, ui::Intent>> launched;
    std::vector<ui::Intent> started;
    std::optional<ui::Notification> shown;
    std::optional<ui::NotificationChannel> made;
    std::vector<ui::Shortcut> shortcuts;
    std::vector<ui::VibrationEffect> played;
    std::vector<string> sounds;
    std::optional<ui::BiometricPromptInfo> prompt;
    std::optional<ui::CryptoObject> crypto;
    kiln::Function<void(const ui::BiometricEvent&)> authenticated;
    kiln::Function<void(const ui::Location&)> moved;
    std::optional<ui::GetCredentialRequest> wanted;
    kiln::Function<void(ui::CredentialManagerHost::Outcome)> credential;
    std::vector<string> browserCalls;
    ui::SetActivityHost({ .startActivity = [&](const ui::Intent& i, const ui::ActivityOptions&) { started.push_back(i); return i.action != "nobody"; } });
    ui::SetNotificationHost({ .createChannel = [&](const ui::NotificationChannel& c) { made = c; return true; },
                              .channels = [&] { return made ? std::vector{ *made } : std::vector<ui::NotificationChannel>{}; },
                              .channel = [&](const string& id, const string&) { return made && made->id == id ? made : std::nullopt; },
                              .groups = [] { return std::vector<ui::NotificationChannelGroup>{ { .id = "people", .name = "People", .blocked = true } }; },
                              .notify = [&](const ui::Notification& n) { shown = n; return true; },
                              .active = [] { return std::vector<ui::ActiveNotification>{ { .id = 7, .channelId = "chat" } }; }, .importance = [] { return 3; },
                              .enabledListeners = [] { return string("com.watch/.Listener"); } });
    ui::SetShortcutHost({ .set = [&](const std::vector<ui::Shortcut>& s) { shortcuts = s; return true; }, .get = [&](int) { return shortcuts; },
                          .number = [](int which) { return which ? 40 + which : 15; }, .query = [](int which) { return which == 0; } });
    ui::SetVibrationHost({ .vibrate = [&](const ui::VibrationEffect& e) { played.push_back(e); return true; } });
    ui::SetSoundHost({ .load = [&](const string& uri) { sounds.push_back(uri); return 4; },
                       .start = [&](int s, float volume, float rate) { sounds.push_back(std::to_string(s) + " " + std::to_string(int(volume * 10)) + " " + std::to_string(int(rate * 10))); return true; },
                       .unload = [&](int s) { sounds.push_back("no " + std::to_string(s)); } });
    ui::SetBiometricHost({ .authenticate = [&](const ui::BiometricPromptInfo& i, const std::optional<ui::CryptoObject>& c, auto done) {
        prompt = i;
        crypto = c;
        authenticated = std::move(done);
        return 1;
    } });
    ui::SetLocationHost({ .updates = [&](const string&, std::int64_t, float, auto f) { moved = std::move(f); return 1; }, .cancel = [](int) {} });
    ui::SetCredentialManagerHost({ .get = [&](const ui::GetCredentialRequest& r, auto done) { wanted = r; credential = std::move(done); return 1; } });
    ui::SetCustomTabsHost({ .bind = [](const string& p, bool) { return p == "com.browser" ? 9 : 0; }, .unbind = [](int) {},
                            .packageName = [](const auto&, bool) { return std::optional<string>("com.browser"); }, .warmup = [](int, std::int64_t) { return true; },
                            .newSession = [](int, std::optional<int>) { return 42; },
                            .sessionCall = [&](int, const string& method, const ui::Bundle&) { browserCalls.push_back(method); ui::Bundle r; r.Put("result", std::int32_t(1)); return r; } });
    const std::vector<std::uint8_t> twoByOne{ 'i', 'c', 'o', 'n' };
    gfx::SetImageDecoder([&](std::span<const std::uint8_t> b) -> std::optional<gfx::DecodedImage> {
        if (!std::equal(b.begin(), b.end(), twoByOne.begin(), twoByOne.end())) return std::nullopt;
        return gfx::DecodedImage{ 2, 1, std::vector<std::uint8_t>(8, 255) };
    });
    ui::SetPackageInfoHost({ .appIcon = [&](const string& p) { return p == "com.browser" ? std::optional(twoByOne) : std::nullopt; } });
    const auto folder = std::filesystem::temp_directory_path() / ("kiln-platform-" + std::to_string(reinterpret_cast<std::uintptr_t>(content)));
    std::filesystem::create_directories(folder);
    {
        kiln::test::ComposeUiTest rule;
        auto& results = rule.Owner().ActivityResults();
        results.SetHost({ .registerKey = [](const string&) {}, .unregister = [](const string&) {},
                          .launch = [&](const string& key, const ui::Intent& i) { launched.emplace_back(key, i); return i.action != "nobody"; },
                          .checkSelfPermission = [](const string& p) { return p == "android.permission.CAMERA"; } });
        rule.SetContent([&, path = folder.string()] {
            rt::Composition::Current()->Provide(ui::LocalActivityResultRegistry, &results, [&] { content(path.c_str()); });
        });
        rule.WaitForIdle();
        const auto click = [&](const char* tag) { rule.OnNodeWithTag(tag).PerformClick(); rule.WaitForIdle(); };
        const auto said = [&] { return rule.OnNodeWithTag("said").FetchSemanticsNode().config.text.front(); };
        const auto answer = [&](int code, std::optional<ui::Intent> data) {
            CHECK(!launched.empty());
            if (!launched.empty()) results.DispatchActivityResult(launched.back().first, { code, std::move(data) });
            rule.WaitForIdle();
        };

        click("start");
        CHECK_EQ(said(), string("started, nobody"));
        CHECK(started.size() == 2 && started[0].data == std::optional<string>("https://example.com") && started[0].extras.GetString("who") && *started[0].extras.GetString("who") == "me");
        const auto* many = started.empty() ? nullptr : started[0].extras.Get("many");
        CHECK(many && std::get<std::int32_t>(*many) == 3);

        click("ask back");
        ui::Intent back;
        back.data = "content://answer";
        back.extras.Put("count", std::int32_t(4));
        back.extras.Put("names", std::vector<string>{ "a", "b" });
        answer(ui::kResultOk, back);
        CHECK_EQ(said(), string("-1 content://answer 4 a b"));
        answer(ui::kResultCanceled, std::nullopt);
        CHECK_EQ(said(), string("0 nothing"));

        click("pick");
        CHECK(!launched.empty() && launched.back().second.action == "dev.kiln.action.PICK_VISUAL_MEDIA");
        ui::Intent two;
        two.clipUris = { "content://1", "content://2" };
        answer(ui::kResultOk, two);
        CHECK_EQ(said(), string("2 content://2"));

        click("permit");      // one it has, one it does not
        ui::Intent grants;
        grants.extras.Put("androidx.activity.result.contract.extra.PERMISSIONS", std::vector<string>{ "android.permission.CAMERA", "android.permission.RECORD_AUDIO" });
        grants.extras.Put("androidx.activity.result.contract.extra.PERMISSION_GRANT_RESULTS", std::vector<std::int32_t>{ 0, -1 });
        answer(ui::kResultOk, grants);
        CHECK_EQ(said(), string("camera, not all"));

        click("notify");
        CHECK(made && made->name == "Chats" && made->importance == ui::kImportanceHigh);
        CHECK_EQ(said(), string("Chats, shown 7 in chat"));
        CHECK(shown && shown->id == 7 && shown->actions.size() == 1 && shown->actions[0].reply && shown->actions[0].reply->label == "Message");
        CHECK(shown && shown->messaging && shown->messaging->messages.size() == 1 && shown->messaging->messages[0].person && shown->messaging->messages[0].person->name == "Ada");
        CHECK(shown && shown->publicVersion && shown->publicVersion->title == "New message");
        ui::DispatchNotificationAction({ .notificationId = 7, .handler = "platform reply", .data = "chat/42", .reply = "hello" });
        rule.WaitForIdle();
        CHECK_EQ(said(), string("chat/42: hello"));

        click("shortcuts");
        CHECK(shortcuts.size() == 1 && shortcuts[0].shortLabel == "New note" && shortcuts[0].intent && shortcuts[0].intent->action == "new");
        CHECK_EQ(said(), string("1 New note"));

        click("vibrate");
        CHECK(played.size() == 1 && played[0].primitives.size() == 2 && played[0].primitives[1].primitive == ui::VibrationEffect::PrimitiveThud && played[0].primitives[1].delayMs == 50);
        CHECK((sounds == std::vector<string>{ "asset:///pop.ogg", "4 5 15", "4 10 10", "no 4" }));

        click("unlock");
        CHECK(prompt && prompt->title == "Unlock" && crypto && crypto->keyAlias == "notes" && crypto->input == (std::vector<std::uint8_t>{ 1, 2, 3 }));
        ui::BiometricEvent ok{ ui::BiometricEvent::Kind::Succeeded };
        ok.authenticationType = 2;
        ok.crypto = ui::CryptoObject::Encrypt("notes", {});
        ok.crypto->output = { 9, 8 };
        authenticated(ok);
        rule.WaitForIdle();
        CHECK_EQ(said(), string("2: 9 8"));

        CHECK(bool(moved));
        if (moved) moved({ .latitude = 45.5, .longitude = -73.5, .accuracy = 12.0f, .provider = "gps" });
        rule.WaitForIdle();
        CHECK_EQ(said(), string("45.5 -73.5 12 gps"));

        click("sign in");
        CHECK(wanted && wanted->credentialOptions.size() == 2 && wanted->credentialOptions[1].type == "custom");
        ui::Bundle saved;
        saved.Put(ui::credentials::kBundleKeyId, string("ada"));
        saved.Put(ui::credentials::kBundleKeyPassword, string("pw"));
        credential({ true, ui::credentials::kTypePasswordCredential, saved, "" });
        rule.WaitForIdle();
        CHECK_EQ(said(), string("ada pw"));
        click("sign in");
        credential({ false, "none", {}, "No accounts" });
        rule.WaitForIdle();
        CHECK_EQ(said(), string("No accounts"));

        ui::DispatchCustomTabsConnection(9, true);
        rule.WaitForIdle();
        started.clear();
        click("browse");
        CHECK(std::find(browserCalls.begin(), browserCalls.end(), "mayLaunchUrl") != browserCalls.end());
        CHECK(started.size() == 1 && started[0].data == std::optional<string>("https://example.com/a"));
        CHECK_EQ(said(), string("connected"));

        click("settings");
        CHECK_EQ(said(), string("Chats, People blocked, 3, com.watch, 41x42 limited, no file"));
        click("icon");
        CHECK_EQ(said(), string("2 wide, none"));

        click("files");
        CHECK_EQ(said(), string("made note.txt, 1 file, folder, gone"));
    }
    std::filesystem::remove_all(folder);
    ui::SetActivityHost({});
    ui::SetNotificationHost({});
    ui::SetShortcutHost({});
    ui::SetVibrationHost({});
    ui::SetSoundHost({});
    ui::SetBiometricHost({});
    ui::SetLocationHost({});
    ui::SetCredentialManagerHost({});
    ui::SetPackageInfoHost({});
    gfx::SetImageDecoder({});
    ui::SetCustomTabsHost({});
}
