import { Counter, Gauge, Histogram, Registry, collectDefaultMetrics } from "prom-client";

export function createMetrics() {
  const registry = new Registry();
  collectDefaultMetrics({ register: registry, prefix: "loglens_gateway_" });
  return {
    registry,
    httpRequests: new Counter({
      name: "loglens_gateway_http_requests_total",
      help: "HTTP requests by route and status.",
      labelNames: ["method", "route", "status"] as const,
      registers: [registry],
    }),
    httpDuration: new Histogram({
      name: "loglens_gateway_http_request_duration_seconds",
      help: "HTTP request latency.",
      labelNames: ["method", "route"] as const,
      buckets: [0.005, 0.01, 0.025, 0.05, 0.1, 0.25, 0.5, 1, 2.5],
      registers: [registry],
    }),
    ingestedLines: new Counter({
      name: "loglens_gateway_ingested_lines_total",
      help: "Log lines accepted through /api/v1/ingest.",
      registers: [registry],
    }),
    rateLimited: new Counter({
      name: "loglens_gateway_rate_limited_total",
      help: "Requests rejected with 429.",
      labelNames: ["scope"] as const,
      registers: [registry],
    }),
    liveTails: new Gauge({
      name: "loglens_gateway_live_tail_connections",
      help: "Open live-tail WebSocket connections.",
      registers: [registry],
    }),
    alertEvaluations: new Counter({
      name: "loglens_gateway_alert_evaluations_total",
      help: "Alert rule evaluations by outcome.",
      labelNames: ["outcome"] as const,
      registers: [registry],
    }),
  };
}

export type Metrics = ReturnType<typeof createMetrics>;
