#pragma once

// The screen the content is on, as values and callbacks, for languages other than C++ (kiln_platform.h,
// kpp::platform, kiln::platform). C++ apps use the locals of ui/Locals.h, ui/PlatformServices.h and
// ui/Configuration.h, ui/MediaQuery.h, ui/FullyDrawn.h and foundation/NavigationEvent.h.

#include <kiln/Function.h>

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/foundation/NavigationEvent.h"
#include "kiln/runtime/Composition.h"
#include "kiln/ui/Clip.h"
#include "kiln/ui/Configuration.h"
#include "kiln/ui/Focus.h"
#include "kiln/ui/Insets.h"
#include "kiln/ui/Locals.h"
#include "kiln/ui/MediaQuery.h"
#include "kiln/ui/Pointer.h"
#include "kiln/ui/SystemBars.h"
#include "kiln/ui/TextInput.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kiln::foundation::platform {

    // --- What it is like --------------------------------------------------------------------------
    // Content that asks runs again when the answer is another.

    // The device's settings and its screen (Android's Configuration).
    class Device {
    public:
        explicit Device(ui::Configuration c) : m_C(std::move(c)) {}
        float FontScale() const { return m_C.fontScale; }
        int DensityDpi() const { return m_C.densityDpi; }
        int WidthDp() const { return m_C.screenWidthDp; }
        int HeightDp() const { return m_C.screenHeightDp; }
        int SmallestWidthDp() const { return m_C.smallestScreenWidthDp; }
        bool IsLandscape() const { return m_C.orientation == ui::Configuration::kOrientationLandscape; }
        bool IsDark() const { return m_C.IsNightModeActive(); }
        bool IsRound() const { return m_C.IsScreenRound(); }
        bool HasWideColors() const { return m_C.IsScreenWideColorGamut(); }
        bool IsHdr() const { return m_C.IsScreenHdr(); }
        int Rotation() const { return m_C.displayRotation; }          // Surface.ROTATION_*
        int UiMode() const { return m_C.uiMode; }                     // Configuration.UI_MODE_*
        int Keyboard() const { return m_C.keyboard; }                 // Configuration.KEYBOARD_*
        int Touchscreen() const { return m_C.touchscreen; }           // Configuration.TOUCHSCREEN_*
        int Navigation() const { return m_C.navigation; }             // Configuration.NAVIGATION_*
    private:
        ui::Configuration m_C;
    };
    Device CurrentDevice();

    // The window and what is around it (a media query).
    class Surroundings {
    public:
        explicit Surroundings(const ui::UiMediaScope& scope) : m_S(scope), m_Posture(scope.GetWindowPosture()) {}
        ui::Dp WindowWidth() const { return m_S.WindowWidth(); }
        ui::Dp WindowHeight() const { return m_S.WindowHeight(); }
        ui::UiMediaScope::PointerPrecision Pointer() const { return m_S.GetPointerPrecision(); }
        ui::UiMediaScope::KeyboardKind Keyboard() const { return m_S.GetKeyboardKind(); }
        ui::UiMediaScope::ViewingDistance Distance() const { return m_S.GetViewingDistance(); }
        bool HasMicrophone() const { return m_S.HasMicrophone(); }
        bool HasCamera() const { return m_S.HasCamera(); }
        // Half open, standing on a table.
        bool IsTabletop() const { return m_Posture.IsTabletop(); }
        int FoldCount() const { return int(m_Posture.folds.size()); }
        bool FoldIsHalfOpened(int index) const { return m_Posture.folds.at(std::size_t(index)).state == ui::UiMediaScope::FoldState::HalfOpened; }
        bool FoldIsHorizontal(int index) const { return m_Posture.folds.at(std::size_t(index)).orientation == ui::UiMediaScope::FoldOrientation::Horizontal; }
    private:
        const ui::UiMediaScope& m_S;
        ui::UiMediaScope::WindowPosture m_Posture;
    };
    Surroundings CurrentSurroundings();

    bool IsWindowFocused();
    // The keys held down now; content that asks runs again when they change.
    class HeldKeys {
    public:
        explicit HeldKeys(ui::PointerKeyboardModifiers m) : m_M(m) {}
        bool HasCtrl() const { return m_M.IsCtrlPressed(); }
        bool HasShift() const { return m_M.IsShiftPressed(); }
        bool HasAlt() const { return m_M.IsAltPressed(); }
        bool HasAltGraph() const { return m_M.IsAltGraphPressed(); }
        bool HasMeta() const { return m_M.IsMetaPressed(); }
        bool HasFunction() const { return m_M.IsFunctionPressed(); }
        bool HasSymbol() const { return m_M.IsSymPressed(); }
        bool HasCapsLock() const { return m_M.IsCapsLockOn(); }        // on
        bool HasNumLock() const { return m_M.IsNumLockOn(); }
        bool HasScrollLock() const { return m_M.IsScrollLockOn(); }
    private:
        ui::PointerKeyboardModifiers m_M;
    };
    HeldKeys KeysHeld();
    // px, without the system bars taken off.
    ui::IntSize WindowSize();
    bool IsInMultiWindowMode();
    bool Is24HourFormat();
    bool IsTelevision();
    // The user's languages, the most preferred first: "en-US".
    std::vector<std::string> CurrentLocales();
    void WithLocales(const std::vector<std::string>& languageTags, kiln::Function<void()> content, rt::Key key = {});

    // What the toolbar over a selection offers, until it is hidden.
    enum class TextToolbarEntry : std::uint8_t { Copy, Paste, Cut, SelectAll, Autofill };
    class TextToolbarMenu : public LongLived {
    public:
        bool Has(TextToolbarEntry entry) const { return bool(m_Do[std::size_t(entry)]); }
        void Choose(TextToolbarEntry entry) { if (const auto f = m_Do[std::size_t(entry)]) f(); }
        KILN_INTERNAL std::array<kiln::Function<void()>, 5> m_Do;
    };
    // px per dp, and the user's text size.
    ui::Density CurrentDensity();
    void WithDensity(const ui::Density& density, kiln::Function<void()> content, rt::Key key = {});
    ui::LayoutDirection CurrentLayoutDirection();
    void WithLayoutDirection(ui::LayoutDirection direction, kiln::Function<void()> content, rt::Key key = {});
    // How far and how long fingers move and press (Android's ViewConfiguration).
    ui::ViewConfiguration CurrentTouchSettings();
    void WithTouchSettings(const ui::ViewConfiguration& settings, kiln::Function<void()> content, rt::Key key = {});
    // Opens links in the content, in place of the browser.
    void WithLinksOpenedBy(kiln::Function<void(const std::string& uri)> open, kiln::Function<void()> content, rt::Key key = {});
    // The same for what the content makes the phone do: vibrations, the sound of a click, and copied texts.
    void WithFeedbackBy(kiln::Function<void(ui::HapticFeedbackType type)> feel, kiln::Function<void()> content, rt::Key key = {});
    void WithClickSoundBy(kiln::Function<void()> play, kiln::Function<void()> content, rt::Key key = {});
    void WithClipboardBy(kiln::Function<void(const std::string& text)> copy, kiln::Function<std::optional<std::string>()> paste, kiln::Function<void()> content, rt::Key key = {});
    // `show` gets where the selection is and which entries there are; each of them is called to do it.
    void WithTextToolbarBy(kiln::Function<void(ui::Rect rect, TextToolbarMenu& menu)> show, kiln::Function<void()> hide, kiln::Function<void()> content, rt::Key key = {});
    // Whether the cursor of a text field blinks: off, a picture of it is always the same.
    void WithCursorBlinking(bool blinking, kiln::Function<void()> content, rt::Key key = {});
    // Content that is shown as an example, in a tool, and must not start anything.
    void WithPreview(bool preview, kiln::Function<void()> content, rt::Key key = {});
    bool IsPreview();

    // Whether a service that reads or operates the screen is on.
    ui::AccessibilityServiceState CurrentAccessibilityServices();
    // How long something that goes away by itself should stay for this user.
    std::int64_t RecommendedTimeoutMillis(std::int64_t millis, bool hasIcons = false, bool hasText = true, bool hasControls = false);

    // --- What can be done with it -----------------------------------------------------------------

    // What was copied.
    class Clip {
    public:
        explicit Clip(ui::ClipEntry e) : m_E(std::move(e)) {}
        std::optional<std::string> Text() const { return m_E.ReadText(); }
        std::optional<std::string> Html() const { return m_E.ReadHtml(); }
        std::optional<std::string> Url() const { return m_E.ReadUrl(); }
        std::string Label() const { return m_E.clipMetadata.label; }
        bool Has(const std::string& mimeType) const { return m_E.clipMetadata.HasMimeType(mimeType); }
        int Count() const { return int(m_E.items.size()); }
        std::optional<std::string> ItemText(int index) const { return m_E.items.at(std::size_t(index)).text; }
        std::optional<std::string> ItemUri(int index) const { return m_E.items.at(std::size_t(index)).uri; }
    private:
        ui::ClipEntry m_E;
    };

    enum class BarsBehavior { Default = 1, ShownForAMomentBySwipe = 2 };

    // The text toolbar's entries that are given; each closes it.
    struct TextToolbarEntries {
        kiln::Function<void()> onCopy, onPaste, onCut, onSelectAll, onAutofill;
    };

    // The window the content is in, to use from callbacks.
    class Screen : public LongLived {
    public:
        // The clipboard.
        void Copy(const std::string& text, const std::string& label = {});
        void CopyHtml(const std::string& html, const std::string& text);
        void CopyUri(const std::string& uri, const std::string& text = {});
        void ClearClipboard();
        // Without reading it, which Android tells the user of.
        bool CanPaste() const;
        // Nothing where there is none, or it may not be read now.
        std::optional<Clip> Paste() const;

        // Focus and the keyboard.
        void ClearFocus(bool force = false);
        // False when there is nothing in that direction.
        bool MoveFocus(ui::FocusDirection direction);
        void ShowKeyboard();
        void HideKeyboard();
        // Whether it is used by touch, not with keys.
        bool IsTouched() const;
        bool StopBeingTouched();

        void Feel(ui::HapticFeedbackType type);
        void PlayClickSound();
        void OpenUri(const std::string& uri);

        // What was typed in the fields is offered to be saved, or is not.
        void SaveAutofill();
        void DropAutofill();

        // The toolbar over a selection, at a place in the window (px).
        void ShowTextToolbar(ui::Rect rect, TextToolbarEntries entries);
        void HideTextToolbar();

        // The system bars: their colours, whether their icons are dark, and hiding them.
        void StyleSystemBars(const ui::SystemBarStyle& status, const ui::SystemBarStyle& navigation);
        void SetSystemBarIcons(bool darkStatusIcons, bool darkNavigationIcons);
        void ShowSystemBars();
        void HideSystemBars(BarsBehavior behavior = BarsBehavior::ShownForAMomentBySwipe);
        void SetInsetsVisible(ui::InsetsType type, bool visible);

        KILN_INTERNAL ui::Owner* owner = nullptr;
        KILN_INTERNAL std::shared_ptr<ui::HapticFeedback> haptics;
        KILN_INTERNAL std::shared_ptr<ui::SoundEffect> sound;
        KILN_INTERNAL std::shared_ptr<void> clipboard, focus, inputMode, keyboard, uris, toolbar;
        KILN_INTERNAL void* autofill = nullptr;
    };
    Screen& RememberScreen(rt::Key key = {});

    // --- While the content shows --------------------------------------------------------------------

    // Not in screenshots, recordings or the list of recent apps while `secure`.
    void SecureWindow(bool secure = true, rt::Key key = {});
    // A lazy list keeps the item this is in while `kept`, also when it scrolls away.
    void KeepItem(bool kept = true, rt::Key key = {});
    // The system wants memory back: ComponentCallbacks2.TRIM_MEMORY_*.
    void OnTrimMemory(kiln::Function<void(int level)> callback, rt::Key key = {});
    // The app shows what matters: Android measures its start until then. `ready` runs again when a state it
    // read changes.
    void ReportDrawnWhen(kiln::Function<bool()> ready);
    void ReportDrawn();

    // --- Typing into something of your own -----------------------------------------------------------

    // For what draws its own text, such as a terminal; the text fields do this themselves. Places count
    // UTF-16 units. Each callback says what the keyboard wants done; when it is done, tell with SetText.
    struct TypedInputOptions {
        ui::KeyboardType keyboard = ui::KeyboardType::Text;
        ui::ImeAction action = ui::ImeAction::Default;
        ui::Capitalization capitalization = ui::Capitalization::None;
        bool autoCorrect = true, singleLine = false;
        // Text in place of what is being composed, or else of the selection. `cursor`: where it goes, 1 is
        // after the text, 0 before it.
        kiln::Function<void(const std::string& text, int cursor)> onText;
        // The same, but it is still being composed: shown underlined, and may be replaced.
        kiln::Function<void(const std::string& text, int cursor)> onComposing;
        // What is there from `start` to `end` is being composed again.
        kiln::Function<void(int start, int end)> onComposeAgain;
        kiln::Function<void()> onComposed;      // stays as it is
        kiln::Function<void(int before, int after)> onDelete;     // around the selection
        kiln::Function<void(int start, int end)> onSelect;
        kiln::Function<void(ui::ImeAction action)> onAction;
    };
    class TypedInput : public LongLived {
    public:
        // Shows the keyboard, which then types here, no longer into what it did before.
        void Start();
        void Stop();
        bool IsActive() const;
        // The text around the cursor, what is selected in it, and what is being composed (-1: nothing).
        void SetText(const std::string& text, int selectionStart, int selectionEnd, int composingStart = -1, int composingEnd = -1);
        // The text is another one than the keyboard could know of: it forgets what it was composing.
        void Restart();
        KILN_INTERNAL TypedInput();
        KILN_INTERNAL ~TypedInput();
        KILN_INTERNAL void Update(ui::Owner* owner, TypedInputOptions options);
    private:
        struct Session;
        std::unique_ptr<Session> m_Session;
    };
    // The keyboard goes when the content does.
    TypedInput& RememberTypedInput(const TypedInputOptions& options, rt::Key key = {});

    // --- The back gesture -----------------------------------------------------------------------------

    // How far the back gesture is, for content that follows it.
    class BackGesture : public LongLived {
    public:
        bool InProgress() const { return state->TransitionState().inProgress; }
        float Progress() const { return state->TransitionState().latestEvent.progress; }
        ui::SwipeEdge Edge() const { return state->TransitionState().latestEvent.swipeEdge; }
        ui::Offset Touch() const { const auto e = state->TransitionState().latestEvent; return { e.touchX, e.touchY }; }
        KILN_INTERNAL NavigationEventState<>* state = nullptr;
    };
    // One place in the app, as assistants and the browser know it.
    struct Place {
        std::string title, url;
    };
    struct BackGestureOptions {
        bool enabled = true;
        kiln::Function<void()> onBack, onCancelled;
        Place current;
        std::vector<Place> before;     // where back leads, the last first
    };
    BackGesture& RememberBackGesture(const BackGestureOptions& options, rt::Key key = {});

}
