#include "kiln/test/ComposeUiTest.h"

#include <cstdio>
#include <cstdlib>
#include <unistd.h>

namespace kiln::test {
    namespace {
        std::optional<FailureArtifact> SaveHierarchy(ComposeUiTest& test, const TestFailurePolicy& policy) {
            if (policy.uiHierarchyCaptureMode != TestFailurePolicy::CaptureMode::Enabled || policy.artifactDirectory.empty())
                return std::nullopt;
            // Take a snapshot without waiting on the resource or animation that may have failed.
            const auto tree = test.RunWithoutImplicitWait([&] { return test.PrintTree(); });
            std::filesystem::create_directories(policy.artifactDirectory);
            auto name = (policy.artifactDirectory / "kiln-semantics-XXXXXX").string();
            const int fd = mkstemp(name.data());
            if (fd < 0) return std::nullopt;
            auto* file = fdopen(fd, "w");
            if (!file) {
                close(fd);
                unlink(name.c_str());
                return std::nullopt;
            }
            const bool wrote = std::fwrite(tree.data(), 1, tree.size(), file) == tree.size();
            const bool closed = std::fclose(file) == 0;
            if (!wrote || !closed) {
                unlink(name.c_str());
                return std::nullopt;
            }
            return FailureArtifact{FailureArtifact::Type::UiHierarchy, std::move(name)};
        }
    }

    void RunComposeUiTest(const kiln::Function<void(ComposeUiTest&)>& block, ComposeUiTestOptions options) {
        ComposeUiTest test(options);
        try {
            block(test);
            test.WaitForIdle();
        } catch (...) {
            FailureContext context{std::current_exception(), {}};
            try {
                context.snapshotTrace = test.SnapshotFailureTrace(context.error);
                if (auto artifact = SaveHierarchy(test, options.failurePolicy)) context.artifacts.push_back(std::move(*artifact));
            } catch (...) {} // Reporting must not hide the error under test.
            for (const auto& handler : options.failurePolicy.failureHandlers) if (handler) {
                try { handler(context); } catch (...) {} // Let other handlers and the runner still see the failure.
            }
            std::rethrow_exception(context.error);
        }
    }
}
