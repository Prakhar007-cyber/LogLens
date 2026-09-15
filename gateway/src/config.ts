import { z } from "zod";

// All configuration comes from the environment and is validated once at
// startup, so a typo fails fast with a clear message instead of at 3am.
const schema = z.object({
  NODE_ENV: z.enum(["development", "test", "production"]).default("development"),
  PORT: z.coerce.number().int().positive().default(8080),
  DATABASE_URL: z.string().min(1),
  REDIS_URL: z.string().min(1),
  ENGINE_HOST: z.string().default("127.0.0.1"),
  ENGINE_PORT: z.coerce.number().int().positive().default(7070),
  ENGINE_POOL_SIZE: z.coerce.number().int().positive().default(8),
  JWT_SECRET: z.string().min(32, "JWT_SECRET must be at least 32 characters"),
  JWT_TTL_SECONDS: z.coerce.number().int().positive().default(12 * 3600),
  CORS_ORIGIN: z.string().default("http://localhost:5173"),
  RATE_LIMIT_INGEST_PER_MIN: z.coerce.number().int().positive().default(1200),
  RATE_LIMIT_API_PER_MIN: z.coerce.number().int().positive().default(600),
  ALERT_INTERVAL_MS: z.coerce.number().int().positive().default(30_000),
  TAIL_POLL_MS: z.coerce.number().int().positive().default(1000),
  LOG_LEVEL: z.enum(["fatal", "error", "warn", "info", "debug", "trace", "silent"]).default("info"),
});

export type Config = z.infer<typeof schema>;

export function loadConfig(env: NodeJS.ProcessEnv = process.env): Config {
  const parsed = schema.safeParse(env);
  if (!parsed.success) {
    const details = parsed.error.issues.map((i) => `  ${i.path.join(".")}: ${i.message}`).join("\n");
    throw new Error(`Invalid configuration:\n${details}`);
  }
  return parsed.data;
}
