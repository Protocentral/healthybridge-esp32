/*
 * SPDX-License-Identifier: MIT
 * Host test for wave_stream.c: the incremental ring read behind the dashboard's
 * SSE stream, and the ECG pair-average.
 *
 * The regression it pins: the SSE event used to size both the ECG and the PPG
 * delta from the ECG counter. On HealthyPi 6 (ECG 500 S/s, PPG 250 S/s) that
 * re-sent ~17 PPG samples per event and, with the 48-sample cap, dropped ~23 %
 * of the ECG. Here a 500/250 S/s producer is drained at 8 events/s through
 * per-channel cursors, and the client must receive every sample of both
 * channels exactly once, in order.
 *
 *   cc -std=c11 -I main test/test_wave_stream.c main/wave_stream.c
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "wave_stream.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

/* A ring shaped like data_store's ds_wave. */
#define LEN 256
struct ring { int32_t buf[LEN]; size_t head; size_t held; uint32_t total; };

static void push(struct ring *r, int32_t v)
{
    r->buf[r->head] = v;
    r->head = (r->head + 1) % LEN;
    r->total++;
    if (r->held < LEN) { r->held++; }
}

static size_t rd(struct ring *r, uint32_t *cur, int32_t *out, size_t max, size_t step)
{
    return wave_ring_read(r->buf, LEN, r->head, r->held, r->total, cur, out, max, step);
}

/* data_store_get_wave(): the newest n samples, oldest first. */
static size_t newest(const struct ring *r, int32_t *out, size_t n)
{
    if (n > r->held) { n = r->held; }
    for (size_t i = 0; i < n; i++) {
        out[i] = r->buf[(r->head + LEN - n + i) % LEN];
    }
    return n;
}

/* 10 s of HP6 at real rates, drained at 8 Hz with the dashboard's caps:
 * every sample of both channels arrives exactly once, in order. */
static void test_hp6_rates_lossless(void)
{
    static struct ring ecg, ppg;
    memset(&ecg, 0, sizeof(ecg));
    memset(&ppg, 0, sizeof(ppg));
    uint32_t ce = 0, cp = 0;
    int32_t next_e = 0, next_p = 0;     /* the value the client expects next */
    int32_t pe = 0, pp = 0;             /* producer counters */
    int dup_or_gap = 0;

    for (int ms = 1; ms <= 10000; ms++) {
        if (ms % 2 == 0) { push(&ecg, pe++); }  /* 500 S/s */
        if (ms % 4 == 0) { push(&ppg, pp++); }  /* 250 S/s */
        if (ms % 125 == 0) {                    /* one SSE event */
            int32_t e[96], p[48];
            size_t ne = rd(&ecg, &ce, e, 96, 2);
            size_t np = rd(&ppg, &cp, p, 48, 1);
            for (size_t i = 0; i < ne; i++) { if (e[i] != next_e++) dup_or_gap++; }
            for (size_t i = 0; i < np; i++) { if (p[i] != next_p++) dup_or_gap++; }
        }
    }
    /* The last event fell on the last ms, so nothing is left unread. */
    CHECK(dup_or_gap == 0);
    CHECK(next_e == pe);
    CHECK(next_p == pp);
    CHECK(ce == ecg.total && cp == ppg.total);
}

/* The old logic, for contrast: both channels sized from the ECG count. It must
 * show the defect, or the test above is not testing what it claims. */
static void test_old_logic_was_broken(void)
{
    static struct ring ecg, ppg;
    memset(&ecg, 0, sizeof(ecg));
    memset(&ppg, 0, sizeof(ppg));
    uint32_t sent = 0;
    int32_t pe = 0, pp = 0, last_p = -1;
    int ppg_backsteps = 0;
    uint32_t ecg_delivered = 0;

    for (int ms = 1; ms <= 10000; ms++) {
        if (ms % 2 == 0) { push(&ecg, pe++); }
        if (ms % 4 == 0) { push(&ppg, pp++); }
        if (ms % 125 == 0) {
            size_t want = ecg.total - sent;       /* ECG count used for both */
            if (want > 48) { want = 48; }
            int32_t p[48];
            size_t np = newest(&ppg, p, want);
            for (size_t i = 0; i < np; i++) {
                if (p[i] <= last_p) { ppg_backsteps++; }
                last_p = p[i];
            }
            ecg_delivered += (uint32_t)want;
            sent = ecg.total;
        }
    }
    CHECK(ppg_backsteps > 0);                         /* replayed PPG */
    CHECK(ecg_delivered < (uint32_t)pe * 80 / 100);   /* lost >20 % of ECG */
}

static void test_overrun_skips_to_oldest(void)
{
    static struct ring r;
    memset(&r, 0, sizeof(r));
    for (int i = 0; i < 1000; i++) { push(&r, i); }
    uint32_t cur = 0;                       /* 1000 behind, ring holds 256 */
    int32_t out[LEN];
    size_t n = rd(&r, &cur, out, LEN, 1);
    CHECK(n == LEN);
    CHECK(out[0] == 1000 - LEN && out[n - 1] == 999);
    CHECK(cur == 1000);
    CHECK(rd(&r, &cur, out, LEN, 1) == 0);  /* nothing new: nothing sent */
}

static void test_partial_ring_and_cap(void)
{
    static struct ring r;
    memset(&r, 0, sizeof(r));
    for (int i = 0; i < 10; i++) { push(&r, 100 + i); }
    uint32_t cur = 0;
    int32_t out[8];
    CHECK(rd(&r, &cur, out, 4, 1) == 4 && out[0] == 100 && out[3] == 103 && cur == 4);
    CHECK(rd(&r, &cur, out, 8, 1) == 6 && out[0] == 104 && out[5] == 109 && cur == 10);

    /* A cursor ahead of total resyncs to what the ring holds, never reads
     * past it. */
    cur = 50;
    CHECK(rd(&r, &cur, out, 8, 1) == 8 && out[0] == 100 && cur == 8);
}

static void test_step_never_splits_a_pair(void)
{
    static struct ring r;
    memset(&r, 0, sizeof(r));
    for (int i = 0; i < 7; i++) { push(&r, i); }
    uint32_t cur = 0;
    int32_t out[16];
    CHECK(rd(&r, &cur, out, 16, 2) == 6 && cur == 6);   /* 7th waits */
    CHECK(rd(&r, &cur, out, 16, 2) == 0 && cur == 6);
    push(&r, 7);
    CHECK(rd(&r, &cur, out, 16, 2) == 2 && out[0] == 6 && out[1] == 7);
    cur = 0;
    CHECK(rd(&r, &cur, out, 5, 2) == 4);                /* cap rounds down too */
}

static void test_wraparound_of_total(void)
{
    static struct ring r;
    memset(&r, 0, sizeof(r));
    r.total = UINT32_MAX - 2;                /* about to wrap, ring full */
    r.held = LEN;
    uint32_t cur = r.total;
    for (int i = 0; i < 6; i++) { push(&r, i); }
    int32_t out[8];
    CHECK(rd(&r, &cur, out, 8, 1) == 6 && out[0] == 0 && out[5] == 5);
    CHECK(cur == r.total);
}

static void test_pair_avg(void)
{
    /* The HP6 Lead II bench signature: a ±95 µV alternation on a slow wave. */
    int32_t in[] = { 64, -125, 62, -132, 55, -137, 54, -131, 65 };
    int32_t out[8];
    size_t m = wave_pair_avg(in, 9, out);
    CHECK(m == 4);                                     /* odd tail ignored */
    CHECK(out[0] == -30 && out[1] == -35 && out[2] == -41 && out[3] == -38);

    int32_t big[] = { INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN };
    CHECK(wave_pair_avg(big, 4, big) == 2);            /* in place, no overflow */
    CHECK(big[0] == INT32_MAX && big[1] == INT32_MIN);
}

int main(void)
{
    test_hp6_rates_lossless();
    test_old_logic_was_broken();
    test_overrun_skips_to_oldest();
    test_partial_ring_and_cap();
    test_step_never_splits_a_pair();
    test_wraparound_of_total();
    test_pair_avg();
    if (fails) {
        printf("wave_stream: %d failure(s)\n", fails);
        return 1;
    }
    printf("wave_stream: all passed\n");
    return 0;
}
