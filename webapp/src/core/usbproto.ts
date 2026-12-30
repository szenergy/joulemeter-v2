/**
 * USB packets between the panel and the app. The reference is user_usbproto.c in the firmware, and
 * the protocol is described in AGENTS.md section 3.
 */

import { concatBytes, getPanelId, getU64, viewOf } from "./bytes.ts";
import { BLOCK_SIZE, DATE_TIME_SIZE, HEADER_SIZE as BLOCK_HEADER_SIZE, getDateTime, putDateTime, readRecords, type DateTime, type LogRecord } from "./logfmt.ts";

const SYNC0 = 0x4a; // 'J'
const SYNC1 = 0x4d; // 'M'
const HEADER_SIZE = 8;
export const MAX_PAYLOAD = 4 + 8 * BLOCK_SIZE;
export const HELLO_MAGIC = 0x3256_4d4a; // "JMV2"
export const VERSION_MAJOR = 1;
export const REPLY = 0x80;
export const NAME_MAX = 31;
const NAME_FIELD = NAME_MAX + 1;
export const DBC_BLOCK_SIZE = 512;
export const DBC_MAX_SIZE = 1024 * 1024;

export const MessageType = {
  hello: 0x01,
  getStatus: 0x02,
  setTime: 0x03,
  listFiles: 0x04,
  readFile: 0x05,
  cancel: 0x06,
  sync: 0x07,
  stream: 0x08,
  logStart: 0x09,
  logStop: 0x0a,
  dbcInfo: 0x0b,
  dbcRead: 0x0c,
  dbcWriteStart: 0x0d,
  dbcWrite: 0x0e,
  setName: 0x0f,
  setMileage: 0x10,
  canBatch: 0x40,
  live: 0x41,
  error: 0x7f,
} as const;

export const ErrorCode = {
  unknownType: 1,
  framing: 2,
  badRequest: 3,
  busy: 4,
  noCard: 5,
  notFound: 6,
  io: 7,
  rtc: 8,
  fragmented: 9,
  noSpace: 10,
  tooLarge: 11,
} as const;

export const CardState = { none: 0, error: 1, ready: 2 } as const;
export const LogState = { idle: 0, car: 1, manual: 2 } as const;
export const MileageState = { noDbc: 0, ready: 1, notMarked: 2, unsupported: 3, dbcUnusable: 4, noCard: 5 } as const;
export const ReadResult = { complete: 0, cancelled: 1, ioError: 2, fileDeleted: 3 } as const;
export const StreamMask = { can: 0x01, live: 0x02 } as const;

export interface Packet {
  type: number;
  requestId: number;
  payload: Uint8Array;
}

export interface Hello {
  magic: number;
  versionMajor: number;
  versionMinor: number;
  firmwareVersion: number;
  panelId: string;
}
export interface Status {
  rtc: DateTime;
  rtcValid: boolean;
  /** The panel's time since power-up when the RTC was read. */
  timeUs: number;
  carSupply: boolean;
  cardState: number;
  logState: number;
  /** The file being written, "" if none. */
  fileName: string;
  fileBlocks: number;
  cardFreeBytes: number;
  cardTotalBytes: number;
  canEsr: number;
  /** The car supply is present, but LOG_STOP ended the session. */
  carSessionBlocked: boolean;
  /** "" if not set. */
  panelName: string;
  mileageM: number;
  mileageState: number;
}
export interface FileEntry {
  name: string;
  /** For the file being written, the part written so far. */
  size: number;
  fatDate: number;
  fatTime: number;
  beingWritten: boolean;
  /** null if the first block could not be read. */
  session: { id: number; chunkIndex: number } | null;
}
export interface DbcInfo {
  name: string;
  size: number;
}
export interface Live {
  timeUs: number;
  voltage: number;
  current: number;
  power: number;
  energy: number;
}

export class ProtocolError extends Error {}

export function encodePacket(type: number, requestId: number, payload: Uint8Array = new Uint8Array()): Uint8Array<ArrayBuffer> {
  const packet = new Uint8Array(HEADER_SIZE + payload.length);
  packet.set([SYNC0, SYNC1, type, requestId]);
  const view = viewOf(packet);
  view.setUint16(4, payload.length, true);
  view.setUint16(6, ~payload.length & 0xffff, true);
  packet.set(payload, HEADER_SIZE);
  return packet;
}

export function setTimePayload(dt: DateTime): Uint8Array {
  const payload = new Uint8Array(DATE_TIME_SIZE);
  putDateTime(viewOf(payload), 0, dt);
  return payload;
}

export function listFilesPayload(startIndex: number): Uint8Array {
  const payload = new Uint8Array(2);
  viewOf(payload).setUint16(0, startIndex, true);
  return payload;
}

export function readFilePayload(name: string, firstBlock: number, blockCount: number): Uint8Array {
  const nameBytes = new TextEncoder().encode(name);
  if (nameBytes.length === 0 || nameBytes.length > NAME_MAX) throw new ProtocolError(`Bad file name: "${name}"`);
  const payload = new Uint8Array(9 + nameBytes.length);
  payload[0] = nameBytes.length;
  payload.set(nameBytes, 1);
  const view = viewOf(payload);
  view.setUint32(1 + nameBytes.length, firstBlock, true);
  view.setUint32(5 + nameBytes.length, blockCount, true);
  return payload;
}

export function dbcReadPayload(block: number): Uint8Array {
  const payload = new Uint8Array(4);
  viewOf(payload).setUint32(0, block, true);
  return payload;
}

export function dbcWriteStartPayload({ name, size }: DbcInfo): Uint8Array {
  const nameBytes = new TextEncoder().encode(name);
  if (nameBytes.length === 0 || nameBytes.length > NAME_MAX) throw new ProtocolError(`Bad file name: "${name}"`);
  const payload = new Uint8Array(NAME_FIELD + 4);
  payload.set(nameBytes);
  viewOf(payload).setUint32(NAME_FIELD, size, true);
  return payload;
}

export function dbcWritePayload(block: number, data: Uint8Array): Uint8Array {
  return concatBytes(dbcReadPayload(block), data);
}

export function setNamePayload(name: string): Uint8Array {
  const nameBytes = new TextEncoder().encode(name);
  if (nameBytes.length > NAME_MAX) throw new ProtocolError("The name is too long. It can have 31 characters, and accented letters count as two.");
  const payload = new Uint8Array(NAME_FIELD);
  payload.set(nameBytes);
  return payload;
}

export function setMileagePayload(metres: number): Uint8Array {
  const payload = new Uint8Array(4);
  viewOf(payload).setUint32(0, metres, true);
  return payload;
}

/** For CANCEL (the request ID) and STREAM (the mask). */
export function bytePayload(value: number): Uint8Array {
  return Uint8Array.of(value);
}

/** Newer panels can add fields at the end, so longer payloads are fine. */
function payloadView(packet: Packet, minLength: number): DataView {
  if (packet.payload.length < minLength) throw new ProtocolError(`Message 0x${packet.type.toString(16)} is too short`);
  return viewOf(packet.payload);
}

function getName(bytes: Uint8Array, offset: number): string {
  const field = bytes.subarray(offset, offset + NAME_FIELD);
  const end = field.indexOf(0);
  return new TextDecoder().decode(end < 0 ? field : field.subarray(0, end));
}

export function parseHello(packet: Packet): Hello {
  const view = payloadView(packet, 22);
  return {
    magic: view.getUint32(0, true),
    versionMajor: view.getUint8(4),
    versionMinor: view.getUint8(5),
    firmwareVersion: view.getUint32(6, true),
    panelId: getPanelId(view, 10),
  };
}

export function parseStatus(packet: Packet): Status {
  const view = payloadView(packet, 117);
  return {
    rtc: getDateTime(view, 0),
    rtcValid: view.getUint8(11) !== 0,
    timeUs: getU64(view, 12),
    carSupply: view.getUint8(20) !== 0,
    cardState: view.getUint8(21),
    logState: view.getUint8(22),
    fileName: getName(packet.payload, 23),
    fileBlocks: view.getUint32(55, true),
    cardFreeBytes: getU64(view, 59),
    cardTotalBytes: getU64(view, 67),
    canEsr: view.getUint32(75, true),
    carSessionBlocked: view.getUint8(79) !== 0,
    panelName: getName(packet.payload, 80),
    mileageM: view.getUint32(112, true),
    mileageState: view.getUint8(116),
  };
}

const LIST_ENTRY_SIZE = NAME_FIELD + 15;

export function parseFileList(packet: Packet): FileEntry[] {
  const count = payloadView(packet, 1).getUint8(0);
  const view = payloadView(packet, 1 + count * LIST_ENTRY_SIZE);
  return Array.from({ length: count }, (_, i) => {
    const entry = 1 + i * LIST_ENTRY_SIZE;
    const p = entry + NAME_FIELD;
    const flags = view.getUint8(p + 8);
    return {
      name: getName(packet.payload, entry),
      size: view.getUint32(p, true),
      fatDate: view.getUint16(p + 4, true),
      fatTime: view.getUint16(p + 6, true),
      beingWritten: (flags & 1) !== 0,
      session: flags & 2 ? { id: view.getUint32(p + 9, true), chunkIndex: view.getUint16(p + 13, true) } : null,
    };
  });
}

export type ReadMessage =
  | { kind: "data"; firstBlock: number; blockCount: number; data: Uint8Array }
  | { kind: "end"; result: number; blocksSent: number };

/** A data packet always holds at least one block, so it cannot be mistaken for the 5-byte end packet. */
export function parseReadMessage(packet: Packet): ReadMessage {
  const view = payloadView(packet, 5);
  if (packet.payload.length < 4 + BLOCK_SIZE) return { kind: "end", result: view.getUint8(0), blocksSent: view.getUint32(1, true) };
  const data = packet.payload.subarray(4);
  if (data.length % BLOCK_SIZE !== 0) throw new ProtocolError("A data packet does not hold whole blocks");
  return { kind: "data", firstBlock: view.getUint32(0, true), blockCount: data.length / BLOCK_SIZE, data };
}

export function parseDbcInfo(packet: Packet): DbcInfo {
  return { name: getName(packet.payload, 0), size: payloadView(packet, NAME_FIELD + 4).getUint32(NAME_FIELD, true) };
}

export function parseError(packet: Packet): { code: number; requestType: number } {
  const view = payloadView(packet, 2);
  return { code: view.getUint8(0), requestType: view.getUint8(1) };
}

export function parseLive(packet: Packet): Live {
  const view = payloadView(packet, 24);
  return {
    timeUs: getU64(view, 0),
    voltage: view.getFloat32(8, true),
    current: view.getFloat32(12, true),
    power: view.getFloat32(16, true),
    energy: view.getFloat32(20, true),
  };
}

export function parseCanBatch(packet: Packet): LogRecord[] {
  const used = payloadView(packet, BLOCK_HEADER_SIZE).getUint16(6, true);
  payloadView(packet, BLOCK_HEADER_SIZE + used);
  return [...readRecords(packet.payload)];
}

/** Finds the packets in the received bytes. After a bad header it skips to the next good one. */
export class PacketParser {
  private pending: Uint8Array = new Uint8Array();
  /** Bytes that did not belong to a packet, for example the end of a packet from before a reconnect. */
  skippedBytes = 0;

  reset(): void {
    this.pending = new Uint8Array();
  }

  feed(bytes: Uint8Array): Packet[] {
    const buf = this.pending.length > 0 ? concatBytes(this.pending, bytes) : bytes;
    const view = viewOf(buf);
    const packets: Packet[] = [];
    let pos = 0;
    while (pos < buf.length) {
      const left = buf.length - pos;
      const bad = buf[pos] !== SYNC0 || (left > 1 && buf[pos + 1] !== SYNC1) || (left >= HEADER_SIZE && !lengthIsValid(view, pos));
      if (bad) {
        const next = buf.indexOf(SYNC0, pos + 1);
        const skipTo = next < 0 ? buf.length : next;
        this.skippedBytes += skipTo - pos;
        pos = skipTo;
        continue;
      }
      if (left < HEADER_SIZE) break;
      const end = pos + HEADER_SIZE + view.getUint16(pos + 4, true);
      if (end > buf.length) break;
      packets.push({ type: buf[pos + 2]!, requestId: buf[pos + 3]!, payload: buf.slice(pos + HEADER_SIZE, end) });
      pos = end;
    }
    this.pending = buf.slice(pos);
    return packets;
  }
}

function lengthIsValid(view: DataView, pos: number): boolean {
  const length = view.getUint16(pos + 4, true);
  return length <= MAX_PAYLOAD && view.getUint16(pos + 6, true) === (~length & 0xffff);
}
