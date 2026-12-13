#pragma once

// Limits for the change-only diagnostic probes that keep a per-uid record.

#include <cstddef>

namespace s2nprobe
{
// True once a probe has used up its log lines: it then does no further reads.
inline bool exhausted(int logged, int cap)
{
    return logged >= cap;
}

// True when the per-uid map reached its bound and must be dropped before the
// next insert, so a long session cannot grow it per uid.
inline bool map_full(size_t size, size_t cap)
{
    return size >= cap;
}
} // namespace s2nprobe
