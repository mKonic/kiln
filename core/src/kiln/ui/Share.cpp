#include "kiln/ui/Share.h"
#include "kiln/PlatformPart.h"

#include "kiln/text/Html.h"
#include "kiln/ui/AppDirectories.h"

#include <memory>

namespace kiln::ui {

    Intent CreateChooser(Intent target, std::optional<std::string> title) {
        Intent chooser;
        chooser.action = kActionChooser;
        // Migrate any clip data and flags from the target (Intent.createChooser).
        const int permFlags = target.flags & (kFlagGrantReadUriPermission | kFlagGrantWriteUriPermission |
                                              kFlagGrantPersistableUriPermission | kFlagGrantPrefixUriPermission);
        if (permFlags != 0) {
            std::vector<std::string> clip = target.clipUris;
            if (clip.empty() && target.data) clip.push_back(*target.data);
            if (!clip.empty()) {
                chooser.clipUris = std::move(clip);
                chooser.flags |= permFlags;
            }
        }
        chooser.extras.Put(kExtraIntent, BundleIntent{ std::make_shared<const Intent>(std::move(target)) });
        if (title) chooser.extras.Put(kExtraTitle, *title);
        return chooser;
    }

    Intent ShareIntent(const ShareContent& c) {
        Intent i;
        const bool multiple = c.streams.size() > 1;
        i.action = multiple ? kActionSendMultiple : kActionSend;
        i.type = !c.mimeType.empty() ? c.mimeType : c.streams.empty() ? "text/plain" : "*/*";
        // IntentBuilder(context): the calling package, as ShareCompat and the support library name it.
        if (const std::string pkg = PackageName(); !pkg.empty()) {
            i.extras.Put(kExtraCallingPackage, pkg);
            i.extras.Put(kExtraCallingPackageInterop, pkg);
        }
        if (!c.text.empty()) i.extras.Put(kExtraText, c.text);
        if (!c.htmlText.empty()) {
            i.extras.Put(kExtraHtmlText, c.htmlText);
            // setHtmlText: EXTRA_TEXT defaults to Html.fromHtml's text.
            if (c.text.empty()) i.extras.Put(kExtraText, text::FromHtml(c.htmlText).Text());
        }
        if (!c.subject.empty()) i.extras.Put(kExtraSubject, c.subject);
        if (!c.emailTo.empty()) i.extras.Put(kExtraEmail, c.emailTo);
        if (!c.emailCc.empty()) i.extras.Put(kExtraCc, c.emailCc);
        if (!c.emailBcc.empty()) i.extras.Put(kExtraBcc, c.emailBcc);
        if (multiple) i.extras.Put(kExtraStream, BundleUriList{ c.streams });
        else if (!c.streams.empty()) i.extras.Put(kExtraStream, BundleUri{ c.streams.front() });
        if (!c.streams.empty()) {
            // ShareCompat: the streams as clip data with read access, which a chooser carries on.
            i.clipUris = c.streams;
            i.flags |= kFlagGrantReadUriPermission;
        }
        return i;
    }


    std::string EscapeHtml(std::string_view t) {
        // Html.withinStyle, on UTF-8: code points above 0x7E as numeric references.
        std::string out;
        for (std::size_t i = 0; i < t.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(t[i]);
            if (c == '<') out += "&lt;";
            else if (c == '>') out += "&gt;";
            else if (c == '&') out += "&amp;";
            else if (c >= 0x80) {
                const int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
                std::uint32_t cp = len == 4 ? c & 0x07 : len == 3 ? c & 0x0F : len == 2 ? c & 0x1F : c;
                for (int k = 1; k < len && i + 1 < t.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(t[++i]) & 0x3F);
                out += "&#" + std::to_string(cp) + ";";
            } else if (c > 0x7E || c < ' ') {
                out += "&#" + std::to_string(c) + ";";
            } else if (c == ' ') {
                while (i + 1 < t.size() && t[i + 1] == ' ') {
                    out += "&nbsp;";
                    ++i;
                }
                out += ' ';
            } else {
                out += char(c);
            }
        }
        return out;
    }

    std::optional<ReceivedShare> ReadShare(const Intent& intent) {
        // IntentReader.isShareIntent.
        if (intent.action != kActionSend && intent.action != kActionSendMultiple) return std::nullopt;
        ReceivedShare r;
        r.multiple = intent.action == kActionSendMultiple;
        r.type = intent.type.value_or("");
        const Bundle& x = intent.extras;
        auto str = [&](const char* key) -> std::optional<std::string> {
            if (const std::string* v = x.GetString(key)) return *v;
            return std::nullopt;
        };
        auto strs = [&](const char* key) {
            const BundleValue* v = x.Get(key);
            if (const auto* list = v ? std::get_if<std::vector<std::string>>(v) : nullptr) return *list;
            if (const auto* one = v ? std::get_if<std::string>(v) : nullptr) return std::vector<std::string>{ *one };
            return std::vector<std::string>{};
        };
        r.text = str(kExtraText);
        r.subject = str(kExtraSubject);
        // getHtmlText: the HTML extra, else the text escaped.
        r.htmlText = str(kExtraHtmlText);
        if (!r.htmlText && r.text) r.htmlText = EscapeHtml(*r.text);
        // getStream(index): the list of a multiple share, else the one stream.
        if (const BundleValue* v = x.Get(kExtraStream)) {
            if (const auto* list = std::get_if<BundleUriList>(v)) r.streams = list->uris;
            else if (const auto* one = std::get_if<BundleUri>(v)) r.streams = { one->uri };
            else if (const auto* s = std::get_if<std::string>(v)) r.streams = { *s };
        }
        r.emailTo = strs(kExtraEmail);
        r.emailCc = strs(kExtraCc);
        r.emailBcc = strs(kExtraBcc);
        r.callingPackage = str(kExtraCallingPackage);
        if (!r.callingPackage) r.callingPackage = str(kExtraCallingPackageInterop);
        r.callingActivity = str(kExtraCallingActivity);
        if (!r.callingActivity) r.callingActivity = str(kExtraCallingActivityInterop);
        return r;
    }


    namespace {
        PackageInfoHost& Packages() {
            KILN_PLATFORM_PART(packages);
            static auto* h = new PackageInfoHost;
            return *h;
        }
    }
    std::optional<std::string> GetApplicationLabel(const std::string& p) { return Packages().label ? Packages().label(p) : std::nullopt; }
    std::optional<std::vector<std::uint8_t>> GetApplicationIcon(const std::string& p) { return Packages().appIcon ? Packages().appIcon(p) : std::nullopt; }
    std::optional<std::vector<std::uint8_t>> GetActivityIcon(const std::string& c) { return Packages().activityIcon ? Packages().activityIcon(c) : std::nullopt; }
    void SetPackageInfoHost(PackageInfoHost host) { Packages() = std::move(host); }

}
