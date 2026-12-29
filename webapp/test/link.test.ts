import { afterEach, expect, test } from "bun:test";
import { BLOCK_SIZE } from "../src/core/logfmt.ts";
import { MessageType, StreamMask, type FileEntry } from "../src/core/usbproto.ts";
import { PanelConnection, type ConnectionState } from "../src/link/connection.ts";
import { downloadFile, type DownloadOptions, type FileSink } from "../src/link/download.ts";
import type { PanelPort } from "../src/link/port.ts";
import { FakePanel, makeLogFile } from "./fake-panel.ts";

const TIMINGS = { requestTimeoutMs: 60, helloTimeoutMs: 200, helloRepeatMs: 40, statusIntervalMs: 15, retryMs: 20, liveSilenceMs: 60, recordingStallMs: 80 };

let connection: PanelConnection;
afterEach(() => connection.disconnect());

function open(...ports: PanelPort[]): ConnectionState[] {
  connection = new PanelConnection(TIMINGS);
  const states: ConnectionState[] = [];
  connection.store.subscribe(() => {
    const { state } = connection.store.get();
    if (states.at(-1) !== state) states.push(state);
  });
  connection.connect({ ports: async () => ports });
  return states;
}

async function until(condition: () => unknown, timeoutMs = 2000): Promise<void> {
  const end = Date.now() + timeoutMs;
  while (!condition()) {
    if (Date.now() > end) throw new Error(`Timed out: ${condition}`);
    await Bun.sleep(5);
  }
}
const snapshot = () => connection.store.get();

class MemorySink implements FileSink {
  data = new Uint8Array();
  failAt = Infinity;
  async write(position: number, data: Uint8Array): Promise<void> {
    if (position + data.length > this.failAt) throw new Error("The disk is full.");
    const next = new Uint8Array(Math.max(this.data.length, position + data.length));
    next.set(this.data);
    next.set(data, position);
    this.data = next;
  }
}

function download(panel: FakePanel, sink: FileSink, options: Partial<DownloadOptions & FileEntry> = {}) {
  const file: FileEntry = { name: panel.fileName, size: panel.file.length, fatDate: 0, fatTime: 0, beingWritten: false, session: null, ...options };
  return downloadFile(connection, file, sink, { signal: new AbortController().signal, retryDelayMs: 10, ...options });
}

test("connects through old bytes and a slow start", async () => {
  const panel = new FakePanel();
  panel.oldBytes = new Uint8Array(3000).fill(0x4a);
  panel.ignore.set(MessageType.hello, 2);
  open(panel);
  await until(() => snapshot().status && snapshot().live);
  expect(snapshot().state).toBe("ready");
  expect(panel.opens).toBe(1);
});

test("the first connection reports why it failed", async () => {
  const panel = new FakePanel();
  panel.silent = true;
  expect(open(panel)).toEqual(["connecting"]);
  await until(() => snapshot().state === "closed");
  expect(snapshot().message).toBe("The panel does not answer.");

  const newer = new FakePanel();
  newer.versionMajor = 2;
  open(newer);
  await until(() => snapshot().state === "closed");
  expect(snapshot().message).toContain("This app is too old");
});

test("a lost connection is opened again, but only to the same panel", async () => {
  const panel = new FakePanel();
  const other = new FakePanel();
  other.panelId = 2;
  const ports: PanelPort[] = [panel];
  const states = open();
  connection.disconnect();
  connection.connect({ ports: async () => ports });
  await until(() => snapshot().state === "ready");
  ports[0] = other;
  panel.lose();
  await until(() => other.opens >= 2);
  expect(snapshot().state).toBe("lost");
  ports.push(panel);
  await until(() => snapshot().state === "ready" && snapshot().live);
  expect(states.slice(-3)).toEqual(["ready", "lost", "ready"]);
  expect(snapshot().hello!.panelId).toStartWith("00000001");
});

test("a panel that stops answering is connected again", async () => {
  const panel = new FakePanel();
  const states = open(panel);
  await until(() => snapshot().status);
  panel.silent = true;
  await until(() => snapshot().state === "notAnswering");
  panel.silent = false;
  await until(() => snapshot().state === "ready");
  expect(states).toEqual(["connecting", "ready", "notAnswering", "ready"]);
});

test("live values are switched on again after a sleep", async () => {
  const panel = new FakePanel();
  open(panel);
  await until(() => snapshot().live);
  panel.forget();
  const before = panel.requests.filter((type) => type === MessageType.stream).length;
  await until(() => panel.requests.filter((type) => type === MessageType.stream).length > before);
  expect(panel.opens).toBe(1);
});

test("CAN frames are only streamed while somebody listens, also after a reconnect", async () => {
  const panel = new FakePanel();
  open(panel);
  await until(() => snapshot().live);
  expect(panel.streamMask).toBe(StreamMask.live);
  const stop1 = connection.listenToCan(() => {});
  const stop2 = connection.listenToCan(() => {});
  await until(() => panel.streamMask === (StreamMask.live | StreamMask.can));
  stop1();
  panel.streamMask = 0;
  panel.lose();
  await until(() => panel.streamMask === (StreamMask.live | StreamMask.can));
  stop2();
  await until(() => panel.streamMask === StreamMask.live);
});

test("recording is only reported while the file grows", async () => {
  const panel = new FakePanel();
  open(panel);
  const growing = setInterval(() => panel.fileBlocks++, 20);
  await until(() => snapshot().recording);
  await Bun.sleep(150);
  expect(snapshot().recording).toBe(true);
  clearInterval(growing);
  await until(() => !snapshot().recording);
});

test("disconnecting stops everything", async () => {
  const panel = new FakePanel();
  open(panel);
  await until(() => snapshot().state === "ready");
  connection.disconnect();
  const { opens } = panel;
  await Bun.sleep(100);
  expect(panel.opens).toBe(opens);
  expect(snapshot().state).toBe("closed");
  expect(connection.whenReady()).rejects.toThrow("not connected");
});

test("connecting again right after disconnecting waits until the port is closed", async () => {
  const panel = new FakePanel();
  let isOpen = false;
  const slow: PanelPort = {
    async open(...handlers) {
      if (isOpen) throw new Error("The port is already open.");
      isOpen = true;
      await panel.open(...handlers);
    },
    write: (bytes) => panel.write(bytes),
    async close() {
      await panel.close();
      await Bun.sleep(30);
      isOpen = false;
    },
  };
  open(slow);
  await until(() => snapshot().state === "ready");
  connection.disconnect();
  connection.connect({ ports: async () => [slow] });
  await until(() => snapshot().state === "ready");

  // Also while it is still waiting for HELLO
  connection.disconnect();
  panel.silent = true;
  connection.connect({ ports: async () => [slow] });
  await Bun.sleep(60);
  connection.disconnect();
  panel.silent = false;
  connection.connect({ ports: async () => [slow] });
  await until(() => snapshot().state === "ready");
});

test("a download is complete and unchanged", async () => {
  const panel = new FakePanel();
  panel.file = makeLogFile(3001);
  panel.splitSize = 1000;
  open(panel);
  const sink = new MemorySink();
  let last = 0;
  expect(await download(panel, sink, { onProgress: ({ blocks }) => (last = blocks) })).toEqual({ incomplete: null, blocks: 3001, damagedBlocks: 0 });
  expect(last).toBe(3001);
  expect(Bun.hash(sink.data)).toBe(Bun.hash(panel.file));
});

test("a download goes on after a lost connection, a sleep and a card error", async () => {
  const panel = new FakePanel();
  panel.events = new Map([[17, "lose"], [40, "hang"], [66, "ioError"]]);
  open(panel);
  const sink = new MemorySink();
  expect(await download(panel, sink)).toEqual({ incomplete: null, blocks: 100, damagedBlocks: 0 });
  expect(Bun.hash(sink.data)).toBe(Bun.hash(panel.file));
  expect(panel.reads.map(([first]) => first)).toEqual([0, 17, 40, 66]);
});

test("damaged blocks are requested again, then reported", async () => {
  const panel = new FakePanel();
  panel.damaged = new Map([[5, 1], [6, 2], [50, 3], [99, 1]]);
  open(panel);
  const sink = new MemorySink();
  expect(await download(panel, sink)).toEqual({ incomplete: null, blocks: 100, damagedBlocks: 1 });
  expect(panel.reads).toEqual([[0, 100], [5, 2], [50, 1], [99, 1], [6, 1], [50, 1]]);
  expect(sink.data.length).toBe(panel.file.length);
  const bad = [...sink.data].flatMap((byte, i) => (byte === panel.file[i] ? [] : [Math.floor(i / BLOCK_SIZE)]));
  expect(bad).toEqual([50]);
});

test("the unused end of a file is not taken for damage", async () => {
  const panel = new FakePanel();
  panel.file.set(makeLogFile(100, 0x9999).subarray(20 * BLOCK_SIZE), 20 * BLOCK_SIZE);
  open(panel);
  expect(await download(panel, new MemorySink())).toEqual({ incomplete: null, blocks: 100, damagedBlocks: 0 });
  expect(panel.reads.length).toBe(1);
});

test("a cancelled download keeps what was received", async () => {
  const panel = new FakePanel();
  open(panel);
  const cancel = new AbortController();
  const sink = new MemorySink();
  const result = await download(panel, sink, { signal: cancel.signal, onProgress: ({ blocks }) => blocks >= 24 && cancel.abort() });
  expect(result.incomplete).toBe("Cancelled.");
  expect(result.blocks).toBeLessThan(60);
  expect(sink.data).toEqual(panel.file.slice(0, result.blocks * BLOCK_SIZE));
  // The panel is free for the next one.
  expect((await download(panel, new MemorySink())).incomplete).toBeNull();
});

test("a deleted file, a dead card and a disconnect end the download", async () => {
  const panel = new FakePanel();
  panel.events.set(24, "deleted");
  open(panel);
  expect(await download(panel, new MemorySink())).toMatchObject({ incomplete: expect.stringContaining("deleted the file"), blocks: 24 });

  panel.events = new Map(Array.from({ length: 100 }, (_, i) => [i, "ioError"] as const));
  const dead = new FakePanel();
  Object.defineProperty(dead.events, "delete", { value: () => false });
  dead.events.set(8, "ioError");
  connection.disconnect();
  open(dead);
  expect(await download(dead, new MemorySink())).toMatchObject({ incomplete: expect.stringContaining("SD card"), blocks: 8 });

  const gone = new FakePanel();
  gone.events.set(16, "hang");
  connection.disconnect();
  open(gone);
  const running = download(gone, new MemorySink());
  await until(() => gone.reads.length === 1);
  await Bun.sleep(20);
  connection.disconnect();
  expect(await running).toMatchObject({ incomplete: "The panel is not connected.", blocks: 16 });
});

test("a full disk is an error, and stops the panel", async () => {
  const panel = new FakePanel();
  panel.file = makeLogFile(3000);
  open(panel);
  const sink = new MemorySink();
  sink.failAt = 600 * BLOCK_SIZE;
  expect(download(panel, sink)).rejects.toThrow("The disk is full.");
  await until(() => panel.requests.includes(MessageType.cancel));
});
