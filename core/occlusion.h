/*
 * On-device occlusion detector.
 *
 * Clinical problem: a blocked IV line at low flow rates (1–5 mL/h, common for neonates and potent drugs)
 * raises pressure so slowly that the classic fixed threshold alarm can take 20+ minutes to fire,
 * while the patient gets no drug. Coughs and movement cause big short spikes, so simply lowering the
 * threshold causes false alarms (and alarm fatigue).
 *
 * This detector looks at the *shape* of the pressure trend relative to what the current flow rate should
 * cause. Features are computed on 1-second averages over a 60 s window (spikes are averaged and
 * median-filtered away), and a small logistic model (weights in occlusion_model.h, trained by
 * tools/train.py on data from the same plant model) turns them into a probability.
 * A hard threshold stays as an independent safety backstop.
 *
 * Bounded work per call: O(window) arithmetic, no allocation, so its worst-case execution time can be
 * measured and stays far inside the 1 ms control period.
 */
#ifndef PK_OCCLUSION_H
#define PK_OCCLUSION_H

#include <stdbool.h>
#include <stdint.h>

#define PK_OCC_WIN 60            /* seconds of 1 Hz history */
#define PK_OCC_SAMPLES_PER_S 100 /* sensor rate */
#define PK_OCC_HARD_LIMIT_X10 3000 /* 300 mmHg: the classic fixed alarm, kept as an independent backstop (fastest at high rates) */
#define PK_OCC_NFEAT 5
#define PK_OCC_WARMUP_S 45      /* seconds of history before the model may alarm (short windows mistake coughs for trends) */

typedef struct {
    /* current second accumulation */
    int64_t acc;
    uint32_t n;
    int32_t sec_min, sec_samples[PK_OCC_SAMPLES_PER_S];
    /* 1 Hz history (median-of-second, mmHg×10) */
    int32_t hist[PK_OCC_WIN];
    uint32_t hist_len, hist_head;
    /* baseline: the low, settled pressure seen while flowing normally */
    double baseline_x10;
    bool baseline_set;
    uint32_t seconds;
    /* decision */
    double prob;
    uint32_t consecutive;   /* seconds in a row above the probability threshold */
    bool alarm;
    bool hard_alarm;
    double feat[PK_OCC_NFEAT];
} pk_occ;

void pk_occ_init(pk_occ *o);
void pk_occ_reset(pk_occ *o);                 /* after an occlusion is cleared / new infusion */
/* feed one sensor sample; returns true when a new 1 s evaluation happened */
bool pk_occ_feed(pk_occ *o, int32_t pressure_x10, uint32_t rate_ul_h);
/* features from the last window, also exposed for training-data generation */
void pk_occ_features(const pk_occ *o, uint32_t rate_ul_h, double out[PK_OCC_NFEAT]);

#endif
