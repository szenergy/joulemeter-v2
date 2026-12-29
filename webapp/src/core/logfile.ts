/** Reads whole log files, in pieces, so a 64 MB file is never in RAM at once. */

import { BLOCK_SIZE, FORMAT_VERSION, dateTimeToUs, readBlockHeader, readRecords, type LogRecord, type SessionRecord } from "./logfmt.ts";

const READ_SIZE = 2048 * BLOCK_SIZE;
/** Records can be this much older than the ones logged before them (frames wait in the panel's RX buffer). */
const REORDER_US = 5_000_000;

export class LogFileError extends Error {}

export interface LogFileInfo {
  sessionId: number;
  session: SessionRecord;
  blocks: number;
  validBlocks: number;
  /** Damaged blocks before the last valid one. After it, a file that was not trimmed holds old data. */
  damagedBlocks: number;
  /** Add this to a record's time to get the wall-clock time. From the file's last clock reading, null without one. */
  clockOffsetUs: number | null;
  /** Of the records other than the session record. Equal to its time if there are none. */
  firstUs: number;
  lastUs: number;
}

/** Gets the number of bytes read since the last call. */
export type OnProgress = (bytes: number) => void;

async function* validBlocks(file: Blob, onProgress?: OnProgress): AsyncGenerator<{ index: number; sessionId: number; block: Uint8Array }> {
  let sessionId: number | null = null;
  const count = Math.floor(file.size / BLOCK_SIZE);
  for (let start = 0; start < count * BLOCK_SIZE; start += READ_SIZE) {
    const bytes = new Uint8Array(await file.slice(start, start + READ_SIZE).arrayBuffer());
    onProgress?.(bytes.length);
    for (let pos = 0; pos + BLOCK_SIZE <= bytes.length; pos += BLOCK_SIZE) {
      const index = (start + pos) / BLOCK_SIZE;
      const block = bytes.subarray(pos, pos + BLOCK_SIZE);
      const header = readBlockHeader(block);
      if (index === 0) {
        if (!header || header.index !== 0) throw new LogFileError("Not a joulemeter log: its first block is not valid.");
        if (header.version !== FORMAT_VERSION) throw new LogFileError(`Log format version ${header.version} is not supported.`);
        sessionId = header.sessionId;
      }
      if (header && header.index === index && header.sessionId === sessionId) yield { index, sessionId, block };
    }
  }
}

export async function scanLogFile(file: Blob, onProgress?: OnProgress): Promise<LogFileInfo> {
  let sessionId = 0;
  let session: SessionRecord | null = null;
  let valid = 0;
  let lastValid = 0;
  let clockOffsetUs: number | null = null;
  let firstUs = Infinity;
  let lastUs = -Infinity;
  for await (const { index, sessionId: id, block } of validBlocks(file, onProgress)) {
    sessionId = id;
    valid++;
    lastValid = index;
    for (const record of readRecords(block)) {
      if (record.kind === "session") {
        session ??= record;
      } else {
        firstUs = Math.min(firstUs, record.timeUs);
        lastUs = Math.max(lastUs, record.timeUs);
      }
      if ((record.kind === "session" || record.kind === "timeSet") && record.rtc) clockOffsetUs = dateTimeToUs(record.rtc) - record.timeUs;
    }
  }
  if (!session) throw new LogFileError("Not a joulemeter log: it has no session record.");
  return {
    sessionId,
    session,
    blocks: Math.floor(file.size / BLOCK_SIZE),
    validBlocks: valid,
    damagedBlocks: lastValid + 1 - valid,
    clockOffsetUs,
    firstUs: firstUs === Infinity ? session.timeUs : firstUs,
    lastUs: firstUs === Infinity ? session.timeUs : lastUs,
  };
}

/** Puts slightly out-of-order records in order, holding only the last few seconds in RAM. */
export class RecordSorter {
  private waiting: LogRecord[] = [];
  private head = 0;
  private newestUs = -Infinity;
  /** Written first in a file, but the clock can be read minutes after the oldest frames were received. */
  private sessions: SessionRecord[] = [];

  *push(record: LogRecord): Generator<LogRecord> {
    if (record.kind === "session") {
      this.sessions.push(record);
      return;
    }
    let i = this.waiting.length;
    while (i > this.head && this.waiting[i - 1]!.timeUs > record.timeUs) i--;
    this.waiting.splice(i, 0, record);
    this.newestUs = Math.max(this.newestUs, record.timeUs);
    yield* this.take(this.newestUs - REORDER_US);
    if (this.head > 4096) {
      this.waiting = this.waiting.slice(this.head);
      this.head = 0;
    }
  }

  *finish(): Generator<LogRecord> {
    yield* this.take(Infinity);
    yield* this.sessions.splice(0);
  }

  private *take(untilUs: number): Generator<LogRecord> {
    while (this.head < this.waiting.length && this.waiting[this.head]!.timeUs <= untilUs) {
      const next = this.waiting[this.head++]!;
      while (this.sessions.length > 0 && this.sessions[0]!.timeUs <= next.timeUs) yield this.sessions.shift()!;
      yield next;
    }
  }
}

/** All records of the chunks of one session, in chunk order, ordered by the time since power-up. */
export async function* readLogFiles(files: Blob[], onProgress?: OnProgress): AsyncGenerator<LogRecord> {
  const sorter = new RecordSorter();
  for (const file of files) {
    for await (const { block } of validBlocks(file, onProgress)) {
      for (const record of readRecords(block)) yield* sorter.push(record);
    }
  }
  yield* sorter.finish();
}
