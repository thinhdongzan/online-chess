#include "server/network.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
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
