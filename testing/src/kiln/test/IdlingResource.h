#pragma once

#include <string>

namespace kiln::test {
    // Register external work that the test should wait for before implicit assertions or
    // explicit WaitForIdle. Both callbacks run on the test's UI thread and must not block.
    class IdlingResource {
    public:
        virtual ~IdlingResource() = default;
        virtual bool IsIdleNow() = 0;
        virtual std::string GetDiagnosticMessageIfBusy() const { return {}; }
    };

    class IdlingResourceOwner {
    public:
        virtual ~IdlingResourceOwner() = default;
        // The caller keeps the resource alive until it is unregistered.
        virtual void RegisterIdlingResource(IdlingResource& resource) = 0;
        virtual void UnregisterIdlingResource(IdlingResource& resource) = 0;
    };
}
