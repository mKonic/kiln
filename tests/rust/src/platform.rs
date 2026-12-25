//! The screen of capi/PlatformScreen.h in Rust.
use kiln::*;

#[track_caller]
fn button(name: &'static str, on_click: impl Fn() + Clone + 'static) { key(key_text(name), move || { text(name).test_tag(name).on_click(on_click.clone()); }); }

fn screen(folder: String) {
    let said = remember_state(String::new());
    text(said.get()).test_tag("said");
    column().content(move || {
        button("start", move || {
            let ok = activity_start(ActivityRequest::new().action("android.intent.action.VIEW").data("https://example.com")
                .extras([Extra::new().name("who").text("me"), Extra::new().name("many").int_value(3)]));
            let nobody = activity_start(ActivityRequest::new().action("nobody"));
            said.set(format!("{}{}", if ok { "started" } else { "failed" }, if nobody { "" } else { ", nobody" }));
        });
        let launcher = remember_activity_launcher(move |code, answer| {
            let mut s = format!("{code} {}", answer.data().unwrap_or("nothing".into()));
            if let Some(n) = answer.extra_i64("count") { s += &format!(" {n}"); }
            for n in answer.extra_texts("names") { s += &format!(" {n}"); }
            said.set(s);
        });
        button("ask back", move || { launcher.launch(ActivityRequest::new().action("answer")); });
        let picker = remember_picker(move |p| said.set(format!("{} {}", p.count(), p.at(p.count() - 1))));
        button("pick", move || { picker.pick_media_with(PickVisualMediaRequest::new().max_items(5)); });
        let permissions = remember_permission_launcher(move |g| {
            said.set(format!("{}{}", if g.has("android.permission.CAMERA") { "camera" } else { "no camera" }, if g.has_all() { "" } else { ", not all" }));
        });
        button("permit", move || permissions.ask(&["android.permission.CAMERA", "android.permission.RECORD_AUDIO"]));

        notification_register_handler("platform reply", move |a| said.set(format!("{}: {}", a.data(), a.reply().unwrap_or("nothing".into()))));
        button("notify", move || {
            notification_channel_create(NotificationChannel::new().id("chat").name("Chats").importance(4));
            kiln::notification_show(Notification::new().id(7).channel_id("chat").title("Ada").text("Hi")
                .actions([NotificationAction::new().title("Reply").data("chat/42").handler("platform reply").reply(RemoteInput::new().label("Message"))])
                .messaging(MessagingStyle::new().user(Person::new().name("Me"))
                    .messages([NotificationMessage::new().text("Hi").person(Person::new().name("Ada"))]))
                .public_version(Notification::new().channel_id("chat").title("New message")));
            let shown = notifications_shown();
            said.set(format!("{}, shown {} in {}", notification_channel_find("chat").unwrap().name(), shown.id(0), shown.channel_id(0)));
        });
        button("shortcuts", move || {
            shortcut_set_all([Shortcut::new().id("new").short_label("New note").intent(intent_of(ActivityRequest::new().action("new")))]);
            let all = shortcuts();
            said.set(format!("{} {}", all.count(), all.label(0)));
        });
        button("settings", move || {
            let (groups, icon) = (notification_channel_groups(), shortcut_icon_size());
            said.set(format!("{}, {}{}, {}, {}, {}x{}{}, {}", notification_channels().at(0).name(), groups.name(0), if groups.is_blocked(0) { " blocked" } else { "" },
                notification_importance(), notification_listeners()[0], icon.width, icon.height,
                if shortcut_is_limited() { " limited" } else { "" }, content_file("content://elsewhere/1").unwrap_or("no file".into())));
        });
        button("icon", move || {
            said.set(format!("{} wide, {}", application_icon("com.browser").unwrap().width(), if application_icon("com.gone").is_some() { "some" } else { "none" }));
        });
        button("vibrate", || {
            vibration_start_steps([VibrationStep::new(), VibrationStep::new().primitive(sys::kiln_vibration_effect_primitive::KILN_VIBRATION_EFFECT_PRIMITIVE_THUD).delay_ms(50)]);
            let pop = sound_load("asset:///pop.ogg");
            sound_start_with(pop, 0.5, 1.5);
            sound_start(pop);
            sound_unload(pop);
        });
        let authenticator = remember_authenticator(AuthenticationEvents::new().on_success(move |r| {
            said.set(r.output().iter().fold(format!("{}:", r.method()), |s, b| s + &format!(" {b}")));
        }));
        button("unlock", move || authenticator.authenticate_with(BiometricPrompt::new().title("Unlock"), Some(CryptoObject::new().key_alias("notes").input(&[1, 2, 3]))));
        on_position(move |p| said.set(format!("{} {} {} {}", p.latitude(), p.longitude(), p.accuracy().unwrap(), p.provider())));
        let credentials = remember_credential_manager();
        button("sign in", move || credentials.request_with(
            CredentialsWanted::new().password(true).others([OtherCredentialOption::new().type_("custom").request_data([Extra::new().name("id").text("x")])]),
            move |a: *mut sys::kiln_credential_answer| {
                said.set(if a.is_ok() { format!("{} {}", a.user_id().unwrap(), a.password().unwrap()) } else { a.error_message() })
            }));
        let browser = remember_browser_session();
        button("browse", move || {
            browser.may_open("https://example.com/a");
            browser.open_with("https://example.com/a", CustomTabsOptions::new().show_title(true), None, None);
            said.set(if browser.is_connected() { "connected" } else { "not connected" }.to_string());
        });
        let folder = folder.clone();
        button("files", move || {
            let at = document_at(&folder);
            let note = at.create_file("text/plain", "note").unwrap();
            let s = format!("made {}, {} file{}", note.name().unwrap(), at.files().count(), if at.is_folder() { ", folder" } else { "" });
            note.delete();
            said.set(s + if at.find("note.txt").is_none() { ", gone" } else { "" });
        });
    });
}

#[no_mangle]
pub extern "C" fn rust_platform_screen(folder: *const std::ffi::c_char) {
    screen(unsafe { std::ffi::CStr::from_ptr(folder) }.to_str().unwrap().to_string());
}
