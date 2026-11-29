/*
 * telemetryd – the bridge between the target and the dashboard on the development host.
 *
 *  target → host: /dev/pump status as one JSON line every 100 ms
 *  host → target: one command per line
 *      start/stop/bolus/clear/sim ...   forwarded to /dev/pump (the resource manager validates them)
 *      chaos kill-sensor                 slay -s KILL sensord   (fault-isolation demo)
 *      chaos hog-fifo                    hog fifo 70 10          (runaway high-priority process)
 *      chaos hog-sporadic                hog sporadic 70 2 10 10 (same code, budgeted by SCHED_SPORADIC)
 *
 * It is an ordinary low-priority process and a client of the resource manager: if it stalls or dies,
 * nothing in the control path notices. The chaos commands exist only to drive the demo.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static void to_pump(const char *line) {
    int fd = open("/dev/pump", O_WRONLY);
    if (fd == -1) return;
    (void)!write(fd, line, strlen(line));
    close(fd);
}

static void run_cmd(char *const argv[]) {
    pid_t pid;
    if (posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ) != 0) fprintf(stderr, "telemetryd: cannot run %s\n", argv[0]);
}

static void handle(char *line) {
    if (!strncmp(line, "chaos kill-sensor", 17)) {
        char *a[] = {"slay", "-f", "-s", "KILL", "sensord", NULL};
        to_pump("note CHAOS: kill -9 sensord");
        run_cmd(a);
    } else if (!strncmp(line, "chaos hog-fifo", 14)) {
        char *a[] = {"hog", "fifo", "70", "10", NULL};
        to_pump("note CHAOS: runaway process at prio 70 (SCHED_FIFO)");
        run_cmd(a);
    } else if (!strncmp(line, "chaos hog-sporadic", 18)) {
        char *a[] = {"hog", "sporadic", "70", "2", "10", "10", NULL};
        to_pump("note CHAOS: same runaway process under SCHED_SPORADIC 2ms/10ms");
        run_cmd(a);
    } else if (line[0]) {
        to_pump(line);
    }
}

int main(int argc, char **argv) {
    int port = argc > 1 ? atoi(argv[1]) : 8090;
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN); /* reap chaos children automatically */
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(srv, (struct sockaddr *)&a, sizeof a) == -1 || listen(srv, 4) == -1) { perror("telemetryd: bind/listen"); return 1; }
    fprintf(stderr, "telemetryd: serving /dev/pump on tcp/%d\n", port);
    for (;;) {
        int c = accept(srv, NULL, NULL);
        if (c == -1) continue;
        char buf[8192], in[512];
        size_t inlen = 0;
        for (;;) {
            int fd = open("/dev/pump", O_RDONLY);
            ssize_t n = fd == -1 ? 0 : read(fd, buf, sizeof buf - 1);
            if (fd != -1) close(fd);
            if (n <= 0) n = snprintf(buf, sizeof buf, "{\"error\":\"pumpd not running\"}\n");
            if (write(c, buf, (size_t)n) != n) break;
            /* wait up to 100 ms for commands */
            fd_set rf;
            FD_ZERO(&rf);
            FD_SET(c, &rf);
            struct timeval tv = {0, 100000};
            if (select(c + 1, &rf, NULL, NULL, &tv) > 0) {
                ssize_t r = read(c, in + inlen, sizeof in - 1 - inlen);
                if (r <= 0) break;
                inlen += (size_t)r;
                in[inlen] = 0;
                char *nl;
                while ((nl = strchr(in, '\n'))) {
                    *nl = 0;
                    handle(in);
                    memmove(in, nl + 1, inlen - (size_t)(nl + 1 - in) + 1);
                    inlen = strlen(in);
                }
                if (inlen >= sizeof in - 1) inlen = 0;
            }
        }
        close(c);
    }
}
