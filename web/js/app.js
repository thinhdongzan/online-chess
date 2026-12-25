/**
 * Online Chess — Web Client Controller
 * Connects via WebSocket (/ws) to web/bridge.js -> C Online Chess TCP server.
 */

import { ChessBoardUI, INITIAL_BOARD } from "./board.js";

// ---------------- Application State ----------------
const state = {
  ws: null,
  connected: false,
  serverAddr: "",
  authMode: "login", // "login" | "register"

  loggedIn: false,
  userId: 0,
  username: "",
  score: 0,
  rank: 0,

  nextReqId: 1,
  pendingReq: new Map(), // reqId -> { type, meta }

  activePanel: "lobby",
  lobbyPlayers: [],

  incomingChallenge: null, // { challenge_id, from_id, from_name, expiresAt }
  outgoingChallenge: null, // { challenge_id, target_name, expiresAt }

  inMatch: false,
  matchId: 0,
  ply: 0,
  turn: "WHITE",
  myColor: null,
  whiteName: "",
  blackName: "",
  boardStr: INITIAL_BOARD,
  moves: [], // [{ ply, from, to, promotion, in_check }]
  lastAttemptToSq: null,
  lastFinishedMatchId: 0,

  history: [],
  logDownload: null, // { matchId, filename, expectedBytes, expectedChunks, chunks: [] }
  savedLogs: new Map(), // matchId -> { filename, content }
  viewingLogMatchId: 0,
};

// ---------------- DOM Elements ----------------
const $ = (id) => document.getElementById(id);

const authOverlay = $("auth-overlay");
const appShell = $("app-shell");
const tabLogin = $("tab-login");
const tabRegister = $("tab-register");
const authForm = $("auth-form");
const authUsername = $("auth-username");
const authPassword = $("auth-password");
const authSubmit = $("auth-submit");
const authError = $("auth-error");
const authInfo = $("auth-info");
const authConnDot = $("auth-conn-dot");
const authConnText = $("auth-conn-text");

const connDot = $("conn-dot");
const connLabel = $("conn-label");
const selfStats = $("self-stats");
const noticeBar = $("notice-bar");

const challengeBanner = $("challenge-banner");
const challengeCountdown = $("challenge-countdown");
const challengeBannerText = $("challenge-banner-text");
const btnAcceptChallenge = $("btn-accept-challenge");
const btnDeclineChallenge = $("btn-decline-challenge");

const outgoingBanner = $("outgoing-banner");
const outgoingCountdown = $("outgoing-countdown");
const outgoingBannerText = $("outgoing-banner-text");

const lobbyTbody = $("lobby-tbody");
const matchTitle = $("match-title");
const matchPlyBadge = $("match-ply-badge");
const matchResultBox = $("match-result-box");
const matchResultTitle = $("match-result-title");
const matchResultSub = $("match-result-sub");
const btnDownloadCurrentLog = $("btn-download-current-log");
const movesList = $("moves-list");
const btnResign = $("btn-resign");

const historyList = $("history-list");
const logViewer = $("log-viewer");
const logViewerTitle = $("log-viewer-title");
const logViewerContent = $("log-viewer-content");

// ---------------- Chessboard UI ----------------
const boardUI = new ChessBoardUI(
  $("chessboard"),
  $("promo-modal"),
  $("promo-choices"),
  $("promo-cancel"),
  ({ from, to, promotion }) => {
    if (!state.inMatch || state.matchId <= 0) return;
    state.lastAttemptToSq = to;
    const payload = {
      type: "MOVE",
      match_id: state.matchId,
      expected_ply: state.ply,
      from,
      to,
    };
    if (promotion) payload.promotion = promotion;
    sendRequest(payload, { from, to });
  }
);

// ---------------- Notice / Toast ----------------
let noticeTimer = null;
function showNotice(msg, kind = "") {
  noticeBar.textContent = msg;
  noticeBar.className = `notice-bar ${kind}`;
  noticeBar.classList.remove("hidden");
  clearTimeout(noticeTimer);
  noticeTimer = setTimeout(() => {
    noticeBar.classList.add("hidden");
  }, 4500);
}

function setAuthMessage(errMsg, infoMsg) {
  if (errMsg) {
    authError.textContent = errMsg;
    authError.classList.remove("hidden");
  } else {
    authError.classList.add("hidden");
  }
  if (infoMsg) {
    authInfo.textContent = infoMsg;
    authInfo.classList.remove("hidden");
  } else {
    authInfo.classList.add("hidden");
  }
}

// ---------------- Panel Navigation ----------------
function switchPanel(panelName) {
  state.activePanel = panelName;
  document.querySelectorAll(".nav-btn[data-panel]").forEach((btn) => {
    btn.classList.toggle("active", btn.dataset.panel === panelName);
  });
  $("panel-lobby").classList.toggle("hidden", panelName !== "lobby");
  $("panel-match").classList.toggle("hidden", panelName !== "match");
  $("panel-history").classList.toggle("hidden", panelName !== "history");

  if (panelName === "lobby" && state.loggedIn) requestLobby();
  if (panelName === "history" && state.loggedIn) requestHistory();
}

document.querySelectorAll(".nav-btn[data-panel]").forEach((btn) => {
  btn.addEventListener("click", () => switchPanel(btn.dataset.panel));
});

// ---------------- WebSocket Transport ----------------
function connectWebSocket() {
  const proto = window.location.protocol === "https:" ? "wss:" : "ws:";
  const wsUrl = `${proto}//${window.location.host}/ws`;
  const ws = new WebSocket(wsUrl);
  state.ws = ws;

  ws.addEventListener("open", () => {
    updateConnectionUI(false, "Đang nối tới C Server...");
  });

  ws.addEventListener("message", (event) => {
    let msg;
    try {
      msg = JSON.parse(event.data);
    } catch {
      return;
    }
    handleServerMessage(msg);
  });

  ws.addEventListener("close", () => {
    state.connected = false;
    updateConnectionUI(false, "Mất kết nối — tự nối lại sau 2s...");
    if (state.loggedIn) {
      showNotice("Mất kết nối tới máy chủ.", "error");
    }
    setTimeout(connectWebSocket, 2000);
  });
}

function updateConnectionUI(isOnline, label) {
  state.connected = isOnline;
  authConnDot.className = `status-dot ${isOnline ? "online" : "offline"}`;
  authConnText.textContent = label;
  connDot.className = `status-dot ${isOnline ? "online" : "offline"}`;
  connLabel.textContent = label;
}

function sendRequest(obj, meta = {}) {
  if (!state.ws || state.ws.readyState !== WebSocket.OPEN || !state.connected) {
    showNotice("Chưa kết nối tới máy chủ TCP.", "error");
    return 0;
  }
  const reqId = state.nextReqId++;
  const msg = { ...obj, request_id: reqId };
  state.pendingReq.set(reqId, { type: obj.type, meta });
  state.ws.send(JSON.stringify(msg));
  return reqId;
}

// ---------------- Requests ----------------
function requestLobby() {
  sendRequest({ type: "LIST_READY", after_user_id: 0, limit: 50 });
}

function requestHistory() {
  sendRequest({ type: "HISTORY", before_match_id: 0, limit: 50 });
}

function requestLog(matchId, openViewer = true) {
  if (state.savedLogs.has(matchId)) {
    const saved = state.savedLogs.get(matchId);
    if (openViewer) openLogViewer(matchId, saved.filename, saved.content);
    return;
  }
  sendRequest({ type: "GET_LOG", match_id: matchId }, { matchId, openViewer });
}

// ---------------- Server Message Dispatcher ----------------
function handleServerMessage(msg) {
  switch (msg.type) {
    case "BRIDGE_STATUS": {
      if (msg.connected) {
        state.serverAddr = msg.server || "";
        updateConnectionUI(true, `Đã kết nối (${state.serverAddr})`);
      } else {
        updateConnectionUI(false, msg.error || "Không kết nối được C Server");
      }
      return;
    }

    case "OK": {
      const pending = state.pendingReq.get(msg.request_id);
      state.pendingReq.delete(msg.request_id);
      if (!pending) return;

      if (pending.type === "REGISTER") {
        setAuthMessage(null, `Đăng ký thành công tài khoản "${msg.username}". Đang đăng nhập...`);
        sendRequest(
          { type: "LOGIN", username: pending.meta.username, password: pending.meta.password },
          { username: pending.meta.username }
        );
      } else if (pending.type === "LOGIN") {
        state.loggedIn = true;
        state.userId = msg.user_id;
        state.username = msg.username || pending.meta.username;
        state.score = msg.score ?? 0;
        state.rank = msg.rank ?? 0;
        authOverlay.classList.add("hidden");
        appShell.classList.remove("hidden");
        setAuthMessage(null, null);
        updateSelfHeader();
        updatePlayerBars();
        switchPanel("lobby");
      } else if (pending.type === "LOGOUT") {
        resetAfterLogout();
      } else if (pending.type === "CHALLENGE") {
        state.outgoingChallenge = {
          challenge_id: msg.challenge_id,
          target_name: pending.meta.targetName || `ID #${pending.meta.targetId}`,
          expiresAt: Date.now() + 60000,
        };
        updateChallengeBanners();
        showNotice(`Đã gửi lời thách đấu #${msg.challenge_id}.`, "ok");
      } else if (pending.type === "CHALLENGE_REPLY") {
        state.incomingChallenge = null;
        updateChallengeBanners();
      }
      return;
    }

    case "ERROR": {
      const pending = state.pendingReq.get(msg.request_id);
      state.pendingReq.delete(msg.request_id);
      const errText = formatError(msg.code, msg.message);

      if (!state.loggedIn) {
        setAuthMessage(errText, null);
        return;
      }

      if (pending && pending.type === "MOVE" && state.lastAttemptToSq) {
        boardUI.flashIllegal(state.lastAttemptToSq);
      }
      showNotice(errText, "error");
      return;
    }

    case "READY_LIST": {
      state.lobbyPlayers = Array.isArray(msg.players) ? msg.players : [];
      // Sync own score/rank if present in lobby list
      const me = state.lobbyPlayers.find((p) => p.user_id === state.userId);
      if (me) {
        state.score = me.score;
        state.rank = me.rank;
        updateSelfHeader();
      }
      renderLobbyTable();
      return;
    }

    case "HISTORY_LIST": {
      state.history = Array.isArray(msg.matches) ? msg.matches : [];
      renderHistoryList();
      return;
    }

    case "CHALLENGE_RECEIVED": {
      state.incomingChallenge = {
        challenge_id: msg.challenge_id,
        from_id: msg.challenger_user_id,
        from_name: msg.challenger_username,
        expiresAt: Date.now() + 60000,
      };
      updateChallengeBanners();
      showNotice(`${msg.challenger_username} vừa gửi lời thách đấu cho bạn!`, "ok");
      return;
    }

    case "CHALLENGE_UPDATED": {
      if (state.incomingChallenge && state.incomingChallenge.challenge_id === msg.challenge_id) {
        state.incomingChallenge = null;
      }
      if (state.outgoingChallenge && state.outgoingChallenge.challenge_id === msg.challenge_id) {
        state.outgoingChallenge = null;
      }
      updateChallengeBanners();
      if (msg.status === "DECLINED") {
        showNotice(`Lời thách đấu #${msg.challenge_id} đã bị từ chối.`, "error");
      } else if (msg.status === "EXPIRED") {
        showNotice(`Lời thách đấu #${msg.challenge_id} đã hết hạn (60 giây).`, "error");
      } else if (msg.status === "CANCELLED") {
        showNotice(`Lời thách đấu #${msg.challenge_id} đã bị hủy.`, "error");
      }
      if (state.activePanel === "lobby") requestLobby();
      return;
    }

    case "MATCH_STARTED": {
      state.incomingChallenge = null;
      state.outgoingChallenge = null;
      updateChallengeBanners();

      state.inMatch = true;
      state.matchId = msg.match_id;
      state.ply = msg.ply || 0;
      state.turn = msg.turn || "WHITE";
      state.whiteName = msg.white_username || "White";
      state.blackName = msg.black_username || "Black";
      state.boardStr = msg.board || INITIAL_BOARD;
      state.moves = [];
      state.myColor = msg.white_user_id === state.userId ? "WHITE" : "BLACK";

      boardUI.setFlipped(state.myColor === "BLACK");
      boardUI.setState({
        boardStr: state.boardStr,
        myColor: state.myColor,
        turn: state.turn,
        interactive: true,
        lastMove: null,
        inCheck: false,
      });

      matchResultBox.classList.add("hidden");
      btnDownloadCurrentLog.classList.add("hidden");
      btnResign.disabled = false;
      updateMatchHeader();
      updatePlayerBars();
      renderMovesList();
      switchPanel("match");
      showNotice(`Trận #${state.matchId} bắt đầu! Bạn cầm quân ${state.myColor === "WHITE" ? "Trắng" : "Đen"}.`, "ok");
      return;
    }

    case "MOVE_APPLIED": {
      state.ply = msg.ply;
      state.turn = msg.turn;
      state.boardStr = msg.board;
      state.moves.push({
        ply: msg.ply,
        from: msg.from,
        to: msg.to,
        promotion: msg.promotion || "",
        in_check: !!msg.in_check,
      });

      boardUI.setState({
        boardStr: state.boardStr,
        myColor: state.myColor,
        turn: state.turn,
        interactive: state.inMatch,
        lastMove: { from: msg.from, to: msg.to },
        inCheck: !!msg.in_check,
      });

      updateMatchHeader();
      updatePlayerBars();
      renderMovesList();
      return;
    }

    case "MATCH_RESULT": {
      state.inMatch = false;
      state.lastFinishedMatchId = msg.match_id;
      btnResign.disabled = true;

      if (state.myColor === "WHITE" && typeof msg.white_score === "number") {
        state.score = msg.white_score;
      } else if (state.myColor === "BLACK" && typeof msg.black_score === "number") {
        state.score = msg.black_score;
      }

      boardUI.setState({ interactive: false });
      updateSelfHeader();
      updatePlayerBars();

      const resultVi = formatResult(msg.result, msg.reason);
      const myDelta = state.myColor === "WHITE" ? msg.white_delta : msg.black_delta;
      const deltaStr = myDelta > 0 ? `+${myDelta}` : `${myDelta}`;

      matchResultTitle.textContent = resultVi.title;
      matchResultSub.textContent = `${resultVi.reason} • Biến động điểm của bạn: ${deltaStr} (Tổng: ${state.score})`;
      matchResultBox.classList.remove("hidden");
      showNotice(`Trận #${msg.match_id} kết thúc: ${resultVi.title}`, "ok");
      return;
    }

    case "LOG_BEGIN": {
      state.logDownload = {
        matchId: msg.match_id,
        filename: msg.filename || `match_${msg.match_id}.txt`,
        expectedBytes: msg.total_bytes || 0,
        expectedChunks: msg.chunk_count || 0,
        chunks: [],
      };
      return;
    }

    case "LOG_CHUNK": {
      if (!state.logDownload || state.logDownload.matchId !== msg.match_id) return;
      state.logDownload.chunks[msg.seq] = msg.data || "";
      return;
    }

    case "LOG_END": {
      if (!state.logDownload || state.logDownload.matchId !== msg.match_id) return;
      const dl = state.logDownload;
      state.logDownload = null;
      const content = dl.chunks.join("");
      state.savedLogs.set(dl.matchId, { filename: dl.filename, content });

      if (dl.matchId === state.lastFinishedMatchId) {
        btnDownloadCurrentLog.classList.remove("hidden");
      }
      if (state.activePanel === "history") {
        openLogViewer(dl.matchId, dl.filename, content);
      } else {
        showNotice(`Đã nhận đủ biên bản ${dl.filename} (${dl.expectedBytes} byte).`, "ok");
      }
      return;
    }
  }
}

// ---------------- UI Renderers ----------------
function updateSelfHeader() {
  const rankStr = state.rank > 0 ? `Hạng #${state.rank}` : "Chưa xếp hạng";
  selfStats.textContent = `${state.username} • ${state.score} điểm • ${rankStr}`;
}

function updatePlayerBars() {
  const flipped = boardUI.flipped;
  const whiteLabel = state.inMatch || state.lastFinishedMatchId ? state.whiteName : state.username;
  const blackLabel = state.inMatch || state.lastFinishedMatchId ? state.blackName : "Chờ đối thủ...";

  const topIsWhite = flipped;
  const topName = topIsWhite ? whiteLabel : blackLabel;
  const botName = topIsWhite ? blackLabel : whiteLabel;

  $("top-color-box").className = `color-swatch ${topIsWhite ? "swatch-white" : "swatch-black"}`;
  $("bottom-color-box").className = `color-swatch ${topIsWhite ? "swatch-black" : "swatch-white"}`;
  $("top-player-name").textContent = topName || "Chờ đối thủ...";
  $("bottom-player-name").textContent = botName || state.username;

  const topColor = topIsWhite ? "WHITE" : "BLACK";
  const botColor = topIsWhite ? "BLACK" : "WHITE";

  $("top-turn-tag").classList.toggle("hidden", !(state.inMatch && state.turn === topColor));
  $("bottom-turn-tag").classList.toggle("hidden", !(state.inMatch && state.turn === botColor));
  $("bottom-turn-tag").textContent = state.myColor === botColor ? "LƯỢT BẠN" : "ĐANG ĐI";
}

function updateMatchHeader() {
  if (!state.matchId) {
    matchTitle.textContent = "Chưa vào ván đấu";
    matchPlyBadge.textContent = "Ply 0";
    return;
  }
  const turnVi = state.turn === "WHITE" ? "Lượt Trắng" : "Lượt Đen";
  matchTitle.textContent = state.inMatch
    ? `Trận #${state.matchId} • ${turnVi}`
    : `Trận #${state.matchId} • Đã kết thúc`;
  matchPlyBadge.textContent = `Ply ${state.ply}`;
}

function renderLobbyTable() {
  if (state.lobbyPlayers.length === 0) {
    lobbyTbody.innerHTML = `<tr><td colspan="4" class="empty-cell">Chưa có người chơi nào sẵn sàng.</td></tr>`;
    return;
  }
  lobbyTbody.innerHTML = "";
  for (const p of state.lobbyPlayers) {
    const tr = document.createElement("tr");
    const isSelf = p.user_id === state.userId;
    const rankDiff = state.rank > 0 && p.rank > 0 ? Math.abs(p.rank - state.rank) : 0;
    const tooFar = rankDiff > 10;

    let actionHtml = "";
    if (isSelf) {
      actionHtml = `<span class="self-tag">(Bạn)</span>`;
    } else if (state.inMatch) {
      actionHtml = `<span class="self-tag">Đang đấu</span>`;
    } else if (p.has_pending_challenge) {
      actionHtml = `<span class="self-tag">Đang bận</span>`;
    } else {
      const disabled = tooFar || !!state.outgoingChallenge || !!state.incomingChallenge;
      const tip = tooFar ? `Chênh lệch ${rankDiff} bậc (> 10)` : "Gửi lời thách đấu";
      actionHtml = `<button class="btn btn-primary btn-sm" data-challenge-uid="${p.user_id}" data-challenge-name="${escapeHtml(p.username)}" ${disabled ? "disabled" : ""} title="${tip}">Thách đấu</button>`;
    }

    tr.innerHTML = `
      <td><strong>${escapeHtml(p.username)}</strong></td>
      <td class="num">${p.score}</td>
      <td class="num">#${p.rank}</td>
      <td class="act">${actionHtml}</td>
    `;
    lobbyTbody.appendChild(tr);
  }

  lobbyTbody.querySelectorAll("[data-challenge-uid]").forEach((btn) => {
    btn.addEventListener("click", () => {
      const uid = parseInt(btn.dataset.challengeUid, 10);
      const name = btn.dataset.challengeName;
      sendRequest({ type: "CHALLENGE", target_user_id: uid }, { targetId: uid, targetName: name });
    });
  });
}

function renderMovesList() {
  if (state.moves.length === 0) {
    movesList.innerHTML = `<div class="empty-cell">${
      state.inMatch ? "Trắng đi nước đầu tiên..." : "Vào sảnh để thách đấu một người chơi."
    }</div>`;
    return;
  }
  movesList.innerHTML = "";
  for (let i = 0; i < state.moves.length; i += 2) {
    const mW = state.moves[i];
    const mB = state.moves[i + 1];
    const row = document.createElement("div");
    row.className = "move-row";

    const fmt = (m) =>
      m ? `${m.from}-${m.to}${m.promotion ? `=${m.promotion.toUpperCase()}` : ""}${m.in_check ? "+" : ""}` : "";

    const isLastW = i === state.moves.length - 1;
    const isLastB = i + 1 === state.moves.length - 1;

    row.innerHTML = `
      <span class="move-num">${Math.floor(i / 2) + 1}.</span>
      <span class="move-cell ${isLastW ? "latest" : ""}">${fmt(mW)}</span>
      <span class="move-cell ${isLastB ? "latest" : ""}">${fmt(mB)}</span>
    `;
    movesList.appendChild(row);
  }
  movesList.scrollTop = movesList.scrollHeight;
}

function renderHistoryList() {
  if (state.history.length === 0) {
    historyList.innerHTML = `<div class="empty-cell">Chưa có trận đấu nào kết thúc.</div>`;
    return;
  }
  historyList.innerHTML = "";
  for (const m of state.history) {
    const div = document.createElement("div");
    div.className = "history-item";
    const res = formatResult(m.result, m.reason);
    div.innerHTML = `
      <div class="history-top">
        <span>#${m.match_id}: ${escapeHtml(m.white_username)} vs ${escapeHtml(m.black_username)}</span>
        <button class="btn btn-secondary btn-sm" data-log-mid="${m.match_id}">Biên bản</button>
      </div>
      <div class="history-meta">
        <span>${res.title} (${res.reason})</span>
        <span>${(m.started_at || "").replace("T", " ").replace("Z", "")}</span>
      </div>
    `;
    historyList.appendChild(div);
  }

  historyList.querySelectorAll("[data-log-mid]").forEach((btn) => {
    btn.addEventListener("click", () => {
      const mid = parseInt(btn.dataset.logMid, 10);
      requestLog(mid, true);
    });
  });
}

function openLogViewer(matchId, filename, content) {
  state.viewingLogMatchId = matchId;
  logViewerTitle.textContent = filename;
  logViewerContent.textContent = content;
  logViewer.classList.remove("hidden");
}

function downloadTextFile(filename, content) {
  const blob = new Blob([content], { type: "text/plain;charset=utf-8" });
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
  URL.revokeObjectURL(url);
}

function updateChallengeBanners() {
  if (state.incomingChallenge) {
    const secs = Math.max(0, Math.ceil((state.incomingChallenge.expiresAt - Date.now()) / 1000));
    challengeCountdown.textContent = `${secs}s`;
    challengeBannerText.textContent = `${state.incomingChallenge.from_name} (ID #${state.incomingChallenge.from_id}) mời bạn thi đấu.`;
    challengeBanner.classList.remove("hidden");
  } else {
    challengeBanner.classList.add("hidden");
  }

  if (state.outgoingChallenge) {
    const secs = Math.max(0, Math.ceil((state.outgoingChallenge.expiresAt - Date.now()) / 1000));
    outgoingCountdown.textContent = `${secs}s`;
    outgoingBannerText.textContent = `Đã mời ${state.outgoingChallenge.target_name} (Mã #${state.outgoingChallenge.challenge_id}).`;
    outgoingBanner.classList.remove("hidden");
  } else {
    outgoingBanner.classList.add("hidden");
  }
}

setInterval(() => {
  if (state.incomingChallenge || state.outgoingChallenge) {
    updateChallengeBanners();
  }
}, 500);

function resetAfterLogout() {
  state.loggedIn = false;
  state.userId = 0;
  state.username = "";
  state.score = 0;
  state.rank = 0;
  state.inMatch = false;
  state.matchId = 0;
  state.incomingChallenge = null;
  state.outgoingChallenge = null;
  state.moves = [];
  boardUI.setState({ boardStr: INITIAL_BOARD, interactive: false, lastMove: null, inCheck: false });
  appShell.classList.add("hidden");
  authOverlay.classList.remove("hidden");
  authPassword.value = "";
  setAuthMessage(null, "Bạn đã đăng xuất.");
}

// ---------------- Helpers ----------------
function escapeHtml(s) {
  return String(s || "")
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;");
}

function formatError(code, fallback) {
  const map = {
    AUTH_REQUIRED: "Bạn cần đăng nhập để thực hiện thao tác này.",
    BAD_CREDENTIALS: "Sai tên tài khoản hoặc mật khẩu.",
    ALREADY_ONLINE: "Tài khoản này đang đăng nhập ở một nơi khác.",
    RANK_DISTANCE: "Chênh lệch thứ hạng vượt quá 10 bậc — không thể thách đấu.",
    BUSY: "Người chơi đang bận hoặc đang có lời mời khác.",
    CHALLENGE_EXPIRED: "Lời thách đấu đã hết hạn (60 giây).",
    NOT_YOUR_TURN: "Chưa tới lượt đi của bạn.",
    ILLEGAL_MOVE: "Nước đi không hợp lệ theo luật cờ vua.",
    STALE_STATE: "Trạng thái bàn cờ đã thay đổi, vui lòng thử lại.",
    MATCH_FINISHED: "Ván đấu đã kết thúc.",
  };
  return map[code] || fallback || `Lỗi: ${code}`;
}

function formatResult(result, reason) {
  const titleMap = {
    WHITE_WIN: "Trắng thắng",
    BLACK_WIN: "Đen thắng",
    DRAW: "Hòa cờ",
    ABORTED: "Trận bị hủy",
  };
  const reasonMap = {
    CHECKMATE: "Chiếu hết",
    RESIGN: "Đầu hàng",
    DISCONNECT: "Mất kết nối",
    STALEMATE: "Hết nước đi",
    THREEFOLD_REPETITION: "Lặp thế cờ 3 lần",
    FIFTY_MOVE_RULE: "Luật 50 nước",
    INSUFFICIENT_MATERIAL: "Thiếu lực lượng",
    SERVER_RESTART: "Máy chủ khởi động lại",
  };
  return {
    title: titleMap[result] || result || "Kết thúc",
    reason: reasonMap[reason] || reason || "",
  };
}

// ---------------- Event Listeners ----------------
tabLogin.addEventListener("click", () => {
  state.authMode = "login";
  tabLogin.classList.add("active");
  tabRegister.classList.remove("active");
  authSubmit.textContent = "Đăng nhập";
  setAuthMessage(null, null);
});

tabRegister.addEventListener("click", () => {
  state.authMode = "register";
  tabRegister.classList.add("active");
  tabLogin.classList.remove("active");
  authSubmit.textContent = "Tạo tài khoản & Đăng nhập";
  setAuthMessage(null, null);
});

authForm.addEventListener("submit", (e) => {
  e.preventDefault();
  setAuthMessage(null, null);
  const username = authUsername.value.trim();
  const password = authPassword.value;
  if (!username || !password) return;

  if (state.authMode === "register") {
    sendRequest({ type: "REGISTER", username, password }, { username, password });
  } else {
    sendRequest({ type: "LOGIN", username, password }, { username });
  }
});

$("btn-logout").addEventListener("click", () => {
  if (state.inMatch) {
    showNotice("Không thể đăng xuất khi đang trong ván đấu. Hãy đầu hàng trước.", "error");
    return;
  }
  sendRequest({ type: "LOGOUT" });
});

$("btn-refresh-lobby").addEventListener("click", requestLobby);
$("btn-refresh-history").addEventListener("click", requestHistory);

btnAcceptChallenge.addEventListener("click", () => {
  if (!state.incomingChallenge) return;
  sendRequest({
    type: "CHALLENGE_REPLY",
    challenge_id: state.incomingChallenge.challenge_id,
    accept: true,
  });
});

btnDeclineChallenge.addEventListener("click", () => {
  if (!state.incomingChallenge) return;
  sendRequest({
    type: "CHALLENGE_REPLY",
    challenge_id: state.incomingChallenge.challenge_id,
    accept: false,
  });
});

btnResign.addEventListener("click", () => {
  if (!state.inMatch || state.matchId <= 0) return;
  if (window.confirm(`Bạn chắc chắn muốn xin đầu hàng trận #${state.matchId}?`)) {
    sendRequest({ type: "RESIGN", match_id: state.matchId });
  }
});

$("btn-flip").addEventListener("click", () => {
  boardUI.toggleFlip();
  updatePlayerBars();
});

btnDownloadCurrentLog.addEventListener("click", () => {
  const saved = state.savedLogs.get(state.lastFinishedMatchId);
  if (saved) downloadTextFile(saved.filename, saved.content);
});

$("btn-save-log-file").addEventListener("click", () => {
  const saved = state.savedLogs.get(state.viewingLogMatchId);
  if (saved) downloadTextFile(saved.filename, saved.content);
});

$("btn-close-log").addEventListener("click", () => {
  logViewer.classList.add("hidden");
});

// ---------------- Light / Dark Theme Toggle ----------------
const THEME_KEY = "online_chess_theme";

function applyTheme(theme) {
  const isLight = theme === "light";
  document.documentElement.setAttribute("data-theme", isLight ? "light" : "dark");
  localStorage.setItem(THEME_KEY, isLight ? "light" : "dark");

  const authBtn = $("btn-theme-auth");
  const navIcon = $("theme-nav-icon");
  const navLabel = $("theme-nav-label");
  if (authBtn) authBtn.textContent = isLight ? "☾ Tối" : "☀ Sáng";
  if (navIcon) navIcon.textContent = isLight ? "☾" : "☀";
  if (navLabel) navLabel.textContent = isLight ? "Tối" : "Sáng";
}

function toggleTheme() {
  const current = document.documentElement.getAttribute("data-theme") || "dark";
  applyTheme(current === "light" ? "dark" : "light");
}

$("btn-theme-auth")?.addEventListener("click", toggleTheme);
$("btn-theme-nav")?.addEventListener("click", toggleTheme);
applyTheme(localStorage.getItem(THEME_KEY) || "dark");

// Start WebSocket connection immediately
connectWebSocket();
