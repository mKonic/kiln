#pragma once

#include <memory>

namespace kiln {

    // An object other languages keep a pointer to for as long as it lives, past the call that gave
    // it: its handle there lives in it. (Other objects' handles go when the outermost callback ends.)
    struct LongLived {
        mutable std::shared_ptr<void> foreignHandle;
    };

}
