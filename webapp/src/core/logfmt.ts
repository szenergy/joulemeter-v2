/**
 * SD log blocks and records. The reference is user_logfmt.c in the firmware, and the format is
 * described in AGENTS.md section 2.
 */

import { getPanelId, getU64, viewOf } from "./bytes.ts";

export const BLOCK_SIZE = 512;
export const FORMAT_VERSION = 1;
/** Set in the ID of an extended frame, the same as in DBC files. */
export const ID_EXTENDED = 0x8000_0000;

export const HEADER_SIZE = 24;
const CRC_OFFSET = BLOCK_SIZE - 4;
const PAYLOAD_SIZE = CRC_OFFSET - HEADER_SIZE;
const MAGIC = 0x474c_4d4a; // "JMLG"

export const RecordType = { canFrame: 0x01, session: 0x02, canError: 0x03, dropped: 0x04, timeSet: 0x05 } as const;

/** The panel's RTC: a local time without a time zone. */
export interface DateTime {
  year: number;
  month: number;
  day: number;
  hour: number;
  minute: number;
  second: number;
  subsecNum: number;
  subsecDen: number;
}

export interface FrameRecord {
  kind: "frame";
  /** Since power-up, as in all records. */
  timeUs: number;
  /** With ID_EXTENDED for extended frames. */
  id: number;
  data: Uint8Array;
}
export interface SessionRecord {
  kind: "session";
  timeUs: number;
  firmwareVersion: number;
  chunkIndex: number;
  /** null if the clock was not set. */
  rtc: DateTime | null;
  panelId: string;
}
export interface CanErrorRecord {
  kind: "canError";
  timeUs: number;
  esr: number;
  newErrors: boolean;
}
export interface DroppedRecord {
  kind: "dropped";
  timeUs: number;
  count: number;
}
export interface TimeSetRecord {
  kind: "timeSet";
  timeUs: number;
  rtc: DateTime;
}
export interface UnknownRecord {
  kind: "unknown";
  timeUs: number;
  type: number;
}
export type LogRecord = FrameRecord | SessionRecord | CanErrorRecord | DroppedRecord | TimeSetRecord | UnknownRecord;

const CRC_TABLE = Uint32Array.from({ length: 256 }, (_, i) => {
  let crc = i << 24;
  for (let bit = 0; bit < 8; bit++) crc = crc & 0x8000_0000 ? (crc << 1) ^ 0x04c1_1db7 : crc << 1;
  return crc >>> 0;
});

/** CRC-32/MPEG-2, as the STM32's CRC unit calculates it. */
export function crc32(bytes: Uint8Array): number {
  let crc = 0xffff_ffff;
  for (let i = 0; i < bytes.length; i++) crc = (crc << 8) ^ CRC_TABLE[(crc >>> 24) ^ bytes[i]!]!;
  return crc >>> 0;
}

export const DATE_TIME_SIZE = 11;

export function getDateTime(view: DataView, offset: number): DateTime {
  return {
    year: view.getUint16(offset, true),
    month: view.getUint8(offset + 2),
    day: view.getUint8(offset + 3),
    hour: view.getUint8(offset + 4),
    minute: view.getUint8(offset + 5),
    second: view.getUint8(offset + 6),
    subsecNum: view.getUint16(offset + 7, true),
    subsecDen: view.getUint16(offset + 9, true),
  };
}

export function putDateTime(view: DataView, offset: number, dt: DateTime): void {
  view.setUint16(offset, dt.year, true);
  view.setUint8(offset + 2, dt.month);
  view.setUint8(offset + 3, dt.day);
  view.setUint8(offset + 4, dt.hour);
  view.setUint8(offset + 5, dt.minute);
  view.setUint8(offset + 6, dt.second);
  view.setUint16(offset + 7, dt.subsecNum, true);
  view.setUint16(offset + 9, dt.subsecDen, true);
}

/** µs since 1970, as if the local time were UTC. So the PC's time zone never changes it. */
export function dateTimeToUs(dt: DateTime): number {
  const ms = Date.UTC(dt.year, dt.month - 1, dt.day, dt.hour, dt.minute, dt.second);
  return ms * 1000 + (dt.subsecDen ? Math.floor((dt.subsecNum * 1_000_000) / dt.subsecDen) : 0);
}

export interface BlockHeader {
  version: number;
  sessionId: number;
  index: number;
}

/** null if it is not a log block, or damaged. The caller compares the session ID and the index. */
export function readBlockHeader(block: Uint8Array): BlockHeader | null {
  if (block.length !== BLOCK_SIZE) return null;
  const view = viewOf(block);
  if (view.getUint32(0, true) !== MAGIC || view.getUint16(6, true) > PAYLOAD_SIZE) return null;
  if (view.getUint32(CRC_OFFSET, true) !== crc32(block.subarray(0, CRC_OFFSET))) return null;
  return { version: view.getUint8(4), sessionId: view.getUint32(8, true), index: view.getUint32(12, true) };
}

/**
 * The records of a block that was checked with readBlockHeader, or of a CAN_BATCH payload (the used
 * part of a block). Stops at the first malformed record. Frame data is not copied.
 */
export function* readRecords(block: Uint8Array): Generator<LogRecord> {
  const view = viewOf(block);
  const end = HEADER_SIZE + view.getUint16(6, true);
  const baseUs = getU64(view, 16);
  let pos = HEADER_SIZE;
  while (pos + 2 <= end) {
    const type = view.getUint8(pos);
    const length = view.getUint8(pos + 1);
    if (length < 4 || pos + 2 + length > end) return;
    const timeUs = baseUs + view.getInt32(pos + 2, true);
    const record = parseRecord(type, timeUs, view, block, pos + 6, length - 4);
    if (record) yield record;
    pos += 2 + length;
  }
}

function parseRecord(type: number, timeUs: number, view: DataView, block: Uint8Array, p: number, length: number): LogRecord | null {
  switch (type) {
    case RecordType.canFrame: {
      if (length < 5) return null;
      const dlc = view.getUint8(p + 4);
      if (dlc > 8 || length !== 5 + dlc) return null;
      return { kind: "frame", timeUs, id: view.getUint32(p, true), data: block.subarray(p + 5, p + 5 + dlc) };
    }
    case RecordType.session:
      if (length < 7 + DATE_TIME_SIZE + 12) return null;
      return {
        kind: "session",
        timeUs,
        firmwareVersion: view.getUint32(p, true),
        chunkIndex: view.getUint16(p + 4, true),
        rtc: view.getUint8(p + 6) & 1 ? getDateTime(view, p + 7) : null,
        panelId: getPanelId(view, p + 7 + DATE_TIME_SIZE),
      };
    case RecordType.canError:
      if (length < 5) return null;
      return { kind: "canError", timeUs, esr: view.getUint32(p, true), newErrors: (view.getUint8(p + 4) & 1) !== 0 };
    case RecordType.dropped:
      if (length < 4) return null;
      return { kind: "dropped", timeUs, count: view.getUint32(p, true) };
    case RecordType.timeSet:
      if (length < DATE_TIME_SIZE) return null;
      return { kind: "timeSet", timeUs, rtc: getDateTime(view, p) };
    default:
      return { kind: "unknown", timeUs, type };
  }
}
