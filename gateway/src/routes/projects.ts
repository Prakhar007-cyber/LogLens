import { Router } from "express";

import { generateApiKey } from "../auth/tokens.js";
import { notFound } from "../errors.js";
import { requireProject } from "../middleware/auth.js";
import { alertRuleBody, nameBody, savedQueryBody, searchBody } from "../schemas.js";
import type { Deps } from "../types.js";

/** Routes under /api/projects. All require a logged-in user. */
export function projectRoutes(deps: Deps): Router {
  const { repos, engine } = deps;
  const r = Router();

  // Rejects syntactically invalid queries before they are stored, using the
  // engine's own parser (one source of truth). from=to=0 prunes every
  // segment, so this costs a parse and nothing else.
  const validateQuery = async (q: string, project: string) => {
    await engine.search({ q, project, from: 0, to: 1, limit: 0 });
  };

  r.get("/", async (req, res) => {
    res.json({ projects: await repos.projects.listForUser(req.user!.id) });
  });

  r.post("/", async (req, res) => {
    const { name } = nameBody.parse(req.body);
    res.status(201).json({ project: await repos.projects.create(name, req.user!.id) });
  });

  const p = Router({ mergeParams: true });
  r.use("/:projectId", requireProject(repos), p);

  p.get("/", (req, res) => {
    res.json({ project: req.project });
  });

  // ---- API keys
  p.get("/keys", async (req, res) => {
    res.json({ keys: await repos.apiKeys.list(req.project!.id) });
  });
  p.post("/keys", async (req, res) => {
    const { name } = nameBody.parse(req.body);
    const { key, prefix, hash } = generateApiKey();
    const row = await repos.apiKeys.create(req.project!.id, name, prefix, hash);
    // The only time the plaintext key is ever returned.
    res.status(201).json({ key: row, secret: key });
  });
  p.delete("/keys/:keyId", async (req, res) => {
    if (!(await repos.apiKeys.revoke(req.project!.id, String(req.params.keyId)))) throw notFound("api key");
    res.status(204).end();
  });

  // ---- search
  p.post("/search", async (req, res) => {
    const body = searchBody.parse(req.body);
    const result = await engine.search({ ...body, project: req.project!.id });
    res.json(result);
  });

  p.get("/stats", async (req, res) => {
    const now = Date.now();
    const [engineStats, last24h] = await Promise.all([
      engine.stats(),
      engine.search({ q: "", project: req.project!.id, from: now - 24 * 3600_000, to: now, limit: 0, buckets: 48 }),
    ]);
    res.json({
      engine: engineStats,
      project: { lines_24h: last24h.total, histogram_24h: last24h.histogram, bucket_ms: last24h.bucket_ms },
    });
  });

  // ---- saved queries
  p.get("/saved-queries", async (req, res) => {
    res.json({ savedQueries: await repos.savedQueries.list(req.project!.id) });
  });
  p.post("/saved-queries", async (req, res) => {
    const body = savedQueryBody.parse(req.body);
    await validateQuery(body.query, req.project!.id);
    res.status(201).json({
      savedQuery: await repos.savedQueries.create(req.project!.id, req.user!.id, body.name, body.query),
    });
  });
  p.put("/saved-queries/:id", async (req, res) => {
    const body = savedQueryBody.parse(req.body);
    await validateQuery(body.query, req.project!.id);
    const row = await repos.savedQueries.update(req.project!.id, String(req.params.id), body.name, body.query);
    if (!row) throw notFound("saved query");
    res.json({ savedQuery: row });
  });
  p.delete("/saved-queries/:id", async (req, res) => {
    if (!(await repos.savedQueries.remove(req.project!.id, String(req.params.id)))) throw notFound("saved query");
    res.status(204).end();
  });

  // ---- alert rules
  p.get("/alerts", async (req, res) => {
    res.json({ alerts: await repos.alerts.list(req.project!.id) });
  });
  p.post("/alerts", async (req, res) => {
    const body = alertRuleBody.parse(req.body);
    await validateQuery(body.query, req.project!.id);
    res.status(201).json({ alert: await repos.alerts.create(req.project!.id, body) });
  });
  p.get("/alerts/:id", async (req, res) => {
    const rule = await repos.alerts.get(req.project!.id, String(req.params.id));
    if (!rule) throw notFound("alert rule");
    res.json({ alert: rule });
  });
  p.put("/alerts/:id", async (req, res) => {
    const body = alertRuleBody.parse(req.body);
    await validateQuery(body.query, req.project!.id);
    const rule = await repos.alerts.update(req.project!.id, String(req.params.id), body);
    if (!rule) throw notFound("alert rule");
    res.json({ alert: rule });
  });
  p.delete("/alerts/:id", async (req, res) => {
    if (!(await repos.alerts.remove(req.project!.id, String(req.params.id)))) throw notFound("alert rule");
    res.status(204).end();
  });
  p.get("/alerts/:id/events", async (req, res) => {
    const rule = await repos.alerts.get(req.project!.id, String(req.params.id));
    if (!rule) throw notFound("alert rule");
    res.json({ events: await repos.alerts.events(req.project!.id, rule.id) });
  });

  return r;
}
