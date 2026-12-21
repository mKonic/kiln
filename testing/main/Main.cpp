#include "kiln/test/Check.h"
#include <cstring>
#include <exception>

// <tests> [filter...]: runs every case whose name contains any filter (all without one).
// KILN_TEST_SHARD=i/n: only every nth of them from the ith, to run n processes at once.
int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);   // a crash mid-suite must not eat earlier lines
    unsigned shard = 0, shards = 1, index = 0;
    if (const char* s = std::getenv("KILN_TEST_SHARD"); s && (std::sscanf(s, "%u/%u", &shard, &shards) != 2 || shard >= shards)) {
        std::printf("KILN_TEST_SHARD is i/n, with i from 0 to n - 1\n");
        return 2;
    }
    int ran = 0, failed = 0;
    for (auto& c : kiln::test::Cases()) {
        bool wanted = argc < 2;
        for (int i = 1; i < argc && !wanted; ++i) wanted = std::strstr(c.name, argv[i]) != nullptr;
        if (!wanted || index++ % shards != shard) continue;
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
