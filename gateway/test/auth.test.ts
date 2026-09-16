import request from "supertest";
import { describe, expect, it } from "vitest";

import { signToken } from "../src/auth/tokens.js";
import { makeDeps, registerUser } from "./helpers.js";

describe("auth", () => {
  it("registers, logs in and returns the current user", async () => {
    const { app } = await makeDeps();
    const reg = await request(app)
      .post("/api/auth/register")
      .send({ email: "Ada@Example.com", password: "hunter2hunter2", name: "Ada" });
    expect(reg.status).toBe(201);
    expect(reg.body.user).toMatchObject({ email: "ada@example.com", name: "Ada" });
    expect(reg.body.user.password_hash).toBeUndefined();

    const login = await request(app).post("/api/auth/login").send({ email: "ada@example.com", password: "hunter2hunter2" });
    expect(login.status).toBe(200);
    const me = await request(app).get("/api/auth/me").set("Authorization", `Bearer ${login.body.token}`);
    expect(me.status).toBe(200);
    expect(me.body.user.email).toBe("ada@example.com");
  });

  it("creates a default project on registration", async () => {
    const { app } = await makeDeps();
    const { token } = await registerUser(app);
    const res = await request(app).get("/api/projects").set("Authorization", `Bearer ${token}`);
    expect(res.body.projects).toHaveLength(1);
    expect(res.body.projects[0]).toMatchObject({ name: "Default", role: "owner" });
  });

  it("rejects duplicate emails, bad credentials and invalid bodies", async () => {
    const { app } = await makeDeps();
    await registerUser(app, "dup@example.com");
    const dup = await request(app).post("/api/auth/register").send({ email: "dup@example.com", password: "whatever123" });
    expect(dup.status).toBe(409);

    const wrong = await request(app).post("/api/auth/login").send({ email: "dup@example.com", password: "nope-nope" });
    const unknown = await request(app).post("/api/auth/login").send({ email: "who@example.com", password: "nope-nope" });
    expect(wrong.status).toBe(401);
    expect(unknown.status).toBe(401);
    expect(wrong.body.error.message).toBe(unknown.body.error.message); // no account probing

    const invalid = await request(app).post("/api/auth/register").send({ email: "not-an-email", password: "short" });
    expect(invalid.status).toBe(400);
    expect(invalid.body.error.code).toBe("validation_error");
    expect(invalid.body.error.details.map((d: { path: string }) => d.path).sort()).toEqual(["email", "password"]);

    const notJson = await request(app).post("/api/auth/login").set("content-type", "application/json").send("{oops");
    expect(notJson.status).toBe(400);
    expect(notJson.body.error.code).toBe("invalid_json");
  });

  it("rejects missing, malformed, forged and expired tokens", async () => {
    const { app } = await makeDeps();
    expect((await request(app).get("/api/projects")).status).toBe(401);
    expect((await request(app).get("/api/projects").set("Authorization", "Bearer garbage")).status).toBe(401);
    const forged = signToken({ sub: "x", email: "x@x.x" }, "some-other-secret-some-other-secret-1", 60);
    expect((await request(app).get("/api/projects").set("Authorization", `Bearer ${forged}`)).status).toBe(401);
    const expired = signToken({ sub: "x", email: "x@x.x" }, "test-secret-test-secret-test-secret-123", -10);
    expect((await request(app).get("/api/projects").set("Authorization", `Bearer ${expired}`)).status).toBe(401);
  });

  it("rate limits auth endpoints per IP", async () => {
    const { app } = await makeDeps();
    let last = 0;
    for (let i = 0; i < 31; i++) {
      last = (await request(app).post("/api/auth/login").send({ email: "a@b.co", password: "x" })).status;
    }
    expect(last).toBe(429);
  });
});
