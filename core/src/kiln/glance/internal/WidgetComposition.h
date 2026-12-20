#pragma once

#include "kiln/glance/Glance.h"

namespace kiln::glance::detail {
    // Retained content and action closures for one app-widget session. The same composition
    // runs for refreshes; provideGlance is invoked once, when the session opens. Scheduling and
    // lifetime belong to the session owner (the Android worker or a test dispatcher).
    class WidgetComposition {
    public:
        struct Frame {
            Drawing drawing;
            std::vector<ui::Size> sizes;
        };

        static rt::Task<std::unique_ptr<WidgetComposition>> Open(std::string widget, WidgetContext context,
            std::vector<ui::Size> sizes, rt::Dispatcher& dispatcher);
        // Open a new composition and return only its initial or post-lambda drawing. No
        // remembered objects, effects or lambda table outlive the request.
        static rt::Task<std::optional<Frame>> ComposeOnce(std::string widget, WidgetContext context,
            std::vector<ui::Size> sizes, rt::Dispatcher& dispatcher, std::optional<std::string> lambda = {});
        ~WidgetComposition();
        // Call only after Android successfully publishes (or reuses) the returned drawing.
        void AcceptFrame();
        std::optional<Frame> Recompose();
        bool RunLambda(const std::string& key);
        rt::Task<> Refresh();
        void Resize(ui::Bundle options, std::vector<ui::Size> sizes);

    private:
        struct Impl;
        explicit WidgetComposition(std::unique_ptr<Impl> impl);
        std::unique_ptr<Impl> m_Impl;
    };
}
