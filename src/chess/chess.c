#include "chess/chess.h"

#include <stdlib.h>
#include <string.h>

static const char CHESS_INITIAL_BOARD[CHESS_BOARD_SIZE + 1] =
    "rnbqkbnr"
    "pppppppp"
    "........"
    "........"
    "........"
    "........"
    "PPPPPPPP"
    "RNBQKBNR";

static int is_valid_square(int sq)
{
    return sq >= 0 && sq < CHESS_BOARD_SIZE;
}

static int sign_int(int v)
{
    if (v > 0) {
        return 1;
    }
    if (v < 0) {
        return -1;
    }
    return 0;
}

int chess_square_from_coords(int row, int col)
{
    if (row < 0 || row >= 8 || col < 0 || col >= 8) {
        return CHESS_SQUARE_NONE;
    }
    return row * 8 + col;
}

int chess_square_row(int sq)
{
    if (!is_valid_square(sq)) {
        return -1;
    }
    return sq / 8;
}

int chess_square_col(int sq)
{
    if (!is_valid_square(sq)) {
        return -1;
    }
    return sq % 8;
}

int chess_square_from_str(const char *str, int *out_sq)
{
    if (str == NULL || out_sq == NULL) {
        return 0;
    }
    if (str[0] < 'a' || str[0] > 'h' || str[1] < '1' || str[1] > '8' || str[2] != '\0') {
        return 0;
    }
    int col = str[0] - 'a';
    int row = 7 - (str[1] - '1');
    *out_sq = row * 8 + col;
    return 1;
}

int chess_square_to_str(int sq, char out_str[3])
{
    if (!is_valid_square(sq) || out_str == NULL) {
        return 0;
    }
    int row = sq / 8;
    int col = sq % 8;
    out_str[0] = (char)('a' + col);
    out_str[1] = (char)('1' + (7 - row));
    out_str[2] = '\0';
    return 1;
}

ChessColor chess_opposite_color(ChessColor color)
{
    if (color == CHESS_COLOR_WHITE) {
        return CHESS_COLOR_BLACK;
    }
    if (color == CHESS_COLOR_BLACK) {
        return CHESS_COLOR_WHITE;
    }
    return CHESS_COLOR_NONE;
}

char chess_piece_to_char(ChessPiece piece)
{
    char base = '.';
    switch (piece.type) {
        case CHESS_PIECE_PAWN:   base = 'P'; break;
        case CHESS_PIECE_KNIGHT: base = 'N'; break;
        case CHESS_PIECE_BISHOP: base = 'B'; break;
        case CHESS_PIECE_ROOK:   base = 'R'; break;
        case CHESS_PIECE_QUEEN:  base = 'Q'; break;
        case CHESS_PIECE_KING:   base = 'K'; break;
        case CHESS_PIECE_EMPTY:
        default:
            return '.';
    }
    if (piece.color == CHESS_COLOR_BLACK) {
        return (char)(base - 'A' + 'a');
    }
    if (piece.color == CHESS_COLOR_WHITE) {
        return base;
    }
    return '.';
}

ChessPiece chess_piece_from_char(char ch)
{
    ChessPiece p = { CHESS_PIECE_EMPTY, CHESS_COLOR_NONE };
    switch (ch) {
        case 'P': p.type = CHESS_PIECE_PAWN;   p.color = CHESS_COLOR_WHITE; break;
        case 'N': p.type = CHESS_PIECE_KNIGHT; p.color = CHESS_COLOR_WHITE; break;
        case 'B': p.type = CHESS_PIECE_BISHOP; p.color = CHESS_COLOR_WHITE; break;
        case 'R': p.type = CHESS_PIECE_ROOK;   p.color = CHESS_COLOR_WHITE; break;
        case 'Q': p.type = CHESS_PIECE_QUEEN;  p.color = CHESS_COLOR_WHITE; break;
        case 'K': p.type = CHESS_PIECE_KING;   p.color = CHESS_COLOR_WHITE; break;
        case 'p': p.type = CHESS_PIECE_PAWN;   p.color = CHESS_COLOR_BLACK; break;
        case 'n': p.type = CHESS_PIECE_KNIGHT; p.color = CHESS_COLOR_BLACK; break;
        case 'b': p.type = CHESS_PIECE_BISHOP; p.color = CHESS_COLOR_BLACK; break;
        case 'r': p.type = CHESS_PIECE_ROOK;   p.color = CHESS_COLOR_BLACK; break;
        case 'q': p.type = CHESS_PIECE_QUEEN;  p.color = CHESS_COLOR_BLACK; break;
        case 'k': p.type = CHESS_PIECE_KING;   p.color = CHESS_COLOR_BLACK; break;
        case '.':
        default:
            break;
    }
    return p;
}

/* FNV-1a 64-bit hash over board, side to move, castling rights and en passant */
static uint64_t fnv1a_mix_byte(uint64_t h, uint8_t b)
{
    h ^= (uint64_t)b;
    h *= 1099511628211ULL;
    return h;
}

uint64_t chess_compute_position_hash(const GameState *state)
{
    if (state == NULL) {
        return 0ULL;
    }
    uint64_t h = 14695981039346656037ULL;
    for (int i = 0; i < CHESS_BOARD_SIZE; ++i) {
        uint8_t code = (uint8_t)((state->board[i].color << 4) | state->board[i].type);
        h = fnv1a_mix_byte(h, code);
    }
    h = fnv1a_mix_byte(h, (uint8_t)state->turn);
    h = fnv1a_mix_byte(h, state->castling_rights);
    h = fnv1a_mix_byte(h, (uint8_t)(state->en_passant_sq + 1));
    return h;
}

static void record_position_hash(GameState *state)
{
    if (state == NULL) {
        return;
    }
    uint64_t hash = chess_compute_position_hash(state);
    if (state->history_count < CHESS_MAX_HISTORY_PLIES) {
        state->position_hashes[state->history_count++] = hash;
    }
}

void chess_clear_board(GameState *state, ChessColor turn)
{
    if (state == NULL) {
        return;
    }
    memset(state, 0, sizeof(*state));
    state->turn = (turn == CHESS_COLOR_BLACK) ? CHESS_COLOR_BLACK : CHESS_COLOR_WHITE;
    state->en_passant_sq = CHESS_SQUARE_NONE;
    record_position_hash(state);
}

ChessStatus chess_load_board_str(GameState *state,
                                 const char *board_str,
                                 ChessColor turn,
                                 uint8_t castling_rights,
                                 int en_passant_sq,
                                 int halfmove_clock)
{
    if (state == NULL || board_str == NULL) {
        return CHESS_ERR_INVALID_ARG;
    }
    if (turn != CHESS_COLOR_WHITE && turn != CHESS_COLOR_BLACK) {
        return CHESS_ERR_INVALID_ARG;
    }
    if (strlen(board_str) != CHESS_BOARD_SIZE) {
        return CHESS_ERR_INVALID_ARG;
    }
    if (en_passant_sq != CHESS_SQUARE_NONE && !is_valid_square(en_passant_sq)) {
        return CHESS_ERR_OUT_OF_BOUNDS;
    }

    GameState tmp;
    memset(&tmp, 0, sizeof(tmp));
    for (int i = 0; i < CHESS_BOARD_SIZE; ++i) {
        char c = board_str[i];
        ChessPiece p = chess_piece_from_char(c);
        if (c != '.' && p.type == CHESS_PIECE_EMPTY) {
            return CHESS_ERR_INVALID_ARG;
        }
        tmp.board[i] = p;
    }

    tmp.turn = turn;
    tmp.castling_rights = (uint8_t)(castling_rights & CHESS_CASTLE_ALL);
    tmp.en_passant_sq = en_passant_sq;
    tmp.halfmove_clock = (halfmove_clock > 0) ? halfmove_clock : 0;
    tmp.ply = 0;
    record_position_hash(&tmp);

    *state = tmp;
    return CHESS_OK;
}

void chess_init(GameState *state)
{
    if (state == NULL) {
        return;
    }
    (void)chess_load_board_str(state,
                               CHESS_INITIAL_BOARD,
                               CHESS_COLOR_WHITE,
                               CHESS_CASTLE_ALL,
                               CHESS_SQUARE_NONE,
                               0);
}

ChessStatus chess_board_to_str(const GameState *state, char out_str[CHESS_BOARD_STR_LEN])
{
    if (state == NULL || out_str == NULL) {
        return CHESS_ERR_INVALID_ARG;
    }
    for (int i = 0; i < CHESS_BOARD_SIZE; ++i) {
        out_str[i] = chess_piece_to_char(state->board[i]);
    }
    out_str[CHESS_BOARD_SIZE] = '\0';
    return CHESS_OK;
}

int chess_find_king(const GameState *state, ChessColor color)
{
    if (state == NULL || (color != CHESS_COLOR_WHITE && color != CHESS_COLOR_BLACK)) {
        return CHESS_SQUARE_NONE;
    }
    for (int i = 0; i < CHESS_BOARD_SIZE; ++i) {
        if (state->board[i].type == CHESS_PIECE_KING && state->board[i].color == color) {
            return i;
        }
    }
    return CHESS_SQUARE_NONE;
}

int chess_is_square_attacked(const GameState *state, int sq, ChessColor by_color)
{
    if (state == NULL || !is_valid_square(sq)) {
        return 0;
    }
    if (by_color != CHESS_COLOR_WHITE && by_color != CHESS_COLOR_BLACK) {
        return 0;
    }

    int target_row = sq / 8;
    int target_col = sq % 8;

    /* 1. Pawn attacks: a White pawn attacks from (row + 1, col +/- 1);
     *    a Black pawn attacks from (row - 1, col +/- 1). */
    int pawn_row = (by_color == CHESS_COLOR_WHITE) ? (target_row + 1) : (target_row - 1);
    if (pawn_row >= 0 && pawn_row < 8) {
        const int pawn_cols[2] = { target_col - 1, target_col + 1 };
        for (int i = 0; i < 2; ++i) {
            if (pawn_cols[i] >= 0 && pawn_cols[i] < 8) {
                ChessPiece p = state->board[pawn_row * 8 + pawn_cols[i]];
                if (p.color == by_color && p.type == CHESS_PIECE_PAWN) {
                    return 1;
                }
            }
        }
    }

    /* 2. Knight attacks */
    static const int knight_dr[8] = { -2, -2, -1, -1,  1,  1,  2,  2 };
    static const int knight_dc[8] = { -1,  1, -2,  2, -2,  2, -1,  1 };
    for (int i = 0; i < 8; ++i) {
        int r = target_row + knight_dr[i];
        int c = target_col + knight_dc[i];
        if (r >= 0 && r < 8 && c >= 0 && c < 8) {
            ChessPiece p = state->board[r * 8 + c];
            if (p.color == by_color && p.type == CHESS_PIECE_KNIGHT) {
                return 1;
            }
        }
    }

    /* 3. King attacks (adjacent 8 squares) */
    for (int dr = -1; dr <= 1; ++dr) {
        for (int dc = -1; dc <= 1; ++dc) {
            if (dr == 0 && dc == 0) {
                continue;
            }
            int r = target_row + dr;
            int c = target_col + dc;
            if (r >= 0 && r < 8 && c >= 0 && c < 8) {
                ChessPiece p = state->board[r * 8 + c];
                if (p.color == by_color && p.type == CHESS_PIECE_KING) {
                    return 1;
                }
            }
        }
    }

    /* 4. Orthogonal rays (Rook / Queen) */
    static const int ortho_dr[4] = { -1, 1,  0, 0 };
    static const int ortho_dc[4] = {  0, 0, -1, 1 };
    for (int d = 0; d < 4; ++d) {
        int r = target_row + ortho_dr[d];
        int c = target_col + ortho_dc[d];
        while (r >= 0 && r < 8 && c >= 0 && c < 8) {
            ChessPiece p = state->board[r * 8 + c];
            if (p.type != CHESS_PIECE_EMPTY) {
                if (p.color == by_color &&
                    (p.type == CHESS_PIECE_ROOK || p.type == CHESS_PIECE_QUEEN)) {
                    return 1;
                }
                break;
            }
            r += ortho_dr[d];
            c += ortho_dc[d];
        }
    }

    /* 5. Diagonal rays (Bishop / Queen) */
    static const int diag_dr[4] = { -1, -1,  1, 1 };
    static const int diag_dc[4] = { -1,  1, -1, 1 };
    for (int d = 0; d < 4; ++d) {
        int r = target_row + diag_dr[d];
        int c = target_col + diag_dc[d];
        while (r >= 0 && r < 8 && c >= 0 && c < 8) {
            ChessPiece p = state->board[r * 8 + c];
            if (p.type != CHESS_PIECE_EMPTY) {
                if (p.color == by_color &&
                    (p.type == CHESS_PIECE_BISHOP || p.type == CHESS_PIECE_QUEEN)) {
                    return 1;
                }
                break;
            }
            r += diag_dr[d];
            c += diag_dc[d];
        }
    }

    return 0;
}

int chess_is_in_check(const GameState *state, ChessColor color)
{
    int king_sq = chess_find_king(state, color);
    if (king_sq == CHESS_SQUARE_NONE) {
        return 0;
    }
    return chess_is_square_attacked(state, king_sq, chess_opposite_color(color));
}

static int is_path_clear(const GameState *state, int from_sq, int to_sq)
{
    int fr = from_sq / 8;
    int fc = from_sq % 8;
    int tr = to_sq / 8;
    int tc = to_sq % 8;
    int step_r = sign_int(tr - fr);
    int step_c = sign_int(tc - fc);

    int r = fr + step_r;
    int c = fc + step_c;
    while (r != tr || c != tc) {
        if (state->board[r * 8 + c].type != CHESS_PIECE_EMPTY) {
            return 0;
        }
        r += step_r;
        c += step_c;
    }
    return 1;
}

static void update_castling_rights(GameState *state, int from_sq, int to_sq)
{
    /* Moving White King (e1=60) or Rook (a1=56, h1=63), or capturing on rook home squares */
    if (from_sq == 60 || to_sq == 60) {
        state->castling_rights &= (uint8_t)~(CHESS_CASTLE_WHITE_KING | CHESS_CASTLE_WHITE_QUEEN);
    }
    if (from_sq == 63 || to_sq == 63) {
        state->castling_rights &= (uint8_t)~CHESS_CASTLE_WHITE_KING;
    }
    if (from_sq == 56 || to_sq == 56) {
        state->castling_rights &= (uint8_t)~CHESS_CASTLE_WHITE_QUEEN;
    }

    /* Moving Black King (e8=4) or Rook (a8=0, h8=7), or capturing on rook home squares */
    if (from_sq == 4 || to_sq == 4) {
        state->castling_rights &= (uint8_t)~(CHESS_CASTLE_BLACK_KING | CHESS_CASTLE_BLACK_QUEEN);
    }
    if (from_sq == 7 || to_sq == 7) {
        state->castling_rights &= (uint8_t)~CHESS_CASTLE_BLACK_KING;
    }
    if (from_sq == 0 || to_sq == 0) {
        state->castling_rights &= (uint8_t)~CHESS_CASTLE_BLACK_QUEEN;
    }
}

static ChessPieceType promotion_char_to_type(char promo)
{
    switch (promo) {
        case 'q': return CHESS_PIECE_QUEEN;
        case 'r': return CHESS_PIECE_ROOK;
        case 'b': return CHESS_PIECE_BISHOP;
        case 'n': return CHESS_PIECE_KNIGHT;
        default:  return CHESS_PIECE_EMPTY;
    }
}

ChessStatus chess_try_move(const GameState *state,
                           const ChessMove *move,
                           GameState *out_next,
                           uint32_t *out_flags)
{
    if (state == NULL || move == NULL || out_next == NULL) {
        return CHESS_ERR_INVALID_ARG;
    }
    if (!is_valid_square(move->from_sq) || !is_valid_square(move->to_sq)) {
        return CHESS_ERR_OUT_OF_BOUNDS;
    }
    if (move->from_sq == move->to_sq) {
        return CHESS_ERR_ILLEGAL_PATTERN;
    }

    ChessPiece moving = state->board[move->from_sq];
    if (moving.type == CHESS_PIECE_EMPTY) {
        return CHESS_ERR_NO_PIECE;
    }
    if (moving.color != state->turn) {
        return CHESS_ERR_WRONG_COLOR;
    }

    ChessPiece target = state->board[move->to_sq];
    if (target.type != CHESS_PIECE_EMPTY && target.color == moving.color) {
        return CHESS_ERR_FRIENDLY_TARGET;
    }
    /* Kings can never be captured directly */
    if (target.type == CHESS_PIECE_KING) {
        return CHESS_ERR_ILLEGAL_PATTERN;
    }

    int fr = move->from_sq / 8;
    int fc = move->from_sq % 8;
    int tr = move->to_sq / 8;
    int tc = move->to_sq % 8;
    int dr = tr - fr;
    int dc = tc - fc;
    int abs_dr = abs(dr);
    int abs_dc = abs(dc);

    uint32_t flags = CHESS_MOVE_FLAG_NONE;
    int new_ep_sq = CHESS_SQUARE_NONE;
    int ep_capture_sq = CHESS_SQUARE_NONE;
    int castle_rook_from = CHESS_SQUARE_NONE;
    int castle_rook_to = CHESS_SQUARE_NONE;
    ChessPiece placed_piece = moving;

    if (target.type != CHESS_PIECE_EMPTY) {
        flags |= CHESS_MOVE_FLAG_CAPTURE;
    }

    /* Non-pawn moves must not specify a promotion piece */
    if (moving.type != CHESS_PIECE_PAWN && move->promotion != '\0') {
        return CHESS_ERR_INVALID_PROMOTION;
    }

    switch (moving.type) {
        case CHESS_PIECE_PAWN: {
            int forward = (moving.color == CHESS_COLOR_WHITE) ? -1 : 1;
            int start_row = (moving.color == CHESS_COLOR_WHITE) ? 6 : 1;
            int promo_row = (moving.color == CHESS_COLOR_WHITE) ? 0 : 7;

            if (dc == 0 && dr == forward) {
                /* Single step forward: target must be empty */
                if (target.type != CHESS_PIECE_EMPTY) {
                    return CHESS_ERR_PATH_BLOCKED;
                }
            } else if (dc == 0 && dr == 2 * forward && fr == start_row) {
                /* Double step forward from starting rank: both squares must be empty */
                int mid_sq = (fr + forward) * 8 + fc;
                if (state->board[mid_sq].type != CHESS_PIECE_EMPTY ||
                    target.type != CHESS_PIECE_EMPTY) {
                    return CHESS_ERR_PATH_BLOCKED;
                }
                new_ep_sq = mid_sq;
            } else if (abs_dc == 1 && dr == forward) {
                /* Diagonal capture or En passant */
                if (target.type == CHESS_PIECE_EMPTY) {
                    if (move->to_sq != state->en_passant_sq) {
                        return CHESS_ERR_ILLEGAL_PATTERN;
                    }
                    int cap_sq = fr * 8 + tc;
                    ChessPiece ep_pawn = state->board[cap_sq];
                    if (ep_pawn.type != CHESS_PIECE_PAWN ||
                        ep_pawn.color != chess_opposite_color(moving.color)) {
                        return CHESS_ERR_ILLEGAL_PATTERN;
                    }
                    ep_capture_sq = cap_sq;
                    flags |= (CHESS_MOVE_FLAG_CAPTURE | CHESS_MOVE_FLAG_EN_PASSANT);
                }
            } else {
                return CHESS_ERR_ILLEGAL_PATTERN;
            }

            /* Pawn promotion on reaching last rank */
            if (tr == promo_row) {
                if (move->promotion == '\0') {
                    return CHESS_ERR_PROMOTION_REQUIRED;
                }
                ChessPieceType promo_type = promotion_char_to_type(move->promotion);
                if (promo_type == CHESS_PIECE_EMPTY) {
                    return CHESS_ERR_INVALID_PROMOTION;
                }
                placed_piece.type = promo_type;
                flags |= CHESS_MOVE_FLAG_PROMOTION;
            } else if (move->promotion != '\0') {
                return CHESS_ERR_INVALID_PROMOTION;
            }
            break;
        }

        case CHESS_PIECE_KNIGHT:
            if (!((abs_dr == 2 && abs_dc == 1) || (abs_dr == 1 && abs_dc == 2))) {
                return CHESS_ERR_ILLEGAL_PATTERN;
            }
            break;

        case CHESS_PIECE_BISHOP:
            if (abs_dr != abs_dc) {
                return CHESS_ERR_ILLEGAL_PATTERN;
            }
            if (!is_path_clear(state, move->from_sq, move->to_sq)) {
                return CHESS_ERR_PATH_BLOCKED;
            }
            break;

        case CHESS_PIECE_ROOK:
            if (dr != 0 && dc != 0) {
                return CHESS_ERR_ILLEGAL_PATTERN;
            }
            if (!is_path_clear(state, move->from_sq, move->to_sq)) {
                return CHESS_ERR_PATH_BLOCKED;
            }
            break;

        case CHESS_PIECE_QUEEN:
            if (dr != 0 && dc != 0 && abs_dr != abs_dc) {
                return CHESS_ERR_ILLEGAL_PATTERN;
            }
            if (!is_path_clear(state, move->from_sq, move->to_sq)) {
                return CHESS_ERR_PATH_BLOCKED;
            }
            break;

        case CHESS_PIECE_KING:
            if (abs_dr <= 1 && abs_dc <= 1) {
                break;
            }
            /* Castling (O-O and O-O-O) */
            if (dr == 0 && abs_dc == 2) {
                ChessColor enemy = chess_opposite_color(moving.color);
                int king_home = (moving.color == CHESS_COLOR_WHITE) ? 60 : 4;
                if (move->from_sq != king_home) {
                    return CHESS_ERR_ILLEGAL_PATTERN;
                }

                uint8_t needed_right = 0U;
                int pass_sq = CHESS_SQUARE_NONE;
                int extra_empty_sq = CHESS_SQUARE_NONE;

                if (dc == 2) {
                    /* Kingside O-O */
                    needed_right = (moving.color == CHESS_COLOR_WHITE)
                                       ? CHESS_CASTLE_WHITE_KING
                                       : CHESS_CASTLE_BLACK_KING;
                    castle_rook_from = king_home + 3;
                    castle_rook_to = king_home + 1;
                    pass_sq = king_home + 1;
                } else {
                    /* Queenside O-O-O */
                    needed_right = (moving.color == CHESS_COLOR_WHITE)
                                       ? CHESS_CASTLE_WHITE_QUEEN
                                       : CHESS_CASTLE_BLACK_QUEEN;
                    castle_rook_from = king_home - 4;
                    castle_rook_to = king_home - 1;
                    pass_sq = king_home - 1;
                    extra_empty_sq = king_home - 3; /* b1 or b8 */
                }

                if ((state->castling_rights & needed_right) == 0U) {
                    return CHESS_ERR_ILLEGAL_PATTERN;
                }

                ChessPiece rook = state->board[castle_rook_from];
                if (rook.type != CHESS_PIECE_ROOK || rook.color != moving.color) {
                    return CHESS_ERR_ILLEGAL_PATTERN;
                }

                /* Squares between King and Rook must all be empty */
                if (state->board[pass_sq].type != CHESS_PIECE_EMPTY ||
                    state->board[move->to_sq].type != CHESS_PIECE_EMPTY ||
                    (extra_empty_sq != CHESS_SQUARE_NONE &&
                     state->board[extra_empty_sq].type != CHESS_PIECE_EMPTY)) {
                    return CHESS_ERR_PATH_BLOCKED;
                }

                /* King cannot castle out of, through, or into check */
                if (chess_is_square_attacked(state, king_home, enemy) ||
                    chess_is_square_attacked(state, pass_sq, enemy) ||
                    chess_is_square_attacked(state, move->to_sq, enemy)) {
                    return CHESS_ERR_KING_IN_CHECK;
                }

                flags |= CHESS_MOVE_FLAG_CASTLE;
                break;
            }
            return CHESS_ERR_ILLEGAL_PATTERN;

        case CHESS_PIECE_EMPTY:
        default:
            return CHESS_ERR_NO_PIECE;
    }

    /* Apply move onto a copy and verify own King is not left in check */
    GameState next = *state;
    next.board[move->to_sq] = placed_piece;
    next.board[move->from_sq].type = CHESS_PIECE_EMPTY;
    next.board[move->from_sq].color = CHESS_COLOR_NONE;

    if (ep_capture_sq != CHESS_SQUARE_NONE) {
        next.board[ep_capture_sq].type = CHESS_PIECE_EMPTY;
        next.board[ep_capture_sq].color = CHESS_COLOR_NONE;
    }

    if (castle_rook_from != CHESS_SQUARE_NONE) {
        next.board[castle_rook_to] = state->board[castle_rook_from];
        next.board[castle_rook_from].type = CHESS_PIECE_EMPTY;
        next.board[castle_rook_from].color = CHESS_COLOR_NONE;
    }

    if (chess_is_in_check(&next, moving.color)) {
        return CHESS_ERR_KING_IN_CHECK;
    }

    /* Finalize next state */
    update_castling_rights(&next, move->from_sq, move->to_sq);
    next.en_passant_sq = new_ep_sq;
    next.turn = chess_opposite_color(moving.color);
    next.ply = state->ply + 1;

    if (moving.type == CHESS_PIECE_PAWN || (flags & CHESS_MOVE_FLAG_CAPTURE) != 0U) {
        next.halfmove_clock = 0;
    } else {
        next.halfmove_clock = state->halfmove_clock + 1;
    }

    if (chess_is_in_check(&next, next.turn)) {
        flags |= CHESS_MOVE_FLAG_CHECK;
    }

    record_position_hash(&next);

    *out_next = next;
    if (out_flags != NULL) {
        *out_flags = flags;
    }
    return CHESS_OK;
}

static int try_candidate_move(const GameState *state, int from_sq, int to_sq, char promo)
{
    ChessMove m;
    GameState tmp;
    m.from_sq = from_sq;
    m.to_sq = to_sq;
    m.promotion = promo;
    return (chess_try_move(state, &m, &tmp, NULL) == CHESS_OK) ? 1 : 0;
}

int chess_has_any_legal_move(const GameState *state)
{
    if (state == NULL ||
        (state->turn != CHESS_COLOR_WHITE && state->turn != CHESS_COLOR_BLACK)) {
        return 0;
    }

    static const int knight_dr[8] = { -2, -2, -1, -1,  1,  1,  2,  2 };
    static const int knight_dc[8] = { -1,  1, -2,  2, -2,  2, -1,  1 };
    static const int ray_dr[8]    = { -1,  1,  0,  0, -1, -1,  1,  1 };
    static const int ray_dc[8]    = {  0,  0, -1,  1, -1,  1, -1,  1 };

    for (int sq = 0; sq < CHESS_BOARD_SIZE; ++sq) {
        ChessPiece p = state->board[sq];
        if (p.type == CHESS_PIECE_EMPTY || p.color != state->turn) {
            continue;
        }

        int r = sq / 8;
        int c = sq % 8;

        switch (p.type) {
            case CHESS_PIECE_PAWN: {
                int forward = (p.color == CHESS_COLOR_WHITE) ? -1 : 1;
                int promo_row = (p.color == CHESS_COLOR_WHITE) ? 0 : 7;
                int nr = r + forward;
                if (nr >= 0 && nr < 8) {
                    char promo = (nr == promo_row) ? 'q' : '\0';
                    if (try_candidate_move(state, sq, nr * 8 + c, promo)) {
                        return 1;
                    }
                    if (c > 0 && try_candidate_move(state, sq, nr * 8 + (c - 1), promo)) {
                        return 1;
                    }
                    if (c < 7 && try_candidate_move(state, sq, nr * 8 + (c + 1), promo)) {
                        return 1;
                    }
                }
                int nr2 = r + 2 * forward;
                if (nr2 >= 0 && nr2 < 8) {
                    if (try_candidate_move(state, sq, nr2 * 8 + c, '\0')) {
                        return 1;
                    }
                }
                break;
            }

            case CHESS_PIECE_KNIGHT:
                for (int i = 0; i < 8; ++i) {
                    int nr = r + knight_dr[i];
                    int nc = c + knight_dc[i];
                    if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
                        if (try_candidate_move(state, sq, nr * 8 + nc, '\0')) {
                            return 1;
                        }
                    }
                }
                break;

            case CHESS_PIECE_KING:
                for (int dr = -1; dr <= 1; ++dr) {
                    for (int dc = -1; dc <= 1; ++dc) {
                        if (dr == 0 && dc == 0) {
                            continue;
                        }
                        int nr = r + dr;
                        int nc = c + dc;
                        if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
                            if (try_candidate_move(state, sq, nr * 8 + nc, '\0')) {
                                return 1;
                            }
                        }
                    }
                }
                break;

            case CHESS_PIECE_ROOK:
            case CHESS_PIECE_BISHOP:
            case CHESS_PIECE_QUEEN: {
                int start_d = (p.type == CHESS_PIECE_BISHOP) ? 4 : 0;
                int end_d   = (p.type == CHESS_PIECE_ROOK)   ? 4 : 8;
                for (int d = start_d; d < end_d; ++d) {
                    int nr = r + ray_dr[d];
                    int nc = c + ray_dc[d];
                    while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
                        int target_sq = nr * 8 + nc;
                        ChessPiece t = state->board[target_sq];
                        if (t.type != CHESS_PIECE_EMPTY && t.color == p.color) {
                            break;
                        }
                        if (try_candidate_move(state, sq, target_sq, '\0')) {
                            return 1;
                        }
                        if (t.type != CHESS_PIECE_EMPTY) {
                            break;
                        }
                        nr += ray_dr[d];
                        nc += ray_dc[d];
                    }
                }
                break;
            }

            case CHESS_PIECE_EMPTY:
            default:
                break;
        }
    }

    return 0;
}

int chess_is_threefold_repetition(const GameState *state)
{
    if (state == NULL || state->history_count < 3U) {
        return 0;
    }
    uint64_t current_hash = chess_compute_position_hash(state);
    int matches = 0;
    for (size_t i = 0U; i < state->history_count; ++i) {
        if (state->position_hashes[i] == current_hash) {
            matches++;
            if (matches >= 3) {
                return 1;
            }
        }
    }
    return 0;
}

int chess_is_fifty_move_draw(const GameState *state)
{
    if (state == NULL) {
        return 0;
    }
    return (state->halfmove_clock >= 100) ? 1 : 0;
}

int chess_is_insufficient_material(const GameState *state)
{
    if (state == NULL) {
        return 0;
    }

    int white_bishops = 0;
    int black_bishops = 0;
    int white_knights = 0;
    int black_knights = 0;
    int white_bishop_sq_color = -1;
    int black_bishop_sq_color = -1;

    for (int sq = 0; sq < CHESS_BOARD_SIZE; ++sq) {
        ChessPiece p = state->board[sq];
        if (p.type == CHESS_PIECE_EMPTY || p.type == CHESS_PIECE_KING) {
            continue;
        }
        /* Any Pawn, Rook, or Queen can still deliver checkmate */
        if (p.type == CHESS_PIECE_PAWN ||
            p.type == CHESS_PIECE_ROOK ||
            p.type == CHESS_PIECE_QUEEN) {
            return 0;
        }
        int sq_color = ((sq / 8) + (sq % 8)) % 2;
        if (p.type == CHESS_PIECE_BISHOP) {
            if (p.color == CHESS_COLOR_WHITE) {
                white_bishops++;
                white_bishop_sq_color = sq_color;
            } else {
                black_bishops++;
                black_bishop_sq_color = sq_color;
            }
        } else if (p.type == CHESS_PIECE_KNIGHT) {
            if (p.color == CHESS_COLOR_WHITE) {
                white_knights++;
            } else {
                black_knights++;
            }
        }
    }

    int total_minor = white_bishops + black_bishops + white_knights + black_knights;

    /* K vs K, K+B vs K, or K+N vs K */
    if (total_minor <= 1) {
        return 1;
    }

    /* K+B vs K+B with both bishops on same-colored squares (P-07) */
    if (total_minor == 2 && white_bishops == 1 && black_bishops == 1 &&
        white_bishop_sq_color == black_bishop_sq_color) {
        return 1;
    }

    return 0;
}

ChessStatus chess_evaluate(const GameState *state,
                           ChessOutcome *out_outcome,
                           ChessEndReason *out_reason)
{
    if (state == NULL || out_outcome == NULL || out_reason == NULL) {
        return CHESS_ERR_INVALID_ARG;
    }
    if (state->turn != CHESS_COLOR_WHITE && state->turn != CHESS_COLOR_BLACK) {
        return CHESS_ERR_INVALID_ARG;
    }

    /* Per technical-design.md section 7:
     * Check legal moves FIRST so a checkmate on ply 100 is not downgraded to a 50-move draw. */
    if (!chess_has_any_legal_move(state)) {
        if (chess_is_in_check(state, state->turn)) {
            *out_outcome = (state->turn == CHESS_COLOR_WHITE)
                               ? CHESS_OUTCOME_BLACK_WIN
                               : CHESS_OUTCOME_WHITE_WIN;
            *out_reason = CHESS_END_CHECKMATE;
        } else {
            *out_outcome = CHESS_OUTCOME_DRAW;
            *out_reason = CHESS_END_STALEMATE;
        }
        return CHESS_OK;
    }

    if (chess_is_threefold_repetition(state)) {
        *out_outcome = CHESS_OUTCOME_DRAW;
        *out_reason = CHESS_END_REPETITION;
        return CHESS_OK;
    }

    if (chess_is_fifty_move_draw(state)) {
        *out_outcome = CHESS_OUTCOME_DRAW;
        *out_reason = CHESS_END_FIFTY_MOVE;
        return CHESS_OK;
    }

    if (chess_is_insufficient_material(state)) {
        *out_outcome = CHESS_OUTCOME_DRAW;
        *out_reason = CHESS_END_INSUFFICIENT_MATERIAL;
        return CHESS_OK;
    }

    *out_outcome = CHESS_OUTCOME_ONGOING;
    *out_reason = CHESS_END_NONE;
    return CHESS_OK;
}

const char *chess_outcome_to_str(ChessOutcome outcome)
{
    switch (outcome) {
        case CHESS_OUTCOME_WHITE_WIN: return "WHITE_WIN";
        case CHESS_OUTCOME_BLACK_WIN: return "BLACK_WIN";
        case CHESS_OUTCOME_DRAW:      return "DRAW";
        case CHESS_OUTCOME_ONGOING:
        default:                      return "ONGOING";
    }
}

const char *chess_end_reason_to_str(ChessEndReason reason)
{
    switch (reason) {
        case CHESS_END_CHECKMATE:             return "CHECKMATE";
        case CHESS_END_STALEMATE:             return "STALEMATE";
        case CHESS_END_REPETITION:            return "REPETITION";
        case CHESS_END_FIFTY_MOVE:            return "FIFTY_MOVE";
        case CHESS_END_INSUFFICIENT_MATERIAL: return "INSUFFICIENT_MATERIAL";
        case CHESS_END_NONE:
        default:                              return "NONE";
    }
}
