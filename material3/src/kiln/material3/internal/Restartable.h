#pragma once

#include "kiln/Function.h"
#include "kiln/runtime/Composition.h"

namespace kiln::material3::internal {
    // The scope Compose gives each component: what it animates or observes composes the component
    // again, and not the code that called it. `content` runs again later: it holds its parameters.
    inline void Restartable(kiln::Function<void()> content) { rt::Composition::Current()->Child(std::move(content)); }
}
