/** Requests and replies over an open port. */

import type { LogRecord } from "../core/logfmt.ts";
import {
  ErrorCode, HELLO_MAGIC, MessageType, PacketParser, REPLY, VERSION_MAJOR, bytePayload, encodePacket, listFilesPayload, parseCanBatch,
  parseError, parseFileList, parseHello, parseLive, parseStatus, setTimePayload, type FileEntry, type Hello, type Live, type Packet, type Status,
} from "../core/usbproto.ts";
import type { DateTime } from "../core/logfmt.ts";
import type { PanelPort } from "./port.ts";

const REQUEST_TIMEOUT_MS = 5000;
/** The panel can be busy with the card for a few seconds after power-up. */
const HELLO_TIMEOUT_MS = 10_000;
const HELLO_REPEAT_MS = 1000;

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

export interface StreamHandlers {
  onLive?: (live: Live) => void;
  onCan?: (records: LogRecord[]) => void;
  onLost?: (reason: string) => void;
}

interface Waiting {
  type: number;
  resolve: (packet: Packet) => void;
  reject: (error: Error) => void;
  timer: ReturnType<typeof setTimeout>;
}

export class PanelClient {
  private readonly parser = new PacketParser();
  private readonly waiting = new Map<number, Waiting>();
  private lastId = 0;

  constructor(
    private readonly port: PanelPort,
    private readonly handlers: StreamHandlers = {},
  ) {}

  /** Opens the port and checks that a panel with the right protocol version answers. */
  async connect(): Promise<Hello> {
    await this.port.open(
      (bytes) => this.receive(bytes),
      (reason) => {
        this.failAll(new Error(reason));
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
    const end = Date.now() + HELLO_TIMEOUT_MS;
    for (;;) {
      try {
        const hello = parseHello(await this.request(MessageType.hello, undefined, HELLO_REPEAT_MS));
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
    this.failAll(new Error("The connection was closed."));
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

  request(type: number, payload?: Uint8Array, timeoutMs = REQUEST_TIMEOUT_MS): Promise<Packet> {
    const id = this.nextId();
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => this.settle(id)?.reject(new TimeoutError()), timeoutMs);
      this.waiting.set(id, { type, resolve, reject, timer });
      this.port.write(encodePacket(type, id, payload)).catch((error: Error) => this.settle(id)?.reject(error));
    });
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
    if (packet.type === MessageType.error) this.settle(packet.requestId)!.reject(new PanelError(parseError(packet).code));
    else if (packet.type === (request.type | REPLY)) this.settle(packet.requestId)!.resolve(packet);
  }
}
