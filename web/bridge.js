#!/usr/bin/env node
/**
 * Online Chess — Zero-Dependency HTTP + WebSocket-to-TCP Bridge
 *
 * Serves static Web UI files from ./web and bridges each browser WebSocket (/ws)
 * 1-to-1 to the C Online Chess TCP server using the exact [4B Big-Endian][UTF-8 JSON]
 * framing protocol.
 *
 * Usage:
 *   node web/bridge.js [web_port] [tcp_host] [tcp_port]
 * Defaults:
 *   web_port = 3000, tcp_host = 127.0.0.1, tcp_port = 8080
 */

const http = require("http");
const net = require("net");
const fs = require("fs");
const path = require("path");
const crypto = require("crypto");

const WEB_PORT = parseInt(process.argv[2] || process.env.WEB_PORT || "3000", 10);
const TCP_HOST = process.argv[3] || process.env.TCP_HOST || "127.0.0.1";
const TCP_PORT = parseInt(process.argv[4] || process.env.TCP_PORT || "8080", 10);
const WEB_ROOT = __dirname;
const WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
const MAX_TCP_PAYLOAD = 65536;
const QUIET_LOG = process.argv.includes("--quiet");
let nextClientNum = 1;

function ts() {
  const d = new Date();
  const pad = (n) => String(n).padStart(2, "0");
  return `${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}`;
}

function summarizeJson(rawStr) {
  try {
    const obj = JSON.parse(rawStr);
    const type = obj.type || "UNKNOWN";
    const req = obj.request_id !== undefined ? ` req=${obj.request_id}` : "";
    if (type === "LOGIN" || type === "REGISTER") {
      return `${type} user=${obj.username || "?"} pass=***${req}`;
    }
    if (type === "MOVE") {
      return `MOVE match=#${obj.match_id} ply=${obj.expected_ply} ${obj.from}->${obj.to}${obj.promotion || ""}${req}`;
    }
    if (type === "MOVE_APPLIED") {
      return `MOVE_APPLIED match=#${obj.match_id} ply=${obj.ply} ${obj.from}->${obj.to}${obj.in_check ? " [CHECK]" : ""} next=${obj.turn}`;
    }
    if (type === "MATCH_STARTED") {
      return `MATCH_STARTED match=#${obj.match_id} ${obj.white_username} (W) vs ${obj.black_username} (B)`;
    }
    if (type === "MATCH_RESULT") {
      return `MATCH_RESULT match=#${obj.match_id} ${obj.result} (${obj.reason})`;
    }
    if (type === "READY_LIST") {
      return `READY_LIST players=${Array.isArray(obj.players) ? obj.players.length : 0}${req}`;
    }
    if (type === "HISTORY_LIST") {
      return `HISTORY_LIST matches=${Array.isArray(obj.matches) ? obj.matches.length : 0}${req}`;
    }
    if (type === "LOG_CHUNK") {
      return `LOG_CHUNK match=#${obj.match_id} seq=${obj.seq} (${(obj.data || "").length} chars)`;
    }
    if (type === "ERROR") {
      return `ERROR [${obj.code}] ${obj.message || ""}${req}`;
    }
    if (type === "OK") {
      const extra = obj.username ? ` user=${obj.username}` : obj.challenge_id ? ` challenge=#${obj.challenge_id}` : "";
      return `OK${extra}${req}`;
    }
    return `${type}${req}`;
  } catch {
    return rawStr.slice(0, 80);
  }
}

function logEvent(clientId, dir, detail) {
  if (QUIET_LOG) return;
  console.log(`[${ts()}] [#${clientId}] ${dir.padEnd(13)} ${detail}`);
}

const MIME_TYPES = {
  ".html": "text/html; charset=utf-8",
  ".css": "text/css; charset=utf-8",
  ".js": "application/javascript; charset=utf-8",
  ".svg": "image/svg+xml",
  ".png": "image/png",
  ".ico": "image/x-icon",
  ".json": "application/json; charset=utf-8",
};

// ---------------- Static HTTP Server ----------------
const server = http.createServer((req, res) => {
  const urlPath = (req.url || "/").split("?")[0];
  const relPath = urlPath === "/" ? "index.html" : urlPath.replace(/^\/+/, "");
  const safePath = path.normalize(path.join(WEB_ROOT, relPath));

  if (!safePath.startsWith(WEB_ROOT) || safePath.endsWith("bridge.js")) {
    res.writeHead(403, { "Content-Type": "text/plain; charset=utf-8" });
    res.end("Forbidden");
    return;
  }

  fs.readFile(safePath, (err, data) => {
    if (err) {
      res.writeHead(404, { "Content-Type": "text/plain; charset=utf-8" });
      res.end("Not Found");
      return;
    }
    const ext = path.extname(safePath).toLowerCase();
    res.writeHead(200, {
      "Content-Type": MIME_TYPES[ext] || "application/octet-stream",
      "Cache-Control": "no-store",
    });
    res.end(data);
  });
});

// ---------------- RFC 6455 WebSocket Helpers ----------------
function encodeWsFrame(payloadBuf, opcode = 0x1) {
  const len = payloadBuf.length;
  let header;
  if (len < 126) {
    header = Buffer.alloc(2);
    header[0] = 0x80 | opcode;
    header[1] = len;
  } else if (len < 65536) {
    header = Buffer.alloc(4);
    header[0] = 0x80 | opcode;
    header[1] = 126;
    header.writeUInt16BE(len, 2);
  } else {
    header = Buffer.alloc(10);
    header[0] = 0x80 | opcode;
    header[1] = 127;
    header.writeBigUInt64BE(BigInt(len), 2);
  }
  return Buffer.concat([header, payloadBuf]);
}

function encodeTcpFrame(jsonStr) {
  const payload = Buffer.from(jsonStr, "utf8");
  if (payload.length < 1 || payload.length > MAX_TCP_PAYLOAD) {
    return null;
  }
  const frame = Buffer.alloc(4 + payload.length);
  frame.writeUInt32BE(payload.length, 0);
  payload.copy(frame, 4);
  return frame;
}

// ---------------- WebSocket <-> TCP Bridge ----------------
server.on("upgrade", (req, wsSocket, head) => {
  const urlPath = (req.url || "/").split("?")[0];
  if (urlPath !== "/ws") {
    wsSocket.destroy();
    return;
  }

  const key = req.headers["sec-websocket-key"];
  if (!key) {
    wsSocket.destroy();
    return;
  }

  const accept = crypto
    .createHash("sha1")
    .update(key + WS_GUID)
    .digest("base64");

  wsSocket.write(
    "HTTP/1.1 101 Switching Protocols\r\n" +
      "Upgrade: websocket\r\n" +
      "Connection: Upgrade\r\n" +
      `Sec-WebSocket-Accept: ${accept}\r\n\r\n`
  );

  // Open 1-to-1 TCP connection to C Online Chess server
  const clientId = nextClientNum++;
  const remoteIp = req.socket.remoteAddress || "unknown";
  logEvent(clientId, "WS CONNECT", `from ${remoteIp} -> tcp://${TCP_HOST}:${TCP_PORT}`);

  const tcpSocket = net.createConnection({ host: TCP_HOST, port: TCP_PORT });
  let tcpConnected = false;
  const pendingToTcp = [];

  const sendWsJson = (obj) => {
    if (!wsSocket.destroyed) {
      wsSocket.write(encodeWsFrame(Buffer.from(JSON.stringify(obj), "utf8"), 0x1));
    }
  };

  tcpSocket.on("connect", () => {
    tcpConnected = true;
    logEvent(clientId, "TCP READY", `connected to C Server ${TCP_HOST}:${TCP_PORT}`);
    sendWsJson({
      type: "BRIDGE_STATUS",
      connected: true,
      server: `${TCP_HOST}:${TCP_PORT}`,
    });
    while (pendingToTcp.length > 0) {
      tcpSocket.write(pendingToTcp.shift());
    }
  });

  // TCP -> WebSocket (decode [4B BE length][JSON])
  let tcpBuf = Buffer.alloc(0);
  tcpSocket.on("data", (chunk) => {
    tcpBuf = Buffer.concat([tcpBuf, chunk]);
    while (tcpBuf.length >= 4) {
      const payloadLen = tcpBuf.readUInt32BE(0);
      if (payloadLen < 1 || payloadLen > MAX_TCP_PAYLOAD) {
        logEvent(clientId, "TCP ERROR", `invalid frame length ${payloadLen}`);
        tcpSocket.destroy();
        wsSocket.destroy();
        return;
      }
      if (tcpBuf.length < 4 + payloadLen) {
        break;
      }
      const payload = tcpBuf.subarray(4, 4 + payloadLen);
      tcpBuf = tcpBuf.subarray(4 + payloadLen);
      logEvent(clientId, "C_SRV -> WEB", summarizeJson(payload.toString("utf8")));
      if (!wsSocket.destroyed) {
        wsSocket.write(encodeWsFrame(payload, 0x1));
      }
    }
  });

  tcpSocket.on("error", (err) => {
    logEvent(clientId, "TCP ERROR", err.message);
    sendWsJson({
      type: "BRIDGE_STATUS",
      connected: false,
      error: `Không kết nối được tới C Server (${TCP_HOST}:${TCP_PORT}): ${err.message}`,
    });
    if (!wsSocket.destroyed) {
      wsSocket.end();
    }
  });

  tcpSocket.on("close", () => {
    logEvent(clientId, "TCP CLOSED", "C Server closed connection");
    sendWsJson({
      type: "BRIDGE_STATUS",
      connected: false,
      error: "Kết nối tới C Server đã đóng.",
    });
    if (!wsSocket.destroyed) {
      wsSocket.end();
    }
  });

  // WebSocket -> TCP (decode RFC 6455 masked frames)
  let wsBuf = head && head.length > 0 ? Buffer.from(head) : Buffer.alloc(0);
  const processWsBuffer = () => {
    while (wsBuf.length >= 2) {
      const b0 = wsBuf[0];
      const b1 = wsBuf[1];
      const opcode = b0 & 0x0f;
      const masked = (b1 & 0x80) !== 0;
      let payloadLen = b1 & 0x7f;
      let offset = 2;

      if (payloadLen === 126) {
        if (wsBuf.length < 4) return;
        payloadLen = wsBuf.readUInt16BE(2);
        offset = 4;
      } else if (payloadLen === 127) {
        if (wsBuf.length < 10) return;
        payloadLen = Number(wsBuf.readBigUInt64BE(2));
        offset = 10;
      }

      const maskLen = masked ? 4 : 0;
      if (wsBuf.length < offset + maskLen + payloadLen) return;

      let payload = wsBuf.subarray(offset + maskLen, offset + maskLen + payloadLen);
      if (masked) {
        const mask = wsBuf.subarray(offset, offset + 4);
        const unmasked = Buffer.alloc(payloadLen);
        for (let i = 0; i < payloadLen; i++) {
          unmasked[i] = payload[i] ^ mask[i & 3];
        }
        payload = unmasked;
      }
      wsBuf = wsBuf.subarray(offset + maskLen + payloadLen);

      if (opcode === 0x8) {
        // Close
        if (!wsSocket.destroyed) wsSocket.write(encodeWsFrame(Buffer.alloc(0), 0x8));
        tcpSocket.destroy();
        wsSocket.destroy();
        return;
      } else if (opcode === 0x9) {
        // Ping -> Pong
        if (!wsSocket.destroyed) wsSocket.write(encodeWsFrame(payload, 0xa));
      } else if (opcode === 0x1) {
        const jsonStr = payload.toString("utf8");
        logEvent(clientId, "WEB -> C_SRV", summarizeJson(jsonStr));
        const tcpFrame = encodeTcpFrame(jsonStr);
        if (tcpFrame) {
          if (tcpConnected && !tcpSocket.destroyed) {
            tcpSocket.write(tcpFrame);
          } else {
            pendingToTcp.push(tcpFrame);
          }
        }
      }
    }
  };

  wsSocket.on("data", (chunk) => {
    wsBuf = Buffer.concat([wsBuf, chunk]);
    processWsBuffer();
  });

  wsSocket.on("close", () => {
    logEvent(clientId, "WS CLOSED", "browser disconnected");
    if (!tcpSocket.destroyed) tcpSocket.destroy();
  });

  wsSocket.on("error", () => {
    if (!tcpSocket.destroyed) tcpSocket.destroy();
  });

  processWsBuffer();
});

server.listen(WEB_PORT, "0.0.0.0", () => {
  console.log(`Online Chess Web UI  : http://localhost:${WEB_PORT}`);
  console.log(`Bridging WebSocket   : ws://localhost:${WEB_PORT}/ws -> tcp://${TCP_HOST}:${TCP_PORT}`);
});
