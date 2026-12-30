/** Requests and replies over an open port. */

import type { LogRecord } from "../core/logfmt.ts";
import {
  DBC_BLOCK_SIZE, ErrorCode, HELLO_MAGIC, MessageType, PacketParser, ProtocolError, REPLY, VERSION_MAJOR, bytePayload, dbcReadPayload, dbcWritePayload, dbcWriteStartPayload, encodePacket, listFilesPayload, parseCanBatch,
  parseDbcInfo, parseError, parseFileList, parseHello, parseLive, parseReadMessage, parseStatus, readFilePayload, setMileagePayload, setNamePayload, setTimePayload, type FileEntry, type Hello, type Live, type Packet, type ReadMessage, type Status,
} from "../core/usbproto.ts";
import type { DateTime } from "../core/logfmt.ts";
import type { PanelPort } from "./port.ts";

export interface LinkTimings {
  /** Also the longest wait for the next data packet of a download. */
  requestTimeoutMs: number;
  /** The panel can be busy with the card for a few seconds after power-up. */
  helloTimeoutMs: number;
  helloRepeatMs: number;
}
export const DEFAULT_TIMINGS: LinkTimings = { requestTimeoutMs: 5000, helloTimeoutMs: 10_000, helloRepeatMs: 1000 };

const ERROR_TEXT: Record<number, string> = {
  [ErrorCode.unknownType]: "The panel's firmware does not know this request.",
  [ErrorCode.framing]: "The panel received a damaged packet.",
  [ErrorCode.badRequest]: "The panel refused the request.",
  [ErrorCode.busy]: "The panel is busy.",
  [ErrorCode.noCard]: "The panel has no readable SD card.",
  [ErrorCode.notFound]: "The file is not on the card any more.",
  [ErrorCode.io]: "The panel could not read the SD card.",
  [ErrorCode.rtc]: "The panel could not set its clock.",
  [ErrorCode.fragmented]: "The file is not in one piece on the card. Use a card reader.",
  [ErrorCode.noSpace]: "There is not enough room on the SD card.",
  [ErrorCode.tooLarge]: "The file is too large.",
};

export class PanelError extends Error {
  constructor(readonly code: number) {
    super(ERROR_TEXT[code] ?? `The panel reported error ${code}.`);
  }
}
export class TimeoutError extends Error {
  constructor() {
    super("The panel does not answer.");
  }
}
export class NotAPanelError extends Error {}
export class ConnectionLostError extends Error {}

export interface StreamHandlers {
  onLive?: (live: Live) => void;
  onCan?: (records: LogRecord[]) => void;
  onLost?: (reason: string) => void;
}

export type ReadData = Extract<ReadMessage, { kind: "data" }>;
export type ReadEnd = Extract<ReadMessage, { kind: "end" }>;

interface Waiting {
  type: number;
  /** Returns true when the request is finished. */
  receive: (packet: Packet) => boolean;
  reject: (error: Error) => void;
  timer: ReturnType<typeof setTimeout>;
  timeoutMs: number;
}

export class PanelClient {
  private readonly parser = new PacketParser();
  private readonly waiting = new Map<number, Waiting>();
  private lastId = 0;

  constructor(
    private readonly port: PanelPort,
    private readonly handlers: StreamHandlers = {},
    private readonly timings: LinkTimings = DEFAULT_TIMINGS,
  ) {}

  /** Opens the port and checks that a panel with the right protocol version answers. */
  async connect(): Promise<Hello> {
    await this.port.open(
      (bytes) => this.receive(bytes),
      (reason) => {
        this.failAll(new ConnectionLostError(reason));
        this.handlers.onLost?.(reason);
      },
    );
    try {
      return await this.hello();
    } catch (error) {
      await this.close();
      throw error;
    }
  }

  private async hello(): Promise<Hello> {
    const end = Date.now() + this.timings.helloTimeoutMs;
    for (;;) {
      try {
        const hello = parseHello(await this.request(MessageType.hello, undefined, this.timings.helloRepeatMs));
        if (hello.magic !== HELLO_MAGIC) throw new NotAPanelError("This device is not a joulemeter panel.");
        if (hello.versionMajor !== VERSION_MAJOR) {
          const older = hello.versionMajor < VERSION_MAJOR ? "The panel's firmware" : "This app";
          throw new NotAPanelError(`${older} is too old: the panel uses protocol version ${hello.versionMajor}, the app version ${VERSION_MAJOR}.`);
        }
        return hello;
      } catch (error) {
        if (!(error instanceof TimeoutError) || Date.now() >= end) throw error;
      }
    }
  }

  async close(): Promise<void> {
    this.failAll(new ConnectionLostError("The connection was closed."));
    await this.port.close();
  }

  async getStatus(): Promise<Status> {
    return parseStatus(await this.request(MessageType.getStatus));
  }

  /** In directory order. Files can come and go between two pages, so the names are made unique. */
  async listFiles(): Promise<FileEntry[]> {
    const files = new Map<string, FileEntry>();
    for (let start = 0; ; ) {
      const page = parseFileList(await this.request(MessageType.listFiles, listFilesPayload(start)));
      if (page.length === 0) return [...files.values()];
      for (const file of page) files.set(file.name, file);
      start += page.length;
    }
  }

  async setTime(dt: DateTime): Promise<void> {
    await this.request(MessageType.setTime, setTimePayload(dt));
  }
  async setStreams(mask: number): Promise<void> {
    await this.request(MessageType.stream, bytePayload(mask));
  }
  async sync(): Promise<void> {
    await this.request(MessageType.sync);
  }
  async startLogging(): Promise<void> {
    await this.request(MessageType.logStart);
  }
  async stopLogging(): Promise<void> {
    await this.request(MessageType.logStop);
  }

  /** The panel keeps the name, so everyone who connects to it sees it. */
  async setName(name: string): Promise<void> {
    await this.request(MessageType.setName, setNamePayload(name));
  }
  async setMileage(metres: number): Promise<void> {
    await this.request(MessageType.setMileage, setMileagePayload(metres));
  }

  /** The DBC file on the panel's card, or null if there is none. */
  async readDbc(): Promise<{ name: string; bytes: Uint8Array<ArrayBuffer> } | null> {
    let info;
    try {
      info = parseDbcInfo(await this.request(MessageType.dbcInfo));
    } catch (error) {
      // Firmware from before this feature does not know the request.
      if (error instanceof PanelError && (error.code === ErrorCode.notFound || error.code === ErrorCode.unknownType)) return null;
      throw error;
    }
    const bytes = new Uint8Array(info.size);
    for (let start = 0, block = 0; start < info.size; start += DBC_BLOCK_SIZE, block++) {
      const { payload } = await this.request(MessageType.dbcRead, dbcReadPayload(block));
      if (payload.length !== Math.min(DBC_BLOCK_SIZE, info.size - start)) throw new ProtocolError("A part of the DBC file has the wrong size");
      bytes.set(payload, start);
    }
    return { name: info.name, bytes };
  }

  /** Replaces the DBC file on the panel's card. The panel uses it only after block 0, which comes last. */
  async writeDbc(name: string, bytes: Uint8Array): Promise<void> {
    await this.request(MessageType.dbcWriteStart, dbcWriteStartPayload({ name, size: bytes.length }));
    const blocks = Math.ceil(bytes.length / DBC_BLOCK_SIZE);
    for (let i = 1; i <= blocks; i++) {
      const block = i % blocks;
      await this.request(MessageType.dbcWrite, dbcWritePayload(block, bytes.subarray(block * DBC_BLOCK_SIZE, (block + 1) * DBC_BLOCK_SIZE)));
    }
  }

  /**
   * Reads blocks of a file, until the end packet. A longer pause than the timeout is an error: when a
   * laptop sleeps, the panel ends the read without an end packet. Aborting ends it with "cancelled".
   */
  readFile(name: string, firstBlock: number, blockCount: number, onData: (data: ReadData) => void, signal?: AbortSignal): Promise<ReadEnd> {
    let id = 0;
    const cancel = () => void this.request(MessageType.cancel, bytePayload(id)).catch(() => {});
    const { promise, resolve, reject } = Promise.withResolvers<ReadEnd>();
    id = this.send(MessageType.readFile, readFilePayload(name, firstBlock, blockCount), this.timings.requestTimeoutMs, reject, (packet) => {
      const message = parseReadMessage(packet);
      if (message.kind === "data") onData(message);
      else resolve(message);
      return message.kind === "end";
    });
    if (signal?.aborted) cancel();
    signal?.addEventListener("abort", cancel);
    return promise.finally(() => signal?.removeEventListener("abort", cancel));
  }

  request(type: number, payload?: Uint8Array, timeoutMs = this.timings.requestTimeoutMs): Promise<Packet> {
    const { promise, resolve, reject } = Promise.withResolvers<Packet>();
    this.send(type, payload, timeoutMs, reject, (packet) => {
      resolve(packet);
      return true;
    });
    return promise;
  }

  private send(type: number, payload: Uint8Array | undefined, timeoutMs: number, reject: (error: Error) => void, receive: (packet: Packet) => boolean): number {
    const id = this.nextId();
    this.waiting.set(id, { type, receive, reject, timeoutMs, timer: this.startTimer(id, timeoutMs) });
    this.port.write(encodePacket(type, id, payload)).catch((error: Error) => this.settle(id)?.reject(new ConnectionLostError(error.message)));
    return id;
  }

  private startTimer(id: number, timeoutMs: number): ReturnType<typeof setTimeout> {
    return setTimeout(() => this.settle(id)?.reject(new TimeoutError()), timeoutMs);
  }

  /** 1 to 255 in turn, so an ID comes back only long after a late reply could still arrive. 0 is for streams. */
  private nextId(): number {
    do {
      this.lastId = (this.lastId % 255) + 1;
    } while (this.waiting.has(this.lastId));
    return this.lastId;
  }

  private settle(id: number): Waiting | undefined {
    const request = this.waiting.get(id);
    if (request) {
      clearTimeout(request.timer);
      this.waiting.delete(id);
    }
    return request;
  }

  private failAll(error: Error): void {
    for (const id of [...this.waiting.keys()]) this.settle(id)?.reject(error);
  }

  private receive(bytes: Uint8Array): void {
    for (const packet of this.parser.feed(bytes)) {
      if (packet.type === MessageType.live) this.handlers.onLive?.(parseLive(packet));
      else if (packet.type === MessageType.canBatch) this.handlers.onCan?.(parseCanBatch(packet));
      else this.receiveReply(packet);
    }
  }

  private receiveReply(packet: Packet): void {
    const request = this.waiting.get(packet.requestId);
    if (!request) return; // A late reply to a request that timed out
    if (packet.type === MessageType.error) {
      this.settle(packet.requestId)!.reject(new PanelError(parseError(packet).code));
    } else if (packet.type === (request.type | REPLY)) {
      clearTimeout(request.timer);
      if (request.receive(packet)) this.settle(packet.requestId);
      else request.timer = this.startTimer(packet.requestId, request.timeoutMs);
    }
  }
}
