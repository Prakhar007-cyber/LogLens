import type { ErrorRequestHandler } from "express";
import { ZodError } from "zod";

import { EngineError, EngineUnavailableError } from "./engine/client.js";

export class HttpError extends Error {
  constructor(
    readonly status: number,
    message: string,
    readonly code = "error",
    readonly details?: unknown,
  ) {
    super(message);
  }
}

export const notFound = (what = "resource") => new HttpError(404, `${what} not found`, "not_found");

/** Maps every error to a consistent JSON body: { error: { code, message, details? } }. */
export function errorHandler(log: { error: (o: object, m: string) => void }): ErrorRequestHandler {
  return (err, _req, res, _next) => {
    if (err instanceof HttpError) {
      res.status(err.status).json({ error: { code: err.code, message: err.message, details: err.details } });
      return;
    }
    if (err instanceof ZodError) {
      res.status(400).json({
        error: {
          code: "validation_error",
          message: "request validation failed",
          details: err.issues.map((i) => ({ path: i.path.join("."), message: i.message })),
        },
      });
      return;
    }
    if (err instanceof EngineError) {
      const status = err.code === "bad_query" || err.code === "bad_request" ? 400 : 502;
      res.status(status).json({ error: { code: err.code, message: err.message, details: { position: err.position } } });
      return;
    }
    if (err instanceof EngineUnavailableError) {
      res.status(503).json({ error: { code: "engine_unavailable", message: err.message } });
      return;
    }
    if (err?.type === "entity.too.large") {
      res.status(413).json({ error: { code: "payload_too_large", message: "request body too large" } });
      return;
    }
    if (err?.type === "entity.parse.failed") {
      res.status(400).json({ error: { code: "invalid_json", message: "request body is not valid JSON" } });
      return;
    }
    log.error({ err }, "unhandled error");
    res.status(500).json({ error: { code: "internal", message: "internal server error" } });
  };
}
