#ifndef ONLINE_CHESS_SERVER_NETWORK_H
#define ONLINE_CHESS_SERVER_NETWORK_H

#include "common/protocol.h"
#include "server/match.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Server connection and buffer limits (technical-design.md sections 1 & 5) */
#define NETWORK_MAX_CLIENTS            1024U
#define NETWORK_MAX_SEND_QUEUE         (1024U * 1024U) /* 1 MiB per client */
#define NETWORK_INITIAL_SEND_CAP       4096U
#define NETWORK_READ_CHUNK_SIZE        4096U
#define NETWORK_MAX_READ_BYTES_PER_POLL 65536U
#define NETWORK_MAX_FRAMES_PER_POLL    16U
#define NETWORK_IP_STR_LEN             64U
#define NETWORK_DEFAULT_BACKLOG        128

/* Return status codes for network operations */
typedef enum {
    NET_OK                  =  0,
    NET_ERR_INVALID_ARG     = -1,
    NET_ERR_SOCKET          = -2,
    NET_ERR_BIND            = -3,
    NET_ERR_LISTEN          = -4,
    NET_ERR_NOT_FOUND       = -5,
    NET_ERR_QUEUE_FULL      = -6,
    NET_ERR_NO_MEMORY       = -7,
    NET_ERR_PROTOCOL        = -8,
    NET_ERR_SELECT          = -9,
    NET_ERR_CAPACITY        = -10
} NetworkStatus;

/* Reason why a client connection was closed */
typedef enum {
    NET_DISCONNECT_EOF = 0,
    NET_DISCONNECT_IO_ERROR,
    NET_DISCONNECT_PROTOCOL_ERROR,
    NET_DISCONNECT_SLOW_CLIENT,
    NET_DISCONNECT_SERVER_CLOSE
} NetworkDisconnectReason;

typedef struct NetworkServer NetworkServer;

/* State for one connected TCP client */
typedef struct {
    int         in_use;
    int         closing;
    int         close_after_flush;
    int         has_pending_frames;
    int         fd;
    uint64_t    connection_id;
    char        remote_ip[NETWORK_IP_STR_LEN];
    uint16_t    remote_port;

    FrameBuffer recv_buf;

    uint8_t    *send_buf;
    size_t      send_cap;
    size_t      send_len;
    size_t      send_offset;

    void       *user_data;
} NetworkConnection;

/* Event callbacks invoked synchronously during network_poll() */
typedef struct {
    void (*on_connect)(NetworkServer *srv,
                       NetworkConnection *conn,
                       void *ctx);
    void (*on_message)(NetworkServer *srv,
                       NetworkConnection *conn,
                       const char *json,
                       size_t json_len,
                       void *ctx);
    void (*on_disconnect)(NetworkServer *srv,
                          NetworkConnection *conn,
                          NetworkDisconnectReason reason,
                          void *ctx);
} NetworkCallbacks;

/* Main non-blocking TCP select() server context */
struct NetworkServer {
    int               listen_fd;
    uint16_t          listen_port;
    uint64_t          next_connection_id;
    size_t            active_count;
    size_t            max_clients;

    NetworkCallbacks  callbacks;
    void             *callback_ctx;

    NetworkConnection clients[NETWORK_MAX_CLIENTS];
};

/* Socket utility */
NetworkStatus network_set_nonblocking(int fd);

/* Server lifecycle */
NetworkStatus network_server_init(NetworkServer *srv,
                                  const NetworkCallbacks *callbacks,
                                  void *callback_ctx);

NetworkStatus network_server_listen(NetworkServer *srv,
                                    const char *bind_ip,
                                    uint16_t port,
                                    int backlog);

void network_server_shutdown(NetworkServer *srv);

uint16_t network_server_get_port(const NetworkServer *srv);
size_t network_connection_count(const NetworkServer *srv);

/* Single step of select() I/O multiplexing loop.
 * timeout_ms < 0: block until an event occurs;
 * timeout_ms == 0: poll without blocking;
 * timeout_ms > 0: wait up to timeout_ms milliseconds.
 * Returns number of ready descriptors (>= 0) or negative NetworkStatus.
 */
int network_poll(NetworkServer *srv, int timeout_ms);

/* Connection lookup and outbound queueing */
NetworkConnection *network_find_connection(NetworkServer *srv,
                                           uint64_t connection_id);

NetworkStatus network_queue_frame(NetworkServer *srv,
                                  uint64_t connection_id,
                                  const uint8_t *frame_bytes,
                                  size_t frame_len);

NetworkStatus network_queue_message(NetworkServer *srv,
                                    uint64_t connection_id,
                                    const char *json,
                                    size_t json_len);

NetworkStatus network_send_error(NetworkServer *srv,
                                 uint64_t connection_id,
                                 int64_t request_id,
                                 ProtocolErrorCode err_code,
                                 const char *message);

NetworkStatus network_close_connection(NetworkServer *srv,
                                       uint64_t connection_id,
                                       NetworkDisconnectReason reason);

/* =========================================================================
 *  High-level Server Application (JSON Dispatcher + Chunked Log Delivery)
 * ========================================================================= */

typedef struct {
    NetworkServer  net;
    Storage        storage;
    SessionManager sessions;
    LobbyManager   lobby;
    MatchManager   matches;
    MatchLogStream log_streams[NETWORK_MAX_CLIENTS];
    int64_t        queued_auto_log_match[NETWORK_MAX_CLIENTS];
} ServerApp;

/* Initializes SQLite (marking stale ACTIVE matches as ABORTED per P-06),
 * SessionManager, LobbyManager, MatchManager and NetworkServer callbacks. */
NetworkStatus server_app_init(ServerApp *app, const char *db_path);

NetworkStatus server_app_listen(ServerApp *app,
                                const char *bind_ip,
                                uint16_t port,
                                int backlog);

/* Runs one poll cycle: select() I/O, challenge timeout sweep,
 * pending finish retries, and chunked log streaming. */
int server_app_step(ServerApp *app, int timeout_ms, uint64_t now_ms);

void server_app_shutdown(ServerApp *app);

#ifdef __cplusplus
}
#endif

#endif /* ONLINE_CHESS_SERVER_NETWORK_H */
