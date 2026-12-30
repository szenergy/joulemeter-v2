/** Groups log files into sessions. The chunks of one session have the same session ID. */

import type { LogFileInfo } from "./logfile.ts";
import type { FileEntry } from "./usbproto.ts";

/** Chunk numbers that are not there. The first ones are the first to be deleted from a full card. */
export function missingChunks(indexes: number[]): number[] {
  const present = new Set(indexes);
  return Array.from({ length: Math.max(-1, ...indexes) + 1 }, (_, i) => i).filter((i) => !present.has(i));
}

/** "2026-12-28 10:20:30" from log_20261228_102030.jmlog, null for log_notime_… */
export function dateFromName(name: string): string | null {
  const match = /^log_(\d{4})(\d\d)(\d\d)_(\d\d)(\d\d)(\d\d)/.exec(name);
  return match ? `${match[1]}-${match[2]}-${match[3]} ${match[4]}:${match[5]}:${match[6]}` : null;
}

export interface PanelSession {
  /** Unique in the list. */
  key: string;
  files: FileEntry[];
  size: number;
  /** From the first file with a date in its name. The first chunk has none if the clock was set later. */
  date: string | null;
  beingWritten: boolean;
  missing: number[];
}

/** Newest first, then the sessions without a date, highest number first. */
export function groupPanelFiles(files: FileEntry[]): PanelSession[] {
  const groups = Map.groupBy(files, (file) => (file.session ? `session ${file.session.id}` : `file ${file.name}`));
  const sessions = [...groups].map(([key, group]): PanelSession => {
    const sorted = group.toSorted((a, b) => (a.session?.chunkIndex ?? 0) - (b.session?.chunkIndex ?? 0));
    return {
      key,
      files: sorted,
      size: sorted.reduce((sum, file) => sum + file.size, 0),
      date: sorted.map((file) => dateFromName(file.name)).find((date) => date !== null) ?? null,
      beingWritten: sorted.some((file) => file.beingWritten),
      missing: missingChunks(sorted.flatMap((file) => (file.session ? [file.session.chunkIndex] : []))),
    };
  });
  const order = (a: string, b: string) => (a < b ? 1 : a > b ? -1 : 0);
  return sessions.sort(
    (a, b) => Number(b.beingWritten) - Number(a.beingWritten) || order(a.date ?? "", b.date ?? "") || order(a.files[0]!.name, b.files[0]!.name),
  );
}

/**
 * When the recording that writes this file started: a long one continues in a new file, so this is the date of its first file.
 * null if that file has no date in its name, or is no longer on the card.
 */
export function recordingStart(files: FileEntry[], currentName: string): string | null {
  const session = files.find((file) => file.name === currentName)?.session;
  if (!session) return null;
  const first = files.find((file) => file.session?.id === session.id && file.session.chunkIndex === 0);
  return first ? dateFromName(first.name) : null;
}

export interface LogChunk {
  name: string;
  file: Blob;
  info: LogFileInfo;
}

export interface LogSession {
  id: number;
  panelId: string;
  chunks: LogChunk[];
  missing: number[];
  damagedBlocks: number;
  /** From the last clock reading of the whole session, so all its rows get the same clock. */
  clockOffsetUs: number | null;
  firstUs: number;
  lastUs: number;
}

export function groupLogFiles(files: LogChunk[]): LogSession[] {
  const groups = Map.groupBy(files, ({ info }) => info.sessionId);
  return [...groups].map(([id, group]) => {
    // The same chunk can be there twice, for example from a download that was not completed.
    const byIndex = new Map<number, LogChunk>();
    for (const chunk of group) {
      const other = byIndex.get(chunk.info.session.chunkIndex);
      if (!other || chunk.info.validBlocks > other.info.validBlocks) byIndex.set(chunk.info.session.chunkIndex, chunk);
    }
    const chunks = [...byIndex.values()].sort((a, b) => a.info.session.chunkIndex - b.info.session.chunkIndex);
    return {
      id,
      panelId: chunks[0]!.info.session.panelId,
      chunks,
      missing: missingChunks([...byIndex.keys()]),
      damagedBlocks: chunks.reduce((sum, { info }) => sum + info.damagedBlocks, 0),
      clockOffsetUs: chunks.findLast(({ info }) => info.clockOffsetUs !== null)?.info.clockOffsetUs ?? null,
      firstUs: Math.min(...chunks.map(({ info }) => info.firstUs)),
      lastUs: Math.max(...chunks.map(({ info }) => info.lastUs)),
    };
  });
}
