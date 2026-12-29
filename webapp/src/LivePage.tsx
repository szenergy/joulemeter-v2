import { useEffect, useRef, useState } from "react";
import { formatSignal, type Dbc, type DbcMessage } from "./core/dbc.ts";
import { LiveTable, type LiveRow, type LiveSnapshot } from "./core/live.ts";
import { formatCanId } from "./core/rawexport.ts";
import type { Hello } from "./core/usbproto.ts";
import { dbcFiles, dbcOf } from "./dbc-files.ts";
import { DbcPicker } from "./DbcPicker.tsx";
import { panel } from "./panel.ts";
import { useStore } from "./store.ts";

const REFRESH_MS = 250;
const EMPTY: LiveSnapshot = { rows: [], lostFrames: 0 };

export function LivePage() {
  const hello = useStore(panel.store, (s) => s.hello);
  if (!hello) return <p className="empty">Connect the panel to see the messages on the CAN bus.</p>;
  return <LiveMessages hello={hello} />;
}

function LiveMessages({ hello }: { hello: Hello }) {
  const [snapshot, setSnapshot] = useState(EMPTY);
  const [paused, setPaused] = useState(false);
  const [run, setRun] = useState(0);
  const pausedNow = useRef(paused);
  pausedNow.current = paused;
  const dbc = useStore(dbcFiles, (s) => dbcOf(s, hello.panelId)?.dbc ?? null);

  // Each connection starts again: the panel's time starts at 0 after it had no power.
  useEffect(() => {
    const table = new LiveTable();
    const stop = panel.listenToCan((records) => table.add(records));
    const timer = setInterval(() => {
      const { live } = panel.store.get();
      if (live) table.advance(live.timeUs);
      if (!pausedNow.current) setSnapshot(table.snapshot());
    }, REFRESH_MS);
    return () => {
      stop();
      clearInterval(timer);
    };
  }, [hello, run]);

  const clear = () => {
    setSnapshot(EMPTY);
    setPaused(false);
    setRun(run + 1);
  };

  const { rows, lostFrames } = snapshot;
  const decoded = rows.flatMap((row) => {
    const message = dbc?.messages.get(row.id);
    return message && message.signals.length > 0 ? [{ row, message }] : [];
  });

  return (
    <>
      <div className="toolbar">
        <DbcPicker panelId={hello.panelId} />
        <div className="actions">
          <button aria-pressed={paused} onClick={() => setPaused(!paused)}>
            {paused ? "Continue" : "Pause"}
          </button>
          <button onClick={clear}>Clear</button>
        </div>
      </div>
      {lostFrames > 0 && <p className="notice error">{lostFrames} frames were lost on the way to this page.</p>}
      {rows.length === 0 ? (
        <p className="empty">No messages yet.</p>
      ) : (
        <>
          <section>
            <h2>Messages</h2>
            <MessageTable rows={rows} dbc={dbc} />
          </section>
          {decoded.length > 0 && (
            <section>
              <h2>Signals</h2>
              <div className="signals">
                {decoded.map(({ row, message }) => (
                  <SignalCard key={row.id} row={row} message={message} />
                ))}
              </div>
            </section>
          )}
        </>
      )}
    </>
  );
}

const stoppedClass = ({ framesPerSecond }: LiveRow) => (framesPerSecond === null ? "stopped" : "");

function MessageTable({ rows, dbc }: { rows: LiveRow[]; dbc: Dbc | null }) {
  return (
    <div className="scroll">
      <table>
        <thead>
          <tr>
            <th>ID</th>
            <th>Message</th>
            <th>Data</th>
            <th className="number">Rate [Hz]</th>
            <th className="number">Count</th>
          </tr>
        </thead>
        <tbody>
          {rows.map((row) => (
            <tr key={row.id} className={stoppedClass(row)}>
              <td className="mono">0x{formatCanId(row.id)}</td>
              <td>{dbc?.messages.get(row.id)?.name ?? "–"}</td>
              <td className="mono">{[...row.data].map((byte) => byte.toString(16).toUpperCase().padStart(2, "0")).join(" ")}</td>
              <td className="number">{row.framesPerSecond === null ? "–" : row.framesPerSecond.toFixed(1)}</td>
              <td className="number">{row.count}</td>
            </tr>
          ))}
        </tbody>
      </table>
    </div>
  );
}

function SignalCard({ row, message }: { row: LiveRow; message: DbcMessage }) {
  return (
    <article className={stoppedClass(row)}>
      <h3>{message.name}</h3>
      <dl>
        {message.signals.map((signal) => (
          <div key={signal.name}>
            <dt>{signal.name}</dt>
            <dd>{formatSignal(signal, row.data) ?? "–"}</dd>
          </div>
        ))}
      </dl>
    </article>
  );
}
