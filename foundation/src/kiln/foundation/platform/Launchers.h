#pragma once

// Other apps, as values and callbacks, for languages other than C++ (kiln_platform.h, kpp::platform,
// kiln::platform): starting them, what comes back, pickers, permissions, sharing. C++ apps use
// foundation/activity/ActivityResult.h and ui/Share.h.

#include <kiln/Function.h>

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/foundation/activity/ActivityResult.h"
#include "kiln/graphics/Image.h"
#include "kiln/ui/ActivityIntent.h"
#include "kiln/ui/Share.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::foundation::platform {

    // --- Starting another app ---------------------------------------------------------------------

    // One value sent with an intent, or with a request to the user's password manager: give one of these.
    struct Extra {
        std::string name;
        std::optional<std::string> text;
        std::vector<std::string> texts;
        std::optional<bool> flag;
        std::optional<int> number;
        std::optional<std::int64_t> longNumber;
        std::optional<std::string> uri;          // a URI, which is not the same as a text to Android
        std::vector<std::string> uris;
        std::vector<std::uint8_t> bytes;
        std::vector<std::int64_t> numbers;
        std::optional<double> real;              // of a work; an intent has none
        std::vector<double> reals;
    };
    KILN_INTERNAL ui::Bundle ToBundle(const std::vector<Extra>& extras);
    // Named values another app gave.
    class ExtraValues {
    public:
        explicit ExtraValues(ui::Bundle b) : m_B(std::move(b)) {}
        std::vector<std::string> Names() const;
        // A text, or a URI.
        std::optional<std::string> Text(const std::string& name) const;
        std::int64_t Number(const std::string& name, std::int64_t otherwise = 0) const;
        std::vector<std::int64_t> Numbers(const std::string& name) const;
        bool Flag(const std::string& name, bool otherwise = false) const;
        std::vector<std::string> Texts(const std::string& name) const;
        std::vector<std::uint8_t> Bytes(const std::string& name) const;
        // Values inside one of them.
        std::optional<ExtraValues> Inside(const std::string& name) const;
    private:
        ui::Bundle m_B;
    };

    // What to start: an action ("android.intent.action.VIEW"), or an app's own activity.
    struct ActivityRequest {
        std::string action;
        std::optional<std::string> data, type;   // a URI, and a MIME type
        std::vector<std::string> categories;
        std::string packageName, className;
        int flags = 0;                           // Intent.FLAG_*
        std::vector<Extra> extras;
        std::vector<std::string> clipUris;
    };
    KILN_INTERNAL ui::Intent ToIntent(const ActivityRequest& request);

    // One to give to a shortcut or a notification of the system.
    ui::Intent IntentOf(const ActivityRequest& request);
    // False when nothing can handle it.
    bool StartActivity(const ActivityRequest& request, const ui::ActivityOptions& options = {});

    // Starts activities and gets what they answer, also when the system ended the app in between.
    class ActivityLauncher : public LongLived {
    public:
        // False when nothing can handle it.
        bool Launch(const ActivityRequest& request);
        KILN_INTERNAL std::optional<ActivityResultLauncher<Intent, ActivityResult>> launcher;
    };
    // `onResult`: Activity.RESULT_OK is -1, RESULT_CANCELED 0. `answer` may be missing.
    ActivityLauncher& RememberActivityLauncher(kiln::Function<void(int resultCode, const ui::Intent* answer)> onResult, rt::Key key = {});

    // --- Pickers ------------------------------------------------------------------------------------

    // The content:// URIs of what was picked; none when the picker was closed.
    class Picked {
    public:
        explicit Picked(const std::vector<std::string>& uris) : m_Uris(uris) {}
        int Count() const { return int(m_Uris.size()); }
        std::string Uri(int index) const { return m_Uris.at(std::size_t(index)); }
    private:
        const std::vector<std::string>& m_Uris;
    };
    // The system's pickers. Each of its functions shows one; false when the device has none.
    class Picker : public LongLived {
    public:
        // Pictures and videos: `request` says which, and how many at most (0: one).
        bool PickMedia(const contracts::PickVisualMediaRequest& request = {});
        // From any app: "image/*".
        bool GetContent(const std::string& mimeType, bool several = false);
        // Documents that can be kept (content_take_persistable) and written to.
        bool OpenDocument(const std::vector<std::string>& mimeTypes, bool several = false);
        // A folder; DocumentAt reads it.
        bool OpenFolder(std::optional<std::string> startAt = std::nullopt);
        // Where to save a new document.
        bool CreateDocument(const std::string& mimeType, const std::string& name);
        bool PickContact();
        KILN_INTERNAL bool Launch(const Intent& intent);
        KILN_INTERNAL std::optional<ActivityResultLauncher<Intent, std::vector<std::string>>> launcher;
    };
    Picker& RememberPicker(kiln::Function<void(const Picked& picked)> onPicked, rt::Key key = {});

    // The device's camera app, which saves to a content:// URI (get_uri_for_file).
    class CameraApp : public LongLived {
    public:
        bool TakePicture(const std::string& uri);
        bool CaptureVideo(const std::string& uri);
        KILN_INTERNAL std::optional<ActivityResultLauncher<Intent, bool>> launcher;
    };
    CameraApp& RememberCameraApp(kiln::Function<void(bool saved)> onResult, rt::Key key = {});

    // --- Permissions ------------------------------------------------------------------------------

    class Grants {
    public:
        explicit Grants(const std::map<std::string, bool>& all) : m_All(all) {}
        bool Has(const std::string& permission) const { auto it = m_All.find(permission); return it != m_All.end() && it->second; }
        // Also when none was asked for.
        bool HasAll() const;
    private:
        const std::map<std::string, bool>& m_All;
    };
    class PermissionLauncher : public LongLived {
    public:
        // Asks for those the app does not have; `onResult` runs either way.
        void Ask(const std::vector<std::string>& permissions);
        KILN_INTERNAL std::optional<ActivityResultLauncher<std::vector<std::string>, std::map<std::string, bool>>> launcher;
    };
    PermissionLauncher& RememberPermissionLauncher(kiln::Function<void(const Grants& granted)> onResult, rt::Key key = {});

    // --- Sharing ----------------------------------------------------------------------------------

    // The system's share sheet. False when nothing could be shown.
    bool ShareContent(const ui::ShareContent& content, std::optional<std::string> title = std::nullopt);

    // What another app shared with this one.
    class SharedWithApp {
    public:
        explicit SharedWithApp(ui::ReceivedShare share) : m_Share(std::move(share)) {}
        std::string MimeType() const { return m_Share.type; }
        std::optional<std::string> Text() const { return m_Share.text; }
        std::optional<std::string> HtmlText() const { return m_Share.htmlText; }
        std::optional<std::string> Subject() const { return m_Share.subject; }
        int StreamCount() const { return int(m_Share.streams.size()); }
        std::string Stream(int index) const { return m_Share.streams.at(std::size_t(index)); }   // a content:// URI
        std::optional<std::string> FromPackage() const { return m_Share.callingPackage; }
        std::optional<std::string> FromActivity() const { return m_Share.callingActivity; }      // "package/class"
        std::vector<std::string> MailTo() const { return m_Share.emailTo; }
        std::vector<std::string> MailCc() const { return m_Share.emailCc; }
        std::vector<std::string> MailBcc() const { return m_Share.emailBcc; }
    private:
        ui::ReceivedShare m_Share;
    };
    // Nothing when `intent` is not a share.
    std::optional<SharedWithApp> ReadShare(const ui::Intent& intent);

    // An app's name on this device.
    std::optional<std::string> ApplicationLabel(const std::string& packageName);
    // And its picture; nothing when there is no such app, or this one may not see it (<queries> in the manifest).
    std::optional<gfx::ImageBitmap> ApplicationIcon(const std::string& packageName);
    std::optional<gfx::ImageBitmap> ActivityIcon(const std::string& component);      // "package/class"

}
