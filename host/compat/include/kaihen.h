/* osrsnx host harness: kaiHEN's JIT image mapping, on mmap/mprotect. */
#pragma once
#include <switch.h>

typedef struct {
    u64 offset;
    u64 size;
    u32 permission;
    u32 pad;
} KaihenJitImageRange;

Result kaihenMapJitImage(void* destination, void* source, size_t size, const KaihenJitImageRange* ranges, size_t count);
