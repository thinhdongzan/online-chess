#include "unity.h"
#include "server/storage.h"

#include <string.h>

static Storage g_st;

void setUp(void)
{
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_init(&g_st, ":memory:"));
}

void tearDown(void)
{
    storage_close(&g_st);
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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_init_and_close_lifecycle);
    RUN_TEST(test_create_and_find_users);
    RUN_TEST(test_score_updates_including_negative);
    RUN_TEST(test_ranking_order_and_tie_breaking_p01);
    RUN_TEST(test_sql_injection_resistance);
    RUN_TEST(test_db_error_handling_when_table_dropped);
    return UNITY_END();
}
