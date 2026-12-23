#pragma once

#include <memory>

namespace kiln {

    // An object other languages keep a pointer to for as long as it lives, past the call that gave
    // it: its handle there lives in it. (Other objects' handles go with the content or the callback they were given to.)
    // A copy is another object, with a handle of its own.
    struct LongLived {
        LongLived() = default;
        LongLived(const LongLived&) {}
        LongLived& operator=(const LongLived&) { return *this; }
        mutable std::shared_ptr<void> foreignHandle;
    };

}
