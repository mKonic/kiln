#pragma once

// Home screen widgets, for languages other than C++ (kiln_widget.h, kpp::widget, kiln::widget). C++
// apps use kiln/glance/Glance.h. Register widgets and actions as the library loads: the system
// starts the app's process to draw a widget, without an activity.

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
#include "kiln/glance/Glance.h"
#include "kiln/runtime/Composition.h"
#include "kiln/ui/Geometry.h"

#include <kiln/Function.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kiln::foundation::widgets {

    // --- Colours and pictures ---------------------------------------------------------------------

    // The colours of the theme: the system's own, for day and night, unless Theme says otherwise.
    enum class Role : std::uint8_t {
        None, Primary, OnPrimary, PrimaryContainer, OnPrimaryContainer, Secondary, OnSecondary, SecondaryContainer, OnSecondaryContainer,
        Tertiary, OnTertiary, TertiaryContainer, OnTertiaryContainer, Error, ErrorContainer, OnError, OnErrorContainer,
        Background, OnBackground, Surface, OnSurface, SurfaceVariant, OnSurfaceVariant, Outline, InverseOnSurface, InverseSurface, InversePrimary,
        WidgetBackground,
    };
    // A colour the launcher draws: give a role, a colour (and another one for the night), or a
    // resource, by name: the app's, or "android:color/<name>".
    struct Paint {
        Role role = Role::None;
        ui::Color color = ui::Color::Unspecified();
        ui::Color night = ui::Color::Unspecified();      // color, unless it is given
        std::string resource;
    };
    // The app's drawable by name (or "android:drawable/<name>"), an address, or the bytes of a PNG,
    // JPEG or WebP.
    struct Picture {
        std::string drawable;
        std::string uri;
        std::vector<std::uint8_t> bytes;
    };
    enum class PictureScale : std::uint8_t { Fit, Crop, Fill };

    // --- Taps -------------------------------------------------------------------------------------

    // One value a tap carries: give one of these.
    struct TapValue {
        std::string name;
        std::optional<std::string> text;
        std::optional<std::int64_t> i64;
        std::optional<float> floatValue;
        std::optional<bool> boolValue;
    };
    // What a tap does without a function of the content: it opens the app (at `link`), runs an action of
    // RegisterAction, sends a broadcast (an action, a receiver class of the app, or both), or starts
    // a service class.
    struct Tap {
        bool openApp = false;
        std::string link;
        std::string action;
        std::string broadcast, receiver;
        std::string service;
        bool foregroundService = false;
        std::vector<TapValue> values;      // for the action, or the activity's extras
    };

    // --- What every element has -------------------------------------------------------------------

    enum class Shown : std::uint8_t { Visible, Invisible, Gone };

    struct LookOptions {
        // dp; the content's size unless one of these says otherwise. Resources are dimensions by name.
        std::optional<float> width, height;
        std::string widthResource, heightResource;
        bool fillWidth = false, fillHeight = false;
        bool expand = false;               // shares what is left of a row or column
        // dp; those that say the same side add up.
        float padding = 0, paddingX = 0, paddingY = 0, paddingStart = 0, paddingTop = 0, paddingEnd = 0, paddingBottom = 0;
        std::string paddingStartResource, paddingTopResource, paddingEndResource, paddingBottomResource;
        bool leftToRight = false;          // start is left and end is right, in every language
        std::optional<Paint> background;
        std::optional<Picture> backgroundPicture;
        PictureScale backgroundScale = PictureScale::Fill;
        std::optional<Paint> backgroundTint;
        float backgroundAlpha = 1;
        float cornerRadius = 0;
        std::string cornerRadiusResource;
        std::optional<bool> clipToOutline;
        Shown shown = Shown::Visible;
        std::optional<bool> enabled;
        std::string description;           // for screen readers; an image without one is decoration
        std::string testTag;
        bool widgetBackground = false;     // the whole widget's background, one per widget: the launcher rounds it
        bool radioGroup = false;           // of a row or column: its radio buttons belong together
        kiln::Function<void()> onClick;    // the widget is drawn again after it
        std::string clickKey;              // when the element's place among those with on_click changes
        std::optional<Tap> tap;
        std::string ripple;                // a drawable to show for a tap
    };

    enum class FontWeight : std::uint8_t { Unset, Normal, Medium, Bold };
    enum class TextSide : std::uint8_t { Unset, Left, Right, Center, Justify, Start, End };

    struct TextOptions {
        std::optional<Paint> color;        // black, unless it is on a button
        float fontSize = 0;                // sp; 0: the system's
        FontWeight fontWeight = FontWeight::Unset;
        std::optional<bool> italic;
        TextSide textAlign = TextSide::Unset;
        bool underline = false, lineThrough = false;
        std::string font;                  // "serif", "sans-serif", "monospace", "cursive", or another family
        int maxLines = 0;                  // 0: any number
    };

    // --- Elements ---------------------------------------------------------------------------------

    // Call these in a widget's content only.
    void Stack(const LookOptions& look = {}, ui::Alignment align = ui::Alignment::TopStart(), kiln::Function<void()> content = {}, rt::Key key = {});
    void Row(const LookOptions& look = {}, ui::Alignment align = ui::Alignment::TopStart(), kiln::Function<void()> content = {}, rt::Key key = {});
    void Column(const LookOptions& look = {}, ui::Alignment align = ui::Alignment::TopStart(), kiln::Function<void()> content = {}, rt::Key key = {});
    void Spacer(const LookOptions& look = {}, rt::Key key = {});
    void Text(const std::string& text, const LookOptions& look = {}, const TextOptions& style = {}, rt::Key key = {});

    struct PictureOptions {
        PictureScale scale = PictureScale::Fit;
        std::optional<Paint> tint;
        float alpha = 1;
    };
    void Image(const Picture& picture, const LookOptions& look = {}, const PictureOptions& options = {}, rt::Key key = {});

    // The colours are the look's background and the text's color: the theme's, unless they are given.
    void Button(const std::string& text, const LookOptions& look = {}, const TextOptions& style = {}, rt::Key key = {});

    struct ProgressOptions {
        std::optional<float> progress;     // 0 to 1; without one it only moves
        std::optional<Paint> color, track;
    };
    void LinearProgress(const LookOptions& look = {}, const ProgressOptions& options = {}, rt::Key key = {});
    struct SpinnerOptions {
        std::optional<Paint> color;
    };
    void CircularProgress(const LookOptions& look = {}, const SpinnerOptions& options = {}, rt::Key key = {});

    // A toggle's colours, the theme's unless they are given; the track is a switch's.
    struct ToggleOptions {
        std::optional<Paint> checkedColor, uncheckedColor, checkedTrack, uncheckedTrack;
        std::string label;
    };
    // `onChange` gets the new state. With a `tap` that runs an action, ActionRun::IsChecked has it.
    void CheckBox(bool checked, const LookOptions& look = {}, const ToggleOptions& toggle = {}, const TextOptions& style = {},
                  kiln::Function<void(bool)> onChange = {}, rt::Key key = {});
    void Switch(bool checked, const LookOptions& look = {}, const ToggleOptions& toggle = {}, const TextOptions& style = {},
                kiln::Function<void(bool)> onChange = {}, rt::Key key = {});
    // Its tap is on_click.
    void RadioButton(bool selected, const LookOptions& look = {}, const ToggleOptions& toggle = {}, const TextOptions& style = {}, rt::Key key = {});

    // --- Lists and grids --------------------------------------------------------------------------

    // The items of a list or grid.
    class List {
    public:
        KILN_INTERNAL explicit List(glance::LazyListScope& s) : m_S(s) {}
        void Item(kiln::Function<void()> content);
        // `id` stays the same for the same item, wherever it is: any number above -0x4000000000000000.
        void ItemWithId(std::int64_t id, kiln::Function<void()> content);
        void Items(int count, kiln::Function<void(int index)> content);
        void ItemsWithIds(int count, kiln::Function<std::int64_t(int index)> id, kiln::Function<void(int index)> content);
    private:
        glance::LazyListScope& m_S;
    };
    // For the activities its items open.
    struct ListOptions {
        std::string enterAnimation, exitAnimation;
        std::optional<bool> shareIdentity;
        std::optional<bool> allowPassThroughOnTouchOutside;
    };
    // A widget may have four lists and four grids. Items are `align`ed from side to side.
    void LazyColumn(const LookOptions& look = {}, ui::Alignment align = ui::Alignment::TopStart(), const ListOptions& options = {},
                    kiln::Function<void(List& list)> content = {}, rt::Key key = {});
    // 1 to 5 columns.
    void LazyGrid(int columns, const LookOptions& look = {}, ui::Alignment align = ui::Alignment::TopStart(), const ListOptions& options = {},
                  kiln::Function<void(List& list)> content = {}, rt::Key key = {});
    // As many columns of this many dp as there is room for.
    void AdaptiveGrid(float minWidth, const LookOptions& look = {}, ui::Alignment align = ui::Alignment::TopStart(), const ListOptions& options = {},
                      kiln::Function<void(List& list)> content = {}, rt::Key key = {});

    // One of the app's own XML layouts, by name; the content goes into its view with this id.
    void Layout(const std::string& layout, const std::string& container = {}, const LookOptions& look = {}, kiln::Function<void()> content = {}, rt::Key key = {});

    // --- Material 3 -------------------------------------------------------------------------------

    // A widget's usual frame: its background, rounded by the launcher, and a title bar above the content.
    void Scaffold(const LookOptions& look = {}, float horizontalPadding = 12, kiln::Function<void()> titleBar = {}, kiln::Function<void()> content = {}, rt::Key key = {});
    struct TitleOptions {
        std::optional<Paint> iconColor;
        bool ownIconColors = false;        // the icon as it is
        std::optional<Paint> color;
        std::string font;
    };
    // The content is what is at its end, such as buttons.
    void TitleBar(const Picture& icon, const std::string& title, const LookOptions& look = {}, const TitleOptions& options = {},
                  kiln::Function<void()> content = {}, rt::Key key = {});
    struct LabelOptions {
        std::optional<Picture> icon;
        std::optional<Paint> color;
        int maxLines = 0;                  // 0: any number
    };
    void FilledButton(const std::string& text, const LookOptions& look = {}, const LabelOptions& label = {}, rt::Key key = {});
    // The line around it has the color of the label.
    void OutlineButton(const std::string& text, const LookOptions& look = {}, const LabelOptions& label = {}, rt::Key key = {});
    struct IconButtonOptions {
        std::optional<Paint> color;
        bool filled = true;                // a round one
    };
    // 60 dp, and 48 dp. Give them a description.
    void SquareIconButton(const Picture& icon, const LookOptions& look = {}, const IconButtonOptions& options = {}, rt::Key key = {});
    void CircleIconButton(const Picture& icon, const LookOptions& look = {}, const IconButtonOptions& options = {}, rt::Key key = {});

    // --- The theme --------------------------------------------------------------------------------

    struct ThemeOptions {
        std::optional<Paint> primary, onPrimary, primaryContainer, onPrimaryContainer;
        std::optional<Paint> secondary, onSecondary, secondaryContainer, onSecondaryContainer;
        std::optional<Paint> tertiary, onTertiary, tertiaryContainer, onTertiaryContainer;
        std::optional<Paint> error, errorContainer, onError, onErrorContainer;
        std::optional<Paint> background, onBackground, surface, onSurface;
        std::optional<Paint> surfaceVariant, onSurfaceVariant, outline, inverseOnSurface;
        std::optional<Paint> inverseSurface, inversePrimary, widgetBackground;
    };
    // The content's roles have these colours; those that are not given stay as they are.
    void Theme(const ThemeOptions& colors = {}, kiln::Function<void()> content = {}, rt::Key key = {});

    // --- The widget that is drawn -----------------------------------------------------------------

    // In the content, and in its on_click: which widget this is, the one of them on the home screen, and
    // the size (dp) it is drawn for.
    std::string Name();
    int Id();
    float Width();
    float Height();
    // The widget cannot be drawn, for this reason: see Definition's onError. The rest of the content still runs.
    void Fail(const std::string& message);
    // What the launcher says of it, such as "appWidgetMinWidth".
    std::optional<std::int64_t> LauncherNumber(const std::string& name);
    // What ChangeState stored for it, in the content.
    std::optional<std::string> StateText(const std::string& name);
    std::optional<std::int64_t> StateNumber(const std::string& name);
    std::optional<bool> StateFlag(const std::string& name);
    double StateReal(const std::string& name, double otherwise = 0.0);

    // What is stored for one widget on the home screen.
    class Stored {
    public:
        KILN_INTERNAL explicit Stored(datastore::MutablePreferences& p) : m_P(p) {}
        bool Has(const std::string& name) const { return m_P.AsMap().contains(name); }
        std::optional<std::string> Text(const std::string& name) const { return m_P.Get(datastore::StringKey(name)); }
        std::int64_t Number(const std::string& name, std::int64_t otherwise = 0) const { return m_P.Get(datastore::LongKey(name)).value_or(otherwise); }
        double Real(const std::string& name, double otherwise = 0.0) const { return m_P.Get(datastore::DoubleKey(name)).value_or(otherwise); }
        bool Flag(const std::string& name, bool otherwise = false) const { return m_P.Get(datastore::BoolKey(name)).value_or(otherwise); }
        // These have no effect where it is only read.
        void SetText(const std::string& name, const std::string& value) { m_P.Set(datastore::StringKey(name), value); }
        void SetNumber(const std::string& name, std::int64_t value) { m_P.Set(datastore::LongKey(name), value); }
        void SetReal(const std::string& name, double value) { m_P.Set(datastore::DoubleKey(name), value); }
        void SetFlag(const std::string& name, bool value) { m_P.Set(datastore::BoolKey(name), value); }
        void Remove(const std::string& name) { m_P.Remove(datastore::StringKey(name)); }
        void Clear() { m_P.Clear(); }
    private:
        datastore::MutablePreferences& m_P;
    };
    // Changes it, and draws the widget again. It is deleted when the widget is removed.
    // Not for a widget that is loading: drawing it again would load it again.
    void ChangeState(const std::string& widget, int id, kiln::Function<void(Stored& state)> change, kiln::Function<void(bool)> saved = {});
    void ReadState(int id, kiln::Function<void(Stored& state)> read);

    // --- Registering ------------------------------------------------------------------------------

    // Single: once, for the widget's smallest size. Exact: for every size the launcher shows it at.
    // Responsive: for the sizes given, of which the launcher takes the one that fits.
    enum class Sizes : std::uint8_t { Single, Exact, Responsive };

    // What a widget needs before it is drawn. Call Ready once, from any thread.
    class Loading : public LongLived {
    public:
        std::string Name() const { return m_Context.name; }
        int Id() const { return m_Context.appWidgetId; }
        void Ready();
        KILN_INTERNAL explicit Loading(glance::WidgetContext c) : m_Context(std::move(c)) {}
        KILN_INTERNAL glance::WidgetContext m_Context;
        KILN_INTERNAL rt::Channel<bool> m_Ready{ 1 };
    };
    struct Definition {
        Sizes sizes = Sizes::Single;
        std::vector<ui::Size> responsiveSizes;                  // dp
        // Draws once for each update, without keeping what the content remembers for a while.
        bool immediate = false;
        bool stateless = false;                                 // nothing is stored for it
        kiln::Function<void(Loading& loading)> onLoad;          // before the first drawing
        kiln::Function<void(int id)> onDelete;
        // The content could not be drawn, or it called Fail. Without it the widget says so, in
        // `errorLayout` if there is one.
        kiln::Function<void(const std::string& message)> onError;
        std::string errorLayout;
        // The picture in the launcher's list of widgets (Android 15): see ShowPreviews.
        kiln::Function<void(int category)> preview;
        Sizes previewSizes = Sizes::Single;
        std::vector<ui::Size> previewResponsiveSizes;           // dp
    };
    void RegisterWidget(const std::string& name, kiln::Function<void()> draw, const Definition& definition = {});

    // A tap that runs an action. The widget is drawn again when the function returns and the state it
    // changed is stored, or after Finish if it called FinishLater.
    class ActionRun : public LongLived {
    public:
        std::string Widget() const { return m_Context.widget; }
        int Id() const { return m_Context.appWidgetId; }
        // The tap's values.
        std::optional<std::string> Text(const std::string& name) const { return Value<std::string>(name); }
        std::optional<std::int64_t> Number(const std::string& name) const { return Value<std::int64_t>(name); }
        std::optional<float> Real(const std::string& name) const { return Value<float>(name); }
        std::optional<bool> Flag(const std::string& name) const { return Value<bool>(name); }
        // The new state of a check box or switch.
        std::optional<bool> IsChecked() const { return m_Context.parameters.Get(glance::ToggleableStateKey); }
        void ChangeState(kiln::Function<void(Stored& state)> change);
        void FinishLater() { m_Later = true; }
        // Once, from any thread.
        void Finish();
        KILN_INTERNAL explicit ActionRun(glance::ActionContext c) : m_Context(std::move(c)) {}
        KILN_INTERNAL glance::ActionContext m_Context;
        KILN_INTERNAL std::vector<kiln::Function<void(Stored&)>> m_Changes;
        KILN_INTERNAL bool m_Later = false;
        KILN_INTERNAL rt::Channel<bool> m_Finished{ 1 };
    private:
        template<typename T> std::optional<T> Value(const std::string& name) const {
            return m_Context.parameters.Get(glance::ActionParameters::Key<T>{ name });
        }
    };
    void RegisterAction(const std::string& name, kiln::Function<void(ActionRun& run)> run);

    // --- From the app -----------------------------------------------------------------------------

    // Draws all of them again, one, or those whose state passes.
    void UpdateAll(const std::string& widget);
    void Update(const std::string& widget, int id);
    void UpdateIf(const std::string& widget, kiln::Function<bool(Stored& state)> passes);
    // Those on the home screen.
    std::vector<int> Ids(const std::string& widget);
    // Calls `size` with each size (dp) the launcher shows it at.
    void EachSize(int id, kiln::Function<void(float width, float height)> size);

    struct PinOptions {
        ui::Size preview;                  // dp: shows a drawing of this size
        std::string link;                  // opened when it is placed
    };
    // Asks the user to put one on the home screen. `asked` gets whether the launcher can.
    void RequestPin(const std::string& widget, const PinOptions& options = {}, kiln::Function<void(bool)> asked = {});
    // For the launcher's list of widgets: each category (1 the home screen, 2 the lock screen, 4 search;
    // added up, they share one) gets the widget's `preview`. `shown` gets false when the system
    // refuses for now.
    void ShowPreviews(const std::string& widget, const std::vector<int>& categories = {}, kiln::Function<void(bool)> shown = {});

}
