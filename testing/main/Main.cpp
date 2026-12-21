#include "kiln/test/Check.h"
#include <cstring>
#include <exception>

// <tests> [filter...]: runs every case whose name contains any filter (all without one).
int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);   // a crash mid-suite must not eat earlier lines
    int ran = 0, failed = 0;
    for (auto& c : kiln::test::Cases()) {
        bool wanted = argc < 2;
        for (int i = 1; i < argc && !wanted; ++i) wanted = std::strstr(c.name, argv[i]) != nullptr;
        if (!wanted) continue;
        std::printf("%s\n", c.name);
        const int before = kiln::test::Failures();
        try {
            c.fn();
        } catch (const std::exception& e) {   // ComposeUiTest's assertions throw
            ++kiln::test::Failures();
            std::printf("  FAIL %s: %s\n", c.name, e.what());
        }
        ++ran;
        failed += kiln::test::Failures() > before;
    }
    std::printf("%d test%s, %d failed\n", ran, ran == 1 ? "" : "s", failed);
    return failed || ran == 0 ? 1 : 0;
}
