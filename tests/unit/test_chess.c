#include "unity.h"
#include "chess/chess.h"

#include <string.h>

static GameState g_state;

void setUp(void)
{
    chess_init(&g_state);
}

void tearDown(void)
{
}

static int sq_of(const char *name)
{
    int sq = CHESS_SQUARE_NONE;
    TEST_ASSERT_TRUE(chess_square_from_str(name, &sq));
    return sq;
}

static ChessMove make_move(const char *from, const char *to, char promo)
{
    ChessMove m;
    m.from_sq = sq_of(from);
    m.to_sq = sq_of(to);
    m.promotion = promo;
    return m;
}

static void test_init_and_board_serialization(void)
{
    /* NULL safety */
    chess_init(NULL);
    chess_clear_board(NULL, CHESS_COLOR_WHITE);

    char board_str[CHESS_BOARD_STR_LEN];
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_board_to_str(&g_state, board_str));
    TEST_ASSERT_EQUAL_STRING(
        "rnbqkbnr"
        "pppppppp"
        "........"
        "........"
        "........"
        "........"
        "PPPPPPPP"
        "RNBQKBNR",
        board_str);
    TEST_ASSERT_EQUAL_INT(CHESS_COLOR_WHITE, g_state.turn);
    TEST_ASSERT_EQUAL_UINT8(CHESS_CASTLE_ALL, g_state.castling_rights);
    TEST_ASSERT_EQUAL_INT(CHESS_SQUARE_NONE, g_state.en_passant_sq);
    TEST_ASSERT_EQUAL_INT(0, g_state.halfmove_clock);
    TEST_ASSERT_EQUAL_INT(0, g_state.ply);
    TEST_ASSERT_EQUAL_SIZE_T(1U, g_state.history_count);

    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_ARG, chess_board_to_str(NULL, board_str));
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_ARG, chess_board_to_str(&g_state, NULL));

    /* Clear board */
    chess_clear_board(&g_state, CHESS_COLOR_BLACK);
    TEST_ASSERT_EQUAL_INT(CHESS_COLOR_BLACK, g_state.turn);
    TEST_ASSERT_EQUAL_INT(CHESS_SQUARE_NONE, g_state.en_passant_sq);
    TEST_ASSERT_EQUAL_SIZE_T(1U, g_state.history_count);
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_board_to_str(&g_state, board_str));
    TEST_ASSERT_EQUAL_STRING(
        "................................................................",
        board_str);

    chess_clear_board(&g_state, CHESS_COLOR_NONE);
    TEST_ASSERT_EQUAL_INT(CHESS_COLOR_WHITE, g_state.turn);

    /* chess_load_board_str error checks */
    const char *empty64 = "................................................................";
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_ARG,
                          chess_load_board_str(NULL, empty64, CHESS_COLOR_WHITE, 0, -1, 0));
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_ARG,
                          chess_load_board_str(&g_state, NULL, CHESS_COLOR_WHITE, 0, -1, 0));
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_ARG,
                          chess_load_board_str(&g_state, empty64, CHESS_COLOR_NONE, 0, -1, 0));
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_ARG,
                          chess_load_board_str(&g_state, "short", CHESS_COLOR_WHITE, 0, -1, 0));
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_OUT_OF_BOUNDS,
                          chess_load_board_str(&g_state, empty64, CHESS_COLOR_WHITE, 0, 64, 0));
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_OUT_OF_BOUNDS,
                          chess_load_board_str(&g_state, empty64, CHESS_COLOR_WHITE, 0, -2, 0));

    char bad_board[CHESS_BOARD_STR_LEN];
    memcpy(bad_board, empty64, CHESS_BOARD_STR_LEN);
    bad_board[10] = 'X';
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_ARG,
                          chess_load_board_str(&g_state, bad_board, CHESS_COLOR_WHITE, 0, -1, 0));

    /* Valid custom load */
    TEST_ASSERT_EQUAL_INT(CHESS_OK,
                          chess_load_board_str(&g_state, empty64, CHESS_COLOR_BLACK,
                                               CHESS_CASTLE_WHITE_KING, sq_of("e3"), 5));
    TEST_ASSERT_EQUAL_INT(CHESS_COLOR_BLACK, g_state.turn);
    TEST_ASSERT_EQUAL_UINT8(CHESS_CASTLE_WHITE_KING, g_state.castling_rights);
    TEST_ASSERT_EQUAL_INT(sq_of("e3"), g_state.en_passant_sq);
    TEST_ASSERT_EQUAL_INT(5, g_state.halfmove_clock);
}

static void test_coordinate_and_piece_helpers(void)
{
    /* Coordinates */
    TEST_ASSERT_EQUAL_INT(0, chess_square_from_coords(0, 0));
    TEST_ASSERT_EQUAL_INT(63, chess_square_from_coords(7, 7));
    TEST_ASSERT_EQUAL_INT(CHESS_SQUARE_NONE, chess_square_from_coords(-1, 0));
    TEST_ASSERT_EQUAL_INT(CHESS_SQUARE_NONE, chess_square_from_coords(8, 0));
    TEST_ASSERT_EQUAL_INT(CHESS_SQUARE_NONE, chess_square_from_coords(0, -1));
    TEST_ASSERT_EQUAL_INT(CHESS_SQUARE_NONE, chess_square_from_coords(0, 8));

    TEST_ASSERT_EQUAL_INT(0, chess_square_row(0));
    TEST_ASSERT_EQUAL_INT(7, chess_square_row(63));
    TEST_ASSERT_EQUAL_INT(-1, chess_square_row(-1));
    TEST_ASSERT_EQUAL_INT(-1, chess_square_row(64));

    TEST_ASSERT_EQUAL_INT(0, chess_square_col(0));
    TEST_ASSERT_EQUAL_INT(7, chess_square_col(63));
    TEST_ASSERT_EQUAL_INT(-1, chess_square_col(-1));
    TEST_ASSERT_EQUAL_INT(-1, chess_square_col(64));

    /* String square conversion */
    int sq = -1;
    TEST_ASSERT_TRUE(chess_square_from_str("a8", &sq));
    TEST_ASSERT_EQUAL_INT(0, sq);
    TEST_ASSERT_TRUE(chess_square_from_str("h1", &sq));
    TEST_ASSERT_EQUAL_INT(63, sq);
    TEST_ASSERT_TRUE(chess_square_from_str("e2", &sq));
    TEST_ASSERT_EQUAL_INT(52, sq);

    TEST_ASSERT_FALSE(chess_square_from_str(NULL, &sq));
    TEST_ASSERT_FALSE(chess_square_from_str("e2", NULL));
    TEST_ASSERT_FALSE(chess_square_from_str("i1", &sq));
    TEST_ASSERT_FALSE(chess_square_from_str("a0", &sq));
    TEST_ASSERT_FALSE(chess_square_from_str("a9", &sq));
    TEST_ASSERT_FALSE(chess_square_from_str("e22", &sq));
    TEST_ASSERT_FALSE(chess_square_from_str("", &sq));

    char sq_str[3];
    TEST_ASSERT_TRUE(chess_square_to_str(0, sq_str));
    TEST_ASSERT_EQUAL_STRING("a8", sq_str);
    TEST_ASSERT_TRUE(chess_square_to_str(63, sq_str));
    TEST_ASSERT_EQUAL_STRING("h1", sq_str);
    TEST_ASSERT_TRUE(chess_square_to_str(52, sq_str));
    TEST_ASSERT_EQUAL_STRING("e2", sq_str);
    TEST_ASSERT_FALSE(chess_square_to_str(-1, sq_str));
    TEST_ASSERT_FALSE(chess_square_to_str(64, sq_str));
    TEST_ASSERT_FALSE(chess_square_to_str(0, NULL));

    /* Opposite color */
    TEST_ASSERT_EQUAL_INT(CHESS_COLOR_BLACK, chess_opposite_color(CHESS_COLOR_WHITE));
    TEST_ASSERT_EQUAL_INT(CHESS_COLOR_WHITE, chess_opposite_color(CHESS_COLOR_BLACK));
    TEST_ASSERT_EQUAL_INT(CHESS_COLOR_NONE, chess_opposite_color(CHESS_COLOR_NONE));

    /* Piece char roundtrip */
    const char *pieces = "PNBRQKpnbrqk.";
    for (size_t i = 0; pieces[i] != '\0'; ++i) {
        ChessPiece p = chess_piece_from_char(pieces[i]);
        TEST_ASSERT_EQUAL_CHAR(pieces[i], chess_piece_to_char(p));
    }
    ChessPiece no_color_pawn = { CHESS_PIECE_PAWN, CHESS_COLOR_NONE };
    TEST_ASSERT_EQUAL_CHAR('.', chess_piece_to_char(no_color_pawn));

    /* Position hash */
    TEST_ASSERT_EQUAL_UINT64(0ULL, chess_compute_position_hash(NULL));
    uint64_t h1 = chess_compute_position_hash(&g_state);
    GameState copy = g_state;
    copy.turn = CHESS_COLOR_BLACK;
    TEST_ASSERT_NOT_EQUAL(h1, chess_compute_position_hash(&copy));
}

static void test_pawn_moves_and_captures(void)
{
    GameState next;
    uint32_t flags = 0;

    /* White double push e2->e4 sets en passant target e3 */
    ChessMove m1 = make_move("e2", "e4", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&g_state, &m1, &next, &flags));
    TEST_ASSERT_EQUAL_INT(sq_of("e3"), next.en_passant_sq);
    TEST_ASSERT_EQUAL_INT(CHESS_COLOR_BLACK, next.turn);
    TEST_ASSERT_EQUAL_INT(1, next.ply);
    TEST_ASSERT_EQUAL_INT(0, next.halfmove_clock);
    TEST_ASSERT_EQUAL_UINT32(CHESS_MOVE_FLAG_NONE, flags);

    /* Black double push d7->d5 sets en passant target d6 */
    ChessMove m2 = make_move("d7", "d5", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&next, &m2, &g_state, &flags));
    TEST_ASSERT_EQUAL_INT(sq_of("d6"), g_state.en_passant_sq);

    /* White diagonal capture e4xd5 */
    ChessMove m3 = make_move("e4", "d5", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&g_state, &m3, &next, &flags));
    TEST_ASSERT_TRUE((flags & CHESS_MOVE_FLAG_CAPTURE) != 0U);
    TEST_ASSERT_EQUAL_INT(CHESS_SQUARE_NONE, next.en_passant_sq);

    /* Black single push c7->c6 */
    ChessMove m4 = make_move("c7", "c6", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&next, &m4, &g_state, &flags));

    /* White single push d5->d6 and blocked double push from non-start rank */
    ChessMove bad_double = make_move("d5", "d7", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_ILLEGAL_PATTERN,
                          chess_try_move(&g_state, &bad_double, &next, NULL));

    /* Diagonal move onto empty square is illegal */
    ChessMove bad_diag = make_move("d5", "e6", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_ILLEGAL_PATTERN,
                          chess_try_move(&g_state, &bad_diag, &next, NULL));

    /* Backward pawn move is illegal */
    ChessMove bad_back = make_move("d5", "d4", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_ILLEGAL_PATTERN,
                          chess_try_move(&g_state, &bad_back, &next, NULL));

    /* Non-last-rank pawn specifying promotion char is rejected */
    ChessMove bad_promo_early = make_move("d5", "d6", 'q');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_PROMOTION,
                          chess_try_move(&g_state, &bad_promo_early, &next, NULL));

    /* Pawn blocked directly in front or on double-step intermediate square */
    const char *blocked_board =
        "....k..."
        "........"
        "........"
        "........"
        "........"
        "....p..."
        "....P..."
        "....K...";
    TEST_ASSERT_EQUAL_INT(CHESS_OK,
                          chess_load_board_str(&g_state, blocked_board,
                                               CHESS_COLOR_WHITE, 0, -1, 0));
    ChessMove blk1 = make_move("e2", "e3", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_PATH_BLOCKED, chess_try_move(&g_state, &blk1, &next, NULL));
    ChessMove blk2 = make_move("e2", "e4", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_PATH_BLOCKED, chess_try_move(&g_state, &blk2, &next, NULL));

    /* Promotion row checks (Part 1 rejects missing promo and defers full promo to Part 2) */
    const char *promo_board =
        "....k..."
        "P......."
        "........"
        "........"
        "........"
        "........"
        "........"
        "....K...";
    TEST_ASSERT_EQUAL_INT(CHESS_OK,
                          chess_load_board_str(&g_state, promo_board,
                                               CHESS_COLOR_WHITE, 0, -1, 0));
    ChessMove promo_missing = make_move("a7", "a8", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_PROMOTION_REQUIRED,
                          chess_try_move(&g_state, &promo_missing, &next, NULL));
    ChessMove promo_bad_char = make_move("a7", "a8", 'k');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_PROMOTION,
                          chess_try_move(&g_state, &promo_bad_char, &next, NULL));
}

static void test_knight_bishop_rook_queen_king_moves(void)
{
    GameState next;
    uint32_t flags = 0;

    /* Knight jumps over pawns from starting position */
    ChessMove kn_ok = make_move("g1", "f3", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&g_state, &kn_ok, &next, &flags));
    TEST_ASSERT_EQUAL_INT(1, next.halfmove_clock);

    /* Non-pawn move with promotion char is invalid */
    ChessMove kn_promo = make_move("b8", "c6", 'q');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_PROMOTION,
                          chess_try_move(&next, &kn_promo, &g_state, NULL));

    /* Knight illegal straight move */
    ChessMove kn_bad = make_move("b8", "b6", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_ILLEGAL_PATTERN,
                          chess_try_move(&next, &kn_bad, &g_state, NULL));

    /* Open board with Bishop, Rook, Queen, King and blocking pieces */
    const char *mid_board =
        "k......."
        "........"
        "...p...."
        "........"
        ".R.Q.B.."
        "........"
        "...P...."
        "....K...";
    TEST_ASSERT_EQUAL_INT(CHESS_OK,
                          chess_load_board_str(&g_state, mid_board,
                                               CHESS_COLOR_WHITE, 0, -1, 0));

    /* Bishop diagonal valid, blocked, and non-diagonal */
    ChessMove b_ok = make_move("f4", "h6", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&g_state, &b_ok, &next, NULL));
    ChessMove b_cap = make_move("f4", "d6", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&g_state, &b_cap, &next, &flags));
    TEST_ASSERT_TRUE((flags & CHESS_MOVE_FLAG_CAPTURE) != 0U);
    ChessMove b_blk = make_move("f4", "c7", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_PATH_BLOCKED, chess_try_move(&g_state, &b_blk, &next, NULL));
    ChessMove b_bad = make_move("f4", "f6", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_ILLEGAL_PATTERN, chess_try_move(&g_state, &b_bad, &next, NULL));

    /* Rook vertical/horizontal valid, blocked, and diagonal illegal */
    ChessMove r_ok = make_move("b4", "b7", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&g_state, &r_ok, &next, NULL));
    ChessMove r_blk = make_move("b4", "e4", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_PATH_BLOCKED, chess_try_move(&g_state, &r_blk, &next, NULL));
    ChessMove r_bad = make_move("b4", "c5", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_ILLEGAL_PATTERN, chess_try_move(&g_state, &r_bad, &next, NULL));

    /* Queen orthogonal & diagonal valid, blocked, and knight-like illegal */
    ChessMove q_diag = make_move("d4", "a7", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&g_state, &q_diag, &next, &flags));
    TEST_ASSERT_TRUE((flags & CHESS_MOVE_FLAG_CHECK) != 0U);
    ChessMove q_blk = make_move("d4", "d7", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_PATH_BLOCKED, chess_try_move(&g_state, &q_blk, &next, NULL));
    ChessMove q_bad = make_move("d4", "e6", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_ILLEGAL_PATTERN, chess_try_move(&g_state, &q_bad, &next, NULL));

    /* King 1-square move valid, 2-square illegal */
    ChessMove k_ok = make_move("e1", "f2", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&g_state, &k_ok, &next, NULL));
    ChessMove k_bad = make_move("e1", "g1", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_ILLEGAL_PATTERN, chess_try_move(&g_state, &k_bad, &next, NULL));
}

static void test_move_validation_errors_and_immutability(void)
{
    GameState original = g_state;
    GameState next;
    ChessMove m = make_move("e2", "e4", '\0');

    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_ARG, chess_try_move(NULL, &m, &next, NULL));
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_ARG, chess_try_move(&g_state, NULL, &next, NULL));
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_INVALID_ARG, chess_try_move(&g_state, &m, NULL, NULL));

    ChessMove oob1 = { -1, 10, '\0' };
    ChessMove oob2 = { 10, 64, '\0' };
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_OUT_OF_BOUNDS, chess_try_move(&g_state, &oob1, &next, NULL));
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_OUT_OF_BOUNDS, chess_try_move(&g_state, &oob2, &next, NULL));

    ChessMove same = make_move("e2", "e2", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_ILLEGAL_PATTERN, chess_try_move(&g_state, &same, &next, NULL));

    ChessMove empty_src = make_move("e4", "e5", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_NO_PIECE, chess_try_move(&g_state, &empty_src, &next, NULL));

    ChessMove wrong_color = make_move("e7", "e5", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_WRONG_COLOR, chess_try_move(&g_state, &wrong_color, &next, NULL));

    ChessMove friendly = make_move("g1", "e2", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_FRIENDLY_TARGET, chess_try_move(&g_state, &friendly, &next, NULL));

    /* Original state must be byte-for-byte intact */
    TEST_ASSERT_EQUAL_MEMORY(&original, &g_state, sizeof(GameState));

    /* Direct king capture must be rejected */
    const char *king_cap_board =
        "....k..."
        "....R..."
        "........"
        "........"
        "........"
        "........"
        "........"
        "....K...";
    TEST_ASSERT_EQUAL_INT(CHESS_OK,
                          chess_load_board_str(&g_state, king_cap_board,
                                               CHESS_COLOR_WHITE, 0, -1, 0));
    ChessMove cap_king = make_move("e7", "e8", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_ILLEGAL_PATTERN, chess_try_move(&g_state, &cap_king, &next, NULL));
}

static void test_attack_detection_and_king_safety(void)
{
    /* Attack helper edge cases */
    TEST_ASSERT_EQUAL_INT(CHESS_SQUARE_NONE, chess_find_king(NULL, CHESS_COLOR_WHITE));
    TEST_ASSERT_EQUAL_INT(CHESS_SQUARE_NONE, chess_find_king(&g_state, CHESS_COLOR_NONE));
    TEST_ASSERT_FALSE(chess_is_square_attacked(NULL, 0, CHESS_COLOR_WHITE));
    TEST_ASSERT_FALSE(chess_is_square_attacked(&g_state, -1, CHESS_COLOR_WHITE));
    TEST_ASSERT_FALSE(chess_is_square_attacked(&g_state, 64, CHESS_COLOR_WHITE));
    TEST_ASSERT_FALSE(chess_is_square_attacked(&g_state, 0, CHESS_COLOR_NONE));

    /* Missing king -> not in check */
    chess_clear_board(&g_state, CHESS_COLOR_WHITE);
    TEST_ASSERT_FALSE(chess_is_in_check(&g_state, CHESS_COLOR_WHITE));

    /* Test Pawn, Knight, Bishop, Rook, Queen, King attack detection */
    const char *atk_board =
        "k......."
        "..p....."
        "........"
        "....n..."
        "..B....."
        ".....P.."
        "....r..."
        "....K...";
    TEST_ASSERT_EQUAL_INT(CHESS_OK,
                          chess_load_board_str(&g_state, atk_board,
                                               CHESS_COLOR_WHITE, 0, -1, 0));
    /* Black pawn on c7 attacks b6 and d6 */
    TEST_ASSERT_TRUE(chess_is_square_attacked(&g_state, sq_of("b6"), CHESS_COLOR_BLACK));
    TEST_ASSERT_TRUE(chess_is_square_attacked(&g_state, sq_of("d6"), CHESS_COLOR_BLACK));
    /* White pawn on f3 attacks e4 and g4 */
    TEST_ASSERT_TRUE(chess_is_square_attacked(&g_state, sq_of("e4"), CHESS_COLOR_WHITE));
    TEST_ASSERT_TRUE(chess_is_square_attacked(&g_state, sq_of("g4"), CHESS_COLOR_WHITE));
    /* Black knight on e5 attacks d3 */
    TEST_ASSERT_TRUE(chess_is_square_attacked(&g_state, sq_of("d3"), CHESS_COLOR_BLACK));
    /* White bishop on c4 attacks f7 */
    TEST_ASSERT_TRUE(chess_is_square_attacked(&g_state, sq_of("f7"), CHESS_COLOR_WHITE));
    /* Black king on a8 attacks b7 */
    TEST_ASSERT_TRUE(chess_is_square_attacked(&g_state, sq_of("b7"), CHESS_COLOR_BLACK));
    /* White king on e1 is in check from Black rook on e2 */
    TEST_ASSERT_TRUE(chess_is_in_check(&g_state, CHESS_COLOR_WHITE));

    /* Must resolve check: unrelated Bishop move is illegal */
    GameState next;
    ChessMove ignore_check = make_move("c4", "d5", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_KING_IN_CHECK,
                          chess_try_move(&g_state, &ignore_check, &next, NULL));

    /* Moving King to e2 to capture undefended rook resolves check */
    ChessMove cap_checker = make_move("e1", "e2", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&g_state, &cap_checker, &next, NULL));
    TEST_ASSERT_FALSE(chess_is_in_check(&next, CHESS_COLOR_WHITE));

    /* Pinned piece test: White rook on e2 pinned by Black rook on e8 to White king on e1 */
    const char *pin_board =
        "k...r..."
        "........"
        "........"
        "........"
        "........"
        "........"
        "....R..."
        "....K...";
    TEST_ASSERT_EQUAL_INT(CHESS_OK,
                          chess_load_board_str(&g_state, pin_board,
                                               CHESS_COLOR_WHITE, 0, -1, 0));
    ChessMove break_pin = make_move("e2", "a2", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_ERR_KING_IN_CHECK,
                          chess_try_move(&g_state, &break_pin, &next, NULL));

    /* Moving along pin ray to capture pinning rook is legal */
    ChessMove stay_on_pin = make_move("e2", "e8", '\0');
    uint32_t flags = 0;
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&g_state, &stay_on_pin, &next, &flags));
    TEST_ASSERT_TRUE((flags & CHESS_MOVE_FLAG_CAPTURE) != 0U);
    TEST_ASSERT_TRUE((flags & CHESS_MOVE_FLAG_CHECK) != 0U);
}

static void test_castling_rights_and_clocks(void)
{
    const char *castle_board =
        "r...k..r"
        "........"
        "........"
        "........"
        "........"
        "........"
        "........"
        "R...K..R";
    TEST_ASSERT_EQUAL_INT(CHESS_OK,
                          chess_load_board_str(&g_state, castle_board,
                                               CHESS_COLOR_WHITE, CHESS_CASTLE_ALL, -1, 0));

    GameState s1, s2, s3, s4, s5, s6;

    /* White moves a1 rook -> loses WHITE_QUEEN */
    ChessMove w_a1 = make_move("a1", "a2", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&g_state, &w_a1, &s1, NULL));
    TEST_ASSERT_EQUAL_UINT8(CHESS_CASTLE_ALL & ~CHESS_CASTLE_WHITE_QUEEN, s1.castling_rights);
    TEST_ASSERT_EQUAL_INT(1, s1.halfmove_clock);

    /* Black moves h8 rook -> loses BLACK_KING */
    ChessMove b_h8 = make_move("h8", "h7", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&s1, &b_h8, &s2, NULL));
    TEST_ASSERT_EQUAL_UINT8(CHESS_CASTLE_WHITE_KING | CHESS_CASTLE_BLACK_QUEEN, s2.castling_rights);
    TEST_ASSERT_EQUAL_INT(2, s2.halfmove_clock);

    /* White moves h1 rook -> loses WHITE_KING */
    ChessMove w_h1 = make_move("h1", "h2", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&s2, &w_h1, &s3, NULL));
    TEST_ASSERT_EQUAL_UINT8(CHESS_CASTLE_BLACK_QUEEN, s3.castling_rights);

    /* Black moves a8 rook -> loses BLACK_QUEEN */
    ChessMove b_a8 = make_move("a8", "a7", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&s3, &b_a8, &s4, NULL));
    TEST_ASSERT_EQUAL_UINT8(0U, s4.castling_rights);

    /* Reset and verify moving Kings clears both rights for their side */
    TEST_ASSERT_EQUAL_INT(CHESS_OK,
                          chess_load_board_str(&g_state, castle_board,
                                               CHESS_COLOR_WHITE, CHESS_CASTLE_ALL, -1, 0));
    ChessMove w_king = make_move("e1", "d1", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&g_state, &w_king, &s5, NULL));
    TEST_ASSERT_EQUAL_UINT8(CHESS_CASTLE_BLACK_KING | CHESS_CASTLE_BLACK_QUEEN, s5.castling_rights);

    ChessMove b_king = make_move("e8", "d8", '\0');
    TEST_ASSERT_EQUAL_INT(CHESS_OK, chess_try_move(&s5, &b_king, &s6, NULL));
    TEST_ASSERT_EQUAL_UINT8(0U, s6.castling_rights);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_init_and_board_serialization);
    RUN_TEST(test_coordinate_and_piece_helpers);
    RUN_TEST(test_pawn_moves_and_captures);
    RUN_TEST(test_knight_bishop_rook_queen_king_moves);
    RUN_TEST(test_move_validation_errors_and_immutability);
    RUN_TEST(test_attack_detection_and_king_safety);
    RUN_TEST(test_castling_rights_and_clocks);
    return UNITY_END();
}
