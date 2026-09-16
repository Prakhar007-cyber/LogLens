import { z } from "zod";

import { LEVELS } from "./engine/protocol.js";

const MAX_MESSAGE_BYTES = 64 * 1024;
const MAX_FIELD_BYTES = 256;
const utf8Bytes = (s: string) => Buffer.byteLength(s, "utf8");

export const registerBody = z.object({
  email: z.email().max(254).transform((e) => e.toLowerCase()),
  password: z.string().min(8, "password must be at least 8 characters").max(128),
  name: z.string().trim().max(100).default(""),
});

export const loginBody = z.object({
  email: z.email().transform((e) => e.toLowerCase()),
  password: z.string().min(1).max(128),
});

export const nameBody = z.object({ name: z.string().trim().min(1).max(100) });

export const queryString = z.string().max(4096);

export const searchBody = z
  .object({
    q: queryString.default(""),
    from: z.number().int().optional(),
    to: z.number().int().optional(),
    limit: z.number().int().min(0).max(1000).default(100),
    buckets: z.number().int().min(0).max(500).default(0),
  })
  .refine((b) => b.from === undefined || b.to === undefined || b.from < b.to, {
    message: "`from` must be before `to`",
    path: ["from"],
  });

const timestamp = z
  .union([z.number().int().nonnegative(), z.iso.datetime({ offset: true })])
  .transform((t) => (typeof t === "number" ? t : Date.parse(t)));

export const logEntry = z.object({
  timestamp: timestamp.optional(),
  level: z
    .string()
    .transform((l) => (l.toLowerCase() === "warning" ? "warn" : l.toLowerCase()))
    .pipe(z.enum(LEVELS))
    .default("info"),
  service: z
    .string()
    .max(MAX_FIELD_BYTES)
    .refine((s) => utf8Bytes(s) <= MAX_FIELD_BYTES, "service longer than 256 bytes")
    .default(""),
  message: z
    .string()
    .min(1)
    .refine((m) => utf8Bytes(m) <= MAX_MESSAGE_BYTES, "message longer than 64 KiB"),
});

export const ingestBody = z.object({ logs: z.array(logEntry).min(1).max(1000) });

export const savedQueryBody = z.object({ name: z.string().trim().min(1).max(100), query: queryString });

export const alertRuleBody = z.object({
  name: z.string().trim().min(1).max(100),
  query: queryString,
  window_seconds: z.number().int().min(60).max(86_400),
  comparator: z.enum([">", ">=", "<", "<="]),
  threshold: z.number().int().min(0).max(1_000_000_000),
  enabled: z.boolean().default(true),
  webhook_url: z
    .url({ protocol: /^https?$/ })
    .max(2048)
    .nullish(),
});
