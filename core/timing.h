/*
 * Latency statistics for the real-time loop: a fixed-size histogram, so recording a sample is O(1),
 * allocation-free and safe to call every millisecond. Percentiles are read by the telemetry thread.
 */
#ifndef PK_TIMING_H
#define PK_TIMING_H

#include <stdint.h>

#define PK_HIST_BUCKETS 96  /* <1.024 µs, then 4 sub-buckets per power of two up to ~2 s */

typedef struct {
    uint64_t count;
    uint64_t sum_ns;
    uint64_t max_ns;
    uint64_t min_ns;
    uint64_t over_deadline;           /* samples above the deadline */
    uint64_t deadline_ns;
    uint64_t bucket[PK_HIST_BUCKETS];
} pk_hist;

void pk_hist_init(pk_hist *h, uint64_t deadline_ns);
void pk_hist_add(pk_hist *h, uint64_t ns);
uint64_t pk_hist_percentile(const pk_hist *h, double pct);  /* upper bound of the bucket holding the pct-th sample */
unsigned pk_bucket_of(uint64_t ns);
uint64_t pk_bucket_upper(unsigned b);

#endif
