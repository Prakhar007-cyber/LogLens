export interface TimeRange {
  key: string;
  label: string;
  ms: number | null; // null = all time
}

export const TIME_RANGES: TimeRange[] = [
  { key: "15m", label: "Last 15 minutes", ms: 15 * 60_000 },
  { key: "1h", label: "Last hour", ms: 3_600_000 },
  { key: "6h", label: "Last 6 hours", ms: 6 * 3_600_000 },
  { key: "24h", label: "Last 24 hours", ms: 24 * 3_600_000 },
  { key: "7d", label: "Last 7 days", ms: 7 * 24 * 3_600_000 },
  { key: "all", label: "All time", ms: null },
];

/** Resolves a range key or an explicit "from-to" (epoch ms) pair. */
export function resolveRange(key: string, now = Date.now()): { from?: number; to?: number; label: string } {
  const custom = /^(\d+)-(\d+)$/.exec(key);
  if (custom) {
    const from = Number(custom[1]);
    const to = Number(custom[2]);
    return { from, to, label: `${formatTs(from)} → ${formatTs(to)}` };
  }
  const r = TIME_RANGES.find((t) => t.key === key) ?? TIME_RANGES[3]!;
  return r.ms === null ? { label: r.label } : { from: now - r.ms, to: now, label: r.label };
}

export function formatTs(ms: number): string {
  const d = new Date(ms);
  const pad = (n: number, w = 2) => String(n).padStart(w, "0");
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())} ${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}.${pad(d.getMilliseconds(), 3)}`;
}

export function formatAxis(ms: number, spanMs: number): string {
  const d = new Date(ms);
  if (spanMs <= 2 * 86_400_000) {
    return d.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" });
  }
  return d.toLocaleDateString([], { month: "short", day: "numeric" });
}

export function relativeTime(iso: string | null): string {
  if (!iso) return "never";
  const diff = Date.now() - new Date(iso).getTime();
  const s = Math.round(diff / 1000);
  if (s < 60) return "just now";
  const m = Math.round(s / 60);
  if (m < 60) return `${m}m ago`;
  const h = Math.round(m / 60);
  if (h < 48) return `${h}h ago`;
  return `${Math.round(h / 24)}d ago`;
}
