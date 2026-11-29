#include "occlusion.h"

#include <math.h>
#include <string.h>

#include "occlusion_model.h"

void pk_occ_init(pk_occ *o) { memset(o, 0, sizeof *o); }

void pk_occ_reset(pk_occ *o) {
    double b = o->baseline_x10;
    bool bs = o->baseline_set;
    memset(o, 0, sizeof *o);
    o->baseline_x10 = b; /* the patient's venous baseline survives a clear */
    o->baseline_set = bs;
}

static int cmp_i32(const void *a, const void *b) { int32_t x = *(const int32_t *)a, y = *(const int32_t *)b; return (x > y) - (x < y); }

/* insertion sort: n ≤ 100, deterministic time, no libc qsort callback overhead in the RT path */
static int32_t median(int32_t *v, uint32_t n) {
    for (uint32_t i = 1; i < n; i++) {
        int32_t x = v[i];
        uint32_t j = i;
        while (j > 0 && v[j - 1] > x) { v[j] = v[j - 1]; j--; }
        v[j] = x;
    }
    (void)cmp_i32;
    return n ? v[n / 2] : 0;
}

static int32_t hist_at(const pk_occ *o, uint32_t i) { /* i = 0 oldest … len-1 newest */
    return o->hist[(o->hist_head + PK_OCC_WIN - o->hist_len + i) % PK_OCC_WIN];
}

void pk_occ_features(const pk_occ *o, uint32_t rate_ul_h, double f[PK_OCC_NFEAT]) {
    uint32_t n = o->hist_len;
    for (int k = 0; k < PK_OCC_NFEAT; k++) f[k] = 0;
    if (n < 10) return;
    /* least-squares slope over the window, mmHg per minute */
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (uint32_t i = 0; i < n; i++) {
        double x = i, y = hist_at(o, i) / 10.0;
        sx += x; sy += y; sxx += x * x; sxy += x * y;
    }
    double slope_per_s = (n * sxy - sx * sy) / (n * sxx - sx * sx);
    double slope_min = slope_per_s * 60.0;
    /* what an occlusion at this rate would produce with a typical tubing compliance (~2.75 µL/mmHg) */
    double expected_min = (rate_ul_h / 60.0) / 2.75; /* mmHg per minute */
    double newest = hist_at(o, n - 1) / 10.0;
    double base = o->baseline_set ? o->baseline_x10 / 10.0 : hist_at(o, 0) / 10.0;
    /* monotonicity: fraction of 1 s steps that went up, over the last 30 s */
    uint32_t ups = 0, steps = 0;
    for (uint32_t i = n > 30 ? n - 30 : 1; i < n; i++) { steps++; if (hist_at(o, i) > hist_at(o, i - 1)) ups++; }
    /* residual roughness around the trend line (coughs leave a rough series; occlusions are smooth ramps) */
    double intercept = (sy - slope_per_s * sx) / n, rss = 0;
    for (uint32_t i = 0; i < n; i++) { double r = hist_at(o, i) / 10.0 - (intercept + slope_per_s * i); rss += r * r; }
    f[0] = slope_min / (expected_min > 0.05 ? expected_min : 0.05); /* ≈1 when rising like an occlusion */
    f[1] = (newest - base) / 50.0;                                   /* rise above baseline, per 50 mmHg */
    f[2] = steps ? (double)ups / steps : 0;                          /* 0.5 noise … 1.0 steady climb */
    f[3] = sqrt(rss / n) / 5.0;                                      /* roughness, per 5 mmHg */
    f[4] = slope_min / 10.0;                                         /* absolute slope, per 10 mmHg/min */
}

bool pk_occ_feed(pk_occ *o, int32_t p, uint32_t rate_ul_h) {
    if (p >= PK_OCC_HARD_LIMIT_X10) o->hard_alarm = true;
    if (o->n < PK_OCC_SAMPLES_PER_S) o->sec_samples[o->n] = p;
    o->n++;
    if (o->n < PK_OCC_SAMPLES_PER_S) return false;

    /* close the second: the median removes cough spikes far better than a mean */
    int32_t med = median(o->sec_samples, PK_OCC_SAMPLES_PER_S);
    o->n = 0;
    o->seconds++;
    o->hist[o->hist_head] = med;
    o->hist_head = (o->hist_head + 1) % PK_OCC_WIN;
    if (o->hist_len < PK_OCC_WIN) o->hist_len++;

    /* baseline = slowly-tracked low value while not rising (first 20 s sets it) */
    if (!o->baseline_set && o->seconds >= 20) {
        int32_t tmp[PK_OCC_WIN];
        for (uint32_t i = 0; i < o->hist_len; i++) tmp[i] = hist_at(o, i);
        o->baseline_x10 = median(tmp, o->hist_len);
        o->baseline_set = true;
    }

    pk_occ_features(o, rate_ul_h, o->feat);
    double z = PK_OCC_BIAS;
    for (int k = 0; k < PK_OCC_NFEAT; k++) z += PK_OCC_W[k] * (o->feat[k] - PK_OCC_MEAN[k]) / PK_OCC_STD[k];
    o->prob = 1.0 / (1.0 + exp(-z));
    if (o->hist_len >= PK_OCC_WARMUP_S && o->prob >= PK_OCC_THRESHOLD) o->consecutive++;
    else o->consecutive = 0;
    if (o->consecutive >= PK_OCC_CONFIRM_S) o->alarm = true;
    if (o->baseline_set && !o->alarm && o->prob < 0.2) /* follow genuine slow drift */
        o->baseline_x10 = 0.98 * o->baseline_x10 + 0.02 * med;
    return true;
}
