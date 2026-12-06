#include "unity.h"
#include "server/storage.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static Storage g_st;
static Storage g_reopened;
static char g_db_path[] = "/tmp/online-chess-storage-XXXXXX";
static int g_db_created;

void setUp(void)
{
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_init(&g_st, ":memory:"));
}

void tearDown(void)
{
    storage_close(&g_st);
    storage_close(&g_reopened);
    if (g_db_created) {
        unlink(g_db_path);
        g_db_created = 0;
    }
}

static int table_exists(Storage *st, const char *table_name)
{
    static const char *SQL =
        "SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ?;";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return 0;
    }
    sqlite3_bind_text(stmt, 1, table_name, -1, SQLITE_TRANSIENT);
    int found = (sqlite3_step(stmt) == SQLITE_ROW) ? 1 : 0;
    sqlite3_finalize(stmt);
    return found;
}

static void test_init_and_close_lifecycle(void)
{
    Storage local_st;
    memset(&local_st, 0, sizeof(local_st));

    /* Invalid arguments */
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG, storage_init(NULL, ":memory:"));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG, storage_init(&local_st, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG, storage_init(&local_st, ""));

    /* Invalid path should fail cleanly */
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_DB,
                          storage_init(&local_st, "/nonexistent_dir_it4062/chess.db"));
    TEST_ASSERT_NULL(local_st.db);

    /* Verify schema tables created by setUp() */
    TEST_ASSERT_NOT_NULL(g_st.db);
    TEST_ASSERT_TRUE(table_exists(&g_st, "users"));
    TEST_ASSERT_TRUE(table_exists(&g_st, "matches"));
    TEST_ASSERT_TRUE(table_exists(&g_st, "moves"));

    /* Safe repeated / NULL close */
    storage_close(NULL);
    storage_close(&local_st);

    /* UTC timestamp helper */
    storage_format_utc_now(NULL);
    char ts[STORAGE_TIMESTAMP_BUF_SIZE];
    storage_format_utc_now(ts);
    TEST_ASSERT_EQUAL_SIZE_T(20U, strlen(ts));
    TEST_ASSERT_EQUAL_CHAR('T', ts[10]);
    TEST_ASSERT_EQUAL_CHAR('Z', ts[19]);
}

static void test_create_and_find_users(void)
{
    Storage uninit = { NULL };
    int64_t id1 = 0;
    int64_t id2 = 0;

    /* Invalid args on create */
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_create_user(NULL, "alice", "hash1", &id1));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_create_user(&uninit, "alice", "hash1", &id1));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_create_user(&g_st, NULL, "hash1", &id1));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_create_user(&g_st, "", "hash1", &id1));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_create_user(&g_st, "alice", NULL, &id1));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_create_user(&g_st, "alice", "", &id1));

    /* Create two distinct users */
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_create_user(&g_st, "alice", "salt1$hash1", &id1));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_create_user(&g_st, "bob", "salt2$hash2", &id2));
    TEST_ASSERT_TRUE(id1 > 0);
    TEST_ASSERT_TRUE(id2 > id1);

    /* Create without out_user_id pointer */
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_create_user(&g_st, "carol", "salt3$hash3", NULL));

    /* Duplicate username must fail with STORAGE_ERR_DUPLICATE */
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_DUPLICATE,
                          storage_create_user(&g_st, "alice", "other_hash", &id1));

    /* Find by username */
    StorageUser user;
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_find_user_by_username(&g_st, "alice", &user));
    TEST_ASSERT_EQUAL_INT64(id1, user.user_id);
    TEST_ASSERT_EQUAL_STRING("alice", user.username);
    TEST_ASSERT_EQUAL_STRING("salt1$hash1", user.password_hash);
    TEST_ASSERT_EQUAL_INT(0, user.score);
    TEST_ASSERT_TRUE(strlen(user.created_at) == 20U);

    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_NOT_FOUND,
                          storage_find_user_by_username(&g_st, "unknown", &user));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_find_user_by_username(NULL, "alice", &user));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_find_user_by_username(&uninit, "alice", &user));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_find_user_by_username(&g_st, "", &user));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_find_user_by_username(&g_st, "alice", NULL));

    /* Find by user_id */
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_find_user_by_id(&g_st, id2, &user));
    TEST_ASSERT_EQUAL_INT64(id2, user.user_id);
    TEST_ASSERT_EQUAL_STRING("bob", user.username);
    TEST_ASSERT_EQUAL_STRING("salt2$hash2", user.password_hash);

    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_NOT_FOUND,
                          storage_find_user_by_id(&g_st, 9999, &user));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_find_user_by_id(NULL, id2, &user));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_find_user_by_id(&uninit, id2, &user));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_find_user_by_id(&g_st, 0, &user));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_find_user_by_id(&g_st, id2, NULL));
}

static void test_score_updates_including_negative(void)
{
    Storage uninit = { NULL };
    int64_t uid = 0;
    int new_score = 0;

    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_create_user(&g_st, "player1", "hash", &uid));

    /* Error cases */
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_update_user_score(NULL, uid, 3, &new_score));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_update_user_score(&uninit, uid, 3, &new_score));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_update_user_score(&g_st, 0, 3, &new_score));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_NOT_FOUND,
                          storage_update_user_score(&g_st, 9999, 3, &new_score));

    /* Win (+3), Draw (0), Loss (-3), Second Loss (-3 -> negative score allowed per P-01) */
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_update_user_score(&g_st, uid, 3, &new_score));
    TEST_ASSERT_EQUAL_INT(3, new_score);

    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_update_user_score(&g_st, uid, 0, &new_score));
    TEST_ASSERT_EQUAL_INT(3, new_score);

    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_update_user_score(&g_st, uid, -3, NULL));

    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_update_user_score(&g_st, uid, -3, &new_score));
    TEST_ASSERT_EQUAL_INT(-3, new_score);
}

static void test_ranking_order_and_tie_breaking_p01(void)
{
    Storage uninit = { NULL };
    int64_t u1 = 0, u2 = 0, u3 = 0, u4 = 0, u5 = 0;

    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_create_user(&g_st, "u1", "h", &u1));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_create_user(&g_st, "u2", "h", &u2));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_create_user(&g_st, "u3", "h", &u3));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_create_user(&g_st, "u4", "h", &u4));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_create_user(&g_st, "u5", "h", &u5));

    /* Scores: u2=+6, u5=+6, u1=0, u3=0, u4=-3
     * Expected P-01 order (score DESC, user_id ASC): u2(#1), u5(#2), u1(#3), u3(#4), u4(#5)
     */
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_update_user_score(&g_st, u2, 6, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_update_user_score(&g_st, u5, 6, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_update_user_score(&g_st, u4, -3, NULL));

    StorageRankedUser list[10];
    size_t count = 0;
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_get_ranking(&g_st, list, 10, &count));
    TEST_ASSERT_EQUAL_SIZE_T(5U, count);

    TEST_ASSERT_EQUAL_INT(1, list[0].rank);
    TEST_ASSERT_EQUAL_INT64(u2, list[0].user_id);
    TEST_ASSERT_EQUAL_STRING("u2", list[0].username);
    TEST_ASSERT_EQUAL_INT(6, list[0].score);

    TEST_ASSERT_EQUAL_INT(2, list[1].rank);
    TEST_ASSERT_EQUAL_INT64(u5, list[1].user_id);
    TEST_ASSERT_EQUAL_INT(6, list[1].score);

    TEST_ASSERT_EQUAL_INT(3, list[2].rank);
    TEST_ASSERT_EQUAL_INT64(u1, list[2].user_id);
    TEST_ASSERT_EQUAL_INT(0, list[2].score);

    TEST_ASSERT_EQUAL_INT(4, list[3].rank);
    TEST_ASSERT_EQUAL_INT64(u3, list[3].user_id);
    TEST_ASSERT_EQUAL_INT(0, list[3].score);

    TEST_ASSERT_EQUAL_INT(5, list[4].rank);
    TEST_ASSERT_EQUAL_INT64(u4, list[4].user_id);
    TEST_ASSERT_EQUAL_INT(-3, list[4].score);

    /* Limit truncation and zero-limit */
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_get_ranking(&g_st, list, 2, &count));
    TEST_ASSERT_EQUAL_SIZE_T(2U, count);
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_get_ranking(&g_st, NULL, 0, &count));
    TEST_ASSERT_EQUAL_SIZE_T(0U, count);

    /* Individual user rank queries */
    int rank = 0;
    int score = 0;
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_get_user_rank(&g_st, u2, &rank, &score));
    TEST_ASSERT_EQUAL_INT(1, rank);
    TEST_ASSERT_EQUAL_INT(6, score);

    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_get_user_rank(&g_st, u5, &rank, NULL));
    TEST_ASSERT_EQUAL_INT(2, rank);

    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_get_user_rank(&g_st, u1, &rank, &score));
    TEST_ASSERT_EQUAL_INT(3, rank);
    TEST_ASSERT_EQUAL_INT(0, score);

    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_get_user_rank(&g_st, u3, &rank, &score));
    TEST_ASSERT_EQUAL_INT(4, rank);

    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_get_user_rank(&g_st, u4, &rank, &score));
    TEST_ASSERT_EQUAL_INT(5, rank);
    TEST_ASSERT_EQUAL_INT(-3, score);

    /* Error cases */
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_NOT_FOUND,
                          storage_get_user_rank(&g_st, 9999, &rank, &score));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_get_user_rank(NULL, u1, &rank, &score));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_get_user_rank(&uninit, u1, &rank, &score));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_get_user_rank(&g_st, 0, &rank, &score));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_get_user_rank(&g_st, u1, NULL, &score));

    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_get_ranking(NULL, list, 5, &count));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_get_ranking(&uninit, list, 5, &count));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_get_ranking(&g_st, list, 5, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_get_ranking(&g_st, NULL, 5, &count));
}

static void test_sql_injection_resistance(void)
{
    int64_t uid = 0;
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_create_user(&g_st, "alice", "secret_hash", &uid));

    StorageUser found;
    /* Classic SQL injection payload must be treated strictly as literal text */
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_NOT_FOUND,
                          storage_find_user_by_username(&g_st, "alice' OR '1'='1", &found));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_NOT_FOUND,
                          storage_find_user_by_username(&g_st, "'; DROP TABLE users; --", &found));

    /* Verify users table is intact and alice still exists */
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_find_user_by_username(&g_st, "alice", &found));
    TEST_ASSERT_EQUAL_INT64(uid, found.user_id);
}

static void test_db_error_handling_when_table_dropped(void)
{
    /* Drop users table to exercise sqlite3_prepare_v2 error branches cleanly */
    TEST_ASSERT_EQUAL_INT(SQLITE_OK,
                          sqlite3_exec(g_st.db, "DROP TABLE moves; DROP TABLE matches; DROP TABLE users;",
                                       NULL, NULL, NULL));

    int64_t uid = 0;
    StorageUser user;
    int score = 0;
    int rank = 0;
    StorageRankedUser list[4];
    size_t count = 0;

    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_DB,
                          storage_create_user(&g_st, "alice", "hash", &uid));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_DB,
                          storage_find_user_by_username(&g_st, "alice", &user));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_DB,
                          storage_find_user_by_id(&g_st, 1, &user));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_DB,
                          storage_update_user_score(&g_st, 1, 3, &score));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_DB,
                          storage_get_user_rank(&g_st, 1, &rank, &score));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_DB,
                          storage_get_ranking(&g_st, list, 4, &count));
}

static int64_t create_test_match(int64_t *white_id, int64_t *black_id)
{
    int64_t match_id = 0;
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_create_user(&g_st, "Trắng", "hash1", white_id));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_create_user(&g_st, "bob", "hash2", black_id));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_create_match(&g_st, *white_id, *black_id,
                                               "192.0.2.10", "2001:db8::20", &match_id));
    TEST_ASSERT_TRUE(match_id > 0);
    return match_id;
}

static StorageMove stored_move(int ply, const char *from, const char *to, char promotion, uint32_t flags)
{
    StorageMove move = { .ply = ply, .move_flags = flags };
    TEST_ASSERT_TRUE(chess_square_from_str(from, &move.move.from_sq));
    TEST_ASSERT_TRUE(chess_square_from_str(to, &move.move.to_sq));
    move.move.promotion = promotion;
    return move;
}

static void assert_player_score(Storage *st, int64_t user_id, int expected)
{
    StorageUser user;
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_find_user_by_id(st, user_id, &user));
    TEST_ASSERT_EQUAL_INT(expected, user.score);
}

static void test_create_match_and_append_moves(void)
{
    int64_t white_id, black_id;
    int64_t match_id = create_test_match(&white_id, &black_id);
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_create_match(&g_st, white_id, white_id, "127.0.0.1", "::1", NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_create_match(&g_st, white_id, black_id, "", "::1", NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_NOT_FOUND,
                          storage_create_match(&g_st, white_id, 9999, "127.0.0.1", "::1", NULL));

    StorageMove first = stored_move(1, "e2", "e4", '\0', CHESS_MOVE_FLAG_NONE);
    StorageMove second = stored_move(2, "e7", "e5", '\0', CHESS_MOVE_FLAG_NONE);
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_NOT_FOUND, storage_append_move(&g_st, 9999, &first));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG, storage_append_move(&g_st, match_id, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_PLY, storage_append_move(&g_st, match_id, &second));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_append_move(&g_st, match_id, &first));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_PLY, storage_append_move(&g_st, match_id, &first));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_append_move(&g_st, match_id, &second));
}

static void test_finalize_atomically_and_rollback_on_score_error(void)
{
    int64_t white_id, black_id;
    int64_t match_id = create_test_match(&white_id, &black_id);
    StorageMove first = stored_move(1, "f2", "f3", '\0', CHESS_MOVE_FLAG_NONE);
    StorageMove second = stored_move(2, "e7", "e5", '\0', CHESS_MOVE_FLAG_NONE);
    StorageMove third = stored_move(3, "g2", "g4", '\0', CHESS_MOVE_FLAG_NONE);
    StorageMove last = stored_move(4, "d8", "h4", '\0', CHESS_MOVE_FLAG_CHECK);
    StorageSettlement result = { .white_score = 42 };

    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_append_move(&g_st, match_id, &first));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_PLY,
                          storage_finalize_match(&g_st, match_id, "BLACK_WIN", "CHECKMATE", &last, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_append_move(&g_st, match_id, &second));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_append_move(&g_st, match_id, &third));

    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_exec(g_st.db,
        "CREATE TRIGGER fail_black_score BEFORE UPDATE OF score ON users "
        "WHEN OLD.username = 'bob' BEGIN SELECT RAISE(ABORT, 'test score write failure'); END;",
        NULL, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_DB,
                          storage_finalize_match(&g_st, match_id, "BLACK_WIN", "CHECKMATE", &last, &result));
    TEST_ASSERT_EQUAL_INT(42, result.white_score);
    TEST_ASSERT_TRUE(sqlite3_get_autocommit(g_st.db));
    assert_player_score(&g_st, white_id, 0);
    assert_player_score(&g_st, black_id, 0);

    char *log = NULL;
    size_t log_len = 0;
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_MATCH_ACTIVE,
                          storage_export_log(&g_st, match_id, white_id, &log, &log_len));

    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_exec(g_st.db, "DROP TRIGGER fail_black_score;",
                                                 NULL, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_finalize_match(&g_st, match_id, "BLACK_WIN", "CHECKMATE", &last, &result));
    TEST_ASSERT_EQUAL_INT(-3, result.white_score_delta);
    TEST_ASSERT_EQUAL_INT(3, result.black_score_delta);
    TEST_ASSERT_EQUAL_INT(-3, result.white_score);
    TEST_ASSERT_EQUAL_INT(3, result.black_score);
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_MATCH_FINISHED,
                          storage_finalize_match(&g_st, match_id, "WHITE_WIN", "RESIGN", NULL, NULL));
    last.ply++;
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_MATCH_FINISHED, storage_append_move(&g_st, match_id, &last));
    assert_player_score(&g_st, white_id, -3);
    assert_player_score(&g_st, black_id, 3);
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_export_log(&g_st, match_id, black_id, &log, &log_len));
    TEST_ASSERT_NOT_NULL(strstr(log, "Moves:\n1. f2f3\n2. e7e5\n3. g2g4\n4. d8h4\n"));
    sqlite3_free(log);
}

static void test_finalize_resignation_draw_and_aborted(void)
{
    int64_t white_id, black_id;
    int64_t match_id = create_test_match(&white_id, &black_id);
    StorageSettlement result;
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_finalize_match(&g_st, match_id, "DRAW", "RESIGN", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_INVALID_ARG,
                          storage_finalize_match(&g_st, match_id, "ONGOING", "CHECKMATE", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_NOT_FOUND,
                          storage_finalize_match(&g_st, 9999, "WHITE_WIN", "RESIGN", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_finalize_match(&g_st, match_id, "WHITE_WIN", "RESIGN", NULL, &result));
    TEST_ASSERT_EQUAL_INT(3, result.white_score_delta);
    TEST_ASSERT_EQUAL_INT(-3, result.black_score_delta);

    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_create_match(&g_st, white_id, black_id, "::1", "::1", &match_id));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_finalize_match(&g_st, match_id, "DRAW", "STALEMATE", NULL, &result));
    TEST_ASSERT_EQUAL_INT(0, result.white_score_delta);
    TEST_ASSERT_EQUAL_INT(0, result.black_score_delta);
    TEST_ASSERT_EQUAL_INT(3, result.white_score);
    TEST_ASSERT_EQUAL_INT(-3, result.black_score);

    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_create_match(&g_st, white_id, black_id, "::1", "::1", &match_id));
    StorageMove first = stored_move(1, "e2", "e4", '\0', CHESS_MOVE_FLAG_NONE);
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_append_move(&g_st, match_id, &first));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_finalize_match(&g_st, match_id, "ABORTED", "SERVER_RESTART", NULL, &result));
    TEST_ASSERT_EQUAL_INT(0, result.white_score_delta);
    TEST_ASSERT_EQUAL_INT(0, result.black_score_delta);
    assert_player_score(&g_st, white_id, 3);
    assert_player_score(&g_st, black_id, -3);
    char *log = NULL;
    size_t log_len = 0;
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_export_log(&g_st, match_id, black_id, &log, &log_len));
    TEST_ASSERT_NOT_NULL(strstr(log, "Result: ABORTED\nReason: SERVER_RESTART\n"));
    TEST_ASSERT_NOT_NULL(strstr(log, "server restart was detected"));
    TEST_ASSERT_NOT_NULL(strstr(log, "Moves:\n1. e2e4\n"));
    sqlite3_free(log);
}

static void test_log_export_and_persistence_after_reopen(void)
{
    int fd = mkstemp(g_db_path);
    TEST_ASSERT_TRUE(fd >= 0);
    g_db_created = 1;
    close(fd);
    storage_close(&g_st);
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_init(&g_st, g_db_path));

    int64_t white_id, black_id, outsider_id;
    int64_t match_id = create_test_match(&white_id, &black_id);
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_create_user(&g_st, "outsider", "hash", &outsider_id));
    char *log = NULL;
    size_t log_len = 0;
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_FORBIDDEN,
                          storage_export_log(&g_st, match_id, outsider_id, &log, &log_len));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_NOT_FOUND,
                          storage_export_log(&g_st, 9999, white_id, &log, &log_len));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_MATCH_ACTIVE,
                          storage_export_log(&g_st, match_id, black_id, &log, &log_len));
    TEST_ASSERT_NULL(log);
    TEST_ASSERT_EQUAL_SIZE_T(0U, log_len);

    StorageMove promoted = stored_move(1, "e7", "e8", 'q', CHESS_MOVE_FLAG_PROMOTION | CHESS_MOVE_FLAG_CHECK);
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_init(&g_reopened, g_db_path));
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_busy_timeout(g_st.db, 0));
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_exec(g_reopened.db, "BEGIN IMMEDIATE;", NULL, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_DB,
                          storage_finalize_match(&g_st, match_id, "WHITE_WIN", "CHECKMATE", &promoted, NULL));
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_exec(g_reopened.db, "ROLLBACK;", NULL, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_finalize_match(&g_st, match_id, "WHITE_WIN", "CHECKMATE", &promoted, NULL));
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_MATCH_FINISHED,
                          storage_finalize_match(&g_reopened, match_id, "WHITE_WIN", "CHECKMATE", &promoted, NULL));

    storage_close(&g_st);
    storage_close(&g_reopened);
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_init(&g_reopened, g_db_path));
    assert_player_score(&g_reopened, white_id, 3);
    assert_player_score(&g_reopened, black_id, -3);
    TEST_ASSERT_EQUAL_INT(STORAGE_ERR_FORBIDDEN,
                          storage_export_log(&g_reopened, match_id, outsider_id, &log, &log_len));
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_export_log(&g_reopened, match_id, white_id, &log, &log_len));
    TEST_ASSERT_NOT_NULL(log);
    TEST_ASSERT_EQUAL_SIZE_T(strlen(log), log_len);
    TEST_ASSERT_NOT_NULL(strstr(log, "Match: 1\n"));
    TEST_ASSERT_NOT_NULL(strstr(log, "White: Trắng (user_id=1, IP=192.0.2.10)"));
    TEST_ASSERT_NOT_NULL(strstr(log, "Black: bob (user_id=2, IP=2001:db8::20)"));
    const char *started = strstr(log, "Started at: ");
    const char *ended = strstr(log, "Ended at: ");
    TEST_ASSERT_NOT_NULL(started);
    TEST_ASSERT_NOT_NULL(ended);
    TEST_ASSERT_EQUAL_CHAR('Z', started[strlen("Started at: ") + 19]);
    TEST_ASSERT_EQUAL_CHAR('Z', ended[strlen("Ended at: ") + 19]);
    TEST_ASSERT_NOT_NULL(strstr(log, "Result: WHITE_WIN\nReason: CHECKMATE\n"));
    TEST_ASSERT_NOT_NULL(strstr(log, "Score changes: White +3, Black -3\nMoves:\n1. e7e8q\n"));

    char *black_log = NULL;
    size_t black_log_len = 0;
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_export_log(&g_reopened, match_id, black_id, &black_log, &black_log_len));
    TEST_ASSERT_EQUAL_SIZE_T(log_len, black_log_len);
    TEST_ASSERT_EQUAL_STRING(log, black_log);
    sqlite3_free(black_log);
    sqlite3_free(log);

    sqlite3_stmt *stmt = NULL;
    TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_prepare_v2(g_reopened.db,
        "SELECT v.move_flags, v.played_at, m.ended_at FROM moves v JOIN matches m USING (match_id);",
        -1, &stmt, NULL));
    TEST_ASSERT_EQUAL_INT(SQLITE_ROW, sqlite3_step(stmt));
    TEST_ASSERT_EQUAL_INT(promoted.move_flags, sqlite3_column_int(stmt, 0));
    TEST_ASSERT_EQUAL_STRING((const char *)sqlite3_column_text(stmt, 2),
                             (const char *)sqlite3_column_text(stmt, 1));
    TEST_ASSERT_EQUAL_INT(SQLITE_DONE, sqlite3_step(stmt));
    sqlite3_finalize(stmt);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_init_and_close_lifecycle);
    RUN_TEST(test_create_and_find_users);
    RUN_TEST(test_score_updates_including_negative);
    RUN_TEST(test_ranking_order_and_tie_breaking_p01);
    RUN_TEST(test_sql_injection_resistance);
    RUN_TEST(test_db_error_handling_when_table_dropped);
    RUN_TEST(test_create_match_and_append_moves);
    RUN_TEST(test_finalize_atomically_and_rollback_on_score_error);
    RUN_TEST(test_finalize_resignation_draw_and_aborted);
    RUN_TEST(test_log_export_and_persistence_after_reopen);
    return UNITY_END();
}
