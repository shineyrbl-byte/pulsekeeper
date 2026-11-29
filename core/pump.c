#include "pump.h"

#include <string.h>

/*
 * Step scheduling without drift:
 *   volume owed per tick (nL) = rate_ul_h * 1000 nL/µL * dt_us / 3.6e9 µs/h
 * Integer form: acc += rate_ul_h * dt_us; each time acc >= 3.6e9 * STEP_NL / 1000 a step is owed.
 * Using rate (µL/h) × dt (µs) keeps everything in 64-bit integers: at 999 mL/h and 1 ms ticks
 * acc grows by ~1e9 per tick, far from overflow, and the remainder is carried forever.
 */
#define US_PER_HOUR 3600000000ull
#define ACC_PER_STEP (US_PER_HOUR * PK_STEP_NL / 1000ull) /* rate[µL/h]·dt[µs] for one step */

void pk_init(pk_pump *p) {
    memset(p, 0, sizeof *p);
    p->state = PK_IDLE;
}

uint32_t pk_effective_rate(const pk_pump *p) {
    switch (p->state) {
    case PK_RUNNING:
        return p->bolus_left_nl ? p->bolus_rate_ul_h : p->rate_ul_h;
    case PK_KVO:
        return p->rate_ul_h < PK_KVO_RATE_UL_H ? p->rate_ul_h : PK_KVO_RATE_UL_H;
    default:
        return 0;
    }
}

bool pk_start(pk_pump *p, uint32_t rate_ul_h, uint32_t vtbi_ul, uint64_t now_us, const char **why) {
    const char *dummy;
    if (!why) why = &dummy;
    if (p->state == PK_OCCLUSION) { *why = "clear the occlusion first"; return false; }
    if (p->state == PK_FAULT) { *why = "pump is in fault"; return false; }
    if (rate_ul_h == 0) { *why = "rate must be above zero"; return false; }
    if (rate_ul_h > PK_MAX_RATE_UL_H) { *why = "rate above the 999 mL/h limit"; return false; }
    p->rate_ul_h = rate_ul_h;
    p->vtbi_nl = (uint64_t)vtbi_ul * 1000ull;
    p->delivered_nl = 0;
    p->acc = 0;
    p->bolus_left_nl = 0;
    p->now_us = now_us;
    /* a fresh start needs a fresh sensor reading before the motor turns */
    p->sensor_seen = false;
    p->last_sensor_us = now_us;
    p->state = PK_RUNNING;
    return true;
}

bool pk_stop(pk_pump *p) {
    if (p->state == PK_FAULT) return false;
    p->state = PK_IDLE;
    p->bolus_left_nl = 0;
    return true;
}

bool pk_bolus(pk_pump *p, uint32_t volume_ul, uint32_t rate_ul_h, uint64_t now_us, const char **why) {
    const char *dummy;
    if (!why) why = &dummy;
    if (p->state != PK_RUNNING) { *why = "bolus only while running"; return false; }
    if (p->bolus_left_nl) { *why = "a bolus is already running"; return false; }
    if (volume_ul == 0 || volume_ul > PK_MAX_BOLUS_UL) { *why = "bolus must be 1 µL to 5 mL"; return false; }
    if (rate_ul_h == 0 || rate_ul_h > PK_MAX_RATE_UL_H) { *why = "bolus rate out of range"; return false; }
    if (p->bolus_ever && now_us - p->last_bolus_us < PK_BOLUS_LOCKOUT_US) { *why = "bolus lockout (15 min)"; return false; }
    p->bolus_left_nl = (uint64_t)volume_ul * 1000ull;
    p->bolus_rate_ul_h = rate_ul_h;
    p->last_bolus_us = now_us;
    p->bolus_ever = true;
    return true;
}

bool pk_clear_occlusion(pk_pump *p, uint64_t now_us) {
    if (p->state != PK_OCCLUSION) return false;
    /* resume paused, not running: a nurse must restart deliberately */
    p->state = PK_IDLE;
    p->last_sensor_us = now_us;
    return true;
}

void pk_sensor(pk_pump *p, uint64_t now_us) {
    p->last_sensor_us = now_us;
    p->sensor_seen = true;
}

void pk_occlusion(pk_pump *p) {
    if (p->state == PK_RUNNING || p->state == PK_KVO || p->state == PK_HOLD) {
        p->state = PK_OCCLUSION;
        p->bolus_left_nl = 0;
        p->occlusions++;
    }
}

uint32_t pk_tick(pk_pump *p, uint64_t now_us, pk_event *ev) {
    pk_event e = PK_EV_NONE;
    uint64_t dt = now_us > p->now_us ? now_us - p->now_us : 0;
    p->now_us = now_us;
    if (dt > 100000) dt = 100000; /* a stall must never turn into a burst of steps */

    /* timestamps come from different call sites (a command applied mid-tick, a sensor message): a reading
       stamped slightly "after" this tick must count as fresh, not as an unsigned wrap-around to forever ago */
    uint64_t age = now_us > p->last_sensor_us ? now_us - p->last_sensor_us : 0;
    bool sensor_ok = p->sensor_seen && age <= PK_SENSOR_TIMEOUT_US;

    if (p->state == PK_RUNNING || p->state == PK_KVO) {
        if (!sensor_ok && (p->sensor_seen || age > PK_SENSOR_TIMEOUT_US)) {
            p->before_hold = p->state;
            p->state = PK_HOLD;
            p->holds++;
            e = PK_EV_SENSOR_LOST;
        }
    } else if (p->state == PK_HOLD && sensor_ok) {
        p->state = p->before_hold;
        e = PK_EV_SENSOR_BACK;
    }

    uint32_t steps = 0;
    uint32_t rate = pk_effective_rate(p);
    /* until the first reading after start, wait (but within the timeout this is not a hold) */
    if (rate && p->sensor_seen) {
        p->acc += (uint64_t)rate * dt;
        while (p->acc >= ACC_PER_STEP) {
            p->acc -= ACC_PER_STEP;
            steps++;
        }
        uint64_t vol = (uint64_t)steps * PK_STEP_NL;
        p->delivered_nl += vol;
        p->steps += steps;
        if (p->bolus_left_nl) {
            if (vol >= p->bolus_left_nl) {
                p->bolus_left_nl = 0;
                if (e == PK_EV_NONE) e = PK_EV_BOLUS_DONE;
            } else {
                p->bolus_left_nl -= vol;
            }
        }
        if (p->state == PK_RUNNING && p->vtbi_nl && p->delivered_nl >= p->vtbi_nl) {
            p->state = PK_KVO;
            p->bolus_left_nl = 0;
            if (e == PK_EV_NONE) e = PK_EV_VTBI_DONE;
        }
    }
    if (ev) *ev = e;
    return steps;
}

const char *pk_state_name(pk_state s) {
    static const char *n[] = {"IDLE", "RUNNING", "HOLD", "OCCLUSION", "KVO", "FAULT"};
    return (unsigned)s < sizeof n / sizeof *n ? n[s] : "?";
}

const char *pk_event_name(pk_event e) {
    static const char *n[] = {"none", "started", "stopped", "sensor_lost", "sensor_back", "occlusion", "occlusion_cleared",
                              "vtbi_done", "bolus_started", "bolus_done", "rejected", "fault"};
    return (unsigned)e < sizeof n / sizeof *n ? n[e] : "?";
}
