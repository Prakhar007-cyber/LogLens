import { useMutation, useQuery, useQueryClient } from "@tanstack/react-query";
import { Pencil, Play, Star, Trash2 } from "lucide-react";
import { useState } from "react";
import { Link } from "react-router-dom";

import { QueryInput } from "@/components/QueryInput";
import { EmptyState, ErrorState, PageHeader } from "@/components/states";
import { Button } from "@/components/ui/button";
import { Card } from "@/components/ui/card";
import { Dialog, DialogContent, DialogFooter, DialogHeader, DialogTitle } from "@/components/ui/dialog";
import { Input } from "@/components/ui/input";
import { Label } from "@/components/ui/label";
import { Skeleton } from "@/components/ui/skeleton";
import { api } from "@/lib/api";
import { useProjectId } from "@/lib/hooks";
import { relativeTime } from "@/lib/time";
import type { SavedQuery } from "@/lib/types";

export function SavedQueriesPage() {
  const projectId = useProjectId();
  const qc = useQueryClient();
  const [editing, setEditing] = useState<SavedQuery | null>(null);
  const list = useQuery({
    queryKey: ["saved", projectId],
    queryFn: () => api<{ savedQueries: SavedQuery[] }>(`/projects/${projectId}/saved-queries`).then((r) => r.savedQueries),
  });
  const remove = useMutation({
    mutationFn: (id: string) => api(`/projects/${projectId}/saved-queries/${id}`, { method: "DELETE" }),
    onSuccess: () => qc.invalidateQueries({ queryKey: ["saved", projectId] }),
  });

  return (
    <div className="space-y-6">
      <PageHeader title="Saved queries" description="Reusable searches for this project. Save one from the search bar's star button." />
      {list.error && <ErrorState error={list.error} onRetry={() => list.refetch()} />}
      {remove.error && <ErrorState error={remove.error} />}
      {list.isPending ? (
        <Skeleton className="h-40 w-full" />
      ) : list.data && list.data.length === 0 ? (
        <EmptyState
          icon={Star}
          title="No saved queries yet"
          action={
            <Button asChild variant="outline">
              <Link to="../search">Go to search</Link>
            </Button>
          }
        >
          Run a search, then press the star to save it here.
        </EmptyState>
      ) : (
        <Card className="divide-y">
          {list.data?.map((s) => (
            <div key={s.id} className="flex flex-wrap items-center gap-3 px-4 py-3">
              <div className="min-w-0 flex-1">
                <p className="font-medium">{s.name}</p>
                <code className="block truncate text-xs text-muted-foreground">{s.query || "(match all)"}</code>
              </div>
              <span className="text-xs text-muted-foreground">updated {relativeTime(s.updated_at)}</span>
              <div className="flex gap-1">
                <Button asChild size="sm" variant="secondary">
                  <Link to={`../search?${new URLSearchParams({ q: s.query, range: "24h" })}`}>
                    <Play /> Run
                  </Link>
                </Button>
                <Button size="icon" variant="ghost" onClick={() => setEditing(s)} aria-label={`Edit ${s.name}`}>
                  <Pencil />
                </Button>
                <Button
                  size="icon"
                  variant="ghost"
                  onClick={() => confirm(`Delete "${s.name}"?`) && remove.mutate(s.id)}
                  aria-label={`Delete ${s.name}`}
                >
                  <Trash2 />
                </Button>
              </div>
            </div>
          ))}
        </Card>
      )}
      {editing && <EditDialog saved={editing} onClose={() => setEditing(null)} />}
    </div>
  );
}

function EditDialog({ saved, onClose }: { saved: SavedQuery; onClose(): void }) {
  const projectId = useProjectId();
  const qc = useQueryClient();
  const [name, setName] = useState(saved.name);
  const [query, setQuery] = useState(saved.query);
  const save = useMutation({
    mutationFn: () => api(`/projects/${projectId}/saved-queries/${saved.id}`, { method: "PUT", json: { name, query } }),
    onSuccess: () => {
      qc.invalidateQueries({ queryKey: ["saved", projectId] });
      onClose();
    },
  });
  return (
    <Dialog open onOpenChange={(o) => !o && onClose()}>
      <DialogContent>
        <form
          className="grid gap-4"
          onSubmit={(e) => {
            e.preventDefault();
            save.mutate();
          }}
        >
          <DialogHeader>
            <DialogTitle>Edit saved query</DialogTitle>
          </DialogHeader>
          <div className="grid gap-2">
            <Label htmlFor="edit-name">Name</Label>
            <Input id="edit-name" value={name} onChange={(e) => setName(e.target.value)} required maxLength={100} />
          </div>
          <div className="grid gap-2">
            <Label>Query</Label>
            <QueryInput value={query} onChange={setQuery} />
          </div>
          {save.error && <ErrorState error={save.error} />}
          <DialogFooter>
            <Button type="submit" disabled={save.isPending}>
              {save.isPending ? "Saving…" : "Save changes"}
            </Button>
          </DialogFooter>
        </form>
      </DialogContent>
    </Dialog>
  );
}
