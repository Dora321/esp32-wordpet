#pragma once

#include <cstdlib>

inline constexpr int MALLOC_CAP_8BIT = 0;
inline size_t heap_caps_get_largest_free_block(int) { return 0; }
inline void* heap_caps_malloc(size_t length, int) { return std::malloc(length); }
