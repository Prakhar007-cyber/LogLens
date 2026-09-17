export type Level = "trace" | "debug" | "info" | "warn" | "error" | "fatal";
export const LEVELS: Level[] = ["trace", "debug", "info", "warn", "error", "fatal"];

export interface User {
  id: string;
  email: string;
  name: string;
}

export interface Project {
  id: string;
  name: string;
  role?: string;
  created_at: string;
}

export interface Hit {
  id: number;
  ts: number;
  level: Level;
  project: string;
  service: string;
  message: string;
}

export interface SearchResult {
  total: number;
  hits: Hit[];
  histogram: Array<{ start: number; count: number }>;
  bucket_ms: number;
  cursor: number;
  took_ms: number;
  sources_scanned: number;
  sources_pruned: number;
}

export interface ApiKey {
  id: string;
  name: string;
  prefix: string;
  created_at: string;
  last_used_at: string | null;
  revoked_at: string | null;
}

export interface SavedQuery {
  id: string;
  name: string;
  query: string;
  updated_at: string;
}

export type Comparator = ">" | ">=" | "<" | "<=";

export interface AlertRule {
  id: string;
  name: string;
  query: string;
  window_seconds: number;
  comparator: Comparator;
  threshold: number;
  enabled: boolean;
  webhook_url: string | null;
  state: "ok" | "firing";
  last_value: number | null;
  last_evaluated_at: string | null;
}

export interface AlertEvent {
  id: string;
  state: "ok" | "firing";
  value: number;
  created_at: string;
}

export interface ProjectStats {
  engine: Record<string, number | Record<string, number>>;
  project: { lines_24h: number; histogram_24h: Array<{ start: number; count: number }>; bucket_ms: number };
}
