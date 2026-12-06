#ifndef ONLINE_CHESS_SERVER_STORAGE_H
#define ONLINE_CHESS_SERVER_STORAGE_H

#include "chess/chess.h"

#include <sqlite3.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STORAGE_USERNAME_MAX_LEN      32U
#define STORAGE_USERNAME_BUF_SIZE     (STORAGE_USERNAME_MAX_LEN + 1U)
#define STORAGE_PASSWORD_HASH_BUF_SIZE 256U
#define STORAGE_TIMESTAMP_BUF_SIZE    32U
#define STORAGE_IP_BUF_SIZE           64U

typedef enum {
    STORAGE_OK                  =  0,
    STORAGE_ERR_INVALID_ARG     = -1,
    STORAGE_ERR_DB              = -2,
    STORAGE_ERR_DUPLICATE       = -3,
    STORAGE_ERR_NOT_FOUND       = -4,
    STORAGE_ERR_BUFFER_TOO_SMALL = -5,
    STORAGE_ERR_MATCH_FINISHED   = -6,
    STORAGE_ERR_MATCH_ACTIVE     = -7,
    STORAGE_ERR_FORBIDDEN        = -8,
    STORAGE_ERR_INVALID_PLY      = -9
} StorageStatus;

typedef struct {
    sqlite3 *db;
} Storage;

typedef struct {
    int64_t user_id;
    char    username[STORAGE_USERNAME_BUF_SIZE];
    char    password_hash[STORAGE_PASSWORD_HASH_BUF_SIZE];
    int     score;
    char    created_at[STORAGE_TIMESTAMP_BUF_SIZE];
} StorageUser;

typedef struct {
    int     rank;
    int64_t user_id;
    char    username[STORAGE_USERNAME_BUF_SIZE];
    int     score;
} StorageRankedUser;

typedef struct {
    int       ply; /* Starts at 1 and increases by one for each move. */
    ChessMove move;
    uint32_t  move_flags;
} StorageMove;

typedef struct {
    int white_score_delta;
    int black_score_delta;
    int white_score;
    int black_score;
} StorageSettlement;

/* Lifecycle: pass "chess.db" in production or ":memory:" in unit tests */
StorageStatus storage_init(Storage *st, const char *db_path);
void storage_close(Storage *st);

/* UTC ISO-8601 timestamp helper ("YYYY-MM-DDTHH:MM:SSZ") */
void storage_format_utc_now(char out_buf[STORAGE_TIMESTAMP_BUF_SIZE]);

/* User CRUD (parameterized SQLite queries, initial score = 0 per P-01) */
StorageStatus storage_create_user(Storage *st,
                                  const char *username,
                                  const char *password_hash,
                                  int64_t *out_user_id);

StorageStatus storage_find_user_by_username(Storage *st,
                                            const char *username,
                                            StorageUser *out_user);

StorageStatus storage_find_user_by_id(Storage *st,
                                      int64_t user_id,
                                      StorageUser *out_user);

StorageStatus storage_update_user_score(Storage *st,
                                        int64_t user_id,
                                        int score_delta,
                                        int *out_new_score);

/* Ranking queries (P-01: all accounts ranked by score DESC, user_id ASC, 1-based) */
StorageStatus storage_get_user_rank(Storage *st,
                                    int64_t user_id,
                                    int *out_rank,
                                    int *out_score);

StorageStatus storage_get_ranking(Storage *st,
                                  StorageRankedUser *out_list,
                                  size_t max_items,
                                  size_t *out_count);

/* Match IDs come from SQLite. IPs and the UTC start time are saved at creation. */
StorageStatus storage_create_match(Storage *st,
                                   int64_t white_user_id,
                                   int64_t black_user_id,
                                   const char *white_ip,
                                   const char *black_ip,
                                   int64_t *out_match_id);

/* Appends an engine-validated move to an active match at its next ply. */
StorageStatus storage_append_move(Storage *st, int64_t match_id, const StorageMove *move);

/* Uses the protocol result and reason strings. Pass the terminal move here, if
 * any, to commit it with the match result and scores. A settled match returns
 * STORAGE_ERR_MATCH_FINISHED on retry. out_settlement is optional. */
StorageStatus storage_finalize_match(Storage *st,
                                     int64_t match_id,
                                     const char *result,
                                     const char *reason,
                                     const StorageMove *last_move,
                                     StorageSettlement *out_settlement);

/* Only participants can export a settled match. On success, release *out_log
 * with sqlite3_free(). *out_len is the UTF-8 byte count excluding the final NUL. */
StorageStatus storage_export_log(Storage *st,
                                  int64_t match_id,
                                  int64_t requester_user_id,
                                  char **out_log,
                                  size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* ONLINE_CHESS_SERVER_STORAGE_H */
