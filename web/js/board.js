/**
 * Online Chess — Interactive 8x8 Board & Classic Staunton SVG Pieces
 * Supports click-to-move, drag-and-drop, board flipping, last-move & check
 * highlighting, and inline pawn promotion picker.
 */

export const INITIAL_BOARD =
  "rnbqkbnr" +
  "pppppppp" +
  "........" +
  "........" +
  "........" +
  "........" +
  "PPPPPPPP" +
  "RNBQKBNR";

const FILES = "abcdefgh";

/**
 * Clean, classic Staunton-style SVG glyphs (self-contained, zero external CDN).
 * White pieces: ivory fill with crisp dark charcoal stroke.
 * Black pieces: deep espresso-charcoal fill with subtle warm-ivory detail lines.
 */
function buildPieceSvg(ch) {
  const isWhite = ch === ch.toUpperCase();
  const type = ch.toLowerCase();
  const fill = isWhite ? "#F7F3EA" : "#211E1B";
  const stroke = isWhite ? "#1F1C19" : "#12100E";
  const detail = isWhite ? "#1F1C19" : "#D6CEC2";

  const bodies = {
    p: `
      <circle cx="22.5" cy="14" r="5" fill="${fill}" stroke="${stroke}" stroke-width="1.8"/>
      <path d="M16 22c0-3 2.8-5 6.5-5s6.5 2 6.5 5c0 2-1.2 3.5-2.6 4.4l2.8 8.6H15.8l2.8-8.6C17.2 25.5 16 24 16 22z" fill="${fill}" stroke="${stroke}" stroke-width="1.8" stroke-linejoin="round"/>
      <rect x="11.5" y="35" width="22" height="4.5" rx="1.2" fill="${fill}" stroke="${stroke}" stroke-width="1.8"/>
    `,
    r: `
      <path d="M12 10h4.5v3.5h3.5V10h5v3.5h3.5V10H33v7l-3 3v12l3 3v4.5H12V35l3-3V20l-3-3v-7z" fill="${fill}" stroke="${stroke}" stroke-width="1.8" stroke-linejoin="round"/>
      <line x1="15" y1="20" x2="30" y2="20" stroke="${detail}" stroke-width="1.4"/>
      <line x1="15" y1="32" x2="30" y2="32" stroke="${detail}" stroke-width="1.4"/>
    `,
    n: `
      <path d="M14 35l2-10-4-3 2-5 6-6 2-3 2.5 3c4.5 1 8.5 5.5 8.5 13 0 4.5-1 7.5-2 11H14z" fill="${fill}" stroke="${stroke}" stroke-width="1.8" stroke-linejoin="round"/>
      <circle cx="20.5" cy="17.5" r="1.4" fill="${detail}"/>
      <path d="M18 26c3.5-1.5 6.5-1 9.5 1" fill="none" stroke="${detail}" stroke-width="1.4" stroke-linecap="round"/>
      <rect x="11.5" y="35" width="22" height="4.5" rx="1.2" fill="${fill}" stroke="${stroke}" stroke-width="1.8"/>
    `,
    b: `
      <circle cx="22.5" cy="9.5" r="2.6" fill="${fill}" stroke="${stroke}" stroke-width="1.7"/>
      <path d="M22.5 12.5c-5 3.2-7.5 8-6.5 14 0.5 3 2.5 5.5 2.5 8.5h8c0-3 2-5.5 2.5-8.5 1-6-1.5-10.8-6.5-14z" fill="${fill}" stroke="${stroke}" stroke-width="1.8" stroke-linejoin="round"/>
      <line x1="22.5" y1="18" x2="22.5" y2="25" stroke="${detail}" stroke-width="1.6" stroke-linecap="round"/>
      <line x1="19" y1="21.5" x2="26" y2="21.5" stroke="${detail}" stroke-width="1.6" stroke-linecap="round"/>
      <rect x="11.5" y="35" width="22" height="4.5" rx="1.2" fill="${fill}" stroke="${stroke}" stroke-width="1.8"/>
    `,
    q: `
      <circle cx="9.5" cy="14" r="2.2" fill="${fill}" stroke="${stroke}" stroke-width="1.5"/>
      <circle cx="16" cy="11" r="2.2" fill="${fill}" stroke="${stroke}" stroke-width="1.5"/>
      <circle cx="22.5" cy="9.5" r="2.3" fill="${fill}" stroke="${stroke}" stroke-width="1.5"/>
      <circle cx="29" cy="11" r="2.2" fill="${fill}" stroke="${stroke}" stroke-width="1.5"/>
      <circle cx="35.5" cy="14" r="2.2" fill="${fill}" stroke="${stroke}" stroke-width="1.5"/>
      <path d="M10.5 16.5l4 15.5h16l4-15.5-6.5 8-5.5-12-5.5 12-6.5-8z" fill="${fill}" stroke="${stroke}" stroke-width="1.8" stroke-linejoin="round"/>
      <path d="M13 32h19v3H13z" fill="${fill}" stroke="${stroke}" stroke-width="1.7"/>
      <rect x="11.5" y="35" width="22" height="4.5" rx="1.2" fill="${fill}" stroke="${stroke}" stroke-width="1.8"/>
    `,
    k: `
      <line x1="22.5" y1="6.5" x2="22.5" y2="14.5" stroke="${stroke}" stroke-width="2.2" stroke-linecap="round"/>
      <line x1="19" y1="10" x2="26" y2="10" stroke="${stroke}" stroke-width="2.2" stroke-linecap="round"/>
      <path d="M22.5 15c-6.5 0-11 4-10.5 10 0.4 4.5 3.5 7 5 10h11c1.5-3 4.6-5.5 5-10 0.5-6-4-10-10.5-10z" fill="${fill}" stroke="${stroke}" stroke-width="1.8" stroke-linejoin="round"/>
      <line x1="22.5" y1="15.5" x2="22.5" y2="31" stroke="${detail}" stroke-width="1.4"/>
      <line x1="16" y1="31.5" x2="29" y2="31.5" stroke="${detail}" stroke-width="1.4"/>
      <rect x="11.5" y="35" width="22" height="4.5" rx="1.2" fill="${fill}" stroke="${stroke}" stroke-width="1.8"/>
    `,
  };

  return `<svg class="piece-svg" viewBox="0 0 45 45" xmlns="http://www.w3.org/2000/svg">${bodies[type] || ""}</svg>`;
}

export function indexToSquare(idx) {
  const row = Math.floor(idx / 8);
  const col = idx % 8;
  return `${FILES[col]}${8 - row}`;
}

export function squareToIndex(sq) {
  if (!sq || sq.length !== 2) return -1;
  const col = FILES.indexOf(sq[0]);
  const rank = parseInt(sq[1], 10);
  if (col < 0 || Number.isNaN(rank) || rank < 1 || rank > 8) return -1;
  return (8 - rank) * 8 + col;
}

export function isWhitePiece(ch) {
  return ch && ch !== "." && ch === ch.toUpperCase();
}

export function isBlackPiece(ch) {
  return ch && ch !== "." && ch === ch.toLowerCase();
}

export class ChessBoardUI {
  constructor(boardEl, promoModalEl, promoChoicesEl, promoCancelEl, onMoveAttempt) {
    this.boardEl = boardEl;
    this.promoModalEl = promoModalEl;
    this.promoChoicesEl = promoChoicesEl;
    this.promoCancelEl = promoCancelEl;
    this.onMoveAttempt = onMoveAttempt;

    this.boardStr = INITIAL_BOARD;
    this.flipped = false;
    this.selectedSq = null;
    this.lastMove = null; // { from, to }
    this.checkKingSq = null;
    this.interactive = false;
    this.myColor = null; // "WHITE" | "BLACK" | null
    this.turn = "WHITE";
    this.pendingPromo = null; // { from, to }
    this.dragFromSq = null;

    this.promoCancelEl.addEventListener("click", () => {
      this.hidePromotion();
    });

    this.render();
  }

  setState({ boardStr, myColor, turn, interactive, lastMove, inCheck }) {
    if (boardStr && boardStr.length === 64) {
      this.boardStr = boardStr;
    }
    if (myColor !== undefined) this.myColor = myColor;
    if (turn !== undefined) this.turn = turn;
    if (interactive !== undefined) this.interactive = interactive;
    if (lastMove !== undefined) this.lastMove = lastMove;

    this.checkKingSq = null;
    if (inCheck && this.boardStr.length === 64) {
      const targetKing = this.turn === "WHITE" ? "K" : "k";
      const kIdx = this.boardStr.indexOf(targetKing);
      if (kIdx >= 0) {
        this.checkKingSq = indexToSquare(kIdx);
      }
    }

    this.selectedSq = null;
    this.hidePromotion();
    this.render();
  }

  setFlipped(flipped) {
    this.flipped = !!flipped;
    this.render();
  }

  toggleFlip() {
    this.flipped = !this.flipped;
    this.render();
  }

  flashIllegal(sq) {
    const el = this.boardEl.querySelector(`[data-sq="${sq}"]`);
    if (!el) return;
    el.classList.remove("illegal-flash");
    void el.offsetWidth;
    el.classList.add("illegal-flash");
  }

  canControlPiece(ch) {
    if (!this.interactive || !this.myColor || this.turn !== this.myColor) return false;
    if (this.myColor === "WHITE") return isWhitePiece(ch);
    if (this.myColor === "BLACK") return isBlackPiece(ch);
    return false;
  }

  needsPromotion(fromSq, toSq) {
    const idx = squareToIndex(fromSq);
    if (idx < 0) return false;
    const ch = this.boardStr[idx];
    const destRank = toSq[1];
    if (ch === "P" && destRank === "8") return true;
    if (ch === "p" && destRank === "1") return true;
    return false;
  }

  showPromotion(fromSq, toSq) {
    this.pendingPromo = { from: fromSq, to: toSq };
    const isWhite = this.myColor === "WHITE";
    const opts = isWhite ? ["Q", "R", "B", "N"] : ["q", "r", "b", "n"];
    this.promoChoicesEl.innerHTML = "";
    for (const piece of opts) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "promo-btn";
      btn.innerHTML = buildPieceSvg(piece);
      btn.title = piece.toUpperCase();
      btn.addEventListener("click", () => {
        const move = { from: fromSq, to: toSq, promotion: piece.toLowerCase() };
        this.hidePromotion();
        this.selectedSq = null;
        this.render();
        this.onMoveAttempt(move);
      });
      this.promoChoicesEl.appendChild(btn);
    }
    this.promoModalEl.classList.remove("hidden");
  }

  hidePromotion() {
    this.pendingPromo = null;
    this.promoModalEl.classList.add("hidden");
  }

  attemptMove(fromSq, toSq) {
    if (fromSq === toSq) return;
    if (this.needsPromotion(fromSq, toSq)) {
      this.showPromotion(fromSq, toSq);
      return;
    }
    this.selectedSq = null;
    this.render();
    this.onMoveAttempt({ from: fromSq, to: toSq, promotion: "" });
  }

  handleSquareClick(sq) {
    if (!this.interactive) return;
    const idx = squareToIndex(sq);
    const ch = this.boardStr[idx];

    if (!this.selectedSq) {
      if (this.canControlPiece(ch)) {
        this.selectedSq = sq;
        this.render();
      }
      return;
    }

    if (this.selectedSq === sq) {
      this.selectedSq = null;
      this.render();
      return;
    }

    // Switching selection to another friendly piece
    if (this.canControlPiece(ch)) {
      this.selectedSq = sq;
      this.render();
      return;
    }

    this.attemptMove(this.selectedSq, sq);
  }

  render() {
    this.boardEl.innerHTML = "";
    for (let vr = 0; vr < 8; vr++) {
      for (let vc = 0; vc < 8; vc++) {
        const r = this.flipped ? 7 - vr : vr;
        const c = this.flipped ? 7 - vc : vc;
        const idx = r * 8 + c;
        const sq = indexToSquare(idx);
        const ch = this.boardStr[idx] || ".";

        const sqEl = document.createElement("div");
        sqEl.dataset.sq = sq;
        sqEl.className = `sq ${(r + c) % 2 === 0 ? "light" : "dark"}`;

        if (this.lastMove && (this.lastMove.from === sq || this.lastMove.to === sq)) {
          sqEl.classList.add("last-move");
        }
        if (this.selectedSq === sq) {
          sqEl.classList.add("selected");
        }
        if (this.checkKingSq === sq) {
          sqEl.classList.add("in-check");
        }
        if (ch !== "." && this.canControlPiece(ch)) {
          sqEl.classList.add("has-piece");
          sqEl.draggable = true;
        }

        // Edge coordinates (rank on leftmost column, file on bottom row)
        if (vc === 0) {
          const rk = document.createElement("span");
          rk.className = "sq-coord-rank";
          rk.textContent = String(8 - r);
          sqEl.appendChild(rk);
        }
        if (vr === 7) {
          const fl = document.createElement("span");
          fl.className = "sq-coord-file";
          fl.textContent = FILES[c];
          sqEl.appendChild(fl);
        }

        if (ch !== ".") {
          sqEl.insertAdjacentHTML("beforeend", buildPieceSvg(ch));
        }

        // Click-to-move
        sqEl.addEventListener("click", () => this.handleSquareClick(sq));

        // Drag-and-drop
        sqEl.addEventListener("dragstart", (e) => {
          if (!this.canControlPiece(ch)) {
            e.preventDefault();
            return;
          }
          this.dragFromSq = sq;
          this.selectedSq = sq;
          e.dataTransfer.effectAllowed = "move";
          e.dataTransfer.setData("text/plain", sq);
        });

        sqEl.addEventListener("dragover", (e) => {
          if (!this.dragFromSq) return;
          e.preventDefault();
          sqEl.classList.add("drag-over");
        });

        sqEl.addEventListener("dragleave", () => {
          sqEl.classList.remove("drag-over");
        });

        sqEl.addEventListener("drop", (e) => {
          e.preventDefault();
          sqEl.classList.remove("drag-over");
          const from = this.dragFromSq || e.dataTransfer.getData("text/plain");
          this.dragFromSq = null;
          if (from && from !== sq) {
            this.attemptMove(from, sq);
          }
        });

        sqEl.addEventListener("dragend", () => {
          this.dragFromSq = null;
        });

        this.boardEl.appendChild(sqEl);
      }
    }
  }
}
