#ifndef ONLINE_CHESS_SERVER_ACCOUNT_H
#define ONLINE_CHESS_SERVER_ACCOUNT_H

#include "common/protocol.h"
#include "server/storage.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ACCOUNT_USERNAME_MIN_LEN  3U
#define ACCOUNT_USERNAME_MAX_LEN  32U
#define ACCOUNT_PASSWORD_MIN_LEN  8U
#define ACCOUNT_PASSWORD_MAX_LEN  128U
#define ACCOUNT_MAX_SESSIONS      1024U
#define ACCOUNT_PBKDF2_ITERATIONS 10000U

typedef enum {
    ACCOUNT_OK                   =  0,
    ACCOUNT_ERR_INVALID_ARG      = -1,
    ACCOUNT_ERR_INVALID_USERNAME = -2,
    ACCOUNT_ERR_INVALID_PASSWORD = -3,
    ACCOUNT_ERR_DUPLICATE_USER   = -4,
    ACCOUNT_ERR_BAD_CREDENTIALS  = -5,
    ACCOUNT_ERR_ALREADY_ONLINE   = -6,
    ACCOUNT_ERR_AUTH_REQUIRED    = -7,
    ACCOUNT_ERR_IN_MATCH         = -8,
    ACCOUNT_ERR_CAPACITY         = -9,
    ACCOUNT_ERR_STORAGE          = -10
} AccountStatus;

typedef enum {
    SESSION_UNAUTHENTICATED = 0,
    SESSION_ONLINE_IDLE     = 1,
    SESSION_IN_MATCH        = 2
} SessionState;

typedef struct {
    int          in_use;
    uint64_t     connection_id;
    int64_t      user_id;
    char         username[STORAGE_USERNAME_BUF_SIZE];
    char         remote_ip[STORAGE_IP_BUF_SIZE];
    SessionState state;
    int64_t      active_match_id;
    int64_t      pending_challenge_id;
} Session;

typedef struct {
    Session slots[ACCOUNT_MAX_SESSIONS];
    size_t  active_count;
} SessionManager;

/* Validation helpers (P-10: username 3-32 ASCII [A-Za-z0-9_], password 8-128 bytes) */
int account_validate_username(const char *username);
int account_validate_password(const char *password);

/* Salted PBKDF2-HMAC-SHA256 password hashing and constant-time verification (P-10) */
AccountStatus account_hash_password(const char *password,
                                    char out_hash[STORAGE_PASSWORD_HASH_BUF_SIZE]);
int account_verify_password(const char *password, const char *stored_hash);

/* Account registration (FR-01; does not auto-login) */
AccountStatus account_register(Storage *st,
                               const char *username,
                               const char *password,
                               int64_t *out_user_id);

/* Session manager lifecycle and operations (FR-02, P-02) */
void session_manager_init(SessionManager *mgr);
size_t session_count(const SessionManager *mgr);

Session *session_find_by_connection(SessionManager *mgr, uint64_t connection_id);
Session *session_find_by_user_id(SessionManager *mgr, int64_t user_id);

AccountStatus session_login(SessionManager *mgr,
                            Storage *st,
                            uint64_t connection_id,
                            const char *remote_ip,
                            const char *username,
                            const char *password,
                            Session **out_session);

AccountStatus session_logout(SessionManager *mgr, uint64_t connection_id);
void session_remove_by_connection(SessionManager *mgr, uint64_t connection_id);

AccountStatus session_set_state(Session *sess,
                                SessionState new_state,
                                int64_t match_id);

/* Map AccountStatus to standard protocol error code */
ProtocolErrorCode account_status_to_protocol_error(AccountStatus status);

#ifdef __cplusplus
}
#endif

#endif /* ONLINE_CHESS_SERVER_ACCOUNT_H */
