// C1: ./bin/load_test [IPv4 [port [clients [rounds]]]]
// Use a disposable server database. Each run creates new accounts.
#include "common/protocol.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    FrameBuffer input;
    uint8_t output[256];
    size_t sent, length;
    double start;
} Bot;

typedef struct {
    int local, transport, timeout, protocol, rejected;
    double *latency;
    int samples;
} Stats;

static time_t run_time;

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static void drop(struct pollfd *p, int *counter)
{
    ++*counter;
    if (p->fd >= 0) close(p->fd);
    p->fd = -1;
    p->events = 0;
}

// One outstanding request per bot. A barrier keeps all logged-in players
// connected throughout the measured lobby rounds.
static int phase(struct pollfd *fds, Bot *bots, int n, int id, Stats *stats)
{
    int pending = 0, success = 0;
    double deadline = now_ms() + (id == 1 || id == 2 ? 120000 : 15000);
    for (int i = 0; i < n; ++i) {
        if (fds[i].fd < 0) continue;
        Bot *b = &bots[i];
        if (id) {
            char json[256];
            int len;
            if (id <= 2)
                len = snprintf(json, sizeof json,
                    "{\"type\":\"%s\",\"request_id\":%d,\"username\":\"bot%lldx%d_%d\","
                    "\"password\":\"LoadTest123\"}",
                    id == 1 ? "REGISTER" : "LOGIN", id,
                    (long long)run_time, (int)getpid(), i);
            else
                len = snprintf(json, sizeof json,
                    "{\"type\":\"LIST_READY\",\"request_id\":%d}", id);
            if (len < 0 || (size_t)len >= sizeof json ||
                protocol_encode_frame(json, len, b->output, sizeof b->output,
                                      &b->length) != PROTO_OK) {
                drop(&fds[i], &stats->local);
                continue;
            }
            b->sent = 0;
        }
        fds[i].events = POLLOUT;
        ++pending;
    }

    while (pending) {
        int left = (int)(deadline - now_ms());
        if (left <= 0) break;
        int ready = poll(fds, n, left);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) { perror("poll"); exit(2); }
        if (!ready) break;
        for (int i = 0; i < n; ++i) {
            struct pollfd *p = &fds[i];
            Bot *b = &bots[i];
            if (!p->events || !p->revents) continue;
            int *error = NULL;
            if (!id) {
                int code;
                socklen_t size = sizeof code;
                if (getsockopt(p->fd, SOL_SOCKET, SO_ERROR, &code, &size) || code)
                    error = &stats->transport;
            } else if (p->events == POLLOUT) {
                if (!b->sent) b->start = now_ms();
                ssize_t k = send(p->fd, b->output + b->sent, b->length - b->sent, 0);
                if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
                    continue;
                if (k > 0) {
                    b->sent += k;
                    if (b->sent == b->length) p->events = POLLIN;
                    continue;
                }
                error = &stats->transport;
            } else {
                uint8_t bytes[8192];
                char json[PROTOCOL_MAX_PAYLOAD_SIZE + 1];
                size_t len;
                int64_t request;
                ProtocolMsgType type;
                ssize_t k = recv(p->fd, bytes, sizeof bytes, 0);
                if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
                    continue;
                if (k <= 0) {
                    error = &stats->transport;
                } else {
                    ProtocolStatus rc = protocol_buffer_append(&b->input, bytes, k);
                    if (rc == PROTO_OK)
                        rc = protocol_next_frame(&b->input, json, sizeof json, &len);
                    if (rc == PROTO_NEED_MORE) continue;
                    if (rc != PROTO_OK ||
                        protocol_parse_header(json, len, &type, &request) != PROTO_OK ||
                        request != id)
                        error = &stats->protocol;
                    else if (type == MSG_ERROR) {
                        if (!stats->rejected) fprintf(stderr, "Server: %.200s\n", json);
                        error = &stats->rejected;
                    } else if (type != (id <= 2 ? MSG_OK : MSG_READY_LIST))
                        error = &stats->protocol;
                    else if (id > 2)
                        stats->latency[stats->samples++] = now_ms() - b->start;
                }
            }
            --pending;
            p->events = 0;
            if (error) drop(p, error);
            else ++success;
        }
    }
    for (int i = 0; i < n; ++i)
        if (fds[i].events) drop(&fds[i], &stats->timeout);
    return success;
}

static int compare(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static int number(const char *s, int max)
{
    char *end;
    long value = strtol(s, &end, 10);
    return *end || value < 1 || value > max ? 0 : (int)value;
}

int main(int argc, char **argv)
{
    struct sockaddr_in addr = {.sin_family = AF_INET};
    int port = argc > 2 ? number(argv[2], 65535) : 8080;
    int n = argc > 3 ? number(argv[3], 4096) : 100;
    int rounds = argc > 4 ? number(argv[4], 1000) : 10;
    if (argc > 5 || !port || !n || !rounds ||
        inet_pton(AF_INET, argc > 1 ? argv[1] : "127.0.0.1", &addr.sin_addr) != 1) {
        fprintf(stderr, "Usage: %s [IPv4 [port [clients(1-4096) [rounds(1-1000)]]]]\n", argv[0]);
        return 2;
    }
    addr.sin_port = htons(port);
    signal(SIGPIPE, SIG_IGN);
    run_time = time(NULL);
    struct pollfd *fds = calloc(n, sizeof *fds);
    Bot *bots = calloc(n, sizeof *bots);
    Stats stats = {.latency = calloc(n * rounds, sizeof(double))};
    if (!fds || !bots || !stats.latency) { perror("calloc"); return 2; }
    printf("clients=%d rounds=%d local FD_SETSIZE=%d\n", n, rounds, FD_SETSIZE);
    for (int i = 0; i < n; ++i) {
        int fd = fds[i].fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0 || fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
            if (!stats.local) perror("socket/fcntl");
            drop(&fds[i], &stats.local);
        } else if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0 &&
                   errno != EINPROGRESS) {
            drop(&fds[i], &stats.transport);
        }
    }
    int connected = phase(fds, bots, n, 0, &stats);
    int registered = phase(fds, bots, n, 1, &stats);
    int active = phase(fds, bots, n, 2, &stats);
    printf("TCP=%d REGISTER=%d LOGIN=%d\n", connected, registered, active);
    double start = now_ms();
    for (int r = 0; active && r < rounds; ++r)
        active = phase(fds, bots, n, r + 3, &stats);
    double elapsed = now_ms() - start;
    int count = stats.samples;
    printf("LIST_READY=%d/%d (%.2f%%) completed_clients=%d %.2f msg/s\n",
           count, n * rounds, 100.0 * count / (n * rounds), active,
           elapsed > 0 ? count * 1000.0 / elapsed : 0);
    if (count) {
        double sum = 0;
        for (int i = 0; i < count; ++i) sum += stats.latency[i];
        qsort(stats.latency, count, sizeof(double), compare);
        printf("Latency ms: avg=%.2f p95=%.2f p99=%.2f\n", sum / count,
               stats.latency[(95 * count - 1) / 100], stats.latency[(99 * count - 1) / 100]);
    }
    printf("local=%d transport=%d timeout=%d protocol=%d rejected=%d\n",
           stats.local, stats.transport, stats.timeout, stats.protocol, stats.rejected);
    for (int i = 0; i < n; ++i)
        if (fds[i].fd >= 0) close(fds[i].fd);
    free(stats.latency);
    free(bots);
    free(fds);
    return active == n ? 0 : 1;
}
