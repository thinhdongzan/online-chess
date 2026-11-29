#include "unity.h"
#include "server/account.h"

#include <string.h>

static Storage g_st;
static SessionManager g_mgr;

void setUp(void)
{
    TEST_ASSERT_EQUAL_INT(STORAGE_OK, storage_init(&g_st, ":memory:"));
    session_manager_init(&g_mgr);
}

void tearDown(void)
{
    storage_close(&g_st);
}

static void test_username_and_password_validation(void)
{
    /* Username rules: 3..32 ASCII [A-Za-z0-9_] */
    TEST_ASSERT_FALSE(account_validate_username(NULL));
    TEST_ASSERT_FALSE(account_validate_username(""));
    TEST_ASSERT_FALSE(account_validate_username("ab"));
    TEST_ASSERT_FALSE(account_validate_username("a_username_that_is_longer_than_32"));
    TEST_ASSERT_FALSE(account_validate_username("bad-name"));
    TEST_ASSERT_FALSE(account_validate_username("bad name"));
    TEST_ASSERT_FALSE(account_validate_username("user@1"));

    TEST_ASSERT_TRUE(account_validate_username("abc"));
    TEST_ASSERT_TRUE(account_validate_username("Manh_20235775"));
    TEST_ASSERT_TRUE(account_validate_username("ABCDEFGHIJKLMNOPQRSTUVWXYZ_01234")); /* 32 chars */

    /* Password rules: 8..128 bytes UTF-8 */
    TEST_ASSERT_FALSE(account_validate_password(NULL));
    TEST_ASSERT_FALSE(account_validate_password("1234567"));

    char too_long[130];
    memset(too_long, 'a', 129);
    too_long[129] = '\0';
    TEST_ASSERT_FALSE(account_validate_password(too_long));

    char max_ok[129];
    memset(max_ok, 'p', 128);
    max_ok[128] = '\0';
    TEST_ASSERT_TRUE(account_validate_password("secret12"));
    TEST_ASSERT_TRUE(account_validate_password(max_ok));
}

static void test_salted_password_hashing_and_verification(void)
{
    char hash1[STORAGE_PASSWORD_HASH_BUF_SIZE];
    char hash2[STORAGE_PASSWORD_HASH_BUF_SIZE];

    /* Error cases */
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG, account_hash_password(NULL, hash1));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG, account_hash_password("secret12", NULL));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_PASSWORD, account_hash_password("short", hash1));

    /* Hashing same password twice must produce different salted hashes */
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, account_hash_password("MyPass_2026!", hash1));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, account_hash_password("MyPass_2026!", hash2));
    TEST_ASSERT_TRUE(strncmp(hash1, "pbkdf2_sha256$", 14U) == 0);
    TEST_ASSERT_TRUE(strcmp(hash1, hash2) != 0);

    /* Verification */
    TEST_ASSERT_TRUE(account_verify_password("MyPass_2026!", hash1));
    TEST_ASSERT_TRUE(account_verify_password("MyPass_2026!", hash2));
    TEST_ASSERT_FALSE(account_verify_password("WrongPass_99", hash1));

    /* Long password (> 64 bytes exercises HMAC key hashing branch) */
    char long_pw[90];
    memset(long_pw, 'K', 89);
    long_pw[89] = '\0';
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, account_hash_password(long_pw, hash1));
    TEST_ASSERT_TRUE(account_verify_password(long_pw, hash1));

    /* Malformed stored hash strings */
    TEST_ASSERT_FALSE(account_verify_password(NULL, hash1));
    TEST_ASSERT_FALSE(account_verify_password("MyPass_2026!", NULL));
    TEST_ASSERT_FALSE(account_verify_password("MyPass_2026!", "plain$100$aa$bb"));
    TEST_ASSERT_FALSE(account_verify_password("MyPass_2026!", "pbkdf2_sha256$0$aa$bb"));
    TEST_ASSERT_FALSE(account_verify_password("MyPass_2026!", "pbkdf2_sha256$100$short$bb"));
    TEST_ASSERT_FALSE(account_verify_password("MyPass_2026!",
        "pbkdf2_sha256$100$zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz$"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
    /* Uppercase hex digits in salt/dk should also parse cleanly */
    TEST_ASSERT_FALSE(account_verify_password("MyPass_2026!",
        "pbkdf2_sha256$10$0123456789ABCDEF0123456789ABCDEF$"
        "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF"));
}

static void test_account_registration_flow(void)
{
    Storage uninit = { NULL };
    int64_t uid = 0;

    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG,
                          account_register(NULL, "alice", "password123", &uid));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG,
                          account_register(&uninit, "alice", "password123", &uid));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG,
                          account_register(&g_st, NULL, "password123", &uid));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG,
                          account_register(&g_st, "alice", NULL, &uid));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_USERNAME,
                          account_register(&g_st, "a!", "password123", &uid));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_PASSWORD,
                          account_register(&g_st, "alice", "short", &uid));

    /* Register succeeds and does NOT auto-create a session */
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK,
                          account_register(&g_st, "alice", "password123", &uid));
    TEST_ASSERT_TRUE(uid > 0);
    TEST_ASSERT_EQUAL_SIZE_T(0U, session_count(&g_mgr));

    /* Duplicate registration is rejected */
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_DUPLICATE_USER,
                          account_register(&g_st, "alice", "otherpass456", &uid));

    /* Stored password must NOT be plaintext */
    StorageUser stored;
    TEST_ASSERT_EQUAL_INT(STORAGE_OK,
                          storage_find_user_by_username(&g_st, "alice", &stored));
    TEST_ASSERT_TRUE(strcmp(stored.password_hash, "password123") != 0);
}

static void test_session_login_logout_and_state_transitions(void)
{
    int64_t uid1 = 0;
    int64_t uid2 = 0;
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, account_register(&g_st, "alice", "pass_alice_1", &uid1));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, account_register(&g_st, "bob_02", "pass_bob_222", &uid2));

    /* NULL / invalid checks */
    session_manager_init(NULL);
    TEST_ASSERT_EQUAL_SIZE_T(0U, session_count(NULL));
    TEST_ASSERT_NULL(session_find_by_connection(NULL, 1));
    TEST_ASSERT_NULL(session_find_by_connection(&g_mgr, 0));
    TEST_ASSERT_NULL(session_find_by_user_id(NULL, uid1));
    TEST_ASSERT_NULL(session_find_by_user_id(&g_mgr, 0));

    Session *sess = NULL;
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG,
                          session_login(NULL, &g_st, 1, "127.0.0.1", "alice", "pass_alice_1", &sess));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG,
                          session_login(&g_mgr, &g_st, 0, "127.0.0.1", "alice", "pass_alice_1", &sess));

    /* Wrong username / wrong password -> BAD_CREDENTIALS */
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_BAD_CREDENTIALS,
                          session_login(&g_mgr, &g_st, 1, "127.0.0.1", "nobody", "pass_alice_1", &sess));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_BAD_CREDENTIALS,
                          session_login(&g_mgr, &g_st, 1, "127.0.0.1", "alice", "wrong_pass_9", &sess));

    /* Valid login */
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK,
                          session_login(&g_mgr, &g_st, 10, "192.168.1.5", "alice", "pass_alice_1", &sess));
    TEST_ASSERT_NOT_NULL(sess);
    TEST_ASSERT_EQUAL_INT64(uid1, sess->user_id);
    TEST_ASSERT_EQUAL_UINT64(10ULL, sess->connection_id);
    TEST_ASSERT_EQUAL_STRING("alice", sess->username);
    TEST_ASSERT_EQUAL_STRING("192.168.1.5", sess->remote_ip);
    TEST_ASSERT_EQUAL_INT(SESSION_ONLINE_IDLE, sess->state);
    TEST_ASSERT_EQUAL_SIZE_T(1U, session_count(&g_mgr));

    /* Duplicate login on same connection or another connection -> ALREADY_ONLINE (P-02) */
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_ALREADY_ONLINE,
                          session_login(&g_mgr, &g_st, 10, "192.168.1.5", "bob_02", "pass_bob_222", &sess));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_ALREADY_ONLINE,
                          session_login(&g_mgr, &g_st, 11, "192.168.1.6", "alice", "pass_alice_1", &sess));

    /* Second user logs in with NULL IP fallback */
    Session *sess_bob = NULL;
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK,
                          session_login(&g_mgr, &g_st, 11, NULL, "bob_02", "pass_bob_222", &sess_bob));
    TEST_ASSERT_EQUAL_STRING("0.0.0.0", sess_bob->remote_ip);
    TEST_ASSERT_EQUAL_SIZE_T(2U, session_count(&g_mgr));

    /* Enter match -> logout must be rejected with ACCOUNT_ERR_IN_MATCH */
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG, session_set_state(NULL, SESSION_IN_MATCH, 1));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG, session_set_state(sess, SESSION_IN_MATCH, 0));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG, session_set_state(sess, SESSION_UNAUTHENTICATED, 0));

    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, session_set_state(sess, SESSION_IN_MATCH, 42));
    TEST_ASSERT_EQUAL_INT(SESSION_IN_MATCH, sess->state);
    TEST_ASSERT_EQUAL_INT64(42, sess->active_match_id);
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_IN_MATCH, session_logout(&g_mgr, 10));

    /* Return to ONLINE_IDLE -> logout succeeds */
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, session_set_state(sess, SESSION_ONLINE_IDLE, 0));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, session_logout(&g_mgr, 10));
    TEST_ASSERT_EQUAL_SIZE_T(1U, session_count(&g_mgr));
    TEST_ASSERT_NULL(session_find_by_user_id(&g_mgr, uid1));

    /* Logout when unauthenticated -> AUTH_REQUIRED */
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_AUTH_REQUIRED, session_logout(&g_mgr, 10));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG, session_logout(NULL, 10));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_INVALID_ARG, session_logout(&g_mgr, 0));

    /* Force removal on disconnect (even if in match) */
    TEST_ASSERT_EQUAL_INT(ACCOUNT_OK, session_set_state(sess_bob, SESSION_IN_MATCH, 99));
    session_remove_by_connection(NULL, 11);
    session_remove_by_connection(&g_mgr, 999);
    session_remove_by_connection(&g_mgr, 11);
    TEST_ASSERT_EQUAL_SIZE_T(0U, session_count(&g_mgr));
}

static void test_error_mapping_and_storage_failure(void)
{
    TEST_ASSERT_EQUAL_INT(ERR_NONE, account_status_to_protocol_error(ACCOUNT_OK));
    TEST_ASSERT_EQUAL_INT(ERR_BAD_CREDENTIALS, account_status_to_protocol_error(ACCOUNT_ERR_BAD_CREDENTIALS));
    TEST_ASSERT_EQUAL_INT(ERR_ALREADY_ONLINE, account_status_to_protocol_error(ACCOUNT_ERR_ALREADY_ONLINE));
    TEST_ASSERT_EQUAL_INT(ERR_AUTH_REQUIRED, account_status_to_protocol_error(ACCOUNT_ERR_AUTH_REQUIRED));
    TEST_ASSERT_EQUAL_INT(ERR_BUSY, account_status_to_protocol_error(ACCOUNT_ERR_IN_MATCH));
    TEST_ASSERT_EQUAL_INT(ERR_STORAGE_ERROR, account_status_to_protocol_error(ACCOUNT_ERR_STORAGE));
    TEST_ASSERT_EQUAL_INT(ERR_INVALID_REQUEST, account_status_to_protocol_error(ACCOUNT_ERR_DUPLICATE_USER));

    /* Drop users table to verify ACCOUNT_ERR_STORAGE mapping */
    TEST_ASSERT_EQUAL_INT(SQLITE_OK,
                          sqlite3_exec(g_st.db, "DROP TABLE moves; DROP TABLE matches; DROP TABLE users;",
                                       NULL, NULL, NULL));
    int64_t uid = 0;
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_STORAGE,
                          account_register(&g_st, "alice", "password123", &uid));
    TEST_ASSERT_EQUAL_INT(ACCOUNT_ERR_STORAGE,
                          session_login(&g_mgr, &g_st, 1, "127.0.0.1", "alice", "password123", NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_username_and_password_validation);
    RUN_TEST(test_salted_password_hashing_and_verification);
    RUN_TEST(test_account_registration_flow);
    RUN_TEST(test_session_login_logout_and_state_transitions);
    RUN_TEST(test_error_mapping_and_storage_failure);
    return UNITY_END();
}
