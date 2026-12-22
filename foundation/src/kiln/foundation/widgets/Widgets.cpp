#include "kiln/foundation/widgets/Widgets.h"

#include "kiln/Log.h"
#include "kiln/glance/GlanceComponents.h"

#include <climits>
#include <map>
#include <memory>
#include <stdexcept>

namespace kiln::foundation::widgets {

    namespace {
        namespace g = kiln::glance;

        // The widget whose content or on_click runs.
        thread_local const g::WidgetContext* g_Drawn = nullptr;
        struct Drawing {
            const g::WidgetContext* before = g_Drawn;
            explicit Drawing(const g::WidgetContext& c) { g_Drawn = &c; }
            ~Drawing() { g_Drawn = before; }
        };
        // Why the content that runs cannot be drawn.
        thread_local std::string* g_Failure = nullptr;
        void Draw(const g::WidgetContext& c, const kiln::Function<void()>& content) {
            struct Failure {
                std::string why;
                std::string* before = g_Failure;
                Failure() { g_Failure = &why; }
                ~Failure() { g_Failure = before; }
            } failure;
            {
                Drawing now(c);
                if (content) content();
            }
            if (!failure.why.empty()) throw std::runtime_error(failure.why);
        }
        // Exceptions do not pass through the functions of C: what cannot be drawn is kept until the
        // content is over.
        template<typename F> void Checked(F f) {
            try {
                f();
            } catch (const std::exception& e) {
                if (!g_Failure) throw;
                Fail(e.what());
            }
        }

        const g::ColorProvider& Themed(Role role) {
            const g::ColorProviders& c = g::GlanceTheme::colors();
            switch (role) {
                case Role::Primary: return c.primary;
                case Role::OnPrimary: return c.onPrimary;
                case Role::PrimaryContainer: return c.primaryContainer;
                case Role::OnPrimaryContainer: return c.onPrimaryContainer;
                case Role::Secondary: return c.secondary;
                case Role::OnSecondary: return c.onSecondary;
                case Role::SecondaryContainer: return c.secondaryContainer;
                case Role::OnSecondaryContainer: return c.onSecondaryContainer;
                case Role::Tertiary: return c.tertiary;
                case Role::OnTertiary: return c.onTertiary;
                case Role::TertiaryContainer: return c.tertiaryContainer;
                case Role::OnTertiaryContainer: return c.onTertiaryContainer;
                case Role::Error: return c.error;
                case Role::ErrorContainer: return c.errorContainer;
                case Role::OnError: return c.onError;
                case Role::OnErrorContainer: return c.onErrorContainer;
                case Role::Background: return c.background;
                case Role::OnBackground: return c.onBackground;
                case Role::Surface: return c.surface;
                case Role::OnSurface: return c.onSurface;
                case Role::SurfaceVariant: return c.surfaceVariant;
                case Role::OnSurfaceVariant: return c.onSurfaceVariant;
                case Role::Outline: return c.outline;
                case Role::InverseOnSurface: return c.inverseOnSurface;
                case Role::InverseSurface: return c.inverseSurface;
                case Role::InversePrimary: return c.inversePrimary;
                case Role::WidgetBackground: return c.widgetBackground;
                case Role::None: break;
            }
            static const g::ColorProvider none;
            return none;
        }
        g::ColorProvider ColorOf(const Paint& p) {
            if (p.role != Role::None) return Themed(p.role);
            if (!p.resource.empty()) return g::ColorProvider::Resource(p.resource);
            if (!p.color.Specified() && !p.night.Specified()) return {};
            const std::uint32_t day = (p.color.Specified() ? p.color : p.night).argb;
            return { day, p.night.Specified() ? p.night.argb : day };
        }
        g::ColorProvider ColorOf(const std::optional<Paint>& p) { return p ? ColorOf(*p) : g::ColorProvider{}; }
        g::ColorProvider Or(const std::optional<Paint>& p, const g::ColorProvider& otherwise) {
            const g::ColorProvider c = ColorOf(p);
            return c.set ? c : otherwise;
        }
        std::optional<g::ColorFilter> TintOf(const std::optional<Paint>& p) {
            const g::ColorProvider c = ColorOf(p);
            return c.set ? std::optional(g::ColorFilter::Tint(c)) : std::nullopt;
        }
        g::ImageProvider ImageOf(const Picture& p) { return { p.drawable, p.bytes, p.uri }; }
        g::ContentScale ScaleOf(PictureScale s) {
            return s == PictureScale::Crop ? g::ContentScale::Crop : s == PictureScale::Fill ? g::ContentScale::FillBounds : g::ContentScale::Fit;
        }
        g::ActionParameters ParametersOf(const std::vector<TapValue>& values) {
            g::MutableActionParameters out;
            for (const TapValue& v : values) {
                if (v.text) out.Put({ v.name, *v.text });
                else if (v.i64) out.Put({ v.name, *v.i64 });
                else if (v.floatValue) out.Put({ v.name, *v.floatValue });
                else if (v.boolValue) out.Put({ v.name, *v.boolValue });
            }
            return out;
        }
        g::Action ActionOf(const Tap& t) {
            if (!t.action.empty()) return g::ActionRunCallback(t.action, ParametersOf(t.values));
            if (!t.broadcast.empty() || !t.receiver.empty()) return g::ActionSendBroadcast(t.broadcast, t.receiver);
            if (!t.service.empty()) return g::ActionStartService(t.service, t.foregroundService);
            if (t.openApp || !t.link.empty()) return g::ActionStartActivity(t.link, ParametersOf(t.values));
            return {};
        }
        g::Action RunsHere(kiln::Function<void()> f, const std::string& key) {
            if (g_Drawn) f = [f = std::move(f), drawn = *g_Drawn] { Drawing here(drawn); f(); };
            return g::LambdaAction(std::move(f), key);
        }
        g::Action ActionOf(const LookOptions& look) {
            if (look.onClick) return RunsHere(look.onClick, look.clickKey);
            return look.tap ? ActionOf(*look.tap) : g::Action{};
        }
        // A toggle's: the RemoteViews say what changed only to an action of the app.
        g::Action ActionOf(const LookOptions& look, bool checked, const kiln::Function<void(bool)>& onChange) {
            if (onChange) return RunsHere([onChange, checked] { onChange(!checked); }, look.clickKey);
            return ActionOf(look);
        }

        g::Dimension Along(const std::optional<float>& dp, const std::string& resource, bool fill) {
            if (dp) return g::Dimension::Dp(*dp);
            return !resource.empty() ? g::Dimension::Resource(resource) : fill ? g::Dimension::Fill() : g::Dimension::Wrap();
        }
        // `own`: the element shows its background, state or tap itself.
        struct Own { bool tap = false, background = false, enabled = false, description = false; };
        g::GlanceModifier ModifierOf(const LookOptions& o, Own own = {}) {
            g::GlanceModifier m;
            if (o.widgetBackground) m = g::AppWidgetBackground(m);
            if (!own.background) {
                if (const g::ColorProvider c = ColorOf(o.background); c.set) m = g::Background(m, c);
            }
            if (o.backgroundPicture) m = g::Background(m, ImageOf(*o.backgroundPicture), ScaleOf(o.backgroundScale), TintOf(o.backgroundTint), o.backgroundAlpha);
            if (!own.tap) {
                g::Action a = ActionOf(o);
                if (a.kind != g::Action::Kind::None) m = g::Clickable(m, std::move(a), o.ripple);
            }
            if (o.expand) m = g::DefaultWeight(m);
            if (o.width || !o.widthResource.empty() || o.fillWidth) m = g::Width(m, Along(o.width, o.widthResource, o.fillWidth));
            if (o.height || !o.heightResource.empty() || o.fillHeight) m = g::Height(m, Along(o.height, o.heightResource, o.fillHeight));
            const float start = o.padding + o.paddingX + o.paddingStart, end = o.padding + o.paddingX + o.paddingEnd;
            const float top = o.padding + o.paddingY + o.paddingTop, bottom = o.padding + o.paddingY + o.paddingBottom;
            if (start != 0 || top != 0 || end != 0 || bottom != 0)
                m = o.leftToRight ? g::AbsolutePadding(m, start, top, end, bottom) : g::Padding(m, start, top, end, bottom);
            if (!o.paddingStartResource.empty() || !o.paddingTopResource.empty() || !o.paddingEndResource.empty() || !o.paddingBottomResource.empty())
                m = o.leftToRight ? g::AbsolutePaddingResource(m, o.paddingStartResource, o.paddingTopResource, o.paddingEndResource, o.paddingBottomResource)
                                  : g::PaddingResource(m, o.paddingStartResource, o.paddingTopResource, o.paddingEndResource, o.paddingBottomResource);
            if (!o.cornerRadiusResource.empty()) m = g::CornerRadius(m, g::Dimension::Resource(o.cornerRadiusResource));
            else if (o.cornerRadius > 0) m = g::CornerRadius(m, o.cornerRadius);
            if (o.clipToOutline) m = g::ClipToOutline(m, *o.clipToOutline);
            if (o.shown != Shown::Visible) m = g::VisibilityOf(m, o.shown == Shown::Gone ? g::Visibility::Gone : g::Visibility::Invisible);
            if (o.enabled && !own.enabled) m = g::Enabled(m, *o.enabled);
            if (const bool described = !own.description && !o.description.empty(); described || !o.testTag.empty())
                m = g::Semantics(m, [&](g::SemanticsPropertyReceiver& s) {
                    if (described) s.SetContentDescription(o.description);
                    if (!o.testTag.empty()) s.SetTestTag(o.testTag);
                });
            if (o.radioGroup) m = g::SelectableGroup(m);
            return m;
        }
        std::optional<std::string> DescriptionOf(const LookOptions& o) { return o.description.empty() ? std::nullopt : std::optional(o.description); }

        g::Alignment AlignmentOf(ui::Alignment a) {
            using H = g::HorizontalAlignment;
            using V = g::VerticalAlignment;
            return { a.horizontal < -0.5f ? H::Start : a.horizontal > 0.5f ? H::End : H::CenterHorizontally,
                     a.vertical < -0.5f ? V::Top : a.vertical > 0.5f ? V::Bottom : V::CenterVertically };
        }
        int LinesOf(int maxLines) { return maxLines > 0 ? maxLines : INT_MAX; }
        // None when nothing is said: the system's.
        std::optional<g::TextStyle> StyleOf(const TextOptions& o) {
            const g::ColorProvider color = ColorOf(o.color);
            if (!color.set && o.fontSize <= 0 && o.fontWeight == FontWeight::Unset && !o.italic && o.textAlign == TextSide::Unset && !o.underline && !o.lineThrough && o.font.empty())
                return std::nullopt;
            g::TextStyle s;
            s.color = color;
            s.fontSize = o.fontSize;
            if (o.fontWeight != FontWeight::Unset) s.fontWeight = g::FontWeight(int(o.fontWeight) - 1);
            if (o.italic) s.fontStyle = *o.italic ? g::FontStyle::Italic : g::FontStyle::Normal;
            if (o.textAlign != TextSide::Unset) s.textAlign = g::TextAlign(int(o.textAlign) - 1);
            if (o.underline || o.lineThrough) s.textDecoration = g::TextDecoration{ (o.underline ? 1 : 0) | (o.lineThrough ? 2 : 0) };
            if (!o.font.empty()) s.fontFamily = g::FontFamily{ o.font };
            return s;
        }
        g::ButtonColors ButtonColorsOf(const LookOptions& look, const std::optional<Paint>& color) {
            return g::ButtonDefaults::buttonColors(ColorOf(look.background), ColorOf(color));
        }
        // Checkable colours where only some are given: the theme's for the others.
        bool Colored(const ToggleOptions& t) { return t.checkedColor || t.uncheckedColor || t.checkedTrack || t.uncheckedTrack; }
        std::optional<ui::ActivityOptions> ActivityOf(const ListOptions& o) {
            if (o.enterAnimation.empty() && o.exitAnimation.empty() && !o.shareIdentity && !o.allowPassThroughOnTouchOutside) return std::nullopt;
            ui::ActivityOptions a;
            a.enterAnimation = o.enterAnimation;
            a.exitAnimation = o.exitAnimation;
            a.shareIdentity = o.shareIdentity;
            a.allowPassThroughOnTouchOutside = o.allowPassThroughOnTouchOutside;
            return a;
        }
        kiln::Function<void(g::LazyListScope&)> ListContent(kiln::Function<void(List&)> content) {
            return [content = std::move(content)](g::LazyListScope& s) {
                List list(s);
                if (content) content(list);
            };
        }

        // Those that are at work: a job that is dropped is cancelled.
        void LaunchKept(rt::Task<> task) {
            static auto* jobs = new std::vector<rt::Job>;
            std::erase_if(*jobs, [](const rt::Job& j) { return j.Done(); });
            jobs->push_back(rt::Launch(rt::Dispatcher::Main(), std::move(task)));
        }
        // What other languages hold until they are done with it.
        template<typename T> std::map<T*, std::shared_ptr<T>>& Held() {
            static auto* all = new std::map<T*, std::shared_ptr<T>>;
            return *all;
        }
        // Lets it go, and wakes what waits for it.
        template<typename T> void Release(T* of, rt::Channel<bool> T::*done) {
            rt::Dispatcher::Ui().PostFromAnyThread([of, done] {
                const auto it = Held<T>().find(of);
                if (it == Held<T>().end()) return;
                const std::shared_ptr<T> self = std::move(it->second);
                Held<T>().erase(it);
                ((*self).*done).TrySend(true);
            });
        }
        const datastore::Preferences* StateNow() {
            return std::any_cast<datastore::Preferences>(&g::detail::CurrentStateAny());
        }
        template<typename T> std::optional<T> FromState(const datastore::PreferenceKey<T>& key) {
            const datastore::Preferences* now = StateNow();
            return now ? now->Get(key) : std::nullopt;
        }
        rt::Task<> Changing(std::string widget, int id, kiln::Function<void(Stored&)> change, kiln::Function<void(bool)> saved) {
            bool ok = true;
            try {
                co_await g::UpdateAppWidgetState(id, [&](datastore::MutablePreferences& p) { Stored s(p); change(s); });
            } catch (const std::exception& e) {
                ok = false;
                log::Error("kiln", "the state of widget {} was not saved: {}", id, e.what());
            }
            if (ok) g::Update(widget, id);
            if (saved) saved(ok);
        }
        rt::Task<> Reading(int id, kiln::Function<void(Stored&)> read) {
            datastore::MutablePreferences copy;
            try {
                copy = datastore::MutablePreferences(co_await g::GetAppWidgetState(*g::PreferencesGlanceStateDefinition(), id));
            } catch (const std::exception& e) {
                log::Error("kiln", "the state of widget {} was not read: {}", id, e.what());
            }
            Stored s(copy);
            read(s);
        }
        rt::Task<> UpdatingIf(std::string widget, kiln::Function<bool(Stored&)> passes) {
            for (int id : g::GetGlanceIds(widget)) {
                bool draw = false;
                co_await Reading(id, [&](Stored& s) { draw = passes(s); });
                if (draw) g::Update(widget, id);
            }
        }
        // A task's answer; what went wrong is logged, and is a no.
        rt::Task<> Answering(rt::Task<bool> task, std::string what, kiln::Function<void(bool)> answer) {
            bool ok = false;
            try {
                ok = co_await std::move(task);
            } catch (const std::exception& e) {
                log::Error("kiln", "{}: {}", what, e.what());
            }
            if (answer) answer(ok);
        }
        rt::Task<bool> ShowingPreviews(std::string widget, std::vector<int> categories) {
            const int result = categories.empty() ? co_await g::SetWidgetPreviews(widget) : co_await g::SetWidgetPreviews(widget, categories);
            co_return result == g::SET_WIDGET_PREVIEWS_RESULT_SUCCESS;
        }
        g::SizeMode ModeOf(Sizes s) { return s == Sizes::Exact ? g::SizeMode::Exact : s == Sizes::Responsive ? g::SizeMode::Responsive : g::SizeMode::Single; }
        using Content = kiln::Function<void(const g::WidgetContext&)>;
    }

    // --- elements ---------------------------------------------------------------------------------

    void Stack(const LookOptions& look, ui::Alignment align, kiln::Function<void()> content, rt::Key) { g::Box(ModifierOf(look), AlignmentOf(align), std::move(content)); }
    void Row(const LookOptions& look, ui::Alignment align, kiln::Function<void()> content, rt::Key) { g::Row(ModifierOf(look), AlignmentOf(align), std::move(content)); }
    void Column(const LookOptions& look, ui::Alignment align, kiln::Function<void()> content, rt::Key) { g::Column(ModifierOf(look), AlignmentOf(align), std::move(content)); }
    void Spacer(const LookOptions& look, rt::Key) { g::Spacer(ModifierOf(look)); }
    void Text(const std::string& text, const LookOptions& look, const TextOptions& style, rt::Key) {
        g::TextStyle s = StyleOf(style).value_or(g::TextDefaults::defaultTextStyle());
        if (!s.color.set) s.color = g::TextDefaults::defaultTextColor();
        g::Text(text, ModifierOf(look), std::move(s), LinesOf(style.maxLines));
    }
    void Image(const Picture& picture, const LookOptions& look, const PictureOptions& options, rt::Key) {
        g::Image(ImageOf(picture), DescriptionOf(look), ModifierOf(look, { .description = true }), ScaleOf(options.scale), TintOf(options.tint), options.alpha);
    }
    void Button(const std::string& text, const LookOptions& look, const TextOptions& style, rt::Key) {
        g::Button(text, ActionOf(look), ModifierOf(look, { .tap = true, .background = true, .enabled = true }), look.enabled.value_or(true), StyleOf(style),
                  ButtonColorsOf(look, style.color), LinesOf(style.maxLines));
    }
    void LinearProgress(const LookOptions& look, const ProgressOptions& options, rt::Key) {
        const g::ColorProvider color = Or(options.color, g::ProgressIndicatorDefaults::IndicatorColorProvider());
        const g::ColorProvider track = Or(options.track, g::ProgressIndicatorDefaults::BackgroundColorProvider());
        if (options.progress) g::LinearProgressIndicator(*options.progress, ModifierOf(look), color, track);
        else g::LinearProgressIndicator(ModifierOf(look), color, track);
    }
    void CircularProgress(const LookOptions& look, const SpinnerOptions& options, rt::Key) {
        g::CircularProgressIndicator(ModifierOf(look), Or(options.color, g::ProgressIndicatorDefaults::IndicatorColorProvider()));
    }
    void CheckBox(bool checked, const LookOptions& look, const ToggleOptions& toggle, const TextOptions& style, kiln::Function<void(bool)> onChange, rt::Key) {
        const g::ColorProviders& theme = g::GlanceTheme::colors();
        std::optional<g::CheckBoxColors> colors;
        if (Colored(toggle)) colors = g::CheckBoxColors{ { {}, Or(toggle.checkedColor, theme.primary), Or(toggle.uncheckedColor, theme.onSurface) } };
        g::CheckBox(checked, ActionOf(look, checked, onChange), ModifierOf(look, { .tap = true }), toggle.label, StyleOf(style), std::move(colors), LinesOf(style.maxLines));
    }
    void Switch(bool checked, const LookOptions& look, const ToggleOptions& toggle, const TextOptions& style, kiln::Function<void(bool)> onChange, rt::Key) {
        const g::ColorProviders& theme = g::GlanceTheme::colors();
        std::optional<g::SwitchColors> colors;
        if (Colored(toggle))
            colors = g::SwitchColors{ { {}, Or(toggle.checkedColor, theme.onPrimary), Or(toggle.uncheckedColor, theme.outline) },
                                      { {}, Or(toggle.checkedTrack, theme.primary), Or(toggle.uncheckedTrack, theme.surfaceVariant) } };
        g::Switch(checked, ActionOf(look, checked, onChange), ModifierOf(look, { .tap = true }), toggle.label, StyleOf(style), std::move(colors), LinesOf(style.maxLines));
    }
    void RadioButton(bool selected, const LookOptions& look, const ToggleOptions& toggle, const TextOptions& style, rt::Key) {
        const g::ColorProviders& theme = g::GlanceTheme::colors();
        std::optional<g::RadioButtonColors> colors;
        if (Colored(toggle)) colors = g::RadioButtonColors{ { {}, Or(toggle.checkedColor, theme.primary), Or(toggle.uncheckedColor, theme.onSurfaceVariant) } };
        g::RadioButton(selected, ActionOf(look), ModifierOf(look, { .tap = true, .enabled = true }), look.enabled.value_or(true), toggle.label, StyleOf(style),
                       std::move(colors), LinesOf(style.maxLines));
    }

    void List::Item(kiln::Function<void()> content) { m_S.Item(std::move(content)); }
    void List::ItemWithId(std::int64_t id, kiln::Function<void()> content) { Checked([&] { m_S.Item(id, std::move(content)); }); }
    void List::Items(int count, kiln::Function<void(int)> content) { m_S.Items(count, std::move(content)); }
    void List::ItemsWithIds(int count, kiln::Function<std::int64_t(int)> id, kiln::Function<void(int)> content) {
        Checked([&] { m_S.Items(count, std::move(id), std::move(content)); });
    }
    void LazyColumn(const LookOptions& look, ui::Alignment align, const ListOptions& options, kiln::Function<void(List&)> content, rt::Key) {
        g::LazyColumn(ModifierOf(look), AlignmentOf(align).horizontal, ListContent(std::move(content)), { .verticalScrollMode = {}, .activityOptions = ActivityOf(options) });
    }
    void LazyGrid(int columns, const LookOptions& look, ui::Alignment align, const ListOptions& options, kiln::Function<void(List&)> content, rt::Key) {
        Checked([&] { g::LazyVerticalGrid(g::GridCells::Fixed(columns), ModifierOf(look), AlignmentOf(align).horizontal, ListContent(std::move(content)), ActivityOf(options)); });
    }
    void AdaptiveGrid(float minWidth, const LookOptions& look, ui::Alignment align, const ListOptions& options, kiln::Function<void(List&)> content, rt::Key) {
        g::LazyVerticalGrid(g::GridCells::Adaptive(minWidth), ModifierOf(look), AlignmentOf(align).horizontal, ListContent(std::move(content)), ActivityOf(options));
    }
    void Layout(const std::string& layout, const std::string& container, const LookOptions& look, kiln::Function<void()> content, rt::Key) {
        g::AndroidRemoteViews(layout, container, ModifierOf(look), std::move(content));
    }

    void Scaffold(const LookOptions& look, float horizontalPadding, kiln::Function<void()> titleBar, kiln::Function<void()> content, rt::Key) {
        g::Scaffold(ModifierOf(look, { .background = true }), std::move(titleBar), std::move(content), ColorOf(look.background), horizontalPadding);
    }
    void TitleBar(const Picture& icon, const std::string& title, const LookOptions& look, const TitleOptions& options, kiln::Function<void()> content, rt::Key) {
        g::TitleBar(ImageOf(icon), title, options.ownIconColors ? std::nullopt : std::optional(ColorOf(options.iconColor)), ColorOf(options.color), ModifierOf(look),
                    options.font.empty() ? std::nullopt : std::optional(g::FontFamily{ options.font }), std::move(content));
    }
    void FilledButton(const std::string& text, const LookOptions& look, const LabelOptions& label, rt::Key) {
        g::FilledButton(text, ActionOf(look), ModifierOf(look, { .tap = true, .background = true, .enabled = true }), look.enabled.value_or(true),
                        label.icon ? std::optional(ImageOf(*label.icon)) : std::nullopt, ButtonColorsOf(look, label.color), LinesOf(label.maxLines));
    }
    void OutlineButton(const std::string& text, const LookOptions& look, const LabelOptions& label, rt::Key) {
        g::OutlineButton(text, Or(label.color, g::GlanceTheme::colors().primary), ActionOf(look), ModifierOf(look, { .tap = true, .enabled = true }), look.enabled.value_or(true),
                         label.icon ? std::optional(ImageOf(*label.icon)) : std::nullopt, LinesOf(label.maxLines));
    }
    void SquareIconButton(const Picture& icon, const LookOptions& look, const IconButtonOptions& options, rt::Key) {
        g::SquareIconButton(ImageOf(icon), DescriptionOf(look), ActionOf(look), ModifierOf(look, { .tap = true, .background = true, .enabled = true, .description = true }),
                            look.enabled.value_or(true), ColorOf(look.background), ColorOf(options.color));
    }
    void CircleIconButton(const Picture& icon, const LookOptions& look, const IconButtonOptions& options, rt::Key) {
        g::CircleIconButton(ImageOf(icon), DescriptionOf(look), ActionOf(look), ModifierOf(look, { .tap = true, .background = true, .enabled = true, .description = true }),
                            look.enabled.value_or(true), !options.filled ? std::nullopt : std::optional(ColorOf(look.background)), ColorOf(options.color));
    }

    void Theme(const ThemeOptions& t, kiln::Function<void()> content, rt::Key) {
        g::ColorProviders c = g::GlanceTheme::colors();
        const auto set = [](g::ColorProvider& to, const std::optional<Paint>& p) { if (const g::ColorProvider v = ColorOf(p); v.set) to = v; };
        set(c.primary, t.primary); set(c.onPrimary, t.onPrimary); set(c.primaryContainer, t.primaryContainer);
        set(c.onPrimaryContainer, t.onPrimaryContainer); set(c.secondary, t.secondary); set(c.onSecondary, t.onSecondary);
        set(c.secondaryContainer, t.secondaryContainer); set(c.onSecondaryContainer, t.onSecondaryContainer); set(c.tertiary, t.tertiary);
        set(c.onTertiary, t.onTertiary); set(c.tertiaryContainer, t.tertiaryContainer); set(c.onTertiaryContainer, t.onTertiaryContainer);
        set(c.error, t.error); set(c.errorContainer, t.errorContainer); set(c.onError, t.onError);
        set(c.onErrorContainer, t.onErrorContainer); set(c.background, t.background); set(c.onBackground, t.onBackground);
        set(c.surface, t.surface); set(c.onSurface, t.onSurface); set(c.surfaceVariant, t.surfaceVariant);
        set(c.onSurfaceVariant, t.onSurfaceVariant); set(c.outline, t.outline); set(c.inverseOnSurface, t.inverseOnSurface);
        set(c.inverseSurface, t.inverseSurface); set(c.inversePrimary, t.inversePrimary); set(c.widgetBackground, t.widgetBackground);
        g::GlanceTheme(std::move(c), std::move(content));
    }

    // --- the widget that is drawn -----------------------------------------------------------------

    std::string Name() { return g_Drawn ? g_Drawn->name : std::string(); }
    int Id() { return g_Drawn ? g_Drawn->appWidgetId : 0; }
    float Width() { return g_Drawn ? g_Drawn->size.width : 0; }
    float Height() { return g_Drawn ? g_Drawn->size.height : 0; }
    void Fail(const std::string& message) {
        if (g_Failure && g_Failure->empty()) *g_Failure = message.empty() ? "the content cannot be drawn" : message;
    }
    std::optional<std::int64_t> LauncherNumber(const std::string& name) {
        const ui::BundleValue* v = g_Drawn ? g_Drawn->options.Get(name) : nullptr;
        if (!v) return std::nullopt;
        if (const auto* i = std::get_if<std::int32_t>(v)) return *i;
        if (const auto* l = std::get_if<std::int64_t>(v)) return *l;
        return std::nullopt;
    }
    std::optional<std::string> StateText(const std::string& name) { return FromState(datastore::StringKey(name)); }
    std::optional<std::int64_t> StateNumber(const std::string& name) { return FromState(datastore::LongKey(name)); }
    std::optional<bool> StateFlag(const std::string& name) { return FromState(datastore::BoolKey(name)); }
    double StateReal(const std::string& name, double otherwise) { return FromState(datastore::DoubleKey(name)).value_or(otherwise); }
    void ChangeState(const std::string& widget, int id, kiln::Function<void(Stored&)> change, kiln::Function<void(bool)> saved) {
        LaunchKept(Changing(widget, id, std::move(change), std::move(saved)));
    }
    void ReadState(int id, kiln::Function<void(Stored&)> read) { LaunchKept(Reading(id, std::move(read))); }

    // --- registering ------------------------------------------------------------------------------

    void Loading::Ready() { Release(this, &Loading::m_Ready); }
    void RegisterWidget(const std::string& name, kiln::Function<void()> content, const Definition& o) {
        g::GlanceAppWidget w;
        w.sizeMode = ModeOf(o.sizes);
        w.responsiveSizes = o.responsiveSizes;
        const Content draw = [content = std::move(content)](const g::WidgetContext& c) {
            Draw(c, content);
        };
        w.content = draw;
        if (o.onLoad)
            w.provideGlance = [draw, load = o.onLoad](g::WidgetContext c) -> rt::Task<Content> {
                return [](Content draw, kiln::Function<void(Loading&)> load, std::shared_ptr<Loading> l) -> rt::Task<Content> {
                    Held<Loading>()[l.get()] = l;
                    load(*l);
                    co_await l->m_Ready.Next();
                    co_return draw;
                }(draw, load, std::make_shared<Loading>(std::move(c)));
            };
        if (o.stateless) w.stateDefinition = nullptr;
        if (o.onDelete) w.onDelete = [gone = o.onDelete](g::GlanceId id) -> rt::Task<> { gone(id); co_return; };
        if (!o.errorLayout.empty()) w.errorUiLayout = o.errorLayout;
        if (o.onError)
            w.onCompositionError = [failed = o.onError](const g::WidgetContext&, std::exception_ptr e) {
                try {
                    std::rethrow_exception(e);
                } catch (const std::exception& what) {
                    failed(what.what());
                } catch (...) {
                    failed("unknown");
                }
            };
        if (o.preview)
            w.providePreview = [preview = o.preview](int category) -> rt::Task<Content> {
                co_return Content([preview, category](const g::WidgetContext& c) { Draw(c, [&] { preview(category); }); });
            };
        w.previewSizeMode = ModeOf(o.previewSizes);
        w.previewSizes = o.previewResponsiveSizes;
        if (o.immediate) w.updateStrategy = g::WidgetUpdateStrategy::Immediate;
        g::RegisterWidget(name, std::move(w));
    }

    void ActionRun::ChangeState(kiln::Function<void(Stored&)> change) { m_Changes.push_back(std::move(change)); }
    void ActionRun::Finish() { Release(this, &ActionRun::m_Finished); }
    void RegisterAction(const std::string& name, kiln::Function<void(ActionRun&)> run) {
        g::RegisterActionCallback(name, kiln::Function<rt::Task<>(g::ActionContext)>([run = std::move(run)](g::ActionContext c) -> rt::Task<> {
            return [](kiln::Function<void(ActionRun&)> run, std::shared_ptr<ActionRun> r) -> rt::Task<> {
                Held<ActionRun>()[r.get()] = r;
                run(*r);
                if (r->m_Later) co_await r->m_Finished.Next();
                else Held<ActionRun>().erase(r.get());
                if (!r->m_Changes.empty())
                    co_await g::UpdateAppWidgetState(r->Id(), [&r](datastore::MutablePreferences& p) {
                        Stored s(p);
                        for (const auto& change : r->m_Changes) change(s);
                    });
            }(run, std::make_shared<ActionRun>(std::move(c)));
        }));
    }

    // --- from the app -----------------------------------------------------------------------------

    void UpdateAll(const std::string& widget) { g::UpdateAll(widget); }
    void Update(const std::string& widget, int id) { g::Update(widget, id); }
    void UpdateIf(const std::string& widget, kiln::Function<bool(Stored&)> passes) { LaunchKept(UpdatingIf(widget, std::move(passes))); }
    std::vector<int> Ids(const std::string& widget) { return g::GetGlanceIds(widget); }
    void EachSize(int id, kiln::Function<void(float, float)> size) {
        for (const ui::Size& s : g::GetAppWidgetSizes(id)) size(s.width, s.height);
    }
    void RequestPin(const std::string& widget, const PinOptions& o, kiln::Function<void(bool)> asked) {
        const bool drawn = o.preview.width > 0 && o.preview.height > 0;
        LaunchKept(Answering(g::RequestPinGlanceAppWidget(widget, drawn ? std::optional(o.preview) : std::nullopt, o.link), "a widget was not placed", std::move(asked)));
    }
    void ShowPreviews(const std::string& widget, const std::vector<int>& categories, kiln::Function<void(bool)> shown) {
        LaunchKept(Answering(ShowingPreviews(widget, categories), "a widget's previews were not shown", std::move(shown)));
    }

}
