import cors from "cors";
import express, { type Request } from "express";
import helmet from "helmet";

import { errorHandler, notFound } from "./errors.js";
import { requireApiKey, requireUser } from "./middleware/auth.js";
import { rateLimit } from "./middleware/rateLimit.js";
import { authRoutes } from "./routes/auth.js";
import { ingestRoutes } from "./routes/ingest.js";
import { projectRoutes } from "./routes/projects.js";
import type { Deps } from "./types.js";

export function createApp(deps: Deps) {
  const { config, metrics, kv } = deps;
  const app = express();
  app.disable("x-powered-by");
  app.set("trust proxy", 1); // behind nginx in docker-compose: use X-Forwarded-For for req.ip
  app.use(helmet());
  app.use(cors({ origin: config.CORS_ORIGIN.split(",").map((s) => s.trim()) }));

  // Request metrics, labelled by route template (not raw path) to keep
  // label cardinality bounded.
  app.use((req, res, next) => {
    const end = metrics.httpDuration.startTimer();
    res.on("finish", () => {
      const route = req.route?.path ? `${req.baseUrl}${req.route.path}` : "unmatched";
      metrics.httpRequests.inc({ method: req.method, route, status: String(res.statusCode) });
      end({ method: req.method, route });
    });
    next();
  });

  app.get("/healthz", (_req, res) => {
    res.json({ status: "ok" });
  });

  app.get("/readyz", async (_req, res) => {
    const check = async (fn: () => Promise<unknown>) => {
      try {
        await fn();
        return "ok";
      } catch (e) {
        return `error: ${(e as Error).message}`;
      }
    };
    const [db, redis, engine] = await Promise.all([
      check(() => deps.db.query("SELECT 1")),
      check(() => kv.ping()),
      check(() => deps.engine.ping()),
    ]);
    const ok = db === "ok" && redis === "ok" && engine === "ok";
    res.status(ok ? 200 : 503).json({ status: ok ? "ok" : "degraded", db, redis, engine });
  });

  app.get("/metrics", async (_req, res) => {
    res.setHeader("Content-Type", metrics.registry.contentType);
    res.send(await metrics.registry.metrics());
  });

  const minute = 60_000;
  const userKey = (req: Request) => req.user?.id ?? req.ip;

  // Ingest: big bodies allowed (1000 lines x up to 64 KiB is capped by the
  // 5 MB limit), API-key auth, limited per key.
  app.use(
    "/api/v1/ingest",
    express.json({ limit: "5mb" }),
    requireApiKey(deps.repos),
    rateLimit(kv, metrics, {
      scope: "ingest",
      limit: config.RATE_LIMIT_INGEST_PER_MIN,
      windowMs: minute,
      key: (req) => req.apiKey?.id,
    }),
    ingestRoutes(deps),
  );

  app.use(express.json({ limit: "256kb" }));
  // Auth endpoints are limited per IP to slow password guessing.
  app.use(
    "/api/auth",
    rateLimit(kv, metrics, { scope: "auth", limit: 30, windowMs: minute, key: (req) => req.ip }),
    authRoutes(deps),
  );
  app.use(
    "/api/projects",
    requireUser(config.JWT_SECRET),
    rateLimit(kv, metrics, { scope: "api", limit: config.RATE_LIMIT_API_PER_MIN, windowMs: minute, key: userKey }),
    projectRoutes(deps),
  );

  app.use((_req, _res, next) => next(notFound("route")));
  app.use(errorHandler(deps.log));
  return app;
}
