import { Router } from "express";

import { hashPassword, signToken, verifyPassword } from "../auth/tokens.js";
import { HttpError } from "../errors.js";
import { requireUser } from "../middleware/auth.js";
import { loginBody, registerBody } from "../schemas.js";
import type { Deps } from "../types.js";

export function authRoutes({ repos, config }: Deps): Router {
  const r = Router();
  const issue = (u: { id: string; email: string; name: string }) => ({
    token: signToken({ sub: u.id, email: u.email }, config.JWT_SECRET, config.JWT_TTL_SECONDS),
    user: { id: u.id, email: u.email, name: u.name },
  });

  r.post("/register", async (req, res) => {
    const body = registerBody.parse(req.body);
    if (await repos.users.byEmail(body.email)) throw new HttpError(409, "email already registered", "conflict");
    const user = await repos.users.create(body.email, body.name, await hashPassword(body.password));
    // Every account starts with a project so the dashboard is usable at once.
    await repos.projects.create("Default", user.id);
    res.status(201).json(issue(user));
  });

  r.post("/login", async (req, res) => {
    const body = loginBody.parse(req.body);
    const user = await repos.users.byEmail(body.email);
    // Same message for unknown email and wrong password: no account probing.
    if (!user || !(await verifyPassword(body.password, user.password_hash))) {
      throw new HttpError(401, "invalid email or password", "unauthorized");
    }
    res.json(issue(user));
  });

  r.get("/me", requireUser(config.JWT_SECRET), async (req, res) => {
    const user = await repos.users.byId(req.user!.id);
    if (!user) throw new HttpError(401, "user no longer exists", "unauthorized");
    res.json({ user: { id: user.id, email: user.email, name: user.name } });
  });

  return r;
}
