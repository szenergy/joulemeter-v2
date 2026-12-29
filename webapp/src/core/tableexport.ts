/** Decoded logs as a table: one column per DBC signal, one row per time step or per frame. */

import { rawValue, scaleValue, type Dbc, type DbcMessage, type DbcSignal } from "./dbc.ts";
import { readLogFiles, type OnProgress } from "./logfile.ts";
import { ID_EXTENDED } from "./logfmt.ts";
import { describeEvent, formatCanId } from "./rawexport.ts";
import type { LogChunk, LogSession } from "./sessions.ts";
import { MAX_SHEET_ROWS, XlsxWriter } from "./xlsx.ts";
import type { Output } from "./zip.ts";

export type TableFormat = "csv" | "csvHungarian" | "xlsx";

export interface TableOptions {
  format: TableFormat;
  /** Rows per second, holding the last value of each signal. Or one row for each frame. */
  rows: number | "frames";
}

export interface TableResult {
  rows: number;
  /** What the user should know about the data. */
  remarks: string[];
}

const FLUSH_LENGTH = 256 * 1024;
const FRAMES_PER_BLOCK = 25;

interface Column {
  name: string;
  signal: DbcSignal;
}
interface MessageColumns {
  first: number;
  signals: DbcSignal[];
}
interface Event {
  timeUs: number;
  type: string;
  info: string;
}

export function signalColumnName(message: DbcMessage, signal: DbcSignal): string {
  const id = (message.id % ID_EXTENDED).toString(16).toUpperCase();
  return `x${id}_${signal.name}${signal.unit ? `_[${signal.unit}]` : ""}`;
}

/** As short as possible without losing precision. "" if the frame is too short, or the float is not a number. */
export function signalText(signal: DbcSignal, data: Uint8Array): string {
  const raw = rawValue(signal, data);
  if (raw === null) return "";
  const value = scaleValue(signal, raw);
  if (!Number.isFinite(value)) return "";
  if (signal.floatBits !== 32) return String(value);
  for (let digits = 6; digits < 9; digits++) {
    const short = Number(value.toPrecision(digits));
    if (Math.fround(short) === Math.fround(value)) return String(short);
  }
  return String(Number(value.toPrecision(9)));
}

/** Frames of messages that the DBC does not have are not known before the export. */
export function estimateRows(session: LogSession, rows: TableOptions["rows"]): number {
  if (rows === "frames") return session.chunks.reduce((sum, { info }) => sum + info.validBlocks, 0) * FRAMES_PER_BLOCK;
  return Math.ceil(((session.lastUs - session.firstUs) / 1e6) * rows) + 1;
}

interface RowSink {
  /** True when flush() must be called before the next row. */
  readonly full: boolean;
  /** cells[first] to cells[end - 1] are the values of these columns. The others are empty. */
  row(timeUs: number, cells: string[], first: number, end: number): void;
  flush(): Promise<void>;
  finish(events: Event[]): Promise<void>;
}

const chunkStart = ({ info }: LogChunk) => Math.min(info.firstUs, info.session.timeUs);

export async function exportTable(
  session: LogSession,
  dbc: Dbc,
  options: TableOptions,
  output: Output,
  onProgress?: OnProgress,
  maxSheetRows = MAX_SHEET_ROWS,
): Promise<TableResult> {
  const columns: Column[] = [];
  const messages = new Map<number, MessageColumns>();
  for (const message of [...dbc.messages.values()].sort((a, b) => a.id - b.id)) {
    if (message.signals.length === 0) continue;
    messages.set(message.id, { first: columns.length, signals: message.signals });
    for (const signal of message.signals) columns.push({ name: signalColumnName(message, signal), signal });
  }

  const startUs = Math.min(...session.chunks.map(chunkStart));
  const names = columns.map(({ name }) => name);
  const sink: RowSink =
    options.format === "xlsx"
      ? new XlsxSink(names, startUs, session.clockOffsetUs, output, maxSheetRows)
      : new CsvSink(names, startUs, session.clockOffsetUs, output, options.format === "csvHungarian");

  const events: Event[] = [];
  const unknownIds = new Set<number>();
  let unknownFrames = 0;
  let lostFrames = 0;
  let canErrors = 0;
  let rows = 0;
  const cells: string[] = columns.map(() => "");
  const stepUs = options.rows === "frames" ? 0 : 1e6 / options.rows;

  for (const [index, part] of connectedParts(session.chunks).entries()) {
    const partStart = chunkStart(part[0]!);
    const previous = part[0]!.info.session.chunkIndex - 1;
    if (session.missing.includes(previous)) events.push({ timeUs: partStart, type: "gap", info: index === 0 ? "the start of the log is missing" : "a part of the log before this is missing" });
    for (const chunk of part) {
      const { damagedBlocks } = chunk.info;
      if (damagedBlocks > 0) events.push({ timeUs: chunkStart(chunk), type: "damaged", info: `${damagedBlocks} blocks of ${chunk.name}` });
    }

    // Nothing is known about the time between two parts, so the values start empty again.
    cells.fill("");
    const latest = new Map<MessageColumns, Uint8Array>();
    let rowIndex = stepUs ? Math.ceil((partStart - startUs) / stepUs) : 0;
    const heldRow = async () => {
      if (sink.full) await sink.flush();
      for (const [{ first, signals }, data] of latest) signals.forEach((signal, i) => (cells[first + i] = signalText(signal, data)));
      latest.clear();
      sink.row(startUs + rowIndex * stepUs, cells, 0, cells.length);
      rowIndex++;
      rows++;
    };

    for await (const record of readLogFiles(part.map(({ file }) => file), onProgress)) {
      while (stepUs && startUs + rowIndex * stepUs < record.timeUs) {
        await heldRow();
      }
      if (record.kind !== "frame") {
        const [type, info] = describeEvent(record);
        events.push({ timeUs: record.timeUs, type, info });
        if (record.kind === "dropped") lostFrames += record.count;
        if (record.kind === "canError") canErrors++;
        continue;
      }
      const message = messages.get(record.id);
      if (!message) {
        unknownFrames++;
        unknownIds.add(record.id);
      } else if (stepUs) {
        latest.set(message, record.data);
      } else {
        const { first, signals } = message;
        for (let i = 0; i < signals.length; i++) cells[first + i] = signalText(signals[i]!, record.data);
        if (sink.full) await sink.flush();
        sink.row(record.timeUs, cells, first, first + signals.length);
        rows++;
      }
    }
    if (stepUs) await heldRow(); // With the last values
  }
  events.sort((a, b) => a.timeUs - b.timeUs);
  await sink.finish(events);

  const remarks = [`${rows} rows.`];
  if (unknownFrames > 0) {
    const ids = [...unknownIds].sort((a, b) => a - b).map((id) => `0x${formatCanId(id)}`);
    const more = ids.length > 10 ? ` and ${ids.length - 10} more` : "";
    remarks.push(`${unknownFrames} frames were left out because the DBC does not have their IDs: ${ids.slice(0, 10).join(", ")}${more}.`);
  }
  if (session.missing.length > 0) remarks.push(`Missing parts of the log: ${session.missing.map((i) => i + 1).join(", ")}.`);
  if (session.damagedBlocks > 0) remarks.push(`${session.damagedBlocks} damaged blocks were left out.`);
  if (lostFrames > 0) remarks.push(`The panel lost ${lostFrames} frames while recording.`);
  if (options.format === "xlsx" && events.length >= maxSheetRows) remarks.push(`Only the first ${maxSheetRows - 1} of ${events.length} events fit on the sheet.`);
  if (canErrors > 0) remarks.push(`CAN errors were recorded ${canErrors} times.`);
  return { rows, remarks };
}

/** Splits the chunks where one is missing. */
function connectedParts(chunks: LogChunk[]): LogChunk[][] {
  const parts: LogChunk[][] = [];
  let last = -1;
  for (const chunk of chunks) {
    const { chunkIndex } = chunk.info.session;
    if (parts.length > 0 && chunkIndex === last + 1) parts.at(-1)!.push(chunk);
    else parts.push([chunk]);
    last = chunkIndex;
  }
  return parts;
}

class CsvSink implements RowSink {
  private text: string;
  private readonly separator: string;
  private readonly lineEnd: string;
  private readonly encoder = new TextEncoder();

  constructor(
    private readonly names: string[],
    private readonly startUs: number,
    private readonly clockOffsetUs: number | null,
    private readonly output: Output,
    private readonly hungarian: boolean,
  ) {
    this.separator = hungarian ? ";" : ",";
    this.lineEnd = hungarian ? "\r\n" : "\n";
    // Excel reads UTF-8 correctly only with a byte order mark.
    this.text = (hungarian ? "\uFEFF" : "") + ["Time_[s]", "Date_Time", ...names].map((name) => this.quote(name)).join(this.separator) + this.lineEnd;
  }

  get full(): boolean {
    return this.text.length >= FLUSH_LENGTH;
  }

  private quote(text: string): string {
    return /[",;\r\n]/.test(text) ? `"${text.replaceAll('"', '""')}"` : text;
  }

  row(timeUs: number, cells: string[], first: number, end: number): void {
    const { separator } = this;
    const date = this.clockOffsetUs === null ? "" : new Date(Math.floor((timeUs + this.clockOffsetUs) / 1000)).toISOString().slice(0, 23).replace("T", " ");
    let line = `${(timeUs - this.startUs) / 1e6}${separator}${date}${separator.repeat(first)}`;
    for (let i = first; i < end; i++) line += separator + cells[i];
    if (this.hungarian) line = line.replaceAll(".", ",");
    this.text += line + separator.repeat(this.names.length - end) + this.lineEnd;
  }

  async flush(): Promise<void> {
    const bytes = this.encoder.encode(this.text);
    this.text = "";
    await this.output(bytes);
  }

  async finish(): Promise<void> {
    await this.flush();
  }
}

class XlsxSink implements RowSink {
  private readonly writer: XlsxWriter;
  private sheets = 0;

  constructor(
    private readonly names: string[],
    private readonly startUs: number,
    private readonly clockOffsetUs: number | null,
    output: Output,
    private readonly maxRows: number,
  ) {
    this.writer = new XlsxWriter(output);
  }

  get full(): boolean {
    return this.sheets === 0 || this.writer.pendingLength >= FLUSH_LENGTH || this.writer.rowsInSheet >= this.maxRows;
  }

  row(timeUs: number, cells: string[], first: number, end: number): void {
    this.startRow(timeUs);
    for (let i = first; i < end; i++) if (cells[i] !== "") this.writer.numberCell(i + 2, cells[i]!);
    this.writer.endRow();
  }

  private startRow(timeUs: number): void {
    this.writer.startRow();
    this.writer.numberCell(0, (timeUs - this.startUs) / 1e6);
    if (this.clockOffsetUs !== null) this.writer.dateCell(1, timeUs + this.clockOffsetUs);
  }

  async flush(): Promise<void> {
    if (this.sheets > 0 && this.writer.rowsInSheet < this.maxRows) return this.writer.flush();
    if (this.sheets > 0) await this.writer.endSheet();
    this.sheets++;
    const headers = ["Time_[s]", "Date_Time", ...this.names];
    await this.writer.startSheet(this.sheets === 1 ? "Data" : `Data ${this.sheets}`, headers, headers.map((name, i) => (i === 1 ? 24 : name.length + 3)));
  }

  async finish(events: Event[]): Promise<void> {
    if (this.sheets === 0) await this.flush();
    await this.writer.endSheet();
    await this.writer.startSheet("Events", ["Time_[s]", "Date_Time", "Event", "Details"], [14, 24, 14, 80]);
    for (const { timeUs, type, info } of events.slice(0, this.maxRows - 1)) {
      this.startRow(timeUs);
      this.writer.textCell(2, type);
      this.writer.textCell(3, info);
      this.writer.endRow();
      if (this.writer.pendingLength >= FLUSH_LENGTH) await this.writer.flush();
    }
    await this.writer.endSheet();
    await this.writer.finish();
  }
}
