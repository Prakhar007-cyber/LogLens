import { createServer, type Server } from "node:http";
import type { AddressInfo } from "node:net";

import request from "supertest";
import { afterEach, describe, expect, it } from "vitest";
import { WebSocket } from "ws";

import { attachLiveTail } from "../src/live/tail.js";
import { createKey, makeDeps, registerUser } from "./helpers.js";

const servers: Server[] = [];
afterEach(() => {
  for (const s of servers.splice(0)) s.close();
});

async function start(deps: Awaited<ReturnType<typeof makeDeps>>) {
  const server = createServer(deps.app);
  const tail = attachLiveTail(server, deps.deps);
  server.on("close", () => tail.close());
  await new Promise<void>((r) => server.listen(0, "127.0.0.1", r));
  servers.push(server);
  return `ws://127.0.0.1:${(server.address() as AddressInfo).port}`;
}

function nextMessage(ws: WebSocket, type: string): Promise<{ type: string; [k: string]: unknown }> {
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error(`timeout waiting for ${type}`)), 5000);
    const onMsg = (raw: Buffer) => {
      const m = JSON.parse(raw.toString());
      if (m.type === type) {
        clearTimeout(timer);
        ws.off("message", onMsg);
        resolve(m);
      }
    };
    ws.on("message", onMsg);
  });
}

describe("live tail", () => {
  it("streams only new matching lines for the project", async () => {
    const t = await makeDeps({ TAIL_POLL_MS: "50" });
    const base = await start(t);
    const { token, projectId } = await registerUser(t.app);
    const key = await createKey(t.app, token, projectId);
    const ingest = (message: string) =>
      request(t.app).post("/api/v1/ingest").set("X-API-Key", key).send({ logs: [{ message }] });

    await ingest("error before connect");
    const ws = new WebSocket(`${base}/api/tail?token=${token}&projectId=${projectId}&q=error`);
    await nextMessage(ws, "ready");
    await ingest("info line");
    await ingest("error after connect");
    const msg = await nextMessage(ws, "lines");
    const lines = msg.lines as Array<{ message: string }>;
    expect(lines.map((l) => l.message)).toEqual(["error after connect"]);
    ws.close();
  });

  it("rejects bad tokens and foreign projects during the handshake", async () => {
    const t = await makeDeps();
    const base = await start(t);
    const alice = await registerUser(t.app);
    const bob = await registerUser(t.app);
    const status = (url: string) =>
      new Promise<number>((resolve) => {
        const ws = new WebSocket(url);
        ws.on("unexpected-response", (_req, res) => resolve(res.statusCode ?? 0));
        ws.on("open", () => resolve(101));
        ws.on("error", () => {});
      });
    expect(await status(`${base}/api/tail?token=bad&projectId=${alice.projectId}`)).toBe(401);
    expect(await status(`${base}/api/tail?token=${bob.token}&projectId=${alice.projectId}`)).toBe(404);
    expect(await status(`${base}/api/tail?token=${alice.token}&projectId=${alice.projectId}`)).toBe(101);
  });

  it("reports query errors and closes", async () => {
    const t = await makeDeps({ TAIL_POLL_MS: "50" });
    const base = await start(t);
    const { token, projectId } = await registerUser(t.app);
    const ws = new WebSocket(`${base}/api/tail?token=${token}&projectId=${projectId}&q=${encodeURIComponent("(bad")}`);
    const err = await nextMessage(ws, "error");
    expect(String(err.message)).toContain("expected ')'");
    await new Promise((r) => ws.on("close", r));
  });
});
