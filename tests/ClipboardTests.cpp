// AndroidClipboardTest, including an in-process clipboard and a host returning ClipData.
#include "Check.h"
#include "kiln/foundation/Compose.h"
#include "kiln/foundation/platform/Screen.h"
#include "kiln/foundation/text/BasicTextField.h"
#include "kiln/foundation/Semantics.h"
#include "kiln/test/ComposeUiTest.h"
#include "kiln/ui/Clip.h"
#include "kiln/ui/LayoutNode.h"
#include "kiln/ui/Locals.h"
#include "kiln/ui/PlatformServices.h"

using namespace kiln;
using namespace kiln::ui;

TEST(ClipEntryWithTextReadsPlainTextAndHtml) {
    const auto plain = ClipEntry::WithText("plain text");
    CHECK_EQ(plain.clipMetadata.label, "plain text");
    CHECK(plain.clipMetadata.HasPlainText() && !plain.clipMetadata.HasHtml());
    CHECK(plain.ReadText() == "plain text");
    CHECK(!plain.ReadHtml() && !plain.ReadUrl());
    const auto rich = ClipEntry::WithText("plain text", "<b>plain text</b>");
    CHECK(rich.clipMetadata.HasText() && rich.clipMetadata.HasPlainText());
    CHECK(rich.clipMetadata.HasHtml() && !rich.clipMetadata.HasUrl());
    CHECK(rich.ReadText() == "plain text" && rich.ReadPlainText() == rich.ReadText());
    CHECK(rich.ReadHtml() == "<b>plain text</b>");
    CHECK(!rich.ReadUrl());
}

TEST(ClipEntryWithUrlReadsAllRepresentationsAndDefaultsToUrl) {
    const std::string url = "https://example.com";
    const std::string html = "<a href=\"" + url + "\">Example</a>";
    for (bool fallback : { false, true }) for (bool includeHtml : { false, true }) {
        const auto entry = ClipEntry::WithUrl(url, fallback ? std::nullopt : std::optional<std::string>("Example"),
                                               includeHtml ? std::optional(html) : std::nullopt);
        const auto& meta = entry.clipMetadata;
        CHECK_EQ(meta.label, "URL");
        CHECK(meta.HasText() && meta.HasPlainText() && meta.HasUrl());
        CHECK_EQ(meta.HasHtml(), includeHtml);
        CHECK(entry.ReadText() == (fallback ? url : "Example"));
        CHECK(entry.ReadPlainText() == entry.ReadText());
        CHECK(entry.ReadUrl() == url);
        CHECK(entry.ReadHtml() == (includeHtml ? std::optional(html) : std::nullopt));
        Owner owner;
        owner.SetClipboardClip(entry);
        CHECK(owner.ClipboardClip()->first == entry);
        CHECK(owner.ClipboardMetadata() == meta);
        owner.SetClipboardText("changed");
        CHECK(!owner.ClipboardClip()->first.ReadUrl());
        owner.SetClipboardClip(std::nullopt);
        CHECK(!owner.ClipboardClip() && !owner.ClipboardMetadata() && !owner.ClipboardText());
    }
}

TEST(ClipEntryChecksFirstItemAndAdvertisedTypesBeforeFallingBack) {
    ClipEntry clip = ClipEntry::WithUrl("https://example.com", "", "<b>one</b>");
    CHECK(clip.ReadText() == "");
    clip.items.front().text.reset();
    clip.items.push_back({ "two" });
    CHECK(clip.ReadText() == "<b>one</b>");
    CHECK(!clip.ReadPlainText());
    clip.items.front().htmlText.reset();
    CHECK(clip.ReadText() == "https://example.com");
    clip.clipMetadata.mimeTypes = { "image/png" };
    clip.items.front().text = "hidden";
    CHECK(!clip.ReadText() && !clip.ReadUrl());
    CHECK(clip.ReadPlainText() == "hidden");
    clip.items.clear();
    CHECK(!clip.ReadPlainText() && !clip.ReadHtml() && !clip.ReadUrl() && !clip.ReadText());
}

TEST(ClipboardServiceKeepsHostMimeTypesAndLabelOnRead) {
    Owner owner;
    Owner::ClipboardHost host;
    ClipEntry clip;
    ClipMetadata metadata;
    host.getClip = [&] { return std::optional(std::pair{ clip, metadata }); };
    owner.SetClipboardHost(std::move(host));
    std::shared_ptr<Clipboard> clipboard;
    rt::Composition c(owner.Root());
    c.SetContent([&] { c.Provide(LocalOwner, &owner, [&] { clipboard = CurrentClipboard(); }); });
    c.Recompose();
    auto read = [&]() -> rt::Task<> {
        auto entry = co_await clipboard->GetClipEntry();
        CHECK(entry && entry->clipMetadata == metadata);
        if (entry) CHECK(entry->ReadText() == (metadata.HasHtml() ? "plain" : "https://example.com"));
    };
    clip.items = { { "plain", "<b>plain</b>" } };
    metadata = { "label", { "text/html" } };
    auto first = rt::Launch(rt::Dispatcher::Main(), read());
    clip.items = { { std::nullopt, std::nullopt, "https://example.com" } };
    metadata = { "link", { "text/uri-list" } };
    auto second = rt::Launch(rt::Dispatcher::Main(), read());
    CHECK(first.Done() && second.Done());
    CHECK(!metadata.HasPlainText() && metadata.HasText());
}

// LocalClipboard: a field's and selected text's copies, cuts and pastes go to the clipboard an app provides, which
// may take its time, and not to the window's.
TEST(TextUsesTheClipboardAnAppProvides) {
    struct Own final : Clipboard {
        std::optional<ClipEntry> held;
        int wait = 0;
        rt::Task<std::optional<ClipEntry>> GetClipEntry() override {
            if (wait) co_await rt::Delay(wait);
            co_return held;
        }
        rt::Task<> SetClipEntry(std::optional<ClipEntry> entry) override {
            held = std::move(entry);
            co_return;
        }
    };
    const auto own = std::make_shared<Own>();
    test::ComposeUiTest t;
    foundation::TextFieldState state("one two");
    foundation::platform::Screen* screen = nullptr;
    Owner* owner = nullptr;
    t.SetContent([&] {
        rt::Composition::Current()->Provide(LocalClipboard, std::shared_ptr<Clipboard>(own), [&] {
            owner = rt::Composition::Current()->Read(LocalOwner);
            screen = &foundation::platform::RememberScreen();
            foundation::BasicTextField(state, foundation::TestTag({}, "field"));
        });
    });
    const auto action = [&](const char* name, auto member) {
        t.OnNodeWithTag("field").PerformSemanticsAction(name, [&](const SemanticsConfiguration& c) { const auto f = c.*member; return f && f(); });
        t.WaitForIdle();
    };
    CHECK(!screen->CanPaste());
    t.OnNodeWithTag("field").PerformClick();
    state.Edit([](foundation::TextFieldBuffer& b) { b.SetSelection({ 0, 3 }); });
    action("copy", &SemanticsConfiguration::copyText);
    CHECK(own->held && own->held->ReadPlainText() == "one");
    CHECK(screen->CanPaste());
    state.Edit([](foundation::TextFieldBuffer& b) { b.SetSelection({ 0, 4 }); });
    action("cut", &SemanticsConfiguration::cutText);
    CHECK(own->held->ReadPlainText() == "one ");
    CHECK(state.Text() == u"two");
    own->held = ClipEntry::WithText("three ");
    action("paste", &SemanticsConfiguration::pasteText);
    CHECK(state.Text() == u"three two");
    own->wait = 200;
    action("paste", &SemanticsConfiguration::pasteText);
    t.MainClock().AdvanceTimeBy(300);
    CHECK(state.Text() == u"three three two");
    CHECK(owner && !owner->ClipboardText());
}
