// Runs the gateway's TCP client against the real C++ engine binary to prove
// the two protocol implementations agree. Skipped if the binary is not built.
import { type ChildProcess, spawn } from "node:child_process";
import { existsSync, mkdtempSync, rmSync } from "node:fs";
import { createServer } from "node:net";
import { tmpdir } from "node:os";
import path from "node:path";

import { afterAll, beforeAll, describe, expect, it } from "vitest";

import { EngineError, TcpEngineClient } from "../src/engine/client.js";

const exe = process.platform === "win32" ? "loglens-engine.exe" : "loglens-engine";
const bin = process.env.LOGLENS_ENGINE_BIN ?? path.resolve(__dirname, "../../engine/build", exe);

async function freePort(): Promise<number> {
  return new Promise((resolve) => {
    const s = createServer();
    s.listen(0, "127.0.0.1", () => {
      const port = (s.address() as { port: number }).port;
      s.close(() => resolve(port));
    });
  });
}

describe.skipIf(!existsSync(bin))("real engine over TCP", () => {
  let proc: ChildProcess;
  let client: TcpEngineClient;
  let dir: string;

  beforeAll(async () => {
    dir = mkdtempSync(path.join(tmpdir(), "loglens-it-"));
    const port = await freePort();
    proc = spawn(bin, ["--data-dir", dir, "--host", "127.0.0.1", "--port", String(port), "--metrics-port", "0", "--fsync", "never"], {
      stdio: "ignore",
    });
    client = new TcpEngineClient({ host: "127.0.0.1", port, poolSize: 4, timeoutMs: 5000 });
    for (let i = 0; i < 50; i++) {
      try {
        await client.ping();
        return;
      } catch {
        await new Promise((r) => setTimeout(r, 100));
      }
    }
    throw new Error("engine did not start");
  });

  afterAll(async () => {
    await client?.close();
    proc?.kill();
    await new Promise((r) => setTimeout(r, 300));
    rmSync(dir, { recursive: true, force: true });
  });

  it("ingests, searches with fields, histogram and tail cursor", async () => {
    const base = 1_767_225_600_000;
    const ack = await client.ingest([
      { timestamp: base, level: "error", project: "p1", service: "payments", message: "payment declined: card expired" },
      { timestamp: base + 1000, level: "info", project: "p1", service: "api", message: "GET /api/users 200 in 12ms" },
      { timestamp: base + 2000, level: "warn", project: "p2", service: "api", message: "payment retry" },
      { timestamp: base + 3000, level: "fatal", project: "p1", service: "payments", message: "payment service crashed — ünïcode" },
    ]);
    expect(ack).toEqual({ firstId: 0, count: 4 });

    const r1 = await client.search({ q: "payment level:>=error", project: "p1", limit: 10 });
    expect(r1.total).toBe(2);
    expect(r1.hits.map((h) => h.id)).toEqual([3, 0]); // newest first
    expect(r1.hits[0]!.message).toBe("payment service crashed — ünïcode");
    expect(r1.hits[0]!.level).toBe("fatal");

    const r2 = await client.search({ q: "service:api OR declined", project: "p1", limit: 10 });
    expect(r2.total).toBe(2);

    const h = await client.search({ q: "", project: "p1", from: base, to: base + 4000, buckets: 4, limit: 0 });
    expect(h.histogram.map((b) => b.count)).toEqual([1, 1, 0, 1]);

    const tail = await client.search({ q: "", project: "p1", after_id: 1, limit: 10 });
    expect(tail.hits.map((x) => x.id)).toEqual([3]);
    expect(tail.cursor).toBe(3);

    const stats = await client.stats();
    expect(stats.documents).toBe(4);
  });

  it("surfaces parse errors as EngineError(bad_query) with a position", async () => {
    await expect(client.search({ q: "a OR )", project: "p1" })).rejects.toMatchObject({
      name: "EngineError",
      code: "bad_query",
      position: 5,
    });
    await expect(client.search({ q: "level:loud", project: "p1" })).rejects.toBeInstanceOf(EngineError);
  });

  it("handles concurrent requests across the connection pool", async () => {
    const batches = Array.from({ length: 20 }, (_, b) =>
      Array.from({ length: 50 }, (_, i) => ({
        timestamp: 0,
        level: "info" as const,
        project: "load",
        service: "svc",
        message: `batch ${b} line ${i} concurrent`,
      })),
    );
    const acks = await Promise.all(batches.map((b) => client.ingest(b)));
    const ids = acks.map((a) => a.firstId).sort((a, b) => a - b);
    for (let i = 1; i < ids.length; i++) expect(ids[i]! - ids[i - 1]!).toBe(50); // contiguous, no overlap
    const r = await client.search({ q: "concurrent", project: "load", limit: 0 });
    expect(r.total).toBe(1000);
  });
});
