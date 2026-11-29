#include "plant.h"

#include <math.h>

static double urand(uint64_t *s) { /* xorshift64*, deterministic for a given seed */
    *s ^= *s >> 12; *s ^= *s << 25; *s ^= *s >> 27;
    return (double)((*s * 2685821657736338717ull) >> 11) / 9007199254740992.0;
}

static double nrand(uint64_t *s) { /* approx. standard normal (sum of uniforms) */
    double a = 0;
    for (int i = 0; i < 6; i++) a += urand(s);
    return (a - 3.0) * 1.41421356;
}

void pk_plant_init(pk_plant *pl, uint64_t seed) {
    pl->rng = seed ? seed : 0x9e3779b97f4a7c15ull;
    pl->baseline_mmHg = 12.0 + 10.0 * urand(&pl->rng);       /* 12–22 mmHg venous */
    pl->resistance = 0.05 + 0.10 * urand(&pl->rng);           /* line + cannula */
    pl->compliance_ul = 1.5 + 2.5 * urand(&pl->rng);          /* µL per mmHg of tubing stretch */
    pl->drift = 0;
    pl->spike = 0;
    pl->occl_mmHg = 0;
    pl->occluded = false;
    pl->cough_per_min = 0.5 + 2.5 * urand(&pl->rng);
}

void pk_plant_set_occluded(pk_plant *pl, bool on) {
    pl->occluded = on;
    if (!on) pl->occl_mmHg = 0;
}

int32_t pk_plant_step(pk_plant *pl, uint32_t dt_us, uint64_t delivered_nl, uint32_t rate_ul_h) {
    double dt_s = dt_us / 1e6;
    /* slow wander (patient position, bag height) */
    pl->drift += nrand(&pl->rng) * 0.15 * sqrt(dt_s) - pl->drift * 0.01 * dt_s;
    /* coughs / movement: random spikes of 20–120 mmHg, decaying in ~0.5 s */
    if (urand(&pl->rng) < pl->cough_per_min / 60.0 * dt_s) pl->spike += 20.0 + 100.0 * urand(&pl->rng);
    pl->spike *= exp(-dt_s / 0.5);
    double flow_term = pl->occluded ? 0.0 : pl->resistance * (rate_ul_h / 1000.0);
    if (pl->occluded) {
        pl->occl_mmHg += (delivered_nl / 1000.0) / pl->compliance_ul;
        if (pl->occl_mmHg > 900.0) pl->occl_mmHg = 900.0; /* pump stalls / line bursts long before this */
    }
    double p = pl->baseline_mmHg + flow_term + pl->drift + pl->spike + pl->occl_mmHg + nrand(&pl->rng) * 0.8;
    if (p < 0) p = 0;
    return (int32_t)lround(p * 10.0);
}
