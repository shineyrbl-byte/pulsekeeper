/*
 * Pulsekeeper – portable infusion-pump control core.
 *
 * Pure C, no OS calls, no allocation, no floating point in the 1 kHz path: it is called from the
 * QNX real-time loop (qnx/pumpd.c) and from the unit tests on any host. Time is passed in, never read.
 *
 * Model: a syringe pump driven by a stepper motor. One step pushes a fixed volume (STEP_NL nanolitres).
 * The controller decides, every tick, whether to emit a step so that delivered volume tracks the
 * programmed rate exactly (Bresenham-style accumulator, so there is no long-term drift).
 */
#ifndef PK_PUMP_H
#define PK_PUMP_H

#include <stdbool.h>
#include <stdint.h>

#define PK_TICK_US 1000u          /* control period: 1 ms */
#define PK_STEP_NL 50u            /* nanolitres per motor step (0.05 µL) */
#define PK_MAX_RATE_UL_H 999000u  /* 999 mL/h hard ceiling */
#define PK_KVO_RATE_UL_H 1000u    /* keep-vein-open rate: 1 mL/h */
#define PK_SENSOR_TIMEOUT_US 50000u   /* no pressure reading for 50 ms → safe hold */
#define PK_MAX_BOLUS_UL 5000u     /* 5 mL max single bolus */
#define PK_BOLUS_LOCKOUT_US (15u * 60u * 1000000u)  /* 15 min between boluses */

typedef enum {
    PK_IDLE = 0,      /* not infusing */
    PK_RUNNING,       /* infusing at the programmed rate (or a bolus) */
    PK_HOLD,          /* sensor lost: motor stopped, waiting for the sensor to come back */
    PK_OCCLUSION,     /* line blocked: motor stopped, alarm until a nurse clears it */
    PK_KVO,           /* volume to be infused reached: trickle at KVO rate */
    PK_FAULT          /* internal fault (deadline overrun storm, invalid state): motor stopped */
} pk_state;

typedef enum {
    PK_EV_NONE = 0,
    PK_EV_STARTED,
    PK_EV_STOPPED,
    PK_EV_SENSOR_LOST,
    PK_EV_SENSOR_BACK,
    PK_EV_OCCLUSION,
    PK_EV_OCCLUSION_CLEARED,
    PK_EV_VTBI_DONE,
    PK_EV_BOLUS_STARTED,
    PK_EV_BOLUS_DONE,
    PK_EV_REJECTED,      /* a command was refused (limit, lockout, wrong state) */
    PK_EV_FAULT
} pk_event;

typedef struct {
    pk_state state;
    uint32_t rate_ul_h;        /* programmed basal rate, µL/h */
    uint64_t vtbi_nl;          /* volume to be infused (0 = unlimited) */
    uint64_t delivered_nl;     /* total delivered since start */
    uint64_t acc;              /* step accumulator (nL·µs units, see pump.c) */
    uint64_t now_us;           /* time of the last tick */
    uint64_t last_sensor_us;   /* time of the last pressure reading */
    bool sensor_seen;          /* at least one reading since start */
    /* bolus */
    uint64_t bolus_left_nl;
    uint32_t bolus_rate_ul_h;
    uint64_t last_bolus_us;
    bool bolus_ever;
    /* bookkeeping */
    uint64_t steps;
    uint32_t holds;
    uint32_t occlusions;
    pk_state before_hold;      /* state to resume after a hold */
} pk_pump;

void pk_init(pk_pump *p);

/* Commands (from the resource manager). Return true if accepted; on refusal *why is set. */
bool pk_start(pk_pump *p, uint32_t rate_ul_h, uint32_t vtbi_ul, uint64_t now_us, const char **why);
bool pk_stop(pk_pump *p);
bool pk_bolus(pk_pump *p, uint32_t volume_ul, uint32_t rate_ul_h, uint64_t now_us, const char **why);
bool pk_clear_occlusion(pk_pump *p, uint64_t now_us);

/* Sensor input (from the sensor driver via message passing). */
void pk_sensor(pk_pump *p, uint64_t now_us);
void pk_occlusion(pk_pump *p);

/*
 * One control tick. Returns the number of motor steps to emit this tick (0 or more) and reports at
 * most one event through *ev. Deterministic: the same inputs always give the same outputs.
 */
uint32_t pk_tick(pk_pump *p, uint64_t now_us, pk_event *ev);

/* Current effective rate in µL/h (basal, bolus or KVO; 0 when stopped). */
uint32_t pk_effective_rate(const pk_pump *p);

const char *pk_state_name(pk_state s);
const char *pk_event_name(pk_event e);

#endif
