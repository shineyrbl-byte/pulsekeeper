/*
 * Generates training / evaluation data for the occlusion detector by running the real core code
 * (pump + plant + detector features) through many simulated infusions.
 *
 *   gen_data <runs> <seed> > data.csv
 *
 * Each run: random patient (plant parameters), random rate (weighted towards the hard low rates),
 * 25 simulated minutes. Half the runs get an occlusion at a random time. Output, one row per second:
 *   run,rate_ul_h,t_s,occluded_for_s,pressure_x10,f0..f4
 */
#include <stdio.h>
#include <stdlib.h>

#include "../core/occlusion.h"
#include "../core/plant.h"
#include "../core/pump.h"

int main(int argc, char **argv) {
    int runs = argc > 1 ? atoi(argv[1]) : 400;
    uint64_t seed = argc > 2 ? strtoull(argv[2], NULL, 10) : 1;
    static const uint32_t rates[] = {1000, 2000, 3000, 5000, 5000, 10000, 20000, 50000, 120000, 250000};
    printf("run,rate_ul_h,t_s,occluded_for_s,pressure_x10,f0,f1,f2,f3,f4\n");
    for (int r = 0; r < runs; r++) {
        pk_plant pl;
        pk_plant_init(&pl, seed * 1000003ull + (uint64_t)r * 7919ull + 1);
        uint64_t rs = pl.rng;
        uint32_t rate = rates[(rs >> 7) % (sizeof rates / sizeof *rates)];
        int occlude = r % 2;
        uint32_t occl_at_s = occlude ? 120 + (uint32_t)((rs >> 17) % 600) : 0; /* after 2–12 min */
        pk_pump p; pk_init(&p);
        pk_occ o; pk_occ_init(&o);
        uint64_t now = 0;
        pk_start(&p, rate, 0, now, NULL);
        pk_sensor(&p, now);
        uint64_t last_delivered = 0;
        for (uint32_t ms = 1; ms <= 25u * 60u * 1000u; ms++) {
            now += PK_TICK_US;
            pk_event ev;
            pk_tick(&p, now, &ev);
            if (ms % 10) continue;          /* sensor at 100 Hz */
            uint32_t t_s = ms / 1000;
            if (occlude && t_s == occl_at_s && !pl.occluded) pk_plant_set_occluded(&pl, 1);
            int32_t pr = pk_plant_step(&pl, 10000, p.delivered_nl - last_delivered, rate);
            last_delivered = p.delivered_nl;
            pk_sensor(&p, now);
            if (pk_occ_feed(&o, pr, rate) && o.hist_len >= PK_OCC_WARMUP_S) {
                int occl_for = pl.occluded ? (int)(t_s - occl_at_s) : -1;
                printf("%d,%u,%u,%d,%d,%.5f,%.5f,%.5f,%.5f,%.5f\n", r, rate, t_s, occl_for, pr,
                       o.feat[0], o.feat[1], o.feat[2], o.feat[3], o.feat[4]);
            }
        }
    }
    return 0;
}
