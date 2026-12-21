#include "Counter.h"

#include <kiln/foundation/Compose.h>
#include <kiln/foundation/Layouts.h>
#include <kiln/foundation/Lazy.h>
#include <kiln/material3/AppBar.h>
#include <kiln/material3/Button.h>
#include <kiln/material3/MaterialTheme.h>
#include <kiln/material3/Scaffold.h>
#include <kiln/material3/Switch.h>
#include <kiln/material3/Text.h>

#include "kiln_res.h"   // R::string, R::plurals...: the names in res/, checked when compiling

using namespace kiln::foundation;
using namespace kiln::material3;
using namespace kiln::ui;

void Counter() {
    auto& count = RememberState(0);
    auto& fast = RememberState(false);
    ScaffoldOptions options;
    options.topBar = [] { TopAppBar([] { Text(kiln::ui::StringResource(R::string::app_name)); }, {}); };
    Scaffold({}, options, [&](const PaddingValues& padding) {
        Column(Padding(Padding(FillMax(Modifier{}, Axis::Both), padding), 16_dp),
               Arrangement::SpacedBy(16_dp), AlignmentH::Start(), [&] {
            Text(kiln::ui::PluralStringResource(R::plurals::pressed, count.Get(), count.Get()),
                 {}, { .style = MaterialTheme::typography().headlineMedium });
            Row(Modifier{}, Arrangement::SpacedBy(8_dp), AlignmentV::CenterVertically(), [&] {
                Switch(fast.Get(), [&](bool on) { fast.Set(on); });
                Text(kiln::ui::StringResource(R::string::count_by_ten));
            });
            Button([&] { count.Set(count.Get() + (fast.Get() ? 10 : 1)); }, {}, {}, [] { Text(kiln::ui::StringResource(R::string::add)); });
            auto& list = RememberLazyListState();
            LazyColumn(Weight(Modifier{}, 1), list, [&](LazyListScope& s) {
                s.Items(count.Get(), [](int i) { Text(kiln::ui::StringResource(R::string::row, i)); });
            });
        });
    });
}
