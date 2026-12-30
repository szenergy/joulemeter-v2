import { expect, test } from "bun:test";
import { clockErrorSeconds, localDateTime } from "../src/core/clock.ts";
import type { LogFileInfo } from "../src/core/logfile.ts";
import { groupLogFiles, groupPanelFiles, missingChunks, recordingStart } from "../src/core/sessions.ts";
import type { FileEntry } from "../src/core/usbproto.ts";

const entry = (name: string, id: number | null, chunkIndex = 0, beingWritten = false): FileEntry => ({
  name, size: 1000, fatDate: 0, fatTime: 0, beingWritten, session: id === null ? null : { id, chunkIndex },
});

test("panel files are grouped by session, newest first", () => {
  const sessions = groupPanelFiles([
    entry("log_20261228_120000.jmlog", 7, 2),
    entry("log_20261227_080000.jmlog", 5),
    entry("log_notime_000003.jmlog", 7, 0),
    entry("log_notime_000009.jmlog", 9, 0),
    entry("log_notime_000010.jmlog", null),
    entry("log_20261226_080000.jmlog", 4, 0, true),
  ]);
  expect(sessions.map((s) => s.files.map((f) => f.name))).toEqual([
    ["log_20261226_080000.jmlog"],
    ["log_notime_000003.jmlog", "log_20261228_120000.jmlog"],
    ["log_20261227_080000.jmlog"],
    ["log_notime_000010.jmlog"],
    ["log_notime_000009.jmlog"],
  ]);
  expect(sessions[1]).toMatchObject({ date: "2026-12-28 12:00:00", missing: [1], size: 2000 });
});

test("missing chunks", () => {
  expect(missingChunks([])).toEqual([]);
  expect(missingChunks([0, 1])).toEqual([]);
  expect(missingChunks([4, 2])).toEqual([0, 1, 3]);
});

test("opened files: the best copy of each chunk, and the last clock reading of the session", () => {
  const chunk = (name: string, chunkIndex: number, validBlocks: number, clockOffsetUs: number | null) => ({
    name,
    file: new Blob(),
    info: { sessionId: 1, session: { chunkIndex, panelId: "P" }, validBlocks, damagedBlocks: 1, clockOffsetUs, firstUs: chunkIndex * 10, lastUs: chunkIndex * 10 + 9 } as LogFileInfo,
  });
  const [session, ...rest] = groupLogFiles([chunk("b", 1, 50, null), chunk("a-partial", 0, 10, 5), chunk("a", 0, 100, 6)]);
  expect(rest).toEqual([]);
  expect(session!.chunks.map((c) => c.name)).toEqual(["a", "b"]);
  expect(session).toMatchObject({ clockOffsetUs: 6, damagedBlocks: 2, firstUs: 0, lastUs: 19, missing: [] });
});

test("the clock error does not depend on the time zone", () => {
  const pc = new Date(2027, 6, 1, 12, 0, 0, 500);
  expect(clockErrorSeconds(localDateTime(pc), pc)).toBe(0);
  expect(clockErrorSeconds({ year: 2027, month: 7, day: 1, hour: 12, minute: 0, second: 3, subsecNum: 128, subsecDen: 256 }, pc)).toBe(3);
});

test("a recording starts with its first file, not with the current one", () => {
  const files = [
    entry("log_20261228_120000.jmlog", 7, 0),
    entry("log_20261228_133000.jmlog", 7, 1),
    entry("log_20261228_150000.jmlog", 7, 2),
    entry("log_notime_000001.jmlog", 8, 0),
    entry("log_20261229_100000.jmlog", 8, 1),
    entry("log_20261229_200000.jmlog", 9, 4),
    entry("log_20261230_080000.jmlog", null),
  ];
  expect(recordingStart(files, "log_20261228_150000.jmlog")).toBe("2026-12-28 12:00:00");
  expect(recordingStart(files, "log_20261228_120000.jmlog")).toBe("2026-12-28 12:00:00");
  for (const unknown of ["log_20261229_100000.jmlog", "log_20261229_200000.jmlog", "log_20261230_080000.jmlog", "gone.jmlog"]) expect(recordingStart(files, unknown)).toBeNull();
});
