import { expect, test } from "bun:test";
import { crc32, type LogRecord } from "../src/core/logfmt.ts";
import { LogFileError, RecordSorter, scanLogFile } from "../src/core/logfile.ts";
import { exportRaw, formatSeconds, type RawFormat } from "../src/core/rawexport.ts";

const TESTS = `${import.meta.dir}/../../tests`;
const sampleBytes = new Uint8Array(await Bun.file(`${TESTS}/fixtures/sample_log.jmlog`).arrayBuffer());
const sample = new Blob([sampleBytes]);
const expected = (await Bun.file(`${TESTS}/expected_decode.txt`).text()).split("\n");

async function exportText(format: RawFormat): Promise<string[]> {
  let text = "";
  for await (const part of exportRaw([sample], format, (await scanLogFile(sample)).clockOffsetUs)) text += part;
  return text.trimEnd().split("\n");
}

test("the CRC is CRC-32/MPEG-2", () => {
  expect(crc32(new TextEncoder().encode("123456789"))).toBe(0x0376e6e7);
});

test("raw exports are the same as from tools/jmlog_decode.py", async () => {
  const csvStart = expected.findIndex((line) => line.startsWith("time_s,"));
  const csvEnd = expected.findIndex((line) => line.startsWith("sample.jmlog:"));
  expect(csvStart).toBeGreaterThan(0);
  expect(await exportText("candump")).toEqual(expected.slice(0, csvStart));
  expect(await exportText("csv")).toEqual(expected.slice(csvStart, csvEnd));
});

test("a file scan finds the session, the damaged block and the last clock reading", async () => {
  const info = await scanLogFile(sample);
  expect(info).toMatchObject({ sessionId: 0x1234abcd, blocks: 6, validBlocks: 4, damagedBlocks: 1 });
  expect(info.session).toMatchObject({ firmwareVersion: 1, chunkIndex: 0, panelId: "0029003A3338510536343938" });
  expect(info).toMatchObject({ firstUs: 2_050_000, lastUs: 5_001_000_000 });
  expect(info.clockOffsetUs).toBe(Date.UTC(2026, 11, 16, 14) * 1000 - 5_000_500_000);
});

test("files that are not logs are refused", async () => {
  expect(scanLogFile(new Blob([new Uint8Array(1024)]))).rejects.toThrow(LogFileError);
  expect(scanLogFile(new Blob([]))).rejects.toThrow(LogFileError);
  const newer = sampleBytes.slice();
  newer[4] = 2;
  new DataView(newer.buffer).setUint32(508, crc32(newer.subarray(0, 508)), true);
  expect(scanLogFile(new Blob([newer]))).rejects.toThrow("version 2");
});

test("the sorter orders late records, and puts the session record in its place", () => {
  const dropped = (timeUs: number): LogRecord => ({ kind: "dropped", timeUs, count: 1 });
  const session: LogRecord = { kind: "session", timeUs: 60e6, firmwareVersion: 1, chunkIndex: 0, rtc: null, panelId: "" };
  const times: number[] = [];
  const sorter = new RecordSorter();
  const input = [session, ...Array.from({ length: 20_000 }, (_, i) => dropped((i ^ 3) * 10_000))];
  for (const record of input) times.push(...[...sorter.push(record)].map((r) => r.timeUs));
  times.push(...[...sorter.finish()].map((r) => r.timeUs));
  expect(times.length).toBe(input.length);
  expect(times).toEqual(times.toSorted((a, b) => a - b));
});

test("times are written without rounding errors", () => {
  expect(formatSeconds(1_797_424_601_550_000)).toBe("1797424601.550000");
  expect(formatSeconds(5)).toBe("0.000005");
});
