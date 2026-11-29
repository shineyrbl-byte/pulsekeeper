/*
 * telemetryd – streams /dev/pump status as JSON lines over TCP (default port 8090), 10 times a second,
 * to the dashboard on the development host. It is an ordinary low-priority client of the resource
 * manager: if it stalls or dies, nothing in the control path notices.
 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char **argv) {
    int port = argc > 1 ? atoi(argv[1]) : 8090;
    signal(SIGPIPE, SIG_IGN);
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(srv, (struct sockaddr *)&a, sizeof a) == -1 || listen(srv, 4) == -1) { perror("telemetryd: bind/listen"); return 1; }
    fprintf(stderr, "telemetryd: serving /dev/pump on tcp/%d\n", port);
    for (;;) {
        int c = accept(srv, NULL, NULL);
        if (c == -1) continue;
        char buf[4096];
        for (;;) {
            int fd = open("/dev/pump", O_RDONLY);
            ssize_t n = fd == -1 ? 0 : read(fd, buf, sizeof buf - 1);
            if (fd != -1) close(fd);
            if (n <= 0) n = snprintf(buf, sizeof buf, "{\"error\":\"pumpd not running\"}\n");
            if (write(c, buf, (size_t)n) != n) break;
            usleep(100000);
        }
        close(c);
    }
}
