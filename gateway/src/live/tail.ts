import type { IncomingMessage, Server } from "node:http";
import type { Duplex } from "node:stream";

import { WebSocket, WebSocketServer } from "ws";

import { verifyToken } from "../auth/tokens.js";
import { EngineError } from "../engine/client.js";
import type { Deps } from "../types.js";

const MAX_BUFFERED_BYTES = 1 << 20;
const BATCH_LIMIT = 500;

/**
 * WebSocket live tail: GET /api/tail?token=<jwt>&projectId=<id>&q=<query>
 *
 * Each socket polls the engine with a cursor (`after_id`) every
 * TAIL_POLL_MS and pushes new matching lines. Polling with a cursor was
 * chosen over an engine-side push subscription: it reuses the normal query
 * path, survives engine restarts transparently, and can never miss or
 * duplicate lines because ids are monotonic. Cost: up to one poll interval
 * of latency and one engine query per socket per interval.
 *
 * Messages: {type:"ready"}, {type:"lines", lines}, {type:"dropped", count},
 * {type:"error", message}.
 */
export function attachLiveTail(server: Server, deps: Deps) {
  const wss = new WebSocketServer({ noServer: true, maxPayload: 4096 });
  const sockets = new Set<WebSocket>();

  server.on("upgrade", async (req: IncomingMessage, socket: Duplex, head: Buffer) => {
    const url = new URL(req.url ?? "/", "http://localhost");
    if (url.pathname !== "/api/tail") {
      socket.destroy();
      return;
    }
    const reject = (status: number, msg: string) => {
      socket.write(`HTTP/1.1 ${status} ${msg}\r\nConnection: close\r\nContent-Length: 0\r\n\r\n`);
      socket.destroy();
    };
    // Browsers cannot set headers on a WebSocket handshake, hence the
    // token query param. It is short-lived and only used over TLS in prod.
    const claims = verifyToken(url.searchParams.get("token") ?? "", deps.config.JWT_SECRET);
    if (!claims) return reject(401, "Unauthorized");
    const projectId = url.searchParams.get("projectId") ?? "";
    const q = (url.searchParams.get("q") ?? "").slice(0, 4096);
    const project = await deps.repos.projects.forMember(projectId, claims.sub).catch(() => undefined);
    if (!project) return reject(404, "Not Found");
    wss.handleUpgrade(req, socket, head, (ws) => run(ws, project.id, q));
  });

  function run(ws: WebSocket, project: string, q: string) {
    sockets.add(ws);
    deps.metrics.liveTails.inc();
    let cursor: number | undefined;
    let timer: NodeJS.Timeout | undefined;
    let closed = false;
    let alive = true;

    const send = (msg: object) => {
      if (ws.readyState === WebSocket.OPEN) ws.send(JSON.stringify(msg));
    };

    const poll = async () => {
      if (closed) return;
      let delay = deps.config.TAIL_POLL_MS;
      try {
        if (cursor === undefined) {
          // Start from "now": only lines arriving after connect are tailed.
          cursor = (await deps.engine.search({ q, project, limit: 0 })).cursor;
          send({ type: "ready", cursor });
        } else {
          const res = await deps.engine.search({ q, project, after_id: cursor, limit: BATCH_LIMIT });
          cursor = res.cursor;
          if (res.hits.length > 0) {
            if (ws.bufferedAmount > MAX_BUFFERED_BYTES) {
              // Slow client: drop rather than buffer unboundedly in memory.
              send({ type: "dropped", count: res.hits.length });
            } else {
              send({ type: "lines", lines: res.hits });
            }
          }
          if (res.hits.length === BATCH_LIMIT) delay = 0; // catching up
        }
      } catch (err) {
        if (err instanceof EngineError) {
          send({ type: "error", message: err.message });
          ws.close(1008, "bad query");
          return;
        }
        send({ type: "error", message: "engine unavailable, retrying" });
        delay = Math.max(delay, 3000);
      }
      if (!closed) timer = setTimeout(poll, delay);
    };

    const heartbeat = setInterval(() => {
      if (!alive) return ws.terminate();
      alive = false;
      ws.ping();
    }, 30_000);
    ws.on("pong", () => (alive = true));
    ws.on("close", () => {
      closed = true;
      clearTimeout(timer);
      clearInterval(heartbeat);
      sockets.delete(ws);
      deps.metrics.liveTails.dec();
    });
    ws.on("error", () => ws.terminate());
    void poll();
  }

  return {
    close() {
      for (const ws of sockets) ws.close(1001, "server shutting down");
      wss.close();
    },
  };
}
