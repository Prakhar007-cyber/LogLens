import request from "supertest";
import { describe, expect, it } from "vitest";

import { makeDeps, registerUser } from "./helpers.js";

describe("projects and API keys", () => {
  it("creates and lists projects", async () => {
    const { app } = await makeDeps();
    const { token } = await registerUser(app);
    const created = await request(app).post("/api/projects").set("Authorization", `Bearer ${token}`).send({ name: "Payments" });
    expect(created.status).toBe(201);
    const list = await request(app).get("/api/projects").set("Authorization", `Bearer ${token}`);
    expect(list.body.projects.map((p: { name: string }) => p.name)).toEqual(["Default", "Payments"]);
    const one = await request(app).get(`/api/projects/${created.body.project.id}`).set("Authorization", `Bearer ${token}`);
    expect(one.body.project.name).toBe("Payments");
  });

  it("isolates tenants: another user's project is a 404", async () => {
    const { app } = await makeDeps();
    const alice = await registerUser(app);
    const bob = await registerUser(app);
    for (const path of ["", "/keys", "/saved-queries", "/alerts"]) {
      const res = await request(app).get(`/api/projects/${alice.projectId}${path}`).set("Authorization", `Bearer ${bob.token}`);
      expect(res.status, path).toBe(404);
    }
    const search = await request(app)
      .post(`/api/projects/${alice.projectId}/search`)
      .set("Authorization", `Bearer ${bob.token}`)
      .send({ q: "" });
    expect(search.status).toBe(404);
  });

  it("shows an API key secret exactly once and supports revocation", async () => {
    const { app } = await makeDeps();
    const { token, projectId } = await registerUser(app);
    const auth = { Authorization: `Bearer ${token}` };
    const created = await request(app).post(`/api/projects/${projectId}/keys`).set(auth).send({ name: "prod" });
    expect(created.status).toBe(201);
    expect(created.body.secret).toMatch(/^ll_[A-Za-z0-9_-]{43}$/);
    expect(created.body.secret.startsWith(created.body.key.prefix)).toBe(true);

    const list = await request(app).get(`/api/projects/${projectId}/keys`).set(auth);
    expect(list.body.keys).toHaveLength(1);
    expect(JSON.stringify(list.body)).not.toContain(created.body.secret);
    expect(list.body.keys[0].key_hash).toBeUndefined();

    const del = await request(app).delete(`/api/projects/${projectId}/keys/${created.body.key.id}`).set(auth);
    expect(del.status).toBe(204);
    const again = await request(app).delete(`/api/projects/${projectId}/keys/${created.body.key.id}`).set(auth);
    expect(again.status).toBe(404);
  });
});
