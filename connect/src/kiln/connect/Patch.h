#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Hot reload inside the app. The kiln program links the changed code for addresses the app sets
// aside, and sends it as a patch: the code, and the running functions that now jump to it. The
// app's data stays where it is, so nothing is lost.
namespace kiln {
    class App;
}

namespace kiln::connect {

    // Where patches go. A jump reaches only so far: 128 MB on ARM.
    std::span<std::uint8_t> Room();

    // The address of each name (one a line) in the libraries the app uses: "f 7f00..." for code,
    // "d 7f00..." for data, "-" where there is none.
    std::string Resolve(std::string_view names);

    // Puts a patch in place and composes everything again. On the main thread. Returns what is
    // wrong with it, or nothing.
    std::string Apply(std::span<const std::uint8_t> patch);

    // The app's saved state, for the program an edit becomes: `moves` is how the edit moved the
    // source's lines, as at the end of a patch.
    std::vector<std::uint8_t> SaveState(const App& app, std::span<const std::uint8_t> moves);
}
