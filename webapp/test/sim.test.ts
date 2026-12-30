/** The app's link code against the real firmware code, running in the simulated panel. */

import { afterAll, beforeAll, expect, test } from "bun:test";
import { SimPanel } from "../dev/sim-panel.ts";
import type { LogRecord } from "../src/core/logfmt.ts";
import { CardState, LogState, MileageState, StreamMask, type Live } from "../src/core/usbproto.ts";
import { PanelClient } from "../src/link/client.ts";
import { downloadFile, type PanelLink } from "../src/link/download.ts";
import { scanLogFile } from "../src/core/logfile.ts";
import type { PanelPort } from "../src/link/port.ts";

let panel: SimPanel;
let onData: (bytes: Uint8Array) => void = () => {};

const port: PanelPort = {
  async open(handler) {
    onData = handler;
    panel.send("O");
  },
  async write(bytes) {
    panel.send("D", bytes);
  },
  async close() {
    onData = () => {};
    panel.send("C");
  },
};

async function until(condition: () => boolean | Promise<boolean>, timeoutMs = 5000): Promise<void> {
  const end = Date.now() + timeoutMs;
  while (!(await condition())) {
    if (Date.now() > end) throw new Error("Timed out");
    await Bun.sleep(50);
  }
}

beforeAll(() => {
  SimPanel.build();
  panel = SimPanel.start(["--volts", "0", "--no-rtc"], (bytes) => onData(bytes));
}, 60_000);
afterAll(() => panel.stop());

test("connect, start logging, stream, set the clock, stop", async () => {
  const live: Live[] = [];
  const records: LogRecord[] = [];
  const client = new PanelClient(port, { onLive: (l) => live.push(l), onCan: (r) => records.push(...r) });
  const hello = await client.connect();
  expect(hello.panelId).toBe("111111112222222233333333");

  await until(async () => (await client.getStatus()).cardState === CardState.ready);
  let status = await client.getStatus();
  expect(status).toMatchObject({ rtcValid: false, carSupply: false, logState: LogState.idle, fileName: "" });
  expect(status.cardFreeBytes).toBeGreaterThan(400e6);

  panel.send("V", "48");
  await until(async () => (await client.getStatus()).fileName !== "");
  await client.setStreams(StreamMask.can | StreamMask.live);
  await until(() => live.length >= 10 && records.length >= 100);
  await client.setStreams(0);
  expect(live.at(-1)!.voltage).toBe(48);
  expect(new Set(records.filter((r) => r.kind === "frame").map((r) => r.id)).has(0x350)).toBe(true);

  await client.setTime({ year: 2027, month: 1, day: 2, hour: 3, minute: 4, second: 5, subsecNum: 0, subsecDen: 1 });
  status = await client.getStatus();
  expect(status).toMatchObject({ rtcValid: true, logState: LogState.car, rtc: { year: 2027, month: 1, day: 2, hour: 3, minute: 4 } });

  await client.stopLogging();
  await until(async () => (await client.getStatus()).fileName === "");
  expect(await client.getStatus()).toMatchObject({ logState: LogState.idle, carSessionBlocked: true });
  const files = await client.listFiles();
  expect(files).toMatchObject([{ name: "log_notime_000001.jmlog", beingWritten: false, session: { chunkIndex: 0 } }]);
  await client.close();
}, 20_000);

test("a DBC file on the panel is saved, read back and replaced", async () => {
  const client = new PanelClient(port);
  await client.connect();
  expect(await client.readDbc()).toBeNull();
  const bytes = await Bun.file(`${import.meta.dir}/../../tests/samples/SZElectron_2027.dbc`).bytes();
  await client.writeDbc("SZElectron_2027.dbc", bytes);
  expect(await client.readDbc()).toEqual({ name: "SZElectron_2027.dbc", bytes });
  const other = Uint8Array.from({ length: 1024 }, (_, i) => 65 + (i % 26));
  await client.writeDbc("other car.dbc", other);
  expect(await client.readDbc()).toEqual({ name: "other car.dbc", bytes: other });
  expect((await client.listFiles()).some(({ name }) => name.endsWith(".dbc"))).toBe(false);
  await client.close();
}, 20_000);

test("download the file being written, and again after the session ended", async () => {
  const client = new PanelClient(port);
  await client.connect();
  const link: PanelLink = { whenReady: async () => client, restart: () => {} };
  const get = async (name: string) => {
    const file = (await client.listFiles()).find((f) => f.name === name)!;
    let data = new Uint8Array(file.size + 1_000_000);
    let size = 0;
    const sink = {
      async write(position: number, part: Uint8Array) {
        data.set(part, position);
        size = Math.max(size, position + part.length);
      },
    };
    const result = await downloadFile(link, file, sink, { signal: new AbortController().signal });
    expect(result).toMatchObject({ incomplete: null, damagedBlocks: 0 });
    return { file, info: await scanLogFile(new Blob([data.subarray(0, size)])) };
  };

  await client.startLogging();
  await until(async () => (await client.getStatus()).fileBlocks > 20);
  const { fileName } = await client.getStatus();
  const during = await get(fileName);
  expect(during.file.beingWritten).toBe(true);
  expect(during.info.validBlocks).toBe(during.info.blocks);
  expect((await client.getStatus()).fileName).toBe(fileName);

  await client.stopLogging();
  await until(async () => (await client.getStatus()).fileName === "");
  const after = await get(fileName);
  expect(after.file.beingWritten).toBe(false);
  expect(after.info.sessionId).toBe(during.info.sessionId);
  expect(after.info.blocks).toBeGreaterThanOrEqual(during.info.blocks);
  await client.close();
}, 20_000);

test("the panel keeps its name, and counts the mileage with its DBC file", async () => {
  const client = new PanelClient(port);
  await client.connect();
  await until(async () => (await client.getStatus()).cardState === CardState.ready);
  expect(await client.getStatus()).toMatchObject({ panelName: "", mileageM: 0, mileageState: MileageState.notMarked });
  await client.setName("Elektron, 1. autó");
  await client.writeDbc("car.dbc", await Bun.file(`${import.meta.dir}/../../tests/samples/SZElectron_2027.dbc`).bytes());
  await client.setMileage(1_234_000);
  panel.send("V", "48");
  await until(async () => (await client.getStatus()).mileageM >= 1_234_005);
  expect(await client.getStatus()).toMatchObject({ panelName: "Elektron, 1. autó", mileageState: MileageState.ready });
  await expect(client.setName("ő".repeat(16))).rejects.toThrow("too long");
  await client.close();
}, 20_000);
