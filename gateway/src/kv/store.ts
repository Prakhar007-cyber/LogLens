import { Redis } from "ioredis";

/**
 * The two Redis operations the gateway needs, behind an interface so tests
 * run without a Redis server.
 */
export interface KvStore {
  /** Atomically increments `key` and makes sure it expires after ttlMs. */
  incrWithTtl(key: string, ttlMs: number): Promise<number>;
  /** SET key value NX PX ttl: returns true if this caller acquired it. */
  setIfAbsent(key: string, value: string, ttlMs: number): Promise<boolean>;
  ping(): Promise<void>;
  close(): Promise<void>;
}

export class RedisKv implements KvStore {
  private readonly redis: Redis;

  constructor(url: string) {
    this.redis = new Redis(url, { maxRetriesPerRequest: 2, enableOfflineQueue: false, lazyConnect: false });
    // Errors surface on the calls; avoid unhandled 'error' event crashes.
    this.redis.on("error", () => {});
  }

  async incrWithTtl(key: string, ttlMs: number): Promise<number> {
    const res = await this.redis.multi().incr(key).pexpire(key, ttlMs, "NX").exec();
    const incr = res?.[0];
    if (!incr || incr[0]) throw incr?.[0] ?? new Error("redis MULTI failed");
    return Number(incr[1]);
  }

  async setIfAbsent(key: string, value: string, ttlMs: number): Promise<boolean> {
    return (await this.redis.set(key, value, "PX", ttlMs, "NX")) === "OK";
  }

  async ping() {
    await this.redis.ping();
  }

  async close() {
    this.redis.disconnect();
  }
}

/** In-process implementation for tests and single-node development. */
export class MemoryKv implements KvStore {
  private readonly data = new Map<string, { value: string; expires: number }>();

  constructor(private readonly now: () => number = Date.now) {}

  private live(key: string) {
    const e = this.data.get(key);
    if (e && e.expires <= this.now()) {
      this.data.delete(key);
      return undefined;
    }
    return e;
  }

  async incrWithTtl(key: string, ttlMs: number) {
    const e = this.live(key);
    const n = (e ? Number(e.value) : 0) + 1;
    this.data.set(key, { value: String(n), expires: e?.expires ?? this.now() + ttlMs });
    return n;
  }

  async setIfAbsent(key: string, value: string, ttlMs: number) {
    if (this.live(key)) return false;
    this.data.set(key, { value, expires: this.now() + ttlMs });
    return true;
  }

  async ping() {}
  async close() {}
}
