#include "Model.h"
#include "Views.h"

#include <kiln/foundation/Compose.h>
#include <kiln/foundation/Lazy.h>
#include <kiln/foundation/Layouts.h>
#include <kiln/material3/Button.h>
#include <kiln/material3/Chip.h>
#include <kiln/material3/Divider.h>
#include <kiln/material3/MaterialTheme.h>
#include <kiln/material3/Text.h>
#include <kiln/material3/TextField.h>
#include <kiln/media/Cue.h>

using namespace kiln::foundation;
using namespace kiln::material3;
using namespace kiln::ui;

namespace devtools {

    namespace {
        // From the least important to the most.
        constexpr std::string_view kLevels = "VDIWE";
        constexpr std::array kNames{ "All", "Debug", "Info", "Warnings", "Errors" };

        std::size_t Rank(char level) {
            const auto at = kLevels.find(level);
            return at == std::string_view::npos ? kLevels.size() : at;   // F: fatal
        }
        Color ColorOf(char level) {
            const auto& colors = MaterialTheme::colorScheme();
            const auto rank = Rank(level);
            return rank >= 4 ? colors.error : rank == 3 ? Color(0xFFFFCC80) : rank == 2 ? colors.onSurface : colors.onSurfaceVariant;
        }
    }

    void Logs() {
        Model& m = TheModel();
        auto& least = RememberState(std::size_t(0));
        auto& filter = RememberTextFieldState();
        auto& list = RememberLazyListState();
        m.logChanged.Get();
        const std::string wanted = kiln::media::detail::Utf16To8(filter.Text());
        std::vector<std::size_t> shown;
        for (std::size_t i = 0; i < m.log.size(); ++i) {
            const LogLine& l = m.log[i];
            if (Rank(l.level) >= least.Get() && (l.tag.contains(wanted) || l.message.contains(wanted))) shown.push_back(i);
        }
        // Follows the newest line while the end is in view.
        const int count = int(shown.size());
        const bool atEnd = !list.CanScrollForward();
        kiln::rt::Composition::Current()->SideEffect(kiln::rt::Keys(count), [&list, atEnd, count] {
            if (atEnd && count > 0) list.RequestScrollToItem(count - 1);
        });
        Column(FillMax(Modifier{}, Axis::Both), [&] {
            Row(Padding(FillMax(Modifier{}, Axis::Horizontal), 12_dp, 8_dp), Arrangement::SpacedBy(8_dp), AlignmentV::CenterVertically(), [&] {
                for (std::size_t i = 0; i < kNames.size(); ++i)
                    FilterChip(least.Get() == i, [&least, i] { least.Set(i); }, [i] { Text(kNames[i]); });
                OutlinedTextField(filter, Weight(Modifier{}, 1), { .placeholder = [] { Text("Filter"); }, .lineLimits = TextFieldLineLimits::SingleLine() });
                TextButton([&m] {
                    m.logDropped += m.log.size();
                    m.log.clear();
                    m.logChanged.Set(m.logChanged.Peek() + 1);
                }, {}, {}, [] { Text("Clear"); });
            });
            HorizontalDivider();
            auto lines = std::make_shared<std::vector<LogLine>>();
            for (const std::size_t i : shown) lines->push_back(m.log[i]);
            LazyColumn(FillMax(Weight(Modifier{}, 1), Axis::Horizontal), list, [&](LazyListScope& s) {
                s.Items(count, [lines](int i) {
                    const LogLine& l = (*lines)[std::size_t(i)];
                    TextOptions style{ .color = ColorOf(l.level), .fontFamily = kiln::text::FontFamily::Monospace(), .style = MaterialTheme::typography().bodySmall };
                    Row(Padding(FillMax(Modifier{}, Axis::Horizontal), 12_dp, 2_dp), Arrangement::SpacedBy(12_dp), AlignmentV::Top(), [&] {
                        TextOptions tag = style;
                        tag.maxLines = 1;
                        tag.overflow = kiln::text::TextOverflow::Ellipsis;
                        Text(std::string(1, l.level) + " " + l.tag, Width(Modifier{}, 160_dp), tag);
                        Text(l.message, Weight(Modifier{}, 1), style);
                    });
                });
            });
        });
    }
}
