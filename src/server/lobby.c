#include "server/lobby.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int abs_int(int v)
{
    return (v < 0) ? -v : v;
}

static void clear_pending_links(SessionManager *sessions, const Challenge *ch)
{
    if (sessions == NULL || ch == NULL) {
        return;
    }
    Session *s1 = session_find_by_user_id(sessions, ch->challenger_user_id);
    if (s1 != NULL && s1->pending_challenge_id == ch->challenge_id) {
        s1->pending_challenge_id = 0;
    }
    Session *s2 = session_find_by_user_id(sessions, ch->target_user_id);
    if (s2 != NULL && s2->pending_challenge_id == ch->challenge_id) {
        s2->pending_challenge_id = 0;
    }
}

static void close_challenge_slot(LobbyManager *lobby,
                                 SessionManager *sessions,
                                 Challenge *slot,
                                 ChallengeState final_state,
                                 Challenge *out_snapshot)
{
    slot->state = final_state;
    clear_pending_links(sessions, slot);
    if (out_snapshot != NULL) {
        *out_snapshot = *slot;
    }
    slot->in_use = 0;
    if (lobby->pending_count > 0U) {
        lobby->pending_count--;
    }
}

static int compare_ready_players_by_id(const void *a, const void *b)
{
    const LobbyReadyPlayer *pa = (const LobbyReadyPlayer *)a;
    const LobbyReadyPlayer *pb = (const LobbyReadyPlayer *)b;
    if (pa->user_id < pb->user_id) {
        return -1;
    }
    if (pa->user_id > pb->user_id) {
        return 1;
    }
    return 0;
}

void lobby_manager_init(LobbyManager *lobby)
{
    if (lobby == NULL) {
        return;
    }
    memset(lobby, 0, sizeof(*lobby));
    lobby->next_challenge_id = 1;
}

size_t lobby_pending_count(const LobbyManager *lobby)
{
    if (lobby == NULL) {
        return 0U;
    }
    return lobby->pending_count;
}

Challenge *lobby_find_challenge(LobbyManager *lobby, int64_t challenge_id)
{
    if (lobby == NULL || challenge_id <= 0) {
        return NULL;
    }
    for (size_t i = 0U; i < LOBBY_MAX_CHALLENGES; ++i) {
        if (lobby->slots[i].in_use && lobby->slots[i].challenge_id == challenge_id) {
            return &lobby->slots[i];
        }
    }
    return NULL;
}

LobbyStatus lobby_list_ready(SessionManager *sessions,
                             Storage *st,
                             uint64_t requester_conn_id,
                             int64_t after_user_id,
                             size_t limit,
                             LobbyReadyPlayer *out_players,
                             size_t *out_count,
                             int *out_has_more,
                             int64_t *out_next_after_user_id)
{
    if (sessions == NULL || st == NULL || st->db == NULL ||
        out_players == NULL || out_count == NULL) {
        return LOBBY_ERR_INVALID_ARG;
    }
    if (session_find_by_connection(sessions, requester_conn_id) == NULL) {
        return LOBBY_ERR_AUTH_REQUIRED;
    }

    size_t page_limit = (limit == 0U || limit > LOBBY_PAGE_MAX_ITEMS)
                            ? LOBBY_PAGE_MAX_ITEMS
                            : limit;

    LobbyReadyPlayer all_ready[ACCOUNT_MAX_SESSIONS];
    size_t total_ready = 0U;

    for (size_t i = 0U; i < ACCOUNT_MAX_SESSIONS; ++i) {
        const Session *sess = &sessions->slots[i];
        if (!sess->in_use || sess->state != SESSION_ONLINE_IDLE) {
            continue;
        }
        if (after_user_id > 0 && sess->user_id <= after_user_id) {
            continue;
        }

        int rank = 0;
        int score = 0;
        StorageStatus rank_st = storage_get_user_rank(st, sess->user_id, &rank, &score);
        if (rank_st != STORAGE_OK) {
            return LOBBY_ERR_STORAGE;
        }

        LobbyReadyPlayer *entry = &all_ready[total_ready++];
        memset(entry, 0, sizeof(*entry));
        entry->user_id = sess->user_id;
        snprintf(entry->username, sizeof(entry->username), "%s", sess->username);
        entry->score = score;
        entry->rank = rank;
        entry->has_pending_challenge = (sess->pending_challenge_id != 0) ? 1 : 0;
    }

    if (total_ready > 1U) {
        qsort(all_ready, total_ready, sizeof(LobbyReadyPlayer), compare_ready_players_by_id);
    }

    size_t emit_count = (total_ready > page_limit) ? page_limit : total_ready;
    if (emit_count > 0U) {
        memcpy(out_players, all_ready, emit_count * sizeof(LobbyReadyPlayer));
    }

    *out_count = emit_count;
    if (out_has_more != NULL) {
        *out_has_more = (total_ready > page_limit) ? 1 : 0;
    }
    if (out_next_after_user_id != NULL) {
        *out_next_after_user_id = (emit_count > 0U && total_ready > page_limit)
                                      ? all_ready[emit_count - 1U].user_id
                                      : 0;
    }

    return LOBBY_OK;
}

LobbyStatus lobby_challenge_create(LobbyManager *lobby,
                                   SessionManager *sessions,
                                   Storage *st,
                                   uint64_t challenger_conn_id,
                                   int64_t target_user_id,
                                   uint64_t now_ms,
                                   Challenge *out_challenge)
{
    if (lobby == NULL || sessions == NULL || st == NULL || st->db == NULL ||
        target_user_id <= 0) {
        return LOBBY_ERR_INVALID_ARG;
    }

    Session *challenger = session_find_by_connection(sessions, challenger_conn_id);
    if (challenger == NULL) {
        return LOBBY_ERR_AUTH_REQUIRED;
    }
    if (challenger->user_id == target_user_id) {
        return LOBBY_ERR_INVALID_ARG;
    }

    /* Expire any timed-out challenges before checking busy state */
    (void)lobby_expire_challenges(lobby, sessions, now_ms, NULL, 0U);

    if (challenger->state != SESSION_ONLINE_IDLE || challenger->pending_challenge_id != 0) {
        return LOBBY_ERR_BUSY;
    }

    Session *target = session_find_by_user_id(sessions, target_user_id);
    if (target == NULL) {
        return LOBBY_ERR_NOT_FOUND;
    }
    if (target->state != SESSION_ONLINE_IDLE || target->pending_challenge_id != 0) {
        return LOBBY_ERR_BUSY;
    }

    /* FR-05 & P-01: abs(rank_a - rank_b) <= 10 */
    int rank_a = 0;
    int rank_b = 0;
    if (storage_get_user_rank(st, challenger->user_id, &rank_a, NULL) != STORAGE_OK ||
        storage_get_user_rank(st, target->user_id, &rank_b, NULL) != STORAGE_OK) {
        return LOBBY_ERR_STORAGE;
    }
    if (abs_int(rank_a - rank_b) > LOBBY_MAX_RANK_DISTANCE) {
        return LOBBY_ERR_RANK_DISTANCE;
    }

    Challenge *slot = NULL;
    for (size_t i = 0U; i < LOBBY_MAX_CHALLENGES; ++i) {
        if (!lobby->slots[i].in_use) {
            slot = &lobby->slots[i];
            break;
        }
    }
    if (slot == NULL) {
        return LOBBY_ERR_CAPACITY;
    }

    memset(slot, 0, sizeof(*slot));
    slot->in_use = 1;
    slot->challenge_id = lobby->next_challenge_id++;
    slot->challenger_user_id = challenger->user_id;
    slot->target_user_id = target->user_id;
    snprintf(slot->challenger_username, sizeof(slot->challenger_username), "%s", challenger->username);
    snprintf(slot->target_username, sizeof(slot->target_username), "%s", target->username);
    slot->created_at_ms = now_ms;
    slot->expires_at_ms = now_ms + LOBBY_CHALLENGE_TIMEOUT_MS;
    slot->state = CHALLENGE_PENDING;

    challenger->pending_challenge_id = slot->challenge_id;
    target->pending_challenge_id = slot->challenge_id;
    lobby->pending_count++;

    if (out_challenge != NULL) {
        *out_challenge = *slot;
    }
    return LOBBY_OK;
}

LobbyStatus lobby_challenge_respond(LobbyManager *lobby,
                                    SessionManager *sessions,
                                    Storage *st,
                                    uint64_t responder_conn_id,
                                    int64_t challenge_id,
                                    int accept,
                                    uint64_t now_ms,
                                    Challenge *out_challenge)
{
    if (lobby == NULL || sessions == NULL || st == NULL || st->db == NULL ||
        challenge_id <= 0) {
        return LOBBY_ERR_INVALID_ARG;
    }

    Session *responder = session_find_by_connection(sessions, responder_conn_id);
    if (responder == NULL) {
        return LOBBY_ERR_AUTH_REQUIRED;
    }

    Challenge *slot = lobby_find_challenge(lobby, challenge_id);
    if (slot == NULL || slot->state != CHALLENGE_PENDING) {
        return LOBBY_ERR_NOT_FOUND;
    }

    /* Only the challenged target may accept or decline */
    if (slot->target_user_id != responder->user_id) {
        return LOBBY_ERR_FORBIDDEN;
    }

    /* Check monotonic 60s timeout even before accept/decline (P-03) */
    if (now_ms >= slot->expires_at_ms) {
        close_challenge_slot(lobby, sessions, slot, CHALLENGE_EXPIRED, out_challenge);
        return LOBBY_ERR_EXPIRED;
    }

    if (!accept) {
        close_challenge_slot(lobby, sessions, slot, CHALLENGE_DECLINED, out_challenge);
        return LOBBY_OK;
    }

    /* Re-verify both players are online, idle, and still within 10 ranks (P-03) */
    Session *challenger = session_find_by_user_id(sessions, slot->challenger_user_id);
    if (challenger == NULL || challenger->state != SESSION_ONLINE_IDLE ||
        responder->state != SESSION_ONLINE_IDLE) {
        close_challenge_slot(lobby, sessions, slot, CHALLENGE_CANCELLED, out_challenge);
        return LOBBY_ERR_BUSY;
    }

    int rank_a = 0;
    int rank_b = 0;
    if (storage_get_user_rank(st, challenger->user_id, &rank_a, NULL) != STORAGE_OK ||
        storage_get_user_rank(st, responder->user_id, &rank_b, NULL) != STORAGE_OK) {
        close_challenge_slot(lobby, sessions, slot, CHALLENGE_CANCELLED, out_challenge);
        return LOBBY_ERR_STORAGE;
    }
    if (abs_int(rank_a - rank_b) > LOBBY_MAX_RANK_DISTANCE) {
        close_challenge_slot(lobby, sessions, slot, CHALLENGE_CANCELLED, out_challenge);
        return LOBBY_ERR_RANK_DISTANCE;
    }

    close_challenge_slot(lobby, sessions, slot, CHALLENGE_ACCEPTED, out_challenge);
    return LOBBY_OK;
}

size_t lobby_expire_challenges(LobbyManager *lobby,
                               SessionManager *sessions,
                               uint64_t now_ms,
                               Challenge *out_expired,
                               size_t max_expired)
{
    if (lobby == NULL) {
        return 0U;
    }

    size_t expired_count = 0U;
    for (size_t i = 0U; i < LOBBY_MAX_CHALLENGES; ++i) {
        Challenge *slot = &lobby->slots[i];
        if (!slot->in_use || slot->state != CHALLENGE_PENDING) {
            continue;
        }
        if (now_ms >= slot->expires_at_ms) {
            Challenge snapshot;
            close_challenge_slot(lobby, sessions, slot, CHALLENGE_EXPIRED, &snapshot);
            if (out_expired != NULL && expired_count < max_expired) {
                out_expired[expired_count] = snapshot;
            }
            expired_count++;
        }
    }
    return expired_count;
}

int lobby_cancel_for_user(LobbyManager *lobby,
                          SessionManager *sessions,
                          int64_t user_id,
                          Challenge *out_cancelled)
{
    if (lobby == NULL || user_id <= 0) {
        return 0;
    }

    for (size_t i = 0U; i < LOBBY_MAX_CHALLENGES; ++i) {
        Challenge *slot = &lobby->slots[i];
        if (!slot->in_use || slot->state != CHALLENGE_PENDING) {
            continue;
        }
        if (slot->challenger_user_id == user_id || slot->target_user_id == user_id) {
            close_challenge_slot(lobby, sessions, slot, CHALLENGE_CANCELLED, out_cancelled);
            return 1;
        }
    }
    return 0;
}

ProtocolErrorCode lobby_status_to_protocol_error(LobbyStatus status)
{
    switch (status) {
        case LOBBY_OK:
            return ERR_NONE;
        case LOBBY_ERR_AUTH_REQUIRED:
            return ERR_AUTH_REQUIRED;
        case LOBBY_ERR_NOT_FOUND:
            return ERR_NOT_FOUND;
        case LOBBY_ERR_FORBIDDEN:
            return ERR_FORBIDDEN;
        case LOBBY_ERR_BUSY:
            return ERR_BUSY;
        case LOBBY_ERR_RANK_DISTANCE:
            return ERR_RANK_DISTANCE;
        case LOBBY_ERR_EXPIRED:
            return ERR_CHALLENGE_EXPIRED;
        case LOBBY_ERR_STORAGE:
            return ERR_STORAGE_ERROR;
        case LOBBY_ERR_INVALID_ARG:
        case LOBBY_ERR_CAPACITY:
        default:
            return ERR_INVALID_REQUEST;
    }
}
