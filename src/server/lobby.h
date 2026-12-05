#ifndef ONLINE_CHESS_SERVER_LOBBY_H
#define ONLINE_CHESS_SERVER_LOBBY_H

#include "common/protocol.h"
#include "server/account.h"
#include "server/storage.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LOBBY_MAX_RANK_DISTANCE    10
#define LOBBY_CHALLENGE_TIMEOUT_MS 60000ULL
#define LOBBY_PAGE_MAX_ITEMS       50U
#define LOBBY_MAX_CHALLENGES       512U

typedef enum {
    LOBBY_OK                =  0,
    LOBBY_ERR_INVALID_ARG   = -1,
    LOBBY_ERR_AUTH_REQUIRED = -2,
    LOBBY_ERR_NOT_FOUND     = -3,
    LOBBY_ERR_FORBIDDEN     = -4,
    LOBBY_ERR_BUSY          = -5,
    LOBBY_ERR_RANK_DISTANCE = -6,
    LOBBY_ERR_EXPIRED       = -7,
    LOBBY_ERR_CAPACITY      = -8,
    LOBBY_ERR_STORAGE       = -9
} LobbyStatus;

typedef enum {
    CHALLENGE_PENDING   = 0,
    CHALLENGE_ACCEPTED  = 1,
    CHALLENGE_DECLINED  = 2,
    CHALLENGE_EXPIRED   = 3,
    CHALLENGE_CANCELLED = 4
} ChallengeState;

typedef struct {
    int64_t user_id;
    char    username[STORAGE_USERNAME_BUF_SIZE];
    int     score;
    int     rank;
    int     has_pending_challenge;
} LobbyReadyPlayer;

typedef struct {
    int            in_use;
    int64_t        challenge_id;
    int64_t        challenger_user_id;
    int64_t        target_user_id;
    char           challenger_username[STORAGE_USERNAME_BUF_SIZE];
    char           target_username[STORAGE_USERNAME_BUF_SIZE];
    uint64_t       created_at_ms;
    uint64_t       expires_at_ms;
    ChallengeState state;
} Challenge;

typedef struct {
    Challenge slots[LOBBY_MAX_CHALLENGES];
    int64_t   next_challenge_id;
    size_t    pending_count;
} LobbyManager;

/* Lifecycle */
void lobby_manager_init(LobbyManager *lobby);
size_t lobby_pending_count(const LobbyManager *lobby);

/* Ready players list (FR-04, P-03): ONLINE_IDLE users sorted by user_id ASC */
LobbyStatus lobby_list_ready(SessionManager *sessions,
                             Storage *st,
                             uint64_t requester_conn_id,
                             int64_t after_user_id,
                             size_t limit,
                             LobbyReadyPlayer *out_players,
                             size_t *out_count,
                             int *out_has_more,
                             int64_t *out_next_after_user_id);

/* Challenge creation & response (FR-05, FR-06, P-03) */
LobbyStatus lobby_challenge_create(LobbyManager *lobby,
                                   SessionManager *sessions,
                                   Storage *st,
                                   uint64_t challenger_conn_id,
                                   int64_t target_user_id,
                                   uint64_t now_ms,
                                   Challenge *out_challenge);

LobbyStatus lobby_challenge_respond(LobbyManager *lobby,
                                    SessionManager *sessions,
                                    Storage *st,
                                    uint64_t responder_conn_id,
                                    int64_t challenge_id,
                                    int accept,
                                    uint64_t now_ms,
                                    Challenge *out_challenge);

/* Timeout & disconnect/logout cleanup (P-03) */
size_t lobby_expire_challenges(LobbyManager *lobby,
                               SessionManager *sessions,
                               uint64_t now_ms,
                               Challenge *out_expired,
                               size_t max_expired);

int lobby_cancel_for_user(LobbyManager *lobby,
                          SessionManager *sessions,
                          int64_t user_id,
                          Challenge *out_cancelled);

/* Lookup and error mapping */
Challenge *lobby_find_challenge(LobbyManager *lobby, int64_t challenge_id);
ProtocolErrorCode lobby_status_to_protocol_error(LobbyStatus status);

#ifdef __cplusplus
}
#endif

#endif /* ONLINE_CHESS_SERVER_LOBBY_H */
