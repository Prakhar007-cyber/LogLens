import { useMutation, useQuery, useQueryClient } from "@tanstack/react-query";
import { Check, Copy, KeyRound, Plus } from "lucide-react";
import { useState, type FormEvent } from "react";

import { Histogram } from "@/components/Histogram";
import { EmptyState, ErrorState, PageHeader } from "@/components/states";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from "@/components/ui/card";
import { Dialog, DialogContent, DialogDescription, DialogFooter, DialogHeader, DialogTitle } from "@/components/ui/dialog";
import { Input } from "@/components/ui/input";
import { Label } from "@/components/ui/label";
import { Skeleton } from "@/components/ui/skeleton";
import { api } from "@/lib/api";
import { useProjectId } from "@/lib/hooks";
import { relativeTime } from "@/lib/time";
import type { ApiKey, ProjectStats } from "@/lib/types";
import { formatBytes, formatNumber } from "@/lib/utils";

function CopyButton({ text }: { text: string }) {
  const [done, setDone] = useState(false);
  return (
    <Button
      type="button"
      size="sm"
      variant="secondary"
      onClick={() => {
        void navigator.clipboard.writeText(text).then(() => {
          setDone(true);
          setTimeout(() => setDone(false), 1500);
        });
      }}
    >
      {done ? <Check /> : <Copy />} {done ? "Copied" : "Copy"}
    </Button>
  );
}

function Stat({ label, value, hint }: { label: string; value: string; hint?: string }) {
  return (
    <Card>
      <CardHeader className="pb-1">
        <CardDescription>{label}</CardDescription>
      </CardHeader>
      <CardContent>
        <p className="text-2xl font-semibold tabular-nums">{value}</p>
        {hint && <p className="mt-1 text-xs text-muted-foreground">{hint}</p>}
      </CardContent>
    </Card>
  );
}

export function IngestPage() {
  const projectId = useProjectId();
  const stats = useQuery({
    queryKey: ["stats", projectId],
    queryFn: () => api<ProjectStats>(`/projects/${projectId}/stats`),
    refetchInterval: 10_000,
  });
  const e = stats.data?.engine as Record<string, number> | undefined;

  return (
    <div className="space-y-6">
      <PageHeader title="Ingestion" description="Send logs with an API key and watch the engine take them in." />
      {stats.error && <ErrorState error={stats.error} onRetry={() => stats.refetch()} />}
      <div className="grid grid-cols-2 gap-4 lg:grid-cols-4">
        {stats.isPending ? (
          Array.from({ length: 4 }, (_, i) => <Skeleton key={i} className="h-[106px]" />)
        ) : stats.data && e ? (
          <>
            <Stat label="This project, last 24 h" value={formatNumber(stats.data.project.lines_24h)} hint="lines" />
            <Stat label="Engine documents" value={formatNumber(e.documents ?? 0)} hint="all projects" />
            <Stat
              label="Segments on disk"
              value={String(e.segments ?? 0)}
              hint={`${formatBytes(e.segment_bytes ?? 0)} · ${e.merges ?? 0} merges`}
            />
            <Stat
              label="Write-ahead log"
              value={formatBytes(e.wal_bytes ?? 0)}
              hint={`${formatNumber(e.memtable_docs ?? 0)} lines in memtable`}
            />
          </>
        ) : null}
      </div>
      {stats.data && (
        <Card>
          <CardHeader>
            <CardTitle>Volume, last 24 hours</CardTitle>
          </CardHeader>
          <CardContent>
            {stats.data.project.lines_24h === 0 ? (
              <p className="py-10 text-center text-sm text-muted-foreground">No logs in the last 24 hours yet.</p>
            ) : (
              <Histogram buckets={stats.data.project.histogram_24h} bucketMs={stats.data.project.bucket_ms} height={160} />
            )}
          </CardContent>
        </Card>
      )}
      <ApiKeys />
    </div>
  );
}

function ApiKeys() {
  const projectId = useProjectId();
  const qc = useQueryClient();
  const [name, setName] = useState("");
  const [secret, setSecret] = useState<string | null>(null);
  const keys = useQuery({
    queryKey: ["keys", projectId],
    queryFn: () => api<{ keys: ApiKey[] }>(`/projects/${projectId}/keys`).then((r) => r.keys),
  });
  const create = useMutation({
    mutationFn: () => api<{ secret: string }>(`/projects/${projectId}/keys`, { method: "POST", json: { name } }),
    onSuccess: (r) => {
      setSecret(r.secret);
      setName("");
      qc.invalidateQueries({ queryKey: ["keys", projectId] });
    },
  });
  const revoke = useMutation({
    mutationFn: (id: string) => api(`/projects/${projectId}/keys/${id}`, { method: "DELETE" }),
    onSuccess: () => qc.invalidateQueries({ queryKey: ["keys", projectId] }),
  });
  const submit = (e: FormEvent) => {
    e.preventDefault();
    create.mutate();
  };
  const origin = window.location.origin;
  const curl = `curl -X POST ${origin}/api/v1/ingest \\
  -H "X-API-Key: ${secret ?? "<your key>"}" \\
  -H "Content-Type: application/json" \\
  -d '{"logs":[{"level":"error","service":"checkout","message":"payment declined: card expired"}]}'`;

  return (
    <div className="grid gap-4 lg:grid-cols-2">
      <Card>
        <CardHeader>
          <CardTitle>API keys</CardTitle>
          <CardDescription>Keys can only ingest into this project. The secret is shown once.</CardDescription>
        </CardHeader>
        <CardContent className="space-y-4">
          <form onSubmit={submit} className="flex gap-2">
            <Input placeholder="Key name, e.g. production" value={name} onChange={(e) => setName(e.target.value)} required maxLength={100} aria-label="Key name" />
            <Button type="submit" disabled={create.isPending || !name.trim()}>
              <Plus /> Create
            </Button>
          </form>
          {(create.error || revoke.error || keys.error) && <ErrorState error={create.error ?? revoke.error ?? keys.error} />}
          {keys.isPending ? (
            <Skeleton className="h-20" />
          ) : keys.data?.length === 0 ? (
            <EmptyState icon={KeyRound} title="No API keys">
              Create a key to start sending logs.
            </EmptyState>
          ) : (
            <ul className="divide-y rounded-md border">
              {keys.data?.map((k) => (
                <li key={k.id} className="flex items-center gap-3 px-3 py-2 text-sm">
                  <div className="min-w-0 flex-1">
                    <p className="font-medium">{k.name}</p>
                    <p className="font-mono text-xs text-muted-foreground">
                      {k.prefix}… · used {relativeTime(k.last_used_at)}
                    </p>
                  </div>
                  {k.revoked_at ? (
                    <Badge variant="secondary">Revoked</Badge>
                  ) : (
                    <Button
                      size="sm"
                      variant="ghost"
                      className="text-destructive"
                      onClick={() => confirm(`Revoke "${k.name}"? Clients using it will start getting 401.`) && revoke.mutate(k.id)}
                    >
                      Revoke
                    </Button>
                  )}
                </li>
              ))}
            </ul>
          )}
        </CardContent>
      </Card>
      <Card>
        <CardHeader>
          <CardTitle>Send a test line</CardTitle>
          <CardDescription>Up to 1,000 lines per request. Timestamps are optional (ms or ISO 8601).</CardDescription>
        </CardHeader>
        <CardContent className="space-y-2">
          <pre className="overflow-x-auto rounded-md border bg-background/70 p-3 font-mono text-xs leading-relaxed">{curl}</pre>
          <CopyButton text={curl} />
        </CardContent>
      </Card>
      <Dialog open={secret !== null} onOpenChange={(o) => !o && setSecret(null)}>
        <DialogContent>
          <DialogHeader>
            <DialogTitle>Your new API key</DialogTitle>
            <DialogDescription>Copy it now. For security it is stored hashed and cannot be shown again.</DialogDescription>
          </DialogHeader>
          <Label htmlFor="secret" className="sr-only">
            API key
          </Label>
          <Input id="secret" readOnly value={secret ?? ""} className="font-mono text-xs" onFocus={(e) => e.currentTarget.select()} />
          <DialogFooter>
            <CopyButton text={secret ?? ""} />
            <Button onClick={() => setSecret(null)}>Done</Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  );
}
