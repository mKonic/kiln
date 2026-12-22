#include "kiln/foundation/platform/Screen.h"

#include "kiln/foundation/text/input/TextFieldBuffer.h"
#include "kiln/ui/ActivityCallbacks.h"
#include "kiln/ui/Autofill.h"
#include "kiln/ui/FullyDrawn.h"
#include "kiln/ui/LayoutNode.h"
#include "kiln/ui/PlatformServices.h"

#include <algorithm>

namespace kiln::foundation::platform {

    namespace {
        rt::Composition& C() { return *rt::Composition::Current(); }
        // The latest callback given at the call.
        template<typename F>
        std::shared_ptr<F> Latest(F f, rt::Key key) {
            auto latest = C().Remember<std::shared_ptr<F>>([] { return std::make_shared<F>(); }, {}, key);
            *latest = std::move(f);
            return latest;
        }
        struct Links final : ui::UriHandler {
            std::shared_ptr<kiln::Function<void(const std::string&)>> open;
            void OpenUri(const std::string& uri) override { if (*open) (*open)(uri); }
        };
        template<typename T> T* As(const std::shared_ptr<void>& p) { return static_cast<T*>(p.get()); }
    }

    Device CurrentDevice() { return Device(C().Read(ui::LocalConfiguration)); }
    Surroundings CurrentSurroundings() { return Surroundings(*C().Read(ui::LocalUiMediaScope)); }
    HeldKeys KeysHeld() { return HeldKeys(ui::GlobalKeyboardModifiers().Get()); }
    bool IsWindowFocused() { return ui::IsWindowFocused(C().Read(ui::LocalWindowInfo)); }
    ui::IntSize WindowSize() {
        const auto* w = C().Read(ui::LocalWindowInfo);
        return w ? w->ContainerSize() : ui::IntSize{};
    }
    bool IsInMultiWindowMode() { return ui::IsInMultiWindowMode(); }
    bool Is24HourFormat() { return C().Read(ui::LocalIs24HourFormat); }
    bool IsTelevision() { return C().Read(ui::LocalIsTelevision); }
    std::vector<std::string> CurrentLocales() { return ui::CurrentLocaleList(); }
    void WithLocales(const std::vector<std::string>& tags, kiln::Function<void()> content, rt::Key key) {
        C().Provide(ui::LocalLocaleList, std::optional(tags), std::move(content), key);
    }
    ui::Density CurrentDensity() { return C().Read(ui::LocalDensity); }
    void WithDensity(const ui::Density& d, kiln::Function<void()> content, rt::Key key) { C().Provide(ui::LocalDensity, d, std::move(content), key); }
    ui::LayoutDirection CurrentLayoutDirection() { return C().Read(ui::LocalLayoutDirection); }
    void WithLayoutDirection(ui::LayoutDirection d, kiln::Function<void()> content, rt::Key key) { C().Provide(ui::LocalLayoutDirection, d, std::move(content), key); }
    ui::ViewConfiguration CurrentTouchSettings() { return ui::CurrentViewConfiguration(); }
    void WithTouchSettings(const ui::ViewConfiguration& v, kiln::Function<void()> content, rt::Key key) {
        // A new one for new values: readers compare the pointer.
        auto& slot = C().Remember<std::shared_ptr<std::shared_ptr<const ui::ViewConfiguration>>>([] { return std::make_shared<std::shared_ptr<const ui::ViewConfiguration>>(); }, {}, key);
        if (!*slot || !(**slot == v)) *slot = std::make_shared<const ui::ViewConfiguration>(v);
        C().Provide(ui::LocalViewConfiguration, static_cast<const ui::ViewConfiguration*>(slot->get()), [keep = *slot, content = std::move(content)] { content(); }, key);
    }
    void WithLinksOpenedBy(kiln::Function<void(const std::string&)> open, kiln::Function<void()> content, rt::Key key) {
        auto latest = Latest(std::move(open), key);
        auto& handler = C().Remember<std::shared_ptr<Links>>([] { return std::make_shared<Links>(); }, {}, key);
        handler->open = latest;
        C().Provide(ui::LocalUriHandler, std::static_pointer_cast<ui::UriHandler>(handler), std::move(content), key);
    }

    namespace {
        struct Feedback final : ui::HapticFeedback {
            kiln::Function<void(ui::HapticFeedbackType)> feel;
            void PerformHapticFeedback(ui::HapticFeedbackType type) override { if (const auto f = feel) f(type); }
        };
        struct ClickSound final : ui::SoundEffect {
            kiln::Function<void()> play;
            void PlayClickSound() override { if (const auto f = play) f(); }
        };
        struct TextClipboard final : ui::Clipboard {
            kiln::Function<void(const std::string&)> copy;
            kiln::Function<std::optional<std::string>()> paste;
            rt::Task<std::optional<ui::ClipEntry>> GetClipEntry() override {
                const auto f = paste;
                auto text = f ? f() : std::nullopt;
                co_return text ? std::optional(ui::ClipEntry::WithText(std::move(*text))) : std::nullopt;
            }
            rt::Task<> SetClipEntry(std::optional<ui::ClipEntry> entry) override {
                if (const auto f = copy) f(entry ? entry->ReadText().value_or(std::string()) : std::string());
                co_return;
            }
        };
        struct Toolbar final : ui::TextToolbar {
            kiln::Function<void(ui::Rect, TextToolbarMenu&)> show;
            kiln::Function<void()> hide;
            TextToolbarMenu menu;
            bool shown = false;
            void ShowMenu(ui::Rect rect, kiln::Function<void()> copy, kiln::Function<void()> paste, kiln::Function<void()> cut, kiln::Function<void()> all,
                          kiln::Function<void()> autofill) override {
                menu.m_Do = { std::move(copy), std::move(paste), std::move(cut), std::move(all), std::move(autofill) };
                shown = true;
                if (const auto f = show) f(rect, menu);
            }
            void Hide() override {
                if (!std::exchange(shown, false)) return;
                if (const auto f = hide) f();
            }
            ui::TextToolbarStatus Status() const override { return shown ? ui::TextToolbarStatus::Shown : ui::TextToolbarStatus::Hidden; }
        };
        // The app's own service, kept while the content shows; `set` gives it the latest functions.
        template<typename Own, typename Service, typename Set>
        void ProvideOwn(rt::Local<std::shared_ptr<Service>>& local, Set set, kiln::Function<void()> content, rt::Key key) {
            auto& own = C().Remember<std::shared_ptr<Own>>([] { return std::make_shared<Own>(); }, {}, key);
            set(*own);
            C().Provide(local, std::static_pointer_cast<Service>(own), std::move(content), key);
        }
    }
    void WithFeedbackBy(kiln::Function<void(ui::HapticFeedbackType)> feel, kiln::Function<void()> content, rt::Key key) {
        ProvideOwn<Feedback>(ui::LocalHapticFeedback, [&](Feedback& f) { f.feel = std::move(feel); }, std::move(content), key);
    }
    void WithClickSoundBy(kiln::Function<void()> play, kiln::Function<void()> content, rt::Key key) {
        ProvideOwn<ClickSound>(ui::LocalSoundEffect, [&](ClickSound& s) { s.play = std::move(play); }, std::move(content), key);
    }
    void WithClipboardBy(kiln::Function<void(const std::string&)> copy, kiln::Function<std::optional<std::string>()> paste, kiln::Function<void()> content, rt::Key key) {
        ProvideOwn<TextClipboard>(ui::LocalClipboard, [&](TextClipboard& c) { c.copy = std::move(copy); c.paste = std::move(paste); }, std::move(content), key);
    }
    void WithTextToolbarBy(kiln::Function<void(ui::Rect, TextToolbarMenu&)> show, kiln::Function<void()> hide, kiln::Function<void()> content, rt::Key key) {
        ProvideOwn<Toolbar>(ui::LocalTextToolbar, [&](Toolbar& t) { t.show = std::move(show); t.hide = std::move(hide); }, std::move(content), key);
    }
    void WithCursorBlinking(bool blinking, kiln::Function<void()> content, rt::Key key) { C().Provide(ui::LocalCursorBlinkEnabled, blinking, std::move(content), key); }
    void WithPreview(bool preview, kiln::Function<void()> content, rt::Key key) { C().Provide(ui::LocalInspectionMode, preview, std::move(content), key); }
    bool IsPreview() { return C().Read(ui::LocalInspectionMode); }

    ui::AccessibilityServiceState CurrentAccessibilityServices() {
        const auto& m = C().Read(ui::LocalAccessibilityManager);
        return m ? m->ServiceState() : ui::AccessibilityServiceState{};
    }
    std::int64_t RecommendedTimeoutMillis(std::int64_t millis, bool icons, bool text, bool controls) {
        const auto& m = C().Read(ui::LocalAccessibilityManager);
        return m ? m->CalculateRecommendedTimeoutMillis(millis, icons, text, controls) : millis;
    }

    namespace {
        // Clipboard's functions are tasks that kiln's own finish at once; one an app gives may take longer,
        // and a dropped job is cancelled.
        void Put(const std::shared_ptr<void>& clipboard, std::optional<ui::ClipEntry> entry) {
            if (!clipboard) return;
            static auto* jobs = new std::vector<rt::Job>;
            std::erase_if(*jobs, [](const rt::Job& j) { return j.Done(); });
            jobs->push_back(rt::Launch(rt::Dispatcher::Main(), As<ui::Clipboard>(clipboard)->SetClipEntry(std::move(entry))));
        }
    }
    void Screen::Copy(const std::string& text, const std::string& label) {
        auto e = ui::ClipEntry::WithText(text);
        if (!label.empty()) e.clipMetadata.label = label;
        Put(clipboard, std::move(e));
    }
    void Screen::CopyHtml(const std::string& html, const std::string& text) { Put(clipboard, ui::ClipEntry::WithText(text, html)); }
    void Screen::CopyUri(const std::string& uri, const std::string& text) {
        Put(clipboard, ui::ClipEntry::WithUrl(uri, text.empty() ? std::nullopt : std::optional(text)));
    }
    void Screen::ClearClipboard() { Put(clipboard, std::nullopt); }
    bool Screen::CanPaste() const { return owner && owner->ClipboardMetadata().has_value(); }
    std::optional<Clip> Screen::Paste() const {
        if (!clipboard) return std::nullopt;
        std::optional<ui::ClipEntry> entry;
        const rt::Job job = rt::Launch(rt::Dispatcher::Main(), [](ui::Clipboard& c, std::optional<ui::ClipEntry>& out) -> rt::Task<> { out = co_await c.GetClipEntry(); }(*As<ui::Clipboard>(clipboard), entry));
        return entry ? std::optional<Clip>(std::move(*entry)) : std::nullopt;
    }

    void Screen::ClearFocus(bool force) { if (focus) As<ui::FocusManager>(focus)->ClearFocus(force); }
    bool Screen::MoveFocus(ui::FocusDirection d) { return focus && As<ui::FocusManager>(focus)->MoveFocus(d); }
    void Screen::ShowKeyboard() { if (keyboard) As<ui::SoftwareKeyboardController>(keyboard)->Show(); }
    void Screen::HideKeyboard() { if (keyboard) As<ui::SoftwareKeyboardController>(keyboard)->Hide(); }
    bool Screen::IsTouched() const { return inputMode && As<ui::InputModeManager>(inputMode)->GetInputMode() == ui::InputMode::Touch; }
    bool Screen::StopBeingTouched() { return inputMode && As<ui::InputModeManager>(inputMode)->RequestInputMode(ui::InputMode::Keyboard); }

    void Screen::Feel(ui::HapticFeedbackType type) { if (haptics) haptics->PerformHapticFeedback(type); }
    void Screen::PlayClickSound() { if (sound) sound->PlayClickSound(); }
    void Screen::OpenUri(const std::string& uri) { if (uris) As<ui::UriHandler>(uris)->OpenUri(uri); }
    void Screen::SaveAutofill() { if (autofill) static_cast<ui::AutofillManager*>(autofill)->Commit(); }
    void Screen::DropAutofill() { if (autofill) static_cast<ui::AutofillManager*>(autofill)->Cancel(); }

    void Screen::ShowTextToolbar(ui::Rect rect, TextToolbarEntries e) {
        if (toolbar) As<ui::TextToolbar>(toolbar)->ShowMenu(rect, std::move(e.onCopy), std::move(e.onPaste), std::move(e.onCut), std::move(e.onSelectAll), std::move(e.onAutofill));
    }
    void Screen::HideTextToolbar() { if (toolbar) As<ui::TextToolbar>(toolbar)->Hide(); }

    void Screen::StyleSystemBars(const ui::SystemBarStyle& status, const ui::SystemBarStyle& navigation) { if (owner) owner->EnableEdgeToEdge(status, navigation); }
    void Screen::SetSystemBarIcons(bool status, bool navigation) { if (owner) owner->SetSystemBarsAppearance(status, navigation); }
    void Screen::ShowSystemBars() { if (owner) owner->ShowInsets(ui::Owner::SystemBarsTypes()); }
    void Screen::HideSystemBars(BarsBehavior behavior) {
        if (!owner) return;
        owner->SetSystemBarsBehavior(ui::Owner::SystemBarsBehavior(int(behavior)));
        owner->HideInsets(ui::Owner::SystemBarsTypes());
    }
    void Screen::SetInsetsVisible(ui::InsetsType type, bool visible) {
        if (!owner) return;
        if (visible) owner->ShowInsets(ui::Owner::InsetsTypeBit(type));
        else owner->HideInsets(ui::Owner::InsetsTypeBit(type));
    }

    Screen& RememberScreen(rt::Key key) {
        auto& s = C().RememberNew<Screen>({}, key);
        s.owner = C().Read(ui::LocalOwner);
        s.haptics = C().Read(ui::LocalHapticFeedback);
        s.sound = C().Read(ui::LocalSoundEffect);
        s.clipboard = ui::CurrentClipboard();
        s.focus = ui::CurrentFocusManager();
        s.inputMode = ui::CurrentInputModeManager();
        s.keyboard = ui::CurrentSoftwareKeyboardController();
        s.uris = ui::CurrentUriHandler();
        s.toolbar = ui::CurrentTextToolbar();
        s.autofill = ui::CurrentAutofillManager();
        return s;
    }

    void SecureWindow(bool secure, rt::Key key) {
        ui::Window* w = C().Read(ui::LocalWindow);
        C().DisposableEffect(rt::Keys(w, secure), [w, secure]() -> kiln::Function<void()> {
            if (!w || !secure || w->IsFlagSecure()) return [] {};
            w->SetFlagSecure(true);
            return [w] { w->SetFlagSecure(false); };
        }, key);
    }
    void KeepItem(bool kept, rt::Key key) {
        auto container = C().Read(ui::LocalPinnableContainer);
        C().DisposableEffect(rt::Keys(container.get(), kept), [container, kept]() -> kiln::Function<void()> {
            if (!container || !kept) return [] {};
            auto handle = std::make_shared<ui::PinnableContainer::PinnedHandle>(ui::PinHandle(container));
            return [handle] { handle->Release(); };
        }, key);
    }
    void OnTrimMemory(kiln::Function<void(int)> callback, rt::Key key) {
        auto latest = Latest(std::move(callback), key);
        C().DisposableEffect({}, [latest]() -> kiln::Function<void()> {
            const int id = ui::AddOnTrimMemoryListener([latest](int level) { if (*latest) (*latest)(level); });
            return [id] { ui::RemoveOnTrimMemoryListener(id); };
        }, key);
    }
    void ReportDrawnWhen(kiln::Function<bool()> ready) { ui::ReportDrawnWhen(std::move(ready)); }
    void ReportDrawn() { ui::ReportDrawn(); }

    struct TypedInput::Session final : ui::TextInputSession {
        ui::Owner* owner = nullptr;
        TypedInputOptions o;
        ui::TextInputSnapshot now;

        ui::ImeOptions Options() const override {
            ui::ImeOptions i;
            i.keyboardType = o.keyboard;
            i.imeAction = o.action;
            i.capitalization = o.capitalization;
            i.autoCorrect = o.autoCorrect;
            i.singleLine = o.singleLine;
            return i;
        }
        ui::TextInputSnapshot Snapshot() const override { return now; }
        void CommitText(std::u16string_view text, int cursor, bool) override { if (o.onText) o.onText(ToUtf8(text), cursor); }
        void SetComposingText(std::u16string_view text, int cursor, const std::vector<text::Range<text::SpanStyle>>*, bool) override {
            if (o.onComposing) o.onComposing(ToUtf8(text), cursor);
        }
        void SetComposingRegion(int start, int end) override { if (o.onComposeAgain) o.onComposeAgain(std::min(start, end), std::max(start, end)); }
        void FinishComposingText() override { if (o.onComposed) o.onComposed(); }
        void DeleteSurroundingText(int before, int after) override { if (o.onDelete) o.onDelete(before, after); }
        void DeleteSurroundingTextInCodePoints(int before, int after) override {
            const auto& t = now.text;
            const auto low = [&](int i) { return i > 0 && i < int(t.size()) && (t[std::size_t(i)] & 0xFC00) == 0xDC00 && (t[std::size_t(i) - 1] & 0xFC00) == 0xD800; };
            int start = std::clamp(now.selStart, 0, int(t.size())), end = std::clamp(now.selEnd, start, int(t.size()));
            for (; before > 0 && start > 0; --before) start -= low(start - 1) ? 2 : 1;
            for (; after > 0 && end < int(t.size()); --after) end += low(end + 1) ? 2 : 1;
            DeleteSurroundingText(now.selStart - start, end - now.selEnd);
        }
        void SetSelection(int start, int end) override { if (o.onSelect) o.onSelect(start, end); }
        void PerformImeAction(ui::ImeAction action) override { if (o.onAction) o.onAction(action); }
    };
    TypedInput::TypedInput() : m_Session(std::make_unique<Session>()) {}
    TypedInput::~TypedInput() { Stop(); }
    void TypedInput::Update(ui::Owner* owner, TypedInputOptions options) {
        if (m_Session->owner != owner) Stop();
        m_Session->owner = owner;
        m_Session->o = std::move(options);
    }
    void TypedInput::Start() { if (m_Session->owner) m_Session->owner->StartTextInput(*m_Session); }
    void TypedInput::Stop() { if (m_Session->owner) m_Session->owner->StopTextInput(*m_Session); }
    bool TypedInput::IsActive() const { return m_Session->owner && m_Session->owner->ActiveTextInput() == m_Session.get(); }
    void TypedInput::SetText(const std::string& text, int selectionStart, int selectionEnd, int composingStart, int composingEnd) {
        ui::TextInputSnapshot next{ .text = ToUtf16(text) };
        // The keyboard cuts the text at these, so none may be past its end.
        const auto inText = [length = int(next.text.size())](int i) { return std::clamp(i, 0, length); };
        next.selStart = inText(std::min(selectionStart, selectionEnd));
        next.selEnd = inText(std::max(selectionStart, selectionEnd));
        const int from = inText(composingStart), to = inText(composingEnd);
        next.compStart = from < to && composingStart >= 0 ? from : -1;
        next.compEnd = from < to && composingStart >= 0 ? to : -1;
        auto& now = m_Session->now;
        const bool moved = next.selStart != now.selStart || next.selEnd != now.selEnd || next.compStart != now.compStart || next.compEnd != now.compEnd;
        const bool other = next.text != now.text;
        now = std::move(next);
        if ((moved || other) && m_Session->owner) m_Session->owner->NotifyTextInputUpdate(*m_Session, false, moved);
    }
    void TypedInput::Restart() { if (m_Session->owner) m_Session->owner->NotifyTextInputUpdate(*m_Session, true, true); }
    TypedInput& RememberTypedInput(const TypedInputOptions& options, rt::Key key) {
        auto& input = C().RememberNew<TypedInput>({}, key);
        input.Update(C().Read(ui::LocalOwner), options);
        return input;
    }

    BackGesture& RememberBackGesture(const BackGestureOptions& o, rt::Key key) {
        const auto info = [](const Place& p) {
            return NavigationEventInfo{ p.title.empty() ? std::nullopt : std::optional(p.title), p.url.empty() ? std::nullopt : std::optional(p.url) };
        };
        std::vector<NavigationEventInfo> before;
        for (const auto& p : o.before) before.push_back(info(p));
        auto& state = RememberNavigationEventState<NavigationEventInfo>(info(o.current), std::move(before), {}, key);
        NavigationBackHandler(state, o.enabled, o.onCancelled, o.onBack, key);
        auto& g = C().RememberNew<BackGesture>({}, key);
        g.state = &state;
        return g;
    }

}
