/*
 * SPDX-License-Identifier: MIT
 *
 * Pure helpers for streaming a waveform ring to a client incrementally.
 * No FreeRTOS or ESP-IDF dependencies, so they are host-testable
 * (test/test_wave_stream.c); data_store.c and dashboard.c are the callers.
 */
#ifndef WAVE_STREAM_H
#define WAVE_STREAM_H

#include <stddef.h>
#include <stdint.h>

/*
 * Copy the samples a client has not seen yet out of a ring, oldest first.
 *
 *   ring/len  the ring storage; head = index the next sample will be written
 *   held      valid samples in the ring (min(samples written, len)); tracked
 *             apart from total so it stays right after total wraps at 2^32
 *   total     samples ever written (wraps; unsigned math handles it)
 *   cursor    in: the `total` value the client has consumed up to
 *             out: advanced past every sample copied
 *   max       at most this many are copied
 *   step      the count copied is rounded down to a multiple of step (>= 1),
 *             so a caller that consumes samples in groups never splits one
 *
 * A cursor that has fallen further behind than the ring holds is moved up to
 * the oldest sample still retained: the client sees a gap, never stale or
 * repeated data. A cursor ahead of `total` is treated the same way.
 * Returns the number of samples copied.
 */
size_t wave_ring_read(const int32_t *ring, size_t len, size_t head, size_t held,
                      uint32_t total, uint32_t *cursor, int32_t *out, size_t max,
                      size_t step);

/*
 * Average adjacent pairs: out[i] = (in[2i] + in[2i+1]) / 2, for n/2 outputs (an
 * odd trailing sample is ignored). Used for HealthyPi 6 ECG on the dashboard: it
 * halves 500 S/s to a 250 S/s preview and cancels the sample-to-sample (250 Hz)
 * alternation seen on HP6 Lead II, exactly as the device display does. In-place
 * use (out == in) is allowed.
 */
size_t wave_pair_avg(const int32_t *in, size_t n, int32_t *out);

#endif /* WAVE_STREAM_H */
