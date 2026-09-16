import { createServer } from "node:http";

import { pino } from "pino";

import { AlertScheduler } from "./alerts/scheduler.js";
import { createApp } from "./app.js";
import { loadConfig } from "./config.js";
import { type Db, createPool, migrate } from "./db/db.js";
import { TcpEngineClient } from "./engine/client.js";
import { type KvStore, MemoryKv, RedisKv } from "./kv/store.js";
import { attachLiveTail } from "./live/tail.js";
import { createMetrics } from "./metrics.js";
import { createRepos } from "./repos/repos.js";
import type { Deps } from "./types.js";

async function main() {
  const config = loadConfig();
  const log = pino({ level: config.LOG_LEVEL });
  // DATABASE_URL=memory / REDIS_URL=memory: zero-dependency local demo mode
  // (in-process Postgres emulation, in-memory rate limits). Data is lost on
  // restart; never use in production.
  let db: Db & { end(): Promise<void> };
  if (config.DATABASE_URL === "memory") {
    const { newDb } = await import("pg-mem");
    const { Pool } = newDb().adapters.createPg();
    db = new Pool() as unknown as Db & { end(): Promise<void> };
    log.warn("using in-memory database (DATABASE_URL=memory): data will not persist");
  } else {
    db = createPool(config.DATABASE_URL);
  }
  const kv: KvStore = config.REDIS_URL === "memory" ? new MemoryKv() : new RedisKv(config.REDIS_URL);

  // Postgres may still be starting under docker-compose; retry migrations.
  for (let attempt = 1; ; attempt++) {
    try {
      const applied = await migrate(db);
      if (applied.length) log.info({ applied }, "migrations applied");
      break;
    } catch (err) {
      if (attempt >= 30) throw err;
      log.warn({ attempt, err: (err as Error).message }, "database not ready, retrying");
      await new Promise((r) => setTimeout(r, 1000));
    }
  }

  const deps: Deps = {
    config,
    db,
    repos: createRepos(db),
    engine: new TcpEngineClient({ host: config.ENGINE_HOST, port: config.ENGINE_PORT, poolSize: config.ENGINE_POOL_SIZE }),
    kv,
    metrics: createMetrics(),
    log,
  };

  const server = createServer(createApp(deps));
  const tail = attachLiveTail(server, deps);
  const alerts = new AlertScheduler(deps);
  alerts.start();
  server.listen(config.PORT, () => log.info({ port: config.PORT }, "gateway listening"));

  const shutdown = async (signal: string) => {
    log.info({ signal }, "shutting down");
    alerts.stop();
    tail.close();
    server.close();
    await Promise.allSettled([deps.engine.close(), deps.kv.close(), db.end()]);
    process.exit(0);
  };
  process.on("SIGTERM", () => void shutdown("SIGTERM"));
  process.on("SIGINT", () => void shutdown("SIGINT"));
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
