// Mirror of engine/include/loglens/protocol.h. Frames are
//   u32 length (LE, = 1 + payload) | u8 type | payload
// INGEST is binary; QUERY/STATS are JSON.

export const MsgType = {
  Ingest: 0x01,
  Query: 0x02,
  Stats: 0x03,
  Ping: 0x04,
  IngestOk: 0x81,
  QueryOk: 0x82,
  StatsOk: 0x83,
  Pong: 0x84,
  Error: 0xff,
} as const;
export type MsgTypeValue = (typeof MsgType)[keyof typeof MsgType];

export const MAX_FRAME_BYTES = 32 * 1024 * 1024;

export const LEVELS = ["trace", "debug", "info", "warn", "error", "fatal"] as const;
export type Level = (typeof LEVELS)[number];

export interface LogEntry {
  timestamp: number; // epoch ms; 0 = let the engine stamp it
  level: Level;
  project: string;
  service: string;
  message: string;
}

export function encodeFrame(type: number, payload: Buffer = Buffer.alloc(0)): Buffer {
  const header = Buffer.alloc(5);
  header.writeUInt32LE(payload.length + 1, 0);
  header.writeUInt8(type, 4);
  return Buffer.concat([header, payload]);
}

export function encodeIngest(entries: readonly LogEntry[]): Buffer {
  const parts: Buffer[] = [];
  const count = Buffer.alloc(4);
  count.writeUInt32LE(entries.length, 0);
  parts.push(count);
  for (const e of entries) {
    const project = Buffer.from(e.project, "utf8");
    const service = Buffer.from(e.service, "utf8");
    const message = Buffer.from(e.message, "utf8");
    const head = Buffer.alloc(8 + 1 + 2);
    head.writeBigInt64LE(BigInt(Math.trunc(e.timestamp)), 0);
    head.writeUInt8(LEVELS.indexOf(e.level), 8);
    head.writeUInt16LE(project.length, 9);
    const svcLen = Buffer.alloc(2);
    svcLen.writeUInt16LE(service.length, 0);
    const msgLen = Buffer.alloc(4);
    msgLen.writeUInt32LE(message.length, 0);
    parts.push(head, project, svcLen, service, msgLen, message);
  }
  return Buffer.concat(parts);
}

export function decodeIngestOk(payload: Buffer): { firstId: number; count: number } {
  if (payload.length !== 12) throw new Error("bad INGEST_OK payload");
  return { firstId: Number(payload.readBigUInt64LE(0)), count: payload.readUInt32LE(8) };
}

/** Incrementally splits a byte stream into frames. */
export class FrameDecoder {
  private buf: Buffer = Buffer.alloc(0);

  push(chunk: Buffer): Array<{ type: number; payload: Buffer }> {
    this.buf = this.buf.length === 0 ? chunk : Buffer.concat([this.buf, chunk]);
    const frames: Array<{ type: number; payload: Buffer }> = [];
    while (this.buf.length >= 5) {
      const len = this.buf.readUInt32LE(0);
      if (len === 0 || len > MAX_FRAME_BYTES) throw new Error(`invalid frame length ${len}`);
      if (this.buf.length < 4 + len) break;
      frames.push({ type: this.buf.readUInt8(4), payload: this.buf.subarray(5, 4 + len) });
      this.buf = this.buf.subarray(4 + len);
    }
    return frames;
  }
}
