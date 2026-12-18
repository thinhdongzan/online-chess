#include "unity.h"
#include "client/cli.h"
#include "common/protocol.h"
#include "server/network.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

void setUp(void) {}
void tearDown(void) {}

/* =========================================================================
 *  Loopback TCP Client Helpers for Network & ServerApp Tests
 * ========================================================================= */

typedef struct {
    int         fd;
    FrameBuffer fb;
} TestClient;

static int test_client_connect(TestClient *tc, uint16_t port)
{
    memset(tc, 0, sizeof(*tc));
    tc->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (tc->fd < 0) {
        return 0;
    }
    protocol_buffer_init(&tc->fb);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (connect(tc->fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(tc->fd);
        tc->fd = -1;
        return 0;
    }

    int flags = fcntl(tc->fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)fcntl(tc->fd, F_SETFL, flags | O_NONBLOCK);
    }
    return 1;
}

static void test_client_close(TestClient *tc)
{
    if (tc != NULL && tc->fd >= 0) {
        close(tc->fd);
        tc->fd = -1;
    }
}

static void test_client_send_raw(TestClient *tc, const uint8_t *data, size_t len)
{
    size_t sent = 0U;
    while (sent < len) {
        ssize_t n = send(tc->fd, data + sent, len - sent, 0);
        if (n > 0) {
            sent += (size_t)n;
        } else if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            usleep(1000);
        } else {
            TEST_FAIL_MESSAGE("test_client_send_raw failed");
        }
    }
}

static void test_client_send_json(TestClient *tc, const char *json)
{
    uint8_t frame[PROTOCOL_MAX_FRAME_SIZE];
    size_t frame_len = 0U;
    TEST_ASSERT_EQUAL_INT(PROTO_OK,
                          protocol_encode_frame(json, strlen(json), frame, sizeof(frame), &frame_len));
    test_client_send_raw(tc, frame, frame_len);
}

static int test_client_recv_json_app(TestClient *tc, ServerApp *app, uint64_t now_ms,
                                     char *out_json, size_t out_cap)
{
    uint8_t tmp[4096];
    for (int iter = 0; iter < 80; ++iter) {
        size_t json_len = 0U;
        if (protocol_next_frame(&tc->fb, out_json, out_cap, &json_len) == PROTO_OK) {
            return 1;
        }
        if (app != NULL) {
            (void)server_app_step(app, 10, now_ms);
        }
        ssize_t n = recv(tc->fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_buffer_append(&tc->fb, tmp, (size_t)n));
            if (protocol_next_frame(&tc->fb, out_json, out_cap, &json_len) == PROTO_OK) {
                return 1;
            }
        }
    }
    return 0;
}

static int test_client_recv_json_net(TestClient *tc, NetworkServer *srv,
                                     char *out_json, size_t out_cap)
{
    uint8_t tmp[4096];
    for (int iter = 0; iter < 80; ++iter) {
        size_t json_len = 0U;
        if (protocol_next_frame(&tc->fb, out_json, out_cap, &json_len) == PROTO_OK) {
            return 1;
        }
        if (srv != NULL) {
            (void)network_poll(srv, 10);
        }
        ssize_t n = recv(tc->fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_buffer_append(&tc->fb, tmp, (size_t)n));
            if (protocol_next_frame(&tc->fb, out_json, out_cap, &json_len) == PROTO_OK) {
                return 1;
            }
        }
    }
    return 0;
}

/* =========================================================================
 *  1. Client CLI Input Parser & Serializer Tests
 * ========================================================================= */

static void test_cli_input_parser_and_serialization(void)
{
    CliState cli;
    cli_state_init(NULL, NULL);
    cli_state_cleanup(NULL);
    cli_state_init(&cli, "/tmp/it4062_cli_test_unused");

    uint8_t frame[PROTOCOL_MAX_FRAME_SIZE];
    size_t frame_len = 0U;
    char fb[1024];

    /* NULL / empty / help / quit */
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_SYNTAX,
                          cli_handle_input(NULL, "help", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_LOCAL_ONLY,
                          cli_handle_input(&cli, "   \n", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_LOCAL_ONLY,
                          cli_handle_input(&cli, "help\n", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_NOT_NULL(strstr(fb, "register"));

    /* register & login & logout */
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_SYNTAX,
                          cli_handle_input(&cli, "register onlyone", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "register alice pass1234", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_TRUE(frame_len > PROTOCOL_FRAME_HEADER_SIZE);

    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "login alice pass1234", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT64(2, cli.pending_login_req_id);

    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_SYNTAX,
                          cli_handle_input(&cli, "logout extra", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "logout", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));

    /* list & history */
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "list", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "list 10 25", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_SYNTAX,
                          cli_handle_input(&cli, "list 10 99", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "history 50 10", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_SYNTAX,
                          cli_handle_input(&cli, "history -1", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));

    /* challenge / accept / decline */
    cli.logged_in = 1;
    cli.user_id = 7;
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_STATE,
                          cli_handle_input(&cli, "challenge 7", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "challenge 8", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "accept 4", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "decline 4", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_SYNTAX,
                          cli_handle_input(&cli, "accept abc", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));

    /* move & resign: blocked outside match, allowed inside match */
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_STATE,
                          cli_handle_input(&cli, "move e2 e4", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_STATE,
                          cli_handle_input(&cli, "resign", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));

    cli.in_match = 1;
    cli.active_match_id = 12;
    cli.active_ply = 3;
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_SYNTAX,
                          cli_handle_input(&cli, "move z9 e4", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_SYNTAX,
                          cli_handle_input(&cli, "move e7 e8 x", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "move e2 e4", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "move e7 e8 q", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "resign", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));

    /* log & unknown & quit */
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(&cli, "log 12", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_SYNTAX,
                          cli_handle_input(&cli, "log 0", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_SYNTAX,
                          cli_handle_input(&cli, "foobar", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_ERR_BUFFER,
                          cli_handle_input(&cli, "log 12", frame, 4U, &frame_len, fb, sizeof(fb)));

    TEST_ASSERT_EQUAL_INT(CLI_INPUT_LOCAL_ONLY,
                          cli_handle_input(&cli, "quit", frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    TEST_ASSERT_EQUAL_INT(1, cli.quit_requested);

    cli_state_cleanup(&cli);
}

/* =========================================================================
 *  2. Client CLI Event Handler, Board Rendering & Chunked Log File Tests
 * ========================================================================= */

static void test_cli_event_handler_board_and_log_file(void)
{
    const char *log_dir = "/tmp/it4062_test_cli_logs";
    CliState cli;
    cli_state_init(&cli, log_dir);
    char disp[8192];

    /* Board rendering edge cases */
    TEST_ASSERT_FALSE(cli_render_board(NULL, disp, sizeof(disp)));
    char short_board[CLI_BOARD_STR_LEN] = "short";
    TEST_ASSERT_FALSE(cli_render_board(short_board, disp, sizeof(disp)));
    const char *start_board =
        "rnbqkbnrpppppppp................................PPPPPPPPRNBQKBNR";
    TEST_ASSERT_FALSE(cli_render_board(start_board, disp, 10U));
    TEST_ASSERT_TRUE(cli_render_board(start_board, disp, sizeof(disp)));
    TEST_ASSERT_NOT_NULL(strstr(disp, "A     B     C     D     E     F     G     H"));
    TEST_ASSERT_NOT_NULL(strstr(disp, "White"));

    /* Invalid event & error */
    TEST_ASSERT_EQUAL_INT(PROTO_ERR_INVALID_ARG, cli_handle_event(NULL, "{}", 2, disp, sizeof(disp)));
    TEST_ASSERT_NOT_EQUAL(PROTO_OK, cli_handle_event(&cli, "{bad", 4, disp, sizeof(disp)));

    /* OK for register, login, challenge, match, logout */
    const char *reg_ok = "{\"type\":\"OK\",\"request_id\":1,\"user_id\":5,\"username\":\"alice\"}";
    TEST_ASSERT_EQUAL_INT(PROTO_OK, cli_handle_event(&cli, reg_ok, strlen(reg_ok), disp, sizeof(disp)));
    TEST_ASSERT_NOT_NULL(strstr(disp, "registered"));

    cli.pending_login_req_id = 2;
    const char *login_ok = "{\"type\":\"OK\",\"request_id\":2,\"user_id\":5,\"username\":\"alice\",\"score\":3,\"rank\":1}";
    TEST_ASSERT_EQUAL_INT(PROTO_OK, cli_handle_event(&cli, login_ok, strlen(login_ok), disp, sizeof(disp)));
    TEST_ASSERT_EQUAL_INT(1, cli.logged_in);
    TEST_ASSERT_EQUAL_INT64(5, cli.user_id);
    TEST_ASSERT_EQUAL_INT(3, cli.score);

    const char *err_msg = "{\"type\":\"ERROR\",\"request_id\":3,\"code\":\"BUSY\",\"message\":\"Player busy\"}";
    TEST_ASSERT_EQUAL_INT(PROTO_OK, cli_handle_event(&cli, err_msg, strlen(err_msg), disp, sizeof(disp)));
    TEST_ASSERT_NOT_NULL(strstr(disp, "BUSY"));

    const char *ch_recv = "{\"type\":\"CHALLENGE_RECEIVED\",\"challenge_id\":9,\"challenger_user_id\":6,\"challenger_username\":\"bob\"}";
    TEST_ASSERT_EQUAL_INT(PROTO_OK, cli_handle_event(&cli, ch_recv, strlen(ch_recv), disp, sizeof(disp)));
    TEST_ASSERT_NOT_NULL(strstr(disp, "accept 9"));

    const char *ch_upd = "{\"type\":\"CHALLENGE_UPDATED\",\"challenge_id\":9,\"status\":\"ACCEPTED\",\"match_id\":42}";
    TEST_ASSERT_EQUAL_INT(PROTO_OK, cli_handle_event(&cli, ch_upd, strlen(ch_upd), disp, sizeof(disp)));
    TEST_ASSERT_NOT_NULL(strstr(disp, "match_id=42"));

    /* MATCH_STARTED, MOVE_APPLIED, MATCH_RESULT */
    char started[512];
    snprintf(started, sizeof(started),
             "{\"type\":\"MATCH_STARTED\",\"match_id\":42,\"white_user_id\":5,\"white_username\":\"alice\","
             "\"black_user_id\":6,\"black_username\":\"bob\",\"board\":\"%s\",\"ply\":0,\"turn\":\"WHITE\"}",
             start_board);
    TEST_ASSERT_EQUAL_INT(PROTO_OK, cli_handle_event(&cli, started, strlen(started), disp, sizeof(disp)));
    TEST_ASSERT_EQUAL_INT(1, cli.in_match);
    TEST_ASSERT_EQUAL_STRING("WHITE", cli.my_color);

    char move_ev[512];
    snprintf(move_ev, sizeof(move_ev),
             "{\"type\":\"MOVE_APPLIED\",\"match_id\":42,\"ply\":1,\"from\":\"e2\",\"to\":\"e4\","
             "\"board\":\"%s\",\"turn\":\"BLACK\",\"in_check\":true}",
             start_board);
    TEST_ASSERT_EQUAL_INT(PROTO_OK, cli_handle_event(&cli, move_ev, strlen(move_ev), disp, sizeof(disp)));
    TEST_ASSERT_EQUAL_INT(1, cli.active_ply);
    TEST_ASSERT_NOT_NULL(strstr(disp, "[CHECK!]"));

    const char *res_ev =
        "{\"type\":\"MATCH_RESULT\",\"match_id\":42,\"result\":\"WHITE_WIN\",\"reason\":\"CHECKMATE\","
        "\"white_delta\":3,\"black_delta\":-3,\"white_score\":6,\"black_score\":-3,\"log_available\":true}";
    TEST_ASSERT_EQUAL_INT(PROTO_OK, cli_handle_event(&cli, res_ev, strlen(res_ev), disp, sizeof(disp)));
    TEST_ASSERT_EQUAL_INT(0, cli.in_match);
    TEST_ASSERT_EQUAL_INT(6, cli.score);

    /* Chunked log download: LOG_BEGIN -> 2 x LOG_CHUNK -> LOG_END */
    const char *part1 = "Match: 42\nWhite: alice\n";
    const char *part2 = "1. e2e4\nResult: WHITE_WIN\n";
    size_t total = strlen(part1) + strlen(part2);

    char log_begin[256];
    snprintf(log_begin, sizeof(log_begin),
             "{\"type\":\"LOG_BEGIN\",\"match_id\":42,\"filename\":\"match_42.txt\","
             "\"total_bytes\":%zu,\"chunk_count\":2}",
             total);
    TEST_ASSERT_EQUAL_INT(PROTO_OK, cli_handle_event(&cli, log_begin, strlen(log_begin), disp, sizeof(disp)));

    const char *chunk0 = "{\"type\":\"LOG_CHUNK\",\"match_id\":42,\"seq\":0,\"data\":\"Match: 42\\nWhite: alice\\n\"}";
    const char *chunk1 = "{\"type\":\"LOG_CHUNK\",\"match_id\":42,\"seq\":1,\"data\":\"1. e2e4\\nResult: WHITE_WIN\\n\"}";
    TEST_ASSERT_EQUAL_INT(PROTO_OK, cli_handle_event(&cli, chunk0, strlen(chunk0), disp, sizeof(disp)));
    TEST_ASSERT_EQUAL_INT(PROTO_OK, cli_handle_event(&cli, chunk1, strlen(chunk1), disp, sizeof(disp)));

    char log_end[256];
    snprintf(log_end, sizeof(log_end),
             "{\"type\":\"LOG_END\",\"match_id\":42,\"total_bytes\":%zu,\"chunk_count\":2}",
             total);
    TEST_ASSERT_EQUAL_INT(PROTO_OK, cli_handle_event(&cli, log_end, strlen(log_end), disp, sizeof(disp)));
    TEST_ASSERT_NOT_NULL(strstr(disp, "[LOG SAVED]"));

    /* Verify exact written file contents */
    char expected_path[256];
    snprintf(expected_path, sizeof(expected_path), "%s/match_42.txt", log_dir);
    FILE *fp = fopen(expected_path, "rb");
    TEST_ASSERT_NOT_NULL(fp);
    char saved[256] = { 0 };
    size_t read_n = fread(saved, 1U, sizeof(saved) - 1U, fp);
    fclose(fp);
    TEST_ASSERT_EQUAL_SIZE_T(total, read_n);
    TEST_ASSERT_EQUAL_STRING("Match: 42\nWhite: alice\n1. e2e4\nResult: WHITE_WIN\n", saved);
    (void)remove(expected_path);

    /* Reject path traversal filename & unexpected chunk/end */
    const char *bad_begin =
        "{\"type\":\"LOG_BEGIN\",\"match_id\":42,\"filename\":\"../evil.txt\",\"total_bytes\":5,\"chunk_count\":1}";
    TEST_ASSERT_NOT_EQUAL(PROTO_OK, cli_handle_event(&cli, bad_begin, strlen(bad_begin), disp, sizeof(disp)));
    TEST_ASSERT_NOT_EQUAL(PROTO_OK, cli_handle_event(&cli, chunk0, strlen(chunk0), disp, sizeof(disp)));
    TEST_ASSERT_NOT_EQUAL(PROTO_OK, cli_handle_event(&cli, log_end, strlen(log_end), disp, sizeof(disp)));

    cli_state_cleanup(&cli);
}

/* =========================================================================
 *  3. Low-level NetworkServer select() Loopback Tests
 * ========================================================================= */

typedef struct {
    int                     connect_count;
    int                     msg_count;
    int                     disconnect_count;
    NetworkDisconnectReason last_reason;
    char                    last_json[256];
    uint64_t                last_conn_id;
} MockNetCtx;

static void mock_on_connect(NetworkServer *srv, NetworkConnection *conn, void *ctx)
{
    (void)srv;
    MockNetCtx *m = (MockNetCtx *)ctx;
    m->connect_count++;
    m->last_conn_id = conn->connection_id;
}

static void mock_on_message(NetworkServer *srv, NetworkConnection *conn,
                            const char *json, size_t json_len, void *ctx)
{
    MockNetCtx *m = (MockNetCtx *)ctx;
    m->msg_count++;
    snprintf(m->last_json, sizeof(m->last_json), "%.*s", (int)json_len, json);
    (void)network_queue_message(srv, conn->connection_id, json, json_len);
}

static void mock_on_disconnect(NetworkServer *srv, NetworkConnection *conn,
                               NetworkDisconnectReason reason, void *ctx)
{
    (void)srv;
    (void)conn;
    MockNetCtx *m = (MockNetCtx *)ctx;
    m->disconnect_count++;
    m->last_reason = reason;
}

static void test_network_low_level_loopback_framing_and_errors(void)
{
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, network_set_nonblocking(-1));
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, network_server_init(NULL, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, network_server_listen(NULL, "127.0.0.1", 0, 8));
    TEST_ASSERT_EQUAL_UINT16(0U, network_server_get_port(NULL));
    TEST_ASSERT_EQUAL_SIZE_T(0U, network_connection_count(NULL));
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, network_poll(NULL, 0));

    NetworkServer *srv = (NetworkServer *)calloc(1U, sizeof(NetworkServer));
    TEST_ASSERT_NOT_NULL(srv);

    MockNetCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    NetworkCallbacks cbs = { mock_on_connect, mock_on_message, mock_on_disconnect };
    TEST_ASSERT_EQUAL_INT(NET_OK, network_server_init(srv, &cbs, &ctx));
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, network_server_listen(srv, "999.999.999.999", 0, 8));
    TEST_ASSERT_EQUAL_INT(NET_OK, network_server_listen(srv, "127.0.0.1", 0, 16));

    uint16_t port = network_server_get_port(srv);
    TEST_ASSERT_TRUE(port > 0U);

    TestClient c1, c2;
    TEST_ASSERT_TRUE(test_client_connect(&c1, port));
    TEST_ASSERT_TRUE(test_client_connect(&c2, port));

    for (int i = 0; i < 20 && ctx.connect_count < 2; ++i) {
        (void)network_poll(srv, 10);
    }
    TEST_ASSERT_EQUAL_INT(2, ctx.connect_count);
    TEST_ASSERT_EQUAL_SIZE_T(2U, network_connection_count(srv));

    /* Fragmented frame on c1: send 2 bytes first, poll, then send remainder */
    const char *ping = "{\"type\":\"OK\",\"request_id\":1}";
    uint8_t raw_frame[128];
    size_t raw_len = 0U;
    TEST_ASSERT_EQUAL_INT(PROTO_OK,
                          protocol_encode_frame(ping, strlen(ping), raw_frame, sizeof(raw_frame), &raw_len));
    test_client_send_raw(&c1, raw_frame, 2U);
    (void)network_poll(srv, 10);
    TEST_ASSERT_EQUAL_INT(0, ctx.msg_count);
    test_client_send_raw(&c1, raw_frame + 2U, raw_len - 2U);

    char echoed[256];
    TEST_ASSERT_TRUE(test_client_recv_json_net(&c1, srv, echoed, sizeof(echoed)));
    TEST_ASSERT_EQUAL_STRING(ping, echoed);

    /* Invalid frame header (N = 0) on c2 triggers NET_DISCONNECT_PROTOCOL_ERROR */
    uint8_t bad_hdr[4] = { 0, 0, 0, 0 };
    test_client_send_raw(&c2, bad_hdr, 4U);
    for (int i = 0; i < 20 && ctx.disconnect_count < 1; ++i) {
        (void)network_poll(srv, 10);
    }
    TEST_ASSERT_EQUAL_INT(NET_DISCONNECT_PROTOCOL_ERROR, ctx.last_reason);
    test_client_close(&c2);

    /* Clean EOF on c1 */
    test_client_close(&c1);
    for (int i = 0; i < 20 && ctx.disconnect_count < 2; ++i) {
        (void)network_poll(srv, 10);
    }
    TEST_ASSERT_EQUAL_INT(NET_DISCONNECT_EOF, ctx.last_reason);
    TEST_ASSERT_EQUAL_SIZE_T(0U, network_connection_count(srv));

    /* Queue error checks */
    TEST_ASSERT_EQUAL_INT(NET_ERR_NOT_FOUND, network_queue_message(srv, 999, ping, strlen(ping)));
    TEST_ASSERT_EQUAL_INT(NET_ERR_NOT_FOUND, network_close_connection(srv, 999, NET_DISCONNECT_SERVER_CLOSE));

    network_server_shutdown(srv);
    free(srv);
}

/* =========================================================================
 *  4. Full End-to-End ServerApp Loopback Match + Automatic Log Streaming
 * ========================================================================= */

static void send_cli_cmd(CliState *cli, TestClient *tc, const char *cmd)
{
    uint8_t frame[PROTOCOL_MAX_FRAME_SIZE];
    size_t frame_len = 0U;
    char fb[256];
    TEST_ASSERT_EQUAL_INT(CLI_INPUT_SEND_FRAME,
                          cli_handle_input(cli, cmd, frame, sizeof(frame), &frame_len, fb, sizeof(fb)));
    test_client_send_raw(tc, frame, frame_len);
}

static void expect_event_type(CliState *cli, TestClient *tc, ServerApp *app,
                              uint64_t now_ms, ProtocolMsgType expected_type,
                              char *out_json, size_t out_cap)
{
    char disp[8192];
    for (int tries = 0; tries < 8; ++tries) {
        TEST_ASSERT_TRUE(test_client_recv_json_app(tc, app, now_ms, out_json, out_cap));
        ProtocolMsgType got = MSG_UNKNOWN;
        int64_t req_id = -1;
        TEST_ASSERT_EQUAL_INT(PROTO_OK,
                              protocol_parse_header(out_json, strlen(out_json), &got, &req_id));
        TEST_ASSERT_EQUAL_INT(PROTO_OK,
                              cli_handle_event(cli, out_json, strlen(out_json), disp, sizeof(disp)));
        if (got == expected_type) {
            return;
        }
    }
    TEST_FAIL_MESSAGE("Did not receive expected message type");
}

static void test_server_app_full_end_to_end_match_and_log_streaming(void)
{
    ServerApp *app = (ServerApp *)calloc(1U, sizeof(ServerApp));
    TEST_ASSERT_NOT_NULL(app);
    TEST_ASSERT_EQUAL_INT(NET_OK, server_app_init(app, ":memory:"));
    TEST_ASSERT_EQUAL_INT(NET_OK, server_app_listen(app, "127.0.0.1", 0, 16));
    uint16_t port = network_server_get_port(&app->net);

    TestClient tc_w, tc_b;
    CliState cli_w, cli_b;
    cli_state_init(&cli_w, "/tmp/it4062_e2e_white");
    cli_state_init(&cli_b, "/tmp/it4062_e2e_black");
    TEST_ASSERT_TRUE(test_client_connect(&tc_w, port));
    TEST_ASSERT_TRUE(test_client_connect(&tc_b, port));

    char json[8192];
    uint64_t now = 10000ULL;

    /* 1. Register & Login both players */
    send_cli_cmd(&cli_w, &tc_w, "register alice_e2e pass1234");
    expect_event_type(&cli_w, &tc_w, app, now, MSG_OK, json, sizeof(json));
    send_cli_cmd(&cli_w, &tc_w, "login alice_e2e pass1234");
    expect_event_type(&cli_w, &tc_w, app, now, MSG_OK, json, sizeof(json));
    TEST_ASSERT_EQUAL_INT(1, cli_w.logged_in);

    send_cli_cmd(&cli_b, &tc_b, "register bob_e2e pass1234");
    expect_event_type(&cli_b, &tc_b, app, now, MSG_OK, json, sizeof(json));
    send_cli_cmd(&cli_b, &tc_b, "login bob_e2e pass1234");
    expect_event_type(&cli_b, &tc_b, app, now, MSG_OK, json, sizeof(json));
    TEST_ASSERT_EQUAL_INT(1, cli_b.logged_in);

    /* 2. List ready players */
    send_cli_cmd(&cli_w, &tc_w, "list");
    expect_event_type(&cli_w, &tc_w, app, now, MSG_READY_LIST, json, sizeof(json));
    TEST_ASSERT_NOT_NULL(strstr(json, "alice_e2e"));
    TEST_ASSERT_NOT_NULL(strstr(json, "bob_e2e"));

    /* 3. Challenge -> Accept -> MATCH_STARTED */
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "challenge %" PRId64, cli_b.user_id);
    send_cli_cmd(&cli_w, &tc_w, cmd);
    expect_event_type(&cli_w, &tc_w, app, now, MSG_OK, json, sizeof(json));
    int64_t cid = 0;
    TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_json_get_int(json, "challenge_id", &cid));

    expect_event_type(&cli_b, &tc_b, app, now, MSG_CHALLENGE_RECEIVED, json, sizeof(json));
    snprintf(cmd, sizeof(cmd), "accept %" PRId64, cid);
    send_cli_cmd(&cli_b, &tc_b, cmd);
    expect_event_type(&cli_w, &tc_w, app, now, MSG_MATCH_STARTED, json, sizeof(json));
    expect_event_type(&cli_b, &tc_b, app, now, MSG_MATCH_STARTED, json, sizeof(json));
    TEST_ASSERT_EQUAL_INT(1, cli_w.in_match);
    TEST_ASSERT_EQUAL_INT(1, cli_b.in_match);
    int64_t mid = cli_w.active_match_id;

    /* 4. Play Fool's Mate: f2-f3, e7-e5, g2-g4, d8-h4# */
    send_cli_cmd(&cli_w, &tc_w, "move f2 f3");
    expect_event_type(&cli_w, &tc_w, app, now, MSG_MOVE_APPLIED, json, sizeof(json));
    expect_event_type(&cli_b, &tc_b, app, now, MSG_MOVE_APPLIED, json, sizeof(json));

    send_cli_cmd(&cli_b, &tc_b, "move e7 e5");
    expect_event_type(&cli_w, &tc_w, app, now, MSG_MOVE_APPLIED, json, sizeof(json));
    expect_event_type(&cli_b, &tc_b, app, now, MSG_MOVE_APPLIED, json, sizeof(json));

    send_cli_cmd(&cli_w, &tc_w, "move g2 g4");
    expect_event_type(&cli_w, &tc_w, app, now, MSG_MOVE_APPLIED, json, sizeof(json));
    expect_event_type(&cli_b, &tc_b, app, now, MSG_MOVE_APPLIED, json, sizeof(json));

    send_cli_cmd(&cli_b, &tc_b, "move d8 h4");
    expect_event_type(&cli_w, &tc_w, app, now, MSG_MATCH_RESULT, json, sizeof(json));
    TEST_ASSERT_NOT_NULL(strstr(json, "BLACK_WIN"));
    TEST_ASSERT_NOT_NULL(strstr(json, "CHECKMATE"));
    TEST_ASSERT_EQUAL_INT(-3, cli_w.score);

    expect_event_type(&cli_b, &tc_b, app, now, MSG_MATCH_RESULT, json, sizeof(json));
    TEST_ASSERT_EQUAL_INT(3, cli_b.score);

    /* 5. Receive automatic chunked log on both clients */
    expect_event_type(&cli_w, &tc_w, app, now, MSG_LOG_END, json, sizeof(json));
    expect_event_type(&cli_b, &tc_b, app, now, MSG_LOG_END, json, sizeof(json));

    /* 6. History & GET_LOG re-download & Logout */
    send_cli_cmd(&cli_w, &tc_w, "history");
    expect_event_type(&cli_w, &tc_w, app, now, MSG_HISTORY_LIST, json, sizeof(json));
    TEST_ASSERT_NOT_NULL(strstr(json, "BLACK_WIN"));

    snprintf(cmd, sizeof(cmd), "log %" PRId64, mid);
    send_cli_cmd(&cli_w, &tc_w, cmd);
    expect_event_type(&cli_w, &tc_w, app, now, MSG_LOG_END, json, sizeof(json));

    send_cli_cmd(&cli_w, &tc_w, "logout");
    expect_event_type(&cli_w, &tc_w, app, now, MSG_OK, json, sizeof(json));
    TEST_ASSERT_EQUAL_INT(0, cli_w.logged_in);

    /* Cleanup temp log files */
    char path[256];
    snprintf(path, sizeof(path), "/tmp/it4062_e2e_white/match_%" PRId64 ".txt", mid);
    (void)remove(path);
    snprintf(path, sizeof(path), "/tmp/it4062_e2e_black/match_%" PRId64 ".txt", mid);
    (void)remove(path);

    test_client_close(&tc_w);
    test_client_close(&tc_b);
    cli_state_cleanup(&cli_w);
    cli_state_cleanup(&cli_b);
    server_app_shutdown(app);
    free(app);
}

/* =========================================================================
 *  5. ServerApp Resign, Disconnect, Timeout & Crash Recovery (P-06)
 * ========================================================================= */

static void test_server_app_resign_disconnect_and_timeout(void)
{
    ServerApp *app = (ServerApp *)calloc(1U, sizeof(ServerApp));
    TEST_ASSERT_NOT_NULL(app);
    TEST_ASSERT_EQUAL_INT(NET_OK, server_app_init(app, ":memory:"));
    TEST_ASSERT_EQUAL_INT(NET_OK, server_app_listen(app, "127.0.0.1", 0, 16));
    uint16_t port = network_server_get_port(&app->net);

    TestClient tc1, tc2;
    CliState cli1, cli2;
    cli_state_init(&cli1, "/tmp/it4062_e2e_p1");
    cli_state_init(&cli2, "/tmp/it4062_e2e_p2");
    TEST_ASSERT_TRUE(test_client_connect(&tc1, port));
    TEST_ASSERT_TRUE(test_client_connect(&tc2, port));

    char json[4096];
    uint64_t now = 50000ULL;

    /* Malformed JSON gets ERROR */
    test_client_send_json(&tc1, "{bad");
    expect_event_type(&cli1, &tc1, app, now, MSG_ERROR, json, sizeof(json));

    /* Register & Login */
    send_cli_cmd(&cli1, &tc1, "register p1_user pass1234");
    expect_event_type(&cli1, &tc1, app, now, MSG_OK, json, sizeof(json));
    send_cli_cmd(&cli1, &tc1, "login p1_user pass1234");
    expect_event_type(&cli1, &tc1, app, now, MSG_OK, json, sizeof(json));

    send_cli_cmd(&cli2, &tc2, "register p2_user pass1234");
    expect_event_type(&cli2, &tc2, app, now, MSG_OK, json, sizeof(json));
    send_cli_cmd(&cli2, &tc2, "login p2_user pass1234");
    expect_event_type(&cli2, &tc2, app, now, MSG_OK, json, sizeof(json));

    /* Decline challenge */
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "challenge %" PRId64, cli2.user_id);
    send_cli_cmd(&cli1, &tc1, cmd);
    expect_event_type(&cli1, &tc1, app, now, MSG_OK, json, sizeof(json));
    int64_t cid = 0;
    TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_json_get_int(json, "challenge_id", &cid));
    expect_event_type(&cli2, &tc2, app, now, MSG_CHALLENGE_RECEIVED, json, sizeof(json));

    snprintf(cmd, sizeof(cmd), "decline %" PRId64, cid);
    send_cli_cmd(&cli2, &tc2, cmd);
    expect_event_type(&cli1, &tc1, app, now, MSG_CHALLENGE_UPDATED, json, sizeof(json));
    TEST_ASSERT_NOT_NULL(strstr(json, "DECLINED"));

    /* Accept -> Resign */
    snprintf(cmd, sizeof(cmd), "challenge %" PRId64, cli2.user_id);
    send_cli_cmd(&cli1, &tc1, cmd);
    expect_event_type(&cli1, &tc1, app, now, MSG_OK, json, sizeof(json));
    TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_json_get_int(json, "challenge_id", &cid));
    expect_event_type(&cli2, &tc2, app, now, MSG_CHALLENGE_RECEIVED, json, sizeof(json));

    snprintf(cmd, sizeof(cmd), "accept %" PRId64, cid);
    send_cli_cmd(&cli2, &tc2, cmd);
    expect_event_type(&cli1, &tc1, app, now, MSG_MATCH_STARTED, json, sizeof(json));
    expect_event_type(&cli2, &tc2, app, now, MSG_MATCH_STARTED, json, sizeof(json));
    int64_t mid1 = cli1.active_match_id;

    send_cli_cmd(&cli1, &tc1, "resign");
    expect_event_type(&cli1, &tc1, app, now, MSG_MATCH_RESULT, json, sizeof(json));
    TEST_ASSERT_NOT_NULL(strstr(json, "RESIGN"));
    expect_event_type(&cli2, &tc2, app, now, MSG_MATCH_RESULT, json, sizeof(json));
    expect_event_type(&cli1, &tc1, app, now, MSG_LOG_END, json, sizeof(json));
    expect_event_type(&cli2, &tc2, app, now, MSG_LOG_END, json, sizeof(json));

    /* New match -> p1 disconnects abruptly -> p2 wins by DISCONNECT */
    snprintf(cmd, sizeof(cmd), "challenge %" PRId64, cli2.user_id);
    send_cli_cmd(&cli1, &tc1, cmd);
    expect_event_type(&cli1, &tc1, app, now, MSG_OK, json, sizeof(json));
    TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_json_get_int(json, "challenge_id", &cid));
    expect_event_type(&cli2, &tc2, app, now, MSG_CHALLENGE_RECEIVED, json, sizeof(json));
    snprintf(cmd, sizeof(cmd), "accept %" PRId64, cid);
    send_cli_cmd(&cli2, &tc2, cmd);
    expect_event_type(&cli1, &tc1, app, now, MSG_MATCH_STARTED, json, sizeof(json));
    expect_event_type(&cli2, &tc2, app, now, MSG_MATCH_STARTED, json, sizeof(json));
    int64_t mid2 = cli2.active_match_id;

    test_client_close(&tc1);
    expect_event_type(&cli2, &tc2, app, now, MSG_MATCH_RESULT, json, sizeof(json));
    TEST_ASSERT_NOT_NULL(strstr(json, "DISCONNECT"));
    expect_event_type(&cli2, &tc2, app, now, MSG_LOG_END, json, sizeof(json));

    char path[256];
    snprintf(path, sizeof(path), "/tmp/it4062_e2e_p1/match_%" PRId64 ".txt", mid1);
    (void)remove(path);
    snprintf(path, sizeof(path), "/tmp/it4062_e2e_p2/match_%" PRId64 ".txt", mid1);
    (void)remove(path);
    snprintf(path, sizeof(path), "/tmp/it4062_e2e_p2/match_%" PRId64 ".txt", mid2);
    (void)remove(path);

    test_client_close(&tc2);
    cli_state_cleanup(&cli1);
    cli_state_cleanup(&cli2);
    server_app_shutdown(app);
    free(app);
}

static void test_network_queue_overflow_and_coalescing(void)
{
    NetworkServer *srv = (NetworkServer *)calloc(1U, sizeof(NetworkServer));
    TEST_ASSERT_NOT_NULL(srv);
    MockNetCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    NetworkCallbacks cbs = { mock_on_connect, mock_on_message, mock_on_disconnect };
    TEST_ASSERT_EQUAL_INT(NET_OK, network_server_init(srv, &cbs, &ctx));
    TEST_ASSERT_EQUAL_INT(NET_OK, network_server_listen(srv, "127.0.0.1", 0, 16));
    uint16_t port = network_server_get_port(srv);

    /* Invalid arg guards */
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, network_queue_frame(NULL, 1, (const uint8_t *)"a", 1));
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, network_queue_frame(srv, 1, NULL, 1));
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, network_queue_frame(srv, 1, (const uint8_t *)"a", 0));
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, network_queue_message(NULL, 1, "{}", 2));
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, network_send_error(NULL, 1, 1, ERR_BUSY, "x"));
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, network_close_connection(NULL, 1, NET_DISCONNECT_SERVER_CLOSE));
    network_server_shutdown(NULL);

    TestClient c1;
    TEST_ASSERT_TRUE(test_client_connect(&c1, port));
    for (int i = 0; i < 20 && ctx.connect_count < 1; ++i) {
        (void)network_poll(srv, 10);
    }
    uint64_t cid1 = ctx.last_conn_id;

    /* Send 20 coalesced frames in one burst -> exercises NETWORK_MAX_FRAMES_PER_POLL (16) & has_pending_frames */
    const char *msg = "{\"type\":\"OK\",\"request_id\":1}";
    uint8_t single[64];
    size_t slen = 0U;
    TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_encode_frame(msg, strlen(msg), single, sizeof(single), &slen));
    uint8_t burst[20 * 64];
    for (int i = 0; i < 20; ++i) {
        memcpy(burst + (size_t)i * slen, single, slen);
    }
    test_client_send_raw(&c1, burst, 20U * slen);
    for (int i = 0; i < 20 && ctx.msg_count < 20; ++i) {
        (void)network_poll(srv, 10);
    }
    TEST_ASSERT_EQUAL_INT(20, ctx.msg_count);

    /* Explicit server close */
    TEST_ASSERT_EQUAL_INT(NET_OK, network_close_connection(srv, cid1, NET_DISCONNECT_SERVER_CLOSE));
    TEST_ASSERT_EQUAL_INT(NET_DISCONNECT_SERVER_CLOSE, ctx.last_reason);
    test_client_close(&c1);

    /* Slow client exceeding 1 MiB send queue -> NET_ERR_QUEUE_FULL & NET_DISCONNECT_SLOW_CLIENT */
    TestClient c2;
    TEST_ASSERT_TRUE(test_client_connect(&c2, port));
    for (int i = 0; i < 20 && ctx.connect_count < 2; ++i) {
        (void)network_poll(srv, 10);
    }
    uint64_t cid2 = ctx.last_conn_id;
    uint8_t *big = (uint8_t *)calloc(1U, 65536U);
    TEST_ASSERT_NOT_NULL(big);
    NetworkStatus last_st = NET_OK;
    for (int i = 0; i < 20; ++i) {
        last_st = network_queue_frame(srv, cid2, big, 65536U);
        if (last_st != NET_OK) {
            break;
        }
    }
    free(big);
    TEST_ASSERT_EQUAL_INT(NET_ERR_QUEUE_FULL, last_st);
    TEST_ASSERT_EQUAL_INT(NET_DISCONNECT_SLOW_CLIENT, ctx.last_reason);
    test_client_close(&c2);

    network_server_shutdown(srv);
    free(srv);
}

static void test_server_app_error_paths_timeout_and_recovery(void)
{
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, server_app_init(NULL, ":memory:"));
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, server_app_listen(NULL, "127.0.0.1", 0, 8));
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, server_app_step(NULL, 0, 0ULL));
    server_app_shutdown(NULL);

    const char *db_path = "/tmp/it4062_p06_recovery.db";
    (void)remove(db_path);

    ServerApp *app = (ServerApp *)calloc(1U, sizeof(ServerApp));
    TEST_ASSERT_NOT_NULL(app);
    TEST_ASSERT_EQUAL_INT(NET_ERR_INVALID_ARG, server_app_init(app, ""));
    TEST_ASSERT_EQUAL_INT(NET_OK, server_app_init(app, db_path));
    TEST_ASSERT_EQUAL_INT(NET_OK, server_app_listen(app, "127.0.0.1", 0, 16));
    uint16_t port = network_server_get_port(&app->net);

    TestClient tc1, tc2;
    CliState cli1, cli2;
    cli_state_init(&cli1, "/tmp/it4062_err_p1");
    cli_state_init(&cli2, "/tmp/it4062_err_p2");
    TEST_ASSERT_TRUE(test_client_connect(&tc1, port));
    TEST_ASSERT_TRUE(test_client_connect(&tc2, port));

    char json[4096];
    struct timespec ts;
    uint64_t now = 10000ULL;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        now = (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
    }

    /* Unauthenticated & malformed commands -> ERROR */
    const char *bad_cmds[] = {
        "{\"type\":\"OK\",\"request_id\":1}",
        "{\"type\":\"REGISTER\",\"request_id\":2,\"username\":\"only\"}",
        "{\"type\":\"REGISTER\",\"request_id\":3,\"username\":\"a\",\"password\":\"123\"}",
        "{\"type\":\"LOGIN\",\"request_id\":4,\"username\":\"only\"}",
        "{\"type\":\"LOGIN\",\"request_id\":5,\"username\":\"ghost\",\"password\":\"pass1234\"}",
        "{\"type\":\"LOGOUT\",\"request_id\":6}",
        "{\"type\":\"LIST_READY\",\"request_id\":7}",
        "{\"type\":\"CHALLENGE\",\"request_id\":8}",
        "{\"type\":\"CHALLENGE_REPLY\",\"request_id\":9}",
        "{\"type\":\"MOVE\",\"request_id\":10}",
        "{\"type\":\"MOVE\",\"request_id\":11,\"match_id\":1,\"expected_ply\":0,\"from\":\"z9\",\"to\":\"e4\"}",
        "{\"type\":\"MOVE\",\"request_id\":12,\"match_id\":1,\"expected_ply\":0,\"from\":\"e7\",\"to\":\"e8\",\"promotion\":\"qq\"}",
        "{\"type\":\"RESIGN\",\"request_id\":13}",
        "{\"type\":\"RESIGN\",\"request_id\":14,\"match_id\":999}",
        "{\"type\":\"HISTORY\",\"request_id\":15}",
        "{\"type\":\"GET_LOG\",\"request_id\":16}",
        "{\"type\":\"GET_LOG\",\"request_id\":17,\"match_id\":999}"
    };
    for (size_t i = 0; i < sizeof(bad_cmds) / sizeof(bad_cmds[0]); ++i) {
        test_client_send_json(&tc1, bad_cmds[i]);
        expect_event_type(&cli1, &tc1, app, now, MSG_ERROR, json, sizeof(json));
    }

    /* Register & login both users */
    send_cli_cmd(&cli1, &tc1, "register rec_user1 pass1234");
    expect_event_type(&cli1, &tc1, app, now, MSG_OK, json, sizeof(json));
    send_cli_cmd(&cli1, &tc1, "login rec_user1 pass1234");
    expect_event_type(&cli1, &tc1, app, now, MSG_OK, json, sizeof(json));

    send_cli_cmd(&cli2, &tc2, "register rec_user2 pass1234");
    expect_event_type(&cli2, &tc2, app, now, MSG_OK, json, sizeof(json));
    send_cli_cmd(&cli2, &tc2, "login rec_user2 pass1234");
    expect_event_type(&cli2, &tc2, app, now, MSG_OK, json, sizeof(json));

    /* Challenge -> 60s expiration via server_app_step */
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "challenge %" PRId64, cli2.user_id);
    send_cli_cmd(&cli1, &tc1, cmd);
    expect_event_type(&cli1, &tc1, app, now, MSG_OK, json, sizeof(json));
    expect_event_type(&cli2, &tc2, app, now, MSG_CHALLENGE_RECEIVED, json, sizeof(json));
    expect_event_type(&cli1, &tc1, app, now + 70000ULL, MSG_CHALLENGE_UPDATED, json, sizeof(json));
    TEST_ASSERT_NOT_NULL(strstr(json, "EXPIRED"));
    expect_event_type(&cli2, &tc2, app, now + 70000ULL, MSG_CHALLENGE_UPDATED, json, sizeof(json));

    /* Challenge -> challenger logs out -> CANCELLED sent to target */
    send_cli_cmd(&cli1, &tc1, cmd);
    expect_event_type(&cli1, &tc1, app, now, MSG_OK, json, sizeof(json));
    expect_event_type(&cli2, &tc2, app, now, MSG_CHALLENGE_RECEIVED, json, sizeof(json));
    send_cli_cmd(&cli1, &tc1, "logout");
    expect_event_type(&cli1, &tc1, app, now, MSG_OK, json, sizeof(json));
    expect_event_type(&cli2, &tc2, app, now, MSG_CHALLENGE_UPDATED, json, sizeof(json));
    TEST_ASSERT_NOT_NULL(strstr(json, "CANCELLED"));

    /* Re-login, create active match, verify logout rejected, then test P-06 crash recovery */
    send_cli_cmd(&cli1, &tc1, "login rec_user1 pass1234");
    expect_event_type(&cli1, &tc1, app, now, MSG_OK, json, sizeof(json));
    send_cli_cmd(&cli1, &tc1, cmd);
    expect_event_type(&cli1, &tc1, app, now, MSG_OK, json, sizeof(json));
    int64_t cid = 0;
    TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_json_get_int(json, "challenge_id", &cid));
    expect_event_type(&cli2, &tc2, app, now, MSG_CHALLENGE_RECEIVED, json, sizeof(json));
    snprintf(cmd, sizeof(cmd), "accept %" PRId64, cid);
    send_cli_cmd(&cli2, &tc2, cmd);
    expect_event_type(&cli1, &tc1, app, now, MSG_MATCH_STARTED, json, sizeof(json));
    expect_event_type(&cli2, &tc2, app, now, MSG_MATCH_STARTED, json, sizeof(json));

    send_cli_cmd(&cli1, &tc1, "logout");
    expect_event_type(&cli1, &tc1, app, now, MSG_ERROR, json, sizeof(json));
    TEST_ASSERT_NOT_NULL(strstr(json, "BUSY"));

    /* Insert a simulated stale ACTIVE row and restart ServerApp to verify P-06 */
    int64_t stale_mid = 0;
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_create_match(&app->storage, cli1.user_id, cli2.user_id,
                                               "127.0.0.1", "127.0.0.1", &stale_mid));

    test_client_close(&tc1);
    test_client_close(&tc2);
    cli_state_cleanup(&cli1);
    cli_state_cleanup(&cli2);
    server_app_shutdown(app);
    free(app);

    /* Re-open ServerApp -> stale ACTIVE match must become ABORTED (SERVER_RESTART) */
    ServerApp *app2 = (ServerApp *)calloc(1U, sizeof(ServerApp));
    TEST_ASSERT_NOT_NULL(app2);
    TEST_ASSERT_EQUAL_INT(NET_OK, server_app_init(app2, db_path));
    sqlite3_stmt *stmt = NULL;
    TEST_ASSERT_EQUAL_INT(SQLITE_OK,
                          sqlite3_prepare_v2(app2->storage.db,
                                             "SELECT status, reason FROM matches WHERE match_id = ?;",
                                             -1, &stmt, NULL));
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)stale_mid);
    TEST_ASSERT_EQUAL_INT(SQLITE_ROW, sqlite3_step(stmt));
    TEST_ASSERT_EQUAL_STRING("ABORTED", (const char *)sqlite3_column_text(stmt, 0));
    TEST_ASSERT_EQUAL_STRING("SERVER_RESTART", (const char *)sqlite3_column_text(stmt, 1));
    sqlite3_finalize(stmt);

    server_app_shutdown(app2);
    free(app2);
    (void)remove(db_path);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cli_input_parser_and_serialization);
    RUN_TEST(test_cli_event_handler_board_and_log_file);
    RUN_TEST(test_network_low_level_loopback_framing_and_errors);
    RUN_TEST(test_server_app_full_end_to_end_match_and_log_streaming);
    RUN_TEST(test_server_app_resign_disconnect_and_timeout);
    RUN_TEST(test_network_queue_overflow_and_coalescing);
    RUN_TEST(test_server_app_error_paths_timeout_and_recovery);
    return UNITY_END();
}
