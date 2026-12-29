/** The last frame of each CAN ID, for the live page. */

import type { LogRecord } from "./logfmt.ts";

const WINDOW_US = 3_000_000;

export interface LiveRow {
  id: number;
  count: number;
  /** null if there were not enough frames lately. */
  framesPerSecond: number | null;
  data: Uint8Array;
}

export interface LiveSnapshot {
  rows: LiveRow[];
  lostFrames: number;
}

interface Entry {
  count: number;
  data: Uint8Array;
  /** When the frames of the last few seconds arrived, oldest first. */
  times: number[];
}

export class LiveTable {
  private readonly entries = new Map<number, Entry>();
  private lostFrames = 0;
  private nowUs = 0;

  add(records: LogRecord[]): void {
    for (const record of records) {
      this.advance(record.timeUs);
      if (record.kind === "dropped") this.lostFrames += record.count;
      if (record.kind !== "frame") continue;
      let entry = this.entries.get(record.id);
      if (!entry) this.entries.set(record.id, (entry = { count: 0, data: record.data, times: [] }));
      entry.count++;
      entry.data = record.data;
      entry.times.push(record.timeUs);
    }
  }

  /** The time also passes when no frames arrive, so the rates go down. */
  advance(timeUs: number): void {
    this.nowUs = Math.max(this.nowUs, timeUs);
  }

  snapshot(): LiveSnapshot {
    const rows = [...this.entries].map(([id, entry]): LiveRow => {
      const recent = entry.times.findIndex((time) => time > this.nowUs - WINDOW_US);
      entry.times.splice(0, recent < 0 ? entry.times.length : recent);
      const { times, count, data } = entry;
      const spanUs = times.length > 1 ? times.at(-1)! - times[0]! : 0;
      return { id, count, data, framesPerSecond: spanUs > 0 ? ((times.length - 1) * 1e6) / spanUs : null };
    });
    return { rows: rows.sort((a, b) => a.id - b.id), lostFrames: this.lostFrames };
  }
}
