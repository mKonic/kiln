// Notifications: the checks before the host, and what reaches it.
#include "Check.h"

#include "kiln/ui/Notifications.h"

#include <limits>

using namespace kiln;
using namespace kiln::ui;

TEST(NotificationsCheckTheirChannelAndReachTheHost) {
    SetNotificationHost({});
    CHECK(!Notify({ .id = 1, .channelId = "c" }) && !AreNotificationsEnabled());
    std::vector<NotificationChannel> channels;
    std::vector<Notification> posted;
    std::vector<std::pair<int, std::string>> cancelled;
    SetNotificationHost({
        .createChannel = [&](const NotificationChannel& c) { channels.push_back(c); return true; },
        .notify = [&](const Notification& n) { posted.push_back(n); return true; },
        .cancel = [&](int id, const std::string& tag) { cancelled.emplace_back(id, tag); },
        .enabled = [] { return true; },
    });
    CHECK(!CreateNotificationChannel({ .id = "sync" }));   // a channel needs a name
    CHECK(CreateNotificationChannel({ .id = "sync", .name = "Sync", .importance = kImportanceLow }));
    CHECK(!Notify({ .id = 1, .title = "no channel" }));
    CHECK(Notify({ .id = 2, .channelId = "sync", .title = "Syncing", .onlyAlertOnce = true, .progress = 3, .progressMax = 10,
                   .actions = { { .title = "Open", .data = "notes://sync" } } }));
    CancelNotification(2, "t");
    CHECK(channels.size() == 1 && channels[0].importance == kImportanceLow);
    CHECK(posted.size() == 1 && posted[0].progressMax == 10 && posted[0].actions.size() == 1 && posted[0].actions[0].data == "notes://sync");
    CHECK(cancelled == (std::vector<std::pair<int, std::string>>{ { 2, "t" } }) && AreNotificationsEnabled());
    SetNotificationHost({});
}

TEST(ConversationNotificationsAndBubbles) {
    std::vector<Notification> posted;
    SetNotificationHost({ .notify = [&](const Notification& n) { posted.push_back(n); return true; } });
    const Person ada{ .name = "Ada", .key = "u1", .important = true };
    Notification chat{ .id = 3, .channelId = "chats", .shortcutId = "chat-u1", .category = kNotificationCategoryMessage,
                       .bubble = BubbleMetadata{ .shortcutId = "chat-u1", .desiredHeightDp = 400 } };
    chat.messaging = MessagingStyle{ .user = { .name = "Me" },
                                     .messages = { { .text = "Hi", .timestampMillis = 1000, .person = ada }, { .text = "Hello", .timestampMillis = 2000 } } };
    CHECK(Notify(chat));
    CHECK(posted.size() == 1 && posted[0].messaging->messages[0].person == ada && !posted[0].messaging->messages[1].person &&
          posted[0].bubble->desiredHeightDp == 400 && posted[0].shortcutId == "chat-u1");
    // MessagingStyle needs the user's name.
    chat.messaging->user.name.clear();
    CHECK(!Notify(chat) && posted.size() == 1);
    SetNotificationHost({});
}

TEST(NotificationStylesAreCheckedBeforeTheHost) {
    std::vector<Notification> posted;
    SetNotificationHost({ .notify = [&](const Notification& n) { posted.push_back(n); return true; } });
    // CallStyle needs the caller's name; MetricStyle at least one metric (MetricStyle.validate).
    Notification call{ .id = 4, .channelId = "calls", .call = CallStyle{ .answer = { .handler = "answer" }, .decline = { .data = "app://decline" } } };
    CHECK(!Notify(call));
    call.call->caller.name = "Ada";
    CHECK(Notify(call));
    Notification score{ .id = 5, .channelId = "scores", .metrics = MetricStyle{} };
    CHECK(!Notify(score));
    score.metrics->metrics.push_back({ .kind = NotificationMetric::Kind::Int, .label = "Home", .intValue = 2 });
    CHECK(Notify(score));
    // A reply goes to a handler: an action asking for one without a handler is refused.
    Notification ask{ .id = 6, .channelId = "chats", .actions = { { .title = "Reply", .reply = RemoteInput{ .label = "Message" } } } };
    CHECK(!Notify(ask));
    ask.actions[0].handler = "reply";
    CHECK(Notify(ask));
    // So is its public version, checked as a notification of its own.
    Notification locked{ .id = 7, .channelId = "chats", .visibility = NotificationVisibility::Private,
                         .publicVersion = Notification{ .channelId = "chats", .call = CallStyle{} } };
    CHECK(!Notify(locked));
    locked.publicVersion = Notification{ .title = "New message" };
    CHECK(Notify(locked) && posted.back().publicVersion->title == "New message");
    CHECK(Notify(std::vector<Notification>{ ask, locked }) && !Notify(std::vector<Notification>{ ask, score, Notification{ .id = 9 } }));
    // Boxed copies compare by value.
    Notification copy = locked;
    copy.publicVersion = Notification{ .title = "New message" };
    CHECK(copy == locked);
    copy.publicVersion = Notification{ .title = "Other" };
    CHECK(!(copy == locked));
    SetNotificationHost({});
}

TEST(NotificationProgressStyleMaxFollowsItsSegments) {
    // ProgressStyle.getProgressMax: the positive lengths' sum, 100 without any or on overflow.
    CHECK(ProgressStyle{}.ProgressMax() == 100);
    CHECK((ProgressStyle{ .segments = { { .length = 0 }, { .length = -3 } } }).ProgressMax() == 100);
    CHECK((ProgressStyle{ .segments = { { .length = 30 }, { .length = 0 }, { .length = 50 } } }).ProgressMax() == 80);
    CHECK((ProgressStyle{ .segments = { { .length = std::numeric_limits<int>::max() }, { .length = 1 } } }).ProgressMax() == 100);
}

TEST(NotificationActionsReachTheirHandlers) {
    std::vector<NotificationActionEvent> got;
    RegisterNotificationActionHandler("test.reply", [&](const NotificationActionEvent& e) { got.push_back(e); });
    NotificationActionEvent e{ .notificationId = 12, .tag = "chat", .handler = "test.reply", .data = "chat/42", .reply = "On my way",
                               .replyFromChoice = true, .replyData = { { "image/png", "content://media/1" } } };
    // The platform's bytes (KilnNotifications.handle writes them in this order).
    NotificationActionEvent decoded = ui::detail::DecodeActionEvent(ui::detail::EncodeActionEvent(e));
    CHECK(decoded == e);
    DispatchNotificationAction(decoded);
    CHECK(got.size() == 1 && got[0].reply == "On my way" && got[0].replyData.size() == 1);
    // No reply (a plain action) is not an empty reply.
    NotificationActionEvent tap{ .notificationId = 3, .handler = "test.reply", .data = "x" };
    CHECK(!ui::detail::DecodeActionEvent(ui::detail::EncodeActionEvent(tap)).reply);
    // An unknown handler is logged, not run.
    DispatchNotificationAction({ .handler = "nobody" });
    CHECK(got.size() == 1);
}

TEST(NotificationChannelsAndGroupsRoundTrip) {
    NotificationChannel c{ .id = "alerts", .name = "Alerts", .description = "Urgent", .importance = kImportanceHigh, .groupId = "work",
                           .showBadge = false, .lights = true, .lightColor = 0xFFFF0000, .vibration = true, .vibrationPattern = { 0, 250, 100, 250 },
                           .sound = std::string(), .audioAttributes = NotificationAudioAttributes{4, 1, 1, 2, 1},
                           .lockscreenVisibility = int(NotificationVisibility::Secret), .parentChannelId = "chats",
                           .conversationId = "u1", .canBubble = true, .importantConversation = true };
    CHECK(ui::detail::DecodeChannel(ui::detail::EncodeChannel(c)) == c);
    NotificationChannel d{ .id = "default", .name = "Default" };
    CHECK(ui::detail::DecodeChannel(ui::detail::EncodeChannel(d)) == d && !d.sound);   // nullopt: the default sound
    NotificationChannelGroup g{ .id = "work", .name = "Work", .blocked = true, .channels = { c, d } };
    CHECK(ui::detail::DecodeChannelGroup(ui::detail::EncodeChannelGroup(g)) == g);

    std::vector<NotificationChannel> live = { d, c, { .id = "old", .name = "Old" }, { .id = "chat-u2", .name = "U2", .parentChannelId = "alerts" },
                                              { .id = NotificationChannel::kDefaultChannelId, .name = "Misc" } };
    std::vector<std::string> deleted;
    SetNotificationHost({
        .deleteChannel = [&](const std::string& id) { deleted.push_back(id); },
        .channels = [&] { return live; },
        .groups = [&] { return std::vector<NotificationChannelGroup>{ g }; },
    });
    // deleteUnlistedNotificationChannels: the default channel stays, conversations follow their parent.
    DeleteUnlistedNotificationChannels({ "alerts" });
    CHECK(deleted == (std::vector<std::string>{ "default", "old" }));
    CHECK(GetNotificationChannelGroup("work")->channels.size() == 2 && !GetNotificationChannelGroup("home"));
    CHECK(!CreateNotificationChannelGroup({ .id = "nameless" }));
    SetNotificationHost({});
    CHECK(GetNotificationImportance() == kImportanceUnspecified && GetActiveNotifications().empty() && !GetNotificationChannel("alerts"));
}

TEST(NotificationListenerPackagesComeFromTheSetting) {
    // getEnabledListenerPackages: each "package/class" component's package, once; others dropped.
    CHECK(ui::detail::ListenerPackages("com.a/.Listener:com.b/com.b.L:com.a/.Other:bad:com.c/::") ==
          (std::vector<std::string>{ "com.a", "com.b" }));
    CHECK(ui::detail::ListenerPackages("").empty());
    SetNotificationHost({ .promotable = [](const Notification&) { return true; },
                          .enabledListeners = [] { return std::string("com.x/.L"); } });
    CHECK(GetEnabledNotificationListenerPackages() == std::vector<std::string>{ "com.x" });
    CHECK(HasPromotableCharacteristics({ .id = 1, .channelId = "c", .ongoing = true }) && !HasPromotableCharacteristics({ .id = 1 }));
    SetNotificationHost({});
    CHECK(!HasPromotableCharacteristics({ .id = 1, .channelId = "c" }));
}
