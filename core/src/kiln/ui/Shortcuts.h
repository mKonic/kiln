#pragma once

// App shortcuts (ShortcutManager, ShortcutManagerCompat): actions the launcher shows on a long
// press of the app's icon, which open the app at a deep link.
//
//   ui::SetDynamicShortcuts({ { .id = "new", .shortLabel = "New note", .data = "notes://new", .icon = "ic_add" } });
//   ... in the app, the deep link arrives as the activity's intent (ui::ActivityIntent,
//   OnNewIntent, or navigation's deep links).
//
// Static shortcuts (res/xml/shortcuts.xml) need no code: name them in kiln.toml's android.activity file with
// <meta-data android:name="android.app.shortcuts" android:resource="@xml/shortcuts" />.
//
// Sharing shortcuts (direct share) are dynamic shortcuts whose categories match a
// <share-target> in that file; the share sheet offers them, and the activity receives the
// ACTION_SEND intent with kExtraShortcutId. Conversation shortcuts (isConversation, with
// persons) let a MessagingStyle notification with that shortcutId show as a conversation and
// a bubble.

#include "kiln/ui/ActivityIntent.h"
#include "kiln/ui/Person.h"

#include <cstdint>
#include <string>
#include <vector>

namespace kiln::ui {

    // ShortcutInfoCompat.Builder.addCapabilityBinding: the shortcut is an instance of an App
    // Actions capability (as its category), with a parameter's values when given (as extras).
    struct CapabilityBinding {
        std::string capability;              // "actions.intent.START_EXERCISE"
        std::string parameter;               // "exercise.name"; empty: none
        std::vector<std::string> values;     // the first is the primary name
        bool operator==(const CapabilityBinding&) const = default;
    };

    // ShortcutInfo.SURFACE_LAUNCHER: excludedFromSurfaces keeps it out of the launcher (it can
    // still serve notifications, sharing and assistants).
    inline constexpr int kShortcutSurfaceLauncher = 1;
    // ShortcutInfo.DISABLED_REASON_*.
    inline constexpr int kShortcutDisabledReasonNotDisabled = 0, kShortcutDisabledReasonByApp = 1,
                         kShortcutDisabledReasonAppChanged = 2, kShortcutDisabledReasonUnknown = 3,
                         kShortcutDisabledReasonVersionLower = 100, kShortcutDisabledReasonBackupNotSupported = 101,
                         kShortcutDisabledReasonSignatureMismatch = 102, kShortcutDisabledReasonOtherRestoreIssue = 103;
    // ShortcutManagerCompat.FLAG_MATCH_*, for GetShortcuts.
    inline constexpr int kShortcutMatchManifest = 1, kShortcutMatchDynamic = 2, kShortcutMatchPinned = 4, kShortcutMatchCached = 8;

    struct Shortcut {
        std::string id;
        std::string shortLabel, longLabel;   // the long one when there is room
        // What it opens: `intent`, or else the app's launcher activity with ACTION_VIEW on `data`.
        std::optional<Intent> intent;
        std::string data;
        // A drawable or mipmap in the app's res/ by name; empty: the app's icon.
        std::string icon;
        int rank = 0;   // lower ranks first
        // Categories: a <share-target>'s to be a sharing shortcut (ShortcutInfo.setCategories).
        std::vector<std::string> categories;
        // The people it is with (API 29 setPersons).
        std::vector<Person> persons;
        // Kept by the system after it is removed from the dynamic list, so notifications and
        // the share sheet can still use it (setLongLived).
        bool longLived = false;
        // ShortcutInfoCompat.Builder.setIsConversation: long-lived, with the id as its locus
        // id when it has none.
        bool isConversation = false;
        std::string locusId;   // ties it to the screen showing the conversation
        // Shown when the user taps it after it is disabled (DisableShortcuts also sets it).
        std::string disabledMessage;
        // CreateShortcutResult: badge the icon with the app's, even when it is not the app's.
        bool alwaysBadged = false;
        int excludedFromSurfaces = 0;   // kShortcutSurfaceLauncher
        std::vector<CapabilityBinding> capabilityBindings;
        std::string sliceUri;   // the slice it shows instead of opening its intent

        // Read back by GetShortcuts and GetDynamicShortcuts; ignored when publishing.
        bool enabled = true;
        int disabledReason = kShortcutDisabledReasonNotDisabled;
        bool dynamic = false, pinned = false, cached = false, declaredInManifest = false, immutable = false;
        std::int64_t lastChangedTimestampMillis = 0;
        bool operator==(const Shortcut&) const = default;
    };

    // ShortcutInfo.SHORTCUT_CATEGORY_CONVERSATION, and the extra a sharing shortcut's
    // ACTION_SEND carries (Intent.EXTRA_SHORTCUT_ID).
    inline constexpr const char* kShortcutCategoryConversation = "android.shortcut.conversation";
    inline constexpr const char* kExtraShortcutId = "android.intent.extra.shortcut.ID";

    // ShortcutManagerCompat.setDynamicShortcuts: replaces the app's dynamic shortcuts. These,
    // AddDynamicShortcuts, UpdateShortcuts, EnableShortcuts and PushDynamicShortcut leave out
    // shortcuts excluded from the launcher before Android 13, which cannot exclude them. A
    // shortcut needs a shortLabel; false when one has none, the system refuses them (too many,
    // rate limited) or there is no host.
    bool SetDynamicShortcuts(const std::vector<Shortcut>& shortcuts);
    // addDynamicShortcuts: adds these or updates those with the same ids.
    bool AddDynamicShortcuts(const std::vector<Shortcut>& shortcuts);
    // updateShortcuts: changes existing shortcuts (dynamic or pinned) with these ids; others
    // are ignored.
    bool UpdateShortcuts(const std::vector<Shortcut>& shortcuts);
    // disableShortcuts: pinned ones stay on the home screen, greyed, showing the message when
    // tapped (empty: the system's); dynamic ones are removed.
    void DisableShortcuts(const std::vector<std::string>& ids, const std::string& disabledMessage = {});
    // enableShortcuts: enables the pinned shortcuts with these shortcuts' ids again.
    void EnableShortcuts(const std::vector<Shortcut>& shortcuts);
    // getShortcuts(matchFlags): the app's shortcuts of those kinds (kShortcutMatch*).
    std::vector<Shortcut> GetShortcuts(int matchFlags);
    // getDynamicShortcuts.
    std::vector<Shortcut> GetDynamicShortcuts();
    // getMaxShortcutCountPerActivity: how many dynamic and manifest shortcuts the launcher
    // takes for an activity (0 without a host).
    int GetMaxShortcutCountPerActivity();
    // isRateLimitingActive: updates are refused until the app is in the foreground again.
    bool IsRateLimitingActive();
    // getIconMaxWidth / getIconMaxHeight: the launcher's icon size, in pixels.
    int GetIconMaxWidth();
    int GetIconMaxHeight();
    // isRequestPinShortcutSupported: whether the launcher can pin shortcuts.
    bool IsRequestPinShortcutSupported();
    // createShortcutResultIntent, for an activity started with ACTION_CREATE_SHORTCUT (the
    // launcher's shortcut picker): sets it as the activity's result and finishes it. False when
    // there is no activity.
    bool FinishWithShortcutResult(const Shortcut& shortcut);
    inline constexpr const char* kActionCreateShortcut = "android.intent.action.CREATE_SHORTCUT";
    // pushDynamicShortcut: adds or updates one, dropping the lowest ranked when full, and
    // reports it used (ShortcutManagerCompat).
    bool PushDynamicShortcut(const Shortcut& shortcut);
    void RemoveDynamicShortcuts(const std::vector<std::string>& ids);
    void RemoveAllDynamicShortcuts();
    // reportShortcutUsed: the user did what the shortcut does by other means (for ranking).
    void ReportShortcutUsed(const std::string& id);
    // requestPinShortcut: asks the launcher to pin it to the home screen; false when it cannot.
    bool RequestPinShortcut(const Shortcut& shortcut);
    // The ids of the app's dynamic shortcuts.
    std::vector<std::string> DynamicShortcutIds();
    // removeLongLivedShortcuts (API 30): removes them from the dynamic list and from what the
    // system keeps for long-lived ones.
    void RemoveLongLivedShortcuts(const std::vector<std::string>& ids);

    // The host: ShortcutManager. Each runs with the application's context (no window needed),
    // except finishWithResult.
    struct ShortcutHost {
        kiln::Function<bool(const std::vector<Shortcut>&)> set, add, update, push;
        kiln::Function<bool(const Shortcut&)> requestPin, finishWithResult;
        kiln::Function<void(const std::vector<std::string>&)> remove, removeLongLived, enable;
        kiln::Function<void(const std::vector<std::string>&, const std::string&)> disable;
        kiln::Function<void()> removeAll;
        kiln::Function<void(const std::string&)> reportUsed;
        kiln::Function<std::vector<Shortcut>(int matchFlags)> get;
        kiln::Function<int(int which)> number;   // 0 max count, 1 icon width, 2 icon height
        kiln::Function<bool(int which)> query;   // 0 rate limited, 1 pin supported
        kiln::Function<int()> sdk;               // Build.VERSION.SDK_INT
    };
    void SetShortcutHost(ShortcutHost host);

}
