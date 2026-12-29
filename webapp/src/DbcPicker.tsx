import { useEffect, useRef, useState } from "react";
import { createPortal } from "react-dom";
import type { Dbc } from "./core/dbc.ts";
import { addDbc, chooseDbc, dbcFiles, dbcOf, removeDbc } from "./dbc-files.ts";
import { useStore } from "./store.ts";

/** Panels move between cars, so the active DBC is always shown where it is used. */
export function DbcPicker({ panelId }: { panelId: string }) {
  const active = useStore(dbcFiles, (s) => dbcOf(s, panelId));
  const [open, setOpen] = useState(false);
  return (
    <>
      <button aria-haspopup="dialog" onClick={() => setOpen(true)}>
        {active ? `DBC: ${active.name}` : "Choose a DBC file"}
      </button>
      {/* Outside of the page's lists, so their styles do not apply */}
      {open && createPortal(<DbcDialog panelId={panelId} onClose={() => setOpen(false)} />, document.body)}
    </>
  );
}

function DbcDialog({ panelId, onClose }: { panelId: string; onClose: () => void }) {
  const files = useStore(dbcFiles, (s) => s.files);
  const active = useStore(dbcFiles, (s) => dbcOf(s, panelId));
  const [error, setError] = useState<string | null>(null);
  const dialog = useRef<HTMLDialogElement>(null);
  useEffect(() => dialog.current?.showModal(), []);

  const run = async (task: Promise<void>) => {
    try {
      await task;
      setError(null);
    } catch (e) {
      setError(e instanceof Error ? e.message : String(e));
    }
  };
  const choose = (name: string | null) => {
    chooseDbc(panelId, name);
    dialog.current?.close();
  };

  return (
    <dialog ref={dialog} aria-labelledby="dbc-title" onClose={onClose} onClick={(event) => event.target === event.currentTarget && dialog.current?.close()}>
      <div className="dialog">
        <div className="heading">
          <h2 id="dbc-title">DBC files</h2>
          <button onClick={() => dialog.current?.close()}>Close</button>
        </div>
        {error && (
          <p className="notice error" role="alert">
            {error}
          </p>
        )}
        <ul className="choices">
          <li>
            <button aria-pressed={!active} onClick={() => choose(null)}>
              <strong>None</strong>
              <small>Do not decode the messages</small>
            </button>
          </li>
          {files.map(({ name, dbc }) => (
            <li key={name}>
              <button aria-pressed={name === active?.name} onClick={() => choose(name)}>
                <strong>{name}</strong>
                <small>{statsOf(dbc)}</small>
              </button>
              <button aria-label={`Remove ${name}`} onClick={() => run(removeDbc(name))}>
                Remove
              </button>
              {dbc.warnings.length > 0 && (
                <details>
                  <summary>{countOf(dbc.warnings.length, "warning")}</summary>
                  <ul>
                    {dbc.warnings.map((warning) => (
                      <li key={warning}>{warning}</li>
                    ))}
                  </ul>
                </details>
              )}
            </li>
          ))}
        </ul>
        <div className="actions">
          <label className="button">
            Load a new file
            <input
              type="file"
              accept=".dbc"
              onChange={(event) => {
                const file = event.target.files?.[0];
                event.target.value = "";
                if (file) void run(addDbc(file, panelId));
              }}
            />
          </label>
          <span className="details">Loaded files stay in this browser.</span>
        </div>
      </div>
    </dialog>
  );
}

const countOf = (count: number, noun: string) => `${count} ${noun}${count === 1 ? "" : "s"}`;

function statsOf({ messages }: Dbc): string {
  const signals = [...messages.values()].reduce((sum, message) => sum + message.signals.length, 0);
  return `${countOf(messages.size, "message")}, ${countOf(signals, "signal")}`;
}
