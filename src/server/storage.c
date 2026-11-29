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

static void copy_col_text(sqlite3_stmt *stmt, int col, char *dst, size_t dst_size)
{
    if (dst == NULL || dst_size == 0U) {
        return;
    }
    const unsigned char *text = sqlite3_column_text(stmt, col);
    if (text == NULL) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, dst_size, "%s", (const char *)text);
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
