/** Downloads and exports, one at a time, and the log files that are open in the app. */

import type { Dbc } from "./core/dbc.ts";
import { BLOCK_SIZE } from "./core/logfmt.ts";
import type { LogChunk, LogSession, PanelSession } from "./core/sessions.ts";
import type { TableFormat, TableOptions } from "./core/tableexport.ts";
import type { FileEntry } from "./core/usbproto.ts";
import { downloadFile } from "./link/download.ts";
import { panel } from "./panel.ts";
import { Store } from "./store.ts";
import { runJob, type WorkerJob } from "./worker-api.ts";

export interface Transfer {
  title: string;
  doneBytes: number;
  totalBytes: number;
  bytesPerSecond: number | null;
  cancel: () => void;
}
export interface Notice {
  kind: "ok" | "error";
  lines: string[];
}

export const transfer = new Store<Transfer | null>(null);
export const notice = new Store<Notice | null>(null);
export const openChunks = new Store<LogChunk[]>([]);

const messageOf = (error: unknown) => (error instanceof Error ? error.message : String(error));
const isPickerCancel = (error: unknown) => error instanceof DOMException && error.name === "AbortError";

window.addEventListener("beforeunload", (event) => {
  if (transfer.get()) event.preventDefault();
});

type Update = (doneBytes: number, totalBytes?: number) => void;

/** Shows the progress while the task runs. The task returns the notice to show at the end. */
async function runTransfer(title: string, totalBytes: number, task: (signal: AbortSignal, update: Update) => Promise<Notice | null>): Promise<void> {
  if (transfer.get()) return;
  const controller = new AbortController();
  const started = performance.now();
  let shown = 0;
  notice.set(null);
  transfer.set({ title, doneBytes: 0, totalBytes, bytesPerSecond: null, cancel: () => controller.abort() });
  try {
    const result = await task(controller.signal, (doneBytes, total = totalBytes) => {
      const now = performance.now();
      if (now - shown < 100) return;
      shown = now;
      const seconds = (now - started) / 1000;
      transfer.set({ ...transfer.get()!, doneBytes, totalBytes: total, bytesPerSecond: seconds > 1 ? doneBytes / seconds : null });
    });
    notice.set(result);
  } catch (error) {
    notice.set({ kind: "error", lines: [messageOf(error)] });
  } finally {
    transfer.set(null);
  }
}

/** Never replaces a file: log_notime_… names come back on every card. */
async function newFileIn(folder: FileSystemDirectoryHandle, name: string): Promise<FileSystemFileHandle> {
  const dot = name.lastIndexOf(".");
  for (let i = 1; ; i++) {
    const candidate = i === 1 ? name : `${name.slice(0, dot)}_${i}${name.slice(dot)}`;
    try {
      await folder.getFileHandle(candidate);
    } catch (error) {
      if (error instanceof DOMException && error.name === "NotFoundError") return folder.getFileHandle(candidate, { create: true });
      if (!(error instanceof DOMException && error.name === "TypeMismatchError")) throw error;
    }
  }
}

/** The browser opens its dialog only right after a click, so the target is picked first. */
export async function downloadSession(session: PanelSession): Promise<void> {
  if (transfer.get()) return;
  const { files } = session;
  let targetFor: (file: FileEntry) => Promise<FileSystemFileHandle>;
  try {
    if (files.length === 1) {
      const target = await window.showSaveFilePicker({ suggestedName: files[0]!.name, types: [{ description: "Joulemeter log", accept: { "application/octet-stream": [".jmlog"] } }] });
      targetFor = async () => target;
    } else {
      const folder = await window.showDirectoryPicker({ id: "joulemeter-logs", mode: "readwrite" });
      targetFor = (file) => newFileIn(folder, file.name);
    }
  } catch (error) {
    if (!isPickerCancel(error)) notice.set({ kind: "error", lines: [messageOf(error)] });
    return;
  }

  const saved: File[] = [];
  await runTransfer(`Downloading ${files.length === 1 ? files[0]!.name : `${files.length} files`}`, session.size, async (signal, update) => {
    const lines: string[] = [];
    let failed = false;
    let before = 0;
    let after = session.size;
    for (const file of files) {
      after -= file.size;
      const target = await targetFor(file);
      const output = await target.createWritable();
      const result = await downloadFile(panel, file, { write: (position, data) => output.write({ type: "write", position, data }) }, {
        signal,
        onProgress: ({ blocks, totalBlocks }) => update(before + blocks * BLOCK_SIZE, before + totalBlocks * BLOCK_SIZE + after),
      }).catch(async (error) => {
        await output.abort().catch(() => {});
        throw new Error(`${target.name} was not saved: ${messageOf(error)}`);
      });
      // Only now the browser puts the data in the real file, also if it is not complete.
      await output.close();
      before += result.blocks * BLOCK_SIZE;
      if (result.blocks > 0) saved.push(await target.getFile());
      const damaged = result.damagedBlocks > 0 ? ` ${result.damagedBlocks} damaged ${result.damagedBlocks === 1 ? "block" : "blocks"}.` : "";
      failed ||= result.incomplete !== null || damaged !== "";
      lines.push(result.incomplete ? `${target.name} is incomplete. ${result.incomplete}${damaged}` : `${target.name} was saved.${damaged}`);
      if (signal.aborted) break;
    }
    return { kind: failed ? "error" : "ok", lines };
  });
  if (saved.length > 0) await openLogFiles(saved, true);
}

export async function openLogFiles(files: File[], keepNotice = false): Promise<void> {
  const total = files.reduce((sum, file) => sum + file.size, 0);
  const previous = keepNotice ? notice.get() : null;
  await runTransfer(files.length === 1 ? `Reading ${files[0]!.name}` : `Reading ${files.length} files`, total, async (signal, update) => {
    const { chunks, problems } = await runJob({ type: "scan", files }, update, signal);
    const same = (a: LogChunk, b: LogChunk) => a.name === b.name && a.info.sessionId === b.info.sessionId;
    openChunks.set([...openChunks.get().filter((open) => !chunks.some((chunk) => same(open, chunk))), ...chunks]);
    if (problems.length === 0) return previous;
    return { kind: "error", lines: [...(previous?.lines ?? []), ...problems] };
  });
}

export function closeSession(session: LogSession): void {
  openChunks.set(openChunks.get().filter(({ info }) => info.sessionId !== session.id));
}

export type ExportFormat = TableFormat | "rawCsv" | "candump";

const FILE_TYPES: Record<ExportFormat, { extension: string; description: string; mime: string }> = {
  xlsx: { extension: ".xlsx", description: "Excel workbook", mime: "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet" },
  csv: { extension: ".csv", description: "CSV", mime: "text/csv" },
  csvHungarian: { extension: ".csv", description: "CSV", mime: "text/csv" },
  rawCsv: { extension: ".csv", description: "CSV", mime: "text/csv" },
  candump: { extension: ".log", description: "candump log", mime: "text/plain" },
};

/** The raw formats need no DBC. */
export async function exportSession(session: LogSession, format: ExportFormat, rows: TableOptions["rows"], dbc: Dbc | null): Promise<void> {
  if (transfer.get()) return;
  const { extension, description, mime } = FILE_TYPES[format];
  const suffix = format === "rawCsv" ? "_raw" : "";
  let target: FileSystemFileHandle;
  try {
    target = await window.showSaveFilePicker({
      suggestedName: session.chunks[0]!.name.replace(/\.jmlog$/i, "") + suffix + extension,
      types: [{ description, accept: { [mime]: [extension] } }],
    });
  } catch (error) {
    if (!isPickerCancel(error)) notice.set({ kind: "error", lines: [messageOf(error)] });
    return;
  }
  let job: WorkerJob;
  if (format === "rawCsv" || format === "candump") job = { type: "exportRaw", session, format: format === "rawCsv" ? "csv" : "candump", target };
  else if (dbc) job = { type: "exportTable", session, dbc, options: { format, rows }, target };
  else return notice.set({ kind: "error", lines: ["Choose a DBC file first."] });

  const total = session.chunks.reduce((sum, { file }) => sum + file.size, 0);
  await runTransfer(`Exporting ${target.name}`, total, async (signal, update) => {
    const { remarks } = await runJob(job, update, signal);
    return { kind: "ok", lines: [`${target.name} was saved.`, ...remarks] };
  });
}
