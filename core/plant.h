/*
 * A simple physical model of an IV line, used by the simulated pressure sensor (qnx/sensord.c)
 * and by the tool that generates training data for the occlusion detector (tools/gen_data.c),
 * so the detector is trained on exactly what it will see at runtime.
 *
 * Normal flow:  pressure = venous baseline + line resistance × flow + slow drift + noise.
 * Coughs / patient movement: short pressure spikes that must NOT trigger an occlusion alarm.
 * Occlusion:    the line is blocked downstream; every microlitre the pump pushes compresses the
 *               tubing, so pressure climbs by volume / compliance. At low rates this is slow, which is
 *               why simple threshold alarms take many minutes to fire at 1–5 mL/h.
 */
#ifndef PK_PLANT_H
#define PK_PLANT_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t rng;
    double baseline_mmHg;     /* venous pressure at the cannula */
    double resistance;        /* mmHg per (mL/h) */
    double compliance_ul;     /* µL per mmHg while occluded */
    double drift;             /* slow wander, mmHg */
    double spike;             /* current cough/movement spike, mmHg (decays) */
    double occl_mmHg;         /* pressure built up behind an occlusion */
    bool occluded;
    double cough_per_min;     /* how often spikes happen */
} pk_plant;

void pk_plant_init(pk_plant *pl, uint64_t seed);
void pk_plant_set_occluded(pk_plant *pl, bool on);
/* advance by dt_us during which the pump delivered delivered_nl at rate_ul_h; returns pressure in mmHg×10 */
int32_t pk_plant_step(pk_plant *pl, uint32_t dt_us, uint64_t delivered_nl, uint32_t rate_ul_h);

#endif
