import request from "supertest";
import { describe, expect, it } from "vitest";

import { createKey, makeDeps, registerUser } from "./helpers.js";

describe("ingest", () => {
  it("accepts logs with an API key and scopes them to the key's project", async () => {
    const { app, engine } = await makeDeps();
    const { token, projectId } = await registerUser(app);
    const key = await createKey(app, token, projectId);
    const res = await request(app)
      .post("/api/v1/ingest")
      .set("X-API-Key", key)
      .send({
        logs: [
          { timestamp: "2026-09-01T10:00:00Z", level: "ERROR", service: "api", message: "upstream timeout" },
          { level: "warning", message: "slow query" },
          { timestamp: 1700000000000, message: "defaults to info" },
        ],
      });
    expect(res.status).toBe(202);
    expect(res.body).toEqual({ accepted: 3, first_id: 0 });
    expect(engine.docs.map((d) => [d.level, d.project])).toEqual([
      ["error", projectId],
      ["warn", projectId],
      ["info", projectId],
    ]);
    expect(engine.docs[0]!.ts).toBe(Date.parse("2026-09-01T10:00:00Z"));

    // Bearer form works too.
    const bearer = await request(app).post("/api/v1/ingest").set("Authorization", `Bearer ${key}`).send({ logs: [{ message: "x" }] });
    expect(bearer.status).toBe(202);
  });

  it("rejects missing, unknown and revoked keys", async () => {
    const { app } = await makeDeps();
    const { token, projectId } = await registerUser(app);
    const body = { logs: [{ message: "x" }] };
    expect((await request(app).post("/api/v1/ingest").send(body)).status).toBe(401);
    expect((await request(app).post("/api/v1/ingest").set("X-API-Key", "ll_nope").send(body)).status).toBe(401);
    // A user JWT is not an ingest credential.
    expect((await request(app).post("/api/v1/ingest").set("Authorization", `Bearer ${token}`).send(body)).status).toBe(401);

    const keyRes = await request(app).post(`/api/projects/${projectId}/keys`).set("Authorization", `Bearer ${token}`).send({ name: "k" });
    await request(app).delete(`/api/projects/${projectId}/keys/${keyRes.body.key.id}`).set("Authorization", `Bearer ${token}`);
    expect((await request(app).post("/api/v1/ingest").set("X-API-Key", keyRes.body.secret).send(body)).status).toBe(401);
  });

  it("validates batches", async () => {
    const { app } = await makeDeps();
    const { token, projectId } = await registerUser(app);
    const key = await createKey(app, token, projectId);
    const send = (body: unknown) => request(app).post("/api/v1/ingest").set("X-API-Key", key).send(body as object);
    expect((await send({ logs: [] })).status).toBe(400);
    expect((await send({ logs: Array.from({ length: 1001 }, () => ({ message: "x" })) })).status).toBe(400);
    expect((await send({ logs: [{ message: "x", level: "loud" }] })).status).toBe(400);
    expect((await send({ logs: [{ message: "" }] })).status).toBe(400);
    expect((await send({ logs: [{ message: "é".repeat(40_000) }] })).status).toBe(400); // 80 KB of UTF-8
    expect((await send({ logs: [{ message: "x", timestamp: "yesterday" }] })).status).toBe(400);
    expect((await send({ logs: [{ message: "x", service: "s".repeat(300) }] })).status).toBe(400);
  });

  it("rate limits per API key with standard headers", async () => {
    const { app } = await makeDeps({ RATE_LIMIT_INGEST_PER_MIN: "3" });
    const { token, projectId } = await registerUser(app);
    const key = await createKey(app, token, projectId);
    const statuses: number[] = [];
    let last;
    for (let i = 0; i < 4; i++) {
      last = await request(app).post("/api/v1/ingest").set("X-API-Key", key).send({ logs: [{ message: "x" }] });
      statuses.push(last.status);
    }
    expect(statuses).toEqual([202, 202, 202, 429]);
    expect(last!.headers["x-ratelimit-limit"]).toBe("3");
    expect(last!.headers["x-ratelimit-remaining"]).toBe("0");
    expect(Number(last!.headers["retry-after"])).toBeGreaterThan(0);
    expect(last!.body.error.code).toBe("rate_limited");
  });

  it("returns 503 when the engine is unavailable", async () => {
    const { app, engine } = await makeDeps();
    const { token, projectId } = await registerUser(app);
    const key = await createKey(app, token, projectId);
    engine.down = true;
    const res = await request(app).post("/api/v1/ingest").set("X-API-Key", key).send({ logs: [{ message: "x" }] });
    expect(res.status).toBe(503);
    expect(res.body.error.code).toBe("engine_unavailable");
  });
});

describe("search", () => {
  it("always scopes searches to the URL's project", async () => {
    const { app, engine } = await makeDeps();
    const a = await registerUser(app);
    const b = await registerUser(app);
    await request(app).post("/api/v1/ingest").set("X-API-Key", await createKey(app, a.token, a.projectId)).send({ logs: [{ message: "secret a" }] });
    await request(app).post("/api/v1/ingest").set("X-API-Key", await createKey(app, b.token, b.projectId)).send({ logs: [{ message: "secret b" }] });

    const res = await request(app).post(`/api/projects/${a.projectId}/search`).set("Authorization", `Bearer ${a.token}`).send({ q: "secret" });
    expect(res.status).toBe(200);
    expect(res.body.total).toBe(1);
    expect(res.body.hits[0].message).toBe("secret a");
    expect(engine.searches.at(-1)).toMatchObject({ q: "secret", project: a.projectId, limit: 100, buckets: 0 });
  });

  it("maps engine parse errors to 400 with the error position", async () => {
    const { app } = await makeDeps();
    const { token, projectId } = await registerUser(app);
    const res = await request(app).post(`/api/projects/${projectId}/search`).set("Authorization", `Bearer ${token}`).send({ q: "(a OR b" });
    expect(res.status).toBe(400);
    expect(res.body.error).toMatchObject({ code: "bad_query", details: { position: 3 } });
  });

  it("validates search bodies", async () => {
    const { app } = await makeDeps();
    const { token, projectId } = await registerUser(app);
    const send = (body: object) =>
      request(app).post(`/api/projects/${projectId}/search`).set("Authorization", `Bearer ${token}`).send(body);
    expect((await send({ limit: 5000 })).status).toBe(400);
    expect((await send({ from: 10, to: 5 })).status).toBe(400);
    expect((await send({ q: "x".repeat(5000) })).status).toBe(400);
  });

  it("serves project stats and prometheus metrics", async () => {
    const { app } = await makeDeps();
    const { token, projectId } = await registerUser(app);
    const stats = await request(app).get(`/api/projects/${projectId}/stats`).set("Authorization", `Bearer ${token}`);
    expect(stats.status).toBe(200);
    expect(stats.body).toHaveProperty("engine.documents");
    expect(stats.body).toHaveProperty("project.lines_24h");
    const m = await request(app).get("/metrics");
    expect(m.text).toContain("loglens_gateway_http_requests_total");
    const ready = await request(app).get("/readyz");
    expect(ready.status).toBe(200);
  });
});
