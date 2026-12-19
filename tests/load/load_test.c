// C1: ./bin/load_test [IPv4 [port [clients [rounds]]]]
// C2: ./bin/load_test matches IPv4 port pairs [server.db]
// C3: ./bin/load_test torture IPv4 port normal_pairs [server.db]
// Use a disposable server database. Each run creates new accounts.
#include "common/protocol.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <netinet/tcp.h>
#include <sqlite3.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

typedef struct Bot {
    struct Bot *peer;
    char name[33];
    int black, event;
    int64_t uid, score, challenge, mid, delta;
    int64_t chunks, bytes, seq, received;
    FrameBuffer input;
    uint8_t output[256];
    size_t sent, length;
    double start;
} Bot;

typedef struct {
    int local, transport, timeout, protocol, rejected;
    double *latency;
    Bot *fragment, *slow;
    int torture, normal_logs;
    int samples, parallel, logs, messages;
    int64_t delta;
    double last_move;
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

enum { CHALLENGE = 3, ACCEPT, FIRST_MOVE, LAST_MOVE = FIRST_MOVE + 3 };
static const char *from[] = {"f2", "e7", "g2", "d8"};
static const char *to[] = {"f3", "e5", "g4", "h4"};

static int match_request(char *json, size_t cap, Bot *b, int id)
{
    if (id == CHALLENGE)
        return snprintf(json, cap, "{\"type\":\"CHALLENGE\",\"request_id\":%d,"
                        "\"target_user_id\":%" PRId64 "}", id, b->peer->uid);
    if (id == ACCEPT)
        return snprintf(json, cap, "{\"type\":\"CHALLENGE_REPLY\",\"request_id\":%d,"
                        "\"challenge_id\":%" PRId64 ",\"accept\":true}", id, b->challenge);
    int ply = id - FIRST_MOVE;
    return snprintf(json, cap, "{\"type\":\"MOVE\",\"request_id\":%d,\"match_id\":%" PRId64
                    ",\"expected_ply\":%d,\"from\":\"%s\",\"to\":\"%s\"}",
                    id, b->mid, ply, from[ply], to[ply]);
}

static int64_t field(const char *json, const char *key)
{
    int64_t value;
    return protocol_json_get_int(json, key, &value) == PROTO_OK ? value : INT64_MIN;
}

static int equals(const char *json, const char *key, const char *expected)
{
    char value[64];
    return protocol_json_get_string(json, key, value, sizeof value) == PROTO_OK &&
           strcmp(value, expected) == 0;
}

enum Event { ACK, INVITE, UPDATE, START, MOVE, RESULT, BEGIN, CHUNK, DONE, INVALID };

// Both connections must independently see the same match, moves and settlement.
static enum Event consume(Bot *b, int id, ProtocolMsgType type, int64_t request,
                          const char *json, Stats *stats)
{
    Bot *white = b->black ? b->peer : b;
    Bot *black = white->peer;
    int64_t mid = field(json, "match_id");
    switch (b->event) {
    case ACK:
        if (type != MSG_OK || request != id) return INVALID;
        if (id == CHALLENGE) {
            b->challenge = field(json, "challenge_id");
            return b->challenge > 0 ? DONE : INVALID;
        }
        if (id == ACCEPT) {
            b->mid = mid;
            return mid > 0 ? UPDATE : INVALID;
        }
        return MOVE;
    case INVITE:
        b->challenge = field(json, "challenge_id");
        return type == MSG_CHALLENGE_RECEIVED && b->challenge > 0 &&
               field(json, "challenger_user_id") == white->uid ? DONE : INVALID;
    case UPDATE:
        if (type != MSG_CHALLENGE_UPDATED || !equals(json, "status", "ACCEPTED") ||
            field(json, "challenge_id") != b->challenge || mid <= 0 ||
            (b->black && b->mid != mid)) return INVALID;
        b->mid = mid;
        return START;
    case START:
        return type == MSG_MATCH_STARTED && mid == b->mid &&
               field(json, "white_user_id") == white->uid &&
               field(json, "black_user_id") == black->uid &&
               field(json, "ply") == 0 ? DONE : INVALID;
    default:
        break;
    }
    if (mid != b->mid) return INVALID;
    int ply = id - FIRST_MOVE;
    switch (b->event) {
    case MOVE:
        if (type != MSG_MOVE_APPLIED || field(json, "ply") != ply + 1 ||
            !equals(json, "from", from[ply]) || !equals(json, "to", to[ply])) return INVALID;
        if (b->black == ply % 2) {
            stats->last_move = now_ms();
            stats->latency[stats->samples++] = stats->last_move - b->start;
        }
        return id == LAST_MOVE ? RESULT : DONE;
    case RESULT:
        if (type != MSG_MATCH_RESULT || !equals(json, "result", "BLACK_WIN") ||
            !equals(json, "reason", b == stats->slow ? "DISCONNECT" : "CHECKMATE") || field(json, "white_delta") != -3 ||
            field(json, "black_delta") != 3 || field(json, "white_score") != white->score - 3 ||
            field(json, "black_score") != black->score + 3) return INVALID;
        b->delta = field(json, b->black ? "black_delta" : "white_delta");
        stats->delta += b->delta;
        if (b == stats->slow) {
            white->delta = field(json, "white_delta");
            stats->delta += white->delta;
        }
        return BEGIN;
    case BEGIN:
        if (type != MSG_LOG_BEGIN) return INVALID;
        b->chunks = field(json, "chunk_count");
        b->bytes = field(json, "total_bytes");
        return b->chunks > 0 && b->bytes > 0 ? CHUNK : INVALID;
    case CHUNK:
        if (type == MSG_LOG_END) {
            if (b->seq != b->chunks || b->received != b->bytes ||
                field(json, "chunk_count") != b->chunks ||
                field(json, "total_bytes") != b->bytes) return INVALID;
            stats->logs++;
            if (stats->fragment && b != stats->fragment && b != stats->fragment->peer &&
                b != stats->slow && stats->fragment->sent < stats->fragment->length)
                ++stats->normal_logs;
            return DONE;
        }
        char data[PROTOCOL_MAX_PAYLOAD_SIZE + 1];
        if (type != MSG_LOG_CHUNK || field(json, "seq") != b->seq ||
            protocol_json_get_string(json, "data", data, sizeof data) != PROTO_OK) return INVALID;
        ++b->seq;
        b->received += strlen(data);
        return b->seq <= b->chunks && b->received <= b->bytes ? CHUNK : INVALID;
    default:
        return INVALID;
    }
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
        int game = stats->parallel && id >= CHALLENGE;
        int sender = !game || b->black == (id - CHALLENGE) % 2;
        if (game)
            b->event = sender ? ACK : id == CHALLENGE ? INVITE : id == ACCEPT ? UPDATE : MOVE;
        if (id && sender) {
            char json[256];
            int len;
            if (id <= 2) {
                snprintf(b->name, sizeof b->name, "bot%lldx%d_%d",
                         (long long)run_time, (int)getpid(), i);
                len = snprintf(json, sizeof json,
                    "{\"type\":\"%s\",\"request_id\":%d,\"username\":\"%s\","
                    "\"password\":\"LoadTest123\"}",
                    id == 1 ? "REGISTER" : "LOGIN", id, b->name);
            } else if (game)
                len = match_request(json, sizeof json, b, id);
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
        fds[i].events = sender ? POLLOUT : POLLIN;
        ++pending;
    }

    // Pace only the fault socket. Other boards remain eligible for poll.
    Bot *fragment = id == LAST_MOVE ? stats->fragment : NULL;
    struct pollfd *paused = NULL;
    double resume = 0;
    while (pending) {
        int left = (int)(deadline - now_ms());
        if (left <= 0) break;
        if (paused) {
            int wait = (int)(resume - now_ms()) + 1;
            if (wait <= 0) {
                paused->events = POLLOUT;
                paused = NULL;
            } else if (wait < left) left = wait;
        }
        int ready = poll(fds, n, left);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) { perror("poll"); exit(2); }
        if (!ready) continue;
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
                ssize_t k = send(p->fd, b->output + b->sent, b == fragment ? 1 : b->length - b->sent, 0);
                if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
                    continue;
                if (k > 0) {
                    b->sent += k;
                    if (b->sent == b->length) p->events = POLLIN;
                    else if (b == fragment) {
                        paused = p;
                        p->events = 0;
                        resume = now_ms() + 3;
                    }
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
                    int game = stats->parallel && id >= CHALLENGE;
                    while (rc != PROTO_NEED_MORE) {
                        if (rc != PROTO_OK ||
                            protocol_parse_header(json, len, &type, &request) != PROTO_OK) {
                            error = &stats->protocol;
                            break;
                        }
                        if (type == MSG_ERROR) {
                            if (!stats->rejected) fprintf(stderr, "Server: %.200s\n", json);
                            error = &stats->rejected;
                            break;
                        }
                        if (!game) {
                            if (request != id || type != (id <= 2 ? MSG_OK : MSG_READY_LIST))
                                error = &stats->protocol;
                            else if (id == 2 && stats->parallel) {
                                b->uid = field(json, "user_id");
                                b->score = field(json, "score");
                                if (b->uid <= 0 || b->score != 0) error = &stats->protocol;
                            } else if (id > 2)
                                stats->latency[stats->samples++] = now_ms() - b->start;
                            break;
                        }
                        ++stats->messages;
                        b->event = consume(b, id, type, request, json, stats);
                        if (b->event == INVALID) {
                            if (!stats->protocol) fprintf(stderr, "Unexpected event: %.200s\n", json);
                            error = &stats->protocol;
                            break;
                        }
                        if (b->event == DONE) break;
                        rc = protocol_next_frame(&b->input, json, sizeof json, &len);
                    }
                    if (!error && rc == PROTO_NEED_MORE) continue;
                }
            }
            --pending;
            p->events = 0;
            if (error) drop(p, error);
            else ++success;
        }
    }
    if (paused) paused->events = POLLOUT;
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

static int by_uid(const void *a, const void *b)
{
    const Bot *x = *(Bot *const *)a, *y = *(Bot *const *)b;
    return (x->uid > y->uid) - (x->uid < y->uid);
}

static int scores(sqlite3 *db, Bot *bots, int n, int64_t *total)
{
    sqlite3_stmt *stmt = NULL;
    int ok = sqlite3_prepare_v2(db, "SELECT SUM(score) FROM users", -1, &stmt, NULL) == SQLITE_OK &&
             sqlite3_step(stmt) == SQLITE_ROW;
    if (ok) *total = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    if (!ok || sqlite3_prepare_v2(db, "SELECT score FROM users WHERE user_id=? AND username=?",
                                  -1, &stmt, NULL) != SQLITE_OK) return 0;
    for (int i = 0; ok && i < n; ++i) {
        sqlite3_bind_int64(stmt, 1, bots[i].uid);
        sqlite3_bind_text(stmt, 2, bots[i].name, -1, SQLITE_STATIC);
        ok = sqlite3_step(stmt) == SQLITE_ROW &&
             sqlite3_column_int64(stmt, 0) == bots[i].score + bots[i].delta;
        sqlite3_reset(stmt);
    }
    sqlite3_finalize(stmt);
    return ok;
}

// Read exactly one frame at a time so LOG_CHUNK stays in the socket
// even when the server coalesces the entire log into a single TCP segment.
static int slow_until(int fd, Stats *stats, enum Event target)
{
    Bot *b = stats->slow;
    double deadline = now_ms() + 15000;
    while (b->event != (int)target) {
        struct pollfd p = {.fd = fd, .events = POLLIN};
        int left = (int)(deadline - now_ms());
        if (left <= 0) return 0;
        int ready = poll(&p, 1, left);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) return 0;
        size_t need = PROTOCOL_FRAME_HEADER_SIZE;
        if (b->input.len >= need) {
            uint32_t size = protocol_read_be32(b->input.data);
            if (!size || size > PROTOCOL_MAX_PAYLOAD_SIZE) return 0;
            need += size;
        }
        ssize_t k = recv(fd, b->input.data + b->input.len, need - b->input.len, 0);
        if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (k <= 0) return 0;
        b->input.len += k;
        char json[PROTOCOL_MAX_PAYLOAD_SIZE + 1];
        size_t len;
        ProtocolMsgType type;
        int64_t request;
        ProtocolStatus rc = protocol_next_frame(&b->input, json, sizeof json, &len);
        if (rc == PROTO_NEED_MORE) continue;
        if (rc != PROTO_OK || protocol_parse_header(json, len, &type, &request) != PROTO_OK)
            return 0;
        ++stats->messages;
        b->event = consume(b, LAST_MOVE, type, request, json, stats);
        if (b->event == INVALID) return 0;
    }
    return 1;
}

static int start_faults(struct pollfd *fds, Bot *bots, Stats *stats)
{
    struct pollfd *white = &fds[stats->slow->peer - bots];
    struct pollfd *black = &fds[stats->slow - bots];
    int one = 1;
    struct linger reset = {.l_onoff = 1, .l_linger = 0};
    if (setsockopt(fds[stats->fragment - bots].fd, IPPROTO_TCP, TCP_NODELAY,
                   &one, sizeof one) ||
        setsockopt(white->fd, SOL_SOCKET, SO_LINGER, &reset, sizeof reset)) {
        perror("setsockopt");
        return -1;
    }
    close(white->fd);
    white->fd = -1;
    stats->slow->event = RESULT;
    if (!slow_until(black->fd, stats, CHUNK)) {
        fprintf(stderr, "Expected BLACK_WIN/DISCONNECT and LOG_BEGIN after reset\n");
        return -1;
    }
    int fd = black->fd;
    black->fd = -1;
    return fd;
}

static int matches(struct pollfd *fds, Bot *bots, int n, Stats *stats, sqlite3 *db)
{
    // New accounts all start at zero. Adjacent IDs are adjacent in the ranking.
    Bot *order[404];
    for (int i = 0; i < n; ++i) order[i] = &bots[i];
    qsort(order, n, sizeof *order, by_uid);
    for (int i = 0; i < n; ++i) {
        order[i]->black = i % 2;
        order[i]->peer = order[i ^ 1];
    }
    int64_t before = 0, after = 0;
    if (db && !scores(db, bots, n, &before)) {
        fprintf(stderr, "Cannot verify initial accounts in server database\n");
        return 0;
    }
    int slow_fd = -1;
    int players = n;
    double start = 0;
    for (int id = CHALLENGE; id <= LAST_MOVE; ++id) {
        if (id == FIRST_MOVE && stats->torture) {
            stats->slow = order[n-1];
            stats->fragment = order[n-3];
            slow_fd = start_faults(fds, bots, stats);
            if (slow_fd < 0) return 0;
            players -= 2;
        }
        if (id == FIRST_MOVE) start = now_ms();
        if (phase(fds, bots, n, id, stats) != players) {
            if (slow_fd >= 0) close(slow_fd);
            fprintf(stderr, "Match failed at request %d\n", id);
            return 0;
        }
        if (id <= ACCEPT) {
            for (int i = 0; i < n; i += 2) {
                if (order[i]->challenge != order[i+1]->challenge ||
                    order[i]->mid != order[i+1]->mid) return 0;
                if (id == ACCEPT)
                    for (int j = 0; j < i; j += 2)
                        if (order[j]->mid == order[i]->mid) return 0;
            }
        }
    }
    if (stats->torture) {
        double pause = now_ms() - start;
        int complete = slow_until(slow_fd, stats, DONE);
        close(slow_fd);
        printf("RST=BLACK_WIN/DISCONNECT slow_pause=%.1fms log_complete=%d "
               "fragment_bytes=%zu normal_logs_before_final_byte=%d/%d\n",
               pause, complete, stats->fragment->sent, stats->normal_logs, n - 4);
        if (!complete || stats->normal_logs != n - 4) return 0;
    }
    printf("matches=%d moves=%d %.2f moves/s logs=%d delta_score=%" PRId64 "\n",
           n / 2, stats->samples, stats->samples * 1000.0 / (stats->last_move - start),
           stats->logs, stats->delta);
    if (db) {
        if (!scores(db, bots, n, &after)) {
            fprintf(stderr, "SQLite score verification failed\n");
            return 0;
        }
        printf("SQLite total before=%" PRId64 " after=%" PRId64 "\n", before, after);
    }
    return before == after && stats->delta == 0 && stats->logs == n - stats->torture && stats->samples == players * 2;
}

int main(int argc, char **argv)
{
    int torture = argc > 1 && strcmp(argv[1], "torture") == 0;
    int parallel = torture || (argc > 1 && strcmp(argv[1], "matches") == 0);
    if (parallel) { ++argv; --argc; }
    struct sockaddr_in addr = {.sin_family = AF_INET};
    int port = argc > 2 ? number(argv[2], 65535) : 8080;
    int n = argc > 3 ? number(argv[3], parallel ? 200 : 4096) : 100;
    int rounds = parallel ? 2 : argc > 4 ? number(argv[4], 1000) : 10;
    if ((parallel && argc < 4) || argc > 5 || !port || !n || !rounds ||
        inet_pton(AF_INET, argc > 1 ? argv[1] : "127.0.0.1", &addr.sin_addr) != 1) {
        if (parallel)
            fprintf(stderr, "Usage: load_test matches|torture IPv4 port pairs(1-200) [server.db]\n");
        else fprintf(stderr, "Usage: %s [IPv4 [port [clients(1-4096) [rounds(1-1000)]]]]\n", argv[0]);
        return 2;
    }
    sqlite3 *db = NULL;
    if (parallel) {
        printf("%s pairs=%d SQLite=%s\n", torture ? "C3 normal" : "C2", n, argc == 5 ? argv[4] : "off");
        n = 2 * n + (torture ? 4 : 0);
        if (argc == 5 && sqlite3_open_v2(argv[4], &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
            fprintf(stderr, "Cannot open server database: %s\n", sqlite3_errmsg(db));
            sqlite3_close(db);
            return 2;
        }
    }
    addr.sin_port = htons(port);
    signal(SIGPIPE, SIG_IGN);
    run_time = time(NULL);
    struct pollfd *fds = calloc(n, sizeof *fds);
    Bot *bots = calloc(n, sizeof *bots);
    Stats stats = {.torture = torture, .parallel = parallel, .latency = calloc(n * rounds, sizeof(double))};
    if (!fds || !bots || !stats.latency) { perror("calloc"); return 2; }
    if (!parallel) printf("clients=%d rounds=%d local FD_SETSIZE=%d\n", n, rounds, FD_SETSIZE);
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
    int passed;
    if (parallel) {
        passed = active == n && matches(fds, bots, n, &stats, db);
        double elapsed = now_ms() - start;
        printf("%s %s received=%d %.2f msg/s\n", torture ? "C3" : "C2", passed ? "PASS" : "FAIL",
               stats.messages, elapsed > 0 ? stats.messages * 1000.0 / elapsed : 0);
        if (db) sqlite3_close(db);
    } else {
        for (int r = 0; active && r < rounds; ++r)
            active = phase(fds, bots, n, r + 3, &stats);
        double elapsed = now_ms() - start;
        printf("LIST_READY=%d/%d (%.2f%%) completed_clients=%d %.2f msg/s\n",
               stats.samples, n * rounds, 100.0 * stats.samples / (n * rounds), active,
               elapsed > 0 ? stats.samples * 1000.0 / elapsed : 0);
        passed = active == n;
    }
    int count = stats.samples;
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
    return passed ? 0 : 1;
}
