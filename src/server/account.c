#include "server/account.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

/* =========================================================================
 *  Embedded FIPS 180-4 SHA-256 + RFC 2104 HMAC-SHA256 + RFC 2898 PBKDF2
 *  (Zero external dependencies; portable across Linux/WSL, macOS, Windows)
 * ========================================================================= */

#define SHA256_BLOCK_SIZE  64U
#define SHA256_DIGEST_SIZE 32U
#define SALT_LEN_BYTES     16U

typedef struct {
    uint32_t state[8];
    uint64_t bit_count;
    uint8_t  buffer[SHA256_BLOCK_SIZE];
    size_t   buf_len;
} Sha256Ctx;

static const uint32_t SHA256_K[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

static uint32_t rotr32(uint32_t x, uint32_t n)
{
    return (x >> n) | (x << (32U - n));
}

static void sha256_transform(Sha256Ctx *ctx, const uint8_t block[SHA256_BLOCK_SIZE])
{
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7U) ^ rotr32(w[i - 15], 18U) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17U) ^ rotr32(w[i - 2], 19U) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0];
    uint32_t b = ctx->state[1];
    uint32_t c = ctx->state[2];
    uint32_t d = ctx->state[3];
    uint32_t e = ctx->state[4];
    uint32_t f = ctx->state[5];
    uint32_t g = ctx->state[6];
    uint32_t h = ctx->state[7];

    for (int i = 0; i < 64; ++i) {
        uint32_t s1 = rotr32(e, 6U) ^ rotr32(e, 11U) ^ rotr32(e, 25U);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + s1 + ch + SHA256_K[i] + w[i];
        uint32_t s0 = rotr32(a, 2U) ^ rotr32(a, 13U) ^ rotr32(a, 22U);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

static void sha256_init(Sha256Ctx *ctx)
{
    ctx->state[0] = 0x6a09e667U;
    ctx->state[1] = 0xbb67ae85U;
    ctx->state[2] = 0x3c6ef372U;
    ctx->state[3] = 0xa54ff53aU;
    ctx->state[4] = 0x510e527fU;
    ctx->state[5] = 0x9b05688cU;
    ctx->state[6] = 0x1f83d9abU;
    ctx->state[7] = 0x5be0cd19U;
    ctx->bit_count = 0ULL;
    ctx->buf_len = 0U;
}

static void sha256_update(Sha256Ctx *ctx, const uint8_t *data, size_t len)
{
    for (size_t i = 0U; i < len; ++i) {
        ctx->buffer[ctx->buf_len++] = data[i];
        if (ctx->buf_len == SHA256_BLOCK_SIZE) {
            sha256_transform(ctx, ctx->buffer);
            ctx->bit_count += 512ULL;
            ctx->buf_len = 0U;
        }
    }
}

static void sha256_final(Sha256Ctx *ctx, uint8_t digest[SHA256_DIGEST_SIZE])
{
    ctx->bit_count += (uint64_t)ctx->buf_len * 8ULL;
    ctx->buffer[ctx->buf_len++] = 0x80U;

    if (ctx->buf_len > 56U) {
        while (ctx->buf_len < SHA256_BLOCK_SIZE) {
            ctx->buffer[ctx->buf_len++] = 0U;
        }
        sha256_transform(ctx, ctx->buffer);
        ctx->buf_len = 0U;
    }

    while (ctx->buf_len < 56U) {
        ctx->buffer[ctx->buf_len++] = 0U;
    }

    for (int i = 7; i >= 0; --i) {
        ctx->buffer[56 + (7 - i)] = (uint8_t)((ctx->bit_count >> (i * 8)) & 0xFFU);
    }
    sha256_transform(ctx, ctx->buffer);

    for (int i = 0; i < 8; ++i) {
        digest[i * 4]     = (uint8_t)((ctx->state[i] >> 24) & 0xFFU);
        digest[i * 4 + 1] = (uint8_t)((ctx->state[i] >> 16) & 0xFFU);
        digest[i * 4 + 2] = (uint8_t)((ctx->state[i] >> 8)  & 0xFFU);
        digest[i * 4 + 3] = (uint8_t)(ctx->state[i]         & 0xFFU);
    }
}

static void hmac_sha256(const uint8_t *key, size_t key_len,
                        const uint8_t *msg, size_t msg_len,
                        uint8_t out[SHA256_DIGEST_SIZE])
{
    uint8_t key_block[SHA256_BLOCK_SIZE];
    memset(key_block, 0, sizeof(key_block));

    if (key_len > SHA256_BLOCK_SIZE) {
        Sha256Ctx kctx;
        sha256_init(&kctx);
        sha256_update(&kctx, key, key_len);
        sha256_final(&kctx, key_block);
    } else {
        memcpy(key_block, key, key_len);
    }

    uint8_t o_key_pad[SHA256_BLOCK_SIZE];
    uint8_t i_key_pad[SHA256_BLOCK_SIZE];
    for (size_t i = 0U; i < SHA256_BLOCK_SIZE; ++i) {
        o_key_pad[i] = (uint8_t)(key_block[i] ^ 0x5cU);
        i_key_pad[i] = (uint8_t)(key_block[i] ^ 0x36U);
    }

    uint8_t inner_hash[SHA256_DIGEST_SIZE];
    Sha256Ctx ictx;
    sha256_init(&ictx);
    sha256_update(&ictx, i_key_pad, SHA256_BLOCK_SIZE);
    sha256_update(&ictx, msg, msg_len);
    sha256_final(&ictx, inner_hash);

    Sha256Ctx octx;
    sha256_init(&octx);
    sha256_update(&octx, o_key_pad, SHA256_BLOCK_SIZE);
    sha256_update(&octx, inner_hash, SHA256_DIGEST_SIZE);
    sha256_final(&octx, out);
}

static void pbkdf2_hmac_sha256(const uint8_t *password, size_t password_len,
                               const uint8_t *salt, size_t salt_len,
                               uint32_t iterations,
                               uint8_t out_dk[SHA256_DIGEST_SIZE])
{
    uint8_t salt_block[SALT_LEN_BYTES + 4U];
    memcpy(salt_block, salt, salt_len);
    salt_block[salt_len]     = 0U;
    salt_block[salt_len + 1] = 0U;
    salt_block[salt_len + 2] = 0U;
    salt_block[salt_len + 3] = 1U; /* block index = 1 (32-byte dk) */

    uint8_t u[SHA256_DIGEST_SIZE];
    hmac_sha256(password, password_len, salt_block, salt_len + 4U, u);
    memcpy(out_dk, u, SHA256_DIGEST_SIZE);

    for (uint32_t iter = 1U; iter < iterations; ++iter) {
        hmac_sha256(password, password_len, u, SHA256_DIGEST_SIZE, u);
        for (size_t j = 0U; j < SHA256_DIGEST_SIZE; ++j) {
            out_dk[j] ^= u[j];
        }
    }
}

static void generate_random_salt(uint8_t salt[SALT_LEN_BYTES])
{
    static uint64_t fallback_counter = 1ULL;
    size_t filled = 0U;

#ifndef _WIN32
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        while (filled < SALT_LEN_BYTES) {
            ssize_t n = read(fd, salt + filled, SALT_LEN_BYTES - filled);
            if (n <= 0) {
                break;
            }
            filled += (size_t)n;
        }
        close(fd);
    }
#endif

    if (filled < SALT_LEN_BYTES) {
        uint64_t seed = (uint64_t)time(NULL) ^ ((uint64_t)(uintptr_t)salt) ^ (fallback_counter++ * 0x9e3779b97f4a7c15ULL);
#ifdef _WIN32
        seed ^= (uint64_t)GetTickCount64() << 16;
#endif
        for (size_t i = filled; i < SALT_LEN_BYTES; ++i) {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            salt[i] = (uint8_t)(seed & 0xFFU);
        }
    }
}

static void bytes_to_hex(const uint8_t *in, size_t len, char *out)
{
    static const char HEX[] = "0123456789abcdef";
    for (size_t i = 0U; i < len; ++i) {
        out[i * 2U]      = HEX[(in[i] >> 4) & 0x0FU];
        out[i * 2U + 1U] = HEX[in[i] & 0x0FU];
    }
    out[len * 2U] = '\0';
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

static int hex_to_bytes(const char *hex, uint8_t *out, size_t out_len)
{
    if (strlen(hex) != out_len * 2U) {
        return 0;
    }
    for (size_t i = 0U; i < out_len; ++i) {
        int hi = hex_nibble(hex[i * 2U]);
        int lo = hex_nibble(hex[i * 2U + 1U]);
        if (hi < 0 || lo < 0) {
            return 0;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 1;
}

static int constant_time_equal(const uint8_t *a, const uint8_t *b, size_t len)
{
    uint8_t diff = 0U;
    for (size_t i = 0U; i < len; ++i) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0U;
}

/* =========================================================================
 *  Validation and Password Hashing API
 * ========================================================================= */

int account_validate_username(const char *username)
{
    if (username == NULL) {
        return 0;
    }
    size_t len = strlen(username);
    if (len < ACCOUNT_USERNAME_MIN_LEN || len > ACCOUNT_USERNAME_MAX_LEN) {
        return 0;
    }
    for (size_t i = 0U; i < len; ++i) {
        unsigned char c = (unsigned char)username[i];
        int ok = (c >= 'A' && c <= 'Z') ||
                 (c >= 'a' && c <= 'z') ||
                 (c >= '0' && c <= '9') ||
                 (c == '_');
        if (!ok) {
            return 0;
        }
    }
    return 1;
}

int account_validate_password(const char *password)
{
    if (password == NULL) {
        return 0;
    }
    size_t len = strlen(password);
    return (len >= ACCOUNT_PASSWORD_MIN_LEN && len <= ACCOUNT_PASSWORD_MAX_LEN) ? 1 : 0;
}

AccountStatus account_hash_password(const char *password,
                                    char out_hash[STORAGE_PASSWORD_HASH_BUF_SIZE])
{
    if (password == NULL || out_hash == NULL) {
        return ACCOUNT_ERR_INVALID_ARG;
    }
    if (!account_validate_password(password)) {
        return ACCOUNT_ERR_INVALID_PASSWORD;
    }

    uint8_t salt[SALT_LEN_BYTES];
    uint8_t dk[SHA256_DIGEST_SIZE];
    generate_random_salt(salt);
    pbkdf2_hmac_sha256((const uint8_t *)password,
                       strlen(password),
                       salt,
                       SALT_LEN_BYTES,
                       ACCOUNT_PBKDF2_ITERATIONS,
                       dk);

    char salt_hex[SALT_LEN_BYTES * 2U + 1U];
    char dk_hex[SHA256_DIGEST_SIZE * 2U + 1U];
    bytes_to_hex(salt, SALT_LEN_BYTES, salt_hex);
    bytes_to_hex(dk, SHA256_DIGEST_SIZE, dk_hex);

    int written = snprintf(out_hash,
                           STORAGE_PASSWORD_HASH_BUF_SIZE,
                           "pbkdf2_sha256$%u$%s$%s",
                           (unsigned int)ACCOUNT_PBKDF2_ITERATIONS,
                           salt_hex,
                           dk_hex);
    if (written <= 0 || (size_t)written >= STORAGE_PASSWORD_HASH_BUF_SIZE) {
        return ACCOUNT_ERR_INVALID_ARG;
    }
    return ACCOUNT_OK;
}

int account_verify_password(const char *password, const char *stored_hash)
{
    if (password == NULL || stored_hash == NULL) {
        return 0;
    }

    const char *prefix = "pbkdf2_sha256$";
    size_t prefix_len = strlen(prefix);
    if (strncmp(stored_hash, prefix, prefix_len) != 0) {
        return 0;
    }

    const char *p_iter = stored_hash + prefix_len;
    char *p_end = NULL;
    unsigned long iterations = strtoul(p_iter, &p_end, 10);
    if (p_end == p_iter || *p_end != '$' || iterations == 0UL || iterations > 1000000UL) {
        return 0;
    }

    const char *p_salt = p_end + 1;
    const char *p_sep = strchr(p_salt, '$');
    if (p_sep == NULL || (size_t)(p_sep - p_salt) != SALT_LEN_BYTES * 2U) {
        return 0;
    }

    char salt_hex[SALT_LEN_BYTES * 2U + 1U];
    memcpy(salt_hex, p_salt, SALT_LEN_BYTES * 2U);
    salt_hex[SALT_LEN_BYTES * 2U] = '\0';

    const char *dk_hex = p_sep + 1;
    uint8_t salt[SALT_LEN_BYTES];
    uint8_t expected_dk[SHA256_DIGEST_SIZE];
    if (!hex_to_bytes(salt_hex, salt, SALT_LEN_BYTES) ||
        !hex_to_bytes(dk_hex, expected_dk, SHA256_DIGEST_SIZE)) {
        return 0;
    }

    uint8_t actual_dk[SHA256_DIGEST_SIZE];
    pbkdf2_hmac_sha256((const uint8_t *)password,
                       strlen(password),
                       salt,
                       SALT_LEN_BYTES,
                       (uint32_t)iterations,
                       actual_dk);

    return constant_time_equal(actual_dk, expected_dk, SHA256_DIGEST_SIZE);
}

/* =========================================================================
 *  Registration and Session Management (FR-01, FR-02, P-02)
 * ========================================================================= */

AccountStatus account_register(Storage *st,
                               const char *username,
                               const char *password,
                               int64_t *out_user_id)
{
    if (st == NULL || st->db == NULL || username == NULL || password == NULL) {
        return ACCOUNT_ERR_INVALID_ARG;
    }
    if (!account_validate_username(username)) {
        return ACCOUNT_ERR_INVALID_USERNAME;
    }
    if (!account_validate_password(password)) {
        return ACCOUNT_ERR_INVALID_PASSWORD;
    }

    char hash_buf[STORAGE_PASSWORD_HASH_BUF_SIZE];
    AccountStatus hash_st = account_hash_password(password, hash_buf);
    if (hash_st != ACCOUNT_OK) {
        return hash_st;
    }

    StorageStatus db_st = storage_create_user(st, username, hash_buf, out_user_id);
    if (db_st == STORAGE_ERR_DUPLICATE) {
        return ACCOUNT_ERR_DUPLICATE_USER;
    }
    if (db_st != STORAGE_OK) {
        return ACCOUNT_ERR_STORAGE;
    }
    return ACCOUNT_OK;
}

void session_manager_init(SessionManager *mgr)
{
    if (mgr == NULL) {
        return;
    }
    memset(mgr, 0, sizeof(*mgr));
}

size_t session_count(const SessionManager *mgr)
{
    if (mgr == NULL) {
        return 0U;
    }
    return mgr->active_count;
}

Session *session_find_by_connection(SessionManager *mgr, uint64_t connection_id)
{
    if (mgr == NULL || connection_id == 0U) {
        return NULL;
    }
    for (size_t i = 0U; i < ACCOUNT_MAX_SESSIONS; ++i) {
        if (mgr->slots[i].in_use && mgr->slots[i].connection_id == connection_id) {
            return &mgr->slots[i];
        }
    }
    return NULL;
}

Session *session_find_by_user_id(SessionManager *mgr, int64_t user_id)
{
    if (mgr == NULL || user_id <= 0) {
        return NULL;
    }
    for (size_t i = 0U; i < ACCOUNT_MAX_SESSIONS; ++i) {
        if (mgr->slots[i].in_use && mgr->slots[i].user_id == user_id) {
            return &mgr->slots[i];
        }
    }
    return NULL;
}

AccountStatus session_login(SessionManager *mgr,
                            Storage *st,
                            uint64_t connection_id,
                            const char *remote_ip,
                            const char *username,
                            const char *password,
                            Session **out_session)
{
    if (mgr == NULL || st == NULL || st->db == NULL ||
        connection_id == 0U || username == NULL || password == NULL) {
        return ACCOUNT_ERR_INVALID_ARG;
    }

    if (session_find_by_connection(mgr, connection_id) != NULL) {
        return ACCOUNT_ERR_ALREADY_ONLINE;
    }

    StorageUser user;
    StorageStatus find_st = storage_find_user_by_username(st, username, &user);
    if (find_st == STORAGE_ERR_NOT_FOUND) {
        return ACCOUNT_ERR_BAD_CREDENTIALS;
    }
    if (find_st != STORAGE_OK) {
        return ACCOUNT_ERR_STORAGE;
    }

    if (!account_verify_password(password, user.password_hash)) {
        return ACCOUNT_ERR_BAD_CREDENTIALS;
    }

    /* P-02: reject duplicate login for an already-online account */
    if (session_find_by_user_id(mgr, user.user_id) != NULL) {
        return ACCOUNT_ERR_ALREADY_ONLINE;
    }

    Session *slot = NULL;
    for (size_t i = 0U; i < ACCOUNT_MAX_SESSIONS; ++i) {
        if (!mgr->slots[i].in_use) {
            slot = &mgr->slots[i];
            break;
        }
    }
    if (slot == NULL) {
        return ACCOUNT_ERR_CAPACITY;
    }

    memset(slot, 0, sizeof(*slot));
    slot->in_use = 1;
    slot->connection_id = connection_id;
    slot->user_id = user.user_id;
    snprintf(slot->username, sizeof(slot->username), "%s", user.username);
    snprintf(slot->remote_ip, sizeof(slot->remote_ip), "%s",
             (remote_ip != NULL && remote_ip[0] != '\0') ? remote_ip : "0.0.0.0");
    slot->state = SESSION_ONLINE_IDLE;
    slot->active_match_id = 0;
    slot->pending_challenge_id = 0;

    mgr->active_count++;

    if (out_session != NULL) {
        *out_session = slot;
    }
    return ACCOUNT_OK;
}

AccountStatus session_logout(SessionManager *mgr, uint64_t connection_id)
{
    if (mgr == NULL || connection_id == 0U) {
        return ACCOUNT_ERR_INVALID_ARG;
    }

    Session *sess = session_find_by_connection(mgr, connection_id);
    if (sess == NULL) {
        return ACCOUNT_ERR_AUTH_REQUIRED;
    }

    /* P-02 / P-05: cannot logout while in an active match (must RESIGN first) */
    if (sess->state == SESSION_IN_MATCH) {
        return ACCOUNT_ERR_IN_MATCH;
    }

    memset(sess, 0, sizeof(*sess));
    if (mgr->active_count > 0U) {
        mgr->active_count--;
    }
    return ACCOUNT_OK;
}

void session_remove_by_connection(SessionManager *mgr, uint64_t connection_id)
{
    if (mgr == NULL || connection_id == 0U) {
        return;
    }
    Session *sess = session_find_by_connection(mgr, connection_id);
    if (sess == NULL) {
        return;
    }
    memset(sess, 0, sizeof(*sess));
    if (mgr->active_count > 0U) {
        mgr->active_count--;
    }
}

AccountStatus session_set_state(Session *sess,
                                SessionState new_state,
                                int64_t match_id)
{
    if (sess == NULL || !sess->in_use) {
        return ACCOUNT_ERR_INVALID_ARG;
    }
    if (new_state == SESSION_IN_MATCH) {
        if (match_id <= 0) {
            return ACCOUNT_ERR_INVALID_ARG;
        }
        sess->state = SESSION_IN_MATCH;
        sess->active_match_id = match_id;
        sess->pending_challenge_id = 0;
    } else if (new_state == SESSION_ONLINE_IDLE) {
        sess->state = SESSION_ONLINE_IDLE;
        sess->active_match_id = 0;
    } else {
        return ACCOUNT_ERR_INVALID_ARG;
    }
    return ACCOUNT_OK;
}

ProtocolErrorCode account_status_to_protocol_error(AccountStatus status)
{
    switch (status) {
        case ACCOUNT_OK:
            return ERR_NONE;
        case ACCOUNT_ERR_BAD_CREDENTIALS:
            return ERR_BAD_CREDENTIALS;
        case ACCOUNT_ERR_ALREADY_ONLINE:
            return ERR_ALREADY_ONLINE;
        case ACCOUNT_ERR_AUTH_REQUIRED:
            return ERR_AUTH_REQUIRED;
        case ACCOUNT_ERR_IN_MATCH:
            return ERR_BUSY;
        case ACCOUNT_ERR_STORAGE:
            return ERR_STORAGE_ERROR;
        case ACCOUNT_ERR_INVALID_ARG:
        case ACCOUNT_ERR_INVALID_USERNAME:
        case ACCOUNT_ERR_INVALID_PASSWORD:
        case ACCOUNT_ERR_DUPLICATE_USER:
        case ACCOUNT_ERR_CAPACITY:
        default:
            return ERR_INVALID_REQUEST;
    }
}
