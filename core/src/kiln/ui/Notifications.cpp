#include "kiln/ui/Notifications.h"
#include "kiln/PlatformPart.h"

#include "kiln/jvm/Codec.h"
#include "kiln/Log.h"

#include <algorithm>
#include <limits>
#include <map>
#include <mutex>

namespace kiln::ui {

    namespace {
        NotificationHost& Host() {
            KILN_PLATFORM_PART_AT_START(notifications);
            static auto* h = new NotificationHost;
            return *h;
        }

        std::mutex& RegistryMutex() { static auto* m = new std::mutex; return *m; }
        std::map<std::string, NotificationActionHandler, std::less<>>& Registry() {
            static auto* r = new std::map<std::string, NotificationActionHandler, std::less<>>;
            return *r;
        }

        // The style a notification shows: the first set (KilnNotifications' style codes).
        enum StyleCode : std::int32_t { kNone, kMessaging, kCall, kProgress, kMetric, kBigPicture, kInbox, kBigText };
        StyleCode StyleOf(const Notification& n) {
            if (n.messaging) return kMessaging;
            if (n.call) return kCall;
            if (n.progressStyle) return kProgress;
            if (n.metrics) return kMetric;
            if (n.bigPicture) return kBigPicture;
            if (!n.inboxLines.empty()) return kInbox;
            if (!n.bigText.empty()) return kBigText;
            return kNone;
        }

        // Why a notification cannot be posted; empty when it can.
        std::string Invalid(const Notification& n) {
            if (n.channelId.empty()) return "no channel";   // Android 8+ drops a notification without one
            // MessagingStyle(Person) and CallStyle refuse a person without a name.
            switch (StyleOf(n)) {
                case kMessaging:
                    if (n.messaging->user.name.empty()) return "a messaging style's user has no name";
                    break;
                case kCall:
                    if (n.call->caller.name.empty()) return "a call style's caller has no name";
                    break;
                case kMetric:
                    if (n.metrics->metrics.empty()) return "a metric style has no metrics";   // MetricStyle.validate
                    break;
                default: break;
            }
            for (const auto* actions : { &n.actions, &n.invisibleActions })
                for (const NotificationAction& a : *actions)
                    if (a.reply && a.handler.empty()) return "action \"" + a.title + "\" asks for a reply but has no handler";
            if (n.publicVersion) {
                if (std::string why = n.publicVersion->channelId.empty() ? std::string() : Invalid(*n.publicVersion); !why.empty())
                    return "its public version: " + why;
            }
            return {};
        }

        void Write(jvm::Writer& w, const Person& p) {
            w.Str(p.name);
            w.Str(p.key);
            w.Str(p.uri);
            w.Str(p.icon);
            w.Bool(p.bot);
            w.Bool(p.important);
        }
        void Write(jvm::Writer& w, const NotificationTarget& t) {
            w.Str(t.data);
            w.Str(t.handler);
        }
        void WriteStrings(jvm::Writer& w, const std::vector<std::string>& v) {
            w.I32(std::int32_t(v.size()));
            for (const std::string& s : v) w.Str(s);
        }
        void Write(jvm::Writer& w, const NotificationAction& a) {
            w.Str(a.title);
            w.Str(a.data);
            w.Str(a.icon);
            w.Str(a.handler);
            w.Bool(a.reply.has_value());
            if (a.reply) {
                w.Str(a.reply->label);
                WriteStrings(w, a.reply->choices);
                w.Bool(a.reply->allowFreeFormInput);
                w.I32(std::int32_t(a.reply->editChoicesBeforeSending));
                WriteStrings(w, a.reply->allowedDataTypes);
            }
            w.I32(std::int32_t(a.semanticAction));
            w.Bool(a.allowGeneratedReplies);
            w.Bool(a.contextual);
            w.Bool(a.authenticationRequired);
            w.Bool(a.showsUserInterface);
            w.I32(std::int32_t(a.emphasisHint));
            w.I32(std::int32_t(a.styleHint));
        }
        void Write(jvm::Writer& w, const NotificationMessage& m) {
            w.Str(m.text);
            w.I64(m.timestampMillis);
            w.Bool(m.person.has_value());
            if (m.person) Write(w, *m.person);
            w.Str(m.dataMimeType);
            w.Str(m.dataUri);
        }
        template<typename T>
        void WriteAll(jvm::Writer& w, const std::vector<T>& v) {
            w.I32(std::int32_t(v.size()));
            for (const T& x : v) Write(w, x);
        }

        void WriteChannel(jvm::Writer& w, const NotificationChannel& c) {
            w.Str(c.id);
            w.Str(c.name);
            w.Str(c.description);
            w.I32(c.importance);
            w.Str(c.groupId);
            w.Bool(c.showBadge);
            w.Bool(c.lights);
            w.I32(std::int32_t(c.lightColor));
            w.Bool(c.vibration);
            w.I32(std::int32_t(c.vibrationPattern.size()));
            for (std::int64_t v : c.vibrationPattern) w.I64(v);
            w.I32(!c.sound ? 0 : c.sound->empty() ? 1 : 2);
            w.Str(c.sound.value_or(""));
            w.Bool(c.audioAttributes.has_value());
            if (const auto& a = c.audioAttributes) {
                w.I32(a->usage);
                w.I32(a->contentType);
                w.I32(a->flags);
                w.I32(a->allowedCapturePolicy);
                w.I32(a->spatializationBehavior);
            }
            w.I32(c.lockscreenVisibility);
            w.Str(c.parentChannelId);
            w.Str(c.conversationId);
            w.Bool(c.canBubble);
            w.Bool(c.canBypassDnd);
            w.Bool(c.importantConversation);
        }
        NotificationChannel ReadChannel(jvm::Reader& r) {
            NotificationChannel c;
            c.id = r.Str();
            c.name = r.Str();
            c.description = r.Str();
            c.importance = r.I32();
            c.groupId = r.Str();
            c.showBadge = r.Bool();
            c.lights = r.Bool();
            c.lightColor = std::uint32_t(r.I32());
            c.vibration = r.Bool();
            for (std::int32_t i = 0, n = r.I32(); i < n; ++i) c.vibrationPattern.push_back(r.I64());
            const std::int32_t soundKind = r.I32();
            std::string uri = r.Str();
            if (soundKind == 1) c.sound = std::string();
            else if (soundKind == 2) c.sound = std::move(uri);
            if (r.Bool()) c.audioAttributes = NotificationAudioAttributes{r.I32(), r.I32(), r.I32(), r.I32(), r.I32()};
            c.lockscreenVisibility = r.I32();
            c.parentChannelId = r.Str();
            c.conversationId = r.Str();
            c.canBubble = r.Bool();
            c.canBypassDnd = r.Bool();
            c.importantConversation = r.Bool();
            return c;
        }
    }

    int ProgressStyle::ProgressMax() const {
        // getProgressMax: the positive lengths' sum; 100 without any, or when it overflows.
        constexpr int kDefault = 100;
        std::int64_t total = 0;
        int valid = 0;
        for (const Segment& s : segments) {
            if (s.length <= 0) continue;
            total += s.length;
            if (total > std::numeric_limits<int>::max()) return kDefault;
            ++valid;
        }
        return valid == 0 ? kDefault : int(total);
    }

    void RegisterNotificationActionHandler(std::string name, NotificationActionHandler handler) {
        std::lock_guard lock(RegistryMutex());
        Registry()[std::move(name)] = std::move(handler);
    }

    void DispatchNotificationAction(const NotificationActionEvent& event) {
        NotificationActionHandler handler;
        {
            std::lock_guard lock(RegistryMutex());
            auto it = Registry().find(event.handler);
            if (it != Registry().end()) handler = it->second;
        }
        if (!handler) {
            log::Error("kiln", "notification: no action handler named {} (register it with a static ui::NotificationActionRegistration)",
                       event.handler);
            return;
        }
        handler(event);
    }

    bool CreateNotificationChannel(const NotificationChannel& c) {
        if (c.id.empty() || c.name.empty()) return false;
        return Host().createChannel && Host().createChannel(c);
    }
    void CreateNotificationChannels(const std::vector<NotificationChannel>& channels) {
        for (const NotificationChannel& c : channels) (void)CreateNotificationChannel(c);
    }
    void DeleteNotificationChannel(const std::string& id) { if (Host().deleteChannel) Host().deleteChannel(id); }
    void DeleteUnlistedNotificationChannels(const std::vector<std::string>& keep) {
        // NotificationManagerCompat.deleteUnlistedNotificationChannels: the default channel stays,
        // and a conversation channel goes with its parent.
        auto kept = [&](const std::string& id) { return std::find(keep.begin(), keep.end(), id) != keep.end(); };
        for (const NotificationChannel& c : GetNotificationChannels()) {
            if (kept(c.id) || c.id == NotificationChannel::kDefaultChannelId) continue;
            if (!c.parentChannelId.empty() && kept(c.parentChannelId)) continue;
            DeleteNotificationChannel(c.id);
        }
    }
    std::optional<NotificationChannel> GetNotificationChannel(const std::string& id, const std::string& conversationId) {
        return Host().channel ? Host().channel(id, conversationId) : std::nullopt;
    }
    std::vector<NotificationChannel> GetNotificationChannels() { return Host().channels ? Host().channels() : std::vector<NotificationChannel>{}; }
    bool CreateNotificationChannelGroup(const NotificationChannelGroup& g) {
        if (g.id.empty() || g.name.empty()) return false;
        return Host().createGroup && Host().createGroup(g);
    }
    void CreateNotificationChannelGroups(const std::vector<NotificationChannelGroup>& groups) {
        for (const NotificationChannelGroup& g : groups) (void)CreateNotificationChannelGroup(g);
    }
    void DeleteNotificationChannelGroup(const std::string& id) { if (Host().deleteGroup) Host().deleteGroup(id); }
    std::vector<NotificationChannelGroup> GetNotificationChannelGroups() {
        return Host().groups ? Host().groups() : std::vector<NotificationChannelGroup>{};
    }
    std::optional<NotificationChannelGroup> GetNotificationChannelGroup(const std::string& id) {
        for (NotificationChannelGroup& g : GetNotificationChannelGroups())
            if (g.id == id) return std::move(g);
        return std::nullopt;
    }

    bool Notify(const Notification& n) {
        if (std::string why = Invalid(n); !why.empty()) {
            log::Error("kiln", "notification {}: not posted: {}", n.id, why);
            return false;
        }
        return Host().notify && Host().notify(n);
    }
    bool Notify(const std::vector<Notification>& notifications) {
        bool all = true;
        for (const Notification& n : notifications) all = Notify(n) && all;
        return all;
    }
    void CancelNotification(int id, const std::string& tag) { if (Host().cancel) Host().cancel(id, tag); }
    void CancelAllNotifications() { if (Host().cancelAll) Host().cancelAll(); }
    std::vector<ActiveNotification> GetActiveNotifications() { return Host().active ? Host().active() : std::vector<ActiveNotification>{}; }
    bool AreNotificationsEnabled() { return Host().enabled && Host().enabled(); }
    int GetNotificationImportance() { return Host().importance ? Host().importance() : kImportanceUnspecified; }
    int GetCurrentInterruptionFilter() { return Host().interruptionFilter ? Host().interruptionFilter() : kInterruptionFilterUnknown; }
    bool CanUseFullScreenIntent() { return Host().canUseFullScreenIntent && Host().canUseFullScreenIntent(); }
    bool CanPostPromotedNotifications() { return Host().canPostPromoted && Host().canPostPromoted(); }
    bool HasPromotableCharacteristics(const Notification& n) { return Invalid(n).empty() && Host().promotable && Host().promotable(n); }
    std::vector<std::string> GetEnabledNotificationListenerPackages() {
        return Host().enabledListeners ? detail::ListenerPackages(Host().enabledListeners()) : std::vector<std::string>{};
    }
    void SetNotificationHost(NotificationHost host) { Host() = std::move(host); }

    namespace detail {

        std::vector<std::uint8_t> EncodeNotification(const Notification& n) {
            jvm::Writer w;
            w.I32(n.id);
            for (const std::string* s : { &n.tag, &n.channelId, &n.title, &n.text, &n.subText, &n.smallIcon, &n.largeIcon, &n.data, &n.handler,
                                          &n.deleteHandler, &n.deleteData, &n.fullScreenData })
                w.Str(*s);
            w.Bool(n.autoCancel);
            w.Bool(n.ongoing);
            w.Bool(n.onlyAlertOnce);
            w.Bool(n.silent);
            w.Bool(n.localOnly);
            w.I32(n.progress);
            w.I32(n.progressMax);
            w.Bool(n.indeterminate);
            w.Str(n.group);
            w.Bool(n.groupSummary);
            w.I32(std::int32_t(n.groupAlertBehavior));
            w.Str(n.sortKey);
            w.I64(n.whenMillis);
            w.Bool(n.showWhen);
            w.Bool(n.usesChronometer);
            w.Bool(n.chronometerCountDown);
            w.I64(n.timeoutAfterMillis);
            w.I32(std::int32_t(n.color));
            w.Bool(n.colorized);
            w.I32(std::int32_t(n.visibility));
            w.Bool(bool(n.publicVersion));
            if (n.publicVersion) w.Bytes(EncodeNotification(*n.publicVersion));
            w.Str(n.ticker);
            w.Str(n.settingsText);
            w.I32(std::int32_t(n.badgeIconType));
            w.Bool(n.requestPromotedOngoing);
            w.Str(n.shortCriticalText);
            w.Bool(n.allowSystemGeneratedContextualActions);
            WriteAll(w, n.actions);
            WriteAll(w, n.invisibleActions);
            WriteStrings(w, n.remoteInputHistory);
            const StyleCode style = StyleOf(n);
            w.I32(style);
            switch (style) {
                case kMessaging: {
                    const MessagingStyle& m = *n.messaging;
                    Write(w, m.user);
                    w.Str(m.conversationTitle);
                    w.Bool(m.groupConversation);
                    WriteAll(w, m.messages);
                    WriteAll(w, m.historicMessages);
                    break;
                }
                case kCall: {
                    const CallStyle& c = *n.call;
                    w.I32(std::int32_t(c.type));
                    Write(w, c.caller);
                    Write(w, c.answer);
                    Write(w, c.decline);
                    Write(w, c.hangUp);
                    w.Bool(c.video);
                    w.Str(c.verificationText);
                    w.Str(c.verificationIcon);
                    w.I32(std::int32_t(c.answerButtonColor));
                    w.I32(std::int32_t(c.declineButtonColor));
                    break;
                }
                case kProgress: {
                    const ProgressStyle& p = *n.progressStyle;
                    w.I32(std::int32_t(p.segments.size()));
                    for (const auto& s : p.segments) {
                        w.I32(s.length);
                        w.I32(s.id);
                        w.I32(std::int32_t(s.color));
                        w.I32(std::int32_t(s.semanticStyle));
                    }
                    w.I32(std::int32_t(p.points.size()));
                    for (const auto& q : p.points) {
                        w.I32(q.position);
                        w.I32(q.id);
                        w.I32(std::int32_t(q.color));
                        w.I32(std::int32_t(q.semanticStyle));
                    }
                    w.I32(p.progress);
                    w.I32(p.ProgressMax());
                    w.Bool(p.indeterminate);
                    w.Bool(p.styledByProgress);
                    w.Str(p.trackerIcon);
                    w.Str(p.startIcon);
                    w.Str(p.endIcon);
                    break;
                }
                case kMetric: {
                    const MetricStyle& m = *n.metrics;
                    w.I32(std::int32_t(m.metrics.size()));
                    for (const NotificationMetric& x : m.metrics) {
                        w.I32(std::int32_t(x.kind));
                        w.Str(x.label);
                        w.I32(std::int32_t(x.semanticStyle));
                        w.Str(x.unit);
                        w.I64(x.intValue);
                        w.F32(x.floatValue);
                        w.I32(std::clamp(x.minFractionDigits, 0, 6));
                        w.I32(std::clamp(x.maxFractionDigits, 0, 6));
                        w.Str(x.text);
                        for (int v : { x.year, x.month, x.day, x.hour, x.minute, x.second, x.format }) w.I32(v);
                        w.I64(x.zeroTimeMillis);
                        w.I64(x.pausedMillis);
                        w.I64(x.zeroElapsedRealtimeMillis);
                    }
                    // getCriticalMetric: none when the index is out of range.
                    w.I32(m.criticalMetric >= 0 && m.criticalMetric < int(m.metrics.size()) ? m.criticalMetric : MetricStyle::kMetricIndexNone);
                    break;
                }
                case kBigPicture: {
                    const BigPictureStyle& b = *n.bigPicture;
                    w.Str(b.picture);
                    w.Str(b.contentDescription);
                    w.Bool(b.largeIcon.has_value());
                    w.Str(b.largeIcon.value_or(""));
                    w.Bool(b.showBigPictureWhenCollapsed);
                    break;
                }
                case kInbox: WriteStrings(w, n.inboxLines); break;
                case kBigText: w.Str(n.bigText); break;
                case kNone: break;
            }
            w.Str(n.bigContentTitle);
            w.Str(n.summaryText);
            w.Str(n.shortcutId);
            w.Str(n.locusId);
            w.Str(n.category);
            WriteAll(w, n.people);
            w.Bool(n.bubble.has_value());
            if (n.bubble) {
                const BubbleMetadata& b = *n.bubble;
                w.Str(b.shortcutId);
                w.Str(b.data);
                w.Str(b.icon);
                w.I32(b.desiredHeightDp);
                w.Str(b.desiredHeightResource);
                w.Bool(b.autoExpand);
                w.Bool(b.suppressNotification);
                Write(w, b.dismissed);
            }
            return w.Take();
        }

        std::vector<std::uint8_t> EncodeChannel(const NotificationChannel& c) {
            jvm::Writer w;
            WriteChannel(w, c);
            return w.Take();
        }
        NotificationChannel DecodeChannel(std::span<const std::uint8_t> bytes) {
            jvm::Reader r(bytes);
            return ReadChannel(r);
        }

        std::vector<std::uint8_t> EncodeChannelGroup(const NotificationChannelGroup& g) {
            jvm::Writer w;
            w.Str(g.id);
            w.Str(g.name);
            w.Str(g.description);
            w.Bool(g.blocked);
            w.I32(std::int32_t(g.channels.size()));
            for (const NotificationChannel& c : g.channels) WriteChannel(w, c);
            return w.Take();
        }
        NotificationChannelGroup DecodeChannelGroup(std::span<const std::uint8_t> bytes) {
            jvm::Reader r(bytes);
            NotificationChannelGroup g;
            g.id = r.Str();
            g.name = r.Str();
            g.description = r.Str();
            g.blocked = r.Bool();
            for (std::int32_t i = 0, n = r.I32(); i < n; ++i) g.channels.push_back(ReadChannel(r));
            return g;
        }

        std::vector<std::uint8_t> EncodeActionEvent(const NotificationActionEvent& e) {
            jvm::Writer w;
            w.I32(e.notificationId);
            w.Str(e.tag);
            w.Str(e.handler);
            w.Str(e.data);
            w.Bool(e.reply.has_value());
            w.Str(e.reply.value_or(""));
            w.Bool(e.replyFromChoice);
            w.I32(std::int32_t(e.replyData.size()));
            for (const auto& [mime, uri] : e.replyData) {
                w.Str(mime);
                w.Str(uri);
            }
            return w.Take();
        }
        std::vector<std::string> ListenerPackages(std::string_view setting) {
            std::vector<std::string> out;
            while (!setting.empty()) {
                const std::size_t colon = setting.find(':');
                std::string_view component = setting.substr(0, colon);
                setting = colon == std::string_view::npos ? std::string_view() : setting.substr(colon + 1);
                // unflattenFromString: "package/class", with a class after the slash.
                const std::size_t slash = component.find('/');
                if (slash == std::string_view::npos || slash + 1 >= component.size()) continue;
                std::string package(component.substr(0, slash));
                if (std::find(out.begin(), out.end(), package) == out.end()) out.push_back(std::move(package));
            }
            return out;
        }

        NotificationActionEvent DecodeActionEvent(std::span<const std::uint8_t> bytes) {
            jvm::Reader r(bytes);
            NotificationActionEvent e;
            e.notificationId = r.I32();
            e.tag = r.Str();
            e.handler = r.Str();
            e.data = r.Str();
            const bool hasReply = r.Bool();
            std::string reply = r.Str();
            if (hasReply) e.reply = std::move(reply);
            e.replyFromChoice = r.Bool();
            for (std::int32_t i = 0, n = r.I32(); i < n; ++i) {
                std::string mime = r.Str();
                e.replyData.emplace_back(std::move(mime), r.Str());
            }
            return e;
        }

    }

}
