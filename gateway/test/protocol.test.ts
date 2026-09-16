import { describe, expect, it } from "vitest";

import { FrameDecoder, MsgType, decodeIngestOk, encodeFrame, encodeIngest } from "../src/engine/protocol.js";

describe("engine protocol", () => {
  it("frames have a little-endian length that includes the type byte", () => {
    const f = encodeFrame(MsgType.Query, Buffer.from("{}"));
    expect(f.readUInt32LE(0)).toBe(3);
    expect(f.readUInt8(4)).toBe(MsgType.Query);
    expect(f.subarray(5).toString()).toBe("{}");
  });

  it("decoder reassembles frames split at arbitrary byte boundaries", () => {
    const stream = Buffer.concat([
      encodeFrame(MsgType.Pong),
      encodeFrame(MsgType.QueryOk, Buffer.from('{"total":1}')),
      encodeFrame(MsgType.StatsOk, Buffer.alloc(1000, 0x61)),
    ]);
    for (const chunk of [1, 2, 3, 7, 64, stream.length]) {
      const d = new FrameDecoder();
      const out: Array<{ type: number; payload: Buffer }> = [];
      for (let i = 0; i < stream.length; i += chunk) out.push(...d.push(stream.subarray(i, i + chunk)));
      expect(out.map((f) => f.type)).toEqual([MsgType.Pong, MsgType.QueryOk, MsgType.StatsOk]);
      expect(out[1]!.payload.toString()).toBe('{"total":1}');
      expect(out[2]!.payload.length).toBe(1000);
    }
  });

  it("decoder rejects absurd frame lengths", () => {
    const bad = Buffer.alloc(5);
    bad.writeUInt32LE(0xffffffff, 0);
    expect(() => new FrameDecoder().push(bad)).toThrow(/invalid frame length/);
  });

  it("encodes ingest batches in the engine's binary layout", () => {
    const buf = encodeIngest([{ timestamp: 1234, level: "error", project: "p", service: "api", message: "héllo" }]);
    expect(buf.readUInt32LE(0)).toBe(1); // count
    expect(buf.readBigInt64LE(4)).toBe(1234n); // ts
    expect(buf.readUInt8(12)).toBe(4); // level index of "error"
    expect(buf.readUInt16LE(13)).toBe(1); // project len
    expect(buf.subarray(15, 16).toString()).toBe("p");
    expect(buf.readUInt16LE(16)).toBe(3);
    expect(buf.readUInt32LE(21)).toBe(6); // UTF-8 byte length, not JS string length
    expect(buf.subarray(25).toString("utf8")).toBe("héllo");
  });

  it("decodes INGEST_OK", () => {
    const p = Buffer.alloc(12);
    p.writeBigUInt64LE(42n, 0);
    p.writeUInt32LE(7, 8);
    expect(decodeIngestOk(p)).toEqual({ firstId: 42, count: 7 });
  });
});
