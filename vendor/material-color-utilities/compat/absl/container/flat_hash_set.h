#pragma once

// Celebi uses only insert().second to keep the first occurrence of each Wu color.
#include <unordered_set>

namespace absl {
    template<typename T> using flat_hash_set = std::unordered_set<T>;
}
