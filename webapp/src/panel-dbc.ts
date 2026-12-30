/** Reads the DBC file from the panel's card when it connects, and saves a new one there. */

import { panelDbcName } from "./core/dbc.ts";
import { CardState, DBC_MAX_SIZE, ErrorCode, NAME_MAX } from "./core/usbproto.ts";
import { chooseDbc, dbcBytes, setPanelDbc } from "./dbc-files.ts";
import { ConnectionLostError, PanelError, TimeoutError, type PanelClient } from "./link/client.ts";
import { panel } from "./panel.ts";
import { Store } from "./store.ts";

/** Why the file on the connected panel's card cannot be used. */
export const panelDbcError = new Store<string | null>(null);

/** Reading and saving must not mix. */
let last: Promise<unknown> = Promise.resolve();
function inTurn<T>(task: () => Promise<T>): Promise<T> {
  const next = last.then(task);
  last = next.catch(() => {});
  return next;
}

export function whyUnusable(error: unknown): string {
  if (error instanceof PanelError) {
    if (error.code === ErrorCode.fragmented) return "It is not in one piece on the SD card. Save it to the panel with this app instead of a card reader.";
    if (error.code === ErrorCode.tooLarge) return "It is larger than 1 MB.";
    if (error.code === ErrorCode.io) return "The panel cannot read it. Save it to the panel again.";
  }
  return error instanceof Error ? error.message : String(error);
}

let timeouts = 0;

async function readFromPanel(panelId: string): Promise<void> {
  let client: PanelClient | null = null;
  try {
    client = await panel.whenReady();
    if (panel.store.get().hello?.panelId !== panelId) return;
    await setPanelDbc(panelId, await client.readDbc());
    panelDbcError.set(null);
    timeouts = 0;
  } catch (error) {
    // After a new connection, or when the card is back, it is read again.
    if (error instanceof ConnectionLostError || (error instanceof PanelError && error.code === ErrorCode.noCard)) return;
    if (error instanceof TimeoutError) {
      // Only once, otherwise a panel that never answers this would never stay connected.
      if (client && timeouts++ === 0) panel.restart(client);
      else panelDbcError.set("The panel did not answer when the app wanted to read it.");
      return;
    }
    panelDbcError.set(whyUnusable(error));
    // The file on the card can be a newer one, so the old copy must not be used any more.
    await setPanelDbc(panelId, null).catch(() => {});
  }
}

let readFor: object | null = null;
panel.store.subscribe(() => {
  const { hello, status } = panel.store.get();
  // The card can be swapped, and right after power-up it is not mounted yet.
  const ready = hello && status?.cardState === CardState.ready ? hello : null;
  if (ready === readFor) return;
  readFor = ready;
  if (ready) void inTurn(() => readFromPanel(ready.panelId));
  else panelDbcError.set(null);
});

export async function saveDbcToPanel(panelId: string, name: string): Promise<void> {
  const file = { name: panelDbcName(name, NAME_MAX), bytes: await dbcBytes(name) };
  if (file.bytes.length > DBC_MAX_SIZE) throw new Error("The file is too large for the panel, which takes at most 1 MB.");
  await inTurn(async () => {
    const client = await panel.whenReady();
    if (panel.store.get().hello?.panelId !== panelId) throw new Error("Another panel is connected.");
    try {
      await client.writeDbc(file.name, file.bytes);
    } catch (error) {
      // The old file is gone after the first step, so the app must not go on showing it.
      void inTurn(() => readFromPanel(panelId));
      throw error;
    }
    await setPanelDbc(panelId, file);
    chooseDbc(panelId, undefined);
    panelDbcError.set(null);
  });
}
