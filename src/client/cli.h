#ifndef ONLINE_CHESS_CLIENT_CLI_H
#define ONLINE_CHESS_CLIENT_CLI_H

#include "common/protocol.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CLI_USERNAME_BUF_SIZE 33U
#define CLI_BOARD_STR_LEN     65U
#define CLI_PATH_BUF_SIZE     512U

typedef enum {
    CLI_INPUT_SEND_FRAME  =  1,
    CLI_INPUT_LOCAL_ONLY  =  0,
    CLI_INPUT_ERR_SYNTAX  = -1,
    CLI_INPUT_ERR_STATE   = -2,
    CLI_INPUT_ERR_BUFFER  = -3
} CliInputStatus;

typedef struct {
    int     active;
    int64_t match_id;
    char    filename[128];
    char    temp_path[CLI_PATH_BUF_SIZE];
    char    final_path[CLI_PATH_BUF_SIZE];
    size_t  expected_bytes;
    size_t  expected_chunks;
    size_t  received_bytes;
    size_t  received_chunks;
    FILE   *fp;
} CliLogDownload;

typedef struct {
    int            logged_in;
    int64_t        user_id;
    char           username[CLI_USERNAME_BUF_SIZE];
    int            score;
    int            rank;

    int64_t        next_request_id;
    int64_t        pending_login_req_id;
    int64_t        pending_logout_req_id;

    int            in_match;
    int64_t        active_match_id;
    int            active_ply;
    char           active_turn[8];
    char           my_color[8];
    char           board[CLI_BOARD_STR_LEN];
    char           white_username[CLI_USERNAME_BUF_SIZE];
    char           black_username[CLI_USERNAME_BUF_SIZE];

    char           log_dir[256];
    CliLogDownload log_dl;
    int            quit_requested;
} CliState;

/* Lifecycle */
void cli_state_init(CliState *state, const char *log_dir);
void cli_state_cleanup(CliState *state);

/* Parse one terminal line into a length-prefixed JSON frame (if applicable).
 * Returns:
 *   CLI_INPUT_SEND_FRAME (1): frame written to out_frame / *out_frame_len
 *   CLI_INPUT_LOCAL_ONLY (0): local command (help/quit/empty), check out_feedback
 *   < 0                     : syntax/state/buffer error, explanation in out_feedback
 */
CliInputStatus cli_handle_input(CliState *state,
                                const char *line,
                                uint8_t *out_frame,
                                size_t out_frame_cap,
                                size_t *out_frame_len,
                                char *out_feedback,
                                size_t out_feedback_cap);

/* Render a 64-character board string (a8..h1) as an ASCII 8x8 chessboard */
int cli_render_board(const char board[CLI_BOARD_STR_LEN],
                     char *out_buf,
                     size_t out_cap);

/* Process one decoded JSON message from the server, updating CliState,
 * saving chunked match logs to <log_dir>/match_<id>.txt, and writing
 * user-facing display text into out_display. */
ProtocolStatus cli_handle_event(CliState *state,
                                const char *json,
                                size_t json_len,
                                char *out_display,
                                size_t out_display_cap);

#ifdef __cplusplus
}
#endif

#endif /* ONLINE_CHESS_CLIENT_CLI_H */
