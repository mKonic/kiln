// Sharing: ShareCompat-style send intents, Intent.createChooser's grant migration, and the
// activity host.
#include "Check.h"

#include "kiln/ui/AppDirectories.h"
#include "kiln/ui/Share.h"

using namespace kiln;
using namespace kiln::ui;

TEST(ShareBuildsSendIntentsAndAChooser) {
    const Intent text = ShareIntent({ .text = "hello", .subject = "Hi" });
    CHECK(text.action == kActionSend && text.type == std::optional<std::string>("text/plain") && text.flags == 0 && text.clipUris.empty());
    CHECK(text.extras.GetString(kExtraText) && *text.extras.GetString(kExtraText) == "hello" && *text.extras.GetString(kExtraSubject) == "Hi");

    const Intent one = ShareIntent({ .streams = { "content://a/1" }, .mimeType = "image/png" });
    CHECK(one.action == kActionSend && one.type == std::optional<std::string>("image/png"));
    CHECK(one.extras.Get(kExtraStream) && *one.extras.Get(kExtraStream) == BundleValue(BundleUri{ "content://a/1" }));
    CHECK((one.flags & kFlagGrantReadUriPermission) && one.clipUris == std::vector<std::string>{ "content://a/1" });

    const Intent many = ShareIntent({ .streams = { "content://a/1", "content://a/2" } });
    CHECK(many.action == kActionSendMultiple && many.type == std::optional<std::string>("*/*"));
    CHECK(*many.extras.Get(kExtraStream) == BundleValue(BundleUriList{ { "content://a/1", "content://a/2" } }));

    // createChooser: the target nested, the title, and the target's grants moved over.
    const Intent chooser = CreateChooser(many, "Send");
    CHECK(chooser.action == kActionChooser && *chooser.extras.GetString(kExtraTitle) == "Send");
    const auto* nested = std::get_if<BundleIntent>(chooser.extras.Get(kExtraIntent));
    CHECK(nested && nested->intent && *nested->intent == many);
    CHECK((chooser.flags & kFlagGrantReadUriPermission) && chooser.clipUris == many.clipUris);
    // A target granting its data, not clip data: the data becomes the chooser's clip.
    Intent view;
    view.action = kActionView;
    view.data = "content://b/1";
    view.flags = kFlagGrantReadUriPermission;
    CHECK(CreateChooser(view).clipUris == std::vector<std::string>{ "content://b/1" });
    // Without grant flags nothing moves.
    CHECK(CreateChooser(text).clipUris.empty() && CreateChooser(text).flags == 0);
}

TEST(StartActivityGoesThroughTheActivityHost) {
    SetActivityHost({});
    CHECK(!Share({ .text = "x" }) && !ShouldShowRequestPermissionRationale("android.permission.CAMERA"));
    std::vector<Intent> started;
    SetActivityHost({
        .startActivity = [&](const Intent& i, const ActivityOptions&) { started.push_back(i); return true; },
        .shouldShowRequestPermissionRationale = [](const std::string& p) { return p == "android.permission.CAMERA"; },
    });
    CHECK(Share({ .text = "x" }, "Title") && OpenUri("https://example.com"));
    CHECK(started.size() == 2 && started[0].action == kActionChooser && started[1].action == kActionView &&
          started[1].data == std::optional<std::string>("https://example.com"));
    CHECK(ShouldShowRequestPermissionRationale("android.permission.CAMERA") && !ShouldShowRequestPermissionRationale("android.permission.RECORD_AUDIO"));
    SetActivityHost({});
}

TEST(ShareCompatEmailHtmlAndTheReader) {
    // IntentBuilder: recipients, HTML with its text as the default EXTRA_TEXT, the calling package.
    SetPackageName("com.example.notes");
    const Intent mail = ShareIntent({ .htmlText = "<b>Hi</b> there", .subject = "S", .emailTo = { "a@x.org" },
                                      .emailCc = { "b@x.org", "c@x.org" }, .emailBcc = { "d@x.org" } });
    CHECK(*mail.extras.GetString(kExtraHtmlText) == "<b>Hi</b> there" && *mail.extras.GetString(kExtraText) == "Hi there");
    CHECK(*mail.extras.Get(kExtraCc) == BundleValue(std::vector<std::string>{ "b@x.org", "c@x.org" }));
    CHECK(*mail.extras.GetString(kExtraCallingPackage) == "com.example.notes" && *mail.extras.GetString(kExtraCallingPackageInterop) == "com.example.notes");
    // An explicit text wins over the HTML's.
    CHECK(*ShareIntent({ .text = "plain", .htmlText = "<i>x</i>" }).extras.GetString(kExtraText) == "plain");

    // IntentReader: what was built reads back.
    const auto r = ReadShare(mail);
    CHECK(r && !r->multiple && r->type == "text/plain" && r->text == std::optional<std::string>("Hi there"));
    CHECK(r->htmlText == std::optional<std::string>("<b>Hi</b> there") && r->subject == std::optional<std::string>("S"));
    CHECK(r->emailTo == std::vector<std::string>{ "a@x.org" } && r->emailCc.size() == 2 && r->emailBcc == std::vector<std::string>{ "d@x.org" });
    CHECK(r->callingPackage == std::optional<std::string>("com.example.notes") && !r->callingActivity);
    const auto many = ReadShare(ShareIntent({ .streams = { "content://a/1", "content://a/2" } }));
    CHECK(many && many->multiple && many->streams.size() == 2 && !many->text && !many->htmlText);
    CHECK(ReadShare(ShareIntent({ .streams = { "content://a/1" } }))->streams == std::vector<std::string>{ "content://a/1" });
    // getHtmlText without the extra: the text escaped (Html.escapeHtml).
    Intent in;
    in.action = kActionSend;
    in.extras.Put(kExtraText, std::string("a<b  & é"));
    in.extras.Put("android.support.v4.app.EXTRA_CALLING_PACKAGE", std::string("com.old"));
    const auto e = ReadShare(in);
    CHECK(e->htmlText == std::optional<std::string>("a&lt;b&nbsp; &amp; &#233;") && e->callingPackage == std::optional<std::string>("com.old"));
    CHECK(!ReadShare(Intent{ .action = kActionView }));
    SetPackageName({});
}
