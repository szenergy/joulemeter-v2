import { expect, test } from "bun:test";
import { panelDbcName, parseDbc } from "../src/core/dbc.ts";
import { NAME_MAX } from "../src/core/usbproto.ts";
import { dbcOf, type DbcState } from "../src/dbc-files.ts";

test("the panel's own file is used unless the user chose another one", () => {
  const dbc = parseDbc('BO_ 1 A: 8 ECU\n');
  const state: DbcState = { files: [{ name: "a.dbc", dbc }], panelFiles: { p1: { name: "car.dbc", dbc, bytes: new Uint8Array() } }, choices: {} };
  const used = (panelId: string, choices: DbcState["choices"] = {}) => dbcOf({ ...state, choices }, panelId)?.name ?? null;
  expect(used("p1")).toBe("car.dbc");
  expect(used("p2")).toBeNull();
  expect(used("p1", { p1: "a.dbc" })).toBe("a.dbc");
  expect(used("p1", { p1: null })).toBeNull();
  expect(used("p1", { p1: "removed.dbc" })).toBe("car.dbc");
  expect(used("p2", { p2: "a.dbc" })).toBe("a.dbc");
});

test("file names are changed to what the panel accepts", () => {
  const name = (text: string) => panelDbcName(text, NAME_MAX);
  expect(name("SZElectron_2027.dbc")).toBe("SZElectron_2027.dbc");
  expect(name("Autó őrült v2 (új).DBC")).toBe("Auto orult v2 (uj).dbc");
  expect(name("a:b*c.dbc")).toBe("a_b_c.dbc");
  expect(name(" .hidden.dbc")).toBe("hidden.dbc");
  expect(name(".dbc")).toBe("car.dbc");
  expect(name(`${"x".repeat(60)}.dbc`)).toBe(`${"x".repeat(27)}.dbc`);
});
