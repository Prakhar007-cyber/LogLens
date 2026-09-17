import { ArrowDownToLine, Pause, Play, Radio, Trash2 } from "lucide-react";
import { useCallback, useEffect, useMemo, useRef, useState } from "react";

import { LevelBadge } from "@/components/LevelBadge";
import { Highlighted } from "@/components/LogTable";
import { QueryInput } from "@/components/QueryInput";
import { EmptyState, PageHeader } from "@/components/states";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { tokenStore } from "@/lib/api";
import { useProjectId } from "@/lib/hooks";
import { highlightTerms } from "@/lib/query-syntax";
import { formatTs } from "@/lib/time";
import type { Hit } from "@/lib/types";

const MAX_LINES = 2000; // keep the DOM bounded during long sessions

type Status = "connecting" | "live" | "paused" | "error" | "closed";

export function TailPage() {
  const projectId = useProjectId();
  const [draft, setDraft] = useState("");
  const [query, setQuery] = useState("");
  const [lines, setLines] = useState<Hit[]>([]);
  const [status, setStatus] = useState<Status>("connecting");
  const [message, setMessage] = useState<string | null>(null);
  const [paused, setPaused] = useState(false);
  const [follow, setFollow] = useState(true);
  const buffer = useRef<Hit[]>([]); // lines received while paused
  const [buffered, setBuffered] = useState(0);
  // The socket handler is created once per connection; it reads the latest
  // pause state through a ref instead of reconnecting on every toggle.
  const pausedRef = useRef(paused);
  useEffect(() => {
    pausedRef.current = paused;
  }, [paused]);
  const scroller = useRef<HTMLDivElement>(null);

  const append = useCallback((incoming: Hit[]) => {
    setLines((prev) => {
      const next = prev.concat(incoming);
      return next.length > MAX_LINES ? next.slice(next.length - MAX_LINES) : next;
    });
  }, []);

  useEffect(() => {
    const proto = window.location.protocol === "https:" ? "wss" : "ws";
    const url = `${proto}://${window.location.host}/api/tail?${new URLSearchParams({
      token: tokenStore.get() ?? "",
      projectId,
      q: query,
    })}`;
    let retry: ReturnType<typeof setTimeout> | undefined;
    let ws: WebSocket;
    let stopped = false;

    const connect = () => {
      setStatus("connecting");
      ws = new WebSocket(url);
      ws.onmessage = (ev) => {
        const msg = JSON.parse(ev.data as string);
        if (msg.type === "ready") {
          setStatus(pausedRef.current ? "paused" : "live");
          setMessage(null);
        } else if (msg.type === "lines") {
          if (pausedRef.current) {
            buffer.current.push(...msg.lines);
            setBuffered(buffer.current.length);
          } else {
            append(msg.lines);
          }
        } else if (msg.type === "dropped") {
          setMessage(`${msg.count} lines dropped: the browser could not keep up.`);
        } else if (msg.type === "error") {
          setMessage(msg.message);
        }
      };
      ws.onclose = (ev) => {
        if (stopped) return;
        if (ev.code === 1008) {
          setStatus("error"); // bad query: do not reconnect
          return;
        }
        setStatus("closed");
        retry = setTimeout(connect, 2000);
      };
    };
    connect();
    return () => {
      stopped = true;
      clearTimeout(retry);
      ws.close();
    };
  }, [projectId, query, append]);

  useEffect(() => {
    if (follow && scroller.current) scroller.current.scrollTop = scroller.current.scrollHeight;
  }, [lines, follow]);

  const togglePause = () => {
    if (paused) {
      append(buffer.current);
      buffer.current = [];
      setBuffered(0);
    }
    setPaused(!paused);
    setStatus((s) => (s === "live" || s === "paused" ? (paused ? "live" : "paused") : s));
  };

  const terms = useMemo(() => highlightTerms(query), [query]);
  const statusBadge = {
    connecting: <Badge variant="secondary">Connecting…</Badge>,
    live: (
      <Badge variant="success">
        <span className="h-1.5 w-1.5 animate-pulse rounded-full bg-current" /> Live
      </Badge>
    ),
    paused: <Badge variant="warning">Paused · {buffered} buffered</Badge>,
    error: <Badge variant="destructive">Query error</Badge>,
    closed: <Badge variant="destructive">Disconnected · retrying</Badge>,
  }[status];

  return (
    <div className="flex h-[calc(100vh-8rem)] flex-col gap-4">
      <PageHeader title="Live tail" description="New lines matching the filter appear as they are ingested." actions={statusBadge} />
      <div className="flex flex-col gap-2 md:flex-row">
        <QueryInput
          value={draft}
          onChange={setDraft}
          onSubmit={() => {
            setLines([]);
            setQuery(draft);
          }}
          placeholder="Optional filter, e.g. level:>=warn service:payments (Enter to apply)"
          invalid={status === "error"}
          className="flex-1"
        />
        <div className="flex gap-2">
          <Button variant="outline" onClick={togglePause} className="h-10">
            {paused ? <Play /> : <Pause />} {paused ? "Resume" : "Pause"}
          </Button>
          <Button variant="outline" onClick={() => setFollow((f) => !f)} className="h-10" aria-pressed={follow}>
            <ArrowDownToLine /> {follow ? "Following" : "Follow"}
          </Button>
          <Button variant="ghost" size="icon" className="h-10 w-10" onClick={() => setLines([])} aria-label="Clear">
            <Trash2 />
          </Button>
        </div>
      </div>
      {message && <p className="text-sm text-level-warn">{message}</p>}
      <div
        ref={scroller}
        onWheel={() => {
          const el = scroller.current;
          if (el) setFollow(el.scrollHeight - el.scrollTop - el.clientHeight < 40);
        }}
        className="min-h-0 flex-1 overflow-y-auto rounded-lg border bg-card/50 p-2 font-mono text-[13px]"
        role="log"
        aria-live="polite"
      >
        {lines.length === 0 ? (
          <EmptyState icon={Radio} title="Waiting for logs…">
            Send logs to this project and they will stream in here within a second.
          </EmptyState>
        ) : (
          lines.map((h) => (
            <div key={h.id} className="flex gap-3 rounded px-2 py-0.5 hover:bg-accent/40">
              <span className="shrink-0 text-muted-foreground tabular-nums">{formatTs(h.ts).slice(11)}</span>
              <LevelBadge level={h.level} />
              <span className="w-28 shrink-0 truncate text-level-debug">{h.service}</span>
              <span className="min-w-0 break-all">
                <Highlighted text={h.message} terms={terms} />
              </span>
            </div>
          ))
        )}
      </div>
    </div>
  );
}
