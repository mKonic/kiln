#include "kiln/foundation/platform/Services.h"

#include "kiln/ui/ContentResolver.h"
#include <map>
#include <memory>
#include <stdexcept>
#include <utility>

namespace kiln::foundation::platform {

    bool CreateChannel(const ui::NotificationChannel& channel) { return ui::CreateNotificationChannel(channel); }
    void DeleteChannel(const std::string& id) { ui::DeleteNotificationChannel(id); }
    void DeleteOtherChannels(const std::vector<std::string>& keepIds) { ui::DeleteUnlistedNotificationChannels(keepIds); }
    bool CreateChannelGroup(const std::string& id, const std::string& name, const std::string& description) {
        return ui::CreateNotificationChannelGroup({ .id = id, .name = name, .description = description });
    }
    void DeleteChannelGroup(const std::string& id) { ui::DeleteNotificationChannelGroup(id); }
    std::optional<NotificationChannelInfo> ChannelOf(const std::string& id, const std::string& conversationId) {
        auto c = ui::GetNotificationChannel(id, conversationId);
        return c ? std::optional<NotificationChannelInfo>(std::move(*c)) : std::nullopt;
    }
    bool Notify(const ui::Notification& notification) { return ui::Notify(notification); }
    void CancelNotification(int id, const std::string& tag) { ui::CancelNotification(id, tag); }
    void CancelAllNotifications() { ui::CancelAllNotifications(); }
    bool NotificationsEnabled() { return ui::AreNotificationsEnabled(); }
    void OnNotificationAnswer(const std::string& name, kiln::Function<void(const NotificationAnswer&)> handler) {
        ui::RegisterNotificationActionHandler(name, [handler = std::move(handler)](const ui::NotificationActionEvent& e) { if (handler) handler(NotificationAnswer(e)); });
    }
    NotificationChannelList Channels() { return NotificationChannelList(ui::GetNotificationChannels()); }
    NotificationChannelGroupList ChannelGroups() { return NotificationChannelGroupList(ui::GetNotificationChannelGroups()); }
    int NotificationImportance() { return ui::GetNotificationImportance(); }
    std::vector<std::string> NotificationListeners() { return ui::GetEnabledNotificationListenerPackages(); }
    bool IsPromotable(const ui::Notification& notification) { return ui::HasPromotableCharacteristics(notification); }
    ShownNotifications NotificationsShown() { return ShownNotifications(ui::GetActiveNotifications()); }
    int InterruptionFilter() { return ui::GetCurrentInterruptionFilter(); }
    bool CanUseFullScreenIntent() { return ui::CanUseFullScreenIntent(); }
    bool CanPostPromotedNotifications() { return ui::CanPostPromotedNotifications(); }

    bool SetShortcuts(const std::vector<ui::Shortcut>& shortcuts) { return ui::SetDynamicShortcuts(shortcuts); }
    bool PushShortcut(const ui::Shortcut& shortcut) { return ui::PushDynamicShortcut(shortcut); }
    void RemoveShortcuts(const std::vector<std::string>& ids) { ui::RemoveDynamicShortcuts(ids); }
    void ClearShortcuts() { ui::RemoveAllDynamicShortcuts(); }
    void ReportShortcutUsed(const std::string& id) { ui::ReportShortcutUsed(id); }
    void DisableShortcuts(const std::vector<std::string>& ids, const std::string& message) { ui::DisableShortcuts(ids, message); }
    void EnableShortcuts(const std::vector<ui::Shortcut>& shortcuts) { ui::EnableShortcuts(shortcuts); }
    bool CanPinShortcuts() { return ui::IsRequestPinShortcutSupported(); }
    bool PinShortcut(const ui::Shortcut& shortcut) { return ui::RequestPinShortcut(shortcut); }
    int MaxShortcuts() { return ui::GetMaxShortcutCountPerActivity(); }
    ui::IntSize ShortcutIconSize() { return { ui::GetIconMaxWidth(), ui::GetIconMaxHeight() }; }
    bool ShortcutsAreLimited() { return ui::IsRateLimitingActive(); }
    void RemoveLongLivedShortcuts(const std::vector<std::string>& ids) { ui::RemoveLongLivedShortcuts(ids); }
    ShortcutList Shortcuts(int match) { return ShortcutList(ui::GetShortcuts(match ? match : ui::kShortcutMatchDynamic | ui::kShortcutMatchPinned)); }

    void Authenticator::Authenticate(const ui::BiometricPromptInfo& info, const std::optional<ui::CryptoObject>& crypto) {
        prompt = std::make_unique<ui::BiometricPrompt>(ui::BiometricPrompt::AuthenticationCallback{
            .onAuthenticationError = [e = events](int code, const std::string& message) { if (e->onError) e->onError(code, message); },
            .onAuthenticationSucceeded = [e = events](const ui::BiometricResult& r) { if (e->onSuccess) e->onSuccess(Authenticated(r)); },
            .onAuthenticationFailed = [e = events] { if (e->onFailed) e->onFailed(); },
            .onFallbackSelected = [e = events](const ui::Fallback& f) { if (e->onFallback) e->onFallback(f.text); },
        });
        prompt->Authenticate(info, crypto);
    }
    void Authenticator::Cancel() { if (prompt) prompt->CancelAuthentication(); }
    int CanAuthenticate(int authenticators) { return ui::CanAuthenticate(authenticators); }
    Authenticator& RememberAuthenticator(AuthenticationEvents events, rt::Key key) {
        auto& a = rt::Composition::Here().RememberNew<Authenticator>({}, key);
        *a.events = std::move(events);
        return a;
    }

    bool IsLocationEnabled() { return ui::IsLocationEnabled(); }
    std::optional<Position> LastPosition() {
        auto l = ui::LastKnownLocation();
        return l ? std::optional<Position>(std::move(*l)) : std::nullopt;
    }
    void RequestPosition(kiln::Function<void(bool, const Position&)> done) {
        if (!done) return;
        // Kept until it is over, and forgotten when the next one starts.
        static auto* jobs = new std::vector<rt::Job>;
        std::erase_if(*jobs, [](const rt::Job& j) { return j.Done(); });
        jobs->push_back(rt::Launch(rt::Dispatcher::Main(), [](kiln::Function<void(bool, const Position&)> done) -> rt::Task<> {
            auto l = co_await ui::CurrentLocation();
            done(l.has_value(), Position(l.value_or(ui::Location{})));
        }(std::move(done))));
    }
    void OnPosition(kiln::Function<void(const Position&)> callback, const std::string& provider, std::int64_t intervalMillis, float minDistanceMeters, rt::Key key) {
        using Callback = kiln::Function<void(const Position&)>;
        auto* c = &rt::Composition::Here();
        auto& latest = c->Remember<std::shared_ptr<Callback>>([] { return std::make_shared<Callback>(); }, {}, key);
        *latest = std::move(callback);
        c->LaunchedEffect(rt::Keys(std::hash<std::string>{}(provider), intervalMillis, minDistanceMeters), [latest = latest, provider, intervalMillis, minDistanceMeters]() -> rt::Task<> {
            return [](std::shared_ptr<Callback> latest, rt::Flow<ui::Location> updates) -> rt::Task<> {
                co_await updates.Collect([latest](const ui::Location& l) { if (*latest) (*latest)(Position(l)); });
            }(latest, ui::LocationUpdates(provider, intervalMillis, minDistanceMeters));
        }, key);
    }

    bool HasVibrator() { return ui::HasVibrator(); }
    bool HasAmplitudeControl() { return ui::HasAmplitudeControl(); }
    bool VibrateOnce(std::int64_t millis, int amplitude) { return ui::Vibrate(ui::VibrationEffect::OneShot(millis, amplitude)); }
    bool VibrateSteps(const std::vector<VibrationStep>& steps) {
        std::vector<ui::VibrationEffect::PrimitiveStep> all;
        for (const auto& s : steps) all.push_back({ s.primitive, s.scale, s.delayMillis });
        return ui::Vibrate(ui::VibrationEffect::Compose(std::move(all)));
    }

    int LoadSound(const std::string& uri) { return ui::LoadSound(uri); }
    bool StartSound(int sound, float volume, float rate) { return ui::StartSound(sound, volume, rate); }
    void UnloadSound(int sound) { ui::UnloadSound(sound); }

    namespace {
        std::optional<Document> Of(std::optional<ui::DocumentFile> f) { return f ? std::optional<Document>(std::move(*f)) : std::nullopt; }
    }
    DocumentList Document::List() const {
        std::vector<Document> all;
        for (auto& f : m_File.ListFiles()) all.emplace_back(std::move(f));
        return DocumentList(std::move(all));
    }
    std::optional<Document> Document::Parent() const { return Of(m_File.ParentFile()); }
    std::optional<Document> Document::Find(const std::string& name) const { return Of(m_File.FindFile(name)); }
    std::optional<Document> Document::CreateFile(const std::string& mimeType, const std::string& name) const { return Of(m_File.CreateFile(mimeType, name)); }
    std::optional<Document> Document::CreateFolder(const std::string& name) const { return Of(m_File.CreateDirectory(name)); }
    std::optional<Document> FolderAt(const std::string& uri) { return Of(ui::DocumentFile::FromTreeUri(uri)); }
    Document DocumentAt(const std::string& uriOrPath) {
        return Document(uriOrPath.starts_with("content:") ? ui::DocumentFile::FromSingleUri(uriOrPath) : ui::DocumentFile::FromFile(uriOrPath));
    }

    bool EnterPictureInPicture(const ui::PictureInPictureParams& params) { return ui::EnterPictureInPictureMode(params); }
    bool SetPictureInPicture(const ui::PictureInPictureParams& params) { return ui::SetPictureInPictureParams(params); }
    bool IsInPictureInPicture() { return ui::IsInPictureInPictureMode(); }
    bool IsPictureInPictureTucked() { return ui::GetPictureInPictureUiState().stashed; }
    bool IsPictureInPictureStarting() { return ui::GetPictureInPictureUiState().transitioningToPip; }

    std::optional<std::string> FileOfUri(const std::string& uri) {
        try { return ui::GetFileForUri(uri); } catch (const std::exception&) { return std::nullopt; }
    }

    std::vector<std::string> KeptUris() { return ui::GetContentResolver().PersistedUriPermissions(); }

    // --- Sensors --------------------------------------------------------------------------------------------

    namespace {
        std::map<std::int64_t, ui::SensorSubscription>& Sensors() {     // the main thread's
            static auto* all = new std::map<std::int64_t, ui::SensorSubscription>;
            return *all;
        }
    }
    std::int64_t StartSensor(ui::SensorType type, int everyMicros, kiln::Function<void(const SensorReading&)> onValues) {
        static std::int64_t next = 0;
        auto s = ui::ListenToSensor(type, everyMicros, [f = std::move(onValues)](const ui::SensorEvent& e) {
            f(SensorReading(e));
        });
        if (!s) return 0;
        Sensors().emplace(++next, std::move(s));
        return next;
    }
    bool HasSensor(ui::SensorType type) { return ui::HasSensor(type); }
    void StopSensor(std::int64_t sensor) { Sensors().erase(sensor); }

}
