import { ChevronRight } from "lucide-react";
import { Fragment, useMemo, useState } from "react";

import { LevelBadge } from "@/components/LevelBadge";
import { formatTs } from "@/lib/time";
import type { Hit } from "@/lib/types";
import { cn } from "@/lib/utils";

function escapeRegExp(s: string) {
  return s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
}

/** Wraps whole-token matches of `terms` in <mark>, mirroring the tokenizer. */
export function Highlighted({ text, terms }: { text: string; terms: string[] }) {
  const re = useMemo(
    () =>
      terms.length
        ? new RegExp(`(?<![A-Za-z0-9_])(${terms.map(escapeRegExp).join("|")})(?![A-Za-z0-9_])`, "gi")
        : null,
    [terms],
  );
  if (!re) return <>{text}</>;
  const parts = text.split(re);
  return (
    <>
      {parts.map((p, i) =>
        i % 2 === 1 ? (
          <mark key={i} className="rounded-sm bg-level-warn/25 px-0.5 text-foreground">
            {p}
          </mark>
        ) : (
          <Fragment key={i}>{p}</Fragment>
        ),
      )}
    </>
  );
}

export function LogTable({ hits, terms = [] }: { hits: Hit[]; terms?: string[] }) {
  const [open, setOpen] = useState<number | null>(null);
  return (
    <div className="overflow-hidden rounded-lg border">
      <div className="hidden grid-cols-[1.25rem_11.5rem_4.5rem_9rem_1fr] gap-3 border-b bg-muted/40 px-3 py-2 text-xs font-medium text-muted-foreground md:grid">
        <span />
        <span>Timestamp</span>
        <span>Level</span>
        <span>Service</span>
        <span>Message</span>
      </div>
      <ul className="divide-y font-mono text-[13px]">
        {hits.map((h) => {
          const expanded = open === h.id;
          return (
            <li key={h.id} className={cn("group", expanded && "bg-accent/40")}>
              <button
                type="button"
                onClick={() => setOpen(expanded ? null : h.id)}
                aria-expanded={expanded}
                className="grid w-full grid-cols-[1.25rem_1fr] gap-x-3 gap-y-1 px-3 py-1.5 text-left hover:bg-accent/30 focus-visible:bg-accent/40 focus-visible:outline-none md:grid-cols-[1.25rem_11.5rem_4.5rem_9rem_1fr]"
              >
                <ChevronRight
                  className={cn("mt-0.5 h-4 w-4 text-muted-foreground transition-transform", expanded && "rotate-90")}
                />
                <span className="text-muted-foreground tabular-nums">{formatTs(h.ts)}</span>
                <span className="col-start-2 md:col-start-auto">
                  <LevelBadge level={h.level} />
                </span>
                <span className="col-start-2 truncate text-level-debug md:col-start-auto" title={h.service}>
                  {h.service || "—"}
                </span>
                <span className={cn("col-start-2 md:col-start-auto", expanded ? "whitespace-pre-wrap break-all" : "truncate")}>
                  <Highlighted text={h.message} terms={terms} />
                </span>
              </button>
              {expanded && (
                <pre className="mx-3 mb-3 ml-11 overflow-x-auto rounded-md border bg-background/70 p-3 text-xs text-muted-foreground">
                  {JSON.stringify({ id: h.id, timestamp: new Date(h.ts).toISOString(), level: h.level, service: h.service, message: h.message }, null, 2)}
                </pre>
              )}
            </li>
          );
        })}
      </ul>
    </div>
  );
}
