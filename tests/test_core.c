/* Unit tests for the portable core. Build & run on any host: make -C tests */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../core/pump.h"
#include "../core/timing.h"
#include "../core/occlusion.h"
#include "../core/plant.h"

static int failures = 0, checks = 0;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* run the pump for `ms` ticks with a healthy sensor reading every 10 ms; returns steps emitted */
static uint64_t run(pk_pump *p, uint64_t *now, uint64_t ms, int sensor, pk_event *last_ev) {
    uint64_t steps = 0;
    for (uint64_t i = 0; i < ms; i++) {
        *now += PK_TICK_US;
        if (sensor && (*now / 1000) % 10 == 0) pk_sensor(p, *now);
        pk_event ev;
        steps += pk_tick(p, *now, &ev);
        if (ev != PK_EV_NONE && last_ev) *last_ev = ev;
    }
    return steps;
}

static void test_rate_accuracy(void) {
    /* 120 mL/h for one simulated hour must deliver 120 mL exactly (to one step), with no drift */
    pk_pump p; pk_init(&p);
    uint64_t now = 0;
    CHECK(pk_start(&p, 120000, 0, now, NULL), "start");
    pk_sensor(&p, now);
    run(&p, &now, 3600000, 1, NULL);
    long long err_nl = (long long)p.delivered_nl - 120000000LL;
    CHECK(llabs(err_nl) <= (long long)PK_STEP_NL, "delivered %llu nL after 1 h at 120 mL/h (error %lld nL)", (unsigned long long)p.delivered_nl, err_nl);

    /* a very low rate (0.1 mL/h) still delivers, smoothly: 100 µL over an hour */
    pk_init(&p); now = 0;
    pk_start(&p, 100, 0, now, NULL); pk_sensor(&p, now);
    run(&p, &now, 3600000, 1, NULL);
    CHECK(llabs((long long)p.delivered_nl - 100000LL) <= (long long)PK_STEP_NL, "low rate delivered %llu nL", (unsigned long long)p.delivered_nl);
}

static void test_limits(void) {
    pk_pump p; pk_init(&p);
    const char *why = NULL;
    CHECK(!pk_start(&p, 0, 0, 0, &why) && why, "zero rate rejected");
    CHECK(!pk_start(&p, PK_MAX_RATE_UL_H + 1, 0, 0, &why), "over-limit rate rejected (%s)", why);
    CHECK(!pk_bolus(&p, 1000, 100000, 0, &why), "bolus while idle rejected");
    pk_start(&p, 50000, 0, 0, NULL);
    CHECK(!pk_bolus(&p, PK_MAX_BOLUS_UL + 1, 100000, 0, &why), "oversized bolus rejected");
    CHECK(pk_bolus(&p, 1000, 300000, 0, &why), "valid bolus accepted");
    CHECK(!pk_bolus(&p, 1000, 300000, 10, &why), "second bolus during the first rejected");
}

static void test_bolus_and_lockout(void) {
    pk_pump p; pk_init(&p);
    uint64_t now = 0; pk_event ev = PK_EV_NONE;
    pk_start(&p, 10000, 0, now, NULL); pk_sensor(&p, now);
    run(&p, &now, 1000, 1, NULL);
    uint64_t before = p.delivered_nl;
    CHECK(pk_bolus(&p, 2000, 360000, now, NULL), "bolus 2 mL at 360 mL/h");
    run(&p, &now, 30000, 1, &ev); /* 2 mL at 360 mL/h takes 20 s */
    CHECK(ev == PK_EV_BOLUS_DONE, "bolus finished (last event %s)", pk_event_name(ev));
    uint64_t added = p.delivered_nl - before;
    CHECK(added >= 2000000 && added < 2000000 + 10000 * 30 / 3.6 * 1000 / 1000 + 100000, "bolus + basal delivered %llu nL", (unsigned long long)added);
    const char *why = NULL;
    CHECK(!pk_bolus(&p, 1000, 360000, now, &why), "lockout blocks a second bolus (%s)", why ? why : "");
    CHECK(pk_bolus(&p, 1000, 360000, now + PK_BOLUS_LOCKOUT_US, &why), "allowed after the lockout");
}

static void test_sensor_loss_hold_and_resume(void) {
    pk_pump p; pk_init(&p);
    uint64_t now = 0; pk_event ev = PK_EV_NONE;
    pk_start(&p, 100000, 0, now, NULL); pk_sensor(&p, now);
    run(&p, &now, 500, 1, NULL);
    CHECK(p.state == PK_RUNNING, "running");
    /* sensor driver dies: within the timeout plus one tick the pump must be holding, motor stopped */
    uint64_t died = now, held_at = 0;
    for (int i = 0; i < 200 && !held_at; i++) {
        now += PK_TICK_US;
        pk_tick(&p, now, &ev);
        if (p.state == PK_HOLD) held_at = now;
    }
    CHECK(held_at && held_at - died <= PK_SENSOR_TIMEOUT_US + PK_TICK_US, "hold after %llu µs", (unsigned long long)(held_at - died));
    CHECK(ev == PK_EV_SENSOR_LOST, "sensor_lost event");
    uint64_t steps_in_hold = run(&p, &now, 2000, 0, NULL);
    CHECK(steps_in_hold == 0, "no steps while holding (%llu)", (unsigned long long)steps_in_hold);
    /* driver restarted: resumes automatically on the next reading */
    run(&p, &now, 20, 1, &ev);
    CHECK(p.state == PK_RUNNING && ev == PK_EV_SENSOR_BACK, "resumed (%s, %s)", pk_state_name(p.state), pk_event_name(ev));
    CHECK(p.holds == 1, "one hold recorded");
}

static void test_occlusion_requires_nurse(void) {
    pk_pump p; pk_init(&p);
    uint64_t now = 0;
    pk_start(&p, 100000, 0, now, NULL); pk_sensor(&p, now);
    run(&p, &now, 100, 1, NULL);
    pk_occlusion(&p);
    CHECK(p.state == PK_OCCLUSION, "occlusion state");
    CHECK(run(&p, &now, 1000, 1, NULL) == 0, "no steps during occlusion");
    const char *why = NULL;
    CHECK(!pk_start(&p, 100000, 0, now, &why), "cannot restart without clearing");
    CHECK(pk_clear_occlusion(&p, now) && p.state == PK_IDLE, "cleared to IDLE, not straight back to running");
}

static void test_vtbi_then_kvo(void) {
    pk_pump p; pk_init(&p);
    uint64_t now = 0; pk_event ev = PK_EV_NONE;
    pk_start(&p, 360000, 1000, now, NULL); pk_sensor(&p, now); /* 1 mL at 360 mL/h = 10 s */
    run(&p, &now, 11000, 1, &ev);
    CHECK(p.state == PK_KVO, "KVO after VTBI (%s)", pk_state_name(p.state));
    CHECK(p.delivered_nl >= 1000000 && p.delivered_nl < 1000000 + 10000, "stopped at VTBI: %llu nL", (unsigned long long)p.delivered_nl);
    CHECK(pk_effective_rate(&p) == PK_KVO_RATE_UL_H, "KVO rate");
}

static void test_no_burst_after_stall(void) {
    /* if the loop is starved for 2 s (what adaptive partitioning prevents), the pump must not dump 2 s of steps at once */
    pk_pump p; pk_init(&p);
    uint64_t now = 0;
    pk_start(&p, 999000, 0, now, NULL); pk_sensor(&p, now);
    run(&p, &now, 100, 1, NULL);
    now += 2000000;
    pk_sensor(&p, now);
    pk_event ev;
    uint32_t steps = pk_tick(&p, now, &ev);
    CHECK(steps <= 999000ull * 100000ull / (3600000000ull * PK_STEP_NL / 1000ull) + 1, "stall capped at 100 ms of steps (%u)", steps);
}

static void test_histogram(void) {
    pk_hist h; pk_hist_init(&h, 50000);
    for (int i = 0; i < 990; i++) pk_hist_add(&h, 3000 + (uint64_t)(i % 7) * 100);
    for (int i = 0; i < 10; i++) pk_hist_add(&h, 120000);
    CHECK(h.count == 1000 && h.over_deadline == 10, "counts");
    CHECK(pk_hist_percentile(&h, 50) <= 4000, "p50 ~3 µs (%llu)", (unsigned long long)pk_hist_percentile(&h, 50));
    CHECK(pk_hist_percentile(&h, 99.5) >= 100000, "p99.5 sees the outliers (%llu)", (unsigned long long)pk_hist_percentile(&h, 99.5));
    CHECK(h.max_ns == 120000, "max");
    for (unsigned b = 1; b < PK_HIST_BUCKETS - 1; b++)
        CHECK(pk_bucket_upper(b) < pk_bucket_upper(b + 1), "bucket bounds increase at %u", b);
    CHECK(pk_bucket_of(pk_bucket_upper(10)) == 10, "bucket round trip");
}

/* run pump + plant + detector; returns seconds from occlusion to alarm (-1 = none). occl_at_s < 0: never occlude */
static int detector_run(uint32_t rate, int occl_at_s, int minutes, uint64_t seed, int *false_alarm) {
    pk_pump p; pk_init(&p); pk_plant pl; pk_plant_init(&pl, seed); pk_occ o; pk_occ_init(&o);
    uint64_t now = 0, last = 0;
    pk_start(&p, rate, 0, now, NULL); pk_sensor(&p, now);
    *false_alarm = 0;
    for (int ms = 1; ms <= minutes * 60000; ms++) {
        now += PK_TICK_US;
        pk_event ev; pk_tick(&p, now, &ev);
        if (ms % 10) continue;
        int t = ms / 1000;
        if (occl_at_s >= 0 && t == occl_at_s) pk_plant_set_occluded(&pl, 1);
        int32_t pr = pk_plant_step(&pl, 10000, p.delivered_nl - last, rate);
        last = p.delivered_nl;
        pk_sensor(&p, now);
        pk_occ_feed(&o, pr, rate);
        if (o.alarm || o.hard_alarm) {
            if (pl.occluded) return t - occl_at_s;
            *false_alarm = 1;
            return -1;
        }
    }
    return -1;
}

static void test_occlusion_detector(void) {
    int fa, hits = 0, slow = 0, false_alarms = 0;
    /* blocked lines at a low rate (5 mL/h): caught within 2 minutes, where a 300 mmHg threshold needs ~7 */
    for (uint64_t seed = 100; seed < 110; seed++) {
        int t = detector_run(5000, 180, 15, seed, &fa);
        false_alarms += fa;
        if (t >= 0) { hits++; if (t > 120) slow++; }
    }
    CHECK(hits == 10 && slow == 0, "5 mL/h occlusions: %d/10 caught, %d slower than 2 min", hits, slow);
    /* 20 minutes of normal infusion with coughs and drift, at several rates: no alarm */
    uint32_t rates[] = {1000, 5000, 50000, 250000};
    for (int i = 0; i < 4; i++)
        for (uint64_t seed = 200; seed < 205; seed++) { detector_run(rates[i], -1, 20, seed, &fa); false_alarms += fa; }
    CHECK(false_alarms == 0, "false alarms during normal infusion: %d", false_alarms);
}

static void test_no_false_hold_on_clock_skew(void) {
    /* found on QNX: a command applied mid-tick stamped the sensor time a few µs after the tick's own time,
       and the unsigned age wrapped around, faking a dead sensor for one tick */
    pk_pump p; pk_init(&p);
    uint64_t now = 1000000;
    pk_start(&p, 5000, 0, now + 30, NULL);   /* start stamped 30 µs "after" the tick */
    pk_sensor(&p, now + 40);
    pk_event ev = PK_EV_NONE;
    pk_tick(&p, now, &ev);
    CHECK(p.state == PK_RUNNING && ev == PK_EV_NONE, "no hold from skewed timestamps (%s, %s)", pk_state_name(p.state), pk_event_name(ev));
}

int main(void) {
    test_no_false_hold_on_clock_skew();
    test_occlusion_detector();
    test_rate_accuracy();
    test_limits();
    test_bolus_and_lockout();
    test_sensor_loss_hold_and_resume();
    test_occlusion_requires_nurse();
    test_vtbi_then_kvo();
    test_no_burst_after_stall();
    test_histogram();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
