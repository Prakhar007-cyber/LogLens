import request from "supertest";
import { describe, expect, it, vi } from "vitest";

import { AlertScheduler, compare } from "../src/alerts/scheduler.js";
import { createKey, makeDeps, registerUser } from "./helpers.js";

describe("saved queries", () => {
  it("supports CRUD and rejects invalid queries", async () => {
    const { app } = await makeDeps();
    const { token, projectId } = await registerUser(app);
    const auth = { Authorization: `Bearer ${token}` };
    const base = `/api/projects/${projectId}/saved-queries`;

    const bad = await request(app).post(base).set(auth).send({ name: "broken", query: "(oops" });
    expect(bad.status).toBe(400);
    expect(bad.body.error.code).toBe("bad_query");

    const created = await request(app).post(base).set(auth).send({ name: "Errors", query: "level:error" });
    expect(created.status).toBe(201);
    const id = created.body.savedQuery.id;
    const updated = await request(app).put(`${base}/${id}`).set(auth).send({ name: "Errors 2", query: "level:>=error" });
    expect(updated.body.savedQuery).toMatchObject({ name: "Errors 2", query: "level:>=error" });
    expect((await request(app).get(base).set(auth)).body.savedQueries).toHaveLength(1);
    expect((await request(app).delete(`${base}/${id}`).set(auth)).status).toBe(204);
    expect((await request(app).put(`${base}/${id}`).set(auth).send({ name: "x", query: "" })).status).toBe(404);
  });
});

describe("alert rules", () => {
  const rule = { name: "Too many errors", query: "error", window_seconds: 300, comparator: ">=", threshold: 2 };

  it("validates rules", async () => {
    const { app } = await makeDeps();
    const { token, projectId } = await registerUser(app);
    const post = (body: object) =>
      request(app).post(`/api/projects/${projectId}/alerts`).set("Authorization", `Bearer ${token}`).send(body);
    expect((await post({ ...rule, window_seconds: 10 })).status).toBe(400);
    expect((await post({ ...rule, comparator: "==" })).status).toBe(400);
    expect((await post({ ...rule, webhook_url: "file:///etc/passwd" })).status).toBe(400);
    expect((await post({ ...rule, query: "((" })).status).toBe(400);
    expect((await post({ ...rule, webhook_url: "https://hooks.example.com/x" })).status).toBe(201);
  });

  it("fires once on transition, records events and calls the webhook", async () => {
    const { app, deps } = await makeDeps();
    const { token, projectId } = await registerUser(app);
    const auth = { Authorization: `Bearer ${token}` };
    const created = await request(app)
      .post(`/api/projects/${projectId}/alerts`)
      .set(auth)
      .send({ ...rule, webhook_url: "https://hooks.example.com/x" });
    const ruleId = created.body.alert.id;
    const fetchMock = vi.fn(async () => new Response("ok"));
    const scheduler = new AlertScheduler(deps, fetchMock as unknown as typeof fetch);
    const key = await createKey(app, token, projectId);
    const now = Date.now();
    const ingest = (message: string, ts = now - 1000) =>
      request(app).post("/api/v1/ingest").set("X-API-Key", key).send({ logs: [{ message, timestamp: ts }] });

    await ingest("db error");
    let [r] = await scheduler.runOnce(now);
    expect(r).toMatchObject({ ruleId, value: 1, state: "ok", changed: false });

    await ingest("another error");
    await ingest("an old error outside the window", now - 3_600_000);
    [r] = await scheduler.runOnce(now);
    expect(r).toMatchObject({ value: 2, state: "firing", changed: true });
    expect(fetchMock).toHaveBeenCalledTimes(1);
    const [url, init] = fetchMock.mock.calls[0] as unknown as [string, RequestInit];
    expect(url).toBe("https://hooks.example.com/x");
    expect(JSON.parse(init.body as string)).toMatchObject({ state: "firing", value: 2, threshold: 2 });

    [r] = await scheduler.runOnce(now);
    expect(r).toMatchObject({ state: "firing", changed: false }); // no repeat notification
    expect(fetchMock).toHaveBeenCalledTimes(1);

    [r] = await scheduler.runOnce(now + 600_000); // window moved past the errors
    expect(r).toMatchObject({ value: 0, state: "ok", changed: true });
    expect(fetchMock).toHaveBeenCalledTimes(2);

    const events = await request(app).get(`/api/projects/${projectId}/alerts/${ruleId}/events`).set(auth);
    expect(events.body.events.map((e: { state: string }) => e.state)).toEqual(["ok", "firing"]);
    const stored = await request(app).get(`/api/projects/${projectId}/alerts/${ruleId}`).set(auth);
    expect(stored.body.alert).toMatchObject({ state: "ok", last_value: 0 });
  });

  it("skips disabled rules and survives webhook failures", async () => {
    const { app, deps } = await makeDeps();
    const { token, projectId } = await registerUser(app);
    const auth = { Authorization: `Bearer ${token}` };
    await request(app).post(`/api/projects/${projectId}/alerts`).set(auth).send({ ...rule, enabled: false });
    await request(app)
      .post(`/api/projects/${projectId}/alerts`)
      .set(auth)
      .send({ ...rule, threshold: 0, webhook_url: "https://down.example.com" });
    const scheduler = new AlertScheduler(deps, (async () => {
      throw new Error("ECONNREFUSED");
    }) as unknown as typeof fetch);
    const results = await scheduler.runOnce();
    expect(results).toHaveLength(1);
    expect(results[0]).toMatchObject({ state: "firing", changed: true });
  });

  it("compare() implements all comparators", () => {
    expect([compare(5, ">", 5), compare(5, ">=", 5), compare(5, "<", 5), compare(5, "<=", 5)]).toEqual([
      false,
      true,
      false,
      true,
    ]);
  });
});
