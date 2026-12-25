#pragma once

// What Android does for an app outside its screen, as values and callbacks, for languages other than C++
// (kiln_platform.h). C++ apps use ui/Notifications.h, ui/Shortcuts.h,
// ui/Biometric.h, ui/Location.h, ui/Vibration.h, ui/Sounds.h, ui/DocumentFile.h and ui/PictureInPicture.h.

#include <kiln/Function.h>

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/runtime/Composition.h"
#include "kiln/runtime/Task.h"
#include "kiln/ui/Biometric.h"
#include "kiln/ui/DocumentFile.h"
#include "kiln/ui/FileProvider.h"
#include "kiln/ui/Location.h"
#include "kiln/ui/Notifications.h"
#include "kiln/ui/PictureInPicture.h"
#include "kiln/ui/Sensors.h"
#include "kiln/ui/Shortcuts.h"
#include "kiln/ui/Sounds.h"
#include "kiln/ui/Vibration.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::foundation::platform {

    // --- Notifications ------------------------------------------------------------------------------

    // Before the first notification in it. The user's choices stay when it is made again.
    bool CreateChannel(const ui::NotificationChannel& channel);
    void DeleteChannel(const std::string& id);
    // All but these.
    void DeleteOtherChannels(const std::vector<std::string>& keepIds);
    // A heading for channels in the system's settings. Its channels are made with CreateChannel.
    bool CreateChannelGroup(const std::string& id, const std::string& name, const std::string& description = {});
    void DeleteChannelGroup(const std::string& id);

    // What the user made of a channel.
    class NotificationChannelInfo {
    public:
        explicit NotificationChannelInfo(ui::NotificationChannel c) : m_Channel(std::move(c)) {}
        std::string Id() const { return m_Channel.id; }
        std::string Name() const { return m_Channel.name; }
        std::string GroupId() const { return m_Channel.groupId; }
        int Importance() const { return m_Channel.importance; }      // 0: turned off
        bool ShowsBadge() const { return m_Channel.showBadge; }
        bool Vibrates() const { return m_Channel.vibration; }
        std::optional<std::string> Sound() const { return m_Channel.sound; }
        bool CanBubble() const { return m_Channel.canBubble; }
        bool CanBypassDnd() const { return m_Channel.canBypassDnd; }
    private:
        ui::NotificationChannel m_Channel;
    };
    std::optional<NotificationChannelInfo> ChannelOf(const std::string& id, const std::string& conversationId = {});
    class NotificationChannelList {
    public:
        explicit NotificationChannelList(std::vector<ui::NotificationChannel> all) : m_All(std::move(all)) {}
        int Count() const { return int(m_All.size()); }
        NotificationChannelInfo At(int index) const { return NotificationChannelInfo(m_All.at(std::size_t(index))); }
    private:
        std::vector<ui::NotificationChannel> m_All;
    };
    NotificationChannelList Channels();
    class NotificationChannelGroupList {
    public:
        explicit NotificationChannelGroupList(std::vector<ui::NotificationChannelGroup> all) : m_All(std::move(all)) {}
        int Count() const { return int(m_All.size()); }
        std::string Id(int index) const { return m_All.at(std::size_t(index)).id; }
        std::string Name(int index) const { return m_All.at(std::size_t(index)).name; }
        std::string Description(int index) const { return m_All.at(std::size_t(index)).description; }
        bool IsBlocked(int index) const { return m_All.at(std::size_t(index)).blocked; }     // the user turned all of it off
    private:
        std::vector<ui::NotificationChannelGroup> m_All;
    };
    NotificationChannelGroupList ChannelGroups();
    // How much the app's notifications may interrupt: 0 when they are off, -1000 when that is not known.
    int NotificationImportance();
    // The apps that may read every notification.
    std::vector<std::string> NotificationListeners();

    // Shows it, or changes the one with its tag and id. False when the user does not allow it.
    bool Notify(const ui::Notification& notification);
    void CancelNotification(int id, const std::string& tag = {});
    void CancelAllNotifications();
    // Whether the user allows them.
    bool NotificationsEnabled();

    // What was tapped, answered or swiped away, for a notification with a handler.
    class NotificationAnswer {
    public:
        explicit NotificationAnswer(const ui::NotificationActionEvent& e) : m_Event(e) {}
        int NotificationId() const { return m_Event.notificationId; }
        std::string Tag() const { return m_Event.tag; }
        std::string Data() const { return m_Event.data; }
        std::optional<std::string> Reply() const { return m_Event.reply; }    // what was typed or chosen
        bool ReplyIsAChoice() const { return m_Event.replyFromChoice; }
        // Pictures and the like in the reply.
        int ReplyDataCount() const { return int(m_Event.replyData.size()); }
        std::string ReplyDataType(int index) const { return m_Event.replyData.at(std::size_t(index)).first; }
        std::string ReplyDataUri(int index) const { return m_Event.replyData.at(std::size_t(index)).second; }
    private:
        const ui::NotificationActionEvent& m_Event;
    };
    // The handler of a name. The system may start the app for it, without a screen: set it as the app starts.
    void OnNotificationAnswer(const std::string& name, kiln::Function<void(const NotificationAnswer& answer)> handler);

    // Those of this app that show now.
    class ShownNotifications {
    public:
        explicit ShownNotifications(std::vector<ui::ActiveNotification> all) : m_All(std::move(all)) {}
        int Count() const { return int(m_All.size()); }
        int Id(int index) const { return m_All.at(std::size_t(index)).id; }
        std::string Tag(int index) const { return m_All.at(std::size_t(index)).tag; }
        std::string ChannelId(int index) const { return m_All.at(std::size_t(index)).channelId; }
        std::string Group(int index) const { return m_All.at(std::size_t(index)).group; }
        std::int64_t PostTimeMillis(int index) const { return m_All.at(std::size_t(index)).postTimeMillis; }
    private:
        std::vector<ui::ActiveNotification> m_All;
    };
    ShownNotifications NotificationsShown();
    int InterruptionFilter();            // NotificationManager.INTERRUPTION_FILTER_*
    bool CanUseFullScreenIntent();
    bool CanPostPromotedNotifications();
    // Whether this one is made as a live update has to be (Android 16).
    bool IsPromotable(const ui::Notification& notification);

    // --- App shortcuts --------------------------------------------------------------------------------

    // Those the app sets as it runs; each opens the app on its `data`.
    bool SetShortcuts(const std::vector<ui::Shortcut>& shortcuts);
    // Adds or changes one; the least important makes room for it.
    bool PushShortcut(const ui::Shortcut& shortcut);
    void RemoveShortcuts(const std::vector<std::string>& ids);
    void ClearShortcuts();
    // The user did what it does, in another way: the home screen offers it more.
    void ReportShortcutUsed(const std::string& id);
    void DisableShortcuts(const std::vector<std::string>& ids, const std::string& message = {});
    void EnableShortcuts(const std::vector<ui::Shortcut>& shortcuts);
    bool CanPinShortcuts();
    // Asks the user to put it on the home screen.
    bool PinShortcut(const ui::Shortcut& shortcut);
    int MaxShortcuts();
    // px, the largest icon that is any use.
    ui::IntSize ShortcutIconSize();
    // Too many changes from behind: none is taken until the app is in front again.
    bool ShortcutsAreLimited();
    // Also what the system keeps of long-lived ones.
    void RemoveLongLivedShortcuts(const std::vector<std::string>& ids);

    class ShortcutList {
    public:
        explicit ShortcutList(std::vector<ui::Shortcut> all) : m_All(std::move(all)) {}
        int Count() const { return int(m_All.size()); }
        std::string Id(int index) const { return m_All.at(std::size_t(index)).id; }
        std::string Label(int index) const { return m_All.at(std::size_t(index)).shortLabel; }
        bool IsPinned(int index) const { return m_All.at(std::size_t(index)).pinned; }
        bool IsEnabled(int index) const { return m_All.at(std::size_t(index)).enabled; }
    private:
        std::vector<ui::Shortcut> m_All;
    };
    // `match`: ShortcutManagerCompat.FLAG_MATCH_* (1 manifest, 2 set as it runs, 4 pinned, 8 cached).
    // `match`: FLAG_MATCH_* together; 0 for the dynamic and the pinned ones.
    ShortcutList Shortcuts(int match = 0);

    // --- Fingerprint, face and screen lock ----------------------------------------------------------------

    class Authenticated {
    public:
        explicit Authenticated(const ui::BiometricResult& r) : m_Result(r) {}
        int Method() const { return m_Result.authenticationType; }   // BiometricPrompt.AUTHENTICATION_RESULT_TYPE_*
        // What the key of the CryptoObject made of its input, and the initialization vector it used.
        std::vector<std::uint8_t> Output() const { return m_Result.crypto ? m_Result.crypto->output : std::vector<std::uint8_t>{}; }
        std::vector<std::uint8_t> OutputIv() const { return m_Result.crypto ? m_Result.crypto->outputIv : std::vector<std::uint8_t>{}; }
    private:
        const ui::BiometricResult& m_Result;
    };
    struct AuthenticationEvents {
        kiln::Function<void(const Authenticated& result)> onSuccess;
        kiln::Function<void(int errorCode, const std::string& message)> onError;     // BiometricPrompt.ERROR_*: it is over
        kiln::Function<void()> onFailed;                       // not recognized; the user can try again
        kiln::Function<void(const std::string& text)> onFallback;   // the user chose one of the fallbackOptions
    };
    class Authenticator : public LongLived {
    public:
        void Authenticate(const ui::BiometricPromptInfo& info, const std::optional<ui::CryptoObject>& crypto = std::nullopt);
        void Cancel();
        KILN_INTERNAL std::shared_ptr<AuthenticationEvents> events = std::make_shared<AuthenticationEvents>();
        KILN_INTERNAL std::unique_ptr<ui::BiometricPrompt> prompt;
    };
    // What the device has of these (BiometricManager.Authenticators.*): BiometricManager.BIOMETRIC_*, 0 if it can.
    int CanAuthenticate(int authenticators);
    Authenticator& RememberAuthenticator(AuthenticationEvents events, rt::Key key = {});

    // --- Location ---------------------------------------------------------------------------------------

    class Position {
    public:
        explicit Position(ui::Location l) : m_Location(std::move(l)) {}
        double Latitude() const { return m_Location.latitude; }
        double Longitude() const { return m_Location.longitude; }
        bool HasAltitude() const { return m_Location.altitude.has_value(); }
        double Altitude() const { return m_Location.altitude.value_or(0); }          // metres
        std::optional<float> Accuracy() const { return m_Location.accuracy; }        // metres
        std::optional<float> Speed() const { return m_Location.speed; }              // metres per second
        std::optional<float> Bearing() const { return m_Location.bearing; }          // degrees from north
        std::int64_t TimeMillis() const { return m_Location.timeMillis; }
        std::string Provider() const { return m_Location.provider; }
    private:
        ui::Location m_Location;
    };
    bool IsLocationEnabled();
    std::optional<Position> LastPosition();
    // Once, where it is now; `found` is false when that cannot be known.
    void RequestPosition(kiln::Function<void(bool found, const Position& position)> done);
    // Where the device is, each time it moves so many metres, while this is shown. Needs the permission
    // granted. `provider`: "gps", "network", "fused"; the best one when empty.
    void OnPosition(kiln::Function<void(const Position& position)> callback, const std::string& provider = {}, std::int64_t intervalMillis = 5000,
                    float minDistanceMeters = 0, rt::Key key = {});

    // --- Vibration -----------------------------------------------------------------------------------------

    struct VibrationStep {
        ui::VibrationEffect::Primitive primitive = ui::VibrationEffect::PrimitiveClick;
        float scale = 1;                     // 0..1
        int delayMillis = 0;                 // before it
    };
    bool HasVibrator();
    bool HasAmplitudeControl();
    bool VibrateOnce(std::int64_t millis, int amplitude = ui::VibrationEffect::kDefaultAmplitude);   // 1..255
    bool VibrateSteps(const std::vector<VibrationStep>& steps);

    // --- Sounds --------------------------------------------------------------------------------------------

    // A short sound of an asset:///, file:///, content:// or path (up to 1 MB decoded), to load ahead.
    // 0: not there.
    int LoadSound(const std::string& uri);
    // It starts at once, over others. volume: 0..1; rate: 0.5..2, which changes the pitch too.
    bool StartSound(int sound, float volume = 1, float rate = 1);
    void UnloadSound(int sound);

    // --- Sensors --------------------------------------------------------------------------------------------

    class SensorReading {
    public:
        explicit SensorReading(ui::SensorEvent e) : m_E(e) {}
        // x, y and z of those that feel motion.
        std::vector<float> Values() const { return { m_E.values.begin(), m_E.values.begin() + std::min(m_E.valueCount, int(m_E.values.size())) }; }
        int Accuracy() const { return m_E.accuracy; }                   // SENSOR_STATUS_*: 0 not at all, 3 very
        std::int64_t TimeNanos() const { return m_E.timestampNanos; }   // on the phone's clock
    private:
        ui::SensorEvent m_E;
    };
    bool HasSensor(ui::SensorType type);
    // What one measures, until StopSensor. 0: there is none.
    std::int64_t StartSensor(ui::SensorType type, int everyMicros, kiln::Function<void(const SensorReading& reading)> onValues);
    void StopSensor(std::int64_t sensor);

    // --- Documents ------------------------------------------------------------------------------------------

    class DocumentList;
    // A document or folder of another app (Picker::OpenFolder), or a file. Keep its uri, not itself.
    class Document {
    public:
        explicit Document(ui::DocumentFile f) : m_File(std::move(f)) {}
        std::string Uri() const { return m_File.Uri(); }
        std::optional<std::string> Name() const { return m_File.Name(); }
        std::optional<std::string> MimeType() const { return m_File.Type(); }
        bool IsFolder() const { return m_File.IsDirectory(); }
        bool IsFile() const { return m_File.IsFile(); }
        // One without bytes of its own, such as an online document: open it with a MIME type it offers.
        bool IsVirtual() const { return m_File.IsVirtual(); }
        // The folder it was found in.
        std::optional<Document> Parent() const;
        bool Exists() const { return m_File.Exists(); }
        bool CanRead() const { return m_File.CanRead(); }
        bool CanWrite() const { return m_File.CanWrite(); }
        std::int64_t Length() const { return m_File.Length(); }
        std::int64_t LastModified() const { return m_File.LastModified(); }      // ms since 1970
        // Of a folder.
        DocumentList List() const;
        std::optional<Document> Find(const std::string& name) const;
        std::optional<Document> CreateFile(const std::string& mimeType, const std::string& name) const;
        std::optional<Document> CreateFolder(const std::string& name) const;
        bool Delete() const { return m_File.Delete(); }
        bool Rename(const std::string& name) { return m_File.RenameTo(name); }
    private:
        ui::DocumentFile m_File;
    };
    // Which documents and folders the app may still open after a restart: those it kept with
    // kiln_take_persistable_uri_permission.
    std::vector<std::string> KeptUris();
    class DocumentList {
    public:
        explicit DocumentList(std::vector<Document> all) : m_All(std::move(all)) {}
        int Count() const { return int(m_All.size()); }
        Document At(int index) const { return m_All.at(std::size_t(index)); }
    private:
        std::vector<Document> m_All;
    };
    // The folder of a uri that OpenFolder gave.
    std::optional<Document> FolderAt(const std::string& uri);
    // One document of a uri, or a file of a path.
    Document DocumentAt(const std::string& uriOrPath);
    // The file behind a uri of the app's own FileProvider; nothing when it is not one.
    std::optional<std::string> FileOfUri(const std::string& uri);

    // --- Picture in picture ------------------------------------------------------------------------------------

    bool EnterPictureInPicture(const ui::PictureInPictureParams& params = {});
    bool SetPictureInPicture(const ui::PictureInPictureParams& params);
    // Content that asks runs again when it changes.
    bool IsInPictureInPicture();
    bool IsPictureInPictureTucked();         // pushed over the edge of the screen: keep playing
    bool IsPictureInPictureStarting();       // on its way there: hide the controls (Android 15)

}
