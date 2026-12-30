import { useCallback, useEffect, useMemo, useState } from "react";
import { formatDateUs } from "./core/clock.ts";
import { groupLogFiles, groupPanelFiles, type LogSession, type PanelSession } from "./core/sessions.ts";
import { CardState, type FileEntry } from "./core/usbproto.ts";
import { ExportForm } from "./ExportForm.tsx";
import { formatBytes, formatDuration } from "./format.ts";
import { panel } from "./panel.ts";
import { useStore } from "./store.ts";
import { closeSession, downloadSession, openChunks, openLogFiles, transfer } from "./transfers.ts";

export function FilesPage() {
  return (
    <>
      <PanelFiles />
      <OpenFiles />
    </>
  );
}

function PanelFiles() {
  const ready = useStore(panel.store, (s) => s.state === "ready");
  const cardReady = useStore(panel.store, (s) => s.status?.cardState === CardState.ready);
  const currentFile = useStore(panel.store, (s) => s.status?.fileName ?? "");
  const busy = useStore(transfer, (t) => t !== null);
  const [files, setFiles] = useState<FileEntry[] | null>(null);
  const [error, setError] = useState<string | null>(null);
  const sessions = useMemo(() => files && groupPanelFiles(files), [files]);

  const refresh = useCallback(async () => {
    try {
      setFiles(await (await panel.whenReady()).listFiles());
      setError(null);
    } catch (e) {
      setError(e instanceof Error ? e.message : String(e));
    }
  }, []);

  useEffect(() => {
    if (ready && cardReady) void refresh();
  }, [ready, cardReady, currentFile, refresh]);

  let content;
  if (!ready) content = <p className="empty">Connect the panel to see its log files.</p>;
  else if (!cardReady) content = <p className="empty">The panel has no readable SD card.</p>;
  else if (!sessions) content = !error && <p className="empty">Reading the list…</p>;
  else if (sessions.length === 0) content = <p className="empty">There are no log files on the card.</p>;
  else
    content = (
      <>
        <ul className="sessions">
          {sessions.map((session) => (
            <PanelSessionRow key={session.key} session={session} busy={busy} />
          ))}
        </ul>
        {sessions.some(({ files }) => files.length > 1) && (
          <p className="details">
            For a log with several files, the browser asks for a folder. It does not accept Downloads, Documents or Desktop themselves, only a folder inside them.
          </p>
        )}
      </>
    );

  return (
    <section>
      <div className="heading">
        <h2>On the panel</h2>
        <button disabled={!ready || !cardReady} onClick={refresh}>
          Refresh
        </button>
      </div>
      {error && ready && (
        <p className="notice error" role="alert">
          {error}
        </p>
      )}
      {content}
    </section>
  );
}

function PanelSessionRow({ session, busy }: { session: PanelSession; busy: boolean }) {
  const { files, date, size, missing, beingWritten } = session;
  return (
    <li>
      <div>
        <strong>{date ?? "Time unknown"}</strong>
        <small>{files.length === 1 ? files[0]!.name : `${files.length} files, from ${files[0]!.name}`}</small>
        <small>
          {formatBytes(size)}
          {beingWritten && <span className="good"> · being recorded</span>}
          {missing.length > 0 && <span className="error"> · {missingText(missing)}</span>}
        </small>
      </div>
      <button disabled={busy} aria-label={`Download ${files[0]!.name}`} onClick={() => downloadSession(session)}>
        Download
      </button>
    </li>
  );
}

function OpenFiles() {
  const chunks = useStore(openChunks, (c) => c);
  const busy = useStore(transfer, (t) => t !== null);
  const sessions = useMemo(() => groupLogFiles(chunks), [chunks]);
  return (
    <section>
      <div className="heading">
        <h2>Open on this computer</h2>
        <label className={`button ${busy ? "disabled" : ""}`}>
          Open log files
          <input
            type="file"
            accept=".jmlog"
            multiple
            disabled={busy}
            onChange={(event) => {
              const files = [...(event.target.files ?? [])];
              event.target.value = "";
              if (files.length > 0) void openLogFiles(files);
            }}
          />
        </label>
      </div>
      {sessions.length === 0 ? (
        <p className="empty">Downloaded logs appear here, ready to export. You can also open .jmlog files from a card reader.</p>
      ) : (
        <ul className="sessions">
          {sessions.map((session) => (
            <OpenSessionRow key={session.id} session={session} busy={busy} />
          ))}
        </ul>
      )}
    </section>
  );
}

function OpenSessionRow({ session, busy }: { session: LogSession; busy: boolean }) {
  const { chunks, clockOffsetUs, firstUs, lastUs, missing, damagedBlocks } = session;
  const name = chunks[0]!.name;
  const [exporting, setExporting] = useState(false);
  return (
    <li>
      <div>
        <strong>{clockOffsetUs === null ? "Time unknown" : formatDateUs(firstUs + clockOffsetUs)}</strong>
        <small>{chunks.length === 1 ? name : `${chunks.length} files, from ${name}`}</small>
        <small>
          {formatDuration((lastUs - firstUs) / 1e6)}, {formatBytes(chunks.reduce((sum, { file }) => sum + file.size, 0))}
          {missing.length > 0 && <span className="error"> · {missingText(missing)}</span>}
          {damagedBlocks > 0 && <span className="error"> · {damagedBlocks} damaged {damagedBlocks === 1 ? "block" : "blocks"}</span>}
        </small>
      </div>
      <button aria-expanded={exporting} aria-label={`Export ${name}`} onClick={() => setExporting(!exporting)}>
        Export…
      </button>
      <button disabled={busy} aria-label={`Close ${name}`} onClick={() => closeSession(session)}>
        Close
      </button>
      {exporting && <ExportForm session={session} busy={busy} />}
    </li>
  );
}

function missingText(missing: number[]): string {
  return missing.length === 1 ? `part ${missing[0]! + 1} is missing` : `${missing.length} parts are missing`;
}
