/** Downloads a log file and checks every block of it. */

import { BLOCK_SIZE, readBlockHeader } from "../core/logfmt.ts";
import { ErrorCode, ReadResult, type FileEntry } from "../core/usbproto.ts";
import { ConnectionLostError, PanelError, TimeoutError, type PanelClient } from "./client.ts";

export interface FileSink {
  write(position: number, data: Uint8Array<ArrayBuffer>): Promise<void>;
}

/** What a download needs from PanelConnection. */
export interface PanelLink {
  whenReady(signal?: AbortSignal): Promise<PanelClient>;
  restart(client: PanelClient): void;
}

export interface DownloadProgress {
  blocks: number;
  totalBlocks: number;
}

export interface DownloadResult {
  /** null if the whole file was received. */
  incomplete: string | null;
  blocks: number;
  /** Still damaged after they were requested again. They are kept in the file. */
  damagedBlocks: number;
}

export interface DownloadOptions {
  signal: AbortSignal;
  onProgress?: (progress: DownloadProgress) => void;
  /** The panel needs about 2 s to start the card again after a read error. */
  retryDelayMs?: number;
}

const WRITE_SIZE = 512 * BLOCK_SIZE;
const CARD_RETRIES = 5;
const DAMAGED_RETRIES = 2;
/** So many bad blocks at the end are the unused part of a file that the panel could not trim. */
const UNUSED_TAIL_BLOCKS = 64;

class DownloadEnd extends Error {}

export async function downloadFile(link: PanelLink, file: FileEntry, sink: FileSink, options: DownloadOptions): Promise<DownloadResult> {
  const { signal, onProgress, retryDelayMs = 3000 } = options;
  const writer = new BufferedWriter(sink);
  const damaged = new Set<number>();
  let sessionId: number | null = null;
  let total = Math.floor(file.size / BLOCK_SIZE);
  let received = 0;

  const isGood = (block: Uint8Array, index: number): boolean => {
    const header = readBlockHeader(block);
    if (!header || header.index !== index) return false;
    sessionId ??= header.sessionId;
    return header.sessionId === sessionId;
  };

  /** Reads a range, and goes on where it stopped after a lost connection or a card error. */
  const read = async (first: number, end: number, onBlock: (index: number, block: Uint8Array) => void): Promise<number> => {
    let next = first;
    let failures = 0;
    while (next < end) {
      const client = await link.whenReady(signal);
      const before = next;
      let cardError: string | null = null;
      try {
        const result = await client.readFile(
          file.name,
          next,
          end - next,
          ({ firstBlock, blockCount, data }) => {
            if (firstBlock !== next) return;
            for (let i = 0; i < blockCount; i++) onBlock(next + i, data.subarray(i * BLOCK_SIZE, (i + 1) * BLOCK_SIZE));
            next += blockCount;
          },
          AbortSignal.any([signal, writer.failed]),
        );
        writer.failed.throwIfAborted();
        signal.throwIfAborted();
        if (result.result === ReadResult.fileDeleted) throw new DownloadEnd("The panel deleted the file to make room for a new one.");
        if (result.result === ReadResult.ioError) cardError = "The panel could not read the SD card.";
        else if (next < end) return next; // The file is shorter than expected
      } catch (error) {
        if (error instanceof TimeoutError) link.restart(client);
        else if (error instanceof PanelError && [ErrorCode.busy, ErrorCode.noCard, ErrorCode.io].some((code) => code === error.code)) cardError = error.message;
        else if (!(error instanceof ConnectionLostError)) throw error;
      }
      if (cardError) {
        failures = next > before ? 1 : failures + 1;
        if (failures > CARD_RETRIES) throw new DownloadEnd(cardError);
        await delay(retryDelayMs, signal);
      }
    }
    return next;
  };

  let incomplete: string | null = null;
  try {
    if (file.beingWritten) total = await writtenBlocks(link, file, signal, total);
    onProgress?.({ blocks: 0, totalBlocks: total });
    total = await read(0, total, (index, block) => {
      if (!isGood(block, index)) damaged.add(index);
      writer.add(index * BLOCK_SIZE, block);
      received = index + 1;
      onProgress?.({ blocks: received, totalBlocks: total });
    });

    const tail = unusedTail(damaged, total);
    for (let i = tail; i < total; i++) damaged.delete(i);
    for (let attempt = 0; attempt < DAMAGED_RETRIES && damaged.size > 0; attempt++) {
      for (const [first, end] of ranges(damaged)) {
        await read(first, end, (index, block) => {
          if (!isGood(block, index)) return;
          damaged.delete(index);
          writer.add(index * BLOCK_SIZE, block);
        });
      }
    }
  } catch (error) {
    if (writer.failed.aborted) throw writer.failed.reason;
    incomplete = signal.aborted ? "Cancelled." : error instanceof Error ? error.message : String(error);
  }
  await writer.finish();
  return { incomplete, blocks: received, damagedBlocks: damaged.size };
}

/** Everything up to now, instead of the size from when the list was read. */
async function writtenBlocks(link: PanelLink, file: FileEntry, signal: AbortSignal, listed: number): Promise<number> {
  for (;;) {
    const client = await link.whenReady(signal);
    try {
      await client.sync();
      const status = await client.getStatus();
      if (status.fileName === file.name) return status.fileBlocks;
      // The session ended since the list was read.
      return Math.floor(((await client.listFiles()).find(({ name }) => name === file.name)?.size ?? listed * BLOCK_SIZE) / BLOCK_SIZE);
    } catch (error) {
      if (error instanceof TimeoutError) link.restart(client);
      else if (!(error instanceof ConnectionLostError)) throw error;
    }
  }
}

/** The index where the unused part starts, or total. */
function unusedTail(damaged: Set<number>, total: number): number {
  let start = total;
  while (damaged.has(start - 1)) start--;
  return total - start >= UNUSED_TAIL_BLOCKS ? start : total;
}

function ranges(indexes: Set<number>): [first: number, end: number][] {
  const result: [number, number][] = [];
  for (const index of [...indexes].sort((a, b) => a - b)) {
    const last = result.at(-1);
    if (last && last[1] === index) last[1]++;
    else result.push([index, index + 1]);
  }
  return result;
}

function delay(ms: number, signal: AbortSignal): Promise<void> {
  return new Promise((resolve, reject) => {
    if (signal.aborted) return reject(signal.reason);
    const timer = setTimeout(done, ms);
    function done() {
      clearTimeout(timer);
      signal.removeEventListener("abort", done);
      if (signal.aborted) reject(signal.reason);
      else resolve();
    }
    signal.addEventListener("abort", done);
  });
}

/** Collects blocks into larger writes, one after the other. */
class BufferedWriter {
  private readonly buffer = new Uint8Array(WRITE_SIZE);
  private start = 0;
  private fill = 0;
  private writing: Promise<void> = Promise.resolve();
  private readonly failure = new AbortController();
  /** Aborted when a write failed, for example because the disk is full. */
  readonly failed = this.failure.signal;

  constructor(private readonly sink: FileSink) {}

  add(position: number, data: Uint8Array): void {
    if (this.fill > 0 && (position !== this.start + this.fill || this.fill + data.length > WRITE_SIZE)) this.flush();
    if (this.fill === 0) this.start = position;
    this.buffer.set(data, this.fill);
    this.fill += data.length;
  }

  private flush(): void {
    const { start } = this;
    const data = this.buffer.slice(0, this.fill);
    this.fill = 0;
    this.writing = this.writing.then(() => this.sink.write(start, data)).catch((error) => this.failure.abort(error));
  }

  async finish(): Promise<void> {
    if (this.fill > 0) this.flush();
    await this.writing;
    this.failed.throwIfAborted();
  }
}
