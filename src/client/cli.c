#include "client/cli.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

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
