#include "unity.h"
#include "server/lobby.h"

#include <stdio.h>
#include <string.h>

static Storage g_st;
static SessionManager g_sessions;
static LobbyManager g_lobby;

void setUp(void)
{
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_init(&g_st, ":memory:"));
    session_manager_init(&g_sessions);
    lobby_manager_init(&g_lobby);
}

void tearDown(void)
{
    storage_close(&g_st);
}

static int64_t register_and_login(const char *username, uint64_t conn_id, int score_delta)
{
    int64_t uid = 0;
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, account_register(&g_st, username, "password123", &uid));
    if (score_delta != 0) {
        TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_update_user_score(&g_st, uid, score_delta, NULL));
    }
    if (conn_id != 0ULL) {
        Session *s = NULL;
        TEST_ASSERT_EQUAL_INT(ACCOUNT_OK,
                              session_login(&g_sessions, &g_st, conn_id, "127.0.0.1",
                                            username, "password123", &s));
    }
    return uid;
}

static void test_list_ready_filtering_and_pagination(void)
{
    lobby_manager_init(NULL);
    TEST_ASSERT_EQUAL_SIZE_T(0U, lobby_pending_count(NULL));
    TEST_ASSERT_NULL(lobby_find_challenge(NULL, 1));
    TEST_ASSERT_NULL(lobby_find_challenge(&g_lobby, 0));

    int64_t u1 = register_and_login("user_1", 101, 9);
    int64_t u2 = register_and_login("user_2", 102, 6);
    int64_t u3 = register_and_login("user_3", 103, 3);
    int64_t u4 = register_and_login("user_4", 0,   12); /* offline -> excluded */
    (void)u4;

    /* Put u2 in an active match -> excluded from ready list */
    Session *s2 = session_find_by_user_id(&g_sessions, u2);
    TEST_ASSERT_NOT_NULL(s2);
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, session_set_state(s2, SESSION_IN_MATCH, 55));

    LobbyReadyPlayer page[10];
    size_t count = 0;
    int has_more = 0;
    int64_t next_cursor = 0;

    /* Invalid / unauthenticated requests */
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_INVALID_ARG,
                          lobby_list_ready(NULL, &g_st, 101, 0, 10, page, &count, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_AUTH_REQUIRED,
                          lobby_list_ready(&g_sessions, &g_st, 999, 0, 10, page, &count, NULL, NULL));

    /* Full list: only u1 and u3 are ONLINE_IDLE, ordered by user_id ASC */
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_list_ready(&g_sessions, &g_st, 101, 0, 0,
                                           page, &count, &has_more, &next_cursor));
    TEST_ASSERT_EQUAL_SIZE_T(2U, count);
    TEST_ASSERT_EQUAL_INT(0, has_more);
    TEST_ASSERT_EQUAL_INT64(0, next_cursor);
    TEST_ASSERT_EQUAL_INT64(u1, page[0].user_id);
    TEST_ASSERT_EQUAL_INT(2, page[0].rank); /* u4 has 12 pts (rank 1), u1 has 9 pts (rank 2) */
    TEST_ASSERT_EQUAL_INT(0, page[0].has_pending_challenge);
    TEST_ASSERT_EQUAL_INT64(u3, page[1].user_id);
    TEST_ASSERT_EQUAL_INT(4, page[1].rank);

    /* Pagination with limit = 1 */
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_list_ready(&g_sessions, &g_st, 101, 0, 1,
                                           page, &count, &has_more, &next_cursor));
    TEST_ASSERT_EQUAL_SIZE_T(1U, count);
    TEST_ASSERT_EQUAL_INT(1, has_more);
    TEST_ASSERT_EQUAL_INT64(u1, next_cursor);

    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_list_ready(&g_sessions, &g_st, 101, next_cursor, 1,
                                           page, &count, &has_more, &next_cursor));
    TEST_ASSERT_EQUAL_SIZE_T(1U, count);
    TEST_ASSERT_EQUAL_INT(0, has_more);
    TEST_ASSERT_EQUAL_INT64(u3, page[0].user_id);
}

static void test_rank_distance_boundary_10_vs_11(void)
{
    /* Create 12 users with strictly descending scores -> ranks 1..12 */
    int64_t ids[12];
    for (int i = 0; i < 12; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "player_%02d", i + 1);
        ids[i] = register_and_login(name, (uint64_t)(200 + i), (12 - i) * 3);
    }

    Challenge ch;
    /* Rank 1 vs Rank 12 => distance 11 => REJECTED (RANK_DISTANCE) */
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_RANK_DISTANCE,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st,
                                                 200, ids[11], 1000ULL, &ch));
    TEST_ASSERT_EQUAL_SIZE_T(0U, lobby_pending_count(&g_lobby));

    /* Rank 1 vs Rank 11 => distance 10 (boundary) => ALLOWED */
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st,
                                                 200, ids[10], 1000ULL, &ch));
    TEST_ASSERT_EQUAL_SIZE_T(1U, lobby_pending_count(&g_lobby));
    TEST_ASSERT_EQUAL_INT(CHALLENGE_PENDING, ch.state);
    TEST_ASSERT_EQUAL_INT64(ids[0], ch.challenger_user_id);
    TEST_ASSERT_EQUAL_INT64(ids[10], ch.target_user_id);
    TEST_ASSERT_EQUAL_UINT64(61000ULL, ch.expires_at_ms);

    /* Pending players still appear in LIST_READY with has_pending_challenge = 1 */
    LobbyReadyPlayer list[12];
    size_t count = 0;
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_list_ready(&g_sessions, &g_st, 200, 0, 12,
                                           list, &count, NULL, NULL));
    TEST_ASSERT_EQUAL_SIZE_T(12U, count);
    TEST_ASSERT_EQUAL_INT(1, list[0].has_pending_challenge);
    TEST_ASSERT_EQUAL_INT(0, list[1].has_pending_challenge);
    TEST_ASSERT_EQUAL_INT(1, list[10].has_pending_challenge);
}

static void test_challenge_accept_decline_and_crossed_busy(void)
{
    int64_t u1 = register_and_login("alice", 10, 3);
    int64_t u2 = register_and_login("bob",   20, 0);
    int64_t u3 = register_and_login("carol", 30, 0);
    int64_t u_off = register_and_login("offline_u", 0, 0);

    Challenge ch;
    /* Error cases on create */
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_INVALID_ARG,
                          lobby_challenge_create(NULL, &g_sessions, &g_st, 10, u2, 100ULL, &ch));
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_AUTH_REQUIRED,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 999, u2, 100ULL, &ch));
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_INVALID_ARG,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 10, u1, 100ULL, &ch)); /* self */
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_NOT_FOUND,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 10, u_off, 100ULL, &ch));

    /* Alice challenges Bob */
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 10, u2, 1000ULL, &ch));

    /* Crossed challenge (Bob -> Alice) or second challenge (Alice -> Carol, Carol -> Bob) => BUSY */
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_BUSY,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 20, u1, 1100ULL, NULL));
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_BUSY,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 10, u3, 1100ULL, NULL));
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_BUSY,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 30, u2, 1100ULL, NULL));

    /* Challenger or third party cannot respond -> FORBIDDEN */
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_FORBIDDEN,
                          lobby_challenge_respond(&g_lobby, &g_sessions, &g_st, 10, ch.challenge_id, 1, 2000ULL, NULL));
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_FORBIDDEN,
                          lobby_challenge_respond(&g_lobby, &g_sessions, &g_st, 30, ch.challenge_id, 1, 2000ULL, NULL));

    /* Bob declines */
    Challenge res;
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_challenge_respond(&g_lobby, &g_sessions, &g_st, 20, ch.challenge_id, 0, 2000ULL, &res));
    TEST_ASSERT_EQUAL_INT(CHALLENGE_DECLINED, res.state);
    TEST_ASSERT_EQUAL_SIZE_T(0U, lobby_pending_count(&g_lobby));

    /* Responding twice -> NOT_FOUND */
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_NOT_FOUND,
                          lobby_challenge_respond(&g_lobby, &g_sessions, &g_st, 20, ch.challenge_id, 1, 2100ULL, NULL));

    /* New challenge and Bob accepts */
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 10, u2, 3000ULL, &ch));
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_challenge_respond(&g_lobby, &g_sessions, &g_st, 20, ch.challenge_id, 1, 5000ULL, &res));
    TEST_ASSERT_EQUAL_INT(CHALLENGE_ACCEPTED, res.state);
    TEST_ASSERT_EQUAL_SIZE_T(0U, lobby_pending_count(&g_lobby));
}

static void test_challenge_timeout_cancel_and_rank_drift_on_accept(void)
{
    /* 1. Timeout on respond (60s boundary) */
    int64_t u1 = register_and_login("pl1", 1, 0);
    int64_t u2 = register_and_login("pl2", 2, 0);
    Challenge ch, res;

    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 1, u2, 10000ULL, &ch));
    /* At t = 70000 (exact 60s elapsed) -> EXPIRED */
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_EXPIRED,
                          lobby_challenge_respond(&g_lobby, &g_sessions, &g_st, 2, ch.challenge_id, 1, 70000ULL, &res));
    TEST_ASSERT_EQUAL_INT(CHALLENGE_EXPIRED, res.state);
    TEST_ASSERT_EQUAL_SIZE_T(0U, lobby_pending_count(&g_lobby));

    /* 2. Sweep expiration via lobby_expire_challenges */
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 1, u2, 100000ULL, &ch));
    Challenge expired_buf[4];
    TEST_ASSERT_EQUAL_SIZE_T(0U, lobby_expire_challenges(&g_lobby, &g_sessions, 159999ULL, expired_buf, 4));
    TEST_ASSERT_EQUAL_SIZE_T(1U, lobby_expire_challenges(&g_lobby, &g_sessions, 160000ULL, expired_buf, 4));
    TEST_ASSERT_EQUAL_INT64(ch.challenge_id, expired_buf[0].challenge_id);
    TEST_ASSERT_EQUAL_INT(CHALLENGE_EXPIRED, expired_buf[0].state);
    TEST_ASSERT_EQUAL_SIZE_T(0U, lobby_expire_challenges(NULL, &g_sessions, 200000ULL, NULL, 0));

    /* 3. Cancel on disconnect/logout */
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 1, u2, 200000ULL, &ch));
    TEST_ASSERT_EQUAL_INT(0, lobby_cancel_for_user(NULL, &g_sessions, u1, NULL));
    TEST_ASSERT_EQUAL_INT(0, lobby_cancel_for_user(&g_lobby, &g_sessions, 9999, NULL));
    TEST_ASSERT_EQUAL_INT(1, lobby_cancel_for_user(&g_lobby, &g_sessions, u1, &res));
    TEST_ASSERT_EQUAL_INT(CHALLENGE_CANCELLED, res.state);
    TEST_ASSERT_EQUAL_SIZE_T(0U, lobby_pending_count(&g_lobby));

    /* 4. Rank drift between create and accept (P-03 re-check) */
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 1, u2, 300000ULL, &ch));
    /* Insert 11 higher-ranked users between u1 (+30) and u2 (0) so rank gap becomes > 10 */
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_update_user_score(&g_st, u1, 30, NULL));
    for (int i = 0; i < 11; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "mid_%02d", i);
        (void)register_and_login(name, 0, 15);
    }
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_RANK_DISTANCE,
                          lobby_challenge_respond(&g_lobby, &g_sessions, &g_st, 2, ch.challenge_id, 1, 305000ULL, &res));
    TEST_ASSERT_EQUAL_INT(CHALLENGE_CANCELLED, res.state);

    /* 5. Challenger goes offline before accept -> BUSY & CANCELLED */
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_update_user_score(&g_st, u2, 30, NULL));
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 1, u2, 400000ULL, &ch));
    session_remove_by_connection(&g_sessions, 1);
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_BUSY,
                          lobby_challenge_respond(&g_lobby, &g_sessions, &g_st, 2, ch.challenge_id, 1, 401000ULL, &res));
    TEST_ASSERT_EQUAL_INT(CHALLENGE_CANCELLED, res.state);
}

static void test_error_mapping_and_storage_failure(void)
{
    TEST_ASSERT_EQUAL_INT(ERR_NONE, lobby_status_to_protocol_error(LOBBY_OK));
    TEST_ASSERT_EQUAL_INT(ERR_AUTH_REQUIRED, lobby_status_to_protocol_error(LOBBY_ERR_AUTH_REQUIRED));
    TEST_ASSERT_EQUAL_INT(ERR_NOT_FOUND, lobby_status_to_protocol_error(LOBBY_ERR_NOT_FOUND));
    TEST_ASSERT_EQUAL_INT(ERR_FORBIDDEN, lobby_status_to_protocol_error(LOBBY_ERR_FORBIDDEN));
    TEST_ASSERT_EQUAL_INT(ERR_BUSY, lobby_status_to_protocol_error(LOBBY_ERR_BUSY));
    TEST_ASSERT_EQUAL_INT(ERR_RANK_DISTANCE, lobby_status_to_protocol_error(LOBBY_ERR_RANK_DISTANCE));
    TEST_ASSERT_EQUAL_INT(ERR_CHALLENGE_EXPIRED, lobby_status_to_protocol_error(LOBBY_ERR_EXPIRED));
    TEST_ASSERT_EQUAL_INT(ERR_STORAGE_ERROR, lobby_status_to_protocol_error(LOBBY_ERR_STORAGE));
    TEST_ASSERT_EQUAL_INT(ERR_INVALID_REQUEST, lobby_status_to_protocol_error(LOBBY_ERR_INVALID_ARG));

    /* Auth & invalid args on respond */
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_INVALID_ARG,
                          lobby_challenge_respond(NULL, &g_sessions, &g_st, 1, 1, 1, 0ULL, NULL));
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_AUTH_REQUIRED,
                          lobby_challenge_respond(&g_lobby, &g_sessions, &g_st, 999, 1, 1, 0ULL, NULL));

    /* Storage failure paths */
    int64_t u1 = register_and_login("st1", 1, 0);
    int64_t u2 = register_and_login("st2", 2, 0);
    (void)u1;
    Challenge ch;
    TEST_ASSERT_EQUAL_INT(LOBBY_OK,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 1, u2, 100ULL, &ch));
    TEST_ASSERT_EQUAL_INT(SQLITE_OK,
                          sqlite3_exec(g_st.db, "DROP TABLE moves; DROP TABLE matches; DROP TABLE users;",
                                       NULL, NULL, NULL));

    LobbyReadyPlayer page[4];
    size_t count = 0;
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_STORAGE,
                          lobby_list_ready(&g_sessions, &g_st, 1, 0, 4, page, &count, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_STORAGE,
                          lobby_challenge_respond(&g_lobby, &g_sessions, &g_st, 2, ch.challenge_id, 1, 200ULL, NULL));
    TEST_ASSERT_EQUAL_INT(LOBBY_ERR_STORAGE,
                          lobby_challenge_create(&g_lobby, &g_sessions, &g_st, 1, u2, 300ULL, NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_list_ready_filtering_and_pagination);
    RUN_TEST(test_rank_distance_boundary_10_vs_11);
    RUN_TEST(test_challenge_accept_decline_and_crossed_busy);
    RUN_TEST(test_challenge_timeout_cancel_and_rank_drift_on_accept);
    RUN_TEST(test_error_mapping_and_storage_failure);
    return UNITY_END();
}
