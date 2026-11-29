/*
 * sensord – simulated line-pressure sensor driver (a separate process, on purpose).
 *
 * Every 10 ms (timer pulse) it samples the IV-line model and sends the reading to pumpd with MsgSend().
 * pumpd replies with the current flow and delivered volume, which feed back into the line model.
 * On real hardware this file is where the ADC/I²C driver would live; the rest of the system is unchanged.
 *
 * Because it is its own process, a crash here cannot corrupt pumpd: QNX's microkernel isolates them.
 * Try it:  slay -s KILL sensord   → pumpd holds the motor within 50 ms, pkguard restarts sensord, dosing resumes.
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "../core/plant.h"
#include "proto.h"

#define PULSE_SAMPLE (_PULSE_CODE_MINAVAIL + 1)

int main(int argc, char **argv) {
    uint64_t seed = argc > 1 ? strtoull(argv[1], NULL, 10) : (uint64_t)time(NULL);
    struct sched_param sp = {.sched_priority = PK_SENSOR_PRIO};
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    int coid = -1;
    for (int tries = 0; coid == -1; tries++) {      /* pumpd may still be starting */
        coid = name_open(PK_NAME, 0);
        if (coid == -1) {
            if (tries == 0) fprintf(stderr, "sensord: waiting for pumpd...\n");
            usleep(20000);
        }
    }

    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    int self = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, self, PK_SENSOR_PRIO, PULSE_SAMPLE, 0);
    timer_t tid;
    timer_create(CLOCK_MONOTONIC, &ev, &tid);
    struct itimerspec spec = {.it_value = {0, 10000000}, .it_interval = {0, 10000000}};
    timer_settime(tid, 0, &spec, NULL);

    pk_plant pl;
    pk_plant_init(&pl, seed);
    pk_sensor_msg_t msg = {.type = PK_MSG_SENSOR};
    pk_sensor_reply_t rep = {0};
    uint64_t last_delivered = 0;
    int first = 1;
    fprintf(stderr, "sensord: up (pid %d), sampling at 100 Hz\n", getpid());

    for (;;) {
        struct _pulse p;
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1) { if (errno == EINTR) continue; perror("MsgReceivePulse"); return 1; }
        if (p.code != PULSE_SAMPLE) continue;
        pk_plant_set_occluded(&pl, rep.sim_occlude != 0);
        uint64_t delta = first ? 0 : rep.delivered_nl - last_delivered;
        if (rep.delivered_nl < last_delivered) delta = 0; /* pump restarted: counter reset */
        msg.pressure_x10 = pk_plant_step(&pl, 10000, delta, rep.rate_ul_h);
        last_delivered = rep.delivered_nl;
        first = 0;
        msg.seq++;
        if (MsgSend(coid, &msg, sizeof msg, &rep, sizeof rep) == -1) {
            perror("sensord: MsgSend (pumpd gone?)");
            return 2;
        }
    }
}
