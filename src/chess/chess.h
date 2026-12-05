#ifndef ONLINE_CHESS_CHESS_H
#define ONLINE_CHESS_CHESS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CHESS_BOARD_SIZE         64
#define CHESS_BOARD_STR_LEN      65  /* 64 squares + NUL terminator */
#define CHESS_MAX_HISTORY_PLIES  512
#define CHESS_SQUARE_NONE        (-1)

/* Castling rights bitmask */
#define CHESS_CASTLE_WHITE_KING  (1U << 0)
#define CHESS_CASTLE_WHITE_QUEEN (1U << 1)
#define CHESS_CASTLE_BLACK_KING  (1U << 2)
#define CHESS_CASTLE_BLACK_QUEEN (1U << 3)
#define CHESS_CASTLE_ALL         (CHESS_CASTLE_WHITE_KING | CHESS_CASTLE_WHITE_QUEEN | \
                                  CHESS_CASTLE_BLACK_KING | CHESS_CASTLE_BLACK_QUEEN)

/* Move metadata flags (saved in SQLite moves.move_flags and protocol events) */
#define CHESS_MOVE_FLAG_NONE       0U
#define CHESS_MOVE_FLAG_CAPTURE    (1U << 0)
#define CHESS_MOVE_FLAG_CASTLE     (1U << 1)
#define CHESS_MOVE_FLAG_EN_PASSANT (1U << 2)
#define CHESS_MOVE_FLAG_PROMOTION  (1U << 3)
#define CHESS_MOVE_FLAG_CHECK      (1U << 4)

typedef enum {
    CHESS_COLOR_NONE  = 0,
    CHESS_COLOR_WHITE = 1,
    CHESS_COLOR_BLACK = 2
} ChessColor;

typedef enum {
    CHESS_PIECE_EMPTY = 0,
    CHESS_PIECE_PAWN,
    CHESS_PIECE_KNIGHT,
    CHESS_PIECE_BISHOP,
    CHESS_PIECE_ROOK,
    CHESS_PIECE_QUEEN,
    CHESS_PIECE_KING
} ChessPieceType;

typedef struct {
    ChessPieceType type;
    ChessColor     color;
} ChessPiece;

/* Return status for chess_try_move() and helpers */
typedef enum {
    CHESS_OK = 0,
    CHESS_ERR_INVALID_ARG = -1,
    CHESS_ERR_OUT_OF_BOUNDS = -2,
    CHESS_ERR_NO_PIECE = -3,
    CHESS_ERR_WRONG_COLOR = -4,
    CHESS_ERR_FRIENDLY_TARGET = -5,
    CHESS_ERR_ILLEGAL_PATTERN = -6,
    CHESS_ERR_PATH_BLOCKED = -7,
    CHESS_ERR_KING_IN_CHECK = -8,
    CHESS_ERR_PROMOTION_REQUIRED = -9,
    CHESS_ERR_INVALID_PROMOTION = -10
} ChessStatus;

/* Move representation:
 * Squares use row-major order from White's perspective:
 *   0 = a8, 7 = h8, 56 = a1, 63 = h1
 *   row = sq / 8 (0..7 => rank 8..1)
 *   col = sq % 8 (0..7 => file a..h)
 */
typedef struct {
    int  from_sq;
    int  to_sq;
    char promotion; /* 0 if none, or 'q', 'r', 'b', 'n' */
} ChessMove;

/* Complete chess game state (technical-design.md sections 4 & 7) */
typedef struct {
    ChessPiece board[CHESS_BOARD_SIZE];
    ChessColor turn;
    uint8_t    castling_rights;
    int        en_passant_sq;     /* CHESS_SQUARE_NONE (-1) if unavailable */
    int        halfmove_clock;    /* Plies since last pawn move or capture */
    int        ply;               /* Total half-moves played (starts at 0) */
    uint64_t   position_hashes[CHESS_MAX_HISTORY_PLIES];
    size_t     history_count;
} GameState;

/* Lifecycle and initialization */
void chess_init(GameState *state);
void chess_clear_board(GameState *state, ChessColor turn);

/* Coordinate and piece helpers */
int chess_square_from_coords(int row, int col);
int chess_square_row(int sq);
int chess_square_col(int sq);
int chess_square_from_str(const char *str, int *out_sq);
int chess_square_to_str(int sq, char out_str[3]);

char chess_piece_to_char(ChessPiece piece);
ChessPiece chess_piece_from_char(char ch);
ChessColor chess_opposite_color(ChessColor color);

/* Board serialization matching protocol "board" field (a8..h1, 64 chars + NUL) */
ChessStatus chess_board_to_str(const GameState *state, char out_str[CHESS_BOARD_STR_LEN]);
ChessStatus chess_load_board_str(GameState *state,
                                 const char *board_str,
                                 ChessColor turn,
                                 uint8_t castling_rights,
                                 int en_passant_sq,
                                 int halfmove_clock);

/* Position hashing (for 3-fold repetition tracking) */
uint64_t chess_compute_position_hash(const GameState *state);

/* Attack and check detection */
int chess_find_king(const GameState *state, ChessColor color);
int chess_is_square_attacked(const GameState *state, int sq, ChessColor by_color);
int chess_is_in_check(const GameState *state, ChessColor color);

/* Game evaluation outcomes and end reasons (technical-design.md sections 5 & 7) */
typedef enum {
    CHESS_OUTCOME_ONGOING   = 0,
    CHESS_OUTCOME_WHITE_WIN = 1,
    CHESS_OUTCOME_BLACK_WIN = 2,
    CHESS_OUTCOME_DRAW      = 3
} ChessOutcome;

typedef enum {
    CHESS_END_NONE                  = 0,
    CHESS_END_CHECKMATE             = 1,
    CHESS_END_STALEMATE             = 2,
    CHESS_END_REPETITION            = 3,
    CHESS_END_FIFTY_MOVE            = 4,
    CHESS_END_INSUFFICIENT_MATERIAL = 5
} ChessEndReason;

/* Validate and apply a move without mutating `state` on error */
ChessStatus chess_try_move(const GameState *state,
                           const ChessMove *move,
                           GameState *out_next,
                           uint32_t *out_flags);

/* Legal move & endgame evaluation (FR-08, P-07) */
int chess_has_any_legal_move(const GameState *state);
int chess_is_threefold_repetition(const GameState *state);
int chess_is_fifty_move_draw(const GameState *state);
int chess_is_insufficient_material(const GameState *state);

ChessStatus chess_evaluate(const GameState *state,
                           ChessOutcome *out_outcome,
                           ChessEndReason *out_reason);

const char *chess_outcome_to_str(ChessOutcome outcome);
const char *chess_end_reason_to_str(ChessEndReason reason);

#ifdef __cplusplus
}
#endif

#endif /* ONLINE_CHESS_CHESS_H */
