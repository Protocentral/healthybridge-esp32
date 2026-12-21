/*
 * SPDX-License-Identifier: MIT
 * See wave_stream.h.
 */
#include "wave_stream.h"

size_t wave_ring_read(const int32_t *ring, size_t len, size_t head, size_t held,
                      uint32_t total, uint32_t *cursor, int32_t *out, size_t max,
                      size_t step)
{
    if (ring == NULL || len == 0 || cursor == NULL || out == NULL) {
        return 0;
    }
    if (step == 0) {
        step = 1;
    }

    if (held > len) {
        held = len;
    }

    /* Modular, so it survives the wrap. A cursor ahead of total (cannot
     * happen with one writer) comes out huge and is clamped like a cursor
     * that fell behind: resync to the oldest retained sample. */
    uint32_t behind = total - *cursor;
    if (behind > (uint32_t)held) {
        behind = (uint32_t)held;
        *cursor = total - behind;
    }

    size_t n = behind;
    if (n > max) {
        n = max;
    }
    n -= n % step;
    if (n == 0) {
        return 0;
    }

    /* The oldest unread sample sits `behind` slots before head. */
    size_t start = (head + len - (size_t)behind) % len;
    for (size_t i = 0; i < n; i++) {
        out[i] = ring[(start + i) % len];
    }
    *cursor += (uint32_t)n;
    return n;
}

size_t wave_pair_avg(const int32_t *in, size_t n, int32_t *out)
{
    if (in == NULL || out == NULL) {
        return 0;
    }
    size_t m = n / 2;
    for (size_t i = 0; i < m; i++) {
        out[i] = (int32_t)(((int64_t)in[2 * i] + in[2 * i + 1]) / 2);
    }
    return m;
}
