/** Undecoded frames as candump text or CSV, the same output as tools/jmlog_decode.py. */

import { ID_EXTENDED, type LogRecord } from "./logfmt.ts";
import { readLogFiles, type OnProgress } from "./logfile.ts";

export type RawFormat = "candump" | "csv";

export function formatCanId(id: number): string {
  const extended = id >= ID_EXTENDED;
  return (extended ? id - ID_EXTENDED : id).toString(16).toUpperCase().padStart(extended ? 8 : 3, "0");
}

export function formatSeconds(us: number): string {
  const sign = us < 0 ? "-" : "";
  const abs = Math.abs(us);
  return `${sign}${Math.floor(abs / 1_000_000)}.${String(abs % 1_000_000).padStart(6, "0")}`;
}

function hexBytes(data: Uint8Array): string {
  let text = "";
  for (const byte of data) text += byte.toString(16).toUpperCase().padStart(2, "0");
  return text;
}

const two = (n: number) => String(n).padStart(2, "0");

/** Also for the events of the decoded exports. */
export function describeEvent(record: Exclude<LogRecord, { kind: "frame" }>): [type: string, info: string] {
  switch (record.kind) {
    case "session":
      return ["session", `firmware ${record.firmwareVersion} chunk ${record.chunkIndex} rtc ${record.rtc ? "valid" : "not set"} panel ${record.panelId}`];
    case "dropped":
      return ["dropped", String(record.count)];
    case "canError": {
      const { esr } = record;
      const states = [esr & 1 && " warning", esr & 2 && " passive", esr & 4 && " bus-off", record.newErrors && " new-errors"].filter(Boolean).join("");
      const hex = esr.toString(16).toUpperCase().padStart(8, "0");
      return ["can_error", `esr 0x${hex} tec ${(esr >>> 16) & 0xff} rec ${esr >>> 24} lec ${(esr >>> 4) & 7}${states}`];
    }
    case "timeSet": {
      const t = record.rtc;
      return ["time_set", `${String(t.year).padStart(4, "0")}-${two(t.month)}-${two(t.day)} ${two(t.hour)}:${two(t.minute)}:${two(t.second)}`];
    }
    case "unknown":
      return ["unknown", `type 0x${record.type.toString(16).toUpperCase().padStart(2, "0")}`];
  }
}

export const RAW_CSV_HEADER = "time_s,type,id,dlc,data,info\n";

/** One line, or "" for events in candump text, which has no place for them. */
export function formatRawRecord(record: LogRecord, format: RawFormat, clockOffsetUs: number): string {
  const time = formatSeconds(record.timeUs + clockOffsetUs);
  if (record.kind === "frame") {
    const id = formatCanId(record.id);
    const data = hexBytes(record.data);
    return format === "csv" ? `${time},frame,${id},${record.data.length},${data},\n` : `(${time}) can0 ${id}#${data}\n`;
  }
  if (format === "candump") return "";
  const [type, info] = describeEvent(record);
  return `${time},${type},,,,${info}\n`;
}

/** The chunks of one session, in order. Yields the text in pieces of about 64 KB. */
export async function* exportRaw(files: Blob[], format: RawFormat, clockOffsetUs: number | null, onProgress?: OnProgress): AsyncGenerator<string> {
  let text = format === "csv" ? RAW_CSV_HEADER : "";
  for await (const record of readLogFiles(files, onProgress)) {
    text += formatRawRecord(record, format, clockOffsetUs ?? 0);
    if (text.length > 65536) {
      yield text;
      text = "";
    }
  }
  yield text;
}
