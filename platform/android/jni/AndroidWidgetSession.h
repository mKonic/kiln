#pragma once

#include "kiln/glance/internal/WidgetComposition.h"

namespace kiln::android {
    struct WidgetSessionInputs {
        ui::Bundle options;
        ui::Size minimum;
        std::vector<ui::Size> launcherSizes;
    };
    struct WidgetSessionHost {
        kiln::Function<std::optional<WidgetSessionInputs>(const std::string&, int)> inputs;
        kiln::Function<bool(const std::string&, int, const glance::detail::WidgetComposition::Frame&)> publish;
        kiln::Function<bool()> isIdle;
    };
    void InstallWidgetSessionHost(WidgetSessionHost host);
    void RequestWidgetSession(const std::string& name, int id, bool resize = false);
    void RequestWidgetLambda(const std::string& name, int id, std::string lambda);
    void CloseWidgetSession(const std::string& name, int id);
    void WidgetSessionsEnteredIdle();
}
