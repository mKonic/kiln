#pragma once

// Sharing (Intent.createChooser, ShareCompat.IntentBuilder): text, a link or files to another
// app through the system's share sheet.
//
//   ui::Share({ .text = "https://example.com/notes/42", .subject = "A note" });
//   ui::Share({ .streams = { photoUri }, .mimeType = "image/jpeg" }, "Share the photo");

#include "kiln/ui/ActivityIntent.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kiln::ui {

    inline constexpr const char* kActionSend = "android.intent.action.SEND";
    inline constexpr const char* kActionSendMultiple = "android.intent.action.SEND_MULTIPLE";
    inline constexpr const char* kActionChooser = "android.intent.action.CHOOSER";
    inline constexpr const char* kActionView = "android.intent.action.VIEW";
    inline constexpr const char* kExtraText = "android.intent.extra.TEXT";
    inline constexpr const char* kExtraSubject = "android.intent.extra.SUBJECT";
    inline constexpr const char* kExtraStream = "android.intent.extra.STREAM";
    inline constexpr const char* kExtraIntent = "android.intent.extra.INTENT";
    inline constexpr const char* kExtraTitle = "android.intent.extra.TITLE";
    inline constexpr const char* kExtraHtmlText = "android.intent.extra.HTML_TEXT";
    inline constexpr const char* kExtraEmail = "android.intent.extra.EMAIL";
    inline constexpr const char* kExtraCc = "android.intent.extra.CC";
    inline constexpr const char* kExtraBcc = "android.intent.extra.BCC";
    // ShareCompat.EXTRA_CALLING_PACKAGE / EXTRA_CALLING_ACTIVITY, and the support library's.
    inline constexpr const char* kExtraCallingPackage = "androidx.core.app.EXTRA_CALLING_PACKAGE";
    inline constexpr const char* kExtraCallingPackageInterop = "android.support.v4.app.EXTRA_CALLING_PACKAGE";
    inline constexpr const char* kExtraCallingActivity = "androidx.core.app.EXTRA_CALLING_ACTIVITY";
    inline constexpr const char* kExtraCallingActivityInterop = "android.support.v4.app.EXTRA_CALLING_ACTIVITY";
    // Intent.FLAG_GRANT_*_URI_PERMISSION and FLAG_ACTIVITY_NEW_TASK.
    inline constexpr int kFlagGrantReadUriPermission = 0x1, kFlagGrantWriteUriPermission = 0x2,
                         kFlagGrantPersistableUriPermission = 0x40, kFlagGrantPrefixUriPermission = 0x80;

    // Intent.createChooser(target, title): the system's chooser for the target. The target's URI
    // grants (its clip data, or its data) move to the chooser so the chosen app can read them.
    Intent CreateChooser(Intent target, std::optional<std::string> title = std::nullopt);

    struct ShareContent {
        std::string text;                  // EXTRA_TEXT
        // EXTRA_HTML_TEXT; without text, its plain text is the EXTRA_TEXT too.
        std::string htmlText;
        std::string subject;               // EXTRA_SUBJECT
        // EXTRA_EMAIL, EXTRA_CC, EXTRA_BCC: recipients for an email app.
        std::vector<std::string> emailTo, emailCc, emailBcc;
        std::vector<std::string> streams;  // content:// URIs (EXTRA_STREAM), readable by the target
        // The content's MIME type; empty: text/plain for text, */* for files.
        std::string mimeType;
    };
    // ShareCompat.IntentBuilder.getIntent: ACTION_SEND (SEND_MULTIPLE for several streams),
    // granting read access to its URIs, with the app as the calling package.
    Intent ShareIntent(const ShareContent& content);
    // Shows the share sheet. False when it could not be shown.
    inline bool Share(const ShareContent& content, std::optional<std::string> title = std::nullopt) {
        return StartActivity(CreateChooser(ShareIntent(content), std::move(title)));
    }
    // ShareCompat.IntentReader: what an ACTION_SEND or SEND_MULTIPLE intent the app received
    // carries; nullopt for any other intent.
    struct ReceivedShare {
        bool multiple = false;                  // SEND_MULTIPLE
        std::string type;
        std::optional<std::string> text, subject;
        // EXTRA_HTML_TEXT, else the text escaped as HTML (Html.escapeHtml).
        std::optional<std::string> htmlText;
        std::vector<std::string> streams;       // content URIs
        std::vector<std::string> emailTo, emailCc, emailBcc;
        // The app that shared, when its intent says (ShareCompat.IntentBuilder sets it), and the
        // activity, as "package/class".
        std::optional<std::string> callingPackage, callingActivity;
    };
    std::optional<ReceivedShare> ReadShare(const Intent& intent);
    // IntentReader.getCallingApplicationLabel / getCallingApplicationIcon / getCallingActivityIcon:
    // PackageManager's label and icons for another app (icons as PNG, for ImageBitmap::Decode);
    // nullopt when it is not installed or not visible to the app (declare it in <queries>).
    std::optional<std::string> GetApplicationLabel(const std::string& packageName);
    std::optional<std::vector<std::uint8_t>> GetApplicationIcon(const std::string& packageName);
    std::optional<std::vector<std::uint8_t>> GetActivityIcon(const std::string& component);   // "package/class"
    struct PackageInfoHost {
        kiln::Function<std::optional<std::string>(const std::string&)> label;
        kiln::Function<std::optional<std::vector<std::uint8_t>>(const std::string&)> appIcon, activityIcon;
    };
    void SetPackageInfoHost(PackageInfoHost host);

    // Html.escapeHtml: <, > and & as entities, other non-ASCII and control characters as
    // numeric references, runs of spaces kept with &nbsp;.
    std::string EscapeHtml(std::string_view text);

    // ACTION_VIEW for a URL: the browser or the app that handles the link.
    inline bool OpenUri(const std::string& uri) {
        Intent i;
        i.action = kActionView;
        i.data = uri;
        return StartActivity(i);
    }

}
