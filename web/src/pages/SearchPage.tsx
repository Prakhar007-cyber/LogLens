import { keepPreviousData, useMutation, useQuery, useQueryClient } from "@tanstack/react-query";
import { Clock, Play, SearchX, Star } from "lucide-react";
import { useMemo, useState, type FormEvent } from "react";
import { useSearchParams } from "react-router-dom";

import { Histogram } from "@/components/Histogram";
import { LogTable } from "@/components/LogTable";
import { QueryInput } from "@/components/QueryInput";
import { EmptyState, ErrorState } from "@/components/states";
import { Button } from "@/components/ui/button";
import { Card } from "@/components/ui/card";
import { Dialog, DialogContent, DialogFooter, DialogHeader, DialogTitle } from "@/components/ui/dialog";
import { Input } from "@/components/ui/input";
import { Label } from "@/components/ui/label";
import { Skeleton } from "@/components/ui/skeleton";
import { ApiError, api } from "@/lib/api";
import { useProjectId } from "@/lib/hooks";
import { highlightTerms } from "@/lib/query-syntax";
import { TIME_RANGES, resolveRange } from "@/lib/time";
import type { SearchResult } from "@/lib/types";
import { formatNumber } from "@/lib/utils";

const PAGE = 100;

export function SearchPage() {
  const projectId = useProjectId();
  const [params, setParams] = useSearchParams();
  const q = params.get("q") ?? "";
  const range = params.get("range") ?? "24h";
  const [draft, setDraft] = useState(q);
  const [limit, setLimit] = useState(PAGE);
  // Relative ranges are resolved when a search is *run*, not on every render.
  const [runAt, setRunAt] = useState(() => Date.now());
  const [saving, setSaving] = useState(false);

  // Keep the editor in sync when the URL changes (back button, saved query
  // links). Adjusting state during render is React's recommended pattern
  // for derived state; an effect would render twice.
  const [syncedQ, setSyncedQ] = useState(q);
  if (q !== syncedQ) {
    setSyncedQ(q);
    setDraft(q);
  }

  const window = useMemo(() => resolveRange(range, runAt), [range, runAt]);
  const search = useQuery({
    queryKey: ["search", projectId, q, range, runAt, limit],
    queryFn: () =>
      api<SearchResult>(`/projects/${projectId}/search`, {
        method: "POST",
        json: { q, from: window.from, to: window.to, limit, buckets: 60 },
      }),
    placeholderData: keepPreviousData,
    retry: (count, err) => !(err instanceof ApiError && err.status < 500) && count < 2,
  });

  const run = (next: { q?: string; range?: string } = {}) => {
    const p = new URLSearchParams(params);
    p.set("q", next.q ?? draft);
    p.set("range", next.range ?? range);
    setParams(p);
    setLimit(PAGE);
    setRunAt(Date.now());
  };
  const onSubmit = (e: FormEvent) => {
    e.preventDefault();
    run();
  };

  const terms = useMemo(() => highlightTerms(q), [q]);
  const data = search.data;
  const queryError = search.error instanceof ApiError && search.error.code === "bad_query";

  return (
    <div className="space-y-4">
      <form onSubmit={onSubmit} className="flex flex-col gap-2 md:flex-row">
        <QueryInput
          value={draft}
          onChange={setDraft}
          onSubmit={() => run()}
          placeholder='Search logs, e.g. timeout level:>=warn -service:auth'
          invalid={queryError}
          className="flex-1"
        />
        <div className="flex gap-2">
          <label className="relative">
            <span className="sr-only">Time range</span>
            <Clock className="pointer-events-none absolute left-3 top-1/2 h-4 w-4 -translate-y-1/2 text-muted-foreground" />
            <select
              value={TIME_RANGES.some((r) => r.key === range) ? range : "custom"}
              onChange={(e) => run({ range: e.target.value })}
              className="h-10 cursor-pointer appearance-none rounded-md border border-input bg-background/60 py-2 pl-9 pr-8 text-sm focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-ring"
            >
              {TIME_RANGES.map((r) => (
                <option key={r.key} value={r.key}>
                  {r.label}
                </option>
              ))}
              {!TIME_RANGES.some((r) => r.key === range) && <option value="custom">{window.label}</option>}
            </select>
          </label>
          <Button type="submit" className="h-10">
            <Play /> Search
          </Button>
          <Button type="button" variant="outline" size="icon" className="h-10 w-10" onClick={() => setSaving(true)} aria-label="Save query">
            <Star />
          </Button>
        </div>
      </form>

      {search.error && <ErrorState error={search.error} onRetry={queryError ? undefined : () => search.refetch()} />}

      <Card className="p-4">
        <div className="mb-2 flex flex-wrap items-baseline justify-between gap-2 text-sm">
          <div>
            {data ? (
              <>
                <span className="font-semibold tabular-nums">{formatNumber(data.total)}</span>{" "}
                <span className="text-muted-foreground">matching lines · {window.label}</span>
              </>
            ) : (
              <Skeleton className="h-4 w-48" />
            )}
          </div>
          {data && (
            <span className="text-xs text-muted-foreground tabular-nums">
              {data.took_ms.toFixed(1)} ms · {data.sources_scanned} scanned / {data.sources_pruned} pruned
            </span>
          )}
        </div>
        {data && data.histogram.length > 0 ? (
          <Histogram
            buckets={data.histogram}
            bucketMs={data.bucket_ms}
            onSelect={(from, to) => run({ range: `${from}-${to}` })}
          />
        ) : search.isPending ? (
          <Skeleton className="h-[120px] w-full" />
        ) : (
          <div className="flex h-[120px] items-center justify-center text-sm text-muted-foreground">No data in range</div>
        )}
      </Card>

      {search.isPending ? (
        <div className="space-y-2">
          {Array.from({ length: 8 }, (_, i) => (
            <Skeleton key={i} className="h-7 w-full" />
          ))}
        </div>
      ) : data && data.hits.length === 0 ? (
        <EmptyState icon={SearchX} title="No matching logs">
          Try widening the time range, removing a filter, or check that logs are being ingested on the Ingestion page.
        </EmptyState>
      ) : data ? (
        <div className="space-y-3">
          <LogTable hits={data.hits} terms={terms} />
          {data.hits.length < data.total && data.hits.length < 1000 && (
            <div className="flex justify-center">
              <Button variant="outline" onClick={() => setLimit((l) => Math.min(1000, l + PAGE))} disabled={search.isFetching}>
                {search.isFetching ? "Loading…" : `Load more (${formatNumber(data.total - data.hits.length)} remaining)`}
              </Button>
            </div>
          )}
        </div>
      ) : null}

      <SaveQueryDialog open={saving} onOpenChange={setSaving} query={draft} />
    </div>
  );
}

function SaveQueryDialog({ open, onOpenChange, query }: { open: boolean; onOpenChange(o: boolean): void; query: string }) {
  const projectId = useProjectId();
  const qc = useQueryClient();
  const [name, setName] = useState("");
  const save = useMutation({
    mutationFn: () => api(`/projects/${projectId}/saved-queries`, { method: "POST", json: { name, query } }),
    onSuccess: () => {
      qc.invalidateQueries({ queryKey: ["saved", projectId] });
      setName("");
      onOpenChange(false);
    },
  });
  return (
    <Dialog open={open} onOpenChange={onOpenChange}>
      <DialogContent>
        <form
          className="grid gap-4"
          onSubmit={(e) => {
            e.preventDefault();
            save.mutate();
          }}
        >
          <DialogHeader>
            <DialogTitle>Save query</DialogTitle>
          </DialogHeader>
          <div className="grid gap-2">
            <Label htmlFor="sq-name">Name</Label>
            <Input id="sq-name" value={name} onChange={(e) => setName(e.target.value)} required autoFocus maxLength={100} />
          </div>
          <code className="block truncate rounded-md border bg-background/60 px-3 py-2 text-xs">{query || "(match all)"}</code>
          {save.error && <ErrorState error={save.error} />}
          <DialogFooter>
            <Button type="submit" disabled={save.isPending || !name.trim()}>
              {save.isPending ? "Saving…" : "Save"}
            </Button>
          </DialogFooter>
        </form>
      </DialogContent>
    </Dialog>
  );
}
