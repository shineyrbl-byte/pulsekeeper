#include "timing.h"

#include <string.h>

/* Bucket 0 holds < 1024 ns; above that, each power of two (2^k ns, k >= 10) is split into 4 equal sub-buckets. */
unsigned pk_bucket_of(uint64_t ns) {
    if (ns < 1024) return 0;
    unsigned log2 = 63u - (unsigned)__builtin_clzll(ns);
    unsigned sub = (unsigned)((ns >> (log2 - 2)) & 3u);
    unsigned b = 1 + (log2 - 10) * 4 + sub;
    return b < PK_HIST_BUCKETS ? b : PK_HIST_BUCKETS - 1;
}

uint64_t pk_bucket_upper(unsigned b) {
    if (b == 0) return 1023;
    unsigned log2 = 10 + (b - 1) / 4, sub = (b - 1) % 4;
    return (1ull << log2) + ((uint64_t)(sub + 1) << (log2 - 2)) - 1;
}

void pk_hist_init(pk_hist *h, uint64_t deadline_ns) {
    memset(h, 0, sizeof *h);
    h->min_ns = UINT64_MAX;
    h->deadline_ns = deadline_ns;
}

void pk_hist_add(pk_hist *h, uint64_t ns) {
    h->count++;
    h->sum_ns += ns;
    if (ns > h->max_ns) h->max_ns = ns;
    if (ns < h->min_ns) h->min_ns = ns;
    if (h->deadline_ns && ns > h->deadline_ns) h->over_deadline++;
    h->bucket[pk_bucket_of(ns)]++;
}

uint64_t pk_hist_percentile(const pk_hist *h, double pct) {
    if (!h->count) return 0;
    uint64_t target = (uint64_t)((double)h->count * pct / 100.0 + 0.999999);
    if (target < 1) target = 1;
    uint64_t seen = 0;
    for (unsigned b = 0; b < PK_HIST_BUCKETS; b++) {
        seen += h->bucket[b];
        if (seen >= target) {
            uint64_t up = pk_bucket_upper(b);
            return up < h->max_ns ? up : h->max_ns;
        }
    }
    return h->max_ns;
}
