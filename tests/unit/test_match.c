#include "unity.h"
#include "server/match.h"

#include <stdio.h>
#include <string.h>

static Storage g_storage;
static SessionManager g_sessions;
static LobbyManager g_lobby;
static MatchManager g_matches;
static MatchLogStream g_log;
static char *g_expected_log;

void setUp(void)
{
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_init(&g_storage, ":memory:"));
    session_manager_init(&g_sessions);
    lobby_manager_init(&g_lobby);
    match_manager_init(&g_matches);
}

void tearDown(void)
{
    match_log_close(&g_log);
    sqlite3_free(g_expected_log);
    g_expected_log = NULL;
    storage_close(&g_storage);
}

static void login(const char *username, uint64_t connection_id)
{
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, session_login(&g_sessions, &g_storage, connection_id,
                          "127.0.0.1", username, "password123", NULL));
}

static void add_player(const char *username, uint64_t connection_id)
{
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, account_register(&g_storage, username, "password123", NULL));
    login(username, connection_id);
}

static void add_players(void)
{
    add_player("alice", 101);
    add_player("bob", 102);
}

static Challenge accept_challenge(uint64_t white_conn, uint64_t black_conn)
{
    Session *black = session_find_by_connection(&g_sessions, black_conn);
    TEST_ASSERT_NOT_NULL(black);
    Challenge accepted;
    TEST_ASSERT_EQUAL_INT(LOBBY_OK, lobby_challenge_create(&g_lobby, &g_sessions, &g_storage,
                          white_conn, black->user_id, 1000, &accepted));
    TEST_ASSERT_EQUAL_INT(LOBBY_OK, lobby_challenge_respond(&g_lobby, &g_sessions, &g_storage,
                          black_conn, accepted.challenge_id, 1, 1001, &accepted));
    return accepted;
}

static MatchStarted start_match(uint64_t white_conn, uint64_t black_conn)
{
    Challenge accepted = accept_challenge(white_conn, black_conn);
    MatchStarted started;
    TEST_ASSERT_EQUAL_INT(ERR_NONE, match_create(&g_matches, &g_sessions, &g_storage, &accepted, &started));
    return started;
}

static ProtocolErrorCode submit(int64_t match_id, uint64_t conn, int ply, const char *from,
                                const char *to, MatchUpdate *update)
{
    ChessMove move = { 0 };
    TEST_ASSERT_TRUE(chess_square_from_str(from, &move.from_sq));
    TEST_ASSERT_TRUE(chess_square_from_str(to, &move.to_sq));
    return match_submit_move(&g_matches, &g_sessions, &g_storage, conn, match_id, ply, &move, update);
}

static void assert_session(uint64_t conn, SessionState state, int64_t match_id)
{
    Session *session = session_find_by_connection(&g_sessions, conn);
    TEST_ASSERT_NOT_NULL(session);
    TEST_ASSERT_EQUAL_INT(state, session->state);
    TEST_ASSERT_EQUAL_INT64(match_id, session->active_match_id);
}

static void assert_score(int64_t user_id, int score)
{
    StorageUser user;
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_find_user_by_id(&g_storage, user_id, &user));
    TEST_ASSERT_EQUAL_INT(score, user.score);
}

static void execute_sql(const char *sql)
{
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_exec(g_storage.db, sql, NULL, NULL, NULL));
}

static void test_match_creation_waits_for_storage(void)
{
    add_players();
    Challenge accepted = accept_challenge(101, 102);
    Challenge declined = accepted;
    declined.state = CHALLENGE_DECLINED;
    MatchStarted started;
    TEST_ASSERT_EQUAL_INT(ERR_INVALID_REQUEST,
                          match_create(&g_matches, &g_sessions, &g_storage, &declined, &started));
    execute_sql("CREATE TRIGGER reject_new_match BEFORE INSERT ON matches "
                "BEGIN SELECT RAISE(ABORT, 'insert failed'); END;");
    TEST_ASSERT_EQUAL_INT(ERR_STORAGE_ERROR,
                          match_create(&g_matches, &g_sessions, &g_storage, &accepted, &started));
    assert_session(101, SESSION_ONLINE_IDLE, 0);
    assert_session(102, SESSION_ONLINE_IDLE, 0);
    execute_sql("DROP TRIGGER reject_new_match;");

    TEST_ASSERT_EQUAL_INT(ERR_NONE, match_create(&g_matches, &g_sessions, &g_storage, &accepted, &started));
    TEST_ASSERT_TRUE(started.match_id > 0);
    TEST_ASSERT_EQUAL_STRING("alice", started.white.username);
    TEST_ASSERT_EQUAL_STRING("bob", started.black.username);
    TEST_ASSERT_EQUAL_UINT64(101, started.white.connection_id);
    TEST_ASSERT_EQUAL_UINT64(102, started.black.connection_id);
    TEST_ASSERT_EQUAL_STRING("rnbqkbnrpppppppp................................PPPPPPPPRNBQKBNR",
                             started.position.board);
    TEST_ASSERT_EQUAL_INT(0, started.position.ply);
    TEST_ASSERT_EQUAL_INT(CHESS_COLOR_WHITE, started.position.turn);
    TEST_ASSERT_FALSE(started.position.in_check);
    assert_session(101, SESSION_IN_MATCH, started.match_id);
    assert_session(102, SESSION_IN_MATCH, started.match_id);
    TEST_ASSERT_EQUAL_INT(ERR_BUSY, match_create(&g_matches, &g_sessions, &g_storage, &accepted, &started));
}

static void test_move_validation_and_isolation(void)
{
    add_players();
    add_player("carol", 103);
    add_player("david", 104);
    MatchStarted first = start_match(101, 102);
    MatchStarted second = start_match(103, 104);
    MatchUpdate update = { .match_id = -1 };
    TEST_ASSERT_EQUAL_INT(ERR_AUTH_REQUIRED, submit(first.match_id, 999, 0, "e2", "e4", &update));
    TEST_ASSERT_EQUAL_INT(ERR_NOT_FOUND, submit(999, 101, 0, "e2", "e4", &update));
    TEST_ASSERT_EQUAL_INT(ERR_FORBIDDEN, submit(first.match_id, 103, 0, "e2", "e4", &update));
    TEST_ASSERT_EQUAL_INT(ERR_NOT_YOUR_TURN, submit(first.match_id, 102, 0, "e7", "e5", &update));
    TEST_ASSERT_EQUAL_INT(ERR_STALE_STATE, submit(first.match_id, 101, 1, "e2", "e4", &update));
    TEST_ASSERT_EQUAL_INT(ERR_ILLEGAL_MOVE, submit(first.match_id, 101, 0, "e2", "e5", &update));
    TEST_ASSERT_EQUAL_INT64(-1, update.match_id);

    execute_sql("CREATE TRIGGER reject_move BEFORE INSERT ON moves "
                "BEGIN SELECT RAISE(ABORT, 'insert failed'); END;");
    TEST_ASSERT_EQUAL_INT(ERR_STORAGE_ERROR, submit(first.match_id, 101, 0, "e2", "e4", &update));
    TEST_ASSERT_EQUAL_INT64(-1, update.match_id);
    execute_sql("DROP TRIGGER reject_move;");
    TEST_ASSERT_EQUAL_INT(ERR_NONE, submit(first.match_id, 101, 0, "e2", "e4", &update));
    TEST_ASSERT_EQUAL_INT64(first.match_id, update.match_id);
    TEST_ASSERT_EQUAL_INT(1, update.position.ply);
    TEST_ASSERT_EQUAL_INT(1, update.move.ply);
    TEST_ASSERT_EQUAL_INT(CHESS_COLOR_BLACK, update.position.turn);
    TEST_ASSERT_EQUAL_CHAR('P', update.position.board[36]); /* e4 */
    TEST_ASSERT_EQUAL_CHAR('.', update.position.board[52]); /* e2 */
    TEST_ASSERT_EQUAL_UINT64(101, update.white_connection_id);
    TEST_ASSERT_EQUAL_UINT64(102, update.black_connection_id);
    TEST_ASSERT_NULL(update.result);
    TEST_ASSERT_EQUAL_INT(ERR_STALE_STATE, submit(first.match_id, 101, 0, "e2", "e4", &update));

    TEST_ASSERT_EQUAL_INT(ERR_NONE, submit(second.match_id, 103, 0, "d2", "d4", &update));
    TEST_ASSERT_EQUAL_INT64(second.match_id, update.match_id);
    TEST_ASSERT_EQUAL_CHAR('P', update.position.board[35]); /* d4 */
    TEST_ASSERT_EQUAL_CHAR('.', update.position.board[36]); /* e4 is still empty */
    TEST_ASSERT_EQUAL_INT(ERR_INVALID_REQUEST,
                          match_retry_finish(&g_matches, &g_sessions, &g_storage, first.match_id, &update));
}

static void test_resign_settles_once_and_releases_players(void)
{
    add_players();
    MatchStarted started = start_match(101, 102);
    MatchUpdate update;
    TEST_ASSERT_EQUAL_INT(ERR_NONE, submit(started.match_id, 101, 0, "e2", "e4", &update));
    TEST_ASSERT_EQUAL_INT(ERR_NONE, match_resign(&g_matches, &g_sessions, &g_storage,
                          101, started.match_id, &update));
    TEST_ASSERT_EQUAL_STRING("BLACK_WIN", update.result);
    TEST_ASSERT_EQUAL_STRING("RESIGN", update.reason);
    TEST_ASSERT_EQUAL_INT(0, update.move.ply);
    TEST_ASSERT_EQUAL_INT(1, update.position.ply);
    TEST_ASSERT_EQUAL_INT(-3, update.settlement.white_score_delta);
    TEST_ASSERT_EQUAL_INT(3, update.settlement.black_score_delta);
    assert_session(101, SESSION_ONLINE_IDLE, 0);
    assert_session(102, SESSION_ONLINE_IDLE, 0);

    TEST_ASSERT_EQUAL_INT(ERR_NOT_FOUND, match_resign(&g_matches, &g_sessions, &g_storage,
                          101, started.match_id, &update));
    assert_score(started.white.user_id, -3);
    assert_score(started.black.user_id, 3);
    MatchStarted next = start_match(102, 101);
    TEST_ASSERT_TRUE(next.match_id > started.match_id);
    TEST_ASSERT_EQUAL_INT64(started.black.user_id, next.white.user_id);
}

static void test_terminal_move_retries_without_early_events(void)
{
    add_players();
    MatchStarted started = start_match(101, 102);
    int64_t id = started.match_id;
    MatchUpdate update;
    TEST_ASSERT_EQUAL_INT(ERR_NONE, submit(id, 101, 0, "f2", "f3", &update));
    TEST_ASSERT_EQUAL_INT(ERR_NONE, submit(id, 102, 1, "e7", "e5", &update));
    TEST_ASSERT_EQUAL_INT(ERR_NONE, submit(id, 101, 2, "g2", "g4", &update));
    execute_sql("CREATE TRIGGER reject_score BEFORE UPDATE OF score ON users WHEN OLD.username = 'bob' "
                "BEGIN SELECT RAISE(ABORT, 'score failed'); END;");
    TEST_ASSERT_EQUAL_INT(ERR_STORAGE_ERROR, submit(id, 102, 3, "d8", "h4", &update));
    TEST_ASSERT_EQUAL_INT(3, update.position.ply);
    TEST_ASSERT_NULL(update.result);
    assert_score(started.white.user_id, 0);
    assert_score(started.black.user_id, 0);
    TEST_ASSERT_EQUAL_INT(ERR_BUSY, match_resign(&g_matches, &g_sessions, &g_storage, 101, id, &update));
    assert_session(101, SESSION_IN_MATCH, id);
    assert_session(102, SESSION_IN_MATCH, id);
    TEST_ASSERT_EQUAL_INT(ERR_BUSY, match_log_open(&g_log, &g_sessions, &g_storage, 101, id, 42));

    TEST_ASSERT_EQUAL_INT(ERR_STORAGE_ERROR,
                          match_on_disconnect(&g_matches, &g_sessions, &g_storage, 102, &update));
    session_remove_by_connection(&g_sessions, 102);
    execute_sql("DROP TRIGGER reject_score;");
    TEST_ASSERT_EQUAL_INT(ERR_NONE, match_retry_finish(&g_matches, &g_sessions, &g_storage, id, &update));
    TEST_ASSERT_EQUAL_STRING("BLACK_WIN", update.result);
    TEST_ASSERT_EQUAL_STRING("CHECKMATE", update.reason);
    TEST_ASSERT_EQUAL_INT(4, update.move.ply);
    TEST_ASSERT_TRUE(update.move.move_flags & CHESS_MOVE_FLAG_CHECK);
    TEST_ASSERT_TRUE(update.position.in_check);
    TEST_ASSERT_EQUAL_CHAR('q', update.position.board[39]); /* h4 */
    TEST_ASSERT_EQUAL_UINT64(101, update.white_connection_id);
    TEST_ASSERT_EQUAL_UINT64(0, update.black_connection_id);
    assert_session(101, SESSION_ONLINE_IDLE, 0);
    assert_score(started.white.user_id, -3);
    assert_score(started.black.user_id, 3);
    TEST_ASSERT_EQUAL_INT(ERR_NOT_FOUND, match_retry_finish(&g_matches, &g_sessions, &g_storage, id, &update));
}

static void test_disconnect_locks_result_across_reconnect(void)
{
    add_players();
    add_player("carol", 103);
    MatchStarted started = start_match(101, 102);
    MatchUpdate update;
    execute_sql("CREATE TRIGGER reject_result BEFORE UPDATE OF result ON matches "
                "BEGIN SELECT RAISE(ABORT, 'result failed'); END;");
    TEST_ASSERT_EQUAL_INT(ERR_STORAGE_ERROR,
                          match_on_disconnect(&g_matches, &g_sessions, &g_storage, 102, &update));
    session_remove_by_connection(&g_sessions, 102);
    login("bob", 202);
    Challenge accepted = accept_challenge(202, 103);
    MatchStarted next;
    TEST_ASSERT_EQUAL_INT(ERR_BUSY, match_create(&g_matches, &g_sessions, &g_storage, &accepted, &next));

    execute_sql("DROP TRIGGER reject_result;");
    TEST_ASSERT_EQUAL_INT(ERR_NONE, match_on_disconnect(&g_matches, &g_sessions, &g_storage, 101, &update));
    session_remove_by_connection(&g_sessions, 101);
    TEST_ASSERT_EQUAL_STRING("WHITE_WIN", update.result);
    TEST_ASSERT_EQUAL_STRING("DISCONNECT", update.reason);
    TEST_ASSERT_EQUAL_INT(0, update.move.ply);
    TEST_ASSERT_EQUAL_UINT64(0, update.white_connection_id);
    TEST_ASSERT_EQUAL_UINT64(0, update.black_connection_id);
    assert_score(started.white.user_id, 3);
    assert_score(started.black.user_id, -3);
    TEST_ASSERT_EQUAL_INT(ERR_NONE, match_on_disconnect(&g_matches, &g_sessions, &g_storage, 102, &update));
    TEST_ASSERT_EQUAL_INT64(0, update.match_id);
    next = start_match(202, 103);
    TEST_ASSERT_TRUE(next.match_id > started.match_id);

    TEST_ASSERT_EQUAL_INT(ERR_NONE, submit(next.match_id, 202, 0, "d2", "d4", &update));
    TEST_ASSERT_EQUAL_INT(ERR_NONE, match_on_disconnect(&g_matches, &g_sessions, &g_storage, 103, &update));
    session_remove_by_connection(&g_sessions, 103);
    TEST_ASSERT_EQUAL_STRING("WHITE_WIN", update.result);
    TEST_ASSERT_EQUAL_STRING("DISCONNECT", update.reason);
    TEST_ASSERT_EQUAL_UINT64(202, update.white_connection_id);
    TEST_ASSERT_EQUAL_UINT64(0, update.black_connection_id);
    TEST_ASSERT_EQUAL_INT(0, update.move.ply);
    TEST_ASSERT_EQUAL_INT(1, update.position.ply);
    assert_session(202, SESSION_ONLINE_IDLE, 0);
    assert_score(next.white.user_id, 0);
    assert_score(next.black.user_id, -3);
}

static void test_engine_draw_keeps_scores(void)
{
    add_players();
    MatchStarted started = start_match(101, 102);
    static const char *const moves[][2] = {
        { "g1", "f3" }, { "g8", "f6" }, { "f3", "g1" }, { "f6", "g8" }
    };
    MatchUpdate update;
    for (int ply = 0; ply < 8; ++ply) {
        uint64_t conn = ply % 2 == 0 ? 101 : 102;
        TEST_ASSERT_EQUAL_INT(ERR_NONE, submit(started.match_id, conn, ply,
                              moves[ply % 4][0], moves[ply % 4][1], &update));
    }
    TEST_ASSERT_EQUAL_STRING("DRAW", update.result);
    TEST_ASSERT_EQUAL_STRING("REPETITION", update.reason);
    TEST_ASSERT_EQUAL_INT(8, update.move.ply);
    TEST_ASSERT_EQUAL_INT(0, update.settlement.white_score_delta);
    TEST_ASSERT_EQUAL_INT(0, update.settlement.black_score_delta);
    assert_session(101, SESSION_ONLINE_IDLE, 0);
    assert_session(102, SESSION_ONLINE_IDLE, 0);
}

static int64_t json_int(const char *json, const char *field)
{
    int64_t value;
    TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_json_get_int(json, field, &value));
    return value;
}

static void read_log_frame(char json[PROTOCOL_MAX_PAYLOAD_SIZE + 1U], ProtocolMsgType expected_type,
                            int64_t expected_request, int64_t match_id)
{
    uint8_t frame[PROTOCOL_MAX_FRAME_SIZE];
    size_t frame_len = 0U;
    TEST_ASSERT_EQUAL_INT(PROTO_OK, match_log_frame(&g_log, frame, sizeof(frame), &frame_len));
    TEST_ASSERT_TRUE(frame_len > PROTOCOL_FRAME_HEADER_SIZE);
    size_t json_len = protocol_read_be32(frame);
    TEST_ASSERT_EQUAL_SIZE_T(frame_len - PROTOCOL_FRAME_HEADER_SIZE, json_len);
    memcpy(json, frame + PROTOCOL_FRAME_HEADER_SIZE, json_len);
    json[json_len] = '\0';
    ProtocolMsgType type;
    int64_t request;
    TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_parse_header(json, json_len, &type, &request));
    TEST_ASSERT_EQUAL_INT(expected_type, type);
    TEST_ASSERT_EQUAL_INT64(expected_request, request);
    TEST_ASSERT_EQUAL_INT64(match_id, json_int(json, "match_id"));
}

static void test_log_frames_are_retryable_and_preserve_utf8(void)
{
    add_players();
    add_player("carol", 103);
    MatchStarted started = start_match(101, 102);
    int64_t id = started.match_id;
    TEST_ASSERT_EQUAL_INT(ERR_AUTH_REQUIRED, match_log_open(&g_log, &g_sessions, &g_storage, 999, id, 1));
    TEST_ASSERT_EQUAL_INT(ERR_FORBIDDEN, match_log_open(&g_log, &g_sessions, &g_storage, 103, id, 1));
    TEST_ASSERT_EQUAL_INT(ERR_NOT_FOUND, match_log_open(&g_log, &g_sessions, &g_storage, 101, 999, 1));

    /* Put a multibyte character across the nominal chunk boundary in a legacy username. */
    char name[MATCH_LOG_CHUNK_BYTES + 8U];
    char header[64];
    int prefix = snprintf(header, sizeof(header), "Match: %lld\nWhite: ", (long long)id);
    TEST_ASSERT_TRUE(prefix > 0);
    size_t first_chunk = MATCH_LOG_CHUNK_BYTES - 1U;
    size_t padding = first_chunk - (size_t)prefix;
    memset(name, 'a', padding);
    memcpy(name + padding, "♞\"\\", sizeof("♞\"\\"));
    sqlite3_stmt *stmt = NULL;
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_prepare_v2(g_storage.db, "UPDATE users SET username = ? "
                          "WHERE user_id = ?;", -1, &stmt, NULL));
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC));
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_bind_int64(stmt, 2, started.white.user_id));
    TEST_ASSERT_EQUAL_INT(SQLITE_DONE, sqlite3_step(stmt));
    sqlite3_finalize(stmt);
    MatchUpdate update;
    TEST_ASSERT_EQUAL_INT(ERR_NONE, match_resign(&g_matches, &g_sessions, &g_storage, 102, id, &update));
    size_t expected_len;
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_export_log(&g_storage, id, started.white.user_id,
                          &g_expected_log, &expected_len));

    TEST_ASSERT_EQUAL_INT(ERR_NONE, match_log_open(&g_log, &g_sessions, &g_storage, 101, id, 42));
    TEST_ASSERT_EQUAL_INT(ERR_BUSY, match_log_open(&g_log, &g_sessions, &g_storage, 101, id, 43));
    char json[PROTOCOL_MAX_PAYLOAD_SIZE + 1U];
    read_log_frame(json, MSG_LOG_BEGIN, 42, id);
    TEST_ASSERT_EQUAL_SIZE_T(expected_len, json_int(json, "total_bytes"));
    TEST_ASSERT_EQUAL_INT(2, json_int(json, "chunk_count"));
    char filename[64], expected_filename[64];
    snprintf(expected_filename, sizeof(expected_filename), "match_%lld.txt", (long long)id);
    TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_json_get_string(json, "filename", filename, sizeof(filename)));
    TEST_ASSERT_EQUAL_STRING(expected_filename, filename);
    match_log_advance(&g_log);

    uint8_t tiny[4];
    size_t frame_len = 123U;
    TEST_ASSERT_EQUAL_INT(PROTO_ERR_BUFFER_OVERFLOW, match_log_frame(&g_log, tiny, sizeof(tiny), &frame_len));
    TEST_ASSERT_EQUAL_SIZE_T(0U, frame_len);
    char data[MATCH_LOG_CHUNK_BYTES + 1U];
    read_log_frame(json, MSG_LOG_CHUNK, 42, id);
    TEST_ASSERT_EQUAL_INT(0, json_int(json, "seq"));
    TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_json_get_string(json, "data", data, sizeof(data)));
    TEST_ASSERT_EQUAL_SIZE_T(first_chunk, strlen(data));
    TEST_ASSERT_EQUAL_MEMORY(g_expected_log, data, first_chunk);
    read_log_frame(json, MSG_LOG_CHUNK, 42, id);
    TEST_ASSERT_EQUAL_INT(0, json_int(json, "seq"));
    match_log_advance(&g_log);

    read_log_frame(json, MSG_LOG_CHUNK, 42, id);
    TEST_ASSERT_EQUAL_INT(1, json_int(json, "seq"));
    TEST_ASSERT_EQUAL_INT(PROTO_OK, protocol_json_get_string(json, "data", data, sizeof(data)));
    TEST_ASSERT_EQUAL_STRING(g_expected_log + first_chunk, data);
    match_log_advance(&g_log);
    read_log_frame(json, MSG_LOG_END, 42, id);
    TEST_ASSERT_EQUAL_SIZE_T(expected_len, json_int(json, "total_bytes"));
    TEST_ASSERT_EQUAL_INT(2, json_int(json, "chunk_count"));
    match_log_advance(&g_log);
    TEST_ASSERT_EQUAL_INT(PROTO_OK, match_log_frame(&g_log, tiny, sizeof(tiny), &frame_len));
    TEST_ASSERT_EQUAL_SIZE_T(0U, frame_len);

    TEST_ASSERT_EQUAL_INT(ERR_NONE, match_log_open(&g_log, &g_sessions, &g_storage, 102, id, 0));
    read_log_frame(json, MSG_LOG_BEGIN, 0, id);
    match_log_close(&g_log);
    TEST_ASSERT_EQUAL_INT(ERR_NONE, match_log_open(&g_log, &g_sessions, &g_storage, 102, id, -1));
    read_log_frame(json, MSG_LOG_BEGIN, -1, id);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_match_creation_waits_for_storage);
    RUN_TEST(test_move_validation_and_isolation);
    RUN_TEST(test_resign_settles_once_and_releases_players);
    RUN_TEST(test_terminal_move_retries_without_early_events);
    RUN_TEST(test_disconnect_locks_result_across_reconnect);
    RUN_TEST(test_engine_draw_keeps_scores);
    RUN_TEST(test_log_frames_are_retryable_and_preserve_utf8);
    return UNITY_END();
}
