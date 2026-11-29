/*
 * pkguard – supervisor: starts sensord and restarts it whenever it dies, then tells pumpd.
 *
 * Restart is fast because a QNX process start is cheap and pumpd never stopped: the dose state lives
 * in pumpd, which merely held the motor while readings were missing.
 *
 *   pkguard [path/to/sensord]
 */
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

static void note(const char *fmt, int a, double b) {
    char buf[112] = "note ";
    int n = 5 + snprintf(buf + 5, sizeof buf - 5, fmt, a, b); /* pumpd logs "note ..." lines as supervisor events */
    int fd = open("/dev/pump", O_WRONLY);
    if (fd != -1) { (void)!write(fd, buf, (size_t)n); close(fd); }
    fprintf(stderr, "[pkguard] %s\n", buf + 5);
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "sensord";
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    unsigned restarts = 0;
    for (;;) {
        pid_t pid;
        char *args[] = {(char *)path, NULL};
        uint64_t t0 = ClockCycles();
        int rc = posix_spawnp(&pid, path, NULL, NULL, args, environ);
        if (rc) { fprintf(stderr, "pkguard: spawn %s: %s\n", path, strerror(rc)); sleep(1); continue; }
        if (restarts) note("sensor_restart #%d (spawned in %.2f ms)", (int)restarts, (ClockCycles() - t0) * 1000.0 / cps);
        int st;
        while (waitpid(pid, &st, 0) == -1 && errno == EINTR) {}
        restarts++;
        if (WIFSIGNALED(st)) note("sensord killed by signal %d (+%.0f)", WTERMSIG(st), 0);
        else note("sensord exited with status %d (+%.0f)", WEXITSTATUS(st), 0);
        if (restarts > 20) usleep(200000); /* crash loop: back off, never spin */
        else usleep(5000);
    }
}
