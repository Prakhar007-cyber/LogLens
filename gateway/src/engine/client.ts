import net from "node:net";

import {
  FrameDecoder,
  MsgType,
  decodeIngestOk,
  encodeFrame,
  encodeIngest,
  type Level,
  type LogEntry,
} from "./protocol.js";

export interface SearchRequest {
  q: string;
  project: string;
  from?: number;
  to?: number;
  limit?: number;
  buckets?: number;
  after_id?: number;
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

export type EngineStats = Record<string, unknown>;

/** What the rest of the gateway depends on; tests substitute a fake. */
export interface EngineClient {
  ingest(entries: LogEntry[]): Promise<{ firstId: number; count: number }>;
  search(req: SearchRequest): Promise<SearchResult>;
  stats(): Promise<EngineStats>;
  ping(): Promise<void>;
  close(): Promise<void>;
}

export class EngineError extends Error {
  constructor(
    readonly code: string,
    message: string,
    readonly position?: number,
  ) {
    super(message);
    this.name = "EngineError";
  }
}

export class EngineUnavailableError extends Error {
  constructor(message: string) {
    super(message);
    this.name = "EngineUnavailableError";
  }
}

interface Pending {
  resolve: (f: { type: number; payload: Buffer }) => void;
  reject: (e: Error) => void;
  timer: NodeJS.Timeout;
}

/**
 * One TCP connection to the engine. The protocol is strictly
 * request/response with no ids, so each connection carries at most one
 * in-flight request; concurrency comes from the pool below.
 */
class Connection {
  private socket: net.Socket | null = null;
  private decoder = new FrameDecoder();
  private pending: Pending | null = null;
  private connecting: Promise<void> | null = null;

  constructor(
    private readonly host: string,
    private readonly port: number,
    private readonly timeoutMs: number,
  ) {}

  private connect(): Promise<void> {
    if (this.socket) return Promise.resolve();
    if (this.connecting) return this.connecting;
    this.connecting = new Promise<void>((resolve, reject) => {
      const s = net.createConnection({ host: this.host, port: this.port });
      s.setNoDelay(true);
      const onError = (err: Error) => {
        this.connecting = null;
        reject(new EngineUnavailableError(`engine connect failed: ${err.message}`));
      };
      s.once("error", onError);
      s.once("connect", () => {
        s.off("error", onError);
        this.socket = s;
        this.decoder = new FrameDecoder();
        this.connecting = null;
        s.on("data", (chunk: Buffer) => this.onData(chunk));
        s.on("error", (err) => this.fail(new EngineUnavailableError(`engine connection error: ${err.message}`)));
        s.on("close", () => this.fail(new EngineUnavailableError("engine connection closed")));
        resolve();
      });
    });
    return this.connecting;
  }

  private onData(chunk: Buffer) {
    let frames;
    try {
      frames = this.decoder.push(chunk);
    } catch (err) {
      this.fail(err as Error);
      return;
    }
    for (const f of frames) {
      const p = this.pending;
      this.pending = null;
      if (!p) continue;
      clearTimeout(p.timer);
      p.resolve(f);
    }
  }

  private fail(err: Error) {
    this.socket?.destroy();
    this.socket = null;
    const p = this.pending;
    this.pending = null;
    if (p) {
      clearTimeout(p.timer);
      p.reject(err);
    }
  }

  async call(type: number, payload?: Buffer): Promise<{ type: number; payload: Buffer }> {
    await this.connect();
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        // The response may still arrive later and would be misattributed,
        // so the connection must be discarded.
        this.fail(new EngineUnavailableError(`engine request timed out after ${this.timeoutMs} ms`));
      }, this.timeoutMs);
      this.pending = { resolve, reject, timer };
      this.socket!.write(encodeFrame(type, payload));
    });
  }

  close() {
    this.socket?.end();
    this.socket = null;
  }
}

export interface TcpEngineClientOptions {
  host: string;
  port: number;
  poolSize?: number;
  timeoutMs?: number;
}

export class TcpEngineClient implements EngineClient {
  private readonly idle: Connection[] = [];
  private readonly waiters: Array<(c: Connection) => void> = [];
  private created = 0;
  private readonly poolSize: number;
  private readonly timeoutMs: number;

  constructor(private readonly opts: TcpEngineClientOptions) {
    this.poolSize = opts.poolSize ?? 8;
    this.timeoutMs = opts.timeoutMs ?? 10_000;
  }

  private acquire(): Promise<Connection> {
    const c = this.idle.pop();
    if (c) return Promise.resolve(c);
    if (this.created < this.poolSize) {
      this.created++;
      return Promise.resolve(new Connection(this.opts.host, this.opts.port, this.timeoutMs));
    }
    return new Promise((resolve) => this.waiters.push(resolve));
  }

  private release(c: Connection) {
    const w = this.waiters.shift();
    if (w) w(c);
    else this.idle.push(c);
  }

  private async call(type: number, payload?: Buffer) {
    const conn = await this.acquire();
    try {
      const res = await conn.call(type, payload);
      if (res.type === MsgType.Error) {
        let body: { code?: string; error?: string; position?: number } = {};
        try {
          body = JSON.parse(res.payload.toString("utf8"));
        } catch {
          body = { error: res.payload.toString("utf8") };
        }
        throw new EngineError(body.code ?? "error", body.error ?? "engine error", body.position);
      }
      return res;
    } finally {
      // Broken connections reconnect lazily on next use.
      this.release(conn);
    }
  }

  async ingest(entries: LogEntry[]) {
    const res = await this.call(MsgType.Ingest, encodeIngest(entries));
    return decodeIngestOk(res.payload);
  }

  async search(req: SearchRequest): Promise<SearchResult> {
    const res = await this.call(MsgType.Query, Buffer.from(JSON.stringify(req), "utf8"));
    return JSON.parse(res.payload.toString("utf8")) as SearchResult;
  }

  async stats(): Promise<EngineStats> {
    const res = await this.call(MsgType.Stats);
    return JSON.parse(res.payload.toString("utf8")) as EngineStats;
  }

  async ping() {
    await this.call(MsgType.Ping);
  }

  async close() {
    for (const c of this.idle) c.close();
    this.idle.length = 0;
  }
}
