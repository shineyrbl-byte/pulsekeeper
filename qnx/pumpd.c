/*
 * pumpd – the Pulsekeeper control process for QNX 8.0.
 *
 *  ┌──────────── control thread, SCHED_FIFO 60 ─────────────┐
 *  │ MsgReceive() on one channel (name_attach "pulsekeeper") │◀── 1 kHz timer pulses (timer_create + SIGEV_PULSE)
 *  │   tick pulse  → pk_tick(): motor steps, safety checks   │◀── MsgSend() from sensord: pressure at 100 Hz
 *  │   sensor msg  → occlusion detector, reply with flow     │
 *  └──────────────┬──────────────────────────────────────────┘
 *                 │ priority-inheritance mutex (QNX default)
 *  ┌──────────────┴─────── resource manager thread, prio 15 ─┐
 *  │ /dev/pump   read: JSON status   write: commands         │◀── cat /dev/pump · echo "start 5 100" > /dev/pump
 *  └─────────────────────────────────────────────────────────┘
 *
 * Everything time-critical happens in one thread fed by the kernel's priority-ordered message queue,
 * so there is no polling, no sleep-based timing and no lock on the hot path except a short publish.
 *
 * Commands (write to /dev/pump):
 *   start <rate mL/h> [vtbi mL]   stop   bolus <mL> <rate mL/h>   clear
 *   sim occlude | sim clear       (demo: block / unblock the simulated line)
 *   note <text>                   (supervisor events, e.g. "note sensor_restart")
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/syspage.h>

#include "../core/occlusion.h"
#include "../core/pump.h"
#include "../core/timing.h"
#include "proto.h"

/* ------------------------------------------------------------------ shared state */

#define NEVENTS 16

typedef struct {
    char text[96];
    uint64_t t_ms;
} pk_logline;

static struct {
    pthread_mutex_t lock;          /* priority inheritance by default on QNX */
    /* published by the control thread */
    pk_state state;
    uint32_t rate_ul_h, effective_ul_h;
    uint64_t delivered_nl, steps;
    int32_t pressure_x10;
    double occl_prob;
    uint32_t holds, occlusions;
    pk_hist jitter, exec, detector;
    uint64_t sensor_msgs, ticks, overruns;
    uint64_t uptime_ms;
    /* written by the resmgr thread, consumed by the control thread */
    char cmd[8][64];
    unsigned cmd_head, cmd_tail;
    int sim_occlude;
    uint32_t sensor_restarts;
    /* event log */
    pk_logline log[NEVENTS];
    unsigned log_head;
} S = {.lock = PTHREAD_MUTEX_INITIALIZER};

static uint64_t cps;          /* ClockCycles() per second */
static uint64_t t0_cycles;

static inline uint64_t now_us(void) { return (ClockCycles() - t0_cycles) * 1000000ull / cps; }
static inline uint64_t cyc_to_ns(uint64_t c) { return c * 1000000000ull / cps; }

static void logf_locked(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    pk_logline *l = &S.log[S.log_head++ % NEVENTS];
    vsnprintf(l->text, sizeof l->text, fmt, ap);
    va_end(ap);
    l->t_ms = now_us() / 1000;
    fprintf(stderr, "[pumpd %8.3f] %s\n", l->t_ms / 1000.0, l->text);
}

/* ------------------------------------------------------------------ control thread */

static pk_pump pump;
static pk_occ occ;

static void apply_command(const char *c, uint64_t t) { /* t = this tick's timestamp, so all times agree */
    const char *why = NULL;
    double a = 0, b = 0;
    if (sscanf(c, "start %lf %lf", &a, &b) >= 1) {
        if (pk_start(&pump, (uint32_t)(a * 1000 + 0.5), (uint32_t)(b * 1000 + 0.5), t, &why)) {
            pk_occ_reset(&occ);
            logf_locked("start %.2f mL/h%s", a, b > 0 ? " (VTBI set)" : "");
        } else logf_locked("rejected start: %s", why);
    } else if (!strncmp(c, "stop", 4)) {
        pk_stop(&pump);
        logf_locked("stop");
    } else if (sscanf(c, "bolus %lf %lf", &a, &b) == 2) {
        if (pk_bolus(&pump, (uint32_t)(a * 1000 + 0.5), (uint32_t)(b * 1000 + 0.5), t, &why)) logf_locked("bolus %.2f mL at %.0f mL/h", a, b);
        else logf_locked("rejected bolus: %s", why);
    } else if (!strncmp(c, "clear", 5)) {
        if (pk_clear_occlusion(&pump, t)) { pk_occ_reset(&occ); logf_locked("occlusion cleared by operator"); }
    } else if (!strncmp(c, "sim occlude", 11)) {
        S.sim_occlude = 1;
        logf_locked("SIM: line blocked");
    } else if (!strncmp(c, "sim clear", 9)) {
        S.sim_occlude = 0;
        logf_locked("SIM: line unblocked");
    } else if (!strncmp(c, "stats reset", 11)) {
        /* start a fresh measurement window (used by tools/experiment.py) */
        pk_hist_init(&S.jitter, 50000); pk_hist_init(&S.exec, 1000000); pk_hist_init(&S.detector, 1000000);
        S.overruns = 0;
        logf_locked("stats reset");
    } else if (!strncmp(c, "note ", 5)) {
        if (strstr(c, "sensor_restart")) S.sensor_restarts++;
        logf_locked("%s", c + 5);
    } else {
        logf_locked("unknown command: %.40s", c);
    }
}

static void publish(void) {
    S.state = pump.state;
    S.rate_ul_h = pump.rate_ul_h;
    S.effective_ul_h = pk_effective_rate(&pump);
    S.delivered_nl = pump.delivered_nl;
    S.steps = pump.steps;
    S.holds = pump.holds;
    S.occlusions = pump.occlusions;
    S.occl_prob = occ.prob;
}

typedef union {
    uint16_t type;
    struct _pulse pulse;
    pk_sensor_msg_t sensor;
    struct _io_connect connect;
} pk_recv_t;

static void *control_thread(void *arg) {
    name_attach_t *att = arg;

    /* periodic 1 ms timer that delivers a pulse to our own channel */
    int coid = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) { perror("ConnectAttach"); exit(1); }
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, PK_CTRL_PRIO, PK_PULSE_TICK, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) { perror("timer_create"); exit(1); }
#ifdef TIMER_TOLERANCE
    /* ask for a high-resolution timer (tolerance below one tick); needs PROCMGR_AID_HIGH_RESOLUTION_TIMER */
    struct itimerspec tol = {.it_value = {.tv_sec = 0, .tv_nsec = 1}};
    if (timer_settime(tid, TIMER_TOLERANCE, &tol, NULL) == -1) perror("timer tolerance (continuing with tick-based timer)");
#endif
    struct itimerspec spec = {.it_value = {0, PK_TICK_US * 1000}, .it_interval = {0, PK_TICK_US * 1000}};
    if (timer_settime(tid, 0, &spec, NULL) == -1) { perror("timer_settime"); exit(1); }

    const uint64_t period = cps / (1000000ull / PK_TICK_US);
    uint64_t last = 0;
    pk_recv_t msg;
    for (;;) {
        rcvid_t rcvid = MsgReceive(att->chid, &msg, sizeof msg, NULL);
        if (rcvid == -1) { if (errno == EINTR) continue; perror("MsgReceive"); break; }

        if (rcvid == 0) { /* pulse */
            if (msg.pulse.code == PK_PULSE_TICK) {
                uint64_t c = ClockCycles();
                uint64_t t = (c - t0_cycles) * 1000000ull / cps;
                pk_event e;
                pthread_mutex_lock(&S.lock);
                while (S.cmd_tail != S.cmd_head) apply_command(S.cmd[S.cmd_tail++ % 8], t);
                uint32_t steps = pk_tick(&pump, t, &e);
                (void)steps; /* the simulated motor: steps are counted in pump.steps; a real build drives a GPIO here */
                if (e != PK_EV_NONE) logf_locked("%s (state %s)", pk_event_name(e), pk_state_name(pump.state));
                if (last) {
                    uint64_t interval = c - last;
                    uint64_t dev = interval > period ? interval - period : period - interval;
                    pk_hist_add(&S.jitter, cyc_to_ns(dev));
                    if (interval > 2 * period) S.overruns++;
                }
                last = c;
                S.ticks++;
                S.uptime_ms = t / 1000;
                publish();
                pk_hist_add(&S.exec, cyc_to_ns(ClockCycles() - c));
                pthread_mutex_unlock(&S.lock);
            } else if (msg.pulse.code == _PULSE_CODE_DISCONNECT) {
                ConnectDetach(msg.pulse.scoid); /* sensord went away (crash or restart) */
            }
            continue;
        }
        if (msg.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; } /* name_open() */
        if (msg.type <= _IO_MAX) { MsgError(rcvid, ENOSYS); continue; }
        if (msg.type != PK_MSG_SENSOR) { MsgError(rcvid, EINVAL); continue; }

        /* pressure sample from sensord */
        uint64_t c = ClockCycles();
        pk_sensor_reply_t rep = {0};
        pthread_mutex_lock(&S.lock);
        pk_sensor(&pump, (c - t0_cycles) * 1000000ull / cps);
        S.pressure_x10 = msg.sensor.pressure_x10;
        S.sensor_msgs++;
        if (pump.state == PK_RUNNING || pump.state == PK_KVO) {
            uint64_t d0 = ClockCycles();
            pk_occ_feed(&occ, msg.sensor.pressure_x10, pk_effective_rate(&pump));
            pk_hist_add(&S.detector, cyc_to_ns(ClockCycles() - d0));
            if (occ.alarm || occ.hard_alarm) {
                pk_occlusion(&pump);
                logf_locked("OCCLUSION %s (p=%.3f, %.1f mmHg)", occ.hard_alarm ? "pressure limit" : "detected by model", occ.prob,
                            msg.sensor.pressure_x10 / 10.0);
                occ.alarm = occ.hard_alarm = false;
            }
        }
        rep.rate_ul_h = pk_effective_rate(&pump);
        rep.delivered_nl = pump.delivered_nl;
        rep.sim_occlude = (uint8_t)S.sim_occlude;
        pthread_mutex_unlock(&S.lock);
        MsgReply(rcvid, EOK, &rep, sizeof rep);
    }
    return NULL;
}

/* ------------------------------------------------------------------ /dev/pump resource manager */

static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t io_funcs;
static iofunc_attr_t attr;

static int status_json(char *buf, size_t n) {
    pthread_mutex_lock(&S.lock);
    int len = snprintf(buf, n,
        "{\"uptime_ms\":%" PRIu64 ",\"state\":\"%s\",\"rate_ml_h\":%.3f,\"effective_ml_h\":%.3f,\"delivered_ml\":%.4f,"
        "\"steps\":%" PRIu64 ",\"pressure_mmHg\":%.1f,\"occlusion_prob\":%.4f,\"holds\":%u,\"occlusions\":%u,"
        "\"sensor_restarts\":%u,\"sensor_msgs\":%" PRIu64 ",\"ticks\":%" PRIu64 ",\"overruns\":%" PRIu64 ","
        "\"jitter_us\":{\"p50\":%.2f,\"p99\":%.2f,\"p999\":%.2f,\"max\":%.2f},"
        "\"exec_us\":{\"p99\":%.2f,\"max\":%.2f},\"detector_us\":{\"p99\":%.2f,\"max\":%.2f},\"sim_occlude\":%d,\"platform\":\"QNX 8.0\",\"jitter_hist\":[",
        S.uptime_ms, pk_state_name(S.state), S.rate_ul_h / 1000.0, S.effective_ul_h / 1000.0, S.delivered_nl / 1e6,
        S.steps, S.pressure_x10 / 10.0, S.occl_prob, S.holds, S.occlusions, S.sensor_restarts, S.sensor_msgs, S.ticks, S.overruns,
        pk_hist_percentile(&S.jitter, 50) / 1000.0, pk_hist_percentile(&S.jitter, 99) / 1000.0,
        pk_hist_percentile(&S.jitter, 99.9) / 1000.0, S.jitter.max_ns / 1000.0,
        pk_hist_percentile(&S.exec, 99) / 1000.0, S.exec.max_ns / 1000.0,
        pk_hist_percentile(&S.detector, 99) / 1000.0, S.detector.max_ns / 1000.0, S.sim_occlude);
    /* non-empty jitter buckets as [upper_bound_us, count] */
    int firstb = 1;
    for (unsigned b = 0; b < PK_HIST_BUCKETS && len < (int)n - 400; b++) {
        if (!S.jitter.bucket[b]) continue;
        len += snprintf(buf + len, n - len, "%s[%.2f,%" PRIu64 "]", firstb ? "" : ",", pk_bucket_upper(b) / 1000.0, S.jitter.bucket[b]);
        firstb = 0;
    }
    len += snprintf(buf + len, n - len, "],\"log\":[");
    unsigned first = S.log_head > NEVENTS ? S.log_head - NEVENTS : 0;
    for (unsigned i = first; i < S.log_head && len < (int)n - 160; i++) {
        pk_logline *l = &S.log[i % NEVENTS];
        len += snprintf(buf + len, n - len, "%s{\"t_ms\":%" PRIu64 ",\"text\":\"", i > first ? "," : "", l->t_ms);
        for (const char *p = l->text; *p && len < (int)n - 8; p++) if (*p != '"' && *p != '\\') buf[len++] = *p;
        len += snprintf(buf + len, n - len, "\"}");
    }
    len += snprintf(buf + len, n - len, "]}\n");
    pthread_mutex_unlock(&S.lock);
    return len;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *vocb) {
    iofunc_ocb_t *ocb = (iofunc_ocb_t *)vocb; /* RESMGR_OCB_T defaults to void */
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    static char buf[8192];
    int len = status_json(buf, sizeof buf);
    off_t off = ocb->offset;
    if (off >= len) { _IO_SET_READ_NBYTES(ctp, 0); return _RESMGR_NPARTS(0); }
    size_t nbytes = (size_t)(len - off) < msg->i.nbytes ? (size_t)(len - off) : msg->i.nbytes;
    SETIOV(ctp->iov, buf + off, nbytes);
    _IO_SET_READ_NBYTES(ctp, nbytes);
    ocb->offset += nbytes;
    return _RESMGR_NPARTS(1);
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *vocb) {
    iofunc_ocb_t *ocb = (iofunc_ocb_t *)vocb;
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    char cmd[64] = {0};
    size_t n = msg->i.nbytes < sizeof cmd - 1 ? msg->i.nbytes : sizeof cmd - 1;
    if (resmgr_msgget(ctp, cmd, n, sizeof msg->i) == -1) return errno;
    for (size_t i = 0; i < n; i++) if (cmd[i] == '\n' || cmd[i] == '\r') cmd[i] = 0;
    pthread_mutex_lock(&S.lock);
    if (S.cmd_head - S.cmd_tail < 8) {
        memcpy(S.cmd[S.cmd_head % 8], cmd, sizeof S.cmd[0]); /* cmd is zero-filled and NUL-terminated */
        S.cmd[S.cmd_head % 8][sizeof S.cmd[0] - 1] = 0;
        S.cmd_head++;
        status = EOK;
    } else status = EAGAIN;
    pthread_mutex_unlock(&S.lock);
    if (status != EOK) return status;
    _IO_SET_WRITE_NBYTES(ctp, msg->i.nbytes);
    return EOK;
}

static void *resmgr_thread(void *arg) {
    (void)arg;
    dispatch_t *dpp = dispatch_create();
    if (!dpp) { perror("dispatch_create"); exit(1); }
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read;
    io_funcs.write = io_write;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
    resmgr_attr_t rattr = {.nparts_max = 1, .msg_max_size = 2048};
    if (resmgr_attach(dpp, &rattr, "/dev/pump", _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr) == -1) {
        perror("resmgr_attach /dev/pump");
        exit(1);
    }
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) { perror("dispatch_block"); break; }
        dispatch_handler(ctp);
    }
    return NULL;
}

/* ------------------------------------------------------------------ main */

static void set_prio(int prio) {
    struct sched_param sp = {.sched_priority = prio};
    int rc = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (rc) fprintf(stderr, "pumpd: priority %d: %s\n", prio, strerror(rc));
}

static void *resmgr_start(void *a) { set_prio(PK_RESMGR_PRIO); return resmgr_thread(a); }

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    t0_cycles = ClockCycles();
    pk_init(&pump);
    pk_occ_init(&occ);
    pk_hist_init(&S.jitter, 50000);    /* deadline: 50 µs of jitter */
    pk_hist_init(&S.exec, 1000000);
    pk_hist_init(&S.detector, 1000000);

#ifdef PROCMGR_AID_HIGH_RESOLUTION_TIMER
    procmgr_ability(0, PROCMGR_ADN_ROOT | PROCMGR_AOP_ALLOW | PROCMGR_AID_HIGH_RESOLUTION_TIMER, PROCMGR_AID_EOL);
#endif
    /* lock all memory: no page faults in the control path */
    if (mlockall(MCL_CURRENT | MCL_FUTURE) == -1) perror("mlockall (continuing)");

    name_attach_t *att = name_attach(NULL, PK_NAME, 0);
    if (!att) { perror("name_attach " PK_NAME); return 1; }

    pthread_t rm;
    pthread_create(&rm, NULL, resmgr_start, NULL);

    pthread_mutex_lock(&S.lock);
    logf_locked("pumpd up: %" PRIu64 " cycles/s, control prio %d, 1 kHz pulses", cps, PK_CTRL_PRIO);
    pthread_mutex_unlock(&S.lock);
    set_prio(PK_CTRL_PRIO);
    control_thread(att);
    return 0;
}
