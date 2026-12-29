import { scanLogFile } from "./core/logfile.ts";
import { exportRaw } from "./core/rawexport.ts";
import type { LogChunk } from "./core/sessions.ts";
import { exportTable } from "./core/tableexport.ts";
import type { WorkerJob, WorkerReply, WorkerRequest } from "./worker-api.ts";

const cancelled = new AbortController();
const reply = (message: WorkerReply) => self.postMessage(message);

let bytes = 0;
const onProgress = (count: number) => {
  cancelled.signal.throwIfAborted();
  bytes += count;
  reply({ type: "progress", bytes });
};

async function run(job: WorkerJob): Promise<{ chunks: LogChunk[]; problems: string[]; remarks: string[] }> {
  const chunks: LogChunk[] = [];
  const problems: string[] = [];
  let remarks: string[] = [];
  if (job.type === "scan") {
    for (const file of job.files) {
      try {
        chunks.push({ name: file.name, file, info: await scanLogFile(file, onProgress) });
      } catch (error) {
        problems.push(`${file.name}: ${error instanceof Error ? error.message : error}`);
      }
    }
  } else {
    // The browser replaces the real file only on close, so a cancelled export changes nothing.
    const output = await job.target.createWritable();
    try {
      const { session } = job;
      if (job.type === "exportTable") {
        ({ remarks } = await exportTable(session, job.dbc, job.options, (part) => output.write(part), onProgress));
      } else {
        const files = session.chunks.map(({ file }) => file);
        for await (const text of exportRaw(files, job.format, session.clockOffsetUs, onProgress)) await output.write(text);
      }
      await output.close();
    } catch (error) {
      await output.abort().catch(() => {});
      throw error;
    }
  }
  return { chunks, problems, remarks };
}

self.onmessage = ({ data }: MessageEvent<WorkerRequest>) => {
  if (data.type === "cancel") {
    cancelled.abort();
    return;
  }
  run(data).then(
    (result) => reply({ type: "done", ...result }),
    (error) => reply({ type: "failed", message: error instanceof Error ? error.message : String(error) }),
  );
};
