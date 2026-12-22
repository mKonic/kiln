// The notes list again, in C++ with kiln++ (kilnpp.hpp, kiln_m3.hpp) over the C ABI.
#include <kiln/kiln_m3.hpp>

#include <memory>
#include <string>
#include <vector>

namespace {
    struct Note { int64_t id; std::string text; };
    struct Notes {
        std::vector<Note> items;
        int64_t nextId = 0;
    };
}

extern "C" void kiln_main(kiln_app* app) {
    kpp::set_content(app, [] {
        kpp::m3::theme().content([] {
            // The notes live in a remembered object; `revision` tells kiln they changed.
            auto& notes = kpp::remember<std::shared_ptr<Notes>>([] { return std::make_shared<Notes>(); });
            auto revision = kpp::remember_state<int64_t>(0);
            auto field = kpp::remember_text_field_state();
            std::shared_ptr<Notes> n = notes;
            auto changed = [revision] { revision.set(revision.get() + 1); };
            auto add = [=] {
                const std::string text = field.text();
                if (text.empty()) return;
                n->items.push_back({ n->nextId++, text });
                field.set_text("");
                changed();
            };

            kpp::m3::scaffold().top_bar([] { kpp::m3::top_app_bar([] { kpp::m3::text("Notes (C++)"); }); }).content([=](kiln_padding p) {
                kpp::column().fill().padding(p).gap(8).content([=] {
                    kpp::row().fill_width().padding_x(16).gap(8).align_items(kpp::Align::Center).content([=] {
                        kpp::m3::outlined_text_field(field).weight(1);
                        kpp::m3::button().label("Add").on_click(add);
                    });
                    revision.get();   // the list recomposes when the notes change
                    kpp::lazy_column([=](kpp::Lazy s) {
                        s.items(n->items.size(), [=](int32_t i) { return n->items[size_t(i)].id; }, [=](int32_t i) {
                            const Note note = n->items[size_t(i)];
                            kpp::m3::list_item().content([=] { kpp::m3::text(note.text); }).on_click([=] {
                                std::erase_if(n->items, [&](const Note& x) { return x.id == note.id; });
                                changed();
                            });
                        });
                    }).fill_width().weight(1);
                });
            });
        });
    });
}
