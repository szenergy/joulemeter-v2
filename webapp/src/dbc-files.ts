/** The DBC files that the user loaded, copies of the panels' own files, and which one is used. They stay in this browser. */

import { dbcBytesToText, parseDbc, type Dbc } from "./core/dbc.ts";
import { Store } from "./store.ts";

export interface DbcFile {
  name: string;
  dbc: Dbc;
}

export interface PanelDbcFile extends DbcFile {
  bytes: Uint8Array;
}

export interface DbcState {
  files: DbcFile[];
  /** Panel ID → the file on its card, as it was at the last connection. It is also used for logs that are opened without the panel. */
  panelFiles: Record<string, PanelDbcFile>;
  /** Panel ID → name of a loaded file, or null for no decoding. Without an entry, the panel's own file is used. */
  choices: Record<string, string | null>;
}

const DATABASE = "joulemeter-dbc";
const DATABASE_VERSION = 2;
type Table = "files" | "panels";
const CHOICES_KEY = "joulemeter-dbc-choices";

export const dbcFiles = new Store<DbcState>({ files: [], panelFiles: {}, choices: readChoices() });

function readChoices(): Record<string, string | null> {
  try {
    return JSON.parse(localStorage.getItem(CHOICES_KEY) ?? "{}");
  } catch {
    return {};
  }
}

export function dbcOf({ files, panelFiles, choices }: DbcState, panelId: string): DbcFile | null {
  const choice = choices[panelId];
  if (choice === null) return null;
  const chosen = files.find(({ name }) => name === choice);
  return chosen ?? panelFiles[panelId] ?? null;
}

/** null: do not decode. undefined: use the panel's own file. */
export function chooseDbc(panelId: string, name: string | null | undefined): void {
  const choices = { ...dbcFiles.get().choices };
  if (name === undefined) delete choices[panelId];
  else choices[panelId] = name;
  localStorage.setItem(CHOICES_KEY, JSON.stringify(choices));
  dbcFiles.update({ choices });
}

/** A file with the same name is replaced, so a changed DBC is simply loaded again. */
export async function addDbc(file: File, panelId: string): Promise<void> {
  const bytes = new Uint8Array(await file.arrayBuffer());
  const dbc = parseBytes(bytes);
  await inTable("files", "readwrite", (table) => table.put(bytes, file.name));
  showFile({ name: file.name, dbc });
  chooseDbc(panelId, file.name);
  // Otherwise the browser may delete the data when the disk is full.
  void navigator.storage.persist();
}

export async function removeDbc(name: string): Promise<void> {
  await inTable("files", "readwrite", (table) => table.delete(name));
  dbcFiles.update({ files: dbcFiles.get().files.filter((file) => file.name !== name) });
}

/** The file's original bytes, so the copy on the panel has the same text encoding. */
export async function dbcBytes(name: string): Promise<Uint8Array> {
  return storedBytes(await inTable("files", "readonly", (table) => table.get(name)));
}

/**
 * Takes over what is on the panel's card. If it is not the same as last time, an older choice of the
 * user no longer counts, so everybody gets the car's new file.
 */
export async function setPanelDbc(panelId: string, file: { name: string; bytes: Uint8Array } | null): Promise<void> {
  await loaded;
  const panelFiles = { ...dbcFiles.get().panelFiles };
  const before = panelFiles[panelId];
  if (file && before && before.name === file.name && sameBytes(before.bytes, file.bytes)) return;
  // Also when the new file is broken: then the old one must not be used any more.
  delete panelFiles[panelId];
  dbcFiles.update({ panelFiles: { ...panelFiles } });
  await inTable("panels", "readwrite", (table) => table.delete(panelId));
  if (!file) return;
  panelFiles[panelId] = { ...file, dbc: parseBytes(file.bytes) };
  dbcFiles.update({ panelFiles });
  chooseDbc(panelId, undefined);
  await inTable("panels", "readwrite", (table) => table.put(file, panelId));
}

const parseBytes = (bytes: Uint8Array) => parseDbc(dbcBytesToText(bytes));
const sameBytes = (a: Uint8Array, b: Uint8Array) => a.length === b.length && a.every((byte, i) => byte === b[i]);
/** Older versions of the app stored the text. */
const storedBytes = (stored: Uint8Array | string) => (typeof stored === "string" ? new TextEncoder().encode(stored) : stored);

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

async function inTable<T>(name: Table, mode: IDBTransactionMode, action: (table: IDBObjectStore) => IDBRequest<T>): Promise<T> {
  const open = indexedDB.open(DATABASE, DATABASE_VERSION);
  open.onupgradeneeded = () => {
    for (const table of ["files", "panels"] satisfies Table[]) {
      if (!open.result.objectStoreNames.contains(table)) open.result.createObjectStore(table);
    }
  };
  const database = await result(open);
  try {
    return await result(action(database.transaction(name, mode).objectStore(name)));
  } finally {
    database.close();
  }
}

async function loadTable(name: Table, show: (key: string, stored: any) => void): Promise<void> {
  for (const key of await inTable(name, "readonly", (table) => table.getAllKeys())) {
    const stored = await inTable(name, "readonly", (table) => table.get(key));
    try {
      show(String(key), stored);
    } catch {
      // Stored by a version of the app that could read it. Loading the file again shows what is wrong.
    }
  }
}

async function loadStored(): Promise<void> {
  await loadTable("files", (name, stored) => showFile({ name, dbc: parseBytes(storedBytes(stored)) }));
  await loadTable("panels", (panelId, stored) => {
    const file: PanelDbcFile = { ...stored, dbc: parseBytes(stored.bytes) };
    dbcFiles.update({ panelFiles: { ...dbcFiles.get().panelFiles, [panelId]: file } });
  });
}
const loaded = loadStored().catch(() => {});
