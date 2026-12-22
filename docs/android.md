# Android apps and Gradle

A kiln app on Android is one shared library, loaded by kiln's `KilnActivity`. This page
shows the two ways to build one, and how kiln works with the platform.

## How an app starts

1. Android starts `dev.kiln.KilnActivity`.
2. The activity loads the native library named by its `dev.kiln.lib_name` meta-data.
3. kiln calls the library's `kiln_main`, which sets the content.

The activity handles configuration changes such as rotation, dark theme and font size in
the same process, and keeps saved state across process death.

Android times startup to the first frame. To also report when the first screen shows real
content, the "time to full display" that Play vitals and Macrobenchmark measure, use
`ui::ReportDrawnWhen` or `ui::ReportDrawnAfter` (`kiln/ui/FullyDrawn.h`):

```cpp
#include <kiln/runtime/State.h>
#include <kiln/ui/FullyDrawn.h>

void Feed(kiln::rt::State<bool>& loaded) {
    kiln::ui::ReportDrawnWhen([&] { return loaded.Get(); });
}
```

Each call holds the report back until its condition holds or its block finishes. The
activity reports once all of them are done, after the next frame.

## Build with kiln

The [kiln program](tools.md) builds, packs and installs apps (see
[Write your first app](first-app.md)). It writes the manifest from the app's `kiln.toml`:
permissions, icon, version, and any extra manifest elements.

## Kotlin, Java and Maven dependencies

An app that needs JVM code of its own, such as a Kotlin class or a library from Maven, is
created with `--jvm`:

```sh
kiln create notes --jvm
```

Besides `CMakeLists.txt` and `src/main.cpp`, it gets a Gradle build: `settings.gradle.kts`,
`build.gradle.kts`, the Gradle wrapper, `src/main/AndroidManifest.xml` and
`src/main/kotlin/.../App.kt`. `kiln run` and `kiln build` then run Gradle. So can Android Studio
or `./gradlew assembleRelease`, with `KILN_ROOT` set to kiln's folder if it has moved.

* The C++ is still built by kiln's CMake, with the app's `CMakeLists.txt`. Gradle builds
  only the app's library.
* kiln's Java host (`KilnActivity` and the platform code) is compiled with the app's own
  sources.
* Maven dependencies go in `dependencies { }` in `build.gradle.kts`.
* The manifest is `src/main/AndroidManifest.xml`. Permissions, services and other elements
  go there instead of `kiln.toml`.
* Release builds are signed with the key that `KILN_KEYSTORE`, `KILN_KEY_ALIAS`,
  `KILN_KEYSTORE_PASSWORD` and `KILN_KEY_PASSWORD` name, else with kiln's debug key.
* kiln needs CMake 3.24 or newer, which is newer than the SDK's 3.22. The build uses the
  `cmake` on `PATH`, unless `KILN_CMAKE_VERSION` names an installed version. `KILN_NDK`
  sets the NDK if it isn't in `/opt/android-ndk`.

## Calling Kotlin and Java

In an app made with `--jvm`, C++ and Kotlin call each other through interfaces declared in
Kotlin. `tools/gen-jvm` writes both sides when the app builds: the Kotlin half through
Gradle, the C++ half through `kiln_add_app`, from `src/main/kotlin`.
[samples/bridge](../samples/bridge) has the whole example; `kiln dev bridge-test` runs its checks
on a device.

```kotlin
@CppStruct
data class Note(val id: Long, val title: String, val tags: List<String>, val body: String?)

// Implemented in C++, called from Kotlin as NoteStoreCpp.
@ImplementedInCpp
interface NoteStore {
    fun add(title: String, tags: List<String>, body: String?): Long
    fun find(id: Long): Note?
    suspend fun summarize(delayMs: Long): Summary
}

// Implemented in Kotlin, registered with PlatformCpp.register(impl), called from C++.
@CalledFromCpp
interface Platform {
    fun deviceName(): String
    suspend fun fetch(text: String, delayMs: Long): ByteArray
}
```

The annotations are in `dev.kiln.bridge`. In C++, `kiln_bridge.h` declares a struct for each
`@CppStruct` and a class for each interface, in a namespace named after the Kotlin package.
C++ implements `NoteStore` and supplies it with `MakeNoteStore`:

<!-- check: skip -->
```cpp
#include "kiln_bridge.h"
namespace app = com::example::notes;

class Store : public app::NoteStore {
public:
    std::int64_t Add(std::string title, std::vector<std::string> tags, std::optional<std::string> body) override;
    std::optional<app::Note> Find(std::int64_t id) override;
    kiln::rt::Task<app::Summary> Summarize(std::int64_t delayMs) override {
        co_await kiln::rt::Delay(delayMs);
        co_return app::Summary{};
    }
};
std::unique_ptr<app::NoteStore> app::MakeNoteStore() { return std::make_unique<Store>(); }

kiln::rt::Task<> Greet(kiln::rt::State<std::string>& text) {
    if (auto platform = app::Platform::Get()) {
        std::vector<std::uint8_t> bytes = co_await platform->Fetch("hi", 100);
        text.Set(platform->DeviceName() + ": " + std::string(bytes.begin(), bytes.end()));
    }
}
```

* Types that cross: `Int`, `Long`, `Float`, `Double`, `Boolean`, `String`, `ByteArray`,
  `List<T>`, nullable types (`std::optional`), `@CppStruct` data classes and enums, and `Unit`
  as a result. Values are copied.
* A plain function runs on the thread that calls it, so a C++ implementation called from
  several Kotlin threads must lock its own data. C++ can call Kotlin from any thread, including
  threads it started.
* A `suspend fun` is an `rt::Task` in C++. One that C++ implements runs on kiln's main
  dispatcher, with or without an activity (a service, a receiver). One that Kotlin implements
  runs on `Dispatchers.Main`. Cancelling the caller cancels the callee, in both directions.
* A C++ exception reaches Kotlin as `dev.kiln.bridge.CppException`, with the C++ type in its
  `type`. A Kotlin exception reaches C++ as `kiln::jvm::JavaException`, with the class name.
  An exception passing through and back keeps its identity: Kotlin catches the exception it
  threw.
* For JNI by hand, `kiln/jvm/Jvm.h` has the same helpers: `Env()` attaches the calling thread,
  `Local` and `Global` manage references, `FindClass` uses the app's class loader, `Check`
  turns a pending Java exception into `JavaException`, and `ToString`/`ToJava` convert strings
  and byte arrays.
* With R8 (`isMinifyEnabled`), keep `dev.kiln.**` and the generated `*Cpp` classes. Their
  methods are only called from native code.

## Google Play libraries

Google Play's libraries (billing, in-app review, in-app updates, Play Integrity) are Kotlin and
Java APIs. In an app made with `--jvm`, use them the way the JVM bridge uses any Kotlin:
1. Add the library to `dependencies { }` in `build.gradle.kts`.
2. Declare a small `@CalledFromCpp` interface with the calls the app needs.
3. Implement it in Kotlin over the library.

C++ then calls it, and suspend functions are tasks it can `co_await`. For example, asking for a
review:

```kotlin
// build.gradle.kts: implementation("com.google.android.play:review-ktx:2.0.2")
@CalledFromCpp
interface Reviews {
    /** Google Play decides whether the review card shows; this returns when it is done. */
    suspend fun ask()
}

class PlayReviews(private val context: Context, private val activity: () -> Activity?) : Reviews {
    override suspend fun ask() {
        val manager = ReviewManagerFactory.create(context)
        val info = manager.requestReview()
        activity()?.let { manager.launchReview(it, info) }
    }
}
// In Application.onCreate: ReviewsCpp.register(PlayReviews(this) { resumedActivity })
```

<!-- check: skip -->
```cpp
kiln::rt::Task<> AfterTenthNote() {
    if (auto reviews = app::Reviews::Get()) co_await reviews->Ask();
}
```

* Calls that open Google Play's UI, such as the review card, the purchase screen or the update
  prompt, need the activity in front. The Kotlin side can track it with
  `registerActivityLifecycleCallbacks` in the app's `Application`.
* Events the library delivers on its own, such as new purchases, go back to C++ through an
  `@ImplementedInCpp` interface that Kotlin calls.
* [samples/billing](../samples/billing) uses Google Play Billing 9 this way. It connects, lists
  products, opens the purchase screen, and acknowledges or consumes purchases. Purchases need
  the app on a testing track in the Play Console and a Play account on the device. Elsewhere,
  the sample shows billing's error code.
* Verify purchases and integrity verdicts on the app's server. On the device, the result is
  only a hint.

## Build with Gradle

For an existing Gradle project, use kiln as an Android library (AAR).

### 1. Build the AAR

```sh
kiln dev aar
```

This writes `build/kiln.aar`, which holds the Java host, the manifest entry for
`KilnActivity`, and a Prefab package with the headers and a static `libkiln.a` for
arm64-v8a and x86_64. The AAR exposes the [C API and kiln++](c-api.md).
SQLite and kiln's database are a library of their own in it, `kiln::kiln_sqlite3`.

### 2. Add it to the app

In `build.gradle.kts`:

```kotlin
android {
    defaultConfig {
        minSdk = 31
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
        externalNativeBuild { cmake { arguments += listOf("-DANDROID_STL=c++_static") } }
    }
    externalNativeBuild { cmake { path = file("src/main/cpp/CMakeLists.txt") } }
    buildFeatures { prefab = true }
    packaging { jniLibs { useLegacyPackaging = false } }
}

dependencies {
    implementation(files("libs/kiln.aar"))
}
```

### 3. Link the native library

In `src/main/cpp/CMakeLists.txt`:

```cmake
find_package(kiln REQUIRED CONFIG)

add_library(app SHARED main.cpp)
target_link_libraries(app PRIVATE -Wl,--whole-archive $<TARGET_FILE:kiln::kiln> -Wl,--no-whole-archive kiln::kiln)

get_target_property(KILN_INCLUDES kiln::kiln INTERFACE_INCLUDE_DIRECTORIES)
target_link_options(app PRIVATE -Wl,--no-undefined -Wl,-z,max-page-size=16384 -Wl,--icf=safe
                    -Wl,--version-script=${KILN_INCLUDES}/kiln/app.map)
```

kiln is linked whole because Java calls into it. The version script exports only what
Android needs, so the linker removes the parts of kiln the app does not use.

### 4. Declare the activity

In `src/main/AndroidManifest.xml`, point `KilnActivity` at the library:

```xml
<activity android:name="dev.kiln.KilnActivity" android:exported="true">
    <meta-data android:name="dev.kiln.lib_name" android:value="app" />
    <intent-filter>
        <action android:name="android.intent.action.MAIN" />
        <category android:name="android.intent.category.LAUNCHER" />
    </intent-filter>
</activity>
```

[samples/gradle-notes](https://github.com/mKonic/kiln/tree/master/samples/gradle-notes) is a complete project.

## Debug builds and Volition

A debug build can answer [Volition](https://github.com/mKonic/volition), which lets you
or an agent read the screen and drive the app by name from a terminal: list what is on
screen, click a button by its label, fill a field, check where the app is. `kiln run`
starts a debug build. With Gradle, link the `kiln_volition` library in debug builds:

```cmake
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_link_libraries(app PRIVATE -Wl,--whole-archive $<TARGET_FILE:kiln::kiln_volition> -Wl,--no-whole-archive)
endif()
```

and declare the provider in `src/debug/AndroidManifest.xml`:

```xml
<provider android:name="dev.kiln.KilnVolition"
          android:authorities="${applicationId}.volition" android:exported="true" />
```

Release builds leave both out. A `NavHost` tells Volition its route and back stack by
itself; other apps can describe their screen with `kiln_volition_register` (see
[The C API](c-api.md#volition)).

## Platform services

kiln connects to these Android services without extra code:

| Service | What works |
|---|---|
| Accessibility | TalkBack, Switch Access, Select to Speak and other services, from the semantics tree |
| Keyboard | Composition, suggestions, handwriting, and keyboard animations that move content |
| Autofill | Fields marked with a content type, and saving what was typed |
| Content capture | The text on screen for the system's intelligence features |
| Window insets | Edge to edge drawing with insets for system bars, cutouts and the keyboard |
| Back | The predictive back gesture, with `BackHandler` and navigation |
| Text | The platform's fonts, line breaking, hyphenation and emoji |
| Drag and drop | Dragging content in from and out to other apps |
| Memory pressure | GPU caches and decoded images freed when the system asks for memory |
| Foldables | Folds and hinges for the adaptive scaffolds and posture |
| High-contrast text | Text outlined and given a contrasting colour, with a background behind it from Android 16, as the platform draws it |

### App shortcuts

`kiln/ui/Shortcuts.h` sets the actions the launcher shows on a long press of the app's icon.
Each opens the app with a deep link, which arrives as the activity's intent
(`ui::ActivityIntent`, `OnNewIntent`, or [navigation's deep links](navigation.md#deep-links)):

```cpp
#include <kiln/ui/Shortcuts.h>

void SetShortcuts() {
    kiln::ui::SetDynamicShortcuts({
        { .id = "new", .shortLabel = "New note", .data = "notes://new", .icon = "ic_add" },
        { .id = "search", .shortLabel = "Search", .data = "notes://search", .rank = 1 },
    });
}
```

`icon` names a drawable or mipmap in the app's `res/`. Shortcuts that never change can be
declared in `res/xml/shortcuts.xml` and named in [`kiln.toml`'s `activity` file](tools.md#kilntoml) with
`<meta-data android:name="android.app.shortcuts" android:resource="@xml/shortcuts" />`.

* The rest follows ShortcutManagerCompat: `AddDynamicShortcuts`, `UpdateShortcuts`,
  `PushDynamicShortcut`, `RemoveDynamicShortcuts`, `ReportShortcutUsed` and
  `RequestPinShortcut` (pin to the home screen). These work without a window, from a worker
  or a notification's handler too.
* `DisableShortcuts(ids, message)` greys out pinned ones, which show the message when tapped,
  and removes dynamic ones. `EnableShortcuts` brings pinned ones back.
* `GetShortcuts(kShortcutMatchDynamic | kShortcutMatchPinned)` reads them back, with their
  state (`enabled`, `disabledReason`, `pinned`, `lastChangedTimestampMillis`).
* The system refuses updates past `GetMaxShortcutCountPerActivity()` shortcuts, or while
  `IsRateLimitingActive()`. The publishing calls then return false, and kiln logs why.
* `capabilityBindings` tie a shortcut to an App Actions capability, for Assistant.
  `excludedFromSurfaces = kShortcutSurfaceLauncher` keeps one off the launcher, for sharing
  and notifications only. Before Android 13, such a shortcut is not published.
* For the launcher's shortcut picker, add an `ACTION_CREATE_SHORTCUT` intent filter in
  the `activity` file. When `ActivityIntent()->action == ui::kActionCreateShortcut`, let the user
  choose, then call `FinishWithShortcutResult(shortcut)`.

### Sharing and conversation shortcuts

A chat app can offer its conversations in the system share sheet (direct share), and show
their notifications as conversations and bubbles. Both use one long-lived shortcut per
conversation, with the people in it:

```cpp
#include <kiln/ui/Shortcuts.h>

void PublishChat(const std::string& userId, const std::string& name) {
    kiln::ui::PushDynamicShortcut({
        .id = "chat-" + userId, .shortLabel = name, .data = "chat://" + userId,
        .categories = { "com.example.chat.SHARE_TARGET" },
        .persons = { { .name = name, .key = userId } },
        .isConversation = true,
    });
}
```

* `isConversation` makes it long-lived, so the system keeps it after it leaves the dynamic
  list, and uses its id as the locus id unless `locusId` is set, as ShortcutInfoCompat does.
  `RemoveLongLivedShortcuts` removes it for good, for example when the chat is deleted.
* For direct share, `res/xml/shortcuts.xml` declares a `<share-target>` with
  `targetClass="dev.kiln.KilnActivity"`, the MIME types it takes, and the category the
  shortcuts carry. The activity needs an `ACTION_SEND` intent filter in the `activity` file.
  When the user picks a conversation, the `ACTION_SEND` intent carries `ui::kExtraShortcutId`.

## Notifications

`kiln/ui/Notifications.h` posts notifications in a channel. Tapping one opens the app at its
`data`, a deep link that arrives as the activity's intent (`OnNewIntent` while the app runs);
action buttons do the same with their own links:

```cpp
#include <kiln/ui/Notifications.h>

void NotifySynced(int count) {
    kiln::ui::CreateNotificationChannel({ .id = "sync", .name = "Sync", .importance = kiln::ui::kImportanceLow });
    kiln::ui::Notify({
        .id = 1, .channelId = "sync",
        .title = "Notes synced", .text = std::to_string(count) + " notes are up to date",
        .data = "notes://list",
        .actions = { { .title = "Show", .data = "notes://list?recent" } },
    });
}
```

* Declare `android.permission.POST_NOTIFICATIONS` and request it with
  `contracts::RequestPermission`; on Android 13 and later nothing is shown until it is
  granted. `AreNotificationsEnabled()` tells whether notifications reach the user.
* A notification with the same `id` (and `tag`) replaces the previous one: update a progress
  bar (`progress`, `progressMax`, `indeterminate`) with `onlyAlertOnce` so it does not sound
  each time. `ongoing` keeps it from being swiped away.
* Notifications with the same `group` bundle together under the one posted with
  `groupSummary`, which is what shows when the group is collapsed.
* `smallIcon` names a white-on-transparent drawable in the app's `res/` for the status bar;
  without one the launcher icon is used.
* With `activity-attributes = 'android:launchMode="singleTop"'` a tap reaches the running
  activity rather than starting another.

### Actions that run in the background

An action with a `handler` runs code without opening the app, the way a `BroadcastReceiver`
behind a `PendingIntent` would. A `reply` adds a text field to the button, with suggested
answers as chips:

```cpp
#include <kiln/ui/Notifications.h>

using namespace kiln::ui;

NotificationActionRegistration replyHandler("reply", [](const NotificationActionEvent& e) {
    // e.data is the action's data; e.reply what the user typed or picked.
    Notify({ .id = e.notificationId, .tag = e.tag, .channelId = "chats", .title = "Ada", .text = "Sent",
             .remoteInputHistory = { e.reply.value_or("") } });
});

void NotifyChat() {
    Notify({
        .id = 1, .tag = "chat", .channelId = "chats", .title = "Ada", .text = "Lunch?",
        .actions = { { .title = "Reply", .data = "chat/42", .handler = "reply",
                       .reply = RemoteInput{ .label = "Message", .choices = { "Yes", "No" } },
                       .semanticAction = SemanticAction::Reply } },
    });
}
```

* Register handlers at namespace scope. The system may start the app just to deliver the
  event, before any activity exists, and the handler runs on the main thread then too.
* `Notification::handler` runs on a tap instead of opening `data`, and `deleteHandler` when
  the user dismisses it.
* After a reply, post the notification again, for example with `remoteInputHistory`, or the
  system keeps showing a spinner on it.

### Styles, channels and the shade

* One expanded style is shown, in this order of precedence: `messaging`, `call`,
  `progressStyle` (segments and points, Android 16+; before that a plain bar), `metrics`
  (Android 17+; before that nothing), `bigPicture`, `inboxLines`, `bigText`.
* A `call` notification must come from a foreground service or carry `fullScreenData`, or
  the system refuses it and kiln logs why.
* A channel's settings (`lights`, `vibrationPattern`, `sound`, `audioAttributes`,
  `lockscreenVisibility`, its `groupId`) count only when it is first created. After that the
  user owns them, and `GetNotificationChannel` reads them back. To use the default sound with
  a custom audio usage, leave `sound` unset and supply `audioAttributes`. Channel groups
  (`CreateNotificationChannelGroup`) group channels in the app's settings.
* `GetActiveNotifications`, `GetCurrentInterruptionFilter` and `CanUseFullScreenIntent` ask
  the system about what is shown now. `HasPromotableCharacteristics` tells whether an ongoing,
  colorized notification can become a live update on Android 16+.

### Conversations and bubbles

A message notification uses `MessagingStyle`, and with the conversation's shortcut it shows in
the conversations section and can float as a bubble:

```cpp
#include <kiln/ui/Notifications.h>

void NotifyMessage(const std::string& userId, const std::string& name, const std::string& text, std::int64_t at) {
    using namespace kiln::ui;
    const Person sender{ .name = name, .key = userId };
    Notification n{
        .id = 10, .channelId = "chats", .title = name, .text = text,
        .shortcutId = "chat-" + userId, .category = kNotificationCategoryMessage, .people = { sender },
        .bubble = BubbleMetadata{ .shortcutId = "chat-" + userId, .desiredHeightDp = 600 },
    };
    n.messaging = MessagingStyle{ .user = { .name = "You" }, .messages = { { .text = text, .timestampMillis = at, .person = sender } } };
    Notify(n);
}
```

* A message with no `person` is the user's own. `MessagingStyle::user` needs a name, or
  `Notify` returns false.
* The bubble opens the shortcut's intent in a small window, so the activity needs
  `activity-attributes = 'android:resizeableActivity="true" android:allowEmbedded="true"'`.
  Without a `shortcutId`, it opens the app at `data` with `icon`. Bubbles show only when the
  user allows them for the app or the conversation.

## Background work

`kiln::work` (`kiln/work/Work.h`) runs work when its constraints hold, even after the
app's process has gone. It follows WorkManager's model, on top of JobScheduler. Register a
worker at namespace scope, so that a process the system starts only to run a job also has
it:

<!-- prelude: std::string url; -->
```cpp
kiln::work::WorkerRegistration syncWork("sync", [](kiln::work::WorkContext c) -> kiln::rt::Task<kiln::work::Result> {
    try {
        kiln::net::HttpResponse r = co_await kiln::net::Fetch({ .url = c.input.GetString("url").value_or("") });
        co_return r.Ok() ? kiln::work::Result::Success() : kiln::work::Result::Retry();
    } catch (const kiln::net::HttpError&) {
        co_return kiln::work::Result::Retry();
    }
});

void ScheduleSync() {
    kiln::work::EnqueueUniqueWork("sync-notes", kiln::work::ExistingWorkPolicy::Keep,
                                  { .worker = "sync", .input = kiln::work::WorkDataOf({ { "url", url } }),
                                    .constraints = { .requiredNetwork = kiln::work::NetworkType::Connected },
                                    .repeatIntervalMillis = 60 * 60 * 1000 });
}
```

* A work's input and output are `Data`: a small map of typed values (at most 10 KB), with
  WorkManager's byte format. `Result::Success(data)` hands output on; `WorkContext::SetProgress`
  publishes progress while the work runs.
* Works are kept in storage that opens when the user first unlocks the phone. In a component
  that runs before that (`directBootAware`), these functions throw `std::logic_error`.
* `Enqueue` returns a work's id. `EnqueueUniqueWork` names it, and its `ExistingWorkPolicy`
  says what happens when work by that name is unfinished: `Replace` cancels it, `Keep` keeps
  it, `Append` and `AppendOrReplace` run the new work after it, and `Update` changes it in
  place. `UpdateWork` updates a work by id.
* Chains run one-time works in order, each given its parents' outputs merged into its input
  (`inputMerger`: overwriting by default, or `kArrayCreatingInputMerger`):

<!-- prelude: kiln::work::WorkRequest download1, download2, unzip; -->
```cpp
kiln::work::BeginWith({ download1, download2 }).Then(unzip).Enqueue();
```

  A step that fails or is cancelled fails or cancels the steps after it.
* Each work has an id, tags and a state (enqueued, running, succeeded, failed, blocked,
  cancelled). `GetWorkInfoById`, `GetWorkInfosByTag`, `GetWorkInfosForUniqueWork` and
  `GetWorkInfos(WorkQuery)` read them, and each has a `…Flow` that follows changes.
  `CancelWorkById`, `CancelAllWorkByTag`, `CancelUniqueWork` and `CancelAllWork` cancel work.
  Finished work is kept for a day (`keepResultsForAtLeastMillis`), then pruned.
* Works are kept in the app's `kiln_work` database, so they outlive the process. At most 20
  of them are in JobScheduler at once (`SetMaxSchedulerLimit`, up to 50); the others wait for
  a slot in the order they were enqueued. Works with content URI triggers take no slot, and
  there may be at most 8 of them unfinished (`SetContentUriTriggerWorkersLimit`).
* `Result::Retry()` runs the work again after the backoff delay. With exponential backoff
  (the default) the delay doubles each attempt; with linear backoff it grows by the delay
  each time. The default delay is 30 s and the most is 5 hours. `WorkContext::runAttemptCount`
  counts the attempts.
* Periodic work (`repeatIntervalMillis`, at least 15 minutes) runs once per interval, inside
  the `flexMillis` window at the interval's end. A run that fails still runs again next
  period. `nextScheduleTimeOverride` moves the next run.
* `expedited` work runs as soon as it can; out of quota, `outOfQuotaPolicy` runs it as
  ordinary work or drops it. `constraints.contentUriTriggers` runs work when content changes,
  and the worker finds the changed URIs in `WorkContext::triggeredContentUris`.
* A worker runs on the main dispatcher, whether or not an activity is open. When the system
  stops it early, because a constraint stopped holding or its time ran out, the worker's task
  is cancelled, `WorkInfo::stopReason` says why, and the work runs again later.
* Network constraints need `android.permission.ACCESS_NETWORK_STATE`. Jobs survive a reboot
  when the app holds `android.permission.RECEIVE_BOOT_COMPLETED`. A force stop cancels them,
  as does a reboot without that permission; kiln keeps each job and schedules it again when
  the app next starts, at once if it is due.
* On the desktop, work runs in the app's process when it is due, and constraints are
  ignored.

From C, `kiln_work_register_worker` and `kiln_work_enqueue` do the same; a C worker answers
through `kiln_work_complete`. Register C workers in a function marked
`__attribute__((constructor))`. A Rust cdylib registers them in its `JNI_OnLoad`, before it
calls `kiln_jni_onload`.

## Alarms

Work runs when the system finds it convenient. A reminder, a timer or a calendar event has to
run at its time. `kiln::alarm` (`kiln/work/Alarm.h`) sets alarms with AlarmManager, the way
AlarmManagerCompat does. As with workers, register the handler at namespace scope: when the app
isn't running, the system starts a process just for the alarm.

```cpp
#include <kiln/ui/Notifications.h>
#include <kiln/work/Alarm.h>

kiln::alarm::AlarmRegistration reminder("reminder", [](const kiln::alarm::Alarm& a) {
    kiln::ui::Notify({ .id = 7, .channelId = "reminders", .title = "Reminder", .text = a.payload });
});

void RemindAt(std::int64_t atMillis, std::string text) {
    kiln::alarm::Schedule({ .name = "reminder", .triggerAtMillis = atMillis, .payload = std::move(text) });
}
```

* An alarm's time is wall-clock milliseconds since the epoch. Scheduling a name again
  replaces its alarm. `Cancel` removes it and `Pending()` lists those still to go off.
* `kind` picks the AlarmManager call:
  * `ExactWhileIdle` (the default) goes off on time, even when the device is dozing.
  * `Exact` is on time but waits while the device dozes.
  * `AlarmClock` is the user's own alarm, shown in the status bar and on the lock screen.
    `showUri` is the deep link opened from there.
  * `Inexact`, `InexactWhileIdle` and `Window` let the system batch the alarm to save
    battery.
* The exact kinds need `android.permission.SCHEDULE_EXACT_ALARM`, which the user can turn off.
  When it is off, `Schedule` returns false. `CanScheduleExactAlarms()` checks the permission and
  `OpenExactAlarmSettings()` opens the page where the user allows it. Alarm-clock and calendar
  apps may declare `USE_EXACT_ALARM` instead.
* The platform forgets alarms on a reboot. kiln keeps them and sets them again after the
  reboot (with `android.permission.RECEIVE_BOOT_COMPLETED`), and also when exact alarms are
  allowed again. An alarm whose time passed while the device was off goes off as it starts.
  A force stop cancels the app's alarms too; they are set again when the app next starts.
* On the desktop, alarms go off in the app's process, on the main dispatcher's clock.

From C, `kiln_alarm_register_handler` and `kiln_alarm_schedule` do the same. kiln++ has
`kpp::register_alarm_handler` and `kpp::schedule_alarm`; Rust has `kiln::register_alarm_handler`
and `kiln::schedule_alarm`.

## Home-screen widgets

C, kiln++ and Rust have the same widgets: see [Home screen widgets](c-api.md#home-screen-widgets).

`kiln::glance` (`kiln/glance/Glance.h`) builds home-screen widgets in Glance's model. A widget's
content is a tree of `Box`, `Row`, `Column`, `Text`, `Image`, `Button`, `CheckBox`, `Switch`,
progress indicators and `LazyColumn`. kiln draws it as RemoteViews for each size the launcher
shows, and redraws it when the app calls `UpdateAll`:

```cpp
namespace g = kiln::glance;
std::atomic<int> taps{ 0 };

g::WidgetRegistration counter("counter", { .sizeMode = g::SizeMode::Exact, .content = [](const g::WidgetContext& w) {
    const g::ColorProviders& colors = g::GlanceTheme::colors();
    g::Column(g::Padding(g::FillMaxSize(g::Background(g::GlanceModifier{}, colors.widgetBackground)), 12), g::Alignment::Center(), [&] {
        g::Text(std::to_string(taps.load()) + " taps", {}, { .color = colors.onSurface, .fontSize = 18, .fontWeight = g::FontWeight::Bold });
        g::Button("Tap", g::ActionRunCallback("tap"));
        if (w.size.width > 200) g::Button("Open", g::ActionStartActivity("app://counter"));
    });
} });
g::ActionCallbackRegistration tap("tap", [](const g::ActionContext&) { ++taps; });
```

* Register widgets and callbacks at namespace scope. The system starts the app's process to
  draw a widget or run a callback, without an activity, and the registrations must exist
  there.
* Declare each widget with `widgets = ["counter"]` in `kiln.toml`, and give its
  appwidget-provider info in `res/xml/counter_widget.xml` (its size, resize modes and
  category). A Gradle app declares a receiver class extending `dev.kiln.KilnWidgetReceiver`
  instead, with `<meta-data android:name="dev.kiln.widget" android:value="counter" />` and the
  provider info. Its intent filter takes `android.intent.action.LOCALE_CHANGED` and
  `android.intent.action.MY_PACKAGE_REPLACED` as well as
  `APPWIDGET_UPDATE`, so the widget is redrawn in a new language.
* `SizeMode::Single` draws once, at the widget's minimum size from its provider info (the
  resize minimum when it resizes). `Exact` draws for every size the launcher uses, or for a
  portrait and a landscape size when the launcher does not list them. `Responsive` draws for the sizes you list, and the launcher picks among
  them. `WidgetContext::size` is the size being drawn.
* Colours come from `GlanceTheme::colors()`: by default the system's dynamic colours, which the
  launcher resolves for day and night when it draws. `GlanceTheme(colors, content)` sets your
  own `ColorProviders`. `Button`, and later the components, take their default colours from it.
  A `ColorProvider` is a fixed colour, a day and a night colour, or a colour resource by name.
  `Text` is black unless its style sets a colour, as in Glance.
* `ActionRunCallback(key, parameters)` runs a registered callback in the app's process, then
  redraws the widget. `ActionParameters` are typed values: make a key with
  `ActionParameters::Key<int>{ "count" }` and pass `ActionParametersOf({ key.to(3) })`.
  `ActionStartActivity(deepLink, parameters)` opens the app, with the parameters as the
  intent's extras. `ActionSendBroadcast` and `ActionStartService` reach one of your
  receivers or services by class name. A `CheckBox` or `Switch` reports its new state as
  `ToggleableStateKey` in `ActionContext::parameters`.
* `Clickable(modifier, [] { ... })` and `Button(text, [] { ... })` run a lambda of the widget's
  drawing, then redraw the widget. When the process has restarted since the drawing, the content
  runs again first to find the lambda. Give a `key` when the lambda's position in the content
  changes between drawings.
* As in Glance, a clickable element shows a ripple, drawn as an image in front of it, and
  `Background(modifier, image, contentScale, colorFilter)` draws an image behind the element.
  `Semantics(modifier, ...)` sets the content description that accessibility services read. An
  `Image` without one is decorative.
* Each placed widget has its own state: by default Preferences in a file of its own. The content
  reads it with `CurrentState(key)`, and `UpdateAppWidgetState(id, [](MutablePreferences& p) { ... })`
  changes it, followed by `Update(name, id)` to redraw. A `GlanceStateDefinition<T>` keeps a
  typed `DataStore<T>` per widget instead. Set it as `stateDefinition`, or set none for a widget
  without state. The state is read when the session opens and on refresh, and deleted when the
  widget is removed, after `onDelete` runs.
* `provideGlance` loads what the content needs, asynchronously, then returns the content with
  `ProvideContent(...)`. Android runs it once per background widget session. Remembered state,
  effects, and lambda actions live in that session, and changes can publish new content without
  opening the activity. Sessions normally expire 45 seconds after their first published view;
  late actions can extend them. When the screen is off or Android enters idle mode, the session
  has at most five seconds left. Use the widget's datastore
  for values that must survive expiry or process death. With `WidgetUpdateStrategy::Immediate`,
  Android draws and publishes once per update in the current process, without a background worker.
  A lambda action rebuilds its composition, runs the action, and publishes the updated view without
  keeping the composition alive. Application action callbacks may also be
  coroutines (`rt::Task<>(ActionContext)`); the widget refreshes when they finish. When the content
  throws, the widget shows Glance's "Can't show content" view, in the launcher's language,
  unless the widget sets `onCompositionError` or an `errorUiLayout` of its own.
* `glance::UpdateAll(name)` redraws every placed instance after the app's data changes, for
  example from a `kiln::work` job. `Update(name, id)` redraws one, and
  `UpdateIf<State>(name, predicate)` redraws those whose state passes. `GetGlanceIds` lists
  the placed instances and `GetAppWidgetSizes` gives their sizes. `RequestPin(name)` asks the
  launcher to place one. `RequestPinGlanceAppWidget` can also show a drawing of it in the
  launcher's dialog and open the app at a deep link once it is placed.
  `WidgetContext::options` holds the launcher's options for the instance.
* `kiln/glance/GlanceComponents.h` has Glance's Material 3 components: `Scaffold`, `TitleBar`,
  `FilledButton`, `OutlineButton`, `SquareIconButton` and `CircleIconButton`. They take their
  colours from `GlanceTheme`. `CheckBox`, `Switch` and `RadioButton` take `CheckboxDefaults`,
  `SwitchDefaults` and `RadioButtonDefaults` colours. Put a group of radio buttons in a `Row`
  or `Column` with `SelectableGroup`. `AppWidgetBackground` marks the element the launcher
  treats as the widget's background.
* A widget has up to four `LazyColumn`s and four `LazyVerticalGrid`s (`GridCells::Fixed(1..5)`
  or `GridCells::Adaptive(minSize)`). Items without an id of their own get one from Glance's
  reserved range. Taps on items open the activity directly, or go through kiln's invisible
  trampoline activity for callbacks, broadcasts and services, as in Glance.
  `AndroidRemoteViews(layout, containerId, ...)` embeds one of your own layouts, with
  elements inside its container view. Images are app drawables by name, encoded bytes or a
  URI. Sizes, padding and corner radii take dimension resources as well as dp.
* `SetWidgetPreviews(name)` sets the widget picker's generated previews (API 35) from
  `providePreview`, at `previewSizeMode`'s sizes. Taps are left out of previews.

## Device features

Vibration patterns, sensors, location and the biometric prompt, each in `kiln/ui`:

```cpp
#include <kiln/runtime/Flow.h>
#include <kiln/ui/Biometric.h>
#include <kiln/ui/Location.h>
#include <kiln/ui/Sensors.h>
#include <kiln/ui/Vibration.h>

using namespace kiln;

rt::Task<> Unlock(rt::State<bool>& unlocked) {
    ui::Vibrate(ui::VibrationEffect::CreatePredefined(ui::VibrationEffect::EffectClick));
    ui::BiometricResult r = co_await ui::Authenticate({ .title = "Unlock your notes" });
    unlocked.Set(r.succeeded);
}

rt::Task<> TagWithPlace(rt::State<std::string>& place) {
    if (auto here = co_await ui::CurrentLocation())
        place.Set(std::to_string(here->latitude) + ", " + std::to_string(here->longitude));
}

void Tilt() {
    // In content: the accelerometer's latest event, collected while composed.
    auto& tilt = rt::CollectAsState(ui::SensorEvents(ui::SensorType::Accelerometer), ui::SensorEvent{});
    (void)tilt.Get().values[0];
}
```

* **Vibration** (`android.permission.VIBRATE`): `OneShot`, `Waveform` (off and on durations
  with amplitudes, repeating from an index), `CreatePredefined` (click, tick, heavy click) and
  `Compose` (primitives, API 30). `HasAmplitudeControl` tells whether amplitudes are kept.
* **Sensors**: `SensorEvents(type, period)` is a flow of events while collected, and
  `ListenToSensor` a subscription that stops when it goes. Values are `SensorEvent.values`.
* **Location** (`ACCESS_FINE_LOCATION` or `ACCESS_COARSE_LOCATION`, requested at run time with
  `contracts::RequestPermission`): `CurrentLocation()` is a fresh fix, `LastKnownLocation()` an
  immediate but possibly old one, and `LocationUpdates(provider, interval)` a flow of fixes.
  Without the permission they answer nothing.
* **Biometric prompt** (`android.permission.USE_BIOMETRIC`): `Authenticate` shows the system's
  prompt and returns when it closes. `CanAuthenticate()` is `BIOMETRIC_SUCCESS` when the
  prompt can be used, or `BIOMETRIC_ERROR_NONE_ENROLLED` when nothing is enrolled. Allow
  `kDeviceCredential` to accept the device's PIN as well. `GetBiometricStrings` gives the
  system's names for your own buttons and settings. `BiometricPrompt` reports each rejected
  attempt before the outcome, and `CancelAuthentication()` closes it. From API 35 the prompt
  can show a `PromptContentView`: a list of items, or a "more options" button.
* **Keys unlocked by the prompt:** `security::GenerateKey(alias, { .userAuthenticationRequired = true })`
  makes a key in the Android Keystore (`kiln/security/KeyStore.h`). Pass a `CryptoObject` to
  `Authenticate` (`CryptoObject::Encrypt`, `Decrypt`, `Sign`, `MacOf` or `Agree`). Once the user
  authenticates, kiln runs that key's operation on your input, and the result's `crypto` holds
  the output and, for encryption, the IV. Kotlin apps hold the unlocked `Cipher` themselves.
  kiln runs the operation for you, since the unlocked object can't leave the platform. A key
  invalidated by a new enrollment fails with `ERROR_CRYPTO_UNAVAILABLE`.
* **The request API:** `RegisterForAuthenticationResult(callback)` gives a launcher for
  `AuthenticationRequest::BiometricRequest(title, fallbacks, ...)` or `CredentialRequest`.
  Fallbacks are the device credential or options of your own, which come back as
  `CustomFallbackSelected`. A launch waits until the activity is started, as in androidx.

## Sign-in with Credential Manager

`kiln/ui/CredentialManager.h` signs users in with a saved password or passkey and saves new
ones. It works like androidx.credentials' `CredentialManager`, on Android 14 (API 34) and later.
The system shows its own sheet over the activity, and each call returns when the user picks
something or dismisses the sheet:

```cpp
#include <kiln/ui/CredentialManager.h>

using namespace kiln;

rt::Task<> SignIn() {
    try {
        ui::Credential c = co_await ui::GetCredential({
            .credentialOptions = { ui::GetPasswordOption(), ui::GetPublicKeyCredentialOption(R"({"challenge":"...","rpId":"example.com"})") },
        });
        if (c.type == ui::credentials::kTypePasswordCredential) {
            const std::string* id = c.data.GetString(ui::credentials::kBundleKeyId);
            const std::string* password = c.data.GetString(ui::credentials::kBundleKeyPassword);
            (void)id, (void)password;   // sign in with them
        } else {
            // A passkey: send the authentication response JSON to the server.
            (void)c.data.GetString(ui::credentials::kBundleKeyAuthenticationResponseJson);
        }
    } catch (const ui::GetCredentialException& e) {
        if (e.Type() == ui::credentials::kGetTypeNoCredential) { /* show the sign-in form */ }
    }
}

rt::Task<> SavePassword(std::string user, std::string password) {
    co_await ui::CreateCredential(ui::CreatePasswordRequest(user, password));
}
```

* `GetCredential` takes the options in order. The answer is a `Credential` with the type and
  data bundle the provider returned.
* `CreatePasswordRequest` saves a password. `CreatePublicKeyCredentialRequest(requestJson)`
  registers a passkey: requestJson is the server's WebAuthn creation options, and the sheet
  shows its `user.name`. The response's `kBundleKeyRegistrationResponseJson` goes back to the
  server.
* `ClearCredentialState()` on sign-out tells providers to forget the session.
* Failures throw `GetCredentialException`, `CreateCredentialException` or
  `ClearCredentialException`. `Type()` gives the platform's type: the user cancelled, no
  credential, no create options, or unsupported below API 34. Cancelling the task closes the
  sheet.
* To offer saved credentials while the user types into a text field, use the
  `credentialRequest` semantics instead (autofill, API 35).

## Speech

`kiln/speech` reads text aloud with the device's speech engine (`TextToSpeech`) and turns what
the user says into text (`SpeechRecognizer`):

```cpp
#include <kiln/foundation/activity/ActivityResult.h>
#include <kiln/speech/SpeechRecognizer.h>
#include <kiln/speech/TextToSpeech.h>

using namespace kiln;

speech::TextToSpeech& Voice() {
    static speech::TextToSpeech tts;   // binds to the engine once, on first use
    return tts;
}

void ReadAloud(const std::string& text) {
    Voice().Speak(text, { .queue = speech::QueueMode::Flush });
}

void SearchByVoice(rt::State<std::string>& query) {
    static speech::SpeechRecognizer recognizer;
    recognizer.SetListener({
        .onPartialResults = [&query](const speech::RecognitionResult& r) { query.Set(r.Best()); },
        .onResults = [&query](const speech::RecognitionResult& r) { query.Set(r.Best()); },
        .onError = [&query](speech::RecognitionError e) { query.Set(speech::ToString(e)); },
    });
    auto ask = foundation::RememberLauncherForActivityResult<std::string, bool>(
        std::make_shared<foundation::contracts::RequestPermission>(), [](bool granted) {
            if (granted) recognizer.Start({ .language = "en-US" });
        });
    (void)ask;   // ask.Launch("android.permission.RECORD_AUDIO") from a button
}
```

* **Text to speech.** The engine takes a moment to bind. Speech asked for during that time waits
  and is then spoken in order. `Status()` reports the binding, and `SetOnStatusChanged` reports
  when it is done.
  * `Speak` queues text, or with `QueueMode::Flush` interrupts what is playing. `SetListener`
    reports when each utterance starts, finishes, fails, or is stopped, and which words are being
    spoken.
  * `SetSpeechRate`, `SetPitch`, `SetLanguage` (a BCP 47 tag) and `SetVoice` (one of `Voices()`)
    change how later text sounds.
* **Speech to text.** It needs `android.permission.RECORD_AUDIO`, requested at run time.
  * `Start` listens until the user stops speaking. The listener receives partial results while
    they talk, then the final candidates, most likely first.
  * `Stop` ends listening early and still delivers the results; `Cancel` delivers none.
  * `IsAvailable()` tells whether the device has a recognition service at all. With
    `SpeechRecognizer(true)`, recognition happens on the device and works offline where
    supported.
* kiln's manifests already make the speech engines and recognition services visible to the app.
  Android 11 and later hide them otherwise.
* On the desktop there is no engine or service. `Status()` is `Failed`, and `Start` reports
  `NotAvailable`.

From C, `kiln_remember_tts` and `kiln_remember_speech_recognizer` do the same. kiln++ has
`kpp::TextToSpeech` and `kpp::SpeechRecognizer`; Rust has `kiln::remember_text_to_speech` and
`kiln::remember_speech_recognizer`. Voices, options and full results:
[The camera, speaking and listening](c-api.md#the-camera-speaking-and-listening).

## Picture-in-picture and orientation

An activity that declares picture-in-picture can enter it and show less while it is small:

```toml
# kiln.toml
[android]
activity-attributes = 'android:supportsPictureInPicture="true"'
```

```cpp
#include <kiln/material3/Button.h>
#include <kiln/material3/Text.h>
#include <kiln/ui/PictureInPicture.h>

using namespace kiln;
using namespace kiln::material3;

void Player() {
    if (ui::IsInPictureInPictureMode()) {
        Text("Playing");   // the video alone, without controls
        return;
    }
    Button([] { ui::EnterPictureInPictureMode({ .aspectWidth = 16, .aspectHeight = 9 }); }, {}, {}, [] { Text("Picture-in-picture"); });
}
```

* `IsInPictureInPictureMode()` is state: content that reads it recomposes when the window
  enters or leaves picture-in-picture. `GetPictureInPictureUiState()` is state too: `stashed`
  while the user has tucked the window against the screen's edge, and `transitioningToPip` once
  the animation into it starts (Android 15 and later), the time to hide controls.
* `SetPictureInPictureParams` sets the params ahead of time. With `autoEnter` the window
  enters by itself when the user goes home, and `sourceRectHint` (window pixels) is the part
  of the screen the system animates from.
* `actions` are the buttons in the window's menu. Each one has an `id`, a `title`, an `icon`
  and an `onClick` that runs when the user taps it. The icon is a drawable resource name,
  or `"asset:"` followed by a path. `closeAction` replaces the close button (Android 13+).
  `overlayActions` show on the window itself, such as a media app's skip button, and
  `primaryAction` and `primaryOverlayAction` highlight one action. These three need Android
  17 QPR2.

  ```cpp
  bool playing = true;
  ui::SetPictureInPictureParams({
      .aspectWidth = 16, .aspectHeight = 9, .autoEnter = true,
      .actions = { { .id = "play", .title = playing ? "Pause" : "Play",
                     .icon = playing ? "ic_media_pause" : "ic_media_play",
                     .onClick = [] { /* toggle the player */ } } },
  });
  ```
* Android allows aspect ratios from 2.39:1 to 1:2.39; entering with another fails and
  returns false, as it does when the activity does not declare picture-in-picture.
* `ui::SetRequestedOrientation(ui::ScreenOrientation::SensorLandscape)` asks for an
  orientation, as `Activity.setRequestedOrientation` does.
* `ui::IsInMultiWindowMode()` (`kiln/ui/ActivityCallbacks.h`) is state that tells whether the
  app shares the screen (split screen or a free-form window).
* `ui::AddOnTrimMemoryListener` hears when the system asks the app to use less memory, after
  kiln has trimmed its own caches; at `kTrimMemoryBackground` and above the app is in the
  background.

## Activity results and permissions

`RememberLauncherForActivityResult` starts another activity and receives its result,
also after the app was recreated in the meantime. The contracts in
`kiln::foundation::contracts` cover the document picker, the photo picker, the camera,
contacts and permission requests:

```cpp
auto& picked = kiln::rt::RememberSaveableState(std::string("none"));
auto openDocument = RememberLauncherForActivityResult<std::vector<std::string>, contracts::UriResult>(
    std::make_shared<contracts::OpenDocument>(),
    [&picked](const contracts::UriResult& uri) { picked.Set(uri.value_or("cancelled")); });
Button([openDocument] { openDocument.Launch({ "*/*" }); }, {}, {}, [] { Text("Open a document"); });
```

A permission must also be declared in the manifest: `permissions` in the app's
`kiln.toml`, or the Gradle project's manifest. When the user has turned a permission
down before, `ui::ShouldShowRequestPermissionRationale(permission)` (`kiln/ui/ActivityIntent.h`)
is true: explain why the app needs it before asking again.
`ui::CheckSelfPermission(permission)` (`kiln/ui/ActivityResult.h`, ContextCompat's) tells
whether the app holds a permission now, without asking. For example, an app can use it to record
with sound only when it is allowed to.

### Sharing and opening links

`kiln/ui/Share.h` opens the system's share sheet and other apps:

```cpp
#include <kiln/ui/Share.h>

void ShareNote(const std::string& title, const std::string& link) {
    kiln::ui::Share({ .text = link, .subject = title }, "Share the note");
}

void SharePhoto(const std::string& contentUri) {
    kiln::ui::Share({ .streams = { contentUri }, .mimeType = "image/jpeg" });
}
```

* `streams` are `content://` URIs; the app that receives them may read them.
* `emailTo`, `emailCc` and `emailBcc` fill in an email app's recipients. `htmlText` is sent
  alongside its plain text, for apps that keep formatting.
* An app that receives shares (an `ACTION_SEND` intent filter in the `activity` file) reads them
  with `ui::ReadShare(*ui::ActivityIntent())`: the text, HTML, subject, streams and
  recipients, and the sharing app when its intent names it (`callingPackage`).
  `GetApplicationLabel` and `GetApplicationIcon` show that app.
* `ui::OpenUri(url)` opens a link in the browser or the app that handles it.
* `ui::LaunchCustomTab(url, { .toolbarColor = ... })` (`kiln/ui/CustomTabs.h`) opens a page
  in a Custom Tab: the user's browser, inside the app, in the app's colours. The options have
  the rest of Custom Tabs: menu items and an action button (each opens the app at a deep
  link), dark-mode colours, a partial-height or side-sheet tab, start and exit animations, and
  the toolbar's buttons.
* `ui::BindCustomTabsService` (`kiln/ui/CustomTabsClient.h`) connects to the browser.
  `Warmup` starts it early, and a session's `MayLaunchUrl` loads the likely next page ahead of
  time. A tab opened with `.session` reports its navigation to the session's callbacks.
  Declare a `<queries>` entry for `android.support.customtabs.action.CustomTabsService` so
  `GetCustomTabsPackageName` can find the browser.
* Sign-in pages go through an Auth Tab (`kiln/foundation/activity/AuthTab.h`): launch
  `contracts::AuthenticateUser` with `AuthTabRequest::ForScheme(AuthTabIntent({}), url,
  "myapp")`. The browser returns to the app when the page redirects to `myapp://`, and the
  result carries that URI (`AuthResult::resultUri`). A browser without Auth Tab opens a Custom
  Tab instead.
* `ui::StartActivity(intent)` starts any activity without waiting for a result, and
  `ui::CreateChooser(intent, title)` wraps an intent in the system's chooser. An intent's
  extras can hold other intents and lists of URIs.

To share a file of your own, turn its path into a URI with `ui::GetUriForFile`
(`kiln/ui/FileProvider.h`, androidx's FileProvider):

```cpp
#include <kiln/ui/AppDirectories.h>
#include <kiln/ui/FileProvider.h>
#include <kiln/ui/Share.h>

void ShareExport() {
    const std::string path = kiln::ui::CacheDir() + "/exports/notes.pdf";
    kiln::ui::Share({ .streams = { kiln::ui::GetUriForFile(path, "Notes.pdf") }, .mimeType = "application/pdf" });
}
```

Files in `FilesDir`, `CacheDir`, `NoBackupFilesDir` and the app's folders on external storage
can be shared this way; anything else throws `std::invalid_argument`. Only the app you share
with can read the file, and only for that share.

### Reading what was picked

Pickers, shares and other apps hand over `content://` URIs. `kiln/ui/ContentResolver.h`
opens them:

```cpp
#include <kiln/ui/ContentResolver.h>

std::string Describe(const std::string& uri) {
    const auto& resolver = kiln::ui::GetContentResolver();
    const auto info = resolver.Query(uri);   // display name, size, MIME type
    const auto bytes = kiln::ui::ReadContent(uri);
    return info ? info->displayName.value_or("?") + ": " + std::to_string(bytes ? bytes->size() : 0) + " bytes" : "unreadable";
}
```

* `OpenFileDescriptor(uri, mode)` gives a file descriptor to read with `read` or hand to
  a library (an archive or image decoder); the caller closes it. `WriteContent` writes a
  `CreateDocument` result.
* Each call is safe from any thread, so read large files on a background dispatcher.
* `TakePersistableUriPermission` keeps access to an `OpenDocument` result after the app
  restarts.
* On the desktop the same calls take file paths and `file://` URIs.

`kiln/ui/DocumentFile.h` works inside the folder an `OpenDocumentTree` result names, as
androidx's DocumentFile does:

```cpp
#include <kiln/ui/ContentResolver.h>
#include <kiln/ui/DocumentFile.h>

#include <span>

void SaveNote(const std::string& treeUri, std::span<const std::uint8_t> text) {
    auto folder = kiln::ui::DocumentFile::FromTreeUri(treeUri);
    if (!folder || !folder->CanWrite()) return;
    auto existing = folder->FindFile("note.txt");
    auto file = existing ? existing : folder->CreateFile("text/plain", "note");
    if (file) kiln::ui::WriteContent(file->Uri(), text);
}
```

* `ListFiles`, `FindFile`, `CreateFile`, `CreateDirectory`, `RenameTo` and `Delete` act on
  the folder. `Name`, `Type`, `Length`, `LastModified`, `CanRead` and `CanWrite` describe a
  document.
* `CreateFile` lets the provider add the extension for the MIME type: `"note"` as
  `text/plain` becomes `note.txt`.
* `FromSingleUri` wraps one `OpenDocument` result, which has no children. `FromFile` wraps a
  path on the file system.
* Every call asks the provider, which may be a cloud drive: call from a background
  dispatcher.

## Video, camera and other surfaces

### Playing media

From C, kiln++ and Rust, see [Players, pictures and surfaces](c-api.md#players-pictures-from-an-address-and-surfaces).

`media::Player` (`kiln/media/Player.h`) plays audio and video files from assets, files,
`content://` URIs and `http(s)://` URLs, and streams over HLS, DASH, SmoothStreaming and RTSP
(see [Streaming](#streaming)). It decodes on its own thread and plays sound through
AAudio. `VideoSurface` (`kiln/foundation/VideoSurface.h`) shows the video, at the video's
aspect ratio:

```cpp
void Clip() {
    auto& c = *kiln::rt::Composition::Current();
    auto& player = c.RememberNew<kiln::media::Player>({}, {});
    c.LaunchedEffect(kiln::rt::Keys{}, [&player]() -> kiln::rt::Task<> {
        player.SetMediaUri("asset:///intro.mp4");
        player.Play();
        co_return;
    });
    const kiln::media::PlayerState& s = kiln::rt::CollectAsState(player.StateFlow()).Get();
    VideoSurface(FillMax(Modifier{}, Axis::Horizontal), player);
    Text(std::to_string(s.positionMs / 1000) + " s" + (s.state == kiln::media::PlaybackState::Ended ? ", done" : ""));
}
```

* `Play`, `Pause`, `SeekTo`, `SetRepeat` and `SetVolume` control playback. The state reports
  `Buffering`, `Ready` and `Ended`, the position and duration, the video's size and rotation,
  and an `error` when the media cannot be played.
* Video frames are timed against the audio clock, as media3's ExoPlayer times them: a frame
  more than 30 ms late is dropped. Without sound, or without an audio output, the video keeps
  its own time.
* Remember the player above its `VideoSurface`, so it outlives the surface.

### Playlists, speed and tracks

The player holds a playlist of `media::MediaItem`s, as media3's ExoPlayer does:

```cpp
void Episodes(kiln::media::Player& player) {
    kiln::media::MediaItem intro = kiln::media::MediaItem::FromUri("asset:///intro.mp4");
    intro.mediaMetadata.title = "Intro";
    kiln::media::MediaItem part = kiln::media::MediaItem::FromUri("https://example.com/episode.mp4");
    part.clippingConfiguration.startPositionMs = 30'000;   // skip the recap
    player.SetMediaItems({ intro, part });
    player.SetRepeatMode(kiln::media::RepeatMode::All);
    player.Prepare();
    player.Play();
}
```

* **The playlist.** `AddMediaItems`, `MoveMediaItems`, `RemoveMediaItems` and
  `ReplaceMediaItems` change it while it plays. `SeekToNext`, `SeekToPrevious` (to the start
  of the item after its first 3 s), `SeekBack` and `SeekForward` move through it.
  `SetShuffleModeEnabled` shuffles the order. The state has the current index, the item count,
  and whether there is a next or previous item. `PlayerListener::onMediaItemTransition` says
  why the item changed.
* **Speed.** `SetPlaybackSpeed(1.5f)` plays faster, keeping the pitch. The sound is
  time-stretched with media3's Sonic, as ExoPlayer does.
* **Tracks.** `PlayerState::tracks` lists the item's audio, video and text tracks, and which
  ones play. `SetTrackSelectionParameters` sets preferred audio and text languages, roles and
  labels, or turns a type off. Without preferences, a video with several audio languages plays
  its default track, then the device's language. An override picks one track:
  `params.SetOverrideForType({ .type = TrackType::Audio, .groupId = group.id, .trackIndices = { 0 } })`.
* **Errors.** `playerError` carries ExoPlayer's error codes (`PlaybackException`), for example
  `IoNetworkConnectionFailed` or `DecoderInitFailed`.
* **Staying awake.** While it plays, the player holds a partial wake lock (`WakeMode::Local`,
  as ExoPlayer does), so sound keeps going with the screen off. Declare
  `android.permission.WAKE_LOCK`. `WakeMode::Network` also holds Wi-Fi for streams.
* **Stuck playback.** Playback that makes no progress (10 s playing without moving, 10 min
  buffering) fails with `PlaybackException::Timeout` instead of hanging.
  `SetStuckDetectionTimeoutsMs` changes the limits.
* **Device volume.** With `SetDeviceVolumeControlEnabled(true)` the player reads and changes
  the device's volume for its stream (`deviceVolume`, `SetDeviceVolume`,
  `IncreaseDeviceVolume`, `SetDeviceMuted`).

### Subtitles

Give an item its subtitle files, WebVTT, SubRip, SubStation Alpha (`.ssa`, `.ass`) or TTML
(`.ttml`, `.dfxp`, `application/ttml+xml`), from the same kinds of URI as the media.
`VideoSurface` draws them over the video:

```cpp
kiln::media::MediaItem WithSubtitles() {
    kiln::media::MediaItem item = kiln::media::MediaItem::FromUri("asset:///film.mp4");
    item.subtitleConfigurations = {
        { .uri = "asset:///film.en.vtt", .mimeType = "text/vtt", .language = "en", .selectionFlags = kiln::media::kSelectionFlagDefault },
        { .uri = "asset:///film.de.srt", .mimeType = "application/x-subrip", .language = "de" },
    };
    return item;
}
```

* **Which one shows.** The player picks as ExoPlayer does: an app's preferred text language,
  else a track flagged default. A forced track shows in the language of the playing audio.
  When the user has turned captions on in the system settings, their language wins.
  `SetTrackTypeDisabled(TrackType::Text, true)` turns subtitles off.
* **How they look.** Cues are placed, styled and sized as the file says: WebVTT positions,
  alignment, `<b>`, `<i>`, `<u>`, colour classes and `STYLE` blocks, SubRip's HTML and
  `{\an}` tags, and SubStation Alpha's styles (colours, size, bold, italic, underline,
  strikeout, boxes), layers and `{\an}`, `{\pos}` and `{\move}` overrides. TTML supports
  regions, styles and images. Text uses the system caption style and scale. The default
  Canvas output repositions vertical cues for horizontal drawing, as in Media3. On Android,
  `SubtitleOutput::Web` displays vertical text, ruby, emphasis and text-combine upright;
  bitmap cues still use Canvas. Pass the same output option to `Subtitles`
  (`kiln/foundation/Subtitles.h`) to use it over your own content.
* **Your own drawing.** `PlayerState::currentCues` and `PlayerListener::onCues` give text or
  bitmap cues. Text uses `AnnotatedString`; bitmap cues carry an `ImageBitmap`.
* **Embedded timed text.** On Android, MP4 tx3g tracks are selectable under `tracks`. A new
  sample replaces the previous cues; an empty sample clears them. MP4 and QuickTime files,
  including fragmented MP4, also expose separate CEA-608 (`c608`) tracks. Matroska files
  expose embedded SubRip, SSA/ASS, WebVTT, PGS, VobSub and DVB tracks. Standalone MPEG-TS
  files expose the caption services declared in their PMT. These tracks work from local
  files, app assets, and HTTP. Without byte ranges, seeking may replay earlier data.

```cpp
void RichCaptions(const kiln::ui::Modifier& modifier, kiln::media::Player& player) {
    kiln::foundation::VideoSurface(modifier, player, {
        .subtitles = { .output = kiln::foundation::SubtitleOutput::Web },
    });
}
```

### Streaming

The player streams the way media3's ExoPlayer does. It recognises the format from the URI:
`.m3u8` for HLS, `.mpd` for DASH, `.ism` or `/Manifest` for SmoothStreaming, and `rtsp://`
for RTSP. When the URI has no extension, give the item a `mimeType`, such as
`application/x-mpegURL`, `application/dash+xml`, `application/vnd.ms-sstr+xml` or
`application/x-rtsp`.

```cpp
void Live(kiln::media::Player& player) {
    kiln::media::MediaItem item = kiln::media::MediaItem::FromUri("https://example.com/live/master.m3u8");
    item.liveConfiguration.targetOffsetMs = 8'000;   // stay 8 s behind the live edge
    player.SetMediaItem(item);
    kiln::media::TrackSelectionParameters params = player.GetTrackSelectionParameters();
    params.SetMaxVideoSizeSd();   // at most 1279 x 719
    player.SetTrackSelectionParameters(params);
    player.Prepare();
    player.Play();
}
```

* **Adapting.** HLS, DASH and SmoothStreaming switch between a stream's video qualities as the
  measured bandwidth changes, the way ExoPlayer's AdaptiveTrackSelection does. Qualities larger
  than the viewport are skipped, and so are qualities over the limits in
  `TrackSelectionParameters`: `SetMaxVideoSize`, `maxVideoBitrate` and `SetViewportSize`.
  A stream's audio languages and subtitles appear in `tracks` and are chosen like a file's.
  Subtitle renditions can carry standalone WebVTT, standalone DASH TTML, or WebVTT and TTML
  in fragmented MP4.
* **Starting quickly.** MP4 segments play while they download, so playback starts once a few
  seconds are in, not after whole segments, and a broken connection goes on from the last byte.
  Segments encrypted as a whole (HLS AES-128), MPEG-TS, WebM and MP4 with CEA-608 tracks are
  loaded one whole segment at a time.
* **Closed captions.** HLS `CLOSED-CAPTIONS` renditions and DASH CEA accessibility descriptors
  expose their CEA-608/708 services as text tracks. Captions come from the selected video's
  H.264/H.265 SEI messages or MPEG-2 user data, even without a video surface. When HLS must read
  the first TS segment to discover its tracks, it uses the PMT's caption services, or defaults
  to CC1 if the PMT doesn't list any. `CLOSED-CAPTIONS=NONE` suppresses TS service discovery.
  HLS also exposes separate fragmented-MP4 `c608` tracks when it prepares by opening the
  media segments rather than just reading the playlist. HLS can keep captions active with
  video disabled. DASH in-band captions need their parent video track selected, as in Media3.
* **Live streams.** `IsCurrentMediaItemLive()` and `IsCurrentMediaItemDynamic()` say whether the
  stream is live and whether its window moves. Playback starts behind the live edge by the
  target offset. That offset comes from `liveConfiguration`, else from the stream (an HLS hold
  back, or a DASH service description), else from the player's default. To hold the offset,
  the player speeds up or slows down slightly, within `minPlaybackSpeed` and
  `maxPlaybackSpeed`. `CurrentLiveOffsetMs()` reports how far behind the edge playback is, and
  `SeekToDefaultPosition()` goes back to the edge. Falling out of the window fails with
  `PlaybackException::BehindLiveWindow`.
* **RTSP.** The player sets up the session, then receives RTP over UDP. If no packets arrive,
  or the server refuses UDP, it switches to TCP. An `rtspt://` URI uses TCP from the start. For
  a server that asks for credentials, put them in the URI (`rtsp://user:password@host/path`);
  both Basic and Digest authentication work. Supported codecs: H.263, H.264, H.265, MPEG-4
  video, VP8, VP9, AAC, AC-3, AMR, Opus, PCM, A-law and µ-law. Seeking works when the server
  supports it.
* Protected fragmented MP4, including DASH and HLS, can play with a compatible Android DRM
  scheme. Set `MediaItem::drmConfiguration` to the scheme UUID and the app's license URL
  and headers. Android passes its stock MediaCrypto binding and the extractor's encrypted
  subsample metadata to the decoder. A protected track can start with clear samples (a clear
  lead). One license serves every key the item uses, as in ExoPlayer; with ClearKey, the player
  requests a new license when a period or piece changes keys. An Android key-required event for the
  active streaming session renews its license without blocking playback that still has usable
  keys. Replacing the item or rotating to new protection cancels obsolete renewal requests.
  Set C++ `DrmConfiguration::multiSession` for streaming tracks that need simultaneous sessions.
  Kiln matches stock license initialization data and uses separate sessions for distinct protection;
  a changed session drains the prior decoder before binding a new one. An unused streaming
  session can be reused for matching protection for five minutes without keeping a decoder.
  If Android runs out of sessions, Kiln releases inactive peers and retries once. Offline playback keeps
  using only its configured key set. C exposes per-item `KILN_DRM_MULTI_SESSION` flags through
  the `*_media_items_with_drm_flags` functions; kiln++ uses `setMediaItemsWithDrmFlags` and
  `addMediaItemsWithDrmFlags`. Rust uses the `*_media_items_with_drm_sessions` methods with a
  Boolean choice per item. Existing playlists still use the default shared session.
  A change between clear and protected adaptive formats drains the old decoder and configures
  a new one for the next format. The last DRM session can stay open across a clear section for
  up to five minutes and be reused if the licensed format and protection match. When Android DRM
  requires secure video decoding, use `VideoSurfaceOptions::protectedPlayback` or the
  `kiln_protected_video_surface` binding (`protected_video_surface` in kiln++,
  `video_surface(player).protected()` in Rust). Kiln
  negotiates a stock secure decoder and presents it on a dedicated Android secure `SurfaceView`,
  outside Kiln's renderer. An ordinary surface is rejected; there is no clear-decoder fallback.
  Secure-required audio, missing licenses, or missing crypto metadata stop playback. Encrypted
  samples are submitted only with the DRM session's MediaCrypto binding. In C and kiln++,
  use a `kiln_media_item_with_drm` playlist; the older `kiln_media_item` layout is unchanged.
  In Rust, set `MediaItem::drm` before adding the item to the playlist. The C++ media API
  can also restore an app-owned Android offline license by supplying its opaque platform
  ID in `DrmConfiguration::offlineLicenseKeySetId`. This requires a DRM plugin that retains
  the license across `MediaDrm` instances. An invalid or expired offline license does not
  fall back to a streaming request. When a restored Widevine license is at or below 60 seconds
  remaining (or its duration cannot be determined), playback requests an offline renewal using
  that open session. A key-required event rechecks that threshold and renews on the same session
  without blocking playback while the installed keys are still usable. The app can separately
  renew and save an updated ID for future loads.
  In C or kiln++, initialize
  `kiln_media_offline_drm_configuration` and point the playlist item's `drm` at its `base`;
  the playlist copies the supplied key-set bytes. In Rust, use `set_media_items_with_offline_keys`
  or `add_media_items_with_offline_keys` with one optional key-set ID per item.
  To manage licenses separately from playback, use `OfflineDrmLicenses` in
  `<kiln/media/OfflineDrmLicenses.h>`. On a worker, acquire a key-set ID from licensed
  initialization data, then pass that ID to `Query`, `Renew`, or `Release`. The app owns
  the ID and should save a replacement only after renewal succeeds. Query returns
  Widevine durations only if the plugin reports them; non-Widevine durations are absent.
  These operations are serialized per license manager and accept a cancellable `net::HttpCall`.
  Support for renewal, release and persistence depends on the stock DRM plugin and server.
  In C, create the manager with `kiln_offline_drm_create` and execute a request with
  `kiln_offline_drm_execute` on a worker. The synchronous callback borrows its result until
  it returns. Use a separate `kiln_offline_drm_call` for each cancellable operation. Rust
  exposes `OfflineDrmLicenses` and `OfflineDrmCall`; errors, status and IDs are owned values.

### Audio focus and media controls

A music or podcast app should behave like other media apps: pause when another app starts
playing, wait out a call, duck under a navigation prompt, and pause when the headphones are
unplugged. It should also show its controls in the notification shade and on the lock screen,
and keep playing with the app in the background. The player and `media::MediaSession`
(`kiln/media/MediaSession.h`) do this as media3's ExoPlayer and MediaSessionService do:

<!-- prelude: void NextTrack(); -->
```cpp
// At process scope, so playback outlives the activity; made on first use (on the main thread,
// after kiln has installed the platform's engine).
kiln::media::Player& Music() {
    static kiln::media::Player player;
    return player;
}
kiln::media::MediaSession& Session() {
    static kiln::media::MediaSession session(Music(), { .onSkipToNext = [] { NextTrack(); } });
    return session;
}

void StartPlaying() {
    auto& player = Music();
    auto& session = Session();
    player.SetAudioAttributes({ .usage = kiln::media::AudioUsage::Media, .contentType = kiln::media::AudioContentType::Music }, true);
    player.SetHandleAudioBecomingNoisy(true);
    session.SetMetadata({ .title = "Song", .artist = "Band", .artworkUri = "asset:///cover.jpg" });
    player.SetMediaUri("asset:///song.mp3");
    player.Play();
}
```

* **Audio focus.** With focus handling on, the player asks for focus before it plays.
  - Another app taking focus pauses it, and `playWhenReady` turns false.
  - A call suppresses it until focus comes back (`suppression` is `TransientAudioFocusLoss`).
  - A notification ducks it to a fifth of its volume. Speech content pauses instead.
* **Headphones.** `SetHandleAudioBecomingNoisy(true)` pauses when the sound would move to the
  speaker.
* **The session.** It shows the title, artist and artwork in the system's media controls, with
  play/pause and the skip buttons you give callbacks for. Headset, Bluetooth and lock-screen
  buttons reach the player.
* **Background playback.** While the user listens, and for ten minutes after a pause, a media
  foreground service keeps the app running. Declare `android.permission.FOREGROUND_SERVICE`
  and `android.permission.FOREGROUND_SERVICE_MEDIA_PLAYBACK` in `permissions`. A player
  remembered in content stops when its screen goes, so keep it at process scope to play on.

#### Extra buttons, the queue and requests from other devices

`SetMediaButtonPreferences` adds buttons to the media controls, as media3's
`setMediaButtonPreferences` does. A button runs either a custom action, which your
`onCustomCommand` receives, or a player command:

<!-- prelude: kiln::media::MediaSession& Session(); bool liked = false; -->
```cpp
using B = kiln::media::CommandButton;
Session().SetMediaButtonPreferences({
    { .icon = liked ? B::HeartFilled : B::HeartUnfilled, .displayName = "Like", .customAction = "like",
      .slots = { B::kSlotOverflow } },
    { .icon = B::ShuffleOff, .displayName = "Shuffle", .playerCommand = kiln::media::PlayerCommand::SetShuffleMode,
      .slots = { B::kSlotOverflow } },
});
```

* **Placement.** `slots` lists where a button may go, in order of preference. Without slots, the
  icon or command decides: play/pause goes in the centre, skip back and rewind go back, skip
  forward and fast forward go forward, and everything else goes in the overflow. A button in the
  back or forward slot replaces the previous or next button.
* **Icons.** The icons are media3's own drawables. Set `iconResource` to use a drawable of your
  app's instead.
* **The collapsed notification.** It shows the back, centre and forward buttons. Set
  `compactViewIndex` to choose its buttons yourself.
* **The queue.** Controllers (Android Auto, Wear, Bluetooth) see the playlist. Each item's title
  is its `displayTitle`, or else its title, artist and album. The queue's title is the playlist
  metadata's title.
* **Ratings.** The current item's `userRating` sets the rating kind the session offers, and
  `onSetRating` receives the ratings controllers send.
* **Requests from other devices.** An assistant or a car may ask to play something by media id,
  URI or search. `onAddMediaItems` turns the request into playable items, and the session plays
  them. Without the callback, requests are refused, as in media3.
* **Extras.** `SetSessionExtras` sets the session's extras.

### Camera

From C, kiln++ and Rust, see [The camera, speaking and listening](c-api.md#the-camera-speaking-and-listening).

`CameraPreview` shows a camera's live picture, upright on the display. Ask for
`android.permission.CAMERA` first (`contracts::RequestPermission`):

<!-- prelude: std::function<void(std::string)> showError; -->
```cpp
if (auto back = kiln::media::FindCamera(kiln::media::LensFacing::Back))
    CameraPreview(FillMax(Modifier{}, Axis::Horizontal), back->id, [&](std::string error) { showError(error); });
```

`FindCamera()` without a direction finds any camera. `media::Cameras()` lists the cameras with their facing, sensor orientation, sizes, flash, zoom
range and exposure range. The preview is 4:3 within 1080p, as in CameraX, and a front camera's
preview is mirrored. `kiln/media/CameraExtensions.h` queries vendor extension capabilities by
camera ID, including declared output sizes and optional controls. The query reports no effects
when the device does not expose them (including before Android 13, as in the pinned CameraX).
Set `CameraOptions::extensionMode` to use an available effect such as `ExtensionMode::Hdr`.
The extension session accepts preview and JPEG capture, not frame analysis. With `videoCapture`,
the recorder uses the processed preview feed, even when no preview is displayed. Extension video
is SDR; Ultra HDR JPEG/R is a separate still format. The session needs a declared processed
preview and compatible still output for video, and the recording ends with the session. If the
camera rejects the mode or output combination, it reports `CameraState::Error::StreamConfig`
instead of silently switching to the regular camera. On supported devices, use
`SetExtensionStrength(0..100)` and observe the reported `extensionStrength` and
`currentExtensionMode` in `StateFlow()`. `EstimatedCaptureLatencyRange(id, mode)` asks the
camera for a static latency range at its largest supported JPEG size. An active still-capture session can also report
`GetRealtimeCaptureLatencyEstimate()`, with separate capture and processing times for the
current scene. Missing components are not zero, and `TotalMs()` requires both estimates.
C apps can use `kiln_remember_camera_with_options`, as can kiln++ with its options constructor
and Rust with `remember_camera_with_options`. These options can select an extension, JPEG/R,
and auto-rotation. Changing the selected mode replaces the session instead of changing a live
Camera2 extension. The binding's extension-state and latency queries report missing values
separately from zero. `kiln_camera_query_extension_capabilities` returns the selected mode's
sizes, controls and optional features. `kiln_camera_take_picture_with_events` can deliver an
in-memory JPEG instead of saving a file, plus any start, progress or provisional bitmap events.
To request the provisional bitmap in C, set `KILN_CAMERA_STILL_POSTVIEW` in `still_options`.
`TakePictureWithCallbacks` reports when an ordinary Camera2 or extension shot begins. Only
extensions with vendor support report processing progress before the final JPEG or save result. Set
`ImageCaptureOptions::postviewEnabled` to request an early bitmap from a supported extension;
`onPostviewBitmapAvailable` receives it when available, before the final result. A missing
postview does not prevent JPEG capture. Extension zoom, torch, exposure compensation and
metering depend on the selected mode's declared request keys, not on the regular camera's
controls. An extension pairs preview and still outputs even if the app requests only one of
them. When no preview is displayed, a hidden target supplies the repeating stream; the internal
still target is not available to `TakePicture` unless still capture is enabled. Controls are
confirmed by actual capture results, and metering ignores unsupported planes when the action
contains supported ones.

`CameraOptions::previewStabilizationEnabled` requests matched preview and recording
stabilization on a supporting Camera2 device. `VideoCaptureOptions::stabilizationEnabled`
requests video stabilization without requiring the preview to match. Either explicit `false`
wins; otherwise preview wins when both are enabled. Check `CameraInfo` for the separate
capabilities. `CameraState::stabilization` reports the mode received from the camera;
a supported camera can still report off for a particular output combination.
`QueryCameraSessionSupport` in `<kiln/media/CameraSessionQuery.h>` asks Android 15+ Camera2
about the exact proposed set of output descriptors (consumer, size, physical route, profile
and stream use case) plus optional stabilization and FPS. It does not open a camera or allocate
surfaces. `Unknown` means the answer is unavailable, not that the combination was rejected.
A positive result says nothing about encoder availability, motion compensation, HDR display,
or vendor extension support.
When ordinary analysis shares a non-recording session with Kiln’s embedded preview or still capture, a rejected target size
can fall back to a different Camera2-reported supported size without dropping any use case.
Kiln leaves the fixed preview and still sizes alone. If the query is unavailable or finds no
supported alternative, normal session configuration decides whether the original set can run.
In C, query preview and video capabilities with `kiln_camera_supports_stabilization`, set
`kiln_camera_session_features` with `kiln_remember_configured_camera`, and observe the result
with `kiln_camera_get_stabilization`. Use `KILN_CAMERA_FEATURE_DISABLED` for explicit OFF,
not `KILN_CAMERA_FEATURE_DEFAULT`. The same features can override analysis pixel correction
when analysis is bound. kiln++ provides `Camera::configured`, `supportsStabilization` and
`stabilization`; Rust provides `remember_configured_camera`, `CameraSessionFeatures`,
`camera_supports_stabilization` and `Camera::stabilization`. Existing option and state layouts
are unchanged.

On Android 15+, `CameraInfo::lowLightBoostAvailable` reports whether the selected Camera2
session can request brightness-priority AE. `Camera::EnableLowLightBoost` requests this mode;
`CameraState::lowLightBoost` distinguishes off, enabled but inactive, and active from capture
results. Torch and low-light boost are mutually exclusive; the last enabled setting wins.
A flash capture can temporarily suspend boost and then restore it without changing the selection.
A camera or stream combination that refuses the request is not treated as active. Constrained
high-speed and vendor extension sessions do not expose this control. In C, use
`kiln_camera_get_low_light_boost` and `kiln_camera_enable_low_light_boost`; kiln++ uses
`lowLightBoost`/`enableLowLightBoost`, and Rust uses `low_light_boost`/`enable_low_light_boost`.

`CameraInfo::IntrinsicZoomRatio()` and `PhysicalCameraInfo::IntrinsicZoomRatio()` compare the
lens's field of view to the default camera of the same facing. `ZoomState::activeIntrinsicZoomRatio`
updates when Camera2 reports a switch to another physical lens; it is independent of requested
zoom. Both fall back to 1 when the required metadata is unavailable. The C functions
`kiln_camera_get_intrinsic_zoom_ratio` and `kiln_camera_get_active_intrinsic_zoom_ratio` expose
these separately from the existing zoom fields.

On API 36 and newer, `CameraInfo::nightModeIndicatorAvailable` reports whether the camera
advertises the night recommendation key. Read `CameraState::nightModeIndicator` from the state
flow: `Unknown`, `NotRecommended`, or `Recommended`. Missing metadata leaves the last result
intact; detaching the repeating outputs or closing the camera clears it. This indicates when the
Night extension may help, not whether that extension or low-light boost is active. The C API
exposes `kiln_camera_supports_night_mode_indicator` and `kiln_camera_get_night_mode_indicator`;
kiln++ and Rust expose the same query and live state.

`media::MustPlayShutterSound()` (`kiln_camera_must_play_shutter_sound` in C) queries Android's
device-wide shutter-sound requirement without opening a camera or playing a sound. The app is
responsible for honoring that policy.

`ImageCaptureResult::flashState` and `ImageFrame::flashState` describe the actual exposure:
`Fired`, `Unavailable`, `NotFired`, or `Unknown` if the result did not report it. This is not
inferred from `FlashMode` or the torch. Analysis matches the exact sensor timestamp, including on
a routed physical lens. The additive C entry points `kiln_camera_take_picture_with_metadata` and
`kiln_camera_set_analyzer_with_metadata` retain the original borrowed payload layouts. Rust exposes
`take_picture_with_metadata` and `AnalysisFrame::flash_state()`.
The bindings leave `kiln_camera_state` unchanged.

`CameraOptions::effects` change the camera's pictures before they are shown, recorded or saved.
To draw over them, use `OverlayEffect` from `<kiln/media/OverlayEffect.h>`:

```cpp
using enum kiln::media::CameraEffectTargets;
kiln::ui::Owner& owner = *kiln::rt::Composition::Current()->Read(kiln::ui::LocalOwner);   // the window
kiln::media::CameraOptions options;
kiln::media::OverlayEffect stamp(Preview | VideoCapture, 0, owner);
stamp.SetOnDraw([](kiln::media::OverlayFrame& frame) {
    frame.DrawOverlay([](kiln::ui::DrawScope& d) { d.DrawRect(kiln::ui::Color(0xFFFF0000u), { 20, 20 }, { 200, 60 }); });
    return true;   // false drops the frame
});
options.effects = { stamp.Effect() };
```

The drawing is in the frame's own pixels, as the sensor sees it: `RotationDegrees` says how far it is turned
for display, and `SensorToBufferTransform` maps positions found by an analysis. An overlay stays
until the next one, so draw again only when it changes. With a queue depth above 0, frames wait for
`DrawFrame(timestamp)`, which puts the overlay on the very frame that was analyzed. Close the
camera before destroying the effect.

For your own GPU processing, put a `SurfaceProcessor` in a `CameraEffect`: it gives the camera a
surface and draws each frame into the one it receives. It can cover the preview, recordings, or
both, and photos along with the preview; those are then taken from the preview's frames, at the
preview's size. An `ImageProcessor` changes full-size JPEG photos in the background and keeps their
EXIF data. Two effects can't cover the same output, and an effect on photos needs ordinary JPEG capture.
A preview-only effect can also process the preview of a constrained high-speed session, or the
SDR companion of an HDR recording. It does not process the recorded stream. Ordinary SDR feature
groups can query preview and video effects if the effect declares `inputIsSurfaceTexture` (as `OverlayEffect`
does). A shared effect replaces preview and video with a single stream at the resolved recording size;
separate effects are queried as separate processor inputs. A `ConcurrentCameraComposition`
can apply effects to its composed preview and recording via `ConcurrentCompositionOptions::effects`.
Each target processes its own upright output, so a preview-only effect never appears in the recording.
A constrained recording keeps its direct codec input. Custom HDR recording effects must declare a
`SurfaceTexture` input and opt in via `SupportsDynamicRange`. Kiln passes the selected HDR range and
Camera2 profile and connects the shader's output directly to MediaCodec, without an SDR copy.
The processor must preserve the transfer function, ten-bit precision, sensor orientation and timestamps.
`OverlayEffect` is SDR-only. In a grouped HLG session, a separate preview effect can opt in to
HLG10 with a real `SurfaceTexture` input. It receives the camera input size, upright `outputSize`,
`outputRotationDegrees`, and `outputMirrored`. Render directly into the supplied display surface
using a ten-bit HLG output; Camera2 does not transform the processor's copied pixels. Kiln retains
the effect input until all retiring Camera2 sessions release it. For an effect shared by the HLG
preview and recording, implement `SharedSurfaceProcessor::OpenShared`. Kiln negotiates one HLG
camera input at the recording size. Its session receives separate display and encoder outputs with
independent transforms and lifetimes; stopping a recording or rotating the viewfinder does not
replace the camera input.

On supported devices, a regular session with only the embedded PRIVATE preview can assign the
Camera2 `PREVIEW_VIDEO_STILL` stream role. For a preview-sized stream on a Samsung camera that
declares low-light boost, it prefers the advertised `PREVIEW` role. If Android rejects a role,
Kiln retries the same surface with the default role. When an embedded PRIVATE preview and YUV
analysis are both within the preview-size bound, Kiln assigns `PREVIEW` to both if advertised.
A rejection retries the same outputs with default roles; detaching preview keeps analysis running.
An ordinary JPEG session without analysis or video can assign `STILL_CAPTURE` to the JPEG
reader and `PREVIEW` to its embedded preview if the roles are advertised. YUV analysis
within the preview-size bound can join this combination with `PREVIEW` on the YUV reader.
Without the embedded preview, JPEG alone keeps `STILL_CAPTURE`, YUV alone can use
`PREVIEW_VIDEO_STILL` within the 1440p bound, and JPEG plus YUV keeps both outputs with
`DEFAULT`. The JPEG still completes only after matching its exposure timestamp to the
capture result. JPEG/R, screen flash, other combinations, and
caller-supplied preview surfaces do not receive roles from this path. Ordinary embedded
Preview with VideoCapture can assign `PREVIEW` and `VIDEO_RECORD` to the real surfaces,
including for persistent recording. An eligible encoder alone can use `VIDEO_RECORD`.
Without analysis, an ordinary JPEG output can also use `STILL_CAPTURE` when both the JPEG
and encoder fit the recording-size bound. Detaching a persistent recorder leaves preview
and JPEG active. Without preview, the encoder and JPEG stay bound with `DEFAULT`.
A still during recording uses Camera2's video snapshot template on non-legacy
devices, with the pinned still-capture intent override on affected devices. Ordinary and
HDR recording requests use preview intent instead of video-record intent on the affected
devices. Independently, some devices need a buffer copy for ordinary SDR recording. In the
regular Camera2 path (video, optional preview and ordinary JPEG), the camera then targets a
`SurfaceTexture` and EGL forwards the frames and sensor timestamps to the encoder. This
workaround does not require stream roles and is not used for constrained high speed.
On Samsung devices, the default preview prefers 16:9 when bound with ten-bit HDR video.
When a repeating preview stream has a different aspect ratio from the video, the camera
writes to a `SurfaceTexture` instead of the encoder. A separate ES 3 YUV shader and ten-bit
EGL target forward those frames to the recorder. Video by itself, or with a matching preview,
does not need this workaround. If a mismatched preview attaches while recording directly,
Kiln waits for Camera2 to release the codec surface before switching it to EGL.
`CameraSessionStreamKind::Recorder` describes the device-dependent recording target;
`Encoder` always describes a direct MediaCodec input. Kiln checks the real camera surfaces
before replacement; a rejected recording preserves or restores the prior outputs.

For ordinary Camera2 sessions, `CameraOptions::targetFrameRate` selects an exact
`(minimum, maximum)` pair from `CameraInfo::targetFrameRateRanges`. The range is submitted in
session parameters and capture requests, and is included when querying resolution alternatives.
An explicit upper bound above 30 disables low-light boost. The range is an AE request, not a
measured frame rate or an alternative to constrained high-speed recording.

C++ `CameraOptions::featureGroup` resolves required and ordered preferred ordinary features
before opening the camera. It uses an exact Camera2 query for the embedded viewfinder and
bound outputs; contradictory required features or missing support refuse the group. Preferred
features are tried in order, including combinations with lower-priority alternatives. This
path accepts ordinary AE ranges, stabilization modes, explicit recording qualities, and JPEG
or JPEG/R. It requires a query-capable logical camera and nonpersistent recording. By default
the group includes the embedded preview. Each preference must be unique and must not also
be required. Distinct preferences of the same type are alternatives. Supply AE range, stabilization, recording quality and
still format through the group; leave the corresponding camera and use-case options at their
defaults.
It does not negotiate extensions, RAW, physical routing or constrained high speed.

For VideoCapture without a viewfinder, set `OrdinaryCameraFeatureGroup::videoOnly = true`
and bind only `videoCapture`. Video-only groups use a fixed 30 fps when no rate is selected.
`CameraGroupDynamicRange::Hlg10` requires a compatible
hardware encoder and a positive query for the exact HLG10 output, including the selected
size, stabilization and frame-rate range. A preferred HLG10 feature can fall back to SDR;
a required one cannot.

Grouped HLG10 also covers a preview, alone or with `videoCapture`. It applies to every bound
stream, so an SDR viewfinder never stands in for it. The group needs API 33, a display that
advertises HLG and a positive query for the exact outputs. Only a bound `videoCapture` needs
a hardware HLG10 encoder. `CameraPreview` then mounts an Android `SurfaceView` that the
camera writes to directly, because Kiln's sampled UI textures are eight-bit. The picture is
center-cropped and tap-to-focus accounts for the crop. Your own preview surface, still
capture and image analysis cannot join the group. If the display stops supporting HLG the
camera closes with `StreamConfig`.

C and kiln++ can supply the same constraints with `kiln_camera_session_constraints` (initialized
with `kiln_camera_session_constraints_init`); existing option structures keep their layouts.
Use `kiln_remember_video_camera_with_constraints` or kiln++ `Camera::videoOnly` for a
video-only group. The `KILN_CAMERA_GROUP_HLG10` entry takes zero for both numeric fields.
Rust provides `remember_camera_with_constraints`, `remember_video_camera_with_constraints`,
`CameraGroupFeature::Hlg10` and `camera_frame_rate_ranges`.

For front-camera screen flash in the C++ media API, select `FlashMode::Screen` and provide
`ImageCaptureOptions::screenFlash` (or set it with `Camera::SetScreenFlash` before selecting that
mode). `ScreenFlash::apply` shows app-owned lighting and signals when it is ready. Its deadline
is Unix epoch milliseconds. Kiln waits up to three seconds for the signal, then runs camera
metering before capture. `clear` restores the app's UI once after completion or cancellation;
Kiln does not change the device's brightness setting. Screen flash does not require an LED and
is not a vendor-extension or physical-sensor-routing mode. In C, register the light with
`kiln_camera_set_screen_flash`, then select `KILN_CAMERA_FLASH_SCREEN`. Respond to APPLY by
showing the light and passing the token to `kiln_camera_screen_flash_ready` when it is visible.
The token can be signaled from any thread; duplicate and late signals are ignored. Handle CLEAR
by removing the light. kiln++ provides `setScreenFlash` and `screenFlashReady`; Rust provides
`Camera::set_screen_flash` and a one-shot `ScreenFlashReady` value.

Android 15 and later can expose adjustable torch strength. Check `CameraInfo::SupportsTorchStrength()`
and use `Camera::SetTorchStrengthLevel` with a value from 1 through `maxTorchStrengthLevel`.
`CameraState::torchStrengthLevel` starts at the device's default and tracks the selected level,
not measured light output. Selecting a level while off does not light the torch; `EnableTorch(true)`
uses that selection. While on, the callback waits for a matching repeating request and reports
cancellation if the request is rejected or the torch or its stream goes away. The screen-flash
3A workaround uses the device default, not the app's selection. Vendor extensions and constrained
high-speed video do not expose adjustable strength.

In C, `kiln_camera_get_torch_strength` returns the default, maximum and selected levels without
changing `kiln_camera_state`. A maximum greater than 1 indicates support. Set the level with
`kiln_camera_set_torch_strength_level`, `Camera::setTorchStrengthLevel` in kiln++, or
`Camera::set_torch_strength_level` in Rust.

Set `ImageCaptureOptions::outputFormat` to `ImageCaptureFormat::JpegUltraHdr` to capture Ultra HDR
with its gain map intact. For an ordinary camera on Android 14 or later, `CameraInfo::jpegRSizes`
reports available JPEG/R sizes separately from SDR JPEG sizes, honoring CameraX's Pixel color-fix
check. A vendor extension can declare its own JPEG/R output on Android 15 or later. An explicit
Ultra HDR request fails if that stream or output combination is unavailable; it never returns an
SDR JPEG instead. The default JPEG output uses the mode's JPEG buffer when available, or encodes
an extension's YUV still buffer as JPEG.

In the C++ media API, `CameraInfo::rawSizes` and `rawJpegAvailable` report ordinary sensor RAW
support. Select `ImageCaptureFormat::Raw` or `RawJpeg` for an ordinary still session with optional
preview. Android's `DngCreator` writes the RAW sensor image with its matched exposure metadata and
orientation. `RawJpeg` submits both outputs in one request. With no output paths, `ImageCaptureResult`
returns `dng` and, for `RawJpeg`, `jpeg`. For RAW-only saves, use `OutputFileOptions::file`; for
`RawJpeg`, use `file` for the JPEG and `rawFile` for the DNG. The files finalize separately as
`savedUri` and `savedRawUri`. Unavailable combinations fail instead of substituting JPEG.
C apps can use `kiln_camera_query_raw_capabilities`, select `KILN_CAMERA_CAPTURE_RAW` or
`KILN_CAMERA_CAPTURE_RAW_JPEG`, and receive both images with `kiln_camera_take_picture_with_dng`.
The older JPEG event layout is unchanged. The same APIs are exposed as kiln++
`Camera::queryRawCapabilities` and `takePictureWithDng` and as Rust
`raw_capture_capabilities` and `Camera::take_picture_with_dng`.

For multi-camera use, `AvailableConcurrentCameraInfos()` in `<kiln/media/ConcurrentCamera.h>`
lists the pairs Android declares it can configure together. Two cameras listed by `Cameras()`
aren't necessarily a concurrent pair, and a declared pair does not guarantee that every
combination of use cases and sizes is supported. `ConcurrentCamera::Open` binds a declared pair
with separate options per camera. Release standalone cameras first; the group waits for both
devices to open before configuring the first session. `At(0)` and `At(1)` follow the order you
requested. Each camera can feed a separate preview or capture its own JPEG. A recoverable
failure retires both sessions before reopening the pair; mounted previews stay attached.
Permission, unsupported combinations and camera removal are terminal. Concurrent mode does
not accept ten-bit outputs.

Use `ConcurrentCameraComposition::Open` instead to combine a declared pair into one preview
and one MP4 recording. Pass the composition to `CameraPreview` and keep it alive while the
preview is mounted. Set `ConcurrentCompositionOptions::layers` at open or call
`SetCompositionSettings` to change the layout during recording. For picture-in-picture, leave
one layer full size and scale and offset the other. Larger `zOrder` draws on top; a tie follows
camera order. Placement uses normalized coordinates with positive Y up. The preview mirrors
front cameras; a recording mirrors a layer only if you request it with negative scale. A
composed recording ends when the pair closes and cannot be detached or rebound.

`PhysicalCameraInfos(logicalId)` lists the sensors behind a logical camera. Open the logical
ID and set `CameraOptions::physicalCameras` to select a sensor for each output you want to
route. Empty IDs leave those outputs on the logical camera. A selected output uses that
sensor's sizes and orientation; controls still belong to the logical camera. Invalid IDs or
unsupported configurations fail without quietly rerouting the stream. Vendor extension
sessions do not allow physical output selection. Set `physicalCameras.preview` and
`physicalCameras.secondaryPreview` to two different members of the same logical camera to
show two previews from one device. Pass `CameraPreviewOptions{ .stream =
CameraPreviewStream::Secondary }` to the second `CameraPreview`.

To take pictures and control the camera, open a `media::Camera` with still capture. It works
like CameraX's `Camera` from `bindToLifecycle`:

<!-- prelude: std::function<void(std::string)> show; -->
```cpp
auto& c = *kiln::rt::Composition::Current();
auto& camera = c.RememberNew<kiln::media::Camera>({}, {}, "0",
    kiln::media::CameraOptions{ .imageCapture = kiln::media::ImageCaptureOptions{} });
CameraPreview(FillMax(Modifier{}, Axis::Horizontal), camera);   // tap to focus, pinch to zoom
camera.SetZoomRatio(2);
camera.TakePicture({ .file = kiln::ui::CacheDir() + "/photo.jpg" }, [&](kiln::media::ImageCaptureResult r) {
    show(r.error == kiln::media::ImageCaptureResult::Error::None ? r.savedUri : r.message);
});
```

* **State.** `StateFlow()` reports whether the camera is open, why it failed, and its zoom,
  exposure and torch. Ordinary, RAW, extension and direct high-speed/HDR/HLG bindings without
  app effects can return to `PendingOpen` and retry when the device is busy or the
  camera device or service fails. Ordinary and HLG preview effects and separate recording effects
  also retry once the retiring Camera2 sessions release their processor inputs, within the retry
  budget. The processor can outlive a finalized recording while Camera2 still owns its input.
  Recovery does not resume an interrupted nonpersistent recording. An
  extension builds a fresh processor, and an HLG view gets a fresh surface so it does not
  share a window with the retiring session. Pending
  captures and controls from the failed device do not carry over. If a mounted preview does not
  supply a surface within five seconds, the opening camera reports `StreamConfig`; recreate the
  binding to retry that error. A camera bound without a preview does not wait for one.
* **Presence.** `ListenForCameraPresence` reports the initial camera IDs, then only additions
  and removals. Keep its subscription on the main thread. A camera in use remains present. Before
  a removal is reported, the affected binding closes with `CameraRemoved` (C error `8`). To use
  this from C, call `kiln_camera_listen_for_presence` and release it with
  `kiln_camera_presence_unsubscribe`; kiln++ and Rust provide scoped subscription handles.
* **Internal metering stream.** A supported ordinary still session with no repeating output
  can use a hidden PRIVATE Camera2 reader for focus/metering and exposure results. The reader
  is not a viewfinder or an analysis stream and does not change the ViewPort aperture.
  `CameraOptions::forceRepeatingStream` or `kiln_camera_set_default_force_repeating_stream(false)`
  (for future bindings) can disable the extra stream. Explicit outputs still repeat, and
  extension sessions retain any vendor-required preview target. A ZSL reader takes precedence
  over the fallback, while dedicated HDR only adds a hidden stream after a positive combination
  query at the recorder's profile. Constrained high speed does not add a metering reader.
* **Device reopen budget.** `CameraOptions::openRetryCeilingMs` caps automatic retries for a binding.
  `SetDefaultCameraOpenRetryCeiling` (`kiln_camera_set_default_open_retry_ceiling`) sets the default
  for future bindings. `-1` preserves the normal policy (10 s, or 30 min for supported active-resume
  contention); `0` disables retries. The ceiling can only shorten that budget. A concurrent pair
  uses its shorter member's deadline and waits for both previous producers to release their surfaces.
* **Selected feature groups.** `Camera::SelectedFeatures()` reports all required and accepted
  preferred entries after a successful bind, not driver defaults. An empty set is distinct
  from a failed or not-yet-bound group. Register each `ObserveSelectedFeatures` observer once;
  it is called at most once on the main dispatcher and won't run after unbinding. C exposes
  `kiln_camera_get_selected_features` and `kiln_camera_observe_selected_features`, with
  equivalent kiln++ and Rust methods.
* **Resolution.** Set `CameraOptions::previewResolutionSelector` or a still/analysis use case's
  `resolutionSelector` to order advertised sizes by aspect and then by a size bound. An explicit
  filter receives the ordered sensor sizes and relative rotation and can return a reordered subset.
  `preferHigherResolution` also admits slower sizes Android reports separately; it does not enable
  the ultra-high-resolution sensor mode. With no selector, existing defaults are unchanged.
  C uses `kiln_remember_camera_with_resolutions` without changing any older options layout.
  Once the binding is open, `Camera::ResolutionInfo` (`kiln_camera_get_resolution_info`,
  kiln++ `resolutionInfo`, Rust `resolution_info`) reports the negotiated input raster, crop
  in that raster, and relative rotation for preview, secondary preview, analysis, JPEG, RAW,
  or video. It returns no value for an unavailable output or failed configuration. Analysis
  reports geometry before optional output rotation; video follows the source aperture when a
  persistent recording rebinds, not the retained codec size. Composed video reports its
  virtual input raster; query each camera's preview for the underlying camera raster.
  `SelectedVideoQuality` (`kiln_camera_get_selected_video_quality`) reports the bound recorder
  quality before crop, with the selected named profile for HDR or high speed.
* **Preview mirroring.** Preview mirrors front-facing cameras by default. On Android API 33 and
  newer, set `CameraOptions::previewMirrorMode` or call `SetPreviewMirrorMode` to mirror either
  all cameras or none. The same transform is used for taps and view-referenced analysis.
  This does not mirror stills or recordings. C (`kiln_camera_set_preview_mirror_mode`), kiln++
  and Rust can set the mode after remembering a camera, including before attaching its preview.
* **Recording mirroring.** `VideoCaptureOptions::mirrorMode` defaults to `Off`. Use
  `SetVideoMirrorMode` to change the recorded image without changing the preview. For MP4 the
  reflection is horizontal after applying the file's orientation. An ordinary active recording
  can switch to a processed camera input without replacing its codec or muxer. Constrained
  high-speed recording keeps its direct input, and composed pairs keep their per-layer scales.
  A direct HDR app effect must implement `SurfaceProcessor::UpdateOutputTransform` to accept a
  live change. C uses `kiln_camera_set_video_mirror_mode`; kiln++ and Rust expose the same modes.
* **ViewPort.** Set `CameraOptions::viewPort` to share one sensor crop across ordinary preview,
  analysis, JPEG (including Ultra HDR) and RAW. Choose an aspect ratio and target rotation, then fit the
  common field of view or crop it with center, start or end alignment. The preview displays that
  crop, analysis reports it in `ImageFrame::cropRect`, and an in-memory JPEG reports the crop in
  encoded pixel coordinates without changing its bytes. Saving crops the JPEG and keeps its EXIF
  orientation and, for Ultra HDR, its gain map. Ordinary SDR recording and dedicated HDR recording
  use this same crop, sized to the selected encoder's pixel alignment. Dedicated HDR can be video
  only or have a separate SDR companion; the encoder profile and camera stream size do not change.
  Hiding the preview does not resize a running encoder. An in-memory DNG reports
  `ImageCaptureResult::rawCropRect` in its own sensor pixels. Saving a DNG preserves the full Bayer
  image; in a RAW+JPEG shot only the saved JPEG is cropped.
  Maximum-resolution JPEG uses the same logical sensor aperture without changing the sensor
  pixel mode. Constrained high-speed Preview uses the crop; `VideoViewPortInfo()` reports the
  video aperture and rotation separately, and the high-speed encoder still receives the full
  camera raster. A stock HLG viewfinder uses its cropped aperture on a native ten-bit display
  surface. Its grouped recorder crops independently at the selected encoder's alignment.
  A direct or shared HDR app effect can opt in via `SurfaceProcessor::SupportsOutputCrop()`.
  It receives its original camera raster and each target's `outputCrop`, output size, rotation
  and mirror. Apply the crop before the output transform. A cropped shared encoder effect can
  accept live mirror changes through `Session::UpdateOutputTransform` without losing its sink.
  Ordinary SDR effects keep their full input; ViewPort is applied to the preview, recording or
  still output after processing. In-memory effect snapshots report their crop in upright JPEG
  coordinates. A persistent ordinary SDR clip can rebind to another ViewPort source of a different
  size without changing the codec dimensions, orientation metadata, or audio. Rebind after the old
  producer releases its input; an incompatible request leaves the clip detached. Each physical
  Preview stream and each independently bound concurrent camera has its own buffer crop. Vendor
  extensions calculate the crop from their declared still and preview rasters, including the
  fallback preview; extension recordings crop the shared input to the encoder aperture.
  `ConcurrentCompositionOptions::viewPort` applies one aperture to both camera layers before
  composition, with encoder alignment and cropped dimensions for the separate output effects.
  Persistent ViewPort rebind does not use camera effects.
  C exposes `kiln_remember_camera_with_view_port` and `kiln_remember_video_camera_with_view_port`
  (including video-only HLG10 feature groups). Use `kiln_camera_take_picture_with_crop` for JPEG,
  and `kiln_camera_take_picture_with_crops` for both in-memory rectangles. kiln++ and Rust have
  equivalent camera and picture callbacks.
* **Extension postview.** When postview is enabled, `ImageCaptureOptions::postviewResolutionSelector`
  orders the vendor-advertised sizes for the selected still size and postview format. Omitting
  the selector keeps the largest postview. No supported format leaves postview unavailable;
  rejecting every size in a supported format fails the binding instead of selecting another
  size. C uses `kiln_remember_camera_with_postview_resolution`, with kiln++ and Rust equivalents.
* **Still-only crop.** `SetStillCropAspectRatio(width, height, referenceDisplayRotation)` defines an
  output aspect in upright coordinates at that rotation, without selecting a different camera
  stream or affecting the viewfinder, analysis, or recording. Capture snapshots the aspect and
  orientation when queued. A bound `ViewPort` takes precedence. JPEG/RAW in-memory results keep
  their original bytes and report crops; saved JPEGs apply their crop, and saved DNGs stay full-size.
  Pass two zeros to clear it. C exposes `kiln_camera_set_still_crop_aspect_ratio` and kiln++ and Rust
  provide equivalent methods.
* **Still save targets.** A still can return JPEG/DNG bytes, save to a file, write to a caller
  stream, or create a new MediaStore image. `OutputFileOptions::target` applies to JPEG or
  RAW-only; `rawTarget` is the independent DNG destination for paired RAW+JPEG. A target and
  a file path are mutually exclusive for each image. MediaStore values are copied, and Kiln
  publishes the new row only after writing the image. The stream writer receives borrowed
  bytes on a capture I/O worker and returns whether it accepted the image. Kiln does not close
  or flush the stream. A stream save has no output URI. JPEG crops and gain maps follow the
  same rules as file output; saving a DNG does not crop Bayer pixels. C exposes
  `kiln_camera_take_picture_to`; kiln++ and Rust provide corresponding methods.
  `jpegMetadata` can explicitly set GPS location and reverse the image horizontally or vertically
  in EXIF without re-encoding the JPEG. It applies to a saved JPEG (including one in MediaStore
  or a stream), not in-memory bytes or DNG. C uses `kiln_camera_take_picture_to_with_metadata`.
* **Controls.** `SetZoomRatio`, `SetLinearZoom`, `EnableTorch`,
  `SetExposureCompensationIndex`, `StartFocusAndMetering` and `CancelFocusAndMetering` follow
  CameraX's rules:
  - The state changes at once, and the callback runs when the camera has the new value.
  - A newer request cancels the older one.
  - A value out of range fails, and so does a torch request on a camera without a flash.
* **Focus and metering.** By default, focus locks on the point you give and exposure and white
  balance meter there. Focus gives up after 5 seconds, and the camera goes back to continuous
  focus after `autoCancelDurationMs`.
* **Pictures.** `TakePicture` runs CameraX's capture pipeline:
  - The flash mode decides whether the flash fires. In auto, it fires when exposure asks for it,
    after a precapture metering sequence.
  - `CaptureMode::MaximizeQuality` also locks focus and white balance before the shot.
  - `CaptureMode::ZeroShutterLag` (C capture mode `2`) opts into Camera2 PRIVATE reprocessing for
    compatible ordinary JPEG sessions. With flash off, the camera can use a buffered exposure with
    matching, converged 3A results. If no such frame or compatible session is available, it takes a
    fresh picture. Query `CameraInfo::zeroShutterLagAvailable` or
    `kiln_camera_supports_zero_shutter_lag` for device capability; it does not guarantee every shot
    will be reprocessed.
  - The JPEG is turned upright for the display rotation you pass.
  - Pictures are taken one at a time and saved to a file or handed to you as bytes.
* **Analysis.** Add `.imageAnalysis = kiln::media::ImageAnalysisOptions{}` to the options and
  call `SetAnalyzer`. The analyzer borrows frames on an analysis worker (YUV_420_888 by default,
  640x480 or the closest supported size) along with the rotation that turns them upright.
  `AnalysisBackpressure::KeepOnlyLatest` is the default: only the newest waiting frame is kept,
  so slow analysis does not hold up preview. `BlockProducer` processes frames in order and can
  stall all camera outputs while its queue is full. Its `queueDepth` defaults to six, including
  the frame being analyzed. Use `AnalysisFormat::Rgba8888` for converted frames or
  `AnalysisFormat::Nv21` for Y/U/V plane views with interleaved VU bytes starting at `planes[2]`.
  By default the pixels stay in sensor orientation; enable `outputImageRotationEnabled` to rotate the planes and
  report zero remaining rotation. `ImageFrame::cropRect` uses the delivered buffer coordinates.
  CPU formats automatically correct the one-sample YUV shift on affected camera models.
  `onePixelShiftEnabled` overrides that device quirk; it does not apply to PRIVATE buffers.
  `AnalysisFormat::Private` (when `CameraInfo::privateAnalysisAvailable` is true) supplies a
  borrowed Android `AHardwareBuffer` with no CPU planes. Use it for GPU analysis and finish reads
  before returning from the callback. PRIVATE accepts rotation metadata only, not buffer rotation.
  `ImageFrame::sensorToBufferTransform` carries CameraX's row-major analysis transform metadata
  when the camera declares an active array. Explicitly routed analysis uses its physical sensor.
  For `ImageAnalysisOptions::coordinates`, `AnalysisCoordinates::Original` leaves coordinates alone,
  `Sensor` supplies the inverse of the image's sensor-to-buffer matrix, and `ViewReferenced`
  supplies the sensor-to-view matrix of the selected `CameraPreview` in element-local pixels.
  The latter is absent until that preview is visible and configured, and when the analysis and
  preview do not use the same sensor. Read the per-frame `coordinateTransform` instead of retaining
  the last valid matrix across a resize, hide, or rebind.
  To post results back without blocking the analyzer, capture the main `rt::Dispatcher::Main()` on the UI thread
  and call its `PostFromAnyThread`.
  C apps bind analysis with `kiln_remember_camera_with_analysis` and register a worker callback
  with `kiln_camera_set_analyzer`; `kiln_camera_options` remains unchanged. kiln++ provides the
  analysis-options `Camera` constructor and `setAnalyzer`. In Rust, use `remember_camera_with_analysis`
  and `Camera::set_analyzer`; the `Send` closure borrows each frame and its planes only for the call.
  Register or clear on UI, and don't wait for UI from inside the analyzer.
* **Auto-rotation.** Set `CameraOptions::autoRotationEnabled` to follow the device's physical
  orientation, even when the display stays put. It is off by default. Stills use the orientation
  when requested, analysis frames report the latest valid orientation, and a recording keeps
  the orientation it started with. Without a valid sensor reading, the supplied rotation is
  used. This does not rotate the preview or change Android's rotation settings.
* **Video.** Add `.videoCapture = kiln::media::VideoCaptureOptions{}` to the options to bind
  CameraX's `Recorder`:
  - The quality selector picks FHD, then HD, then SD, falling back as CameraX does, and the
    bitrates follow CameraX's defaults.
    For ordinary Camera2 recording, Kiln checks the actual encoder surface with the existing
    output surfaces. An unsupported combination is refused without tearing down preview or
    dropping a still or analysis stream. An unavailable query leaves the decision to Camera2
    capture session creation. That NDK query does not test request controls such as stabilization.
    On cameras that support the Camera2 feature query, a definitively rejected ordinary encoder
    size can fall back to another quality allowed by the selector if the query confirms it with
    the existing preview, still and analysis streams and stabilization request. Unknown results
    keep the preferred quality unless an alternative is positively supported after its rejection.
    Persistent recording and preview surfaces with an unknown consumer keep the preferred size.
    The Camera2 feature query and HDR session owner both enforce the pinned CameraX restriction
    on UHD-or-larger HLG with video stabilization on affected Samsung Galaxy S26 devices.
  - `AvailableCameraDynamicRanges` in `<kiln/media/CameraDynamicRange.h>` lists Camera2 output
    profiles, their compatible companions, and any recommended ten-bit profile. The list
    describes the camera, not the encoder or display. `AvailableHdrVideoProfiles` in
    `<kiln/media/CameraHdrVideo.h>` further checks the camera's recording sizes and compatible
    MP4 encoders. By default it uses camcorder profiles. Pass `HdrVideoProfileSource::CodecCapabilities`
    to discover additional ten-bit HLG, HDR10, HDR10+ and Dolby Vision qualities from camera stream
    sizes and hardware encoder capabilities. Use the same source in `VideoCaptureOptions::hdrProfileSource`
    when binding. Discovery checks encoder formats and rates, not whether every combined Camera2 session works.
    Set `CameraOptions::hdrVideo` with `videoCapture` to request that path on
    Android 13 or later. The default request is any supported ten-bit HDR range. It never
    substitutes SDR if no camera and encoder match. An explicit `targetFrameRate` must match
    a declared AE range. The recorder checks the HDR encoder at the upper frame rate and
    scales the default bitrate; Camera2 receives the full range, not just its upper bound.
    `withSdrPreview = true` enables a separate
    SDR preview when the camera declares that combination. This mode does not enable HDR
    display, still capture, analysis, high speed, or persistent recording.
  - `AvailableHighSpeedVideoProfiles` in `<kiln/media/CameraHighSpeed.h>` lists constrained
    camera sizes and frame-rate ranges with matching AVC recording profiles. Set
    `CameraOptions::highSpeed` alongside `videoCapture` to open a constrained Camera2 session.
    An explicit frame-rate range must be declared for the chosen size; with preview it must
    be fixed. Preview and recording use that same size. Set `withPreview = false` for a
    recorder-only session. Set `slowMotion = true` to play the captured frames on a 30 fps
    timeline: 120 fps capture plays at one-quarter speed, and the duration limit uses the
    playback time. High-speed capture does not fall back to an ordinary session and cannot be
    combined with stills, analysis, vendor effects or physical-camera routing.
  - `StartRecording` records a video file, upright for the display rotation.
    Bit rates and sound follow the device's own recording profile;
    `VideoCaptureOptions::targetAudioEncodingBitRate`, `targetAudioChannelCount` and
    `targetAudioSampleRate` ask for others, and the nearest supported values are used.
    The formats follow that profile too, usually H.264 and AAC in an MP4. Set `videoMimeType` or
    `audioMimeType` to one of `SupportedRecordingVideoMimeTypes()` or
    `SupportedRecordingAudioMimeTypes()` for another; binding the camera fails if it can't record
    in it. VP8, VP9, Opus and Vorbis make a WebM file, so name the file to match.
    `SupportedQualities(camera, mimeType)` lists the sizes for a format.
    With audio, it also records the microphone, which needs
    `android.permission.RECORD_AUDIO`. Microphone reads run independently of the encoder and
    muxer. The recorder queues up to 500 audio packets, dropping the oldest on overflow.
    A missing microphone timestamp uses the recorder clock
    for that buffer. If the interpolated timestamp drifts by more than 500 ms, Kiln uses the
    recorder clock for the rest of that recording, including across video source changes.
  - `VideoCaptureOptions::audioProcessors` change the microphone's sound before it is encoded.
    An `AudioProcessor` can also change its length, sample rate or channels, and has to end with
    16-bit sound. Derive from `PassthroughAudioProcessor` to only listen.
  - `ImageCaptureOptions::ultraHighResolutionSensorEnabled` takes pictures in the sensor's
    maximum resolution mode, where `CameraInfo::UltraHighResolutionSensorSupported()` is true.
  - It returns a `Recording` you can pause, resume, mute or stop. Destroying it stops it.
  - `StartMediaStoreRecording` saves to Android's shared video library. Pass a collection URI
    (`content://media/external/video/media` by default) and Android column names such as
    `_display_name` and `relative_path` in `MediaStoreOutputOptions::contentValues`. The row
    stays pending until the MP4 is finalized.
  - `StartFileDescriptorRecording` takes a seekable, writable file descriptor. The recorder
    duplicates it before returning, so the caller can close their copy. It does not delete the
    destination or report a URI for a descriptor.
  - For any destination, `location` optionally stores the app-supplied latitude and longitude as
    ISO-6709 metadata in the MP4. No coordinates are looked up or stored by default.
  - The listener gets CameraX's start, status (duration, bytes, audio state), pause, resume,
    and finalize events. The finalize event's `outputUri` can contain a path or a published
    `content://` URI even when `error` reports a limit or a lost camera, if the recording was saved.
  - Recording stops before writing a sample that would exceed the limit, using the muxer's
    estimated final sample duration and reserving 5% of the size limit for MP4 overhead.
    A recording rejected before its first sample batch does not touch the destination. If
    the recorder did open a file by path or insert a pending row but could not write usable
    data, it removes that incomplete output. File paths can create missing parent directories.
    For file paths and known MediaStore volumes, the recorder checks for at least 50 MiB of
    available space, reports `InsufficientStorage`, and keeps any playable partial output.
  - C uses `kiln_camera_start_recording_with_options` with an initialized
    `kiln_recording_options`. kiln++ accepts those options in `Camera::startRecording`, and
    Rust uses `Camera::start_recording_with_options` with a `RecordingDestination` and
    `RecordingOptions`. The existing file-path calls are unchanged.
  - For a persistent recording, pass `.persistent = true` in `RecordingStartOptions` to
    `Camera::StartRecordingWithOptions`. Closing the camera, or calling `DetachSource()`, removes
    the video source without finishing the output. Audio continues unless the recording is
    paused. Call `BindSource()` with an open camera of the same recording size, or `Stop()` even
    while detached. A different recording size ends it with `SourceInactive`.
    On the Camera2 role path, a new camera cannot take the encoder while the previous
    camera still holds its surface. If binding is refused, the recording stays detached
    and you can retry. Video resumes with a keyframe matched to a capture start on the new
    source, mapped onto the original recorder clock. In C, use
    `kiln_camera_start_persistent_recording`; kiln++ has `startPersistentRecording` and Rust has
    `RecordingOptions::persistent`.

### Your own rendering

`AndroidExternalSurface` gives a native window to code that renders on its own, such as a
video decoder, a camera preview or a game engine. kiln composites it with the UI:

```cpp
AndroidExternalSurface(FillMax(Modifier{}, Axis::Both), true, {}, AndroidExternalSurfaceZOrder::Behind, false,
    [](AndroidExternalSurfaceScope& s) {
        s.OnSurface([](SurfaceCoroutineScope& scope, kiln::ui::PlatformSurface surface, int width, int height) -> kiln::rt::Task<> {
            // Render into surface.nativeWindow (an ANativeWindow*) until scope.IsActive() is false.
            co_return;
        });
    });
```

`AndroidExternalSurface` is a separate layer, drawn behind or on top of the UI.
`AndroidEmbeddedExternalSurface` is drawn as part of the UI, so it can be clipped,
transformed and covered by other content.

### Another window's content

An `AndroidExternalSurface` can also show a window made elsewhere, even in another process:
the `SurfacePackage` of a `SurfaceControlViewHost`. `OnChildSurfaceHost` runs while the
element is in a window, and goes on while the app is in the background:

<!-- prelude: struct Ad { Ad(void* env, void* context, void* display, void* token, IntSize size); void* Package(); void Resize(IntSize); }; -->
```cpp
AndroidExternalSurface(Height(FillMax(Modifier{}, Axis::Horizontal), 200_dp), true, {}, AndroidExternalSurfaceZOrder::OnTop, false,
    [](AndroidExternalSurfaceHostScope& s) {
        s.OnChildSurfaceHost([](ChildSurfaceHostScope& host) -> kiln::rt::Task<> {
            // Your JNI code: a SurfaceControlViewHost made with these, released by ~Ad.
            Ad ad(host.Env(), host.Context(), host.Display(), host.InputTransferToken(), host.Size());
            host.SetChildSurfacePackage(ad.Package());
            host.OnSizeChanged([&ad](IntSize size) { ad.Resize(size); });
            while (host.IsActive()) co_await kiln::rt::Delay(60'000);
        });
    });
```

kiln owns the package from then on and releases it. Below Android 15 there is no
`InputTransferToken`: use `HostToken()`. Touches go straight to the window only with `OnTop`;
under the content, pass them on with `WindowManager.transferTouchGesture` (Android 15).

## Android Views inside kiln

`AndroidView` puts an Android View, such as a `WebView` or a map, in kiln content. The View
is a real View of the window, so touches, focus, the keyboard and accessibility work as for
any View. It is drawn as part of kiln's frame, so kiln content can clip it and draw over it.

```cpp
AndroidView(AndroidViewClass("android.webkit.WebView"), Height(FillMax(Modifier{}, Axis::Horizontal), 300_dp), {
    .update = [](void* env, void* view) {
        // JNI on the View (a jobject): load a page, apply settings.
    },
});
```

* The factory gets the `JNIEnv*` and the window's `Context` and returns a new View.
  `AndroidViewClass(name)` constructs a View class through its `Context` constructor.
  In a factory of your own, load the app's classes (androidx, a map SDK) with
  `context.getClassLoader().loadClass(name)`: JNI's `FindClass` only finds platform classes
  there.
* `update` runs after the View is made, after each recomposition, and when state it reads
  changes.
* With `onReset`, a View in a lazy list item is kept when the item is reused, and reset
  there. `onRelease` runs when the View leaves.
* A View that scrolls with nested scrolling, such as a `ScrollView`, a `RecyclerView` or a
  `NestedScrollView`, scrolls kiln's scrollables around it once it reaches its end.
* From C it is `kiln_android_view` and `kiln_android_view_class`, from kiln++
  `kpp::android_view`, and from Rust `kiln::android_view`.
* A `SurfaceView` inside the View (a video player's, a camera preview's, a map's) shows under
  the rest of the View and under kiln content drawn over it, as it does in a window.

## kiln inside your own layout

An app with its own Activity can place kiln in any layout with `KilnHost`, such as under a
`CoordinatorLayout`'s app bar:

```java
KilnView kiln = KilnHost.create(this, "myapp", savedInstanceState);   // loads libmyapp.so
CoordinatorLayout.LayoutParams params = new CoordinatorLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT);
params.setBehavior(new AppBarLayout.ScrollingViewBehavior());
root.addView(kiln, params);
```

`KilnHost` follows the activity's lifecycle and saves the content's state with the
activity's. To let kiln's scrolling move the app bar, give the scrolling content the interop
connection: `NestedScroll(modifier, RememberNestedScrollInteropConnection())` in C++, or
`.nested_scroll(kpp::remember_nested_scroll_interop_connection())` on an element in kiln++.
[samples/gradle-coordinator](https://github.com/mKonic/kiln/tree/master/samples/gradle-coordinator)
is a complete app. Activity results and permission requests need `KilnActivity`.

Menus, tooltips and other popups from a `KilnView` placed this way open in windows of their
own, so they can reach past the view (over the app bar, for example), as they do from a
`ComposeView`. Popups in a dialog do the same.
