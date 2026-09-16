import { Router } from "express";

import type { LogEntry } from "../engine/protocol.js";
import { ingestBody } from "../schemas.js";
import type { Deps } from "../types.js";

/**
 * POST /api/v1/ingest  (API key auth, mounted by app.ts)
 * Body: { "logs": [{ "timestamp"?, "level"?, "service"?, "message" }] }
 * Responds 202 once the engine has the batch in its WAL (durable).
 */
export function ingestRoutes({ engine, metrics }: Deps): Router {
  const r = Router();
  r.post("/", async (req, res) => {
    const { logs } = ingestBody.parse(req.body);
    const project = req.apiKey!.projectId;
    const entries: LogEntry[] = logs.map((l) => ({
      timestamp: l.timestamp ?? 0, // 0 = engine assigns server time
      level: l.level,
      project,
      service: l.service,
      message: l.message,
    }));
    const ack = await engine.ingest(entries);
    metrics.ingestedLines.inc(ack.count);
    res.status(202).json({ accepted: ack.count, first_id: ack.firstId });
  });
  return r;
}
