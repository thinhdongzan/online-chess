#include "server/match.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

void match_manager_init(MatchManager *mgr)
{
    if (mgr != NULL) {
        memset(mgr, 0, sizeof(*mgr));
    }
}

static Match *find_match(MatchManager *mgr, int64_t match_id)
{
    for (size_t i = 0U; i < MATCH_MAX_ACTIVE; ++i) {
        if (mgr->slots[i].match_id == match_id) {
            return &mgr->slots[i];
        }
    }
    return NULL;
}

static ChessColor connection_color(const Match *match, uint64_t connection_id)
{
    if (match->white.connection_id == connection_id) {
        return CHESS_COLOR_WHITE;
    }
    if (match->black.connection_id == connection_id) {
        return CHESS_COLOR_BLACK;
    }
    return CHESS_COLOR_NONE;
}

static void copy_player(MatchPlayer *player, const Session *session)
{
    player->user_id = session->user_id;
    player->connection_id = session->connection_id;
    snprintf(player->username, sizeof(player->username), "%s", session->username);
}

static void copy_position(MatchPosition *position, const GameState *game)
{
    chess_board_to_str(game, position->board);
    position->ply = game->ply;
    position->turn = game->turn;
    position->in_check = chess_is_in_check(game, game->turn);
}

ProtocolErrorCode match_create(MatchManager *mgr, SessionManager *sessions, Storage *st,
                               const Challenge *accepted, MatchStarted *out_started)
{
    if (mgr == NULL || sessions == NULL || st == NULL || accepted == NULL ||
        out_started == NULL || accepted->state != CHALLENGE_ACCEPTED ||
        accepted->challenge_id <= 0 || accepted->challenger_user_id <= 0 ||
        accepted->target_user_id <= 0 ||
        accepted->challenger_user_id == accepted->target_user_id) {
        return ERR_INVALID_REQUEST;
    }

    Session *white = session_find_by_user_id(sessions, accepted->challenger_user_id);
    Session *black = session_find_by_user_id(sessions, accepted->target_user_id);
    if (white == NULL || black == NULL || white->state != SESSION_ONLINE_IDLE ||
        black->state != SESSION_ONLINE_IDLE || white->pending_challenge_id != 0 ||
        black->pending_challenge_id != 0) {
        return ERR_BUSY;
    }

    Match *slot = NULL;
    for (size_t i = 0U; i < MATCH_MAX_ACTIVE; ++i) {
        Match *match = &mgr->slots[i];
        if (match->match_id == 0) {
            if (slot == NULL) {
                slot = match;
            }
        } else if (match->white.user_id == white->user_id || match->black.user_id == white->user_id ||
                   match->white.user_id == black->user_id || match->black.user_id == black->user_id) {
            /* Also covers participants who logged back in while settlement is pending. */
            return ERR_BUSY;
        }
    }
    if (slot == NULL) {
        return ERR_BUSY;
    }

    int64_t match_id;
    if (storage_create_match(st, white->user_id, black->user_id, white->remote_ip, black->remote_ip,
                             &match_id) != STORAGE_OK) {
        return ERR_STORAGE_ERROR;
    }

    slot->match_id = match_id;
    copy_player(&slot->white, white);
    copy_player(&slot->black, black);
    chess_init(&slot->game);
    session_set_state(white, SESSION_IN_MATCH, match_id);
    session_set_state(black, SESSION_IN_MATCH, match_id);

    out_started->match_id = match_id;
    out_started->white = slot->white;
    out_started->black = slot->black;
    copy_position(&out_started->position, &slot->game);
    return ERR_NONE;
}

static ProtocolErrorCode match_for_request(MatchManager *mgr, SessionManager *sessions,
                                           uint64_t connection_id, int64_t match_id,
                                           Match **out_match, ChessColor *out_color)
{
    Session *session = session_find_by_connection(sessions, connection_id);
    if (session == NULL) {
        return ERR_AUTH_REQUIRED;
    }
    Match *match = find_match(mgr, match_id);
    if (match == NULL) {
        return ERR_NOT_FOUND;
    }
    ChessColor color = connection_color(match, connection_id);
    if (color == CHESS_COLOR_NONE || session->state != SESSION_IN_MATCH ||
        session->active_match_id != match_id) {
        return ERR_FORBIDDEN;
    }
    if (match->pending_finish.result != NULL) {
        return ERR_BUSY;
    }

    *out_match = match;
    *out_color = color;
    return ERR_NONE;
}

static void set_recipients(MatchUpdate *update, const Match *match)
{
    update->match_id = match->match_id;
    update->white_connection_id = match->white.connection_id;
    update->black_connection_id = match->black.connection_id;
}

static void release_player(SessionManager *sessions, const MatchPlayer *player, int64_t match_id)
{
    Session *session = session_find_by_connection(sessions, player->connection_id);
    if (session != NULL && session->user_id == player->user_id &&
        session->active_match_id == match_id) {
        session_set_state(session, SESSION_ONLINE_IDLE, 0);
    }
}

static ProtocolErrorCode settle_match(Match *match, SessionManager *sessions, Storage *st,
                                      MatchUpdate *out_update)
{
    MatchUpdate *pending = &match->pending_finish;
    const StorageMove *move = pending->move.ply > 0 ? &pending->move : NULL;
    StorageStatus status = storage_finalize_match(st, match->match_id, pending->result, pending->reason,
                                                   move, &pending->settlement);
    if (status != STORAGE_OK && status != STORAGE_ERR_MATCH_FINISHED) {
        return ERR_STORAGE_ERROR;
    }

    if (status == STORAGE_OK) {
        set_recipients(pending, match);
        *out_update = *pending;
    }
    release_player(sessions, &match->white, match->match_id);
    release_player(sessions, &match->black, match->match_id);
    memset(match, 0, sizeof(*match));
    return status == STORAGE_OK ? ERR_NONE : ERR_MATCH_FINISHED;
}

ProtocolErrorCode match_submit_move(MatchManager *mgr, SessionManager *sessions, Storage *st,
                                    uint64_t connection_id, int64_t match_id, int expected_ply,
                                    const ChessMove *move, MatchUpdate *out_update)
{
    if (mgr == NULL || sessions == NULL || st == NULL || match_id <= 0 ||
        expected_ply < 0 || move == NULL || out_update == NULL) {
        return ERR_INVALID_REQUEST;
    }

    Match *match;
    ChessColor color;
    ProtocolErrorCode error = match_for_request(mgr, sessions, connection_id, match_id, &match, &color);
    if (error != ERR_NONE) {
        return error;
    }
    if (expected_ply != match->game.ply) {
        return ERR_STALE_STATE;
    }
    if (color != match->game.turn) {
        return ERR_NOT_YOUR_TURN;
    }

    GameState next;
    uint32_t move_flags;
    if (chess_try_move(&match->game, move, &next, &move_flags) != CHESS_OK) {
        return ERR_ILLEGAL_MOVE;
    }
    ChessOutcome outcome;
    ChessEndReason reason;
    if (chess_evaluate(&next, &outcome, &reason) != CHESS_OK) {
        return ERR_INVALID_REQUEST;
    }

    MatchUpdate update = { .move = { .ply = next.ply, .move = *move, .move_flags = move_flags } };
    set_recipients(&update, match);
    copy_position(&update.position, &next);
    if (outcome != CHESS_OUTCOME_ONGOING) {
        update.result = chess_outcome_to_str(outcome);
        update.reason = chess_end_reason_to_str(reason);
        match->pending_finish = update;
        return settle_match(match, sessions, st, out_update);
    }

    if (storage_append_move(st, match_id, &update.move) != STORAGE_OK) {
        return ERR_STORAGE_ERROR;
    }
    match->game = next;
    *out_update = update;
    return ERR_NONE;
}

static void set_forfeit(Match *match, ChessColor loser, const char *reason)
{
    match->pending_finish.result = chess_outcome_to_str(loser == CHESS_COLOR_WHITE ?
                                                        CHESS_OUTCOME_BLACK_WIN : CHESS_OUTCOME_WHITE_WIN);
    match->pending_finish.reason = reason;
    copy_position(&match->pending_finish.position, &match->game);
}

ProtocolErrorCode match_resign(MatchManager *mgr, SessionManager *sessions, Storage *st,
                               uint64_t connection_id, int64_t match_id, MatchUpdate *out_update)
{
    if (mgr == NULL || sessions == NULL || st == NULL || match_id <= 0 || out_update == NULL) {
        return ERR_INVALID_REQUEST;
    }
    Match *match;
    ChessColor color;
    ProtocolErrorCode error = match_for_request(mgr, sessions, connection_id, match_id, &match, &color);
    if (error != ERR_NONE) {
        return error;
    }
    set_forfeit(match, color, "RESIGN");
    return settle_match(match, sessions, st, out_update);
}

ProtocolErrorCode match_on_disconnect(MatchManager *mgr, SessionManager *sessions, Storage *st,
                                      uint64_t connection_id, MatchUpdate *out_update)
{
    if (mgr == NULL || sessions == NULL || st == NULL || connection_id == 0 || out_update == NULL) {
        return ERR_INVALID_REQUEST;
    }

    for (size_t i = 0U; i < MATCH_MAX_ACTIVE; ++i) {
        Match *match = &mgr->slots[i];
        ChessColor color = connection_color(match, connection_id);
        if (color == CHESS_COLOR_NONE) {
            continue;
        }
        MatchPlayer *player = color == CHESS_COLOR_WHITE ? &match->white : &match->black;
        player->connection_id = 0;
        if (match->pending_finish.result == NULL) {
            set_forfeit(match, color, "DISCONNECT");
        }
        return settle_match(match, sessions, st, out_update);
    }

    *out_update = (MatchUpdate){ 0 };
    return ERR_NONE;
}

ProtocolErrorCode match_retry_finish(MatchManager *mgr, SessionManager *sessions, Storage *st,
                                     int64_t match_id, MatchUpdate *out_update)
{
    if (mgr == NULL || sessions == NULL || st == NULL || match_id <= 0 || out_update == NULL) {
        return ERR_INVALID_REQUEST;
    }
    Match *match = find_match(mgr, match_id);
    if (match == NULL) {
        return ERR_NOT_FOUND;
    }
    if (match->pending_finish.result == NULL) {
        return ERR_INVALID_REQUEST;
    }
    return settle_match(match, sessions, st, out_update);
}

static size_t log_chunk_length(const char *content, size_t remaining)
{
    if (remaining <= MATCH_LOG_CHUNK_BYTES) {
        return remaining;
    }
    size_t size = MATCH_LOG_CHUNK_BYTES;
    /* A UTF-8 continuation byte belongs to a character starting before it. */
    while (size > 0U && ((unsigned char)content[size] & 0xC0U) == 0x80U) {
        --size;
    }
    return size;
}

void match_log_close(MatchLogStream *stream)
{
    if (stream != NULL) {
        sqlite3_free(stream->content);
        *stream = (MatchLogStream){ 0 };
    }
}

ProtocolErrorCode match_log_open(MatchLogStream *stream, SessionManager *sessions, Storage *st,
                                 uint64_t connection_id, int64_t match_id, int64_t request_id)
{
    if (stream == NULL || sessions == NULL || st == NULL || match_id <= 0 || request_id < -1) {
        return ERR_INVALID_REQUEST;
    }
    const Session *session = session_find_by_connection(sessions, connection_id);
    if (session == NULL) {
        return ERR_AUTH_REQUIRED;
    }
    if (stream->content != NULL) {
        return ERR_BUSY;
    }

    MatchLogStream log = { .match_id = match_id, .request_id = request_id };
    StorageStatus status = storage_export_log(st, match_id, session->user_id, &log.content, &log.length);
    switch (status) {
        case STORAGE_OK: break;
        case STORAGE_ERR_FORBIDDEN: return ERR_FORBIDDEN;
        case STORAGE_ERR_NOT_FOUND: return ERR_NOT_FOUND;
        case STORAGE_ERR_MATCH_ACTIVE: return ERR_BUSY;
        default: return ERR_STORAGE_ERROR;
    }

    for (size_t offset = 0U; offset < log.length; ++log.chunk_count) {
        size_t size = log_chunk_length(log.content + offset, log.length - offset);
        if (size == 0U) {
            match_log_close(&log);
            return ERR_STORAGE_ERROR;
        }
        offset += size;
    }
    *stream = log;
    return ERR_NONE;
}

static ProtocolStatus format_log_chunk(const MatchLogStream *stream, const char *request,
                                       char *json, size_t capacity)
{
    int prefix = snprintf(json, capacity, "{\"type\":\"LOG_CHUNK\",\"match_id\":%" PRId64
                          ",\"seq\":%zu%s,\"data\":\"", stream->match_id, stream->seq, request);
    if (prefix < 0 || (size_t)prefix + 2U >= capacity) {
        return PROTO_ERR_BUFFER_OVERFLOW;
    }

    char chunk[MATCH_LOG_CHUNK_BYTES + 1U];
    size_t size = log_chunk_length(stream->content + stream->offset, stream->length - stream->offset);
    memcpy(chunk, stream->content + stream->offset, size);
    chunk[size] = '\0';
    char *data = json + prefix;
    ProtocolStatus status = protocol_json_escape_string(chunk, data, capacity - (size_t)prefix - 2U);
    if (status == PROTO_OK) {
        memcpy(data + strlen(data), "\"}", sizeof("\"}"));
    }
    return status;
}

ProtocolStatus match_log_frame(const MatchLogStream *stream, uint8_t *out_frame,
                               size_t out_capacity, size_t *out_frame_len)
{
    if (stream == NULL || out_frame == NULL || out_frame_len == NULL) {
        return PROTO_ERR_INVALID_ARG;
    }
    *out_frame_len = 0U;
    if (stream->content == NULL) {
        return PROTO_OK;
    }

    char request[48] = "";
    if (stream->request_id >= 0) {
        snprintf(request, sizeof(request), ",\"request_id\":%" PRId64, stream->request_id);
    }

    /* A JSON escape can take up to six bytes per log byte. */
    char json[6U * MATCH_LOG_CHUNK_BYTES + 256U];
    if (!stream->began) {
        snprintf(json, sizeof(json), "{\"type\":\"LOG_BEGIN\",\"match_id\":%" PRId64
                 ",\"filename\":\"match_%" PRId64 ".txt\",\"total_bytes\":%zu,\"chunk_count\":%zu%s}",
                 stream->match_id, stream->match_id, stream->length, stream->chunk_count, request);
    } else if (stream->offset == stream->length) {
        snprintf(json, sizeof(json), "{\"type\":\"LOG_END\",\"match_id\":%" PRId64
                 ",\"total_bytes\":%zu,\"chunk_count\":%zu%s}",
                 stream->match_id, stream->length, stream->chunk_count, request);
    } else {
        ProtocolStatus status = format_log_chunk(stream, request, json, sizeof(json));
        if (status != PROTO_OK) {
            return status;
        }
    }

    return protocol_encode_frame(json, strlen(json), out_frame, out_capacity, out_frame_len);
}

void match_log_advance(MatchLogStream *stream)
{
    if (stream == NULL || stream->content == NULL) {
        return;
    }
    if (!stream->began) {
        stream->began = 1;
    } else if (stream->offset == stream->length) {
        match_log_close(stream);
    } else {
        stream->offset += log_chunk_length(stream->content + stream->offset, stream->length - stream->offset);
        stream->seq++;
    }
}
