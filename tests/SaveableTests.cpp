#include "Check.h"
#include <kiln/Function.h>

#include "kiln/runtime/Saveable.h"

#include <climits>
#include <limits>
#include <memory>

using namespace kiln;
using namespace kiln::rt;

namespace {
    struct Node final : TreeNode {
        void SetChildren(std::vector<TreeNode*>) override {}
    };
    // One "activity": a composition over a registry restored from `saved`.
    struct Root {
        Node root;
        SaveableStateRegistry registry;
        Composition composition{ root };
        explicit Root(const std::vector<std::uint8_t>& saved)
            : registry(SaveableStateRegistry::Deserialize(saved)) {}
        void Run(kiln::Function<void()> content) {
            composition.SetContent([this, content] { Composition::Current()->Provide(LocalSaveableStateRegistry, &registry, content); });
            composition.Recompose();
        }
        std::vector<std::uint8_t> Save() const { return SaveableStateRegistry::Serialize(registry.PerformSave()); }
    };
}

TEST(SavedValuesRoundTrip) {
    SaveableStateRegistry::Values v;
    v["a"] = { SavedValue(true), SavedValue(), SavedValue(-5), SavedValue(2.5), SavedValue("héllo"),
               SavedValue(SavedValue::List{ SavedValue(1), SavedValue("x") }) };
    const auto back = SaveableStateRegistry::Deserialize(SaveableStateRegistry::Serialize(v));
    CHECK(back == v);
    auto bytes = SaveableStateRegistry::Serialize(v);
    bytes.resize(bytes.size() - 3);   // truncated data restores nothing rather than garbage
    CHECK(SaveableStateRegistry::Deserialize(bytes).empty());
}

TEST(SaveableProvidersPreserveUnconsumedStateAndNullPositions) {
    SaveableStateRegistry registry({{"k", {SavedValue(7), SavedValue(9)}}});
    CHECK_THROWS(registry.RegisterProvider("", [] { return SavedValue(1); }));
    CHECK_THROWS(registry.RegisterProvider(" \t\n", [] { return SavedValue(1); }));
    CHECK_THROWS(registry.RegisterProvider("\xc2\xa0\xe3\x80\x80", [] { return SavedValue(1); }));
    registry.RegisterProvider("k", [] { return SavedValue{}; });
    CHECK(registry.ConsumeRestored("k") == SavedValue(7));
    CHECK_EQ(registry.PerformSave().at("k"), std::vector<SavedValue>{SavedValue(9)});
    const auto second = registry.RegisterProvider("k", [] { return SavedValue(42); });
    SaveableStateRegistry restored(registry.PerformSave());
    CHECK(!restored.ConsumeRestored("k"));
    CHECK(restored.ConsumeRestored("k") == SavedValue(42));
    registry.Unregister("k", second);
    CHECK_EQ(registry.PerformSave().at("k"), std::vector<SavedValue>{SavedValue(9)});
}

TEST(SaveableHolderTracksEmptyKeysAndIgnoresStaleDisposal) {
    SaveableStateHolder holder;
    holder.Open("empty");
    holder.Close("empty");
    CHECK(holder.Keys().contains("empty"));
    CHECK(holder.Save().IsNull()); // empty keys are known only until the process is recreated
    auto first = holder.Open("entry");
    first->RegisterProvider("counter", [] { return SavedValue(1); });
    CHECK(holder.Keys().contains("entry"));
    holder.RemoveState("entry");
    CHECK(!holder.Keys().contains("entry"));
    auto next = holder.Open("entry");
    CHECK(!next->ConsumeRestored("counter"));
    next->RegisterProvider("counter", [] { return SavedValue(2); });
    holder.Close("entry", first.get());
    CHECK(holder.Open("entry") == next);
    SaveableStateHolder restored;
    restored.Restore(holder.Save());
    CHECK(!restored.Keys().contains("empty"));
    CHECK(restored.Open("entry")->ConsumeRestored("counter") == SavedValue(2));
}

TEST(SaveableProviderCanReplaceAnOldScopeInTheSameApply) {
    SaveableStateHolder holder;
    Root root({});
    State<bool> first(true);
    State<int>* value = nullptr;
    auto provider = [&] {
        SaveableStateProvider(holder, "entry", [&] { value = &RememberSaveableState(0); });
    };
    root.Run([&] {
        // Replace the group without changing the composite path that names its saved values.
        auto& composition = *Composition::Current();
        if (first.Get()) composition.Child(provider, Key(1));
        else composition.Section(provider, Key(1));
    });
    CHECK_EQ(value->Peek(), 0);
    value->Set(12);
    first.Set(false);
    root.composition.Recompose();
    CHECK_EQ(value->Peek(), 12);
    CHECK(holder.Keys().contains("entry"));
}

TEST(SaveableProviderRejectsTwoActiveProvidersWithTheSameKey) {
    SaveableStateHolder holder;
    Root root({});
    CHECK_THROWS(root.Run([&] {
        auto* c = Composition::Current();
        c->Child([&] { SaveableStateProvider(holder, "duplicate", [] {}); }, Key(1));
        c->Child([&] { SaveableStateProvider(holder, "duplicate", [] {}); }, Key(2));
    }));
}

TEST(RememberSaveableSurvivesRecreation) {
    std::vector<std::uint8_t> saved;
    auto content = [](State<int>*& counter, std::string*& name) {
        counter = &RememberSaveableState(0);
        name = &RememberSaveable<std::string>([] { return std::string("init"); });
    };
    {
        Root a(saved);
        State<int>* counter = nullptr; std::string* name = nullptr;
        a.Run([&] { content(counter, name); });
        counter->Set(7);
        *name = "changed";
        saved = a.Save();
    }
    Root b(saved);
    State<int>* counter = nullptr; std::string* name = nullptr;
    b.Run([&] { content(counter, name); });
    CHECK_EQ(counter->Peek(), 7);
    CHECK_EQ(*name, std::string("changed"));
}

TEST(SaveableInALoopRestoresInOrder) {
    std::vector<std::uint8_t> saved;
    std::vector<State<int>*> states;
    auto content = [&] {
        states.clear();
        for (int i = 0; i < 3; ++i) states.push_back(&RememberSaveableState(0));
    };
    {
        Root a(saved);
        a.Run(content);
        for (int i = 0; i < 3; ++i) states[i]->Set(10 + i);
        saved = a.Save();
    }
    Root b(saved);
    b.Run(content);
    CHECK_EQ(states[0]->Peek(), 10);
    CHECK_EQ(states[2]->Peek(), 12);
}

TEST(UncomposedSavedValuesAreKept) {
    std::vector<std::uint8_t> saved;
    State<int>* state = nullptr;
    rt::State<bool> show(true);
    auto content = [&] { if (show.Peek()) state = &RememberSaveableState(5); };
    {
        Root a(saved);
        a.Run(content);
        state->Set(6);
        saved = a.Save();
    }
    show.Set(false);
    {
        Root b(saved);
        b.Run(content);                     // the saveable is not composed this time
        saved = b.Save();
    }
    show.Set(true);
    Root c(saved);
    c.Run(content);
    CHECK_EQ(state->Peek(), 6);
}

TEST(SaveablesOutlivingTheirRegistryDoNotUnregister) {
    // A lazy item's registry can go before the item's composition: the composition's
    // disposers must not reach into it.
    Node root;
    auto registry = std::make_unique<SaveableStateRegistry>();
    auto composition = std::make_unique<Composition>(root);
    SaveableStateRegistry* r = registry.get();
    composition->SetContent([r] {
        Composition::Current()->Provide(LocalSaveableStateRegistry, r, [] {
            RememberSaveable<int>([] { return 1; });
            RememberSaveableState(2);
        });
    });
    composition->Recompose();
    CHECK(r->PerformSave().size() == 2);
    registry.reset();
    composition.reset();
    CHECK(true);
}

#include "kiln/foundation/Lazy.h"
#include "kiln/foundation/Pager.h"
#include "kiln/foundation/Scroll.h"
#include "kiln/foundation/text/TextFieldState.h"
#include "kiln/text/Savers.h"

TEST(AnnotatedStringSaverKeepsStylesAndAnnotations) {
    using namespace kiln::text;
    AnnotatedStringBuilder b;
    SpanStyle bold;
    bold.fontWeight = FontWeight::Bold();
    bold.fontSize = Sp(20);
    bold.color = ui::Color(0xFF112233u);
    bold.shadow = Shadow{ ui::Color(0x80000000u), { 2, 3 }, 4 };
    bold.textDecoration = TextDecoration::Underline;
    b.WithStyle(bold, [&] { b.Append("Bold"); });
    ParagraphStyle para;
    para.textAlign = TextAlign::Center;
    para.lineHeight = Em(1.5f);
    para.textIndent = TextIndent{ Sp(8), Sp(0) };
    b.WithStyle(para, [&] { b.Append(" centred"); });
    TextLinkStyles ls;
    SpanStyle u;
    u.textDecoration = TextDecoration::Underline;
    ls.style = u;
    b.WithLink(LinkAnnotation::Url("https://example.com", ls), [&] { b.Append(" link"); });
    b.WithAnnotation("tag", "value", [&] { b.Append(" tagged"); });
    const AnnotatedString original = b.ToAnnotatedString();
    const auto saver = AnnotatedStringSaver();
    // Through the byte form the host bundle stores.
    SaveableStateRegistry::Values v;
    v["k"] = { saver.save(original) };
    const auto back = SaveableStateRegistry::Deserialize(SaveableStateRegistry::Serialize(v));
    const auto restored = saver.restore(back.at("k")[0]);
    CHECK(restored.has_value());
    if (restored) CHECK(*restored == original);
}

namespace {
    // The same content in both lives (a state's key is its call site, as in Compose); the
    // restored values replace the initial ones.
    struct Remembered {
        kiln::foundation::ScrollState* scroll = nullptr;
        kiln::foundation::LazyListState* list = nullptr;
        kiln::foundation::PagerState* pager = nullptr;
        kiln::foundation::TextFieldState* field = nullptr;
    };
    void RememberAll(Remembered& r, bool first) {
        using namespace kiln::foundation;
        r.scroll = &RememberScrollState();
        r.list = &RememberLazyListState();
        r.pager = first ? &RememberPagerState(2, 0.25f, [] { return 10; }, kiln::rt::Key("pager")) : &RememberPagerState(0, 0, [] { return 10; }, kiln::rt::Key("pager"));
        r.field = &RememberTextFieldState(first ? "hello" : "");
    }
}

TEST(RememberedStatesSurviveRecreation) {
    using namespace kiln::foundation;
    std::vector<std::uint8_t> saved;
    {
        Root a(saved);
        Remembered r;
        a.Run([&] { RememberAll(r, true); });
        ScrollState* scroll = r.scroll;
        LazyListState* list = r.list;
        TextFieldState* field = r.field;
        scroll->SetBounds(500, 100, 600, false);
        scroll->ScrollTo(120);
        list->ConsumeScrollDelta(0);   // nothing laid out: the position below is what is saved
        field->SetTextAndPlaceCursorAtEnd("hello world");
        field->Edit([](TextFieldBuffer& b) {
            b.SetSelection({ 0, 5 });
            kiln::text::SpanStyle bold;
            bold.fontWeight = kiln::text::FontWeight::Bold();
            b.AddStyle(bold, TextRange(6, 11), ExpandPolicy::AtBoth());
        });
        saved = a.Save();
    }
    Root b(saved);
    Remembered r;
    b.Run([&] { RememberAll(r, false); });
    ScrollState* scroll = r.scroll;
    PagerState* pager = r.pager;
    TextFieldState* field = r.field;
    CHECK_EQ(scroll->Value(), 120);
    CHECK_EQ(pager->CurrentPage(), 2);
    CHECK(std::abs(pager->CurrentPageOffsetFraction() - 0.25f) < 1e-6f);
    CHECK_EQ(pager->PageCount(), 10);
    CHECK_EQ(field->TextUtf8(), std::string("hello world"));
    CHECK(field->Peek().selection.start == 0 && field->Peek().selection.end == 5);
    // The styles too, with their expand policies.
    const auto spans = field->SpanStyles(TextRange(0, 11));
    CHECK(spans.size() == 1 && spans[0].start == 6 && spans[0].end == 11 && spans[0].item.fontWeight == std::optional(kiln::text::FontWeight::Bold()));
    field->Edit([](TextFieldBuffer& b) {
        const auto r = b.GetSpanStyles(TextRange(6, 11));
        CHECK(r.size() == 1 && b.GetExpandPolicy(r[0]) == ExpandPolicy::AtBoth());
    });
    CHECK(field->CanUndo());   // the history survives too
    field->Undo();             // the style edit is a step of its own (its text did not change)
    CHECK_EQ(field->TextUtf8(), std::string("hello world"));
    field->Undo();
    CHECK_EQ(field->TextUtf8(), std::string("hello"));
}

TEST(TextSaversFallBackOnCorruptedValues) {
    using namespace kiln::text;
    using List = SavedValue::List;
    SpanStyle span;
    span.color = ui::Color(0xFF112233u);
    span.fontSize = Sp(20);
    span.fontWeight = FontWeight::Bold();
    span.fontStyle = FontStyle::Italic;
    span.textDecoration = TextDecoration::Underline;
    SavedValue saved = SpanStyleSaver().save(span);
    List& l = std::get<List>(saved.v);
    l[0] = SavedValue(std::numeric_limits<double>::quiet_NaN());   // colour
    std::get<List>(l[1].v)[1] = SavedValue(9);                     // TextUnit type
    l[2] = SavedValue(5000);                                       // weight above 1000
    l[3] = SavedValue(7);                                          // no such FontStyle
    l[12] = SavedValue(1e300);                                     // decoration
    const auto restored = SpanStyleSaver().restore(saved);
    CHECK(restored.has_value());
    if (restored) {
        CHECK(restored->color == ui::Color::Unspecified());
        CHECK(restored->fontSize.type == TextUnit::Type::Unspecified);
        CHECK(restored->fontWeight == std::optional(FontWeight{ 400 }));
        CHECK(restored->fontStyle == std::optional(FontStyle::Normal));
        CHECK(restored->textDecoration == std::optional(TextDecoration::None));
    }

    ParagraphStyle para;
    para.textAlign = TextAlign::Center;
    para.lineBreak = LineBreak::Heading();
    SavedValue p = ParagraphStyleSaver().save(para);
    List& pl = std::get<List>(p.v);
    pl[0] = SavedValue(200);                                       // no such TextAlign
    std::get<List>(pl[6].v)[0] = SavedValue(300);                  // strategy past uint8
    const auto back = ParagraphStyleSaver().restore(p);
    CHECK(back.has_value());
    if (back) {
        CHECK(back->textAlign == TextAlign::Unspecified);
        CHECK_EQ(int(back->lineBreak.strategy), 0);
        CHECK_EQ(int(back->lineBreak.strictness), int(LineBreak::Heading().strictness));
    }
}

TEST(RememberedStatesRejectCorruptedSavedValues) {
    using namespace kiln::foundation;
    // Saves one state's values, lets `corrupt` change them and restores them in a new life.
    const auto roundTrip = [](kiln::Function<void(bool)> remember, kiln::Function<void(SavedValue&)> corrupt, kiln::Function<void()> change = {}) {
        std::vector<std::uint8_t> saved;
        {
            Root a(saved);
            a.Run([&] { remember(true); });
            if (change) change();
            auto values = SaveableStateRegistry::Deserialize(a.Save());
            for (auto& [key, list] : values)
                for (auto& v : list) corrupt(v);
            saved = SaveableStateRegistry::Serialize(values);
        }
        auto b = std::make_unique<Root>(saved);   // kept alive by the caller: it owns the states
        b->Run([&] { remember(false); });
        return b;
    };
    ScrollState* scroll = nullptr;
    for (const SavedValue bad : { SavedValue(std::numeric_limits<double>::quiet_NaN()), SavedValue(1e300), SavedValue(0.5) }) {
        const auto life = roundTrip([&](bool) { scroll = &RememberScrollState(7); }, [&](SavedValue& v) { v = bad; });
        CHECK_EQ(scroll->Value(), 7);
    }
    LazyListState* list = nullptr;
    auto listLife = roundTrip([&](bool) { list = &RememberLazyListState(3, 4); },
              [](SavedValue& v) { std::get<SavedValue::List>(v.v)[0] = SavedValue(1e12); });
    CHECK_EQ(list->FirstVisibleItemIndex(), 3);

    // [text, selection start, end, staging, undo count, redo count, then 9 values an operation].
    TextFieldState* field = nullptr;
    const auto rememberField = [&](bool) { field = &RememberTextFieldState(""); };
    const auto type = [&] { field->SetTextAndPlaceCursorAtEnd("hello"); };
    auto life = roundTrip(rememberField, [](SavedValue&) {}, type);
    CHECK(field->CanUndo());
    life = roundTrip(rememberField, [](SavedValue& v) {
        auto& l = std::get<SavedValue::List>(v.v);
        l[7] = SavedValue("");   // neither text changed
        l[8] = SavedValue("");
    }, type);
    CHECK_EQ(field->TextUtf8(), std::string("hello"));
    CHECK(!field->CanUndo());
    life = roundTrip(rememberField, [](SavedValue& v) {
        auto& l = std::get<SavedValue::List>(v.v);
        l[4] = SavedValue(1000000);    // more operations than saved
        l[6] = SavedValue(INT_MAX);    // replaying would overflow
    }, type);
    CHECK(!field->CanUndo());
}
