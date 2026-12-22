#pragma once

// Used by the Callback*.cpp files.

#include "kiln/runtime/Composition.h"

#include <memory>
#include <type_traits>
#include <utility>

namespace kiln::foundation::detail {

    // The newest callbacks of this call, in a box what is running reads.
    template<typename T>
    std::shared_ptr<T> Latest(T value) {
        auto box = std::make_shared<T>();
        if (auto* c = rt::Composition::Current()) box = c->Remember<std::shared_ptr<T>>([&] { return box; });
        *box = std::move(value);
        return box;
    }
    // Calls the callback `f` finds in the newest ones, if it is there. A copy: the callback may
    // replace the box's.
    template<typename T, typename F, typename... A>
    auto Call(const std::shared_ptr<T>& box, F T::* f, A&&... args) {
        const auto fn = (*box).*f;
        using R = decltype(fn(std::forward<A>(args)...));
        if constexpr (std::is_void_v<R>) { if (fn) fn(std::forward<A>(args)...); }
        else return fn ? fn(std::forward<A>(args)...) : R{};
    }

}
