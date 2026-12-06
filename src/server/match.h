#ifndef ONLINE_CHESS_SERVER_MATCH_H
#define ONLINE_CHESS_SERVER_MATCH_H

#include "server/lobby.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MATCH_MAX_ACTIVE      (ACCOUNT_MAX_SESSIONS / 2U)
#define MATCH_LOG_CHUNK_BYTES 4096U

typedef struct {
    int64_t  user_id;
    uint64_t connection_id; /* 0 after disconnect */
    char     username[STORAGE_USERNAME_BUF_SIZE];
} MatchPlayer;

typedef struct {
    char       board[CHESS_BOARD_STR_LEN];
    int        ply;
    ChessColor turn;
    int        in_check;
} MatchPosition;

typedef struct {
    int64_t       match_id;
    MatchPlayer   white;
    MatchPlayer   black;
    MatchPosition position;
} MatchStarted;

/* If move.ply is nonzero, send MOVE_APPLIED. If result is set, send
 * MATCH_RESULT next and start the log for each nonzero connection ID. */
typedef struct {
    int64_t           match_id;
    uint64_t          white_connection_id;
    uint64_t          black_connection_id;
    MatchPosition     position;
    StorageMove       move;
    const char       *result;
    const char       *reason;
    StorageSettlement settlement;
} MatchUpdate;

typedef struct {
    int64_t     match_id; /* 0 means the slot is free */
    MatchPlayer white;
    MatchPlayer black;
    GameState   game;
    MatchUpdate pending_finish; /* result set while awaiting settlement */
} Match;

typedef struct {
    Match slots[MATCH_MAX_ACTIVE];
} MatchManager;

void match_manager_init(MatchManager *mgr);

/* Call after lobby_challenge_respond returns an accepted challenge. */
ProtocolErrorCode match_create(MatchManager *mgr, SessionManager *sessions, Storage *st,
                               const Challenge *accepted, MatchStarted *out_started);

ProtocolErrorCode match_submit_move(MatchManager *mgr, SessionManager *sessions, Storage *st,
                                    uint64_t connection_id, int64_t match_id, int expected_ply,
                                    const ChessMove *move, MatchUpdate *out_update);

ProtocolErrorCode match_resign(MatchManager *mgr, SessionManager *sessions, Storage *st,
                               uint64_t connection_id, int64_t match_id, MatchUpdate *out_update);

/* The caller also handles lobby and session cleanup. On success, match_id=0
 * means the closed connection had no match. */
ProtocolErrorCode match_on_disconnect(MatchManager *mgr, SessionManager *sessions, Storage *st,
                                      uint64_t connection_id, MatchUpdate *out_update);

/* The server loop can retry slots with pending_finish.result set after a
 * storage failure. Updates become available after the commit succeeds. */
ProtocolErrorCode match_retry_finish(MatchManager *mgr, SessionManager *sessions, Storage *st,
                                     int64_t match_id, MatchUpdate *out_update);

typedef struct {
    char    *content;
    size_t   length;
    size_t   offset;
    size_t   chunk_count;
    size_t   seq;
    int64_t  match_id;
    int64_t  request_id;
    int      began;
} MatchLogStream;

/* Use one zero-initialized stream per connection. request_id=-1 is a pushed
 * log. An active stream returns BUSY. Close the stream on disconnect. */
ProtocolErrorCode match_log_open(MatchLogStream *stream, SessionManager *sessions, Storage *st,
                                 uint64_t connection_id, int64_t match_id, int64_t request_id);
void match_log_close(MatchLogStream *stream);

/* Encode one length-prefixed frame without advancing. A closed stream returns
 * PROTO_OK with length zero. Advance only after queueing the frame; advancing
 * past LOG_END closes the stream and frees its log. */
ProtocolStatus match_log_frame(const MatchLogStream *stream, uint8_t *out_frame,
                               size_t out_capacity, size_t *out_frame_len);
void match_log_advance(MatchLogStream *stream);

#ifdef __cplusplus
}
#endif

#endif /* ONLINE_CHESS_SERVER_MATCH_H */
