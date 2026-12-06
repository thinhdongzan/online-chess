#include "server/storage.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *STORAGE_SCHEMA_SQL =
    "CREATE TABLE IF NOT EXISTS users ("
    "  user_id       INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  username      TEXT    NOT NULL UNIQUE,"
    "  password_hash TEXT    NOT NULL,"
    "  score         INTEGER NOT NULL DEFAULT 0,"
    "  created_at    TEXT    NOT NULL"
    ");"
    "CREATE TABLE IF NOT EXISTS matches ("
    "  match_id          INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  white_user_id     INTEGER NOT NULL REFERENCES users(user_id),"
    "  black_user_id     INTEGER NOT NULL REFERENCES users(user_id),"
    "  white_ip          TEXT    NOT NULL,"
    "  black_ip          TEXT    NOT NULL,"
    "  started_at        TEXT    NOT NULL,"
    "  ended_at          TEXT,"
    "  status            TEXT    NOT NULL DEFAULT 'ACTIVE',"
    "  result            TEXT,"
    "  reason            TEXT,"
    "  white_score_delta INTEGER NOT NULL DEFAULT 0,"
    "  black_score_delta INTEGER NOT NULL DEFAULT 0,"
    "  CHECK (white_user_id != black_user_id)"
    ");"
    "CREATE TABLE IF NOT EXISTS moves ("
    "  match_id    INTEGER NOT NULL REFERENCES matches(match_id) ON DELETE CASCADE,"
    "  ply         INTEGER NOT NULL,"
    "  from_square TEXT    NOT NULL,"
    "  to_square   TEXT    NOT NULL,"
    "  promotion   TEXT    NOT NULL DEFAULT '',"
    "  move_flags  INTEGER NOT NULL DEFAULT 0,"
    "  played_at   TEXT    NOT NULL,"
    "  PRIMARY KEY (match_id, ply)"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_users_ranking ON users(score DESC, user_id ASC);"
    "CREATE INDEX IF NOT EXISTS idx_matches_status ON matches(status);";

static const char *column_text(sqlite3_stmt *stmt, int col)
{
    return (const char *)sqlite3_column_text(stmt, col);
}

static void copy_col_text(sqlite3_stmt *stmt, int col, char *dst, size_t dst_size)
{
    if (dst == NULL || dst_size == 0U) {
        return;
    }
    const char *text = column_text(stmt, col);
    if (text == NULL) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, dst_size, "%s", text);
}

static StorageStatus exec_simple_sql(sqlite3 *db, const char *sql)
{
    char *errmsg = NULL;
    int rc = sqlite3_exec(db, sql, NULL, NULL, &errmsg);
    if (errmsg != NULL) {
        sqlite3_free(errmsg);
    }
    return (rc == SQLITE_OK) ? STORAGE_OK : STORAGE_ERR_DB;
}

void storage_format_utc_now(char out_buf[STORAGE_TIMESTAMP_BUF_SIZE])
{
    if (out_buf == NULL) {
        return;
    }
    time_t now = time(NULL);
    struct tm tm_utc;
    memset(&tm_utc, 0, sizeof(tm_utc));
#ifdef _WIN32
    gmtime_s(&tm_utc, &now);
#else
    gmtime_r(&now, &tm_utc);
#endif
    strftime(out_buf, STORAGE_TIMESTAMP_BUF_SIZE, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
}

StorageStatus storage_init(Storage *st, const char *db_path)
{
    if (st == NULL || db_path == NULL || db_path[0] == '\0') {
        return STORAGE_ERR_INVALID_ARG;
    }

    st->db = NULL;

    int rc = sqlite3_open(db_path, &st->db);
    if (rc != SQLITE_OK || st->db == NULL) {
        if (st->db != NULL) {
            sqlite3_close(st->db);
            st->db = NULL;
        }
        return STORAGE_ERR_DB;
    }

    sqlite3_busy_timeout(st->db, 5000);

    if (exec_simple_sql(st->db, "PRAGMA foreign_keys = ON;") != STORAGE_OK ||
        exec_simple_sql(st->db, "PRAGMA journal_mode = WAL;") != STORAGE_OK ||
        exec_simple_sql(st->db, "PRAGMA synchronous = NORMAL;") != STORAGE_OK ||
        exec_simple_sql(st->db, STORAGE_SCHEMA_SQL) != STORAGE_OK) {
        sqlite3_close(st->db);
        st->db = NULL;
        return STORAGE_ERR_DB;
    }

    return STORAGE_OK;
}

void storage_close(Storage *st)
{
    if (st == NULL || st->db == NULL) {
        return;
    }
    sqlite3_close(st->db);
    st->db = NULL;
}

StorageStatus storage_create_user(Storage *st,
                                  const char *username,
                                  const char *password_hash,
                                  int64_t *out_user_id)
{
    if (st == NULL || st->db == NULL ||
        username == NULL || username[0] == '\0' ||
        password_hash == NULL || password_hash[0] == '\0') {
        return STORAGE_ERR_INVALID_ARG;
    }

    static const char *SQL =
        "INSERT INTO users (username, password_hash, score, created_at) "
        "VALUES (?, ?, 0, ?);";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return STORAGE_ERR_DB;
    }

    char created_at[STORAGE_TIMESTAMP_BUF_SIZE];
    storage_format_utc_now(created_at);

    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, password_hash, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, created_at, -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    int ext_rc = sqlite3_extended_errcode(st->db);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        if (rc == SQLITE_CONSTRAINT ||
            ext_rc == SQLITE_CONSTRAINT_UNIQUE) {
            return STORAGE_ERR_DUPLICATE;
        }
        return STORAGE_ERR_DB;
    }

    if (out_user_id != NULL) {
        *out_user_id = (int64_t)sqlite3_last_insert_rowid(st->db);
    }
    return STORAGE_OK;
}

static void populate_user_from_stmt(sqlite3_stmt *stmt, StorageUser *out_user)
{
    memset(out_user, 0, sizeof(*out_user));
    out_user->user_id = (int64_t)sqlite3_column_int64(stmt, 0);
    copy_col_text(stmt, 1, out_user->username, sizeof(out_user->username));
    copy_col_text(stmt, 2, out_user->password_hash, sizeof(out_user->password_hash));
    out_user->score = sqlite3_column_int(stmt, 3);
    copy_col_text(stmt, 4, out_user->created_at, sizeof(out_user->created_at));
}

StorageStatus storage_find_user_by_username(Storage *st,
                                            const char *username,
                                            StorageUser *out_user)
{
    if (st == NULL || st->db == NULL ||
        username == NULL || username[0] == '\0' || out_user == NULL) {
        return STORAGE_ERR_INVALID_ARG;
    }

    static const char *SQL =
        "SELECT user_id, username, password_hash, score, created_at "
        "FROM users WHERE username = ?;";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return STORAGE_ERR_DB;
    }

    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        populate_user_from_stmt(stmt, out_user);
        sqlite3_finalize(stmt);
        return STORAGE_OK;
    }

    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? STORAGE_ERR_NOT_FOUND : STORAGE_ERR_DB;
}

StorageStatus storage_find_user_by_id(Storage *st,
                                      int64_t user_id,
                                      StorageUser *out_user)
{
    if (st == NULL || st->db == NULL || user_id <= 0 || out_user == NULL) {
        return STORAGE_ERR_INVALID_ARG;
    }

    static const char *SQL =
        "SELECT user_id, username, password_hash, score, created_at "
        "FROM users WHERE user_id = ?;";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return STORAGE_ERR_DB;
    }

    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        populate_user_from_stmt(stmt, out_user);
        sqlite3_finalize(stmt);
        return STORAGE_OK;
    }

    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? STORAGE_ERR_NOT_FOUND : STORAGE_ERR_DB;
}

StorageStatus storage_update_user_score(Storage *st,
                                        int64_t user_id,
                                        int score_delta,
                                        int *out_new_score)
{
    if (st == NULL || st->db == NULL || user_id <= 0) {
        return STORAGE_ERR_INVALID_ARG;
    }

    static const char *SQL =
        "UPDATE users SET score = score + ? WHERE user_id = ?;";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return STORAGE_ERR_DB;
    }

    sqlite3_bind_int(stmt, 1, score_delta);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        return STORAGE_ERR_DB;
    }
    if (sqlite3_changes(st->db) == 0) {
        return STORAGE_ERR_NOT_FOUND;
    }

    if (out_new_score != NULL) {
        StorageUser user;
        StorageStatus find_st = storage_find_user_by_id(st, user_id, &user);
        if (find_st != STORAGE_OK) {
            return find_st;
        }
        *out_new_score = user.score;
    }

    return STORAGE_OK;
}

StorageStatus storage_get_user_rank(Storage *st,
                                    int64_t user_id,
                                    int *out_rank,
                                    int *out_score)
{
    if (st == NULL || st->db == NULL || user_id <= 0 || out_rank == NULL) {
        return STORAGE_ERR_INVALID_ARG;
    }

    StorageUser target;
    StorageStatus find_st = storage_find_user_by_id(st, user_id, &target);
    if (find_st != STORAGE_OK) {
        return find_st;
    }

    static const char *SQL =
        "SELECT 1 + COUNT(*) FROM users "
        "WHERE score > ? OR (score = ? AND user_id < ?);";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return STORAGE_ERR_DB;
    }

    sqlite3_bind_int(stmt, 1, target.score);
    sqlite3_bind_int(stmt, 2, target.score);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)target.user_id);

    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return STORAGE_ERR_DB;
    }

    *out_rank = sqlite3_column_int(stmt, 0);
    if (out_score != NULL) {
        *out_score = target.score;
    }
    sqlite3_finalize(stmt);
    return STORAGE_OK;
}

StorageStatus storage_get_ranking(Storage *st,
                                  StorageRankedUser *out_list,
                                  size_t max_items,
                                  size_t *out_count)
{
    if (st == NULL || st->db == NULL || out_count == NULL ||
        (max_items > 0U && out_list == NULL)) {
        return STORAGE_ERR_INVALID_ARG;
    }

    static const char *SQL =
        "SELECT user_id, username, score "
        "FROM users "
        "ORDER BY score DESC, user_id ASC "
        "LIMIT ?;";

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return STORAGE_ERR_DB;
    }

    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)max_items);

    size_t count = 0U;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        StorageRankedUser *entry = &out_list[count];
        memset(entry, 0, sizeof(*entry));
        entry->rank = (int)(count + 1U);
        entry->user_id = (int64_t)sqlite3_column_int64(stmt, 0);
        copy_col_text(stmt, 1, entry->username, sizeof(entry->username));
        entry->score = sqlite3_column_int(stmt, 2);
        count++;
    }

    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return STORAGE_ERR_DB;
    }

    *out_count = count;
    return STORAGE_OK;
}

StorageStatus storage_create_match(Storage *st,
                                   int64_t white_user_id,
                                   int64_t black_user_id,
                                   const char *white_ip,
                                   const char *black_ip,
                                   int64_t *out_match_id)
{
    if (st == NULL || st->db == NULL || white_user_id <= 0 || black_user_id <= 0 ||
        white_user_id == black_user_id ||
        white_ip == NULL || white_ip[0] == '\0' || strlen(white_ip) >= STORAGE_IP_BUF_SIZE ||
        black_ip == NULL || black_ip[0] == '\0' || strlen(black_ip) >= STORAGE_IP_BUF_SIZE) {
        return STORAGE_ERR_INVALID_ARG;
    }

    static const char *SQL =
        "INSERT INTO matches (white_user_id, black_user_id, white_ip, black_ip, started_at) "
        "VALUES (?, ?, ?, ?, ?);";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return STORAGE_ERR_DB;
    }

    char started_at[STORAGE_TIMESTAMP_BUF_SIZE];
    storage_format_utc_now(started_at);
    int rc = SQLITE_ERROR;
    if (sqlite3_bind_int64(stmt, 1, white_user_id) == SQLITE_OK &&
        sqlite3_bind_int64(stmt, 2, black_user_id) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 3, white_ip, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 4, black_ip, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 5, started_at, -1, SQLITE_STATIC) == SQLITE_OK) {
        rc = sqlite3_step(stmt);
    }
    int ext_rc = sqlite3_extended_errcode(st->db);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        return ext_rc == SQLITE_CONSTRAINT_FOREIGNKEY ? STORAGE_ERR_NOT_FOUND : STORAGE_ERR_DB;
    }
    if (sqlite3_changes(st->db) != 1) {
        return STORAGE_ERR_DB;
    }
    if (out_match_id != NULL) {
        *out_match_id = sqlite3_last_insert_rowid(st->db);
    }
    return STORAGE_OK;
}

static StorageStatus read_active_match(Storage *st, int64_t match_id, int64_t player_ids[2])
{
    static const char *SQL =
        "SELECT status = 'ACTIVE', white_user_id, black_user_id FROM matches WHERE match_id = ?;";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return STORAGE_ERR_DB;
    }

    sqlite3_bind_int64(stmt, 1, match_id);
    int rc = sqlite3_step(stmt);
    StorageStatus status = STORAGE_ERR_DB;
    if (rc == SQLITE_ROW) {
        status = sqlite3_column_int(stmt, 0) ? STORAGE_OK : STORAGE_ERR_MATCH_FINISHED;
        if (status == STORAGE_OK && player_ids != NULL) {
            player_ids[0] = sqlite3_column_int64(stmt, 1);
            player_ids[1] = sqlite3_column_int64(stmt, 2);
        }
    } else if (rc == SQLITE_DONE) {
        status = STORAGE_ERR_NOT_FOUND;
    }
    sqlite3_finalize(stmt);
    return status;
}

static int valid_storage_move(const StorageMove *move)
{
    return move != NULL && move->ply > 0 &&
           move->move.from_sq >= 0 && move->move.from_sq < CHESS_BOARD_SIZE &&
           move->move.to_sq >= 0 && move->move.to_sq < CHESS_BOARD_SIZE &&
           move->move.from_sq != move->move.to_sq &&
           (move->move.promotion == '\0' || strchr("qrbn", move->move.promotion) != NULL);
}

/* The caller holds a write transaction and has checked that the match is active. */
static StorageStatus insert_match_move(Storage *st, int64_t match_id,
                                       const StorageMove *move, const char *played_at)
{
    static const char *SQL =
        "INSERT INTO moves (match_id, ply, from_square, to_square, promotion, move_flags, played_at) "
        "SELECT ?1, ?2, ?3, ?4, ?5, ?6, ?7 "
        "WHERE ?2 = (SELECT COALESCE(MAX(ply), 0) + 1 FROM moves WHERE match_id = ?1);";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return STORAGE_ERR_DB;
    }

    char from[3], to[3], promotion[2] = { move->move.promotion, '\0' };
    chess_square_to_str(move->move.from_sq, from);
    chess_square_to_str(move->move.to_sq, to);
    int rc = SQLITE_ERROR;
    if (sqlite3_bind_int64(stmt, 1, match_id) == SQLITE_OK &&
        sqlite3_bind_int(stmt, 2, move->ply) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 3, from, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 4, to, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 5, promotion, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_int64(stmt, 6, move->move_flags) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 7, played_at, -1, SQLITE_STATIC) == SQLITE_OK) {
        rc = sqlite3_step(stmt);
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return STORAGE_ERR_DB;
    }
    return sqlite3_changes(st->db) == 1 ? STORAGE_OK : STORAGE_ERR_INVALID_PLY;
}

static StorageStatus end_match_transaction(Storage *st, StorageStatus status)
{
    if (status == STORAGE_OK) {
        status = exec_simple_sql(st->db, "COMMIT;");
    }
    if (status != STORAGE_OK && !sqlite3_get_autocommit(st->db)) {
        exec_simple_sql(st->db, "ROLLBACK;");
    }
    return status;
}

StorageStatus storage_append_move(Storage *st, int64_t match_id, const StorageMove *move)
{
    if (st == NULL || st->db == NULL || match_id <= 0 || !valid_storage_move(move)) {
        return STORAGE_ERR_INVALID_ARG;
    }

    StorageStatus status = exec_simple_sql(st->db, "BEGIN IMMEDIATE;");
    if (status != STORAGE_OK) {
        return status;
    }
    status = read_active_match(st, match_id, NULL);
    if (status == STORAGE_OK) {
        char played_at[STORAGE_TIMESTAMP_BUF_SIZE];
        storage_format_utc_now(played_at);
        status = insert_match_move(st, match_id, move, played_at);
    }
    return end_match_transaction(st, status);
}

static int match_score_delta(const char *result, const char *reason,
                             const StorageMove *last_move, int *out_white_delta)
{
    *out_white_delta = 0;
    if (strcmp(result, "ABORTED") == 0) {
        return last_move == NULL && strcmp(reason, "SERVER_RESTART") == 0;
    }
    if (strcmp(result, "DRAW") == 0) {
        return strcmp(reason, "STALEMATE") == 0 || strcmp(reason, "REPETITION") == 0 ||
               strcmp(reason, "FIFTY_MOVE") == 0 || strcmp(reason, "INSUFFICIENT_MATERIAL") == 0;
    }
    if (strcmp(result, "WHITE_WIN") == 0) {
        *out_white_delta = 3;
    } else if (strcmp(result, "BLACK_WIN") == 0) {
        *out_white_delta = -3;
    } else {
        return 0;
    }
    return strcmp(reason, "CHECKMATE") == 0 ||
           (last_move == NULL &&
            (strcmp(reason, "RESIGN") == 0 || strcmp(reason, "DISCONNECT") == 0));
}

static StorageStatus write_match_result(Storage *st, int64_t match_id, const char *result,
                                        const char *reason, const char *ended_at, int white_delta)
{
    static const char *SQL =
        "UPDATE matches SET status = ?, result = ?, reason = ?, ended_at = ?, "
        "white_score_delta = ?, black_score_delta = ? WHERE match_id = ? AND status = 'ACTIVE';";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return STORAGE_ERR_DB;
    }

    const char *status = strcmp(result, "ABORTED") == 0 ? "ABORTED" : "FINISHED";
    int rc = SQLITE_ERROR;
    if (sqlite3_bind_text(stmt, 1, status, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 2, result, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 3, reason, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 4, ended_at, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_int(stmt, 5, white_delta) == SQLITE_OK &&
        sqlite3_bind_int(stmt, 6, -white_delta) == SQLITE_OK &&
        sqlite3_bind_int64(stmt, 7, match_id) == SQLITE_OK) {
        rc = sqlite3_step(stmt);
    }
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE && sqlite3_changes(st->db) == 1 ? STORAGE_OK : STORAGE_ERR_DB;
}

static StorageStatus settle_user_score(Storage *st, int64_t user_id, int delta, int *out_score)
{
    if (delta != 0) {
        return storage_update_user_score(st, user_id, delta, out_score);
    }
    StorageUser user;
    StorageStatus status = storage_find_user_by_id(st, user_id, &user);
    if (status == STORAGE_OK) {
        *out_score = user.score;
    }
    return status;
}

StorageStatus storage_finalize_match(Storage *st,
                                     int64_t match_id,
                                     const char *result,
                                     const char *reason,
                                     const StorageMove *last_move,
                                     StorageSettlement *out_settlement)
{
    int white_delta;
    if (st == NULL || st->db == NULL || match_id <= 0 || result == NULL || reason == NULL ||
        (last_move != NULL && !valid_storage_move(last_move)) ||
        !match_score_delta(result, reason, last_move, &white_delta)) {
        return STORAGE_ERR_INVALID_ARG;
    }

    StorageStatus status = exec_simple_sql(st->db, "BEGIN IMMEDIATE;");
    if (status != STORAGE_OK) {
        return status;
    }

    int64_t player_ids[2];
    status = read_active_match(st, match_id, player_ids);
    char ended_at[STORAGE_TIMESTAMP_BUF_SIZE];
    storage_format_utc_now(ended_at);
    if (status == STORAGE_OK && last_move != NULL) {
        status = insert_match_move(st, match_id, last_move, ended_at);
    }
    if (status == STORAGE_OK) {
        status = write_match_result(st, match_id, result, reason, ended_at, white_delta);
    }

    StorageSettlement settlement = {
        .white_score_delta = white_delta,
        .black_score_delta = -white_delta
    };
    if (status == STORAGE_OK) {
        status = settle_user_score(st, player_ids[0], settlement.white_score_delta, &settlement.white_score);
    }
    if (status == STORAGE_OK) {
        status = settle_user_score(st, player_ids[1], settlement.black_score_delta, &settlement.black_score);
    }
    status = end_match_transaction(st, status);
    if (status == STORAGE_OK && out_settlement != NULL) {
        *out_settlement = settlement;
    }
    return status;
}

static void append_log_header(sqlite3_str *log, sqlite3_stmt *stmt, int64_t match_id)
{
    sqlite3_str_appendf(log,
        "Match: %lld\nWhite: %s (user_id=%lld, IP=%s)\nBlack: %s (user_id=%lld, IP=%s)\n"
        "Started at: %s\nEnded at: %s\nResult: %s\nReason: %s\n"
        "Score changes: White %+d, Black %+d\n",
        (long long)match_id,
        column_text(stmt, 2), (long long)sqlite3_column_int64(stmt, 1), column_text(stmt, 3),
        column_text(stmt, 5), (long long)sqlite3_column_int64(stmt, 4), column_text(stmt, 6),
        column_text(stmt, 7), column_text(stmt, 8), column_text(stmt, 9), column_text(stmt, 10),
        sqlite3_column_int(stmt, 11), sqlite3_column_int(stmt, 12));
    if (sqlite3_column_int(stmt, 13)) {
        sqlite3_str_appendall(log, "End time records when the server restart was detected.\n");
    }
    sqlite3_str_appendall(log, "Moves:\n");
}

StorageStatus storage_export_log(Storage *st,
                                  int64_t match_id,
                                  int64_t requester_user_id,
                                  char **out_log,
                                  size_t *out_len)
{
    if (st == NULL || st->db == NULL || match_id <= 0 || requester_user_id <= 0 ||
        out_log == NULL || out_len == NULL) {
        return STORAGE_ERR_INVALID_ARG;
    }
    *out_log = NULL;
    *out_len = 0U;

    /* One read snapshot for the header and all plies, including matches with no moves. */
    static const char *SQL =
        "SELECT m.status IN ('FINISHED', 'ABORTED'), m.white_user_id, w.username, m.white_ip, "
        "m.black_user_id, b.username, m.black_ip, m.started_at, m.ended_at, m.result, m.reason, "
        "m.white_score_delta, m.black_score_delta, m.status = 'ABORTED', "
        "v.ply, v.from_square, v.to_square, v.promotion "
        "FROM matches m JOIN users w ON w.user_id = m.white_user_id "
        "JOIN users b ON b.user_id = m.black_user_id "
        "LEFT JOIN moves v ON v.match_id = m.match_id WHERE m.match_id = ? ORDER BY v.ply;";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(st->db, SQL, -1, &stmt, NULL) != SQLITE_OK) {
        return STORAGE_ERR_DB;
    }

    sqlite3_bind_int64(stmt, 1, match_id);
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return rc == SQLITE_DONE ? STORAGE_ERR_NOT_FOUND : STORAGE_ERR_DB;
    }
    if (requester_user_id != sqlite3_column_int64(stmt, 1) &&
        requester_user_id != sqlite3_column_int64(stmt, 4)) {
        sqlite3_finalize(stmt);
        return STORAGE_ERR_FORBIDDEN;
    }
    if (!sqlite3_column_int(stmt, 0)) {
        sqlite3_finalize(stmt);
        return STORAGE_ERR_MATCH_ACTIVE;
    }

    sqlite3_str *log = sqlite3_str_new(st->db);
    append_log_header(log, stmt, match_id);
    do {
        if (sqlite3_column_type(stmt, 14) != SQLITE_NULL) {
            sqlite3_str_appendf(log, "%d. %s%s%s\n", sqlite3_column_int(stmt, 14),
                                column_text(stmt, 15), column_text(stmt, 16), column_text(stmt, 17));
        }
    } while ((rc = sqlite3_step(stmt)) == SQLITE_ROW);
    sqlite3_finalize(stmt);

    size_t len = (size_t)sqlite3_str_length(log);
    int log_rc = sqlite3_str_errcode(log);
    char *content = sqlite3_str_finish(log);
    if (rc != SQLITE_DONE || log_rc != SQLITE_OK || content == NULL) {
        sqlite3_free(content);
        return STORAGE_ERR_DB;
    }

    *out_log = content;
    *out_len = len;
    return STORAGE_OK;
}
