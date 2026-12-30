import { useEffect, useRef, useState } from "react";
import { createPortal } from "react-dom";
import type { Dbc } from "./core/dbc.ts";
import { CardState } from "./core/usbproto.ts";
import { addDbc, chooseDbc, dbcFiles, dbcOf, removeDbc } from "./dbc-files.ts";
import { panel } from "./panel.ts";
import { panelDbcError, saveDbcToPanel } from "./panel-dbc.ts";
import { useStore } from "./store.ts";

/** Panels move between cars, so the active DBC is always shown where it is used. */
export function DbcPicker({ panelId }: { panelId: string }) {
  const active = useStore(dbcFiles, (s) => dbcOf(s, panelId));
  const [open, setOpen] = useState(false);
  const panelError = usePanelDbcError(panelId);
  return (
    <>
      <div className="actions">
        <button aria-haspopup="dialog" onClick={() => setOpen(true)}>
          {active ? `DBC: ${active.name}` : "Choose a DBC file"}
        </button>
        {panelError && (
          <span className="error" role="alert">
            The DBC file on the panel cannot be used
          </span>
        )}
      </div>
      {/* Outside of the page's lists, so their styles do not apply */}
      {open && createPortal(<DbcDialog panelId={panelId} onClose={() => setOpen(false)} />, document.body)}
    </>
  );
}

function usePanelDbcError(panelId: string): string | null {
  const connected = useStore(panel.store, (s) => s.hello?.panelId === panelId && s.status?.cardState === CardState.ready);
  const error = useStore(panelDbcError, (e) => e);
  return connected ? error : null;
}

function DbcDialog({ panelId, onClose }: { panelId: string; onClose: () => void }) {
  const files = useStore(dbcFiles, (s) => s.files);
  const active = useStore(dbcFiles, (s) => dbcOf(s, panelId));
  const panelFile = useStore(dbcFiles, (s) => s.panelFiles[panelId] ?? null);
  const connected = useStore(panel.store, (s) => s.hello?.panelId === panelId && s.status?.cardState === CardState.ready);
  const panelError = usePanelDbcError(panelId);
  const [actionError, setError] = useState<string | null>(null);
  const [saving, setSaving] = useState<string | null>(null);
  const error = actionError ?? (panelError && `The DBC file on the panel cannot be used. ${panelError}`);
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
  const save = async (name: string) => {
    if (panelFile && !confirm(`Replace "${panelFile.name}" on the panel with "${name}"?`)) return;
    setSaving(name);
    await run(saveDbcToPanel(panelId, name));
    setSaving(null);
  };
  const choose = (name: string | null | undefined) => {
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
          {panelFile && (
            <li>
              <button aria-pressed={active === panelFile} onClick={() => choose(undefined)}>
                <strong>{panelFile.name}</strong>
                <small>From the panel, used by default. {statsOf(panelFile.dbc)}</small>
              </button>
              <Warnings dbc={panelFile.dbc} />
            </li>
          )}
          {files.map((file) => (
            <li key={file.name}>
              <button aria-pressed={active === file} onClick={() => choose(file.name)}>
                <strong>{file.name}</strong>
                <small>{statsOf(file.dbc)}</small>
              </button>
              {connected && (
                <button disabled={saving !== null} aria-label={`Save ${file.name} to the panel`} onClick={() => save(file.name)}>
                  {saving === file.name ? "Saving…" : "Save to panel"}
                </button>
              )}
              <button disabled={saving === file.name} aria-label={`Remove ${file.name}`} onClick={() => run(removeDbc(file.name))}>
                Remove
              </button>
              <Warnings dbc={file.dbc} />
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
          <span className="details">Loaded files stay in this browser. A file saved to the panel is used by everyone who connects to it.</span>
        </div>
      </div>
    </dialog>
  );
}

function Warnings({ dbc: { warnings } }: { dbc: Dbc }) {
  if (warnings.length === 0) return null;
  return (
    <details>
      <summary>{countOf(warnings.length, "warning")}</summary>
      <ul>
        {warnings.map((warning) => (
          <li key={warning}>{warning}</li>
        ))}
      </ul>
    </details>
  );
}

const countOf = (count: number, noun: string) => `${count} ${noun}${count === 1 ? "" : "s"}`;

function statsOf({ messages }: Dbc): string {
  const signals = [...messages.values()].reduce((sum, message) => sum + message.signals.length, 0);
  return `${countOf(messages.size, "message")}, ${countOf(signals, "signal")}`;
}
