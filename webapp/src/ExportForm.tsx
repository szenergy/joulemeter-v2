import type { LogSession } from "./core/sessions.ts";
import { estimateRows, type TableOptions } from "./core/tableexport.ts";
import { MAX_SHEET_ROWS } from "./core/xlsx.ts";
import { dbcFiles, dbcOf } from "./dbc-files.ts";
import { DbcPicker } from "./DbcPicker.tsx";
import { Store, useStore } from "./store.ts";
import { exportSession, type ExportFormat } from "./transfers.ts";

const FORMATS: Record<ExportFormat, string> = {
  xlsx: "Excel (.xlsx)",
  csv: "CSV",
  csvHungarian: "CSV for Hungarian Excel",
  rawCsv: "Raw frames, CSV",
  candump: "Raw frames, candump",
};
const RATES = [1, 5, 10, 20, 50, 100];
const KEY = "joulemeter-export";

interface Choice {
  format: ExportFormat;
  rows: TableOptions["rows"];
}
const choice = new Store<Choice>(readChoice());

function readChoice(): Choice {
  const standard: Choice = { format: "csv", rows: 20 };
  try {
    const stored = { ...standard, ...JSON.parse(localStorage.getItem(KEY) ?? "{}") };
    return stored.format in FORMATS && (stored.rows === "frames" || RATES.includes(stored.rows)) ? stored : standard;
  } catch {
    return standard;
  }
}

function choose(change: Partial<Choice>): void {
  choice.update(change);
  localStorage.setItem(KEY, JSON.stringify(choice.get()));
}

export function ExportForm({ session, busy }: { session: LogSession; busy: boolean }) {
  const { format, rows } = useStore(choice, (c) => c);
  const active = useStore(dbcFiles, (s) => dbcOf(s, session.panelId));
  const raw = format === "rawCsv" || format === "candump";
  return (
    <div className="export">
      <div className="actions">
        <label>
          Format{" "}
          <select value={format} onChange={(event) => choose({ format: event.target.value as ExportFormat })}>
            {Object.entries(FORMATS).map(([value, label]) => (
              <option key={value} value={value}>
                {label}
              </option>
            ))}
          </select>
        </label>
        {!raw && (
          <label>
            Rows{" "}
            <select value={rows} onChange={(event) => choose({ rows: event.target.value === "frames" ? "frames" : Number(event.target.value) })}>
              {RATES.map((rate) => (
                <option key={rate} value={rate}>
                  {rate} per second
                </option>
              ))}
              <option value="frames">One per CAN frame</option>
            </select>
          </label>
        )}
        {!raw && <DbcPicker panelId={session.panelId} />}
      </div>
      <p className="details">{describe(session, format, rows)}</p>
      <button className="primary" disabled={busy || (!raw && !active)} onClick={() => exportSession(session, format, rows, active?.dbc ?? null)}>
        Export
      </button>
      {!raw && !active && <span className="details"> Choose the car's DBC file first.</span>}
    </div>
  );
}

function describe(session: LogSession, format: ExportFormat, rows: TableOptions["rows"]): string {
  if (format === "rawCsv") return "All frames without decoding, and the events (CAN errors, lost frames, clock changes).";
  if (format === "candump") return "All frames without decoding, for tools such as SavvyCAN and can-utils.";
  const count = estimateRows(session, rows);
  const lines = [
    rows === "frames" ? "Each row has only the signals of its own frame." : "Each row has the last received value of every signal.",
    `${rows === "frames" ? "Up to about" : "About"} ${count.toLocaleString("en")} rows.`,
  ];
  if (count >= MAX_SHEET_ROWS) {
    const limit = MAX_SHEET_ROWS.toLocaleString("en");
    if (format === "xlsx") lines.push(`Excel allows ${limit} rows on a sheet, so the data is split over several sheets. CSV is better for a log this long.`);
    else lines.push(`Excel shows only the first ${limit} rows of a CSV file.`);
  }
  if (format === "xlsx") lines.push("CAN errors, lost frames and clock changes are on the Events sheet.");
  return lines.join(" ");
}
