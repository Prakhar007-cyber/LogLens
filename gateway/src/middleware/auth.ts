import type { NextFunction, Request, RequestHandler, Response } from "express";

import { hashApiKey, verifyToken } from "../auth/tokens.js";
import { HttpError } from "../errors.js";
import type { Project, Repos } from "../repos/repos.js";

declare module "express-serve-static-core" {
  interface Request {
    user?: { id: string; email: string };
    project?: Project;
    apiKey?: { id: string; projectId: string };
  }
}

function bearer(req: Request): string | undefined {
  const h = req.header("authorization");
  if (!h) return undefined;
  const [scheme, token] = h.split(" ");
  return scheme?.toLowerCase() === "bearer" && token ? token : undefined;
}

/** Requires a valid user JWT in `Authorization: Bearer <jwt>`. */
export function requireUser(secret: string): RequestHandler {
  return (req, _res, next) => {
    const token = bearer(req);
    const claims = token ? verifyToken(token, secret) : null;
    if (!claims) return next(new HttpError(401, "missing or invalid token", "unauthorized"));
    req.user = { id: claims.sub, email: claims.email };
    next();
  };
}

/**
 * Loads :projectId and checks the user is a member. Non-members get 404
 * rather than 403 so project ids cannot be probed.
 */
export function requireProject(repos: Repos): RequestHandler {
  return async (req: Request, _res: Response, next: NextFunction) => {
    const projectId = String(req.params.projectId ?? "");
    const project = req.user ? await repos.projects.forMember(projectId, req.user.id) : undefined;
    if (!project) return next(new HttpError(404, "project not found", "not_found"));
    req.project = project;
    next();
  };
}

/** Ingest auth: `X-API-Key: ll_...` or `Authorization: Bearer ll_...`. */
export function requireApiKey(repos: Repos): RequestHandler {
  return async (req, _res, next) => {
    const raw = req.header("x-api-key") ?? bearer(req);
    if (!raw || !raw.startsWith("ll_")) return next(new HttpError(401, "missing or invalid API key", "unauthorized"));
    const key = await repos.apiKeys.findActiveByHash(hashApiKey(raw));
    if (!key) return next(new HttpError(401, "missing or invalid API key", "unauthorized"));
    req.apiKey = { id: key.id, projectId: key.project_id };
    // Best-effort bookkeeping; never fail ingest because of it.
    repos.apiKeys.touch(key.id).catch(() => {});
    next();
  };
}
