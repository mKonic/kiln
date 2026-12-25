// JNI entry points for dev.kiln.KilnNative and the Choreographer-driven frame loop.
#include "AndroidText.h"
#include <kiln/Function.h>
#include "AndroidDates.h"
#include "AndroidContent.h"
#include "AndroidHttp.h"
#include "AndroidDevice.h"
#include "AndroidResources.h"
#include "kiln/PlatformPart.h"
#include "kiln/jvm/Jvm.h"
#include "AndroidGlance.h"
#include "AndroidMedia.h"
#include "AndroidServices.h"
#include "AndroidWork.h"
#include "kiln/ui/ActivityIntent.h"
#include "kiln/ui/AppDirectories.h"
#include "kiln/ui/FileProvider.h"
#include "kiln/ui/CredentialManager.h"
#include "kiln/ui/FullyDrawn.h"
#include "kiln/ui/ActivityCallbacks.h"

namespace kiln::android { void InstallImageDecoder(); void InstallAssetReader(JNIEnv* env, jobject assets); }

#include "kiln/foundation/text/TextFieldState.h"
#include "kiln/text/AnnotatedString.h"
#include "kiln/text/CaseMapping.h"
#include "kiln/ui/MediaQuery.h"
#include "kiln/ui/PictureInPicture.h"
#include "kiln/ui/SplashScreen.h"
#include "kiln/ui/Share.h"
#include "kiln/ui/Shortcuts.h"
#include "kiln/Trace.h"
#include "kiln/Log.h"

#include <android/performance_hint.h>
#include <dlfcn.h>
#include <android/trace.h>
#include "kiln/ui/Back.h"
#include "kiln/ui/Accessibility.h"
#include <array>
#include <cstring>

#include <climits>
#include <cmath>
#include <functional>
#include <map>
#include <unordered_map>

#include "kiln/App.h"
#include "kiln/ui/Trackpad.h"

#include <hearth/Log.h>
#include <hearth/surface/AndroidSurface.h>

#include <android/api-level.h>
#include <android/choreographer.h>
#include <android/looper.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <media/NdkImageReader.h>
#include <deque>
#include <jni.h>
#include <kiln/ui/Volition.h>
#include <kiln/foundation/text/input/TextFieldBuffer.h>

#include <chrono>
#include <algorithm>
#include <numeric>
#include <sys/system_properties.h>
#include <memory>
#include <string>

namespace {

    struct Host {
        std::unique_ptr<kiln::android::AndroidText> text;
        std::unique_ptr<kiln::App> app;
        kiln_app handle{};
        hearth::AndroidSurface surface;
        ANativeWindow* window = nullptr;
        // preferredFrameRate: the display's highest refresh rate (FrameRateCategory.High), and
        // the rate last set on the window.
        float maxRefreshRate = 60;
        float appliedFrameRate = 0;
        bool visible = false;
        bool callbackPosted = false;
        int eventFd = -1, timerFd = -1;
        JavaVM* vm = nullptr;
        jobject view = nullptr;           // global ref to the KilnView
        jmethodID requestFocus = nullptr;
    };
    Host* g_Host = nullptr;

    // A window kiln draws into: the activity's (id 0) or a dialog's, each with its own KilnView
    // and owner.
    struct Win {
        int id = 0;
        jobject view = nullptr;                    // global ref to its KilnView
        kiln::ui::Owner* owner = nullptr;
        kiln::App::Window* appWindow = nullptr;    // null for the main window
        hearth::AndroidSurface surface;
        ANativeWindow* nativeWindow = nullptr;
        bool shown = false;                        // its surface has existed (a dialog can show)
        bool redrawNeeded = false;                 // the window waits for a frame on its surface
        kiln::Function<void()> onShown;            // a dialog's content waiting for that
    };
    std::map<int, std::unique_ptr<Win>> g_Wins;
    int g_NextWinId = 1;
    Win* WinOf(jint id) {
        auto it = g_Wins.find(int(id));
        return it == g_Wins.end() ? nullptr : it->second.get();
    }
    // The window a per-window native was called for (its view's id): the owner and view the
    // helpers below use until it returns.
    Win* g_CurWin = nullptr;
    struct WinScope {
        Win* previous;
        Win* w;
        explicit WinScope(jint id) : previous(g_CurWin), w(WinOf(id)) { if (w) g_CurWin = w; }
        ~WinScope() { g_CurWin = previous; }
        WinScope(const WinScope&) = delete;
        WinScope& operator=(const WinScope&) = delete;
        explicit operator bool() const { return w != nullptr && g_Host; }
    };
    kiln::ui::Owner& CurOwner() { return g_CurWin ? *g_CurWin->owner : g_Host->app->GetOwner(); }
    jobject CurView() { return g_CurWin ? g_CurWin->view : g_Host->view; }
    kiln::App::Window* CurAppWin() { return g_CurWin ? g_CurWin->appWindow : nullptr; }
    std::shared_ptr<void> g_LocalDragState;   // the local state of a drag this app started
    std::optional<kiln::ui::Configuration> g_PendingConfiguration;
    bool g_Pending24Hour = false;

    void ArmTimer();
    struct Win;
    void InstallTextInputHost(JNIEnv* env, Win* w);
    void InstallExternalSurfaceHost(JNIEnv* env, Win* w);
    void InstallInteropViewHost(JNIEnv* env, Win* w);
    void ReleaseExternalSurfaces();
    void InstallOwnerHosts(JNIEnv* env, Win* w);
    jobjectArray JavaIntent(JNIEnv* env, const kiln::ui::Intent& i);
    std::optional<kiln::ui::Intent> IntentFromJava(JNIEnv* env, jobjectArray a);
    // A String[] (null entries kept) as UTF-8.
    std::vector<std::optional<std::string>> StringsFromJava(JNIEnv* env, jobjectArray a) {
        std::vector<std::optional<std::string>> out;
        const jsize n = env->GetArrayLength(a);
        for (jsize i = 0; i < n; ++i) {
            auto js = static_cast<jstring>(env->GetObjectArrayElement(a, i));
            if (!js) { out.emplace_back(); continue; }
            const char* c = env->GetStringUTFChars(js, nullptr);
            out.emplace_back(std::string(c));
            env->ReleaseStringUTFChars(js, c);
            env->DeleteLocalRef(js);
        }
        return out;
    }
    JNIEnv* MainEnv();
    void SurfaceDestroyed(JNIEnv*, jclass, jint);

    jstring JavaString(JNIEnv* env, const std::u16string& s) {
        return env->NewString(reinterpret_cast<const jchar*>(s.data()), jsize(s.size()));
    }
    jobjectArray JavaStrings(JNIEnv* env, const std::vector<std::string>& v) {
        jclass sc = env->FindClass("java/lang/String");
        jobjectArray a = env->NewObjectArray(jsize(v.size()), sc, nullptr);
        env->DeleteLocalRef(sc);
        for (std::size_t i = 0; i < v.size(); ++i) {
            jstring js = JavaString(env, kiln::foundation::ToUtf16(v[i]));
            env->SetObjectArrayElement(a, jsize(i), js);
            env->DeleteLocalRef(js);
        }
        return a;
    }

    // A String[] with null entries where a value is missing.
    jobjectArray JavaOptionalStrings(JNIEnv* env, const std::vector<std::optional<std::string>>& v) {
        jclass sc = env->FindClass("java/lang/String");
        jobjectArray a = env->NewObjectArray(jsize(v.size()), sc, nullptr);
        env->DeleteLocalRef(sc);
        for (std::size_t i = 0; i < v.size(); ++i) {
            if (!v[i]) continue;
            jstring js = JavaString(env, kiln::foundation::ToUtf16(*v[i]));
            env->SetObjectArrayElement(a, jsize(i), js);
            env->DeleteLocalRef(js);
        }
        return a;
    }

    // The text toolbar's entries as the parallel arrays KilnView takes.
    struct ToolbarArrays {
        JNIEnv* env;
        jintArray kinds, ids, groups, classifications, indexes;
        jobjectArray labels;
        ToolbarArrays(JNIEnv* e, const std::vector<kiln::ui::TextToolbarEntry>& entries) : env(e) {
            const jsize n = jsize(entries.size());
            std::vector<jint> k(entries.size()), i(entries.size()), g(entries.size()), c(entries.size()), x(entries.size());
            std::vector<std::string> l(entries.size());
            for (std::size_t j = 0; j < entries.size(); ++j) {
                const auto& en = entries[j];
                k[j] = en.kind == kiln::ui::TextToolbarEntry::Kind::Classification ? 1 : 0;
                i[j] = jint(en.id);
                g[j] = en.group;
                c[j] = en.classification;
                x[j] = en.index;
                l[j] = en.label;
            }
            auto make = [&](const std::vector<jint>& v) {
                jintArray a = e->NewIntArray(n);
                e->SetIntArrayRegion(a, 0, n, v.data());
                return a;
            };
            kinds = make(k); ids = make(i); groups = make(g); classifications = make(c); indexes = make(x);
            labels = JavaStrings(e, l);
        }
        ~ToolbarArrays() {
            for (jobject o : { (jobject)kinds, (jobject)ids, (jobject)groups, (jobject)classifications, (jobject)indexes, (jobject)labels }) env->DeleteLocalRef(o);
        }
    };

    // Span styles in the flat layout KilnClipSpans takes (its INTS / FLOATS per span, field ids
    // as AndroidClipboardManager's: colour 1 ... shadow 12).
    struct ClipSpans {
        static constexpr int kInts = 12, kFloats = 8;
        std::vector<jint> ints;
        std::vector<jfloat> floats;
        std::vector<std::string> strings;
        static jint Synthesis(kiln::text::FontSynthesis s) {
            using S = kiln::text::FontSynthesis;   // FONT_SYNTHESIS_NONE 0, ALL 1, WEIGHT 2, STYLE 3
            return s == S::All ? 1 : s == S::Weight ? 2 : s == S::Style ? 3 : 0;
        }
        static kiln::text::FontSynthesis SynthesisOf(jint v) {
            using S = kiln::text::FontSynthesis;
            return v == 1 ? S::All : v == 2 ? S::Weight : v == 3 ? S::Style : S::None;
        }
        static jint UnitType(const kiln::text::TextUnit& u) { return u.IsSp() ? 1 : u.IsEm() ? 2 : 0; }
        static ClipSpans From(const kiln::text::AnnotatedString& text) {
            ClipSpans out;
            for (const auto& r : text.SpanStyles()) {
                const auto& st = r.item;
                std::array<jint, kInts> in{};
                std::array<jfloat, kFloats> fl{};
                int mask = 0;
                auto set = [&](int id) { mask |= 1 << id; };
                in[0] = r.start;
                in[1] = r.end;
                if (st.color.Specified()) { set(1); in[9] = jint(st.color.argb); }
                if (st.fontSize.IsSpecified()) { set(2); in[3] = UnitType(st.fontSize); fl[0] = st.fontSize.value; }
                if (st.fontWeight) { set(3); in[5] = st.fontWeight->weight; }
                if (st.fontStyle) { set(4); in[6] = *st.fontStyle == kiln::text::FontStyle::Italic ? 1 : 0; }
                if (st.fontSynthesis) { set(5); in[7] = Synthesis(*st.fontSynthesis); }
                if (st.fontFeatureSettings) set(6);
                if (st.letterSpacing.IsSpecified()) { set(7); in[4] = UnitType(st.letterSpacing); fl[1] = st.letterSpacing.value; }
                if (st.baselineShift) { set(8); fl[2] = st.baselineShift->multiplier; }
                if (st.textGeometricTransform) { set(9); fl[3] = st.textGeometricTransform->scaleX; fl[4] = st.textGeometricTransform->skewX; }
                if (st.background.Specified()) { set(10); in[10] = jint(st.background.argb); }
                if (st.textDecoration) { set(11); in[8] = jint(*st.textDecoration); }
                if (st.shadow) {
                    set(12);
                    in[11] = jint(st.shadow->color.argb);
                    fl[5] = st.shadow->offset.x;
                    fl[6] = st.shadow->offset.y;
                    fl[7] = st.shadow->blurRadius;
                }
                in[2] = mask;
                out.ints.insert(out.ints.end(), in.begin(), in.end());
                out.floats.insert(out.floats.end(), fl.begin(), fl.end());
                out.strings.push_back(st.fontFeatureSettings.value_or(""));
            }
            return out;
        }
        kiln::text::AnnotatedString To(std::string text) const {
            kiln::text::AnnotatedStringBuilder b;
            b.Append(text);
            const std::size_t n = std::min({ ints.size() / kInts, floats.size() / kFloats, strings.size() });
            for (std::size_t i = 0; i < n; ++i) {
                const jint* in = &ints[i * kInts];
                const jfloat* fl = &floats[i * kFloats];
                const int mask = in[2];
                auto has = [&](int id) { return (mask & (1 << id)) != 0; };
                auto unit = [](jint type, float v) {
                    kiln::text::TextUnit u;
                    if (type == 1) { u.type = kiln::text::TextUnit::Type::Sp; u.value = v; }
                    else if (type == 2) { u.type = kiln::text::TextUnit::Type::Em; u.value = v; }
                    return u;
                };
                kiln::text::SpanStyle st;
                if (has(1)) st.color = kiln::ui::Color(std::uint32_t(in[9]));
                if (has(2)) st.fontSize = unit(in[3], fl[0]);
                if (has(3)) st.fontWeight = kiln::text::FontWeight{ in[5] };
                if (has(4)) st.fontStyle = in[6] == 1 ? kiln::text::FontStyle::Italic : kiln::text::FontStyle::Normal;
                if (has(5)) st.fontSynthesis = SynthesisOf(in[7]);
                if (has(6)) st.fontFeatureSettings = strings[i];
                if (has(7)) st.letterSpacing = unit(in[4], fl[1]);
                if (has(8)) st.baselineShift = kiln::text::BaselineShift{ fl[2] };
                if (has(9)) st.textGeometricTransform = kiln::text::TextGeometricTransform{ fl[3], fl[4] };
                if (has(10)) st.background = kiln::ui::Color(std::uint32_t(in[10]));
                if (has(11)) st.textDecoration = kiln::text::TextDecoration(in[8] & 3);
                if (has(12)) st.shadow = kiln::text::Shadow{ kiln::ui::Color(std::uint32_t(in[11])), { fl[5], fl[6] }, fl[7] };
                b.AddStyle(std::move(st), in[0], in[1]);
            }
            return b.ToAnnotatedString();
        }
    };

    // Classifier requests waiting for KilnNative.classifierResult.
    struct ClassifierReply {
        bool hasRange = false;
        int start = 0, end = 0;
        std::optional<kiln::ui::TextClassificationInfo> info;
    };
    struct PendingClassifier {
        static std::map<int, kiln::Function<void(const ClassifierReply&)>>& Map() {
            static std::map<int, kiln::Function<void(const ClassifierReply&)>> m;
            return m;
        }
        static int Add(kiln::Function<void(const ClassifierReply&)> fn) {
            static int last = 0;
            Map()[++last] = std::move(fn);
            return last;
        }
    };

    std::u16string FromJava(JNIEnv* env, jstring s);

    // Spell checks waiting for KilnNative.spellCheckResult.
    struct PendingSpellCheck {
        using Done = kiln::Function<void(std::vector<kiln::ui::SpellCheckSpan>)>;
        static std::map<int, Done>& Map() {
            static std::map<int, Done> m;
            return m;
        }
        static int Add(Done fn) {
            static int last = 0;
            Map()[++last] = std::move(fn);
            return last;
        }
    };

    // NestedScrollInteropConnection's View side: KilnView's NestedScrollingChildHelper port.
    struct ViewNestedScrollParent final : kiln::ui::HostNestedScrollParent {
        jmethodID start = nullptr, pre = nullptr, scroll = nullptr, preFling = nullptr, fling = nullptr, stop = nullptr;
        bool Ready() const { return g_Host && g_Host->view && start; }
        static void Copy(JNIEnv* env, jintArray a, int consumed[2]) {
            if (!a) return;
            jint v[2] = { 0, 0 };
            if (env->GetArrayLength(a) >= 2) env->GetIntArrayRegion(a, 0, 2, v);
            consumed[0] = v[0]; consumed[1] = v[1];
            env->DeleteLocalRef(a);
        }
        bool Start(int axes, bool touch) override {
            return Ready() && MainEnv()->CallBooleanMethod(g_Host->view, start, jint(axes), jboolean(touch));
        }
        void PreScroll(int dx, int dy, bool touch, int consumed[2]) override {
            if (!Ready()) return;
            JNIEnv* env = MainEnv();
            Copy(env, static_cast<jintArray>(env->CallObjectMethod(g_Host->view, pre, jint(dx), jint(dy), jboolean(touch))), consumed);
        }
        void Scroll(int dxc, int dyc, int dxu, int dyu, bool touch, int consumed[2]) override {
            if (!Ready()) return;
            JNIEnv* env = MainEnv();
            Copy(env, static_cast<jintArray>(env->CallObjectMethod(g_Host->view, scroll, jint(dxc), jint(dyc), jint(dxu), jint(dyu), jboolean(touch))), consumed);
        }
        bool PreFling(float vx, float vy) override { return Ready() && MainEnv()->CallBooleanMethod(g_Host->view, preFling, vx, vy); }
        bool Fling(float vx, float vy, bool consumed) override {
            return Ready() && MainEnv()->CallBooleanMethod(g_Host->view, fling, vx, vy, jboolean(consumed));
        }
        void StopAll() override { if (Ready()) MainEnv()->CallVoidMethod(g_Host->view, stop); }
    };
    ViewNestedScrollParent g_NestedScrollParent;

    // `setprop debug.kiln.frametimes 1`: logs the CPU time of each frame's work (recompose,
    // layout, draw, submit), summarised every 120 frames, for measuring before optimising.
    struct FrameStats {
        bool enabled = false;
        std::vector<double> ms, submit;
        // What the frames asked the GPU to shade, summed over the window (screens of pixels).
        double quadScreens = 0, layerScreens = 0, copyScreens = 0, quads = 0, layers = 0, copies = 0;
        double pipe[8] = {}, square = 0, full[10] = {}, fullGradient = 0;
        double phases[5] = {};   // animate, compose, layout, draw, prefetch (summed)
        void Add(double v, double submitMs, const kiln::App::FramePhases& p, const kiln::QuadRenderer::Stats& s) {
            phases[0] += p.animate; phases[1] += p.compose; phases[2] += p.layout; phases[3] += p.draw; phases[4] += p.prefetch;
            ms.push_back(v);
            submit.push_back(submitMs);
            const double screen = std::max(1.0, s.screenPixels);
            quadScreens += s.quadPixels / screen;
            layerScreens += s.layerPixels / screen;
            copyScreens += s.copyPixels / screen;
            quads += double(s.quads);
            layers += double(s.layers);
            copies += double(s.destinationCopies);
            for (int i = 0; i < 8; ++i) pipe[i] += s.pipelinePixels[i] / screen;
            square += s.squarePixels / screen;
            for (int i = 0; i < 10; ++i) full[i] += s.fullByMode[i] / screen;
            fullGradient += s.fullGradient / screen;
            if (ms.size() < 120) return;
            const double n = double(ms.size());
            __android_log_print(ANDROID_LOG_INFO, "kiln", "shading per frame: %.0f quads covering %.2f screens, %.1f layers (%.2f screens), %.1f destination copies (%.2f screens)",
                                quads / n, quadScreens / n, layers / n, layerScreens / n, copies / n, copyScreens / n);
            __android_log_print(ANDROID_LOG_INFO, "kiln", "screens per frame by pipeline: stretch %.2f, flat %.2f, solid %.2f (square %.2f), coverage %.2f, full %.2f, filtered %.2f, blend %.2f, mask %.2f",
                                pipe[7] / n, pipe[6] / n, pipe[0] / n, square / n, pipe[1] / n, pipe[2] / n, pipe[3] / n, pipe[4] / n, pipe[5] / n);
            __android_log_print(ANDROID_LOG_INFO, "kiln", "full shader by mode: solid %.2f coverage %.2f color %.2f stretch %.2f blur %.2f pblur %.2f maskshader %.2f ripple %.2f text %.2f; gradient paint %.2f",
                                full[0] / n, full[1] / n, full[2] / n, full[3] / n, full[4] / n, full[5] / n, full[6] / n, full[7] / n, full[8] / n, fullGradient / n);
            for (double& v : full) v = 0;
            fullGradient = 0;
            quadScreens = layerScreens = copyScreens = quads = layers = copies = square = 0;
            for (double& v : pipe) v = 0;
            std::sort(ms.begin(), ms.end());
            std::sort(submit.begin(), submit.end());
            __android_log_print(ANDROID_LOG_INFO, "kiln", "of which GPU submission (uploads, acquire, record, present): mean=%.2fms p50=%.2fms p90=%.2fms p99=%.2fms",
                                std::accumulate(submit.begin(), submit.end(), 0.0) / double(submit.size()), submit[submit.size() / 2],
                                submit[submit.size() * 9 / 10], submit[submit.size() * 99 / 100]);
            submit.clear();
            __android_log_print(ANDROID_LOG_INFO, "kiln", "mean by phase: animate %.2fms, compose %.2fms, layout %.2fms, draw %.2fms, prefetch %.2fms",
                                phases[0] / n, phases[1] / n, phases[2] / n, phases[3] / n, phases[4] / n);
            for (double& v : phases) v = 0;
            const double sum = std::accumulate(ms.begin(), ms.end(), 0.0);
            __android_log_print(ANDROID_LOG_INFO, "kiln", "frames: n=%zu mean=%.2fms p50=%.2fms p90=%.2fms p99=%.2fms max=%.2fms over16=%td",
                                ms.size(), sum / double(ms.size()), ms[ms.size() / 2], ms[ms.size() * 9 / 10], ms[ms.size() * 99 / 100], ms.back(),
                                std::count_if(ms.begin(), ms.end(), [](double v) { return v > 16.6; }));
            ms.clear();
        }
    };
    FrameStats g_FrameStats;

    // The content's frame-rate vote, onto the surface (Surface.setFrameRate): an explicit rate
    // as is, High as the display's top rate, Normal as 60 Hz; no vote clears it.
    void ApplyFrameRate() {
        const kiln::ui::FrameRateVote& v = g_Host->app->GetOwner().LastFrameRateVote();
        float category = 0;
        if (v.category == kiln::ui::FrameRateCategory::High()) category = g_Host->maxRefreshRate;
        else if (v.category == kiln::ui::FrameRateCategory::Normal()) category = 60;
        const float rate = std::max(v.rate, category);
        if (rate == g_Host->appliedFrameRate || !g_Host->window) return;
        g_Host->appliedFrameRate = rate;
        ANativeWindow_setFrameRate(g_Host->window, rate, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT);
    }

    // Android's performance hints (API 33, as its own renderer uses them): told how long each
    // frame's work took against the time there was, the system raises clocks when frames run
    // late and not only when the average load is high. The work includes waiting for the GPU.
    struct PerformanceHints {
        APerformanceHintSession* session = nullptr;
        bool tried = false;
        int64_t target = 0;
        int (*update)(APerformanceHintSession*, int64_t) = nullptr;
        int (*report)(APerformanceHintSession*, int64_t) = nullptr;
        void Frame(int64_t workNanos) {
            const int64_t interval = g_Host->maxRefreshRate > 0 ? int64_t(1e9 / g_Host->maxRefreshRate) : 16666666;
            if (!tried) {
                tried = true;
                void* lib = dlopen("libandroid.so", RTLD_NOW);
                const auto manager = reinterpret_cast<APerformanceHintManager* (*)()>(dlsym(lib, "APerformanceHint_getManager"));
                const auto create = reinterpret_cast<APerformanceHintSession* (*)(APerformanceHintManager*, const int32_t*, size_t, int64_t)>(
                    dlsym(lib, "APerformanceHint_createSession"));
                update = reinterpret_cast<decltype(update)>(dlsym(lib, "APerformanceHint_updateTargetWorkDuration"));
                report = reinterpret_cast<decltype(report)>(dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
                APerformanceHintManager* m = manager && create && update && report ? manager() : nullptr;
                const int32_t thread = gettid();
                target = interval * 7 / 10;   // the rest of the interval is the compositor's
                if (m) session = create(m, &thread, 1, target);
            }
            if (!session || workNanos <= 0) return;
            if (target != interval * 7 / 10) update(session, target = interval * 7 / 10);
            report(session, workNanos);
        }
    };
    PerformanceHints g_PerformanceHints;

    void OnVsync(int64_t frameTimeNanos, void*) {
        if (!g_Host) return;
        g_Host->callbackPosted = false;
        if (g_Host->visible && g_Host->window) {
            const auto t0 = std::chrono::steady_clock::now();
            g_Host->app->Frame(double(frameTimeNanos) * 1e-9);
            g_PerformanceHints.Frame(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
            ApplyFrameRate();
            // surfaceRedrawNeededAsync: a window shows once a frame is on its surface.
            static jmethodID presented = nullptr;
            for (auto& [id, w] : g_Wins) {
                if (!w->redrawNeeded || !w->view || !g_Host->app->Presented(w->appWindow)) continue;
                w->redrawNeeded = false;
                JNIEnv* e = MainEnv();
                if (!presented) presented = e->GetMethodID(e->GetObjectClass(w->view), "framePresented", "()V");
                e->CallVoidMethod(w->view, presented);
            }
            if (g_FrameStats.enabled)
                g_FrameStats.Add(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), g_Host->app->LastSubmitMs(), g_Host->app->LastFramePhases(),
                                 g_Host->app->Quads().ComputeStats());
        }
        ArmTimer();
    }

    void PostFrame(void*) {
        if (!g_Host || g_Host->callbackPosted || !g_Host->visible) return;
        g_Host->callbackPosted = true;
        AChoreographer_postFrameCallback64(AChoreographer_getInstance(), &OnVsync, nullptr);
    }

    // Arms the timerfd for the dispatcher's next timer (or disarms it).
    void ArmTimer() {
        itimerspec spec{};
        if (auto next = g_Host->app->Dispatcher().NextTimer()) {
            auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                *next - g_Host->app->Dispatcher().Now()).count();
            if (ns < 1) ns = 1;
            spec.it_value.tv_sec = ns / 1000000000;
            spec.it_value.tv_nsec = ns % 1000000000;
        }
        timerfd_settime(g_Host->timerFd, 0, &spec, nullptr);
    }

    int OnLooperWake(int fd, int, void*) {
        // The looper still calls back for a wake it had already seen when Destroy removed the fd.
        if (!g_Host || (fd != g_Host->eventFd && fd != g_Host->timerFd)) return 0;
        std::uint64_t value = 0;
        (void)!read(fd, &value, sizeof(value));
        g_Host->app->RunIdle();
        ArmTimer();
        return 1;   // keep the callback
    }

    void Wake() {
        const std::uint64_t one = 1;
        (void)!write(g_Host->eventFd, &one, sizeof(one));
    }

    void LogToLogcat(hearth::LogLevel level, std::string_view message, void*) {
        int prio = ANDROID_LOG_INFO;
        switch (level) {
            case hearth::LogLevel::Trace: prio = ANDROID_LOG_VERBOSE; break;
            case hearth::LogLevel::Warn:  prio = ANDROID_LOG_WARN; break;
            case hearth::LogLevel::Error: prio = ANDROID_LOG_ERROR; break;
            default: break;
        }
        __android_log_print(prio, "kiln", "%.*s", int(message.size()), message.data());
    }

    // --- dialog windows (KilnDialog) --------------------------------------------------------------

    jclass g_DialogClass = nullptr;
    jmethodID g_DialogOpen = nullptr, g_DialogUpdate = nullptr, g_DialogShow = nullptr, g_DialogDismissNative = nullptr;
    jfieldID g_DialogView = nullptr;
    jmethodID g_RequestLayout = nullptr;
    std::map<int, kiln::Function<void()>> g_DialogDismiss;

    void CachePopupClass(JNIEnv* env);
    // On a call from Java (the app's class loader): FindClass on a frame callback sees only the boot one.
    void CacheDialogClass(JNIEnv* env) {
        if (g_DialogClass) return;
        CachePopupClass(env);
        jclass c = env->FindClass("dev/kiln/KilnDialog");
        g_DialogClass = static_cast<jclass>(env->NewGlobalRef(c));
        env->DeleteLocalRef(c);
        g_DialogOpen = env->GetStaticMethodID(g_DialogClass, "open", "(Ldev/kiln/KilnView;IZZZ)Ldev/kiln/KilnDialog;");
        g_DialogUpdate = env->GetMethodID(g_DialogClass, "update", "(ZZZZZLjava/lang/String;FIIZ)V");
        g_DialogShow = env->GetMethodID(g_DialogClass, "show", "()V");
        g_DialogDismissNative = env->GetMethodID(g_DialogClass, "dismissFromNative", "()V");
        g_DialogView = env->GetFieldID(g_DialogClass, "view", "Ldev/kiln/KilnView;");
        jclass v = env->FindClass("android/view/View");
        g_RequestLayout = env->GetMethodID(v, "requestLayout", "()V");
        env->DeleteLocalRef(v);
    }

    void InstallOwnerHosts(JNIEnv* env, Win* w);

    // DialogWrapper's native half: a window of its own (KilnView, owner, presentation surface)
    // for a Dialog composable's content.
    struct AndroidDialog final : kiln::ui::PlatformDialog {
        int id = 0;
        jobject dialog = nullptr;
        Win* win = nullptr;

        AndroidDialog(Win* parent, kiln::ui::Owner& content, const kiln::ui::DialogWindowProperties& p, kiln::Function<void()> onDismiss) {
            JNIEnv* e = MainEnv();
            id = g_NextWinId++;
            auto nw = std::make_unique<Win>();
            nw->id = id;
            nw->owner = &content;
            nw->appWindow = g_Host->app->AddWindow(content);
            win = nw.get();
            g_Wins[id] = std::move(nw);
            g_DialogDismiss[id] = std::move(onDismiss);
            jobject d = e->CallStaticObjectMethod(g_DialogClass, g_DialogOpen, parent->view, jint(id), jboolean(p.decorFitsSystemWindows),
                                                  jboolean(p.windowAnimations), jboolean(p.edgeToEdge));
            dialog = e->NewGlobalRef(d);
            jobject v = e->GetObjectField(d, g_DialogView);
            win->view = e->NewGlobalRef(v);
            e->DeleteLocalRef(v);
            e->DeleteLocalRef(d);
            InstallOwnerHosts(e, win);
            // The content's size moved: the window measures again.
            content.SetOnContentSizeChanged([view = win->view](kiln::ui::IntSize) { MainEnv()->CallVoidMethod(view, g_RequestLayout); });
            Update(p);
            e->CallVoidMethod(dialog, g_DialogShow);
        }

        void WhenShown(kiln::Function<void()> f) override {
            if (win->shown) f();
            else win->onShown = std::move(f);
        }
        void Update(const kiln::ui::DialogWindowProperties& p) override {
            JNIEnv* e = MainEnv();
            jstring title = JavaString(e, kiln::foundation::ToUtf16(p.windowTitle));
            e->CallVoidMethod(dialog, g_DialogUpdate, jboolean(p.dismissOnBackPress), jboolean(p.dismissOnClickOutside), jboolean(p.secure),
                              jboolean(p.usePlatformDefaultWidth), jboolean(p.decorFitsSystemWindows), title, jfloat(p.scrimAlpha),
                              jint(p.blurBehindRadiusPx), jint(p.backgroundBlurRadiusPx), jboolean(p.direction == kiln::ui::LayoutDirection::Rtl));
            e->DeleteLocalRef(title);
        }

        ~AndroidDialog() override {
            JNIEnv* e = MainEnv();
            if (win) win->owner->SetOnContentSizeChanged(nullptr);
            // Dismissing removes the window; its surface goes with it (SurfaceDestroyed).
            if (dialog) e->CallVoidMethod(dialog, g_DialogDismissNative);
            if (g_Host && g_Host->app && win && win->appWindow) g_Host->app->RemoveWindow(win->appWindow);
            g_DialogDismiss.erase(id);
            if (win && win->view) { e->DeleteGlobalRef(win->view); win->view = nullptr; }
            if (dialog) e->DeleteGlobalRef(dialog);
            if (g_CurWin == win) g_CurWin = nullptr;
            g_Wins.erase(id);
        }
    };

    // --- popup windows (KilnPopup) ----------------------------------------------------------------

    jclass g_PopupClass = nullptr;
    jmethodID g_PopupOpen = nullptr, g_PopupUpdate = nullptr, g_PopupPlace = nullptr, g_PopupDismiss = nullptr;
    jfieldID g_PopupView = nullptr;

    void CachePopupClass(JNIEnv* env) {
        if (g_PopupClass) return;
        jclass c = env->FindClass("dev/kiln/KilnPopup");
        g_PopupClass = static_cast<jclass>(env->NewGlobalRef(c));
        env->DeleteLocalRef(c);
        g_PopupOpen = env->GetStaticMethodID(g_PopupClass, "open", "(Ldev/kiln/KilnView;I)Ldev/kiln/KilnPopup;");
        g_PopupUpdate = env->GetMethodID(g_PopupClass, "update", "(ZZZZZFZ)V");
        g_PopupPlace = env->GetMethodID(g_PopupClass, "place", "(IIII)V");
        g_PopupDismiss = env->GetMethodID(g_PopupClass, "dismissFromNative", "()V");
        g_PopupView = env->GetFieldID(g_PopupClass, "view", "Ldev/kiln/KilnView;");
    }

    // PopupLayout's native half: a sub-panel window of its own (KilnView, owner, presentation
    // surface) for a Popup composable's content.
    struct AndroidPopup final : kiln::ui::PlatformPopup {
        int id = 0;
        jobject popup = nullptr;
        Win* win = nullptr;

        AndroidPopup(Win* parent, kiln::ui::Owner& content, const kiln::ui::PopupWindowProperties& p, kiln::Function<void()> onDismiss) {
            JNIEnv* e = MainEnv();
            CachePopupClass(e);
            id = g_NextWinId++;
            auto nw = std::make_unique<Win>();
            nw->id = id;
            nw->owner = &content;
            nw->appWindow = g_Host->app->AddWindow(content);
            win = nw.get();
            g_Wins[id] = std::move(nw);
            g_DialogDismiss[id] = std::move(onDismiss);
            jobject o = e->CallStaticObjectMethod(g_PopupClass, g_PopupOpen, parent->view, jint(id));
            popup = e->NewGlobalRef(o);
            jobject v = e->GetObjectField(o, g_PopupView);
            win->view = e->NewGlobalRef(v);
            e->DeleteLocalRef(v);
            e->DeleteLocalRef(o);
            InstallOwnerHosts(e, win);
            Update(p);
        }

        void Update(const kiln::ui::PopupWindowProperties& p) override {
            MainEnv()->CallVoidMethod(popup, g_PopupUpdate, jboolean(p.focusable), jboolean(p.dismissOnBackPress), jboolean(p.dismissOnClickOutside),
                                      jboolean(p.secure), jboolean(p.clippingEnabled), jfloat(std::isnan(p.scrimAlpha) ? 0.0f : p.scrimAlpha),
                                      jboolean(p.direction == kiln::ui::LayoutDirection::Rtl));
        }

        void Place(kiln::ui::IntRect r) override {
            MainEnv()->CallVoidMethod(popup, g_PopupPlace, jint(r.left), jint(r.top), jint(r.right - r.left), jint(r.bottom - r.top));
            if (g_Host) g_Host->app->RequestFrame();
        }

        ~AndroidPopup() override {
            JNIEnv* e = MainEnv();
            // Removing the window takes its surface with it (SurfaceDestroyed).
            if (popup) e->CallVoidMethod(popup, g_PopupDismiss);
            if (g_Host && g_Host->app && win && win->appWindow) g_Host->app->RemoveWindow(win->appWindow);
            g_DialogDismiss.erase(id);
            if (win && win->view) { e->DeleteGlobalRef(win->view); win->view = nullptr; }
            if (popup) e->DeleteGlobalRef(popup);
            if (g_CurWin == win) g_CurWin = nullptr;
            g_Wins.erase(id);
        }
    };

    // Popups of this window's content as windows of their own (PopupHost).
    void InstallPopupHost(JNIEnv* env, Win* w, bool coveringOnly = false) {
        jclass vc = env->GetObjectClass(w->view);
        static jmethodID origin = env->GetMethodID(vc, "popupWindowOrigin", "()[I");
        static jmethodID display = env->GetMethodID(vc, "popupDisplayBounds", "(Z)[I");
        env->DeleteLocalRef(vc);
        kiln::ui::PopupHost host;
        host.create = [w](kiln::ui::Owner& content, const kiln::ui::PopupWindowProperties& p, kiln::Function<void()> onDismiss)
            -> std::unique_ptr<kiln::ui::PlatformPopup> { return std::make_unique<AndroidPopup>(w, content, p, std::move(onDismiss)); };
        const auto ints = [](JNIEnv* e, jintArray a, jint* out, jsize n) {
            if (!a) return false;
            e->GetIntArrayRegion(a, 0, n, out);
            e->DeleteLocalRef(a);
            return true;
        };
        host.windowOrigin = [w, ints] {
            JNIEnv* e = MainEnv();
            jint v[2] = { 0, 0 };
            ints(e, static_cast<jintArray>(e->CallObjectMethod(w->view, origin)), v, 2);
            return kiln::ui::IntOffset{ v[0], v[1] };
        };
        host.displayBounds = [w, ints](bool clipping) {
            JNIEnv* e = MainEnv();
            jint v[4] = { 0, 0, 0, 0 };
            ints(e, static_cast<jintArray>(e->CallObjectMethod(w->view, display, jboolean(clipping))), v, 4);
            return kiln::ui::IntRect{ v[0], v[1], v[2], v[3] };
        };
        host.coveringOnly = coveringOnly;
        w->owner->SetPopupHost(std::move(host));
    }

    void SetPopupWindows(JNIEnv* env, jclass, jint win, jboolean on) {
        Win* w = WinOf(win);
        if (!w || !w->owner) return;
        if (on) InstallPopupHost(env, w);
        else InstallPopupHost(env, w, true);
    }

    void WindowMovedOnScreen(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return;
        ws.w->owner->OnWindowMovedOnScreen();
        g_Host->app->RequestFrame();
    }

    void DialogDismissRequest(JNIEnv*, jclass, jint win) {
        auto it = g_DialogDismiss.find(int(win));
        if (it == g_DialogDismiss.end() || !it->second) return;
        auto dismiss = it->second;
        dismiss();
        if (g_Host) g_Host->app->RequestFrame();
    }

    // DialogLayout.internalOnMeasure on the native side: the content within the specs' room.
    jintArray WindowMeasure(JNIEnv* env, jclass, jint win, jint widthSpec, jint heightSpec) {
        WinScope ws(win);
        if (!ws || !ws.w->appWindow) return nullptr;
        constexpr std::uint32_t kModeMask = 0xC0000000u, kExactly = 0x40000000u, kAtMost = 0x80000000u;
        const std::uint32_t wm = std::uint32_t(widthSpec) & kModeMask, hm = std::uint32_t(heightSpec) & kModeMask;
        const int ws_ = int(std::uint32_t(widthSpec) & ~kModeMask), hs = int(std::uint32_t(heightSpec) & ~kModeMask);
        kiln::ui::Constraints c{ 0, wm == 0 ? kiln::ui::Constraints::Infinity : ws_, 0, hm == 0 ? kiln::ui::Constraints::Infinity : hs };
        kiln::rt::Composition::RecomposeAll();
        kiln::ui::Owner& o = *ws.w->owner;
        o.SetContentConstraints(c);
        const kiln::ui::IntSize content = o.MeasureContent(c);
        const int width = wm == kExactly ? ws_ : wm == kAtMost ? std::min(ws_, content.width) : content.width;
        const int height = hm == kExactly ? hs : hm == kAtMost ? std::min(hs, content.height) : content.height;
        jintArray out = env->NewIntArray(3);
        const jint v[3] = { width, height, content.height };
        env->SetIntArrayRegion(out, 0, 3, v);
        return out;
    }

    jintArray WindowContentBounds(JNIEnv* env, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return nullptr;
        const kiln::ui::IntRect r = ws.w->owner->ContentBounds();
        jintArray out = env->NewIntArray(4);
        const jint v[4] = { r.left, r.top, r.right, r.bottom };
        env->SetIntArrayRegion(out, 0, 4, v);
        return out;
    }

    // The owner's platform hosts, calling back into its window's view.
    void InstallOwnerHosts(JNIEnv* env, Win* w) {
        CacheDialogClass(env);
        // Dialog composables in this window open dialog windows of their own.
        w->owner->SetDialogHost({ [w](kiln::ui::Owner& content, const kiln::ui::DialogWindowProperties& p, kiln::Function<void()> onDismiss)
                                      -> std::unique_ptr<kiln::ui::PlatformDialog> {
            return std::make_unique<AndroidDialog>(w, content, p, std::move(onDismiss));
        } });
        // A dialog's or a popup's window covers only its content: popups there are windows.
        InstallPopupHost(env, w, w->id == 0);
        {
            // LayoutCoordinates.localToScreen: the view's location on the screen.
            jclass vc = env->GetObjectClass(w->view);
            static jmethodID origin = env->GetMethodID(vc, "popupWindowOrigin", "()[I");
            env->DeleteLocalRef(vc);
            w->owner->SetScreenOrigin([w] {
                JNIEnv* e = MainEnv();
                jint v[2] = { 0, 0 };
                if (auto a = static_cast<jintArray>(e->CallObjectMethod(w->view, origin))) {
                    e->GetIntArrayRegion(a, 0, 2, v);
                    e->DeleteLocalRef(a);
                }
                return kiln::ui::IntOffset{ v[0], v[1] };
            });
        }
        jobject view = w->view;
        InstallTextInputHost(env, w);
        InstallExternalSurfaceHost(env, w);
        InstallInteropViewHost(env, w);
        {
            // UiMediaScope's PackageManager features and dock state.
            jclass vc = env->GetObjectClass(view);
            static jmethodID features = env->GetMethodID(vc, "mediaFeatures", "()I");
            env->DeleteLocalRef(vc);
            const int f = env->CallIntMethod(view, features);
            kiln::ui::MediaScopeOf(*w->owner).SetFeatures({ (f & 1) != 0, (f & 2) != 0, (f & 4) != 0, (f & 8) != 0, (f & 16) != 0 });
        }
        {
            jclass vc = env->GetObjectClass(view);
            static jmethodID listen = env->GetMethodID(vc, "setInputDeviceListenerEnabled", "(Z)V");
            env->DeleteLocalRef(vc);
            w->owner->Devices().SetListenerHost([w](bool enabled) {
                MainEnv()->CallVoidMethod(w->view, listen, jboolean(enabled));
            });
        }
        {
            jclass vc = env->GetObjectClass(view);
            static jmethodID onA11y = env->GetMethodID(vc, "onAccessibilityChange", "(Z)V");
            static jmethodID touchExploration = env->GetMethodID(vc, "isTouchExplorationOn", "()Z");
            static jmethodID fromTool = env->GetMethodID(vc, "isRequestFromAccessibilityTool", "()Z");
            static jmethodID requestRect = env->GetMethodID(vc, "requestRectangle", "(IIII)V");
            static jmethodID invalidate = env->GetMethodID(vc, "invalidate", "()V");
            static jmethodID focusFromTouch = env->GetMethodID(vc, "requestFocusFromTouch", "()Z");
            env->DeleteLocalRef(vc);
            auto& owner = (*w->owner);
            owner.SetOnAccessibilityChange([w](bool layout) { MainEnv()->CallVoidMethod(w->view, onA11y, jboolean(layout)); });
            kiln::ui::AccessibilityHost host;
            host.touchExplorationEnabled = [w] { return bool(MainEnv()->CallBooleanMethod(w->view, touchExploration)); };
            host.requestFromAccessibilityTool = [w] { return bool(MainEnv()->CallBooleanMethod(w->view, fromTool)); };
            host.requestRectangleOnScreen = [w](const kiln::ui::IntRect& r) {
                MainEnv()->CallVoidMethod(w->view, requestRect, jint(r.left), jint(r.top), jint(r.right), jint(r.bottom));
                return true;
            };
            host.invalidate = [w] { MainEnv()->CallVoidMethod(w->view, invalidate); };
            host.requestFocusFromTouch = [w] { MainEnv()->CallBooleanMethod(w->view, focusFromTouch); };
            host.uptimeMillis = [] {
                return std::int64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
            };
            owner.Accessibility().SetHost(std::move(host));
            // Autofill (PlatformAutofillManagerImpl): the view's AutofillManager.
            {
                jclass avc = env->GetObjectClass(view);
                static jmethodID afEntered = env->GetMethodID(avc, "autofillNotifyEntered", "(IIIII)V");
                static jmethodID afExited = env->GetMethodID(avc, "autofillNotifyExited", "(I)V");
                static jmethodID afValue = env->GetMethodID(avc, "autofillNotifyValue", "(IILjava/lang/String;IJ)V");
                static jmethodID afVisible = env->GetMethodID(avc, "autofillNotifyVisibility", "(IZ)V");
                static jmethodID afCommit = env->GetMethodID(avc, "autofillCommit", "()V");
                static jmethodID afCancel = env->GetMethodID(avc, "autofillCancel", "()V");
                static jmethodID afRequest = env->GetMethodID(avc, "autofillRequest", "(IIIII)V");
                env->DeleteLocalRef(avc);
                kiln::ui::AutofillHost af;
                af.notifyViewEntered = [w](int id, kiln::ui::IntRect r) {
                    MainEnv()->CallVoidMethod(w->view, afEntered, jint(id), jint(r.left), jint(r.top), jint(r.right), jint(r.bottom));
                };
                af.notifyViewExited = [w](int id) { MainEnv()->CallVoidMethod(w->view, afExited, jint(id)); };
                af.notifyValueChanged = [w](int id, const kiln::ui::FillableData& d) {
                    JNIEnv* e = MainEnv();
                    jstring js = d.kind == kiln::ui::FillableData::Kind::Text ? JavaString(e, kiln::foundation::ToUtf16(d.text)) : nullptr;
                    const jint i = d.kind == kiln::ui::FillableData::Kind::Toggle ? jint(d.toggle) : jint(d.listIndex);
                    e->CallVoidMethod(w->view, afValue, jint(id), jint(d.kind), js, i, jlong(d.dateMillis));
                    if (js) e->DeleteLocalRef(js);
                };
                af.notifyViewVisibilityChanged = [w](int id, bool v) { MainEnv()->CallVoidMethod(w->view, afVisible, jint(id), jboolean(v)); };
                af.commit = [w] { MainEnv()->CallVoidMethod(w->view, afCommit); };
                af.cancel = [w] { MainEnv()->CallVoidMethod(w->view, afCancel); };
                af.requestAutofill = [w](int id, kiln::ui::IntRect r) {
                    MainEnv()->CallVoidMethod(w->view, afRequest, jint(id), jint(r.left), jint(r.top), jint(r.right), jint(r.bottom));
                };
                af.credentialRequestsSupported = android_get_device_api_level() >= 34;
                jclass svc = env->GetObjectClass(view);
                static jmethodID keepOn = env->GetMethodID(svc, "setKeepScreenOnFromNative", "(Z)V");
                static jmethodID sensitive = env->GetMethodID(svc, "setContentSensitiveFromNative", "(Z)V");
                env->DeleteLocalRef(svc);
                static jmethodID dragStart = env->GetMethodID(env->GetObjectClass(view), "startDragFromNative",
                                                              "(Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;III[B)Z");
                static jmethodID dragPermissions = env->GetMethodID(env->GetObjectClass(view), "requestDragPermissionsFromNative", "()Z");
                (void)dragPermissions;
                kiln::ui::DragAndDropHost dnd;
                dnd.startDrag = [w](const kiln::ui::DragAndDropTransferData& d, int width, int height, std::vector<std::uint8_t> rgba) {
                    JNIEnv* e = MainEnv();
                    std::vector<std::string> items;
                    for (const auto& it : d.clip.items) {
                        items.push_back(it.text.value_or(""));
                        items.push_back(it.htmlText.value_or(""));
                        items.push_back(it.uri.value_or(""));
                    }
                    jobjectArray jitems = JavaStrings(e, items);
                    // Absent parts are null.
                    for (std::size_t i = 0; i < d.clip.items.size(); ++i) {
                        const auto& it = d.clip.items[i];
                        if (!it.text) e->SetObjectArrayElement(jitems, jsize(i * 3), nullptr);
                        if (!it.htmlText) e->SetObjectArrayElement(jitems, jsize(i * 3 + 1), nullptr);
                        if (!it.uri) e->SetObjectArrayElement(jitems, jsize(i * 3 + 2), nullptr);
                    }
                    const auto& description = d.metadata.mimeTypes.empty() && !d.clip.clipMetadata.mimeTypes.empty() ? d.clip.clipMetadata : d.metadata;
                    std::vector<std::string> mimes = description.mimeTypes;
                    if (mimes.empty()) mimes.push_back(d.clip.items.empty() || d.clip.items[0].text ? "text/plain" : "*/*");
                    jobjectArray jmimes = JavaStrings(e, mimes);
                    jstring label = JavaString(e, kiln::foundation::ToUtf16(description.label));
                    jbyteArray px = nullptr;
                    if (!rgba.empty()) {
                        px = e->NewByteArray(jsize(rgba.size()));
                        e->SetByteArrayRegion(px, 0, jsize(rgba.size()), reinterpret_cast<const jbyte*>(rgba.data()));
                    }
                    g_LocalDragState = d.localState;
                    const bool ok = e->CallBooleanMethod(w->view, dragStart, label, jmimes, jitems, jint(d.flags), jint(width), jint(height), px);
                    for (jobject o : { (jobject)jitems, (jobject)jmimes, (jobject)label, (jobject)px }) if (o) e->DeleteLocalRef(o);
                    return ok;
                };
                owner.DragAndDrop().SetHost(std::move(dnd));
                static jmethodID viewRects = env->GetMethodID(env->GetObjectClass(view), "setViewRectsFromNative", "(I[I)V");
                owner.SetViewRectsHost([w](int kind, const std::vector<kiln::ui::IntRect>& rects) {
                    JNIEnv* e = MainEnv();
                    std::vector<jint> v;
                    for (const auto& r : rects) v.insert(v.end(), { r.left, r.top, r.right, r.bottom });
                    jintArray a = e->NewIntArray(jsize(v.size()));
                    e->SetIntArrayRegion(a, 0, jsize(v.size()), v.data());
                    e->CallVoidMethod(w->view, viewRects, jint(kind), a);
                    e->DeleteLocalRef(a);
                });
                static jmethodID timeout = env->GetMethodID(env->GetObjectClass(view), "recommendedTimeoutMillis", "(II)I");
                owner.SetRecommendedTimeoutHost([w](int original, int flags) {
                    return std::int64_t(MainEnv()->CallIntMethod(w->view, timeout, jint(original), jint(flags)));
                });
                {
                    jclass avc = env->GetObjectClass(view);
                    static jmethodID arRegister = env->GetMethodID(avc, "activityResultRegister", "(Ljava/lang/String;)V");
                    static jmethodID arUnregister = env->GetMethodID(avc, "activityResultUnregister", "(Ljava/lang/String;)V");
                    static jmethodID arLaunch = env->GetMethodID(avc, "activityResultLaunch", "(Ljava/lang/String;[Ljava/lang/Object;)Z");
                    static jmethodID arCheck = env->GetMethodID(avc, "checkSelfPermissionFromNative", "(Ljava/lang/String;)Z");
                    env->DeleteLocalRef(avc);
                    auto withKey = [](const std::string& k, auto&& fn) {
                        JNIEnv* e = MainEnv();
                        jstring js = JavaString(e, kiln::foundation::ToUtf16(k));
                        auto r = fn(e, js);
                        e->DeleteLocalRef(js);
                        return r;
                    };
                    kiln::ui::ActivityResultHost ar;
                    ar.registerKey = [withKey, w](const std::string& k) { withKey(k, [w](JNIEnv* e, jstring js) { e->CallVoidMethod(w->view, arRegister, js); return 0; }); };
                    ar.unregister = [withKey, w](const std::string& k) { withKey(k, [w](JNIEnv* e, jstring js) { e->CallVoidMethod(w->view, arUnregister, js); return 0; }); };
                    ar.launch = [withKey, w](const std::string& k, const kiln::ui::Intent& intent) {
                        return withKey(k, [&](JNIEnv* e, jstring js) {
                            jobjectArray ji = JavaIntent(e, intent);
                            const bool ok = e->CallBooleanMethod(w->view, arLaunch, js, ji);
                            e->DeleteLocalRef(ji);
                            return ok;
                        });
                    };
                    ar.checkSelfPermission = [withKey, w](const std::string& p) {
                        return withKey(p, [w](JNIEnv* e, jstring js) { return bool(e->CallBooleanMethod(w->view, arCheck, js)); });
                    };
                    owner.ActivityResults().SetHost(std::move(ar));
                }
                {
                    jclass sc = env->GetObjectClass(view);
                    static jmethodID setSecure = env->GetMethodID(sc, "setFlagSecureFromNative", "(Z)V");
                    env->DeleteLocalRef(sc);
                    owner.SetFlagSecureHost([w](bool s) { MainEnv()->CallVoidMethod(w->view, setSecure, jboolean(s)); });
                }
                owner.SetScreenHost([w](bool on) { MainEnv()->CallVoidMethod(w->view, keepOn, jboolean(on)); },
                                    [w](bool s) { MainEnv()->CallVoidMethod(w->view, sensitive, jboolean(s)); });
                owner.SetAutofillHost(std::move(af));
            }
            static jmethodID setBack = env->GetMethodID(env->GetObjectClass(view), "setBackEnabled", "(Z)V");
            auto& back = kiln::ui::BackDispatcher::Main();
            // One dispatcher for every window: each window's view holds a back callback while any
            // handler is enabled, so Back reaches it from whichever window has focus.
            back.onHasEnabledChanged = [](bool on) {
                for (auto& [id, win] : g_Wins)
                    if (win->view) MainEnv()->CallVoidMethod(win->view, setBack, jboolean(on));
            };
            if (back.HasEnabledCallbacks()) env->CallVoidMethod(w->view, setBack, jboolean(true));
            static jmethodID setTitle = env->GetMethodID(env->GetObjectClass(view), "setActivityTitle", "(Ljava/lang/String;)V");
            back.onTitleChanged = [](const std::string& title) {
                JNIEnv* e = MainEnv();
                const jstring t = JavaString(e, kiln::foundation::ToUtf16(title));
                for (auto& [id, win] : g_Wins)
                    if (win->view) e->CallVoidMethod(win->view, setTitle, t);
                e->DeleteLocalRef(t);
            };
            if (back.Title()) back.onTitleChanged(*back.Title());
        }
        {
            jclass vc = env->GetObjectClass(view);
            static jmethodID requestRect = env->GetMethodID(vc, "requestRectangle", "(IIII)V");
            env->DeleteLocalRef(vc);
            (*w->owner).SetRequestRectangleOnScreen([w](kiln::ui::Rect r) {
                MainEnv()->CallVoidMethod(w->view, requestRect, jint(std::floor(r.left)), jint(std::floor(r.top)),
                                          jint(std::ceil(r.right)), jint(std::ceil(r.bottom)));
            });
        }
        {
            jclass vc = env->GetObjectClass(view);
            static jmethodID playSound = env->GetMethodID(vc, "playSound", "(I)V");
            static jmethodID playAudio = env->GetMethodID(vc, "playAudioEffect", "(IF)V");
            env->DeleteLocalRef(vc);
            (*w->owner).SetPlaySoundEffect([w](int constant) { MainEnv()->CallVoidMethod(w->view, playSound, jint(constant)); });
            (*w->owner).SetPlayAudioEffect([w](int effect, float volume) { MainEnv()->CallVoidMethod(w->view, playAudio, jint(effect), jfloat(volume)); });
        }
        {
            jclass vc = env->GetObjectClass(view);
            static jmethodID setIcon = env->GetMethodID(vc, "setPointerIconType", "(I)V");
            static jmethodID openUri = env->GetMethodID(vc, "openUri", "(Ljava/lang/String;)Z");
            env->DeleteLocalRef(vc);
            (*w->owner).SetPointerIconHost([w](int type) { MainEnv()->CallVoidMethod(w->view, setIcon, jint(type)); });
            (*w->owner).SetUriHandler([w](const std::string& uri) {
                JNIEnv* e = MainEnv();
                jstring s = e->NewStringUTF(uri.c_str());   // URIs are ASCII (percent-encoded)
                const bool ok = e->CallBooleanMethod(w->view, openUri, s);
                e->DeleteLocalRef(s);
                return ok;
            });
        }
        {
            // Clipboard, haptics and the floating text toolbar.
            jclass vc = env->GetObjectClass(view);
            static jmethodID setClip = env->GetMethodID(vc, "setClipboardText", "(Ljava/lang/String;)V");
            static jmethodID setClipAll = env->GetMethodID(vc, "setClipboardClip", "([Ljava/lang/String;)V");
            static jmethodID getClip = env->GetMethodID(vc, "getClipboardText", "()Ljava/lang/String;");
            static jmethodID hasClip = env->GetMethodID(vc, "clipboardHasText", "()Z");
            static jmethodID clipAll = env->GetMethodID(vc, "getClipboardClip", "()[Ljava/lang/String;");
            static jmethodID clipMeta = env->GetMethodID(vc, "getClipboardMetadata", "()[Ljava/lang/String;");
            static jmethodID setStyled = env->GetMethodID(vc, "setClipboardStyledText", "(Ljava/lang/String;[I[F[Ljava/lang/String;)V");
            static jmethodID getStyled = env->GetMethodID(vc, "getClipboardStyledText", "()[Ljava/lang/Object;");
            static jmethodID readContent = env->GetMethodID(vc, "readContent", "(Ljava/lang/String;)[B");
            static jmethodID releasePermission = env->GetMethodID(vc, "releaseContentPermission", "(I)V");
            static jmethodID haptic = env->GetMethodID(vc, "performHaptic", "(I)V");
            static jmethodID showBar = env->GetMethodID(vc, "showTextToolbar", "(IIII[I[I[Ljava/lang/String;[I[I[I)Z");
            static jmethodID updateBar = env->GetMethodID(vc, "updateTextToolbar", "([I[I[Ljava/lang/String;[I[I[I)V");
            static jmethodID selectBar = env->GetMethodID(vc, "setToolbarSelection", "(Ljava/lang/String;II[Ljava/lang/String;)V");
            static jmethodID canSelectBar = env->GetMethodID(vc, "forwardsToolbarSelection", "()Z");
            static jmethodID moveBar = env->GetMethodID(vc, "moveTextToolbar", "(IIII)V");
            static jmethodID hideBar = env->GetMethodID(vc, "hideTextToolbar", "()V");
            static jmethodID tcCreate = env->GetMethodID(vc, "createClassifierSession", "(I)I");
            static jmethodID tcDestroy = env->GetMethodID(vc, "destroyClassifierSession", "(I)V");
            static jmethodID tcSuggest = env->GetMethodID(vc, "suggestSelection", "(IILjava/lang/String;II[Ljava/lang/String;)V");
            static jmethodID tcClassify = env->GetMethodID(vc, "classifyText", "(IILjava/lang/String;II[Ljava/lang/String;)V");
            static jmethodID tcRelease = env->GetMethodID(vc, "releaseClassification", "(I)V");
            static jmethodID ptList = env->GetMethodID(vc, "processTextActivities", "()[Ljava/lang/String;");
            static jmethodID ptStart = env->GetMethodID(vc, "processText", "(IZLjava/lang/String;)V");
            static jmethodID luCan = env->GetMethodID(vc, "canLookUp", "(Ljava/lang/String;)Z");
            static jmethodID luStart = env->GetMethodID(vc, "lookUp", "(Ljava/lang/String;)V");
            static jmethodID spellCheck = env->GetMethodID(vc, "spellCheck", "(ILjava/lang/String;)V");
            env->DeleteLocalRef(vc);
            auto& owner = (*w->owner);
            kiln::ui::Owner::ClipboardHost clip;
            clip.setText = [w](const std::string& text) {
                JNIEnv* e = MainEnv();
                const std::u16string u = kiln::foundation::ToUtf16(text);
                jstring s = e->NewString(reinterpret_cast<const jchar*>(u.data()), jsize(u.size()));
                e->CallVoidMethod(w->view, setClip, s);
                e->DeleteLocalRef(s);
            };
            clip.setAnnotatedText = [w](const kiln::text::AnnotatedString& text) {
                JNIEnv* e = MainEnv();
                const ClipSpans spans = ClipSpans::From(text);
                jstring js = JavaString(e, kiln::foundation::ToUtf16(text.Text()));
                jintArray ji = e->NewIntArray(jsize(spans.ints.size()));
                e->SetIntArrayRegion(ji, 0, jsize(spans.ints.size()), spans.ints.data());
                jfloatArray jf = e->NewFloatArray(jsize(spans.floats.size()));
                e->SetFloatArrayRegion(jf, 0, jsize(spans.floats.size()), spans.floats.data());
                jobjectArray jstrs = JavaStrings(e, spans.strings);
                e->CallVoidMethod(w->view, setStyled, js, ji, jf, jstrs);
                for (jobject o : { (jobject)js, (jobject)ji, (jobject)jf, (jobject)jstrs }) e->DeleteLocalRef(o);
            };
            clip.getAnnotatedText = [w]() -> std::optional<kiln::text::AnnotatedString> {
                JNIEnv* e = MainEnv();
                auto r = static_cast<jobjectArray>(e->CallObjectMethod(w->view, getStyled));
                if (!r) return std::nullopt;
                auto js = static_cast<jstring>(e->GetObjectArrayElement(r, 0));
                auto ji = static_cast<jintArray>(e->GetObjectArrayElement(r, 1));
                auto jf = static_cast<jfloatArray>(e->GetObjectArrayElement(r, 2));
                auto jstrs = static_cast<jobjectArray>(e->GetObjectArrayElement(r, 3));
                std::u16string u(std::size_t(e->GetStringLength(js)), u'\0');
                e->GetStringRegion(js, 0, jsize(u.size()), reinterpret_cast<jchar*>(u.data()));
                ClipSpans spans;
                spans.ints.resize(std::size_t(e->GetArrayLength(ji)));
                e->GetIntArrayRegion(ji, 0, jsize(spans.ints.size()), spans.ints.data());
                spans.floats.resize(std::size_t(e->GetArrayLength(jf)));
                e->GetFloatArrayRegion(jf, 0, jsize(spans.floats.size()), spans.floats.data());
                for (auto& str : StringsFromJava(e, jstrs)) spans.strings.push_back(str.value_or(""));
                for (jobject o : { (jobject)r, (jobject)js, (jobject)ji, (jobject)jf, (jobject)jstrs }) e->DeleteLocalRef(o);
                return spans.To(kiln::foundation::ToUtf8(u));
            };
            clip.getText = [w]() -> std::optional<std::string> {
                JNIEnv* e = MainEnv();
                auto s = static_cast<jstring>(e->CallObjectMethod(w->view, getClip));
                if (!s) return std::nullopt;
                std::u16string u(std::size_t(e->GetStringLength(s)), u'\0');
                e->GetStringRegion(s, 0, jsize(u.size()), reinterpret_cast<jchar*>(u.data()));
                std::string out = kiln::foundation::ToUtf8(u);
                e->DeleteLocalRef(s);
                return out;
            };
            clip.setClip = [w](const std::optional<kiln::ui::ClipEntry>& entry) {
                JNIEnv* e = MainEnv();
                if (!entry) { e->CallVoidMethod(w->view, setClipAll, nullptr); return; }
                // Same representation as getClipboardClip: description then item triples.
                const auto& meta = entry->clipMetadata;
                std::vector<std::optional<std::string>> parts{ meta.label, std::to_string(meta.mimeTypes.size()) };
                for (const auto& type : meta.mimeTypes) parts.emplace_back(type);
                for (const auto& item : entry->items) { parts.push_back(item.text); parts.push_back(item.htmlText); parts.push_back(item.uri); }
                jobjectArray a = JavaOptionalStrings(e, parts);
                e->CallVoidMethod(w->view, setClipAll, a);
                e->DeleteLocalRef(a);
            };
            clip.hasText = [w] { return bool(MainEnv()->CallBooleanMethod(w->view, hasClip)); };
            clip.getClip = [w]() -> std::optional<std::pair<kiln::ui::ClipEntry, kiln::ui::ClipMetadata>> {
                JNIEnv* e = MainEnv();
                auto a = static_cast<jobjectArray>(e->CallObjectMethod(w->view, clipAll));
                if (!a) return std::nullopt;
                const std::vector<std::optional<std::string>> v = StringsFromJava(e, a);
                e->DeleteLocalRef(a);
                kiln::ui::ClipMetadata meta;
                meta.label = v[0].value_or("");
                const int types = std::stoi(v[1].value_or("0"));
                for (int i = 0; i < types; ++i) meta.mimeTypes.push_back(v[std::size_t(2 + i)].value_or(""));
                kiln::ui::ClipEntry entry;
                for (std::size_t k = std::size_t(2 + types); k + 2 < v.size(); k += 3) entry.items.push_back({ v[k], v[k + 1], v[k + 2] });
                return std::pair{ std::move(entry), std::move(meta) };
            };
            clip.getMetadata = [w]() -> std::optional<kiln::ui::ClipMetadata> {
                JNIEnv* e = MainEnv();
                auto a = static_cast<jobjectArray>(e->CallObjectMethod(w->view, clipMeta));
                if (!a) return std::nullopt;
                const std::vector<std::optional<std::string>> v = StringsFromJava(e, a);
                e->DeleteLocalRef(a);
                kiln::ui::ClipMetadata meta;
                meta.label = v[0].value_or("");
                for (std::size_t i = 1; i < v.size(); ++i) meta.mimeTypes.push_back(v[i].value_or(""));
                return meta;
            };
            kiln::ui::Owner::ContentHost content;
            content.read = [w](const std::string& uri) -> std::optional<std::vector<std::uint8_t>> {
                JNIEnv* e = MainEnv();
                jstring s = e->NewStringUTF(uri.c_str());
                auto bytes = static_cast<jbyteArray>(e->CallObjectMethod(w->view, readContent, s));
                e->DeleteLocalRef(s);
                if (!bytes) return std::nullopt;
                std::vector<std::uint8_t> out(static_cast<std::size_t>(e->GetArrayLength(bytes)));
                e->GetByteArrayRegion(bytes, 0, jsize(out.size()), reinterpret_cast<jbyte*>(out.data()));
                e->DeleteLocalRef(bytes);
                return out;
            };
            content.releasePermission = [w](int handle) { MainEnv()->CallVoidMethod(w->view, releasePermission, jint(handle)); };
            owner.SetContentHost(std::move(content));
            owner.SetClipboardHost(std::move(clip));
            owner.SetHapticHost([w](int constant) { MainEnv()->CallVoidMethod(w->view, haptic, jint(constant)); });
            {
                jclass mc = env->GetObjectClass(view);
                static jmethodID mCreate = env->GetMethodID(mc, "createMagnifier", "(ZFFFFFZ)I");
                static jmethodID mShow = env->GetMethodID(mc, "showMagnifier", "(IFFFFF)V");
                static jmethodID mUpdate = env->GetMethodID(mc, "updateMagnifierContent", "(I)V");
                static jmethodID mDismiss = env->GetMethodID(mc, "dismissMagnifier", "(I)V");
                static jmethodID mDestroy = env->GetMethodID(mc, "destroyMagnifier", "(I)V");
                static jmethodID mSize = env->GetMethodID(mc, "magnifierSize", "(I)[I");
                env->DeleteLocalRef(mc);
                kiln::ui::Owner::MagnifierHost mag;
                mag.create = [w](const kiln::ui::Owner::MagnifierConfig& c) {
                    return int(MainEnv()->CallIntMethod(w->view, mCreate, jboolean(c.useTextDefault), c.widthPx, c.heightPx, c.cornerRadiusPx,
                                                        c.elevationPx, c.initialZoom, jboolean(c.clippingEnabled)));
                };
                mag.show = [w](int h, kiln::ui::Offset src, kiln::ui::Offset center, float zoom) {
                    MainEnv()->CallVoidMethod(w->view, mShow, jint(h), src.x, src.y, center.x, center.y, zoom);
                };
                mag.updateContent = [w](int h) { MainEnv()->CallVoidMethod(w->view, mUpdate, jint(h)); };
                mag.dismiss = [w](int h) { MainEnv()->CallVoidMethod(w->view, mDismiss, jint(h)); };
                mag.destroy = [w](int h) { MainEnv()->CallVoidMethod(w->view, mDestroy, jint(h)); };
                mag.size = [w](int h) -> kiln::ui::IntSize {
                    JNIEnv* e = MainEnv();
                    auto a = static_cast<jintArray>(e->CallObjectMethod(w->view, mSize, jint(h)));
                    jint v[2] = { 0, 0 };
                    e->GetIntArrayRegion(a, 0, 2, v);
                    e->DeleteLocalRef(a);
                    return { int(v[0]), int(v[1]) };
                };
                owner.SetMagnifierHost(std::move(mag));
            }
            kiln::ui::Owner::TextToolbarHost bar;
            bar.show = [w](kiln::ui::Rect r, const std::vector<kiln::ui::TextToolbarEntry>& entries) {
                JNIEnv* e = MainEnv();
                ToolbarArrays a(e, entries);
                return bool(e->CallBooleanMethod(w->view, showBar, jint(std::floor(r.left)), jint(std::floor(r.top)), jint(std::ceil(r.right)),
                                                 jint(std::ceil(r.bottom)), a.kinds, a.ids, a.labels, a.groups, a.classifications, a.indexes));
            };
            bar.update = [w](const std::vector<kiln::ui::TextToolbarEntry>& entries) {
                JNIEnv* e = MainEnv();
                ToolbarArrays a(e, entries);
                e->CallVoidMethod(w->view, updateBar, a.kinds, a.ids, a.labels, a.groups, a.classifications, a.indexes);
            };
            bar.move = [w](kiln::ui::Rect r) {
                MainEnv()->CallVoidMethod(w->view, moveBar, jint(std::floor(r.left)), jint(std::floor(r.top)), jint(std::ceil(r.right)),
                                          jint(std::ceil(r.bottom)));
            };
            bar.hide = [w] { MainEnv()->CallVoidMethod(w->view, hideBar); };
            if (env->CallBooleanMethod(view, canSelectBar)) {
                bar.selection = [w](const std::optional<kiln::ui::TextToolbarSelection>& s) {
                    JNIEnv* e = MainEnv();
                    jstring text = s ? JavaString(e, s->text) : nullptr;
                    jobjectArray locales = s ? JavaStrings(e, s->locales) : nullptr;
                    e->CallVoidMethod(w->view, selectBar, text, jint(s ? s->start : 0), jint(s ? s->end : 0), locales);
                    if (text) e->DeleteLocalRef(text);
                    if (locales) e->DeleteLocalRef(locales);
                };
            }
            owner.SetTextToolbarHost(std::move(bar));
            kiln::ui::TextClassifierHost tc;
            tc.createSession = [w](kiln::ui::SelectedTextType t) {
                return int(MainEnv()->CallIntMethod(w->view, tcCreate, jint(t == kiln::ui::SelectedTextType::EditableText ? 0 : 1)));
            };
            tc.destroySession = [w](int id) { MainEnv()->CallVoidMethod(w->view, tcDestroy, jint(id)); };
            tc.suggestSelection = [w](int session, const std::u16string& text, int start, int end, const std::vector<std::string>& locales, auto done) {
                const int request = PendingClassifier::Add([done = std::move(done)](const ClassifierReply& r) {
                    done(r.hasRange ? std::optional(std::pair{ r.start, r.end }) : std::nullopt, r.info);
                });
                JNIEnv* e = MainEnv();
                jstring js = JavaString(e, text);
                jobjectArray jl = JavaStrings(e, locales);
                e->CallVoidMethod(w->view, tcSuggest, jint(session), jint(request), js, jint(start), jint(end), jl);
                e->DeleteLocalRef(js);
                e->DeleteLocalRef(jl);
            };
            tc.classifyText = [w](int session, const std::u16string& text, int start, int end, const std::vector<std::string>& locales, auto done) {
                const int request = PendingClassifier::Add([done = std::move(done)](const ClassifierReply& r) { done(r.info); });
                JNIEnv* e = MainEnv();
                jstring js = JavaString(e, text);
                jobjectArray jl = JavaStrings(e, locales);
                e->CallVoidMethod(w->view, tcClassify, jint(session), jint(request), js, jint(start), jint(end), jl);
                e->DeleteLocalRef(js);
                e->DeleteLocalRef(jl);
            };
            tc.releaseClassification = [w](int handle) { MainEnv()->CallVoidMethod(w->view, tcRelease, jint(handle)); };
            tc.processTextActivities = [w] {
                JNIEnv* e = MainEnv();
                auto a = static_cast<jobjectArray>(e->CallObjectMethod(w->view, ptList));
                std::vector<std::string> out;
                if (!a) return out;
                for (auto& l : StringsFromJava(e, a)) out.push_back(l.value_or(""));
                e->DeleteLocalRef(a);
                return out;
            };
            w->owner->SetSpellCheckHost({ [w](const std::u16string& text, PendingSpellCheck::Done done) {
                const int request = PendingSpellCheck::Add(std::move(done));
                JNIEnv* e = MainEnv();
                jstring js = JavaString(e, text);
                e->CallVoidMethod(w->view, spellCheck, jint(request), js);
                e->DeleteLocalRef(js);
            } });
            tc.processText = [w](int index, bool editable, const std::u16string& selected) {
                JNIEnv* e = MainEnv();
                jstring js = JavaString(e, selected);
                e->CallVoidMethod(w->view, ptStart, jint(index), jboolean(editable), js);
                e->DeleteLocalRef(js);
            };
            tc.canLookUp = [w](const std::u16string& selected) {
                JNIEnv* e = MainEnv();
                jstring js = JavaString(e, selected);
                const bool can = e->CallBooleanMethod(w->view, luCan, js);
                e->DeleteLocalRef(js);
                return can;
            };
            tc.lookUp = [w](const std::u16string& selected) {
                JNIEnv* e = MainEnv();
                jstring js = JavaString(e, selected);
                e->CallVoidMethod(w->view, luStart, js);
                e->DeleteLocalRef(js);
            };
            owner.SetTextClassifierHost(std::move(tc));
            {
                jclass mc = env->GetObjectClass(view);
                static jmethodID mLabel = env->GetMethodID(mc, "menuStandardLabel", "(I)Ljava/lang/String;");
                static jmethodID mIcon = env->GetMethodID(mc, "menuStandardIcon", "(II)[I");
                static jmethodID mTheme = env->GetMethodID(mc, "menuThemeIcon", "(II)[I");
                static jmethodID mCLabel = env->GetMethodID(mc, "menuClassificationLabel", "(II)Ljava/lang/String;");
                static jmethodID mCIcon = env->GetMethodID(mc, "menuClassificationIcon", "(III)[I");
                static jmethodID mPerform = env->GetMethodID(mc, "menuPerformClassification", "(II)V");
                static jmethodID mColors = env->GetMethodID(mc, "menuColors", "()[I");
                env->DeleteLocalRef(mc);
                auto str = [](JNIEnv* e, jobject o) {
                    std::string out;
                    if (!o) return out;
                    const char* c = e->GetStringUTFChars(static_cast<jstring>(o), nullptr);
                    out = c;
                    e->ReleaseStringUTFChars(static_cast<jstring>(o), c);
                    e->DeleteLocalRef(o);
                    return out;
                };
                // {width, height, ARGB...} straight alpha -> premultiplied RGBA.
                auto icon = [](JNIEnv* e, jobject o) -> std::optional<kiln::ui::HostIcon> {
                    if (!o) return std::nullopt;
                    auto a = static_cast<jintArray>(o);
                    const jsize n = e->GetArrayLength(a);
                    std::vector<jint> v(static_cast<std::size_t>(n));
                    e->GetIntArrayRegion(a, 0, n, v.data());
                    e->DeleteLocalRef(o);
                    if (n < 2 || v[0] <= 0 || v[1] <= 0 || n < 2 + v[0] * v[1]) return std::nullopt;
                    kiln::ui::HostIcon ic{ v[0], v[1], {} };
                    ic.rgba.resize(std::size_t(ic.width) * ic.height * 4);
                    for (int i = 0; i < ic.width * ic.height; ++i) {
                        const std::uint32_t p = std::uint32_t(v[std::size_t(2 + i)]);
                        const std::uint32_t al = p >> 24;
                        auto pm = [al](std::uint32_t c) { return std::uint8_t((c * al + 127) / 255); };
                        ic.rgba[std::size_t(i) * 4 + 0] = pm((p >> 16) & 0xFF);
                        ic.rgba[std::size_t(i) * 4 + 1] = pm((p >> 8) & 0xFF);
                        ic.rgba[std::size_t(i) * 4 + 2] = pm(p & 0xFF);
                        ic.rgba[std::size_t(i) * 4 + 3] = std::uint8_t(al);
                    }
                    return ic;
                };
                kiln::ui::ContextMenuHost menu;
                menu.standardLabel = [str, w](kiln::ui::TextToolbarItemId id) {
                    JNIEnv* e = MainEnv();
                    return str(e, e->CallObjectMethod(w->view, mLabel, jint(id)));
                };
                menu.standardIcon = [icon, w](kiln::ui::TextToolbarItemId id, int size) {
                    JNIEnv* e = MainEnv();
                    return icon(e, e->CallObjectMethod(w->view, mIcon, jint(id), jint(size)));
                };
                menu.themeIcon = [icon, w](int attr, int size) {
                    JNIEnv* e = MainEnv();
                    return icon(e, e->CallObjectMethod(w->view, mTheme, jint(attr), jint(size)));
                };
                menu.classificationLabel = [str, w](int handle, int index) {
                    JNIEnv* e = MainEnv();
                    return str(e, e->CallObjectMethod(w->view, mCLabel, jint(handle), jint(index)));
                };
                menu.classificationIcon = [icon, w](int handle, int index, int size) {
                    JNIEnv* e = MainEnv();
                    return icon(e, e->CallObjectMethod(w->view, mCIcon, jint(handle), jint(index), jint(size)));
                };
                menu.performClassification = [w](int handle, int index) {
                    MainEnv()->CallVoidMethod(w->view, mPerform, jint(handle), jint(index));
                };
                menu.colors = [w] {
                    JNIEnv* e = MainEnv();
                    kiln::ui::ContextMenuHost::Colors c;
                    auto a = static_cast<jintArray>(e->CallObjectMethod(w->view, mColors));
                    if (!a) return c;
                    jint v[3]{};
                    e->GetIntArrayRegion(a, 0, 3, v);
                    e->DeleteLocalRef(a);
                    c.background = std::uint32_t(v[0]);
                    c.text = std::uint32_t(v[1]);
                    c.disabledText = std::uint32_t(v[2]);
                    return c;
                };
                owner.SetContextMenuHost(std::move(menu));
            }
            static jmethodID requestControl = env->GetMethodID(env->GetObjectClass(view), "requestInsetsControl", "(I)Z");
            static jmethodID setControlled = env->GetMethodID(env->GetObjectClass(view), "setControlledInsets", "(IIIIFF)V");
            static jmethodID finishControl = env->GetMethodID(env->GetObjectClass(view), "finishInsetsControl", "(Z)V");
            kiln::ui::InsetsControlHost control;
            control.request = [w](kiln::ui::InsetsType t) { return bool(MainEnv()->CallBooleanMethod(w->view, requestControl, jint(t))); };
            control.setInsetsAndAlpha = [w](const kiln::ui::InsetsValue& v, float alpha, float progress) {
                MainEnv()->CallVoidMethod(w->view, setControlled, jint(v.left), jint(v.top), jint(v.right), jint(v.bottom), jfloat(alpha), jfloat(progress));
            };
            control.finish = [w](bool shown) { MainEnv()->CallVoidMethod(w->view, finishControl, jboolean(shown)); };
            owner.Insets().SetControlHost(std::move(control));
            static jmethodID barsAppearance = env->GetMethodID(env->GetObjectClass(view), "setSystemBarsAppearance", "(ZZ)V");
            owner.SetSystemBarsAppearanceHost([w](bool lightStatus, bool lightNav) {
                MainEnv()->CallVoidMethod(w->view, barsAppearance, jboolean(lightStatus), jboolean(lightNav));
            });
            static jmethodID insetsVisible = env->GetMethodID(env->GetObjectClass(view), "setInsetsVisible", "(IZ)V");
            static jmethodID barsBehavior = env->GetMethodID(env->GetObjectClass(view), "setSystemBarsBehavior", "(I)V");
            kiln::ui::Owner::InsetsVisibilityHost visibility;
            visibility.setVisible = [w](std::uint32_t types, bool show) { MainEnv()->CallVoidMethod(w->view, insetsVisible, jint(types), jboolean(show)); };
            visibility.setBehavior = [w](int behavior) { MainEnv()->CallVoidMethod(w->view, barsBehavior, jint(behavior)); };
            owner.SetInsetsVisibilityHost(std::move(visibility));
            static jmethodID edgeToEdge = env->GetMethodID(env->GetObjectClass(view), "enableEdgeToEdge", "(IIIIII)V");
            owner.SetEdgeToEdgeHost([w](const kiln::ui::SystemBarStyle& status, const kiln::ui::SystemBarStyle& nav) {
                MainEnv()->CallVoidMethod(w->view, edgeToEdge, jint(status.mode), jint(status.lightScrim.argb), jint(status.darkScrim.argb),
                                          jint(nav.mode), jint(nav.lightScrim.argb), jint(nav.darkScrim.argb));
            });
        }
        {
            jclass kcm = env->FindClass("android/view/KeyCharacterMap");
            static jclass kcmClass = reinterpret_cast<jclass>(env->NewGlobalRef(kcm));
            static jmethodID getDeadChar = env->GetStaticMethodID(kcm, "getDeadChar", "(II)I");
            env->DeleteLocalRef(kcm);
            (*w->owner).SetDeadCharCombiner([](int accent, int c) {
                return int(MainEnv()->CallStaticIntMethod(kcmClass, getDeadChar, jint(accent), jint(c)));
            });
        }
        // Keys and the IME reach a View only while it holds platform focus.
        (*w->owner).SetRequestHostFocus([w] {
            JNIEnv* e = nullptr;
            g_Host->vm->GetEnv(reinterpret_cast<void**>(&e), JNI_VERSION_1_6);
            return e && e->CallBooleanMethod(w->view, g_Host->requestFocus);
        });
    }

    // What works in any process of the app, an activity or not (a job, a bridged service):
    // installed as the library loads.
    // ui::Shortcuts' host: dev.kiln.KilnShortcuts with the application's context, so it works
    // before any window (a notification's handler, a worker).
    jobjectArray JavaShortcut(JNIEnv* e, const kiln::ui::Shortcut& s) {
        jclass oc = e->FindClass("java/lang/Object");
        jobjectArray one = e->NewObjectArray(16, oc, nullptr);
        auto set = [&](int k, jobject o) { e->SetObjectArrayElement(one, k, o); if (o) e->DeleteLocalRef(o); };
        set(0, e->NewStringUTF(s.id.c_str()));
        set(1, JavaString(e, kiln::foundation::ToUtf16(s.shortLabel)));
        set(2, JavaString(e, kiln::foundation::ToUtf16(s.longLabel)));
        set(3, e->NewStringUTF(s.icon.c_str()));
        set(4, e->NewStringUTF(std::to_string(s.rank).c_str()));
        set(5, e->NewStringUTF(s.data.c_str()));
        set(6, s.intent ? JavaIntent(e, *s.intent) : nullptr);
        set(7, JavaStrings(e, s.categories));
        jobjectArray persons = e->NewObjectArray(jsize(s.persons.size()), oc, nullptr);
        for (std::size_t k = 0; k < s.persons.size(); ++k) {
            const auto& p = s.persons[k];
            jobjectArray jp = JavaStrings(e, { p.name, p.key, p.uri, p.icon, p.bot ? "true" : "false", p.important ? "true" : "false" });
            e->SetObjectArrayElement(persons, jsize(k), jp);
            e->DeleteLocalRef(jp);
        }
        set(8, persons);
        set(9, e->NewStringUTF(s.longLived ? "true" : "false"));
        set(10, e->NewStringUTF(s.locusId.c_str()));
        set(11, JavaString(e, kiln::foundation::ToUtf16(s.disabledMessage)));
        set(12, e->NewStringUTF(s.alwaysBadged ? "true" : "false"));
        set(13, e->NewStringUTF(std::to_string(s.excludedFromSurfaces).c_str()));
        jobjectArray bindings = e->NewObjectArray(jsize(s.capabilityBindings.size()), oc, nullptr);
        for (std::size_t k = 0; k < s.capabilityBindings.size(); ++k) {
            const auto& c = s.capabilityBindings[k];
            std::vector<std::string> strs{ c.capability, c.parameter };
            strs.insert(strs.end(), c.values.begin(), c.values.end());
            jobjectArray jb = JavaStrings(e, strs);
            e->SetObjectArrayElement(bindings, jsize(k), jb);
            e->DeleteLocalRef(jb);
        }
        set(14, bindings);
        set(15, e->NewStringUTF(s.sliceUri.c_str()));
        e->DeleteLocalRef(oc);
        return one;
    }

    kiln::ui::Shortcut ShortcutFromJava(JNIEnv* e, jobjectArray a) {
        kiln::ui::Shortcut s;
        auto str = [&](int k) {
            jobject o = e->GetObjectArrayElement(a, k);
            std::string r;
            if (o) {
                const char* c = e->GetStringUTFChars(static_cast<jstring>(o), nullptr);
                r = c ? c : "";
                if (c) e->ReleaseStringUTFChars(static_cast<jstring>(o), c);
                e->DeleteLocalRef(o);
            }
            return r;
        };
        auto strs = [&](jobject o) {
            std::vector<std::string> r;
            if (o) for (auto& x : StringsFromJava(e, static_cast<jobjectArray>(o))) r.push_back(x.value_or(""));
            return r;
        };
        s.id = str(0);
        s.shortLabel = str(1);
        s.longLabel = str(2);
        s.rank = std::atoi(str(4).c_str());
        s.data = str(5);
        if (jobject i = e->GetObjectArrayElement(a, 6)) {
            s.intent = IntentFromJava(e, static_cast<jobjectArray>(i));
            e->DeleteLocalRef(i);
        }
        jobject cats = e->GetObjectArrayElement(a, 7);
        s.categories = strs(cats);
        if (cats) e->DeleteLocalRef(cats);
        s.locusId = str(10);
        s.disabledMessage = str(11);
        s.excludedFromSurfaces = std::atoi(str(13).c_str());
        if (auto bindings = static_cast<jobjectArray>(e->GetObjectArrayElement(a, 14))) {
            for (jsize k = 0, n = e->GetArrayLength(bindings); k < n; ++k) {
                jobject b = e->GetObjectArrayElement(bindings, k);
                std::vector<std::string> v = strs(b);
                if (b) e->DeleteLocalRef(b);
                if (v.size() < 2) continue;
                s.capabilityBindings.push_back({ v[0], v[1], std::vector<std::string>(v.begin() + 2, v.end()) });
            }
            e->DeleteLocalRef(bindings);
        }
        s.sliceUri = str(15);
        if (jobject st = e->GetObjectArrayElement(a, 16)) {
            const std::vector<std::string> v = strs(st);
            e->DeleteLocalRef(st);
            if (v.size() >= 8) {
                s.enabled = v[0] == "true";
                s.disabledReason = std::atoi(v[1].c_str());
                s.dynamic = v[2] == "true";
                s.pinned = v[3] == "true";
                s.cached = v[4] == "true";
                s.declaredInManifest = v[5] == "true";
                s.immutable = v[6] == "true";
                s.lastChangedTimestampMillis = std::atoll(v[7].c_str());
            }
        }
        return s;
    }

    void InstallShortcuts(JNIEnv* env) {
        const auto found = kiln::jvm::FindClass("dev/kiln/KilnShortcuts");
        jclass shc = found.get();
        static jclass cls = static_cast<jclass>(env->NewGlobalRef(shc));
        static jmethodID publish = env->GetStaticMethodID(cls, "publish", "(I[Ljava/lang/Object;)Z");
        static jmethodID change = env->GetStaticMethodID(cls, "change", "(I[Ljava/lang/String;Ljava/lang/String;)V");
        static jmethodID number = env->GetStaticMethodID(cls, "number", "(I)I");
        static jmethodID query = env->GetStaticMethodID(cls, "query", "(I)Z");
        static jmethodID get = env->GetStaticMethodID(cls, "get", "(I)[Ljava/lang/Object;");
        auto clear = [](JNIEnv* e) {
            if (!e->ExceptionCheck()) return false;
            e->ExceptionDescribe();
            e->ExceptionClear();
            return true;
        };
        auto pub = [clear](int op) {
            return [op, clear](const std::vector<kiln::ui::Shortcut>& list) {
                JNIEnv* e = kiln::jvm::Env();
                jclass oc = e->FindClass("java/lang/Object");
                jobjectArray arr = e->NewObjectArray(jsize(list.size()), oc, nullptr);
                for (std::size_t i = 0; i < list.size(); ++i) {
                    jobjectArray one = JavaShortcut(e, list[i]);
                    e->SetObjectArrayElement(arr, jsize(i), one);
                    e->DeleteLocalRef(one);
                }
                const bool ok = e->CallStaticBooleanMethod(cls, publish, jint(op), arr);
                const bool failed = clear(e);
                e->DeleteLocalRef(arr);
                e->DeleteLocalRef(oc);
                return ok && !failed;
            };
        };
        auto ids = [clear](int op) {
            return [op, clear](const std::vector<std::string>& v, const std::string& message) {
                JNIEnv* e = kiln::jvm::Env();
                jobjectArray arr = JavaStrings(e, v);
                jstring m = e->NewStringUTF(message.c_str());
                e->CallStaticVoidMethod(cls, change, jint(op), arr, m);
                clear(e);
                e->DeleteLocalRef(arr);
                e->DeleteLocalRef(m);
            };
        };
        kiln::ui::SetShortcutHost({
            .set = pub(0), .add = pub(1), .update = pub(2), .push = pub(3),
            .requestPin = [p = pub(4)](const kiln::ui::Shortcut& s) { return p({ s }); },
            .finishWithResult = [clear](const kiln::ui::Shortcut& s) {
                if (!g_Host || !CurView()) return false;
                JNIEnv* e = kiln::jvm::Env();
                jclass vc = e->GetObjectClass(CurView());
                jmethodID m = e->GetMethodID(vc, "finishWithShortcutFromNative", "([Ljava/lang/Object;)Z");
                e->DeleteLocalRef(vc);
                jobjectArray one = JavaShortcut(e, s);
                const bool ok = m && e->CallBooleanMethod(CurView(), m, one);
                const bool failed = clear(e);
                e->DeleteLocalRef(one);
                return ok && !failed;
            },
            .remove = [f = ids(0)](const std::vector<std::string>& v) { f(v, {}); },
            .removeLongLived = [f = ids(1)](const std::vector<std::string>& v) { f(v, {}); },
            .enable = [f = ids(2)](const std::vector<std::string>& v) { f(v, {}); },
            .disable = ids(3),
            .removeAll = [f = ids(4)] { f({}, {}); },
            .reportUsed = [f = ids(5)](const std::string& id) { f({ id }, {}); },
            .get = [clear](int flags) {
                std::vector<kiln::ui::Shortcut> out;
                JNIEnv* e = kiln::jvm::Env();
                auto arr = static_cast<jobjectArray>(e->CallStaticObjectMethod(cls, get, jint(flags)));
                if (clear(e) || !arr) return out;
                for (jsize i = 0, n = e->GetArrayLength(arr); i < n; ++i) {
                    auto one = static_cast<jobjectArray>(e->GetObjectArrayElement(arr, i));
                    out.push_back(ShortcutFromJava(e, one));
                    e->DeleteLocalRef(one);
                }
                e->DeleteLocalRef(arr);
                return out;
            },
            .number = [clear](int which) {
                JNIEnv* e = kiln::jvm::Env();
                const int r = e->CallStaticIntMethod(cls, number, jint(which));
                return clear(e) ? 0 : r;
            },
            .query = [clear](int which) {
                JNIEnv* e = kiln::jvm::Env();
                const bool r = e->CallStaticBooleanMethod(cls, query, jint(which));
                return !clear(e) && r;
            },
            .sdk = [] { return android_get_device_api_level(); },
        });
    }

    void InstallPackageInfo(JNIEnv* env) {
        const auto found = kiln::jvm::FindClass("dev/kiln/KilnPackages");
        jclass pc = found.get();
        static jclass cls = static_cast<jclass>(env->NewGlobalRef(pc));
        static jmethodID label = env->GetStaticMethodID(cls, "label", "(Ljava/lang/String;)Ljava/lang/String;");
        static jmethodID appIcon = env->GetStaticMethodID(cls, "appIcon", "(Ljava/lang/String;)[B");
        static jmethodID activityIcon = env->GetStaticMethodID(cls, "activityIcon", "(Ljava/lang/String;)[B");
        auto call = [](jmethodID m, const std::string& arg) -> jobject {
            JNIEnv* e = kiln::jvm::Env();
            jstring a = e->NewStringUTF(arg.c_str());
            jobject r = e->CallStaticObjectMethod(cls, m, a);
            e->DeleteLocalRef(a);
            if (e->ExceptionCheck()) {
                e->ExceptionDescribe();
                e->ExceptionClear();
                return nullptr;
            }
            return r;
        };
        auto bytes = [call](jmethodID m) {
            return [m, call](const std::string& arg) -> std::optional<std::vector<std::uint8_t>> {
                JNIEnv* e = kiln::jvm::Env();
                auto b = static_cast<jbyteArray>(call(m, arg));
                if (!b) return std::nullopt;
                std::vector<std::uint8_t> out(std::size_t(e->GetArrayLength(b)));
                e->GetByteArrayRegion(b, 0, jsize(out.size()), reinterpret_cast<jbyte*>(out.data()));
                e->DeleteLocalRef(b);
                return out;
            };
        };
        kiln::ui::SetPackageInfoHost({
            .label = [call](const std::string& p) -> std::optional<std::string> {
                JNIEnv* e = kiln::jvm::Env();
                auto s = static_cast<jstring>(call(label, p));
                if (!s) return std::nullopt;
                const char* c = e->GetStringUTFChars(s, nullptr);
                std::string r(c ? c : "");
                if (c) e->ReleaseStringUTFChars(s, c);
                e->DeleteLocalRef(s);
                return r;
            },
            .appIcon = bytes(appIcon),
            .activityIcon = bytes(activityIcon),
        });
    }

    void InstallProcessHosts(JNIEnv* env) {
        hearth::SetLogSink(&LogToLogcat);
        // kiln::log: logcat, with Log.isLoggable's per-tag levels (Info by default).
        kiln::log::SetSink([](kiln::log::Level level, std::string_view tag, std::string_view message) {
            const std::string t(tag);
            __android_log_write(int(level), t.c_str(), std::string(message).c_str());
        });
        kiln::log::SetLoggableCheck([](kiln::log::Level level, std::string_view tag) {
            const std::string t(tag);
            return __android_log_is_loggable(int(level), t.c_str(), ANDROID_LOG_INFO) != 0;
        });
        // System tracing (Perfetto / systrace): kiln's and the app's sections go to ATrace.
        kiln::trace::SetTracer({
            .enabled = [] { return ATrace_isEnabled(); },
            .begin = [](const char* name) { ATrace_beginSection(name); },
            .end = [] { ATrace_endSection(); },
            .counter = [](const char* name, std::int64_t v) { ATrace_setCounter(name, v); },
            .asyncBegin = [](const char* name, std::int32_t cookie) { ATrace_beginAsyncSection(name, cookie); },
            .asyncEnd = [](const char* name, std::int32_t cookie) { ATrace_endAsyncSection(name, cookie); },
        });
        // Only what every app uses. The rest comes with the code that uses it (kiln/PlatformPart.h):
        // installed here, it would be in every app.
        kiln::android::InstallProcessLifecycle(env);
        kiln::android::InstallAppResources(env);
        kiln::android::InstallDevice(env, [] { if (g_Host && g_Host->app) g_Host->app->RequestFrame(); });
    }

    void Create(JNIEnv* env, jclass, jobject view, jobject text, jobject assets, jfloat density, jfloat fontScale, jbyteArray saved) {
        kiln::android::InstallAssetReader(env, assets);
        {
            // ui::StartActivity / ShouldShowRequestPermissionRationale on the main window's view.
            jclass vc = env->GetObjectClass(view);
            static jmethodID start = env->GetMethodID(vc, "startActivityFromNative", "([Ljava/lang/Object;[Ljava/lang/String;)Z");
            static jmethodID rationale = env->GetMethodID(vc, "shouldShowRequestPermissionRationaleFromNative", "(Ljava/lang/String;)Z");
            env->DeleteLocalRef(vc);
            kiln::ui::SetActivityHost({
                .startActivity = [](const kiln::ui::Intent& intent, const kiln::ui::ActivityOptions& o) -> bool {
                    if (!g_Host || !g_Host->view) return false;
                    JNIEnv* e = MainEnv();
                    jobjectArray ji = JavaIntent(e, intent);
                    auto tri = [](const std::optional<bool>& b) { return std::string(!b ? "" : *b ? "true" : "false"); };
                    jobjectArray jo = JavaStrings(e, { o.enterAnimation, o.exitAnimation, tri(o.shareIdentity), tri(o.allowPassThroughOnTouchOutside) });
                    const bool ok = e->CallBooleanMethod(g_Host->view, start, ji, jo);
                    if (e->ExceptionCheck()) {
                        e->ExceptionDescribe();
                        e->ExceptionClear();
                    }
                    e->DeleteLocalRef(ji);
                    e->DeleteLocalRef(jo);
                    return ok;
                },
                .shouldShowRequestPermissionRationale = [](const std::string& p) -> bool {
                    if (!g_Host || !g_Host->view) return false;
                    JNIEnv* e = MainEnv();
                    jstring js = e->NewStringUTF(p.c_str());
                    const bool r = e->CallBooleanMethod(g_Host->view, rationale, js);
                    if (e->ExceptionCheck()) e->ExceptionClear();
                    e->DeleteLocalRef(js);
                    return r;
                },
            });
        }
        g_Host = new Host();
        g_Host->text = std::make_unique<kiln::android::AndroidText>(env, text);
        kiln::text::SetCaseMapper([](std::u16string_view t, const std::string& tag, kiln::text::CaseOp op) {
            return g_Host && g_Host->text ? g_Host->text->MapCase(t, tag, int(op)) : std::u16string(t);
        });
        {
            jclass vc = env->GetObjectClass(view);
            g_NestedScrollParent.start = env->GetMethodID(vc, "nsStart", "(IZ)Z");
            g_NestedScrollParent.pre = env->GetMethodID(vc, "nsPreScroll", "(IIZ)[I");
            g_NestedScrollParent.scroll = env->GetMethodID(vc, "nsScroll", "(IIIIZ)[I");
            g_NestedScrollParent.preFling = env->GetMethodID(vc, "nsPreFling", "(FF)Z");
            g_NestedScrollParent.fling = env->GetMethodID(vc, "nsFling", "(FFZ)Z");
            g_NestedScrollParent.stop = env->GetMethodID(vc, "nsStop", "()V");
            env->DeleteLocalRef(vc);
        }
        kiln::HostServices services{ g_Host->text.get(), &PostFrame, nullptr };
        services.nestedScrollParent = &g_NestedScrollParent;
        g_Host->app = std::make_unique<kiln::App>(services);
        g_Host->app->SetDensity(density, fontScale);
        if (g_PendingConfiguration) g_Host->app->SetConfiguration(*g_PendingConfiguration);
        g_Host->app->Set24HourFormat(g_Pending24Hour);
        g_Host->handle.impl = g_Host->app.get();
        env->GetJavaVM(&g_Host->vm);
        g_Host->view = env->NewGlobalRef(view);
        jclass viewClass = env->GetObjectClass(view);
        g_Host->requestFocus = env->GetMethodID(viewClass, "requestOwnerFocus", "()Z");
        {
            // ui::ReportDrawn*: the activity's reportFullyDrawn.
            static jmethodID reportDrawn = env->GetMethodID(viewClass, "reportFullyDrawnFromNative", "()V");
            kiln::ui::SetReportFullyDrawnHost([] { if (g_Host && g_Host->view) MainEnv()->CallVoidMethod(g_Host->view, reportDrawn); });
        }
        env->DeleteLocalRef(viewClass);
        {
            auto main = std::make_unique<Win>();
            main->view = g_Host->view;
            main->owner = &g_Host->app->GetOwner();
            g_Wins[0] = std::move(main);
            InstallOwnerHosts(env, g_Wins[0].get());
        }

        // Posted work and timers wake the main looper (AndroidUiDispatcher's Handler half).
        g_Host->eventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        g_Host->timerFd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
        ALooper* looper = ALooper_forThread();
        ALooper_addFd(looper, g_Host->eventFd, ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, &OnLooperWake, nullptr);
        ALooper_addFd(looper, g_Host->timerFd, ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, &OnLooperWake, nullptr);
        g_Host->app->Dispatcher().wake = [] { Wake(); };
        g_Host->app->Dispatcher().SetRemoteWake([] { Wake(); });   // an eventfd write: any thread

        if (saved) {
            std::vector<std::uint8_t> bytes(std::size_t(env->GetArrayLength(saved)));
            env->GetByteArrayRegion(saved, 0, jsize(bytes.size()), reinterpret_cast<jbyte*>(bytes.data()));
            g_Host->app->RestoreState(bytes);
        }
        {
            // LocalBringIntoViewSpec's platform default: a TV (FEATURE_LEANBACK) pivots.
            jclass vc = env->GetObjectClass(view);
            jmethodID isTv = env->GetMethodID(vc, "isTelevision", "()Z");
            env->DeleteLocalRef(vc);
            g_Host->app->SetTelevision(isTv && env->CallBooleanMethod(view, isTv));
            jclass vc2 = env->GetObjectClass(view);
            jmethodID maxRate = env->GetMethodID(vc2, "maxRefreshRate", "()F");
            env->DeleteLocalRef(vc2);
            if (maxRate) g_Host->maxRefreshRate = env->CallFloatMethod(view, maxRate);
        }
        {
            char v[PROP_VALUE_MAX] = {};
            g_FrameStats.enabled = __system_property_get("debug.kiln.frametimes", v) > 0 && v[0] == '1';
            // `setprop debug.kiln.noretain 1`: every frame re-runs every draw (A/B against retention).
            char r[PROP_VALUE_MAX] = {};
            kiln::ui::Owner::SetDrawRetention(!(__system_property_get("debug.kiln.noretain", r) > 0 && r[0] == '1'));
        }
        kiln_pool_begin();
        kiln_main(&g_Host->handle);
        kiln_pool_end();
    }

    void SetVisible(JNIEnv*, jclass, jboolean visible) {
        if (!g_Host) return;
        g_Host->visible = visible;
        if (visible && g_Host->app->FramePending()) {
            g_Host->callbackPosted = false;
            PostFrame(nullptr);
        }
    }

    void LifecycleEvent(JNIEnv*, jclass, jint event) {
        if (!g_Host || !g_Host->app || event < 0 || event > int(kiln::lifecycle::Event::OnDestroy)) return;
        g_Host->app->HandleLifecycleEvent(kiln::lifecycle::Event(event));
        // A stopped app may be ended without its device being destroyed: write the pipeline
        // cache (pipelines built since launch, external surfaces' among them) now.
        if (kiln::lifecycle::Event(event) == kiln::lifecycle::Event::OnStop) g_Host->app->SavePipelineCache();
    }

    void SetCacheDir(JNIEnv* env, jclass, jstring dir) {
        if (!g_Host || !g_Host->app || !dir) return;
        const char* chars = env->GetStringUTFChars(dir, nullptr);
        g_Host->app->SetPipelineCachePath(std::string(chars) + "/kiln-pipelines.bin");
        g_Host->app->PrepareDevice();
        env->ReleaseStringUTFChars(dir, chars);
    }

    // ComponentCallbacks2.onTrimMemory.
    void TrimMemory(JNIEnv*, jclass, jint level) {
        if (g_Host) {
            const std::size_t freed = g_Host->app->TrimMemory(level);
            __android_log_print(ANDROID_LOG_DEBUG, "kiln", "trim memory %d: %zu KB of GPU caches freed", int(level), freed / 1024);
        }
        // Then the app's own listeners (addOnTrimMemoryListener).
        kiln::ui::DispatchTrimMemory(level);
    }

    void MultiWindowModeChanged(JNIEnv*, jclass, jboolean on) {
        kiln::ui::SetInMultiWindowMode(on);
        if (g_Host && g_Host->app) g_Host->app->RequestFrame();
    }

    void PictureInPictureUiStateChanged(JNIEnv*, jclass, jboolean stashed, jboolean transitioning) {
        kiln::ui::SetPictureInPictureUiState({ .stashed = bool(stashed), .transitioningToPip = bool(transitioning) });
        if (g_Host && g_Host->app) g_Host->app->RequestFrame();
    }

    // KilnWindowLayout: the window's folds (androidx.window extensions).
    void SetDisplayFolds(JNIEnv* env, jclass, jint win, jintArray data) {
        WinScope ws(win);
        if (!ws || !g_Host) return;
        std::vector<jint> v(std::size_t(env->GetArrayLength(data)));
        env->GetIntArrayRegion(data, 0, jsize(v.size()), v.data());
        std::vector<kiln::ui::OwnerMediaScope::DisplayFold> folds;
        for (std::size_t i = 0; i + 6 <= v.size(); i += 6)
            folds.push_back({ { float(v[i]), float(v[i + 1]), float(v[i + 2]), float(v[i + 3]) }, v[i + 4] != 0, v[i + 5] != 0 });
        kiln::ui::MediaScopeOf(CurOwner()).SetDisplayFolds(std::move(folds));
        g_Host->app->RequestFrame();
    }

    // KilnActivity's splash screen: kept until the first frame is on screen, and while the app
    // asks (ui::KeepSplashScreenOnScreen).
    jboolean KeepSplashScreen(JNIEnv*, jclass, jlong elapsedMillis) {
        if (!g_Host || !g_Host->app) return JNI_FALSE;
        if (kiln::ui::SplashScreenKeptOnScreen()) return JNI_TRUE;
        // The first frame: waited for at most 2 s (a device that cannot draw still shows the app).
        // Letting the window draw itself meanwhile shows it 10 ms sooner, but Android draws it again once
        // kiln's surface is ready, and keeps a second buffer the size of the screen for it: 13 MB.
        return !g_Host->app->Presented(nullptr) && elapsedMillis < 2000 ? JNI_TRUE : JNI_FALSE;
    }

    void SetHighContrastText(JNIEnv*, jclass, jboolean enabled, jboolean background) {
        if (g_Host && g_Host->app) g_Host->app->SetHighContrastText(enabled, background);
    }

    // A picture-in-picture action's PendingIntent came back (KilnPip's receiver, main thread).
    void PictureInPictureActionClicked(JNIEnv* env, jclass, jstring id) {
        const char* chars = env->GetStringUTFChars(id, nullptr);
        const std::string s = chars ? chars : "";
        if (chars) env->ReleaseStringUTFChars(id, chars);
        kiln::ui::PictureInPictureActionClicked(s);
        if (g_Host && g_Host->app) g_Host->app->RequestFrame();
    }

    void PictureInPictureModeChanged(JNIEnv*, jclass, jboolean inPip) {
        kiln::ui::SetInPictureInPictureMode(inPip);
        if (g_Host && g_Host->app) g_Host->app->RequestFrame();
    }

    // ui::PictureInPicture through KilnPip, on the main window's view.
    void InstallPictureInPicture(JNIEnv* env) {
        const auto found = kiln::jvm::FindClass("dev/kiln/KilnPip");
        jclass c = found.get();
        static jclass pip = static_cast<jclass>(env->NewGlobalRef(c));
        static jmethodID apply = env->GetStaticMethodID(
            pip, "apply",
            "(Landroid/view/View;ZII[IZZLjava/lang/String;Ljava/lang/String;II[I[Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;[Z[ZLjava/lang/String;Ljava/lang/String;)Z");
        static jmethodID setOrientation = env->GetStaticMethodID(pip, "setRequestedOrientation", "(Landroid/view/View;I)V");
        static jmethodID orientation = env->GetStaticMethodID(pip, "requestedOrientation", "(Landroid/view/View;)I");
        kiln::ui::PictureInPictureHost host;
        host.apply = [](const kiln::ui::PictureInPictureParams& p, bool enter) -> bool {
            if (!g_Host || !g_Host->view) return false;
            JNIEnv* e = MainEnv();
            jintArray hint = nullptr;
            if (p.sourceRectHint) {
                const jint r[4] = { jint(p.sourceRectHint->left), jint(p.sourceRectHint->top), jint(p.sourceRectHint->right), jint(p.sourceRectHint->bottom) };
                hint = e->NewIntArray(4);
                e->SetIntArrayRegion(hint, 0, 4, r);
            }
            jstring title = e->NewStringUTF(p.title.c_str()), subtitle = e->NewStringUTF(p.subtitle.c_str());
            // The actions as parallel arrays: the menu's (0), the overlay's (1), the close action (2).
            std::vector<std::pair<int, const kiln::ui::PictureInPictureAction*>> all;
            for (const auto& a : p.actions) all.emplace_back(0, &a);
            for (const auto& a : p.overlayActions) all.emplace_back(1, &a);
            if (p.closeAction) all.emplace_back(2, &*p.closeAction);
            const jsize n = jsize(all.size());
            jclass stringClass = e->FindClass("java/lang/String");
            jintArray kinds = e->NewIntArray(n);
            jbooleanArray enabled = e->NewBooleanArray(n), showIcon = e->NewBooleanArray(n);
            jobjectArray ids = e->NewObjectArray(n, stringClass, nullptr), titles = e->NewObjectArray(n, stringClass, nullptr),
                         descriptions = e->NewObjectArray(n, stringClass, nullptr), icons = e->NewObjectArray(n, stringClass, nullptr);
            const auto put = [e](jobjectArray array, jsize i, const std::string& v) {
                jstring js = e->NewStringUTF(v.c_str());
                e->SetObjectArrayElement(array, i, js);
                e->DeleteLocalRef(js);
            };
            for (jsize i = 0; i < n; ++i) {
                const auto& [kind, a] = all[std::size_t(i)];
                const jint k = kind;
                const jboolean en = a->enabled, show = a->showIcon;
                e->SetIntArrayRegion(kinds, i, 1, &k);
                e->SetBooleanArrayRegion(enabled, i, 1, &en);
                e->SetBooleanArrayRegion(showIcon, i, 1, &show);
                put(ids, i, a->id);
                put(titles, i, a->title);
                put(descriptions, i, a->contentDescription);
                put(icons, i, a->icon);
            }
            jstring primary = p.primaryAction ? e->NewStringUTF(p.primaryAction->c_str()) : nullptr;
            jstring primaryOverlay = p.primaryOverlayAction ? e->NewStringUTF(p.primaryOverlayAction->c_str()) : nullptr;
            const bool ok = e->CallStaticBooleanMethod(pip, apply, g_Host->view, jboolean(enter), jint(p.aspectWidth), jint(p.aspectHeight), hint,
                                                       jboolean(p.autoEnter), jboolean(p.seamlessResize), title, subtitle, jint(p.expandedAspectWidth),
                                                       jint(p.expandedAspectHeight), kinds, ids, titles, descriptions, icons, enabled, showIcon, primary,
                                                       primaryOverlay);
            if (e->ExceptionCheck()) e->ExceptionClear();
            if (hint) e->DeleteLocalRef(hint);
            for (jobject o : { jobject(title), jobject(subtitle), jobject(stringClass), jobject(kinds), jobject(enabled), jobject(showIcon), jobject(ids),
                               jobject(titles), jobject(descriptions), jobject(icons), jobject(primary), jobject(primaryOverlay) })
                if (o) e->DeleteLocalRef(o);
            return ok;
        };
        host.setOrientation = [](int o) {
            if (!g_Host || !g_Host->view) return;
            JNIEnv* e = MainEnv();
            e->CallStaticVoidMethod(pip, setOrientation, g_Host->view, jint(o));
            if (e->ExceptionCheck()) e->ExceptionClear();
        };
        host.orientation = []() -> int {
            if (!g_Host || !g_Host->view) return -1;
            JNIEnv* e = MainEnv();
            const int o = e->CallStaticIntMethod(pip, orientation, g_Host->view);
            if (e->ExceptionCheck()) { e->ExceptionClear(); return -1; }
            return o;
        };
        kiln::ui::SetPictureInPictureHost(std::move(host));
    }

    void FontsChanged(JNIEnv*, jclass) {
        if (!g_Host) return;
        g_Host->app->GetOwner().OnFontsChanged();
        g_Host->app->RequestFrame();
    }

    void TextToolbarItem(JNIEnv*, jclass, jint win, jint item) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host || item < 0) return;
        CurOwner().OnTextToolbarItem(std::size_t(item));
        g_Host->app->RequestFrame();
    }

    void ClassifierResult(JNIEnv* env, jclass, jint request, jboolean hasRange, jint start, jint end, jint handle, jobjectArray actions,
                          jboolean legacy) {
        auto& map = PendingClassifier::Map();
        auto it = map.find(request);
        if (it == map.end()) return;
        auto fn = std::move(it->second);
        map.erase(it);
        ClassifierReply r;
        r.hasRange = hasRange;
        r.start = start;
        r.end = end;
        if (handle != 0) {
            kiln::ui::TextClassificationInfo info;
            info.handle = handle;
            if (actions) for (auto& a : StringsFromJava(env, actions)) info.actions.push_back(a.value_or(""));
            info.legacyAssistItem = legacy;
            r.info = std::move(info);
        }
        if (!g_Host) return;
        fn(r);
        g_Host->app->RequestFrame();
    }

    void SpellCheckResult(JNIEnv* env, jclass, jint request, jintArray ranges, jobjectArray suggestions) {
        auto& map = PendingSpellCheck::Map();
        auto it = map.find(request);
        if (it == map.end()) return;
        auto fn = std::move(it->second);
        map.erase(it);
        std::vector<kiln::ui::SpellCheckSpan> spans;
        const jsize n = ranges ? env->GetArrayLength(ranges) : 0;
        std::vector<jint> r(static_cast<std::size_t>(n));
        if (n > 0) env->GetIntArrayRegion(ranges, 0, n, r.data());
        const jsize words = suggestions ? env->GetArrayLength(suggestions) : 0;
        jsize next = 0;
        for (std::size_t i = 0; i + 2 < r.size(); i += 3) {
            kiln::ui::SpellCheckSpan span{ r[i], r[i + 1], {} };
            for (jint k = 0; k < r[i + 2] && next < words; ++k, ++next) {
                auto s = static_cast<jstring>(env->GetObjectArrayElement(suggestions, next));
                if (s) { span.suggestions.push_back(FromJava(env, s)); env->DeleteLocalRef(s); }
            }
            spans.push_back(std::move(span));
        }
        if (!g_Host) return;
        fn(std::move(spans));
        g_Host->app->RequestFrame();
    }

    void TextToolbarDestroyed(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        CurOwner().OnTextToolbarDestroyed();
    }

    // Configuration as KilnView.pushConfiguration packs it; also before create, so the first
    // composition sees the right locales and night mode.
    void SetConfiguration(JNIEnv* env, jclass, jintArray values, jfloat fontScale, jobjectArray locales, jintArray palette, jintArray roles) {
        kiln::ui::Configuration c;
        jint v[16]{};
        env->GetIntArrayRegion(values, 0, std::min<jsize>(16, env->GetArrayLength(values)), v);
        c.fontScale = fontScale;
        c.densityDpi = v[0]; c.fontWeightAdjustment = v[1]; c.uiMode = v[2];
        c.screenWidthDp = v[3]; c.screenHeightDp = v[4]; c.smallestScreenWidthDp = v[5];
        c.orientation = v[6]; c.screenLayout = v[7]; c.touchscreen = v[8]; c.keyboard = v[9];
        c.keyboardHidden = v[10]; c.hardKeyboardHidden = v[11]; c.navigation = v[12];
        c.navigationHidden = v[13]; c.colorMode = v[14]; c.displayRotation = v[15];
        for (auto& l : StringsFromJava(env, locales)) if (l && !l->empty()) c.locales.push_back(*l);
        if (!c.locales.empty()) kiln::ui::SetPlatformLocaleList(c.locales);
        auto colors = [env](jintArray a, std::vector<std::uint32_t>& out) {
            if (!a) return;
            out.resize(std::size_t(env->GetArrayLength(a)));
            if (!out.empty()) env->GetIntArrayRegion(a, 0, jsize(out.size()), reinterpret_cast<jint*>(out.data()));
        };
        colors(palette, c.systemPalette);
        colors(roles, c.systemRoles);
        g_PendingConfiguration = c;
        if (g_Host) g_Host->app->SetConfiguration(std::move(c));
    }

    void Set24HourFormat(JNIEnv*, jclass, jboolean is24) {
        g_Pending24Hour = is24;
        if (g_Host) g_Host->app->Set24HourFormat(is24);
    }

    // The window's FLAG_SECURE as the host found it (set by the activity or the app).
    void FlagSecureChanged(JNIEnv*, jclass, jboolean secure) {
        if (g_Host) g_Host->app->GetOwner().SetFlagSecure(secure);
    }

    void SetFontWeightAdjustment(JNIEnv*, jclass, jint adjustment) {
        if (!g_Host) return;
        g_Host->app->SetFontWeightAdjustment(adjustment);
    }

    void SetAccessibilityServices(JNIEnv*, jclass, jboolean enabled, jboolean touch, jboolean switchAccess, jboolean voice) {
        if (!g_Host) return;
        g_Host->app->GetOwner().SetAccessibilityServices({ bool(enabled), bool(touch), bool(switchAccess), bool(voice) });
        g_Host->app->RequestFrame();
    }

    void SetPasswordVisibility(JNIEnv*, jclass, jint bits) {
        if (!g_Host) return;
        g_Host->app->GetOwner().SetPasswordVisibility(bits);
        g_Host->app->RequestFrame();
    }

    void UpdateInputDevice(JNIEnv*, jclass, jint win, jint id, jboolean isVirtual, jint sources, jint keyboardType) {
        WinScope ws(win);
        if (!ws || !g_Host->app) return;
        CurOwner().Devices().Update({ int(id), bool(isVirtual), std::uint32_t(sources), int(keyboardType) });
        g_Host->app->RequestFrame();
    }

    void ClearInputDevices(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws || !g_Host->app) return;
        CurOwner().Devices().Clear();
        g_Host->app->RequestFrame();
    }

    void SetAnimationScale(JNIEnv*, jclass, jfloat scale) {
        if (!g_Host) return;
        g_Host->app->SetAnimationScale(scale);
    }

    void SetLayoutDirection(JNIEnv*, jclass, jboolean rtl) {
        if (!g_Host) return;
        g_Host->app->SetLayoutDirection(rtl ? kiln::ui::LayoutDirection::Rtl : kiln::ui::LayoutDirection::Ltr);
    }

    void SetDensity(JNIEnv*, jclass, jfloat density, jfloat fontScale) {
        if (!g_Host) return;
        g_Host->app->SetDensity(density, fontScale);
        g_Host->app->RequestFrame();
    }

    // MotionEvent -> RawPointerEvent (MotionEventAdapter, spec 02 req. 9). Positions arrive in
    // view pixels, which are surface pixels here (the SurfaceView fills the KilnView).
    void TouchEvent(JNIEnv* env, jclass, jint win, jint action, jint actionIndex, jlong eventTime, jintArray ids,
                    jfloatArray xy, jintArray tools, jint buttons, jint metaState, jint classification, jfloat hscroll, jfloat vscroll,
                    jlongArray historyTimes, jfloatArray historyXy, jfloatArray pan, jint source, jfloatArray pressures, jfloat screenX, jfloat screenY) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        enum { DOWN = 0, UP = 1, MOVE = 2, CANCEL = 3, POINTER_DOWN = 5, POINTER_UP = 6, HOVER_MOVE = 7,
               SCROLL = 8, HOVER_ENTER = 9, HOVER_EXIT = 10 };
        kiln::ui::RawPointerEvent ev;
        ev.uptimeMillis = eventTime;
        ev.buttons = std::uint32_t(buttons);
        ev.metaState = std::uint32_t(metaState);
        ev.classification = classification;
        ev.cancel = action == CANCEL;
        ev.windowOriginOnScreen = { screenX, screenY };
        // InputDevice.SOURCE_MOUSE / SOURCE_TOUCHPAD: a cursor-based device.
        ev.fromCursorDevice = (source & 0x2002) == 0x2002 || (source & 0x100008) == 0x100008;
        const jsize n = env->GetArrayLength(ids);
        jint* id = env->GetIntArrayElements(ids, nullptr);
        jfloat* p = env->GetFloatArrayElements(xy, nullptr);
        jint* tool = env->GetIntArrayElements(tools, nullptr);
        jfloat* pressure = pressures ? env->GetFloatArrayElements(pressures, nullptr) : nullptr;
        for (jsize i = 0; i < n; ++i) {
            kiln::ui::RawPointer rp;
            rp.id = id[i];
            rp.position = { p[2 * i], p[2 * i + 1] };
            if (pressure) rp.pressure = pressure[i];
            // TOOL_TYPE_FINGER 1, STYLUS 2, MOUSE 3, ERASER 4
            rp.type = tool[i] == 1 ? kiln::ui::PointerType::Touch : tool[i] == 2 ? kiln::ui::PointerType::Stylus
                    : tool[i] == 3 ? kiln::ui::PointerType::Mouse : tool[i] == 4 ? kiln::ui::PointerType::Eraser
                                   : kiln::ui::PointerType::Unknown;
            const bool lifting = (action == UP || action == POINTER_UP) && i == actionIndex;
            const bool hover = action == HOVER_MOVE || action == HOVER_ENTER || action == HOVER_EXIT || action == SCROLL;
            // A wheel scroll with a button held is a drag in progress (MotionEventAdapter).
            rp.down = !lifting && (!hover || (action == SCROLL && buttons != 0)) && action != CANCEL;
            // Compose flips the scroll axes: positive AXIS_VSCROLL scrolls content up (-y).
            if (action == SCROLL) rp.scrollDelta = { -hscroll, -vscroll };
            ev.pointers.push_back(rp);
        }
        // History: times[h], xy[(h * n + i) * 2] for pointer i.
        if (historyTimes) {
            const jsize hn = env->GetArrayLength(historyTimes);
            jlong* ht = env->GetLongArrayElements(historyTimes, nullptr);
            jfloat* hx = env->GetFloatArrayElements(historyXy, nullptr);
            for (jsize h = 0; h < hn; ++h)
                for (jsize i = 0; i < n; ++i)
                    ev.pointers[std::size_t(i)].historical.push_back({ std::int64_t(ht[h]), { hx[(h * n + i) * 2], hx[(h * n + i) * 2 + 1] } });
            env->ReleaseLongArrayElements(historyTimes, ht, JNI_ABORT);
            env->ReleaseFloatArrayElements(historyXy, hx, JNI_ABORT);
        }
        if (pressure) env->ReleaseFloatArrayElements(pressures, pressure, JNI_ABORT);
        env->ReleaseIntArrayElements(ids, id, JNI_ABORT);
        env->ReleaseFloatArrayElements(xy, p, JNI_ABORT);
        env->ReleaseIntArrayElements(tools, tool, JNI_ABORT);
        // Trackpad swipes and pinches (Android 14+) become one unpressed pointer at the cursor.
        static kiln::ui::TrackpadGestureTracker trackpad;
        if (pan) {
            const jsize pn = env->GetArrayLength(pan);
            jfloat* pv = env->GetFloatArrayElements(pan, nullptr);
            trackpad.Process(ev, action, classification, pv, int(pn));
            env->ReleaseFloatArrayElements(pan, pv, JNI_ABORT);
        } else {
            trackpad.Process(ev, action, classification, nullptr, 0);
        }
        if (auto* aw = CurAppWin()) g_Host->app->ProcessPointer(aw, ev);
        else g_Host->app->ProcessPointer(ev);
        ArmTimer();
    }

    jboolean KeyEvent(JNIEnv*, jclass, jint win, jint action, jint keyCode, jint metaState, jint unicode, jint repeat, jlong time, jint source) {
        WinScope ws(win);
        if (!ws) return false;
        if (!g_Host) return {};
        kiln::ui::KeyEvent e;
        e.keyCode = keyCode;
        e.type = action == 0 ? kiln::ui::KeyEventType::KeyDown : action == 1 ? kiln::ui::KeyEventType::KeyUp
                                                                           : kiln::ui::KeyEventType::Unknown;
        e.metaState = std::uint32_t(metaState);
        e.unicode = std::uint32_t(unicode);
        e.repeatCount = repeat;
        e.uptimeMillis = time;
        e.fromSoftKeyboard = source & 1;
        e.fromHardwareSource = source & 2;
        e.fromKeyboardSource = source & 4;
        const bool handled = CurAppWin() ? g_Host->app->ProcessKey(CurAppWin(), e) : g_Host->app->ProcessKey(e);
        ArmTimer();
        return handled;
    }

    jboolean KeyEventPreIme(JNIEnv*, jclass, jint win, jint action, jint keyCode, jint metaState, jint unicode, jint repeat, jlong time, jint source) {
        WinScope ws(win);
        if (!ws) return false;
        if (!g_Host) return {};
        kiln::ui::KeyEvent e;
        e.keyCode = keyCode;
        e.type = action == 0 ? kiln::ui::KeyEventType::KeyDown : action == 1 ? kiln::ui::KeyEventType::KeyUp
                                                                           : kiln::ui::KeyEventType::Unknown;
        e.metaState = std::uint32_t(metaState);
        e.unicode = std::uint32_t(unicode);
        e.repeatCount = repeat;
        e.uptimeMillis = time;
        e.fromSoftKeyboard = source & 1;
        e.fromHardwareSource = source & 2;
        e.fromKeyboardSource = source & 4;
        const bool handled = CurAppWin() ? g_Host->app->ProcessKeyPreIme(CurAppWin(), e) : g_Host->app->ProcessKeyPreIme(e);
        ArmTimer();
        return handled;
    }

    // AndroidComposeView.handleRotaryEvent: pixels already scaled by the view configuration.
    jboolean Rotary(JNIEnv*, jclass, jint win, jfloat vertical, jfloat horizontal, jlong time, jint deviceId) {
        WinScope ws(win);
        if (!ws) return false;
        if (!g_Host) return {};
        const bool handled = g_Host->app->ProcessRotary({ vertical, horizontal, time, deviceId }, CurAppWin());
        ArmTimer();
        return handled;
    }

    // Touch-navigation pads (AndroidComposeView.dispatchGenericMotionEvent): the MotionEvent's
    // pointers, pressures and batched samples, plus the pad's primary axis (0 none, 1 x, 2 y).
    jboolean IndirectPointer(JNIEnv* env, jclass, jint win, jint action, jint actionIndex, jlong eventTime, jintArray ids,
                             jfloatArray xy, jfloatArray pressures, jlongArray historyTimes, jfloatArray historyXy, jint axis) {
        WinScope ws(win);
        if (!ws) return false;
        if (!g_Host) return {};
        using kiln::ui::RawIndirectPointerEvent;
        using A = RawIndirectPointerEvent::Action;
        RawIndirectPointerEvent ev;
        // MotionEvent ACTION_DOWN 0, UP 1, MOVE 2, CANCEL 3, POINTER_DOWN 5, POINTER_UP 6
        switch (action) {
            case 0: ev.action = A::Down; break;
            case 1: ev.action = A::Up; break;
            case 2: ev.action = A::Move; break;
            case 3: ev.action = A::Cancel; break;
            case 5: ev.action = A::PointerDown; break;
            case 6: ev.action = A::PointerUp; break;
            default: ev.action = A::Other; break;
        }
        ev.actionIndex = actionIndex;
        ev.uptimeMillis = eventTime;
        ev.axis = kiln::ui::IndirectPointerEventPrimaryDirectionalMotionAxis(axis);
        const jsize n = env->GetArrayLength(ids);
        jint* id = env->GetIntArrayElements(ids, nullptr);
        jfloat* p = env->GetFloatArrayElements(xy, nullptr);
        jfloat* pr = env->GetFloatArrayElements(pressures, nullptr);
        for (jsize i = 0; i < n; ++i)
            ev.pointers.push_back({ id[i], { p[2 * i], p[2 * i + 1] }, pr[i], {} });
        if (historyTimes) {
            const jsize hn = env->GetArrayLength(historyTimes);
            jlong* ht = env->GetLongArrayElements(historyTimes, nullptr);
            jfloat* hx = env->GetFloatArrayElements(historyXy, nullptr);
            for (jsize h = 0; h < hn; ++h)
                for (jsize i = 0; i < n; ++i)
                    ev.pointers[std::size_t(i)].historical.push_back({ std::int64_t(ht[h]), { hx[(h * n + i) * 2], hx[(h * n + i) * 2 + 1] }, {} });
            env->ReleaseLongArrayElements(historyTimes, ht, JNI_ABORT);
            env->ReleaseFloatArrayElements(historyXy, hx, JNI_ABORT);
        }
        env->ReleaseIntArrayElements(ids, id, JNI_ABORT);
        env->ReleaseFloatArrayElements(xy, p, JNI_ABORT);
        env->ReleaseFloatArrayElements(pressures, pr, JNI_ABORT);
        const bool consumed = g_Host->app->ProcessIndirectPointer(ev, CurAppWin());
        ArmTimer();
        return consumed;
    }

    // View focus integration (AndroidComposeView getFocusedRect / focusSearch / requestFocus).
    jfloatArray FocusedRect(JNIEnv* env, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return nullptr;
        if (!g_Host) return nullptr;
        const auto r = g_Host->app->FocusedRect(CurAppWin());
        if (!r) return nullptr;
        jfloatArray out = env->NewFloatArray(4);
        const jfloat v[4] = { r->left, r->top, r->right, r->bottom };
        env->SetFloatArrayRegion(out, 0, 4, v);
        return out;
    }

    jboolean HasFocusableContent(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return false;
        return g_Host && g_Host->app->HasFocusableContent(CurAppWin());
    }

    // [result (-1 cancelled, 0 none, 1 found), left, top, right, bottom of the target]
    jfloatArray FocusSearch(JNIEnv* env, jclass, jint win, jint direction, jfloat l, jfloat t, jfloat r, jfloat b) {
        WinScope ws(win);
        if (!ws) return nullptr;
        jfloat v[5] = { 0, 0, 0, 0, 0 };
        if (g_Host) {
            kiln::ui::Rect target{};
            v[0] = jfloat(g_Host->app->HostFocusSearch(direction, { l, t, r, b }, target));
            v[1] = target.left; v[2] = target.top; v[3] = target.right; v[4] = target.bottom;
        }
        jfloatArray out = env->NewFloatArray(5);
        env->SetFloatArrayRegion(out, 0, 5, v);
        return out;
    }

    jboolean IsBetterFocusCandidate(JNIEnv* env, jclass, jint direction, jfloatArray proposed, jfloatArray current, jfloatArray focused) {
        if (!g_Host) return {};
        auto rect = [&](jfloatArray a) {
            jfloat v[4];
            env->GetFloatArrayRegion(a, 0, 4, v);
            return kiln::ui::Rect{ v[0], v[1], v[2], v[3] };
        };
        return g_Host->app->IsBetterFocusCandidate(direction, rect(proposed), rect(current), rect(focused));
    }

    jboolean HostRequestFocus(JNIEnv*, jclass, jint win, jint direction, jboolean hasRect, jfloat l, jfloat t, jfloat r, jfloat b,
                              jboolean hostHasFocus) {
        WinScope ws(win);
        if (!ws) return false;
        if (!g_Host) return {};
        const kiln::ui::Rect prev{ l, t, r, b };
        const bool done = g_Host->app->HostRequestFocus(direction, hasRect ? &prev : nullptr, hostHasFocus, CurAppWin());
        ArmTimer();
        return done;
    }

    void IndirectFling(JNIEnv*, jclass, jint win, jboolean next) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        g_Host->app->MoveFocusFromIndirectFling(next, CurAppWin());
        ArmTimer();
    }

    void SetWindowInsets(JNIEnv* env, jclass, jint win, jintArray data) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        const jsize n = env->GetArrayLength(data);
        std::vector<jint> v(static_cast<std::size_t>(n));
        env->GetIntArrayRegion(data, 0, n, v.data());
        auto& h = CurOwner().Insets();
        constexpr std::size_t kTypes = std::size_t(kiln::ui::InsetsType::Count);
        if (v.size() < kTypes * 9 + 1) return;
        for (std::size_t i = 0; i < kTypes; ++i) {
            const jint* p = v.data() + i * 9;
            const auto type = kiln::ui::InsetsType(i);
            h.Set(type, { p[0], p[1], p[2], p[3] });
            h.SetIgnoringVisibility(type, { p[4], p[5], p[6], p[7] });
            h.SetVisible(type, p[8] != 0);
        }
        std::vector<kiln::ui::InsetsRect> cutouts;
        const std::size_t count = std::size_t(v[kTypes * 9]);
        for (std::size_t i = 0; i < count && kTypes * 9 + 1 + i * 4 + 3 < v.size(); ++i) {
            const jint* p = v.data() + kTypes * 9 + 1 + i * 4;
            cutouts.push_back({ p[0], p[1], p[2], p[3] });
        }
        h.SetCutoutRects(std::move(cutouts));
        h.SetHasInsets(true);
        g_Host->app->RequestFrame();
    }
    void InsetsControlReady(JNIEnv* env, jclass, jint win, jintArray data) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host || env->GetArrayLength(data) < 12) return;
        jint v[12];
        env->GetIntArrayRegion(data, 0, 12, v);
        CurOwner().Insets().OnControlReady({ v[0], v[1], v[2], v[3] }, { v[4], v[5], v[6], v[7] }, { v[8], v[9], v[10], v[11] });
        g_Host->app->RequestFrame();
    }
    void InsetsControlEnded(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        CurOwner().Insets().OnControlEnded();
        g_Host->app->RequestFrame();
    }
    void SetInsetsAnimation(JNIEnv* env, jclass, jint win, jint type, jboolean running, jintArray bounds, jfloat fraction, jfloat alpha, jlong duration) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host || type < 0 || type >= jint(kiln::ui::InsetsType::Count)) return;
        auto& h = CurOwner().Insets();
        const auto t = kiln::ui::InsetsType(type);
        if (!running) { h.SetAnimation(t, std::nullopt); g_Host->app->RequestFrame(); return; }
        kiln::ui::InsetsAnimation a = h.Animation(t).value_or(kiln::ui::InsetsAnimation{});
        if (bounds && env->GetArrayLength(bounds) >= 8) {
            jint b[8];
            env->GetIntArrayRegion(bounds, 0, 8, b);
            a.source = { b[0], b[1], b[2], b[3] };
            a.target = { b[4], b[5], b[6], b[7] };
        }
        a.fraction = fraction;
        a.alpha = alpha;
        a.durationMillis = duration;
        h.SetAnimation(t, a);
        g_Host->app->RequestFrame();
    }

    void HostFocusChanged(JNIEnv*, jclass, jint win, jboolean focused) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        CurOwner().OnHostFocusChanged(focused);
    }

    void SetShadowLight(JNIEnv*, jclass, jint win, jfloat x, jfloat y, jfloat z, jfloat radius, jfloat ambientAlpha, jfloat spotAlpha) {
        WinScope ws(win);
        if (!ws) return;
        kiln::gfx::ShadowLight l;
        l.x = x; l.y = y; l.z = z; l.radius = radius;
        // android_view_ThreadedRenderer_setLightAlpha
        l.ambientAlpha = std::uint8_t(255 * ambientAlpha);
        l.spotAlpha = std::uint8_t(255 * spotAlpha);
        CurOwner().SetShadowLight(l);
        if (g_Host) g_Host->app->RequestFrame();
    }

    void WindowFocusChanged(JNIEnv*, jclass, jint win, jboolean focused) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        CurOwner().SetWindowFocused(focused);
    }

    // --- text input --------------------------------------------------------------------------

    // EditorInfo.update(imeOptions) (TextInputServiceAndroid:528-682).
    void MapEditorInfo(const kiln::ui::ImeOptions& o, int& inputType, int& imeOptions) {
        // EditorInfo.update (Compose's EditorInfo.android.kt).
        using A = kiln::ui::ImeAction;
        switch (o.imeAction) {
            case A::Default: imeOptions = o.singleLine ? 6 : 0; break;   // DONE / UNSPECIFIED
            case A::None: imeOptions = 1; break;
            case A::Go: imeOptions = 2; break;
            case A::Search: imeOptions = 3; break;
            case A::Send: imeOptions = 4; break;
            case A::Next: imeOptions = 5; break;
            case A::Done: imeOptions = 6; break;
            case A::Previous: imeOptions = 7; break;
        }
        using K = kiln::ui::KeyboardType;
        constexpr int TEXT = 1, NUMBER = 2, PHONE = 3, DATETIME = 4;
        constexpr int NUMBER_SIGNED = 0x1000, NUMBER_DECIMAL = 0x2000, NUMBER_PASSWORD = 0x10;
        switch (o.keyboardType) {
            case K::Text: inputType = TEXT; break;
            case K::Ascii: inputType = TEXT; imeOptions |= int(0x80000000u); break;   // IME_FLAG_FORCE_ASCII
            case K::Number: inputType = NUMBER; break;
            case K::Phone: inputType = PHONE; break;
            case K::Uri: inputType = TEXT | 0x10; break;
            case K::Email: inputType = TEXT | 0x20; break;
            case K::Password: inputType = TEXT | 0x80; break;
            case K::NumberPassword: inputType = NUMBER | NUMBER_PASSWORD; break;
            case K::Decimal: inputType = NUMBER | NUMBER_DECIMAL; break;
            case K::PasswordVisible: inputType = TEXT | 0x90; break;
            case K::PostalAddress: inputType = TEXT | 0x70; break;
            case K::PersonName: inputType = TEXT | 0x60; break;
            case K::EmailSubject: inputType = TEXT | 0x30; break;
            case K::ShortMessage: inputType = TEXT | 0x40; break;
            case K::LongMessage: inputType = TEXT | 0x50; break;
            case K::Filter: inputType = TEXT | 0xB0; break;
            case K::Phonetic: inputType = TEXT | 0xC0; break;
            case K::DateTime: inputType = DATETIME; break;
            case K::Date: inputType = DATETIME | 0x10; break;
            case K::Time: inputType = DATETIME | 0x20; break;
            case K::NumberSigned: inputType = NUMBER | NUMBER_SIGNED; break;
            case K::DecimalSigned: inputType = NUMBER | NUMBER_DECIMAL | NUMBER_SIGNED; break;
            case K::DecimalPassword: inputType = NUMBER | NUMBER_PASSWORD | NUMBER_DECIMAL; break;
            case K::NumberPasswordSigned: inputType = NUMBER | NUMBER_PASSWORD | NUMBER_SIGNED; break;
            case K::DecimalPasswordSigned: inputType = NUMBER | NUMBER_PASSWORD | NUMBER_DECIMAL | NUMBER_SIGNED; break;
        }
        if (!o.singleLine && (inputType & 0xF) == TEXT) {
            inputType |= 0x20000;                                       // TYPE_TEXT_FLAG_MULTI_LINE
            if (o.imeAction == A::Default) imeOptions |= 0x40000000;    // IME_FLAG_NO_ENTER_ACTION
        }
        if ((inputType & 0xF) == TEXT) {
            using C = kiln::ui::Capitalization;
            if (o.capitalization == C::Characters) inputType |= 0x1000;
            else if (o.capitalization == C::Words) inputType |= 0x2000;
            else if (o.capitalization == C::Sentences) inputType |= 0x4000;
            if (o.autoCorrect) inputType |= 0x8000;
            if (android_get_device_api_level() >= 37) inputType |= 0x200000;   // TYPE_TEXT_FLAG_ENABLE_TEXT_SUGGESTION_SELECTED
        }
        imeOptions |= 0x2000000;                                        // IME_FLAG_NO_FULLSCREEN
    }

    JNIEnv* MainEnv() {
        JNIEnv* e = nullptr;
        g_Host->vm->GetEnv(reinterpret_cast<void**>(&e), JNI_VERSION_1_6);
        return e;
    }

    void InstallTextInputHost(JNIEnv* env, Win* w) {
        jclass cls = env->GetObjectClass(w->view);
        static jmethodID start = env->GetMethodID(cls, "startInput", "(IIZLjava/lang/String;ZZLjava/lang/String;)V");
        static jmethodID handwriting = env->GetMethodID(cls, "startStylusHandwriting", "()V");
        static jmethodID prepareDelegation = env->GetMethodID(cls, "prepareStylusHandwritingDelegation", "()V");
        static jmethodID acceptDelegation = env->GetMethodID(cls, "acceptStylusHandwritingDelegation", "()V");
        static jmethodID stop = env->GetMethodID(cls, "stopInput", "()V");
        static jmethodID update = env->GetMethodID(cls, "imeUpdate", "(IIIIZ)V");
        static jmethodID anchor = env->GetMethodID(cls, "cursorAnchorInfo", "([FLjava/lang/String;)V");
        static jmethodID restart = env->GetMethodID(cls, "restartInputFromNative", "()V");
        static jmethodID show = env->GetMethodID(cls, "showKeyboard", "()V");
        static jmethodID hide = env->GetMethodID(cls, "hideKeyboard", "()V");
        env->DeleteLocalRef(cls);
        kiln::ui::TextInputHost host;
        host.start = [w](const kiln::ui::ImeOptions& o, const kiln::ui::TextInputSnapshot&) {
            int type = 0, opts = 0;
            MapEditorInfo(o, type, opts);
            std::string tags;
            for (const auto& t : o.hintLocales) { if (!tags.empty()) tags += ','; tags += t; }
            JNIEnv* e = MainEnv();
            jstring jt = e->NewStringUTF(tags.c_str());
            // EditorInfo.update: platformImeOptions?.privateImeOptions
            jstring jp = o.platformImeOptions && o.platformImeOptions->privateImeOptions ? e->NewStringUTF(o.platformImeOptions->privateImeOptions->c_str()) : nullptr;
            e->CallVoidMethod(w->view, start, type, opts, jboolean(o.singleLine), jt, jboolean(o.acceptsContent), jboolean(o.stylusHandwriting), jp);
            e->DeleteLocalRef(jt);
            if (jp) e->DeleteLocalRef(jp);
        };
        host.stop = [w] { MainEnv()->CallVoidMethod(w->view, stop); };
        host.update = [w](const kiln::ui::TextInputSnapshot& s, bool selectionChanged) {
            MainEnv()->CallVoidMethod(w->view, update, s.selStart, s.selEnd, s.compStart, s.compEnd, jboolean(selectionChanged));
        };
        host.cursorAnchorInfo = [w](const kiln::ui::CursorAnchorInfo& c) {
            std::vector<jfloat> d(c.matrix.begin(), c.matrix.end());
            d.insert(d.end(), { float(c.selStart), float(c.selEnd), c.hasInsertionMarker ? 1.0f : 0.0f, c.markerX, c.markerTop,
                                c.markerBaseline, c.markerBottom, float(c.markerFlags), float(c.composingStart),
                                float(c.characterBounds.size()) });
            for (const auto& b : c.characterBounds) d.insert(d.end(), { float(b.index), b.left, b.top, b.right, b.bottom, float(b.flags) });
            d.insert(d.end(), { c.hasEditorBounds ? 1.0f : 0.0f, c.editorBounds[0], c.editorBounds[1], c.editorBounds[2], c.editorBounds[3],
                                float(c.visibleLineBounds.size()) });
            for (const auto& l : c.visibleLineBounds) d.insert(d.end(), l.begin(), l.end());
            JNIEnv* e = MainEnv();
            jfloatArray a = e->NewFloatArray(jsize(d.size()));
            e->SetFloatArrayRegion(a, 0, jsize(d.size()), d.data());
            jstring t = e->NewString(reinterpret_cast<const jchar*>(c.composingText.data()), jsize(c.composingText.size()));
            e->CallVoidMethod(w->view, anchor, a, t);
            e->DeleteLocalRef(a);
            e->DeleteLocalRef(t);
        };
        host.restartInput = [w] { MainEnv()->CallVoidMethod(w->view, restart); };
        host.showKeyboard = [w] { MainEnv()->CallVoidMethod(w->view, show); };
        host.hideKeyboard = [w] { MainEnv()->CallVoidMethod(w->view, hide); };
        host.startStylusHandwriting = [w] { MainEnv()->CallVoidMethod(w->view, handwriting); };
        host.prepareStylusHandwritingDelegation = [w] { MainEnv()->CallVoidMethod(w->view, prepareDelegation); };
        host.acceptStylusHandwritingDelegation = [w] { MainEnv()->CallVoidMethod(w->view, acceptDelegation); };
        kiln::ui::SetStylusHandwritingSupported(android_get_device_api_level() >= 34);
        (*w->owner).SetTextInputHost(host);
    }

    kiln::ui::TextInputSession* Session() { return g_Host ? CurOwner().ActiveTextInput() : nullptr; }

    std::u16string FromJava(JNIEnv* env, jstring s) {
        const jsize n = env->GetStringLength(s);
        std::u16string out(std::size_t(n), u'\0');
        env->GetStringRegion(s, 0, n, reinterpret_cast<jchar*>(out.data()));
        return out;
    }
    // Every IME edit is followed by the frame that shows it.
    void AfterIme() { g_Host->app->RequestFrame(); }

    jboolean ImeBeginBatchEdit(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return false; auto* s = Session(); return s ? s->BeginBatchEdit() : false; }
    jboolean ImeEndBatchEdit(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return false;
        auto* s = Session();
        if (!s) return false;
        const bool more = s->EndBatchEdit();
        AfterIme();
        return more;
    }
    void ImeCommitText(JNIEnv* env, jclass, jint win, jstring t, jint c, jboolean suggestion) {
        WinScope ws(win);
        if (!ws) return;
        if (auto* s = Session()) { s->CommitText(FromJava(env, t), c, suggestion); AfterIme(); }
    }
    // The composing spans from KilnInputConnection.annotations (kind, start, end, value quads).
    void ImeSetComposingText(JNIEnv* env, jclass, jint win, jstring t, jint c, jintArray spans, jobjectArray families, jboolean suggestion) {
        WinScope ws(win);
        if (!ws) return;
        auto* s = Session();
        if (!s) return;
        std::vector<kiln::text::Range<kiln::text::SpanStyle>> annotations;
        if (spans) {
            const jsize n = env->GetArrayLength(spans);
            std::vector<jint> v(static_cast<std::size_t>(n));
            env->GetIntArrayRegion(spans, 0, n, v.data());
            for (jsize i = 0; i + 3 < n; i += 4) {
                kiln::text::SpanStyle st;
                const int value = v[std::size_t(i + 3)];
                switch (v[std::size_t(i)]) {
                    case 1: st.background = kiln::ui::Color(std::uint32_t(value)); break;
                    case 2: st.color = kiln::ui::Color(std::uint32_t(value)); break;
                    case 3: st.textDecoration = kiln::text::TextDecoration::LineThrough; break;
                    case 4: st.fontWeight = kiln::text::FontWeight::Bold(); break;
                    case 5: st.fontStyle = kiln::text::FontStyle::Italic; break;
                    case 6: st.fontWeight = kiln::text::FontWeight::Bold(); st.fontStyle = kiln::text::FontStyle::Italic; break;
                    case 7: st.textDecoration = kiln::text::TextDecoration::Underline; break;
                    case 8: {
                        auto* js = static_cast<jstring>(env->GetObjectArrayElement(families, value));
                        const char* chars = env->GetStringUTFChars(js, nullptr);
                        const std::string name(chars);
                        env->ReleaseStringUTFChars(js, chars);
                        env->DeleteLocalRef(js);
                        using F = kiln::text::FontFamily;
                        if (name == "cursive") st.fontFamily = F::Cursive();
                        else if (name == "monospace") st.fontFamily = F::Monospace();
                        else if (name == "sans-serif") st.fontFamily = F::SansSerif();
                        else if (name == "serif") st.fontFamily = F::Serif();
                        else st.fontFamily = F{ F::Kind::SystemName, name, {} };
                        break;
                    }
                    default: continue;
                }
                annotations.push_back({ st, v[std::size_t(i + 1)], v[std::size_t(i + 2)], {} });
            }
        }
        s->SetComposingText(FromJava(env, t), c, spans ? &annotations : nullptr, suggestion);
        AfterIme();
    }
    void ImeRequestCursorUpdates(JNIEnv*, jclass, jint win, jint mode) {
        WinScope ws(win);
        if (!ws) return; if (auto* s = Session()) s->RequestCursorUpdates(mode); }
    kiln::ui::HandwritingGesture GestureFromJava(JNIEnv* env, jfloatArray a) {
        jfloat d[14] = {};
        env->GetFloatArrayRegion(a, 0, 14, d);
        using G = kiln::ui::HandwritingGesture;
        G g;
        g.type = G::Type(std::clamp(int(d[0]), 0, 6));
        g.granularity = d[1] != 0 ? G::Granularity::Word : G::Granularity::Character;
        g.area = { d[2], d[3], d[4], d[5] };
        g.endArea = { d[6], d[7], d[8], d[9] };
        g.point = { d[10], d[11] };
        g.endPoint = { d[12], d[13] };
        return g;
    }
    jint ImePerformHandwritingGesture(JNIEnv* env, jclass, jint win, jfloatArray data, jstring insert, jstring fallback) {
        WinScope ws(win);
        if (!ws) return 0;
        auto* s = Session();
        if (!s) return kiln::ui::HandwritingGesture::kResultFailed;
        kiln::ui::HandwritingGesture g = GestureFromJava(env, data);
        if (insert) g.textToInsert = FromJava(env, insert);
        if (fallback) g.fallbackText = FromJava(env, fallback);
        const int r = s->PerformHandwritingGesture(g);
        AfterIme();
        return r;
    }
    jboolean ImePreviewHandwritingGesture(JNIEnv* env, jclass, jint win, jfloatArray data) {
        WinScope ws(win);
        if (!ws) return false;
        auto* s = Session();
        if (!s) return false;
        const bool shown = s->PreviewHandwritingGesture(GestureFromJava(env, data));
        AfterIme();
        return shown;
    }
    void ImeCancelHandwritingPreview(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return; if (auto* s = Session()) { s->CancelHandwritingPreview(); AfterIme(); } }
    jboolean ImeCommitContent(JNIEnv* env, jclass, jint win, jstring uri, jobjectArray types, jstring label, jstring link, jint permission) {
        WinScope ws(win);
        if (!ws) return false;
        auto* s = Session();
        if (!s) return false;
        kiln::ui::ClipMetadata meta;
        meta.label = kiln::foundation::ToUtf8(FromJava(env, label));
        for (const auto& t : StringsFromJava(env, types)) meta.mimeTypes.push_back(t.value_or(""));
        kiln::ui::ClipEntry entry{ { kiln::ui::ClipItem{ std::nullopt, std::nullopt, kiln::foundation::ToUtf8(FromJava(env, uri)) } }, meta };
        std::optional<std::string> linkUri;
        if (link) linkUri = kiln::foundation::ToUtf8(FromJava(env, link));
        const bool taken = s->CommitContent(entry, meta, linkUri, permission);
        AfterIme();
        return taken;
    }
    void ImeSetComposingRegion(JNIEnv*, jclass, jint win, jint a, jint b) {
        WinScope ws(win);
        if (!ws) return; if (auto* s = Session()) { s->SetComposingRegion(a, b); AfterIme(); } }
    void ImeFinishComposingText(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return; if (auto* s = Session()) { s->FinishComposingText(); AfterIme(); } }
    void ImeDeleteSurroundingText(JNIEnv*, jclass, jint win, jint b, jint a, jboolean cp) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        if (auto* s = Session()) { if (cp) s->DeleteSurroundingTextInCodePoints(b, a); else s->DeleteSurroundingText(b, a); AfterIme(); }
    }
    void ImeSetSelection(JNIEnv*, jclass, jint win, jint a, jint b) {
        WinScope ws(win);
        if (!ws) return; if (auto* s = Session()) { s->SetSelection(a, b); AfterIme(); } }
    void ImePerformEditorAction(JNIEnv*, jclass, jint win, jint action) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        using A = kiln::ui::ImeAction;
        const A map[] = { A::Default, A::None, A::Go, A::Search, A::Send, A::Next, A::Done, A::Previous };
        if (auto* s = Session()) { s->PerformImeAction(action >= 0 && action < 8 ? map[action] : A::Default); AfterIme(); }
    }
    jstring ImeGetText(JNIEnv* env, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return nullptr;
        if (!g_Host) return {};
        auto* s = Session();
        const std::u16string t = s ? s->Snapshot().text : std::u16string();
        return env->NewString(reinterpret_cast<const jchar*>(t.data()), jsize(t.size()));
    }
    jintArray ImeGetSelection(JNIEnv* env, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return nullptr;
        if (!g_Host) return {};
        jint v[4] = { 0, 0, -1, -1 };
        if (auto* s = Session()) { auto snap = s->Snapshot(); v[0] = snap.selStart; v[1] = snap.selEnd; v[2] = snap.compStart; v[3] = snap.compEnd; }
        jintArray a = env->NewIntArray(4);
        env->SetIntArrayRegion(a, 0, 4, v);
        return a;
    }

    jbyteArray SaveState(JNIEnv* env, jclass) {
        if (!g_Host) return {};
        const std::vector<std::uint8_t> bytes = g_Host->app->SaveState();
        jbyteArray a = env->NewByteArray(jsize(bytes.size()));
        env->SetByteArrayRegion(a, 0, jsize(bytes.size()), reinterpret_cast<const jbyte*>(bytes.data()));
        return a;
    }

    // --- back ------------------------------------------------------------------------------

    void AfterInput() {
        kiln::rt::Dispatcher::Main().RunPending();
        g_Host->app->RequestFrame();
    }
    void BackEventJni(JNIEnv*, jclass, jboolean started, jfloat x, jfloat y, jfloat progress, jint edge, jlong frameTime) {
        if (!g_Host) return;
        const kiln::ui::BackEvent e{ x, y, progress, kiln::ui::SwipeEdge(edge), frameTime };
        auto& d = kiln::ui::BackDispatcher::Main();
        if (started) d.Started(e); else d.Progressed(e);
        AfterInput();
    }
    void BackCancelled(JNIEnv*, jclass) {
        if (!g_Host) return;
        kiln::ui::BackDispatcher::Main().Cancelled();
        AfterInput();
    }
    void BackInvoked(JNIEnv*, jclass) {
        if (!g_Host) return;
        kiln::ui::BackDispatcher::Main().Completed();
        AfterInput();
    }

    // --- accessibility (spec 01: the delegate's node info, actions and events) ------------------

    // Strings of the last call that returned an int[] referring to them.
    std::vector<std::optional<std::string>> g_A11yStrings;
    int A11yString(const std::optional<std::string>& s) {
        if (!s) return -1;
        g_A11yStrings.push_back(s);
        return int(g_A11yStrings.size()) - 1;
    }
    jintArray IntArray(JNIEnv* env, const std::vector<jint>& d) {
        jintArray a = env->NewIntArray(jsize(d.size()));
        env->SetIntArrayRegion(a, 0, jsize(d.size()), d.data());
        return a;
    }
    jint FloatBits(float f) { jint i; std::memcpy(&i, &f, sizeof(i)); return i; }
    kiln::ui::AccessibilityDelegate& A11y() { return CurOwner().Accessibility(); }

    void A11ySetEnabled(JNIEnv* env, jclass, jint win, jboolean enabled, jstring locale) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        A11y().SetStrings(kiln::ui::a11y::Strings::ForLocale(kiln::foundation::ToUtf8(FromJava(env, locale))));
        A11y().SetEnabled(enabled);
    }

    // Node info: see KilnAccessibility.createAccessibilityNodeInfo for the layout.
    jintArray A11yNodeInfo(JNIEnv* env, jclass, jint win, jint id) {
        WinScope ws(win);
        if (!ws) return nullptr;
        g_A11yStrings.clear();
        std::vector<jint> d;
        if (!g_Host) return IntArray(env, d);
        const auto info = A11y().CreateNodeInfo(id);
        if (!info) { d.push_back(0); return IntArray(env, d); }
        d.push_back(1);
        d.push_back(info->parent);
        d.insert(d.end(), { info->boundsInRoot.left, info->boundsInRoot.top, info->boundsInRoot.right, info->boundsInRoot.bottom });
        int f = 0;
        auto bit = [&](bool on, int b) { if (on) f |= b; };
        bit(info->importantForAccessibility, 1); bit(info->accessibilityFocused, 2); bit(info->checkable, 4);
        bit(info->selected, 8); bit(info->heading, 16); bit(info->textEntryKey, 32); bit(info->password, 64);
        bit(info->editable, 128); bit(info->enabled, 256); bit(info->focusable, 512); bit(info->focused, 1024);
        bit(info->visibleToUser, 2048); bit(info->clickable, 4096); bit(info->longClickable, 8192);
        bit(info->scrollable, 16384); bit(info->screenReaderFocusable, 32768); bit(info->contentInvalid, 65536);
        bit(info->dataSensitive, 131072); bit(info->checked.has_value(), 262144); bit(info->checked.value_or(false), 524288);
        d.push_back(f);
        d.insert(d.end(), { info->drawingOrder, info->maxTextLength, info->liveRegion, info->movementGranularities });
        d.push_back(info->textSelection ? info->textSelection->first : INT_MIN);
        d.push_back(info->textSelection ? info->textSelection->second : INT_MIN);
        d.push_back(info->traversalBefore);
        d.push_back(info->traversalAfter);
        d.push_back(info->collectionInfo ? info->collectionInfo->first : INT_MIN);
        d.push_back(info->collectionInfo ? info->collectionInfo->second : INT_MIN);
        const auto& item = info->collectionItemInfo;
        d.push_back(item ? item->rowIndex : INT_MIN);
        d.insert(d.end(), { item ? item->rowSpan : 0, item ? item->columnIndex : 0, item ? item->columnSpan : 0, item && item->selected ? 1 : 0 });
        d.push_back(info->rangeInfo ? 1 : 0);
        d.push_back(FloatBits(info->rangeInfo ? info->rangeInfo->min : 0));
        d.push_back(FloatBits(info->rangeInfo ? info->rangeInfo->max : 0));
        d.push_back(FloatBits(info->rangeInfo ? info->rangeInfo->current : 0));
        // Strings 0-8: className, roleDescription, text, contentDescription, stateDescription,
        // hintText, error, paneTitle, viewIdResourceName.
        g_A11yStrings = { info->className, info->roleDescription, info->text, info->contentDescription, info->stateDescription,
                          info->hintText, info->error, info->paneTitle, info->viewIdResourceName };
        d.push_back(int(info->children.size()));
        d.insert(d.end(), info->children.begin(), info->children.end());
        d.push_back(int(info->actions.size()));
        for (const auto& a : info->actions) { d.push_back(a.id); d.push_back(A11yString(a.label)); }
        d.push_back(int(info->textSpans.size()));
        for (std::size_t i = 0; i < info->textSpans.size(); ++i) {
            const auto& s = info->textSpans[i];
            d.insert(d.end(), { jint(s.kind), s.start, s.end, A11yString(s.value) });
        }
        d.push_back(int(info->extraDataKeys.size()));
        for (const auto& k : info->extraDataKeys) d.push_back(A11yString(k));
        return IntArray(env, d);
    }

    jobjectArray A11yStrings(JNIEnv* env, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return nullptr;
        jclass str = env->FindClass("java/lang/String");
        jobjectArray out = env->NewObjectArray(jsize(g_A11yStrings.size()), str, nullptr);
        for (std::size_t i = 0; i < g_A11yStrings.size(); ++i) {
            if (!g_A11yStrings[i]) continue;
            const std::u16string u = kiln::foundation::ToUtf16(*g_A11yStrings[i]);
            jstring js = env->NewString(reinterpret_cast<const jchar*>(u.data()), jsize(u.size()));
            env->SetObjectArrayElement(out, jsize(i), js);
            env->DeleteLocalRef(js);
        }
        env->DeleteLocalRef(str);
        return out;
    }

    // Events: per event type, id, contentChangeTypes, flags (1 password, 2 sensitive), fromIndex,
    // toIndex, itemCount, addedCount, removedCount, scrollX, maxScrollX, scrollY, maxScrollY,
    // deltaX, deltaY, action, granularity, textChangeTypes (INT_MIN: unset), className, contentDescription,
    // beforeText (string indices), text count, text indices.
    jintArray A11yTakeEvents(JNIEnv* env, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return nullptr;
        g_A11yStrings.clear();
        std::vector<jint> d;
        if (!g_Host) return IntArray(env, d);
        auto opt = [](const std::optional<int>& v) { return v ? jint(*v) : jint(INT_MIN); };
        for (const auto& e : A11y().TakeEvents()) {
            d.insert(d.end(), { e.type, e.id, opt(e.contentChangeTypes), (e.password ? 1 : 0) | (e.dataSensitive ? 2 : 0),
                                opt(e.fromIndex), opt(e.toIndex), opt(e.itemCount), opt(e.addedCount), opt(e.removedCount),
                                opt(e.scrollX), opt(e.maxScrollX), opt(e.scrollY), opt(e.maxScrollY), e.scrollDeltaX, e.scrollDeltaY,
                                opt(e.action), opt(e.movementGranularity), opt(e.textChangeTypes) });
            d.push_back(A11yString(e.className));
            d.push_back(A11yString(e.contentDescription));
            d.push_back(A11yString(e.beforeText));
            d.push_back(int(e.text.size()));
            for (const auto& t : e.text) d.push_back(A11yString(t));
        }
        return IntArray(env, d);
    }

    jboolean A11yPerformAction(JNIEnv* env, jclass, jint win, jint id, jint action, jint granularity, jboolean extend, jint selStart,
                               jint selEnd, jstring text, jboolean hasProgress, jfloat progress) {
        WinScope ws(win);
        if (!ws) return false;
        if (!g_Host) return false;
        kiln::ui::AccessibilityActionArgs args;
        if (granularity != INT_MIN) args.granularity = granularity;
        args.extendSelection = extend;
        if (selStart != INT_MIN) args.selectionStart = selStart;
        if (selEnd != INT_MIN) args.selectionEnd = selEnd;
        if (text) args.text = kiln::foundation::ToUtf8(FromJava(env, text));
        if (hasProgress) args.progress = progress;
        const bool ok = A11y().PerformAction(id, action, args);
        g_Host->app->RequestFrame();
        return ok;
    }

    // Volition (debug builds): one command over the app's windows, bottom to top, each its
    // view's window id, its name and its origin on screen (x, y pairs).
    jstring VolitionCall(JNIEnv* env, jclass, jintArray ids, jobjectArray names, jintArray origins, jstring activity,
                         jstring method, jstring argument) {
        auto utf8 = [env](jstring s) -> std::string {
            if (!s) return {};
            const jchar* c = env->GetStringChars(s, nullptr);
            std::string out = kiln::foundation::ToUtf8(std::u16string_view(reinterpret_cast<const char16_t*>(c), std::size_t(env->GetStringLength(s))));
            env->ReleaseStringChars(s, c);
            return out;
        };
        std::vector<kiln::ui::volition::Window> windows;
        if (g_Host) {
            const jsize n = env->GetArrayLength(ids);
            std::vector<jint> id(static_cast<std::size_t>(n)), xy(static_cast<std::size_t>(n) * 2);
            env->GetIntArrayRegion(ids, 0, n, id.data());
            env->GetIntArrayRegion(origins, 0, n * 2, xy.data());
            for (jsize i = 0; i < n; ++i) {
                Win* w = WinOf(id[std::size_t(i)]);
                kiln::ui::Owner* owner = w ? w->owner : id[std::size_t(i)] == 0 ? &g_Host->app->GetOwner() : nullptr;
                if (!owner) continue;
                auto name = static_cast<jstring>(env->GetObjectArrayElement(names, i));
                windows.push_back({ utf8(name), owner, xy[std::size_t(i) * 2], xy[std::size_t(i) * 2 + 1] });
                env->DeleteLocalRef(name);
            }
        }
        const std::string answer = kiln::ui::volition::Call(windows, { utf8(activity) }, utf8(method), utf8(argument));
        if (g_Host) g_Host->app->RequestFrame();   // an action changes what is shown
        const std::u16string u = kiln::foundation::ToUtf16(answer);
        return env->NewString(reinterpret_cast<const jchar*>(u.data()), jsize(u.size()));
    }

    // Extra data: [kind, ...] — 0 none; 1 int: value; 2 string: (strings[0]); 3 character
    // locations: count, (present, l, t, r, b) each; 4 shape: type (INT_MIN unset), has rect,
    // l, t, r, b, corner count, corners (float bits), region count, (l, t, r, b) each. Pixels in
    // root coordinates.
    jintArray A11yExtraData(JNIEnv* env, jclass, jint win, jint id, jstring key, jint start, jint length) {
        WinScope ws(win);
        if (!ws) return nullptr;
        g_A11yStrings.clear();
        std::vector<jint> d;
        if (!g_Host) return IntArray(env, d);
        kiln::ui::AccessibilityActionArgs args;
        if (start != INT_MIN) args.characterStart = start;
        if (length != INT_MIN) args.characterLength = length;
        const auto x = A11y().ExtraData(id, kiln::foundation::ToUtf8(FromJava(env, key)), args);
        if (x.intValue) { d = { 1, *x.intValue }; }
        else if (x.stringValue) { d = { 2 }; A11yString(x.stringValue); }
        else if (x.renderingInfo) {
            // 5, then (present, ARGB) for the text, link and background colours.
            const auto& r = *x.renderingInfo;
            d = { 5 };
            for (const auto& c : { r.textColor, r.linkTextColor, r.backgroundColor })
                d.insert(d.end(), { c ? 1 : 0, c ? jint(c->argb) : 0 });
        }
        else if (!x.rects.empty()) {
            d = { 3, jint(x.rects.size()) };
            for (const auto& r : x.rects)
                d.insert(d.end(), { r ? 1 : 0, FloatBits(r ? r->left : 0), FloatBits(r ? r->top : 0), FloatBits(r ? r->right : 0), FloatBits(r ? r->bottom : 0) });
        } else if (x.shapeType || x.shapeRect || !x.shapeCorners.empty() || !x.shapeOutline.empty()) {
            d = { 4, x.shapeType ? *x.shapeType : INT_MIN, x.shapeRect ? 1 : 0 };
            const auto r = x.shapeRect.value_or(kiln::ui::Rect{});
            d.insert(d.end(), { jint(std::floor(r.left)), jint(std::floor(r.top)), jint(std::ceil(r.right)), jint(std::ceil(r.bottom)) });
            d.push_back(int(x.shapeCorners.size()));
            for (float c : x.shapeCorners) d.push_back(FloatBits(c));
            d.push_back(int(x.shapeOutline.size()));
            d.push_back(x.shapeEvenOdd ? 1 : 0);
            for (const auto& line : x.shapeOutline) {
                d.push_back(int(line.points.size()));
                for (const auto& p : line.points) d.insert(d.end(), { FloatBits(p.x), FloatBits(p.y) });
            }
        } else {
            d = { 0 };
        }
        return IntArray(env, d);
    }

    void A11ySpanClick(JNIEnv*, jclass, jint win, jint id, jint index) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        if (const auto* n = A11y().Find(id)) {
            int k = 0;
            for (const auto& s : n->config.textSpans) {
                if (s.textIndex != 0) continue;
                if (k++ == index) { if (s.onClick) s.onClick(); break; }
            }
        }
        g_Host->app->RequestFrame();
    }

    jboolean A11yHover(JNIEnv*, jclass, jint win, jint action, jfloat x, jfloat y) {
        WinScope ws(win);
        if (!ws) return false;
        return g_Host && A11y().DispatchHover(action, x, y);
    }
    jint A11yFindFocus(JNIEnv*, jclass, jint win, jboolean accessibility) {
        WinScope ws(win);
        if (!ws) return 0;
        return g_Host ? A11y().FindFocus(accessibility) : jint(INT_MIN);
    }
    void A11yCheckSemantics(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return; if (g_Host) A11y().CheckForSemanticsChanges(); }

    // A Bundle as {String[] keys, int[] kinds, Object[] values}: kind 0 String, 1 boolean and 2 int
    // (their text), 3 String[], 4 byte[] (null allowed), 5 Uri (its text), 6 int[], 7 long (text),
    // 8 Uri list, 9 Intent, 10 a null binder, 11 a Bundle (nested arrays).
    jobjectArray JavaBundle(JNIEnv* env, const kiln::ui::Bundle& b) {
        jclass oc = env->FindClass("java/lang/Object");
        jclass sc = env->FindClass("java/lang/String");
        const jsize n = jsize(b.entries.size());
        jobjectArray keys = env->NewObjectArray(n, sc, nullptr);
        jobjectArray values = env->NewObjectArray(n, oc, nullptr);
        std::vector<jint> kinds;
        for (jsize i = 0; i < n; ++i) {
            const auto& [k, v] = b.entries[std::size_t(i)];
            jstring jk = JavaString(env, kiln::foundation::ToUtf16(k));
            env->SetObjectArrayElement(keys, i, jk);
            env->DeleteLocalRef(jk);
            jobject jv = nullptr;
            if (const auto* str = std::get_if<std::string>(&v)) { kinds.push_back(0); jv = JavaString(env, kiln::foundation::ToUtf16(*str)); }
            else if (const auto* bo = std::get_if<bool>(&v)) { kinds.push_back(1); jv = env->NewStringUTF(*bo ? "true" : "false"); }
            else if (const auto* in = std::get_if<std::int32_t>(&v)) { kinds.push_back(2); jv = env->NewStringUTF(std::to_string(*in).c_str()); }
            else if (const auto* list = std::get_if<std::vector<std::string>>(&v)) { kinds.push_back(3); jv = JavaStrings(env, *list); }
            else if (const auto* bytes = std::get_if<std::optional<std::vector<std::uint8_t>>>(&v)) {
                kinds.push_back(4);
                if (*bytes) {
                    jbyteArray a = env->NewByteArray(jsize((*bytes)->size()));
                    env->SetByteArrayRegion(a, 0, jsize((*bytes)->size()), reinterpret_cast<const jbyte*>((*bytes)->data()));
                    jv = a;
                }
            }
            else if (const auto* u = std::get_if<kiln::ui::BundleUri>(&v)) { kinds.push_back(5); jv = JavaString(env, kiln::foundation::ToUtf16(u->uri)); }
            else if (const auto* ints = std::get_if<std::vector<std::int32_t>>(&v)) {
                kinds.push_back(6);
                jintArray a = env->NewIntArray(jsize(ints->size()));
                env->SetIntArrayRegion(a, 0, jsize(ints->size()), reinterpret_cast<const jint*>(ints->data()));
                jv = a;
            }
            else if (const auto* l = std::get_if<std::int64_t>(&v)) { kinds.push_back(7); jv = env->NewStringUTF(std::to_string(*l).c_str()); }
            else if (const auto* ul = std::get_if<kiln::ui::BundleUriList>(&v)) { kinds.push_back(8); jv = JavaStrings(env, ul->uris); }
            else if (std::holds_alternative<kiln::ui::BundleNullBinder>(v)) kinds.push_back(10);
            else if (const auto* bi = std::get_if<kiln::ui::BundleIntent>(&v)) {
                if (bi->intent) { kinds.push_back(9); jv = JavaIntent(env, *bi->intent); }
                else kinds.push_back(0);
            }
            else if (const auto* nb = std::get_if<kiln::ui::BundleNested>(&v)) {
                kinds.push_back(11);
                jv = JavaBundle(env, nb->bundle ? *nb->bundle : kiln::ui::Bundle{});
            }
            else if (const auto* bm = std::get_if<kiln::ui::BundleBitmap>(&v)) {
                // {byte[] encoded or null, String drawable}
                kinds.push_back(12);
                jobjectArray pair = env->NewObjectArray(2, oc, nullptr);
                if (!bm->encoded.empty()) {
                    jbyteArray a = env->NewByteArray(jsize(bm->encoded.size()));
                    env->SetByteArrayRegion(a, 0, jsize(bm->encoded.size()), reinterpret_cast<const jbyte*>(bm->encoded.data()));
                    env->SetObjectArrayElement(pair, 0, a);
                    env->DeleteLocalRef(a);
                }
                jstring d = env->NewStringUTF(bm->drawable.c_str());
                env->SetObjectArrayElement(pair, 1, d);
                env->DeleteLocalRef(d);
                jv = pair;
            }
            else if (const auto* cs = std::get_if<kiln::ui::BundleCustomTabsSession>(&v)) { kinds.push_back(17); jv = env->NewStringUTF(std::to_string(cs->session).c_str()); }
            else if (const auto* ci = std::get_if<kiln::ui::BundleCustomTabsSessionId>(&v)) { kinds.push_back(18); jv = env->NewStringUTF(std::to_string(ci->id).c_str()); }
            else if (const auto* ao = std::get_if<kiln::ui::BundleAnimationOptions>(&v)) { kinds.push_back(16); jv = JavaStrings(env, { ao->enter, ao->exit }); }
            else if (const auto* pi = std::get_if<kiln::ui::BundlePendingIntent>(&v)) { kinds.push_back(13); jv = JavaString(env, kiln::foundation::ToUtf16(pi->data)); }
            else if (const auto* bl = std::get_if<kiln::ui::BundleList>(&v)) {
                kinds.push_back(14);
                jobjectArray list = env->NewObjectArray(jsize(bl->bundles.size()), oc, nullptr);
                for (std::size_t j = 0; j < bl->bundles.size(); ++j) {
                    jobject e = JavaBundle(env, bl->bundles[j] ? *bl->bundles[j] : kiln::ui::Bundle{});
                    env->SetObjectArrayElement(list, jsize(j), e);
                    env->DeleteLocalRef(e);
                }
                jv = list;
            }
            else if (const auto* sp = std::get_if<kiln::ui::BundleSparse>(&v)) {
                // {int[] keys, Object[] bundles}
                kinds.push_back(15);
                std::vector<jint> ids;
                jobjectArray bundles = env->NewObjectArray(jsize(sp->items.size()), oc, nullptr);
                for (std::size_t j = 0; j < sp->items.size(); ++j) {
                    ids.push_back(sp->items[j].first);
                    jobject e = JavaBundle(env, sp->items[j].second ? *sp->items[j].second : kiln::ui::Bundle{});
                    env->SetObjectArrayElement(bundles, jsize(j), e);
                    env->DeleteLocalRef(e);
                }
                jintArray jids = env->NewIntArray(jsize(ids.size()));
                env->SetIntArrayRegion(jids, 0, jsize(ids.size()), ids.data());
                jobjectArray pair = env->NewObjectArray(2, oc, nullptr);
                env->SetObjectArrayElement(pair, 0, jids);
                env->SetObjectArrayElement(pair, 1, bundles);
                env->DeleteLocalRef(jids);
                env->DeleteLocalRef(bundles);
                jv = pair;
            }
            if (jv) {
                env->SetObjectArrayElement(values, i, jv);
                env->DeleteLocalRef(jv);
            }
        }
        jintArray jkinds = env->NewIntArray(n);
        env->SetIntArrayRegion(jkinds, 0, n, kinds.data());
        jobjectArray out = env->NewObjectArray(3, oc, nullptr);
        env->SetObjectArrayElement(out, 0, keys);
        env->SetObjectArrayElement(out, 1, jkinds);
        env->SetObjectArrayElement(out, 2, values);
        for (jobject o : { (jobject)keys, (jobject)jkinds, (jobject)values, (jobject)oc, (jobject)sc }) env->DeleteLocalRef(o);
        return out;
    }

    kiln::ui::Bundle BundleFromJava(JNIEnv* env, jobjectArray b) {
        kiln::ui::Bundle out;
        if (!b) return out;
        auto keys = static_cast<jobjectArray>(env->GetObjectArrayElement(b, 0));
        auto kinds = static_cast<jintArray>(env->GetObjectArrayElement(b, 1));
        auto values = static_cast<jobjectArray>(env->GetObjectArrayElement(b, 2));
        const auto ks = StringsFromJava(env, keys);
        std::vector<jint> kd(std::size_t(env->GetArrayLength(kinds)));
        env->GetIntArrayRegion(kinds, 0, jsize(kd.size()), kd.data());
        auto text = [&](jobject o) {
            const char* c = env->GetStringUTFChars(static_cast<jstring>(o), nullptr);
            std::string r(c);
            env->ReleaseStringUTFChars(static_cast<jstring>(o), c);
            return r;
        };
        for (std::size_t i = 0; i < ks.size() && i < kd.size(); ++i) {
            if (!ks[i]) continue;
            jobject v = env->GetObjectArrayElement(values, jsize(i));
            switch (kd[i]) {
                case 0: if (v) out.Put(*ks[i], text(v)); break;
                case 1: if (v) out.Put(*ks[i], text(v) == "true"); break;
                case 2: if (v) out.Put(*ks[i], std::int32_t(std::stol(text(v)))); break;
                case 3: {
                    std::vector<std::string> list;
                    if (v) for (auto& e : StringsFromJava(env, static_cast<jobjectArray>(v))) list.push_back(e.value_or(""));
                    out.Put(*ks[i], std::move(list));
                    break;
                }
                case 4: {
                    std::optional<std::vector<std::uint8_t>> bytes;
                    if (v) {
                        bytes.emplace(std::size_t(env->GetArrayLength(static_cast<jbyteArray>(v))));
                        env->GetByteArrayRegion(static_cast<jbyteArray>(v), 0, jsize(bytes->size()), reinterpret_cast<jbyte*>(bytes->data()));
                    }
                    out.Put(*ks[i], std::move(bytes));
                    break;
                }
                case 5: if (v) out.Put(*ks[i], kiln::ui::BundleUri{ text(v) }); break;
                case 6: {
                    std::vector<std::int32_t> ints;
                    if (v) {
                        ints.resize(std::size_t(env->GetArrayLength(static_cast<jintArray>(v))));
                        env->GetIntArrayRegion(static_cast<jintArray>(v), 0, jsize(ints.size()), reinterpret_cast<jint*>(ints.data()));
                    }
                    out.Put(*ks[i], std::move(ints));
                    break;
                }
                case 7: if (v) out.Put(*ks[i], std::int64_t(std::stoll(text(v)))); break;
                case 8: {
                    kiln::ui::BundleUriList list;
                    if (v) for (auto& e : StringsFromJava(env, static_cast<jobjectArray>(v))) list.uris.push_back(e.value_or(""));
                    out.Put(*ks[i], std::move(list));
                    break;
                }
                case 9:
                    if (auto nested = IntentFromJava(env, static_cast<jobjectArray>(v)))
                        out.Put(*ks[i], kiln::ui::BundleIntent{ std::make_shared<const kiln::ui::Intent>(std::move(*nested)) });
                    break;
                case 10: out.Put(*ks[i], kiln::ui::BundleNullBinder{}); break;
                case 11:
                    if (v) out.Put(*ks[i], kiln::ui::BundleNested{ std::make_shared<const kiln::ui::Bundle>(BundleFromJava(env, static_cast<jobjectArray>(v))) });
                    break;
                default: break;
            }
            if (v) env->DeleteLocalRef(v);
        }
        for (jobject o : { (jobject)keys, (jobject)kinds, (jobject)values }) env->DeleteLocalRef(o);
        return out;
    }

    // A GetCredentialRequest as {data bundle, Object[] options}; an option is {type, request
    // bundle, candidate query bundle, "true" / "false" for isSystemProviderRequired}.
    jobjectArray JavaCredentialRequest(JNIEnv* env, const kiln::ui::CredentialRequestData& r) {
        jclass oc = env->FindClass("java/lang/Object");
        jobjectArray options = env->NewObjectArray(jsize(r.options.size()), oc, nullptr);
        for (std::size_t i = 0; i < r.options.size(); ++i) {
            const auto& o = r.options[i];
            jobjectArray jo = env->NewObjectArray(4, oc, nullptr);
            jstring type = JavaString(env, kiln::foundation::ToUtf16(o.type));
            jobjectArray rq = JavaBundle(env, o.requestData), cq = JavaBundle(env, o.candidateQueryData);
            jstring sys = env->NewStringUTF(o.isSystemProviderRequired ? "true" : "false");
            env->SetObjectArrayElement(jo, 0, type);
            env->SetObjectArrayElement(jo, 1, rq);
            env->SetObjectArrayElement(jo, 2, cq);
            env->SetObjectArrayElement(jo, 3, sys);
            for (jobject x : { (jobject)type, (jobject)rq, (jobject)cq, (jobject)sys }) env->DeleteLocalRef(x);
            env->SetObjectArrayElement(options, jsize(i), jo);
            env->DeleteLocalRef(jo);
        }
        jobjectArray out = env->NewObjectArray(2, oc, nullptr);
        jobjectArray data = JavaBundle(env, r.data);
        env->SetObjectArrayElement(out, 0, data);
        env->SetObjectArrayElement(out, 1, options);
        for (jobject x : { (jobject)data, (jobject)options, (jobject)oc }) env->DeleteLocalRef(x);
        return out;
    }

    // ui::GetCredential / CreateCredential / ClearCredentialState through KilnCredentials (main
    // thread): pending callbacks by id.
    std::map<int, kiln::Function<void(kiln::ui::CredentialManagerHost::Outcome)>> g_CredentialCalls;
    int g_NextCredentialCall = 1;
    jclass g_CredentialsClass = nullptr;

    void CredentialsResult(JNIEnv* env, jclass, jint id, jboolean ok, jstring type, jobjectArray data, jstring message) {
        auto it = g_CredentialCalls.find(id);
        if (it == g_CredentialCalls.end()) return;
        auto done = std::move(it->second);
        g_CredentialCalls.erase(it);
        auto str = [&](jstring s) {
            if (!s) return std::string();
            const char* c = env->GetStringUTFChars(s, nullptr);
            std::string r(c);
            env->ReleaseStringUTFChars(s, c);
            return r;
        };
        done({ bool(ok), str(type), BundleFromJava(env, data), str(message) });
        if (g_Host && g_Host->app) g_Host->app->RequestFrame();
    }

    void InstallCredentialManager(JNIEnv* env) {
        const auto found = kiln::jvm::FindClass("dev/kiln/KilnCredentials");
        jclass c = found.get();
        g_CredentialsClass = static_cast<jclass>(env->NewGlobalRef(c));
        static const JNINativeMethod natives[] = {
            { "result", "(IZLjava/lang/String;[Ljava/lang/Object;Ljava/lang/String;)V", reinterpret_cast<void*>(&CredentialsResult) },
        };
        env->RegisterNatives(g_CredentialsClass, natives, 1);
        static jmethodID get = env->GetStaticMethodID(g_CredentialsClass, "get", "(Landroid/view/View;I[Ljava/lang/Object;)Z");
        static jmethodID create = env->GetStaticMethodID(g_CredentialsClass, "create",
                                                         "(Landroid/view/View;ILjava/lang/String;[Ljava/lang/Object;[Ljava/lang/Object;ZLjava/lang/String;)Z");
        static jmethodID clear = env->GetStaticMethodID(g_CredentialsClass, "clear", "(Landroid/view/View;I)Z");
        static jmethodID cancel = env->GetStaticMethodID(g_CredentialsClass, "cancel", "(I)V");
        if (!get || !create || !clear || !cancel) { env->ExceptionClear(); return; }
        using Outcome = kiln::ui::CredentialManagerHost::Outcome;
        // Registers the callback, then calls; false from Java answered already (unsupported).
        auto call = [](kiln::Function<void(Outcome)> done, auto invoke) -> int {
            const int id = g_NextCredentialCall++;
            g_CredentialCalls[id] = std::move(done);
            JNIEnv* e = MainEnv();
            const bool started = invoke(e, id);
            if (e->ExceptionCheck()) {
                e->ExceptionDescribe();
                e->ExceptionClear();
                if (auto it = g_CredentialCalls.find(id); it != g_CredentialCalls.end()) {
                    auto fn = std::move(it->second);
                    g_CredentialCalls.erase(it);
                    fn({ false, "android.credentials.GetCredentialException.TYPE_UNKNOWN", {}, "the platform call failed" });
                }
                return -1;
            }
            return started ? id : -1;
        };
        kiln::ui::SetCredentialManagerHost({
            .get = [call](const kiln::ui::GetCredentialRequest& r, kiln::Function<void(Outcome)> done) {
                return call(std::move(done), [&](JNIEnv* e, int id) {
                    kiln::ui::CredentialRequestData d;
                    d.options = r.credentialOptions;
                    d.data = r.MetadataBundle();
                    jobjectArray pair = JavaCredentialRequest(e, d);
                    jclass oc = e->FindClass("java/lang/Object");
                    jobjectArray req = e->NewObjectArray(3, oc, nullptr);
                    jobject data = e->GetObjectArrayElement(pair, 0), options = e->GetObjectArrayElement(pair, 1);
                    jstring origin = r.origin ? JavaString(e, kiln::foundation::ToUtf16(*r.origin)) : nullptr;
                    e->SetObjectArrayElement(req, 0, data);
                    e->SetObjectArrayElement(req, 1, options);
                    e->SetObjectArrayElement(req, 2, origin);
                    const bool ok = e->CallStaticBooleanMethod(g_CredentialsClass, get, CurView(), jint(id), req);
                    for (jobject o : { (jobject)pair, (jobject)oc, (jobject)req, data, options, (jobject)origin }) if (o) e->DeleteLocalRef(o);
                    return ok;
                });
            },
            .create = [call](const kiln::ui::CreateCredentialRequest& r, kiln::Function<void(Outcome)> done) {
                return call(std::move(done), [&](JNIEnv* e, int id) {
                    jstring type = JavaString(e, kiln::foundation::ToUtf16(r.type));
                    jobjectArray data = JavaBundle(e, r.FinalCredentialData()), query = JavaBundle(e, r.candidateQueryData);
                    jstring origin = r.origin ? JavaString(e, kiln::foundation::ToUtf16(*r.origin)) : nullptr;
                    const bool ok = e->CallStaticBooleanMethod(g_CredentialsClass, create, CurView(), jint(id), type, data, query,
                                                               jboolean(r.isSystemProviderRequired), origin);
                    for (jobject o : { (jobject)type, (jobject)data, (jobject)query, (jobject)origin }) if (o) e->DeleteLocalRef(o);
                    return ok;
                });
            },
            .clear = [call](kiln::Function<void(Outcome)> done) {
                return call(std::move(done), [&](JNIEnv* e, int id) { return bool(e->CallStaticBooleanMethod(g_CredentialsClass, clear, CurView(), jint(id))); });
            },
            .cancel = [](int id) {
                g_CredentialCalls.erase(id);
                JNIEnv* e = MainEnv();
                e->CallStaticVoidMethod(g_CredentialsClass, cancel, jint(id));
                if (e->ExceptionCheck()) e->ExceptionClear();
            },
        });
    }

    // populateViewStructure as flat arrays: 11 ints per node (id, parent index, autofill type or
    // -1, value kind or -1, toggle / list value, left, top, right, bottom, flags, max length or
    // -1), 5 strings (value text, hints joined by newlines, content description, text, class
    // name) and the date value.
    jobjectArray AutofillStructure(JNIEnv* env, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return nullptr;
        if (!g_Host || !CurOwner().Autofill()) return nullptr;
        const auto nodes = CurOwner().Autofill()->Structure();
        std::vector<jint> ints;
        std::vector<jlong> dates;
        std::vector<std::optional<std::string>> strs;
        for (const auto& n : nodes) {
            int flags = 0;
            if (n.focused) flags |= 1 | (*n.focused ? 2 : 0);
            if (n.enabled) flags |= 4;
            if (n.clickable) flags |= 8;
            if (n.longClickable) flags |= 16;
            if (n.focusable) flags |= 32;
            if (n.selected) flags |= 64 | (*n.selected ? 128 : 0);
            if (n.checkable) flags |= 256;
            if (n.checked) flags |= 512;
            if (n.sensitive) flags |= 1024;
            if (n.passwordInputType) flags |= 2048;
            const auto& v = n.value;
            ints.insert(ints.end(), { n.id, n.parent, n.autofillType.value_or(-1), v ? jint(v->kind) : -1,
                                      v ? (v->kind == kiln::ui::FillableData::Kind::Toggle ? jint(v->toggle) : jint(v->listIndex)) : 0,
                                      n.bounds.left, n.bounds.top, n.bounds.right, n.bounds.bottom, flags, n.maxTextLength.value_or(-1) });
            dates.push_back(v ? jlong(v->dateMillis) : 0);
            std::optional<std::string> hints;
            for (const auto& hnt : n.hints) hints = hints ? *hints + "\n" + hnt : hnt;
            strs.push_back(v && v->kind == kiln::ui::FillableData::Kind::Text ? std::optional(v->text) : std::nullopt);
            strs.push_back(hints);
            strs.push_back(n.contentDescription);
            strs.push_back(n.text);
            strs.push_back(n.className);
            strs.push_back(n.hint);
        }
        jclass oc = env->FindClass("java/lang/Object");
        jobjectArray out = env->NewObjectArray(4, oc, nullptr);
        // The credential requests, one per node (null without one).
        jobjectArray requests = env->NewObjectArray(jsize(nodes.size()), oc, nullptr);
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (!nodes[i].credentialRequest) continue;
            jobjectArray r = JavaCredentialRequest(env, *nodes[i].credentialRequest);
            env->SetObjectArrayElement(requests, jsize(i), r);
            env->DeleteLocalRef(r);
        }
        env->SetObjectArrayElement(out, 3, requests);
        env->DeleteLocalRef(requests);
        env->DeleteLocalRef(oc);
        jintArray ji = env->NewIntArray(jsize(ints.size()));
        env->SetIntArrayRegion(ji, 0, jsize(ints.size()), ints.data());
        jclass sc = env->FindClass("java/lang/String");
        jobjectArray js = env->NewObjectArray(jsize(strs.size()), sc, nullptr);
        env->DeleteLocalRef(sc);
        for (std::size_t i = 0; i < strs.size(); ++i) {
            if (!strs[i]) continue;
            jstring t = JavaString(env, kiln::foundation::ToUtf16(*strs[i]));
            env->SetObjectArrayElement(js, jsize(i), t);
            env->DeleteLocalRef(t);
        }
        jlongArray jl = env->NewLongArray(jsize(dates.size()));
        env->SetLongArrayRegion(jl, 0, jsize(dates.size()), dates.data());
        env->SetObjectArrayElement(out, 0, ji);
        env->SetObjectArrayElement(out, 1, js);
        env->SetObjectArrayElement(out, 2, jl);
        for (jobject o : { (jobject)ji, (jobject)js, (jobject)jl }) env->DeleteLocalRef(o);
        return out;
    }

    // Scroll capture: the requests in flight.
    std::map<int, kiln::rt::Job> g_ScrollCaptureJobs;
    kiln::ui::ScrollCapture::Candidate g_ScrollCaptureCandidate;

    jintArray ScrollCaptureSearch(JNIEnv* env, jclass) {
        if (!g_Host) return nullptr;
        const auto c = g_Host->app->GetOwner().ScrollCaptureManager().Search();
        if (!c) return nullptr;
        g_ScrollCaptureCandidate = *c;
        const jint v[5] = { c->id, c->viewportBounds.left, c->viewportBounds.top, c->viewportBounds.right, c->viewportBounds.bottom };
        jintArray a = env->NewIntArray(5);
        env->SetIntArrayRegion(a, 0, 5, v);
        return a;
    }

    void ScrollCaptureStart(JNIEnv*, jclass, jint id, jint l, jint t, jint r, jint b) {
        if (!g_Host) return;
        kiln::ui::ScrollCapture::Candidate c{ id, g_ScrollCaptureCandidate.depth, { l, t, r, b } };
        g_Host->app->GetOwner().ScrollCaptureManager().Start(c);
        g_Host->app->RequestFrame();
    }

    kiln::rt::Task<> ScrollCaptureImageTask(int request, kiln::ui::IntRect area) {
        const auto image = co_await g_Host->app->GetOwner().ScrollCaptureManager().ImageRequest(area);
        static jmethodID result = MainEnv()->GetMethodID(MainEnv()->GetObjectClass(g_Host->view), "scrollCaptureImageResult", "(IIIIIII[B)V");
        JNIEnv* e = MainEnv();
        jbyteArray px = nullptr;
        if (!image.rgba.empty()) {
            px = e->NewByteArray(jsize(image.rgba.size()));
            e->SetByteArrayRegion(px, 0, jsize(image.rgba.size()), reinterpret_cast<const jbyte*>(image.rgba.data()));
        }
        e->CallVoidMethod(g_Host->view, result, jint(request), jint(image.rect.left), jint(image.rect.top), jint(image.rect.right),
                          jint(image.rect.bottom), jint(image.width), jint(image.height), px);
        if (px) e->DeleteLocalRef(px);
        kiln::rt::Dispatcher::Main().Post([request] { g_ScrollCaptureJobs.erase(request); });
    }

    void ScrollCaptureImageRequest(JNIEnv*, jclass, jint request, jint l, jint t, jint r, jint b) {
        if (!g_Host) return;
        g_ScrollCaptureJobs[request] = kiln::rt::Launch(kiln::rt::Dispatcher::Main(), ScrollCaptureImageTask(request, { l, t, r, b }));
        g_Host->app->RequestFrame();
    }

    void ScrollCaptureCancel(JNIEnv*, jclass, jint request) { g_ScrollCaptureJobs.erase(request); }

    kiln::rt::Task<> ScrollCaptureEndTask(int request) {
        co_await g_Host->app->GetOwner().ScrollCaptureManager().End();
        static jmethodID ended = MainEnv()->GetMethodID(MainEnv()->GetObjectClass(g_Host->view), "scrollCaptureEnded", "(I)V");
        MainEnv()->CallVoidMethod(g_Host->view, ended, jint(request));
        kiln::rt::Dispatcher::Main().Post([request] { g_ScrollCaptureJobs.erase(request); });
    }

    void ScrollCaptureEnd(JNIEnv*, jclass, jint request) {
        if (!g_Host) return;
        // NonCancellable: the end runs to completion even if a request is cancelled.
        g_ScrollCaptureJobs[request] = kiln::rt::Launch(kiln::rt::Dispatcher::Main(), ScrollCaptureEndTask(request));
        g_Host->app->RequestFrame();
    }

    // Intents as KilnActivityResults passes them: {action, data, type, String[] categories,
    // packageName, className, flags (text), extras bundle arrays, String[] clip URIs}.
    jobjectArray JavaIntent(JNIEnv* env, const kiln::ui::Intent& i) {
        jclass oc = env->FindClass("java/lang/Object");
        jobjectArray out = env->NewObjectArray(9, oc, nullptr);
        env->DeleteLocalRef(oc);
        auto set = [&](int k, jobject o) { env->SetObjectArrayElement(out, k, o); if (o) env->DeleteLocalRef(o); };
        auto str = [&](const std::string& s) -> jobject { return JavaString(env, kiln::foundation::ToUtf16(s)); };
        set(0, i.action.empty() ? nullptr : str(i.action));
        set(1, i.data ? str(*i.data) : nullptr);
        set(2, i.type ? str(*i.type) : nullptr);
        set(3, JavaStrings(env, i.categories));
        set(4, str(i.packageName));
        set(5, str(i.className));
        set(6, env->NewStringUTF(std::to_string(i.flags).c_str()));
        set(7, JavaBundle(env, i.extras));
        set(8, JavaStrings(env, i.clipUris));
        return out;
    }

    std::optional<kiln::ui::Intent> IntentFromJava(JNIEnv* env, jobjectArray a) {
        if (!a) return std::nullopt;
        auto str = [&](int k) -> std::optional<std::string> {
            auto s = static_cast<jstring>(env->GetObjectArrayElement(a, k));
            if (!s) return std::nullopt;
            const char* c = env->GetStringUTFChars(s, nullptr);
            std::string r(c);
            env->ReleaseStringUTFChars(s, c);
            env->DeleteLocalRef(s);
            return r;
        };
        auto strs = [&](int k) {
            std::vector<std::string> out;
            auto arr = static_cast<jobjectArray>(env->GetObjectArrayElement(a, k));
            if (arr) {
                for (auto& s : StringsFromJava(env, arr)) if (s) out.push_back(*s);
                env->DeleteLocalRef(arr);
            }
            return out;
        };
        kiln::ui::Intent i;
        i.action = str(0).value_or("");
        i.data = str(1);
        i.type = str(2);
        i.categories = strs(3);
        i.packageName = str(4).value_or("");
        i.className = str(5).value_or("");
        i.flags = std::stoi(str(6).value_or("0"));
        auto extras = static_cast<jobjectArray>(env->GetObjectArrayElement(a, 7));
        i.extras = BundleFromJava(env, extras);
        if (extras) env->DeleteLocalRef(extras);
        i.clipUris = strs(8);
        return i;
    }

    void SetDirectoriesFromJava(JNIEnv* env, jclass, jstring files, jstring cache, jstring noBackup, jstring package) {
        auto str = [env](jstring s) {
            if (!s) return std::string();
            const char* c = env->GetStringUTFChars(s, nullptr);
            std::string r(c ? c : "");
            if (c) env->ReleaseStringUTFChars(s, c);
            return r;
        };
        kiln::ui::SetAppDirectories(str(files), str(cache), str(noBackup));
        kiln::ui::SetPackageName(str(package));
    }
    void SetProcessAssetsFromJava(JNIEnv* env, jclass, jobject assets) {
        if (!kiln::android::AssetManager()) kiln::android::InstallAssetReader(env, assets);
    }
    void SetFileProviderFromJava(JNIEnv* env, jclass, jobjectArray config) {
        std::vector<std::string> c;
        for (jsize i = 0, n = env->GetArrayLength(config); i < n; ++i) {
            auto s = static_cast<jstring>(env->GetObjectArrayElement(config, i));
            const char* u = env->GetStringUTFChars(s, nullptr);
            c.emplace_back(u ? u : "");
            if (u) env->ReleaseStringUTFChars(s, u);
            env->DeleteLocalRef(s);
        }
        if (c.empty()) return;
        std::vector<std::pair<std::string, std::string>> roots;
        for (std::size_t i = 1; i + 1 < c.size(); i += 2) roots.emplace_back(c[i], c[i + 1]);
        kiln::ui::SetFileProvider(c[0], std::move(roots));
    }
    void SetActivityIntentFromJava(JNIEnv* env, jclass, jobjectArray intent) {
        kiln::ui::SetActivityIntent(IntentFromJava(env, intent));
    }
    void NewIntentFromJava(JNIEnv* env, jclass, jobjectArray intent) {
        if (auto i = IntentFromJava(env, intent)) kiln::ui::DispatchNewIntent(*i);
        if (g_Host && g_Host->app) g_Host->app->RequestFrame();
    }

    void ActivityResultFromJava(JNIEnv* env, jclass, jstring key, jint resultCode, jobjectArray data) {
        if (!g_Host) return;
        const char* c = env->GetStringUTFChars(key, nullptr);
        const std::string k(c);
        env->ReleaseStringUTFChars(key, c);
        g_Host->app->GetOwner().ActivityResults().DispatchActivityResult(k, { resultCode, IntentFromJava(env, data) });
        g_Host->app->RequestFrame();
    }

    // OnDragListener.onDrag.
    jboolean DragEvent(JNIEnv* env, jclass, jint win, jint action, jfloat x, jfloat y, jobjectArray mimes, jstring label, jobjectArray items, jboolean local,
                       jboolean result) {
        WinScope ws(win);
        if (!ws) return false;
        if (!g_Host || action < 1 || action > 6) return JNI_FALSE;
        kiln::ui::DragAndDropEvent e;
        e.action = kiln::ui::DragAndDropEvent::Action(action);
        e.positionInRoot = { x, y };
        for (auto& m : StringsFromJava(env, mimes)) if (m) e.mimeTypes.push_back(*m);
        if (items) {
            const auto parts = StringsFromJava(env, items);
            kiln::ui::ClipEntry clip;
            for (std::size_t i = 0; i + 2 < parts.size(); i += 3) clip.items.push_back({ parts[i], parts[i + 1], parts[i + 2] });
            e.clip = std::move(clip);
            kiln::ui::ClipMetadata meta;
            if (label) {
                const char* c = env->GetStringUTFChars(label, nullptr);
                meta.label = c;
                env->ReleaseStringUTFChars(label, c);
            }
            meta.mimeTypes = e.mimeTypes;
            e.clip->clipMetadata = meta;
            e.metadata = std::move(meta);
        }
        if (local) e.localState = g_LocalDragState;
        e.result = result;
        static jmethodID permissions = env->GetMethodID(env->GetObjectClass(CurView()), "requestDragPermissionsFromNative", "()Z");
        e.requestPermissions = [] { return bool(MainEnv()->CallBooleanMethod(CurView(), permissions)); };
        const bool handled = CurOwner().DragAndDrop().OnDrag(e);
        if (e.action == kiln::ui::DragAndDropEvent::Action::Ended) g_LocalDragState.reset();
        g_Host->app->RequestFrame();
        return jboolean(handled);
    }

    // A pending credential request's outcome.
    void CredentialResult(JNIEnv* env, jclass, jint win, jint id, jstring type, jobjectArray data) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host || !CurOwner().Autofill()) return;
        kiln::ui::Credential c;
        if (type) {
            const char* t = env->GetStringUTFChars(type, nullptr);
            c.type = t;
            env->ReleaseStringUTFChars(type, t);
        }
        c.data = BundleFromJava(env, data);
        CurOwner().Autofill()->OnCredentialResult(id, c);
        g_Host->app->RequestFrame();
    }

    void CredentialError(JNIEnv* env, jclass, jint win, jint id, jstring type, jstring message) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host || !CurOwner().Autofill()) return;
        auto str = [&](jstring s) {
            if (!s) return std::string();
            const char* c = env->GetStringUTFChars(s, nullptr);
            std::string r(c);
            env->ReleaseStringUTFChars(s, c);
            return r;
        };
        CurOwner().Autofill()->OnCredentialError(id, str(type), str(message));
        g_Host->app->RequestFrame();
    }

    // performAutofill: one value (kind: 0 text, 1 toggle, 2 list, 3 date).
    void AutofillPerform(JNIEnv* env, jclass, jint win, jint id, jint kind, jstring text, jint intValue, jlong date) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host || !CurOwner().Autofill()) return;
        kiln::ui::FillableData d;
        d.kind = kiln::ui::FillableData::Kind(std::clamp(int(kind), 0, 3));
        if (text) {
            std::u16string u(std::size_t(env->GetStringLength(text)), u'\0');
            env->GetStringRegion(text, 0, jsize(u.size()), reinterpret_cast<jchar*>(u.data()));
            d.text = kiln::foundation::ToUtf8(u);
        }
        d.toggle = intValue != 0;
        d.listIndex = intValue;
        d.dateMillis = date;
        CurOwner().Autofill()->PerformAutofill(id, d);
        g_Host->app->RequestFrame();
    }
    jboolean A11yFlushBounds(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return false;
        if (!g_Host) return false;
        A11y().FlushBoundsUpdates();
        return A11y().HasPendingBoundsUpdates();
    }
    jboolean A11yCanScroll(JNIEnv*, jclass, jint win, jboolean vertical, jint direction, jfloat x, jfloat y) {
        WinScope ws(win);
        if (!ws) return false;
        return g_Host && A11y().CanScroll(vertical, direction, { x, y });
    }

    // --- content capture and translation ------------------------------------------------------

    kiln::ui::ContentCaptureManager& Capture() { return A11y().ContentCapture(); }

    void CcStart(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        Capture().SetClock([] {
            return std::int64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
        });
        Capture().SetEnabled(true);
        Capture().OnStart();
    }
    void CcStop(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return; if (g_Host) Capture().OnStop(); }
    void CcCheck(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return; if (g_Host) Capture().CheckForChanges(); }
    void CcFlush(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return; if (g_Host) Capture().FlushBuffered(); }

    // Per event: kind (0 appear, 1 disappear, 2 text, 3 flush), id, parent, index, has text
    // size, text size (float bits), left, top, width, height, timestamp (high, low), className,
    // text, contentDescription, testTag (string indices).
    jintArray CcTakeEvents(JNIEnv* env, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return nullptr;
        g_A11yStrings.clear();
        std::vector<jint> d;
        if (!g_Host) return IntArray(env, d);
        for (const auto& e : Capture().TakeEvents()) {
            d.insert(d.end(), { jint(e.kind), e.id, e.parent, e.index, e.textSizePx ? 1 : 0, FloatBits(e.textSizePx.value_or(0)),
                                e.left, e.top, e.width, e.height, jint(e.timestamp >> 32), jint(e.timestamp & 0xffffffff) });
            d.push_back(A11yString(e.className));
            d.push_back(A11yString(e.text));
            d.push_back(A11yString(e.contentDescription));
            d.push_back(A11yString(e.testTag));
        }
        return IntArray(env, d);
    }

    // The text to translate per id (null: none).
    jobjectArray CcTranslationRequests(JNIEnv* env, jclass, jint win, jintArray ids) {
        WinScope ws(win);
        if (!ws) return nullptr;
        std::vector<int> v(std::size_t(env->GetArrayLength(ids)));
        env->GetIntArrayRegion(ids, 0, jsize(v.size()), v.data());
        g_A11yStrings.assign(v.size(), std::nullopt);
        if (g_Host)
            for (const auto& [id, text] : Capture().TranslationRequests(v))
                for (std::size_t i = 0; i < v.size(); ++i) if (v[i] == id) g_A11yStrings[i] = text;
        return A11yStrings(env, nullptr, win);
    }
    void CcTranslationResponses(JNIEnv* env, jclass, jint win, jintArray ids, jobjectArray texts) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        std::vector<int> v(std::size_t(env->GetArrayLength(ids)));
        env->GetIntArrayRegion(ids, 0, jsize(v.size()), v.data());
        std::vector<std::pair<int, std::string>> r;
        for (std::size_t i = 0; i < v.size(); ++i) {
            auto t = static_cast<jstring>(env->GetObjectArrayElement(texts, jsize(i)));
            if (!t) continue;
            r.emplace_back(v[i], kiln::foundation::ToUtf8(FromJava(env, t)));
            env->DeleteLocalRef(t);
        }
        Capture().TranslationResponses(r);
        g_Host->app->RequestFrame();
    }
    // 0 show, 1 hide, 2 clear.
    void CcTranslation(JNIEnv*, jclass, jint win, jint mode) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        if (mode == 0) Capture().OnShowTranslation();
        else if (mode == 1) Capture().OnHideTranslation();
        else Capture().OnClearTranslation();
        g_Host->app->RequestFrame();
    }

    void SetViewConfiguration(JNIEnv*, jclass, jlong longPress, jlong doubleTap, jfloat touchSlop,
                              jfloat maxFling, jfloat minFling, jfloat handwritingSlop, jfloat handwritingLineMargin) {
        if (!g_Host) return;
        kiln::ui::ViewConfiguration c = g_Host->app->GetOwner().Config();
        c.longPressTimeoutMillis = longPress;
        c.doubleTapTimeoutMillis = doubleTap;
        c.touchSlop = touchSlop;
        c.maximumFlingVelocity = maxFling;
        c.minimumFlingVelocity = minFling;
        c.handwritingSlop = handwritingSlop;
        c.handwritingGestureLineMargin = handwritingLineMargin;
        g_Host->app->GetOwner().SetViewConfiguration(c);
    }

    void SurfaceCreated(JNIEnv* env, jclass, jint win, jobject surface) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        if (Win* w = ws.w; w->appWindow) {
            w->nativeWindow = ANativeWindow_fromSurface(env, surface);
            w->surface.Reset(w->nativeWindow);
            g_Host->app->WindowSurfaceCreated(w->appWindow, w->surface);
            w->shown = true;
            if (auto f = std::move(w->onShown)) f();   // the content's animations start now
            return;
        }
        g_Host->window = ANativeWindow_fromSurface(env, surface);
        g_Host->appliedFrameRate = 0;   // a new surface has no frame rate set
        g_Host->surface.Reset(g_Host->window);
        g_Host->app->SurfaceCreated(g_Host->surface);
    }

    void SurfaceChanged(JNIEnv*, jclass, jint win, jint width, jint height) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        if (ws.w->appWindow) { g_Host->app->WindowSurfaceResized(ws.w->appWindow, std::uint32_t(width), std::uint32_t(height)); return; }
        g_Host->app->SurfaceResized(std::uint32_t(width), std::uint32_t(height));
    }

    void ViewSizeChanged(JNIEnv*, jclass, jint win, jint width, jint height) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        g_Host->app->ViewResized(ws.w->appWindow, std::uint32_t(width), std::uint32_t(height));
    }

    // SurfaceHolder.Callback2.surfaceRedrawNeededAsync: the next frame presented on the window's
    // surface lets it show (KilnView.framePresented).
    void RedrawNeeded(JNIEnv*, jclass, jint win) {
        Win* w = WinOf(win);
        if (!w || !g_Host) return;
        w->redrawNeeded = true;
        g_Host->app->RequestFrame();
    }

    void SetInputMode(JNIEnv*, jclass, jint win, jboolean touch) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        CurOwner().SetInputMode(touch ? kiln::ui::InputMode::Touch : kiln::ui::InputMode::Keyboard);
        g_Host->app->RequestFrame();
    }

    // Activity destroyed: dispose the composition and everything bound to the old view (Compose
    // disposes its composition with the activity; a new activity gets a fresh kiln_main).
    void Destroy(JNIEnv* env, jclass) {
        if (!g_Host) return;
        ALooper* looper = ALooper_forThread();
        ALooper_removeFd(looper, g_Host->eventFd);
        ALooper_removeFd(looper, g_Host->timerFd);
        g_Host->visible = false;
        g_A11yStrings.clear();
        if (g_Host->window) { SurfaceDestroyed(env, nullptr, 0); }
        // Embedded surfaces' frames are GPU textures: they go while the device does not (the
        // composition's teardown comes after the device's), and the host goes with them.
        ReleaseExternalSurfaces();
        g_Host->app.reset();
        kiln::ui::BackDispatcher::Main().onHasEnabledChanged = nullptr;
        kiln::ui::BackDispatcher::Main().onTitleChanged = nullptr;
        auto& d = kiln::rt::Dispatcher::Main();
        d.wake = nullptr;
        d.SetRemoteWake(nullptr);
        d.requestFrame = nullptr;
        kiln::jvm::HostDetached();   // a bridged Service keeps the dispatcher running
        g_Host->text.reset();
        close(g_Host->eventFd);
        close(g_Host->timerFd);
        g_Wins.clear();
        g_CurWin = nullptr;
        env->DeleteGlobalRef(g_Host->view);
        delete g_Host;
        g_Host = nullptr;
    }

    // --- external surfaces (AndroidExternalSurface): KilnView makes them -------------------------

    // The ANativeWindow each live external surface was handed out as, by window and id.
    std::map<std::pair<int, int>, ANativeWindow*> g_ExternalWindows;

    // Embedded surfaces (AndroidEmbeddedExternalSurface): an AImageReader each, whose window the
    // app renders into; kiln imports the latest image as a texture when it draws and keeps the
    // last few until the GPU is surely done with them (an image goes back to the producer when
    // freed). A new size is a new reader, so the app gets a new surface.
    struct EmbeddedFrame {
        AImage* image = nullptr;
        std::unique_ptr<kiln::AtlasPage> page;
    };
    struct EmbeddedSurface {
        std::pair<int, int> key;                 // window, id: the listener's context
        AImageReader* reader = nullptr;
        ANativeWindow* window = nullptr;         // the reader's
        int width = 0, height = 0;
        bool pending = false;                    // an image arrived since the last draw
        std::deque<EmbeddedFrame> frames;        // newest last
    };
    std::map<std::pair<int, int>, std::unique_ptr<EmbeddedSurface>> g_Embedded;
    constexpr std::size_t kEmbeddedFramesKept = 4;   // past any frame in flight
    constexpr int kEmbeddedReaderImages = 6;          // the kept ones, one being acquired, one being written

    void FreeEmbeddedFrame(EmbeddedFrame& f) {
        if (f.page && g_Host->app) g_Host->app->ForgetPage(f.page.get());
        f.page.reset();
        if (f.image) AImage_delete(f.image);
        f.image = nullptr;
    }

    void DestroyEmbedded(EmbeddedSurface& e, Win* w) {
        if (!e.reader) return;
        if (w) w->owner->DispatchExternalSurfaceDestroyed(e.key.second, kiln::ui::PlatformSurface{ e.window });
        AImageReader_setImageListener(e.reader, nullptr);
        if (g_Host->app) g_Host->app->WaitGpuIdle();
        for (auto& f : e.frames) FreeEmbeddedFrame(f);
        e.frames.clear();
        AImageReader_delete(e.reader);
        e.reader = nullptr;
        e.window = nullptr;
        e.pending = false;
    }

    void OnEmbeddedImage(void* context, AImageReader*) {
        // On the reader's thread: the rest happens on the main one.
        const auto key = static_cast<EmbeddedSurface*>(context)->key;
        if (!g_Host->app) return;
        g_Host->app->Dispatcher().PostFromAnyThread([key] {
            auto it = g_Embedded.find(key);
            if (it == g_Embedded.end() || !it->second->reader) return;
            it->second->pending = true;
            if (Win* w = WinOf(key.first)) w->owner->DispatchExternalSurfaceFrameAvailable(key.second);
            g_Host->app->RequestFrame();
        });
    }

    void ReleaseExternalSurfaces() {
        for (auto& [key, e] : g_Embedded) DestroyEmbedded(*e, WinOf(key.first));
        g_Embedded.clear();
        for (auto& [id, w] : g_Wins) if (w->owner) w->owner->SetExternalSurfaceHost({});
    }

    void PlaceEmbedded(Win* w, int id, const kiln::ui::ExternalSurfaceConfig& c) {
        auto& slot = g_Embedded[{ w->id, id }];
        if (!slot) {
            slot = std::make_unique<EmbeddedSurface>();
            slot->key = { w->id, id };
        }
        EmbeddedSurface& e = *slot;
        const int bw = c.fixedSize.width > 0 ? c.fixedSize.width : c.bounds.Width();
        const int bh = c.fixedSize.height > 0 ? c.fixedSize.height : c.bounds.Height();
        if (bw <= 0 || bh <= 0) return;
        if (e.reader && (bw != e.width || bh != e.height)) DestroyEmbedded(e, w);
        if (e.reader) return;
        if (AImageReader_newWithUsage(bw, bh, AIMAGE_FORMAT_PRIVATE, AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE, kEmbeddedReaderImages, &e.reader) != AMEDIA_OK) {
            e.reader = nullptr;
            __android_log_print(ANDROID_LOG_WARN, "kiln", "embedded surface: no image reader for %dx%d", bw, bh);
            return;
        }
        AImageReader_ImageListener listener{ &e, &OnEmbeddedImage };
        AImageReader_setImageListener(e.reader, &listener);
        AImageReader_getWindow(e.reader, &e.window);
        e.width = bw;
        e.height = bh;
        w->owner->DispatchExternalSurfaceCreated(id, kiln::ui::PlatformSurface{ e.window }, bw, bh);
    }

    std::optional<kiln::ui::ExternalFrame> EmbeddedFrameOf(Win* w, int id) {
        auto it = g_Embedded.find({ w->id, id });
        if (it == g_Embedded.end() || !it->second->reader) return std::nullopt;
        EmbeddedSurface& e = *it->second;
        if (e.pending) {
            e.pending = false;
            AImage* image = nullptr;
            if (AImageReader_acquireLatestImage(e.reader, &image) == AMEDIA_OK && image) {
                AHardwareBuffer* buffer = nullptr;
                AImage_getHardwareBuffer(image, &buffer);
                auto page = buffer ? g_Host->app->ImportHardwareBuffer(buffer) : nullptr;
                if (page) {
                    e.frames.push_back({ image, std::move(page) });
                    while (e.frames.size() > kEmbeddedFramesKept) {
                        FreeEmbeddedFrame(e.frames.front());
                        e.frames.pop_front();
                    }
                } else {
                    AImage_delete(image);
                }
            }
        }
        if (e.frames.empty()) return std::nullopt;
        const auto& f = e.frames.back();
        return kiln::ui::ExternalFrame{ f.page.get(), int(f.page->Width()), int(f.page->Height()) };
    }

    void InstallExternalSurfaceHost(JNIEnv* env, Win* w) {
        jclass cls = env->GetObjectClass(w->view);
        static jmethodID place = env->GetMethodID(cls, "externalSurface", "(IIIIIIIZIZZZ)V");
        static jmethodID release = env->GetMethodID(cls, "releaseExternalSurface", "(I)V");
        env->DeleteLocalRef(cls);
        auto push = [w](int id, const kiln::ui::ExternalSurfaceConfig& c) {
            if (c.embedded) return PlaceEmbedded(w, id, c);
            MainEnv()->CallVoidMethod(w->view, place, id, c.bounds.left, c.bounds.top, c.bounds.right, c.bounds.bottom, c.fixedSize.width,
                                      c.fixedSize.height, jboolean(c.opaque), c.zOrder, jboolean(c.secure), jboolean(c.embedded), jboolean(c.visible));
        };
        kiln::ui::ExternalSurfaceHost host;
        host.create = push;
        host.update = push;
        host.release = [w](int id) {
            if (auto it = g_Embedded.find({ w->id, id }); it != g_Embedded.end()) {
                DestroyEmbedded(*it->second, w);
                g_Embedded.erase(it);
                return;
            }
            MainEnv()->CallVoidMethod(w->view, release, id);
        };
        host.frame = [w](int id) { return EmbeddedFrameOf(w, id); };
        w->owner->SetExternalSurfaceHost(std::move(host));
    }

    // --- AndroidView: the window's KilnInteropViews holds the Views ------------------------------

    struct InteropMethods {
        jmethodID interop, context, create, view, release, measure, intrinsic, place, target, touch, interaction;
        jmethodID createChild, configureChild, childInfo, showChild;
    };
    InteropMethods g_Interop{};

    void InstallInteropViewHost(JNIEnv* env, Win* w) {
        if (!g_Interop.interop) {
            jclass vc = env->GetObjectClass(w->view);
            g_Interop.interop = env->GetMethodID(vc, "interop", "()Ldev/kiln/KilnInteropViews;");
            g_Interop.context = env->GetMethodID(vc, "getContext", "()Landroid/content/Context;");
            env->DeleteLocalRef(vc);
            jclass ic = env->FindClass("dev/kiln/KilnInteropViews");
            g_Interop.create = env->GetMethodID(ic, "create", "(ILandroid/view/View;)Z");
            g_Interop.view = env->GetMethodID(ic, "view", "(I)Landroid/view/View;");
            g_Interop.release = env->GetMethodID(ic, "release", "(I)V");
            g_Interop.measure = env->GetMethodID(ic, "measure", "(IIIII)J");
            g_Interop.intrinsic = env->GetMethodID(ic, "intrinsic", "(III)J");
            g_Interop.place = env->GetMethodID(ic, "place", "(IIIIIZ)V");
            g_Interop.target = env->GetMethodID(ic, "target", "(ILandroid/view/Surface;)V");
            g_Interop.touch = env->GetMethodID(ic, "touch", "(IFFZ)Z");
            g_Interop.interaction = env->GetMethodID(ic, "setInteractionEnabled", "(IZ)V");
            g_Interop.createChild = env->GetMethodID(ic, "createChildSurface", "(IIII)V");
            g_Interop.configureChild = env->GetMethodID(ic, "configureChildSurface", "(IIII)V");
            g_Interop.childInfo = env->GetMethodID(ic, "childSurfaceInfo", "(I)[Ljava/lang/Object;");
            g_Interop.showChild = env->GetMethodID(ic, "showChildSurface", "(ILandroid/view/SurfaceControlViewHost$SurfacePackage;)V");
            env->DeleteLocalRef(ic);
        }
        // The holder container is made on first use, so windows without Views have none.
        struct Interop {
            JNIEnv* env;
            jobject object;
            explicit Interop(Win* w) : env(MainEnv()), object(env->CallObjectMethod(w->view, g_Interop.interop)) {}
            ~Interop() {
                if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
                if (object) env->DeleteLocalRef(object);
            }
        };
        auto unpack = [](jlong v) { return kiln::ui::IntSize{ int(std::uint64_t(v) >> 32), int(std::uint32_t(v)) }; };
        kiln::ui::InteropViewHost host;
        host.create = [w](int id, const kiln::ui::InteropViewFactory& factory) {
            Interop i(w);
            jobject context = i.env->CallObjectMethod(w->view, g_Interop.context);
            auto view = static_cast<jobject>(factory(i.env, context));
            i.env->DeleteLocalRef(context);
            if (i.env->ExceptionCheck()) { i.env->ExceptionDescribe(); i.env->ExceptionClear(); }
            if (!view) return false;
            const bool ok = i.env->CallBooleanMethod(i.object, g_Interop.create, jint(id), view);
            i.env->DeleteLocalRef(view);
            return ok;
        };
        host.with = [w](int id, const kiln::ui::InteropViewBlock& block) {
            Interop i(w);
            jobject view = i.env->CallObjectMethod(i.object, g_Interop.view, jint(id));
            if (!view) return;
            block(i.env, view);
            i.env->DeleteLocalRef(view);
        };
        host.release = [w](int id) { Interop i(w); i.env->CallVoidMethod(i.object, g_Interop.release, jint(id)); };
        host.setInteractionEnabled = [w](int id, bool enabled) {
            Interop i(w);
            i.env->CallVoidMethod(i.object, g_Interop.interaction, jint(id), jboolean(enabled));
        };
        host.measure = [w, unpack](int id, const kiln::ui::Constraints& c) {
            Interop i(w);
            return unpack(i.env->CallLongMethod(i.object, g_Interop.measure, jint(id), jint(c.minWidth), jint(c.maxWidth), jint(c.minHeight), jint(c.maxHeight)));
        };
        host.intrinsic = [w, unpack](int id, int width, int height) {
            Interop i(w);
            return unpack(i.env->CallLongMethod(i.object, g_Interop.intrinsic, jint(id), jint(width), jint(height)));
        };
        host.place = [w](int id, kiln::ui::IntRect r, bool visible) {
            Interop i(w);
            i.env->CallVoidMethod(i.object, g_Interop.place, jint(id), jint(r.left), jint(r.top), jint(r.right), jint(r.bottom), jboolean(visible));
        };
        host.target = [w](int id, kiln::ui::PlatformSurface surface, int, int) {
            Interop i(w);
            jobject s = surface.nativeWindow ? ANativeWindow_toSurface(i.env, static_cast<ANativeWindow*>(surface.nativeWindow)) : nullptr;
            i.env->CallVoidMethod(i.object, g_Interop.target, jint(id), s);
            if (s) i.env->DeleteLocalRef(s);
        };
        host.touch = [w](int id, kiln::ui::Offset origin, bool cancel) {
            Interop i(w);
            return bool(i.env->CallBooleanMethod(i.object, g_Interop.touch, jint(id), jfloat(origin.x), jfloat(origin.y), jboolean(cancel)));
        };
        host.childSurface.create = [w](int id, int zOrder, kiln::ui::IntSize fixed) {
            Interop i(w);
            i.env->CallVoidMethod(i.object, g_Interop.createChild, jint(id), jint(zOrder), jint(fixed.width), jint(fixed.height));
        };
        host.childSurface.configure = [w](int id, int zOrder, kiln::ui::IntSize fixed) {
            Interop i(w);
            i.env->CallVoidMethod(i.object, g_Interop.configureChild, jint(id), jint(zOrder), jint(fixed.width), jint(fixed.height));
        };
        host.childSurface.info = [w](int id) -> std::optional<kiln::ui::ChildSurfaceInfo> {
            Interop i(w);
            auto parts = static_cast<jobjectArray>(i.env->CallObjectMethod(i.object, g_Interop.childInfo, jint(id)));
            if (i.env->ExceptionCheck() || !parts) return std::nullopt;
            const auto keep = [&](jobject local) {
                std::shared_ptr<void> ref;
                if (local) ref.reset(i.env->NewGlobalRef(local), [](void* r) { MainEnv()->DeleteGlobalRef(static_cast<jobject>(r)); });
                if (local) i.env->DeleteLocalRef(local);
                return ref;
            };
            kiln::ui::ChildSurfaceInfo out;
            out.hostToken = keep(i.env->GetObjectArrayElement(parts, 0));
            out.inputTransferToken = keep(i.env->GetObjectArrayElement(parts, 1));
            out.display = keep(i.env->GetObjectArrayElement(parts, 2));
            out.context = keep(i.env->CallObjectMethod(w->view, g_Interop.context));
            out.env = i.env;
            i.env->DeleteLocalRef(parts);
            return out;
        };
        host.childSurface.show = [w](int id, void* package) {
            Interop i(w);
            i.env->CallVoidMethod(i.object, g_Interop.showChild, jint(id), static_cast<jobject>(package));
        };
        host.childSurface.releasePackage = [](void* package) {
            JNIEnv* e = MainEnv();
            auto p = static_cast<jobject>(package);
            jclass c = e->GetObjectClass(p);
            e->CallVoidMethod(p, e->GetMethodID(c, "release", "()V"));
            if (e->ExceptionCheck()) { e->ExceptionDescribe(); e->ExceptionClear(); }
            e->DeleteLocalRef(c);
        };
        w->owner->SetInteropViewHost(std::move(host));
    }

    kiln::ui::InteropViewClient* InteropClient(jint id, WinScope& ws) {
        if (!ws) return nullptr;
        return ws.w->owner->InteropViewClientOf(id);
    }
    void InteropRequestLayout(JNIEnv*, jclass, jint win, jint id) {
        WinScope ws(win);
        if (auto* c = InteropClient(id, ws)) { c->OnRequestRemeasure(); g_Host->app->RequestFrame(); }
    }
    void InteropSurfaceHoles(JNIEnv* env, jclass, jint win, jint id, jintArray rects) {
        WinScope ws(win);
        auto* c = InteropClient(id, ws);
        if (!c) return;
        std::vector<kiln::ui::IntRect> holes;
        if (rects) {
            const jsize n = env->GetArrayLength(rects);
            std::vector<jint> v(static_cast<std::size_t>(n));
            env->GetIntArrayRegion(rects, 0, n, v.data());
            for (std::size_t i = 0; i + 3 < v.size(); i += 4) holes.push_back({ v[i], v[i + 1], v[i + 2], v[i + 3] });
        }
        c->OnSurfaceHoles(std::move(holes));
        g_Host->app->RequestFrame();
    }
    void ChildSurfaceAttached(JNIEnv*, jclass, jint win, jint id, jboolean attached) {
        WinScope ws(win);
        if (auto* c = InteropClient(id, ws)) { c->OnWindowAttached(attached); g_Host->app->RequestFrame(); }
    }
    void InteropDisallowIntercept(JNIEnv*, jclass, jint win, jint id, jboolean disallow) {
        WinScope ws(win);
        if (auto* c = InteropClient(id, ws)) c->OnRequestDisallowInterceptTouchEvent(disallow);
    }
    void InteropRequestRectangle(JNIEnv*, jclass, jint win, jint id, jint l, jint t, jint r, jint b) {
        WinScope ws(win);
        if (auto* c = InteropClient(id, ws)) { c->OnRequestRectangleOnScreen({ float(l), float(t), float(r), float(b) }); g_Host->app->RequestFrame(); }
    }
    jintArray InteropNestedPreScroll(JNIEnv* env, jclass, jint win, jint id, jint dx, jint dy, jboolean touch) {
        WinScope ws(win);
        auto* c = InteropClient(id, ws);
        const kiln::ui::IntOffset r = c ? c->OnNestedPreScroll(dx, dy, touch) : kiln::ui::IntOffset{};
        if (c && (r.x || r.y)) g_Host->app->RequestFrame();
        return IntArray(env, { r.x, r.y });
    }
    jintArray InteropNestedScroll(JNIEnv* env, jclass, jint win, jint id, jint dxc, jint dyc, jint dxu, jint dyu, jboolean touch) {
        WinScope ws(win);
        auto* c = InteropClient(id, ws);
        const kiln::ui::IntOffset r = c ? c->OnNestedScroll(dxc, dyc, dxu, dyu, touch) : kiln::ui::IntOffset{};
        if (c && (r.x || r.y)) g_Host->app->RequestFrame();
        return IntArray(env, { r.x, r.y });
    }
    void InteropNestedFling(JNIEnv*, jclass, jint win, jint id, jfloat vx, jfloat vy, jboolean consumed, jboolean pre) {
        WinScope ws(win);
        auto* c = InteropClient(id, ws);
        if (!c) return;
        if (pre) c->OnNestedPreFling(vx, vy);
        else c->OnNestedFling(vx, vy, consumed);
        g_Host->app->RequestFrame();
    }
    jint A11yInteropView(JNIEnv*, jclass, jint win, jint virtualId) {
        WinScope ws(win);
        if (!ws) return 0;
        kiln::ui::LayoutNode* node = ws.w->owner->FindBySemanticsId(virtualId);
        return node ? ws.w->owner->InteropViewOf(node) : 0;
    }

    void ExternalSurfaceCreated(JNIEnv* env, jclass, jint win, jint id, jobject surface, jint width, jint height) {
        WinScope ws(win);
        if (!ws.w) return;
        ANativeWindow* window = ANativeWindow_fromSurface(env, surface);   // our reference until destroyed
        if (!window) return;
        auto& slot = g_ExternalWindows[{ int(win), int(id) }];
        if (slot) ANativeWindow_release(slot);
        slot = window;
        ws.w->owner->DispatchExternalSurfaceCreated(id, kiln::ui::PlatformSurface{ window }, width, height);
        g_Host->app->RequestFrame();
    }

    void ExternalSurfaceChanged(JNIEnv*, jclass, jint win, jint id, jint width, jint height) {
        WinScope ws(win);
        auto it = g_ExternalWindows.find({ int(win), int(id) });
        if (!ws.w || it == g_ExternalWindows.end()) return;
        ws.w->owner->DispatchExternalSurfaceChanged(id, kiln::ui::PlatformSurface{ it->second }, width, height);
    }

    void ExternalSurfaceDestroyed(JNIEnv*, jclass, jint win, jint id) {
        WinScope ws(win);
        auto it = g_ExternalWindows.find({ int(win), int(id) });
        if (it == g_ExternalWindows.end()) return;
        ANativeWindow* window = it->second;
        g_ExternalWindows.erase(it);
        if (ws.w) ws.w->owner->DispatchExternalSurfaceDestroyed(id, kiln::ui::PlatformSurface{ window });
        ANativeWindow_release(window);
    }

    void SurfaceDestroyed(JNIEnv*, jclass, jint win) {
        WinScope ws(win);
        if (!ws) return;
        if (!g_Host) return;
        if (Win* w = ws.w; w->appWindow) {
            if (g_Host->app) g_Host->app->WindowSurfaceDestroyed(w->appWindow);
            w->surface.Reset(nullptr);
            if (w->nativeWindow) ANativeWindow_release(w->nativeWindow);
            w->nativeWindow = nullptr;
            return;
        }
        g_Host->app->SurfaceDestroyed();
        g_Host->surface.Reset(nullptr);
        if (g_Host->window) ANativeWindow_release(g_Host->window);
        g_Host->window = nullptr;
    }

}

namespace kiln::android {
    jobject CurrentCameraView() { return g_Host ? CurView() : nullptr; }
    // KilnBundles' arrays for other JNI modules.
    jobjectArray BundleToJavaArrays(JNIEnv* env, const kiln::ui::Bundle& b) { return JavaBundle(env, b); }
    kiln::ui::Bundle BundleFromJavaArrays(JNIEnv* env, jobjectArray b) { return BundleFromJava(env, b); }
}

// The parts this app has of those installed as it loads (kiln/PlatformPart.h). The linker makes the
// list from the entries that are left, and its ends; without entries both are null.
extern "C" {
    [[gnu::weak, gnu::visibility("hidden")]] extern const KilnStartPart __start_kiln_start_parts[];
    [[gnu::weak, gnu::visibility("hidden")]] extern const KilnStartPart __stop_kiln_start_parts[];
}

// kiln's registration of its natives. JNI_OnLoad below calls it; an app whose linker hides C
// symbols (a Rust cdylib) defines its own exported JNI_OnLoad that calls this, which replaces
// the weak one.
extern "C" JNIEXPORT jint kiln_jni_onload(JavaVM* vm) {
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass cls = env->FindClass("dev/kiln/KilnNative");
    if (!cls) return JNI_ERR;
    static const JNINativeMethod methods[] = {
        { "create", "(Ldev/kiln/KilnView;Ldev/kiln/KilnText;Landroid/content/res/AssetManager;FF[B)V", reinterpret_cast<void*>(&Create) },
        { "setVisible", "(Z)V", reinterpret_cast<void*>(&SetVisible) },
        { "lifecycleEvent", "(I)V", reinterpret_cast<void*>(&LifecycleEvent) },
        { "setCacheDir", "(Ljava/lang/String;)V", reinterpret_cast<void*>(&SetCacheDir) },
        { "setDensity", "(FF)V", reinterpret_cast<void*>(&SetDensity) },
        { "setFontWeightAdjustment", "(I)V", reinterpret_cast<void*>(&SetFontWeightAdjustment) },
        { "setConfiguration", "([IF[Ljava/lang/String;[I[I)V", reinterpret_cast<void*>(&SetConfiguration) },
        { "set24HourFormat", "(Z)V", reinterpret_cast<void*>(&Set24HourFormat) },
        { "flagSecureChanged", "(Z)V", reinterpret_cast<void*>(&FlagSecureChanged) },
        { "fontsChanged", "()V", reinterpret_cast<void*>(&FontsChanged) },
        { "trimMemory", "(I)V", reinterpret_cast<void*>(&TrimMemory) },
        { "keepSplashScreen", "(J)Z", reinterpret_cast<void*>(&KeepSplashScreen) },
        { "setHighContrastText", "(ZZ)V", reinterpret_cast<void*>(&SetHighContrastText) },
        { "pictureInPictureModeChanged", "(Z)V", reinterpret_cast<void*>(&PictureInPictureModeChanged) },
        { "pictureInPictureActionClicked", "(Ljava/lang/String;)V", reinterpret_cast<void*>(&PictureInPictureActionClicked) },
        { "pictureInPictureUiStateChanged", "(ZZ)V", reinterpret_cast<void*>(&PictureInPictureUiStateChanged) },
        { "multiWindowModeChanged", "(Z)V", reinterpret_cast<void*>(&MultiWindowModeChanged) },
        { "setDisplayFolds", "(I[I)V", reinterpret_cast<void*>(&SetDisplayFolds) },
        { "textToolbarItem", "(II)V", reinterpret_cast<void*>(&TextToolbarItem) },
        { "textToolbarDestroyed", "(I)V", reinterpret_cast<void*>(&TextToolbarDestroyed) },
        { "classifierResult", "(IZIII[Ljava/lang/String;Z)V", reinterpret_cast<void*>(&ClassifierResult) },
        { "spellCheckResult", "(I[I[Ljava/lang/String;)V", reinterpret_cast<void*>(&SpellCheckResult) },
        { "setAnimationScale", "(F)V", reinterpret_cast<void*>(&SetAnimationScale) },
        { "setPasswordVisibility", "(I)V", reinterpret_cast<void*>(&SetPasswordVisibility) },
        { "updateInputDevice", "(IIZII)V", reinterpret_cast<void*>(&UpdateInputDevice) },
        { "clearInputDevices", "(I)V", reinterpret_cast<void*>(&ClearInputDevices) },
        { "setAccessibilityServices", "(ZZZZ)V", reinterpret_cast<void*>(&SetAccessibilityServices) },
        { "setLayoutDirection", "(Z)V", reinterpret_cast<void*>(&SetLayoutDirection) },
        { "touchEvent", "(IIIJ[I[F[IIIIFF[J[F[FI[FFF)V", reinterpret_cast<void*>(&TouchEvent) },
        { "keyEvent", "(IIIIIIJI)Z", reinterpret_cast<void*>(&KeyEvent) },
        { "keyEventPreIme", "(IIIIIIJI)Z", reinterpret_cast<void*>(&KeyEventPreIme) },
        { "rotary", "(IFFJI)Z", reinterpret_cast<void*>(&Rotary) },
        { "indirectPointer", "(IIIJ[I[F[F[J[FI)Z", reinterpret_cast<void*>(&IndirectPointer) },
        { "indirectFling", "(IZ)V", reinterpret_cast<void*>(&IndirectFling) },
        { "focusedRect", "(I)[F", reinterpret_cast<void*>(&FocusedRect) },
        { "hasFocusableContent", "(I)Z", reinterpret_cast<void*>(&HasFocusableContent) },
        { "focusSearch", "(IIFFFF)[F", reinterpret_cast<void*>(&FocusSearch) },
        { "isBetterFocusCandidate", "(I[F[F[F)Z", reinterpret_cast<void*>(&IsBetterFocusCandidate) },
        { "hostRequestFocus", "(IIZFFFFZ)Z", reinterpret_cast<void*>(&HostRequestFocus) },
        { "viewSizeChanged", "(III)V", reinterpret_cast<void*>(&ViewSizeChanged) },
        { "setInputMode", "(IZ)V", reinterpret_cast<void*>(&SetInputMode) },
        { "redrawNeeded", "(I)V", reinterpret_cast<void*>(&RedrawNeeded) },
        { "hostFocusChanged", "(IZ)V", reinterpret_cast<void*>(&HostFocusChanged) },
        { "windowFocusChanged", "(IZ)V", reinterpret_cast<void*>(&WindowFocusChanged) },
        { "setShadowLight", "(IFFFFFF)V", reinterpret_cast<void*>(&SetShadowLight) },
        { "setWindowInsets", "(I[I)V", reinterpret_cast<void*>(&SetWindowInsets) },
        { "insetsControlReady", "(I[I)V", reinterpret_cast<void*>(&InsetsControlReady) },
        { "insetsControlEnded", "(I)V", reinterpret_cast<void*>(&InsetsControlEnded) },
        { "setInsetsAnimation", "(IIZ[IFFJ)V", reinterpret_cast<void*>(&SetInsetsAnimation) },
        { "imeBeginBatchEdit", "(I)Z", reinterpret_cast<void*>(&ImeBeginBatchEdit) },
        { "imeEndBatchEdit", "(I)Z", reinterpret_cast<void*>(&ImeEndBatchEdit) },
        { "imeCommitText", "(ILjava/lang/String;IZ)V", reinterpret_cast<void*>(&ImeCommitText) },
        { "imeSetComposingText", "(ILjava/lang/String;I[I[Ljava/lang/String;Z)V", reinterpret_cast<void*>(&ImeSetComposingText) },
        { "imeRequestCursorUpdates", "(II)V", reinterpret_cast<void*>(&ImeRequestCursorUpdates) },
        { "imePerformHandwritingGesture", "(I[FLjava/lang/String;Ljava/lang/String;)I", reinterpret_cast<void*>(&ImePerformHandwritingGesture) },
        { "imePreviewHandwritingGesture", "(I[F)Z", reinterpret_cast<void*>(&ImePreviewHandwritingGesture) },
        { "imeCancelHandwritingPreview", "(I)V", reinterpret_cast<void*>(&ImeCancelHandwritingPreview) },
        { "imeCommitContent", "(ILjava/lang/String;[Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;I)Z", reinterpret_cast<void*>(&ImeCommitContent) },
        { "imeSetComposingRegion", "(III)V", reinterpret_cast<void*>(&ImeSetComposingRegion) },
        { "imeFinishComposingText", "(I)V", reinterpret_cast<void*>(&ImeFinishComposingText) },
        { "imeDeleteSurroundingText", "(IIIZ)V", reinterpret_cast<void*>(&ImeDeleteSurroundingText) },
        { "imeSetSelection", "(III)V", reinterpret_cast<void*>(&ImeSetSelection) },
        { "imePerformEditorAction", "(II)V", reinterpret_cast<void*>(&ImePerformEditorAction) },
        { "imeGetText", "(I)Ljava/lang/String;", reinterpret_cast<void*>(&ImeGetText) },
        { "imeGetSelection", "(I)[I", reinterpret_cast<void*>(&ImeGetSelection) },
        { "backEvent", "(ZFFFIJ)V", reinterpret_cast<void*>(&BackEventJni) },
        { "backCancelled", "()V", reinterpret_cast<void*>(&BackCancelled) },
        { "backInvoked", "()V", reinterpret_cast<void*>(&BackInvoked) },
        { "a11ySetEnabled", "(IZLjava/lang/String;)V", reinterpret_cast<void*>(&A11ySetEnabled) },
        { "a11yNodeInfo", "(II)[I", reinterpret_cast<void*>(&A11yNodeInfo) },
        { "volition", "([I[Ljava/lang/String;[ILjava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;", reinterpret_cast<void*>(&VolitionCall) },
        { "a11yStrings", "(I)[Ljava/lang/String;", reinterpret_cast<void*>(&A11yStrings) },
        { "a11yTakeEvents", "(I)[I", reinterpret_cast<void*>(&A11yTakeEvents) },
        { "a11yPerformAction", "(IIIIZIILjava/lang/String;ZF)Z", reinterpret_cast<void*>(&A11yPerformAction) },
        { "a11yExtraData", "(IILjava/lang/String;II)[I", reinterpret_cast<void*>(&A11yExtraData) },
        { "a11ySpanClick", "(III)V", reinterpret_cast<void*>(&A11ySpanClick) },
        { "a11yHover", "(IIFF)Z", reinterpret_cast<void*>(&A11yHover) },
        { "a11yFindFocus", "(IZ)I", reinterpret_cast<void*>(&A11yFindFocus) },
        { "a11yCheckSemantics", "(I)V", reinterpret_cast<void*>(&A11yCheckSemantics) },
        { "autofillStructure", "(I)[Ljava/lang/Object;", reinterpret_cast<void*>(&AutofillStructure) },
        { "autofillPerform", "(IIILjava/lang/String;IJ)V", reinterpret_cast<void*>(&AutofillPerform) },
        { "scrollCaptureSearch", "()[I", reinterpret_cast<void*>(&ScrollCaptureSearch) },
        { "scrollCaptureStart", "(IIIII)V", reinterpret_cast<void*>(&ScrollCaptureStart) },
        { "scrollCaptureImageRequest", "(IIIII)V", reinterpret_cast<void*>(&ScrollCaptureImageRequest) },
        { "scrollCaptureCancel", "(I)V", reinterpret_cast<void*>(&ScrollCaptureCancel) },
        { "scrollCaptureEnd", "(I)V", reinterpret_cast<void*>(&ScrollCaptureEnd) },
        { "activityResult", "(Ljava/lang/String;I[Ljava/lang/Object;)V", reinterpret_cast<void*>(&ActivityResultFromJava) },
        { "setActivityIntent", "([Ljava/lang/Object;)V", reinterpret_cast<void*>(&SetActivityIntentFromJava) },
        { "setDirectories", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V", reinterpret_cast<void*>(&SetDirectoriesFromJava) },
        { "setFileProvider", "([Ljava/lang/String;)V", reinterpret_cast<void*>(&SetFileProviderFromJava) },
        { "setProcessAssets", "(Landroid/content/res/AssetManager;)V", reinterpret_cast<void*>(&SetProcessAssetsFromJava) },
        { "newIntent", "([Ljava/lang/Object;)V", reinterpret_cast<void*>(&NewIntentFromJava) },
        { "dialogDismissRequest", "(I)V", reinterpret_cast<void*>(&DialogDismissRequest) },
        { "windowMovedOnScreen", "(I)V", reinterpret_cast<void*>(&WindowMovedOnScreen) },
        { "setPopupWindows", "(IZ)V", reinterpret_cast<void*>(&SetPopupWindows) },
        { "windowMeasure", "(III)[I", reinterpret_cast<void*>(&WindowMeasure) },
        { "windowContentBounds", "(I)[I", reinterpret_cast<void*>(&WindowContentBounds) },
        { "dragEvent", "(IIFF[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;ZZ)Z", reinterpret_cast<void*>(&DragEvent) },
        { "credentialResult", "(IILjava/lang/String;[Ljava/lang/Object;)V", reinterpret_cast<void*>(&CredentialResult) },
        { "credentialError", "(IILjava/lang/String;Ljava/lang/String;)V", reinterpret_cast<void*>(&CredentialError) },
        { "a11yFlushBounds", "(I)Z", reinterpret_cast<void*>(&A11yFlushBounds) },
        { "a11yCanScroll", "(IZIFF)Z", reinterpret_cast<void*>(&A11yCanScroll) },
        { "ccStart", "(I)V", reinterpret_cast<void*>(&CcStart) },
        { "ccStop", "(I)V", reinterpret_cast<void*>(&CcStop) },
        { "ccCheck", "(I)V", reinterpret_cast<void*>(&CcCheck) },
        { "ccFlush", "(I)V", reinterpret_cast<void*>(&CcFlush) },
        { "ccTakeEvents", "(I)[I", reinterpret_cast<void*>(&CcTakeEvents) },
        { "ccTranslationRequests", "(I[I)[Ljava/lang/String;", reinterpret_cast<void*>(&CcTranslationRequests) },
        { "ccTranslationResponses", "(I[I[Ljava/lang/String;)V", reinterpret_cast<void*>(&CcTranslationResponses) },
        { "ccTranslation", "(II)V", reinterpret_cast<void*>(&CcTranslation) },
        { "setViewConfiguration", "(JJFFFFF)V", reinterpret_cast<void*>(&SetViewConfiguration) },
        { "surfaceCreated", "(ILandroid/view/Surface;)V", reinterpret_cast<void*>(&SurfaceCreated) },
        { "surfaceChanged", "(III)V", reinterpret_cast<void*>(&SurfaceChanged) },
        { "surfaceDestroyed", "(I)V", reinterpret_cast<void*>(&SurfaceDestroyed) },
        { "externalSurfaceCreated", "(IILandroid/view/Surface;II)V", reinterpret_cast<void*>(&ExternalSurfaceCreated) },
        { "interopRequestLayout", "(II)V", reinterpret_cast<void*>(&InteropRequestLayout) },
        { "interopDisallowIntercept", "(IIZ)V", reinterpret_cast<void*>(&InteropDisallowIntercept) },
        { "childSurfaceAttached", "(IIZ)V", reinterpret_cast<void*>(&ChildSurfaceAttached) },
        { "interopSurfaceHoles", "(II[I)V", reinterpret_cast<void*>(&InteropSurfaceHoles) },
        { "interopRequestRectangle", "(IIIIII)V", reinterpret_cast<void*>(&InteropRequestRectangle) },
        { "interopNestedPreScroll", "(IIIIZ)[I", reinterpret_cast<void*>(&InteropNestedPreScroll) },
        { "interopNestedScroll", "(IIIIIIZ)[I", reinterpret_cast<void*>(&InteropNestedScroll) },
        { "interopNestedFling", "(IIFFZZ)V", reinterpret_cast<void*>(&InteropNestedFling) },
        { "a11yInteropView", "(II)I", reinterpret_cast<void*>(&A11yInteropView) },
        { "externalSurfaceChanged", "(IIII)V", reinterpret_cast<void*>(&ExternalSurfaceChanged) },
        { "externalSurfaceDestroyed", "(II)V", reinterpret_cast<void*>(&ExternalSurfaceDestroyed) },
        { "destroy", "()V", reinterpret_cast<void*>(&Destroy) },
        { "saveState", "()[B", reinterpret_cast<void*>(&SaveState) },
    };
    if (env->RegisterNatives(cls, methods, sizeof(methods) / sizeof(methods[0])) != JNI_OK) return JNI_ERR;
    kiln::jvm::Install(vm, env);
    InstallProcessHosts(env);
    for (const auto* part = __start_kiln_start_parts; part != __stop_kiln_start_parts; ++part) (*part)();
    return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT __attribute__((weak)) jint JNI_OnLoad(JavaVM* vm, void*) { return kiln_jni_onload(vm); }

extern "C" void kiln_part_shortcuts() { InstallShortcuts(kiln::jvm::Env()); }
extern "C" void kiln_part_packages() { InstallPackageInfo(kiln::jvm::Env()); }
extern "C" void kiln_part_picture_in_picture() { InstallPictureInPicture(kiln::jvm::Env()); }
extern "C" void kiln_part_credentials() { InstallCredentialManager(kiln::jvm::Env()); }
