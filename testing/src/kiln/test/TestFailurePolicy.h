#pragma once

#include <kiln/Function.h>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>

namespace kiln::test {
    struct FailureArtifact {
        enum class Type { UiHierarchy };
        Type type;
        std::filesystem::path fileName;
    };

    struct FailureContext {
        std::exception_ptr error;
        std::vector<FailureArtifact> artifacts;
        std::string snapshotTrace;   // registration and available write sites for a failed state assertion
    };

    using TestFailureHandler = kiln::Function<void(const FailureContext&)>;

    // Failure reporting for RunComposeUiTest. The native fixture has no rendered window, so
    // it writes an optional semantics hierarchy, not a screenshot. Nothing is written unless
    // the caller supplies both an artifact directory and a capture mode of Enabled.
    struct TestFailurePolicy {
        enum class CaptureMode { Unspecified, Enabled, Disabled };
        CaptureMode uiHierarchyCaptureMode = CaptureMode::Unspecified;
        std::filesystem::path artifactDirectory;
        std::vector<TestFailureHandler> failureHandlers;
    };
}
