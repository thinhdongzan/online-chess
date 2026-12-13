#include "server/network.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifdef MSG_NOSIGNAL
#define NETWORK_SEND_FLAGS MSG_NOSIGNAL
#else
#define NETWORK_SEND_FLAGS 0
#endif

static void connection_reset_slot(NetworkConnection *conn)
{
    if (conn == NULL) {
        return;
    }
    free(conn->send_buf);
    memset(conn, 0, sizeof(*conn));
    conn->fd = -1;
}

static size_t connection_pending_bytes(const NetworkConnection *conn)
{
    if (conn == NULL || conn->send_len <= conn->send_offset) {
        return 0U;
    }
    return conn->send_len - conn->send_offset;
}

static void close_connection_slot(NetworkServer *srv,
                                  NetworkConnection *conn,
                                  NetworkDisconnectReason reason,
                                  int notify_callback)
{
    if (srv == NULL || conn == NULL || !conn->in_use || conn->closing) {
        return;
    }

    conn->closing = 1;

    if (notify_callback && srv->callbacks.on_disconnect != NULL) {
        srv->callbacks.on_disconnect(srv, conn, reason, srv->callback_ctx);
    }

    if (conn->fd >= 0) {
        close(conn->fd);
    }

    connection_reset_slot(conn);
    if (srv->active_count > 0U) {
        srv->active_count--;
    }
}

NetworkStatus network_set_nonblocking(int fd)
{
    if (fd < 0) {
        return NET_ERR_INVALID_ARG;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return NET_ERR_SOCKET;
    }

    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return NET_ERR_SOCKET;
    }

    return NET_OK;
}

NetworkStatus network_server_init(NetworkServer *srv,
                                  const NetworkCallbacks *callbacks,
                                  void *callback_ctx)
{
    if (srv == NULL) {
        return NET_ERR_INVALID_ARG;
    }

    memset(srv, 0, sizeof(*srv));
    srv->listen_fd = -1;
    srv->next_connection_id = 1U;
    srv->max_clients = NETWORK_MAX_CLIENTS;
    if ((size_t)FD_SETSIZE < srv->max_clients) {
        srv->max_clients = (size_t)FD_SETSIZE;
    }

    if (callbacks != NULL) {
        srv->callbacks = *callbacks;
    }
    srv->callback_ctx = callback_ctx;

    for (size_t i = 0U; i < NETWORK_MAX_CLIENTS; ++i) {
        srv->clients[i].fd = -1;
    }

    return NET_OK;
}

NetworkStatus network_server_listen(NetworkServer *srv,
                                    const char *bind_ip,
                                    uint16_t port,
                                    int backlog)
{
    if (srv == NULL) {
        return NET_ERR_INVALID_ARG;
    }

    if (srv->listen_fd >= 0) {
        close(srv->listen_fd);
        srv->listen_fd = -1;
        srv->listen_port = 0U;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return NET_ERR_SOCKET;
    }

    if (fd >= FD_SETSIZE) {
        close(fd);
        return NET_ERR_CAPACITY;
    }

    int opt = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        close(fd);
        return NET_ERR_SOCKET;
    }

    if (network_set_nonblocking(fd) != NET_OK) {
        close(fd);
        return NET_ERR_SOCKET;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);

    if (bind_ip == NULL || bind_ip[0] == '\0' || strcmp(bind_ip, "0.0.0.0") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else {
        if (inet_pton(AF_INET, bind_ip, &addr.sin_addr) != 1) {
            close(fd);
            return NET_ERR_INVALID_ARG;
        }
    }

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return NET_ERR_BIND;
    }

    int effective_backlog = (backlog > 0) ? backlog : NETWORK_DEFAULT_BACKLOG;
    if (listen(fd, effective_backlog) < 0) {
        close(fd);
        return NET_ERR_LISTEN;
    }

    struct sockaddr_in bound_addr;
    socklen_t bound_len = sizeof(bound_addr);
    memset(&bound_addr, 0, sizeof(bound_addr));
    if (getsockname(fd, (struct sockaddr *)&bound_addr, &bound_len) == 0) {
        srv->listen_port = ntohs(bound_addr.sin_port);
    } else {
        srv->listen_port = port;
    }

    srv->listen_fd = fd;
    return NET_OK;
}

void network_server_shutdown(NetworkServer *srv)
{
    if (srv == NULL) {
        return;
    }

    for (size_t i = 0U; i < NETWORK_MAX_CLIENTS; ++i) {
        if (srv->clients[i].in_use) {
            close_connection_slot(srv, &srv->clients[i], NET_DISCONNECT_SERVER_CLOSE, 1);
        }
    }

    if (srv->listen_fd >= 0) {
        close(srv->listen_fd);
        srv->listen_fd = -1;
    }
    srv->listen_port = 0U;
}

uint16_t network_server_get_port(const NetworkServer *srv)
{
    if (srv == NULL) {
        return 0U;
    }
    return srv->listen_port;
}

size_t network_connection_count(const NetworkServer *srv)
{
    if (srv == NULL) {
        return 0U;
    }
    return srv->active_count;
}

NetworkConnection *network_find_connection(NetworkServer *srv,
                                           uint64_t connection_id)
{
    if (srv == NULL || connection_id == 0U) {
        return NULL;
    }

    for (size_t i = 0U; i < NETWORK_MAX_CLIENTS; ++i) {
        if (srv->clients[i].in_use && srv->clients[i].connection_id == connection_id) {
            return &srv->clients[i];
        }
    }
    return NULL;
}

static NetworkConnection *allocate_connection_slot(NetworkServer *srv)
{
    if (srv == NULL || srv->active_count >= srv->max_clients) {
        return NULL;
    }

    for (size_t i = 0U; i < NETWORK_MAX_CLIENTS; ++i) {
        if (!srv->clients[i].in_use) {
            return &srv->clients[i];
        }
    }
    return NULL;
}

static void accept_pending_connections(NetworkServer *srv)
{
    for (;;) {
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);
        memset(&client_addr, 0, sizeof(client_addr));

        int client_fd = accept(srv->listen_fd,
                               (struct sockaddr *)&client_addr,
                               &addr_len);
        if (client_fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            break;
        }

        /* Protect select() fd_set bounds (FD_SETSIZE) and server slot limit */
        if (client_fd >= FD_SETSIZE) {
            close(client_fd);
            continue;
        }

        NetworkConnection *slot = allocate_connection_slot(srv);
        if (slot == NULL) {
            close(client_fd);
            continue;
        }

        if (network_set_nonblocking(client_fd) != NET_OK) {
            close(client_fd);
            continue;
        }

#ifdef SO_NOSIGPIPE
        int no_sigpipe = 1;
        (void)setsockopt(client_fd, SOL_SOCKET, SO_NOSIGPIPE,
                         &no_sigpipe, sizeof(no_sigpipe));
#endif

        memset(slot, 0, sizeof(*slot));
        slot->in_use = 1;
        slot->fd = client_fd;
        slot->connection_id = srv->next_connection_id++;
        slot->remote_port = ntohs(client_addr.sin_port);
        if (inet_ntop(AF_INET, &client_addr.sin_addr,
                      slot->remote_ip, sizeof(slot->remote_ip)) == NULL) {
            strncpy(slot->remote_ip, "0.0.0.0", sizeof(slot->remote_ip) - 1U);
            slot->remote_ip[sizeof(slot->remote_ip) - 1U] = '\0';
        }
        protocol_buffer_init(&slot->recv_buf);

        srv->active_count++;

        if (srv->callbacks.on_connect != NULL) {
            srv->callbacks.on_connect(srv, slot, srv->callback_ctx);
        }
    }
}

static void process_buffered_frames(NetworkServer *srv, NetworkConnection *conn)
{
    /* Extract and dispatch up to NETWORK_MAX_FRAMES_PER_POLL complete frames */
    char json_buf[PROTOCOL_MAX_PAYLOAD_SIZE + 1U];
    size_t frames_processed = 0U;

    conn->has_pending_frames = 0;

    while (frames_processed < NETWORK_MAX_FRAMES_PER_POLL && conn->in_use && !conn->closing) {
        size_t json_len = 0U;
        ProtocolStatus st = protocol_next_frame(&conn->recv_buf,
                                                json_buf,
                                                sizeof(json_buf),
                                                &json_len);
        if (st == PROTO_OK) {
            frames_processed++;
            if (srv->callbacks.on_message != NULL) {
                srv->callbacks.on_message(srv, conn, json_buf, json_len, srv->callback_ctx);
            }
        } else if (st == PROTO_NEED_MORE) {
            return;
        } else {
            /* Invalid frame length (N == 0 or N > 65536) -> close connection */
            close_connection_slot(srv, conn, NET_DISCONNECT_PROTOCOL_ERROR, 1);
            return;
        }
    }

    if (conn->in_use && !conn->closing && conn->recv_buf.len >= PROTOCOL_FRAME_HEADER_SIZE) {
        conn->has_pending_frames = 1;
    }
}

static void handle_client_read(NetworkServer *srv, NetworkConnection *conn)
{
    uint8_t temp_buf[NETWORK_READ_CHUNK_SIZE];
    size_t total_read = 0U;

    while (total_read < NETWORK_MAX_READ_BYTES_PER_POLL && conn->in_use && !conn->closing) {
        size_t max_chunk = NETWORK_MAX_READ_BYTES_PER_POLL - total_read;
        if (max_chunk > sizeof(temp_buf)) {
            max_chunk = sizeof(temp_buf);
        }

        ssize_t n = recv(conn->fd, temp_buf, max_chunk, 0);
        if (n > 0) {
            total_read += (size_t)n;
            ProtocolStatus st = protocol_buffer_append(&conn->recv_buf,
                                                       temp_buf,
                                                       (size_t)n);
            if (st != PROTO_OK) {
                close_connection_slot(srv, conn, NET_DISCONNECT_PROTOCOL_ERROR, 1);
                return;
            }
        } else if (n == 0) {
            close_connection_slot(srv, conn, NET_DISCONNECT_EOF, 1);
            return;
        } else {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            close_connection_slot(srv, conn, NET_DISCONNECT_IO_ERROR, 1);
            return;
        }
    }

    process_buffered_frames(srv, conn);
}

static void handle_client_write(NetworkServer *srv, NetworkConnection *conn)
{
    while (conn->in_use && !conn->closing && connection_pending_bytes(conn) > 0U) {
        size_t remaining = connection_pending_bytes(conn);
        ssize_t n = send(conn->fd,
                         conn->send_buf + conn->send_offset,
                         remaining,
                         NETWORK_SEND_FLAGS);
        if (n > 0) {
            conn->send_offset += (size_t)n;
            if (conn->send_offset >= conn->send_len) {
                conn->send_offset = 0U;
                conn->send_len = 0U;
            }
        } else if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            close_connection_slot(srv, conn, NET_DISCONNECT_IO_ERROR, 1);
            return;
        } else {
            break;
        }
    }

    /* Compact buffer if offset grew large to keep headroom without realloc */
    if (conn->in_use && conn->send_offset > 0U && conn->send_offset >= conn->send_cap / 2U) {
        size_t remaining = connection_pending_bytes(conn);
        if (remaining > 0U) {
            memmove(conn->send_buf, conn->send_buf + conn->send_offset, remaining);
        }
        conn->send_len = remaining;
        conn->send_offset = 0U;
    }

    if (conn->in_use && !conn->closing && conn->close_after_flush &&
        connection_pending_bytes(conn) == 0U) {
        close_connection_slot(srv, conn, NET_DISCONNECT_SERVER_CLOSE, 1);
    }
}

int network_poll(NetworkServer *srv, int timeout_ms)
{
    if (srv == NULL) {
        return NET_ERR_INVALID_ARG;
    }

    fd_set readfds;
    fd_set writefds;
    FD_ZERO(&readfds);
    FD_ZERO(&writefds);

    int max_fd = -1;
    int any_pending_frames = 0;

    if (srv->listen_fd >= 0 && srv->listen_fd < FD_SETSIZE) {
        FD_SET(srv->listen_fd, &readfds);
        if (srv->listen_fd > max_fd) {
            max_fd = srv->listen_fd;
        }
    }

    for (size_t i = 0U; i < NETWORK_MAX_CLIENTS; ++i) {
        NetworkConnection *conn = &srv->clients[i];
        if (!conn->in_use || conn->fd < 0 || conn->fd >= FD_SETSIZE) {
            continue;
        }
        if (conn->has_pending_frames) {
            any_pending_frames = 1;
        }
        FD_SET(conn->fd, &readfds);
        if (connection_pending_bytes(conn) > 0U) {
            FD_SET(conn->fd, &writefds);
        }
        if (conn->fd > max_fd) {
            max_fd = conn->fd;
        }
    }

    if (max_fd < 0) {
        return 0;
    }

    struct timeval tv;
    struct timeval *tv_ptr = NULL;
    if (any_pending_frames) {
        tv.tv_sec = 0;
        tv.tv_usec = 0;
        tv_ptr = &tv;
    } else if (timeout_ms >= 0) {
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        tv_ptr = &tv;
    }

    int ready = select(max_fd + 1, &readfds, &writefds, NULL, tv_ptr);
    if (ready < 0) {
        if (errno == EINTR) {
            return 0;
        }
        return NET_ERR_SELECT;
    }
    if (ready == 0 && !any_pending_frames) {
        return 0;
    }

    if (ready > 0 && srv->listen_fd >= 0 && FD_ISSET(srv->listen_fd, &readfds)) {
        accept_pending_connections(srv);
    }

    for (size_t i = 0U; i < NETWORK_MAX_CLIENTS; ++i) {
        NetworkConnection *conn = &srv->clients[i];
        if (!conn->in_use || conn->fd < 0) {
            continue;
        }
        int fd = conn->fd;
        if (ready > 0 && FD_ISSET(fd, &readfds)) {
            handle_client_read(srv, conn);
        } else if (conn->has_pending_frames) {
            process_buffered_frames(srv, conn);
        }
        if (conn->in_use && conn->fd == fd && ready > 0 && FD_ISSET(fd, &writefds)) {
            handle_client_write(srv, conn);
        }
    }

    return ready;
}

NetworkStatus network_queue_frame(NetworkServer *srv,
                                  uint64_t connection_id,
                                  const uint8_t *frame_bytes,
                                  size_t frame_len)
{
    if (srv == NULL || frame_bytes == NULL || frame_len == 0U) {
        return NET_ERR_INVALID_ARG;
    }

    NetworkConnection *conn = network_find_connection(srv, connection_id);
    if (conn == NULL || conn->closing) {
        return NET_ERR_NOT_FOUND;
    }

    size_t pending = connection_pending_bytes(conn);
    if (frame_len > NETWORK_MAX_SEND_QUEUE || pending > NETWORK_MAX_SEND_QUEUE - frame_len) {
        /* Slow client exceeded 1 MiB outbound buffer limit (P-05) */
        close_connection_slot(srv, conn, NET_DISCONNECT_SLOW_CLIENT, 1);
        return NET_ERR_QUEUE_FULL;
    }

    /* Compact buffer if needed to reclaim consumed prefix */
    if (conn->send_offset > 0U && conn->send_len + frame_len > conn->send_cap) {
        if (pending > 0U) {
            memmove(conn->send_buf, conn->send_buf + conn->send_offset, pending);
        }
        conn->send_len = pending;
        conn->send_offset = 0U;
    }

    if (conn->send_len + frame_len > conn->send_cap) {
        size_t new_cap = (conn->send_cap == 0U) ? NETWORK_INITIAL_SEND_CAP : conn->send_cap;
        while (new_cap < conn->send_len + frame_len) {
            if (new_cap >= NETWORK_MAX_SEND_QUEUE / 2U) {
                new_cap = NETWORK_MAX_SEND_QUEUE;
                break;
            }
            new_cap *= 2U;
        }

        uint8_t *new_buf = (uint8_t *)realloc(conn->send_buf, new_cap);
        if (new_buf == NULL) {
            return NET_ERR_NO_MEMORY;
        }
        conn->send_buf = new_buf;
        conn->send_cap = new_cap;
    }

    memcpy(conn->send_buf + conn->send_len, frame_bytes, frame_len);
    conn->send_len += frame_len;
    return NET_OK;
}

NetworkStatus network_queue_message(NetworkServer *srv,
                                    uint64_t connection_id,
                                    const char *json,
                                    size_t json_len)
{
    if (srv == NULL || json == NULL || json_len == 0U) {
        return NET_ERR_INVALID_ARG;
    }

    uint8_t frame_buf[PROTOCOL_MAX_FRAME_SIZE];
    size_t frame_len = 0U;
    ProtocolStatus st = protocol_encode_frame(json,
                                              json_len,
                                              frame_buf,
                                              sizeof(frame_buf),
                                              &frame_len);
    if (st != PROTO_OK) {
        return NET_ERR_PROTOCOL;
    }

    return network_queue_frame(srv, connection_id, frame_buf, frame_len);
}

NetworkStatus network_send_error(NetworkServer *srv,
                                 uint64_t connection_id,
                                 int64_t request_id,
                                 ProtocolErrorCode err_code,
                                 const char *message)
{
    if (srv == NULL) {
        return NET_ERR_INVALID_ARG;
    }

    uint8_t frame_buf[PROTOCOL_MAX_FRAME_SIZE];
    size_t frame_len = 0U;
    ProtocolStatus st = protocol_build_error_frame(request_id,
                                                   err_code,
                                                   message,
                                                   frame_buf,
                                                   sizeof(frame_buf),
                                                   &frame_len);
    if (st != PROTO_OK) {
        return NET_ERR_PROTOCOL;
    }

    return network_queue_frame(srv, connection_id, frame_buf, frame_len);
}

NetworkStatus network_close_connection(NetworkServer *srv,
                                       uint64_t connection_id,
                                       NetworkDisconnectReason reason)
{
    if (srv == NULL || connection_id == 0U) {
        return NET_ERR_INVALID_ARG;
    }

    NetworkConnection *conn = network_find_connection(srv, connection_id);
    if (conn == NULL) {
        return NET_ERR_NOT_FOUND;
    }

    close_connection_slot(srv, conn, reason, 1);
    return NET_OK;
}

/* =========================================================================
 *  High-level ServerApp: JSON Command Dispatcher & Chunked Log Delivery
 * ========================================================================= */

static uint64_t app_monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
    }
    return (uint64_t)time(NULL) * 1000ULL;
}

static int app_slot_index_for_conn(const ServerApp *app, const NetworkConnection *conn)
{
    if (app == NULL || conn == NULL) {
        return -1;
    }
    ptrdiff_t idx = conn - app->net.clients;
    if (idx < 0 || (size_t)idx >= NETWORK_MAX_CLIENTS) {
        return -1;
    }
    return (int)idx;
}

static int app_slot_index_by_conn_id(ServerApp *app, uint64_t connection_id)
{
    NetworkConnection *conn = network_find_connection(&app->net, connection_id);
    return app_slot_index_for_conn(app, conn);
}

static void app_send_ok(ServerApp *app, uint64_t conn_id, int64_t req_id, const char *extra_json)
{
    uint8_t frame[PROTOCOL_MAX_FRAME_SIZE];
    size_t frame_len = 0U;
    if (protocol_build_ok_frame(req_id, extra_json, frame, sizeof(frame), &frame_len) == PROTO_OK) {
        (void)network_queue_frame(&app->net, conn_id, frame, frame_len);
    }
}

static void app_send_json(ServerApp *app, uint64_t conn_id, const char *json)
{
    if (app == NULL || conn_id == 0ULL || json == NULL) {
        return;
    }
    (void)network_queue_message(&app->net, conn_id, json, strlen(json));
}

static void app_send_challenge_updated(ServerApp *app,
                                       uint64_t conn_id,
                                       int64_t challenge_id,
                                       const char *status_str,
                                       int64_t match_id)
{
    if (conn_id == 0ULL) {
        return;
    }
    char json[256];
    int n = 0;
    if (match_id > 0) {
        n = snprintf(json, sizeof(json),
                     "{\"type\":\"CHALLENGE_UPDATED\",\"challenge_id\":%" PRId64
                     ",\"status\":\"%s\",\"match_id\":%" PRId64 "}",
                     challenge_id, status_str, match_id);
    } else {
        n = snprintf(json, sizeof(json),
                     "{\"type\":\"CHALLENGE_UPDATED\",\"challenge_id\":%" PRId64
                     ",\"status\":\"%s\"}",
                     challenge_id, status_str);
    }
    if (n > 0 && (size_t)n < sizeof(json)) {
        app_send_json(app, conn_id, json);
    }
}

static void app_pump_log_for_slot(ServerApp *app, int idx)
{
    if (app == NULL || idx < 0 || (size_t)idx >= NETWORK_MAX_CLIENTS) {
        return;
    }

    NetworkConnection *conn = &app->net.clients[idx];
    if (!conn->in_use || conn->closing) {
        return;
    }

    MatchLogStream *stream = &app->log_streams[idx];

    /* Start queued auto-log if previous stream finished */
    if (stream->content == NULL && app->queued_auto_log_match[idx] > 0) {
        int64_t queued_mid = app->queued_auto_log_match[idx];
        app->queued_auto_log_match[idx] = 0;
        (void)match_log_open(stream, &app->sessions, &app->storage,
                             conn->connection_id, queued_mid, -1);
    }

    /* Pump frames while outbound queue stays below half of 1 MiB cap */
    uint8_t frame[PROTOCOL_MAX_FRAME_SIZE];
    while (stream->content != NULL && conn->in_use && !conn->closing) {
        if (connection_pending_bytes(conn) >= NETWORK_MAX_SEND_QUEUE / 2U) {
            break;
        }
        size_t frame_len = 0U;
        ProtocolStatus st = match_log_frame(stream, frame, sizeof(frame), &frame_len);
        if (st != PROTO_OK || frame_len == 0U) {
            match_log_close(stream);
            break;
        }
        if (network_queue_frame(&app->net, conn->connection_id, frame, frame_len) != NET_OK) {
            match_log_close(stream);
            break;
        }
        match_log_advance(stream);
    }
}

static void app_start_auto_log(ServerApp *app, uint64_t conn_id, int64_t match_id)
{
    if (app == NULL || conn_id == 0ULL || match_id <= 0) {
        return;
    }
    int idx = app_slot_index_by_conn_id(app, conn_id);
    if (idx < 0) {
        return;
    }

    MatchLogStream *stream = &app->log_streams[idx];
    if (stream->content != NULL) {
        /* Defer until current log finishes (technical-design.md section 5) */
        app->queued_auto_log_match[idx] = match_id;
        return;
    }

    if (match_log_open(stream, &app->sessions, &app->storage,
                       conn_id, match_id, -1) == ERR_NONE) {
        app_pump_log_for_slot(app, idx);
    }
}

static void app_broadcast_match_update(ServerApp *app, const MatchUpdate *upd)
{
    if (app == NULL || upd == NULL || upd->match_id <= 0) {
        return;
    }

    const uint64_t targets[2] = { upd->white_connection_id, upd->black_connection_id };

    /* 1. Send MOVE_APPLIED before MATCH_RESULT if a move was played */
    if (upd->move.ply > 0) {
        char from_str[3] = { 0 };
        char to_str[3] = { 0 };
        (void)chess_square_to_str(upd->move.move.from_sq, from_str);
        (void)chess_square_to_str(upd->move.move.to_sq, to_str);

        const char *turn_str = (upd->position.turn == CHESS_COLOR_WHITE) ? "WHITE" : "BLACK";
        char promo_part[32] = "";
        if (upd->move.move.promotion != '\0') {
            snprintf(promo_part, sizeof(promo_part), ",\"promotion\":\"%c\"",
                     upd->move.move.promotion);
        }

        char json[512];
        int n = snprintf(json, sizeof(json),
                         "{\"type\":\"MOVE_APPLIED\",\"match_id\":%" PRId64
                         ",\"ply\":%d,\"from\":\"%s\",\"to\":\"%s\"%s"
                         ",\"board\":\"%s\",\"turn\":\"%s\",\"in_check\":%s}",
                         upd->match_id, upd->position.ply, from_str, to_str, promo_part,
                         upd->position.board, turn_str,
                         upd->position.in_check ? "true" : "false");
        if (n > 0 && (size_t)n < sizeof(json)) {
            for (int i = 0; i < 2; ++i) {
                app_send_json(app, targets[i], json);
            }
        }
    }

    /* 2. Send MATCH_RESULT and trigger automatic chunked log delivery */
    if (upd->result != NULL && upd->reason != NULL) {
        char json[512];
        int n = snprintf(json, sizeof(json),
                         "{\"type\":\"MATCH_RESULT\",\"match_id\":%" PRId64
                         ",\"result\":\"%s\",\"reason\":\"%s\""
                         ",\"white_delta\":%d,\"black_delta\":%d"
                         ",\"white_score\":%d,\"black_score\":%d,\"log_available\":true}",
                         upd->match_id, upd->result, upd->reason,
                         upd->settlement.white_score_delta, upd->settlement.black_score_delta,
                         upd->settlement.white_score, upd->settlement.black_score);
        if (n > 0 && (size_t)n < sizeof(json)) {
            for (int i = 0; i < 2; ++i) {
                app_send_json(app, targets[i], json);
            }
        }
        for (int i = 0; i < 2; ++i) {
            app_start_auto_log(app, targets[i], upd->match_id);
        }
    }
}

static void app_handle_register(ServerApp *app, uint64_t conn_id, int64_t req_id, const char *json)
{
    char username[64];
    char password[160];
    if (protocol_json_get_string(json, "username", username, sizeof(username)) != PROTO_OK ||
        protocol_json_get_string(json, "password", password, sizeof(password)) != PROTO_OK) {
        (void)network_send_error(&app->net, conn_id, req_id, ERR_INVALID_REQUEST,
                                 "Missing username or password");
        return;
    }

    int64_t uid = 0;
    AccountStatus st = account_register(&app->storage, username, password, &uid);
    if (st != ACCOUNT_OK) {
        (void)network_send_error(&app->net, conn_id, req_id,
                                 account_status_to_protocol_error(st),
                                 "Registration failed");
        return;
    }

    char extra[128];
    snprintf(extra, sizeof(extra), "\"user_id\":%" PRId64 ",\"username\":\"%s\"", uid, username);
    app_send_ok(app, conn_id, req_id, extra);
}

static void app_handle_login(ServerApp *app,
                             NetworkConnection *conn,
                             int64_t req_id,
                             const char *json)
{
    char username[64];
    char password[160];
    if (protocol_json_get_string(json, "username", username, sizeof(username)) != PROTO_OK ||
        protocol_json_get_string(json, "password", password, sizeof(password)) != PROTO_OK) {
        (void)network_send_error(&app->net, conn->connection_id, req_id, ERR_INVALID_REQUEST,
                                 "Missing username or password");
        return;
    }

    Session *sess = NULL;
    AccountStatus st = session_login(&app->sessions, &app->storage, conn->connection_id,
                                     conn->remote_ip, username, password, &sess);
    if (st != ACCOUNT_OK || sess == NULL) {
        (void)network_send_error(&app->net, conn->connection_id, req_id,
                                 account_status_to_protocol_error(st),
                                 "Login failed");
        return;
    }

    int rank = 0;
    int score = 0;
    if (storage_get_user_rank(&app->storage, sess->user_id, &rank, &score) != STORAGE_OK) {
        rank = 0;
        score = 0;
    }

    char extra[192];
    snprintf(extra, sizeof(extra),
             "\"user_id\":%" PRId64 ",\"username\":\"%s\",\"score\":%d,\"rank\":%d",
             sess->user_id, sess->username, score, rank);
    app_send_ok(app, conn->connection_id, req_id, extra);
}

static void app_handle_logout(ServerApp *app, uint64_t conn_id, int64_t req_id)
{
    Session *sess = session_find_by_connection(&app->sessions, conn_id);
    if (sess == NULL) {
        (void)network_send_error(&app->net, conn_id, req_id, ERR_AUTH_REQUIRED,
                                 "Authentication required");
        return;
    }
    if (sess->state == SESSION_IN_MATCH) {
        (void)network_send_error(&app->net, conn_id, req_id, ERR_BUSY,
                                 "Cannot logout during active match");
        return;
    }

    Challenge cancelled;
    if (lobby_cancel_for_user(&app->lobby, &app->sessions, sess->user_id, &cancelled)) {
        int64_t peer_uid = (cancelled.challenger_user_id == sess->user_id)
                               ? cancelled.target_user_id
                               : cancelled.challenger_user_id;
        Session *peer = session_find_by_user_id(&app->sessions, peer_uid);
        if (peer != NULL) {
            app_send_challenge_updated(app, peer->connection_id,
                                       cancelled.challenge_id, "CANCELLED", 0);
        }
    }

    AccountStatus st = session_logout(&app->sessions, conn_id);
    if (st != ACCOUNT_OK) {
        (void)network_send_error(&app->net, conn_id, req_id,
                                 account_status_to_protocol_error(st),
                                 "Logout failed");
        return;
    }

    app_send_ok(app, conn_id, req_id, NULL);
}

static void app_handle_list_ready(ServerApp *app, uint64_t conn_id, int64_t req_id, const char *json)
{
    int64_t after_uid = 0;
    int64_t limit_val = (int64_t)LOBBY_PAGE_MAX_ITEMS;
    (void)protocol_json_get_int(json, "after_user_id", &after_uid);
    (void)protocol_json_get_int(json, "limit", &limit_val);
    if (limit_val <= 0 || limit_val > (int64_t)LOBBY_PAGE_MAX_ITEMS) {
        limit_val = (int64_t)LOBBY_PAGE_MAX_ITEMS;
    }

    LobbyReadyPlayer players[LOBBY_PAGE_MAX_ITEMS];
    size_t count = 0U;
    int has_more = 0;
    int64_t next_cursor = 0;

    LobbyStatus st = lobby_list_ready(&app->sessions, &app->storage, conn_id,
                                      after_uid, (size_t)limit_val,
                                      players, &count, &has_more, &next_cursor);
    if (st != LOBBY_OK) {
        (void)network_send_error(&app->net, conn_id, req_id,
                                 lobby_status_to_protocol_error(st),
                                 "Failed to list ready players");
        return;
    }

    char out[16384];
    size_t pos = 0U;
    int n = snprintf(out, sizeof(out),
                     "{\"type\":\"READY_LIST\",\"request_id\":%" PRId64 ",\"players\":[",
                     req_id);
    if (n <= 0 || (size_t)n >= sizeof(out)) {
        return;
    }
    pos = (size_t)n;

    for (size_t i = 0U; i < count; ++i) {
        n = snprintf(out + pos, sizeof(out) - pos,
                     "%s{\"user_id\":%" PRId64 ",\"username\":\"%s\",\"score\":%d,"
                     "\"rank\":%d,\"has_pending_challenge\":%s}",
                     (i > 0U) ? "," : "",
                     players[i].user_id, players[i].username,
                     players[i].score, players[i].rank,
                     players[i].has_pending_challenge ? "true" : "false");
        if (n <= 0 || pos + (size_t)n >= sizeof(out) - 128U) {
            break;
        }
        pos += (size_t)n;
    }

    n = snprintf(out + pos, sizeof(out) - pos,
                 "],\"has_more\":%s,\"next_after_user_id\":%" PRId64 "}",
                 has_more ? "true" : "false", next_cursor);
    if (n > 0 && pos + (size_t)n < sizeof(out)) {
        app_send_json(app, conn_id, out);
    }
}

static void app_handle_challenge(ServerApp *app, uint64_t conn_id, int64_t req_id, const char *json)
{
    int64_t target_uid = 0;
    if (protocol_json_get_int(json, "target_user_id", &target_uid) != PROTO_OK || target_uid <= 0) {
        (void)network_send_error(&app->net, conn_id, req_id, ERR_INVALID_REQUEST,
                                 "Invalid target_user_id");
        return;
    }

    Challenge ch;
    LobbyStatus st = lobby_challenge_create(&app->lobby, &app->sessions, &app->storage,
                                            conn_id, target_uid, app_monotonic_ms(), &ch);
    if (st != LOBBY_OK) {
        (void)network_send_error(&app->net, conn_id, req_id,
                                 lobby_status_to_protocol_error(st),
                                 "Challenge failed");
        return;
    }

    char extra[128];
    snprintf(extra, sizeof(extra), "\"challenge_id\":%" PRId64, ch.challenge_id);
    app_send_ok(app, conn_id, req_id, extra);

    Session *target = session_find_by_user_id(&app->sessions, ch.target_user_id);
    if (target != NULL) {
        char event[256];
        snprintf(event, sizeof(event),
                 "{\"type\":\"CHALLENGE_RECEIVED\",\"challenge_id\":%" PRId64
                 ",\"challenger_user_id\":%" PRId64 ",\"challenger_username\":\"%s\""
                 ",\"expires_in_sec\":60}",
                 ch.challenge_id, ch.challenger_user_id, ch.challenger_username);
        app_send_json(app, target->connection_id, event);
    }
}

static void app_handle_challenge_reply(ServerApp *app,
                                       uint64_t conn_id,
                                       int64_t req_id,
                                       const char *json)
{
    int64_t challenge_id = 0;
    int accept = 0;
    if (protocol_json_get_int(json, "challenge_id", &challenge_id) != PROTO_OK ||
        protocol_json_get_bool(json, "accept", &accept) != PROTO_OK) {
        (void)network_send_error(&app->net, conn_id, req_id, ERR_INVALID_REQUEST,
                                 "Missing challenge_id or accept");
        return;
    }

    Challenge ch;
    memset(&ch, 0, sizeof(ch));
    LobbyStatus st = lobby_challenge_respond(&app->lobby, &app->sessions, &app->storage,
                                             conn_id, challenge_id, accept,
                                             app_monotonic_ms(), &ch);
    if (st != LOBBY_OK) {
        (void)network_send_error(&app->net, conn_id, req_id,
                                 lobby_status_to_protocol_error(st),
                                 "Challenge reply failed");
        if (ch.challenge_id > 0) {
            const char *ev = (ch.state == CHALLENGE_EXPIRED) ? "EXPIRED" : "CANCELLED";
            Session *c = session_find_by_user_id(&app->sessions, ch.challenger_user_id);
            if (c != NULL) {
                app_send_challenge_updated(app, c->connection_id, ch.challenge_id, ev, 0);
            }
        }
        return;
    }

    Session *challenger = session_find_by_user_id(&app->sessions, ch.challenger_user_id);

    if (!accept) {
        app_send_ok(app, conn_id, req_id, NULL);
        if (challenger != NULL) {
            app_send_challenge_updated(app, challenger->connection_id,
                                       ch.challenge_id, "DECLINED", 0);
        }
        return;
    }

    MatchStarted started;
    ProtocolErrorCode err = match_create(&app->matches, &app->sessions, &app->storage,
                                         &ch, &started);
    if (err != ERR_NONE) {
        (void)network_send_error(&app->net, conn_id, req_id, err, "Failed to start match");
        if (challenger != NULL) {
            app_send_challenge_updated(app, challenger->connection_id,
                                       ch.challenge_id, "CANCELLED", 0);
        }
        return;
    }

    char extra[128];
    snprintf(extra, sizeof(extra), "\"match_id\":%" PRId64, started.match_id);
    app_send_ok(app, conn_id, req_id, extra);

    app_send_challenge_updated(app, started.white.connection_id,
                               ch.challenge_id, "ACCEPTED", started.match_id);
    app_send_challenge_updated(app, started.black.connection_id,
                               ch.challenge_id, "ACCEPTED", started.match_id);

    char start_json[512];
    int n = snprintf(start_json, sizeof(start_json),
                     "{\"type\":\"MATCH_STARTED\",\"match_id\":%" PRId64
                     ",\"white_user_id\":%" PRId64 ",\"white_username\":\"%s\""
                     ",\"black_user_id\":%" PRId64 ",\"black_username\":\"%s\""
                     ",\"board\":\"%s\",\"ply\":%d,\"turn\":\"WHITE\"}",
                     started.match_id,
                     started.white.user_id, started.white.username,
                     started.black.user_id, started.black.username,
                     started.position.board, started.position.ply);
    if (n > 0 && (size_t)n < sizeof(start_json)) {
        app_send_json(app, started.white.connection_id, start_json);
        app_send_json(app, started.black.connection_id, start_json);
    }
}

static void app_handle_move(ServerApp *app, uint64_t conn_id, int64_t req_id, const char *json)
{
    int64_t match_id = 0;
    int64_t expected_ply = -1;
    char from_str[8];
    char to_str[8];
    char promo_str[8] = "";

    if (protocol_json_get_int(json, "match_id", &match_id) != PROTO_OK ||
        protocol_json_get_int(json, "expected_ply", &expected_ply) != PROTO_OK ||
        protocol_json_get_string(json, "from", from_str, sizeof(from_str)) != PROTO_OK ||
        protocol_json_get_string(json, "to", to_str, sizeof(to_str)) != PROTO_OK) {
        (void)network_send_error(&app->net, conn_id, req_id, ERR_INVALID_REQUEST,
                                 "Missing move fields");
        return;
    }

    ChessMove move;
    memset(&move, 0, sizeof(move));
    if (!chess_square_from_str(from_str, &move.from_sq) ||
        !chess_square_from_str(to_str, &move.to_sq)) {
        (void)network_send_error(&app->net, conn_id, req_id, ERR_ILLEGAL_MOVE,
                                 "Invalid square coordinates");
        return;
    }

    if (protocol_json_get_string(json, "promotion", promo_str, sizeof(promo_str)) == PROTO_OK) {
        if (strlen(promo_str) != 1U) {
            (void)network_send_error(&app->net, conn_id, req_id, ERR_ILLEGAL_MOVE,
                                     "Invalid promotion value");
            return;
        }
        move.promotion = promo_str[0];
    }

    MatchUpdate upd;
    ProtocolErrorCode err = match_submit_move(&app->matches, &app->sessions, &app->storage,
                                              conn_id, match_id, (int)expected_ply, &move, &upd);
    if (err != ERR_NONE) {
        (void)network_send_error(&app->net, conn_id, req_id, err, "Move rejected");
        return;
    }

    app_send_ok(app, conn_id, req_id, NULL);
    app_broadcast_match_update(app, &upd);
}

static void app_handle_resign(ServerApp *app, uint64_t conn_id, int64_t req_id, const char *json)
{
    int64_t match_id = 0;
    if (protocol_json_get_int(json, "match_id", &match_id) != PROTO_OK || match_id <= 0) {
        (void)network_send_error(&app->net, conn_id, req_id, ERR_INVALID_REQUEST,
                                 "Invalid match_id");
        return;
    }

    MatchUpdate upd;
    ProtocolErrorCode err = match_resign(&app->matches, &app->sessions, &app->storage,
                                         conn_id, match_id, &upd);
    if (err != ERR_NONE) {
        (void)network_send_error(&app->net, conn_id, req_id, err, "Resign failed");
        return;
    }

    app_send_ok(app, conn_id, req_id, NULL);
    app_broadcast_match_update(app, &upd);
}

static void app_handle_history(ServerApp *app, uint64_t conn_id, int64_t req_id, const char *json)
{
    Session *sess = session_find_by_connection(&app->sessions, conn_id);
    if (sess == NULL) {
        (void)network_send_error(&app->net, conn_id, req_id, ERR_AUTH_REQUIRED,
                                 "Authentication required");
        return;
    }

    int64_t before_mid = 0;
    int64_t limit_val = (int64_t)LOBBY_PAGE_MAX_ITEMS;
    (void)protocol_json_get_int(json, "before_match_id", &before_mid);
    (void)protocol_json_get_int(json, "limit", &limit_val);
    if (limit_val <= 0 || limit_val > (int64_t)LOBBY_PAGE_MAX_ITEMS) {
        limit_val = (int64_t)LOBBY_PAGE_MAX_ITEMS;
    }

    static const char *SQL_ALL =
        "SELECT m.match_id, m.white_user_id, wu.username, m.black_user_id, bu.username,"
        "       m.result, m.reason, m.started_at, COALESCE(m.ended_at, '')"
        "  FROM matches m"
        "  JOIN users wu ON wu.user_id = m.white_user_id"
        "  JOIN users bu ON bu.user_id = m.black_user_id"
        " WHERE (m.white_user_id = ? OR m.black_user_id = ?) AND m.status != 'ACTIVE'"
        " ORDER BY m.match_id DESC LIMIT ?;";

    static const char *SQL_BEFORE =
        "SELECT m.match_id, m.white_user_id, wu.username, m.black_user_id, bu.username,"
        "       m.result, m.reason, m.started_at, COALESCE(m.ended_at, '')"
        "  FROM matches m"
        "  JOIN users wu ON wu.user_id = m.white_user_id"
        "  JOIN users bu ON bu.user_id = m.black_user_id"
        " WHERE (m.white_user_id = ? OR m.black_user_id = ?) AND m.status != 'ACTIVE'"
        "   AND m.match_id < ?"
        " ORDER BY m.match_id DESC LIMIT ?;";

    sqlite3_stmt *stmt = NULL;
    const char *sql = (before_mid > 0) ? SQL_BEFORE : SQL_ALL;
    if (sqlite3_prepare_v2(app->storage.db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        (void)network_send_error(&app->net, conn_id, req_id, ERR_STORAGE_ERROR,
                                 "Failed to query match history");
        return;
    }

    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)sess->user_id);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)sess->user_id);
    if (before_mid > 0) {
        sqlite3_bind_int64(stmt, 3, (sqlite3_int64)before_mid);
        sqlite3_bind_int64(stmt, 4, (sqlite3_int64)(limit_val + 1));
    } else {
        sqlite3_bind_int64(stmt, 3, (sqlite3_int64)(limit_val + 1));
    }

    char out[16384];
    int n = snprintf(out, sizeof(out),
                     "{\"type\":\"HISTORY_LIST\",\"request_id\":%" PRId64 ",\"matches\":[",
                     req_id);
    if (n <= 0 || (size_t)n >= sizeof(out)) {
        sqlite3_finalize(stmt);
        return;
    }
    size_t pos = (size_t)n;
    int64_t count = 0;
    int has_more = 0;
    int64_t last_mid = 0;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        if (count >= limit_val) {
            has_more = 1;
            break;
        }
        int64_t mid = (int64_t)sqlite3_column_int64(stmt, 0);
        int64_t wid = (int64_t)sqlite3_column_int64(stmt, 1);
        const char *wname = (const char *)sqlite3_column_text(stmt, 2);
        int64_t bid = (int64_t)sqlite3_column_int64(stmt, 3);
        const char *bname = (const char *)sqlite3_column_text(stmt, 4);
        const char *res = (const char *)sqlite3_column_text(stmt, 5);
        const char *rsn = (const char *)sqlite3_column_text(stmt, 6);
        const char *started = (const char *)sqlite3_column_text(stmt, 7);
        const char *ended = (const char *)sqlite3_column_text(stmt, 8);

        n = snprintf(out + pos, sizeof(out) - pos,
                     "%s{\"match_id\":%" PRId64 ",\"white_user_id\":%" PRId64
                     ",\"white_username\":\"%s\",\"black_user_id\":%" PRId64
                     ",\"black_username\":\"%s\",\"result\":\"%s\",\"reason\":\"%s\""
                     ",\"started_at\":\"%s\",\"ended_at\":\"%s\"}",
                     (count > 0) ? "," : "", mid, wid, wname ? wname : "",
                     bid, bname ? bname : "", res ? res : "", rsn ? rsn : "",
                     started ? started : "", ended ? ended : "");
        if (n <= 0 || pos + (size_t)n >= sizeof(out) - 128U) {
            break;
        }
        pos += (size_t)n;
        last_mid = mid;
        count++;
    }
    sqlite3_finalize(stmt);

    n = snprintf(out + pos, sizeof(out) - pos,
                 "],\"has_more\":%s,\"next_before_match_id\":%" PRId64 "}",
                 has_more ? "true" : "false", has_more ? last_mid : (int64_t)0);
    if (n > 0 && pos + (size_t)n < sizeof(out)) {
        app_send_json(app, conn_id, out);
    }
}

static void app_handle_get_log(ServerApp *app,
                               NetworkConnection *conn,
                               int64_t req_id,
                               const char *json)
{
    int64_t match_id = 0;
    if (protocol_json_get_int(json, "match_id", &match_id) != PROTO_OK || match_id <= 0) {
        (void)network_send_error(&app->net, conn->connection_id, req_id, ERR_INVALID_REQUEST,
                                 "Invalid match_id");
        return;
    }

    int idx = app_slot_index_for_conn(app, conn);
    if (idx < 0) {
        return;
    }

    ProtocolErrorCode err = match_log_open(&app->log_streams[idx], &app->sessions,
                                           &app->storage, conn->connection_id,
                                           match_id, req_id);
    if (err != ERR_NONE) {
        (void)network_send_error(&app->net, conn->connection_id, req_id, err,
                                 "Cannot download match log");
        return;
    }

    app_pump_log_for_slot(app, idx);
}

static void app_on_message(NetworkServer *srv,
                           NetworkConnection *conn,
                           const char *json,
                           size_t json_len,
                           void *ctx)
{
    (void)srv;
    ServerApp *app = (ServerApp *)ctx;
    if (app == NULL || conn == NULL) {
        return;
    }

    ProtocolMsgType msg_type = MSG_UNKNOWN;
    int64_t req_id = -1;
    ProtocolStatus st = protocol_parse_header(json, json_len, &msg_type, &req_id);
    if (st != PROTO_OK) {
        (void)network_send_error(&app->net, conn->connection_id, req_id,
                                 ERR_INVALID_REQUEST, "Malformed JSON or unknown type");
        return;
    }

    switch (msg_type) {
        case MSG_REGISTER:
            app_handle_register(app, conn->connection_id, req_id, json);
            break;
        case MSG_LOGIN:
            app_handle_login(app, conn, req_id, json);
            break;
        case MSG_LOGOUT:
            app_handle_logout(app, conn->connection_id, req_id);
            break;
        case MSG_LIST_READY:
            app_handle_list_ready(app, conn->connection_id, req_id, json);
            break;
        case MSG_CHALLENGE:
            app_handle_challenge(app, conn->connection_id, req_id, json);
            break;
        case MSG_CHALLENGE_REPLY:
            app_handle_challenge_reply(app, conn->connection_id, req_id, json);
            break;
        case MSG_MOVE:
            app_handle_move(app, conn->connection_id, req_id, json);
            break;
        case MSG_RESIGN:
            app_handle_resign(app, conn->connection_id, req_id, json);
            break;
        case MSG_HISTORY:
            app_handle_history(app, conn->connection_id, req_id, json);
            break;
        case MSG_GET_LOG:
            app_handle_get_log(app, conn, req_id, json);
            break;
        default:
            (void)network_send_error(&app->net, conn->connection_id, req_id,
                                     ERR_INVALID_REQUEST, "Unsupported client message type");
            break;
    }
}

static void app_on_disconnect(NetworkServer *srv,
                              NetworkConnection *conn,
                              NetworkDisconnectReason reason,
                              void *ctx)
{
    (void)srv;
    (void)reason;
    ServerApp *app = (ServerApp *)ctx;
    if (app == NULL || conn == NULL) {
        return;
    }

    int idx = app_slot_index_for_conn(app, conn);
    if (idx >= 0) {
        match_log_close(&app->log_streams[idx]);
        app->queued_auto_log_match[idx] = 0;
    }

    Session *sess = session_find_by_connection(&app->sessions, conn->connection_id);
    if (sess != NULL) {
        Challenge cancelled;
        if (lobby_cancel_for_user(&app->lobby, &app->sessions, sess->user_id, &cancelled)) {
            int64_t peer_uid = (cancelled.challenger_user_id == sess->user_id)
                                   ? cancelled.target_user_id
                                   : cancelled.challenger_user_id;
            Session *peer = session_find_by_user_id(&app->sessions, peer_uid);
            if (peer != NULL) {
                app_send_challenge_updated(app, peer->connection_id,
                                           cancelled.challenge_id, "CANCELLED", 0);
            }
        }

        MatchUpdate upd;
        memset(&upd, 0, sizeof(upd));
        if (match_on_disconnect(&app->matches, &app->sessions, &app->storage,
                                conn->connection_id, &upd) == ERR_NONE &&
            upd.match_id > 0) {
            app_broadcast_match_update(app, &upd);
        }

        session_remove_by_connection(&app->sessions, conn->connection_id);
    }
}

static void app_abort_stale_matches(Storage *st)
{
    if (st == NULL || st->db == NULL) {
        return;
    }
    static const char *SQL =
        "UPDATE matches"
        "   SET status = 'ABORTED', result = 'ABORTED', reason = 'SERVER_RESTART',"
        "       ended_at = ?, white_score_delta = 0, black_score_delta = 0"
        " WHERE status = 'ACTIVE';";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return;
    }
    char ended_at[STORAGE_TIMESTAMP_BUF_SIZE];
    storage_format_utc_now(ended_at);
    sqlite3_bind_text(stmt, 1, ended_at, -1, SQLITE_TRANSIENT);
    (void)sqlite3_step(stmt);
    sqlite3_finalize(stmt);
}

NetworkStatus server_app_init(ServerApp *app, const char *db_path)
{
    if (app == NULL || db_path == NULL || db_path[0] == '\0') {
        return NET_ERR_INVALID_ARG;
    }

    memset(app, 0, sizeof(*app));
    if (storage_init(&app->storage, db_path) != STORAGE_OK) {
        return NET_ERR_SOCKET;
    }

    /* P-06: Mark any previously ACTIVE matches as ABORTED without changing scores */
    app_abort_stale_matches(&app->storage);

    session_manager_init(&app->sessions);
    lobby_manager_init(&app->lobby);
    match_manager_init(&app->matches);

    NetworkCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.on_message = app_on_message;
    cbs.on_disconnect = app_on_disconnect;

    NetworkStatus st = network_server_init(&app->net, &cbs, app);
    if (st != NET_OK) {
        storage_close(&app->storage);
        return st;
    }
    return NET_OK;
}

NetworkStatus server_app_listen(ServerApp *app,
                                const char *bind_ip,
                                uint16_t port,
                                int backlog)
{
    if (app == NULL) {
        return NET_ERR_INVALID_ARG;
    }
    return network_server_listen(&app->net, bind_ip, port, backlog);
}

int server_app_step(ServerApp *app, int timeout_ms, uint64_t now_ms)
{
    if (app == NULL) {
        return NET_ERR_INVALID_ARG;
    }

    int ready = network_poll(&app->net, timeout_ms);
    if (ready < 0) {
        return ready;
    }

    /* 1. Sweep timed-out challenges (60s monotonic timeout) */
    Challenge expired[32];
    size_t exp_count = lobby_expire_challenges(&app->lobby, &app->sessions,
                                               now_ms, expired, 32U);
    for (size_t i = 0U; i < exp_count; ++i) {
        Session *s1 = session_find_by_user_id(&app->sessions, expired[i].challenger_user_id);
        Session *s2 = session_find_by_user_id(&app->sessions, expired[i].target_user_id);
        if (s1 != NULL) {
            app_send_challenge_updated(app, s1->connection_id,
                                       expired[i].challenge_id, "EXPIRED", 0);
        }
        if (s2 != NULL) {
            app_send_challenge_updated(app, s2->connection_id,
                                       expired[i].challenge_id, "EXPIRED", 0);
        }
    }

    /* 2. Retry any match settlement that previously hit transient SQLite error */
    for (size_t i = 0U; i < MATCH_MAX_ACTIVE; ++i) {
        Match *m = &app->matches.slots[i];
        if (m->match_id > 0 && m->pending_finish.result != NULL) {
            MatchUpdate upd;
            if (match_retry_finish(&app->matches, &app->sessions, &app->storage,
                                   m->match_id, &upd) == ERR_NONE) {
                app_broadcast_match_update(app, &upd);
            }
        }
    }

    /* 3. Pump chunked log streams for all active connections */
    for (size_t i = 0U; i < NETWORK_MAX_CLIENTS; ++i) {
        if (app->net.clients[i].in_use &&
            (app->log_streams[i].content != NULL || app->queued_auto_log_match[i] > 0)) {
            app_pump_log_for_slot(app, (int)i);
        }
    }

    return ready;
}

void server_app_shutdown(ServerApp *app)
{
    if (app == NULL) {
        return;
    }
    network_server_shutdown(&app->net);
    for (size_t i = 0U; i < NETWORK_MAX_CLIENTS; ++i) {
        match_log_close(&app->log_streams[i]);
        app->queued_auto_log_match[i] = 0;
    }
    storage_close(&app->storage);
}
