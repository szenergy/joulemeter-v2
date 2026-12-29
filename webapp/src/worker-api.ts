/** Messages between the page and the worker. Each job has its own worker. */

import type { Dbc } from "./core/dbc.ts";
import type { RawFormat } from "./core/rawexport.ts";
import type { LogChunk, LogSession } from "./core/sessions.ts";
import type { TableOptions } from "./core/tableexport.ts";

export type WorkerJob =
  | { type: "scan"; files: File[] }
  | { type: "exportRaw"; session: LogSession; format: RawFormat; target: FileSystemFileHandle }
  | { type: "exportTable"; session: LogSession; dbc: Dbc; options: TableOptions; target: FileSystemFileHandle };

export type WorkerRequest = WorkerJob | { type: "cancel" };

export type WorkerReply =
  | { type: "progress"; bytes: number }
  /** Remarks: what the user should know about the exported data */
  | { type: "done"; chunks: LogChunk[]; problems: string[]; remarks: string[] }
  | { type: "failed"; message: string };

export class CancelledError extends Error {
  constructor() {
    super("Cancelled.");
  }
}

export function runJob(job: WorkerJob, onProgress: (bytes: number) => void, signal?: AbortSignal): Promise<Extract<WorkerReply, { type: "done" }>> {
  const worker = new Worker(new URL("./worker.ts", import.meta.url), { type: "module" });
  const cancel = () => worker.postMessage({ type: "cancel" } satisfies WorkerRequest);
  return new Promise<Extract<WorkerReply, { type: "done" }>>((resolve, reject) => {
    worker.onmessage = ({ data }: MessageEvent<WorkerReply>) => {
      if (data.type === "progress") onProgress(data.bytes);
      else if (data.type === "done") resolve(data);
      else reject(signal?.aborted ? new CancelledError() : new Error(data.message));
    };
    worker.onerror = (event) => reject(new Error(event.message || "The worker could not start."));
    worker.postMessage(job satisfies WorkerRequest);
    signal?.addEventListener("abort", cancel);
    if (signal?.aborted) cancel();
  }).finally(() => {
    signal?.removeEventListener("abort", cancel);
    worker.terminate();
  });
}
