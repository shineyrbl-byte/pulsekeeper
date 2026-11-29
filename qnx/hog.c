/*
 * hog – a deliberately misbehaving process (think: a buggy UI or logging daemon stuck in a loop).
 *
 *   hog fifo <prio> [seconds]                      busy loop under SCHED_FIFO at <prio>
 *   hog sporadic <prio> <budget_ms> <period_ms> [seconds]
 *                                                 same loop, but under SCHED_SPORADIC: it may run at <prio>
 *                                                 for <budget_ms> every <period_ms>, then drops to priority 1
 *
 * The demo: at prio 70 under FIFO it starves pumpd's control loop (prio 60) — on ANY OS, priority is law.
 * Under SCHED_SPORADIC with a 2 ms / 10 ms budget the same runaway code can't take more than 20% of the CPU
 * at high priority, and pumpd keeps its 1 kHz deadline. (QNX 8.0 replaced adaptive partitioning with this
 * kind of budgeted scheduling.)
 */
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static volatile unsigned long long spins;
static int g_seconds;
static double g_cpu[16];

static void *spin(void *arg) {
    int idx = (int)(intptr_t)arg;
    struct timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    do {
        for (int i = 0; i < 100000; i++) spins++;
        clock_gettime(CLOCK_MONOTONIC, &now);
    } while (now.tv_sec - start.tv_sec < g_seconds);
    /* how much CPU did this thread actually get? (its own runtime clock, read before it exits) */
    struct timespec cpu = {0};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu);
    g_cpu[idx] = cpu.tv_sec + cpu.tv_nsec / 1e9;
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: hog fifo <prio> [s] | hog sporadic <prio> <budget_ms> <period_ms> [s]\n"); return 2; }
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = atoi(argv[2]);
    int policy = SCHED_FIFO, seconds = 20;
    if (!strcmp(argv[1], "sporadic")) {
        if (argc < 5) return 2;
        policy = SCHED_SPORADIC;
        sp.sched_ss_low_priority = 1;
        sp.sched_ss_max_repl = 5;
        sp.sched_ss_init_budget.tv_nsec = atol(argv[3]) * 1000000L;
        sp.sched_ss_repl_period.tv_nsec = atol(argv[4]) * 1000000L;
        if (argc > 5) seconds = atoi(argv[5]);
    } else if (argc > 3) seconds = atoi(argv[3]);

    /* one busy thread per CPU, so the runaway really can occupy the whole machine */
    int ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (ncpu < 1) ncpu = 1;
    if (ncpu > 16) ncpu = 16;
    g_seconds = seconds;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setinheritsched(&at, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&at, policy);
    pthread_attr_setschedparam(&at, &sp);
    pthread_t th[16];
    for (int i = 0; i < ncpu; i++) {
        int rc = pthread_create(&th[i], &at, spin, (void *)(intptr_t)i);
        if (rc) { fprintf(stderr, "hog: thread %d: %s\n", i, strerror(rc)); return 1; }
    }
    fprintf(stderr, "hog: %d threads, %s prio %d for %d s\n", ncpu, policy == SCHED_SPORADIC ? "SCHED_SPORADIC" : "SCHED_FIFO", sp.sched_priority, seconds);
    double total = 0;
    for (int i = 0; i < ncpu; i++) {
        pthread_join(th[i], NULL);
        total += g_cpu[i];
    }
    fprintf(stderr, "hog: done, used %.2f CPU-seconds of %d available\n", total, ncpu * seconds);
    return 0;
}
