#include "Model.h"
#include "Views.h"

#include <kiln/kiln.hpp>
#include <kiln/material3/ColorScheme.h>
#include <kiln/material3/MaterialTheme.h>
#include <kiln/material3/Surface.h>
#include <kiln/material3/Tab.h>
#include <kiln/material3/TabRow.h>
#include <kiln/material3/Text.h>

using namespace kiln::foundation;
using namespace kiln::material3;
using namespace kiln::ui;

namespace {
    void Content() {
        auto& m = devtools::TheModel();
        auto& view = RememberState(0);
        const auto show = [&view, &m](int i) {
            view.Set(i);
            m.Show(devtools::View(i));
        };
        Column(FillMax(Modifier{}, Axis::Both), [&] {
            SecondaryTabRow(view.Get(), {}, {}, [&] {
                int i = 0;
                for (const char* name : { "Inspector", "Performance", "Logs" }) {
                    Tab(view.Get() == i, [show, i] { show(i); }, {}, [name] { Text(name); }, {});
                    ++i;
                }
            });
            Box(FillMax(Weight(Modifier{}, 1), Axis::Horizontal), Alignment::TopStart(), false, [&] {
                if (m.app.Get().empty() && view.Get() != 2) {
                    Box(FillMax(Modifier{}, Axis::Both), Alignment::Center(), false, [] { Text("Waiting for the app: start it with kiln run"); });
                    return;
                }
                switch (view.Get()) {
                    case 0: devtools::Inspector(); break;
                    case 1: devtools::Performance(); break;
                    default: devtools::Logs();
                }
            });
        });
    }
}

extern "C" void kiln_main(kiln_app* app) {
    devtools::Listen();
    kiln::SetContent(app, [] {
        MaterialTheme({ .colorScheme = DarkColorScheme() }, [] {
            Surface(FillMax(Modifier{}, Axis::Both), {}, [] { Content(); });
        });
    });
}
