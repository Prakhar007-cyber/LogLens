import { newDb } from "pg-mem";
import { pino } from "pino";
import request from "supertest";

import { createApp } from "../src/app.js";
import { loadConfig } from "../src/config.js";
import { type Db, migrate } from "../src/db/db.js";
import {
  EngineError,
  EngineUnavailableError,
  type EngineClient,
  type Hit,
  type SearchRequest,
  type SearchResult,
} from "../src/engine/client.js";
import type { LogEntry } from "../src/engine/protocol.js";
import { MemoryKv } from "../src/kv/store.js";
import { createMetrics } from "../src/metrics.js";
import { createRepos } from "../src/repos/repos.js";
import type { Deps } from "../src/types.js";

/**
 * In-memory engine double. Supports the subset of the query language the
 * gateway tests need: empty query, space-separated words (AND, substring
 * match) and rejects unbalanced parentheses like the real parser.
 */
export class FakeEngine implements EngineClient {
  docs: Hit[] = [];
  searches: SearchRequest[] = [];
  down = false;

  async ingest(entries: LogEntry[]) {
    this.check();
    const firstId = this.docs.length;
    for (const e of entries) {
      this.docs.push({
        id: this.docs.length,
        ts: e.timestamp || Date.now(),
        level: e.level,
        project: e.project,
        service: e.service,
        message: e.message,
      });
    }
    return { firstId, count: entries.length };
  }

  async search(req: SearchRequest): Promise<SearchResult> {
    this.check();
    this.searches.push(req);
    const open = (req.q.match(/\(/g) ?? []).length;
    const close = (req.q.match(/\)/g) ?? []).length;
    if (open !== close) throw new EngineError("bad_query", "expected ')' (at position 3)", 3);
    const words = req.q.toLowerCase().split(/\s+/).filter(Boolean);
    let hits = this.docs.filter(
      (d) =>
        (!req.project || d.project === req.project) &&
        (req.from === undefined || d.ts >= req.from) &&
        (req.to === undefined || d.ts < req.to) &&
        (req.after_id === undefined || d.id > req.after_id) &&
        words.every((w) => d.message.toLowerCase().includes(w)),
    );
    const total = hits.length;
    hits = req.after_id !== undefined ? hits : [...hits].sort((a, b) => b.ts - a.ts || b.id - a.id);
    return {
      total,
      hits: hits.slice(0, req.limit ?? 100),
      histogram: [],
      bucket_ms: 0,
      cursor: this.docs.length ? this.docs.length - 1 : 0,
      took_ms: 0,
      sources_scanned: 1,
      sources_pruned: 0,
    };
  }

  async stats() {
    this.check();
    return { documents: this.docs.length };
  }

  async ping() {
    this.check();
  }

  async close() {}

  private check() {
    if (this.down) throw new EngineUnavailableError("engine connect failed: ECONNREFUSED");
  }
}

export async function makeDeps(overrides: Partial<Record<string, string>> = {}) {
  const mem = newDb();
  const { Pool } = mem.adapters.createPg();
  const db = new Pool() as unknown as Db;
  await migrate(db);
  const config = loadConfig({
    NODE_ENV: "test",
    DATABASE_URL: "pg-mem",
    REDIS_URL: "memory",
    JWT_SECRET: "test-secret-test-secret-test-secret-123",
    ...overrides,
  });
  const engine = new FakeEngine();
  const deps: Deps = {
    config,
    db,
    repos: createRepos(db),
    engine,
    kv: new MemoryKv(),
    metrics: createMetrics(),
    log: pino({ level: "silent" }),
  };
  return { deps, engine, app: createApp(deps) };
}

let counter = 0;
export async function registerUser(app: ReturnType<typeof createApp>, email = `user${++counter}@example.com`) {
  const res = await request(app).post("/api/auth/register").send({ email, password: "correct horse", name: "Test" });
  if (res.status !== 201) throw new Error(`register failed: ${res.status} ${JSON.stringify(res.body)}`);
  const token: string = res.body.token;
  const projects = await request(app).get("/api/projects").set("Authorization", `Bearer ${token}`);
  return { token, user: res.body.user, projectId: projects.body.projects[0].id as string };
}

export async function createKey(app: ReturnType<typeof createApp>, token: string, projectId: string) {
  const res = await request(app)
    .post(`/api/projects/${projectId}/keys`)
    .set("Authorization", `Bearer ${token}`)
    .send({ name: "ci" });
  return res.body.secret as string;
}
