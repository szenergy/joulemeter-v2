import { expect, test } from "bun:test";
import { LiveTable } from "../src/core/live.ts";
import type { LogRecord } from "../src/core/logfmt.ts";

const frame = (id: number, timeUs: number, byte = 0): LogRecord => ({ kind: "frame", id, timeUs, data: Uint8Array.of(byte) });

test("one row per ID, with the last data and the rate", () => {
  const table = new LiveTable();
  for (let i = 0; i < 100; i++) table.add([frame(0x8000_0123, i * 50_000), frame(0x350, i * 50_000 + 7, i)]);
  table.add([{ kind: "dropped", timeUs: 5e6, count: 3 }, { kind: "dropped", timeUs: 5e6, count: 4 }, frame(0x10, 5e6)]);
  const { rows, lostFrames } = table.snapshot();
  expect(lostFrames).toBe(7);
  expect(rows.map((r) => r.id)).toEqual([0x10, 0x350, 0x8000_0123]);
  expect(rows[1]).toEqual({ id: 0x350, count: 100, data: Uint8Array.of(99), framesPerSecond: 20 });
  expect(rows[0]!.framesPerSecond).toBeNull();
});

test("the rate goes away when a message stops", () => {
  const table = new LiveTable();
  for (let i = 0; i < 20; i++) table.add([frame(1, i * 50_000)]);
  table.advance(2e6);
  expect(table.snapshot().rows[0]!.framesPerSecond).toBe(20);
  table.advance(5e6);
  expect(table.snapshot().rows[0]).toMatchObject({ count: 20, framesPerSecond: null });
});
