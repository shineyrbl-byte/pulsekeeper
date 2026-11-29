/*
 * hostsim – runs the Pulsekeeper core on a general-purpose OS (macOS / Linux) at a real 1 kHz,
 * speaking the same TCP protocol as qnx/telemetryd, so the dashboard can be developed without a target.
 *
 * It is a SIMULATION and labels itself "host simulation" in every status line. It also makes a useful
 * baseline: the same control code, timed by nanosleep() on a desktop OS instead of QNX timer pulses.
 *
 *   make -C tools hostsim && ./build/hostsim [port]
 */
#define _DARWIN_C_SOURCE
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "../core/occlusion.h"
#include "../core/plant.h"
#include "../core/pump.h"
#include "../core/timing.h"

#define NEVENTS 16

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pk_pump pump;
static pk_occ occ;
static pk_plant plant;
static pk_hist jitter, exec_h, detector;
static int32_t pressure_x10;
static int sim_occlude, sensor_dead_until_ms = 0;
static uint32_t sensor_restarts;
static uint64_t ticks, overruns, sensor_msgs, uptime_ms, t0;
static struct { char text[96]; uint64_t t_ms; } logv[NEVENTS];
static unsigned log_head;
static char cmdq[8][64];
static unsigned cmd_head, cmd_tail;

static uint64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void logf_locked(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    unsigned i = log_head++ % NEVENTS;
    vsnprintf(logv[i].text, sizeof logv[i].text, fmt, ap);
    va_end(ap);
    logv[i].t_ms = uptime_ms;
    fprintf(stderr, "[hostsim %8.3f] %s\n", uptime_ms / 1000.0, logv[i].text);
}

static void apply(const char *c) {
    const char *why = NULL;
    double a = 0, b = 0;
    uint64_t t = uptime_ms * 1000;
    if (sscanf(c, "start %lf %lf", &a, &b) >= 1) {
        if (pk_start(&pump, (uint32_t)(a * 1000 + .5), (uint32_t)(b * 1000 + .5), t, &why)) { pk_occ_reset(&occ); logf_locked("start %.2f mL/h", a); }
        else logf_locked("rejected start: %s", why);
    } else if (!strncmp(c, "stop", 4)) { pk_stop(&pump); logf_locked("stop"); }
    else if (sscanf(c, "bolus %lf %lf", &a, &b) == 2) {
        if (pk_bolus(&pump, (uint32_t)(a * 1000 + .5), (uint32_t)(b * 1000 + .5), t, &why)) logf_locked("bolus %.2f mL at %.0f mL/h", a, b);
        else logf_locked("rejected bolus: %s", why);
    } else if (!strncmp(c, "clear", 5)) { if (pk_clear_occlusion(&pump, t)) { pk_occ_reset(&occ); logf_locked("occlusion cleared by operator"); } }
    else if (!strncmp(c, "sim occlude", 11)) { sim_occlude = 1; logf_locked("SIM: line blocked"); }
    else if (!strncmp(c, "sim clear", 9)) { sim_occlude = 0; logf_locked("SIM: line unblocked"); }
    else if (!strncmp(c, "stats reset", 11)) { pk_hist_init(&jitter, 50000); pk_hist_init(&exec_h, 1000000); pk_hist_init(&detector, 1000000); overruns = 0; logf_locked("stats reset"); }
    else if (!strncmp(c, "chaos kill-sensor", 17)) { sensor_dead_until_ms = (int)uptime_ms + 300; logf_locked("CHAOS: kill -9 sensord (simulated)"); }
    else if (!strncmp(c, "chaos hog", 9)) logf_locked("the runaway-process demo needs QNX (SCHED_SPORADIC)");
    else logf_locked("unknown command: %.40s", c);
}

static void *control(void *arg) {
    (void)arg;
    const uint64_t period = PK_TICK_US * 1000ull;
    uint64_t next = mono_ns() + period, last_delivered = 0, last_wake = 0;
    int was_dead = 0;
    for (;;) {
        uint64_t now = mono_ns();
        if (next > now) {
            struct timespec d = {0, (long)(next - now)};
            nanosleep(&d, NULL);
        }
        uint64_t wake = mono_ns();
        pthread_mutex_lock(&lock);
        if (last_wake) {
            uint64_t interval = wake - last_wake, dev = interval > period ? interval - period : period - interval;
            pk_hist_add(&jitter, dev);
            if (interval > 2 * period) overruns++;
        }
        last_wake = wake;
        uptime_ms = (wake - t0) / 1000000ull;
        while (cmd_tail != cmd_head) apply(cmdq[cmd_tail++ % 8]);
        uint64_t t_us = (wake - t0) / 1000ull;
        pk_event e;
        pk_tick(&pump, t_us, &e);
        if (e != PK_EV_NONE) logf_locked("%s (state %s)", pk_event_name(e), pk_state_name(pump.state));
        if (++ticks % 10 == 0) { /* the "sensor process": 100 Hz */
            int dead = (int)uptime_ms < sensor_dead_until_ms;
            if (!dead && was_dead) { sensor_restarts++; logf_locked("sensor_restart #%u (simulated supervisor)", sensor_restarts); }
            was_dead = dead;
            if (!dead) {
                uint64_t delta = pump.delivered_nl >= last_delivered ? pump.delivered_nl - last_delivered : 0;
                last_delivered = pump.delivered_nl;
                pk_plant_set_occluded(&plant, sim_occlude);
                pressure_x10 = pk_plant_step(&plant, 10000, delta, pk_effective_rate(&pump));
                pk_sensor(&pump, t_us);
                sensor_msgs++;
                if (pump.state == PK_RUNNING || pump.state == PK_KVO) {
                    uint64_t d0 = mono_ns();
                    pk_occ_feed(&occ, pressure_x10, pk_effective_rate(&pump));
                    pk_hist_add(&detector, mono_ns() - d0);
                    if (occ.alarm || occ.hard_alarm) {
                        pk_occlusion(&pump);
                        logf_locked("OCCLUSION %s (p=%.3f, %.1f mmHg)", occ.hard_alarm ? "pressure limit" : "detected by model", occ.prob, pressure_x10 / 10.0);
                        occ.alarm = occ.hard_alarm = false;
                    }
                }
            }
        }
        pk_hist_add(&exec_h, mono_ns() - wake);
        pthread_mutex_unlock(&lock);
        next += period;
        if (mono_ns() > next + 100 * period) next = mono_ns() + period; /* after a long stall, don't spin catching up */
    }
    return NULL;
}

static int status(char *buf, size_t n) {
    pthread_mutex_lock(&lock);
    int len = snprintf(buf, n,
        "{\"uptime_ms\":%" PRIu64 ",\"state\":\"%s\",\"rate_ml_h\":%.3f,\"effective_ml_h\":%.3f,\"delivered_ml\":%.4f,"
        "\"steps\":%" PRIu64 ",\"pressure_mmHg\":%.1f,\"occlusion_prob\":%.4f,\"holds\":%u,\"occlusions\":%u,"
        "\"sensor_restarts\":%u,\"sensor_msgs\":%" PRIu64 ",\"ticks\":%" PRIu64 ",\"overruns\":%" PRIu64 ","
        "\"jitter_us\":{\"p50\":%.2f,\"p99\":%.2f,\"p999\":%.2f,\"max\":%.2f},"
        "\"exec_us\":{\"p99\":%.2f,\"max\":%.2f},\"detector_us\":{\"p99\":%.2f,\"max\":%.2f},\"sim_occlude\":%d,"
        "\"platform\":\"macOS (host simulation)\",\"jitter_hist\":[",
        uptime_ms, pk_state_name(pump.state), pump.rate_ul_h / 1000.0, pk_effective_rate(&pump) / 1000.0, pump.delivered_nl / 1e6,
        pump.steps, pressure_x10 / 10.0, occ.prob, pump.holds, pump.occlusions, sensor_restarts, sensor_msgs, ticks, overruns,
        pk_hist_percentile(&jitter, 50) / 1000.0, pk_hist_percentile(&jitter, 99) / 1000.0, pk_hist_percentile(&jitter, 99.9) / 1000.0,
        jitter.max_ns / 1000.0, pk_hist_percentile(&exec_h, 99) / 1000.0, exec_h.max_ns / 1000.0,
        pk_hist_percentile(&detector, 99) / 1000.0, detector.max_ns / 1000.0, sim_occlude);
    int firstb = 1;
    for (unsigned b = 0; b < PK_HIST_BUCKETS; b++) {
        if (!jitter.bucket[b]) continue;
        len += snprintf(buf + len, n - len, "%s[%.2f,%" PRIu64 "]", firstb ? "" : ",", pk_bucket_upper(b) / 1000.0, jitter.bucket[b]);
        firstb = 0;
    }
    len += snprintf(buf + len, n - len, "],\"log\":[");
    unsigned first = log_head > NEVENTS ? log_head - NEVENTS : 0;
    for (unsigned i = first; i < log_head; i++)
        len += snprintf(buf + len, n - len, "%s{\"t_ms\":%" PRIu64 ",\"text\":\"%s\"}", i > first ? "," : "", logv[i % NEVENTS].t_ms, logv[i % NEVENTS].text);
    len += snprintf(buf + len, n - len, "]}\n");
    pthread_mutex_unlock(&lock);
    return len;
}

int main(int argc, char **argv) {
    int port = argc > 1 ? atoi(argv[1]) : 8090;
    signal(SIGPIPE, SIG_IGN);
    t0 = mono_ns();
    pk_init(&pump);
    pk_occ_init(&occ);
    pk_plant_init(&plant, (uint64_t)time(NULL));
    pk_hist_init(&jitter, 50000);
    pk_hist_init(&exec_h, 1000000);
    pk_hist_init(&detector, 1000000);
    pthread_t th;
    pthread_create(&th, NULL, control, NULL);
    int srv = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (bind(srv, (struct sockaddr *)&a, sizeof a) == -1 || listen(srv, 4) == -1) { perror("bind"); return 1; }
    fprintf(stderr, "hostsim: HOST SIMULATION of Pulsekeeper on tcp/%d (not QNX)\n", port);
    for (;;) {
        int c = accept(srv, NULL, NULL);
        if (c == -1) continue;
        char buf[8192], in[512];
        size_t inlen = 0;
        for (;;) {
            int n = status(buf, sizeof buf);
            if (write(c, buf, (size_t)n) != n) break;
            fd_set rf; FD_ZERO(&rf); FD_SET(c, &rf);
            struct timeval tv = {0, 100000};
            if (select(c + 1, &rf, NULL, NULL, &tv) > 0) {
                ssize_t r = read(c, in + inlen, sizeof in - 1 - inlen);
                if (r <= 0) break;
                inlen += (size_t)r; in[inlen] = 0;
                char *nl;
                while ((nl = strchr(in, '\n'))) {
                    *nl = 0;
                    pthread_mutex_lock(&lock);
                    if (in[0] && cmd_head - cmd_tail < 8) { strncpy(cmdq[cmd_head % 8], in, 63); cmd_head++; }
                    pthread_mutex_unlock(&lock);
                    memmove(in, nl + 1, inlen - (size_t)(nl + 1 - in) + 1);
                    inlen = strlen(in);
                }
                if (inlen >= sizeof in - 1) inlen = 0;
            }
        }
        close(c);
    }
}
