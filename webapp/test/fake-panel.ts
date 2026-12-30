/** A panel in TypeScript that can misbehave in ways the simulated panel cannot. */

import { concatBytes, viewOf } from "../src/core/bytes.ts";
import { BLOCK_SIZE, crc32 } from "../src/core/logfmt.ts";
import { HELLO_MAGIC, MessageType, PacketParser, REPLY, ReadResult, encodePacket, type Packet } from "../src/core/usbproto.ts";
import type { PanelPort } from "../src/link/port.ts";

export function makeLogFile(blocks: number, sessionId = 0xabcd): Uint8Array {
  const file = new Uint8Array(blocks * BLOCK_SIZE);
  for (let i = 0; i < blocks; i++) {
    const block = file.subarray(i * BLOCK_SIZE, (i + 1) * BLOCK_SIZE);
    const view = viewOf(block);
    view.setUint32(0, 0x474c4d4a, true);
    view.setUint8(4, 1);
    view.setUint32(8, sessionId, true);
    view.setUint32(12, i, true);
    view.setUint32(508, crc32(block.subarray(0, 508)), true);
  }
  return file;
}

export class FakePanel implements PanelPort {
  file = makeLogFile(100);
  fileName = "log_20261229_100000.jmlog";
  panelId = 1;
  versionMajor = 1;
  fileBlocks = 0;
  /** The received bytes come in pieces of this size. */
  splitSize = 64;
  silent = false;
  /** Requests that get no answer, as [type, times]. */
  ignore = new Map<number, number>();
  streamsLive = true;
  streamMask = 0;
  /** Block index → how many times it is sent damaged. */
  damaged = new Map<number, number>();
  /** Block index → what happens once instead of sending it. */
  events = new Map<number, "lose" | "hang" | "ioError" | "deleted">();
  oldBytes: Uint8Array = new Uint8Array();

  opens = 0;
  requests: number[] = [];
  reads: [first: number, count: number][] = [];
  private onData: ((bytes: Uint8Array) => void) | null = null;
  private onLost: ((reason: string) => void) | null = null;
  private parser = new PacketParser();
  private reading: { id: number; cancelled: boolean } | null = null;
  private timer: ReturnType<typeof setInterval> | undefined;

  async open(onData: (bytes: Uint8Array) => void, onLost: (reason: string) => void): Promise<void> {
    this.opens++;
    this.onData = onData;
    this.onLost = onLost;
    this.parser = new PacketParser();
    this.reading = null;
    if (this.oldBytes.length > 0) this.sendBytes(this.oldBytes);
  }
  async close(): Promise<void> {
    clearInterval(this.timer);
    this.onData = this.onLost = null;
  }
  lose(): void {
    const { onLost } = this;
    void this.close();
    onLost?.("The device has been lost.");
  }
  /** As after a laptop's sleep: the port stays open, but the panel has forgotten the streams and downloads. */
  forget(): void {
    clearInterval(this.timer);
    this.reading = null;
  }

  async write(bytes: Uint8Array): Promise<void> {
    if (!this.onData) throw new Error("The port is not open.");
    for (const packet of this.parser.feed(bytes)) queueMicrotask(() => this.handle(packet));
  }

  private sendBytes(bytes: Uint8Array): void {
    for (let pos = 0; pos < bytes.length; pos += this.splitSize) this.onData?.(bytes.slice(pos, pos + this.splitSize));
  }
  send(type: number, id: number, payload?: Uint8Array): void {
    this.sendBytes(encodePacket(type, id, payload));
  }

  private handle({ type, requestId: id, payload }: Packet): void {
    this.requests.push(type);
    const ignored = this.ignore.get(type) ?? 0;
    if (ignored > 0) this.ignore.set(type, ignored - 1);
    if (this.silent || ignored > 0) return;
    const reply = (data?: Uint8Array) => this.send(type | REPLY, id, data);
    switch (type) {
      case MessageType.hello: {
        const data = new Uint8Array(22);
        const view = viewOf(data);
        view.setUint32(0, HELLO_MAGIC, true);
        view.setUint8(4, this.versionMajor);
        view.setUint32(10, this.panelId, true);
        return reply(data);
      }
      case MessageType.getStatus: {
        const data = new Uint8Array(117);
        const view = viewOf(data);
        data[22] = 1;
        data.set(new TextEncoder().encode(this.fileName), 23);
        view.setUint32(55, this.fileBlocks, true);
        return reply(data);
      }
      case MessageType.stream:
        this.streamMask = payload[0]!;
        clearInterval(this.timer);
        if (payload[0]! & 2) this.timer = setInterval(() => this.streamsLive && this.send(MessageType.live, 0, new Uint8Array(24)), 5);
        return reply();
      case MessageType.cancel:
        if (this.reading?.id === payload[0]) this.reading!.cancelled = true;
        return reply();
      case MessageType.readFile: {
        if (this.reading) return this.send(MessageType.error, id, Uint8Array.of(4, type));
        const view = viewOf(payload);
        const first = view.getUint32(1 + payload[0]!, true);
        const count = view.getUint32(5 + payload[0]!, true);
        this.reads.push([first, count]);
        this.reading = { id, cancelled: false };
        void this.sendFile(this.reading, first, Math.min(first + count, this.file.length / BLOCK_SIZE));
        return;
      }
      default:
        return reply();
    }
  }

  private async sendFile(reading: { id: number; cancelled: boolean }, first: number, end: number): Promise<void> {
    let sent = 0;
    const finish = (result: number) => {
      this.reading = null;
      const data = new Uint8Array(5);
      data[0] = result;
      viewOf(data).setUint32(1, sent, true);
      this.send(MessageType.readFile | REPLY, reading.id, data);
    };
    for (let block = first; block < end; ) {
      await Bun.sleep(0);
      if (this.reading !== reading) return;
      if (reading.cancelled) return finish(ReadResult.cancelled);
      let count = Math.min(8, end - block);
      for (let i = 0; i < count; i++) if (this.events.has(block + i)) count = i;
      if (count === 0) {
        const event = this.events.get(block);
        this.events.delete(block);
        if (event === "lose") return this.lose();
        if (event === "hang") return;
        return finish(event === "ioError" ? ReadResult.ioError : ReadResult.fileDeleted);
      }
      const data = this.file.slice(block * BLOCK_SIZE, (block + count) * BLOCK_SIZE);
      for (let i = 0; i < count; i++) {
        const times = this.damaged.get(block + i) ?? 0;
        if (times > 0) data[i * BLOCK_SIZE + 100]! ^= 1;
        this.damaged.set(block + i, times - 1);
      }
      const index = new Uint8Array(4);
      viewOf(index).setUint32(0, block, true);
      this.send(MessageType.readFile | REPLY, reading.id, concatBytes(index, data));
      block += count;
      sent += count;
    }
    finish(ReadResult.complete);
  }
}
