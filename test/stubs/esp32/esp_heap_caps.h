#pragma once

#include <cstdlib>

#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_INTERNAL 0
#define MALLOC_CAP_8BIT 0
inline void *heap_caps_malloc_prefer(size_t size, size_t, ...) { return malloc(size); }
inline void *heap_caps_realloc_prefer(void *pointer, size_t size, size_t, ...) { return realloc(pointer, size); }
inline void heap_caps_free(void *pointer) { free(pointer); }
