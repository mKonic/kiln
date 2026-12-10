#pragma once

// Notifications (NotificationManagerCompat, NotificationCompat.Builder, NotificationChannelCompat):
// channels, then notifications the user taps to open the app at a deep link, or to run a handler
// of the app's without opening it, with action buttons that do the same, inline replies
// (RemoteInput), and the platform's styles. On Android 13+ the app declares and requests
// android.permission.POST_NOTIFICATIONS (contracts::RequestPermission); until granted, Notify
// posts nothing.
//
//   ui::CreateNotificationChannel({ .id = "sync", .name = "Sync" });
//   ui::Notify({ .id = 1, .channelId = "sync", .title = "Synced", .text = "12 notes", .data = "notes://list" });
//
// A handler runs in the app's process, which the system starts for it when the app is not
// running: register it at namespace scope, as work's workers.
//
//   ui::NotificationActionRegistration reply("reply", [](const ui::NotificationActionEvent& e) {
//       if (e.reply) SendMessage(e.data, *e.reply);   // then post the notification again with the reply
//   });
//   ui::Notify({ ..., .actions = { { .title = "Reply", .data = "chat/42", .handler = "reply",
//                                    .reply = ui::RemoteInput{ .label = "Message" } } } });

#include "kiln/Function.h"
#include "kiln/ui/ActivityIntent.h"
#include "kiln/ui/Person.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln::ui {

    // A value of a type that holds itself (a notification's public version): copied by value,
    // compared by value.
    template<typename T>
    class Boxed {
    public:
        Boxed() = default;
        Boxed(T value) : m_Value(std::make_shared<const T>(std::move(value))) {}
        explicit operator bool() const { return m_Value != nullptr; }
        const T& operator*() const { return *m_Value; }
        const T* operator->() const { return m_Value.get(); }
        bool operator==(const Boxed& o) const { return m_Value == o.m_Value || (m_Value && o.m_Value && *m_Value == *o.m_Value); }

    private:
        std::shared_ptr<const T> m_Value;
    };

    // NotificationManager.IMPORTANCE_*.
    inline constexpr int kImportanceUnspecified = -1000, kImportanceNone = 0, kImportanceMin = 1, kImportanceLow = 2, kImportanceDefault = 3,
                         kImportanceHigh = 4, kImportanceMax = 5;

    // Notification.VISIBILITY_*: what the lock screen shows of a notification.
    enum class NotificationVisibility : std::int8_t {
        Secret = -1,    // nothing
        Private = 0,    // that it exists; its publicVersion, or a redacted form
        Public = 1,     // all of it
    };
    inline constexpr int kVisibilityNoOverride = -1000;   // NotificationListenerService.Ranking.VISIBILITY_NO_OVERRIDE

    // android.media.AudioAttributes associated with a notification channel's sound.
    struct NotificationAudioAttributes {
        int usage = 5;       // USAGE_NOTIFICATION
        int contentType = 4; // CONTENT_TYPE_SONIFICATION
        int flags = 0;
        int allowedCapturePolicy = 1;
        int spatializationBehavior = 0; // Android 12L+
        bool operator==(const NotificationAudioAttributes&) const = default;
    };

    // NotificationChannelCompat. Once created, a channel's importance, sound, lights, vibration
    // and badge belong to the user: creating it again changes only its name, description and
    // group (and lowers its importance, while the user has not changed it).
    struct NotificationChannel {
        static constexpr const char* kDefaultChannelId = "miscellaneous";
        std::string id, name, description;
        int importance = kImportanceDefault;
        std::string groupId;                       // a NotificationChannelGroup's id
        bool showBadge = true;                     // a launcher badge (dot) for its notifications
        bool lights = false;
        std::uint32_t lightColor = 0;              // ARGB; 0: the device's
        bool vibration = false;
        std::vector<std::int64_t> vibrationPattern;   // off, on, off, ... milliseconds (vibration on)
        // nullopt: the default notification sound; "": silent; otherwise a sound's URI.
        std::optional<std::string> sound;
        std::optional<NotificationAudioAttributes> audioAttributes; // absent: platform defaults on creation
        int lockscreenVisibility = kVisibilityNoOverride;   // or a NotificationVisibility
        // A conversation's own channel (setConversationId): its parent channel, and the
        // conversation's shortcut id.
        std::string parentChannelId, conversationId;
        // Read back from the system only.
        bool canBubble = false, canBypassDnd = false, importantConversation = false;
        bool operator==(const NotificationChannel&) const = default;
    };

    // NotificationChannelGroupCompat: channels shown together in the app's settings.
    struct NotificationChannelGroup {
        std::string id, name, description;
        // Read back from the system only.
        bool blocked = false;
        std::vector<NotificationChannel> channels;
        bool operator==(const NotificationChannelGroup&) const = default;
    };

    // RemoteInput: an action's inline reply, typed or chosen from `choices`.
    struct RemoteInput {
        enum class EditChoices : std::uint8_t { Auto, Disabled, Enabled };   // EDIT_CHOICES_BEFORE_SENDING_*
        std::string label;                        // the reply field's hint
        std::vector<std::string> choices;         // suggested replies
        bool allowFreeFormInput = true;           // false: only choices (and data types)
        EditChoices editChoicesBeforeSending = EditChoices::Auto;
        // MIME types the reply may be instead of text (images, ...): the handler gets content URIs.
        std::vector<std::string> allowedDataTypes;
        bool operator==(const RemoteInput&) const = default;
    };

    // NotificationCompat.Action.SEMANTIC_ACTION_*: what an action does, for assistants and
    // smart replies.
    enum class SemanticAction : std::uint8_t {
        None, Reply, MarkAsRead, MarkAsUnread, Delete, Archive, Mute, Unmute, ThumbsUp, ThumbsDown, Call
    };

    // NotificationCompat.Action.EMPHASIS_* and STYLE_*: hints for a promoted notification's
    // buttons (Android 17+).
    enum class ActionEmphasis : std::uint8_t { Auto, Primary, Secondary };
    enum class ActionStyle : std::uint8_t { Auto, TextOnly, IconAndText, IconOnly };

    struct NotificationAction {
        std::string title;
        // With no handler, the deep link the app opens with; with one, given to it.
        std::string data;
        std::string icon;   // a drawable in the app's res/ by name (shown on some surfaces)
        // A registered NotificationActionRegistration: the action runs it without opening the app.
        std::string handler;
        std::optional<RemoteInput> reply;   // asks for a reply first (needs a handler)
        SemanticAction semanticAction = SemanticAction::None;
        bool allowGeneratedReplies = true;    // the system may suggest replies (Smart Reply)
        bool contextual = false;              // a system-suggested-style chip (needs a handler or data)
        bool authenticationRequired = false;  // the device must be unlocked first (Android 12+)
        bool showsUserInterface = true;       // false: it only works in the background
        ActionEmphasis emphasisHint = ActionEmphasis::Auto;
        ActionStyle styleHint = ActionStyle::Auto;
        bool operator==(const NotificationAction&) const = default;
    };

    // MessagingStyle.Message: a line of a conversation; no person is the user's own message.
    struct NotificationMessage {
        std::string text;
        std::int64_t timestampMillis = 0;
        std::optional<Person> person;
        // An image (or other data) the message shows: its MIME type and content URI.
        std::string dataMimeType, dataUri;
        bool operator==(const NotificationMessage&) const = default;
    };

    // MessagingStyle: a chat's latest messages. With a conversation shortcut (shortcutId) the
    // notification shows in the conversations section and can be a bubble.
    struct MessagingStyle {
        Person user;                     // the device's user; needs a name
        std::string conversationTitle;   // a group's name
        bool groupConversation = false;
        std::vector<NotificationMessage> messages;   // oldest first; the system shows the last 25
        // Earlier messages for context (in a reply's history), not shown in the notification.
        std::vector<NotificationMessage> historicMessages;
        bool operator==(const MessagingStyle&) const = default;
    };

    // BigPictureStyle: a large image when expanded.
    struct BigPictureStyle {
        // A drawable in the app's res/ by name, a file path or a content URI.
        std::string picture;
        std::string contentDescription;
        // Replaces the large icon when expanded: nullopt keeps it, "" hides it.
        std::optional<std::string> largeIcon;
        bool showBigPictureWhenCollapsed = false;
        bool operator==(const BigPictureStyle&) const = default;
    };

    // Where a call's button goes: a deep link to open, or a handler to run (as an action's).
    struct NotificationTarget {
        std::string data;
        std::string handler;
        bool operator==(const NotificationTarget&) const = default;
    };

    // CallStyle: an incoming, ongoing or screened call. The system shows it only for a
    // foreground service, a user-initiated job, or with fullScreenData.
    struct CallStyle {
        enum class Type : std::uint8_t { Incoming = 1, Ongoing, Screening };   // CALL_TYPE_*
        Type type = Type::Incoming;
        Person caller;                    // needs a name
        NotificationTarget answer;        // incoming and screening calls
        NotificationTarget decline;       // incoming calls
        NotificationTarget hangUp;        // ongoing and screening calls
        bool video = false;
        std::string verificationText;     // "Verified caller", ...
        std::string verificationIcon;     // a drawable in res/ by name
        std::uint32_t answerButtonColor = 0, declineButtonColor = 0;   // ARGB hints; 0: the system's
        bool operator==(const CallStyle&) const = default;
    };

    // NotificationCompat.SEMANTIC_STYLE_*: how a promoted notification colours a part.
    enum class SemanticStyle : std::uint8_t { Unspecified, Info, Safe, Caution, Danger };

    // ProgressStyle: a journey's progress (a ride, a delivery) along segments, with points at
    // its stops. Android 16+; before, a plain progress bar of the same progress.
    struct ProgressStyle {
        struct Segment {
            int length = 0;
            int id = 0;
            std::uint32_t color = 0;   // ARGB; 0: the default
            SemanticStyle semanticStyle = SemanticStyle::Unspecified;
            bool operator==(const Segment&) const = default;
        };
        struct Point {
            int position = 0;          // along the segments' lengths
            int id = 0;
            std::uint32_t color = 0;
            SemanticStyle semanticStyle = SemanticStyle::Unspecified;
            bool operator==(const Point&) const = default;
        };
        std::vector<Segment> segments;   // none: one of length 100
        std::vector<Point> points;
        int progress = 0;
        bool indeterminate = false;
        bool styledByProgress = true;    // the part reached is coloured, the rest muted
        // Drawables in res/ by name: the tracker moving along, and the bar's ends.
        std::string trackerIcon, startIcon, endIcon;
        // getProgressMax: the segments' total length (100 without segments).
        int ProgressMax() const;
        bool operator==(const ProgressStyle&) const = default;
    };

    // MetricStyle: a few labelled values (a score, a timer, a temperature). Android 17+;
    // before, the notification shows without them.
    struct NotificationMetric {
        enum class Kind : std::uint8_t { Int, Float, Text, Date, Time, Timer, Stopwatch };
        Kind kind = Kind::Text;
        std::string label;
        SemanticStyle semanticStyle = SemanticStyle::Unspecified;
        std::string unit;                // Int, Float and Text
        std::int64_t intValue = 0;       // Int
        float floatValue = 0;            // Float
        int minFractionDigits = 0, maxFractionDigits = 2;   // Float (0-6)
        std::string text;                // Text
        int year = 0, month = 1, day = 1;   // Date
        int hour = 0, minute = 0, second = 0;   // Time
        // Date: FORMAT_AUTOMATIC 0, LONG_DATE 1, SHORT_DATE 2; Timer / Stopwatch: ADAPTIVE 1,
        // CHRONOMETER 2.
        int format = 0;
        // Timer / Stopwatch: running from this wall-clock time (a timer counts down to it, a
        // stopwatch up from it), or paused at this many milliseconds when pausedMillis >= 0.
        std::int64_t zeroTimeMillis = 0;
        std::int64_t pausedMillis = -1;
        // Timer / Stopwatch: when >= 0, the zero time on SystemClock.elapsedRealtime's clock
        // (CLOCK_BOOTTIME, in ms) instead of zeroTimeMillis, so wall-clock changes don't move it.
        std::int64_t zeroElapsedRealtimeMillis = -1;
        bool operator==(const NotificationMetric&) const = default;
    };
    struct MetricStyle {
        static constexpr int kMetricIndexNone = -1;
        std::vector<NotificationMetric> metrics;   // at least one
        int criticalMetric = 0;                    // the one shown when space is short
        bool operator==(const MetricStyle&) const = default;
    };

    // BubbleMetadata: the conversation floats as a bubble that opens an activity in a small
    // window. With shortcutId the bubble opens that conversation shortcut's intent; without, the
    // app's launcher activity at `data`, with `icon` (empty: the app's). The activity needs
    // android:resizeableActivity="true" and android:allowEmbedded="true".
    struct BubbleMetadata {
        std::string shortcutId;
        std::string data;
        std::string icon;
        int desiredHeightDp = 0;           // 0: the system's
        std::string desiredHeightResource; // a dimen in res/ by name, instead of desiredHeightDp
        bool autoExpand = false;           // opens expanded (when the app is in the foreground)
        bool suppressNotification = false; // only the bubble, no notification in the shade
        NotificationTarget dismissed;      // run when the bubble is dismissed (a handler's)
        bool operator==(const BubbleMetadata&) const = default;
    };

    // Notification.CATEGORY_* the system uses to rank and filter.
    inline constexpr const char* kNotificationCategoryMessage = "msg", *kNotificationCategoryCall = "call",
                                 *kNotificationCategoryEmail = "email", *kNotificationCategorySocial = "social",
                                 *kNotificationCategoryAlarm = "alarm", *kNotificationCategoryReminder = "reminder",
                                 *kNotificationCategoryEvent = "event", *kNotificationCategoryProgress = "progress",
                                 *kNotificationCategoryNavigation = "navigation", *kNotificationCategoryTransport = "transport";

    // NotificationCompat.GROUP_ALERT_*: which of a group's notifications sound.
    enum class GroupAlertBehavior : std::uint8_t { All, Summary, Children };
    // NotificationCompat.BADGE_ICON_*: the icon a launcher badge shows.
    enum class BadgeIconType : std::uint8_t { None, Small, Large };

    struct Notification {
        int id = 0;
        std::string tag;                 // with id, which notification an update replaces
        std::string channelId;
        std::string title, text;
        std::string subText;             // the header's extra line (an account, a category)
        // A drawable in the app's res/ by name: the status bar icon (white on transparent).
        // Empty: the app's launcher icon.
        std::string smallIcon;
        // The picture beside the text (a contact's photo): a drawable in res/ by name, a file path
        // or a content URI.
        std::string largeIcon;
        std::string data;                // the deep link a tap opens; empty: the app as it was
        std::string handler;             // a tap runs this handler (given data) instead
        // The user dismissed it (swiped, or cleared all): runs this handler, given deleteData.
        std::string deleteHandler, deleteData;
        // Opens at once over the lock screen or as a heads-up (an alarm, a call): a deep link.
        // Needs android.permission.USE_FULL_SCREEN_INTENT (CanUseFullScreenIntent).
        std::string fullScreenData;
        bool autoCancel = true;          // goes when tapped
        bool ongoing = false;            // cannot be swiped away (progress, playback)
        // Sounds and vibrates only the first time; updates (progress) arrive quietly. A
        // notification's sound itself is its channel's (its importance).
        bool onlyAlertOnce = false;
        bool silent = false;             // never sounds or vibrates, whatever the channel
        bool localOnly = false;          // not bridged to other devices (a watch)
        // A progress bar: max 0 hides it; indeterminate ignores progress.
        int progress = 0, progressMax = 0;
        bool indeterminate = false;
        // Notifications of a group bundle under its summary (one with groupSummary set), which
        // shows when the group collapses (NotificationCompat.setGroup / setGroupSummary).
        std::string group;
        bool groupSummary = false;
        GroupAlertBehavior groupAlertBehavior = GroupAlertBehavior::All;
        std::string sortKey;             // orders a group's notifications (lexicographically)
        std::int64_t whenMillis = 0;     // shown with the notification; 0: when posted
        bool showWhen = true;
        bool usesChronometer = false;    // `when` as a running timer
        bool chronometerCountDown = false;
        std::int64_t timeoutAfterMillis = 0;   // cancelled after this long; 0: never
        std::uint32_t color = 0;         // ARGB accent; 0: the system's
        bool colorized = false;          // the whole notification in `color` (ongoing ones)
        NotificationVisibility visibility = NotificationVisibility::Private;
        Boxed<Notification> publicVersion;   // what a locked screen shows of a private one
        std::string ticker;              // announced by accessibility services when posted
        std::string settingsText;        // the link to the app's notification settings
        BadgeIconType badgeIconType = BadgeIconType::None;
        // Asks to be promoted to a live update (status chip, lock screen; Android 16+), with
        // its short text for the chip.
        bool requestPromotedOngoing = false;
        std::string shortCriticalText;
        bool allowSystemGeneratedContextualActions = true;
        std::vector<NotificationAction> actions;   // up to 3 shown
        // Actions only other surfaces (a watch, Android Auto) offer: a reply, mark as read.
        std::vector<NotificationAction> invisibleActions;
        // The replies sent, newest first, shown while the app answers a reply.
        std::vector<std::string> remoteInputHistory;
        // Styles, the first set wins: messaging, call, progressStyle, metrics, bigPicture,
        // inboxLines, bigText.
        std::optional<MessagingStyle> messaging;
        std::optional<CallStyle> call;
        std::optional<ProgressStyle> progressStyle;
        std::optional<MetricStyle> metrics;
        std::optional<BigPictureStyle> bigPicture;
        std::vector<std::string> inboxLines;   // InboxStyle: up to 5 lines when expanded
        std::string bigText;             // BigTextStyle: the expanded text
        // Big text, inbox and big picture styles: the expanded title, and a line below.
        std::string bigContentTitle, summaryText;
        // The conversation shortcut it belongs to (a long-lived one; see Shortcut::isConversation).
        std::string shortcutId;
        std::string locusId;
        std::string category;            // kNotificationCategory*
        std::vector<Person> people;      // who it is about (addPerson), for ranking and Do Not Disturb
        std::optional<BubbleMetadata> bubble;
        bool operator==(const Notification&) const = default;
    };

    // NotificationManagerCompat.NotificationWithIdAndTag is a Notification (its id and tag).

    // A handler's call: which notification, the action's data, and the reply if it asked for one.
    struct NotificationActionEvent {
        int notificationId = 0;
        std::string tag;
        std::string handler;
        std::string data;
        std::optional<std::string> reply;   // the typed or chosen reply
        bool replyFromChoice = false;       // RemoteInput.SOURCE_CHOICE
        // A data reply (allowedDataTypes): MIME type and content URI pairs.
        std::vector<std::pair<std::string, std::string>> replyData;
        bool operator==(const NotificationActionEvent&) const = default;
    };
    using NotificationActionHandler = kiln::Function<void(const NotificationActionEvent&)>;
    void RegisterNotificationActionHandler(std::string name, NotificationActionHandler handler);
    struct NotificationActionRegistration {
        NotificationActionRegistration(std::string name, NotificationActionHandler handler) {
            RegisterNotificationActionHandler(std::move(name), std::move(handler));
        }
    };

    // A notification shown now (StatusBarNotification).
    struct ActiveNotification {
        int id = 0;
        std::string tag, channelId, group;
        std::int64_t postTimeMillis = 0;
        bool operator==(const ActiveNotification&) const = default;
    };

    // NotificationManager.INTERRUPTION_FILTER_*: Do Not Disturb's state.
    inline constexpr int kInterruptionFilterUnknown = 0, kInterruptionFilterAll = 1, kInterruptionFilterPriority = 2,
                         kInterruptionFilterNone = 3, kInterruptionFilterAlarms = 4;

    bool CreateNotificationChannel(const NotificationChannel& channel);
    void CreateNotificationChannels(const std::vector<NotificationChannel>& channels);
    void DeleteNotificationChannel(const std::string& id);
    // Deletes every channel whose id is not listed (conversation channels follow their parent).
    void DeleteUnlistedNotificationChannels(const std::vector<std::string>& keep);
    // As the system has it now (the user's importance, sound, ...); nullopt: no such channel.
    // With a conversation id, that conversation's channel under the parent, else the parent.
    std::optional<NotificationChannel> GetNotificationChannel(const std::string& id, const std::string& conversationId = {});
    std::vector<NotificationChannel> GetNotificationChannels();
    bool CreateNotificationChannelGroup(const NotificationChannelGroup& group);
    void CreateNotificationChannelGroups(const std::vector<NotificationChannelGroup>& groups);
    void DeleteNotificationChannelGroup(const std::string& id);
    std::optional<NotificationChannelGroup> GetNotificationChannelGroup(const std::string& id);
    std::vector<NotificationChannelGroup> GetNotificationChannelGroups();

    // Posts or updates (same id and tag). False when notifications are off for the app, the
    // channel does not exist, the notification is invalid (a messaging or call style without a
    // name, a metric style without metrics), or off Android.
    bool Notify(const Notification& notification);
    // Posts several (NotificationManagerCompat.notify(List)); false when any was not posted.
    bool Notify(const std::vector<Notification>& notifications);
    void CancelNotification(int id, const std::string& tag = {});
    void CancelAllNotifications();
    std::vector<ActiveNotification> GetActiveNotifications();
    // NotificationManager.areNotificationsEnabled (the permission and the user's switch).
    bool AreNotificationsEnabled();
    // The app's importance (kImportanceNone when blocked; kImportanceUnspecified off Android).
    int GetNotificationImportance();
    int GetCurrentInterruptionFilter();
    // Whether fullScreenData opens full screen (Android 14+ asks the user for it).
    bool CanUseFullScreenIntent();
    // Whether requestPromotedOngoing can promote (Android 16+; the user's switch).
    bool CanPostPromotedNotifications();

    // NotificationCompat.hasPromotableCharacteristics: whether the system may promote it to a live
    // update (Android 16+; asks the platform, whose rules are its version's). False before.
    bool HasPromotableCharacteristics(const Notification& notification);
    // NotificationManagerCompat.getEnabledListenerPackages: the apps with notification access.
    std::vector<std::string> GetEnabledNotificationListenerPackages();

    // Runs the handler an action names (the platform calls it).
    void DispatchNotificationAction(const NotificationActionEvent& event);

    struct NotificationHost {
        kiln::Function<bool(const NotificationChannel&)> createChannel;
        kiln::Function<void(const std::string&)> deleteChannel;
        kiln::Function<std::vector<NotificationChannel>()> channels;
        kiln::Function<std::optional<NotificationChannel>(const std::string&, const std::string&)> channel;
        kiln::Function<bool(const NotificationChannelGroup&)> createGroup;
        kiln::Function<void(const std::string&)> deleteGroup;
        kiln::Function<std::vector<NotificationChannelGroup>()> groups;
        kiln::Function<bool(const Notification&)> notify;
        kiln::Function<void(int, const std::string&)> cancel;
        kiln::Function<void()> cancelAll;
        kiln::Function<std::vector<ActiveNotification>()> active;
        kiln::Function<bool()> enabled;
        kiln::Function<int()> importance;
        kiln::Function<int()> interruptionFilter;
        kiln::Function<bool()> canUseFullScreenIntent;
        kiln::Function<bool()> canPostPromoted;
        kiln::Function<bool(const Notification&)> promotable;
        // Settings.Secure enabled_notification_listeners: flattened component names, ':' apart.
        kiln::Function<std::string()> enabledListeners;
    };
    void SetNotificationHost(NotificationHost host);

    namespace detail {
        // The platform's arguments (kiln/jvm/Codec.h's format; KilnNotifications decodes them).
        std::vector<std::uint8_t> EncodeNotification(const Notification& n);
        std::vector<std::uint8_t> EncodeChannel(const NotificationChannel& c);
        NotificationChannel DecodeChannel(std::span<const std::uint8_t> bytes);
        std::vector<std::uint8_t> EncodeChannelGroup(const NotificationChannelGroup& g);
        NotificationChannelGroup DecodeChannelGroup(std::span<const std::uint8_t> bytes);
        NotificationActionEvent DecodeActionEvent(std::span<const std::uint8_t> bytes);
        std::vector<std::uint8_t> EncodeActionEvent(const NotificationActionEvent& e);   // for tests
        // The packages of enabled_notification_listeners' components (ComponentName.unflattenFromString).
        std::vector<std::string> ListenerPackages(std::string_view setting);
    }

}
