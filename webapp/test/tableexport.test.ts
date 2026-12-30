import { expect, test } from "bun:test";
import { concatBytes, viewOf } from "../src/core/bytes.ts";
import { dbcBytesToText, parseDbc } from "../src/core/dbc.ts";
import { scanLogFile } from "../src/core/logfile.ts";
import { crc32 } from "../src/core/logfmt.ts";
import { groupLogFiles, type LogSession } from "../src/core/sessions.ts";
import { exportTable, type TableOptions } from "../src/core/tableexport.ts";
import { columnName } from "../src/core/xlsx.ts";
import { ZipWriter } from "../src/core/zip.ts";

const TESTS = `${import.meta.dir}/../../tests`;
const dbc = parseDbc(dbcBytesToText(await Bun.file(`${TESTS}/samples/SZElectron_2027.dbc`).bytes()));

async function openSession(...files: Blob[]): Promise<LogSession> {
  const chunks = await Promise.all(files.map(async (file, i) => ({ name: `part${i}.jmlog`, file, info: await scanLogFile(file) })));
  const sessions = groupLogFiles(chunks);
  expect(sessions.length).toBe(1);
  return sessions[0]!;
}
const car = await openSession(new Blob([await Bun.file(`${TESTS}/fixtures/car_log.jmlog`).arrayBuffer()]));

async function run(session: LogSession, options: TableOptions, maxSheetRows?: number) {
  let bytes = new Uint8Array();
  const result = await exportTable(session, dbc, options, async (part) => void (bytes = concatBytes(bytes, part)), undefined, maxSheetRows);
  return { ...result, bytes };
}
async function csv(session: LogSession, rows: TableOptions["rows"]) {
  const result = await run(session, { format: "csv", rows });
  return { ...result, table: parseCsv(new TextDecoder().decode(result.bytes)) };
}
const parseCsv = (text: string, separator = ",") => text.trimEnd().split(/\r?\n/).map((line) => line.split(separator));

async function unzip(bytes: Uint8Array): Promise<Map<string, string>> {
  const view = viewOf(bytes);
  const end = bytes.length - 22;
  expect(view.getUint32(end, true)).toBe(0x06054b50);
  const files = new Map<string, string>();
  let p = view.getUint32(end + 16, true);
  for (let i = 0; i < view.getUint16(end + 10, true); i++) {
    const [crc, packedSize, size, nameLength] = [view.getUint32(p + 16, true), view.getUint32(p + 20, true), view.getUint32(p + 24, true), view.getUint16(p + 28, true)];
    const name = new TextDecoder().decode(bytes.subarray(p + 46, p + 46 + nameLength));
    const data = view.getUint32(p + 42, true) + 30 + nameLength;
    const stream = new Blob([bytes.slice(data, data + packedSize)]).stream().pipeThrough(new DecompressionStream("deflate-raw"));
    const content = await new Response(stream).bytes();
    expect(content.length).toBe(size);
    expect(Bun.hash.crc32(content)).toBe(crc);
    files.set(name, new TextDecoder().decode(content));
    p += 46 + nameLength;
  }
  return files;
}
/** Rows of cells by column letters, as text. */
const parseSheet = (xml: string) =>
  [...xml.matchAll(/<row r="(\d+)">(.*?)<\/row>/g)].map(([, number, row]) =>
    Object.fromEntries(
      [...row!.matchAll(/<c r="([A-Z]+)(\d+)"[^>]*>.*?<(?:v|t)[^>]*>(.*?)<\/(?:v|t)>/g)].map(([, column, r, value]) => {
        expect(r).toBe(number);
        return [column, value];
      }),
    ),
  );

for (const [name, rows] of [["car_fixed.csv", 20], ["car_frames.csv", "frames"]] as const) {
  test(`${name} is the same as from Python and cantools`, async () => {
    const expected = parseCsv(await Bun.file(`${TESTS}/fixtures/${name}`).text());
    const { table, remarks } = await csv(car, rows);
    expect(remarks[0]).toBe(`${expected.length - 1} rows.`);
    expect(table.length).toBe(expected.length);
    // cantools sorts the signals of a message by position, the app keeps the order of the DBC.
    const columns = expected[0]!.map((column) => table[0]!.indexOf(column));
    expect(columns.toSorted((a, b) => a - b)).toEqual(expected[0]!.map((_, i) => i));
    expect(table.map((row) => columns.map((i) => row[i]))).toEqual(expected);
  });
}

test("the Hungarian CSV has the same content", async () => {
  const { bytes } = await run(car, { format: "csvHungarian", rows: "frames" });
  expect([...bytes.subarray(0, 3)]).toEqual([0xef, 0xbb, 0xbf]);
  const table = parseCsv(new TextDecoder().decode(bytes), ";");
  const { table: standard } = await csv(car, "frames");
  expect(table[0]).toEqual(standard[0]!);
  expect(table.slice(1)).toEqual(standard.slice(1).map((row) => row.map((cell) => cell.replace(".", ","))));
});

test("the xlsx has the same content, split over several sheets", async () => {
  const { table } = await csv(car, "frames");
  const { bytes } = await run(car, { format: "xlsx", rows: "frames" }, 200);
  const files = await unzip(bytes);
  const names = [...files.get("xl/workbook.xml")!.matchAll(/<sheet name="(.*?)"/g)].map((m) => m[1]!);
  const dataSheets = Math.ceil((table.length - 1) / 199);
  expect(names).toEqual(["Data", ...Array.from({ length: dataSheets - 1 }, (_, i) => `Data ${i + 2}`), "Events"]);
  const rows: Record<string, string>[] = [];
  for (let i = 1; i <= dataSheets; i++) {
    const sheet = parseSheet(files.get(`xl/worksheets/sheet${i}.xml`)!);
    expect(Object.values(sheet[0]!)).toEqual(table[0]!);
    rows.push(...sheet.slice(1));
  }
  const day = (text: string) => ((Date.parse(`${text.replace(" ", "T")}Z`) / 86_400_000 + 25_569) * 86_400).toFixed(2);
  const expected = table.slice(1).map((row) => Object.fromEntries(row.flatMap((cell, i) => (cell === "" ? [] : [[columnName(i), i === 1 ? day(cell) : cell]]))));
  expect(rows.map((row): Record<string, string> => ({ ...row, B: (Math.floor(Number(row.B) * 86_400_000 + 0.01) / 1000).toFixed(2) }))).toEqual(expected);

  const events = parseSheet(files.get(`xl/worksheets/sheet${dataSheets + 1}.xml`)!);
  expect(events[1]).toMatchObject({ A: "0", C: "session", D: expect.stringContaining("firmware 1 chunk 0 rtc valid") });
});

test("a sheet that is exactly full is not followed by an empty one", async () => {
  const { rows } = await csv(car, 20);
  const { bytes } = await run(car, { format: "xlsx", rows: 20 }, rows + 1);
  expect((await unzip(bytes)).has("xl/worksheets/sheet3.xml")).toBe(false);
});

test("column names", () => {
  expect([0, 25, 26, 51, 52, 701, 702].map(columnName)).toEqual(["A", "Z", "AA", "AZ", "BA", "ZZ", "AAA"]);
});

/** One part of a session: a session record, and a joulemeter frame with this voltage at each time. */
function makePart(chunkIndex: number, frames: [timeUs: number, millivolts: number, id?: number][]): Blob {
  const file = new Uint8Array(1024);
  const block = (index: number, baseUs: number, records: number[]) => {
    const bytes = file.subarray(index * 512, index * 512 + 512);
    const view = viewOf(bytes);
    view.setUint32(0, 0x474c4d4a, true);
    view.setUint8(4, 1);
    view.setUint16(6, records.length, true);
    view.setUint32(8, 77, true);
    view.setUint32(12, index, true);
    view.setBigUint64(16, BigInt(baseUs), true);
    bytes.set(records, 24);
    view.setUint32(508, crc32(bytes.subarray(0, 508)), true);
  };
  const u32 = (value: number) => [0, 8, 16, 24].map((shift) => (value >>> shift) & 0xff);
  const base = frames[0]![0];
  block(0, base, [2, 34, 0, 0, 0, 0, 1, 0, 0, 0, chunkIndex, ...new Array(25).fill(0)]);
  block(1, base, frames.flatMap(([timeUs, mv, id = 0x350]) => [1, 17, ...u32(timeUs - base), ...u32(id), 8, 0, 0, 0, mv >> 8, mv & 0xff, 0, 0, 0]));
  return new Blob([file]);
}
const voltages = (table: string[][]) => {
  const column = table[0]!.indexOf("x350_JouleMeter_Voltage_[V]");
  return table.slice(1).map((row) => [row[0], row[column]]);
};

test("values are held between parts, but not over a missing one", async () => {
  const session = await openSession(
    makePart(1, [[1_000_000, 48000], [1_250_000, 48100]]),
    makePart(2, [[1_900_000, 48200]]),
    makePart(4, [[9_030_000, 48300], [9_600_000, 48400]]),
  );
  const { table, remarks, rows } = await csv(session, 5);
  expect(voltages(table)).toEqual([
    ["0", "48"], ["0.2", "48"], ["0.4", "48.1"], ["0.6", "48.1"], ["0.8", "48.1"], ["1", "48.2"],
    ["8.2", "48.3"], ["8.4", "48.3"], ["8.6", "48.4"],
  ]);
  expect(rows).toBe(9);
  expect(remarks).toContain("Missing parts of the log: 1, 4.");
  expect(table[1]![1]).toBe(""); // The clock was never set

  const files = await unzip((await run(session, { format: "xlsx", rows: 5 })).bytes);
  const events = parseSheet(files.get("xl/worksheets/sheet2.xml")!);
  expect(events.filter((row) => row.C === "gap").map((row) => [row.A, row.D])).toEqual([
    ["0", "the start of the log is missing"],
    ["8.03", "a part of the log before this is missing"],
  ]);
});

test("frames that the DBC does not have are counted", async () => {
  const session = await openSession(makePart(0, [[0, 48000], [10, 0, 0x7ff], [20, 0, 0x8000_0350], [30, 0, 0x7ff]]));
  const { rows, remarks } = await csv(session, "frames");
  expect(rows).toBe(1);
  expect(remarks).toContain("3 frames were left out because the DBC does not have their IDs: 0x7FF, 0x00000350.");
});

test("an export without any row is still a valid file", async () => {
  const session = await openSession(makePart(0, [[0, 0, 0x7ff]]));
  const files = await unzip((await run(session, { format: "xlsx", rows: "frames" })).bytes);
  expect(parseSheet(files.get("xl/worksheets/sheet1.xml")!).length).toBe(1);
});

test("a full disk ends the export with an error", async () => {
  for (const format of ["csv", "xlsx"] as const) {
    let written = 0;
    const output = async (bytes: Uint8Array) => {
      written += bytes.length;
      if (written > 2000) throw new Error("The disk is full.");
    };
    expect(exportTable(car, dbc, { format, rows: 100 }, output)).rejects.toThrow("The disk is full.");
  }
  // Also when the zip writer is stuck behind a lot of data that nobody reads any more
  const zip = new ZipWriter(async (bytes) => {
    if (bytes.length > 1000) throw new Error("The disk is full.");
  });
  const noise = crypto.getRandomValues(new Uint8Array(65536));
  await zip.start("a");
  expect((async () => { for (let i = 0; i < 100; i++) await zip.write(noise); })()).rejects.toThrow("The disk is full.");
});

test("a zip that gets too large is refused", async () => {
  const zip = new ZipWriter(async () => {}, 100_000);
  await zip.start("a");
  await zip.write(new Uint8Array(65536));
  expect(zip.write(new Uint8Array(65536))).rejects.toThrow("4 GB");
});
