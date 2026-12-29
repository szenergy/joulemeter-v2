/** The DBC files that the user loaded, and which one belongs to which panel. They stay in this browser. */

import { dbcBytesToText, parseDbc, type Dbc } from "./core/dbc.ts";
import { Store } from "./store.ts";

export interface DbcFile {
  name: string;
  dbc: Dbc;
}

interface State {
  files: DbcFile[];
  /** Panel ID → file name */
  choices: Record<string, string>;
}

const DATABASE = "joulemeter-dbc";
const TABLE = "files";
const CHOICES_KEY = "joulemeter-dbc-choices";

export const dbcFiles = new Store<State>({ files: [], choices: readChoices() });

function readChoices(): Record<string, string> {
  try {
    return JSON.parse(localStorage.getItem(CHOICES_KEY) ?? "{}");
  } catch {
    return {};
  }
}

export function dbcOf(state: State, panelId: string): DbcFile | null {
  return state.files.find(({ name }) => name === state.choices[panelId]) ?? null;
}

export function chooseDbc(panelId: string, name: string | null): void {
  const choices = { ...dbcFiles.get().choices };
  if (name === null) delete choices[panelId];
  else choices[panelId] = name;
  localStorage.setItem(CHOICES_KEY, JSON.stringify(choices));
  dbcFiles.update({ choices });
}

/** A file with the same name is replaced, so a changed DBC is simply loaded again. */
export async function addDbc(file: File, panelId: string): Promise<void> {
  const text = dbcBytesToText(new Uint8Array(await file.arrayBuffer()));
  const dbc = parseDbc(text);
  await inTable("readwrite", (table) => table.put(text, file.name));
  showFile({ name: file.name, dbc });
  chooseDbc(panelId, file.name);
  // Otherwise the browser may delete the data when the disk is full.
  void navigator.storage.persist();
}

export async function removeDbc(name: string): Promise<void> {
  await inTable("readwrite", (table) => table.delete(name));
  dbcFiles.update({ files: dbcFiles.get().files.filter((file) => file.name !== name) });
}

function showFile(file: DbcFile): void {
  const others = dbcFiles.get().files.filter(({ name }) => name !== file.name);
  dbcFiles.update({ files: [...others, file].sort((a, b) => a.name.localeCompare(b.name)) });
}

function result<T>(request: IDBRequest<T>): Promise<T> {
  return new Promise((resolve, reject) => {
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
}

async function inTable<T>(mode: IDBTransactionMode, action: (table: IDBObjectStore) => IDBRequest<T>): Promise<T> {
  const open = indexedDB.open(DATABASE, 1);
  open.onupgradeneeded = () => open.result.createObjectStore(TABLE);
  const database = await result(open);
  try {
    return await result(action(database.transaction(TABLE, mode).objectStore(TABLE)));
  } finally {
    database.close();
  }
}

async function loadStored(): Promise<void> {
  for (const name of await inTable("readonly", (table) => table.getAllKeys())) {
    const text: string = await inTable("readonly", (table) => table.get(name));
    try {
      showFile({ name: String(name), dbc: parseDbc(text) });
    } catch {
      // Stored by a version of the app that could read it. Loading the file again shows what is wrong.
    }
  }
}
void loadStored().catch(() => {});
