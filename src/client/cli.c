#include "client/cli.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define CLI_MKDIR(path) _mkdir(path)
#else
#define CLI_MKDIR(path) mkdir((path), 0755)
#endif

static void set_feedback(char *buf, size_t cap, const char *msg)
{
    if (buf == NULL || cap == 0U) {
        return;
    }
    if (msg == NULL) {
        buf[0] = '\0';
        return;
    }
    snprintf(buf, cap, "%s", msg);
}

static int parse_positive_i64(const char *s, int64_t *out_val)
{
    if (s == NULL || s[0] == '\0' || out_val == NULL) {
        return 0;
    }
    if (s[0] == '-' || s[0] == '+') {
        return 0;
    }
    errno = 0;
    char *end = NULL;
    long long v = strtoll(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v <= 0) {
        return 0;
    }
    *out_val = (int64_t)v;
    return 1;
}

static int parse_nonneg_i64(const char *s, int64_t *out_val)
{
    if (s == NULL || s[0] == '\0' || out_val == NULL) {
        return 0;
    }
    if (s[0] == '-' || s[0] == '+') {
        return 0;
    }
    errno = 0;
    char *end = NULL;
    long long v = strtoll(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v < 0) {
        return 0;
    }
    *out_val = (int64_t)v;
    return 1;
}

static int is_valid_square_str(const char *sq)
{
    if (sq == NULL) {
        return 0;
    }
    return (sq[0] >= 'a' && sq[0] <= 'h' &&
            sq[1] >= '1' && sq[1] <= '8' &&
            sq[2] == '\0') ? 1 : 0;
}

static int is_valid_promo_str(const char *p)
{
    if (p == NULL || p[1] != '\0') {
        return 0;
    }
    return (p[0] == 'q' || p[0] == 'r' || p[0] == 'b' || p[0] == 'n') ? 1 : 0;
}

static CliInputStatus encode_json_frame(const char *json,
                                        uint8_t *out_frame,
                                        size_t out_frame_cap,
                                        size_t *out_frame_len,
                                        char *out_feedback,
                                        size_t out_feedback_cap)
{
    if (out_frame == NULL || out_frame_len == NULL) {
        set_feedback(out_feedback, out_feedback_cap, "Internal output buffer error");
        return CLI_INPUT_ERR_BUFFER;
    }
    ProtocolStatus st = protocol_encode_frame(json,
                                              strlen(json),
                                              out_frame,
                                              out_frame_cap,
                                              out_frame_len);
    if (st != PROTO_OK) {
        set_feedback(out_feedback, out_feedback_cap, "Failed to encode request frame");
        return CLI_INPUT_ERR_BUFFER;
    }
    return CLI_INPUT_SEND_FRAME;
}

void cli_state_init(CliState *state, const char *log_dir)
{
    if (state == NULL) {
        return;
    }
    memset(state, 0, sizeof(*state));
    state->next_request_id = 1;
    snprintf(state->log_dir, sizeof(state->log_dir), "%s",
             (log_dir != NULL && log_dir[0] != '\0') ? log_dir : "logs");
}

void cli_state_cleanup(CliState *state)
{
    if (state == NULL) {
        return;
    }
    if (state->log_dl.fp != NULL) {
        fclose(state->log_dl.fp);
        state->log_dl.fp = NULL;
    }
    if (state->log_dl.active && state->log_dl.temp_path[0] != '\0') {
        (void)remove(state->log_dl.temp_path);
    }
    memset(&state->log_dl, 0, sizeof(state->log_dl));
}

static size_t split_tokens(char *buf, char *tokens[], size_t max_tokens)
{
    size_t count = 0U;
    char *p = buf;

    while (*p != '\0' && count < max_tokens) {
        while (*p != '\0' && isspace((unsigned char)*p)) {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        tokens[count++] = p;
        while (*p != '\0' && !isspace((unsigned char)*p)) {
            p++;
        }
        if (*p != '\0') {
            *p++ = '\0';
        }
    }
    return count;
}

CliInputStatus cli_handle_input(CliState *state,
                                const char *line,
                                uint8_t *out_frame,
                                size_t out_frame_cap,
                                size_t *out_frame_len,
                                char *out_feedback,
                                size_t out_feedback_cap)
{
    if (out_frame_len != NULL) {
        *out_frame_len = 0U;
    }
    set_feedback(out_feedback, out_feedback_cap, "");

    if (state == NULL || line == NULL) {
        set_feedback(out_feedback, out_feedback_cap, "Invalid arguments");
        return CLI_INPUT_ERR_SYNTAX;
    }

    char copy[512];
    size_t line_len = strlen(line);
    if (line_len >= sizeof(copy)) {
        set_feedback(out_feedback, out_feedback_cap, "Command line too long");
        return CLI_INPUT_ERR_SYNTAX;
    }
    memcpy(copy, line, line_len + 1U);

    char *tok[6];
    size_t argc = split_tokens(copy, tok, 6U);
    if (argc == 0U) {
        return CLI_INPUT_LOCAL_ONLY;
    }

    const char *cmd = tok[0];
    char json[1024];

    if (strcmp(cmd, "help") == 0) {
        set_feedback(out_feedback, out_feedback_cap,
                     "Commands:\n"
                     "  register <username> <password>\n"
                     "  login <username> <password>\n"
                     "  logout\n"
                     "  list [after_user_id] [limit]\n"
                     "  challenge <target_user_id>\n"
                     "  accept <challenge_id>\n"
                     "  decline <challenge_id>\n"
                     "  move <from> <to> [q|r|b|n]\n"
                     "  resign\n"
                     "  history [before_match_id] [limit]\n"
                     "  log <match_id>\n"
                     "  help | quit");
        return CLI_INPUT_LOCAL_ONLY;
    }

    if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "exit") == 0) {
        state->quit_requested = 1;
        set_feedback(out_feedback, out_feedback_cap, "Exiting client...");
        return CLI_INPUT_LOCAL_ONLY;
    }

    if (strcmp(cmd, "register") == 0 || strcmp(cmd, "login") == 0) {
        if (argc != 3U) {
            set_feedback(out_feedback, out_feedback_cap,
                         "Usage: register|login <username> <password>");
            return CLI_INPUT_ERR_SYNTAX;
        }
        char esc_user[128];
        char esc_pass[320];
        if (protocol_json_escape_string(tok[1], esc_user, sizeof(esc_user)) != PROTO_OK ||
            protocol_json_escape_string(tok[2], esc_pass, sizeof(esc_pass)) != PROTO_OK) {
            set_feedback(out_feedback, out_feedback_cap, "Username or password too long");
            return CLI_INPUT_ERR_SYNTAX;
        }
        int64_t req_id = state->next_request_id++;
        const char *msg_type = (strcmp(cmd, "register") == 0) ? "REGISTER" : "LOGIN";
        if (strcmp(cmd, "login") == 0) {
            state->pending_login_req_id = req_id;
        }
        snprintf(json, sizeof(json),
                 "{\"type\":\"%s\",\"request_id\":%" PRId64
                 ",\"username\":\"%s\",\"password\":\"%s\"}",
                 msg_type, req_id, esc_user, esc_pass);
        return encode_json_frame(json, out_frame, out_frame_cap, out_frame_len,
                                 out_feedback, out_feedback_cap);
    }

    if (strcmp(cmd, "logout") == 0) {
        if (argc != 1U) {
            set_feedback(out_feedback, out_feedback_cap, "Usage: logout");
            return CLI_INPUT_ERR_SYNTAX;
        }
        int64_t req_id = state->next_request_id++;
        state->pending_logout_req_id = req_id;
        snprintf(json, sizeof(json),
                 "{\"type\":\"LOGOUT\",\"request_id\":%" PRId64 "}", req_id);
        return encode_json_frame(json, out_frame, out_frame_cap, out_frame_len,
                                 out_feedback, out_feedback_cap);
    }

    if (strcmp(cmd, "list") == 0) {
        int64_t after_id = 0;
        int64_t limit = 50;
        if (argc > 3U) {
            set_feedback(out_feedback, out_feedback_cap, "Usage: list [after_user_id] [limit]");
            return CLI_INPUT_ERR_SYNTAX;
        }
        if (argc >= 2U && !parse_nonneg_i64(tok[1], &after_id)) {
            set_feedback(out_feedback, out_feedback_cap, "Invalid after_user_id");
            return CLI_INPUT_ERR_SYNTAX;
        }
        if (argc == 3U && (!parse_positive_i64(tok[2], &limit) || limit > 50)) {
            set_feedback(out_feedback, out_feedback_cap, "Invalid limit (1..50)");
            return CLI_INPUT_ERR_SYNTAX;
        }
        int64_t req_id = state->next_request_id++;
        snprintf(json, sizeof(json),
                 "{\"type\":\"LIST_READY\",\"request_id\":%" PRId64
                 ",\"after_user_id\":%" PRId64 ",\"limit\":%" PRId64 "}",
                 req_id, after_id, limit);
        return encode_json_frame(json, out_frame, out_frame_cap, out_frame_len,
                                 out_feedback, out_feedback_cap);
    }

    if (strcmp(cmd, "challenge") == 0) {
        int64_t target_uid = 0;
        if (argc != 2U || !parse_positive_i64(tok[1], &target_uid)) {
            set_feedback(out_feedback, out_feedback_cap, "Usage: challenge <target_user_id>");
            return CLI_INPUT_ERR_SYNTAX;
        }
        if (state->logged_in && target_uid == state->user_id) {
            set_feedback(out_feedback, out_feedback_cap, "Cannot challenge yourself");
            return CLI_INPUT_ERR_STATE;
        }
        int64_t req_id = state->next_request_id++;
        snprintf(json, sizeof(json),
                 "{\"type\":\"CHALLENGE\",\"request_id\":%" PRId64
                 ",\"target_user_id\":%" PRId64 "}",
                 req_id, target_uid);
        return encode_json_frame(json, out_frame, out_frame_cap, out_frame_len,
                                 out_feedback, out_feedback_cap);
    }

    if (strcmp(cmd, "accept") == 0 || strcmp(cmd, "decline") == 0) {
        int64_t challenge_id = 0;
        if (argc != 2U || !parse_positive_i64(tok[1], &challenge_id)) {
            set_feedback(out_feedback, out_feedback_cap,
                         "Usage: accept|decline <challenge_id>");
            return CLI_INPUT_ERR_SYNTAX;
        }
        int accept = (strcmp(cmd, "accept") == 0) ? 1 : 0;
        int64_t req_id = state->next_request_id++;
        snprintf(json, sizeof(json),
                 "{\"type\":\"CHALLENGE_REPLY\",\"request_id\":%" PRId64
                 ",\"challenge_id\":%" PRId64 ",\"accept\":%s}",
                 req_id, challenge_id, accept ? "true" : "false");
        return encode_json_frame(json, out_frame, out_frame_cap, out_frame_len,
                                 out_feedback, out_feedback_cap);
    }

    if (strcmp(cmd, "move") == 0) {
        if (argc != 3U && argc != 4U) {
            set_feedback(out_feedback, out_feedback_cap, "Usage: move <from> <to> [q|r|b|n]");
            return CLI_INPUT_ERR_SYNTAX;
        }
        if (!state->in_match || state->active_match_id <= 0) {
            set_feedback(out_feedback, out_feedback_cap, "You are not currently in a match");
            return CLI_INPUT_ERR_STATE;
        }
        if (!is_valid_square_str(tok[1]) || !is_valid_square_str(tok[2])) {
            set_feedback(out_feedback, out_feedback_cap,
                         "Squares must be in a1..h8 format (e.g. e2 e4)");
            return CLI_INPUT_ERR_SYNTAX;
        }
        if (argc == 4U && !is_valid_promo_str(tok[3])) {
            set_feedback(out_feedback, out_feedback_cap,
                         "Promotion must be one of: q, r, b, n");
            return CLI_INPUT_ERR_SYNTAX;
        }

        int64_t req_id = state->next_request_id++;
        if (argc == 4U) {
            snprintf(json, sizeof(json),
                     "{\"type\":\"MOVE\",\"request_id\":%" PRId64
                     ",\"match_id\":%" PRId64 ",\"expected_ply\":%d"
                     ",\"from\":\"%s\",\"to\":\"%s\",\"promotion\":\"%s\"}",
                     req_id, state->active_match_id, state->active_ply,
                     tok[1], tok[2], tok[3]);
        } else {
            snprintf(json, sizeof(json),
                     "{\"type\":\"MOVE\",\"request_id\":%" PRId64
                     ",\"match_id\":%" PRId64 ",\"expected_ply\":%d"
                     ",\"from\":\"%s\",\"to\":\"%s\"}",
                     req_id, state->active_match_id, state->active_ply,
                     tok[1], tok[2]);
        }
        return encode_json_frame(json, out_frame, out_frame_cap, out_frame_len,
                                 out_feedback, out_feedback_cap);
    }

    if (strcmp(cmd, "resign") == 0) {
        if (argc != 1U) {
            set_feedback(out_feedback, out_feedback_cap, "Usage: resign");
            return CLI_INPUT_ERR_SYNTAX;
        }
        if (!state->in_match || state->active_match_id <= 0) {
            set_feedback(out_feedback, out_feedback_cap, "You are not currently in a match");
            return CLI_INPUT_ERR_STATE;
        }
        int64_t req_id = state->next_request_id++;
        snprintf(json, sizeof(json),
                 "{\"type\":\"RESIGN\",\"request_id\":%" PRId64
                 ",\"match_id\":%" PRId64 "}",
                 req_id, state->active_match_id);
        return encode_json_frame(json, out_frame, out_frame_cap, out_frame_len,
                                 out_feedback, out_feedback_cap);
    }

    if (strcmp(cmd, "history") == 0) {
        int64_t before_mid = 0;
        int64_t limit = 50;
        if (argc > 3U) {
            set_feedback(out_feedback, out_feedback_cap,
                         "Usage: history [before_match_id] [limit]");
            return CLI_INPUT_ERR_SYNTAX;
        }
        if (argc >= 2U && !parse_nonneg_i64(tok[1], &before_mid)) {
            set_feedback(out_feedback, out_feedback_cap, "Invalid before_match_id");
            return CLI_INPUT_ERR_SYNTAX;
        }
        if (argc == 3U && (!parse_positive_i64(tok[2], &limit) || limit > 50)) {
            set_feedback(out_feedback, out_feedback_cap, "Invalid limit (1..50)");
            return CLI_INPUT_ERR_SYNTAX;
        }
        int64_t req_id = state->next_request_id++;
        snprintf(json, sizeof(json),
                 "{\"type\":\"HISTORY\",\"request_id\":%" PRId64
                 ",\"before_match_id\":%" PRId64 ",\"limit\":%" PRId64 "}",
                 req_id, before_mid, limit);
        return encode_json_frame(json, out_frame, out_frame_cap, out_frame_len,
                                 out_feedback, out_feedback_cap);
    }

    if (strcmp(cmd, "log") == 0) {
        int64_t match_id = 0;
        if (argc != 2U || !parse_positive_i64(tok[1], &match_id)) {
            set_feedback(out_feedback, out_feedback_cap, "Usage: log <match_id>");
            return CLI_INPUT_ERR_SYNTAX;
        }
        int64_t req_id = state->next_request_id++;
        snprintf(json, sizeof(json),
                 "{\"type\":\"GET_LOG\",\"request_id\":%" PRId64
                 ",\"match_id\":%" PRId64 "}",
                 req_id, match_id);
        return encode_json_frame(json, out_frame, out_frame_cap, out_frame_len,
                                 out_feedback, out_feedback_cap);
    }

    set_feedback(out_feedback, out_feedback_cap,
                 "Unknown command. Type 'help' to see available commands.");
    return CLI_INPUT_ERR_SYNTAX;
}

static const char *piece_to_unicode(char ch)
{
    switch (ch) {
        /* White pieces: solid filled glyphs (bright on dark terminal) */
        case 'K': return "\xe2\x99\x9a"; /* ♚ */
        case 'Q': return "\xe2\x99\x9b"; /* ♛ */
        case 'R': return "\xe2\x99\x9c"; /* ♜ */
        case 'B': return "\xe2\x99\x9d"; /* ♝ */
        case 'N': return "\xe2\x99\x9e"; /* ♞ */
        case 'P': return "\xe2\x99\x9f"; /* ♟ */
        /* Black pieces: hollow outline glyphs (dark interior on dark terminal) */
        case 'k': return "\xe2\x99\x94"; /* ♔ */
        case 'q': return "\xe2\x99\x95"; /* ♕ */
        case 'r': return "\xe2\x99\x96"; /* ♖ */
        case 'b': return "\xe2\x99\x97"; /* ♗ */
        case 'n': return "\xe2\x99\x98"; /* ♘ */
        case 'p': return "\xe2\x99\x99"; /* ♙ */
        default:  return " ";
    }
}

int cli_render_board(const char board[CLI_BOARD_STR_LEN],
                     char *out_buf,
                     size_t out_cap)
{
    if (board == NULL || out_buf == NULL || out_cap == 0U || strlen(board) != 64U) {
        return 0;
    }

    const char *CLR_RESET = "\033[0m";
    const char *CLR_WHITE = "\033[1;97m"; /* Bright solid White */
    const char *CLR_BLACK = "\033[37m";   /* Crisp light-gray outline for Black */
    const char *CLR_GRID  = "\033[90m";   /* Subtle dark-gray grid & coords */

    /* 8 cells x 5 columns wide: ┌─────┬─────...┐ */
    const char *H5  = "\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80"; /* ───── */
    const char *VBAR = "\xe2\x94\x82"; /* │ */

    char top_line[256];
    char mid_line[256];
    char bot_line[256];
    snprintf(top_line, sizeof(top_line),
             "\xe2\x94\x8c%s\xe2\x94\xac%s\xe2\x94\xac%s\xe2\x94\xac%s\xe2\x94\xac"
             "%s\xe2\x94\xac%s\xe2\x94\xac%s\xe2\x94\xac%s\xe2\x94\x90",
             H5, H5, H5, H5, H5, H5, H5, H5);
    snprintf(mid_line, sizeof(mid_line),
             "\xe2\x94\x9c%s\xe2\x94\xbc%s\xe2\x94\xbc%s\xe2\x94\xbc%s\xe2\x94\xbc"
             "%s\xe2\x94\xbc%s\xe2\x94\xbc%s\xe2\x94\xbc%s\xe2\x94\xa4",
             H5, H5, H5, H5, H5, H5, H5, H5);
    snprintf(bot_line, sizeof(bot_line),
             "\xe2\x94\x94%s\xe2\x94\xb4%s\xe2\x94\xb4%s\xe2\x94\xb4%s\xe2\x94\xb4"
             "%s\xe2\x94\xb4%s\xe2\x94\xb4%s\xe2\x94\xb4%s\xe2\x94\x98",
             H5, H5, H5, H5, H5, H5, H5, H5);

    size_t pos = 0U;
    int n = snprintf(out_buf + pos, out_cap - pos,
                     "    %s%s%s\n", CLR_GRID, top_line, CLR_RESET);
    if (n <= 0 || pos + (size_t)n >= out_cap) {
        return 0;
    }
    pos += (size_t)n;

    for (int r = 0; r < 8; ++r) {
        int rank = 8 - r;
        n = snprintf(out_buf + pos, out_cap - pos,
                     " %s%d%s  %s%s%s", CLR_GRID, rank, CLR_RESET, CLR_GRID, VBAR, CLR_RESET);
        if (n <= 0 || pos + (size_t)n >= out_cap) {
            return 0;
        }
        pos += (size_t)n;

        for (int c = 0; c < 8; ++c) {
            char ch = board[r * 8 + c];
            const char *glyph = piece_to_unicode(ch);
            const char *fg = "";
            if (ch >= 'A' && ch <= 'Z') {
                fg = CLR_WHITE;
            } else if (ch >= 'a' && ch <= 'z') {
                fg = CLR_BLACK;
            }
            n = snprintf(out_buf + pos, out_cap - pos,
                         "  %s%s%s  %s%s%s", fg, glyph, CLR_RESET, CLR_GRID, VBAR, CLR_RESET);
            if (n <= 0 || pos + (size_t)n >= out_cap) {
                return 0;
            }
            pos += (size_t)n;
        }

        const char *border = (r < 7) ? mid_line : bot_line;
        n = snprintf(out_buf + pos, out_cap - pos,
                     "\n    %s%s%s\n", CLR_GRID, border, CLR_RESET);
        if (n <= 0 || pos + (size_t)n >= out_cap) {
            return 0;
        }
        pos += (size_t)n;
    }

    n = snprintf(out_buf + pos, out_cap - pos,
                 "       %sA     B     C     D     E     F     G     H%s\n"
                 "    %s\xe2\x99\x9a \xe2\x99\x9b \xe2\x99\x9c \xe2\x99\x9d \xe2\x99\x9e \xe2\x99\x9f White%s"
                 "   |   %s\xe2\x99\x94 \xe2\x99\x95 \xe2\x99\x96 \xe2\x99\x97 \xe2\x99\x98 \xe2\x99\x99 Black%s",
                 CLR_GRID, CLR_RESET,
                 CLR_WHITE, CLR_RESET,
                 CLR_BLACK, CLR_RESET);
    if (n <= 0 || pos + (size_t)n >= out_cap) {
        return 0;
    }
    return 1;
}

static void abort_active_log_download(CliState *state)
{
    if (state == NULL) {
        return;
    }
    if (state->log_dl.fp != NULL) {
        fclose(state->log_dl.fp);
        state->log_dl.fp = NULL;
    }
    if (state->log_dl.active && state->log_dl.temp_path[0] != '\0') {
        (void)remove(state->log_dl.temp_path);
    }
    memset(&state->log_dl, 0, sizeof(state->log_dl));
}

static int sanitize_log_filename(const char *raw, char *out_name, size_t out_cap)
{
    if (raw == NULL || raw[0] == '\0' || out_name == NULL || out_cap == 0U) {
        return 0;
    }
    /* Reject directory separators and traversal */
    if (strchr(raw, '/') != NULL || strchr(raw, '\\') != NULL || strstr(raw, "..") != NULL) {
        return 0;
    }
    int n = snprintf(out_name, out_cap, "%s", raw);
    return (n > 0 && (size_t)n < out_cap) ? 1 : 0;
}

ProtocolStatus cli_handle_event(CliState *state,
                                const char *json,
                                size_t json_len,
                                char *out_display,
                                size_t out_display_cap)
{
    set_feedback(out_display, out_display_cap, "");
    if (state == NULL || json == NULL || json_len == 0U) {
        return PROTO_ERR_INVALID_ARG;
    }

    ProtocolMsgType msg_type = MSG_UNKNOWN;
    int64_t req_id = -1;
    ProtocolStatus st = protocol_parse_header(json, json_len, &msg_type, &req_id);
    if (st != PROTO_OK) {
        set_feedback(out_display, out_display_cap, "[CLIENT] Received invalid server message");
        return st;
    }

    switch (msg_type) {
        case MSG_OK: {
            if (req_id > 0 && req_id == state->pending_login_req_id) {
                int64_t uid = 0;
                int64_t score = 0;
                int64_t rank = 0;
                char uname[CLI_USERNAME_BUF_SIZE] = "";
                (void)protocol_json_get_int(json, "user_id", &uid);
                (void)protocol_json_get_string(json, "username", uname, sizeof(uname));
                (void)protocol_json_get_int(json, "score", &score);
                (void)protocol_json_get_int(json, "rank", &rank);

                state->logged_in = 1;
                state->user_id = uid;
                snprintf(state->username, sizeof(state->username), "%s", uname);
                state->score = (int)score;
                state->rank = (int)rank;
                state->pending_login_req_id = 0;

                if (out_display != NULL && out_display_cap > 0U) {
                    snprintf(out_display, out_display_cap,
                             "[LOGIN OK] Welcome %s (id=%" PRId64 ", score=%d, rank=#%d)",
                             state->username, state->user_id, state->score, state->rank);
                }
            } else if (req_id > 0 && req_id == state->pending_logout_req_id) {
                state->logged_in = 0;
                state->user_id = 0;
                state->username[0] = '\0';
                state->in_match = 0;
                state->active_match_id = 0;
                state->pending_logout_req_id = 0;
                set_feedback(out_display, out_display_cap, "[LOGOUT OK] Signed out.");
            } else {
                int64_t uid = 0;
                int64_t cid = 0;
                int64_t mid = 0;
                if (protocol_json_get_int(json, "user_id", &uid) == PROTO_OK) {
                    if (out_display != NULL && out_display_cap > 0U) {
                        snprintf(out_display, out_display_cap,
                                 "[OK] Account registered (user_id=%" PRId64 "). Please login.",
                                 uid);
                    }
                } else if (protocol_json_get_int(json, "challenge_id", &cid) == PROTO_OK) {
                    if (out_display != NULL && out_display_cap > 0U) {
                        snprintf(out_display, out_display_cap,
                                 "[OK] Challenge sent (challenge_id=%" PRId64 ").", cid);
                    }
                } else if (protocol_json_get_int(json, "match_id", &mid) == PROTO_OK) {
                    if (out_display != NULL && out_display_cap > 0U) {
                        snprintf(out_display, out_display_cap,
                                 "[OK] Match accepted (match_id=%" PRId64 ").", mid);
                    }
                } else {
                    set_feedback(out_display, out_display_cap, "[OK]");
                }
            }
            return PROTO_OK;
        }

        case MSG_ERROR: {
            char code[64] = "UNKNOWN";
            char msg[256] = "";
            (void)protocol_json_get_string(json, "code", code, sizeof(code));
            (void)protocol_json_get_string(json, "message", msg, sizeof(msg));
            if (req_id > 0 && req_id == state->pending_login_req_id) {
                state->pending_login_req_id = 0;
            }
            if (req_id > 0 && req_id == state->pending_logout_req_id) {
                state->pending_logout_req_id = 0;
            }
            if (out_display != NULL && out_display_cap > 0U) {
                snprintf(out_display, out_display_cap, "[ERROR %s] %s", code, msg);
            }
            return PROTO_OK;
        }

        case MSG_READY_LIST: {
            if (out_display == NULL || out_display_cap == 0U) {
                return PROTO_OK;
            }
            size_t pos = 0U;
            int n = snprintf(out_display + pos, out_display_cap - pos,
                             "=== READY PLAYERS ===\n"
                             "%-5s | %-18s | %-6s | %-5s | %s\n"
                             "------+--------------------+--------+-------+------------------",
                             "ID", "Username", "Score", "Rank", "Status");
            if (n <= 0 || (size_t)n >= out_display_cap) {
                return PROTO_OK;
            }
            pos += (size_t)n;

            const char *arr = strstr(json, "\"players\"");
            const char *p = (arr != NULL) ? strchr(arr, '[') : NULL;
            int rows = 0;
            while (p != NULL) {
                const char *obj_start = strchr(p, '{');
                const char *arr_end = strchr(p, ']');
                if (obj_start == NULL || (arr_end != NULL && obj_start > arr_end)) {
                    break;
                }
                const char *obj_end = strchr(obj_start, '}');
                if (obj_end == NULL) {
                    break;
                }
                size_t obj_len = (size_t)(obj_end - obj_start + 1);
                char obj[512];
                if (obj_len < sizeof(obj)) {
                    memcpy(obj, obj_start, obj_len);
                    obj[obj_len] = '\0';
                    int64_t uid = 0, score = 0, rank = 0;
                    int pending = 0;
                    char uname[CLI_USERNAME_BUF_SIZE] = "";
                    (void)protocol_json_get_int(obj, "user_id", &uid);
                    (void)protocol_json_get_string(obj, "username", uname, sizeof(uname));
                    (void)protocol_json_get_int(obj, "score", &score);
                    (void)protocol_json_get_int(obj, "rank", &rank);
                    (void)protocol_json_get_bool(obj, "has_pending_challenge", &pending);

                    n = snprintf(out_display + pos, out_display_cap - pos,
                                 "\n%-5" PRId64 " | %-18s | %6" PRId64 " | #%-4" PRId64 " | %s",
                                 uid, uname, score, rank,
                                 pending ? "Pending challenge" : "Ready");
                    if (n > 0 && pos + (size_t)n < out_display_cap) {
                        pos += (size_t)n;
                    }
                    rows++;
                }
                p = obj_end + 1;
            }

            if (rows == 0) {
                (void)snprintf(out_display + pos, out_display_cap - pos,
                               "\n(No ready players online)");
            }
            return PROTO_OK;
        }

        case MSG_HISTORY_LIST: {
            if (out_display == NULL || out_display_cap == 0U) {
                return PROTO_OK;
            }
            size_t pos = 0U;
            int n = snprintf(out_display + pos, out_display_cap - pos,
                             "=== MATCH HISTORY ===\n"
                             "%-6s | %-26s | %-9s | %-12s | %s\n"
                             "-------+----------------------------+-----------+--------------+---------------------",
                             "Match", "White vs Black", "Result", "Reason", "Started (UTC)");
            if (n <= 0 || (size_t)n >= out_display_cap) {
                return PROTO_OK;
            }
            pos += (size_t)n;

            const char *arr = strstr(json, "\"matches\"");
            const char *p = (arr != NULL) ? strchr(arr, '[') : NULL;
            int rows = 0;
            while (p != NULL) {
                const char *obj_start = strchr(p, '{');
                const char *arr_end = strchr(p, ']');
                if (obj_start == NULL || (arr_end != NULL && obj_start > arr_end)) {
                    break;
                }
                const char *obj_end = strchr(obj_start, '}');
                if (obj_end == NULL) {
                    break;
                }
                size_t obj_len = (size_t)(obj_end - obj_start + 1);
                char obj[1024];
                if (obj_len < sizeof(obj)) {
                    memcpy(obj, obj_start, obj_len);
                    obj[obj_len] = '\0';
                    int64_t mid = 0;
                    char wname[CLI_USERNAME_BUF_SIZE] = "";
                    char bname[CLI_USERNAME_BUF_SIZE] = "";
                    char result[32] = "";
                    char reason[32] = "";
                    char started[32] = "";
                    (void)protocol_json_get_int(obj, "match_id", &mid);
                    (void)protocol_json_get_string(obj, "white_username", wname, sizeof(wname));
                    (void)protocol_json_get_string(obj, "black_username", bname, sizeof(bname));
                    (void)protocol_json_get_string(obj, "result", result, sizeof(result));
                    (void)protocol_json_get_string(obj, "reason", reason, sizeof(reason));
                    (void)protocol_json_get_string(obj, "started_at", started, sizeof(started));

                    char matchup[80];
                    snprintf(matchup, sizeof(matchup), "%s vs %s", wname, bname);
                    n = snprintf(out_display + pos, out_display_cap - pos,
                                 "\n#%-5" PRId64 " | %-26s | %-9s | %-12s | %s",
                                 mid, matchup, result, reason, started);
                    if (n > 0 && pos + (size_t)n < out_display_cap) {
                        pos += (size_t)n;
                    }
                    rows++;
                }
                p = obj_end + 1;
            }

            if (rows == 0) {
                (void)snprintf(out_display + pos, out_display_cap - pos,
                               "\n(No finished matches yet)");
            }
            return PROTO_OK;
        }

        case MSG_CHALLENGE_RECEIVED: {
            int64_t cid = 0;
            int64_t from_uid = 0;
            char from_name[CLI_USERNAME_BUF_SIZE] = "";
            (void)protocol_json_get_int(json, "challenge_id", &cid);
            (void)protocol_json_get_int(json, "challenger_user_id", &from_uid);
            (void)protocol_json_get_string(json, "challenger_username", from_name, sizeof(from_name));
            if (out_display != NULL && out_display_cap > 0U) {
                snprintf(out_display, out_display_cap,
                         "[CHALLENGE RECEIVED] %s (id=%" PRId64 ") challenged you! "
                         "challenge_id=%" PRId64 " -> type 'accept %" PRId64 "' or 'decline %" PRId64 "'",
                         from_name, from_uid, cid, cid, cid);
            }
            return PROTO_OK;
        }

        case MSG_CHALLENGE_UPDATED: {
            int64_t cid = 0;
            int64_t mid = 0;
            char status[32] = "";
            (void)protocol_json_get_int(json, "challenge_id", &cid);
            (void)protocol_json_get_string(json, "status", status, sizeof(status));
            if (protocol_json_get_int(json, "match_id", &mid) == PROTO_OK && mid > 0) {
                if (out_display != NULL && out_display_cap > 0U) {
                    snprintf(out_display, out_display_cap,
                             "[CHALLENGE #%" PRId64 "] %s (match_id=%" PRId64 ")",
                             cid, status, mid);
                }
            } else if (out_display != NULL && out_display_cap > 0U) {
                snprintf(out_display, out_display_cap,
                         "[CHALLENGE #%" PRId64 "] %s", cid, status);
            }
            return PROTO_OK;
        }

        case MSG_MATCH_STARTED: {
            int64_t mid = 0;
            int64_t wid = 0;
            int64_t bid = 0;
            int64_t ply = 0;
            char wname[CLI_USERNAME_BUF_SIZE] = "";
            char bname[CLI_USERNAME_BUF_SIZE] = "";
            char board[CLI_BOARD_STR_LEN] = "";
            char turn[8] = "WHITE";

            (void)protocol_json_get_int(json, "match_id", &mid);
            (void)protocol_json_get_int(json, "white_user_id", &wid);
            (void)protocol_json_get_int(json, "black_user_id", &bid);
            (void)protocol_json_get_int(json, "ply", &ply);
            (void)protocol_json_get_string(json, "white_username", wname, sizeof(wname));
            (void)protocol_json_get_string(json, "black_username", bname, sizeof(bname));
            (void)protocol_json_get_string(json, "board", board, sizeof(board));
            (void)protocol_json_get_string(json, "turn", turn, sizeof(turn));

            state->in_match = 1;
            state->active_match_id = mid;
            state->active_ply = (int)ply;
            snprintf(state->active_turn, sizeof(state->active_turn), "%s", turn);
            snprintf(state->white_username, sizeof(state->white_username), "%s", wname);
            snprintf(state->black_username, sizeof(state->black_username), "%s", bname);
            snprintf(state->board, sizeof(state->board), "%s", board);
            if (state->logged_in && state->user_id == wid) {
                snprintf(state->my_color, sizeof(state->my_color), "WHITE");
            } else if (state->logged_in && state->user_id == bid) {
                snprintf(state->my_color, sizeof(state->my_color), "BLACK");
            } else {
                state->my_color[0] = '\0';
            }

            char rendered[6144] = "";
            (void)cli_render_board(state->board, rendered, sizeof(rendered));
            if (out_display != NULL && out_display_cap > 0U) {
                snprintf(out_display, out_display_cap,
                         "[MATCH #%" PRId64 " STARTED] White: %s vs Black: %s (Turn: %s)\n%s",
                         mid, wname, bname, turn, rendered);
            }
            return PROTO_OK;
        }

        case MSG_MOVE_APPLIED: {
            int64_t mid = 0;
            int64_t ply = 0;
            char from[8] = "";
            char to[8] = "";
            char promo[8] = "";
            char board[CLI_BOARD_STR_LEN] = "";
            char turn[8] = "";
            int in_check = 0;

            (void)protocol_json_get_int(json, "match_id", &mid);
            (void)protocol_json_get_int(json, "ply", &ply);
            (void)protocol_json_get_string(json, "from", from, sizeof(from));
            (void)protocol_json_get_string(json, "to", to, sizeof(to));
            (void)protocol_json_get_string(json, "promotion", promo, sizeof(promo));
            (void)protocol_json_get_string(json, "board", board, sizeof(board));
            (void)protocol_json_get_string(json, "turn", turn, sizeof(turn));
            (void)protocol_json_get_bool(json, "in_check", &in_check);

            state->active_ply = (int)ply;
            snprintf(state->active_turn, sizeof(state->active_turn), "%s", turn);
            snprintf(state->board, sizeof(state->board), "%s", board);

            char rendered[6144] = "";
            (void)cli_render_board(state->board, rendered, sizeof(rendered));
            if (out_display != NULL && out_display_cap > 0U) {
                snprintf(out_display, out_display_cap,
                         "[MATCH #%" PRId64 "] Ply %d: %s->%s%s%s (Next turn: %s)\n%s",
                         mid, (int)ply, from, to, promo,
                         in_check ? " [CHECK!]" : "", turn, rendered);
            }
            return PROTO_OK;
        }

        case MSG_MATCH_RESULT: {
            int64_t mid = 0;
            int64_t w_delta = 0;
            int64_t b_delta = 0;
            int64_t w_score = 0;
            int64_t b_score = 0;
            char result[32] = "";
            char reason[32] = "";

            (void)protocol_json_get_int(json, "match_id", &mid);
            (void)protocol_json_get_string(json, "result", result, sizeof(result));
            (void)protocol_json_get_string(json, "reason", reason, sizeof(reason));
            (void)protocol_json_get_int(json, "white_delta", &w_delta);
            (void)protocol_json_get_int(json, "black_delta", &b_delta);
            (void)protocol_json_get_int(json, "white_score", &w_score);
            (void)protocol_json_get_int(json, "black_score", &b_score);

            if (strcmp(state->my_color, "WHITE") == 0) {
                state->score = (int)w_score;
            } else if (strcmp(state->my_color, "BLACK") == 0) {
                state->score = (int)b_score;
            }

            state->in_match = 0;
            state->active_match_id = 0;
            state->active_ply = 0;

            if (out_display != NULL && out_display_cap > 0U) {
                snprintf(out_display, out_display_cap,
                         "[MATCH #%" PRId64 " FINISHED] Result: %s (Reason: %s) | "
                         "White: %+" PRId64 " (total %" PRId64 "), Black: %+" PRId64 " (total %" PRId64 ")",
                         mid, result, reason, w_delta, w_score, b_delta, b_score);
            }
            return PROTO_OK;
        }

        case MSG_LOG_BEGIN: {
            int64_t mid = 0;
            int64_t total_bytes = 0;
            int64_t chunk_count = 0;
            char raw_name[128] = "";
            char safe_name[128] = "";

            if (protocol_json_get_int(json, "match_id", &mid) != PROTO_OK ||
                protocol_json_get_int(json, "total_bytes", &total_bytes) != PROTO_OK ||
                protocol_json_get_int(json, "chunk_count", &chunk_count) != PROTO_OK ||
                protocol_json_get_string(json, "filename", raw_name, sizeof(raw_name)) != PROTO_OK ||
                !sanitize_log_filename(raw_name, safe_name, sizeof(safe_name))) {
                set_feedback(out_display, out_display_cap, "[LOG ERROR] Invalid LOG_BEGIN metadata");
                return PROTO_ERR_MISSING_FIELD;
            }

            abort_active_log_download(state);
            (void)CLI_MKDIR(state->log_dir);

            snprintf(state->log_dl.filename, sizeof(state->log_dl.filename), "%s", safe_name);
            snprintf(state->log_dl.temp_path, sizeof(state->log_dl.temp_path),
                     "%s/.tmp_%s", state->log_dir, safe_name);
            snprintf(state->log_dl.final_path, sizeof(state->log_dl.final_path),
                     "%s/%s", state->log_dir, safe_name);

            state->log_dl.fp = fopen(state->log_dl.temp_path, "wb");
            if (state->log_dl.fp == NULL) {
                memset(&state->log_dl, 0, sizeof(state->log_dl));
                set_feedback(out_display, out_display_cap, "[LOG ERROR] Cannot open temp log file");
                return PROTO_ERR_INVALID_ARG;
            }

            state->log_dl.active = 1;
            state->log_dl.match_id = mid;
            state->log_dl.expected_bytes = (size_t)total_bytes;
            state->log_dl.expected_chunks = (size_t)chunk_count;
            state->log_dl.received_bytes = 0U;
            state->log_dl.received_chunks = 0U;

            if (out_display != NULL && out_display_cap > 0U) {
                snprintf(out_display, out_display_cap,
                         "[LOG] Receiving %s (%" PRId64 " bytes, %" PRId64 " chunks)...",
                         safe_name, total_bytes, chunk_count);
            }
            return PROTO_OK;
        }

        case MSG_LOG_CHUNK: {
            int64_t mid = 0;
            int64_t seq = -1;
            char chunk_data[8192];

            if (!state->log_dl.active || state->log_dl.fp == NULL) {
                set_feedback(out_display, out_display_cap, "[LOG ERROR] Unexpected LOG_CHUNK");
                return PROTO_ERR_INVALID_ARG;
            }
            if (protocol_json_get_int(json, "match_id", &mid) != PROTO_OK ||
                protocol_json_get_int(json, "seq", &seq) != PROTO_OK ||
                protocol_json_get_string(json, "data", chunk_data, sizeof(chunk_data)) != PROTO_OK) {
                abort_active_log_download(state);
                set_feedback(out_display, out_display_cap, "[LOG ERROR] Malformed LOG_CHUNK");
                return PROTO_ERR_MISSING_FIELD;
            }
            if (mid != state->log_dl.match_id || (size_t)seq != state->log_dl.received_chunks) {
                abort_active_log_download(state);
                set_feedback(out_display, out_display_cap, "[LOG ERROR] Out-of-order LOG_CHUNK");
                return PROTO_ERR_INVALID_ARG;
            }

            size_t data_len = strlen(chunk_data);
            if (data_len > 0U &&
                fwrite(chunk_data, 1U, data_len, state->log_dl.fp) != data_len) {
                abort_active_log_download(state);
                set_feedback(out_display, out_display_cap, "[LOG ERROR] Write error");
                return PROTO_ERR_INVALID_ARG;
            }

            state->log_dl.received_bytes += data_len;
            state->log_dl.received_chunks++;
            return PROTO_OK;
        }

        case MSG_LOG_END: {
            int64_t mid = 0;
            int64_t total_bytes = 0;
            int64_t chunk_count = 0;

            if (!state->log_dl.active || state->log_dl.fp == NULL) {
                set_feedback(out_display, out_display_cap, "[LOG ERROR] Unexpected LOG_END");
                return PROTO_ERR_INVALID_ARG;
            }
            if (protocol_json_get_int(json, "match_id", &mid) != PROTO_OK ||
                protocol_json_get_int(json, "total_bytes", &total_bytes) != PROTO_OK ||
                protocol_json_get_int(json, "chunk_count", &chunk_count) != PROTO_OK) {
                abort_active_log_download(state);
                set_feedback(out_display, out_display_cap, "[LOG ERROR] Malformed LOG_END");
                return PROTO_ERR_MISSING_FIELD;
            }

            fclose(state->log_dl.fp);
            state->log_dl.fp = NULL;

            if (mid != state->log_dl.match_id ||
                state->log_dl.received_bytes != (size_t)total_bytes ||
                state->log_dl.received_chunks != (size_t)chunk_count ||
                state->log_dl.received_bytes != state->log_dl.expected_bytes ||
                state->log_dl.received_chunks != state->log_dl.expected_chunks) {
                (void)remove(state->log_dl.temp_path);
                memset(&state->log_dl, 0, sizeof(state->log_dl));
                set_feedback(out_display, out_display_cap, "[LOG ERROR] Incomplete log transfer");
                return PROTO_ERR_INVALID_ARG;
            }

            (void)remove(state->log_dl.final_path);
            if (rename(state->log_dl.temp_path, state->log_dl.final_path) != 0) {
                (void)remove(state->log_dl.temp_path);
                memset(&state->log_dl, 0, sizeof(state->log_dl));
                set_feedback(out_display, out_display_cap, "[LOG ERROR] Failed to finalize log file");
                return PROTO_ERR_INVALID_ARG;
            }

            if (out_display != NULL && out_display_cap > 0U) {
                snprintf(out_display, out_display_cap,
                         "[LOG SAVED] %s (%zu bytes)",
                         state->log_dl.final_path, state->log_dl.received_bytes);
            }
            memset(&state->log_dl, 0, sizeof(state->log_dl));
            return PROTO_OK;
        }

        default:
            set_feedback(out_display, out_display_cap, "[CLIENT] Unhandled server message");
            return PROTO_OK;
    }
}
