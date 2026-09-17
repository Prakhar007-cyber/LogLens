import { useMutation, useQuery, useQueryClient } from "@tanstack/react-query";
import { Bell, History, Pencil, Plus, Trash2 } from "lucide-react";
import { useState, type FormEvent } from "react";

import { QueryInput } from "@/components/QueryInput";
import { EmptyState, ErrorState, PageHeader } from "@/components/states";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { Card } from "@/components/ui/card";
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from "@/components/ui/dialog";
import { Input } from "@/components/ui/input";
import { Label } from "@/components/ui/label";
import { Skeleton } from "@/components/ui/skeleton";
import { Switch } from "@/components/ui/switch";
import { api } from "@/lib/api";
import { useProjectId } from "@/lib/hooks";
import { relativeTime } from "@/lib/time";
import type { AlertEvent, AlertRule, Comparator } from "@/lib/types";

const WINDOWS = [
  { s: 60, label: "1 minute" },
  { s: 300, label: "5 minutes" },
  { s: 900, label: "15 minutes" },
  { s: 3600, label: "1 hour" },
  { s: 86400, label: "24 hours" },
];
const windowLabel = (s: number) => WINDOWS.find((w) => w.s === s)?.label ?? `${s}s`;

type Draft = Omit<AlertRule, "id" | "state" | "last_value" | "last_evaluated_at">;
const EMPTY: Draft = {
  name: "",
  query: "level:>=error",
  window_seconds: 300,
  comparator: ">",
  threshold: 10,
  enabled: true,
  webhook_url: null,
};

export function AlertsPage() {
  const projectId = useProjectId();
  const qc = useQueryClient();
  const [editing, setEditing] = useState<{ id?: string; draft: Draft } | null>(null);
  const [history, setHistory] = useState<AlertRule | null>(null);
  const key = ["alerts", projectId];
  const list = useQuery({
    queryKey: key,
    queryFn: () => api<{ alerts: AlertRule[] }>(`/projects/${projectId}/alerts`).then((r) => r.alerts),
    refetchInterval: 15_000, // states change as the scheduler runs
  });
  const update = useMutation({
    mutationFn: (r: AlertRule) =>
      api(`/projects/${projectId}/alerts/${r.id}`, {
        method: "PUT",
        json: {
          name: r.name,
          query: r.query,
          window_seconds: r.window_seconds,
          comparator: r.comparator,
          threshold: r.threshold,
          enabled: r.enabled,
          webhook_url: r.webhook_url,
        },
      }),
    onSuccess: () => qc.invalidateQueries({ queryKey: key }),
  });
  const remove = useMutation({
    mutationFn: (id: string) => api(`/projects/${projectId}/alerts/${id}`, { method: "DELETE" }),
    onSuccess: () => qc.invalidateQueries({ queryKey: key }),
  });

  return (
    <div className="space-y-6">
      <PageHeader
        title="Alerts"
        description="Count matching lines over a sliding window; notify a webhook when the condition starts or stops."
        actions={
          <Button onClick={() => setEditing({ draft: EMPTY })}>
            <Plus /> New alert
          </Button>
        }
      />
      {list.error && <ErrorState error={list.error} onRetry={() => list.refetch()} />}
      {(update.error || remove.error) && <ErrorState error={update.error ?? remove.error} />}
      {list.isPending ? (
        <Skeleton className="h-40 w-full" />
      ) : list.data?.length === 0 ? (
        <EmptyState icon={Bell} title="No alert rules" action={<Button onClick={() => setEditing({ draft: EMPTY })}>Create one</Button>}>
          For example: more than 10 lines matching <code>level:&gt;=error</code> in 5 minutes.
        </EmptyState>
      ) : (
        <Card className="divide-y">
          {list.data?.map((r) => (
            <div key={r.id} className="flex flex-wrap items-center gap-4 px-4 py-3">
              <Switch
                checked={r.enabled}
                onCheckedChange={(enabled) => update.mutate({ ...r, enabled })}
                aria-label={`${r.enabled ? "Disable" : "Enable"} ${r.name}`}
              />
              <div className="min-w-0 flex-1">
                <div className="flex items-center gap-2">
                  <p className="font-medium">{r.name}</p>
                  {!r.enabled ? (
                    <Badge variant="secondary">Disabled</Badge>
                  ) : r.state === "firing" ? (
                    <Badge variant="destructive">Firing</Badge>
                  ) : (
                    <Badge variant="success">OK</Badge>
                  )}
                </div>
                <p className="truncate text-xs text-muted-foreground">
                  count(<code>{r.query || "*"}</code>) over {windowLabel(r.window_seconds)} {r.comparator} {r.threshold}
                </p>
              </div>
              <div className="text-right text-xs text-muted-foreground">
                <div>
                  last value <span className="font-medium text-foreground tabular-nums">{r.last_value ?? "–"}</span>
                </div>
                <div>checked {relativeTime(r.last_evaluated_at)}</div>
              </div>
              <div className="flex gap-1">
                <Button size="icon" variant="ghost" onClick={() => setHistory(r)} aria-label={`History of ${r.name}`}>
                  <History />
                </Button>
                <Button size="icon" variant="ghost" onClick={() => setEditing({ id: r.id, draft: r })} aria-label={`Edit ${r.name}`}>
                  <Pencil />
                </Button>
                <Button
                  size="icon"
                  variant="ghost"
                  onClick={() => confirm(`Delete alert "${r.name}"?`) && remove.mutate(r.id)}
                  aria-label={`Delete ${r.name}`}
                >
                  <Trash2 />
                </Button>
              </div>
            </div>
          ))}
        </Card>
      )}
      {editing && <RuleDialog initial={editing.draft} id={editing.id} onClose={() => setEditing(null)} />}
      {history && <HistoryDialog rule={history} onClose={() => setHistory(null)} />}
    </div>
  );
}

function RuleDialog({ initial, id, onClose }: { initial: Draft; id?: string; onClose(): void }) {
  const projectId = useProjectId();
  const qc = useQueryClient();
  const [d, setD] = useState<Draft>(initial);
  const set = <K extends keyof Draft>(k: K, v: Draft[K]) => setD((p) => ({ ...p, [k]: v }));
  const save = useMutation({
    mutationFn: () => {
      const body = {
        name: d.name,
        query: d.query,
        window_seconds: d.window_seconds,
        comparator: d.comparator,
        threshold: d.threshold,
        enabled: d.enabled,
        webhook_url: d.webhook_url || null,
      };
      return id
        ? api(`/projects/${projectId}/alerts/${id}`, { method: "PUT", json: body })
        : api(`/projects/${projectId}/alerts`, { method: "POST", json: body });
    },
    onSuccess: () => {
      qc.invalidateQueries({ queryKey: ["alerts", projectId] });
      onClose();
    },
  });
  const submit = (e: FormEvent) => {
    e.preventDefault();
    save.mutate();
  };
  const selectCls =
    "h-9 rounded-md border border-input bg-background/60 px-2 text-sm focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-ring";
  return (
    <Dialog open onOpenChange={(o) => !o && onClose()}>
      <DialogContent className="max-w-xl">
        <form onSubmit={submit} className="grid gap-4">
          <DialogHeader>
            <DialogTitle>{id ? "Edit alert" : "New alert"}</DialogTitle>
            <DialogDescription>Evaluated every 30 seconds. Notifications are sent on state changes only.</DialogDescription>
          </DialogHeader>
          <div className="grid gap-2">
            <Label htmlFor="a-name">Name</Label>
            <Input id="a-name" value={d.name} onChange={(e) => set("name", e.target.value)} required maxLength={100} />
          </div>
          <div className="grid gap-2">
            <Label>Query</Label>
            <QueryInput value={d.query} onChange={(v) => set("query", v)} />
          </div>
          <div className="grid grid-cols-1 gap-3 sm:grid-cols-3">
            <div className="grid gap-2">
              <Label htmlFor="a-window">Window</Label>
              <select id="a-window" className={selectCls} value={d.window_seconds} onChange={(e) => set("window_seconds", Number(e.target.value))}>
                {WINDOWS.map((w) => (
                  <option key={w.s} value={w.s}>
                    {w.label}
                  </option>
                ))}
              </select>
            </div>
            <div className="grid gap-2">
              <Label htmlFor="a-cmp">Condition</Label>
              <select id="a-cmp" className={selectCls} value={d.comparator} onChange={(e) => set("comparator", e.target.value as Comparator)}>
                {([">", ">=", "<", "<="] as const).map((c) => (
                  <option key={c} value={c}>
                    count {c}
                  </option>
                ))}
              </select>
            </div>
            <div className="grid gap-2">
              <Label htmlFor="a-threshold">Threshold</Label>
              <Input
                id="a-threshold"
                type="number"
                min={0}
                value={d.threshold}
                onChange={(e) => set("threshold", Number(e.target.value))}
                required
              />
            </div>
          </div>
          <div className="grid gap-2">
            <Label htmlFor="a-hook">Webhook URL (optional)</Label>
            <Input
              id="a-hook"
              type="url"
              placeholder="https://hooks.slack.com/…"
              value={d.webhook_url ?? ""}
              onChange={(e) => set("webhook_url", e.target.value)}
            />
          </div>
          <label className="flex items-center gap-3 text-sm">
            <Switch checked={d.enabled} onCheckedChange={(v) => set("enabled", v)} /> Enabled
          </label>
          {save.error && <ErrorState error={save.error} />}
          <DialogFooter>
            <Button type="submit" disabled={save.isPending}>
              {save.isPending ? "Saving…" : id ? "Save changes" : "Create alert"}
            </Button>
          </DialogFooter>
        </form>
      </DialogContent>
    </Dialog>
  );
}

function HistoryDialog({ rule, onClose }: { rule: AlertRule; onClose(): void }) {
  const projectId = useProjectId();
  const events = useQuery({
    queryKey: ["alert-events", rule.id],
    queryFn: () => api<{ events: AlertEvent[] }>(`/projects/${projectId}/alerts/${rule.id}/events`).then((r) => r.events),
  });
  return (
    <Dialog open onOpenChange={(o) => !o && onClose()}>
      <DialogContent>
        <DialogHeader>
          <DialogTitle>{rule.name}: state changes</DialogTitle>
        </DialogHeader>
        {events.error && <ErrorState error={events.error} />}
        {events.isPending ? (
          <Skeleton className="h-24" />
        ) : events.data?.length === 0 ? (
          <p className="text-sm text-muted-foreground">This rule has not changed state yet.</p>
        ) : (
          <ul className="max-h-80 divide-y overflow-y-auto text-sm">
            {events.data?.map((e) => (
              <li key={e.id} className="flex items-center justify-between py-2">
                {e.state === "firing" ? <Badge variant="destructive">Firing</Badge> : <Badge variant="success">Resolved</Badge>}
                <span className="tabular-nums text-muted-foreground">value {e.value}</span>
                <span className="text-muted-foreground">{new Date(e.created_at).toLocaleString()}</span>
              </li>
            ))}
          </ul>
        )}
      </DialogContent>
    </Dialog>
  );
}
