import type { Request, RequestHandler } from "express";

import { HttpError } from "../errors.js";
import type { KvStore } from "../kv/store.js";
import type { Metrics } from "../metrics.js";

export interface RateLimitOptions {
  scope: string;
  limit: number;
  windowMs: number;
  key: (req: Request) => string | undefined;
}

/**
 * Fixed-window counter in Redis: one INCR per request on key
 * rl:<scope>:<id>:<window>. Cheap and shared across gateway replicas. The
 * trade-off vs. a sliding window or token bucket is that a client can burst
 * up to 2x the limit across a window boundary, acceptable for abuse
 * protection. If Redis is down we fail OPEN: availability of ingest
 * matters more than strict limiting.
 */
export function rateLimit(kv: KvStore, metrics: Metrics, opts: RateLimitOptions): RequestHandler {
  return async (req, res, next) => {
    const id = opts.key(req);
    if (!id) return next();
    const window = Math.floor(Date.now() / opts.windowMs);
    const resetMs = (window + 1) * opts.windowMs;
    let count: number;
    try {
      count = await kv.incrWithTtl(`rl:${opts.scope}:${id}:${window}`, opts.windowMs);
    } catch {
      return next();
    }
    res.setHeader("X-RateLimit-Limit", String(opts.limit));
    res.setHeader("X-RateLimit-Remaining", String(Math.max(0, opts.limit - count)));
    res.setHeader("X-RateLimit-Reset", String(Math.ceil(resetMs / 1000)));
    if (count > opts.limit) {
      metrics.rateLimited.inc({ scope: opts.scope });
      res.setHeader("Retry-After", String(Math.max(1, Math.ceil((resetMs - Date.now()) / 1000))));
      return next(new HttpError(429, "rate limit exceeded", "rate_limited"));
    }
    next();
  };
}
